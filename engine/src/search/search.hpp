// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "../core/types.hpp"
#include "../core/position.hpp"
#include "../core/tt.hpp"
#include "../core/timeman.hpp"
#include "../eval/eval.hpp"
#include "../tb/syzygy.hpp"
#include "tune.hpp"
#include <atomic>
#include <thread>
#include <vector>
#include <functional>

namespace rs::Search {

// A counter that only its own thread increments and that others may read (nodes, tablebase hits). A relaxed load and
// store compiles to a plain inc/mov without a lock, but is not a data race under the C++ standard.
struct RelaxedCounter {
    std::atomic<uint64_t> v{0};
    RelaxedCounter& operator=(uint64_t x) { v.store(x, std::memory_order_relaxed); return *this; }
    void operator++(int) { v.store(v.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }
    operator uint64_t() const { return v.load(std::memory_order_relaxed); }
};

struct PVLine {
    union { Move moves[MAX_PLY]; };   // left unset until length says otherwise, because every node makes such a line
    int  length = 0;

    PVLine() {}
    PVLine(const PVLine& o) { *this = o; }
    PVLine& operator=(const PVLine& o) {
        length = o.length;
        std::copy(o.moves, o.moves + o.length, moves);
        return *this;
    }
    void clear() { length = 0; }
    void update(Move m, const PVLine& child) {
        moves[0] = m;
        length = std::min(child.length + 1, MAX_PLY);
        for (int i = 0; i < length - 1; ++i)
            moves[i + 1] = child.moves[i];
    }
};

struct SearchStack {
    Move  current_move = MOVE_NONE;
    Move  excluded_move = MOVE_NONE;
    Move  killers[2] = {MOVE_NONE, MOVE_NONE};
    Value static_eval = VALUE_NONE;
    Piece moved_piece = NO_PIECE;   // piece that made current_move, for the continuation history
    int   double_exts = 0;          // double extensions on the path to this node (capped)
    int   cutoffs = 0;              // nodes at this ply that failed high, for Tune::CutCnt
    bool  tt_pv = false;            // this node is or was on a principal variation (Tune::TtPv)
    Bitboard threats = 0;           // squares attacked by the opponent of the side to move (Tune::ThreatHist, otherwise
                                    // 0)
    int   ply = 0;
};

struct SearchResult {
    Move     best_move   = MOVE_NONE;
    Move     ponder_move = MOVE_NONE;
    Value    score       = VALUE_ZERO;
    Depth    depth       = 0;
    uint64_t nodes       = 0;
    uint64_t tb_hits     = 0;
    PVLine   pv;
    // MultiPV: score and first move of every root line of the last finished iteration, best first
    std::vector<std::pair<Value, Move>> lines;
    std::vector<std::vector<Move>> line_pvs;   // all the moves of each entry in `lines`
};

struct SearchOptions {
    int  threads       = 1;
    int  hash_mb       = 64;
    int  multi_pv      = 1;
    bool use_book      = true;
    bool use_syzygy    = true;
    bool show_wdl      = true;
    // The search the commentary and the playing levels were tuned on: every further MultiPV line starts from nothing,
    // with an open window, instead of from its result in the previous iteration (about twice as slow), and
    // Tune::FailLowTt and Tune::CutFirst are off.
    bool independent_lines = false;
};

class Engine {
public:
    Engine();
    ~Engine();

    void set_hash_mb(int mb);
    void set_threads(int n);
    // for a new game, so the move histories are forgotten too
    void clear_hash() { tt_.clear(); clear_histories_ = true; tm_.new_game(); }
    TranspositionTable& tt() { return tt_; }

    // Runs a search with all threads and returns when it is finished.
    SearchResult search(const Position& root_pos, const SearchLimits& limits,
                        const SearchOptions& opts, bool silent = false);

    // Control of a search that runs in another thread (UCI stop and ponder). Call arm() before that thread is
    // started. A stop() or ponderhit() that comes after arm() counts even when the search has not begun yet.
    void arm();
    void stop();
    void ponderhit();
    bool is_stopped() const { return stop_flag_.load(std::memory_order_relaxed); }

private:
    struct Worker {
        int id = 0;
        Engine* engine = nullptr;
        Position pos;
        NNUE::AccumulatorStack acc_stack;
        bool use_nnue_acc = false;
        Eval::EvalCache eval_cache;
        Value evaluate();   // the evaluation of pos, from eval_cache if possible
        const SearchLimits* limits = nullptr;
        std::vector<Move> root_excluded;   // MultiPV: root moves already used by earlier lines
        std::vector<Move> root_allowed;    // Syzygy: only these root moves may be played (empty = all)
        bool tb_probe_in_search = true;    // false when the root itself is in the tablebases
        SearchStack ss[MAX_PLY + 8];
        // [side][from attacked][to attacked][from][to]. The two middle indexes are always 0 without Tune::ThreatHist.
        int history[COLOR_NB][2][2][SQUARE_NB][SQUARE_NB] = {};
        int& hist(Color c, Bitboard thr, Move m) {
            return history[c][(thr >> m.from_sq()) & 1][(thr >> m.to_sq()) & 1][m.from_sq()][m.to_sq()];
        }
        int hist(Color c, Bitboard thr, Move m) const {
            return history[c][(thr >> m.from_sq()) & 1][(thr >> m.to_sq()) & 1][m.from_sq()][m.to_sq()];
        }
        Move countermoves[PIECE_NB][SQUARE_NB] = {};
        // capture_history[moving piece][to][captured piece type]
        int capture_history[PIECE_NB][SQUARE_NB][PIECE_TYPE_NB] = {};
        // Continuation history: [previous piece][previous to][piece][to], used for 1 and 2 plies back
        using ContHist = int16_t[PIECE_NB][SQUARE_NB];
        ContHist cont_history[PIECE_NB][SQUARE_NB] = {};
        // Tune::PawnHist: quiet history by pawn structure, [pawn key % PAWN_HIST][piece][to] (as in Stockfish)
        static constexpr int PAWN_HIST = 1024;
        int16_t pawn_history[PAWN_HIST][PIECE_NB][SQUARE_NB] = {};
        int16_t& pawn_hist(Piece pc, Square to) { return pawn_history[pos.pawn_key() % PAWN_HIST][pc][to]; }
        int pawn_hist(Piece pc, Square to) const { return pawn_history[pos.pawn_key() % PAWN_HIST][pc][to]; }
        void update_pawn_hist(Piece pc, Square to, int bonus);
        // Tune::LowPlyHist: quiet history of the first LOW_PLY plies, [ply][from*64+to], cleared at every new search
        static constexpr int LOW_PLY = 4;
        int low_ply_history[LOW_PLY][SQUARE_NB * SQUARE_NB] = {};
        // Tune::CorrHist: correction of the static eval by pawn structure, in units of 1/256 cp
        static constexpr int CORR_SIZE = 16384;
        int corr_hist[COLOR_NB][CORR_SIZE] = {};
        int corr_minor[COLOR_NB][CORR_SIZE] = {};                 // Tune::CorrMinor
        int corr_nonpawn[COLOR_NB][COLOR_NB][CORR_SIZE] = {};     // [side to move][key colour], Tune::CorrNonPawn
        int16_t corr_cont[PIECE_NB][SQUARE_NB][PIECE_NB][SQUARE_NB] = {};   // [move-2 piece][to][move-1 piece][to], Tune::CorrCont
        // The correction tables in use: this worker's own, or those shared by all threads (Tune::CorrShared)
        int (*ch)[CORR_SIZE] = corr_hist;
        int (*cm)[CORR_SIZE] = corr_minor;
        int (*cn)[COLOR_NB][CORR_SIZE] = corr_nonpawn;

        RelaxedCounter nodes;     // read by other threads for "info nodes"
        RelaxedCounter tb_hits;
        int seldepth = 0;
        Move best_move = MOVE_NONE;
        Move ponder_move = MOVE_NONE;
        Value best_score = VALUE_ZERO;                    // of the last finished iteration
        Value pv_score = VALUE_ZERO;                      // of root_pv, which can come from the unfinished one
        Value root_raise = VALUE_ZERO;                    // the last value that raised alpha at the root
        Depth completed_depth = 0;
        Move  printed_move = MOVE_NONE;                   // first move of the last line shown (line 1 of several)
        bool independent = false;          // SearchOptions::independent_lines of this search
        Tune::Margins mg = {};             // the margins and the LMR table that belong to it
        const int (*lmr_table)[MAX_MOVES] = nullptr;
        int  optimism = 0;                 // Tune::Optimism, for root_side
        Color root_side = WHITE;
        // The history bonus of a cutoff at this depth (Tune::HistMax caps it)
        int hist_bonus(Depth d) const {
            const int b = d * d * mg.HistBonusMult;
            return independent ? b : std::min(b, Tune::HistMax);
        }
        int  nmp_verify_ply = -1;          // Tune::NmpGuard: the ply of a running verification search
        PVLine root_pv;
        std::vector<std::pair<Value, Move>> root_lines;   // MultiPV lines of the last finished iteration
        std::vector<std::vector<Move>> root_line_pvs;     // and their moves
        Move root_hint = MOVE_NONE;        // MultiPV, lines 2 and up: the root move to try first
        uint64_t root_move_nodes[SQUARE_NB * SQUARE_NB] = {};   // nodes per root move (from*64+to) in this iteration

        void clear_heuristics();
        void reset_for_search();   // clears only the state of one search and keeps the histories
        Value corrected_eval(Value raw, int ply) const;
        int   correction(int ply) const;   // average of the correction tables in use (1/256 cp)
        // Score of a drawn position (repetition, 50 moves, insufficient material). See Tune::DrawJitter.
        Value draw_value() const { return Tune::DrawJitter ? Value(VALUE_DRAW - 1 + int(uint64_t(nodes) & 2)) : VALUE_DRAW; }
        void  update_correction(Value best, Value from, Depth depth, int ply);
        void update_history(Color c, Bitboard thr, Move m, int bonus);
        void update_low_ply(int ply, Move m, int bonus);
        void update_capture_history(Piece pc, Square to, PieceType captured, int bonus);
        void update_cont_history(int ply, Piece pc, Square to, int bonus);
        // The continuation history tables of the earlier moves that count at one node, looked up once per node
        struct ContRows {
            const ContHist* row[4];
            int n = 0;
            int score(Piece pc, Square to) const {
                int sc = 0;
                for (int i = 0; i < n; ++i) sc += (*row[i])[pc][to];
                return sc;
            }
        };
        ContRows cont_rows(int ply) const;
        Bitboard lesser_attacks[PIECE_TYPE_NB] = {};   // Tune::LesserOrder: for the node being scored, the squares where
                                                       // a less valuable enemy piece attacks a piece of this type
        void set_lesser_attacks();
        int  score_move(Move m, Move tt_move, const SearchStack* st, Move prev_move, Piece prev_piece,
                        const ContRows& cont) const;

        Value qsearch(Value alpha, Value beta, int ply);
        Value alphabeta(Depth depth, Value alpha, Value beta, int ply, bool cut_node, PVLine& pv);
        void  iterative_deepening(const SearchLimits& limits, const SearchOptions& opts, bool silent);
        void print_line(int multipv_idx, Value sc, const PVLine& line, Depth line_depth);
    };

    // Correction histories shared by all threads (Tune::CorrShared), as in Stockfish since December 2025
    struct SharedCorr {
        int hist[COLOR_NB][Worker::CORR_SIZE];
        int minor[COLOR_NB][Worker::CORR_SIZE];
        int nonpawn[COLOR_NB][COLOR_NB][Worker::CORR_SIZE];
    };
    std::unique_ptr<SharedCorr> shared_corr_;

    void check_time(Worker& w, const SearchLimits& limits);
    uint64_t total_nodes() const;
    uint64_t total_tb_hits() const;

    TranspositionTable tt_;
    TimeManager tm_;
    SearchOptions options_;
    std::atomic<bool> stop_flag_{false};
    std::atomic<bool> pondering_{false};
    // set by stop() and ponderhit() and cleared only by arm(), because search() resets the two flags above
    std::atomic<bool> stop_asked_{false};
    std::atomic<bool> hit_asked_{false};
    std::vector<std::unique_ptr<Worker>> workers_;
    // The root moves with their tablebase result. Empty when the root is not in the tablebases.
    std::vector<Syzygy::RootMoveRank> tb_ranks_;
    int rule50_at_root_ = 0;
    int   tb_rank(Move m) const;
    Value shown_score(Move m, Value searched) const;   // Eval::shown, and the tablebase result where there is one
    bool clear_histories_ = true;   // the workers and their histories are kept between moves

    static int lmr_tables_[2][MAX_PLY][MAX_MOVES];   // [1]: for searches with independent_lines
    static void init_tables();
public:
    static void rebuild_lmr_table();   // call after LmrBase or LmrDiv changed
private:
};

} // namespace rs::Search

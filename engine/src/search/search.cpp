// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "../core/io.hpp"
#include "../core/thread.hpp"
#include "search.hpp"
#include <atomic>
#include "../core/movegen.hpp"
#include "../eval/eval.hpp"
#include "../book/polyglot.hpp"
#include "../tb/syzygy.hpp"
#include "../tb/kbnk.hpp"
#include "tune.hpp"
#include <iostream>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <utility>
#include <mutex>

namespace rs::Search {

int Engine::lmr_tables_[2][MAX_PLY][MAX_MOVES];

namespace {
std::once_flag g_tables_once;
constexpr int MAX_HISTORY = 16384;

constexpr int MVV_LVA[PIECE_TYPE_NB][PIECE_TYPE_NB] = {
    {0, 0, 0, 0, 0, 0, 0},
    {0, 105, 104, 103, 102, 101, 100}, // Pawn victim
    {0, 205, 204, 203, 202, 201, 200}, // Knight victim
    {0, 305, 304, 303, 302, 301, 300}, // Bishop victim
    {0, 405, 404, 403, 402, 401, 400}, // Rook victim
    {0, 505, 504, 503, 502, 501, 500}, // Queen victim
    {0, 605, 604, 603, 602, 601, 600}  // King victim
};

// The scores of captures in the search: the base plus the victim, the attacker and the capture history. That sum is
// between -2048 and 28000, so CAPTURE_SPAN separates captures from the killer moves below them.
constexpr int GOOD_CAPTURE = 1'000'000, BAD_CAPTURE = -500'000, CAPTURE_SPAN = 50'000;
constexpr int UNSCORED = -2'000'000;   // a quiet move whose score has not been needed so far

// The first of the highest scores in [from, n)
inline int best_score_index(const int* scores, int from, int n) {
    int best = scores[from];
    for (int j = from + 1; j < n; ++j) best = std::max(best, scores[j]);   // the compiler makes this a vector loop
    int at = from;
    while (scores[at] != best) ++at;
    return at;
}
} // anonymous namespace

void Engine::init_tables() {
    std::call_once(g_tables_once, []() { rebuild_lmr_table(); });
}

void Engine::rebuild_lmr_table() {
    for (int t = 0; t < 2; ++t) {
        const double base = (t ? Tune::INDEPENDENT_LMR_BASE : Tune::LmrBase) / 100.0;
        const double div = (t ? Tune::INDEPENDENT_LMR_DIV : Tune::LmrDiv) / 100.0;
        for (int d = 0; d < MAX_PLY; ++d)
            for (int m = 0; m < MAX_MOVES; ++m)
                lmr_tables_[t][d][m] = d == 0 || m == 0 ? 0 : static_cast<int>(base + std::log(double(d)) * std::log(double(m)) / div);
    }
}

Engine::Engine() {
    init_tables();
    set_hash_mb(64);
    set_threads(1);
}

Engine::~Engine() {
    stop();
}

void Engine::set_hash_mb(int mb) {
    options_.hash_mb = mb;
    tt_.resize(static_cast<size_t>(std::max(1, mb)));
}

void Engine::set_threads(int n) {
    options_.threads = std::clamp(n, 1, 256);
}

void Engine::arm() {
    stop_asked_.store(false);
    hit_asked_.store(false);
}

void Engine::stop() {
    stop_asked_.store(true);
    pondering_.store(false, std::memory_order_relaxed);
    stop_flag_.store(true);
}

void Engine::ponderhit() {
    hit_asked_.store(true);
    tm_.on_ponderhit();
    pondering_.store(false, std::memory_order_relaxed);
}

uint64_t Engine::total_nodes() const {
    uint64_t n = 0;
    for (const auto& w : workers_) n += w->nodes;
    return n;
}

uint64_t Engine::total_tb_hits() const {
    uint64_t t = 0;
    for (const auto& w : workers_) t += w->tb_hits;
    return t;
}

void Engine::check_time(Worker& w, const SearchLimits& limits) {
    if (w.id != 0) return;
    if ((w.nodes & 2047) != 0) return;

    if (limits.abort && limits.abort->load(std::memory_order_relaxed)) {
        stop_flag_.store(true, std::memory_order_relaxed);
        return;
    }

    if (limits.nodes > 0 && total_nodes() >= limits.nodes) {
        stop_flag_.store(true, std::memory_order_relaxed);
        return;
    }
    if (!pondering_.load(std::memory_order_relaxed) && tm_.should_stop_hard()) {
        stop_flag_.store(true, std::memory_order_relaxed);
    }
}

void Engine::Worker::clear_heuristics() {
    std::memset(history, 0, sizeof(history));
    std::memset(countermoves, 0, sizeof(countermoves));
    std::memset(capture_history, 0, sizeof(capture_history));
    std::memset(cont_history, 0, sizeof(cont_history));
    std::memset(pawn_history, 0, sizeof(pawn_history));
    std::memset(low_ply_history, 0, sizeof(low_ply_history));
    std::memset(corr_hist, 0, sizeof(corr_hist));
    std::memset(corr_minor, 0, sizeof(corr_minor));
    std::memset(corr_nonpawn, 0, sizeof(corr_nonpawn));
    std::memset(corr_cont, 0, sizeof(corr_cont));
    for (int i = 0; i < MAX_PLY + 8; ++i) {
        ss[i] = SearchStack{};
        ss[i].ply = i;
    }
}

namespace {
constexpr int CORR_GRAIN = 256;
constexpr int CORR_SCALE = 256;
}

// The last two moves, for the continuation correction table. Returns false at the root and after a null or missing
// move.
static inline bool cont_corr_keys(const SearchStack* ss, int ply, Piece& p2, Square& t2, Piece& p1, Square& t1) {
    if (ply < 2) return false;
    const SearchStack& a = ss[ply - 2];
    const SearchStack& b = ss[ply - 1];
    if (!a.current_move.is_ok() || !b.current_move.is_ok() || a.moved_piece == NO_PIECE || b.moved_piece == NO_PIECE)
        return false;
    p2 = a.moved_piece; t2 = a.current_move.to_sq(); p1 = b.moved_piece; t1 = b.current_move.to_sq();
    return true;
}

// The correction tables can be shared between threads (Tune::CorrShared), so they are read and written atomically. On
// x86 and ARM a relaxed load or store of an int is an ordinary one and costs nothing.
static inline int corr_ld(const int& e) { return std::atomic_ref<int>(const_cast<int&>(e)).load(std::memory_order_relaxed); }
static inline void corr_st(int& e, int v) { std::atomic_ref<int>(e).store(v, std::memory_order_relaxed); }

int Engine::Worker::correction(int ply) const {
    const Color us = pos.side_to_move();
    long sum = corr_ld(ch[us][pos.pawn_key() & (CORR_SIZE - 1)]);
    int n = 1;
    if (Tune::CorrMinor) { sum += corr_ld(cm[us][pos.minor_key() & (CORR_SIZE - 1)]); n++; }
    if (Tune::CorrNonPawn) {
        sum += (corr_ld(cn[us][WHITE][pos.nonpawn_key(WHITE) & (CORR_SIZE - 1)])
              + corr_ld(cn[us][BLACK][pos.nonpawn_key(BLACK) & (CORR_SIZE - 1)])) / 2;
        n++;
    }
    Piece p2, p1; Square t2, t1;
    if (Tune::CorrCont && cont_corr_keys(ss, ply, p2, t2, p1, t1)) { sum += corr_cont[p2][t2][p1][t1]; n++; }
    return int(sum / n);
}

Value Engine::Worker::corrected_eval(Value raw, int ply) const {
    if (!Tune::CorrHist || raw == VALUE_NONE) return raw;
    const int c = correction(ply);
    return Value(std::clamp(int(raw) + c / CORR_GRAIN,
                            int(VALUE_MATED_IN_MAX_PLY) + 1, int(VALUE_MATE_IN_MAX_PLY) - 1));
}

void Engine::Worker::update_correction(Value best, Value from, Depth depth, int ply) {
    const int lim    = CORR_GRAIN * mg.CorrHistMax;
    const int diff   = (int(best) - int(from)) * CORR_GRAIN;
    const int weight = std::min(depth * depth + 2 * depth + 1, 128);
    auto next = [&](int e) { return std::clamp((e * (CORR_SCALE - weight) + diff * weight) / CORR_SCALE, -lim, lim); };
    auto upd = [&](int& e) { corr_st(e, next(corr_ld(e))); };
    const Color us = pos.side_to_move();
    upd(ch[us][pos.pawn_key() & (CORR_SIZE - 1)]);
    if (Tune::CorrMinor) upd(cm[us][pos.minor_key() & (CORR_SIZE - 1)]);
    if (Tune::CorrNonPawn) {
        upd(cn[us][WHITE][pos.nonpawn_key(WHITE) & (CORR_SIZE - 1)]);
        upd(cn[us][BLACK][pos.nonpawn_key(BLACK) & (CORR_SIZE - 1)]);
    }
    Piece p2, p1; Square t2, t1;
    if (Tune::CorrCont && cont_corr_keys(ss, ply, p2, t2, p1, t1)) {
        int16_t& e = corr_cont[p2][t2][p1][t1];
        e = int16_t(next(int(e)));
    }
}

void Engine::Worker::reset_for_search() {
    for (int i = 0; i < MAX_PLY + 8; ++i) {
        ss[i] = SearchStack{};
        ss[i].ply = i;
    }
    std::memset(low_ply_history, 0, sizeof(low_ply_history));   // these belong to the previous root position
    root_excluded.clear();
    root_allowed.clear();
    root_lines.clear();
    root_line_pvs.clear();
    root_hint = MOVE_NONE;
    nmp_verify_ply = -1;
    optimism = 0;
    root_side = pos.side_to_move();
    limits = nullptr;
    nodes = 0;
    tb_hits = 0;
    seldepth = 0;
    best_move = MOVE_NONE;
    ponder_move = MOVE_NONE;
    best_score = pv_score = VALUE_ZERO;
    completed_depth = 0;
    printed_move = MOVE_NONE;
    root_pv = PVLine{};
}

// Every square that the opponent of the side to move attacks. With Tune::ThreatHist the history of a quiet move
// depends on whether the move leaves an attacked square and whether it goes to one (the threat history of Berserk and
// Stormphrax).
static Bitboard enemy_attacks(const Position& pos) {
    const Color them = ~pos.side_to_move();
    const Bitboard occ = pos.pieces();
    const Bitboard pawns = pos.pieces(them, PAWN);
    Bitboard att = them == WHITE ? (Bitboards::shift<7>(pawns) | Bitboards::shift<9>(pawns))
                                 : (Bitboards::shift<-7>(pawns) | Bitboards::shift<-9>(pawns));
    Bitboard b = pos.pieces(them, KNIGHT);
    while (b) att |= Bitboards::attacks_bb(KNIGHT, Bitboards::pop_lsb(b), occ);
    b = pos.pieces(them, BISHOP, QUEEN);
    while (b) att |= Bitboards::attacks_bb(BISHOP, Bitboards::pop_lsb(b), occ);
    b = pos.pieces(them, ROOK, QUEEN);
    while (b) att |= Bitboards::attacks_bb(ROOK, Bitboards::pop_lsb(b), occ);
    att |= Bitboards::attacks_bb(KING, pos.king_square(them), occ);
    return att;
}

void Engine::Worker::set_lesser_attacks() {
    const Color them = ~pos.side_to_move();
    const Bitboard occ = pos.pieces();
    const Bitboard pawns = pos.pieces(them, PAWN);
    Bitboard att = them == WHITE ? (Bitboards::shift<7>(pawns) | Bitboards::shift<9>(pawns))
                                 : (Bitboards::shift<-7>(pawns) | Bitboards::shift<-9>(pawns));
    lesser_attacks[KNIGHT] = lesser_attacks[BISHOP] = att;
    Bitboard b = pos.pieces(them, KNIGHT);
    while (b) att |= Bitboards::attacks_bb(KNIGHT, Bitboards::pop_lsb(b), occ);
    b = pos.pieces(them, BISHOP);
    while (b) att |= Bitboards::attacks_bb(BISHOP, Bitboards::pop_lsb(b), occ);
    lesser_attacks[ROOK] = att;
    b = pos.pieces(them, ROOK);
    while (b) att |= Bitboards::attacks_bb(ROOK, Bitboards::pop_lsb(b), occ);
    lesser_attacks[QUEEN] = att;
}

void Engine::Worker::update_history(Color c, Bitboard thr, Move m, int bonus) {
    int& entry = hist(c, thr, m);
    int clamped = std::clamp(bonus, -MAX_HISTORY, MAX_HISTORY);
    entry += clamped - entry * std::abs(clamped) / MAX_HISTORY;
}

void Engine::Worker::update_pawn_hist(Piece pc, Square to, int bonus) {
    constexpr int PH_MAX = 16000;
    int16_t& e = pawn_hist(pc, to);
    const int b = std::clamp(bonus, -PH_MAX, PH_MAX);
    e = int16_t(std::clamp(e + b - e * std::abs(b) / PH_MAX, -PH_MAX, PH_MAX));
}

void Engine::Worker::update_low_ply(int ply, Move m, int bonus) {
    if (ply >= LOW_PLY) return;
    int& entry = low_ply_history[ply][m.from_sq() * 64 + m.to_sq()];
    int clamped = std::clamp(bonus, -MAX_HISTORY, MAX_HISTORY);
    entry += clamped - entry * std::abs(clamped) / MAX_HISTORY;
}

void Engine::Worker::update_capture_history(Piece pc, Square to, PieceType captured, int bonus) {
    int& entry = capture_history[pc][to][captured];
    int clamped = std::clamp(bonus, -MAX_HISTORY, MAX_HISTORY);
    entry += clamped - entry * std::abs(clamped) / MAX_HISTORY;
}

// Continuation history relative to the move made `back` plies ago (1 = the opponent's last move, 2 = our own move
// before that). `ply` is the ply of the current node.
Engine::Worker::ContRows Engine::Worker::cont_rows(int ply) const {
    ContRows rows;
    for (int back : {1, 2, 4, 6}) {
        if ((back == 4 && !Tune::Cont4) || (back == 6 && !Tune::Cont6)) continue;
        if (ply - back < 0) break;
        const SearchStack& prev = ss[ply - back];
        if (!prev.current_move.is_ok() || prev.moved_piece == NO_PIECE) continue;
        rows.row[rows.n++] = &cont_history[prev.moved_piece][prev.current_move.to_sq()];
    }
    return rows;
}

void Engine::Worker::update_cont_history(int ply, Piece pc, Square to, int bonus) {
    constexpr int CONT_MAX = 16000;
    int clamped = std::clamp(bonus, -CONT_MAX, CONT_MAX);
    for (int back : {1, 2, 4, 6}) {
        if ((back == 4 && !Tune::Cont4) || (back == 6 && !Tune::Cont6)) continue;
        if (ply - back < 0) break;
        const SearchStack& prev = ss[ply - back];
        if (!prev.current_move.is_ok() || prev.moved_piece == NO_PIECE) continue;
        int16_t& e = cont_history[prev.moved_piece][prev.current_move.to_sq()][pc][to];
        const int b = back == 6 ? clamped / 2 : clamped;   // our move three moves back says less, so it gets half the
                                                           // update
        int v = e + b - e * std::abs(b) / CONT_MAX;
        e = static_cast<int16_t>(std::clamp(v, -CONT_MAX, CONT_MAX));
    }
}

int Engine::Worker::score_move(Move m, Move tt_move, const SearchStack* st,
                               Move prev_move, Piece prev_piece, const ContRows& cont) const {
    if (m == tt_move) return 2'000'000;

    if (pos.is_capture(m) || m.type_of() == PROMOTION) {
        PieceType victim = (m.type_of() == EN_PASSANT) ? PAWN : type_of(pos.piece_on(m.to_sq()));
        PieceType attacker = type_of(pos.piece_on(m.from_sq()));
        int mvv_lva = MVV_LVA[victim][attacker];
        if (m.type_of() == PROMOTION) mvv_lva += PIECE_VALUES[m.promotion_type()];
        int ch = capture_history[pos.piece_on(m.from_sq())][m.to_sq()][victim];
        return GOOD_CAPTURE + mvv_lva * 16 + ch / 8;   // the move loop finds out whether the capture is a good one
    }

    if (m == st->killers[0]) return 900'000;
    if (m == st->killers[1]) return 850'000;

    if (prev_move.is_ok() && prev_piece != NO_PIECE && m == countermoves[prev_piece][prev_move.to_sq()])
        return 800'000;

    int sc = hist(pos.side_to_move(), st->threats, m)
           + cont.score(pos.piece_on(m.from_sq()), m.to_sq());
    if (Tune::PawnHist && !independent) sc += pawn_hist(pos.piece_on(m.from_sq()), m.to_sq());
    // Tune::LowPlyHist: near the root, moves that worked in earlier iterations of this search count extra (as in
    // Stockfish)
    if (Tune::LowPlyHist && st->ply < LOW_PLY)
        sc += low_ply_history[st->ply][m.from_sq() * 64 + m.to_sq()] * 4 / (1 + st->ply);
    if (Tune::ChkOrder && !independent && pos.gives_check(m) && pos.see_ge(m, -75)) sc += Tune::ChkOrderBonus;
    if (Tune::LesserOrder && !independent) {
        const PieceType pt = type_of(pos.piece_on(m.from_sq()));
        const Bitboard att = lesser_attacks[pt];
        sc += (int((att >> m.from_sq()) & 1) - int((att >> m.to_sq()) & 1)) * Tune::LesserOrderMult * PIECE_VALUES[pt];
    }
    return sc;
}

// King, bishop and knight against king: the exact distance to mate from the table in memory (src/tb/kbnk). A mate
// that the fifty-move rule would cut off is a draw. Returns false when the position is of another kind or the table
// is not built.
static inline bool kbnk_value(const Position& pos, int ply, Value draw, Value& out) {
    int plies; bool wins;
    if (!KBNK::probe(pos, plies, wins)) return false;
    if (plies < 0 || pos.rule50_count() + plies > 100) out = draw;
    else out = wins ? mate_in(ply + plies) : mated_in(ply + plies);
    return true;
}

// In these endings the table answers every child of the root, so the PV of the search is one move long. This
// continues it with the table's best moves for both sides, up to the mate.
static void extend_kbnk_pv(Position& pos, PVLine& line) {
    if (line.length == 0 || !KBNK::is_kbnk(pos)) return;
    StateInfo st[MAX_PLY];
    int n = 0;
    for (; n < line.length; ++n) pos.do_move(line.moves[n], st[n]);
    while (line.length < MAX_PLY - 1) {
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        Move best = MOVE_NONE;
        int best_key = 0;
        for (int i = 0; i < ml.size(); ++i) {
            StateInfo tmp;
            pos.do_move(ml[i], tmp);
            int plies; bool opp_wins;
            int key = -100000;   // a capture leaves the table: stop the line there
            if (KBNK::probe(pos, plies, opp_wins))
                key = plies < 0 ? 0 : opp_wins ? plies - 1000 : 1000 - plies;
            pos.undo_move(ml[i]);
            if (best == MOVE_NONE || key > best_key) { best = ml[i]; best_key = key; }
        }
        if (best == MOVE_NONE || best_key == -100000 || best_key == 0) break;
        pos.do_move(best, st[n++]);
        line.moves[line.length++] = best;
    }
    while (n > 0) pos.undo_move(line.moves[--n]);
}

// A forced mate in at most `left` half-moves (up to 3), for the side to move (`wins`) or against it: its length and
// its moves, 0 if there is none
static int forced_mate(Position& pos, int left, bool wins, Move* line) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    if (ml.size() == 0) return 0;
    int length = 0;
    for (Move m : ml) {
        StateInfo st;
        Move rest[3];
        pos.do_move(m, st);
        MoveList replies;
        if (wins && pos.in_check()) MoveGen::generate_legal(pos, replies);
        int n = wins && pos.in_check() && replies.size() == 0 ? 1 : 0;
        if (!n && left > 1) {
            n = forced_mate(pos, left - 1, !wins, rest);
            if (n) ++n;
        }
        pos.undo_move(m);
        if (!n && !wins) return 0;   // a way out
        if (!n || (length && (wins ? n >= length : n <= length))) continue;
        length = n;
        line[0] = m;
        std::copy(rest, rest + n - 1, line + 1);
    }
    return length;
}

// A line that the search took from its table can end a few moves before the mate it announces. The last moves are
// looked up, so that the line shows the mate.
static void complete_mate(Position& pos, PVLine& line, Value sc) {
    const int plies = VALUE_MATE - std::abs(sc), missing = plies - line.length;
    if (plies >= MAX_PLY - 1 || line.length == 0 || missing < 1 || missing > 3) return;
    StateInfo st[MAX_PLY];
    for (int i = 0; i < line.length; ++i) pos.do_move(line.moves[i], st[i]);
    Move rest[3];
    const bool found = forced_mate(pos, missing, missing % 2 == 1, rest) == missing;
    for (int i = line.length; i-- > 0; ) pos.undo_move(line.moves[i]);
    if (!found) return;
    std::copy(rest, rest + missing, line.moves + line.length);
    line.length = plies;
}

Value Engine::Worker::evaluate() {
    const Key k = Eval::EvalCache::key_of(pos);
    Value v;
    if (!eval_cache.probe(k, v)) {
        v = use_nnue_acc ? Eval::evaluate_nnue(pos, acc_stack.top(pos)) : Eval::evaluate_classical(pos);
        eval_cache.store(k, v);
    }
    // Tune::Optimism: the side that is better by the last iteration sees every position a little better
    if (optimism && std::abs(v) < VALUE_TB_WIN - MAX_PLY) v += pos.side_to_move() == root_side ? optimism : -optimism;
    return v;
}

Value Engine::Worker::qsearch(Value alpha, Value beta, int ply) {
    nodes++;
    if (limits) engine->check_time(*this, *limits);
    if (ply > seldepth) seldepth = ply;
    if (engine->is_stopped()) return VALUE_ZERO;
    if (ply >= MAX_PLY - 1)
        return evaluate();

    if (pos.is_draw(ply)) return draw_value();
    if (Value kv; kbnk_value(pos, ply, draw_value(), kv)) return kv;
    if (Tune::UpcomingRep && alpha < VALUE_DRAW && pos.upcoming_repetition(ply)) {
        alpha = draw_value();
        if (alpha >= beta) return alpha;
    }

    bool in_chk = pos.in_check();
    Value stand_pat = VALUE_NONE, static_eval = VALUE_NONE;
    const bool pv_node = (beta - alpha > 1);
    const Value orig_alpha = alpha;

    // Transposition table probe. Quiescence entries are stored with depth 0.
    Key key = pos.key();
    bool tt_hit = false;
    TTEntry* tte = engine->tt_.probe(key, tt_hit);
    Move tt_move = tt_hit ? tte->move() : MOVE_NONE;
    if (tt_hit && !pv_node && tte->depth() >= 0) {
        Value tv = TranspositionTable::value_from_tt(tte->value(), ply);
        Bound b = tte->bound();
        if (tv != VALUE_NONE && (b == BOUND_EXACT || (b == BOUND_LOWER && tv >= beta) || (b == BOUND_UPPER && tv <= alpha)))
            return tv;
    }

    Value raw_eval = VALUE_NONE;
    if (!in_chk) {
        raw_eval = (tt_hit && tte->eval() != VALUE_NONE)
                 ? tte->eval()
                 : evaluate();
        static_eval = stand_pat = corrected_eval(raw_eval, ply);
        // Tune::QsTtEval: a TT score that could not cut off is still a better estimate if its bound points the right way
        if (Tune::QsTtEval && !independent && tt_hit) {
            const Value tv = TranspositionTable::value_from_tt(tte->value(), ply);
            if (tv != VALUE_NONE && std::abs(tv) < VALUE_MATE_IN_MAX_PLY
                && (tte->bound() & (tv > stand_pat ? BOUND_LOWER : BOUND_UPPER)))
                stand_pat = tv;
        }
        if (stand_pat >= beta) {
            // Tune::QsBlend: the static eval is only an estimate, so return a value closer to beta
            if (Tune::QsBlend && !independent && std::abs(stand_pat) < VALUE_MATE_IN_MAX_PLY
                && std::abs(beta) < VALUE_MATE_IN_MAX_PLY)
                stand_pat = Value((int(stand_pat) + int(beta)) / 2);
            if (!tt_hit) tte->save(key, TranspositionTable::value_to_tt(stand_pat, ply), raw_eval,
                                   BOUND_LOWER, 0, MOVE_NONE, engine->tt_.generation());
            return stand_pat;
        }
        if (stand_pat > alpha) alpha = stand_pat;
    }

    MoveList ml;
    MoveGen::generate_legal(pos, ml, !in_chk);
    if (ml.empty()) {
        return in_chk ? mated_in(ply) : stand_pat;
    }

    // order the moves by MVV-LVA and SEE
    int scores[MAX_MOVES];
    Bitboard q_threats = 0;          // for Tune::ThreatHist, computed only when a quiet evasion needs it
    bool q_threats_known = false;
    for (int i = 0; i < ml.size(); ++i) {
        Move m = ml[i];
        if (m == tt_move) {
            scores[i] = 1'000'000;
        } else if (pos.is_capture(m) || m.type_of() == PROMOTION) {
            PieceType victim = (m.type_of() == EN_PASSANT) ? PAWN : type_of(pos.piece_on(m.to_sq()));
            PieceType attacker = type_of(pos.piece_on(m.from_sq()));
            scores[i] = MVV_LVA[victim][attacker] * 16 + (m.type_of() == PROMOTION ? 800 * 16 : 0)
                      + capture_history[pos.piece_on(m.from_sq())][m.to_sq()][victim] / 8;
        } else {
            if (Tune::ThreatHist && !independent && !q_threats_known) {
                q_threats = enemy_attacks(pos);
                q_threats_known = true;
            }
            scores[i] = hist(pos.side_to_move(), q_threats, m);
        }
    }

    Value best_val = in_chk ? -VALUE_INFINITE : stand_pat;
    Move q_best = MOVE_NONE;
    StateInfo st;
    const bool q_evade = Tune::QsEvade && !independent;
    const int  q_limit = independent ? 0 : Tune::QsCount;   // Tune::QsCount, 0 = no limit
    int q_searched = 0;

    for (int i = 0; i < ml.size(); ++i) {
        const int best_idx = best_score_index(scores, i, ml.size());
        std::swap(ml.moves[i], ml.moves[best_idx]);
        std::swap(scores[i], scores[best_idx]);

        Move m = ml[i];

        if (!in_chk) {
            // delta pruning
            PieceType victim = (m.type_of() == EN_PASSANT) ? PAWN : type_of(pos.piece_on(m.to_sq()));
            int delta = PIECE_VALUES[victim] + (m.type_of() == PROMOTION ? 800 : 0) + mg.QsDeltaMargin;
            if (static_eval + delta < alpha) continue;

            // skip losing captures
            if (!pos.see_ge(m, 0)) continue;

            // Tune::QsCount: the best captures have been tried, so of the others only recaptures, promotions and
            // checks are of interest
            if (q_limit && q_searched >= q_limit && best_val > VALUE_MATED_IN_MAX_PLY && m.type_of() != PROMOTION
                && !(ply > 0 && ss[ply - 1].current_move.is_ok() && m.to_sq() == ss[ply - 1].current_move.to_sq())
                && !pos.gives_check(m))
                continue;
        } else if (q_evade && best_val > VALUE_MATED_IN_MAX_PLY && !pos.is_capture_or_promo(m)) {
            continue;   // Tune::QsEvade: one evasion avoids the mate, so only captures are still of interest
        }

        if (q_limit) ss[ply].current_move = m;   // the next ply looks for recaptures
        q_searched++;
        engine->tt_.prefetch(pos.key_after(m));
        pos.do_move(m, st);
        if (use_nnue_acc) acc_stack.push(pos, st.dirty_piece);

        Value val = -qsearch(-beta, -alpha, ply + 1);

        if (use_nnue_acc) acc_stack.pop();
        pos.undo_move(m);

        if (engine->is_stopped()) return VALUE_ZERO;

        if (val > best_val) {
            best_val = val;
            if (val > alpha) {
                alpha = val;
                q_best = m;
                if (alpha >= beta) break;
            }
        }
    }

    if (Tune::QsBlend == 2 && !independent && best_val >= beta && std::abs(best_val) < VALUE_MATE_IN_MAX_PLY
        && std::abs(beta) < VALUE_MATE_IN_MAX_PLY)
        best_val = Value((int(best_val) + int(beta)) / 2);

    Bound b = (best_val >= beta) ? BOUND_LOWER : (pv_node && best_val > orig_alpha) ? BOUND_EXACT : BOUND_UPPER;
    tte->save(key, TranspositionTable::value_to_tt(best_val, ply), raw_eval, b, 0, q_best,
              engine->tt_.generation(), pv_node || (tt_hit && tte->is_pv()));
    return best_val;
}

Value Engine::Worker::alphabeta(Depth depth, Value alpha, Value beta, int ply, bool cut_node, PVLine& pv) {
    pv.clear();
    if (ply > seldepth) seldepth = ply;

    bool root_node = (ply == 0);
    bool pv_node   = (beta - alpha > 1);
    bool in_chk    = pos.in_check();

    // One of the moves here repeats a position of the current line, so this side can force at least a draw.
    if (Tune::UpcomingRep && !root_node && alpha < VALUE_DRAW && pos.upcoming_repetition(ply)) {
        alpha = draw_value();
        if (alpha >= beta) return alpha;
    }

    if (depth <= 0)
        return qsearch(alpha, beta, ply);

    nodes++;
    if (limits) engine->check_time(*this, *limits);
    if (engine->is_stopped()) return VALUE_ZERO;

    if (!root_node) {
        if (pos.is_draw(ply)) return draw_value();
        if (ply >= MAX_PLY - 1)
            return evaluate();

        // mate distance pruning
        alpha = std::max(alpha, mated_in(ply));
        beta  = std::min(beta,  mate_in(ply + 1));
        if (alpha >= beta) return alpha;

        if (Value kv; !ss[ply].excluded_move.is_ok() && kbnk_value(pos, ply, draw_value(), kv)) return kv;
    }

    SearchStack* st_cur = &ss[ply];
    Move excluded = st_cur->excluded_move;
    Key key = pos.key();
    st_cur->threats = Tune::ThreatHist && !independent ? enemy_attacks(pos) : 0;
    ss[ply + 2].cutoffs = 0;
    if (Tune::CutCnt == 2) ss[ply + 1].cutoffs = 0;
    if (Tune::KillClear && !independent) ss[ply + 2].killers[0] = ss[ply + 2].killers[1] = MOVE_NONE;

    // 1. Transposition table probe
    bool tt_hit = false;
    TTEntry* tte = excluded.is_ok() ? nullptr : engine->tt_.probe(key, tt_hit);
    Move tt_move = tt_hit ? tte->move() : MOVE_NONE;
    // a further MultiPV line: the TT move belongs to line 1 and is excluded here
    if (root_node && root_hint.is_ok()) tt_move = root_hint;
    Value tt_val = tt_hit ? TranspositionTable::value_from_tt(tte->value(), ply) : VALUE_NONE;
    Depth tt_depth = tt_hit ? tte->depth() : -1;
    Bound tt_bound = tt_hit ? tte->bound() : BOUND_NONE;
    // True if the node is on a principal variation now or was when this position was stored. The singular extension
    // search keeps the flag of the node it belongs to. Always stored in the TT, but used for reductions only with
    // Tune::TtPv.
    if (!excluded.is_ok()) st_cur->tt_pv = pv_node || (tt_hit && tte->is_pv());

    if (!pv_node && tt_hit && !excluded.is_ok() && tt_depth >= depth
        && (!Tune::TtRule50 || pos.rule50_count() < 90)) {
        if ((tt_bound == BOUND_EXACT)
            || (tt_bound == BOUND_LOWER && tt_val >= beta)
            || (tt_bound == BOUND_UPPER && tt_val <= alpha)) {
            // Tune::TtCutHist: the quiet TT move refutes this node again, so reward it in the history
            if (Tune::TtCutHist && tt_val >= beta && tt_move.is_ok() && pos.is_pseudo_legal(tt_move)
                && !pos.is_capture_or_promo(tt_move)) {
                const int bonus = hist_bonus(depth) / 2;
                update_history(pos.side_to_move(), st_cur->threats, tt_move, bonus);
                update_cont_history(ply, pos.piece_on(tt_move.from_sq()), tt_move.to_sq(), bonus);
            }
            return tt_val;
        }
    }

    // 2. Syzygy probe, only right after a capture or pawn move (rule50 == 0). The WDL value is exact for a fresh
    //    fifty-move counter, and probing is cheap enough at that point.
    if (!root_node && !excluded.is_ok() && tb_probe_in_search && engine->options_.use_syzygy
        && pos.rule50_count() == 0
        && pos.piece_count() <= Syzygy::global_tb().max_cardinality()) {
        auto wdl = Syzygy::global_tb().probe_wdl(pos);
        if (wdl != Syzygy::TB_FAILED) {
            tb_hits++;
            // cursed wins and blessed losses are draws under the 50-move rule and score +-1
            Value tb_val = (wdl == Syzygy::TB_WIN)  ? (VALUE_TB_WIN - ply)
                         : (wdl == Syzygy::TB_LOSS) ? (VALUE_TB_LOSS + ply)
                         : Value(VALUE_DRAW + int(wdl));
            Bound tb_bound = (wdl == Syzygy::TB_WIN)  ? BOUND_LOWER
                           : (wdl == Syzygy::TB_LOSS) ? BOUND_UPPER
                           : BOUND_EXACT;
            if (tb_bound == BOUND_EXACT
                || (tb_bound == BOUND_LOWER && tb_val >= beta)
                || (tb_bound == BOUND_UPPER && tb_val <= alpha)) {
                if (tte) tte->save(key, TranspositionTable::value_to_tt(tb_val, ply),
                                   VALUE_NONE, tb_bound, std::min(depth + 4, MAX_PLY - 1),
                                   MOVE_NONE, engine->tt_.generation());
                return tb_val;
            }
        }
    }

    // 3. Static evaluation
    Value raw_eval = VALUE_NONE, static_eval = VALUE_NONE;
    if (!in_chk) {
        raw_eval = (tt_hit && tte->eval() != VALUE_NONE)
                 ? tte->eval()
                 : evaluate();
        static_eval = corrected_eval(raw_eval, ply);
    }
    st_cur->static_eval = static_eval;
    bool improving = (!in_chk && ply >= 2 && ss[ply - 2].static_eval != VALUE_NONE
                      && static_eval > ss[ply - 2].static_eval);
    if (Tune::Improving4 && !in_chk && ply >= 4 && ss[ply - 2].static_eval == VALUE_NONE
        && ss[ply - 4].static_eval != VALUE_NONE)
        improving = static_eval > ss[ply - 4].static_eval;

    // Tune::EvalHist: the opponent's last move was quiet and both static evals are known. The move gets a history
    // bonus if the eval went up for the side that played it, and a malus otherwise.
    if (Tune::EvalHist && !in_chk && ply >= 1 && !excluded.is_ok() && ss[ply - 1].static_eval != VALUE_NONE
        && ss[ply - 1].current_move.is_ok() && ss[ply - 1].moved_piece != NO_PIECE
        && pos.state()->captured_piece == NO_PIECE) {
        const Move pm = ss[ply - 1].current_move;
        if (pm.type_of() != PROMOTION) {
            // > 0: the move helped the side that played it
            const int diff = -(int(ss[ply - 1].static_eval) + int(static_eval));
            const int bonus = std::clamp(diff * 10, -1600, 1600);
            update_history(~pos.side_to_move(), ss[ply - 1].threats, pm, bonus);
        }
    }

    // The eval used for pruning. With Tune::TtEval, a TT score whose bound points the right way is a better estimate.
    Value eval = static_eval;
    if (Tune::TtEval && !in_chk && tt_hit && tt_val != VALUE_NONE && std::abs(tt_val) < VALUE_MATE_IN_MAX_PLY
        && (tt_bound & (tt_val > static_eval ? BOUND_LOWER : BOUND_UPPER)))
        eval = tt_val;

    // 4. Reverse futility pruning (static null move pruning)
    if (!pv_node && !in_chk && !excluded.is_ok() && depth <= Tune::RfpDepth
        && std::abs(beta) < VALUE_MATE_IN_MAX_PLY) {
        int rfp_margin = (depth - (improving ? 1 : 0)) * mg.RfpMargin;
        // Tune::OppWorse: the eval has gone up for this side with the opponent's last move
        if (Tune::OppWorse && !independent && ply >= 1 && ss[ply - 1].static_eval != VALUE_NONE
            && static_eval > -ss[ply - 1].static_eval)
            rfp_margin = std::max(0, rfp_margin - mg.RfpMargin * Tune::OppWorse / 100);
        if (eval - rfp_margin >= beta)
            return Tune::RfpBlend ? Value((int(eval) + int(beta)) / 2) : eval;
    }

    // 5. Razoring
    const bool razor_skip = Tune::RazorTtQuiet && !independent && tt_move.is_ok() && !pos.is_capture_or_promo(tt_move);
    if (!razor_skip && !pv_node && !in_chk && !excluded.is_ok() && depth <= Tune::RazorDepth
        && (independent || std::abs(alpha) < Tune::RazorMax) && eval + mg.RazorBase + mg.RazorMult * depth < alpha) {
        Value qval = qsearch(alpha, beta, ply);
        if (qval <= alpha) return qval;
    }

    // 6. Null move pruning
    // Tune::NmpTtCap: the TT move takes a piece and its score is no upper bound, so it is searched instead of a null move
    const bool tt_wins_piece = Tune::NmpTtCap && !independent && tt_move.is_ok() && (tt_bound & BOUND_LOWER)
                            && pos.is_capture(tt_move) && type_of(pos.piece_on(tt_move.to_sq())) >= KNIGHT;
    if (!pv_node && !in_chk && !excluded.is_ok() && depth >= Tune::NmpMinDepth
        && eval >= beta && (!Tune::NmpStatic || independent || static_eval >= beta + Tune::NmpStatic - 10 * depth)
        && pos.has_non_pawn_material(pos.side_to_move())
        && (ply == 0 || ss[ply - 1].current_move != MOVE_NULL) && ply != nmp_verify_ply && !tt_wins_piece) {
        int R = Tune::NmpBase + depth / Tune::NmpDepthDiv + std::min((eval - beta) / mg.NmpEvalDiv, 3);
        StateInfo null_st;
        st_cur->current_move = MOVE_NULL;
        st_cur->moved_piece = NO_PIECE;
        pos.do_null_move(null_st);
        engine->tt_.prefetch(pos.key());
        if (use_nnue_acc) acc_stack.push(pos, null_st.dirty_piece);

        PVLine null_pv;
        Value null_val = -alphabeta(depth - R, -beta, -beta + 1, ply + 1, !cut_node, null_pv);

        if (use_nnue_acc) acc_stack.pop();
        pos.undo_null_move();

        if (engine->is_stopped()) return VALUE_ZERO;
        if (null_val >= beta) {
            if (null_val >= VALUE_MATE_IN_MAX_PLY) null_val = beta;
            // at high depths a verification search guards against zugzwang
            if (depth >= 10) {
                PVLine ver_pv;
                const int outer = nmp_verify_ply;
                if (Tune::NmpGuard) nmp_verify_ply = ply;
                Value ver_val = alphabeta(depth - R, beta - 1, beta, ply, false, ver_pv);
                nmp_verify_ply = outer;
                if (ver_val >= beta) return null_val;
            } else {
                return null_val;
            }
        }
    }

    // 6b. ProbCut: a good capture whose shallow search beats beta by a wide margin will very likely beat it at full
    //     depth too.
    if (Tune::ProbCut) {
        const Value pc_beta = Value(std::min(int(beta) + mg.ProbCutMargin - (improving ? 50 : 0), int(VALUE_MATE_IN_MAX_PLY) - 1));
        if (!pv_node && !in_chk && !excluded.is_ok() && depth >= 5
            && std::abs(beta) < VALUE_MATE_IN_MAX_PLY
            && !(tt_hit && tt_depth >= depth - 3 && tt_val != VALUE_NONE && tt_val < pc_beta)
            // Tune::ProbCutGuard: the TT score, or the static eval without one, must make the cutoff likely
            && (!Tune::ProbCutGuard || independent || (tt_val != VALUE_NONE ? tt_val >= pc_beta : eval >= beta))) {
            MoveList caps;
            MoveGen::generate_legal(pos, caps, true);
            StateInfo pc_st;
            for (int i = 0; i < caps.size(); ++i) {
                Move m = caps[i];
                if (!pos.is_capture_or_promo(m)) continue;
                if (!pos.see_ge(m, int(pc_beta) - int(static_eval))) continue;
                st_cur->current_move = m;
                st_cur->moved_piece = pos.piece_on(m.from_sq());
                engine->tt_.prefetch(pos.key_after(m));
                pos.do_move(m, pc_st);
                if (use_nnue_acc) acc_stack.push(pos, pc_st.dirty_piece);
                Value v = -qsearch(-pc_beta, -pc_beta + 1, ply + 1);
                if (v >= pc_beta) {
                    PVLine pc_pv;
                    v = -alphabeta(depth - 4, -pc_beta, -pc_beta + 1, ply + 1, !cut_node, pc_pv);
                }
                if (use_nnue_acc) acc_stack.pop();
                pos.undo_move(m);
                if (engine->is_stopped()) return VALUE_ZERO;
                if (v >= pc_beta) {
                    if (tte) tte->save(key, TranspositionTable::value_to_tt(v, ply), raw_eval,
                                       BOUND_LOWER, depth - 3, m, engine->tt_.generation(), st_cur->tt_pv);
                    return v;
                }
            }
        }
    }

    // 7. Internal iterative reduction: without a TT move the move order of this node is poor, so it is searched one
    //    ply shallower instead of running a separate search for a first move.
    //    Tune::IirTt: the same when the TT move comes from a much shallower search.
    const bool tt_shallow = Tune::IirTt && !independent && tt_hit && tt_depth < depth - Tune::IirTt;
    if ((pv_node || cut_node) && depth >= Tune::IirDepth && (!tt_move.is_ok() || tt_shallow) && !excluded.is_ok())
        depth--;

    // 7b. Tune::SmallPc: a slightly shallower search has already found a score far above beta
    if (Tune::SmallPc && !independent && !pv_node && !excluded.is_ok() && tt_hit && (tt_bound & BOUND_LOWER)
        && tt_depth >= depth - 4 && tt_val != VALUE_NONE && tt_val >= beta + Tune::SmallPcMargin
        && std::abs(tt_val) < VALUE_MATE_IN_MAX_PLY && std::abs(beta) < VALUE_MATE_IN_MAX_PLY)
        return Value(int(beta) + Tune::SmallPcMargin);

    // 8. Move generation and scoring
    Move prev_move = (ply > 0) ? ss[ply - 1].current_move : MOVE_NONE;
    Piece prev_piece = (prev_move.is_ok()) ? pos.piece_on(prev_move.to_sq()) : NO_PIECE;
    const bool tt_cap = tt_move.is_ok() && pos.is_capture_or_promo(tt_move);

    const ContRows cont = cont_rows(ply);
    MoveList ml;
    int scores[MAX_MOVES];
    // Quiet moves get their scores only when the TT move and the good captures did not cut off, which saves time
    bool quiets_scored = false;
    const auto score_first = [&](int i) {
        const bool now = ml[i] == tt_move || pos.is_capture_or_promo(ml[i]);
        scores[i] = now ? score_move(ml[i], tt_move, st_cur, prev_move, prev_piece, cont) : UNSCORED;
    };
    // Tune::TtMoveFirst: search a legal TT move before generating the other moves
    bool deferred = Tune::TtMoveFirst && !independent && !root_node && tt_move.is_ok() && tt_move != excluded
                 && pos.is_pseudo_legal(tt_move) && pos.is_legal(tt_move);
    if (deferred) {
        ml.push(tt_move);
        scores[0] = 2'000'000;
    } else {
        MoveGen::generate_legal(pos, ml);
        if (ml.empty()) {
            return in_chk ? mated_in(ply) : VALUE_DRAW;
        }
        for (int i = 0; i < ml.size(); ++i) score_first(i);
    }

    const CheckInfo ci = pos.check_info();
    Move quiets_searched[MAX_MOVES];
    int quiet_count = 0;
    Move captures_searched[MAX_MOVES];
    int capture_count = 0;

    Value best_val = -VALUE_INFINITE;
    Move  best_move = MOVE_NONE;
    Value orig_alpha = alpha;
    int   moves_searched = 0;
    int   moves_seen = 0;   // with the pruned ones
    const bool count_all = Tune::CountAll && !independent;
    const bool prune_node = !pv_node || (Tune::PvPrune && !independent);   // moves may be pruned here
    StateInfo st;

    for (int i = 0; ; ++i) {
        if (deferred && i == 1) {   // the TT move did not cut off, so now the other moves are needed
            deferred = false;
            MoveList rest;
            MoveGen::generate_legal(pos, rest);
            for (Move rm : rest)
                if (rm != tt_move) {
                    ml.push(rm);
                    score_first(ml.size() - 1);
                }
        }
        if (i >= ml.size()) break;
        // selection sort, one step per move
        int best_idx = best_score_index(scores, i, ml.size());
        // Whether a capture loses material is only computed when its turn comes. A losing one goes behind the quiet
        // moves, and the next best move is taken. The order is that of testing all captures beforehand.
        while (scores[best_idx] > GOOD_CAPTURE - CAPTURE_SPAN && ml[best_idx] != tt_move && !pos.see_ge(ml[best_idx], 0)) {
            scores[best_idx] += BAD_CAPTURE - GOOD_CAPTURE;
            best_idx = best_score_index(scores, i, ml.size());
        }
        if (!quiets_scored && scores[best_idx] <= GOOD_CAPTURE - CAPTURE_SPAN) {
            quiets_scored = true;
            if (Tune::LesserOrder && !independent) set_lesser_attacks();
            for (int j = i; j < ml.size(); ++j)
                if (scores[j] == UNSCORED) scores[j] = score_move(ml[j], tt_move, st_cur, prev_move, prev_piece, cont);
            best_idx = best_score_index(scores, i, ml.size());
        }
        std::swap(ml.moves[i], ml.moves[best_idx]);
        std::swap(scores[i], scores[best_idx]);

        Move m = ml[i];
        if (m == excluded) continue;
        if (root_node && !root_excluded.empty()
            && std::find(root_excluded.begin(), root_excluded.end(), m) != root_excluded.end())
            continue;
        if (root_node && !root_allowed.empty()
            && std::find(root_allowed.begin(), root_allowed.end(), m) == root_allowed.end())
            continue;

        bool is_cap = pos.is_capture_or_promo(m);
        bool gives_chk = pos.gives_check(m, ci);
        // how late the move comes, for pruning and reductions (Tune::CountAll)
        const int move_no = count_all ? moves_seen : moves_searched;
        moves_seen++;

        // Tune::FutBest: the skipped move may reach `fut` by the estimate of the pruning, but not alpha
        const auto futile = [&](int fut) {
            if (Tune::FutBest && !independent && fut > best_val && std::abs(fut) < VALUE_MATE_IN_MAX_PLY)
                best_val = Value(fut);
        };

        // 9. Pruning of quiet and losing moves at shallow depths
        if (!root_node && best_val > VALUE_MATED_IN_MAX_PLY) {
            // late move pruning
            if (prune_node && !in_chk && !is_cap && !gives_chk
                && (depth <= Tune::LmpDepth || (Tune::LmpDeep && !independent))) {
                int lmp_limit = (Tune::LmpBase + depth * depth) / (improving ? 1 : 2);
                if (move_no >= lmp_limit) {
                    // the same holds for every quiet move left, so they are taken out in one go
                    int n = i + 1;
                    for (int j = n; j < ml.size(); ++j)
                        if (pos.is_capture_or_promo(ml[j]) || pos.gives_check(ml[j], ci)) {
                            ml.moves[n] = ml.moves[j];
                            scores[n++] = scores[j];
                        }
                    moves_seen += ml.size() - n;
                    ml.count = n;
                    continue;
                }
            }

            // history pruning (Tune::HistPrune)
            if (Tune::HistPrune && prune_node && !in_chk && !is_cap && !gives_chk && depth <= 4 && moves_searched > 0) {
                int h = hist(pos.side_to_move(), st_cur->threats, m)
                      + cont.score(pos.piece_on(m.from_sq()), m.to_sq());
                if (h < -Tune::HistPruneMult * depth) continue;
            }

            // Futility pruning. With Tune::FutHist a move with good history gets a larger margin and a bad one a
            // smaller.
            if (prune_node && !in_chk && !is_cap && !gives_chk && depth <= Tune::FutDepth) {
                int futility_margin = mg.FutMult * depth + mg.FutBase;
                if (Tune::FutHist)
                    futility_margin += (hist(pos.side_to_move(), st_cur->threats, m)
                                        + cont.score(pos.piece_on(m.from_sq()), m.to_sq())) / Tune::FutHistDiv;
                if (eval + futility_margin <= alpha) { futile(eval + futility_margin); continue; }
            }

            // the same two prunings by the depth left after the reduction (Tune::LdPrune)
            if (Tune::LdPrune && !independent && prune_node && !in_chk && !is_cap && !gives_chk && moves_searched > 0) {
                const int h = hist(pos.side_to_move(), st_cur->threats, m)
                            + cont.score(pos.piece_on(m.from_sq()), m.to_sq());
                const int ld = std::max(0, depth - 1 + h / mg.LmrHistDiv
                                           - lmr_table[std::min(depth, MAX_PLY - 1)][std::min(move_no, MAX_MOVES - 1)]);
                const int fut = eval + mg.LdFutBase + mg.LdFutMult * ld;
                if (ld <= 7 && depth <= 12 && fut <= alpha) { futile(fut); continue; }
                if (depth <= 12 && !pos.see_ge(m, -mg.QuietSeeMult * ld * ld)) continue;
            }

            // Futility pruning of captures (Tune::CapFut)
            if (Tune::CapFut && !independent && prune_node && !in_chk && !gives_chk && moves_searched > 0
                && m.type_of() != PROMOTION && pos.is_capture(m)) {
                const PieceType victim = m.type_of() == EN_PASSANT ? PAWN : type_of(pos.piece_on(m.to_sq()));
                const int h = capture_history[pos.piece_on(m.from_sq())][m.to_sq()][victim];
                const int ld = std::max(0, depth + h / 6000
                                           - lmr_table[std::min(depth, MAX_PLY - 1)][std::min(move_no, MAX_MOVES - 1)]);
                if (ld <= 7 && eval + Tune::CapFutBase + Tune::CapFutMult * ld + PIECE_VALUES[victim] + h / 32 <= alpha)
                    continue;
            }

            // bad captures
            if (prune_node && depth <= Tune::SeeCapDepth && is_cap && !pos.see_ge(m, -mg.SeeCapMargin * depth))
                continue;

            // quiet moves that hang the moved piece (Tune::QuietSee)
            if (Tune::QuietSee && prune_node && !in_chk && !is_cap && !gives_chk && depth <= 6
                && !pos.see_ge(m, -mg.QuietSeeMult * depth * depth))
                continue;
        }

        // 10. Singular extensions
        int extension = 0;
        if (!root_node && depth >= Tune::SingDepth && m == tt_move && !excluded.is_ok()
            && std::abs(tt_val) < VALUE_MATE_IN_MAX_PLY
            && (tt_bound & BOUND_LOWER) && tt_depth >= depth - 3) {
            // Tune::SingTtPv: a position that was on a PV asks for more
            const bool was_pv = Tune::SingTtPv && !independent && st_cur->tt_pv && !pv_node;
            Value singular_beta = tt_val - Tune::SingMargin * depth * (was_pv ? 2 : 1);
            Depth singular_depth = (depth - 1) / 2;
            st_cur->excluded_move = m;
            PVLine sing_pv;
            Value sing_val = alphabeta(singular_depth, singular_beta - 1, singular_beta, ply, cut_node, sing_pv);
            st_cur->excluded_move = MOVE_NONE;
            if (sing_val < singular_beta) {
                extension = 1;
                // Tune::SingExt2: the move is far better than every alternative, so extend twice
                // (Tune::SingPv: in a PV node by a larger margin)
                const int more = !pv_node ? 20 : Tune::SingPv && !independent ? Tune::SingPv : VALUE_INFINITE;
                if (Tune::SingExt2 && sing_val < singular_beta - more && st_cur->double_exts < 6)
                    extension = 2;
                if (Tune::SingTriple && !independent && extension == 2 && !is_cap
                    && sing_val < singular_beta - Tune::SingTripleMargin)
                    extension = 3;
            } else if (Tune::SingExt2) {
                if (engine->is_stopped()) return VALUE_ZERO;
                if (singular_beta >= beta) return singular_beta;     // multi-cut
                if (tt_val >= beta || cut_node) extension = -1;       // negative extension
            }
        }
        ss[ply + 1].double_exts = st_cur->double_exts + (extension >= 2 ? 1 : 0);

        st_cur->current_move = m;
        st_cur->moved_piece = pos.piece_on(m.from_sq());
        // must be read before the pawn key changes
        const int pawn_h = (Tune::PawnHist && !independent && !is_cap) ? pawn_hist(st_cur->moved_piece, m.to_sq()) : 0;
        engine->tt_.prefetch(pos.key_after(m));
        pos.do_move(m, st);
        if (use_nnue_acc) acc_stack.push(pos, st.dirty_piece);

        Depth new_depth = depth - 1 + extension;
        Value val = VALUE_ZERO;
        PVLine child_pv;
        const uint64_t nodes_before = nodes;

        // 11. Late move reductions and principal variation search
        if (moves_searched == 0) {
            const bool first_cut = Tune::CutFirst && !pv_node && !cut_node && !independent;
            // the first child of a node expected to fail low is expected to fail high, and the other way round
            val = -alphabeta(new_depth, -beta, -alpha, ply + 1, first_cut, child_pv);
        } else {
            int R = 0;
            const bool checks = in_chk || gives_chk;
            const bool drop = Tune::LmrDrop && !independent;   // reductions may end in the quiescence search
            const Depth lmr_min = drop ? 2 : 3;
            const int   max_red = std::max(0, drop ? new_depth : new_depth - 1);
            if (depth >= lmr_min && move_no >= 2 && !is_cap && (!checks || (Tune::LmrChecks && !independent))) {
                R = lmr_table[std::min(depth, MAX_PLY - 1)][std::min(move_no, MAX_MOVES - 1)];
                if (pv_node) R--;
                if (cut_node) R++;   // the node is expected to fail high, so late quiet moves rarely matter
                if (Tune::LmrCutNoTt && !independent && cut_node && !tt_move.is_ok()) R += Tune::LmrCutNoTt;
                if (improving) R--;
                if (checks) R--;
                if (m == st_cur->killers[0] || m == st_cur->killers[1]) R--;
                if (Tune::LmrTtCap && tt_cap) R++;
                if (Tune::CutCnt && !independent && ss[ply + 1].cutoffs > 2) R++;
                // A large correction means that the static eval, which the pruning relies on, is unreliable here.
                if (Tune::CorrLmr && !independent && !in_chk
                    && std::abs(int(static_eval) - int(raw_eval)) >= Tune::CorrLmrMin) R--;
                // This position was on a PV once, and its moves deserve a closer look. TtPv=2 applies it only in
                // non-PV nodes, because PV nodes are already reduced less above.
                if (Tune::TtPv && st_cur->tt_pv && (Tune::TtPv == 1 || !pv_node)) R--;
                // the move has been played on pos, so the mover is ~side_to_move and its piece stands on to_sq
                int h = hist(~pos.side_to_move(), st_cur->threats, m)
                      + cont.score(pos.piece_on(m.to_sq()), m.to_sq());
                h += pawn_h;
                R -= h / mg.LmrHistDiv;
                R = std::clamp(R, 0, max_red);
            } else if (Tune::CapLmr && depth >= lmr_min && move_no >= 3 && is_cap && !in_chk && !gives_chk && !pv_node) {
                // late captures (Tune::CapLmr): reduced a little, and less with good history
                R = lmr_table[std::min(depth, MAX_PLY - 1)][std::min(move_no, MAX_MOVES - 1)] - 1;
                PieceType victim = (m.type_of() == EN_PASSANT || st.captured_piece == NO_PIECE)
                                 ? PAWN : type_of(st.captured_piece);
                R -= capture_history[pos.piece_on(m.to_sq())][m.to_sq()][victim] / 6000;
                R = std::clamp(R, 0, max_red);
            }

            // zero-window search
            val = -alphabeta(new_depth - R, -alpha - 1, -alpha, ply + 1, true, child_pv);

            // The reduced search beat alpha: search again at full depth, or with Tune::LmrDeeper one ply more or
            // less.
            if (val > alpha && R > 0) {
                Depth re_depth = new_depth;
                if (Tune::LmrDeeper) {
                    if (val > best_val + 40 + 2 * new_depth) re_depth++;
                    else if (val < best_val + 8) re_depth--;
                }
                val = -alphabeta(re_depth, -alpha - 1, -alpha, ply + 1, !cut_node, child_pv);
                if (Tune::LmrDeeper && re_depth < new_depth && val > alpha)
                    val = -alphabeta(new_depth, -alpha - 1, -alpha, ply + 1, !cut_node, child_pv);
                // Tune::LmrCont: the full depth has confirmed or refuted the reduced search, so the move order learns
                // from it
                if (Tune::LmrCont && !independent && !is_cap && !engine->is_stopped()) {
                    const int bonus = hist_bonus(depth) / 2;
                    update_cont_history(ply, st_cur->moved_piece, m.to_sq(), val > alpha ? bonus : -bonus);
                }
            }

            // the zero-window search landed inside the PV window: search again with the full window
            if (val > alpha && val < beta)
                val = -alphabeta(new_depth, -beta, -alpha, ply + 1, false, child_pv);
        }

        if (use_nnue_acc) acc_stack.pop();
        pos.undo_move(m);
        if (root_node) root_move_nodes[m.from_sq() * 64 + m.to_sq()] += nodes - nodes_before;

        if (engine->is_stopped()) return VALUE_ZERO;

        moves_searched++;
        if (!is_cap && quiet_count < MAX_MOVES)
            quiets_searched[quiet_count++] = m;
        else if (is_cap && capture_count < MAX_MOVES)
            captures_searched[capture_count++] = m;

        if (val > best_val) {
            best_val = val;
            best_move = m;

            if (val > alpha) {
                alpha = val;
                if (pv_node) pv.update(m, child_pv);
                if (root_node) root_raise = val;

                if (alpha >= beta) {
                    st_cur->cutoffs++;
                    // beta cutoff: update killers, countermove and history
                    if (!is_cap) {
                        if (st_cur->killers[0] != m) {
                            st_cur->killers[1] = st_cur->killers[0];
                            st_cur->killers[0] = m;
                        }
                        if (prev_move.is_ok() && prev_piece != NO_PIECE)
                            countermoves[prev_piece][prev_move.to_sq()] = m;

                        int bonus = hist_bonus(depth);
                        update_history(pos.side_to_move(), st_cur->threats, m, bonus);
                        update_cont_history(ply, pos.piece_on(m.from_sq()), m.to_sq(), bonus);
                        if (Tune::PawnHist && !independent) update_pawn_hist(pos.piece_on(m.from_sq()), m.to_sq(), bonus);
                        if (Tune::LowPlyHist) update_low_ply(ply, m, bonus);
                        // Tune::HistMalus: how much the quiet moves tried before it lose
                        const int malus = independent ? bonus : bonus * Tune::HistMalus / 100;
                        for (int q = 0; q < quiet_count - 1; ++q) {
                            if (Tune::LowPlyHist) update_low_ply(ply, quiets_searched[q], -malus);
                            update_history(pos.side_to_move(), st_cur->threats, quiets_searched[q], -malus);
                            update_cont_history(ply, pos.piece_on(quiets_searched[q].from_sq()),
                                                quiets_searched[q].to_sq(), -malus);
                            if (Tune::PawnHist && !independent)
                                update_pawn_hist(pos.piece_on(quiets_searched[q].from_sq()), quiets_searched[q].to_sq(), -malus);
                        }
                    } else {
                        int cbonus = hist_bonus(depth);
                        PieceType victim = (m.type_of() == EN_PASSANT) ? PAWN : type_of(pos.piece_on(m.to_sq()));
                        update_capture_history(pos.piece_on(m.from_sq()), m.to_sq(), victim, cbonus);
                    }
                    // the captures tried before the cutoff move failed, so they get a malus
                    {
                        int malus = hist_bonus(depth);
                        int n = is_cap ? capture_count - 1 : capture_count;
                        for (int c = 0; c < n; ++c) {
                            Move cm = captures_searched[c];
                            PieceType v = (cm.type_of() == EN_PASSANT) ? PAWN : type_of(pos.piece_on(cm.to_sq()));
                            update_capture_history(pos.piece_on(cm.from_sq()), cm.to_sq(), v, -malus);
                        }
                    }
                    break;
                }
                // Tune::AlphaRed: with a good move found, the others are less likely to be better
                if (Tune::AlphaRed && !independent && depth >= 3 && depth <= 13 && std::abs(val) < VALUE_MATE_IN_MAX_PLY)
                    depth -= Tune::AlphaRed;
            }
        }
    }

    // all root moves are excluded: MultiPV asked for more lines than there are legal moves
    if (root_node && moves_searched == 0 && !root_excluded.empty())
        return -VALUE_INFINITE;

    // Tune::FhBlend: a fail high far from the leaves is more reliable than one near them
    if (Tune::FhBlend && !pv_node && !excluded.is_ok() && best_val >= beta && depth > 0
        && std::abs(best_val) < VALUE_MATE_IN_MAX_PLY && std::abs(beta) < VALUE_MATE_IN_MAX_PLY)
        best_val = Value((int(best_val) * depth + int(beta)) / (depth + 1));

    // Tune::PriorBonus: none of our moves reached alpha, so the opponent's quiet move that led here was a good one
    if (Tune::PriorBonus && best_val <= orig_alpha && moves_searched > 0 && !excluded.is_ok() && ply >= 1
        && ss[ply - 1].current_move.is_ok() && ss[ply - 1].moved_piece != NO_PIECE
        && pos.state()->captured_piece == NO_PIECE && ss[ply - 1].current_move.type_of() != PROMOTION) {
        const Move pm = ss[ply - 1].current_move;
        const int bonus = hist_bonus(depth) / 2;
        update_history(~pos.side_to_move(), ss[ply - 1].threats, pm, bonus);
        update_cont_history(ply - 1, ss[ply - 1].moved_piece, pm.to_sq(), bonus);
    }

    // Tune::PvHist: a quiet move that is best without a cutoff is learned as well
    if (Tune::PvHist && !independent && best_val > orig_alpha && best_val < beta && !excluded.is_ok()
        && best_move.is_ok() && !pos.is_capture_or_promo(best_move)) {
        const int bonus = hist_bonus(depth);
        for (int q = 0; q < quiet_count; ++q) {
            const Move x = quiets_searched[q];
            const int b = x == best_move ? bonus : -bonus;
            update_history(pos.side_to_move(), st_cur->threats, x, b);
            update_cont_history(ply, pos.piece_on(x.from_sq()), x.to_sq(), b);
        }
    }

    if (Tune::FailLowTt && !independent && best_val <= orig_alpha) best_move = MOVE_NONE;

    // 12. Save to the transposition table. MultiPV searches for further lines are skipped, because their best move
    //     comes from a restricted list and would overwrite the real root entry.
    if (!excluded.is_ok() && tte && !(root_node && !root_excluded.empty())) {
        Bound b = (best_val >= beta)       ? BOUND_LOWER
                : (best_val > orig_alpha)  ? BOUND_EXACT
                :                            BOUND_UPPER;
        tte->save(key, TranspositionTable::value_to_tt(best_val, ply),
                  raw_eval, b, depth, best_move, engine->tt_.generation(), st_cur->tt_pv);
        if (Tune::TtAge && !independent) tte->refresh(engine->tt_.generation());
    }

    // Correction history: learn how far the search result was from the static eval. Skipped when the result is only a
    // bound on the wrong side of the eval, or when it came from a capture.
    if (Tune::CorrHist && !in_chk && !excluded.is_ok() && !(root_node && !root_excluded.empty())
        && std::abs(best_val) < VALUE_MATE_IN_MAX_PLY
        && !(best_move.is_ok() && pos.is_capture_or_promo(best_move))
        && !(best_val >= beta && best_val <= static_eval)
        && !(best_val <= orig_alpha && best_val >= static_eval)) {
        update_correction(best_val, static_eval, depth, ply);   // the corrected eval: from the raw one it lost 10 Elo
    }

    return best_val;
}

// One line of the analysis. `sc` is the score as it is shown (Engine::shown_score).
void Engine::Worker::print_line(int multipv_idx, Value sc, const PVLine& line, Depth line_depth) {
    if (multipv_idx == 1) printed_move = line.length > 0 ? line.moves[0] : MOVE_NONE;
    std::lock_guard<std::recursive_mutex> io_line_(io_mutex());   // print the whole line in one piece
    int64_t elapsed = std::max<int64_t>(1, engine->tm_.elapsed_ms());
    uint64_t tot_nodes = engine->total_nodes();
    uint64_t nps = (tot_nodes * 1000ULL) / static_cast<uint64_t>(elapsed);
    rs::out() << "info depth " << line_depth << " seldepth " << seldepth;
    if (engine->options_.multi_pv > 1) rs::out() << " multipv " << multipv_idx;
    rs::out() << " score ";
    if (sc >= VALUE_MATE_IN_MAX_PLY) {
        rs::out() << "mate " << (VALUE_MATE - sc + 1) / 2;
    } else if (sc <= VALUE_MATED_IN_MAX_PLY) {
        rs::out() << "mate -" << (VALUE_MATE + sc + 1) / 2;
    } else {
        rs::out() << "cp " << sc;
    }
    if (engine->options_.show_wdl && std::abs(sc) < VALUE_MATE_IN_MAX_PLY) {
        WDL wdl = Eval::score_to_wdl(sc, pos);
        int w = static_cast<int>(std::round(wdl.win * 1000.0f));
        int d = static_cast<int>(std::round(wdl.draw * 1000.0f));
        int l = std::max(0, 1000 - w - d);
        rs::out() << " wdl " << w << " " << d << " " << l;
    }
    rs::out() << " nodes " << tot_nodes << " nps " << nps
              << " hashfull " << engine->tt_.hashfull()
              << " tbhits " << engine->total_tb_hits()
              << " time " << elapsed << " pv";
    PVLine shown = line;
    extend_kbnk_pv(pos, shown);
    complete_mate(pos, shown, sc);
    for (int i = 0; i < shown.length; ++i)
        rs::out() << " " << move_to_uci(shown.moves[i]);
    rs::out() << std::endl;
}

void Engine::Worker::iterative_deepening(const SearchLimits& limits, const SearchOptions& opts, bool silent) {
    independent = opts.independent_lines;
    mg = Tune::margins(independent);
    lmr_table = lmr_tables_[independent];
    this->limits = &limits;
    use_nnue_acc = Eval::needs_nnue_accumulator();
    eval_cache.clear();
    if (use_nnue_acc)
        acc_stack.reset(pos);
    int max_depth = (limits.depth > 0) ? std::min(limits.depth, MAX_PLY - 4) : (MAX_PLY - 4);

    Value prev_score = VALUE_ZERO;
    Move  prev_best = MOVE_NONE;
    int   best_move_stability = 0;

    for (Depth depth = 1; depth <= max_depth; ++depth) {
        // Lazy SMP: helper threads skip every fourth depth, so that the threads do not all search the same thing
        if (id > 0 && depth > 1 && ((depth + id) % 4 == 0))
            continue;

        seldepth = 0;
        std::fill(std::begin(root_move_nodes), std::end(root_move_nodes), uint64_t(0));
        const uint64_t iter_start_nodes = nodes;
        Value alpha = -VALUE_INFINITE;
        Value beta  =  VALUE_INFINITE;
        Value delta = mg.AspDelta;
        // Tune::AspDyn: the window is narrow near 0 and wider for large scores, which swing more (as in Stockfish)
        const bool asp_dyn = Tune::AspDyn && !independent;
        if (asp_dyn)
            delta = Value(mg.AspDelta * 3 / 5 + int(prev_score) * int(prev_score) / 10000);
        if (Tune::Optimism && !independent && std::abs(prev_score) < VALUE_MATE_IN_MAX_PLY)
            optimism = Tune::Optimism * int(prev_score) / (std::abs(int(prev_score)) + 60);
        int fail_high = 0;   // Tune::AspDyn: consecutive fail highs at this depth

        // aspiration window from depth 4 on
        if (depth >= 4 && std::abs(prev_score) < VALUE_MATE_IN_MAX_PLY) {
            alpha = std::max(-VALUE_INFINITE, prev_score - delta);
            beta  = std::min( VALUE_INFINITE, prev_score + delta);
        }

        PVLine pv;
        PVLine high_pv;   // Tune::PartialIter: the line of the last fail high in this iteration
        Value score = VALUE_ZERO;

        while (true) {
            // Tune::AspDyn: after a fail high the move is probably good enough, so confirm it a little shallower
            const Depth search_depth = std::max(1, depth - (asp_dyn ? fail_high : 0));
            score = alphabeta(search_depth, alpha, beta, 0, false, pv);
            engine->check_time(*this, limits);
            if (engine->is_stopped()) break;

            if (score <= alpha) {
                beta  = (alpha + beta) / 2;
                alpha = std::max(-VALUE_INFINITE, alpha - delta);
                delta = delta + delta / 2 + 10;
                fail_high = 0;
                high_pv.clear();
            } else if (score >= beta) {
                beta  = std::min(VALUE_INFINITE, beta + delta);
                delta = delta + delta / 2 + 10;
                fail_high = std::min(fail_high + 1, 3);
                high_pv = pv;
            } else {
                break;
            }
        }

        if (engine->is_stopped()) {
            // Tune::PartialIter: the best move so far is searched first, so another one that raised alpha before the
            // time ran out has beaten it at this depth
            const PVLine& got = pv.length > 0 ? pv : high_pv;
            if (Tune::PartialIter && !independent && opts.multi_pv <= 1 && completed_depth > 0 && got.length > 0
                && got.moves[0] != best_move) {
                best_move = got.moves[0];
                ponder_move = got.length > 1 ? got.moves[1] : MOVE_NONE;
                root_pv = got;
                pv_score = root_raise;
            }
            break;
        }

        Value last_iter_score = prev_score;
        prev_score = score;
        if (pv.length > 0) {
            best_move = pv.moves[0];
            ponder_move = (pv.length > 1) ? pv.moves[1] : MOVE_NONE;
            root_pv = pv;
            best_score = pv_score = score;
            completed_depth = depth;

            if (best_move == prev_best) best_move_stability++;
            else { prev_best = best_move; best_move_stability = 0; }
        }

        // The main thread reports UCI info. MultiPV lines are also computed in silent searches, because Deep Analysis
        // uses them.
        if (id == 0 && (!silent || opts.multi_pv > 1)) {
            if (opts.multi_pv <= 1 || root_pv.length == 0) {
                if (!silent) print_line(1, engine->shown_score(best_move, score), root_pv, depth);
            } else {
                // MultiPV: each further line excludes the first moves of the earlier ones. All lines are then sorted
                // by score and reported; line 1 is the best and gives the bestmove. In a tablebase position the
                // lines go by tablebase result first: no line loses a result while a move that keeps it is left.
                const std::vector<Move> first_allowed = root_allowed;
                std::vector<std::pair<Value, PVLine>> lines;
                lines.emplace_back(score, root_pv);
                root_excluded.clear();
                root_excluded.push_back(root_pv.moves[0]);
                auto taken = [&](Move m) {
                    return std::find(root_excluded.begin(), root_excluded.end(), m) != root_excluded.end();
                };
                for (int k = 2; k <= opts.multi_pv; ++k) {
                    if (!engine->tb_ranks_.empty()) {
                        root_allowed.clear();
                        int rank = 0;
                        for (const auto& r : engine->tb_ranks_) {
                            if (taken(r.move) || (!root_allowed.empty() && r.rank < rank)) continue;
                            if (r.rank != rank) root_allowed.clear();
                            rank = r.rank;
                            root_allowed.push_back(r.move);
                        }
                        if (root_allowed.empty()) break;
                    }
                    // The best move of the previous iteration that has no line yet is the likely answer. It is
                    // searched first, in a window around its previous score.
                    Value lo = -VALUE_INFINITE, hi = VALUE_INFINITE, step = mg.AspDelta;
                    root_hint = MOVE_NONE;
                    for (const auto& [old_score, old_move] : root_lines) {
                        if (opts.independent_lines) break;
                        if (taken(old_move)) continue;
                        root_hint = old_move;
                        if (depth >= 4 && std::abs(old_score) < VALUE_MATE_IN_MAX_PLY) {
                            lo = old_score - step;
                            hi = old_score + step;
                        }
                        break;
                    }
                    PVLine extra;
                    Value esc = VALUE_ZERO;
                    while (true) {
                        esc = alphabeta(depth, lo, hi, 0, false, extra);
                        if (engine->is_stopped() || esc == -VALUE_INFINITE) break;
                        if (esc <= lo)      lo = std::max(-VALUE_INFINITE, lo - step);
                        else if (esc >= hi) hi = std::min(VALUE_INFINITE, hi + step);
                        else break;
                        step = step * 2 + 10;
                    }
                    if (engine->is_stopped() || esc == -VALUE_INFINITE || extra.length == 0) break;
                    lines.emplace_back(esc, extra);
                    root_excluded.push_back(extra.moves[0]);
                }
                root_hint = MOVE_NONE;
                root_allowed = first_allowed;
                const auto by_score = [&](const auto& a, const auto& b) {
                    const Move ma = a.second.moves[0], mb = b.second.moves[0];
                    const int ra = engine->tb_rank(ma), rb = engine->tb_rank(mb);
                    const Value sa = engine->shown_score(ma, a.first), sb = engine->shown_score(mb, b.first);
                    if (ra != rb) return ra > rb;
                    return sa != sb ? sa > sb : a.first > b.first;   // two scores can become one when shown
                };
                std::stable_sort(lines.begin(), lines.end(), by_score);
                const size_t fresh = lines.size();
                // Stopped in the middle of the iteration: the lines not reached keep their result from the previous
                // one, below the finished lines, instead of disappearing.
                if (engine->is_stopped() && !opts.independent_lines) {
                    for (size_t j = 0; j < root_lines.size() && int(lines.size()) < opts.multi_pv; ++j) {
                        if (taken(root_lines[j].second)) continue;
                        PVLine old;
                        for (Move m : root_line_pvs[j]) old.moves[old.length++] = m;
                        lines.emplace_back(root_lines[j].first, old);
                    }
                }
                root_excluded.clear();
                if (lines[0].second.moves[0] != root_pv.moves[0]) {   // a further line turned out better: make it the main line
                    root_pv = lines[0].second;
                    best_move = root_pv.moves[0];
                    ponder_move = (root_pv.length > 1) ? root_pv.moves[1] : MOVE_NONE;
                    best_score = pv_score = lines[0].first;
                }
                root_lines.clear();
                root_line_pvs.clear();
                for (size_t k = 0; k < lines.size(); ++k) {
                    if (!silent) print_line(int(k) + 1, engine->shown_score(lines[k].second.moves[0], lines[k].first),
                                            lines[k].second, k < fresh ? depth : depth - 1);
                    root_lines.emplace_back(lines[k].first, lines[k].second.moves[0]);
                    root_line_pvs.emplace_back(lines[k].second.moves, lines[k].second.moves + lines[k].second.length);
                }
            }
        }

        // "go mate N": done as soon as a mate in N moves or fewer is on the board, for either side
        if (id == 0 && limits.mate > 0 && completed_depth == depth
            && ((best_score >= VALUE_MATE_IN_MAX_PLY && (VALUE_MATE - best_score + 1) / 2 <= limits.mate)
                || (best_score <= VALUE_MATED_IN_MAX_PLY && (VALUE_MATE + best_score + 1) / 2 <= limits.mate))) {
            engine->stop_flag_.store(true, std::memory_order_relaxed);
            break;
        }

        // only the main thread decides about stopping early
        if (id == 0 && !engine->pondering_.load(std::memory_order_relaxed)) {
            double stability = std::max(Tune::TmStabMin / 100.0, Tune::TmStabBase / 100.0 - Tune::TmStabStep / 1000.0 * best_move_stability);
            // If the score dropped since the last iteration, think longer (up to 1.5x); if it rose, slightly shorter.
            // The hard limit still applies.
            double falling = 1.0;
            if (depth >= 4 && std::abs(score) < VALUE_MATE_IN_MAX_PLY && std::abs(last_iter_score) < VALUE_MATE_IN_MAX_PLY)
                falling = std::clamp(1.0 + double(last_iter_score - score) / double(Tune::TmFallDiv), 0.85, 1.5);
            // If most nodes of this iteration went into the best move, the alternatives were refuted quickly and the
            // choice is clear, so stop sooner. If they were spread out, the position is unclear, so think longer.
            double effort = 1.0;
            const uint64_t iter_nodes = nodes - iter_start_nodes;
            if (depth >= 6 && best_move.is_ok() && iter_nodes > 0) {
                double frac = double(root_move_nodes[best_move.from_sq() * 64 + best_move.to_sq()]) / double(iter_nodes);
                effort = std::clamp((Tune::TmEffortBase + Tune::TmEffortMult * (1.0 - frac)) / 100.0, 0.6, 1.6);
            }
            if (engine->tm_.should_stop_soft(stability * falling * effort)) {
                engine->stop_flag_.store(true, std::memory_order_relaxed);
                break;
            }
            if (limits.nodes > 0 && engine->total_nodes() >= limits.nodes) {
                engine->stop_flag_.store(true, std::memory_order_relaxed);
                break;
            }
        }
    }
}

SearchResult Engine::search(const Position& root_pos, const SearchLimits& limits,
                            const SearchOptions& opts, bool silent) {
    options_ = opts;
    // The bishop and knight table takes over a second to build. Analysis waits for it. In a game the engine's own clock
    // is running, so the table is built in the background and the search starts at once.
    if (limits.time_given || limits.movetime > 0) KBNK::prepare(root_pos);
    else if (KBNK::is_kbnk(root_pos)) KBNK::ensure_built();
    stop_flag_.store(false);   // sequentially consistent, so that it cannot slip behind the check of stop_asked_
    pondering_.store(limits.ponder, std::memory_order_relaxed);
    // a "stop" or "ponderhit" that arrived while the thread was starting
    if (stop_asked_.load() || hit_asked_.load()) pondering_.store(false, std::memory_order_relaxed);
    if (stop_asked_.load()) stop_flag_.store(true, std::memory_order_relaxed);
    tt_.new_search();
    tm_.init(limits, root_pos.side_to_move(), root_pos.game_ply(), Tune::TmSf != 0,
             {Tune::TmMoves, Tune::TmMovesMin, Tune::TmInc, Tune::TmHard});

    // 1. Opening book, only in games with a clock. Analysis (infinite, movetime, depth) must always get a real search
    //    with a score.
    if (opts.use_book && !limits.ponder && !limits.infinite && limits.time_given && limits.searchmoves.empty()
        && Book::global_book().is_loaded()) {
        Move bm = Book::global_book().probe(root_pos, false);
        if (bm != MOVE_NONE) {
            SearchResult res;
            res.best_move = bm;
            if (!silent)
                rs::out() << "info string Polyglot book move: " << move_to_uci(bm) << std::endl;
            return res;
        }
    }

    // 2. Syzygy ranking at the root (DTZ): the best move comes from the moves that keep the best tablebase result, and
    //    further MultiPV lines follow in the order of their result. Probing inside the search is then switched off, so
    //    the normal search can still find real mates. If it finds none, the win is converted by DTZ (see below).
    tb_ranks_.clear();
    rule50_at_root_ = root_pos.rule50_count();
    std::vector<Move> tb_allowed;
    int tb_best_rank = 0;
    if (opts.use_syzygy && root_pos.piece_count() <= Syzygy::global_tb().max_cardinality()) {
        Position probe_pos = root_pos;
        if (Syzygy::global_tb().rank_root_moves(probe_pos, tb_ranks_)) {
            const auto wanted = [&](const Syzygy::RootMoveRank& r) {
                return std::find(limits.searchmoves.begin(), limits.searchmoves.end(), r.move) != limits.searchmoves.end();
            };
            if (std::any_of(tb_ranks_.begin(), tb_ranks_.end(), wanted))
                std::erase_if(tb_ranks_, [&](const auto& r) { return !wanted(r); });
            tb_best_rank = std::max_element(tb_ranks_.begin(), tb_ranks_.end(),
                [](const auto& a, const auto& b) { return a.rank < b.rank; })->rank;
            for (const auto& r : tb_ranks_)
                if (r.rank == tb_best_rank) tb_allowed.push_back(r.move);
            if (!silent)
                rs::out() << "info string Syzygy: root in tablebases, "
                          << (tb_best_rank > 0 ? "win" : tb_best_rank < 0 ? "loss" : "draw")
                          << ", " << tb_allowed.size() << " of " << tb_ranks_.size() << " moves keep the result" << std::endl;
        }
    }
    const bool root_in_tb = !tb_ranks_.empty();

    MoveList legal;
    MoveGen::generate_legal(root_pos, legal);
    if (legal.empty()) return SearchResult{};
    // A forced move is played at once in a game. A search by time, nodes or mate is analysis and needs a score.
    if (legal.size() == 1 && limits.time_given && !limits.infinite && !limits.ponder && limits.depth == 0) {
        SearchResult res;
        res.best_move = legal[0];
        return res;
    }

    // UCI "searchmoves" restricts the root. In a tablebase position the ranking above has already followed it.
    std::vector<Move> allowed = tb_allowed;
    if (!root_in_tb && !limits.searchmoves.empty()) {
        std::vector<Move> pick;
        for (Move m : limits.searchmoves)
            if (std::find(legal.begin(), legal.end(), m) != legal.end())
                pick.push_back(m);
        if (!pick.empty()) allowed = pick;
    }

    // 3. Start the Lazy SMP threads
    int num_threads = std::clamp(opts.threads, 1, 256);
    // Workers are kept between the moves of one game, so the histories learned on the previous move are reused. They
    // are cleared on ucinewgame and by clear_hash.
    if (int(workers_.size()) != num_threads || clear_histories_) {
        workers_.clear();
        workers_.reserve(num_threads);
        for (int i = 0; i < num_threads; ++i) {
            auto w = std::make_unique<Worker>();
            w->clear_heuristics();
            workers_.push_back(std::move(w));
        }
        if (shared_corr_) std::memset(shared_corr_.get(), 0, sizeof(SharedCorr));
        clear_histories_ = false;
    }
    const bool share_corr = Tune::CorrShared && num_threads > 1;
    if (share_corr && !shared_corr_) {
        shared_corr_ = std::make_unique<SharedCorr>();
        std::memset(shared_corr_.get(), 0, sizeof(SharedCorr));
    }
    for (int i = 0; i < num_threads; ++i) {
        Worker* w = workers_[i].get();
        w->id = i;
        w->engine = this;
        w->pos = root_pos;
        w->reset_for_search();
        // Tune::HistAge: what quiet moves were worth on the previous move counts less now
        if (Tune::HistAge < 100 && !opts.independent_lines) {
            int* h = &w->history[0][0][0][0][0];
            for (size_t k = 0; k < sizeof(w->history) / sizeof(int); ++k) h[k] = h[k] * Tune::HistAge / 100;
        }
        w->best_move = !allowed.empty() ? allowed[0] : legal[0];
        w->root_allowed = allowed;
        w->tb_probe_in_search = !root_in_tb;
        w->ch = share_corr ? shared_corr_->hist : w->corr_hist;
        w->cm = share_corr ? shared_corr_->minor : w->corr_minor;
        w->cn = share_corr ? shared_corr_->nonpawn : w->corr_nonpawn;
    }

    std::vector<SearchThread> helper_threads;
    for (int i = 1; i < num_threads; ++i) {
        helper_threads.emplace_back([this, i, limits, opts]() {
            workers_[i]->iterative_deepening(limits, opts, true);
        });
    }

    // the main thread searches too
    workers_[0]->iterative_deepening(limits, opts, silent);

    // a ponder search must not answer before "stop" or "ponderhit"
    // (stop_flag_ alone does not say so: the node limit sets it too)
    while (pondering_.load(std::memory_order_relaxed) && !stop_asked_.load() && !(limits.abort && limits.abort->load(std::memory_order_relaxed))) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    stop_flag_.store(true, std::memory_order_relaxed);
    for (auto& t : helper_threads)
        if (t.joinable()) t.join();

    // Lazy SMP: every thread searched the same root with its own depth schedule. The move is chosen by a vote
    // weighted by score and completed depth (as in Stockfish), so the work of the helpers counts.
    const Worker* chosen = workers_[0].get();
    if (Tune::SmpVote && num_threads > 1 && opts.multi_pv <= 1) {
        Value min_score = VALUE_INFINITE;
        for (const auto& w : workers_)
            if (w->completed_depth > 0 && w->best_move.is_ok()) min_score = std::min(min_score, w->best_score);
        std::vector<std::pair<uint16_t, int64_t>> votes;
        auto vote_of = [&](Move m) -> int64_t& {
            for (auto& v : votes) if (v.first == m.raw()) return v.second;
            votes.emplace_back(m.raw(), 0);
            return votes.back().second;
        };
        for (const auto& w : workers_)
            if (w->completed_depth > 0 && w->best_move.is_ok())
                vote_of(w->best_move) += int64_t(w->best_score - min_score + 14) * w->completed_depth;
        for (const auto& w : workers_) {
            if (w->completed_depth == 0 || !w->best_move.is_ok() || w->root_pv.length == 0) continue;
            const Value bs = chosen->best_score, ws = w->best_score;
            if (std::abs(bs) >= VALUE_MATE_IN_MAX_PLY || std::abs(ws) >= VALUE_MATE_IN_MAX_PLY) {
                if (ws > bs) chosen = w.get();   // proven mates: take the best score
            } else if (vote_of(w->best_move) > vote_of(chosen->best_move)
                       || (vote_of(w->best_move) == vote_of(chosen->best_move)
                           && w->completed_depth > chosen->completed_depth)) {
                chosen = w.get();
            }
        }
    }

    SearchResult res;
    res.best_move   = chosen->best_move;
    res.ponder_move = chosen->ponder_move;
    res.score       = Eval::shown(chosen->pv_score);
    res.depth       = chosen->completed_depth;
    res.nodes       = total_nodes();
    res.tb_hits     = total_tb_hits();
    res.pv          = chosen->root_pv;
    res.lines       = chosen->root_lines;
    res.line_pvs    = chosen->root_line_pvs;
    for (auto& [sc, m] : res.lines) sc = shown_score(m, sc);

    // Tablebase conversion. Unless the search found a forced mate itself, play the winning move with the smallest
    // DTZ, which guarantees progress within the 50-move rule. When losing, play the move that resists longest.
    if (root_in_tb && tb_best_rank != 0 && std::abs(res.score) < VALUE_MATE_IN_MAX_PLY) {
        const Syzygy::RootMoveRank* pick = nullptr;
        for (const auto& r : tb_ranks_) {
            if (r.rank != tb_best_rank) continue;
            if (!pick || (tb_best_rank > 0 ? r.dtz < pick->dtz : r.dtz < pick->dtz)) pick = &r;
        }
        if (pick && pick->move != res.best_move) {
            res.best_move = pick->move;
            res.ponder_move = MOVE_NONE;
            res.pv.length = 1;
            res.pv.moves[0] = pick->move;
        }
        if (pick) {
            res.score = shown_score(pick->move, chosen->pv_score);
            if (!silent)
                rs::out() << "info string Syzygy: playing " << move_to_uci(pick->move)
                          << " (dtz " << pick->dtz << ")" << std::endl;
        }
    }
    if (root_in_tb && tb_best_rank == 0) res.score = VALUE_DRAW;

    // The move can differ from the last line shown: found in the iteration that the clock cut short, chosen by the vote
    // of the threads, or taken from the tablebases. Its own line follows then, so that a program that shows the line and
    // the score of a move does not show those of another one.
    if (!silent && opts.multi_pv <= 1 && res.depth > 0 && res.pv.length > 0 && res.best_move != workers_[0]->printed_move)
        workers_[0]->print_line(1, res.score, res.pv, res.depth);
    return res;
}

int Engine::tb_rank(Move m) const {
    for (const auto& r : tb_ranks_)
        if (r.move == m) return r.rank;
    return 0;
}

// The score to report for a root move: the tablebase result, or a mate that the search has found. A win that the
// 50-move rule stops counts as a draw, as it does inside the search.
Value Engine::shown_score(Move m, Value searched) const {
    searched = Eval::shown(searched);
    for (const auto& r : tb_ranks_) {
        if (r.move != m) continue;
        const int left = std::abs(r.dtz) + rule50_at_root_;
        if (r.dtz == 0 || left > 100) return VALUE_DRAW;
        if (std::abs(searched) >= VALUE_MATE_IN_MAX_PLY) return searched;
        return r.dtz > 0 ? Value(VALUE_TB_WIN - r.dtz) : Value(VALUE_TB_LOSS - r.dtz);
    }
    return searched;
}

} // namespace rs::Search

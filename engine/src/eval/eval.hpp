// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "../core/types.hpp"
#include "../core/position.hpp"
#include "nnue.hpp"
#include <algorithm>
#include <iterator>
#include <string>

namespace rs::Eval {

// Without a net file every mode uses the classical evaluation.
enum class EvalMode {
    CLASSICAL, // the classical hand-written evaluation
    HYBRID,    // the net blended with the classical evaluation
    NNUE       // the net alone (the default)
};

extern bool use_nnue;
extern EvalMode eval_mode;
extern int nnue_weight;   // HYBRID mode: the share of the net in percent (0..100); the rest is the classical evaluation

// The evaluation broken down by term, from White's point of view (except total_stm)
struct EvalTerm {
    int mg = 0;
    int eg = 0;
};

struct EvalTrace {
    EvalTerm material_pst;
    EvalTerm pawns;
    EvalTerm passed;
    EvalTerm mobility;
    EvalTerm pieces;      // outposts, bishop pair, bad bishop, open files, 7th rank, trapped pieces
    EvalTerm king_safety; // pawn shelter, storm, king zone attacks, safe checks
    EvalTerm space;
    EvalTerm threats;
    int      mopup = 0;
    int      phase = 0;           // 24 (opening) down to 0 (endgame)
    int      scale_factor = 64;   // 64 = unchanged, 32 = half (opposite-coloured bishops), 0 = draw
    int      rule50_scale = 100;  // percentage left after fifty-move damping
    Value    total_white = 0;     // White's point of view (cp)
    Value    total_stm = 0;       // side to move's point of view (cp), tempo included
};

// Fills the bitboard tables.
void init();

// Does the search have to keep the incremental NNUE accumulator up to date?
bool needs_nnue_accumulator();

Value evaluate(const Position& pos);
Value evaluate_nnue(const Position& pos, const NNUE::Accumulator& acc);
Value evaluate_classical(const Position& pos);

// A score of the search in the centipawns that the user, the WDL model and the commentary get to see (Tune::ShownScale).
// Known wins, tablebase results and mates stay as they are.
Value shown(Value v);

// The evaluation term by term, as a struct and as a formatted table
EvalTrace evaluate_trace(const Position& pos);
std::string trace_eval(const Position& pos);

// Win, draw and loss probabilities for a centipawn score
WDL score_to_wdl(Value score, int ply);
// The same model with the game phase taken from the material on the board and not from the move number (as Stockfish
// does), so that an early trade-down is judged as the endgame it is. This is the "wdl" shown to the user.
WDL score_to_wdl(Value score, const Position& pos);

// The evaluations of the last positions of one thread. A search often comes back to a position whose entry in the
// transposition table is gone or was never written. An entry holds 48 bits of the key and the value. With the index
// that is 62 bits, so two positions are never mixed up in practice. Clear the table when the net or an evaluation
// setting may have changed.
class EvalCache {
public:
    void clear() { std::fill(std::begin(entry_), std::end(entry_), 0); }
    // The evaluation depends on the fifty-move counter only above 20 (see dampen_rule50).
    static Key key_of(const Position& pos) {
        return pos.key() ^ Key(std::max(pos.rule50_count() - 20, 0)) * 0x9E3779B97F4A7C15ULL;
    }
    bool probe(Key k, Value& v) const {
        const uint64_t e = entry_[k % SIZE];
        if ((e ^ k) >> 16 || e == 0) return false;
        v = Value(int16_t(e & 0xFFFF));
        return true;
    }
    void store(Key k, Value v) { entry_[k % SIZE] = (k & ~uint64_t(0xFFFF)) | uint16_t(int16_t(v)); }
private:
    static constexpr size_t SIZE = 16384;
    uint64_t entry_[SIZE] = {};
};

} // namespace rs::Eval

#pragma once

#include "../core/types.hpp"
#include "../core/position.hpp"
#include "nnue.hpp"
#include <string>

namespace rs::Eval {

enum class EvalMode {
    CLASSICAL, // the classical hand-written evaluation
    HYBRID,    // the classical evaluation, blended with the net when an external one is loaded
    NNUE       // the HalfKAv2_hm net alone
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

// The evaluation term by term, as a struct and as a formatted table
EvalTrace evaluate_trace(const Position& pos);
std::string trace_eval(const Position& pos);

// Win, draw and loss probabilities for a centipawn score
WDL score_to_wdl(Value score, int ply);
// The same model with the game phase taken from the material on the board and not from the move number (as Stockfish
// does), so that an early trade-down is judged as the endgame it is. This is the "wdl" shown to the user.
WDL score_to_wdl(Value score, const Position& pos);

} // namespace rs::Eval

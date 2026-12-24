// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Everything a comment may say about one move, collected before any text is written.
//
// The facts come only from the engine's lines and the board: the score before and after, the loss in expected score
// (E = W + D/2 of rsengine's WDL model, as in the verdict line), the engine's lines read to a quiet end and labelled,
// the pieces newly attacked or defended, what the opponent threatened before and after the move, and the refutation
// of a mistake. This file only gathers them; choosing what to say happens in explain.cpp.
//
// A label on a line (Tag) must hold both at the first quiet position of the line and at its end. A weakness that is
// traded off two moves later, or a material count taken in the middle of an exchange, is therefore not reported.
#include "explain.hpp"
#include "score.hpp"
#include "../core/position.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace rs::Explain::Facts {

// The evaluation's own terms, from one side's point of view (centipawns, blended by game phase)
struct Terms {
    int king = 0, passed = 0, pawns = 0, mobility = 0, pieces = 0, space = 0, threats = 0;
    int total = 0;   // the classical evaluation, material included
};

// Labels for a line, one bit each, kept separately for the mover (Line::tags_us) and the opponent (Line::tags_them)
enum Tag : uint32_t {
    T_MATERIAL_UP   = 1u << 0,    // at least 80 cp of material better off than at the start
    T_MATERIAL_DOWN = 1u << 1,
    T_TRADE         = 1u << 2,    // both sides lost pieces (pawns do not count)
    T_NEW_PASSER    = 1u << 3,    // a passed pawn that was not there at the start
    T_PAWN_SHAPE    = 1u << 4,    // the number of doubled or isolated pawns changed
    T_MATE          = 1u << 5,    // this side mates
    T_PROMOTION     = 1u << 6,    // this side promotes
    T_KING_SAFER    = 1u << 7,    // attack units on this side's king zone fell by 2 or more
    T_KING_EXPOSED  = 1u << 8,    // attack units on this side's king zone rose by 2 or more
    T_OUTPOST       = 1u << 9,    // a knight or bishop reached an outpost
    T_OPEN_FILE     = 1u << 10,   // a rook or queen reached an open file
    T_REPETITION    = 1u << 11,   // the line repeats a position (set for both sides)
};
std::string tag_names(uint32_t tags);   // "material_up,trade", for the facts command and the tests

// One engine line from the position before the move, or the played move followed by the engine's reply
struct Line {
    std::vector<Move> moves;
    Score score;               // mover's point of view
    size_t quiet1 = 0;         // plies to the first quiet position (0: none found)
    size_t end = 0;            // plies to the last quiet position of the line (0: none)
    Terms at_start, at_quiet1, at_end;   // mover's point of view
    int material = 0;          // mover's material balance at `end` minus at the start (cp)
    uint32_t tags_us = 0, tags_them = 0;   // labels that hold at both the first quiet position and the end
    uint32_t end_us = 0, end_them = 0;     // labels that hold at the end only. A material win that the line forces
                                           // after a quiet first move shows up here and not in tags_*.
};

// What one side would win if the other side had to pass (a null move), found with a small material search
struct Threat {
    bool valid = false;        // false when the search could not run: in check, or too little material to rule out
                               // zugzwang
    bool found = false;        // the threat mates or wins at least 80 cp
    bool mate = false;
    int  gain = 0;             // material won (cp)
    std::vector<Move> line;    // starts with the threatening move
};

// What the move changed in the attacks of the mover's pieces
struct AttackDiff {
    Bitboard newly_attacked = 0;
    Bitboard newly_defended = 0;
    Bitboard no_longer_defended = 0;
};

// Move quality from the loss in expected score. The limits match the move labels in the app.
enum Quality { Q_EXCELLENT, Q_GOOD, Q_INACCURACY, Q_MISTAKE, Q_BLUNDER, Q_UNKNOWN };
Quality quality_of(double loss);
const char* quality_name(Quality q);

struct MoveFacts {
    bool ok = false;
    Move played;
    ScoreReport before, after;     // White's point of view
    double e_before = 0.5, e_after = 0.5, loss = 0;   // mover's expected score before and after, and the drop
    Quality quality = Q_UNKNOWN;
    std::vector<Line> lines;       // the engine's lines before the move (MultiPV order, up to 3)
    int played_rank = -1;          // index in `lines` of the line that starts with the played move, -1 if none
    Line played_line;              // the played move and the engine's reply line
    Move best_reply;               // the opponent's best answer to the played move
    std::vector<Move> refutation;  // for a mistake or blunder: the replies that punish it (1-3 plies)
    AttackDiff attacks;
    Threat threat_before;          // what the opponent threatened before the move
    Threat threat_after;           // what the opponent still threatens after it (no pass needed: it is their turn)
    Threat our_threat;             // what the mover would threaten if the opponent passed
};

// Collects the facts. `in` is the same as for explain_move; lines 2 and 3 come from MoveInput::more.
MoveFacts gather(const MoveInput& in);

Terms terms_of(const Position& pos, Color side);

// Finds the first and last quiet position of `line` and fills in the terms and labels there. The mover is the side
// to move at `start`.
Line read_line(const Position& start, const std::vector<Move>& line, Score score);

// What `side` threatens in `pos`. When it is the other side's turn, that side passes.
Threat threat_of(const Position& pos, Color side);

// UCI: facts <same arguments as explain>  ->  "facts <key=value ...>" on one line, for tests and debugging
std::string facts_command(const std::string& args);

} // namespace rs::Explain::Facts

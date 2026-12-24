// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// How hard a position is for the side to move. Every legal move is played and resolved with a short capture search,
// plus a check for a mate in one in reply. The score is high when few moves hold the value and many lose material or
// allow mate. The game report draws its complexity curve from it.

#include <string>

#include "../core/types.hpp"

namespace rs { class Position; }

namespace rs::Explain {

struct Complexity {
    int score = 0;    // 0 (one obvious move, or many good ones) to 100 (a narrow path among many losing moves)
    int moves = 0;
    int good = 0;     // moves that lose at most GOOD_LOSS of expected score against the best one
    int losing = 0;   // moves that lose at least LOSE_LOSS
};

// Losses in expected score (win = 1, draw = 0.5), the same scale as the move labels. Giving back a pawn costs almost
// nothing in a won position and a lot in a balanced one, which a centipawn limit would miss.
constexpr double GOOD_LOSS = 0.04;
constexpr double LOSE_LOSS = 0.15;

// prev_to: the square the last move went to, because recaptures there are obvious. SQ_NONE when unknown.
Complexity position_complexity(const Position& pos, Square prev_to = SQ_NONE);

// How tense a position is (Barthelemy, arXiv 2410.02333). The pieces are the nodes of a graph, with an edge from each
// piece to every piece it attacks or defends. A piece is weighted by the share of shortest paths that run through it
// (its betweenness), and the tension is the sum over the pieces under attack.
struct Tension {
    int    value = 0;        // in thousandths: near 0 in the first moves, about 700 at the peak of a grandmaster game
    Square key = SQ_NONE;    // the attacked piece with the largest share
};
Tension position_tension(const Position& pos);

// UCI front end:
//   complexity fen <FEN> [moves <uci>...]
// Prints one line: "complexity" followed by "score:good/moves" for the start position and for the position after
// each move, e.g. "complexity 8:14/20 11:12/20 35:3/29", then "tension" and "value@square" for the same positions
// ("-" when nothing is under attack): "... tension 0@- 0@- 12@e4". It stops at the first illegal move.
std::string complexity_command(const std::string& args);

} // namespace rs::Explain

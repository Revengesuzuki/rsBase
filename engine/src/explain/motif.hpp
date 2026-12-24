// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// The tactical motif behind a winning line: why its last move wins what it wins. At most one motif per line.
//
// A motif is reported only for the move that takes the material or gives mate, and only when the board confirms it.
// For a removed, deflected or blocked defender, the same capture must have been possible two plies earlier and must
// have failed, so "removes the defender" is never said of a piece the defence did not need.

#include "../core/position.hpp"

#include <cstddef>
#include <vector>

namespace rs::Motif {

enum Id {
    NONE,
    REMOVE_DEFENDER,   // `move` takes `piece`, which guarded `target`
    DEFLECTION,        // `move` drags `piece` away from the defence of `target`
    ATTRACTION,        // `move` is sacrificed to bring `piece` to `square`, where `next` hits it
    INTERFERENCE,      // `move` lands between `piece` on `square` and the `target` it guarded
    INTERMEZZO,        // `move` is played before the recapture that was due on `target`
    DISCOVERY,         // `move` opens the line from the mover's `piece` on `square` to `target`
    CLEARANCE,         // `move` vacates `square`, which `next` needs
    SKEWER,            // `move` attacks `piece`, with `piece2` behind it
    FORK,              // `move` attacks `piece` and `piece2`
    // named mates
    MATE_SMOTHERED, MATE_BACK_RANK, MATE_ANASTASIA, MATE_ARABIAN, MATE_HOOK, MATE_BODEN, MATE_DOUBLE_BISHOP, MATE_DOVETAIL
};

struct Found {
    Id        id = NONE;
    size_t    ply = 0;        // index of `move` in the line
    size_t    next = 0;       // index of the move that the motif prepares
    PieceType piece = NO_PIECE_TYPE, piece2 = NO_PIECE_TYPE;
    Square    square = SQ_NONE, target = SQ_NONE;
};

// Material change for `side` along a line (positive: `side` gains) and the number of plies until it settles, that is,
// until the last capture or promotion that counts.
struct LineMaterial { int delta = 0; size_t settle = 0; bool mate = false; };
LineMaterial line_material(const Position& start, const std::vector<Move>& line, Color side, size_t maxp, bool largest = false);

// `win`: index in `line` of the move that wins the material, or of the mating move when `mate` is set. The motif
// belongs to the side that plays it.
Found find(const Position& start, const std::vector<Move>& line, size_t win, bool mate);

// The name of the mate on the board (the side to move is mated), or NONE
Id mate_pattern(const Position& mated);

} // namespace rs::Motif

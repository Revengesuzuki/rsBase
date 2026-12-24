// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// A small material search for the commentary: does a capture that seems to win material lose it in the end?
// The side that captured (the "victim") may answer with any legal move. The other side may only capture, check or
// promote, except that a second pass also tries a quiet first reply such as a double attack. Both sides may stop when
// they like the balance. A refutation is reported only if it holds against every defence within the search depth and
// ends with the victim to move. Only material and mate count.

#include "../core/position.hpp"

#include <vector>

namespace rs::Refute {

struct Result {
    bool found = false;      // the capture ends at least `min_loss` below the material before it, or gets mated
    bool mate = false;
    int  loss = 0;           // material the victim loses compared with the position before the capture (centipawns)
    std::vector<Move> line;  // the refutation, starting with the opponent's reply
};

// after: the position right after the capture, with the opponent to move.
// before_diff: the victim's material minus the opponent's, before the capture.
// baseline: the material balance the victim keeps after the move actually played (from outcome()). The capture must
// also end at least `min_loss` below it, so that a piece that was lost anyway, such as a queen left hanging, is not
// blamed on the capture.
// node_limit: the search gives up beyond this many nodes.
Result refute(const Position& after, int before_diff, int baseline, int min_loss = 80, int node_limit = 30000);

// The material balance of the side that just moved after the same search, taking the worse of the two passes.
// `ok` is false when the search gave up.
int outcome(const Position& after, bool& ok, int node_limit = 30000);

} // namespace rs::Refute

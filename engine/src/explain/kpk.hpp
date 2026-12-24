// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// The exact result of king and pawn against king, used for comments about key squares and the opposition. The table
// (2 x 64 x 64 x 24 entries) is computed in memory the first time such a position comes up, which takes a few tens of
// milliseconds, so no tablebase files are needed. Positions are mirrored so that White has the pawn, on the a- to
// d-files.

#include "../core/position.hpp"

namespace rs::KPK {

// Returns false unless the position is exactly K+P vs K (either side may have the pawn). `strong_wins` is the result
// with best play and the given side to move: true = the side with the pawn wins, false = draw.
bool probe(const Position& pos, bool& strong_wins);

} // namespace rs::KPK

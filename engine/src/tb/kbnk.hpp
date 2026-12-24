// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// Exact distance to mate for king, bishop and knight against a lone king. The table is computed in memory by
// retrograde analysis the first time a search starts from such a position (about 17 MB, one to two seconds on one
// core), so no tablebase files are needed. One table covers both colours and both kinds of bishop: the board is
// mirrored so that the strong side is White and the bishop stands on dark squares.

#include "../core/position.hpp"

namespace rs::KBNK {

// True when the position is exactly K+B+N vs K (either side may be the strong one)
bool is_kbnk(const Position& pos);

// Builds the table once; later calls return immediately. Several threads may call it.
void ensure_built();

// For games with a clock: when at most six pieces are left and one side has a bishop and a knight, starts building the
// table on a thread of its own and returns at once. probe() answers as soon as the table is ready.
void prepare(const Position& pos);

// plies: distance to mate with best play, or -1 when the strong side cannot force mate (stalemate, or the weak king
// can take a piece). stm_wins: the side to move is the strong side. Returns false when the position is not K+B+N vs K
// or the table has not been built.
bool probe(const Position& pos, int& plies, bool& stm_wins);

} // namespace rs::KBNK

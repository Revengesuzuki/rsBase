// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "types.hpp"

namespace rs::Zobrist {

extern Key psq[PIECE_NB][SQUARE_NB];
extern Key enpassant[FILE_NB];
extern Key castling[CASTLING_RIGHT_NB];
extern Key side;

// Marcel van Kervinck's cuckoo tables of reversible piece moves, used to detect upcoming repetitions (see
// Position::upcoming_repetition and https://marcelk.net/2013-04-06/paper/upcoming-rep-v2.pdf). Filled by init(),
// which must run after Bitboards::init().
extern Key  cuckoo[8192];
extern Move cuckoo_move[8192];
inline int cuckoo_h1(Key h) { return int(h & 0x1fff); }
inline int cuckoo_h2(Key h) { return int((h >> 16) & 0x1fff); }
int cuckoo_count();   // number of reversible moves stored (3668 for standard chess)

void init();

} // namespace rs::Zobrist

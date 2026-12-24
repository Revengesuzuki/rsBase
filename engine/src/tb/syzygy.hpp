// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// Syzygy endgame tablebase probing (WDL .rtbw + DTZ .rtbz), up to 7 pieces.
// Implements Ronald de Man's file format: canonical-Huffman / recursive-pairing
// decompression, symmetry reduction and position indexing.

#include "../core/types.hpp"
#include "../core/position.hpp"
#include <string>
#include <vector>

namespace rs::Syzygy {

enum WDLResult : int {
    TB_LOSS         = -2,
    TB_BLESSED_LOSS = -1,   // loss that the 50-move rule turns into a draw
    TB_DRAW         =  0,
    TB_CURSED_WIN   =  1,   // win that the 50-move rule turns into a draw
    TB_WIN          =  2,
    TB_FAILED       =  99
};

// The DTZ rank of a root move (see Tablebase::rank_root_moves)
struct RootMoveRank {
    Move move = MOVE_NONE;
    int  dtz  = 0;      // plies to the next capture or pawn move, for the side to move at the root (+ win, - loss)
    int  rank = 0;      // higher is better
};

class Tablebase {
public:
    // Loads the tables from one or more folders, separated by ';' on Windows and ':' elsewhere. Returns the number of
    // WDL tables found. An empty string or "<empty>" disables probing.
    int init(const std::string& paths);
    int max_cardinality() const { return max_pieces_; }
    size_t table_count() const;

    // WDL for the side to move. For use inside the search; the position must not have castling rights. The position
    // is changed while captures are tried, and restored.
    WDLResult probe_wdl(Position& pos) const;

    // DTZ: plies to the next capture or pawn move with optimal play, signed from the point of view of the side to
    // move; 0 = draw. ok is false if the table is not available.
    int probe_dtz(Position& pos, bool& ok) const;

    // Ranks all legal root moves by DTZ and takes the 50-move counter into account. Returns false if the tables do
    // not cover the position completely.
    bool rank_root_moves(Position& pos, std::vector<RootMoveRank>& out) const;

private:
    int max_pieces_ = 0;
};

Tablebase& global_tb();

} // namespace rs::Syzygy

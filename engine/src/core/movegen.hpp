// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "types.hpp"
#include "position.hpp"

namespace rs {

struct MoveList {
    union { Move moves[MAX_MOVES]; };   // in a union, so that a new list does not fill all 256 entries with zeros
    int  count = 0;

    MoveList() {}
    void push(Move m) { moves[count++] = m; }
    int  size() const { return count; }
    bool empty() const { return count == 0; }
    Move operator[](int i) const { return moves[i]; }
    Move* begin() { return moves; }
    Move* end() { return moves + count; }
    const Move* begin() const { return moves; }
    const Move* end() const { return moves + count; }
};

namespace MoveGen {

void generate_pseudo_legal(const Position& pos, MoveList& ml, bool captures_only = false);
void generate_legal(const Position& pos, MoveList& ml, bool captures_only = false);

uint64_t perft(Position& pos, int depth);
uint64_t perft_divide(Position& pos, int depth);

} // namespace MoveGen

} // namespace rs

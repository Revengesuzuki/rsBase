// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "zobrist.hpp"
#include "bitboard.hpp"
#include <utility>

namespace rs::Zobrist {

Key psq[PIECE_NB][SQUARE_NB];
Key enpassant[FILE_NB];
Key castling[CASTLING_RIGHT_NB];
Key side;
Key  cuckoo[8192];
Move cuckoo_move[8192];

namespace {
int g_cuckoo_count = 0;
uint64_t xorshift64star(uint64_t& s) {
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return s * 0x2545F4914F6CDD1DULL;
}
} // namespace

void init() {
    uint64_t seed = 0x5253454E47494E45ULL; // "RSENGINE"
    for (int pc = 0; pc < PIECE_NB; ++pc) {
        for (int sq = 0; sq < SQUARE_NB; ++sq) {
            psq[pc][sq] = (pc == NO_PIECE) ? 0ULL : xorshift64star(seed);
        }
    }
    for (int f = 0; f < FILE_NB; ++f) {
        enpassant[f] = xorshift64star(seed);
    }
    for (int cr = 0; cr < CASTLING_RIGHT_NB; ++cr) {
        castling[cr] = xorshift64star(seed);
    }
    side = xorshift64star(seed);

    // Fill the cuckoo tables with one entry per reversible move (piece, s1 <-> s2) of a non-pawn piece on an empty
    // board.
    for (int i = 0; i < 8192; ++i) { cuckoo[i] = 0; cuckoo_move[i] = MOVE_NONE; }
    g_cuckoo_count = 0;
    for (int pc = 0; pc < PIECE_NB; ++pc) {
        Piece p = Piece(pc);
        if (p == NO_PIECE || type_of(p) == PAWN || type_of(p) == NO_PIECE_TYPE) continue;
        for (int s1 = 0; s1 < SQUARE_NB; ++s1)
            for (int s2 = s1 + 1; s2 < SQUARE_NB; ++s2) {
                if (!(Bitboards::attacks_bb(type_of(p), Square(s1), 0) & Bitboards::square_bb(Square(s2)))) continue;
                Move move = Move::make(Square(s1), Square(s2));
                Key key = psq[p][s1] ^ psq[p][s2] ^ side;
                int i = cuckoo_h1(key);
                while (true) {
                    std::swap(cuckoo[i], key);
                    std::swap(cuckoo_move[i], move);
                    if (move == MOVE_NONE) break;   // reached an empty slot
                    // move the displaced entry to its other slot
                    i = (i == cuckoo_h1(key)) ? cuckoo_h2(key) : cuckoo_h1(key);
                }
                ++g_cuckoo_count;
            }
    }
}

int cuckoo_count() { return g_cuckoo_count; }

} // namespace rs::Zobrist

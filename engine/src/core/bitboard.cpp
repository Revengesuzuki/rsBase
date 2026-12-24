// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "bitboard.hpp"
#include <vector>
#include <cstring>

namespace rs::Bitboards {

Bitboard PawnAttacks[COLOR_NB][SQUARE_NB];
Bitboard KnightAttacks[SQUARE_NB];
Bitboard KingAttacks[SQUARE_NB];
Bitboard BetweenBB[SQUARE_NB][SQUARE_NB];
Bitboard LineBB[SQUARE_NB][SQUARE_NB];
Magic    RookMagics[SQUARE_NB];
Magic    BishopMagics[SQUARE_NB];
int      SquareDistance[SQUARE_NB][SQUARE_NB];

namespace {

Bitboard RookTable[0x19000];
Bitboard BishopTable[0x1480];

Bitboard sliding_attack(PieceType pt, Square sq, Bitboard occupied) {
    Bitboard attacks = 0;
    const int rook_dirs[4][2]   = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    const int bishop_dirs[4][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    const auto& dirs = (pt == ROOK) ? rook_dirs : bishop_dirs;

    int f0 = file_of(sq);
    int r0 = rank_of(sq);

    for (auto& d : dirs) {
        int f = f0 + d[0];
        int r = r0 + d[1];
        while (f >= 0 && f < 8 && r >= 0 && r < 8) {
            Square s = make_square(File(f), Rank(r));
            attacks |= square_bb(s);
            if (occupied & square_bb(s)) break;
            f += d[0];
            r += d[1];
        }
    }
    return attacks;
}

#if !RS_USE_PEXT
uint64_t splitmix64(uint64_t& state) {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

uint64_t sparse_random(uint64_t& state) {
    return splitmix64(state) & splitmix64(state) & splitmix64(state);
}
#endif

void init_magics(PieceType pt, Bitboard table[], Magic magics[]) {
#if !RS_USE_PEXT
    Bitboard occupancy[4096];
    int epoch[4096] = {};
    int cnt = 0;
    uint64_t rng = (pt == ROOK) ? 0x123456789ABCDEF0ULL : 0xFEDCBA9876543210ULL;
#endif
    Bitboard reference[4096];
    int size = 0;

    for (int sq_i = 0; sq_i < 64; ++sq_i) {
        Square s = Square(sq_i);
        Bitboard edges = ((Rank1BB | Rank8BB) & ~rank_bb(rank_of(s)))
                       | ((FileABB | FileHBB) & ~file_bb(file_of(s)));

        Magic& m = magics[s];
        m.mask = sliding_attack(pt, s, 0) & ~edges;
        m.shift = 64 - popcount(m.mask);
        m.attacks = (sq_i == 0) ? table : magics[sq_i - 1].attacks + size;

        Bitboard b = 0;
        size = 0;
        do {
            reference[size] = sliding_attack(pt, s, b);
#if RS_USE_PEXT
            m.attacks[_pext_u64(b, m.mask)] = reference[size];
#else
            occupancy[size] = b;
#endif
            size++;
            b = (b - m.mask) & m.mask;
        } while (b);

#if !RS_USE_PEXT
        for (int i = 0; i < size; ) {
            for (m.magic = 0; popcount((m.magic * m.mask) >> 56) < 6; )
                m.magic = sparse_random(rng);

            for (++cnt, i = 0; i < size; ++i) {
                unsigned idx = m.index(occupancy[i]);
                if (epoch[idx] < cnt) {
                    epoch[idx] = cnt;
                    m.attacks[idx] = reference[i];
                } else if (m.attacks[idx] != reference[i]) {
                    break;
                }
            }
        }
#endif
    }
}

} // anonymous namespace

void init() {
    for (int s1 = 0; s1 < 64; ++s1) {
        for (int s2 = 0; s2 < 64; ++s2) {
            int df = std::abs(file_of(Square(s1)) - file_of(Square(s2)));
            int dr = std::abs(rank_of(Square(s1)) - rank_of(Square(s2)));
            SquareDistance[s1][s2] = std::max(df, dr);
        }
    }

    const int knight_d[8][2] = {{2,1},{2,-1},{-2,1},{-2,-1},{1,2},{1,-2},{-1,2},{-1,-2}};
    const int king_d[8][2]   = {{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};

    for (int s = 0; s < 64; ++s) {
        int f = file_of(Square(s));
        int r = rank_of(Square(s));

        Bitboard wp = 0, bp = 0;
        if (r < 7) {
            if (f > 0) wp |= square_bb(make_square(File(f - 1), Rank(r + 1)));
            if (f < 7) wp |= square_bb(make_square(File(f + 1), Rank(r + 1)));
        }
        if (r > 0) {
            if (f > 0) bp |= square_bb(make_square(File(f - 1), Rank(r - 1)));
            if (f < 7) bp |= square_bb(make_square(File(f + 1), Rank(r - 1)));
        }
        PawnAttacks[WHITE][s] = wp;
        PawnAttacks[BLACK][s] = bp;

        Bitboard kn = 0;
        for (auto& d : knight_d) {
            int nf = f + d[0], nr = r + d[1];
            if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8)
                kn |= square_bb(make_square(File(nf), Rank(nr)));
        }
        KnightAttacks[s] = kn;

        Bitboard ki = 0;
        for (auto& d : king_d) {
            int nf = f + d[0], nr = r + d[1];
            if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8)
                ki |= square_bb(make_square(File(nf), Rank(nr)));
        }
        KingAttacks[s] = ki;
    }

    init_magics(ROOK, RookTable, RookMagics);
    init_magics(BISHOP, BishopTable, BishopMagics);

    for (int s1 = 0; s1 < 64; ++s1) {
        for (int s2 = 0; s2 < 64; ++s2) {
            BetweenBB[s1][s2] = 0;
            LineBB[s1][s2] = 0;
            Square sq1 = Square(s1), sq2 = Square(s2);
            if (s1 == s2) continue;

            if (bishop_attacks_bb(sq1, 0) & square_bb(sq2)) {
                LineBB[s1][s2] = (bishop_attacks_bb(sq1, 0) & bishop_attacks_bb(sq2, 0)) | square_bb(sq1) | square_bb(sq2);
                BetweenBB[s1][s2] = bishop_attacks_bb(sq1, square_bb(sq2)) & bishop_attacks_bb(sq2, square_bb(sq1));
            } else if (rook_attacks_bb(sq1, 0) & square_bb(sq2)) {
                LineBB[s1][s2] = (rook_attacks_bb(sq1, 0) & rook_attacks_bb(sq2, 0)) | square_bb(sq1) | square_bb(sq2);
                BetweenBB[s1][s2] = rook_attacks_bb(sq1, square_bb(sq2)) & rook_attacks_bb(sq2, square_bb(sq1));
            }
        }
    }
}

} // namespace rs::Bitboards

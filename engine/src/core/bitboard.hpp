// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "types.hpp"
#include <bit>
#include <array>

// PEXT has to be requested with make PEXT=1. It is fast on Intel and on AMD Zen 3 and later, but very slow on Zen 1
// and 2, where it is microcoded. A build that merely has BMI2 available must therefore not use it on its own.
#if defined(RS_PEXT) && RS_PEXT && defined(__BMI2__) && (defined(__x86_64__) || defined(_M_X64))
    #include <immintrin.h>
    #define RS_USE_PEXT 1
#else
    #define RS_USE_PEXT 0
#endif

namespace rs {

namespace Bitboards {

constexpr Bitboard FileABB = 0x0101010101010101ULL;
constexpr Bitboard FileBBB = FileABB << 1;
constexpr Bitboard FileCBB = FileABB << 2;
constexpr Bitboard FileDBB = FileABB << 3;
constexpr Bitboard FileEBB = FileABB << 4;
constexpr Bitboard FileFBB = FileABB << 5;
constexpr Bitboard FileGBB = FileABB << 6;
constexpr Bitboard FileHBB = FileABB << 7;

constexpr Bitboard Rank1BB = 0x00000000000000FFULL;
constexpr Bitboard Rank2BB = Rank1BB << 8;
constexpr Bitboard Rank3BB = Rank1BB << 16;
constexpr Bitboard Rank4BB = Rank1BB << 24;
constexpr Bitboard Rank5BB = Rank1BB << 32;
constexpr Bitboard Rank6BB = Rank1BB << 40;
constexpr Bitboard Rank7BB = Rank1BB << 48;
constexpr Bitboard Rank8BB = Rank1BB << 56;

constexpr Bitboard square_bb(Square s) { return 1ULL << s; }
constexpr Bitboard file_bb(File f) { return FileABB << f; }
constexpr Bitboard rank_bb(Rank r) { return Rank1BB << (8 * r); }

inline int popcount(Bitboard b) {
    return std::popcount(b);
}

inline Square lsb(Bitboard b) {
    return Square(std::countr_zero(b));
}

inline Square msb(Bitboard b) {
    return Square(63 - std::countl_zero(b));
}

inline Square pop_lsb(Bitboard& b) {
    Square s = lsb(b);
    b &= b - 1;
    return s;
}

constexpr bool more_than_one(Bitboard b) {
    return b & (b - 1);
}

template<int D>
constexpr Bitboard shift(Bitboard b) {
    if constexpr (D == 8)  return b << 8;
    if constexpr (D == -8) return b >> 8;
    if constexpr (D == 1)  return (b & ~FileHBB) << 1;
    if constexpr (D == -1) return (b & ~FileABB) >> 1;
    if constexpr (D == 9)  return (b & ~FileHBB) << 9;
    if constexpr (D == 7)  return (b & ~FileABB) << 7;
    if constexpr (D == -7) return (b & ~FileHBB) >> 7;
    if constexpr (D == -9) return (b & ~FileABB) >> 9;
    return 0;
}

struct Magic {
    Bitboard* attacks;
    Bitboard  mask;
    Bitboard  magic;
    unsigned  shift;

    unsigned index(Bitboard occupied) const {
#if RS_USE_PEXT
        return static_cast<unsigned>(_pext_u64(occupied, mask));
#else
        return static_cast<unsigned>(((occupied & mask) * magic) >> shift);
#endif
    }
};

extern Bitboard PawnAttacks[COLOR_NB][SQUARE_NB];
extern Bitboard KnightAttacks[SQUARE_NB];
extern Bitboard KingAttacks[SQUARE_NB];
extern Bitboard BetweenBB[SQUARE_NB][SQUARE_NB];
extern Bitboard LineBB[SQUARE_NB][SQUARE_NB];
extern Magic    RookMagics[SQUARE_NB];
extern Magic    BishopMagics[SQUARE_NB];
extern int      SquareDistance[SQUARE_NB][SQUARE_NB];

void init();

inline Bitboard pawn_attacks_bb(Color c, Square s) { return PawnAttacks[c][s]; }
inline Bitboard knight_attacks_bb(Square s) { return KnightAttacks[s]; }
inline Bitboard king_attacks_bb(Square s) { return KingAttacks[s]; }

inline Bitboard bishop_attacks_bb(Square s, Bitboard occupied) {
    return BishopMagics[s].attacks[BishopMagics[s].index(occupied)];
}

inline Bitboard rook_attacks_bb(Square s, Bitboard occupied) {
    return RookMagics[s].attacks[RookMagics[s].index(occupied)];
}

inline Bitboard queen_attacks_bb(Square s, Bitboard occupied) {
    return bishop_attacks_bb(s, occupied) | rook_attacks_bb(s, occupied);
}

inline Bitboard attacks_bb(PieceType pt, Square s, Bitboard occupied) {
    switch (pt) {
        case KNIGHT: return knight_attacks_bb(s);
        case BISHOP: return bishop_attacks_bb(s, occupied);
        case ROOK:   return rook_attacks_bb(s, occupied);
        case QUEEN:  return queen_attacks_bb(s, occupied);
        case KING:   return king_attacks_bb(s);
        default:     return 0;
    }
}

inline Bitboard between_bb(Square s1, Square s2) { return BetweenBB[s1][s2]; }
inline Bitboard line_bb(Square s1, Square s2) { return LineBB[s1][s2]; }
inline bool aligned(Square s1, Square s2, Square s3) { return (LineBB[s1][s2] & square_bb(s3)) != 0; }
inline int distance(Square s1, Square s2) { return SquareDistance[s1][s2]; }

} // namespace Bitboards

} // namespace rs

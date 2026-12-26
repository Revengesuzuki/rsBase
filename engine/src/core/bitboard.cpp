// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "bitboard.hpp"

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
// Multipliers without a harmful collision, a1 to h8. They were found by a random search with a fixed seed, which every
// start of the engine used to repeat; init_magics() only fills the tables now, and tests/test_attacks.cpp checks them.
constexpr uint64_t RookMagicNumbers[SQUARE_NB] = {
    0x0080001820804000ULL, 0x0040004020001004ULL, 0x0200208042001008ULL, 0x0100081000050021ULL,
    0x0200042010020008ULL, 0x120002002C181045ULL, 0x0400280120921004ULL, 0x00800D0003402080ULL,
    0x0020801080204002ULL, 0x1001002040011081ULL, 0x8213004020001304ULL, 0x0082000A00421022ULL,
    0xC145000500080010ULL, 0x0E96001084020008ULL, 0x0001010001040200ULL, 0x2060802840800900ULL,
    0x0C2081800020400CULL, 0x3000404000201000ULL, 0x8002020020804012ULL, 0x0410018008001080ULL,
    0x0288808008000401ULL, 0x0001010004000802ULL, 0x0086040010018802ULL, 0x0A00020000A40AC5ULL,
    0x0080004440002000ULL, 0x8800200040005008ULL, 0x21A0080040401000ULL, 0x0000090100100020ULL,
    0x0000080100110004ULL, 0x0001000300080400ULL, 0x2080500400186B22ULL, 0x1020304200008401ULL,
    0x0200400024800089ULL, 0x4020402002401009ULL, 0x0000802004801004ULL, 0x0030008008080100ULL,
    0x1002002012000904ULL, 0x0090800400800200ULL, 0x0014021004000108ULL, 0x8000244882000104ULL,
    0x0002824000228000ULL, 0x0100201000404001ULL, 0x0181004020010010ULL, 0x0060100061030008ULL,
    0x0000080011010004ULL, 0x1080020004008080ULL, 0x1000010208040010ULL, 0x2040041142860021ULL,
    0x0880004000200040ULL, 0x140300E8820C4600ULL, 0x1081007E40200100ULL, 0x0100801000080080ULL,
    0x1408008008040080ULL, 0x2240040080020080ULL, 0x2800880142100400ULL, 0x160210508D040200ULL,
    0x8000120484204102ULL, 0xD422030082281042ULL, 0x0005108009204202ULL, 0x2008081000042101ULL,
    0x0002000850218402ULL, 0x0011000802040001ULL, 0x2108009058020104ULL, 0x0001010406482282ULL,
};
constexpr uint64_t BishopMagicNumbers[SQUARE_NB] = {
    0x0084013024088184ULL, 0x0002908505030140ULL, 0x8A14010A12110204ULL, 0x8124404188400000ULL,
    0x4002021020028008ULL, 0xC01090100800201CULL, 0x04C0A2100220A010ULL, 0x0006802402200400ULL,
    0x0000102008008890ULL, 0x80112004A4008020ULL, 0x1020110112220204ULL, 0x000004040C804812ULL,
    0x08002A1210000806ULL, 0x2902420802080400ULL, 0x0000020801041000ULL, 0x028415011090040AULL,
    0x6040802012629600ULL, 0x4010040292080500ULL, 0xC804020808001011ULL, 0x1048000104150001ULL,
    0x0002000401210002ULL, 0x0001840104200220ULL, 0x0004008080880900ULL, 0x4500280202020208ULL,
    0x9004045020608480ULL, 0x4002A000101C0480ULL, 0xC302904108080020ULL, 0x22400C0009C10021ULL,
    0x5101001011004001ULL, 0x60008D00C6010080ULL, 0x50040D01E088D002ULL, 0x0000860880820084ULL,
    0x1502202040120201ULL, 0x8108410400102400ULL, 0x0010C41000460020ULL, 0x8000020080080080ULL,
    0x0004048400420102ULL, 0x2101410200010800ULL, 0x810420A882020808ULL, 0x081081020401008CULL,
    0x240C016008001200ULL, 0x2102011008300200ULL, 0x3802082804002800ULL, 0x082A004200800804ULL,
    0x000454100C000680ULL, 0x0001201081824100ULL, 0x0084504202003843ULL, 0x04820420420D0082ULL,
    0x0942009220500808ULL, 0x8128221110080010ULL, 0x9004404424042000ULL, 0x0000000020884210ULL,
    0x01A0082042048000ULL, 0x00060863080A0881ULL, 0x0008206102020080ULL, 0x4408504080811001ULL,
    0x2011010A84844000ULL, 0x0020030401044201ULL, 0x0001000020841018ULL, 0x0220CA600C420224ULL,
    0x0020100204050400ULL, 0x1080384008010104ULL, 0x8004400248120090ULL, 0x4004041802040410ULL,
};
#endif

void init_magics(PieceType pt, Bitboard table[], Magic magics[]) {
    Bitboard* next = table;
    for (int sq_i = 0; sq_i < 64; ++sq_i) {
        Square s = Square(sq_i);
        Bitboard edges = ((Rank1BB | Rank8BB) & ~rank_bb(rank_of(s)))
                       | ((FileABB | FileHBB) & ~file_bb(file_of(s)));

        Magic& m = magics[s];
        m.mask = sliding_attack(pt, s, 0) & ~edges;
        m.shift = 64 - popcount(m.mask);
        m.attacks = next;
#if !RS_USE_PEXT
        m.magic = (pt == ROOK ? RookMagicNumbers : BishopMagicNumbers)[s];
#endif
        next += size_t(1) << popcount(m.mask);

        Bitboard b = 0;
        do {
            m.attacks[m.index(b)] = sliding_attack(pt, s, b);
            b = (b - m.mask) & m.mask;
        } while (b);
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

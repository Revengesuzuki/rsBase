// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "eval.hpp"
#include "../core/bitboard.hpp"
#include "../search/tune.hpp"
#include <array>
#include <cmath>
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <mutex>

namespace rs::Eval {

bool use_nnue = true;
EvalMode eval_mode = EvalMode::NNUE;
int nnue_weight = 70;

namespace {

// A score packs the middlegame and endgame values into one int32_t. The arithmetic goes through uint32_t to avoid
// undefined behaviour on overflow.
using Score = int32_t;

constexpr Score S(int mg, int eg) {
    return static_cast<Score>((static_cast<uint32_t>(eg) << 16) + static_cast<uint32_t>(mg));
}

constexpr int mg_val(Score s) {
    return static_cast<int16_t>(static_cast<uint16_t>(static_cast<uint32_t>(s)));
}

constexpr int eg_val(Score s) {
    return static_cast<int16_t>(static_cast<uint16_t>((static_cast<uint32_t>(s) + 0x8000U) >> 16));
}

constexpr Score scale_score(Score s, int k) {
    return S(mg_val(s) * k, eg_val(s) * k);
}

// Bitboard masks, partly filled by init()
constexpr Bitboard LightSquaresBB  = 0x55AA55AA55AA55AAULL;
constexpr Bitboard DarkSquaresBB   = ~LightSquaresBB;
constexpr Bitboard CenterFilesBB   = Bitboards::FileCBB | Bitboards::FileDBB | Bitboards::FileEBB | Bitboards::FileFBB;
constexpr Bitboard CenterSquaresBB = (Bitboards::FileDBB | Bitboards::FileEBB) & (Bitboards::Rank4BB | Bitboards::Rank5BB);
constexpr Bitboard OutpostRanksBB[COLOR_NB] = {
    Bitboards::Rank4BB | Bitboards::Rank5BB | Bitboards::Rank6BB,
    Bitboards::Rank5BB | Bitboards::Rank4BB | Bitboards::Rank3BB
};
constexpr Bitboard SpaceMaskBB[COLOR_NB] = {
    CenterFilesBB & (Bitboards::Rank2BB | Bitboards::Rank3BB | Bitboards::Rank4BB),
    CenterFilesBB & (Bitboards::Rank7BB | Bitboards::Rank6BB | Bitboards::Rank5BB)
};

Bitboard AdjacentFilesBB[FILE_NB];
Bitboard ForwardRanksBB[COLOR_NB][RANK_NB];
Bitboard ForwardFileBB[COLOR_NB][SQUARE_NB];
Bitboard PawnAttackSpanBB[COLOR_NB][SQUARE_NB];
Bitboard PassedPawnSpanBB[COLOR_NB][SQUARE_NB];
Bitboard KingRingBB[COLOR_NB][SQUARE_NB];

std::once_flag g_eval_init_once;

void init_tables() {
    std::call_once(g_eval_init_once, []() {
        for (int f = 0; f < FILE_NB; ++f) {
            Bitboard adj = 0;
            if (f > 0) adj |= Bitboards::file_bb(File(f - 1));
            if (f < 7) adj |= Bitboards::file_bb(File(f + 1));
            AdjacentFilesBB[f] = adj;
        }

        for (int r = 0; r < RANK_NB; ++r) {
            Bitboard fw = 0, fb = 0;
            for (int rk = r + 1; rk < RANK_NB; ++rk) fw |= Bitboards::rank_bb(Rank(rk));
            for (int rk = 0; rk < r; ++rk)           fb |= Bitboards::rank_bb(Rank(rk));
            ForwardRanksBB[WHITE][r] = fw;
            ForwardRanksBB[BLACK][r] = fb;
        }

        for (int s = 0; s < SQUARE_NB; ++s) {
            Square sq = Square(s);
            File f = file_of(sq);
            Rank r = rank_of(sq);
            for (Color c : {WHITE, BLACK}) {
                ForwardFileBB[c][s]    = ForwardRanksBB[c][r] & Bitboards::file_bb(f);
                PawnAttackSpanBB[c][s] = ForwardRanksBB[c][r] & AdjacentFilesBB[f];
                PassedPawnSpanBB[c][s] = ForwardFileBB[c][s] | PawnAttackSpanBB[c][s];

                Bitboard ring = Bitboards::king_attacks_bb(sq) | Bitboards::square_bb(sq);
                Bitboard fwd  = (c == WHITE) ? Bitboards::shift<8>(ring) : Bitboards::shift<-8>(ring);
                KingRingBB[c][s] = ring | fwd;
            }
        }
    });
}

// Material values and piece-square tables in centipawns (MG, EG), inspired by PeSTO and Stockfish. Index a1 = 0 .. h8
// = 63.
constexpr Score MATERIAL[PIECE_TYPE_NB] = {
    S(0, 0),
    S(95, 118),    // PAWN
    S(320, 305),   // KNIGHT
    S(335, 340),   // BISHOP
    S(500, 540),   // ROOK
    S(960, 1020),  // QUEEN
    S(0, 0)        // KING
};

constexpr int PHASE_WEIGHT[PIECE_TYPE_NB] = {0, 0, 1, 1, 2, 4, 0};

constexpr int MG_PST[PIECE_TYPE_NB][64] = {
    {},
    // PAWN (from rank 1 to rank 8, like all tables below)
    {
          0,   0,   0,   0,   0,   0,   0,   0,
        -12,   4,   2, -16, -16,   8,  10,  -8,
        -10,  -4,   2,   4,   6,   4,   2, -10,
         -8,  -2,   8,  20,  22,   6,  -4, -10,
         -4,   2,  10,  24,  26,  10,   0,  -8,
          6,  12,  20,  30,  30,  20,  10,   4,
         45,  50,  55,  60,  60,  55,  50,  45,
          0,   0,   0,   0,   0,   0,   0,   0
    },
    // KNIGHT
    {
        -50, -36, -26, -24, -24, -26, -36, -50,
        -34, -18,  -4,   2,   2,  -4, -18, -34,
        -22,   2,  12,  14,  14,  12,   2, -22,
        -18,   6,  16,  24,  24,  16,   6, -18,
        -16,   8,  20,  26,  26,  20,   8, -16,
        -22,  10,  22,  24,  24,  22,  10, -22,
        -32, -12,   2,   8,   8,   2, -12, -32,
        -48, -34, -24, -20, -20, -24, -34, -48
    },
    // BISHOP
    {
        -18, -10, -12, -10, -10, -12, -10, -18,
        -10,   8,   2,   2,   2,   2,   8, -10,
         -8,   6,  12,  10,  10,  12,   6,  -8,
         -8,   4,  10,  18,  18,  10,   4,  -8,
         -6,   8,  10,  16,  16,  10,   8,  -6,
        -10,   4,  12,  12,  12,  12,   4, -10,
        -14,  -4,   2,   2,   2,   2,  -4, -14,
        -20, -12, -10, -10, -10, -10, -12, -20
    },
    // ROOK
    {
         -4,  -2,   2,   8,   8,   2,  -2,  -4,
         -8,  -2,   0,   4,   4,   0,  -2,  -8,
         -8,  -2,   0,   2,   2,   0,  -2,  -8,
         -6,  -2,   0,   4,   4,   0,  -2,  -6,
         -4,   2,   4,   6,   6,   4,   2,  -4,
          0,   6,   8,  10,  10,   8,   6,   0,
         12,  18,  20,  22,  22,  20,  18,  12,
          6,   8,   8,  10,  10,   8,   8,   6
    },
    // QUEEN
    {
        -18, -10,  -6,  -2,  -2,  -6, -10, -18,
        -10,   0,   4,   6,   6,   4,   0, -10,
         -8,   4,   6,   6,   6,   6,   4,  -8,
         -6,   2,   6,   8,   8,   6,   2,  -6,
         -6,   2,   6,   8,   8,   6,   2,  -6,
         -8,   2,   6,   6,   6,   6,   2,  -8,
        -12,  -2,   2,   2,   2,   2,  -2, -12,
        -18, -10,  -6,  -4,  -4,  -6, -10, -18
    },
    // KING: rewards a castled king on g1, b1 or c1
    {
         18,  30,  14,  -4,  -6,   8,  32,  20,
         12,  16,   0, -12, -12,   0,  18,  14,
        -14, -22, -24, -28, -28, -24, -22, -14,
        -24, -32, -36, -42, -42, -36, -32, -24,
        -32, -40, -44, -50, -50, -44, -40, -32,
        -34, -42, -46, -52, -52, -46, -42, -34,
        -34, -42, -46, -52, -52, -46, -42, -34,
        -34, -42, -46, -52, -52, -46, -42, -34
    }
};

constexpr int EG_PST[PIECE_TYPE_NB][64] = {
    {},
    // PAWN
    {
          0,   0,   0,   0,   0,   0,   0,   0,
          4,   2,   0,  -4,  -4,   0,   2,   4,
          8,   6,   4,   2,   2,   4,   6,   8,
         16,  14,  12,  10,  10,  12,  14,  16,
         30,  28,  24,  22,  22,  24,  28,  30,
         52,  48,  44,  40,  40,  44,  48,  52,
         86,  82,  78,  74,  74,  78,  82,  86,
          0,   0,   0,   0,   0,   0,   0,   0
    },
    // KNIGHT
    {
        -40, -28, -20, -18, -18, -20, -28, -40,
        -26, -12,  -4,   0,   0,  -4, -12, -26,
        -18,  -2,  10,  14,  14,  10,  -2, -18,
        -16,   2,  14,  20,  20,  14,   2, -16,
        -16,   2,  14,  20,  20,  14,   2, -16,
        -18,  -2,  10,  14,  14,  10,  -2, -18,
        -26, -12,  -4,   0,   0,  -4, -12, -26,
        -40, -28, -20, -18, -18, -20, -28, -40
    },
    // BISHOP
    {
        -18, -12, -10,  -8,  -8, -10, -12, -18,
        -12,  -2,   0,   2,   2,   0,  -2, -12,
        -10,   0,   8,  10,  10,   8,   0, -10,
         -8,   2,  10,  14,  14,  10,   2,  -8,
         -8,   2,  10,  14,  14,  10,   2,  -8,
        -10,   0,   8,  10,  10,   8,   0, -10,
        -12,  -2,   0,   2,   2,   0,  -2, -12,
        -18, -12, -10,  -8,  -8, -10, -12, -18
    },
    // ROOK
    {
         -4,  -2,   0,   2,   2,   0,  -2,  -4,
         -4,  -2,   0,   2,   2,   0,  -2,  -4,
         -2,   0,   2,   4,   4,   2,   0,  -2,
          0,   2,   4,   6,   6,   4,   2,   0,
          4,   6,   8,  10,  10,   8,   6,   4,
          6,   8,  10,  12,  12,  10,   8,   6,
         12,  14,  16,  16,  16,  16,  14,  12,
          6,   8,   8,   8,   8,   8,   8,   6
    },
    // QUEEN
    {
        -22, -14, -10,  -8,  -8, -10, -14, -22,
        -14,  -4,   0,   2,   2,   0,  -4, -14,
        -10,   0,   8,  10,  10,   8,   0, -10,
         -8,   2,  10,  14,  14,  10,   2,  -8,
         -8,   2,  10,  14,  14,  10,   2,  -8,
        -10,   0,   8,  10,  10,   8,   0, -10,
        -14,  -4,   0,   2,   2,   0,  -4, -14,
        -22, -14, -10,  -8,  -8, -10, -14, -22
    },
    // KING: rewards a king in the centre
    {
        -46, -28, -20, -16, -16, -20, -28, -46,
        -26, -10,   0,   4,   4,   0, -10, -26,
        -18,   0,  14,  20,  20,  14,   0, -18,
        -14,   4,  20,  28,  28,  20,   4, -14,
        -14,   4,  20,  28,  28,  20,   4, -14,
        -18,   0,  14,  20,  20,  14,   0, -18,
        -26, -10,   0,   4,   4,   0, -10, -26,
        -46, -28, -20, -16, -16, -20, -28, -46
    }
};

// Mobility bonus by the number of reachable squares (MG, EG)
constexpr Score KNIGHT_MOB[9] = {
    S(-28, -32), S(-16, -18), S(-6, -8), S(0, 0),
    S(6, 6), S(12, 12), S(16, 16), S(20, 18), S(24, 20)
};

constexpr Score BISHOP_MOB[14] = {
    S(-28, -32), S(-16, -18), S(-6, -8), S(0, 0),
    S(6, 6), S(12, 12), S(17, 17), S(21, 21),
    S(24, 25), S(27, 28), S(29, 30), S(31, 32),
    S(33, 33), S(35, 34)
};

constexpr Score ROOK_MOB[15] = {
    S(-22, -26), S(-12, -14), S(-5, -6), S(0, 0),
    S(4, 6), S(8, 12), S(11, 18), S(14, 23),
    S(16, 28), S(18, 32), S(20, 35), S(21, 38),
    S(22, 40), S(23, 42), S(24, 43)
};

constexpr Score QUEEN_MOB[28] = {
    S(-16, -20), S(-10, -12), S(-5, -6), S(-2, -2),
    S(0, 0), S(2, 3), S(4, 6), S(6, 9),
    S(8, 12), S(10, 15), S(12, 18), S(13, 20),
    S(14, 22), S(15, 24), S(16, 26), S(17, 28),
    S(18, 29), S(19, 30), S(20, 31), S(20, 32),
    S(21, 33), S(21, 34), S(22, 35), S(22, 35),
    S(23, 36), S(23, 36), S(24, 37), S(24, 37)
};

// Pawn structure and passed pawns
constexpr Score CONNECTED_PAWN[RANK_NB] = {
    S(0, 0), S(4, 3), S(7, 5), S(11, 8), S(20, 16), S(38, 32), S(62, 54), S(0, 0)
};

constexpr Score PASSED_RANK[RANK_NB] = {
    S(0, 0), S(6, 12), S(10, 20), S(18, 34), S(36, 62), S(68, 108), S(115, 175), S(0, 0)
};

constexpr int KING_ATTACK_WEIGHT[PIECE_TYPE_NB] = {0, 0, 2, 2, 3, 5, 0};

// Pawn structure hash table. Every thread has its own, so no locking is needed.
constexpr size_t PAWN_HASH_SIZE = 8192;
constexpr size_t PAWN_HASH_MASK = PAWN_HASH_SIZE - 1;

struct PawnEntry {
    Key      key = 0;
    uint8_t  valid = 0;
    Score    score = 0;
    Bitboard passed_pawns[COLOR_NB] = {0, 0};
    Bitboard pawn_attacks[COLOR_NB] = {0, 0};
    Bitboard pawn_attacks_span[COLOR_NB] = {0, 0};
    uint8_t  semiopen_files[COLOR_NB] = {0, 0};
    uint8_t  pawns_on_color[COLOR_NB][2] = {{0, 0}, {0, 0}}; // [colour][0 = dark, 1 = light squares]
};

thread_local std::array<PawnEntry, PAWN_HASH_SIZE> g_pawn_table;

template<Color Us>
constexpr Bitboard pawn_attacks_all(Bitboard pawns) {
    if constexpr (Us == WHITE)
        return Bitboards::shift<7>(pawns) | Bitboards::shift<9>(pawns);
    else
        return Bitboards::shift<-9>(pawns) | Bitboards::shift<-7>(pawns);
}

template<Color Us>
constexpr Bitboard pawn_push_bb(Bitboard b) {
    if constexpr (Us == WHITE)
        return Bitboards::shift<8>(b);
    else
        return Bitboards::shift<-8>(b);
}

template<Color Us>
Score evaluate_pawns_for(const Position& pos, PawnEntry& pe) {
    constexpr Color Them = ~Us;
    Bitboard our_pawns   = pos.pieces(Us, PAWN);
    Bitboard their_pawns = pos.pieces(Them, PAWN);

    pe.passed_pawns[Us]      = 0;
    pe.pawn_attacks_span[Us] = 0;
    pe.pawns_on_color[Us][0] = static_cast<uint8_t>(Bitboards::popcount(our_pawns & DarkSquaresBB));
    pe.pawns_on_color[Us][1] = static_cast<uint8_t>(Bitboards::popcount(our_pawns & LightSquaresBB));

    uint8_t semiopen = 0;
    for (int f = 0; f < FILE_NB; ++f) {
        if ((our_pawns & Bitboards::file_bb(File(f))) == 0)
            semiopen |= static_cast<uint8_t>(1u << f);
    }
    pe.semiopen_files[Us] = semiopen;

    Score sc = 0;

    // pawn islands
    uint8_t occupied_files = static_cast<uint8_t>(~semiopen & 0xFF);
    int islands = Bitboards::popcount(static_cast<Bitboard>(occupied_files & ~(occupied_files << 1)));
    if (islands > 1)
        sc -= scale_score(S(4, 6), islands - 1);

    Bitboard their_att = pe.pawn_attacks[Them];
    Bitboard bb = our_pawns;

    while (bb) {
        Square sq = Bitboards::pop_lsb(bb);
        File f = file_of(sq);
        Rank r = relative_rank(Us, sq);
        Square stop = Square(int(sq) + pawn_push(Us));

        Bitboard neighbours = our_pawns & AdjacentFilesBB[f];
        Bitboard phalanx    = neighbours & Bitboards::rank_bb(rank_of(sq));
        Bitboard supported  = neighbours & Bitboards::pawn_attacks_bb(Them, sq);
        Bitboard opposed    = their_pawns & ForwardFileBB[Us][sq];
        Bitboard stoppers   = their_pawns & PassedPawnSpanBB[Us][sq];
        Bitboard lever      = their_pawns & Bitboards::pawn_attacks_bb(Us, sq);
        Bitboard doubled    = our_pawns & ForwardFileBB[Them][sq];

        pe.pawn_attacks_span[Us] |= PawnAttackSpanBB[Us][sq] | Bitboards::pawn_attacks_bb(Us, sq);

        // Backward pawn: no friendly pawn on the neighbouring files beside or behind it, the stop square is occupied
        // or attacked by an enemy pawn, and it has nothing to capture.
        bool backward = !(neighbours & ~ForwardRanksBB[Us][rank_of(sq)])
                     && ((their_att & Bitboards::square_bb(stop)) || (their_pawns & Bitboards::square_bb(stop)))
                     && !lever;

        if (supported || phalanx) {
            Score bonus = CONNECTED_PAWN[r];
            if (phalanx) bonus += S(4, 3);
            if (!opposed) bonus += S(4, 4);
            if (Bitboards::more_than_one(supported)) bonus += S(3, 2);
            sc += bonus;
        }
        else if (!neighbours) {
            sc -= opposed ? S(12, 16) : S(20, 20);
        }
        else if (backward) {
            sc -= opposed ? S(10, 14) : S(18, 18);
        }

        // Doubled pawns: the front pawn is penalized when a friendly pawn stands behind it on the file.
        if (doubled) {
            sc -= supported ? S(10, 18) : S(16, 26);
        }

        // passed pawn, counted only for the frontmost pawn of the file
        bool frontmost = (our_pawns & ForwardFileBB[Us][sq]) == 0;
        if (frontmost && !stoppers) {
            pe.passed_pawns[Us] |= Bitboards::square_bb(sq);
        }
        // Candidate passed pawn: nothing in front of it, every pawn that could stop it can be captured right away,
        // and at least as many friendly pawns on the neighbouring files support it from beside or behind.
        else if (frontmost && !opposed && lever && lever == stoppers
                 && Bitboards::popcount(neighbours & ~ForwardRanksBB[Us][rank_of(sq)]) >= Bitboards::popcount(stoppers)) {
            sc += S(4 + r * 2, 8 + r * 4);
        }
    }

    return sc;
}

const PawnEntry& probe_pawns(const Position& pos) {
    Key pk = pos.pawn_key();
    PawnEntry& pe = g_pawn_table[pk & PAWN_HASH_MASK];
    if (pe.valid && pe.key == pk)
        return pe;

    pe.key = pk;
    pe.valid = 1;
    pe.pawn_attacks[WHITE] = pawn_attacks_all<WHITE>(pos.pieces(WHITE, PAWN));
    pe.pawn_attacks[BLACK] = pawn_attacks_all<BLACK>(pos.pieces(BLACK, PAWN));

    Score w_sc = evaluate_pawns_for<WHITE>(pos, pe);
    Score b_sc = evaluate_pawns_for<BLACK>(pos, pe);
    pe.score = w_sc - b_sc;
    return pe;
}

// King shelter and pawn storm
template<Color Us>
Score evaluate_shelter_storm(const Position& pos, Square ksq) {
    constexpr Color Them = ~Us;
    int mg = 0;

    Bitboard our_pawns   = pos.pieces(Us, PAWN);
    Bitboard their_pawns = pos.pieces(Them, PAWN);

    // the king's rank and everything in front of it, seen from Us
    Bitboard in_front_or_same = ~ForwardRanksBB[Them][rank_of(ksq)];

    int center_f = std::clamp(int(file_of(ksq)), 1, 6);
    for (int f = center_f - 1; f <= center_f + 1; ++f) {
        Bitboard fbb = Bitboards::file_bb(File(f)) & in_front_or_same;

        // the nearest friendly pawn that shelters the king
        Bitboard own_f = our_pawns & fbb;
        int own_rank = 0;
        if (own_f) {
            Square psq = (Us == WHITE) ? Bitboards::lsb(own_f) : Bitboards::msb(own_f);
            own_rank = relative_rank(Us, psq); // 1 = rank 2, 2 = rank 3, ...
        }

        if (own_rank == 1)      mg += 16;
        else if (own_rank == 2) mg += 8;
        else if (own_rank == 3) mg -= 4;
        else                    mg -= (f == file_of(ksq) ? 30 : 20);

        // the nearest enemy pawn storming the king
        Bitboard enemy_f = their_pawns & fbb;
        if (enemy_f) {
            Square esq = (Us == WHITE) ? Bitboards::lsb(enemy_f) : Bitboards::msb(enemy_f);
            int enemy_rank = relative_rank(Us, esq); // 2 = our 3rd rank, 3 = our 4th, 4 = our 5th
            bool blocked = (own_rank > 0 && own_rank == enemy_rank - 1);
            if (enemy_rank == 2)      mg -= blocked ? 10 : 24;
            else if (enemy_rank == 3) mg -= blocked ? 6  : 14;
            else if (enemy_rank == 4) mg -= blocked ? 2  : 6;
        }
    }

    // an uncastled king in the centre while the enemy has a queen
    if (file_of(ksq) >= FILE_D && file_of(ksq) <= FILE_E && relative_rank(Us, ksq) == RANK_1) {
        if (pos.pieces(Them, QUEEN)) {
            int rights = (Us == WHITE) ? WHITE_CASTLING : BLACK_CASTLING;
            if ((pos.castling_rights() & rights) == 0)
                mg -= 26;
            else
                mg -= 8;
        }
    }

    return S(mg, 0);
}

// The evaluation itself. With Trace it also records the value of every term.
template<bool Trace>
Value evaluate_impl(const Position& pos, EvalTrace* trace) {
    init_tables();

    const PawnEntry& pe = probe_pawns(pos);

    Bitboard occ = pos.pieces();
    Bitboard all_pawns = pos.pieces(PAWN);
    int total_pawns = Bitboards::popcount(all_pawns);

    // attack maps for mobility, king safety and threats
    Bitboard attacked_by[COLOR_NB][PIECE_TYPE_NB] = {};
    Bitboard attacked_by_all[COLOR_NB] = {};
    Bitboard attacked_by2[COLOR_NB] = {};

    int king_attackers_count[COLOR_NB] = {0, 0};
    int king_attack_weight[COLOR_NB]   = {0, 0};
    int king_ring_attacks[COLOR_NB]    = {0, 0};

    Square ksq[COLOR_NB] = {pos.king_square(WHITE), pos.king_square(BLACK)};
    Bitboard king_ring[COLOR_NB] = {
        KingRingBB[WHITE][ksq[WHITE]],
        KingRingBB[BLACK][ksq[BLACK]]
    };

    for (Color c : {WHITE, BLACK}) {
        attacked_by[c][PAWN] = pe.pawn_attacks[c];
        attacked_by[c][KING] = Bitboards::king_attacks_bb(ksq[c]);
        attacked_by2[c]      = attacked_by[c][PAWN] & attacked_by[c][KING];
        attacked_by_all[c]   = attacked_by[c][PAWN] | attacked_by[c][KING];
    }

    auto record_attack = [&](Color c, PieceType pt, Bitboard att) {
        attacked_by2[c]    |= attacked_by_all[c] & att;
        attacked_by[c][pt] |= att;
        attacked_by_all[c] |= att;

        Color opp = ~c;
        Bitboard kr = att & king_ring[opp];
        if (kr) {
            king_attackers_count[opp]++;
            king_attack_weight[opp] += KING_ATTACK_WEIGHT[pt];
            king_ring_attacks[opp]  += Bitboards::popcount(kr);
        }
    };

    Score sc_mat_pst = 0;
    Score sc_pawns   = pe.score;
    Score sc_passed  = 0;
    Score sc_mob     = 0;
    Score sc_pieces  = 0;
    Score sc_king    = 0;
    Score sc_space   = 0;
    Score sc_threats = 0;

    int phase = 0;

    // 1. Material, piece-square tables, piece placement and mobility
    for (Color us : {WHITE, BLACK}) {
        Color them = ~us;
        int sign = (us == WHITE) ? 1 : -1;

        Bitboard own_occ    = pos.pieces(us);
        Bitboard own_pawns  = pos.pieces(us, PAWN);
        Bitboard their_pawns = pos.pieces(them, PAWN);

        // Squares that count for mobility: not attacked by enemy pawns, not our king's square, not a blocked pawn of
        // ours
        Bitboard blocked_pawns = (us == WHITE)
            ? (own_pawns & Bitboards::shift<-8>(occ))
            : (own_pawns & Bitboards::shift<8>(occ));
        Bitboard mob_area = ~(pe.pawn_attacks[them] | blocked_pawns | Bitboards::square_bb(ksq[us]));

        Bitboard outpost_squares = OutpostRanksBB[us] & ~pe.pawn_attacks_span[them];
        Bitboard behind_pawn = (us == WHITE) ? Bitboards::shift<-8>(own_pawns) : Bitboards::shift<8>(own_pawns);

        // Pawns
        Bitboard bb = own_pawns;
        while (bb) {
            Square sq = Bitboards::pop_lsb(bb);
            Square rsq = relative_square(us, sq);
            sc_mat_pst += sign * (MATERIAL[PAWN] + S(MG_PST[PAWN][rsq], EG_PST[PAWN][rsq]));
        }

        // King
        {
            Square rsq = relative_square(us, ksq[us]);
            sc_mat_pst += sign * S(MG_PST[KING][rsq], EG_PST[KING][rsq]);
        }

        // Knights
        bb = pos.pieces(us, KNIGHT);
        while (bb) {
            Square sq = Bitboards::pop_lsb(bb);
            phase += PHASE_WEIGHT[KNIGHT];
            Square rsq = relative_square(us, sq);
            sc_mat_pst += sign * (MATERIAL[KNIGHT] + S(MG_PST[KNIGHT][rsq], EG_PST[KNIGHT][rsq]));

            Bitboard att = Bitboards::knight_attacks_bb(sq);
            record_attack(us, KNIGHT, att);

            int mob = Bitboards::popcount(att & mob_area & ~own_occ);
            sc_mob += sign * KNIGHT_MOB[mob];

            // knights gain value with more pawns on the board
            sc_pieces += sign * S((total_pawns - 10) * 2, (total_pawns - 10) * 2);

            // Outpost
            Bitboard sqbb = Bitboards::square_bb(sq);
            if (sqbb & outpost_squares) {
                bool defended = (sqbb & pe.pawn_attacks[us]) != 0;
                bool central  = (sqbb & CenterFilesBB) != 0;
                if (defended)
                    sc_pieces += sign * (central ? S(34, 24) : S(20, 14));
                else
                    sc_pieces += sign * (central ? S(14, 10) : S(8, 6));
            }

            // behind a friendly pawn
            if ((sqbb & behind_pawn) && relative_rank(us, sq) <= RANK_4)
                sc_pieces += sign * S(8, 4);

            // close to its own king
            int kdist = Bitboards::distance(sq, ksq[us]);
            sc_pieces -= sign * S(kdist * 2, kdist);
        }

        // Bishops
        bb = pos.pieces(us, BISHOP);
        Bitboard our_bishops = bb;
        while (bb) {
            Square sq = Bitboards::pop_lsb(bb);
            phase += PHASE_WEIGHT[BISHOP];
            Square rsq = relative_square(us, sq);
            sc_mat_pst += sign * (MATERIAL[BISHOP] + S(MG_PST[BISHOP][rsq], EG_PST[BISHOP][rsq]));

            // the own queen does not block the bishop
            Bitboard att = Bitboards::bishop_attacks_bb(sq, occ ^ pos.pieces(us, QUEEN));
            record_attack(us, BISHOP, Bitboards::bishop_attacks_bb(sq, occ));

            int mob = std::min(13, Bitboards::popcount(att & mob_area & ~own_occ));
            sc_mob += sign * BISHOP_MOB[mob];

            // bad bishop: own pawns on squares of its colour
            Bitboard sqbb = Bitboards::square_bb(sq);
            int sq_color = (sqbb & LightSquaresBB) ? 1 : 0;
            int same_color_pawns = pe.pawns_on_color[us][sq_color];
            sc_pieces -= sign * scale_score(S(3, 5), same_color_pawns);

            // a long diagonal that reaches at least two central squares
            if (Bitboards::more_than_one(Bitboards::bishop_attacks_bb(sq, all_pawns) & CenterSquaresBB))
                sc_pieces += sign * S(14, 6);

            // Bishop outpost
            if (sqbb & outpost_squares) {
                bool defended = (sqbb & pe.pawn_attacks[us]) != 0;
                if (defended)
                    sc_pieces += sign * ((sqbb & CenterFilesBB) ? S(20, 14) : S(12, 8));
            }

            // a bishop trapped on a7 or h7 (a2 or h2 for Black) behind an enemy pawn on b6 or g6
            Rank rr = relative_rank(us, sq);
            if (rr == RANK_7) {
                if (file_of(sq) == FILE_A && (their_pawns & Bitboards::square_bb(relative_square(us, SQ_B6))))
                    sc_pieces -= sign * S(60, 60);
                if (file_of(sq) == FILE_H && (their_pawns & Bitboards::square_bb(relative_square(us, SQ_G6))))
                    sc_pieces -= sign * S(60, 60);
            }
        }
        // bishop pair: one light-squared and one dark-squared bishop
        if ((our_bishops & LightSquaresBB) && (our_bishops & DarkSquaresBB)) {
            int open_bonus = std::max(0, 16 - total_pawns);
            sc_pieces += sign * S(34 + open_bonus, 52 + open_bonus * 2);
        }

        // Rooks
        bb = pos.pieces(us, ROOK);
        Bitboard our_rooks = bb;
        while (bb) {
            Square sq = Bitboards::pop_lsb(bb);
            phase += PHASE_WEIGHT[ROOK];
            Square rsq = relative_square(us, sq);
            sc_mat_pst += sign * (MATERIAL[ROOK] + S(MG_PST[ROOK][rsq], EG_PST[ROOK][rsq]));

            // own rooks and queen do not block the rook
            Bitboard xray_occ = occ ^ pos.pieces(us, ROOK, QUEEN);
            Bitboard att = Bitboards::rook_attacks_bb(sq, xray_occ);
            record_attack(us, ROOK, Bitboards::rook_attacks_bb(sq, occ));

            int mob = std::min(14, Bitboards::popcount(att & mob_area & ~own_occ));
            sc_mob += sign * ROOK_MOB[mob];

            File f = file_of(sq);
            Bitboard fbb = Bitboards::file_bb(f);
            bool own_semi  = (pe.semiopen_files[us]   & (1u << f)) != 0;
            bool opp_semi  = (pe.semiopen_files[them] & (1u << f)) != 0;
            if (own_semi) {
                if (opp_semi) {
                    sc_pieces += sign * S(26, 14); // Open file
                    // doubled rooks on an open file
                    if (Bitboards::more_than_one(our_rooks & fbb))
                        sc_pieces += sign * S(10, 6);
                } else {
                    sc_pieces += sign * S(13, 8);  // Semi-open file
                }
            }

            // on the same file as the enemy queen
            if (pos.pieces(them, QUEEN) & fbb)
                sc_pieces += sign * S(10, 4);

            // on the 7th rank, when the enemy king is on the 8th or enemy pawns are on the 7th
            if (relative_rank(us, sq) == RANK_7) {
                if (relative_rank(us, ksq[them]) == RANK_8
                    || (their_pawns & Bitboards::rank_bb(us == WHITE ? RANK_7 : RANK_2))) {
                    sc_pieces += sign * S(24, 34);
                }
            }

            // A rook shut in by its own uncastled king: the rook stands between the king and the edge and can no
            // longer castle.
            if (relative_rank(us, ksq[us]) == RANK_1 && relative_rank(us, sq) <= RANK_2) {
                int kf = file_of(ksq[us]);
                int rf = file_of(sq);
                int rights = pos.castling_rights();
                bool trapped_ks = (kf >= FILE_F && rf > kf && !(rights & (us == WHITE ? WHITE_OO : BLACK_OO)));
                bool trapped_qs = (kf <= FILE_C && rf < kf && !(rights & (us == WHITE ? WHITE_OOO : BLACK_OOO)));
                if (trapped_ks || trapped_qs)
                    sc_pieces -= sign * S(45, 10);
            }
        }

        // Queens
        bb = pos.pieces(us, QUEEN);
        while (bb) {
            Square sq = Bitboards::pop_lsb(bb);
            phase += PHASE_WEIGHT[QUEEN];
            Square rsq = relative_square(us, sq);
            // unsigned, because a board from a FEN can hold so many queens that the sum leaves the range of an int
            sc_mat_pst = int(unsigned(sc_mat_pst) + unsigned(sign * (MATERIAL[QUEEN] + S(MG_PST[QUEEN][rsq], EG_PST[QUEEN][rsq]))));

            Bitboard att = Bitboards::queen_attacks_bb(sq, occ);
            record_attack(us, QUEEN, att);

            int mob = std::min(27, Bitboards::popcount(att & mob_area & ~own_occ));
            sc_mob += sign * QUEEN_MOB[mob];

            // the queen came out early while at least two minor pieces are still on the back rank
            if (relative_rank(us, sq) >= RANK_3) {
                Bitboard back_rank = Bitboards::rank_bb(us == WHITE ? RANK_1 : RANK_8);
                int undeveloped = Bitboards::popcount(pos.pieces(us, KNIGHT, BISHOP) & back_rank);
                if (undeveloped >= 2)
                    sc_pieces -= sign * S(undeveloped * 7, 0);
            }

            // an enemy rook or bishop on the same line as the queen, whatever stands in between (a discovered attack
            // may follow)
            Bitboard enemy_sliders = pos.pieces(them, ROOK, BISHOP);
            if (enemy_sliders) {
                Bitboard q_rays = (Bitboards::rook_attacks_bb(sq, 0) & pos.pieces(them, ROOK))
                                | (Bitboards::bishop_attacks_bb(sq, 0) & pos.pieces(them, BISHOP));
                if (q_rays)
                    sc_pieces -= sign * S(8, 4);
            }
        }
    }

    // 2. Passed pawns
    for (Color us : {WHITE, BLACK}) {
        Color them = ~us;
        int sign = (us == WHITE) ? 1 : -1;

        Bitboard passers = pe.passed_pawns[us];
        while (passers) {
            Square sq = Bitboards::pop_lsb(passers);
            Rank r = relative_rank(us, sq);
            Square stop = Square(int(sq) + pawn_push(us));
            Bitboard stop_bb = Bitboards::square_bb(stop);
            Bitboard ahead = ForwardFileBB[us][sq];
            Bitboard behind = ForwardFileBB[them][sq];

            Score bonus = PASSED_RANK[r];

            // protected by a pawn
            if (Bitboards::square_bb(sq) & pe.pawn_attacks[us])
                bonus += S(8 + r * 3, 12 + r * 5);

            // a passed pawn on a neighbouring file
            if (pe.passed_pawns[us] & AdjacentFilesBB[file_of(sq)])
                bonus += S(6 + r * 2, 10 + r * 4);

            // distance of the kings, which matters in the endgame and more on higher ranks
            int w_rr = std::max(0, int(r) - 1);
            if (w_rr > 0) {
                int dist_them = Bitboards::distance(ksq[them], stop);
                int dist_us   = Bitboards::distance(ksq[us], stop);
                bonus += S(0, w_rr * (dist_them * 5 - dist_us * 2));
            }

            bool blocked = (occ & stop_bb) != 0;
            if (!blocked) {
                bool safe_stop = (attacked_by_all[them] & stop_bb) == 0;
                bool clear_path = (ahead & occ) == 0;
                if (clear_path && (ahead & attacked_by_all[them]) == 0)
                    bonus += S(w_rr * 5, w_rr * 14);
                else if (safe_stop)
                    bonus += S(w_rr * 3, w_rr * 8);
                else
                    bonus += S(w_rr * 1, w_rr * 3);
            } else {
                // blocked by an enemy piece
                if (pos.pieces(them) & stop_bb)
                    bonus -= S(w_rr * 2, w_rr * 6);
            }

            // Tarrasch rule: a rook of ours behind the passed pawn
            if (pos.pieces(us, ROOK) & behind)
                bonus += S(8, 22);
            if (pos.pieces(them, ROOK) & behind)
                bonus -= S(8, 22);

            // Rule of the square: the defender has only king and pawns, the path is free and the king comes too late.
            if (!pos.has_non_pawn_material(them) && (ahead & occ) == 0) {
                Square promo_sq = make_square(file_of(sq), us == WHITE ? RANK_8 : RANK_1);
                int steps = 7 - int(r);
                if (r == RANK_2) steps = 5; // the double step saves a move
                int kdist = Bitboards::distance(ksq[them], promo_sq);
                if (pos.side_to_move() != us) kdist -= 1;
                if (kdist > steps)
                    bonus += S(0, 320);
            }

            sc_passed += sign * bonus;
        }
    }

    // 3. King safety: shelter, pawn storm, attacks on the king zone, safe checks
    sc_king += evaluate_shelter_storm<WHITE>(pos, ksq[WHITE]);
    sc_king -= evaluate_shelter_storm<BLACK>(pos, ksq[BLACK]);

    for (Color us : {WHITE, BLACK}) {
        Color them = ~us;
        int sign = (us == WHITE) ? 1 : -1;

        bool enemy_has_queen = pos.pieces(them, QUEEN) != 0;
        if (king_attackers_count[us] >= 2 || (king_attackers_count[us] >= 1 && enemy_has_queen)) {
            // weak squares: attacked by the enemy, and defended at most once, by our king or queen
            Bitboard weak = attacked_by_all[them] & ~attacked_by2[us]
                          & (~attacked_by_all[us] | attacked_by[us][KING] | attacked_by[us][QUEEN]);

            // squares from which an enemy piece could safely give check
            Bitboard safe = ~pos.pieces(them) & (~attacked_by_all[us] | (weak & attacked_by2[them]));

            Bitboard rook_checks   = Bitboards::rook_attacks_bb(ksq[us], occ);
            Bitboard bishop_checks = Bitboards::bishop_attacks_bb(ksq[us], occ);
            Bitboard knight_checks = Bitboards::knight_attacks_bb(ksq[us]);

            int safe_check_score = 0;
            if ((rook_checks | bishop_checks) & attacked_by[them][QUEEN] & safe)
                safe_check_score += 14;
            if (rook_checks & attacked_by[them][ROOK] & safe)
                safe_check_score += 10;
            if (bishop_checks & attacked_by[them][BISHOP] & safe)
                safe_check_score += 6;
            if (knight_checks & attacked_by[them][KNIGHT] & safe)
                safe_check_score += 8;

            // open and half-open files around our king
            int open_near_king = 0;
            int kf = std::clamp(int(file_of(ksq[us])), 1, 6);
            for (int f = kf - 1; f <= kf + 1; ++f) {
                if (pe.semiopen_files[us] & (1u << f)) open_near_king++;
            }

            int danger = king_attack_weight[us] * 10
                       + king_ring_attacks[us] * 4
                       + safe_check_score * 4
                       + open_near_king * 10
                       - (enemy_has_queen ? 0 : 35);

            if (danger > 0) {
                int mg_pen = std::min(450, (danger * danger) / 96);
                int eg_pen = std::min(120, danger / 2);
                sc_king -= sign * S(mg_pen, eg_pen);
            }
        }
    }

    // 4. Space (middlegame only)
    if (phase >= 12) {
        for (Color us : {WHITE, BLACK}) {
            Color them = ~us;
            int sign = (us == WHITE) ? 1 : -1;

            Bitboard safe_space = SpaceMaskBB[us] & ~pos.pieces(us, PAWN) & ~pe.pawn_attacks[them];
            Bitboard behind1 = (us == WHITE)
                ? Bitboards::shift<-8>(pos.pieces(us, PAWN))
                : Bitboards::shift<8>(pos.pieces(us, PAWN));
            Bitboard behind2 = (us == WHITE)
                ? Bitboards::shift<-8>(behind1)
                : Bitboards::shift<8>(behind1);
            Bitboard behind = behind1 | behind2;

            int bonus_squares = Bitboards::popcount(safe_space) + Bitboards::popcount(safe_space & behind);
            int weight = std::max(0, Bitboards::popcount(pos.pieces(us)) - 3);
            int space_mg = (bonus_squares * weight) / 16;
            sc_space += sign * S(space_mg, 0);
        }
    }

    // 5. Threats
    for (Color us : {WHITE, BLACK}) {
        Color them = ~us;
        int sign = (us == WHITE) ? 1 : -1;

        Bitboard their_non_pawns = pos.pieces(them) ^ pos.pieces(them, PAWN) ^ Bitboards::square_bb(ksq[them]);

        // enemy pieces attacked by our pawns
        Bitboard pawn_threats = pe.pawn_attacks[us] & their_non_pawns;
        if (pawn_threats)
            sc_threats += sign * scale_score(S(46, 36), Bitboards::popcount(pawn_threats));

        // safe pawn pushes that would attack an enemy piece
        Bitboard push_targets = (us == WHITE)
            ? (Bitboards::shift<8>(pos.pieces(us, PAWN)) & ~occ)
            : (Bitboards::shift<-8>(pos.pieces(us, PAWN)) & ~occ);
        push_targets &= ~pe.pawn_attacks[them] & (attacked_by_all[us] | ~attacked_by_all[them]);
        Bitboard push_attacks = (us == WHITE)
            ? pawn_attacks_all<WHITE>(push_targets)
            : pawn_attacks_all<BLACK>(push_targets);
        Bitboard safe_push_threats = push_attacks & their_non_pawns;
        if (safe_push_threats)
            sc_threats += sign * scale_score(S(16, 12), Bitboards::popcount(safe_push_threats));

        // enemy rooks and queens attacked by our minor pieces
        Bitboard minor_att = attacked_by[us][KNIGHT] | attacked_by[us][BISHOP];
        Bitboard minor_threats = minor_att & pos.pieces(them, ROOK, QUEEN);
        if (minor_threats)
            sc_threats += sign * scale_score(S(28, 22), Bitboards::popcount(minor_threats));

        // enemy queen attacked by our rooks
        if (attacked_by[us][ROOK] & pos.pieces(them, QUEEN))
            sc_threats += sign * S(26, 20);

        // hanging enemy pieces: attacked by us and not defended
        Bitboard hanging = their_non_pawns & attacked_by_all[us] & ~attacked_by_all[them];
        if (hanging)
            sc_threats += sign * scale_score(S(24, 18), Bitboards::popcount(hanging));
    }

    // 6. Blending by game phase, endgame scaling, mop-up and fifty-move damping
    Score total = sc_mat_pst + sc_pawns + sc_passed + sc_mob + sc_pieces + sc_king + sc_space + sc_threats;

    int clamped_phase = std::min(phase, 24);
    int mg = mg_val(total);
    int eg = eg_val(total);
    int eval = (mg * clamped_phase + eg * (24 - clamped_phase)) / 24;

    auto only_same_color_bishops = [&](Color c) -> bool {
        Bitboard bs = pos.pieces(c, BISHOP);
        if (!bs) return false;
        if (pos.pieces(c, PAWN) | pos.pieces(c, KNIGHT) | pos.pieces(c, ROOK) | pos.pieces(c, QUEEN))
            return false;
        return !((bs & LightSquaresBB) && (bs & DarkSquaresBB));
    };

    // mop-up against a lone king: drive it to the edge
    int mopup = 0;
    {
        Color strong = (eval >= 0) ? WHITE : BLACK;
        Color weak   = ~strong;
        if (pos.pieces(weak) == Bitboards::square_bb(ksq[weak])) {
            int npm_s = Bitboards::popcount(pos.pieces(strong, KNIGHT)) * 320
                      + Bitboards::popcount(pos.pieces(strong, BISHOP)) * 330
                      + Bitboards::popcount(pos.pieces(strong, ROOK))   * 500
                      + Bitboards::popcount(pos.pieces(strong, QUEEN))  * 950;
            bool can_mate = (npm_s >= 500)
                         && !only_same_color_bishops(strong)
                         && !(npm_s == 640 && pos.pieces(strong, KNIGHT) && !pos.pieces(strong, BISHOP)
                              && !pos.pieces(strong, PAWN));
            if (can_mate) {
                int wf = file_of(ksq[weak]), wr = rank_of(ksq[weak]);
                int sf = file_of(ksq[strong]), sr = rank_of(ksq[strong]);
                int center_dist = std::max(3 - wf, wf - 4) + std::max(3 - wr, wr - 4);
                int manhattan   = std::abs(wf - sf) + std::abs(wr - sr);
                int m = center_dist * 22 + (14 - manhattan) * 8;
                mopup = (strong == WHITE) ? m : -m;
                eval += mopup;
            }
        }
    }

    // endgame scale factor (64 = unchanged)
    int scale = 64;
    {
        Color strong = (eval >= 0) ? WHITE : BLACK;
        Color weak   = ~strong;

        int npm_s = Bitboards::popcount(pos.pieces(strong, KNIGHT)) * 320
                  + Bitboards::popcount(pos.pieces(strong, BISHOP)) * 330
                  + Bitboards::popcount(pos.pieces(strong, ROOK))   * 500
                  + Bitboards::popcount(pos.pieces(strong, QUEEN))  * 950;
        int npm_w = Bitboards::popcount(pos.pieces(weak, KNIGHT))   * 320
                  + Bitboards::popcount(pos.pieces(weak, BISHOP))   * 330
                  + Bitboards::popcount(pos.pieces(weak, ROOK))     * 500
                  + Bitboards::popcount(pos.pieces(weak, QUEEN))    * 950;

        // opposite-coloured bishops with no other pieces
        if (npm_s == 330 && npm_w == 330
            && pos.pieces(WHITE, BISHOP) && pos.pieces(BLACK, BISHOP)) {
            bool wb_light = (pos.pieces(WHITE, BISHOP) & LightSquaresBB) != 0;
            bool bb_light = (pos.pieces(BLACK, BISHOP) & LightSquaresBB) != 0;
            if (wb_light != bb_light) {
                int passer_cnt = Bitboards::popcount(pe.passed_pawns[strong]);
                scale = (passer_cnt >= 2) ? 40 : 30;
            }
        }

        // king, bishop and rook pawns against a lone king, where the bishop does not control the promotion square: a
        // draw
        if (npm_s == 330 && pos.pieces(strong, BISHOP) && npm_w == 0 && pos.pieces(weak, PAWN) == 0) {
            Bitboard sp = pos.pieces(strong, PAWN);
            if (sp && ((sp & ~Bitboards::FileABB) == 0 || (sp & ~Bitboards::FileHBB) == 0)) {
                File pf = (sp & Bitboards::FileABB) ? FILE_A : FILE_H;
                Square promo_sq = make_square(pf, strong == WHITE ? RANK_8 : RANK_1);
                bool bishop_light = (pos.pieces(strong, BISHOP) & LightSquaresBB) != 0;
                bool promo_light  = (Bitboards::square_bb(promo_sq) & LightSquaresBB) != 0;
                if (bishop_light != promo_light) {
                    int wdist = Bitboards::distance(ksq[weak], promo_sq);
                    if (wdist <= 1)
                        scale = 0;
                    else if (wdist == 2)
                        scale = std::min(scale, 8);
                }
            }
        }

        // the stronger side has no pawns: can it still mate?
        if (pos.pieces(strong, PAWN) == 0) {
            if (npm_s < 400 || only_same_color_bishops(strong)) {
                scale = 0; // a lone minor piece or bishops of one colour cannot force mate
            } else if (npm_s == 640 && pos.pieces(strong, KNIGHT) && !pos.pieces(strong, BISHOP) && npm_w == 0) {
                scale = 0; // two knights cannot force mate against a lone king
            } else if (npm_s - npm_w <= 350) {
                scale = std::min(scale, 12); // for example KR vs KB, KR vs KN or KBN vs KB
            }
        }
    }

    eval = (eval * scale) / 64;

    int rule50 = pos.rule50_count();
    int rule50_pct = 100;
    if (rule50 > 20) {
        int num = std::max(0, 200 - rule50);
        eval = (eval * num) / 200;
        rule50_pct = (num * 100) / 200;
    }

    constexpr int TEMPO = 12;
    Value stm_eval = (pos.side_to_move() == WHITE ? eval : -eval) + TEMPO;
    stm_eval = std::clamp<Value>(stm_eval, -VALUE_TB_WIN + 100, VALUE_TB_WIN - 100);

    if constexpr (Trace) {
        if (trace) {
            trace->material_pst = {mg_val(sc_mat_pst), eg_val(sc_mat_pst)};
            trace->pawns        = {mg_val(sc_pawns),   eg_val(sc_pawns)};
            trace->passed       = {mg_val(sc_passed),  eg_val(sc_passed)};
            trace->mobility     = {mg_val(sc_mob),     eg_val(sc_mob)};
            trace->pieces       = {mg_val(sc_pieces),  eg_val(sc_pieces)};
            trace->king_safety  = {mg_val(sc_king),    eg_val(sc_king)};
            trace->space        = {mg_val(sc_space),   eg_val(sc_space)};
            trace->threats      = {mg_val(sc_threats), eg_val(sc_threats)};
            trace->mopup        = mopup;
            trace->phase        = clamped_phase;
            trace->scale_factor = scale;
            trace->rule50_scale = rule50_pct;
            trace->total_white  = eval;
            trace->total_stm    = stm_eval;
        }
    }

    return stm_eval;
}

} // anonymous namespace

void init() {
    init_tables();
}

bool needs_nnue_accumulator() {
    if (!use_nnue || eval_mode == EvalMode::CLASSICAL) return false;
    // The built-in net is only a stand-in for a missing file and weaker than the classical evaluation.
    return NNUE::global_network().is_external() && (eval_mode == EvalMode::NNUE || nnue_weight > 0);
}

constexpr Value VALUE_KNOWN_WIN = 10000;

Value shown(Value v) {
    if (!needs_nnue_accumulator() || std::abs(v) >= VALUE_KNOWN_WIN) return v;
    return static_cast<Value>(v * Tune::ShownScale / 100);
}

// A lone king against mating material (KQK, KRK, KBNK, two bishops, and the same with extra pieces or pawns). The net
// has hardly seen such positions and gives an almost flat score, which leaves the search without direction (K+Q vs K
// could stall at depth 15). A fixed rule is used instead: a known win plus material, plus a bonus for pushing the
// weak king to the edge (for bishop and knight to the right corner) and for bringing the kings together.
// Returns false when the position is not of this kind. The value is from the side to move's point of view.

bool lone_king_eval(const Position& pos, Value& out) {
    Color weak;
    if (pos.pieces(WHITE) == pos.pieces(WHITE, KING)) weak = WHITE;
    else if (pos.pieces(BLACK) == pos.pieces(BLACK, KING)) weak = BLACK;
    else return false;
    const Color strong = ~weak;
    if (pos.pieces(strong) == pos.pieces(strong, KING)) return false;   // bare kings are handled by the draw rules

    const int q = Bitboards::popcount(pos.pieces(strong, QUEEN));
    const int r = Bitboards::popcount(pos.pieces(strong, ROOK));
    const int b = Bitboards::popcount(pos.pieces(strong, BISHOP));
    const int n = Bitboards::popcount(pos.pieces(strong, KNIGHT));
    const int p = Bitboards::popcount(pos.pieces(strong, PAWN));
    const Bitboard bishops = pos.pieces(strong, BISHOP);
    const bool both_bishop_colors = (bishops & LightSquaresBB) && (bishops & DarkSquaresBB);
    // Only material that forces mate without promoting a pawn. Everything else keeps the normal evaluation.
    const bool forced = q > 0 || r > 0 || both_bishop_colors || (b > 0 && n > 0) || n >= 3;
    if (!forced) return false;

    const Square wk = pos.king_square(weak);
    const Square sk = pos.king_square(strong);
    const int wf = file_of(wk), wr = rank_of(wk);
    // 0 on the four centre squares, 6 in a corner
    const int center_dist = std::max(3 - wf, wf - 4) + std::max(3 - wr, wr - 4);
    int push = 20 * center_dist;
    if (q == 0 && r == 0 && n > 0 && b > 0 && !both_bishop_colors) {
        // Bishop and knight can only mate in a corner of the bishop's colour. This measures how far the weak king is
        // from the long diagonal that joins the two wrong corners: 0 on the diagonal, 7 in a right corner. Every step
        // along an edge towards the right corner adds one, so the search always has a gradient. The king's distance
        // to the corner would have large flat areas.
        const bool dark = (bishops & DarkSquaresBB) != 0;   // with a dark-squared bishop a1 and h8 are the right corners
        const int f = dark ? wf : 7 - wf;
        const int to_corner = std::abs(7 - wr - f);          // 0..7
        push = 420 * to_corner;
    }
    const int close = 140 - 20 * Bitboards::distance(wk, sk);   // 0..120 for distance 1..7

    const int material = 950 * q + 500 * r + 330 * b + 320 * n + 100 * p;
    Value v = static_cast<Value>(VALUE_KNOWN_WIN + material + push + close);
    out = pos.side_to_move() == strong ? v : -v;
    return true;
}

Value evaluate_classical(const Position& pos) {
    Value v;
    if (lone_king_eval(pos, v)) return v;
    return evaluate_impl<false>(pos, nullptr);
}

EvalTrace evaluate_trace(const Position& pos) {
    EvalTrace tr;
    evaluate_impl<true>(pos, &tr);
    return tr;
}

std::string trace_eval(const Position& pos) {
    EvalTrace tr = evaluate_trace(pos);
    std::ostringstream os;
    auto row = [&](const char* name, const EvalTerm& t) {
        int tapered = (t.mg * tr.phase + t.eg * (24 - tr.phase)) / 24;
        os << "  " << std::left << std::setw(18) << name
           << " | " << std::right << std::setw(7) << t.mg
           << " | " << std::right << std::setw(7) << t.eg
           << " | " << std::right << std::setw(7) << tapered << "\n";
    };

    os << "Positional Evaluation Breakdown (White perspective, cp):\n";
    os << "  Term               |      MG |      EG | Tapered\n";
    os << "  -------------------+---------+---------+--------\n";
    row("Material & PST", tr.material_pst);
    row("Pawn Structure", tr.pawns);
    row("Passed Pawns",   tr.passed);
    row("Mobility",       tr.mobility);
    row("Pieces/Outpost", tr.pieces);
    row("King Safety",    tr.king_safety);
    row("Space",          tr.space);
    row("Threats",        tr.threats);
    if (tr.mopup != 0) {
        os << "  " << std::left << std::setw(18) << "Endgame Mop-Up"
           << " |       - |       - | " << std::right << std::setw(7) << tr.mopup << "\n";
    }
    os << "  -------------------+---------+---------+--------\n";
    os << "  Phase: " << tr.phase << "/24"
       << "  |  EG Scale: " << (tr.scale_factor * 100 / 64) << "%"
       << "  |  Rule50 Scale: " << tr.rule50_scale << "%\n";
    os << "  Total (White)      : " << tr.total_white << " cp\n";
    os << "  Total (SideToMove) : " << tr.total_stm << " cp (incl. +12 tempo)\n";
    return os.str();
}

namespace {

// The net never sees the fifty-move counter. Its score is damped like the classical one, so that the search steers
// away from (or towards) a draw by the fifty-move rule.
Value dampen_rule50(Value v, const Position& pos) {
    int r50 = pos.rule50_count();
    if (r50 > Tune::R50From) v = static_cast<Value>(v * std::max(0, 200 - r50) / 200);
    return v;
}

// NNUE: the net alone. HYBRID: nnue_weight percent of the net plus the rest from the classical evaluation.
Value blend(Value nn, const Position& pos) {
    if (Tune::MatScale) {
        const int mat = Bitboards::popcount(pos.pieces(PAWN)) + 3 * Bitboards::popcount(pos.pieces(KNIGHT, BISHOP))
                      + 5 * Bitboards::popcount(pos.pieces(ROOK)) + 9 * Bitboards::popcount(pos.pieces(QUEEN));
        nn = static_cast<Value>(nn * (5000 + Tune::MatScale * (mat - 50)) / 5000);
    }
    nn = dampen_rule50(nn, pos);
    if (eval_mode == EvalMode::NNUE || nnue_weight >= 100) return nn;
    Value hc = evaluate_classical(pos);
    return static_cast<Value>((nn * nnue_weight + hc * (100 - nnue_weight)) / 100);
}

} // namespace

Value evaluate_nnue(const Position& pos, const NNUE::Accumulator& acc) {
    Value lk;
    if (lone_king_eval(pos, lk)) return lk;
    if (!needs_nnue_accumulator()) return evaluate_classical(pos);
    return blend(NNUE::global_network().evaluate(pos, acc), pos);
}

Value evaluate(const Position& pos) {
    Value lk;
    if (lone_king_eval(pos, lk)) return lk;
    if (!needs_nnue_accumulator()) return evaluate_classical(pos);
    return blend(NNUE::global_network().evaluate(pos), pos);
}

WDL score_to_wdl(Value score, const Position& pos) {
    // The WDL model takes a game ply. Here the ply is derived from the material in pawns (P=1, N=B=3, R=5, Q=9; 78 at
    // the start): full material stands for ply 16, and 17 or less (about a rook ending) for ply 120.
    const int mat = Bitboards::popcount(pos.pieces(PAWN))
                  + 3 * Bitboards::popcount(pos.pieces(KNIGHT, BISHOP))
                  + 5 * Bitboards::popcount(pos.pieces(ROOK))
                  + 9 * Bitboards::popcount(pos.pieces(QUEEN));
    const double t = (78.0 - std::clamp(mat, 17, 78)) / 61.0;   // 0 = full board, 1 = endgame
    return score_to_wdl(score, int(std::lround(16.0 + t * 104.0)));
}

WDL score_to_wdl(Value score, int ply) {
    double m = std::clamp(ply, 16, 120) / 64.0;
    double a = 180.0 + 40.0 * m;
    double b = 70.0 + 10.0 * m;
    double x = static_cast<double>(score);

    double w = 1.0 / (1.0 + std::exp(-(x - a) / b));
    double l = 1.0 / (1.0 + std::exp(-(-x - a) / b));
    double d = std::max(0.0, 1.0 - w - l);
    return WDL{static_cast<float>(w), static_cast<float>(d), static_cast<float>(l)};
}

} // namespace rs::Eval

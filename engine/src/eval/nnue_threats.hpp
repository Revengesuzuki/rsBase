// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Threat inputs for the NNUE: for every piece, one input per piece that it attacks or defends.
//
// The index of an input, seen from one side (the "perspective"), is
//   (attacker class * 12 + target class) * 64 + target square
// where a class is 0..5 for the perspective's own pawn..king and 6..11 for the opponent's. The target square is
// oriented like the HalfKAv2_hm inputs: flipped for Black, mirrored when the own king is on files e-h. This gives 12
// * 12 * 64 = 9,216 inputs, of which about 20-50 are active in a position.
//
// They feed the same feature transformer as the piece-square inputs, as extra rows after the 22,528 HalfKAv2_hm rows.
// A net with threat inputs differs from others only in having those rows. The engine and the trainer both call
// threat_features(), so both see the same inputs in the same order.
#include "../core/bitboard.hpp"
#include "../core/types.hpp"

#include <cstdint>

namespace rs::NNUE {

constexpr int THREAT_CLASSES   = 12;
constexpr int THREAT_DIM       = THREAT_CLASSES * THREAT_CLASSES * 64;   // 9,216
constexpr int MAX_THREAT_FEATS = 96;   // inputs beyond this are dropped, in the engine and the trainer alike
// Threat weights are clamped to +-THREAT_WEIGHT_MAX. They then fit in int8, which halves the memory of a row, and 96
// of them plus 31 piece weights (+-512) and the bias (+-4096) cannot overflow int16: 96 * 127 + 31 * 512 + 4096 =
// 32,160 < 32,767.
constexpr int THREAT_WEIGHT_MAX = 127;

inline int threat_class(Piece pc, Color perspective) {
    return (color_of(pc) == perspective ? 0 : 6) + int(type_of(pc)) - 1;
}

inline int threat_orient(Color perspective, Square own_ksq, Square s) {
    int sq = int(s);
    if (perspective == BLACK) sq ^= 56;
    if (file_of(own_ksq) >= FILE_E) sq ^= 7;
    return sq;
}

// Writes the active threat inputs of `perspective` (0 .. THREAT_DIM-1) to out and returns how many there are.
// board: the piece on every square; occ: all occupied squares; own_ksq: the king square of the perspective.
// Attackers are visited in square order (a1 first), and the targets of each attacker in square order too.
inline int threat_features(const Piece* board, Bitboard occ, Color perspective, Square own_ksq, uint16_t* out) {
    int n = 0;
    Bitboard from = occ;
    while (from) {
        const Square s = Bitboards::pop_lsb(from);
        const Piece pc = board[s];
        const PieceType pt = type_of(pc);
        Bitboard att = pt == PAWN ? Bitboards::pawn_attacks_bb(color_of(pc), s) : Bitboards::attacks_bb(pt, s, occ);
        att &= occ;
        if (!att) continue;
        const int base = threat_class(pc, perspective) * THREAT_CLASSES;
        while (att) {
            const Square t = Bitboards::pop_lsb(att);
            out[n++] = uint16_t((base + threat_class(board[t], perspective)) * 64 + threat_orient(perspective, own_ksq, t));
            if (n == MAX_THREAT_FEATS) return n;
        }
    }
    return n;
}

// The same attacker/target pairs as threat_features(), as keys that do not depend on the perspective:
//   attacker square << 14 | target square << 8 | attacker piece << 4 | target piece
// They come out sorted (by attacker square, then target square), so two lists can be compared directly.
inline int threat_keys(const Piece* board, Bitboard occ, uint32_t* out) {
    int n = 0;
    Bitboard from = occ;
    while (from) {
        const Square s = Bitboards::pop_lsb(from);
        const Piece pc = board[s];
        const PieceType pt = type_of(pc);
        Bitboard att = pt == PAWN ? Bitboards::pawn_attacks_bb(color_of(pc), s) : Bitboards::attacks_bb(pt, s, occ);
        att &= occ;
        while (att) {
            const Square t = Bitboards::pop_lsb(att);
            out[n++] = uint32_t(s) << 14 | uint32_t(t) << 8 | uint32_t(pc) << 4 | uint32_t(board[t]);
            if (n == MAX_THREAT_FEATS) return n;
        }
    }
    return n;
}

// The input index of a key for one side. mirrored: that side's king is on files e-h.
inline int threat_key_index(uint32_t key, Color perspective, bool mirrored) {
    const int t = int(key >> 8) & 63;
    const int sq = t ^ (perspective == BLACK ? 56 : 0) ^ (mirrored ? 7 : 0);
    return (threat_class(Piece((key >> 4) & 15), perspective) * THREAT_CLASSES +
            threat_class(Piece(key & 15), perspective)) * 64 + sq;
}

} // namespace rs::NNUE

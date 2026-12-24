// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include <cstdint>
#include <string>
#include <algorithm>
#include <cmath>

namespace rs {

using Bitboard = uint64_t;
using Key = uint64_t;

enum Color : int {
    WHITE = 0,
    BLACK = 1,
    COLOR_NB = 2
};

constexpr Color operator~(Color c) { return Color(c ^ 1); }

enum PieceType : int {
    NO_PIECE_TYPE = 0,
    PAWN = 1,
    KNIGHT = 2,
    BISHOP = 3,
    ROOK = 4,
    QUEEN = 5,
    KING = 6,
    PIECE_TYPE_NB = 7
};

enum Piece : int {
    NO_PIECE = 0,
    W_PAWN = 1, W_KNIGHT = 2, W_BISHOP = 3, W_ROOK = 4, W_QUEEN = 5, W_KING = 6,
    B_PAWN = 9, B_KNIGHT = 10, B_BISHOP = 11, B_ROOK = 12, B_QUEEN = 13, B_KING = 14,
    PIECE_NB = 16
};

constexpr Piece make_piece(Color c, PieceType pt) {
    return Piece((c << 3) + pt);
}

constexpr PieceType type_of(Piece pc) {
    return PieceType(pc & 7);
}

constexpr Color color_of(Piece pc) {
    return Color(pc >> 3);
}

enum Square : int {
    SQ_A1, SQ_B1, SQ_C1, SQ_D1, SQ_E1, SQ_F1, SQ_G1, SQ_H1,
    SQ_A2, SQ_B2, SQ_C2, SQ_D2, SQ_E2, SQ_F2, SQ_G2, SQ_H2,
    SQ_A3, SQ_B3, SQ_C3, SQ_D3, SQ_E3, SQ_F3, SQ_G3, SQ_H3,
    SQ_A4, SQ_B4, SQ_C4, SQ_D4, SQ_E4, SQ_F4, SQ_G4, SQ_H4,
    SQ_A5, SQ_B5, SQ_C5, SQ_D5, SQ_E5, SQ_F5, SQ_G5, SQ_H5,
    SQ_A6, SQ_B6, SQ_C6, SQ_D6, SQ_E6, SQ_F6, SQ_G6, SQ_H6,
    SQ_A7, SQ_B7, SQ_C7, SQ_D7, SQ_E7, SQ_F7, SQ_G7, SQ_H7,
    SQ_A8, SQ_B8, SQ_C8, SQ_D8, SQ_E8, SQ_F8, SQ_G8, SQ_H8,
    SQ_NONE = 64,
    SQUARE_NB = 64
};

enum File : int {
    FILE_A, FILE_B, FILE_C, FILE_D, FILE_E, FILE_F, FILE_G, FILE_H, FILE_NB
};

enum Rank : int {
    RANK_1, RANK_2, RANK_3, RANK_4, RANK_5, RANK_6, RANK_7, RANK_8, RANK_NB
};

constexpr Square make_square(File f, Rank r) { return Square((r << 3) + f); }
constexpr File file_of(Square s) { return File(s & 7); }
constexpr Rank rank_of(Square s) { return Rank(s >> 3); }
constexpr Square flip_rank(Square s) { return Square(s ^ 56); }
constexpr Square flip_file(Square s) { return Square(s ^ 7); }
constexpr Square relative_square(Color c, Square s) { return Square(s ^ (c * 56)); }
constexpr Rank relative_rank(Color c, Rank r) { return Rank(r ^ (c * 7)); }
constexpr Rank relative_rank(Color c, Square s) { return relative_rank(c, rank_of(s)); }
constexpr int pawn_push(Color c) { return c == WHITE ? 8 : -8; }

enum CastlingRights : int {
    NO_CASTLING = 0,
    WHITE_OO    = 1,
    WHITE_OOO   = 2,
    BLACK_OO    = 4,
    BLACK_OOO   = 8,
    WHITE_CASTLING = WHITE_OO | WHITE_OOO,
    BLACK_CASTLING = BLACK_OO | BLACK_OOO,
    ANY_CASTLING   = WHITE_CASTLING | BLACK_CASTLING,
    CASTLING_RIGHT_NB = 16
};

// A move in 16 bits:
// bits 0..5:  from square
// bits 6..11: to square
// bits 12..13: promotion piece type (0=N, 1=B, 2=R, 3=Q)
// bits 14..15: move type (0=normal, 1=promotion, 2=en passant, 3=castling)
enum MoveType : uint16_t {
    NORMAL     = 0,
    PROMOTION  = 1 << 14,
    EN_PASSANT = 2 << 14,
    CASTLING   = 3 << 14
};

struct Move {
    uint16_t data = 0;

    constexpr Move() = default;
    constexpr explicit Move(uint16_t d) : data(d) {}

    static constexpr Move make(Square from, Square to, MoveType mt = NORMAL, PieceType promo = KNIGHT) {
        return Move(uint16_t(from | (to << 6) | ((promo - KNIGHT) << 12) | mt));
    }

    constexpr Square from_sq() const { return Square(data & 0x3F); }
    constexpr Square to_sq() const { return Square((data >> 6) & 0x3F); }
    constexpr MoveType type_of() const { return MoveType(data & (3 << 14)); }
    constexpr PieceType promotion_type() const { return PieceType(((data >> 12) & 3) + KNIGHT); }
    constexpr bool is_ok() const { return data != 0 && from_sq() != to_sq(); }
    constexpr uint16_t raw() const { return data; }

    constexpr bool operator==(Move m) const { return data == m.data; }
    constexpr bool operator!=(Move m) const { return data != m.data; }
};

constexpr Move MOVE_NONE = Move(0);
constexpr Move MOVE_NULL = Move(65); // from=1, to=1

using Value = int;
using Depth = int;

constexpr Value VALUE_ZERO      = 0;
constexpr Value VALUE_DRAW      = 0;
constexpr Value VALUE_NONE      = 32002;
constexpr Value VALUE_INFINITE  = 32001;
constexpr Value VALUE_MATE      = 32000;
constexpr Value VALUE_MATE_IN_MAX_PLY  = VALUE_MATE - 256;
constexpr Value VALUE_MATED_IN_MAX_PLY = -VALUE_MATE + 256;
constexpr Value VALUE_TB_WIN    = 31000;
constexpr Value VALUE_TB_LOSS   = -31000;

constexpr int MAX_PLY   = 128;
constexpr int MAX_MOVES = 256;

constexpr Value mate_in(int ply) { return VALUE_MATE - ply; }
constexpr Value mated_in(int ply) { return -VALUE_MATE + ply; }

constexpr int PIECE_VALUES[PIECE_TYPE_NB] = {
    0, 100, 320, 330, 500, 900, 20000
};

struct WDL {
    float win  = 0.0f;
    float draw = 1.0f;
    float loss = 0.0f;
    float value() const { return win - loss; }
};

inline std::string square_to_str(Square s) {
    if (s == SQ_NONE || s < 0 || s >= 64) return "-";
    std::string res;
    res += char('a' + file_of(s));
    res += char('1' + rank_of(s));
    return res;
}

inline Square str_to_square(const std::string& s) {
    if (s.size() < 2) return SQ_NONE;
    int f = s[0] - 'a';
    int r = s[1] - '1';
    if (f < 0 || f > 7 || r < 0 || r > 7) return SQ_NONE;
    return make_square(File(f), Rank(r));
}

// The UCI_Chess960 option. Internally castling is always encoded as "king takes own rook" (e1h1), which works for
// standard chess and Chess960 alike. Standard UCI expects the king's destination (e1g1), so move_to_uci converts.
inline bool g_chess960 = false;

constexpr Square castling_king_to(Square king_from, Square rook_from) {
    return make_square(rook_from > king_from ? FILE_G : FILE_C, rank_of(king_from));
}
constexpr Square castling_rook_to(Square king_from, Square rook_from) {
    return make_square(rook_from > king_from ? FILE_F : FILE_D, rank_of(king_from));
}

inline std::string move_to_uci(Move m, bool chess960) {
    if (m == MOVE_NONE) return "0000";
    if (m == MOVE_NULL) return "0000";
    Square to = m.to_sq();
    if (m.type_of() == CASTLING && !chess960)
        to = castling_king_to(m.from_sq(), m.to_sq());
    std::string s = square_to_str(m.from_sq()) + square_to_str(to);
    if (m.type_of() == PROMOTION) {
        constexpr char promo_chars[] = {' ', ' ', 'n', 'b', 'r', 'q'};
        s += promo_chars[m.promotion_type()];
    }
    return s;
}

inline std::string move_to_uci(Move m) { return move_to_uci(m, g_chess960); }

} // namespace rs

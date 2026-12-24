// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "types.hpp"
#include "bitboard.hpp"
#include "zobrist.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <deque>
#include <array>

namespace rs {

struct DirtyPiece {
    int dirty_num = 0;
    Piece piece[3] = {NO_PIECE, NO_PIECE, NO_PIECE};
    Square from[3] = {SQ_NONE, SQ_NONE, SQ_NONE};
    Square to[3]   = {SQ_NONE, SQ_NONE, SQ_NONE};
};

struct StateInfo {
    Key      key = 0;
    Key      pawn_key = 0;
    Key      minor_key = 0;          // kings, knights and bishops of both sides (for the correction history)
    Key      nonpawn_key[2] = {0, 0}; // all non-pawn pieces of one colour (for the correction history)
    int      castling_rights = NO_CASTLING;
    Square   ep_square = SQ_NONE;
    int      rule50 = 0;
    int      plies_from_null = 0;
    Piece    captured_piece = NO_PIECE;
    Bitboard checkers_bb = 0;
    DirtyPiece dirty_piece;
    StateInfo* previous = nullptr;
};

// What the enemy king sees, to tell quickly whether a move gives check
struct CheckInfo {
    Bitboard squares[PIECE_TYPE_NB];   // the squares from which a piece of this type gives check
    Bitboard first;                    // the first piece from the king in each direction: only these can uncover a check
};

class Position {
public:
    static constexpr const char* START_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

    Position();
    Position(const Position& other);
    Position& operator=(const Position& other);

    bool set_fen(const std::string& fen);
    std::string to_fen() const;
    std::string pretty() const;

    Piece piece_on(Square s) const { return board_[s]; }
    const Piece* board() const { return board_; }   // the piece on every square (NO_PIECE when empty)
    bool empty(Square s) const { return board_[s] == NO_PIECE; }
    Color side_to_move() const { return side_to_move_; }
    Bitboard pieces() const { return by_color_[WHITE] | by_color_[BLACK]; }
    Bitboard pieces(Color c) const { return by_color_[c]; }
    Bitboard pieces(PieceType pt) const { return by_type_[pt]; }
    Bitboard pieces(PieceType pt1, PieceType pt2) const { return by_type_[pt1] | by_type_[pt2]; }
    Bitboard pieces(Color c, PieceType pt) const { return by_color_[c] & by_type_[pt]; }
    Bitboard pieces(Color c, PieceType pt1, PieceType pt2) const { return by_color_[c] & (by_type_[pt1] | by_type_[pt2]); }
    Square king_square(Color c) const { return Bitboards::lsb(pieces(c, KING)); }

    int castling_rights() const { return st_->castling_rights; }
    // castling data that also covers Chess960, indexed by a single right (WHITE_OO, WHITE_OOO, ...)
    Square castling_rook_square(int right) const { return castling_rook_sq_[right]; }
    Bitboard castling_path(int right) const { return castling_path_[right]; }
    // The move as the app and data files write it. Castling is "e1g1", but "king takes own rook" where a king or a rook
    // does not stand on its usual square: there "f1g1" is a step of the king as well.
    std::string uci_of(Move m) const { return move_to_uci(m, m.type_of() == CASTLING && unusual_castling()); }
    // Is s this move? Castling may also be given as "king takes own rook" when it is the usual one.
    bool is_uci(Move m, std::string_view s) const { return uci_of(m) == s || (m.type_of() == CASTLING && move_to_uci(m, true) == s); }
    bool unusual_castling() const;
    Square ep_square() const { return st_->ep_square; }
    int rule50_count() const { return st_->rule50; }
    int game_ply() const { return game_ply_; }
    Key key() const { return st_->key; }
    // The key after the move m, for loading its hash table entry before the move is played. Not exact for castling,
    // promotions, en passant and a double push that allows en passant: the wrong entry is then loaded, which only costs
    // the time that was to be saved.
    Key key_after(Move m) const {
        const Square from = m.from_sq(), to = m.to_sq();
        const Piece pc = board_[from], captured = board_[to];
        Key k = st_->key ^ Zobrist::side ^ Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
        if (captured != NO_PIECE) k ^= Zobrist::psq[captured][to];
        if (st_->ep_square != SQ_NONE) k ^= Zobrist::enpassant[file_of(st_->ep_square)];
        const int cr = st_->castling_rights, new_cr = cr & ~(castling_mask_[from] | castling_mask_[to]);
        return k ^ Zobrist::castling[cr] ^ Zobrist::castling[new_cr];
    }
    Key pawn_key() const { return st_->pawn_key; }
    Key minor_key() const { return st_->minor_key; }
    Key nonpawn_key(Color c) const { return st_->nonpawn_key[c]; }
    Bitboard checkers() const { return st_->checkers_bb; }
    bool in_check() const { return st_->checkers_bb != 0; }
    const StateInfo* state() const { return st_; }
    int piece_count() const { return Bitboards::popcount(pieces()); }
    bool has_non_pawn_material(Color c) const {
        return (pieces(c, KNIGHT, BISHOP) | pieces(c, ROOK, QUEEN)) != 0;
    }

    Bitboard attackers_to(Square s, Bitboard occupied) const;
    Bitboard attackers_to(Square s) const { return attackers_to(s, pieces()); }
    bool is_square_attacked(Square s, Color by) const;
    bool gives_check(Move m) const;
    CheckInfo check_info() const;
    // the same answer as gives_check(m), faster for several moves of one position
    bool gives_check(Move m, const CheckInfo& ci) const {
        if (m.type_of() == NORMAL && !(ci.first & Bitboards::square_bb(m.from_sq())))
            return (ci.squares[type_of(board_[m.from_sq()])] & Bitboards::square_bb(m.to_sq())) != 0;
        return gives_check(m);
    }
    bool is_capture(Move m) const {
        return (!empty(m.to_sq()) && m.type_of() != CASTLING) || m.type_of() == EN_PASSANT;
    }
    bool is_capture_or_promo(Move m) const {
        return is_capture(m) || m.type_of() == PROMOTION;
    }
    Piece captured_piece(Move m) const {
        if (m.type_of() == EN_PASSANT) return make_piece(~side_to_move_, PAWN);
        if (m.type_of() == CASTLING) return NO_PIECE;
        return board_[m.to_sq()];
    }

    void do_move(Move m, StateInfo& new_st);
    void undo_move(Move m);
    void do_move_internal(Move m); // the same, storing the StateInfo in history_
    void do_null_move(StateInfo& new_st);
    void undo_null_move();

    // legality and static exchange evaluation
    bool is_pseudo_legal(Move m) const;
    bool is_legal(Move m) const;
    int see(Move m) const;
    bool see_ge(Move m, int threshold = 0) const;

    // draws
    bool is_repetition(int ply = 0) const;
    // True when a move that is available now repeats a position of the current search line (cuckoo tables). The side
    // to move can then force at least a draw, one ply before the repetition appears in the tree.
    bool upcoming_repetition(int ply) const;
    bool is_fifty_move_draw() const;   // 100 plies without a capture or pawn move, unless the side to move is mated
    bool is_insufficient_material() const;
    bool is_draw(int ply = 0) const {
        return is_fifty_move_draw() || is_repetition(ply) || is_insufficient_material();
    }

    Move parse_uci_move(const std::string& uci_str) const;

private:
    void clear();
    void put_piece(Piece pc, Square s);
    void remove_piece(Square s);
    void move_piece(Square from, Square to);
    void compute_keys(StateInfo& si) const;

    void add_castling_right(Color c, Square rook_sq);

    Piece    board_[SQUARE_NB];
    Square   castling_rook_sq_[CASTLING_RIGHT_NB];
    Bitboard castling_path_[CASTLING_RIGHT_NB];
    int      castling_mask_[SQUARE_NB];   // the rights that are lost when a move touches this square
    Bitboard by_type_[PIECE_TYPE_NB];
    Bitboard by_color_[COLOR_NB];
    Color    side_to_move_ = WHITE;
    int      game_ply_ = 0;

    StateInfo  root_state_;
    StateInfo* st_ = &root_state_;
    // A deque and not a vector: it never moves its elements when it grows, and StateInfo::previous points at them.
    std::deque<StateInfo> history_; // used by do_move_internal, for the moves of the UCI "position" command
};

} // namespace rs

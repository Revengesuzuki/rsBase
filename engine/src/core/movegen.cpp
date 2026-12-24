// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "movegen.hpp"
#include <iostream>

namespace rs::MoveGen {

namespace {

inline void add_promotions(MoveList& ml, Square from, Square to) {
    ml.push(Move::make(from, to, PROMOTION, QUEEN));
    ml.push(Move::make(from, to, PROMOTION, ROOK));
    ml.push(Move::make(from, to, PROMOTION, BISHOP));
    ml.push(Move::make(from, to, PROMOTION, KNIGHT));
}

template<Color Us>
void generate_pawns(const Position& pos, MoveList& ml, bool captures_only) {
    constexpr Color Them = ~Us;
    constexpr int Up       = (Us == WHITE) ? 8 : -8;
    constexpr int UpRight  = (Us == WHITE) ? 9 : -7;
    constexpr int UpLeft   = (Us == WHITE) ? 7 : -9;
    constexpr Bitboard Rank7 = (Us == WHITE) ? Bitboards::Rank7BB : Bitboards::Rank2BB;
    constexpr Bitboard Rank3 = (Us == WHITE) ? Bitboards::Rank3BB : Bitboards::Rank6BB;

    Bitboard pawns = pos.pieces(Us, PAWN);
    Bitboard enemies = pos.pieces(Them);
    Bitboard empty_bb = ~pos.pieces();

    Bitboard pawns_on_7 = pawns & Rank7;
    Bitboard pawns_not_7 = pawns & ~Rank7;

    // captures without promotion
    Bitboard cap_r = Bitboards::shift<UpRight>(pawns_not_7) & enemies;
    Bitboard cap_l = Bitboards::shift<UpLeft>(pawns_not_7) & enemies;
    while (cap_r) {
        Square to = Bitboards::pop_lsb(cap_r);
        ml.push(Move::make(Square(to - UpRight), to));
    }
    while (cap_l) {
        Square to = Bitboards::pop_lsb(cap_l);
        ml.push(Move::make(Square(to - UpLeft), to));
    }

    if (pos.ep_square() != SQ_NONE) {
        Bitboard ep_attackers = Bitboards::pawn_attacks_bb(Them, pos.ep_square()) & pawns_not_7;
        while (ep_attackers) {
            Square from = Bitboards::pop_lsb(ep_attackers);
            ml.push(Move::make(from, pos.ep_square(), EN_PASSANT));
        }
    }

    // promotions, by a push or a capture
    if (pawns_on_7) {
        Bitboard promo_push = Bitboards::shift<Up>(pawns_on_7) & empty_bb;
        Bitboard promo_r    = Bitboards::shift<UpRight>(pawns_on_7) & enemies;
        Bitboard promo_l    = Bitboards::shift<UpLeft>(pawns_on_7) & enemies;

        while (promo_push) {
            Square to = Bitboards::pop_lsb(promo_push);
            add_promotions(ml, Square(to - Up), to);
        }
        while (promo_r) {
            Square to = Bitboards::pop_lsb(promo_r);
            add_promotions(ml, Square(to - UpRight), to);
        }
        while (promo_l) {
            Square to = Bitboards::pop_lsb(promo_l);
            add_promotions(ml, Square(to - UpLeft), to);
        }
    }

    if (!captures_only) {
        Bitboard b1 = Bitboards::shift<Up>(pawns_not_7) & empty_bb;
        Bitboard b2 = Bitboards::shift<Up>(b1 & Rank3) & empty_bb;
        while (b1) {
            Square to = Bitboards::pop_lsb(b1);
            ml.push(Move::make(Square(to - Up), to));
        }
        while (b2) {
            Square to = Bitboards::pop_lsb(b2);
            ml.push(Move::make(Square(to - Up - Up), to));
        }
    }
}

template<PieceType Pt>
void generate_pieces(const Position& pos, MoveList& ml, Color us, Bitboard target) {
    Bitboard occ = pos.pieces();
    Bitboard bb = pos.pieces(us, Pt);
    while (bb) {
        Square from = Bitboards::pop_lsb(bb);
        Bitboard att = Bitboards::attacks_bb(Pt, from, occ) & target;
        while (att) {
            Square to = Bitboards::pop_lsb(att);
            ml.push(Move::make(from, to));
        }
    }
}

} // anonymous namespace

void generate_pseudo_legal(const Position& pos, MoveList& ml, bool captures_only) {
    ml.count = 0;
    Color us = pos.side_to_move();
    Bitboard target = captures_only ? pos.pieces(~us) : ~pos.pieces(us);

    if (us == WHITE) generate_pawns<WHITE>(pos, ml, captures_only);
    else             generate_pawns<BLACK>(pos, ml, captures_only);

    generate_pieces<KNIGHT>(pos, ml, us, target);
    generate_pieces<BISHOP>(pos, ml, us, target);
    generate_pieces<ROOK>(pos, ml, us, target);
    generate_pieces<QUEEN>(pos, ml, us, target);
    generate_pieces<KING>(pos, ml, us, target);

    if (!captures_only && !pos.in_check()) {
        int cr = pos.castling_rights();
        Bitboard occ = pos.pieces();
        Square ksq = pos.king_square(us);
        const int rights[2] = { us == WHITE ? WHITE_OO : BLACK_OO, us == WHITE ? WHITE_OOO : BLACK_OOO };
        for (int right : rights) {
            if ((cr & right) && !(occ & pos.castling_path(right)))
                // castling is encoded as "king takes rook"
                ml.push(Move::make(ksq, pos.castling_rook_square(right), CASTLING));
        }
    }
}

// Our pieces that stand alone between our king and an enemy slider
static Bitboard pinned_pieces(const Position& pos, Color us) {
    using namespace Bitboards;
    const Color them = ~us;
    const Square ksq = pos.king_square(us);
    Bitboard snipers = (rook_attacks_bb(ksq, 0) & pos.pieces(them, ROOK, QUEEN))
                     | (bishop_attacks_bb(ksq, 0) & pos.pieces(them, BISHOP, QUEEN));
    const Bitboard occ = pos.pieces();
    Bitboard pinned = 0;
    while (snipers) {
        const Square s = pop_lsb(snipers);
        const Bitboard b = between_bb(ksq, s) & occ;
        if (b && !more_than_one(b)) pinned |= b & pos.pieces(us);
    }
    return pinned;
}

void generate_legal(const Position& pos, MoveList& ml, bool captures_only) {
    MoveList pseudo;
    generate_pseudo_legal(pos, pseudo, captures_only);
    ml.count = 0;
    // The result is the same as calling is_legal() on every move, in the same order.
    const Color us = pos.side_to_move();
    const Bitboard pinned = pinned_pieces(pos, us);
    const Square ksq = pos.king_square(us);
    if (const Bitboard checkers = pos.checkers()) {
        // Another piece than the king ends a check only by taking the checking piece or by standing in between, and a
        // pinned piece or a double check rules both out.
        const Bitboard target = Bitboards::more_than_one(checkers) ? 0
                              : checkers | Bitboards::between_bb(ksq, Bitboards::lsb(checkers));
        for (const Move m : pseudo) {
            const Square from = m.from_sq();
            if (from == ksq || m.type_of() == EN_PASSANT) {
                if (pos.is_legal(m)) ml.push(m);
            } else if ((target & Bitboards::square_bb(m.to_sq())) && !(pinned & Bitboards::square_bb(from))) {
                ml.push(m);
            }
        }
        return;
    }
    // When we are not in check, a piece that is not pinned can never expose the king (except by en passant, and apart
    // from king moves and castling). Only the remaining moves need the full test.
    for (int i = 0; i < pseudo.size(); ++i) {
        const Move m = pseudo[i];
        const Square from = m.from_sq();
        if (from != ksq && m.type_of() != EN_PASSANT && !(pinned & Bitboards::square_bb(from))) {
            ml.push(m);
            continue;
        }
        if (pos.is_legal(m)) ml.push(m);
    }
}

uint64_t perft(Position& pos, int depth) {
    if (depth == 0) return 1;
    MoveList ml;
    generate_legal(pos, ml);
    if (depth == 1) return static_cast<uint64_t>(ml.size());

    uint64_t nodes = 0;
    StateInfo st;
    for (int i = 0; i < ml.size(); ++i) {
        pos.do_move(ml[i], st);
        nodes += perft(pos, depth - 1);
        pos.undo_move(ml[i]);
    }
    return nodes;
}

uint64_t perft_divide(Position& pos, int depth) {
    MoveList ml;
    generate_legal(pos, ml);
    uint64_t total = 0;
    StateInfo st;
    for (int i = 0; i < ml.size(); ++i) {
        pos.do_move(ml[i], st);
        uint64_t cnt = (depth <= 1) ? 1 : perft(pos, depth - 1);
        pos.undo_move(ml[i]);
        std::cout << move_to_uci(ml[i]) << ": " << cnt << "\n";
        total += cnt;
    }
    std::cout << "Total: " << total << "\n";
    return total;
}

} // namespace rs::MoveGen

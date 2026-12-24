// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "position.hpp"
#include "movegen.hpp"
#include <sstream>
#include <cstring>
#include <cctype>

namespace rs {

namespace {


char piece_to_char(Piece pc) {
    constexpr char chars[] = " PNBRQK  pnbrqk ";
    return chars[pc];
}

Piece char_to_piece(char c) {
    switch (c) {
        case 'P': return W_PAWN;
        case 'N': return W_KNIGHT;
        case 'B': return W_BISHOP;
        case 'R': return W_ROOK;
        case 'Q': return W_QUEEN;
        case 'K': return W_KING;
        case 'p': return B_PAWN;
        case 'n': return B_KNIGHT;
        case 'b': return B_BISHOP;
        case 'r': return B_ROOK;
        case 'q': return B_QUEEN;
        case 'k': return B_KING;
        default:  return NO_PIECE;
    }
}

} // anonymous namespace

Position::Position() {
    set_fen(START_FEN);
}

Position::Position(const Position& other) {
    *this = other;
}

Position& Position::operator=(const Position& other) {
    if (this == &other) return *this;
    std::memcpy(board_, other.board_, sizeof(board_));
    std::memcpy(by_type_, other.by_type_, sizeof(by_type_));
    std::memcpy(by_color_, other.by_color_, sizeof(by_color_));
    side_to_move_ = other.side_to_move_;
    game_ply_ = other.game_ply_;
    std::memcpy(castling_rook_sq_, other.castling_rook_sq_, sizeof(castling_rook_sq_));
    std::memcpy(castling_path_, other.castling_path_, sizeof(castling_path_));
    std::memcpy(castling_mask_, other.castling_mask_, sizeof(castling_mask_));
    root_state_ = *other.st_;
    root_state_.previous = nullptr;
    history_.clear();
    // keep the earlier positions that can still be repeated, back to the last capture or pawn move
    std::vector<StateInfo> chain;
    const StateInfo* cur = other.st_->previous;
    int limit = std::min(other.st_->rule50 + 2, 128);
    while (cur && limit-- > 0) {
        chain.push_back(*cur);
        cur = cur->previous;
    }
    if (!chain.empty()) {
        std::reverse(chain.begin(), chain.end());
        history_.assign(chain.begin(), chain.end());
        history_[0].previous = nullptr;
        for (size_t i = 1; i < history_.size(); ++i)
            history_[i].previous = &history_[i - 1];
        root_state_.previous = &history_.back();
    }
    st_ = &root_state_;
    return *this;
}

void Position::clear() {
    std::fill(std::begin(board_), std::end(board_), NO_PIECE);
    std::fill(std::begin(by_type_), std::end(by_type_), 0ULL);
    std::fill(std::begin(by_color_), std::end(by_color_), 0ULL);
    side_to_move_ = WHITE;
    game_ply_ = 0;
    std::fill(std::begin(castling_rook_sq_), std::end(castling_rook_sq_), SQ_NONE);
    std::fill(std::begin(castling_path_), std::end(castling_path_), 0ULL);
    std::fill(std::begin(castling_mask_), std::end(castling_mask_), 0);
    root_state_ = StateInfo{};
    history_.clear();
    st_ = &root_state_;
}

void Position::put_piece(Piece pc, Square s) {
    board_[s] = pc;
    Bitboard b = Bitboards::square_bb(s);
    by_type_[type_of(pc)] |= b;
    by_color_[color_of(pc)] |= b;
}

void Position::remove_piece(Square s) {
    Piece pc = board_[s];
    board_[s] = NO_PIECE;
    Bitboard b = Bitboards::square_bb(s);
    by_type_[type_of(pc)] ^= b;
    by_color_[color_of(pc)] ^= b;
}

void Position::move_piece(Square from, Square to) {
    Piece pc = board_[from];
    Bitboard from_to = Bitboards::square_bb(from) | Bitboards::square_bb(to);
    board_[from] = NO_PIECE;
    board_[to] = pc;
    by_type_[type_of(pc)] ^= from_to;
    by_color_[color_of(pc)] ^= from_to;
}

void Position::compute_keys(StateInfo& si) const {
    Key k = 0;
    Key pk = 0;
    si.minor_key = 0;
    si.nonpawn_key[WHITE] = si.nonpawn_key[BLACK] = 0;
    for (int s = 0; s < 64; ++s) {
        Piece pc = board_[s];
        if (pc != NO_PIECE) {
            k ^= Zobrist::psq[pc][s];
            if (type_of(pc) == PAWN)
                pk ^= Zobrist::psq[pc][s];
            else {
                si.nonpawn_key[color_of(pc)] ^= Zobrist::psq[pc][s];
                if (type_of(pc) == KNIGHT || type_of(pc) == BISHOP || type_of(pc) == KING)
                    si.minor_key ^= Zobrist::psq[pc][s];
            }
        }
    }
    if (si.ep_square != SQ_NONE)
        k ^= Zobrist::enpassant[file_of(si.ep_square)];
    k ^= Zobrist::castling[si.castling_rights];
    if (side_to_move_ == BLACK)
        k ^= Zobrist::side;
    si.key = k;
    si.pawn_key = pk;
}

void Position::add_castling_right(Color c, Square rook_sq) {
    Square ksq = king_square(c);
    bool kingside = rook_sq > ksq;
    int right = (c == WHITE) ? (kingside ? WHITE_OO : WHITE_OOO) : (kingside ? BLACK_OO : BLACK_OOO);
    root_state_.castling_rights |= right;
    castling_rook_sq_[right] = rook_sq;
    castling_mask_[ksq]     |= (c == WHITE) ? WHITE_CASTLING : BLACK_CASTLING;
    castling_mask_[rook_sq] |= right;

    // Squares that must be empty: everything the king and the rook pass over or land on, except their own squares
    Square kto = castling_king_to(ksq, rook_sq);
    Square rto = castling_rook_to(ksq, rook_sq);
    Bitboard path = 0;
    auto span = [&](Square a, Square b) {
        for (int sq = std::min(a, b); sq <= std::max(a, b); ++sq) path |= Bitboards::square_bb(Square(sq));
    };
    span(ksq, kto);
    span(rook_sq, rto);
    path &= ~(Bitboards::square_bb(ksq) | Bitboards::square_bb(rook_sq));
    castling_path_[right] = path;
}

bool Position::set_fen(const std::string& fen) {
    clear();
    std::istringstream ss(fen);
    std::string board_str, stm_str, castling_str, ep_str;
    int halfmove = 0, fullmove = 1;

    // On any error the position becomes the start position. A caller that ignores the result then never searches a
    // half-built board; without a king, the attack lookup for SQ_NONE would read out of bounds.
    auto fail = [&]() { if (fen != START_FEN) set_fen(START_FEN); return false; };
    if (!(ss >> board_str >> stm_str)) return fail();
    ss >> castling_str >> ep_str >> halfmove >> fullmove;

    int r = 7, f = 0;
    for (char c : board_str) {
        if (c == '/') {
            r--;
            f = 0;
        } else if (c >= '1' && c <= '8') {
            f += c - '0';
            if (f > 8) return fail();
        } else {
            Piece pc = char_to_piece(c);
            if (pc == NO_PIECE || r < 0 || f > 7) return fail();
            put_piece(pc, make_square(File(f), Rank(r)));
            f++;
        }
    }

    if (r != 0) return fail();                      // there must be eight ranks
    if (stm_str != "w" && stm_str != "b") return fail();
    side_to_move_ = (stm_str == "b") ? BLACK : WHITE;

    root_state_.castling_rights = NO_CASTLING;
    for (char c : castling_str) {
        if (c == '-') break;
        Color col = std::isupper(static_cast<unsigned char>(c)) ? WHITE : BLACK;
        char uc = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        Rank back = (col == WHITE) ? RANK_1 : RANK_8;
        Bitboard kings = pieces(col, KING);
        if (!kings || rank_of(Bitboards::lsb(kings)) != back) continue;
        Square ksq = Bitboards::lsb(kings);
        Square rsq = SQ_NONE;
        if (uc == 'K') {            // outermost rook on the king side
            for (int f = FILE_H; f > file_of(ksq); --f)
                if (board_[make_square(File(f), back)] == make_piece(col, ROOK)) { rsq = make_square(File(f), back); break; }
        } else if (uc == 'Q') {     // outermost rook on the queen side
            for (int f = FILE_A; f < file_of(ksq); ++f)
                if (board_[make_square(File(f), back)] == make_piece(col, ROOK)) { rsq = make_square(File(f), back); break; }
        } else if (uc >= 'A' && uc <= 'H') {   // Shredder-FEN or X-FEN: the file letter of the rook
            Square cand = make_square(File(uc - 'A'), back);
            if (board_[cand] == make_piece(col, ROOK) && cand != ksq) rsq = cand;
        }
        if (rsq != SQ_NONE) add_castling_right(col, rsq);
    }

    // Keep an en passant square only when it can be real: on the 6th rank (3rd for Black), empty, with the square
    // behind it empty and an enemy pawn in front of it. With a wrong square from a FEN, the move generator would
    // "capture" whatever stands there.
    root_state_.ep_square = SQ_NONE;
    if (ep_str.size() >= 2 && ep_str != "-") {
        Square ep = str_to_square(ep_str);
        if (ep != SQ_NONE) {
            Color us = side_to_move_;
            Rank want = us == WHITE ? RANK_6 : RANK_3;
            Square victim = us == WHITE ? Square(ep - 8) : Square(ep + 8);
            Square origin = us == WHITE ? Square(ep + 8) : Square(ep - 8);
            if (rank_of(ep) == want && board_[ep] == NO_PIECE && board_[origin] == NO_PIECE
                && board_[victim] == make_piece(~us, PAWN))
                root_state_.ep_square = ep;
        }
    }

    root_state_.rule50 = std::clamp(halfmove, 0, 1000);
    root_state_.plies_from_null = 0;   // there are no earlier positions to repeat
    // A FEN can contain any move number, and a huge one would overflow the int below.
    fullmove = std::clamp(fullmove, 1, 100000);
    game_ply_ = std::max(0, 2 * (fullmove - 1) + (side_to_move_ == BLACK ? 1 : 0));

    // Reject illegal positions, because a king that can be captured corrupts the board and crashes the search. There
    // must be exactly one king per side, no pawn on the first or last rank, and the side that just moved must not be
    // in check.
    bool valid = Bitboards::popcount(pieces(WHITE, KING)) == 1
              && Bitboards::popcount(pieces(BLACK, KING)) == 1
              && !(pieces(PAWN) & (Bitboards::Rank1BB | Bitboards::Rank8BB));
    if (valid) {
        Square their_k = Bitboards::lsb(pieces(~side_to_move_, KING));
        if (attackers_to(their_k) & pieces(side_to_move_)) valid = false;
    }
    if (!valid) {
        if (fen != START_FEN) set_fen(START_FEN);
        return false;
    }

    compute_keys(root_state_);
    root_state_.checkers_bb = attackers_to(king_square(side_to_move_)) & pieces(~side_to_move_);

    st_ = &root_state_;
    return true;
}

std::string Position::to_fen() const {
    std::ostringstream ss;
    for (int r = 7; r >= 0; --r) {
        int empty_cnt = 0;
        for (int f = 0; f < 8; ++f) {
            Piece pc = board_[make_square(File(f), Rank(r))];
            if (pc == NO_PIECE) {
                empty_cnt++;
            } else {
                if (empty_cnt) { ss << empty_cnt; empty_cnt = 0; }
                ss << piece_to_char(pc);
            }
        }
        if (empty_cnt) ss << empty_cnt;
        if (r > 0) ss << '/';
    }
    ss << (side_to_move_ == WHITE ? " w " : " b ");
    if (st_->castling_rights == NO_CASTLING) {
        ss << '-';
    } else {
        for (int right : {WHITE_OO, WHITE_OOO, BLACK_OO, BLACK_OOO}) {
            if (!(st_->castling_rights & right)) continue;
            Color c = (right == WHITE_OO || right == WHITE_OOO) ? WHITE : BLACK;
            bool kingside = (right == WHITE_OO || right == BLACK_OO);
            Square rsq = castling_rook_sq_[right];
            // With another rook further out on that side, the file letter is needed.
            bool outermost = true;
            Rank back = rank_of(rsq);
            for (int f = kingside ? FILE_H : FILE_A; f != file_of(rsq); f += kingside ? -1 : 1)
                if (board_[make_square(File(f), back)] == make_piece(c, ROOK)) outermost = false;
            char ch = outermost ? (kingside ? 'K' : 'Q') : char('A' + file_of(rsq));
            ss << (c == WHITE ? ch : char(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    ss << ' ' << (st_->ep_square == SQ_NONE ? "-" : square_to_str(st_->ep_square));
    ss << ' ' << st_->rule50 << ' ' << (game_ply_ / 2 + 1);
    return ss.str();
}

std::string Position::pretty() const {
    std::ostringstream ss;
    ss << "\n +---+---+---+---+---+---+---+---+\n";
    for (int r = 7; r >= 0; --r) {
        ss << " |";
        for (int f = 0; f < 8; ++f) {
            ss << ' ' << piece_to_char(board_[make_square(File(f), Rank(r))]) << " |";
        }
        ss << ' ' << (r + 1) << "\n +---+---+---+---+---+---+---+---+\n";
    }
    ss << "   a   b   c   d   e   f   g   h\n\n";
    ss << "FEN: " << to_fen() << "\n";
    ss << "Key: 0x" << std::hex << key() << std::dec << "\n";
    return ss.str();
}

Bitboard Position::attackers_to(Square s, Bitboard occupied) const {
    return (Bitboards::pawn_attacks_bb(BLACK, s) & pieces(WHITE, PAWN))
         | (Bitboards::pawn_attacks_bb(WHITE, s) & pieces(BLACK, PAWN))
         | (Bitboards::knight_attacks_bb(s)      & pieces(KNIGHT))
         | (Bitboards::rook_attacks_bb(s, occupied)   & pieces(ROOK, QUEEN))
         | (Bitboards::bishop_attacks_bb(s, occupied) & pieces(BISHOP, QUEEN))
         | (Bitboards::king_attacks_bb(s)        & pieces(KING));
}

bool Position::unusual_castling() const {
    for (const int right : {WHITE_OO, WHITE_OOO, BLACK_OO, BLACK_OOO}) {
        if (!(castling_rights() & right)) continue;
        const Color c = right & WHITE_CASTLING ? WHITE : BLACK;
        const File rook = right & (WHITE_OO | BLACK_OO) ? FILE_H : FILE_A;
        if (file_of(king_square(c)) != FILE_E || file_of(castling_rook_square(right)) != rook) return true;
    }
    return false;
}

bool Position::is_square_attacked(Square s, Color by) const {
    return (attackers_to(s) & pieces(by)) != 0;
}

CheckInfo Position::check_info() const {
    const Square ksq = king_square(~side_to_move_);
    const Bitboard occ = pieces();
    CheckInfo ci;
    ci.squares[NO_PIECE_TYPE] = 0;
    ci.squares[PAWN] = Bitboards::pawn_attacks_bb(~side_to_move_, ksq);
    ci.squares[KNIGHT] = Bitboards::knight_attacks_bb(ksq);
    ci.squares[BISHOP] = Bitboards::bishop_attacks_bb(ksq, occ);
    ci.squares[ROOK] = Bitboards::rook_attacks_bb(ksq, occ);
    ci.squares[QUEEN] = ci.squares[BISHOP] | ci.squares[ROOK];
    ci.squares[KING] = 0;
    ci.first = ci.squares[QUEEN] & occ;
    return ci;
}

bool Position::gives_check(Move m) const {
    Square from = m.from_sq();
    Square to = m.to_sq();
    Color us = side_to_move_;
    Color them = ~us;
    Square ksq = king_square(them);
    Piece pc = board_[from];
    PieceType pt = (m.type_of() == PROMOTION) ? m.promotion_type() : type_of(pc);

    Bitboard occ = pieces() ^ Bitboards::square_bb(from);
    if (m.type_of() == EN_PASSANT) {
        Square cap_sq = Square(to - pawn_push(us));
        occ ^= Bitboards::square_bb(cap_sq);
    }
    if (m.type_of() != CASTLING) {
        occ |= Bitboards::square_bb(to);
    } else {
        // castling is encoded as "king takes rook", so `to` is the square of the rook
        Square rfrom = to;
        Square kto = castling_king_to(from, rfrom);
        Square rto = castling_rook_to(from, rfrom);
        occ = (occ ^ Bitboards::square_bb(rfrom)) | Bitboards::square_bb(kto) | Bitboards::square_bb(rto);
        if (Bitboards::rook_attacks_bb(rto, occ) & Bitboards::square_bb(ksq)) return true;
        // another slider may attack the king after castling (possible in Chess960, when the king leaves a line)
        Bitboard rq = pieces(us, ROOK, QUEEN) & ~Bitboards::square_bb(rfrom);
        Bitboard bq = pieces(us, BISHOP, QUEEN);
        return (Bitboards::rook_attacks_bb(ksq, occ) & rq) || (Bitboards::bishop_attacks_bb(ksq, occ) & bq);
    }

    // direct check
    if (pt == PAWN) {
        if (Bitboards::pawn_attacks_bb(us, to) & Bitboards::square_bb(ksq)) return true;
    } else {
        if (Bitboards::attacks_bb(pt, to, occ) & Bitboards::square_bb(ksq)) return true;
    }

    // discovered check
    Bitboard our_rooks_queens = pieces(us, ROOK, QUEEN) & ~Bitboards::square_bb(from);
    Bitboard our_bishops_queens = pieces(us, BISHOP, QUEEN) & ~Bitboards::square_bb(from);
    if ((Bitboards::rook_attacks_bb(ksq, occ) & our_rooks_queens) ||
        (Bitboards::bishop_attacks_bb(ksq, occ) & our_bishops_queens))
        return true;

    return false;
}

void Position::do_move(Move m, StateInfo& new_st) {
    Color us = side_to_move_;
    Color them = ~us;
    Square from = m.from_sq();
    Square to = m.to_sq();
    Piece pc = board_[from];
    MoveType mt = m.type_of();

    new_st.previous = st_;
    new_st.key = st_->key ^ Zobrist::side;
    new_st.pawn_key = st_->pawn_key;
    new_st.castling_rights = st_->castling_rights;
    new_st.ep_square = SQ_NONE;
    new_st.rule50 = st_->rule50 + 1;
    new_st.plies_from_null = st_->plies_from_null + 1;
    new_st.captured_piece = NO_PIECE;

    DirtyPiece& dp = new_st.dirty_piece;
    dp.dirty_num = 1;
    dp.piece[0] = pc;
    dp.from[0] = from;
    dp.to[0] = to;

    if (st_->ep_square != SQ_NONE)
        new_st.key ^= Zobrist::enpassant[file_of(st_->ep_square)];

    if (mt == CASTLING) {
        // Castling is encoded as "king takes own rook", so `to` is the square of the rook. Take both pieces off the
        // board before placing them, because in Chess960 the squares they go to may overlap the ones they come from.
        Square rfrom = to;
        Square kto = castling_king_to(from, rfrom);
        Square rto = castling_rook_to(from, rfrom);
        Piece rook = board_[rfrom];

        remove_piece(from);
        remove_piece(rfrom);
        put_piece(pc, kto);
        put_piece(rook, rto);

        new_st.key ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][kto];
        new_st.key ^= Zobrist::psq[rook][rfrom] ^ Zobrist::psq[rook][rto];

        dp.to[0] = kto;
        dp.dirty_num = 2;
        dp.piece[1] = rook;
        dp.from[1] = rfrom;
        dp.to[1] = rto;
    } else {
        Piece captured = (mt == EN_PASSANT) ? make_piece(them, PAWN) : board_[to];
        if (captured != NO_PIECE) {
            Square cap_sq = (mt == EN_PASSANT) ? Square(to - pawn_push(us)) : to;
            remove_piece(cap_sq);
            new_st.captured_piece = captured;
            new_st.key ^= Zobrist::psq[captured][cap_sq];
            if (type_of(captured) == PAWN)
                new_st.pawn_key ^= Zobrist::psq[captured][cap_sq];
            new_st.rule50 = 0;

            dp.dirty_num = 2;
            dp.piece[1] = captured;
            dp.from[1] = cap_sq;
            dp.to[1] = SQ_NONE;
        }

        if (mt == PROMOTION) {
            Piece promo_pc = make_piece(us, m.promotion_type());
            remove_piece(from);
            put_piece(promo_pc, to);
            new_st.key ^= Zobrist::psq[pc][from] ^ Zobrist::psq[promo_pc][to];
            new_st.pawn_key ^= Zobrist::psq[pc][from];
            new_st.rule50 = 0;

            dp.piece[0] = pc;
            dp.from[0] = from;
            dp.to[0] = SQ_NONE;
            int idx = dp.dirty_num++;
            dp.piece[idx] = promo_pc;
            dp.from[idx] = SQ_NONE;
            dp.to[idx] = to;
        } else {
            move_piece(from, to);
            new_st.key ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
            if (type_of(pc) == PAWN) {
                new_st.pawn_key ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
                new_st.rule50 = 0;
                if (std::abs(int(to) - int(from)) == 16) {
                    Square ep = Square((int(from) + int(to)) / 2);
                    if (Bitboards::pawn_attacks_bb(us, ep) & pieces(them, PAWN)) {
                        new_st.ep_square = ep;
                        new_st.key ^= Zobrist::enpassant[file_of(ep)];
                    }
                }
            }
        }
    }

    // the minor-piece and non-pawn keys change with every piece that moved, was captured, promoted or castled
    new_st.minor_key = st_->minor_key;
    new_st.nonpawn_key[WHITE] = st_->nonpawn_key[WHITE];
    new_st.nonpawn_key[BLACK] = st_->nonpawn_key[BLACK];
    for (int i = 0; i < dp.dirty_num; ++i) {
        Piece p = dp.piece[i];
        PieceType pt = type_of(p);
        if (pt == PAWN) continue;
        Key d = (dp.from[i] != SQ_NONE ? Zobrist::psq[p][dp.from[i]] : 0) ^ (dp.to[i] != SQ_NONE ? Zobrist::psq[p][dp.to[i]] : 0);
        new_st.nonpawn_key[color_of(p)] ^= d;
        if (pt == KNIGHT || pt == BISHOP || pt == KING) new_st.minor_key ^= d;
    }

    int new_cr = st_->castling_rights & ~(castling_mask_[from] | castling_mask_[to]);
    if (new_cr != st_->castling_rights) {
        new_st.key ^= Zobrist::castling[st_->castling_rights] ^ Zobrist::castling[new_cr];
        new_st.castling_rights = new_cr;
    }

    side_to_move_ = them;
    game_ply_++;
    st_ = &new_st;
    st_->checkers_bb = attackers_to(king_square(side_to_move_)) & pieces(us);
}

void Position::undo_move(Move m) {
    side_to_move_ = ~side_to_move_;
    game_ply_--;
    Color us = side_to_move_;
    Square from = m.from_sq();
    Square to = m.to_sq();
    MoveType mt = m.type_of();

    if (mt == CASTLING) {
        Square rfrom = to;
        Square kto = castling_king_to(from, rfrom);
        Square rto = castling_rook_to(from, rfrom);
        Piece king = board_[kto];
        Piece rook = board_[rto];
        remove_piece(kto);
        remove_piece(rto);
        put_piece(king, from);
        put_piece(rook, rfrom);
    } else if (mt == PROMOTION) {
        remove_piece(to);
        put_piece(make_piece(us, PAWN), from);
        if (st_->captured_piece != NO_PIECE)
            put_piece(st_->captured_piece, to);
    } else {
        move_piece(to, from);
        if (st_->captured_piece != NO_PIECE) {
            Square cap_sq = (mt == EN_PASSANT) ? Square(to - pawn_push(us)) : to;
            put_piece(st_->captured_piece, cap_sq);
        }
    }

    st_ = st_->previous;
}

void Position::do_move_internal(Move m) {
    history_.emplace_back();          // a deque, so the existing elements stay where they are
    do_move(m, history_.back());
}

void Position::do_null_move(StateInfo& new_st) {
    new_st = *st_;
    new_st.previous = st_;
    new_st.key ^= Zobrist::side;
    if (st_->ep_square != SQ_NONE) {
        new_st.key ^= Zobrist::enpassant[file_of(st_->ep_square)];
        new_st.ep_square = SQ_NONE;
    }
    new_st.rule50++;
    new_st.plies_from_null = 0;
    new_st.captured_piece = NO_PIECE;
    new_st.dirty_piece.dirty_num = 0;

    side_to_move_ = ~side_to_move_;
    game_ply_++;
    st_ = &new_st;
    st_->checkers_bb = 0;
}

void Position::undo_null_move() {
    side_to_move_ = ~side_to_move_;
    game_ply_--;
    st_ = st_->previous;
}

bool Position::is_legal(Move m) const {
    Color us = side_to_move_;
    Color them = ~us;
    Square from = m.from_sq();
    Square to = m.to_sq();
    Square ksq = king_square(us);

    if (m.type_of() == EN_PASSANT) {
        Square cap_sq = Square(to - pawn_push(us));
        Bitboard occ = (pieces() ^ Bitboards::square_bb(from) ^ Bitboards::square_bb(cap_sq)) | Bitboards::square_bb(to);
        return !(Bitboards::rook_attacks_bb(ksq, occ) & pieces(them, ROOK, QUEEN))
            && !(Bitboards::bishop_attacks_bb(ksq, occ) & pieces(them, BISHOP, QUEEN));
    }

    if (m.type_of() == CASTLING) {
        if (in_check()) return false;
        Square rfrom = to;
        Square kto = castling_king_to(from, rfrom);
        Square rto = castling_rook_to(from, rfrom);
        // every square the king crosses or lands on must be safe
        if (kto != from) {
            int step = (kto > from) ? 1 : -1;
            for (int sq = from + step; sq != kto + step; sq += step)
                if (is_square_attacked(Square(sq), them)) return false;
        }
        // in Chess960 the castling rook may have been shielding the king's destination
        Bitboard occ = (pieces() ^ Bitboards::square_bb(from) ^ Bitboards::square_bb(rfrom))
                     | Bitboards::square_bb(kto) | Bitboards::square_bb(rto);
        return (attackers_to(kto, occ) & pieces(them)) == 0;
    }

    if (type_of(board_[from]) == KING) {
        Bitboard occ = pieces() ^ Bitboards::square_bb(from);
        return (attackers_to(to, occ) & pieces(them)) == 0;
    }

    // any other piece: is our king attacked after the move?
    Bitboard occ = (pieces() ^ Bitboards::square_bb(from)) | Bitboards::square_bb(to);
    Bitboard enemy = pieces(them) & ~Bitboards::square_bb(to);
    return (attackers_to(ksq, occ) & enemy) == 0;
}

bool Position::is_pseudo_legal(Move m) const {
    if (!m.is_ok()) return false;
    MoveList ml;
    MoveGen::generate_pseudo_legal(*this, ml);
    for (int i = 0; i < ml.size(); ++i)
        if (ml[i] == m) return true;
    return false;
}

int Position::see(Move m) const {
    if (m.type_of() == CASTLING) return 0;

    Square from = m.from_sq();
    Square to = m.to_sq();
    Color us = side_to_move_;

    int gain[32];
    int d = 0;

    PieceType next_victim = (m.type_of() == PROMOTION) ? m.promotion_type() : type_of(board_[from]);
    int init_cap = (m.type_of() == EN_PASSANT) ? PIECE_VALUES[PAWN] : PIECE_VALUES[type_of(board_[to])];
    if (m.type_of() == PROMOTION)
        init_cap += PIECE_VALUES[m.promotion_type()] - PIECE_VALUES[PAWN];

    gain[0] = init_cap;

    Bitboard occ = pieces() ^ Bitboards::square_bb(from);
    if (m.type_of() == EN_PASSANT)
        occ ^= Bitboards::square_bb(Square(to - pawn_push(us)));
    occ |= Bitboards::square_bb(to);

    Bitboard attackers = attackers_to(to, occ) & occ;
    Color stm = ~us;

    while (true) {
        Bitboard stm_att = attackers & pieces(stm);
        if (!stm_att) break;

        // the least valuable attacker
        PieceType pt = PAWN;
        Bitboard subset = 0;
        for (int p = PAWN; p <= KING; ++p) {
            subset = stm_att & pieces(PieceType(p));
            if (subset) { pt = PieceType(p); break; }
        }

        d++;
        gain[d] = PIECE_VALUES[next_victim] - gain[d - 1];
        if (std::max(-gain[d - 1], gain[d]) < 0) break;

        next_victim = pt;
        Square sq = Bitboards::lsb(subset);
        occ ^= Bitboards::square_bb(sq);

        // sliders behind the piece that just captured now attack too
        if (pt == PAWN || pt == BISHOP || pt == QUEEN)
            attackers |= Bitboards::bishop_attacks_bb(to, occ) & pieces(BISHOP, QUEEN);
        if (pt == ROOK || pt == QUEEN)
            attackers |= Bitboards::rook_attacks_bb(to, occ) & pieces(ROOK, QUEEN);

        attackers &= occ;
        stm = ~stm;
    }

    // gain[d] belongs to the last capture that was possible: negamax back to the first one
    for (; d > 0; --d)
        gain[d - 1] = -std::max(-gain[d - 1], gain[d]);

    return gain[0];
}

bool Position::see_ge(Move m, int threshold) const {
    // see() is never above the value of the capture and never below it minus the piece that moves, so many answers
    // need no exchange at all.
    if (m.type_of() == NORMAL) {
        const int cap = PIECE_VALUES[type_of(board_[m.to_sq()])];
        if (cap < threshold) return false;
        if (cap - PIECE_VALUES[type_of(board_[m.from_sq()])] >= threshold) return true;
    }
    return see(m) >= threshold;
}

bool Position::is_repetition(int ply) const {
    int end = std::min(st_->rule50, st_->plies_from_null);
    if (end < 4 || !st_->previous) return false;

    const StateInfo* stp = st_->previous->previous;
    int cnt = 0;
    for (int i = 4; i <= end; i += 2) {
        if (!stp || !stp->previous || !stp->previous->previous) break;
        stp = stp->previous->previous;
        if (stp->key == st_->key) {
            cnt++;
            if (i < ply || cnt >= 2) return true;
        }
    }
    return false;
}

bool Position::is_fifty_move_draw() const {
    if (st_->rule50 < 100) return false;
    if (!st_->checkers_bb) return true;
    MoveList ml;   // checkmate on the 100th ply still wins, because the fifty-move rule needs a legal move
    MoveGen::generate_legal(*this, ml);
    return !ml.empty();
}

// Van Kervinck's algorithm (as in Stockfish). Walk back over the positions with the same side to move. When the XOR
// of the keys says that exactly one piece moved between there and here, look the move up in the cuckoo tables and
// check that its path is free. Only repetitions inside the search tree (i < ply) count; a position before the root
// needs a real repetition.
bool Position::upcoming_repetition(int ply) const {
    int end = std::min(st_->rule50, st_->plies_from_null);
    if (end < 3 || !st_->previous) return false;
    const Key original = st_->key;
    const StateInfo* stp = st_->previous;
    Key other = original ^ stp->key ^ Zobrist::side;
    for (int i = 3; i <= end; i += 2) {
        if (!stp->previous || !stp->previous->previous) return false;
        stp = stp->previous;
        other ^= stp->key ^ stp->previous->key ^ Zobrist::side;
        stp = stp->previous;
        if (other != 0) continue;
        const Key move_key = original ^ stp->key;
        int j = Zobrist::cuckoo_h1(move_key);
        if (Zobrist::cuckoo[j] != move_key) {
            j = Zobrist::cuckoo_h2(move_key);
            if (Zobrist::cuckoo[j] != move_key) continue;
        }
        const Move m = Zobrist::cuckoo_move[j];
        if (!(Bitboards::between_bb(m.from_sq(), m.to_sq()) & pieces()) && ply > i) return true;
    }
    return false;
}

bool Position::is_insufficient_material() const {
    if (pieces(PAWN) | pieces(ROOK) | pieces(QUEEN)) return false;
    int minors = Bitboards::popcount(pieces(KNIGHT, BISHOP));
    if (minors <= 1) return true;
    if (minors == 2 && !pieces(KNIGHT)) {
        // one bishop each, on squares of the same colour
        Bitboard wb = pieces(WHITE, BISHOP);
        Bitboard bb = pieces(BLACK, BISHOP);
        if (wb && bb) {
            constexpr Bitboard DarkSquares = 0xAA55AA55AA55AA55ULL;
            bool w_dark = (wb & DarkSquares) != 0;
            bool b_dark = (bb & DarkSquares) != 0;
            if (w_dark == b_dark) return true;
        }
    }
    return false;
}

Move Position::parse_uci_move(const std::string& uci_str) const {
    MoveList ml;
    MoveGen::generate_legal(*this, ml);
    for (int i = 0; i < ml.size(); ++i) {
        if (move_to_uci(ml[i]) == uci_str)
            return ml[i];
    }
    // castling in the other notation (e1g1 or e1h1), for example from a Chess960 GUI or a data file
    for (int i = 0; i < ml.size(); ++i) {
        if (ml[i].type_of() == CASTLING && move_to_uci(ml[i], !g_chess960) == uci_str)
            return ml[i];
    }
    return MOVE_NONE;
}

} // namespace rs

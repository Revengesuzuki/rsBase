// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "motif.hpp"

#include "../core/bitboard.hpp"
#include "../core/movegen.hpp"

#include <algorithm>
#include <cstdlib>
#include <deque>

namespace rs::Motif {
namespace {

using namespace Bitboards;

constexpr int VAL[PIECE_TYPE_NB] = {0, 100, 320, 330, 500, 900, 10000};

bool has_legal_move(const Position& p) {
    MoveList ml;
    MoveGen::generate_legal(p, ml);
    return !ml.empty();
}

bool legal(const Position& p, Move m) {
    MoveList ml;
    MoveGen::generate_legal(p, ml);
    for (Move x : ml) if (x == m) return true;
    return false;
}

bool attacks(const Position& p, Square from, Square to) {
    return (p.attackers_to(to) & square_bb(from)) != 0;
}

bool slider(PieceType pt) { return pt == BISHOP || pt == ROOK || pt == QUEEN; }

// Does `m` work in `p`: does it mate, or win at least a pawn in the exchange?
bool works(const Position& p, Move m, bool mate) {
    if (!legal(p, m)) return false;
    if (!mate) return p.is_capture(m) && p.see(m) >= 80;
    Position q = p;
    StateInfo st;
    q.do_move(m, st);
    return q.in_check() && !has_legal_move(q);
}

int material(const Position& p, Color c) {
    int v = 0;
    for (int pt = PAWN; pt <= QUEEN; ++pt) v += popcount(p.pieces(c, PieceType(pt))) * VAL[pt];
    return v;
}

int file_gap(Square a, Square b) { return std::abs(int(file_of(a)) - int(file_of(b))); }
int rank_gap(Square a, Square b) { return std::abs(int(rank_of(a)) - int(rank_of(b))); }
bool touching(Square a, Square b) { return a != b && file_gap(a, b) <= 1 && rank_gap(a, b) <= 1; }

} // namespace

LineMaterial line_material(const Position& start, const std::vector<Move>& line, Color side, size_t maxp, bool largest) {
    // The gain is reported at the first capture that is not undone right away, so the line shown to the reader stops
    // where the material is won and not after a long tail of trades. Engine lines are cut off at some depth, so a
    // capture on the last ply counts only if it cannot be taken back. When the last two plies around `maxp` are both
    // captures, the line is read up to four plies further, to the end of that exchange: a cut between a capture and
    // the recapture hid a piece that was won, or counted one that was not.
    LineMaterial r;
    size_t open = 4;   // plies that may still be added to maxp
    bool prev_cap = false;
    Position p = start;
    std::deque<StateInfo> st;
    int m0 = material(p, side) - material(p, ~side);
    std::vector<int> d;
    std::vector<bool> cap, retake;
    for (size_t i = 0; i < line.size(); ++i) {
        const bool c = p.is_capture_or_promo(line[i]);
        if (i >= maxp && !(prev_cap && c && open-- > 0)) break;
        prev_cap = c;
        cap.push_back(c);
        Square to = line[i].to_sq();
        st.emplace_back();
        p.do_move(line[i], st.back());
        d.push_back(material(p, side) - material(p, ~side) - m0);
        bool back = false;
        MoveList ml;
        MoveGen::generate_legal(p, ml, true);
        for (Move x : ml) if (x.to_sq() == to && p.see(x) >= 0) { back = true; break; }
        retake.push_back(back);
        if (p.in_check() && !has_legal_move(p)) { r.mate = true; r.settle = i + 1; return r; }
    }
    if (d.empty()) return r;
    int final_d = d.back();
    // The engine's line ends here, but the game does not: a capture that the opponent wins by exchange in the last
    // position is taken off the gain ("7.bxc3 wins a pawn" when 7...exd5 takes it back). A small one, such as a pawn
    // after a piece was won, leaves the gain as it is.
    if (line.size() > 1 && d.size() == line.size() && p.side_to_move() != side) {
        int back = 0;
        MoveList ml;
        MoveGen::generate_legal(p, ml, true);
        for (Move x : ml) back = std::max(back, p.see(x));
        if (2 * back >= final_d) final_d -= back;
    }
    // The line goes on after the plies that were read, and the opponent wins the material back there: no gain.
    if (d.size() < line.size()) {
        for (size_t i = d.size(); i < line.size(); ++i) { st.emplace_back(); p.do_move(line[i], st.back()); }
        int end = material(p, side) - material(p, ~side) - m0;
        if (p.side_to_move() == side) {   // the last capture of the line may be taken back
            int back = 0;
            MoveList ml;
            MoveGen::generate_legal(p, ml, true);
            for (Move x : ml) if (x.to_sq() == line.back().to_sq()) back = std::max(back, p.see(x));
            end += back;
        }
        if (end < 80) final_d = std::min(final_d, end);
    }
    for (size_t i = 0; i < d.size(); ++i) {
        bool by_side = (start.side_to_move() == side) == (i % 2 == 0);
        if (!cap[i] || !by_side || d[i] < 80) continue;
        if (i + 1 < d.size() && d[i + 1] < d[i] - 60) continue;   // recaptured right away
        if (i + 1 == d.size() && retake[i]) continue;             // the line stops here, but the piece can be taken back
        const int gain = std::min(d[i], final_d);
        if (largest && r.settle && gain <= r.delta) continue;
        r.delta = gain;
        r.settle = i + 1;
        if (!largest) break;
    }
    return r;
}

Id mate_pattern(const Position& p) {
    const Color lose = p.side_to_move(), win = ~lose;
    const Square k = p.king_square(lose);
    const Bitboard checkers = p.attackers_to(k) & p.pieces(win);
    if (popcount(checkers) != 1) return NONE;
    Bitboard tmp = checkers;
    const Square c = pop_lsb(tmp);
    const PieceType ct = type_of(p.piece_on(c));
    const int kf = int(file_of(k)), kr = int(rank_of(k));
    const bool edge_file = kf == 0 || kf == 7, edge_rank = kr == 0 || kr == 7;
    const Bitboard knights = p.pieces(win, KNIGHT);

    std::vector<Square> around;
    for (int s = 0; s < 64; ++s) if (touching(k, Square(s))) around.push_back(Square(s));
    auto own = [&](Square s) { return p.piece_on(s) != NO_PIECE && color_of(p.piece_on(s)) == lose; };

    if (ct == KNIGHT) {
        for (Square s : around) if (!own(s)) return NONE;
        return MATE_SMOTHERED;
    }
    if ((ct == ROOK || ct == QUEEN) && kr == (lose == WHITE ? 0 : 7) && int(rank_of(c)) == kr) {
        bool walled = true;
        for (Square s : around) if (int(rank_of(s)) != kr && !own(s)) walled = false;
        if (walled) return MATE_BACK_RANK;
    }
    if ((ct == ROOK || ct == QUEEN) && edge_file && !edge_rank && int(file_of(c)) == kf) {
        const int in = kf == 0 ? 1 : -1;
        const Square beside = Square(kr * 8 + kf + in), far = Square(kr * 8 + kf + 3 * in);
        if (own(beside) && (knights & square_bb(far))) return MATE_ANASTASIA;
    }
    if (ct == ROOK && touching(c, k) && (file_gap(c, k) == 0 || rank_gap(c, k) == 0)) {
        for (Bitboard b = p.attackers_to(c) & knights; b; ) {
            const Square n = pop_lsb(b);
            if (edge_file && edge_rank && file_gap(n, k) == 2 && rank_gap(n, k) == 2) return MATE_ARABIAN;
            if (touching(n, k) && (p.attackers_to(n) & p.pieces(win, PAWN))) return MATE_HOOK;
        }
    }
    if (ct == BISHOP && popcount(p.pieces(win, BISHOP)) == 2) {
        bool only = true;
        Bitboard used = checkers;
        for (Square s : around) {
            if (own(s)) continue;
            // look through the king: it does not shield the squares behind it
            const Bitboard a = p.attackers_to(s, p.pieces() ^ square_bb(k)) & p.pieces(win);
            if (a & ~p.pieces(BISHOP)) only = false;
            used |= a;
        }
        if (only && used == p.pieces(win, BISHOP)) {
            Bitboard b = used;
            const int f1 = int(file_of(pop_lsb(b))), f2 = int(file_of(pop_lsb(b)));
            return (f1 < kf) != (f2 < kf) ? MATE_BODEN : MATE_DOUBLE_BISHOP;
        }
    }
    if (ct == QUEEN && !edge_file && !edge_rank && file_gap(c, k) == 1 && rank_gap(c, k) == 1) {
        int blocked = 0;
        for (Square s : around) {
            if (s == c) continue;
            if (own(s)) { ++blocked; continue; }
            if ((p.attackers_to(s, p.pieces() ^ square_bb(k)) & p.pieces(win)) != square_bb(c)) return NONE;
        }
        if (blocked == 2) return MATE_DOVETAIL;
    }
    return NONE;
}

Found find(const Position& start, const std::vector<Move>& line, size_t win, bool mate) {
    Found r;
    if (win >= line.size() || win > 12) return r;
    std::vector<Position> at{start};   // at[i]: the position before line[i]
    at.reserve(win + 2);
    std::deque<StateInfo> st;
    for (size_t i = 0; i <= win; ++i) {
        Position p = at.back();
        st.emplace_back();
        p.do_move(line[i], st.back());
        at.push_back(p);
    }
    const Color us = at[win].side_to_move(), them = ~us;
    const Move pay = line[win];
    const Square y = pay.to_sq();

    if (mate) {
        r.id = mate_pattern(at[win + 1]);
        r.ply = r.next = win;
        if (r.id != NONE) return r;
    } else if (!at[win].is_capture(pay) || pay.type_of() != NORMAL) return r;
    if (win < 2) return r;

    const size_t i = win - 2;
    const Position &p0 = at[i], &p1 = at[i + 1], &p2 = at[win];
    const Move m = line[i], a = line[i + 1];
    if (m.type_of() == CASTLING || a.type_of() == CASTLING) return r;
    const Square x = m.to_sq();
    const Piece victim = p2.piece_on(y);
    // the victim stood on y all along (a mating move needs no victim)
    const bool still = mate || (p0.piece_on(y) == victim && victim != NO_PIECE);
    const bool worked = works(p0, pay, mate);
    r.ply = i;
    r.next = win;
    r.target = y;

    if (still && !worked && x != y) {
        const bool possible = legal(p0, pay);   // the same move could have been played, it only did not work yet
        // if the piece is simply won for nothing, that is the point, whatever it was guarding
        if (possible && p0.is_capture(m) && m.type_of() == NORMAL && attacks(p0, x, y) && p0.see(m) < 150) {
            r.id = REMOVE_DEFENDER;
            r.piece = type_of(p0.piece_on(x));
            if (r.piece != PAWN) return r;
        }
        const Square d = a.from_sq();
        // a king that steps out of check is chased, not lured away
        const bool forced = a.to_sq() == x || (p1.in_check() && type_of(p1.piece_on(d)) != KING);
        if (possible && forced && p1.piece_on(d) != NO_PIECE && attacks(p1, d, y) && a.to_sq() != y && !attacks(p2, a.to_sq(), y) &&
            !p0.is_capture(m)) {
            r.id = DEFLECTION;
            r.piece = type_of(p1.piece_on(d));
            return r;
        }
        if (possible)
            for (Bitboard b = p0.attackers_to(y) & p0.pieces(them); b; ) {
                const Square g = pop_lsb(b);
                if (!slider(type_of(p0.piece_on(g))) || !(between_bb(g, y) & square_bb(x))) continue;
                if (p2.piece_on(g) != p0.piece_on(g) || attacks(p2, g, y)) continue;
                r.id = INTERFERENCE;
                r.piece = type_of(p0.piece_on(g));
                r.square = g;
                return r;
            }
    }

    // a sacrifice that draws the king (to be mated), the queen or a rook (to be won) onto a square
    if (mate && a.to_sq() == x && type_of(p1.piece_on(a.from_sq())) == KING && p1.is_capture(a)) {
        r.id = ATTRACTION;
        r.piece = KING;
        r.square = x;
        return r;
    }
    if (!mate && win >= 4) {
        const size_t j = win - 4;
        const Move s = line[j], t = line[j + 1], hit = line[win - 2];
        const PieceType dt = type_of(at[j + 1].piece_on(t.from_sq()));
        if (s.type_of() == NORMAL && t.to_sq() == s.to_sq() && at[j + 1].is_capture(t) && hit.to_sq() != s.to_sq() &&
            (dt == KING || dt == QUEEN || dt == ROOK)) {
            // the follow-up hits the piece on that square and also whatever is taken at the end
            const Position& q = at[win - 1];
            const Square z = s.to_sq(), h = hit.to_sq();
            const bool hits = attacks(q, h, z) && (z == y || attacks(q, h, y));
            if (hits && (dt != KING || q.in_check()) && (z != y || dt != KING)) {
                r.id = ATTRACTION;
                r.piece = dt;
                r.square = z;
                r.ply = j;
                r.next = win - 2;
                return r;
            }
        }
    }

    // the opponent has just captured on y and the recapture was possible, but another move was played first
    if (!mate && i >= 1 && line[i - 1].to_sq() == y && at[i - 1].is_capture(line[i - 1]) && legal(p0, pay) && x != y &&
        (p1.in_check() || p0.is_capture(m))) {
        r.id = INTERMEZZO;
        return r;
    }

    const Square from = pay.from_sq(), left = m.from_sq();
    if (still && from != x && !legal(p0, pay)) {
        const PieceType pt = type_of(p2.piece_on(from));
        if (slider(pt) && (between_bb(from, y) & square_bb(left)) && x != y && !aligned(from, y, x)) {
            r.id = DISCOVERY;
            r.piece = pt;
            r.square = from;
            return r;
        }
        if (y == left) {
            r.id = CLEARANCE;
            r.square = left;
            return r;
        }
    }

    if (!mate && from == x && still) {
        const PieceType pt = type_of(p1.piece_on(x));
        const Square moved = a.from_sq();
        if (slider(pt) && (between_bb(x, y) & square_bb(moved)) && attacks(p1, x, moved) && type_of(p1.piece_on(moved)) != PAWN) {
            r.id = SKEWER;
            r.piece = type_of(p1.piece_on(moved));
            r.piece2 = type_of(victim);
            if (VAL[r.piece] > VAL[r.piece2]) return r;
        }
        if (attacks(p1, x, y) && !attacks(p0, m.from_sq(), y)) {
            // The second target of the fork: the king in check, or a piece that moved away and was either worth more
            // than the attacker or unguarded.
            Square o = SQ_NONE;
            if (p1.in_check() && attacks(p1, x, p1.king_square(them))) o = p1.king_square(them);
            else if (moved != y && attacks(p1, x, moved) && type_of(p1.piece_on(moved)) != PAWN &&
                     (VAL[type_of(p1.piece_on(moved))] > VAL[pt] || !(p1.attackers_to(moved) & p1.pieces(them)))) o = moved;
            if (o != SQ_NONE && type_of(victim) != PAWN && type_of(p1.piece_on(o)) != type_of(victim)) {
                r.id = FORK;
                r.piece = type_of(p1.piece_on(o));
                r.piece2 = type_of(victim);
                return r;
            }
        }
    }
    r.id = NONE;
    return r;
}

} // namespace rs::Motif

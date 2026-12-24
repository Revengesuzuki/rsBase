// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "refute.hpp"

#include "../core/bitboard.hpp"
#include "../core/movegen.hpp"

#include <algorithm>
#include <deque>

namespace rs::Refute {

namespace {

using namespace Bitboards;

constexpr int VAL[PIECE_TYPE_NB] = {0, 100, 320, 330, 500, 900, 0};
constexpr int MATE = 100000, INF = 1000000;

int diff(const Position& p, Color c) {
    int v = 0;
    for (int pt = PAWN; pt <= QUEEN; ++pt)
        v += (popcount(p.pieces(c, PieceType(pt))) - popcount(p.pieces(~c, PieceType(pt)))) * VAL[pt];
    return v;
}

struct Search {
    Color victim = WHITE;
    int nodes = 0, limit = 0;
    bool quiet_first = false;   // the opponent may also start with a quiet move, such as a double attack
    bool aborted = false;
    std::deque<StateInfo> st;

    // Negamax on material, from the side to move's point of view. While `depth` > 0 the victim tries every move and
    // the opponent captures, checks and promotions. After that both sides only capture, promote and answer checks,
    // down to ply 14.
    int run(Position& p, int depth, int alpha, int beta, int ply, std::vector<Move>& pv) {
        pv.clear();
        if (++nodes > limit) { aborted = true; return 0; }
        const Color us = p.side_to_move();
        const bool vic = us == victim, check = p.in_check();
        MoveList ml;
        MoveGen::generate_legal(p, ml);
        if (ml.size() == 0) {
            if (check) return -(MATE - ply);
            return vic ? INF / 2 : -INF / 2;   // a stalemate never counts as a success for the opponent
        }
        int best = -INF;
        if (!check) {
            best = diff(p, us);   // the side to move may stop here
            if (best >= beta) return best;
            if (best > alpha) alpha = best;
        }
        if (ply >= 14) return check ? diff(p, us) : best;
        std::vector<Move> child;
        for (int i = 0; i < ml.size(); ++i) {
            const Move m = ml[i];
            const bool tactical = p.is_capture_or_promo(m);
            if (!check) {
                if (depth > 0) { if (!vic && !tactical && !(ply == 0 && quiet_first) && !p.gives_check(m)) continue; }
                else if (!tactical) continue;
            }
            st.emplace_back();
            p.do_move(m, st.back());
            const int v = -run(p, depth - 1, -beta, -alpha, ply + 1, child);
            p.undo_move(m);
            st.pop_back();
            if (aborted) return 0;
            if (v > best) {
                best = v;
                if (v > alpha) {
                    alpha = v;
                    pv.assign(1, m);
                    pv.insert(pv.end(), child.begin(), child.end());
                }
                if (v >= beta) break;
            }
        }
        return best;
    }
};

} // namespace

namespace {

// One pass of the search from `after`, with the opponent of the side that just moved to play. Returns false if it
// gave up, and then `vic` is undefined.
bool pass(const Position& after, int which, int node_limit, int& vic, std::vector<Move>& pv) {
    Position p = after;
    Search s;
    s.victim = ~after.side_to_move();
    s.limit = node_limit;
    s.quiet_first = which == 1;   // pass 0 looks at captures and checks only, deeper; pass 1 allows a quiet first
                                  // reply, shallower
    const int v = s.run(p, which == 0 ? 4 : 3, -INF, INF, 0, pv);   // the opponent's point of view
    if (s.aborted) return false;
    vic = -v;
    return true;
}

} // namespace

int outcome(const Position& after, bool& ok, int node_limit) {
    ok = true;
    int lo = INF;
    for (int w = 0; w < 2; ++w) {
        int vic = 0;
        std::vector<Move> pv;
        if (!pass(after, w, node_limit, vic, pv)) { ok = false; return 0; }
        lo = std::min(lo, vic);
    }
    return lo;
}

Result refute(const Position& after, int before_diff, int baseline, int min_loss, int node_limit) {
    Result r;
    for (int w = 0; w < 2; ++w) {
        int vic = 0;
        std::vector<Move> pv;
        if (!pass(after, w, node_limit, vic, pv) || pv.empty()) continue;
        if (vic <= -(MATE - 64)) {
            if (baseline <= -(MATE - 64)) return r;   // the played move gets mated as well
            r.found = r.mate = true;
            r.line = pv;
            return r;
        }
        // The line has to end with the opponent's move. The victim's answers have then been searched; a line ending
        // with the victim's move would rely on the opponent choosing to stop there.
        if (pv.size() % 2 == 0) continue;
        if (before_diff - vic < min_loss || baseline - vic < min_loss) continue;
        r.found = true;
        r.loss = before_diff - vic;
        r.line = pv;
        return r;
    }
    return r;
}

} // namespace rs::Refute

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "complexity.hpp"

#include "../core/bitboard.hpp"
#include "../core/movegen.hpp"
#include "../core/position.hpp"
#include "../eval/eval.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <vector>

namespace rs::Explain {

namespace {

constexpr int QS_DEPTH = 6;   // plies of captures after the move

// Capture search from the side to move's point of view. In check it tries every evasion, so mates are found too.
Value qsearch(Position& pos, Value alpha, Value beta, int depth, int ply) {
    MoveList ml;
    if (pos.in_check()) {
        MoveGen::generate_legal(pos, ml);
        if (ml.empty()) return -VALUE_MATE + ply;
    } else {
        Value stand = Eval::shown(Eval::evaluate(pos));
        if (stand >= beta || depth <= 0) return stand;
        alpha = std::max(alpha, stand);
        MoveGen::generate_legal(pos, ml, true);
    }
    // best exchange first
    std::sort(ml.begin(), ml.end(), [&](Move a, Move b) { return pos.see(a) > pos.see(b); });
    Value best = pos.in_check() ? -VALUE_INFINITE : alpha;
    for (Move m : ml) {
        if (!pos.in_check() && !pos.see_ge(m, 0)) continue;
        StateInfo st;
        pos.do_move(m, st);
        Value v = -qsearch(pos, -beta, -alpha, depth - 1, ply + 1);
        pos.undo_move(m);
        if (v > best) best = v;
        if (v > alpha) alpha = v;
        if (alpha >= beta) break;
    }
    return best;
}

bool has_mate_in_one(Position& pos) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (Move m : ml) {
        if (!pos.gives_check(m)) continue;
        StateInfo st;
        pos.do_move(m, st);
        MoveList reply;
        MoveGen::generate_legal(pos, reply);
        pos.undo_move(m);
        if (reply.empty()) return true;
    }
    return false;
}

// The value of a move for the side that plays it
Value move_value(Position& pos, Move m) {
    StateInfo st;
    pos.do_move(m, st);
    Value v;
    MoveList reply;
    MoveGen::generate_legal(pos, reply);
    if (reply.empty()) v = pos.in_check() ? VALUE_MATE - 1 : VALUE_DRAW;
    else if (pos.is_draw(1)) v = VALUE_DRAW;
    else if (has_mate_in_one(pos)) v = -VALUE_MATE + 2;
    else v = -qsearch(pos, -VALUE_INFINITE, VALUE_INFINITE, QS_DEPTH, 1);
    pos.undo_move(m);
    return v;
}

} // namespace

// Expected score (0..1) for the side to move. The WDL model also looks at the material left on the board.
double expected(Value v, const Position& pos) {
    if (v >= VALUE_MATE_IN_MAX_PLY) return 1.0;
    if (v <= VALUE_MATED_IN_MAX_PLY) return 0.0;
    WDL w = Eval::score_to_wdl(v, pos);
    return w.win + 0.5 * w.draw;
}

Complexity position_complexity(const Position& root, Square prev_to) {
    Complexity c;
    Position pos = root;
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    c.moves = ml.size();
    if (c.moves == 0) return c;
    std::vector<double> es;
    es.reserve(ml.size());
    for (Move m : ml) es.push_back(expected(move_value(pos, m), root));
    const double best = *std::max_element(es.begin(), es.end());
    bool all_obvious = true;   // every good move is a recapture or takes a loose piece
    for (int i = 0; i < c.moves; ++i) {
        const double loss = best - es[i];
        if (loss <= GOOD_LOSS) {
            ++c.good;
            const Move m = ml[i];
            const bool recapture = prev_to != SQ_NONE && m.to_sq() == prev_to && pos.is_capture(m);
            const bool free_piece = pos.is_capture(m) && pos.see(m) >= 280;
            if (!recapture && !free_piece) all_obvious = false;
        }
        if (loss >= LOSE_LOSS) ++c.losing;
    }
    if (c.moves == 1 || c.good == c.moves) return c;   // forced, or impossible to get wrong
    // narrow: 1 when a single move holds the value, 0 with ten or more. It counts in full only when there are at
    // least eight wrong moves to choose from, since one good move out of three is an easier choice.
    const double narrow = (1.0 - (std::min(c.good, 10) - 1) / 9.0) * std::min(1.0, (c.moves - c.good) / 8.0);
    // danger: the share of moves that throw away a real part of the winning chances. Where no move does, the other moves
    // are only a little worse, as in the start position, so missing the narrow path costs little.
    const double danger = double(c.losing) / c.moves;
    const double cost = 0.4 + 0.6 * std::min(1.0, c.losing / 4.0);
    double s = 0.55 * narrow * cost + 0.45 * danger;
    if (all_obvious) s *= 0.35;   // recapturing or taking a free piece is not a hard decision
    // Squaring keeps ordinary positions with one threat to meet low, so the narrow paths stand out. In rsengine's own
    // games about one position in five reaches 60.
    c.score = std::clamp(int(s * s * 100.0 + 0.5), 0, 100);
    return c;
}

Tension position_tension(const Position& pos) {
    // Brandes' algorithm: one breadth-first search per piece, on a directed graph of at most 32 nodes
    int at[64], n = 0;
    Square sq[64];
    for (int s = 0; s < 64; ++s) {
        at[s] = -1;
        if (pos.piece_on(Square(s)) != NO_PIECE) { at[s] = n; sq[n++] = Square(s); }
    }
    Tension t;
    if (n < 3) return t;
    std::vector<std::vector<int>> out(static_cast<size_t>(n));
    for (int v = 0; v < n; ++v)
        for (Bitboard b = pos.attackers_to(sq[v]) & pos.pieces(); b; ) out[size_t(at[Bitboards::pop_lsb(b)])].push_back(v);
    std::vector<double> share(size_t(n), 0.0);
    for (int s = 0; s < n; ++s) {
        double paths[64] = {}, dep[64] = {};
        int dist[64], order[64], head = 0, tail = 0;
        std::fill(dist, dist + n, -1);
        paths[s] = 1; dist[s] = 0; order[tail++] = s;
        while (head < tail) {
            const int v = order[head++];
            for (int w : out[size_t(v)]) {
                if (dist[w] < 0) { dist[w] = dist[v] + 1; order[tail++] = w; }
                if (dist[w] == dist[v] + 1) paths[w] += paths[v];
            }
        }
        for (int i = tail - 1; i > 0; --i) {
            const int v = order[i];
            for (int w : out[size_t(v)]) if (dist[w] == dist[v] + 1) dep[v] += paths[v] / paths[w] * (1 + dep[w]);
            share[size_t(v)] += dep[v];
        }
    }
    double sum = 0, top = 0;
    for (int v = 0; v < n; ++v) {
        if (!(pos.attackers_to(sq[v]) & pos.pieces(~color_of(pos.piece_on(sq[v]))))) continue;
        sum += share[size_t(v)];
        if (share[size_t(v)] > top) { top = share[size_t(v)]; t.key = sq[v]; }
    }
    t.value = int(std::lround(1000.0 * sum / ((n - 1) * (n - 2))));
    return t;
}

std::string complexity_command(const std::string& args) {
    std::istringstream is(args);
    std::vector<std::string> t;
    for (std::string x; is >> x && t.size() < 1200; ) t.push_back(x);
    std::string out = "complexity", tension = " tension";
    if (t.empty() || t[0] != "fen") return out;
    size_t i = 1;
    std::string fen;
    for (; i < t.size() && i <= 6 && t[i] != "moves"; ++i) fen += (fen.empty() ? "" : " ") + t[i];
    Position pos;
    if (!pos.set_fen(fen)) return out;
    Square prev_to = SQ_NONE;
    auto add = [&]() {
        Complexity c = position_complexity(pos, prev_to);
        out += " " + std::to_string(c.score) + ":" + std::to_string(c.good) + "/" + std::to_string(c.moves);
        const Tension q = position_tension(pos);
        tension += " " + std::to_string(q.value) + "@" + (q.key == SQ_NONE ? std::string("-") : square_to_str(q.key));
    };
    add();
    if (i < t.size() && t[i] == "moves") {
        for (++i; i < t.size(); ++i) {
            if (t[i].size() < 4) break;
            Move m = pos.parse_uci_move(t[i]);
            if (!m.is_ok() || !pos.is_pseudo_legal(m) || !pos.is_legal(m)) break;
            pos.do_move_internal(m);
            prev_to = m.to_sq();
            add();
        }
    }
    return out + tension;
}

} // namespace rs::Explain

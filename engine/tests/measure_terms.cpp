// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Measures how often the classical evaluation terms agree with the search. The commentary explains scores with these
// terms, so a term that often points the other way would be a bad reason to give.
// For each position (one FEN per line on stdin) rsengine searches three lines at a fixed depth. Lines 2 and 3 are
// compared with line 1 if they score at least `min_gap` cp less. The comparison uses the quiet end of both lines: the
// first position from ply 2 on that is not in check and was not reached by a capture. The sum of the positional terms
// (king, passed, pawns, mobility, pieces, space, threats; blended by phase, mover's view) agrees when it is lower for
// the worse line too. Each term is also counted on its own: agrees, disagrees, or silent (difference below 10 cp).
//   ./measure_terms [depth] [min_gap] < fens.txt          (run from engine/, uses rsengine.rsnnue)
#include "../src/core/bitboard.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/search/search.hpp"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <string>

using namespace rs;

namespace {
int term(const Eval::EvalTerm& t, int phase) { return (t.mg * phase + t.eg * (24 - phase)) / 24; }
constexpr int NT = 7;
const char* NAMES[NT] = {"king", "passed", "pawns", "mobility", "pieces", "space", "threats"};

// the terms at the quiet end of `line`, from `us`'s point of view; false when the line has no quiet position
bool quiet_terms(const Position& root, const std::vector<Move>& line, Color us, int out[NT]) {
    Position p = root;
    std::deque<StateInfo> st;
    int found = -1;
    Position q;
    for (size_t i = 0; i < line.size() && i < 10; ++i) {
        const bool cap = p.is_capture(line[i]);
        st.emplace_back();
        p.do_move(line[i], st.back());
        if (i >= 1 && !cap && !p.in_check()) { q = p; found = int(i); if (i >= 3) break; }
    }
    if (found < 0) return false;
    const auto t = Eval::evaluate_trace(q);
    const int ph = t.phase, s = us == WHITE ? 1 : -1;
    const Eval::EvalTerm* ts[NT] = {&t.king_safety, &t.passed, &t.pawns, &t.mobility, &t.pieces, &t.space, &t.threats};
    for (int k = 0; k < NT; ++k) out[k] = s * term(*ts[k], ph);
    return true;
}
} // namespace

int main(int argc, char** argv) {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    if (!NNUE::global_network().load("rsengine.rsnnue")) std::printf("note: rsengine.rsnnue not found, built-in net\n");
    const int depth = argc > 1 ? std::atoi(argv[1]) : 10, gap = argc > 2 ? std::atoi(argv[2]) : 30;
    Search::Engine eng;
    eng.set_hash_mb(16);
    Search::SearchOptions o;
    o.multi_pv = 3; o.use_book = false; o.use_syzygy = false; o.show_wdl = false;
    int pairs = 0, agree = 0, disagree = 0, tied = 0, per[NT][3] = {};
    std::string fen;
    while (std::getline(std::cin, fen)) {
        Position pos;
        if (fen.empty() || !pos.set_fen(fen)) continue;
        eng.clear_hash();
        SearchLimits lim;
        lim.depth = depth;
        const auto r = eng.search(pos, lim, o, true);
        if (r.line_pvs.size() < 2) continue;
        const Color us = pos.side_to_move();
        int t1[NT];
        if (!quiet_terms(pos, r.line_pvs[0], us, t1)) continue;
        for (size_t i = 1; i < r.line_pvs.size() && i < 3; ++i) {
            const int d = r.lines[i].first - r.lines[0].first;
            if (d > -gap || std::abs(r.lines[0].first) > 2000) continue;
            int ti[NT];
            if (!quiet_terms(pos, r.line_pvs[i], us, ti)) continue;
            int sum = 0;
            for (int k = 0; k < NT; ++k) {
                const int dk = ti[k] - t1[k];
                sum += dk;
                per[k][std::abs(dk) < 10 ? 2 : dk < 0 ? 0 : 1]++;
            }
            ++pairs;
            if (std::abs(sum) < 10) ++tied; else if (sum < 0) ++agree; else ++disagree;
        }
    }
    std::printf("depth %d, gap %d cp: %d line pairs; term sum agrees %d (%.0f%%), disagrees %d (%.0f%%), under 10 cp %d (%.0f%%)\n",
                depth, gap, pairs, agree, 100.0 * agree / std::max(1, pairs), disagree, 100.0 * disagree / std::max(1, pairs), tied, 100.0 * tied / std::max(1, pairs));
    for (int k = 0; k < NT; ++k)
        std::printf("  %-8s agrees %3d  disagrees %3d  silent %3d\n", NAMES[k], per[k][0], per[k][1], per[k][2]);
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Speed test of the NNUE evaluation: positions from random games, each evaluated many times.
// Build from engine\ after make (it uses the objects), then run: bench_nnue <net.rsnnue> [repeats]
// The checksum must stay the same when a change only makes the code faster.
#include "core/position.hpp"
#include "core/movegen.hpp"
#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "eval/nnue.hpp"
#include "eval/eval.hpp"
#include <chrono>
#include <cstdio>
#include <deque>
#include <random>
#include <memory>
using namespace rs;
int main(int argc, char** argv) {
    Bitboards::init(); Zobrist::init(); Eval::init();
    auto& net = NNUE::global_network();
    if (!net.load(argv[1])) { std::puts("load failed"); return 1; }
    std::mt19937 rng(42);
    std::vector<std::unique_ptr<NNUE::Accumulator>> accs; std::vector<Position> poss;
    for (int game = 0; game < 400 && poss.size() < 20000; ++game) {
        Position p; p.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
        std::deque<StateInfo> sts;
        for (int ply = 0; ply < 120; ++ply) {
            MoveList ml; MoveGen::generate_legal(p, ml);
            if (ml.empty()) break;
            sts.emplace_back(); p.do_move(ml[rng() % ml.size()], sts.back());
            if (ply >= 6) {
                Position q; q.set_fen(p.to_fen());
                auto a = std::make_unique<NNUE::Accumulator>();
                net.refresh_accumulator(q, *a, WHITE); net.refresh_accumulator(q, *a, BLACK);
                poss.push_back(q); accs.push_back(std::move(a));
            }
        }
    }
    long long chk = 0;
    int reps = argc > 2 ? atoi(argv[2]) : 50;
    double best = 1e18;
    for (int r = 0; r < 5; ++r) {
        auto t0 = std::chrono::steady_clock::now();
        for (int k = 0; k < reps; ++k)
            for (size_t i = 0; i < poss.size(); ++i) chk += net.evaluate(poss[i], *accs[i]);
        double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / (reps * poss.size());
        best = std::min(best, ns);
    }
    std::printf("positions %zu  checksum %lld  best %.1f ns/eval\n", poss.size(), chk, best);
}

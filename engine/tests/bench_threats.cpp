// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Speed test of the accumulator code that the search uses (AccumulatorStack::top), meant for nets with threat inputs.
// It replays a fixed walk that resembles a search (random moves with backtracking, most plies evaluated) many times
// and reports ns per evaluation and a checksum. The checksum must stay the same when a change only makes the code
// faster. Build from engine\ after make (it uses the objects):
//   g++ -std=c++20 -O3 -march=native -Isrc tests/bench_threats.cpp $(ls src/*/*.native.o) -o bench_threats -pthread
// Run: bench_threats <net.rsnnue> [repeats]
#include "core/bitboard.hpp"
#include "core/movegen.hpp"
#include "core/position.hpp"
#include "core/zobrist.hpp"
#include "eval/eval.hpp"
#include "eval/nnue.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

using namespace rs;

namespace {
struct Op { int kind; Move m; };   // 0 = push m, 1 = pop, 2 = evaluate
}

int main(int argc, char** argv) {
    Bitboards::init(); Zobrist::init(); Eval::init();
    if (argc < 2) { std::puts("usage: bench_threats <net.rsnnue> [repeats]"); return 1; }
    auto& net = NNUE::global_network();
    if (!net.load(argv[1])) { std::puts("load failed"); return 1; }
    const int reps = argc > 2 ? std::atoi(argv[2]) : 5;

    // record a walk: 60 games, each a random line with backtracking, with 4 of 5 nodes evaluated
    std::vector<std::vector<Op>> games;
    std::mt19937 rng(7);
    for (int g = 0; g < 60; ++g) {
        std::vector<Op> ops;
        Position p; p.set_fen(Position::START_FEN);
        std::vector<StateInfo> st(256);
        std::vector<Move> line;
        for (int step = 0; step < 4000; ++step) {
            MoveList ml; MoveGen::generate_legal(p, ml);
            // like a search, go forward and back around a main line that slowly advances
            const bool back = !line.empty() && (ml.empty() || rng() % 2 == 0 || line.size() >= 100);
            if (back) {
                p.undo_move(line.back()); line.pop_back(); ops.push_back({1, Move()});
            } else {
                if (ml.empty()) break;
                const Move m = ml[rng() % ml.size()];
                p.do_move(m, st[line.size()]); line.push_back(m); ops.push_back({0, m});
            }
            if (rng() % 5) ops.push_back({2, Move()});
        }
        games.push_back(std::move(ops));
    }

    auto stack = std::make_unique<NNUE::AccumulatorStack>();
    double best = 1e18;
    long long chk = 0, evals = 0;
    for (int r = 0; r < reps; ++r) {
        chk = 0; evals = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (const auto& ops : games) {
            Position p; p.set_fen(Position::START_FEN);
            std::vector<StateInfo> st(256);
            std::vector<Move> line;
            stack->reset(p);
            for (const Op& op : ops) {
                if (op.kind == 0) {
                    p.do_move(op.m, st[line.size()]); line.push_back(op.m);
                    stack->push(p, st[line.size() - 1].dirty_piece);
                } else if (op.kind == 1) {
                    p.undo_move(line.back()); line.pop_back(); stack->pop();
                } else {
                    chk += net.evaluate(p, stack->top(p)); ++evals;
                }
            }
        }
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        best = std::min(best, ns / double(evals));
    }
    std::printf("evaluations %lld  checksum %lld  best %.1f ns/eval (threats: %s, width %d)\n", evals, chk, best,
                net.has_threats() ? "yes" : "no", net.ft_dim());
    return 0;
}

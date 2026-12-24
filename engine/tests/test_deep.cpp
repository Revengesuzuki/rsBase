// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Deep Analysis (src/search/deep.cpp). The tree must be well formed with consistent scores (negamax), find what a
// plain search finds (a mate), end on "stop" and handle positions without moves.
// Build and run (from engine\, after `make`):
//   g++ -std=c++20 -O2 -march=native -Isrc tests/test_deep.cpp src/*/*.native.o -o test_deep -pthread
// (use the objects of your build: *.native.o for a plain `make`, *.x86-64-avx2.o for ARCH=x86-64-avx2)
//   ./test_deep
// It uses the built-in net, so it does not depend on rsengine.rsnnue.
#include "../src/core/bitboard.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/search/deep.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

using namespace rs;
using namespace rs::Search;

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const std::string& what) {
    if (ok) ++g_pass;
    else { ++g_fail; std::cout << "FAIL: " << what << "\n"; }
}

static Value up(Value v) {   // the same conversion as to_parent in deep.cpp
    if (v >= VALUE_MATE_IN_MAX_PLY) return Value(-v + 1);
    if (v <= VALUE_MATED_IN_MAX_PLY) return Value(-v - 1);
    return Value(-v);
}

struct Run {
    DeepAnalysis da;
    Move best = MOVE_NONE;
    int emits = 0;
    std::string last;
};

static Run run(Engine& eng, const char* fen, DeepConfig cfg, const std::atomic<bool>& abort) {
    Run r;
    Position p;
    p.set_fen(fen);
    SearchOptions opts;
    opts.threads = 1;
    r.best = r.da.run(eng, p, cfg, opts, abort, [&](const std::string& s) { r.emits++; r.last = s; });
    return r;
}

// Checks every node: its move is legal in the parent's position, the parent is listed before it, children are sorted
// best first, and the parent's score equals that of its best child (seen from the parent).
static void check_tree(const Run& r, const char* fen, const std::string& name, int max_size) {
    const auto& N = r.da.nodes();
    std::vector<int> order{0};
    for (size_t i = 0; i < order.size(); ++i)
        for (int k : N[order[i]].kids) order.push_back(k);
    check(int(order.size()) <= max_size, name + ": tree size " + std::to_string(order.size()) + " within the cap");
    for (int id : order) {
        const DeepNode& n = N[id];
        for (int k : n.kids) check(N[k].parent == id, name + ": child knows its parent");
        for (size_t i = 1; i < n.kids.size(); ++i)
            check(up(N[n.kids[i - 1]].value) >= up(N[n.kids[i]].value), name + ": children best first");
        if (!n.kids.empty() && !n.terminal)
            check(n.value == up(N[n.kids[0]].value), name + ": node score is its best child's");
        if (id == 0) continue;
        // replay the path and check that the move is legal there
        std::vector<Move> path;
        for (int x = id; x > 0; x = N[x].parent) path.push_back(N[x].move);
        Position p;
        p.set_fen(fen);
        bool legal = true;
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            MoveList ml;
            MoveGen::generate_legal(p, ml);
            if (std::find(ml.begin(), ml.end(), *it) == ml.end()) { legal = false; break; }
            p.do_move_internal(*it);
        }
        check(legal, name + ": node " + std::to_string(id) + " is reached by legal moves");
    }
    // the text that the GUI reads: begin, one line per node, end
    const std::string& t = r.last;
    check(t.rfind("info string deep begin round ", 0) == 0, name + ": report starts with deep begin");
    const std::string end = "info string deep end";
    check(t.size() >= end.size() && t.compare(t.size() - end.size(), end.size(), end) == 0, name + ": report ends with deep end");
    size_t lines = std::count(t.begin(), t.end(), '\n');
    check(lines == order.size() + 1, name + ": one report line per node");
}

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    (void)NNUE::global_network();
    Engine eng;
    eng.set_hash_mb(32);
    std::atomic<bool> no_abort{false};

    // 1. uci_score
    check(uci_score(Value(31)) == "cp 31", "uci_score cp");
    check(uci_score(mate_in(1)) == "mate 1", "uci_score mate in 1 move");
    check(uci_score(mate_in(3)) == "mate 2", "uci_score mate in 2 moves");
    check(uci_score(mated_in(2)) == "mate -1", "uci_score mated in 1 move");

    // 2. a normal position, two rounds: a well-formed tree with more than one line at the root
    {
        // after 1.e4 e5 2.Nf3 Nc6 the moves Bb5, Bc4 and d4 are close to each other at every depth
        const char* fen = "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3";
        DeepConfig cfg;
        cfg.max_rounds = 2;
        cfg.start_depth = 8;
        cfg.max_size = 25;
        Run r = run(eng, fen, cfg, no_abort);
        check(r.best.is_ok(), "open game: a best move");
        check(r.emits >= 2, "open game: the tree is reported after each round");
        check(r.da.nodes()[0].kids.size() >= 2, "open game: more than one line at the root");
        check(r.best == r.da.nodes()[r.da.nodes()[0].kids[0]].move, "open game: bestmove is the first root line");
        check_tree(r, fen, "open game", cfg.max_size);
    }

    // 3. mate in one: found and scored as mate, and the mated position is a leaf without moves
    {
        const char* fen = "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1";
        DeepConfig cfg;
        cfg.max_rounds = 2;
        cfg.start_depth = 6;
        Run r = run(eng, fen, cfg, no_abort);
        check(move_to_uci(r.best) == "d1d8", "back rank: Rd8 mate is the best move");
        check(r.da.nodes()[0].value == mate_in(1), "back rank: root scored mate in 1");
        const DeepNode& c = r.da.nodes()[r.da.nodes()[0].kids[0]];
        check(c.terminal && c.kids.empty(), "back rank: the mated position is a leaf");
        check(r.last.find("score mate 1 ") != std::string::npos, "back rank: report says mate 1");
        check_tree(r, fen, "back rank", 60);
    }

    // 4. no legal moves at the start: stalemate, nothing to analyse
    {
        Run r = run(eng, "7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", DeepConfig{}, no_abort);
        check(r.best == MOVE_NONE, "stalemate: no best move");
        check(r.da.nodes()[0].terminal && r.da.nodes()[0].value == VALUE_DRAW, "stalemate: a drawn leaf");
    }

    // 5. "stop" before the start and while it runs: ends quickly and keeps what it has
    {
        std::atomic<bool> stop{true};
        auto t0 = std::chrono::steady_clock::now();
        Run r = run(eng, "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3", DeepConfig{}, stop);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        check(ms < 500, "stopped before the start: returns at once (" + std::to_string(ms) + " ms)");
        (void)r;

        std::atomic<bool> stop2{false};
        DeepConfig cfg;   // without a time or round limit only the stop ends it
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(1500)); stop2 = true; });
        t0 = std::chrono::steady_clock::now();
        Run r2 = run(eng, "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3", cfg, stop2);
        ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        t.join();
        check(ms < 2500, "stop while running: ends within a second (" + std::to_string(ms) + " ms)");
        check(r2.best.is_ok(), "stop while running: still gives a move");
    }

    // 6. time limit
    {
        DeepConfig cfg;
        cfg.movetime = 1200;
        auto t0 = std::chrono::steady_clock::now();
        Run r = run(eng, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", cfg, no_abort);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        check(ms >= 1100 && ms < 1700, "movetime 1200: ends on time (" + std::to_string(ms) + " ms)");
        check(r.best.is_ok(), "movetime: a best move");
    }

    // 7. a "stop" that comes before the search has begun still ends it, and arm() makes the engine ready again
    {
        Position p;
        p.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
        SearchOptions opts;
        opts.threads = 1;
        SearchLimits inf;
        inf.infinite = true;
        std::atomic<bool> late{false};   // ends the search if the early stop was lost
        inf.abort = &late;
        std::atomic<bool> done{false};
        std::thread guard([&] { for (int i = 0; i < 300 && !done; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10)); late = true; });
        eng.arm();
        eng.stop();
        auto t0 = std::chrono::steady_clock::now();
        SearchResult r = eng.search(p, inf, opts, true);
        done = true;
        guard.join();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        check(ms < 1000, "stop before the search: ends at once (" + std::to_string(ms) + " ms)");
        check(r.best_move.is_ok(), "stop before the search: still gives a move");
        eng.arm();
        SearchLimits six;
        six.depth = 6;
        check(eng.search(p, six, opts, true).depth == 6, "after arm(): searches again");
    }

    std::cout << g_pass << "/" << (g_pass + g_fail) << " passed\n";
    return g_fail ? 1 : 0;
}

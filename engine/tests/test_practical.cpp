// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Practical chances (src/search/practical.cpp): the shares and points must add up, the replies must be legal, a move
// with one good reply must be seen as one, and a weaker opponent must give away more.
//
//   g++ -std=c++20 -O2 -march=native -Isrc tests/test_practical.cpp src/*/*.native.o -o test_practical -pthread
//   ./test_practical
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include "../src/core/bitboard.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/search/practical.hpp"

using namespace rs;
using namespace rs::Search;

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const std::string& what) {
    if (ok) ++g_pass;
    else { ++g_fail; std::cout << "FAIL: " << what << "\n"; }
}

struct Run {
    std::unique_ptr<PracticalReport> r = std::make_unique<PracticalReport>();
    Move best = MOVE_NONE;
    int emits = 0;
    std::string last;
    int64_t ms = 0;
    const PracticalMove* find(const std::string& uci) const {
        for (const auto& m : r->moves()) if (move_to_uci(m.move) == uci) return &m;
        return nullptr;
    }
};

static Run run(Engine& eng, const std::string& fen, const PracticalConfig& cfg, const std::atomic<bool>& abort) {
    Run x;
    Position p;
    p.set_fen(fen);
    SearchOptions opts;
    opts.threads = 1;
    eng.clear_hash();
    const auto t0 = std::chrono::steady_clock::now();
    x.best = x.r->run(eng, p, cfg, opts, abort, [&](const std::string& s) { x.emits++; x.last = s; });
    x.ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    return x;
}

static bool legal(const Position& p, Move m) {
    MoveList l;
    MoveGen::generate_legal(p, l);
    return std::find(l.begin(), l.end(), m) != l.end();
}

static void check_report(const Run& x, const std::string& fen, const std::string& name) {
    Position p;
    p.set_fen(fen);
    size_t lines = 2;
    const auto& mv = x.r->moves();
    for (size_t i = 0; i < mv.size(); ++i) {
        const PracticalMove& m = mv[i];
        const std::string at = name + " " + move_to_uci(m.move);
        lines += 1 + m.replies.size();
        check(legal(p, m.move), at + ": legal");
        check(i == 0 || mv[i - 1].against >= m.against, at + ": best chances first");
        check(m.against >= m.best && m.against <= 1 && m.best >= 0, at + ": errors only add points");
        Position q = p;
        q.do_move_internal(m.move);
        double sum = 0, given = 0, holds = 0;
        for (size_t k = 0; k < m.replies.size(); ++k) {
            const PracticalReply& r = m.replies[k];
            check(legal(q, r.move), at + ": legal reply " + move_to_uci(r.move));
            check(r.loss >= 0 && (k > 0 || r.loss == 0), at + ": the first reply is the best one");
            sum += r.chance;
            given += r.chance * r.loss;
            if (r.loss <= 0.04) holds += r.chance;
            Position z = q;
            z.do_move_internal(r.move);
            check(r.pv.empty() || legal(z, r.pv[0]), at + ": the line goes on with a legal move");
        }
        if (m.replies.empty()) continue;
        check(std::abs(sum - 1) < 1e-6, at + ": the chances add up to one (" + std::to_string(sum) + ")");
        check(std::abs(m.best + given - m.against) < 1e-6, at + ": the points add up");
        check(std::abs(holds - m.holds) < 1e-6, at + ": the share of good replies");
    }
    check(!mv.empty() && x.best == mv[0].move, name + ": bestmove is the first move");
    check(x.last.rfind("info string practical begin elo ", 0) == 0, name + ": the report starts with begin");
    check(x.last.size() > 26 && x.last.substr(x.last.size() - 26) == "info string practical done", name + ": the last report ends with done");
    check(size_t(std::count(x.last.begin(), x.last.end(), '\n')) + 1 == lines, name + ": one line per move and reply");
    check(x.emits >= int(mv.size()), name + ": a report after every move");
}

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    (void)NNUE::global_network();
    Engine eng;
    eng.set_hash_mb(32);
    std::atomic<bool> go_on{false};
    PracticalConfig cfg;
    cfg.depth = 11;

    // 1. the two knights: after 4.Ng5 only 4...d5 holds, and most quiet moves have several good replies
    {
        const std::string fen = "r1bqkb1r/pppp1ppp/2n2n2/4p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 4 4";
        cfg.elo = 1200;
        cfg.lines = 8;   // enough that 4.Ng5 is always among them
        const Run weak = run(eng, fen, cfg, go_on);
        check_report(weak, fen, "two knights 1200");
        check(weak.r->moves().size() >= 2, "two knights: several moves are close");
        const PracticalMove* g5 = weak.find("f3g5");
        check(g5 && !g5->replies.empty() && move_to_uci(g5->replies[0].move) == "d7d5", "4.Ng5: 4...d5 is the best reply");
        check(g5 && g5->good == 1, "4.Ng5: it is the only good one");
        check(g5 && g5->holds < 0.95, "4.Ng5: a player of 1200 does not always find it");
        const Run again = run(eng, fen, cfg, go_on);
        check(again.last == weak.last, "the same position gives the same report");
        cfg.elo = 2600;
        const Run strong = run(eng, fen, cfg, go_on);
        check_report(strong, fen, "two knights 2600");
        cfg.elo = 600;
        const Run beginner = run(eng, fen, cfg, go_on);
        check_report(beginner, fen, "two knights 600");
        const auto gain = [](const Run& r) { double s = 0; for (const auto& m : r.r->moves()) s += m.against - m.best; return s / double(r.r->moves().size()); };
        check(gain(beginner) > gain(strong), "a beginner gives away more than a strong player");
        cfg.lines = PracticalConfig().lines;
    }

    // 2. mate in one: only mates are compared, and nothing can be answered
    {
        const std::string fen = "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1";
        cfg.elo = 1600;
        cfg.depth = 6;
        const Run x = run(eng, fen, cfg, go_on);
        check(move_to_uci(x.best) == "d1d8" && x.r->moves().size() == 1, "back rank: only the mate");
        check(x.r->moves()[0].score == mate_in(1) && x.r->moves()[0].best == 1.0 && x.r->moves()[0].replies.empty(), "back rank: scored as mate");
        check(x.last.find("move d1d8 score mate 1 best 1000 against 1000") != std::string::npos, "back rank: the report says so");
    }

    // 3. one legal reply, one legal move, and none
    {
        const Run x = run(eng, "7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", cfg, go_on);
        check(x.best == MOVE_NONE && x.r->moves().empty() && x.emits == 1, "stalemate: an empty report");
        const std::string fen = "k7/8/8/8/8/8/r7/7K w - - 0 1";   // the king has two moves
        const Run y = run(eng, fen, cfg, go_on);
        check_report(y, fen, "king and rook");
        const std::string forced = "7k/8/8/8/8/8/6q1/7K w - - 0 1";   // Kxg2 is the only move and leaves a draw
        const Run z = run(eng, forced, cfg, go_on);
        check(z.r->moves().size() == 1 && z.r->moves()[0].best == 0.5 && z.r->moves()[0].score == VALUE_DRAW, "bare kings are a draw");
    }

    // 4. the clock and "stop"
    {
        PracticalConfig c;
        c.movetime = 1500;
        const std::string fen = "r2q1rk1/pp2bppp/2n1bn2/2pp4/8/1P1P1NP1/PB2PPBP/RN1Q1RK1 w - - 0 10";
        const Run x = run(eng, fen, c, go_on);
        check_report(x, fen, "clock");
        check(x.ms < 3500, "the report ends near its time (" + std::to_string(x.ms) + " ms)");
        std::atomic<bool> stop{true};
        const Run y = run(eng, fen, c, stop);
        check(y.ms < 500, "stopped before the start: returns at once (" + std::to_string(y.ms) + " ms)");
        std::atomic<bool> later{false};
        c.movetime = 60000;
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(700)); later = true; });
        const Run z = run(eng, fen, c, later);
        t.join();
        check(z.ms < 1700, "stop while running: ends within a second (" + std::to_string(z.ms) + " ms)");
        check(z.best.is_ok(), "stop while running: still gives a move");
    }

    std::cout << g_pass << "/" << (g_pass + g_fail) << " passed\n";
    return g_fail ? 1 : 0;
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Building a repertoire (src/db/repbuild.cpp) from a small made-up opening tree: every move of the opponent that is
// frequent enough gets an answer, a move that loses something is not taken although it was played most, the user's own
// answers stay, and the result does not depend on the number of threads.
//
//   g++ -std=c++20 -O2 -march=native -Isrc tests/test_repbuild.cpp src/*/*.native.o -o test_repbuild -pthread
//   ./test_repbuild
#include <algorithm>
#include <atomic>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include "../src/core/bitboard.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/repbuild.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"

using namespace rs;
using namespace rs::db;

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const std::string& what) {
    if (ok) ++g_pass;
    else { ++g_fail; std::cout << "FAIL: " << what << "\n"; }
}

static Position start_position() { Position p; p.set_fen(Position::START_FEN); return p; }

// The tree of a list of lines, each with the games that played it and their results
struct Games {
    std::map<Key, std::map<uint16_t, PlayedMove>> at;
    void add(const std::string& line, uint32_t n, uint32_t w, uint32_t d) {
        Position p = start_position();
        std::istringstream ss(line);
        for (std::string u; ss >> u;) {
            const Move m = p.parse_uci_move(u);
            if (m == MOVE_NONE) { check(false, "the test has an illegal move: " + u + " in " + line); return; }
            PlayedMove& x = at[p.key()][m.raw()];
            x.move = m.raw();
            x.n += n; x.w += w; x.d += d; x.b += n - w - d;
            p.do_move_internal(m);
        }
    }
    PlayedMoves lookup() const {
        return [this](Key k) {
            std::vector<PlayedMove> v;
            if (const auto it = at.find(k); it != at.end()) for (const auto& [m, x] : it->second) v.push_back(x);
            return v;
        };
    }
};

struct Built {
    std::map<std::string, std::vector<BuiltMove>> by_line;   // "e2e4 e7e5"
    std::vector<std::string> order;
    BuildStats st;
    bool all = false;
    int most_known = 0;
    // the answers after a line: "g1f3", two of them with a space between
    std::string answer(const std::string& line) const {
        const auto it = by_line.find(line);
        std::string s;
        if (it != by_line.end()) for (const auto& b : it->second) s += (s.empty() ? "" : " ") + move_to_uci(Move(b.move));
        return s;
    }
    const BuiltMove* first(const std::string& line) const { const auto it = by_line.find(line); return it == by_line.end() ? nullptr : &it->second[0]; }
};

static Built build(const Games& g, BuildOptions o, const Position& from = start_position()) {
    Built r;
    if (o.nodes == 150000) o.nodes = 20000;
    r.all = build_repertoire(from, o, g.lookup(), [&](const BuiltMove& b) {
        std::string line;
        for (uint16_t m : b.line) line += (line.empty() ? "" : " ") + move_to_uci(Move(m));
        r.by_line[line].push_back(b);
        r.order.push_back(line + ">" + move_to_uci(Move(b.move)) + ">" + std::to_string(b.cp) + ">" + std::to_string(b.reach));
        Position p = from;
        for (uint16_t m : b.line) p.do_move_internal(Move(m));
        check(p.to_fen() == b.fen, "the line leads to the position: " + line);
        check(p.side_to_move() == o.side, "the user is to move: " + line);
        check(p.is_legal(Move(b.move)), "the answer is legal: " + line);
        check(b.cp <= b.best_cp, "no answer is better than the best move: " + line);
    }, [&](uint32_t done, uint32_t known) { r.most_known = std::max(r.most_known, int(known)); check(done <= known, "progress stays in its bounds"); }, r.st);
    return r;
}

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    (void)NNUE::global_network();

    Games g;
    g.add("e2e4 e7e5 g1f3 b8c6 f1b5 a7a6 b5a4 g8f6", 600, 250, 200);
    g.add("e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 c2c3 g8f6", 300, 180, 60);
    g.add("e2e4 e7e5 g1f3 g8f6 f3e5 d7d6 e5f3 f6e4", 200, 80, 80);
    g.add("e2e4 e7e5 g1f3 d7d6 d2d4 e5d4 f3d4 g8f6", 100, 60, 20);
    g.add("e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6", 500, 220, 140);
    g.add("e2e4 c7c5 g1f3 b8c6 d2d4 c5d4 f3d4 g8f6", 250, 100, 80);
    g.add("e2e4 e7e6 d2d4 d7d5 b1c3 g8f6 c1g5 f8e7", 240, 110, 70);
    g.add("e2e4 g7g5 d2d4 f8g7", 2, 2, 0);
    g.add("d2d4 d7d5 c2c4 e7e6 b1c3 g8f6 c1g5 f8e7", 700, 300, 250);
    g.add("d2d4 g8f6 c2c4 g7g6 b1c3 f8g7 e2e4 d7d6", 300, 130, 90);

    {   // White, the moves that were played most
        BuildOptions o;
        o.goal = 20; o.own_moves = 4;
        const Built r = build(g, o);
        check(r.all && !r.st.cut, "the whole repertoire was built");
        check(r.answer("") == "e2e4", "1.e4 was played most");
        check(r.answer("e2e4 e7e5") == "g1f3" && r.answer("e2e4 c7c5") == "g1f3" && r.answer("e2e4 e7e6") == "d2d4", "the usual second moves");
        check(r.answer("e2e4 e7e5 g1f3 b8c6") == "f1b5", "the Spanish was played most");
        check(!r.first("e2e4 g7g5"), "two games in 2,192 do not need an answer");
        const auto* k = r.first("e2e4 e7e5");
        check(k && k->source == BuiltMove::Games && k->n == 1200 && k->known == 1200 && k->score2 == 2 * (250 + 180 + 80 + 60) + (200 + 60 + 80 + 20), "games and score of an answer");
        check(k && std::abs(k->reach - 1200.0 / 2192) < 1e-6, "1...e5 comes up in 1,200 of 2,192 games");
        size_t longest = 0;
        for (const auto& [line, v] : r.by_line) longest = std::max(longest, v[0].line.size());
        check(longest == 6, "four own moves are the end");
        check(r.st.positions == r.by_line.size() && r.st.kept == 0, "every position is counted once");
        // every reply that is frequent enough has an answer
        for (const auto& [line, v] : r.by_line) {
            if (v[0].line.size() >= 6) continue;
            Position p = start_position();
            for (uint16_t m : v[0].line) p.do_move_internal(Move(m));
            p.do_move_internal(Move(v[0].move));
            uint64_t total = 0;
            for (const auto& x : g.lookup()(p.key())) total += x.n;
            for (const auto& x : g.lookup()(p.key())) {
                if (x.n < 3 || v[0].reach * x.n / double(total) * o.goal < 1) continue;
                check(r.first(line + (line.empty() ? "" : " ") + move_to_uci(Move(v[0].move)) + " " + move_to_uci(Move(x.move))) != nullptr, "answered: " + line + " then " + move_to_uci(Move(x.move)));
            }
        }
        for (unsigned t : {2u, 5u}) {
            BuildOptions o2 = o;
            o2.threads = t;
            check(build(g, o2).order == r.order, "the same repertoire with " + std::to_string(t) + " threads");
        }
        BuildOptions all = o;
        all.goal = 10000;
        check(!build(g, all).first("e2e4 g7g5"), "among many games a move needs three of them");
    }
    {   // Black: the first decision comes after White's move
        BuildOptions o;
        o.side = BLACK; o.goal = 20; o.own_moves = 3;
        const Built r = build(g, o);
        check(!r.first("") && r.answer("e2e4") == "e7e5" && r.answer("d2d4") == "d7d5", "Black answers both first moves");
        const auto* k = r.first("e2e4");
        check(k && k->score2 == 2 * (1200 - 570 - 360) + 360, "the score is Black's");
        // from a position on the board
        Position p = start_position();
        for (const char* u : {"e2e4", "c7c5"}) p.do_move_internal(p.parse_uci_move(u));
        const Built s = build(g, o, p);
        check(s.by_line.count("g1f3") == 1 && s.by_line.size() >= 3, "a repertoire from 1.e4 c5 on");
        check(s.answer("g1f3") == "d7d6", "after 2.Nf3");
    }
    {   // the best results, and a move that was played most but loses a piece
        BuildOptions o;
        o.goal = 20; o.own_moves = 3; o.style = BuildStyle::Score;
        check(build(g, o).answer("e2e4 e7e5 g1f3 b8c6") == "f1c4", "the Italian scored best");
        Games bad = g;
        bad.add("e2e4 e7e5 d1h5 b8c6 h5e5 c6e5", 9000, 8900, 50);
        for (const BuildStyle s : {BuildStyle::Played, BuildStyle::Score, BuildStyle::Short}) {
            o.style = s;
            const Built r = build(bad, o);
            check(r.first("e2e4 e7e5 d1h5 b8c6") == nullptr || r.answer("e2e4 e7e5 d1h5 b8c6") != "h5e5", "no queen for a pawn");
        }
        Games only;
        only.add("e2e4 e7e5 g1f3 b8c6 f3e5 c6e5", 1000, 900, 50);
        o.style = BuildStyle::Played;
        const Built r = build(only, o);
        const auto* k = r.first("e2e4 e7e5 g1f3 b8c6");
        check(k && k->source == BuiltMove::Engine && move_to_uci(Move(k->move)) != "f3e5" && k->n == 0, "the engine answers where the only move of the games loses a knight");
    }
    {   // the least to learn: after 1.d4 there are two moves to answer here, after 1.e4 there are three
        BuildOptions o;
        o.goal = 20; o.own_moves = 3; o.style = BuildStyle::Short;
        const Built r = build(g, o);
        o.style = BuildStyle::Played;
        check(r.answer("") == "d2d4", "1.d4 has less to learn");
        check(r.st.positions < build(g, o).st.positions, "and the repertoire is smaller");
    }
    {   // the user's own answers stay, also two of them and a bad one
        BuildOptions o;
        o.goal = 20; o.own_moves = 3;
        Position p = start_position();
        const auto prepare = [&](std::initializer_list<const char*> line, std::initializer_list<const char*> moves) {
            Position q = p;
            for (const char* u : line) q.do_move_internal(q.parse_uci_move(u));
            for (const char* u : moves) o.prepared[q.key()].push_back(q.parse_uci_move(u).raw());
        };
        prepare({}, {"e2e4", "d2d4"});
        prepare({"e2e4", "e7e5"}, {"d1h5"});
        const Built r = build(g, o);
        check(r.answer("") == "e2e4 d2d4", "both first moves stay");
        const auto* k = r.first("e2e4 c7c5");
        check(k && std::abs(k->reach - 0.5 * 750 / 2192) < 1e-6, "each comes up in half of the games");
        check(r.answer("d2d4 d7d5") == "c2c4", "and both go on");
        const auto* q = r.first("e2e4 e7e5");
        check(q && q->source == BuiltMove::Kept && r.answer("e2e4 e7e5") == "d1h5" && q->cp < q->best_cp, "a prepared move stays, with its score");
        check(r.st.kept == 2, "two positions had an answer");
    }
    {   // another order of moves leads to one answer
        Games t;
        t.add("d2d4 d7d5 c2c4 e7e6 b1c3 g8f6 c1g5 f8e7", 500, 200, 200);
        t.add("d2d4 e7e6 c2c4 d7d5 b1c3 g8f6 c1g5 f8e7", 500, 200, 200);
        BuildOptions o;
        o.goal = 50; o.own_moves = 4;
        const Built r = build(t, o);
        int n = 0;
        for (const auto& [line, v] : r.by_line) n += v[0].line.size() == 4;
        check(n == 1, "one position after 2...e6 and 2...d5");
        const auto* k = r.first("d2d4 d7d5 c2c4 e7e6");
        check((k ? k : r.first("d2d4 e7e6 c2c4 d7d5")) != nullptr && (k ? k : r.first("d2d4 e7e6 c2c4 d7d5"))->reach > 0.99, "with the games of both");
    }
    {   // the limit, the end by the user, and positions without games
        BuildOptions o;
        o.goal = 50; o.own_moves = 5; o.max_positions = 4;
        const Built r = build(g, o);
        check(r.st.positions == 4 && r.st.cut && r.most_known == 4, "four positions at most, those that come up most often");
        check(r.answer("e2e4 e7e5") == "g1f3" && r.answer("e2e4 c7c5") == "g1f3" && r.answer("e2e4 e7e6") == "d2d4", "the most frequent first");
        std::atomic<bool> stop{true};
        o.stop = &stop;
        const Built s = build(g, o);
        check(!s.all && s.by_line.empty(), "stopped before the first answer");
        o.stop = nullptr;
        const Built e = build(Games{}, o);
        check(e.all && e.st.positions == 1 && e.first("") && e.first("")->source == BuiltMove::Engine, "without games there is only the engine's move");
        o.side = BLACK;
        check(build(Games{}, o).st.positions == 0, "and for Black nothing to answer");
        Position mate;
        mate.set_fen("rnb1kbnr/pppp1ppp/8/4p3/6Pq/5P2/PPPPP2P/RNBQKBNR w KQkq - 1 3");
        o.side = WHITE;
        check(build(g, o, mate).st.positions == 0, "nothing after a mate");
    }
    std::cout << g_pass << "/" << (g_pass + g_fail) << " passed\n";
    return g_fail ? 1 : 0;
}

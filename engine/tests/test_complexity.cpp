// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Complexity of a position (src/explain/complexity): hand-made cases and the output format of the UCI command.
//   make -f Makefile -f tests/explain-tests.mk explain-tests   (builds and runs it with the other commentary tests)

#include "../src/core/bitboard.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/explain/complexity.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

using namespace rs;

static int fails = 0, checks = 0;

static void check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) { ++fails; std::printf("FAIL %s\n", what.c_str()); }
}

static Explain::Complexity at(const std::string& fen, Square prev_to = SQ_NONE) {
    Position p;
    p.set_fen(fen);
    return Explain::position_complexity(p, prev_to);
}

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    // the net that ships with rsBase, because the app uses it too; run from engine\, where rsengine.rsnnue is
    if (!NNUE::global_network().load("rsengine.rsnnue")) { std::printf("complexity: rsengine.rsnnue not found (run from engine/)\n"); return 1; }

    // the start position: many good moves, nothing to get wrong
    auto c = at(Position::START_FEN);
    check(c.moves == 20 && c.score <= 10, "start position low (" + std::to_string(c.score) + ")");

    // one legal move: no decision
    c = at("7k/8/8/8/8/8/r7/7K w - - 0 1");
    check(c.moves == 1 && c.score == 0, "forced move scores 0");

    // no legal moves (mate): empty
    c = at("8/8/8/8/8/5k2/6q1/7K w - - 0 1");
    check(c.moves == 0 && c.score == 0, "mated: nothing");

    // Black threatens Qxg2 mate, so many White moves lose at once
    c = at("6k1/5ppp/8/8/8/6q1/r5PP/3R2K1 w - - 0 1");
    check(c.losing >= 3, "mate threat: losing moves counted (" + std::to_string(c.losing) + ")");

    // a queen down, but Rd8 mates: one winning move among many that lose
    c = at("6k1/5ppp/8/8/8/8/q4PPP/3R2K1 w - - 0 1");
    check(c.good == 1 && c.score >= 80, "mate in one is a narrow path (" + std::to_string(c.score) + ", good " + std::to_string(c.good) + ")");

    // recapturing is obvious, so the score is low even though it is the only good move
    const std::string rec = "rnb1kbnr/ppp2ppp/8/3p4/3P4/8/PPP2PPP/RNBqKBNR w KQkq - 0 5";
    auto plain = at(rec);
    auto taken = at(rec, SQ_D1);
    check(taken.score < plain.score || plain.score == 0, "recapture discounted (" + std::to_string(plain.score) + " -> " + std::to_string(taken.score) + ")");
    check(taken.score <= 35, "recapture low (" + std::to_string(taken.score) + ")");

    // a quiet, closed position: low
    c = at("r1bq1rk1/pp2bppp/2n1pn2/2pp4/3P4/2PBPN2/PP1N1PPP/R2QK2R w KQ - 0 8");
    check(c.score <= 20, "quiet position low (" + std::to_string(c.score) + ")");

    // in a dead-won endgame a lost pawn changes nothing, so it is not hard
    c = at("8/8/4k3/8/8/2Q5/5K2/8 w - - 0 1");
    check(c.score <= 30, "won endgame low (" + std::to_string(c.score) + ")");

    // the UCI command gives one entry per position, the start position first, and stops at an illegal move
    std::string out = Explain::complexity_command(" fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 moves e2e4 e7e5 g1f3");
    std::istringstream is(out);
    std::vector<std::string> t;
    for (std::string x; is >> x; ) t.push_back(x);
    check(t.size() == 10 && t[0] == "complexity" && t[5] == "tension", "command: four positions, then their tension (" + out + ")");
    bool shape = true;
    for (size_t i = 1; i < 5; ++i) {
        auto a = t[i].find(':'), b = t[i].find('/');
        if (a == std::string::npos || b == std::string::npos || b < a) shape = false;
    }
    check(shape, "command: score:good/moves");
    // nothing is attacked at the start; after 1.e4 e5 2.Nf3 only the e5 pawn is, and no path runs through it
    check(t.size() == 10 && t[6] == "0@-" && t[9] == "0@-", "tension: none in the first moves (" + out + ")");
    {
        // the white rook guards the bishop and the black rook attacks it: paths run through d2
        Position p;
        p.set_fen("4k3/8/8/8/3r4/8/3B4/3RK3 w - - 0 1");
        const Explain::Tension q = Explain::position_tension(p);
        check(q.key == SQ_D2 && q.value > 0, "tension: the bishop between the rooks");
    }
    out = Explain::complexity_command("fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 moves e2e4 e2e4 e7e5");
    check(std::count(out.begin(), out.end(), ':') == 2, "command: stops at the illegal move (" + out + ")");
    check(Explain::complexity_command("fen nonsense") == "complexity", "command: bad FEN gives the bare head");
    check(Explain::complexity_command("") == "complexity", "command: empty");

    // a whole game must take well under a second
    std::string moves = " moves";
    for (const char* m : {"e2e4", "c7c5", "g1f3", "d7d6", "d2d4", "c5d4", "f3d4", "g8f6", "b1c3", "a7a6", "c1e3", "e7e5", "d4b3", "c8e6", "f2f3", "f8e7", "d1d2", "e8g8", "e1c1", "b8d7", "g2g4", "b7b5", "g4g5", "b5b4", "c3e2", "f6e8", "f3f4", "a6a5", "f4f5", "a5a4", "b3d4", "e5d4", "e2d4", "b4b3", "c1b1", "b3c2"})
        moves += std::string(" ") + m;
    auto t0 = std::chrono::steady_clock::now();
    out = Explain::complexity_command("fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1" + moves);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    check(std::count(out.begin(), out.end(), ':') == 37, "command: whole Najdorf line");
    std::printf("complexity: %d/%d checks passed, 37 positions in %.1f ms\n", checks - fails, checks, ms);
    return fails ? 1 : 0;
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Incremental keys (pawn, minor, non-pawn), cuckoo tables, upcoming repetition and the fifty-move rule. Build (from
// engine/): g++ -std=c++20 -O2 -Isrc tests/test_keys.cpp $(ls src/*/*.cpp | grep -v main.cpp) -o test_keys -pthread
#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "core/position.hpp"
#include "core/movegen.hpp"
#include <cstdio>
#include <random>
#include <deque>

using namespace rs;
static int fails = 0, checks = 0;
#define CHECK(c, msg) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL: %s\n", msg); } } while (0)

int main() {
    Bitboards::init();
    Zobrist::init();
    CHECK(Zobrist::cuckoo_count() == 3668, "cuckoo table holds the 3668 reversible moves");

    // random games with castling, captures, promotions and en passant: the incremental keys must equal keys computed
    // from scratch
    std::mt19937 rng(12345);
    const char* starts[] = { Position::START_FEN, "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
                             "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8" };
    int compared = 0;
    for (const char* fen : starts) {
        for (int game = 0; game < 60; ++game) {
            Position pos; pos.set_fen(fen);
            std::deque<StateInfo> states;
            for (int ply = 0; ply < 120; ++ply) {
                MoveList ml; MoveGen::generate_legal(pos, ml);
                if (ml.empty()) break;
                states.emplace_back();
                pos.do_move(ml[int(rng() % ml.size())], states.back());
                Position fresh; fresh.set_fen(pos.to_fen());
                bool same = fresh.key() == pos.key() && fresh.pawn_key() == pos.pawn_key() && fresh.minor_key() == pos.minor_key()
                         && fresh.nonpawn_key(WHITE) == pos.nonpawn_key(WHITE) && fresh.nonpawn_key(BLACK) == pos.nonpawn_key(BLACK);
                if (!same) { CHECK(false, ("incremental keys differ after a move in " + pos.to_fen()).c_str()); goto next_game; }
                ++compared;
            }
        next_game:;
        }
    }
    CHECK(compared > 20000, "enough positions compared");
    std::printf("keys compared in %d positions\n", compared);

    // upcoming repetition: after 1.Nf3 Nf6 2.Ng1 Black can repeat the start position with ...Ng8
    {
        Position pos; pos.set_fen(Position::START_FEN);
        std::deque<StateInfo> st;
        for (const char* u : {"g1f3", "g8f6", "f3g1"}) { st.emplace_back(); pos.do_move(pos.parse_uci_move(u), st.back()); }
        CHECK(pos.upcoming_repetition(10), "upcoming repetition found inside the search line");
        CHECK(!pos.upcoming_repetition(2), "a repetition before the root is not counted");
        Position p2; p2.set_fen(Position::START_FEN);
        std::deque<StateInfo> s2;
        for (const char* u : {"g1f3", "g8f6", "e2e4"}) { s2.emplace_back(); p2.do_move(p2.parse_uci_move(u), s2.back()); }
        CHECK(!p2.upcoming_repetition(10), "no upcoming repetition after a pawn move");
    }
    // fifty-move rule: a draw at 100 plies, but not when the side to move is checkmated
    {
        Position a; a.set_fen("7k/5Q2/6K1/8/8/8/8/8 b - - 100 80");
        CHECK(a.is_fifty_move_draw(), "fifty-move draw with legal moves");
        Position b; b.set_fen("7k/6Q1/6K1/8/8/8/8/8 b - - 100 80");
        CHECK(b.in_check() && !b.is_fifty_move_draw(), "checkmate on the 100th ply is not a draw");
        Position c; c.set_fen("7k/5Q2/6K1/8/8/8/8/8 b - - 99 80");
        CHECK(!c.is_fifty_move_draw(), "99 plies is not a draw yet");
    }
    std::printf("test_keys: %d/%d passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}

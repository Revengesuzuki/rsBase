// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The distance-to-mate table for K+B+N vs K (src/tb/kbnk). Every value must follow from the values of its children
// according to the engine's own move generator, positions with colours reversed must agree, and a few known positions
// must give known values. Build (from engine/): g++ -std=c++20 -O2 -Isrc tests/test_kbnk.cpp $(ls src/*/*.cpp | grep
// -v main.cpp) -o test_kbnk -pthread
#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "core/position.hpp"
#include "core/movegen.hpp"
#include "tb/kbnk.hpp"
#include <cstdio>
#include <random>
#include <algorithm>
#include <string>

using namespace rs;
static int fails = 0, checks = 0;
#define CHECK(c, msg) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL: %s\n", std::string(msg).c_str()); } } while (0)

// The value from the table for the side to move: mate in p plies = 1000 - p, mated in p plies = -1000 + p, no forced
// mate = 0. If a piece was taken and the position is no longer K+B+N vs K, there is no forced mate either.
static int score(const Position& pos) {
    int plies; bool wins;
    if (!KBNK::probe(pos, plies, wins) || plies < 0) return 0;
    return wins ? 1000 - plies : -1000 + plies;
}

static std::string fen_of(int sk, int wk, int b, int n, bool strong_white, bool strong_to_move) {
    char board[64];
    for (char& c : board) c = 0;
    board[sk] = strong_white ? 'K' : 'k';
    board[wk] = strong_white ? 'k' : 'K';
    board[b]  = strong_white ? 'B' : 'b';
    board[n]  = strong_white ? 'N' : 'n';
    std::string fen;
    for (int r = 7; r >= 0; --r) {
        int empty = 0;
        for (int f = 0; f < 8; ++f) {
            const char c = board[r * 8 + f];
            if (!c) { ++empty; continue; }
            if (empty) { fen += char('0' + empty); empty = 0; }
            fen += c;
        }
        if (empty) fen += char('0' + empty);
        if (r) fen += '/';
    }
    const bool white_to_move = strong_white == strong_to_move;
    return fen + (white_to_move ? " w - - 0 1" : " b - - 0 1");
}

static bool legal(const Position& pos) {
    const Color them = ~pos.side_to_move();
    return !(pos.attackers_to(pos.king_square(them)) & pos.pieces(pos.side_to_move()));
}

int main() {
    Bitboards::init();
    Zobrist::init();
    KBNK::ensure_built();

    // known values (plies to mate)
    struct Known { const char* fen; int plies; } known[] = {
        { "8/8/8/4k3/8/8/8/KBN5 w - - 0 1", 59 },     // mate in 30
        { "7k/8/8/8/8/8/8/4KBN1 w - - 0 1", 55 },     // mate in 28, with the king in the wrong corner
        { "4kbn1/8/8/8/3K4/8/8/8 b - - 0 1", 59 },    // Black has the pieces
    };
    for (const Known& k : known) {
        Position pos; pos.set_fen(k.fen);
        int plies; bool wins;
        CHECK(KBNK::probe(pos, plies, wins) && wins && plies == k.plies,
              std::string("known value for ") + k.fen + ": got " + std::to_string(plies));
    }
    {
        Position pos; pos.set_fen("8/8/8/8/8/8/8/KBN4k b - - 0 1");
        int plies; bool wins;
        CHECK(KBNK::probe(pos, plies, wins) && !wins && plies > 0, "weak side to move is reported as the losing side");
    }
    {
        Position pos; pos.set_fen("8/8/8/8/8/8/8/KBNk4 b - - 0 1");   // Kxc1 is legal, so there is no forced mate
        int plies; bool wins;
        CHECK(KBNK::probe(pos, plies, wins) && plies == -1, "a knight the king can take means no forced mate");
    }
    {
        Position pos; pos.set_fen("8/8/8/8/8/8/1P6/KBN4k w - - 0 1");
        int plies; bool wins;
        CHECK(!KBNK::probe(pos, plies, wins), "other material on the board: not probed");
    }

    // random positions: consistent with their children, and the same value with colours reversed
    std::mt19937 rng(2026);
    int tested = 0, won = 0, longest = 0;
    while (tested < 20000) {
        const int sk = int(rng() % 64), wk = int(rng() % 64), b = int(rng() % 64), n = int(rng() % 64);
        if (sk == wk || sk == b || sk == n || wk == b || wk == n || b == n) continue;
        const bool strong_white = rng() & 1, strong_to_move = rng() & 1;
        Position pos; pos.set_fen(fen_of(sk, wk, b, n, strong_white, strong_to_move));
        if (!legal(pos)) continue;
        ++tested;

        const int v = score(pos);
        MoveList ml; MoveGen::generate_legal(pos, ml);
        int expected = ml.size() == 0 ? (pos.in_check() ? -1000 : 0) : -100000;
        for (int i = 0; i < ml.size(); ++i) {
            StateInfo st;
            pos.do_move(ml[i], st);
            const int c = score(pos);   // from the point of view of the child's side to move
            pos.undo_move(ml[i]);
            expected = std::max(expected, c > 0 ? -c + 1 : c < 0 ? -c - 1 : 0);
        }
        CHECK(v == expected, "value does not follow from the children in " + pos.to_fen()
              + " (table " + std::to_string(v) + ", children " + std::to_string(expected) + ")");

        Position mirror; mirror.set_fen(fen_of(sk ^ 56, wk ^ 56, b ^ 56, n ^ 56, !strong_white, strong_to_move));
        CHECK(score(mirror) == v, "colour mirror differs for " + pos.to_fen());

        if (v > 0) { ++won; longest = std::max(longest, 1000 - v); }
    }
    std::printf("%d random positions, %d won for the side to move, longest %d plies\n", tested, won, longest);
    std::printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}

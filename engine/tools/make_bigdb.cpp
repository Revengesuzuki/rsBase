// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// make_bigdb: writes a large artificial PGN database for speed tests of rsdb (open, filters, tree, search). Each game
// starts with the first 8-24 plies of a random game from a real PGN file, so the opening tree has the shape of a real
// database: a few main lines with many branches. It goes on with random legal moves, half of the time a capture,
// until 50-130 plies or the end of the game. Players, events, dates and ratings come from fixed lists, so that
// filters and the player index have realistic work to do. The same seed gives the same file.
//
// Build (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tools/make_bigdb.cpp $(ls src/*/*.o | grep -v main) -o make_bigdb -pthread
// Run:
//   make_bigdb <openings.pgn> <out.pgn> <games> [seed] [threads]
// This is a test tool and not part of rsBase.

#include "core/bitboard.hpp"
#include "core/movegen.hpp"
#include "core/pgn.hpp"
#include "core/position.hpp"
#include "core/zobrist.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace rs;

namespace {

struct Opening { std::string fen; std::vector<Move> moves; };

std::string game_text(std::mt19937_64& rng, const std::vector<Opening>& ops, long n) {
    const Opening& op = ops[rng() % ops.size()];
    Position pos;
    pos.set_fen(op.fen);
    std::deque<StateInfo> st;
    std::string moves;
    const int prefix = std::min<int>(int(op.moves.size()), 8 + int(rng() % 17));
    const int target = 50 + int(rng() % 81);
    int ply = 0;
    auto add = [&](Move m) {
        if (pos.side_to_move() == WHITE) moves += std::to_string(pos.game_ply() / 2 + 1) + ". ";
        moves += PGN::move_to_san(pos, m);
        moves += ' ';
        st.emplace_back();
        pos.do_move(m, st.back());
        ++ply;
    };
    for (; ply < prefix; ) add(op.moves[ply]);
    std::string result;
    while (ply < target) {
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        if (ml.empty()) { result = pos.in_check() ? (pos.side_to_move() == WHITE ? "0-1" : "1-0") : "1/2-1/2"; break; }
        MoveList caps;
        MoveGen::generate_legal(pos, caps, true);
        add((!caps.empty() && (rng() & 1)) ? caps[int(rng() % caps.size())] : ml[int(rng() % ml.size())]);
    }
    if (result.empty()) { static const char* r[] = {"1-0", "0-1", "1/2-1/2", "1/2-1/2", "1-0"}; result = r[rng() % 5]; }
    const int w = int(rng() % 6000), b = int((w + 1 + rng() % 5999) % 6000);
    char hdr[512];
    std::snprintf(hdr, sizeof hdr,
                  "[Event \"Synthetic Open %ld\"]\n[Site \"Test\"]\n[Date \"%d.%02d.%02d\"]\n[Round \"%d\"]\n"
                  "[White \"Player %04d, Test\"]\n[Black \"Player %04d, Test\"]\n[Result \"%s\"]\n"
                  "[WhiteElo \"%d\"]\n[BlackElo \"%d\"]\n\n",
                  long(n % 4000), 1990 + int(rng() % 37), 1 + int(rng() % 12), 1 + int(rng() % 28), 1 + int(rng() % 11),
                  w, b, result.c_str(), 1800 + int(rng() % 1000), 1800 + int(rng() % 1000));
    return std::string(hdr) + moves + result + "\n\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) { std::cerr << "usage: make_bigdb <openings.pgn> <out.pgn> <games> [seed] [threads]\n"; return 1; }
    Bitboards::init();
    Zobrist::init();
    const long games = std::atol(argv[3]);
    const unsigned long long seed = argc > 4 ? std::strtoull(argv[4], nullptr, 10) : 1;
    const int threads = argc > 5 ? std::max(1, std::atoi(argv[5])) : std::max(1u, std::thread::hardware_concurrency());

    std::vector<Opening> ops;
    for (const PGNGame& g : PGN::parse_file(argv[1]))
        if (g.moves.size() >= 8) ops.push_back({g.start_fen, g.moves});
    if (ops.empty()) { std::cerr << "no games with 8+ moves in " << argv[1] << "\n"; return 1; }
    std::cerr << ops.size() << " openings, writing " << games << " games with " << threads << " threads\n";

    std::ofstream out(argv[2], std::ios::binary);
    if (!out) { std::cerr << "cannot write " << argv[2] << "\n"; return 1; }
    // games are made in blocks with a seed of their own, so the file does not depend on the number of threads
    const long block = 2000, blocks = (games + block - 1) / block;
    std::atomic<long> next{0};
    std::vector<std::string> done(size_t(threads * 4));
    std::vector<long> done_id(done.size(), -1);
    long written = 0;
    for (long base = 0; base < blocks; base += long(done.size())) {
        next = base;
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t)
            pool.emplace_back([&] {
                for (long b; (b = next++) < std::min(blocks, base + long(done.size())); ) {
                    std::mt19937_64 rng(seed * 1000003ULL + uint64_t(b));
                    std::string text;
                    for (long i = b * block; i < std::min(games, (b + 1) * block); ++i) text += game_text(rng, ops, i);
                    done[size_t(b - base)] = std::move(text);
                }
            });
        for (auto& th : pool) th.join();
        for (long b = base; b < std::min(blocks, base + long(done.size())); ++b) { out << done[size_t(b - base)]; done[size_t(b - base)].clear(); }
        written = std::min(games, (base + long(done.size())) * block);
        std::cerr << "\r" << written << " games" << std::flush;
    }
    std::cerr << "\n";
    return out ? 0 : 1;
}

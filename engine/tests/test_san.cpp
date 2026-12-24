// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// SAN decoding: the fast PGN::san_to_move must give exactly the same move as PGN::san_to_move_reference.
//   1. Every legal move of many positions, written as SAN by move_to_san, must come back as the same move. The same
//      positions also test the move generator against is_legal() and Position::key_after.
//   2. Broken and unusual input must give the same answer from both, usually MOVE_NONE.
//   3. Optional: every move of a PGN file (test_san <file.pgn> [max games]) with both decoders, and the time each
//      takes. Build (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tests/test_san.cpp $(ls src/*/*.o | grep -v main) -o test_san -pthread
#include "../src/core/bitboard.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/pgn.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace rs;

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const std::string& what) { if (ok) ++g_pass; else { ++g_fail; if (g_fail <= 20) std::cout << "FAIL: " << what << "\n"; } }

// every legal move of the position, to SAN and back, with both decoders
static void all_moves(const Position& pos) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (Move m : ml) {
        const std::string san = PGN::move_to_san(pos, m);
        const Move fast = PGN::san_to_move(pos, san), ref = PGN::san_to_move_reference(pos, san);
        check(fast == m && ref == m, pos.to_fen() + " " + san + " fast " + move_to_uci(fast) + " ref " + move_to_uci(ref));
    }
}

// generate_legal() has shortcuts for checks and pins: its list must be that of is_legal() on every pseudo-legal move
static void legal_list(const Position& pos, bool captures_only) {
    MoveList pseudo, fast, slow;
    MoveGen::generate_pseudo_legal(pos, pseudo, captures_only);
    MoveGen::generate_legal(pos, fast, captures_only);
    for (Move m : pseudo)
        if (pos.is_legal(m)) slow.push(m);
    check(std::equal(fast.begin(), fast.end(), slow.begin(), slow.end()), pos.to_fen() + " legal moves");
}

int main(int argc, char** argv) {
    Bitboards::init();
    Zobrist::init();

    // 1. random games; half of the time a capture is preferred, so that promotions, en passant and endgames occur
    std::mt19937 rng(7);
    long positions = 0;
    const char* starts[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        // the "Kiwipete" position: castling, pins, en passant
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",                             // en passant pins along the rank
        "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1",                               // promotions with captures
    };
    for (int g = 0; g < 4000; ++g) {
        Position pos;
        pos.set_fen(starts[g % 4]);
        std::deque<StateInfo> st;
        for (int ply = 0; ply < 200; ++ply) {
            all_moves(pos);
            legal_list(pos, false);
            legal_list(pos, true);
            ++positions;
            MoveList ml;
            MoveGen::generate_legal(pos, ml);
            if (ml.empty()) break;
            MoveList caps;
            MoveGen::generate_legal(pos, caps, true);
            const Move m = (!caps.empty() && (rng() & 1)) ? caps[int(rng() % caps.size())] : ml[int(rng() % ml.size())];
            const Key expected = pos.key_after(m);
            st.emplace_back();
            pos.do_move(m, st.back());
            check(m.type_of() != NORMAL || pos.ep_square() != SQ_NONE || pos.key() == expected, pos.to_fen() + " key_after");
        }
    }
    std::cout << "Random games: " << positions << " positions, every legal move checked.\n";

    // 2. broken and unusual input: both decoders must agree
    {
        const char* fens[] = {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
                              "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
                              "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1"};
        const char* sans[] = {"", "e", "e9", "i4", "Xe4", "Pe4", "e5", "e4", "e3", "exd5", "Nf3", "Nd2", "N1f3", "Ngf3", "Nb1c3",
                              "Ke2", "Kxe8", "Qxe8", "O-O", "O-O-O", "0-0", "e8=Q", "e8=K", "e8=P", "e8Q", "bxa8=N", "b8=Q",
                              "Bb5+", "Bxb5", "Rd1", "Rxe8", "Nxe4??", "Qh5!", "a1", "--", "Z0", "Nc6", "e6", "dxc6", "c5", "Kb6",
                              "Ka4", "Rb1", "Rxc4", "exf3", "gxf1=Q", "g1=N", "hxg1=R+", "Nxb7", "Kd6", "axb8=Q"};
        for (const char* f : fens) {
            Position pos;
            pos.set_fen(f);
            for (const char* sn : sans) {
                const Move a = PGN::san_to_move(pos, sn), b = PGN::san_to_move_reference(pos, sn);
                check(a == b, std::string(f) + " [" + sn + "] fast " + move_to_uci(a) + " ref " + move_to_uci(b));
            }
        }
    }

    // 3. every move of the main lines in a PGN file with both decoders, which also measures their speed
    if (argc > 1) {
        std::ifstream f(argv[1], std::ios::binary);
        const long max_games = argc > 2 ? std::atol(argv[2]) : 200000;
        std::string line, text;
        long games = 0, moves = 0, mismatch = 0;
        double t_fast = 0, t_ref = 0;
        auto flush = [&] {
            if (text.empty()) return;
            for (const PGNGame& g : PGN::parse_string(text)) {
                Position a, b;
                a.set_fen(g.start_fen); b.set_fen(g.start_fen);
                std::deque<StateInfo> sa, sb;
                std::vector<std::string> sans;
                for (Move m : g.moves) { sans.push_back(PGN::move_to_san(a, m)); sa.emplace_back(); a.do_move(m, sa.back()); }
                a.set_fen(g.start_fen); sa.clear();
                for (const std::string& sn : sans) {
                    auto t0 = std::chrono::steady_clock::now();
                    const Move x = PGN::san_to_move(a, sn);
                    auto t1 = std::chrono::steady_clock::now();
                    const Move y = PGN::san_to_move_reference(b, sn);
                    auto t2 = std::chrono::steady_clock::now();
                    t_fast += std::chrono::duration<double>(t1 - t0).count();
                    t_ref += std::chrono::duration<double>(t2 - t1).count();
                    ++moves;
                    if (x != y || x == MOVE_NONE) { ++mismatch; check(false, a.to_fen() + " " + sn); break; }
                    sa.emplace_back(); a.do_move(x, sa.back());
                    sb.emplace_back(); b.do_move(y, sb.back());
                }
                ++games;
            }
            text.clear();
        };
        while (games < max_games && std::getline(f, line)) {
            if (line.rfind("[Event ", 0) == 0) flush();
            text += line; text += '\n';
        }
        flush();
        check(mismatch == 0, "file moves");
        std::cout << "File: " << games << " games, " << moves << " moves, " << mismatch << " different; fast "
                  << (t_fast * 1e9 / std::max(1L, moves)) << " ns/move, reference " << (t_ref * 1e9 / std::max(1L, moves)) << " ns/move.\n";
    }
    std::cout << "SAN tests: " << g_pass << " passed, " << g_fail << " failed.\n";
    return g_fail ? 1 : 0;
}

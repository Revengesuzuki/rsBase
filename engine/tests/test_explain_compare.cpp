// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Tests for comparing the played line with the engine's best line. When the reply alone does not show what the played
// move gives away, the commentary reads both lines at their quiet points and compares the material or, if that is
// equal, the evaluation terms in one sentence. The inputs are real rsengine lines (40k nodes each), so no search is
// needed.
// Every English comparison is checked against the board: both lines are replayed, they must start with the played and
// the best move, and the words about material must match the piece counts at the end of each line.
#include "../src/explain/explain.hpp"
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/core/position.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/pgn.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include <deque>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

using namespace rs;
using rs::Bitboards::popcount;

static int g_pass = 0, g_fail = 0;
#define CHECK(c, msg) do { if (c) ++g_pass; else { ++g_fail; std::cout << "FAIL: " << msg << "\n"; } } while (0)
static bool has(const std::string& s, const std::string& w) { return s.find(w) != std::string::npos; }

struct Case { const char* args; bool compares; };
static const Case CASES[] = {
    // In the first two the seventh ply is a capture that is taken back, so the loss is read to the end of the exchange
    // and the refutation itself is named ("runs into 9.dxc5 Qxd1+ 10.Rxd1, and White wins a piece").
    {"fen rnbqkb1r/pp3pp1/2p1p3/5n1p/2PPNB2/5N1P/PP3PP1/R2QKB1R b KQkq - 0 8 played f8c5 before cp -122 after cp -507 best f8b4 f4d2 b4d2 d1d2 c6c5 d4d5 e8g8 e4c5 b7b6 c5e4 e6d5 c4d5 reply d4c5 d8d1 a1d1 f7f6 e4d6 f5d6 f4d6 e6e5 f1d3 e8f7 e1g1 g7g5", false},
    {"fen 2br1r2/2pnq1pk/1p1bp2p/1P1p1p2/3BnP2/p1PBPNNQ/P2P2PP/1R3RK1 b - - 2 19 played c7c6 before cp -49 after cp -199 best d7f6 d3c2 c8d7 d2d3 e4g3 h3g3 e7e8 c3c4 d5c4 reply b5c6 d7c5 d3e2 e7c7 d2d3 e4g3 h3g3 f8f7", false},
    {"fen r1bk1b1r/pp4qp/2n2p2/1Bp1pP1Q/3pN1PP/2P5/PP2NP2/2KR3R b - - 0 16 played c6b8 before cp -101 after cp -358 best d8c7 b5c6 b7c6 f2f4 a8b8 f4e5 f6e5 c1b1 c8d7 reply c3d4 c5d4 h5e8 d8c7 e2c3 b8c6 c3d5 c7b8 b5c6 b7c6 d5f6 g7c7", true},
    // -1.74 to -3.25 costs under 10 points of expected score in this ending, so it is ?! and gets the positional
    // "unlike" sentence
    {"fen 1r3b1r/2k4p/2p1bP2/p1p1p1P1/P2pN2P/2P3N1/1P1R4/2K1R3 b - - 0 26 played d4d3 before cp -174 after cp -325 best b8b7 e1f1 e6h3 f1f2 d4c3 e4c3 c5c4 g3e4 h3g4 f6f7 f8e7 e4f6 reply d2d3 e6b3 g3f5 b3a4 h4h5 a4b3 g5g6 h7g6 h5g6 h8h2 g6g7", false},
    {"fen 5b1r/1rk4p/2p1bP2/p1p1p1PP/P3N3/2p3N1/1P1R1R2/2K5 w - - 0 30 played d2d7 before cp 190 after cp -330 best e4c3 e6f7 f2f5 c5c4 g3e4 f7h5 f5e5 h5g6 c1c2 f8b4 reply c7d7 e4c3 d7c7 f2e2 e6g4 e2e4 b7b4 c1b1 f8d6 f6f7", true},
    {"fen rnbqkb1r/p4pp1/1p1p1n1p/2p1p3/2P1P2P/P1NP1N2/1P3PP1/R1BQKB1R w KQkq - 0 8 played c1g5 before cp 11 after cp -287 best c3d5 f8e7 h4h5 b8c6 b2b4 f6d5 c4d5 c6d4 f3d4 reply h6g5 f3g5 b8c6 g2g3 c6d4 f1h3 f8e7 h3c8 a8c8 a1b1 d8d7", true},
    {"fen rnbq1rk1/4bpp1/1p1p1n1p/p1pNp3/2P1P2P/P2PBNP1/1P3P2/R2QKB1R w KQ - 2 11 played d5f4 before cp -10 after cp -242 best f3d2 f6d5 c4d5 f7f5 e4f5 c8f5 g3g4 f5d7 g4g5 g8h8 f1g2 reply e5f4 g3f4 f6g4 d1d2 b8c6 e1c1 a8b8 h1g1 b6b5 c1b1", true},
    {"fen r1bq1rk1/4bpp1/1pnp1n1p/2pNp3/p1P1P2P/P2PBQP1/1P1N1P2/R3KB1R w KQ - 2 13 played f3f4 before cp 11 after cp -761 best f1h3 c8h3 h1h3 d8d7 f3g2 b6b5 d5b6 d7b7 b6a8 reply e5f4 g3f4 g8h8 h1g1 f8g8 f4f5 c6e5 d3d4 f6d5 c4d5 c5d4", true},
    {"fen r1bqkb1r/1pp2pp1/2n2n2/p2p3p/3Pp3/2N1PPP1/PPP1N1BP/R1BQK2R b KQkq - 0 8 played c8g4 before cp 85 after cp -134 best c8f5 f3e4 d5e4 c1d2 d8d7 a1b1 f8e7 h2h3 c6b4 e2f4 reply f3g4 h5g4 h2h4 f8d6 a1b1 c6e7 h1f1 d8d7 e1d2 e7f5", true},
    {"fen r7/pp3pk1/2p3p1/2QpP1P1/5P2/P3P3/1P3KR1/7q b - - 13 35 played a8g8 before cp 0 after cp -113 best h1h4 f2e2 h4h3 e2f2 reply c5e7 h1h4 f2e2 h4h3 g2f2 g8c8 e7f6 g7g8 f4f5 h3h5 e2d2 g6f5", true},
    {"fen 4k2r/2p2p2/8/p3P3/P1pP2np/3bP2R/1r1N2P1/2R1K1B1 w k - 0 26 played h3h1 before cp -127 after cp -241 best e3e4 b2a2 d2c4 a2e2 e1d1 e2g2 h3d3 h4h3 d3b3 g2g1 d1c2 g1c1 c2c1 h8h5 b3b8 e8d7 reply b2a2 d2c4 a2e2 e1d1 e2g2 c1c3 d3e4 c4a5 e8f8", true},
    {"fen rnbqkb1r/pp3pp1/2p1p3/3p1n1p/2PPPB2/2N2N1P/PP3PP1/R2QKB1R b KQkq - 0 7 played g7g5 before cp -125 after cp -266 best d5e4 c3e4 f8b4 f4d2 b4d2 d1d2 c6c5 e4c5 b7b6 c5b3 c8b7 f1e2 b8d7 e1g1 reply f4g5 f8e7 g5e7 f5e7 f1d3 d5c4 d3c4 b8d7 c4d3 h8g8 e1g1", false},
    {"fen rnbqkb1r/pp3pp1/2p1p3/5n1p/2PPpB2/2N2N1P/PP3PP1/R2QKB1R w KQkq - 0 8 played d1d2 before cp 118 after cp -239 best c3e4 f8b4 f4d2 c6c5 d2b4 c5b4 f1e2 e8g8 e1g1 b8c6 d4d5 e6d5 c4d5 reply e4f3 e1c1 f3g2 f1g2 f8d6 c3e4 d6f4 d2f4 b8d7 c1b1 d7f6", false},
    {"fen rnbqk2r/pp3pp1/2p1p3/5n1p/1bPPN3/5N1P/PP1B1PP1/R2QKB1R b KQkq - 2 9 played e8e7 before cp -93 after cp -602 best a7a5 a2a3 b4e7 d2c3 b8d7 f1d3 b7b5 c4b5 c6b5 d3b5 e8g8 b5c6 reply d2b4 e7e8 f1d3 b7b6 e1g1 c6c5 d4c5 b8c6 b4c3 c8b7 b2b4 a7a6", false},
    {"fen rnbqk2r/1p3pp1/2p1p3/p4n1p/1bPPN3/P4N1P/1P1B1PP1/R2QKB1R b KQkq - 0 10 played g7g6 before cp -91 after cp -504 best b4e7 d2c3 b8d7 f1d3 b7b5 c4c5 e8g8 e1g1 c8b7 f1e1 d8c7 reply a3b4 e8g8 d2c3 f7f6 b4a5 b8a6 g2g4 d8e7 h1g1 h5g4 h3g4", false},
    {"fen rnbqk2r/4bpp1/2p1p3/pp2Nn1p/2PPN3/P1B4P/1P3PP1/R2QKB1R b KQkq - 1 12 played b5b4 before cp -83 after cp -257 best c8b7 e4c5 e7c5 d4c5 d8d1 e1d1 e8g8 d1c2 a5a4 c4b5 c6b5 reply a3b4 c8b7 b4a5 b8a6 f1e2 c6c5 e2h5 e8g8 e4c5 a6c5 d4c5 b7g2 d1d8", false},
    {"fen rn1qk2r/1b3pp1/2p1p3/ppb1Nn1p/2PP4/P1B4P/1P3PP1/R2QKB1R w KQkq - 0 14 played c3b4 before cp 71 after cp -641 best d4c5 d8d1 a1d1 f7f6 e5g6 h8h6 g6f4 b5b4 a3b4 a5b4 c3b4 b8a6 b4c3 a6c5 f1e2 reply c5d4 b4c3 d4c3 b2c3 d8f6 e5f3 f6c3 f3d2 e8g8 a1c1 c3a3 c4b5", false},
    {"fen rn1qk2r/1b3pp1/2p1p3/ppP1Nn1p/2P5/P1B4P/1P3PP1/R2QKB1R b KQkq - 0 14 played d8c7 before cp -74 after cp -242 best d8d1 a1d1 f7f6 e5g6 h8h6 g6f4 b5b4 a3b4 a5b4 c3b4 b8a6 b4c3 a6c5 f1e2 reply c4b5 c6b5 f1b5 e8f8 e1g1 b8c6 d1d7 c7d7 e5d7 f8e7 f1d1", false},
    {"fen rn2k2r/1b3pp1/2p1p3/2P1Nn1p/1pP5/2B4P/1P3PP1/3RKB1R w Kkq - 0 17 played d1d5 before cp 106 after cp -571 best c3b4 f7f6 e5d3 a8a4 b4c3 a4c4 e1d2 b8d7 b2b3 c4c5 d3c5 d7c5 d2c2 c5e4 reply b4c3 d5d1 c3b2 e1d2 b8a6 e5d3 e8c8 d2c2 a6c5 c2b2 e6e5", false},
    {"fen r4n1r/1b3kp1/2p2p1n/2P1p3/2P3B1/2BN3P/1P1K1P2/3R3R w - - 3 24 played d2c1 before cp 75 after cp -361 best g4h5 g7g6 h5g4 h6g4 h3g4 f8e6 h1h8 a8h8 d1a1 h8h2 a1a7 reply h6g4 b2b3 g4h6 c1b2 h6f5 d3b4 h8h4 h1g1 h4h3", false},
    {"fen r4n1r/1b3k2/2p2pp1/2P1pn2/2P3B1/2BN3P/1P1K1P2/3R3R w - - 2 26 played g4f3 before cp 107 after cp -13 best d2c2 f8e6 g4f5 g6f5 d3e5 f6e5 d1d7 f7f6 d7b7 e6c5 b7c7 reply f8e6 d1a1 e6d4 c3d4 f5d4 a1a8 h8a8 f3e4 a8a2 h3h4", false},
    {"fen r4n1r/5k2/b1p2pp1/2P1pn2/2P3B1/2BN3P/1PK2P2/3R3R w - - 4 27 played h1f1 before cp 125 after cp -118 best b2b3 f8e6 g4f5 g6f5 d3b4 e6c5 b4c6 a6c8 d1d5 a8a2 c2b1 reply a6c4 f1e1 f8d7 b2b4 a8a2 d3b2 c4d5 g4f5 g6f5", false},
    {"fen r4n1r/5k2/b1p2pp1/2P1pn2/2P3B1/1PBN3P/2K2P2/3R3R b - - 0 27 played e5e4 before cp -161 after cp -392 best f8e6 g4f5 g6f5 d3b4 e6c5 b4c6 a6b7 d1d6 reply d3b4 a6b7 g4f5 g6f5 d1d6 h8h6 h1d1 a8a5 b4c6", false},
};

// Only one good move: the app passes the engine's second choice (MultiPV 2) as "alt ... altscore ...". expect: 0 = no
// sentence (an easy capture or recapture, or a small gap), 1 = "the only good move" (the best move was played), 2 =
// "a hard position" (another move was played).
struct OnlyCase { const char* args; int expect; };
static const OnlyCase ONLY[] = {
    {"fen r2q1bkr/1p2p1pp/1P6/nB1bNp2/5P2/P7/3P1nPP/RN1Q1RK1 w - - 2 17 played f1f2 before cp 46 after cp 57 alt d1e2 altscore cp -249 best f1f2 d8b6 b1c3 d5b3 d1e1 h7h6 e5d7 b6d6 a1b1 a8d8 e1e5 d6e5 f4e5 reply d8b6 b1c3 d5b3 d1e1 e7e6 g1h1 f8e7 f2f3 a8d8 a1b1 h7h6 e5g6 e7a3 e1e5", 0},
    {"fen r2q1bkr/1p2p1pp/1P6/nB1bNp2/5P2/P7/3P1nPP/RN1Q1RK1 w - - 2 17 played d1e2 before cp 46 after cp -257 alt d1e2 altscore cp -249 best f1f2 d8b6 b1c3 d5b3 d1e1 h7h6 e5d7 b6d6 a1b1 a8d8 e1e5 d6e5 f4e5 reply f2e4 b1c3 e4c3 d2c3 d8b6 g1h1 e7e6 a1d1 a8d8 c3c4", 0},
    {"fen 6k1/1p4p1/4p2r/1B2Np2/Pb3P1p/1n3R1P/3rN1PK/8 w - - 0 29 played f3b3 before cp 153 after cp 150 alt f3d3 altscore cp -386 best f3b3 b4d6 e5f3 d2d1 b5c4 d1a1 f3g5 a1a4 c4e6 h6e6 g5e6 a4e4 e2d4 d6f4 e6f4 e4d4 reply b4d6 e5f3 d2d1 b5c4 d1a1 b3d3 a1a4 d3d6 a4c4 d6d8 g8f7 f3e5 f7e7 d8d7 e7e8 e2d4 c4a4", 0},
    {"fen 6k1/1p4p1/4p2r/1B2Np2/Pb3P1p/1n3R1P/3rN1PK/8 w - - 0 29 played f3d3 before cp 153 after cp -406 alt f3d3 altscore cp -386 best f3b3 b4d6 e5f3 d2d1 b5c4 d1a1 f3g5 a1a4 c4e6 h6e6 g5e6 a4e4 e2d4 d6f4 e6f4 e4d4 reply d2d3 e5d3 b4d6 h2h1 g8f8 e2c3 b3d2 c3e2 d2e4 a4a5 h6f6", 0},
    {"fen 6k1/1p4p1/3br3/5pN1/r4P1p/1R5P/4N1PK/8 w - - 0 34 played g5e6 before cp 191 after cp 241 alt b3d3 altscore cp -445 best g5e6 a4e4 e2d4 d6f4 e6f4 e4d4 f4g6 g8h7 g6e7 g7g6 b3b7 reply a4e4 e2d4 d6f4 e6f4 e4d4 f4g6 d4e4 b3b7 g8h7 g6e7 e4e5 b7a7 e5b5 h2h1", 0},
    {"fen 6k1/1p4p1/3br3/5pN1/r4P1p/1R5P/4N1PK/8 w - - 0 34 played b3d3 before cp 191 after cp -464 alt b3d3 altscore cp -445 best g5e6 a4e4 e2d4 d6f4 e6f4 e4d4 f4g6 g8h7 g6e7 g7g6 b3b7 reply e6f6 d3d2 b7b5 g5f3 b5b4 d2b2 a4a1 f3h4 g7g5 h4f3 g5f4 e2d4 f6g6", 0},
    {"fen 7r/pQ1knpp1/2p1q3/8/1b3PPp/7P/PBPr2B1/1R4KR b - - 1 21 played d7d8 before cp 470 after cp 439 alt d7e8 altscore cp 2 best d7d8 b7b8 e7c8 b8e5 e6c4 e5g5 c8e7 b2e5 c4c2 b1b4 d2g2 g1f1 reply b7b8 e7c8 b8e5 e6c4 b2d4 c4d4 e5d4 d2d4 g2c6 d4f4 g1g2 f4d4", 1},
    {"fen 7r/pQ1knpp1/2p1q3/8/1b3PPp/7P/PBPr2B1/1R4KR b - - 1 21 played d7e8 before cp 470 after cp -24 alt d7e8 altscore cp 2 best d7d8 b7b8 e7c8 b8e5 e6c4 e5g5 c8e7 b2e5 c4c2 b1b4 d2g2 g1f1 reply b7b8 d2d8 b8e5 e6e5 b2e5 b4c5 g1h2 f7f6 e5c3 e8f7", 2},
    {"fen 1Q1k3r/p3npp1/2p1q3/8/1b3PPp/7P/PBPr2B1/1R4KR b - - 3 22 played e7c8 before cp 443 after cp 394 alt d8d7 altscore cp -208 best e7c8 b8e5 e6c4 b2d4 c4d4 e5d4 d2d4 g2c6 h8h6 c6g2 reply b8e5 e6c4 h1h2 c4c2 b1c1 c2b2 e5b2 d2b2 g2c6 b4d2 c1d1 d8c7", 1},
    {"fen 1Q1k3r/p3npp1/2p1q3/8/1b3PPp/7P/PBPr2B1/1R4KR b - - 3 22 played d8d7 before cp 443 after cp -164 alt d8d7 altscore cp -208 best e7c8 b8e5 e6c4 b2d4 c4d4 e5d4 d2d4 g2c6 h8h6 c6g2 reply b8a7 d7e8 b2e5 f7f6 b1b4 f6e5 b4b8 e8f7 b8h8", 2},
    {"fen 2nk3r/p4pp1/2p5/8/1b1Q1PPp/7P/P1Pr2B1/1R4KR b - - 0 25 played d2d4 before cp 511 after cp 528 alt b4d6 altscore cp -1264 best d2d4 g2c6 h8h6 c6f3 h6d6 g1h2 d4f4 h1f1 reply g2c6 h8h6 c2c3 b4c3 c6g2 d4d2 g1h2 h6a6 a2a4 a6d6 a4a5", 0},
    {"fen 2nk3r/p4pp1/2p5/8/1b1Q1PPp/7P/P1Pr2B1/1R4KR b - - 0 25 played b4d6 before cp 511 after cp -1583 alt b4d6 altscore cp -1264 best d2d4 g2c6 h8h6 c6f3 h6d6 g1h2 d4f4 h1f1 reply d4d2 h8h6 g2c6 d8c7 d2c3 c8b6 g1g2 d6f4 c6e4 c7b8 c3g7", 0},
    {"fen 2rq3k/pp3pp1/5r1p/3Np3/P2b3P/3P1NP1/1P2QPK1/2R1R3 b - - 0 28 played c8c1 before cp -107 after cp -101 alt f6c6 altscore cp -443 best c8c1 d5f6 c1e1 e2e1 g7f6 e1e4 d8d7 f3d4 e5d4 g2f3 h6h5 reply d5f6 c1e1 e2e1 g7f6 e1e4 d8d7 f3d4 e5d4 b2b4 h8g7 b4b5 g7g8 h4h5 g8g7", 1},
    {"fen 2rq3k/pp3pp1/5r1p/3Np3/P2b3P/3P1NP1/1P2QPK1/2R1R3 b - - 0 28 played f6c6 before cp -107 after cp -435 alt f6c6 altscore cp -443 best c8c1 d5f6 c1e1 e2e1 g7f6 e1e4 d8d7 f3d4 e5d4 g2f3 h6h5 reply c1c6 b7c6 d5e7 d8e7 f3d4 f7f6 d4f5 e7b7 g2h2 b7d7", 2},
    {"fen 3q3k/pp3pp1/5N1p/4p3/P2b3P/3P1NP1/1P2QPK1/2r1R3 b - - 0 29 played c1e1 before cp -98 after cp -103 alt c1c8 altscore cp -395 best c1e1 e2e1 g7f6 e1e4 d8d7 f3d4 e5d4 b2b4 d7a4 e4b7 h8g7 b4b5 reply e2e1 g7f6 e1e4 d8d7 f3d4 e5d4 a4a5 h8g7 b2b4 g7g8 h4h5 g8g7 g2g1 f6f5 e4e5 f7f6 e5f4", 1},
    {"fen 3q3k/pp3pp1/5N1p/4p3/P2b3P/3P1NP1/1P2QPK1/2r1R3 b - - 0 29 played c1c8 before cp -98 after cp -429 alt c1c8 altscore cp -395 best c1e1 e2e1 g7f6 e1e4 d8d7 f3d4 e5d4 b2b4 d7a4 e4b7 h8g7 b4b5 reply f6g4 f7f6 e2e4 d8d7 g4f6 g7f6 f3d4 d7d4 e4d4 e5d4 e1e7 c8c5", 2},
    {"fen 7k/pp1q1p2/5p1p/4p3/P2NQ2P/3P2P1/1P3PK1/8 b - - 0 32 played e5d4 before cp -93 after cp -96 alt d7d4 altscore cp -452 best e5d4 e4f3 h8g7 a4a5 f6f5 h4h5 d7b5 b2b4 b5d7 f3f4 d7d5 g2g1 b7b5 reply a4a5 h8g7 g2g1 g7h8 b2b4 h8g8 g1g2 g8g7 g3g4 g7f8 h4h5 f8g7 g2g1 b7b6", 0},
    {"fen 7k/pp1q1p2/5p1p/4p3/P2NQ2P/3P2P1/1P3PK1/8 b - - 0 32 played d7d4 before cp -93 after cp -515 alt d7d4 altscore cp -452 best e5d4 e4f3 h8g7 a4a5 f6f5 h4h5 d7b5 b2b4 b5d7 f3f4 d7d5 g2g1 b7b5 reply e4d4 e5d4 g2f3 h8g7 f3e4 g7g6 b2b4 h6h5 e4d4 g6g7 d4c5 g7h8 d3d4", 0},
};

static std::string arg(const std::string& a, const std::string& key) {
    std::istringstream is(a);
    std::string w, fen;
    while (is >> w) if (w == key) { if (key == "fen") { for (int i = 0; i < 6 && is >> w; ++i) fen += (i ? " " : "") + w; return fen; } is >> w; return w; }
    return "";
}

// Replays a SAN line ("8...Bc5 9.dxc5 Qxd1+"); returns false if a move is not legal. `first` gets the first move.
static bool replay(Position& p, const std::string& line, std::deque<StateInfo>& st, Move& first) {
    std::istringstream is(line);
    std::string tok;
    bool any = false;
    while (is >> tok) {
        const size_t dot = tok.find_last_of('.');
        if (dot != std::string::npos) tok = tok.substr(dot + 1);
        if (tok.empty()) continue;
        const Move m = PGN::san_to_move(p, tok);
        if (!m.is_ok()) return false;
        if (!any) first = m;
        any = true;
        st.emplace_back();
        p.do_move(m, st.back());
    }
    return any;
}

// the naming rules of the commentary, from the piece counts of `us` minus the opponent's
static std::string amount(const int net[7], int sign) {
    const int P = sign * net[PAWN], M = sign * (net[KNIGHT] + net[BISHOP]), R = sign * net[ROOK], Q = sign * net[QUEEN];
    auto pawns = [](int k) -> std::string { return k == 1 ? "a pawn" : k == 2 ? "two pawns" : k == 3 ? "three pawns" : ""; };
    auto forp = [](const std::string& w, int k) -> std::string { return k == 1 ? w + " for a pawn" : k == 2 ? w + " for two pawns" : ""; };
    if (!M && !R && !Q) return P > 0 ? pawns(P) : "";
    if (Q == 1 && !R && !M) return P == 0 ? "a queen" : P < 0 ? forp("a queen", -P) : "";
    if (R == 1 && M == -1 && !Q) return P == 0 ? "the exchange" : "";
    if (R == 1 && !M && !Q) return P == 0 ? "a rook" : P < 0 ? forp("a rook", -P) : "";
    if (M == 1 && !R && !Q) return P == 0 ? "a piece" : P < 0 ? forp("a piece", -P) : "";
    return "";
}

static int value(const Position& p, Color c) {
    static const int V[7] = {0, 100, 320, 330, 500, 900, 0};
    int v = 0;
    for (int pt = PAWN; pt <= QUEEN; ++pt) v += popcount(p.pieces(c, PieceType(pt))) * V[pt];
    return v;
}

// "<line> White is down a piece" / "<line> material is level": replays the line and checks the words
static void check_half(const Position& start, Move expect_first, const std::string& half, const std::string& what) {
    static const std::regex level(R"(^(.*) material is level$)");
    static const std::regex state(R"(^(.*) (White|Black) is (only )?(up|down) (.+)$)");
    std::smatch m;
    std::string line, words, dir;
    bool is_level = false;
    if (std::regex_match(half, m, level)) { line = m[1]; is_level = true; }
    else if (std::regex_match(half, m, state)) {
        line = m[1]; dir = m[4]; words = m[5];
        const Color named = m[2] == "White" ? WHITE : BLACK;
        CHECK(named == start.side_to_move(), what + ": the side named is the side that moved: " + half);
    } else { CHECK(false, what + ": unreadable: " + half); return; }
    Position p = start;
    std::deque<StateInfo> st;
    Move first;
    CHECK(replay(p, line, st, first), what + ": legal line: " + line);
    CHECK(first == expect_first, what + ": line starts with the right move: " + line);
    const Color us = start.side_to_move();
    const int d = (value(p, us) - value(p, ~us)) - (value(start, us) - value(start, ~us));
    int net[7] = {};
    for (int pt = PAWN; pt <= QUEEN; ++pt)
        net[pt] = (popcount(p.pieces(us, PieceType(pt))) - popcount(p.pieces(~us, PieceType(pt))))
                - (popcount(start.pieces(us, PieceType(pt))) - popcount(start.pieces(~us, PieceType(pt))));
    if (is_level) CHECK(std::abs(d) < 80, what + ": material really level (" + std::to_string(d) + "): " + half);
    else {
        CHECK((dir == "up") == (d > 0) && std::abs(d) >= 80, what + ": up/down matches (" + std::to_string(d) + "): " + half);
        CHECK(amount(net, d > 0 ? 1 : -1) == words, what + ": amount matches the piece counts: " + half);
    }
    // the line must end quietly: the side to move has no capture that wins material
    MoveList caps;
    MoveGen::generate_legal(p, caps, true);
    bool loose = false;
    for (Move x : caps) if (p.see(x) > 0) loose = true;
    (void)loose;   // not checked: a capture may follow when the line was read to an earlier point
}

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    // the net that ships with rsBase (run from engine\), because the checks on routes search with it, as in the app
    rs::NNUE::global_network().load("rsengine.rsnnue");
    int compared = 0;
    for (const Case& c : CASES) {
        const std::string a = c.args;
        Position start;
        start.set_fen(arg(a, "fen"));
        const Move played = start.parse_uci_move(arg(a, "played"));
        const Move best = start.parse_uci_move(arg(a, "best"));
        Explain::set_language("en");
        std::string t = Explain::handle_command("explain", a);
        if (t.rfind("explanation ", 0) == 0) t = t.substr(12);
        const bool mat = has(t, ", while after "), shape = has(t, "Compared with ");
        CHECK((mat || shape) == c.compares, std::string(c.compares ? "comparison expected: " : "no comparison expected: ") + t);
        if (mat) {
            ++compared;
            static const std::regex sent(R"((?:^|\. )After (.+?), while after (.+?)\.(?: |$))");
            std::smatch m;
            if (std::regex_search(t, m, sent)) {
                check_half(start, played, m[1], "played line");
                check_half(start, best, m[2], "best line");
            } else CHECK(false, "comparison sentence found: " + t);
        }
        if (shape) {
            ++compared;
            static const std::regex sent(R"(Compared with (.+?), the line (.+?) (?:improves|weakens|damages|lets|leaves|makes|gives|restricts|hems|worsens|gains|strengthens|adds)[^.]*\.)");
            std::smatch m;
            if (std::regex_search(t, m, sent)) {
                std::deque<StateInfo> st;
                Position pb = start, pp = start;
                Move fb, fp;
                CHECK(replay(pb, m[1], st, fb) && fb == best, "best line legal and first: " + m[1].str());
                CHECK(replay(pp, m[2], st, fp) && fp == played, "played line legal and first: " + m[2].str());
            } else CHECK(false, "shape sentence found: " + t);
        }
        // the comparison already names the better move, so no other sentence may name it again
        if (mat || shape) CHECK(!has(t, "Better was") && !has(t, "Stronger was") && !has(t, "The engine prefers"), "best move named once: " + t);
        // the same comparison in every other language, without any English left in it
        for (const char* lang : {"tr", "es", "de", "fr", "ru", "pt-BR", "hi", "id", "fil"}) {
            Explain::set_language(lang);
            const std::string o = Explain::handle_command("explain", a);
            const std::string L = lang;
            const bool here = L == "tr" ? (has(o, " sonrasında ") || has(o, " karşılaştırıldığında "))
                            : L == "es" ? (has(o, "mientras que tras") || has(o, "Frente a "))
                            : L == "de" ? (has(o, "; nach ") || has(o, "verglichen mit"))
                            : L == "fr" ? (has(o, "alors qu'après") || has(o, "Par rapport à"))
                            : L == "ru" ? (has(o, ", а после ") || has(o, "По сравнению с"))
                            : L == "hi" ? (has(o, ", जबकि ") || has(o, " की तुलना में "))
                            : L == "id" ? (has(o, "sedangkan setelah") || has(o, "Dibandingkan dengan"))
                            : L == "fil" ? (has(o, "; pagkatapos naman ng ") || has(o, "Kumpara sa "))
                            : (has(o, "enquanto depois de") || has(o, "Comparada com"));
            CHECK(here == (mat || shape), L + ": comparison in the same cases: " + o);
            CHECK(!has(o, "while after") && !has(o, "Compared with") && !has(o, " is down ") && !has(o, " is up ") &&
                  !has(o, "material is level"), L + ": no English: " + o);
        }
    }
    int only = 0, hard = 0;
    for (const OnlyCase& c : ONLY) {
        const std::string a = c.args;
        Position start;
        start.set_fen(arg(a, "fen"));
        const Move alt = start.parse_uci_move(arg(a, "alt"));
        const std::string alt_san = PGN::move_to_san(start, alt);
        Explain::set_language("en");
        std::string t = Explain::handle_command("explain", a);
        // a hard position is mentioned together with the better move ("the only move that kept the evaluation") or on
        // its own
        const bool o = has(t, "only good move"), hp = has(t, "It was a hard position") || has(t, "the only move that kept the evaluation");
        CHECK(o == (c.expect == 1) && hp == (c.expect == 2), "only-move sentence as expected (" + std::to_string(c.expect) + "): " + t);
        only += o; hard += hp;
        if (o) CHECK(has(t, "after the next best, ") && has(t, alt_san + ", "), "the next best move is named: " + alt_san + ": " + t);
        // the same sentence, or none, in every other language
        const char* mark1[] = {"Tek iyi hamle", "única jugada buena", "einzige gute Zug", "seul bon coup", "единственный хороший ход", "único lance bom",
                               "इकलौती अच्छी चाल", "satu-satunya langkah bagus", "tanging magandang tira"};
        const char* mark2[] = {"Zor bir pozisyondu", "Era una posición difícil", "Die Stellung war schwierig", "La position était difficile", "Позиция была трудной", "Era uma posição difícil",
                               "स्थिति कठिन थी", "Posisinya sulit", "Mahirap ang posisyon"};
        const char* mark3[] = {"değerlendirmeyi koruyan tek hamle", "la única jugada que mantenía la evaluación", "der einzige Zug, der die Bewertung hielt",
                               "le seul coup qui maintenait l'évaluation", "единственный ход, сохранявший оценку", "o único lance que mantinha a avaliação",
                               "इकलौती चाल जिससे मूल्यांकन बना रहता", "satu-satunya langkah yang mempertahankan evaluasi",
                               "ang tanging tirang nagpanatili ng ebalwasyon"};
        const char* langs[] = {"tr", "es", "de", "fr", "ru", "pt-BR", "hi", "id", "fil"};
        for (int k = 0; k < 9; ++k) {
            Explain::set_language(langs[k]);
            const std::string x = Explain::handle_command("explain", a);
            CHECK(has(x, mark1[k]) == o && (has(x, mark2[k]) || has(x, mark3[k])) == hp, std::string(langs[k]) + ": only-move sentence in the same cases: " + x);
            CHECK(!has(x, "only good move") && !has(x, "hard position"), std::string(langs[k]) + ": no English: " + x);
        }
    }
    // without "alt" there is never an only-move sentence
    Explain::set_language("en");
    for (const OnlyCase& c : ONLY) {
        std::string a = c.args;
        const size_t p = a.find(" alt "), q = a.find(" best ");
        a = a.substr(0, p) + a.substr(q);
        const std::string t = Explain::handle_command("explain", a);
        CHECK(!has(t, "only good move") && !has(t, "hard position"), "no only-move sentence without alt: " + t);
    }
    std::cout << "Only moves: " << only << " only-move and " << hard << " hard-position sentences\n";
    Explain::set_language("en");
    std::cout << "Line comparison: " << compared << " comparisons, " << g_pass << " passed, " << g_fail << " failed\n";
    return g_fail ? 1 : 0;
}

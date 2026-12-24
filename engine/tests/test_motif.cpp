// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The motif of a winning line (src/explain/motif.cpp). The positions come from the shipped puzzle set (Lichess, CC0),
// one or two per motif. The first move of each line is the mistake and the rest wins. The last lines are positions in
// which a looser rule would see a motif that is not there.
//   make -f Makefile -f tests/explain-tests.mk explain-tests   (or build this file alone with the engine's objects)
#include "../src/core/bitboard.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/explain/motif.hpp"

#include <deque>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace rs;

namespace {
struct Case { Motif::Id id; const char* fen; const char* moves; };
const Case CASES[] = {
    {Motif::ATTRACTION, "3kn3/p1pr1p1p/1p1b3r/3N4/P2P4/2P2P2/1P5P/4RKR1 b - - 0 25", "d6h2 e1e8 d8e8 g1g8"},
    {Motif::ATTRACTION, "4n1rk/1p3Qpp/4N3/p2pP3/2r5/2b1P1RP/q5P1/5RK1 b - - 0 28", "c3e5 f7g8 h8g8 f1f8"},
    {Motif::CLEARANCE, "3r3r/pb2kppp/4p3/1Bbq3n/8/5P2/PP2Q1PP/RNB2R1K w - - 0 15", "b1c3 h5g3 h2g3 d5h5"},
    {Motif::CLEARANCE, "8/1pRk2p1/4p2p/1r2P3/pr1P4/8/KP4PP/2R5 b - - 0 38", "d7d8 c7c8 d8e7 c1c7"},
    {Motif::DEFLECTION, "3r2kr/ppN1pN1p/4P1p1/7n/6b1/4B3/P1P3PP/b4RK1 b - - 0 20", "d8f8 f7h6 g8g7 c7e8 f8e8 f1f7"},
    {Motif::DEFLECTION, "8/6rk/p6p/3P2P1/N3P1K1/1Q3PP1/P7/5q2 w - - 0 47", "f3f4 g7g5 f4g5 h6h5 g4h5 f1h3"},
    {Motif::DISCOVERY, "8/5r2/2R1pk1p/4b1p1/1p2KPP1/1r2P3/8/5R2 b - - 0 43", "e5c7 f4g5 f6g5 f1f7"},
    {Motif::DISCOVERY, "rnbqk2r/ppp2ppp/3b4/8/2P1n3/P7/1P2PPPP/RNBQKBNR w KQkq - 0 6", "d1d4 d6b4 a3b4 d8d4"},
    {Motif::FORK, "2r1r2k/2q3pp/R3Qp2/8/P1PP1B2/b5P1/5P1P/2R3K1 w - - 0 32", "e6b6 c7b6 a6b6 a3c1 f4c1 e8e1 g1g2 e1c1"},
    {Motif::FORK, "r3rk2/pbp2p1p/np3Bp1/1N2Pp2/8/8/PPP2PPP/3R1RK1 w - - 0 17", "d1d7 b7c6 b5c7 c6d7"},
    {Motif::INTERFERENCE, "5r2/pp2kp1p/2p1n2R/4p3/4P3/2N5/PPPr1RPP/6K1 b - - 0 17", "f8d8 c3d5 c6d5 f2d2"},
    {Motif::INTERFERENCE, "r2qk2r/p1pbbppp/2pp1n2/4P3/2B5/8/PPP1QPPP/RNB1K2R b KQkq - 0 9", "f6g4 e5e6 f7e6 e2g4"},
    {Motif::INTERMEZZO, "r2q1rk1/4b1p1/5np1/p2p4/2p2R2/2P3BQ/PP1N2PP/R5K1 b - - 0 25", "d8d7 f4f6 d7h3 f6f8 a8f8 g2h3"},
    {Motif::MATE_ANASTASIA, "4r2r/1p1bP1k1/p5p1/2N1pp2/P7/8/BP2n1PP/1R3R1K w - - 0 34", "c5d7 h8h2 h1h2 e8h8"},
    {Motif::MATE_ANASTASIA, "r2q1rk1/p1pb1pp1/1p5p/3Pp3/3PP3/6Q1/PPBNn1PK/R4R2 w - - 0 23", "g3e5 d8h4"},
    {Motif::MATE_ARABIAN, "3N1k2/1pp3pn/p1n1Q3/3ppP1p/5pr1/2PP3K/PP3PR1/R7 w - - 0 30", "d8c6 h7g5 h3h2 g5f3 h2h1 g4h4 g2h2 h4h2"},
    {Motif::MATE_ARABIAN, "5r2/1kp4Q/1p1p4/3Np3/4P3/2P3PP/r2n2B1/6qK w - - 0 32", "h1g1 f8f1 g2f1 d2f3 g1h1 a2h2"},
    {Motif::MATE_BACK_RANK, "3r2k1/p1q1Rpp1/5n1p/1Bp2N2/5n2/2P5/PP3PPP/R1B3K1 w - - 0 23", "e7c7 d8d1 b5f1 f4e2 g1h1 d1f1"},
    {Motif::MATE_BACK_RANK, "k6r/pb4pp/2pQ4/1pPn4/1q3P2/8/PPP3PP/1K1R1B1R w - - 0 19", "d1d3 b4e1 d3d1 e1d1"},
    {Motif::MATE_BODEN, "r1br2kq/1ppp3p/p1nQ1ppB/8/P2p4/3B1N2/1PP2PPP/R3R1K1 b - - 0 17", "c7d6 d3c4 d6d5 c4d5"},
    {Motif::MATE_BODEN, "rn2kb1r/pp3pp1/4pn1p/q2p1b2/3P1B2/2P2P2/PP1NQ1PP/2KR1BNR w kq - 0 10", "g2g4 a5c3 b2c3 f8a3"},
    {Motif::MATE_DOUBLE_BISHOP, "r4r1k/1p3B1p/p1b1p1p1/8/6P1/B7/P6P/5RK1 b - - 0 25", "c6d5 a3b2 e6e5 b2e5"},
    {Motif::MATE_DOUBLE_BISHOP, "r4rk1/pp1nbppp/2p1p3/1P1pP2b/2P2P2/2N1P2P/1P4P1/R1B1KB1R w KQ - 0 14", "c1d2 e7h4 g2g3 h4g3"},
    {Motif::MATE_DOVETAIL, "2kr1bnr/ppp1p3/2np1p2/8/1P1P4/P3PPp1/1BPN1KP1/RN1Q1R1q w - - 0 15", "f2g3 h1h4"},
    {Motif::MATE_DOVETAIL, "B6k/p5pp/1p3p2/7Q/1P1P4/P2bR1P1/7P/2q3K1 w - - 0 29", "g1g2 c1f1"},
    {Motif::MATE_HOOK, "4r1k1/8/pB1n3p/P2P2p1/5p2/5PnP/2Q3P1/1B1Rr1K1 w - - 0 47", "d1e1 e8e1 g1f2 e1f1"},
    {Motif::MATE_HOOK, "4r2k/1R5p/3p3r/p1pPp3/P3Pp2/2P2Pn1/5RP1/5BK1 w - - 0 35", "f2b2 h6h1 g1f2 h1f1"},
    {Motif::MATE_SMOTHERED, "r1b1nrk1/4bppp/p2pp3/q3P3/1n3PPP/2N1QB2/1PPB4/2KR2NR w - - 0 17", "f3a8 a5a1 c3b1 b4a2"},
    {Motif::MATE_SMOTHERED, "r1b3rk/pp1nb1pp/1qn1p3/3pPpN1/3P1P2/6PB/PP2N2P/R1BQ1R1K b - - 0 14", "d7f8 g5f7"},
    {Motif::REMOVE_DEFENDER, "3r2k1/1p2bppp/p7/q3P2n/2rp4/P1N4P/RPPQ2PB/5R1K w - - 0 21", "c3e4 a5d2 e4d2 c4c2"},
    {Motif::REMOVE_DEFENDER, "3r2k1/5pp1/p2rp2p/1p2N3/3p1Q2/1B3PBP/P4P1K/1q6 b - - 0 33", "b1f5 f4f5 e6f5 e5f7"},
    {Motif::SKEWER, "2kr3r/Qp1n4/p1pRp3/4Pbqp/4pN2/4P3/PPP2PP1/2K4R b - - 0 18", "h8e8 d6d7 d8d7 a7a8 c8c7 a8e8"},
    {Motif::SKEWER, "8/1p3k1Q/p1p5/5p2/6bP/8/q1P3PK/8 b - - 0 46", "f7e6 h7g8 e6e5 g8a2"},
    // a king that steps out of check is not lured away
    {Motif::NONE, "5r2/p1q2Nkp/1p2p1p1/3p4/6P1/5Q2/PPr4b/3R1R1K w - - 1 30", "a8f8 f3f6 g7g8 f7h6"},
    // the second rook on the file takes over from the first; this is a battery, and nothing is uncovered
    {Motif::NONE, "3rr1k1/p4p1p/2p2p2/1p3N2/1Pn2n2/2P4P/PB2R1P1/4R1K1 w - - 0 32", "g7f6 e2e8 d8e8 e1e8"},
};
} // namespace

int main() {
    Bitboards::init();
    Zobrist::init();
    int bad = 0, n = 0;
    for (const Case& c : CASES) {
        ++n;
        std::deque<StateInfo> st;
        std::vector<Move> line;
        std::string u;
        std::istringstream in(c.moves);
        Position start, cur;
        if (!start.set_fen(c.fen)) { std::cout << "bad FEN " << c.fen << "\n"; ++bad; continue; }
        cur = start;
        while (in >> u) {
            const Move m = cur.parse_uci_move(u);
            // the first move of a puzzle belongs to the other side, and some cases start after it
            if (!m.is_ok() || !cur.is_pseudo_legal(m) || !cur.is_legal(m)) { if (line.empty()) continue; break; }
            line.push_back(m);
            st.emplace_back();
            cur.do_move(m, st.back());
        }
        // the winning side plays the last move of the line
        const Color side = cur.side_to_move() == WHITE ? BLACK : WHITE;
        const Motif::LineMaterial lm = Motif::line_material(start, line, side, 13);
        const Motif::Found f = lm.settle ? Motif::find(start, line, lm.settle - 1, lm.mate) : Motif::Found{};
        if (f.id != c.id) { std::cout << "wanted " << c.id << ", got " << f.id << ": " << c.fen << " | " << c.moves << "\n"; ++bad; }
    }
    std::cout << "motifs: " << n - bad << "/" << n << " as expected\n";
    return bad ? 1 : 0;
}

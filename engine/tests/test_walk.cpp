// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The engine's line in words (Explain::walk_line): the form of the answer, the clauses that explain a quiet move by the
// moves after it, the text about the end, all languages, and input that is broken.
#include "../src/core/bitboard.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/explain/explain.hpp"

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

using namespace rs;
using rs::Explain::walk_line;

static int passed = 0, failed = 0;
#define CHECK(cond, what) do { if (cond) ++passed; else { ++failed; std::printf("FAIL %s\n", std::string(what).c_str()); } } while (0)

struct Walk {
    std::vector<std::string> uci, text;
    std::string end;
};

// Takes the answer apart: moves and texts, then a tab and the end
static Walk walk(const std::string& args) {
    Walk w;
    const std::string a = walk_line(args), head = "walkthrough ";
    if (a.rfind(head, 0) != 0) return w;
    const size_t tab = a.find('\t');
    CHECK(tab != std::string::npos, "one tab before the end: " + a);
    if (tab == std::string::npos) return w;
    w.end = a.substr(tab + 1);
    std::istringstream is(a.substr(head.size(), tab - head.size()));
    for (std::string x; std::getline(is, x, '\x1e'); ) {
        const size_t u = x.find('\x1f');
        CHECK(u != std::string::npos, "a move and its text: " + x);
        w.uci.push_back(x.substr(0, u));
        w.text.push_back(u == std::string::npos ? "" : x.substr(u + 1));
    }
    return w;
}
static bool has(const std::string& s, const std::string& x) { return s.find(x) != std::string::npos; }

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    rs::NNUE::global_network().load("rsengine.rsnnue");

    const std::string pawns = "fen 8/5pk1/3p2p1/3Pp2p/p3P2P/P3KPP1/8/8 w - - 0 45 score cp 460 line e3d3 f6f5 d3c4";
    const std::string king = "fen 8/5pk1/3p2p1/3Pp2p/p3P2P/P3KPP1/8/8 w - - 0 45 score cp 460 line e3d3 f7f5 d3c4 g7f7 c4b5 f5f4 g3f4 e5f4 b5b6 g6g5 h4g5";
    {
        const Walk w = walk(king);
        CHECK(w.uci.size() == 11 && w.uci[0] == "e3d3" && w.uci[10] == "h4g5", "every move of the line");
        if (w.text.size() == 11) {
            CHECK(w.text[0] == "45.Kd3 heads for b6 (Kd3-c4-b5-b6).", "the way of the king: " + w.text[0]);
            CHECK(w.text[1] == "45...f5 heads for f4 (f5-f4).", "the way of a pawn: " + w.text[1]);
            CHECK(has(w.text[7], "recaptures the pawn on f4"), "a recapture: " + w.text[7]);
        }
        CHECK(w.end.rfind("In this line White wins a pawn.", 0) == 0, "what the line wins: " + w.end);
        for (const auto& t : w.text) CHECK(!has(t, "engine"), "no agreement with the engine in its own line: " + t);
        CHECK(walk(pawns).uci.size() == 1, "an illegal move ends the line");
    }
    {
        const Walk w = walk("fen r1bqr1k1/pp2bppp/2n1pn2/3p4/3P1B2/2NB1N2/PP3PPP/R2QR1K1 w - - 6 12 score cp 20 line a2a3 a7a6 d3c2 b7b5");
        CHECK(w.text.size() == 4 && w.text[0] == "12.a3 keeps the knight on c6 out of b4.", "a square taken from a knight: " + (w.text.empty() ? "" : w.text[0]));
        CHECK(w.text.size() == 4 && !w.text[1].empty(), "...a6 has a reason: " + (w.text.size() < 2 ? "" : w.text[1]));
    }
    {
        // the reason can come later in the line: the pawn leaves a6 for the bishop
        const Walk w = walk("fen r2qk2r/1bp2pp1/p1np1n1p/1pb1p3/4P3/1BNPBN2/PPP2PPP/R2Q1RK1 w kq - 0 10 score cp 20 line e3c5 d6c5 a2a4 b5b4 c3e2 a6a5 e2g3 e8g8 f1e1 f6d7 b3c4 b7a6");
        CHECK(w.text.size() == 12 && w.text[5] == "12...a5 makes 15...Ba6 possible.", "a later move: " + (w.text.size() < 6 ? "" : w.text[5]));
        // a king that leaves a check makes every other move possible, which says nothing
        const Walk k = walk("fen 5k2/7p/p1n3p1/3RnpN1/8/2P1B2P/Pr4P1/6K1 w - - 4 33 score cp 100 line g5h7 f8e7 e3c5 e7f7 d5d6 b2a2 h7g5 f7g8 c5d4 a2c2 d6e6 c6d4");
        CHECK(k.text.size() > 7 && k.uci[7] == "f7g8" && !has(k.text[7], "possible"), "out of check: " + (k.text.size() < 8 ? "" : k.text[7]));
    }
    {
        // facts of the board that need no later move
        auto first = [](const std::string& fen, const char* move) {
            const Walk w = walk("fen " + fen + " score cp 10 line " + move);
            return w.text.empty() ? std::string("no answer") : w.text[0];
        };
        const std::string queen = first("r2q1rk1/pb1n1ppp/1p1pp3/8/3PP3/2PB1N1P/P3QPP1/R4RK1 b - - 0 15", "d8c7");
        CHECK(queen == "15...Qc7 connects the rooks.", queen);
        const std::string air = first("6k1/5ppp/8/8/8/8/r4PPP/1R4K1 w - - 0 30", "h2h3");
        CHECK(air == "30.h3 gives the king an escape square on h2.", air);
        const std::string center = first("r3k3/8/8/8/8/8/3PPP2/3QKB2 w - - 0 30", "d2d3");
        CHECK(!has(center, "escape"), "a king in the center: " + center);
        const std::string king = first("4r1k1/5ppp/8/8/8/8/3P1P2/4K3 w - - 0 30", "e1f1");
        CHECK(king == "30.Kf1 gets the king out of check.", king);
        const std::string only = first("7k/7p/6p1/1P6/2pBK1P1/b7/5P2/8 b - - 3 37", "h8g8");
        CHECK(only == "37...Kg8 is the only legal move.", only);
    }
    {
        // the last capture can be answered by a recapture, and the check before it is not the end either
        const Walk w = walk("fen r1bqkbnr/pppp1ppp/2n5/4p3/3PP3/5N2/PPP2PPP/RNBQKB1R b KQkq - 0 3 score cp 0 line e5d4 f3d4 c6d4");
        CHECK(w.uci.size() == 2, "a line that breaks off in an exchange is cut");
        const Walk c = walk("fen rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2 score cp 20 line g1f3 b8c6 f1b5 a7a6 b5c6 d7c6 f3e5 d8d4 e5f3 d4e4");
        CHECK(!c.uci.empty() && c.uci.back() != "d4e4", "a line that breaks off on a check is cut");
        CHECK(walk("fen rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2 plies 3 line g1f3 b8c6 f1b5 a7a6").uci.size() == 3, "plies");
    }
    {
        // mate in two: said at once with its moves, and not again
        const Walk w = walk("fen 6k1/5ppp/8/8/8/8/1R3PPP/1R4K1 w - - 0 30 score mate 1 line b2b8");
        CHECK(w.text.size() == 1 && has(w.text[0], "mate"), "mate: " + (w.text.empty() ? "" : w.text[0]));
        CHECK(w.end.empty(), "nothing to add after mate: " + w.end);
        const Walk m = walk("fen 3r2k1/5ppp/8/8/8/8/1R3PPP/1R4K1 w - - 0 30 score mate 2 line b2b8 d8b8 b1b8");
        CHECK(m.text.size() == 3 && has(m.text[0], "mate in 2"), "mate in two: " + (m.text.empty() ? "" : m.text[0]));
        CHECK(m.text.size() == 3 && has(m.text[2], "mate"), "the mate itself");
        const Walk l = walk("fen 3r2k1/5ppp/8/8/8/8/1R3PPP/1R4K1 b - - 0 30 score mate -1 line h7h6 b2b8");
        CHECK(l.uci.size() == 2, "the side that is mated");
    }
    {
        // the texts are there in every language, or in none; the English words stay out of the others
        const char* const lines[] = {king.c_str(),
                                     "fen r1bqr1k1/pp2bppp/2n1pn2/3p4/3P1B2/2NB1N2/PP3PPP/R2QR1K1 w - - 6 12 score cp 20 line a2a3 a7a6 d3c2 b7b5 d1d3 g7g6",
                                     "fen r1bqkb1r/pppp1ppp/2n2n2/4p1N1/2B1P3/8/PPPP1PPP/RNBQK2R b KQkq - 5 4 score cp -34 line d7d5 e4d5 c6a5 c4b5 c8d7 d1e2 f8e7 b1c3"};
        for (const char* line : lines) {
            Explain::set_language("en");
            const Walk en = walk(line);
            for (const char* code : {"tr", "es", "de", "fr", "ru", "pt-BR", "hi", "id", "fil"}) {
                Explain::set_language(code);
                const Walk w = walk(line);
                CHECK(w.uci == en.uci, std::string(code) + ": the same moves");
                for (size_t i = 0; i < en.text.size() && i < w.text.size(); ++i) {
                    CHECK(en.text[i].empty() == w.text[i].empty(), std::string(code) + " " + en.text[i] + " / " + w.text[i]);
                    for (const char* e : {" heads for ", " makes ", " supports ", " keeps ", " connects ", " gives ", " gets ", " is the only ", "In this line", " wins "})
                        CHECK(!has(w.text[i], e), std::string(code) + " in English: " + w.text[i]);
                }
                CHECK(en.end.empty() == w.end.empty() && !has(w.end, "In this line"), std::string(code) + " the end: " + w.end);
            }
        }
        Explain::set_language("en");
    }
    // broken input gives the bare word or an empty line, never a crash
    for (const char* bad : {"", "fen", "fen x", "line e2e4", "fen 8/8/8/8/8/8/8/8 w - - 0 1 line e2e4", "fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
                            "fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 line", "fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 line e2e5 zz",
                            "fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 score mate 0 plies -3 line e2e4 e7e5",
                            "fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 score xx yy line e2e4",
                            "fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 prev zzzz line e2e4"}) {
        const std::string a = walk_line(bad);
        CHECK(a.rfind("walkthrough", 0) == 0 && a.find('\n') == std::string::npos, std::string("broken input: ") + bad);
    }
    std::printf("Walk tests: %d passed, %d failed.\n", passed, failed);
    return failed ? 1 : 0;
}

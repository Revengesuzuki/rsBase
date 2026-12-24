// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The verdict on a score (src/explain/score): every score must get the same words and the same format everywhere.
// Build and run it with the other commentary tests:  make -f Makefile -f tests/explain-tests.mk explain-tests
#include "../src/explain/score.hpp"
#include "../src/explain/explain.hpp"
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include <iostream>
#include <string>

using namespace rs;

static int g_pass = 0, g_fail = 0;
#define CHECK(c, msg) do { if (c) ++g_pass; else { ++g_fail; std::cout << "FAIL: " << msg << "\n"; } } while (0)

static const char* START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
// a middlegame position after ...Be7-d6
static const char* SHOT = "r2q1rk1/1bp2ppp/p2b1nn1/1p1P4/3Q4/1BN1BN1P/PP3PP1/R2R2K1 w - - 0 16";
static const char* ROOK_END = "8/5pk1/6p1/8/8/6P1/5PK1/R7 w - - 0 40";

static std::string v(const std::string& args) { return Explain::verdict_command(args); }

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    Explain::set_language("en");

    // one score, said once, in the app's number format
    CHECK(v(std::string("fen ") + SHOT + " cp 28") == "verdict 0 Equal (+0.28).", v(std::string("fen ") + SHOT + " cp 28"));
    CHECK(v(std::string("fen ") + SHOT + " cp -185") == "verdict -2 Black is clearly better (\xE2\x88\x92" "1.85).", v(std::string("fen ") + SHOT + " cp -185"));
    CHECK(v(std::string("fen ") + START + " cp 0") == "verdict 0 Equal (0.00).", v(std::string("fen ") + START + " cp 0"));

    // the bands grow with the score and are symmetric
    Position p; p.set_fen(START);
    int last = -5;
    bool mono = true, sym = true;
    for (int cp = -1500; cp <= 1500; cp += 5) {
        const int b = Explain::band_of(Explain::make_report(p, cp, 0, false));
        if (b < last) mono = false;
        last = b;
        if (b != -Explain::band_of(Explain::make_report(p, -cp, 0, false))) sym = false;
    }
    CHECK(mono, "bands do not shrink as the score grows");
    CHECK(sym, "bands are symmetric");
    // Roughly where the edges fall with full material. The WDL model decides this; the test only catches mistakes.
    auto band = [&](const char* fen, int cp) { Position q; q.set_fen(fen); return Explain::band_of(Explain::make_report(q, cp, 0, false)); };
    CHECK(band(START, 30) == 0 && band(START, 80) == 1 && band(START, 180) == 2 && band(START, 320) == 3 && band(START, 600) == 4,
          "full-board edges: 30 equal, 80 slight, 180 clear, 320 winning advantage, 600 winning");
    // the same score is worth no more in a rook ending, where the model expects more draws
    CHECK(band(ROOK_END, 180) < band(START, 180) || band(ROOK_END, 180) == band(START, 180), "endgame band not larger than middlegame band");
    CHECK(band(ROOK_END, 100) <= band(START, 100), "+1 in a rook ending is not more than +1 with all pieces");

    // hysteresis: a band shown before stays until E is 3 points past the edge
    const std::string at40 = std::string("fen ") + SHOT + " cp 40";
    CHECK(v(at40) == "verdict 0 Equal (+0.40).", v(at40));
    CHECK(v(at40 + " prev 1") == "verdict 1 White is slightly better (+0.40).", v(at40 + " prev 1"));
    CHECK(v(std::string("fen ") + SHOT + " cp 5 prev 1") == "verdict 0 Equal (+0.05).", "far from the edge the band changes");

    // mates and tablebase scores are shown without centipawns
    CHECK(v(std::string("fen ") + SHOT + " mate 3") == "verdict 4 White mates in 3.", v(std::string("fen ") + SHOT + " mate 3"));
    CHECK(v(std::string("fen ") + SHOT + " mate -2") == "verdict -4 Black mates in 2.", v(std::string("fen ") + SHOT + " mate -2"));
    CHECK(v("fen 8/8/8/8/8/2k5/2p5/2K5 b - - 0 1 cp -30980") == "verdict -4 Tablebase: Black wins.", v("fen 8/8/8/8/8/2k5/2p5/2K5 b - - 0 1 cp -30980"));

    // bad input gives the bare word and no guess
    CHECK(v("fen not a fen cp 10") == "verdict", v("fen not a fen cp 10"));
    CHECK(v(std::string("fen ") + SHOT) == "verdict", "no score: no verdict");

    // the other languages
    const char* want[][2] = {
        {"tr", "verdict -2 Siyah açıkça daha iyi (\xE2\x88\x92" "1.85)."}, {"es", "verdict -2 Las negras están claramente mejor (\xE2\x88\x92" "1.85)."},
        {"de", "verdict -2 Schwarz steht klar besser (\xE2\x88\x92" "1.85)."}, {"fr", "verdict -2 Les Noirs sont nettement mieux (\xE2\x88\x92" "1.85)."},
        {"ru", "verdict -2 У чёрных явный перевес (\xE2\x88\x92" "1.85)."}, {"pt-BR", "verdict -2 As pretas estão claramente melhor (\xE2\x88\x92" "1.85)."},
    };
    for (auto& w : want) {
        Explain::set_language(w[0]);
        const std::string got = v(std::string("fen ") + SHOT + " cp -185");
        CHECK(got == w[1], std::string(w[0]) + ": " + got);
    }
    Explain::set_language("ru");
    CHECK(v(std::string("fen ") + SHOT + " mate 5") == "verdict 4 Белые ставят мат в 5 ходов.", v(std::string("fen ") + SHOT + " mate 5"));
    Explain::set_language("tr");
    CHECK(v(std::string("fen ") + SHOT + " cp 28") == "verdict 0 Denge (+0.28).", v(std::string("fen ") + SHOT + " cp 28"));
    Explain::set_language("en");

    // the description does not say who is better; only the verdict does
    const std::string d = Explain::handle_command("describe", std::string("fen ") + SHOT + " eval cp 28");
    CHECK(d.find("better") == std::string::npos && d.find("equal") == std::string::npos && d.find("+0.") == std::string::npos, "no verdict in the description: " + d);
    // the comment on a move contains no score either
    const std::string m = Explain::handle_command("explain", "fen r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3 played d2d3 before cp 240 after cp 60 best f1b5");
    CHECK(m.find("+2.4") == std::string::npos && m.find("+0.6") == std::string::npos, "no score in the move text: " + m);

    // "from": after a mistake the "before -> after" form follows after U+001E. Mates and tablebase results keep their
    // own words.
    {
        const std::string a = v(std::string("fen ") + START + " cp 93 prev 0 from cp 44");
        CHECK(a == "verdict 1 White is slightly better (+0.93).\x1EWhite is slightly better (+0.44 \xE2\x86\x92 +0.93).", a);
        const std::string b = v(std::string("fen ") + START + " cp -60 from cp 20");
        CHECK(b.find("\x1E") != std::string::npos && b.find("(+0.20 \xE2\x86\x92 \xE2\x88\x92" "0.60)") != std::string::npos, b);
        const std::string c = v(std::string("fen ") + SHOT + " mate 3 from cp 120");
        CHECK(c == "verdict 4 White mates in 3.\x1EWhite mates in 3.", c);
        const std::string d2 = v(std::string("fen ") + START + " cp 30 from mate 4");
        CHECK(d2.find("(#4 \xE2\x86\x92 +0.30)") != std::string::npos, d2);
        CHECK(v(std::string("fen ") + START + " cp 30").find("\x1E") == std::string::npos, "no second sentence without from");
        Explain::set_language("tr");
        const std::string t = v(std::string("fen ") + START + " cp 93 from cp 44");
        CHECK(t.find("Beyaz biraz daha iyi (+0.44 \xE2\x86\x92 +0.93).") != std::string::npos, t);
        Explain::set_language("en");
    }

    std::cout << "Verdict line: " << g_pass << " passed, " << g_fail << " failed.\n";
    return g_fail ? 1 : 0;
}

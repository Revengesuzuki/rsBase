// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// PGN::parse_string on the parts of the PGN standard that a simple reader gets wrong: brackets inside a tag value,
// escapes, comments inside variations, lines that start with '%'.
// Build and run (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tests/test_pgn.cpp $(ls src/*/*.o | grep -v main) -o test_pgn -pthread
#include "../src/core/bitboard.hpp"
#include "../src/core/movetext.hpp"
#include "../src/core/pgn.hpp"
#include "../src/core/zobrist.hpp"

#include <iostream>
#include <string>

using namespace rs;

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const std::string& what) {
    if (ok) ++g_pass;
    else { ++g_fail; std::cout << "FAIL: " << what << "\n"; }
}

static void one_game(const std::string& text, size_t plies, const std::string& what) {
    const auto g = PGN::parse_string(text);
    check(g.size() == 1 && g[0].moves.size() == plies,
          what + ": " + std::to_string(g.size()) + " games, " + (g.empty() ? "0" : std::to_string(g[0].moves.size())) + " plies");
}

int main() {
    Bitboards::init();
    Zobrist::init();

    const std::string tagged = "[Event \"Open [rapid] \\\"A\\\"\"]\n[White \"C:\\\\x\"]\n\n1. e4 e5 1-0\n";
    one_game(tagged, 2, "brackets and escapes in a tag");
    auto g = PGN::parse_string(tagged);
    check(g[0].headers["Event"] == "Open [rapid] \"A\"" && g[0].headers["White"] == "C:\\x", "tag values are unescaped");
    auto again = PGN::parse_string(PGN::export_pgn(g[0]));
    check(again.size() == 1 && again[0].headers["Event"] == g[0].headers["Event"]
          && again[0].headers["White"] == g[0].headers["White"] && again[0].moves == g[0].moves, "export and read again");

    one_game("[Event \"a\"]\n\n1. e4 (1. d4 {:( } d5 (1... Nf6 {)}) ) e5 2. Nf3 *\n", 3, "brackets in a comment in a variation");
    one_game("[Event \"a\"]\n\n1. e4 (1. d4 ; not ) yet (\n d5) e5 *\n", 2, "a line comment in a variation");
    one_game("% a4 h5\n[Event \"a\"]\n\n1. e4\n% d5 is not played\ne5 *\n", 2, "escape lines");
    one_game("[Event \"a\"]\n\n1. e4 ; good { move\n e5 *\n", 2, "a brace in a line comment");

    // broken input must end
    for (const char* bad : {"[Event \"a", "[Event \"a]\n\n1. e4 *", "1. e4 (1. d4 {", "1. e4 (1. d4 ;", "%", "[", "(", "{", "[A \"\\"})
        (void)PGN::parse_string(bad);
    one_game("[Event \"a]\n\n1. e4 *\n", 1, "a tag without its closing quote");

    // figurines and German piece letters, as in the database core
    const std::vector<Move> spanish = PGN::parse_string("1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. O-O Nf6 *")[0].moves;
    check(spanish.size() == 8, "the English game");
    for (const char* same : {"1. e4 e5 2. Sf3 Sc6 3. Lb5 a6 4. O-O Sf6 *", "1. e4 e5 2. \u2658f3 \u265Ec6 3. \u2657b5 a6 4. O-O \u265E\uFE0Ef6 *",
                             "1. e4 e5 2. Sf3 (2. Lc4 Lc5) 2... Sc6! 3. Lb5 += a6 4. O-O Sf6 1-0", "1 e4 e5 2 Sf3 Sc6 3 Lb5 a6 4 O-O Sf6",
                             "1. e4$1 e5!$14$32 2. Nf3$1 Nc6 3. Bb5 a6 4. O-O$146 Nf6 *"}) {
        const auto x = PGN::parse_string(std::string("[Event \"a\"]\n\n") + same + "\n");
        check(x.size() == 1 && x[0].moves == spanish, std::string("the same moves: ") + same);
    }
    check(PGN::parse_string("1. e4 e5 2. Sf3 Sc6 *\n\n[Event \"b\"]\n\n1. Nf3 Nf6 *\n").size() == 2, "a German and an English game");
    one_game("[Event \"a\"]\n\n1. e4 e5 2. Sf3 Nc6 3. d4 *\n", 2, "mixed letters are not guessed");
    one_game("[Event \"a\"]\n\n1. e4 e5 2. Nf6 a6 3. d4 *\n", 2, "the line ends at an impossible move");
    // en passant written behind the move, with and without a space, and an ellipsis as one character
    for (const char* ep : {"exd6 e.p.", "exd6e.p.", "exd6ep", "exd6e.p", "exd6 ep", "exd6e.p.!"}) {
        const std::string text = std::string("1. e4 Nf6 2. e5 d5 3. ") + ep + " exd6 4. d4 Be7\n";
        one_game("[Event \"a\"]\n\n" + text + "\n", 8, std::string("en passant: ") + ep);
        int n = 0;
        movetext::walk_moves<false>(text, [&](char, const std::string& w, uint8_t) { n += w.find('p') == std::string::npos; });
        check(n == 8, std::string("en passant in the database core: ") + ep);
    }
    one_game("[Event \"a\"]\n\n1.e4 e5 2.Nf3 (2.d4) 2\u2026Nc6 3.Bb5 *\n", 5, "2\u2026Nc6");

    std::cout << g_pass << " passed, " << g_fail << " failed\n";
    return g_fail != 0;
}

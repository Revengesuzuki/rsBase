// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Position queries, the subset of CQL in src/db/posquery.cpp. The answers were worked out by hand from the boards, and
// tests/test_rsdb.cpp sends a query through the "filter" command.
// Build (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tests/test_posquery.cpp $(ls src/*/*.o | grep -v main) -o test_posquery -pthread
#include "../src/core/bitboard.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/posquery.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace rs;
using namespace rs::db;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

static std::string lower(std::string_view s) {
    std::string x(s);
    std::transform(x.begin(), x.end(), x.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return x;
}

// A game from a start position and moves in UCI form
struct Game {
    std::string fen = Position::START_FEN;
    std::string moves;
    QueryTags tags{};
};

// The ply of the first hit, -1 for none, -2 for a query with a mistake
static int find(const Game& g, const std::string& query) {
    QueryError e;
    const auto q = PosQuery::parse(query, e, lower);
    if (!q) { std::cerr << query << ": " << e.text() << '\n'; return -2; }
    Position pos;
    if (!pos.set_fen(g.fen)) return -3;
    std::istringstream in(g.moves);
    QueryGame line;
    line.tags = g.tags;
    line.begin(pos, [&](const Position& p) { std::string m; return in >> m ? p.parse_uci_move(m) : MOVE_NONE; });
    return q->find(line);
}
static bool holds(const std::string& fen, const std::string& query) { Game g; g.fen = fen; return find(g, query) == 0; }
static std::string mistake(const std::string& query) {
    QueryError e;
    return PosQuery::parse(query, e, lower) ? "" : e.text();
}
// The number of squares or the value of a filter in a position
static int value(const std::string& fen, const std::string& filter) {
    for (int n = -20; n <= 70; ++n) if (holds(fen, "{" + filter + "} == " + (n < 0 ? "(-" + std::to_string(-n) + ")" : std::to_string(n)))) return n;
    return -99;
}

int main() {
    Bitboards::init();
    Zobrist::init();
    const std::string start = Position::START_FEN;

    // pieces and squares
    const std::vector<std::pair<const char*, int>> counts = {
        {"P", 8}, {"[RN]", 4}, {"A", 16}, {"a", 16}, {"_", 32}, {".", 64}, {"P2", 8}, {"Pa-c", 3}, {"P[a2,h2,h3]", 2}, {"a-h1-2", 16}, {"[a1,h8]", 2},
        {"a-c4", 3}, {"a4", 1}, {"[Aa]b", 4}, {"[b]", 2}, {"b", 2}, {"b1", 1}, {"[b1]", 1}, {"[b1-8]", 8}, {"b-c", 16}, {"_e4", 1}, {"♙", 8}, {"♙♟", 16}, {"△d1-2", 2}, {"□", 32},
        {"P | N", 10}, {"P & a-c2", 3}, {"~ A", 48}, {"P∪N", 10}, {"light B", 1}, {"dark (P | p)", 8}, {"power A", 39}, {"power (Q | R)", 19}, {"file Q", 4}, {"rank k", 8},
        {"up 1 P", 8}, {"up P", 48}, {"up 0 2 P", 24}, {"down P", 8}, {"up -1 P", 8}, {"diagonal 1 Ke1", 2}, {"horizontal 1 1 K", 2}, {"northeast a1", 7},
        {"N attacks (a3 | c3)", 1}, {"c3 attackedby N", 1}, {". attackedby N", 6}, {"between(a1 a8)", 6}, {"between(a1 h8)", 6}, {"between(a1 b3)", 0},
        {"ray up (R _)", 0}, {"ray up (P _)", 32}, {"ray (Q P)", 3}, {"ray vertical (P _ p)", 8}, {"passedpawns", 0}, {"connectedpawns", 16},
        {"move legal count", 20}, {"move legal from N count", 4}, {"move legal from N", 2}, {"move legal to _", 24 - 8}, {"3 + 4 * 2", 11}, {"(3 + 4) * 2", 14}, {"-7 / 2", -3}, {"-7 % 2", -1},
        {"abs (2 - 6)", 4}, {"max(3 #N 1)", 3}, {"min(3 #N 1)", 1}, {"movenumber", 1}, {"ply", 0}, {"flipcolor K", 2}, {"shift Pa2", 8}, {"shifthorizontal Pa2", 8}, {"shiftvertical Pa2", 1},
        {"flip Ra1", 2}, {"rotate90 [Rr]a1", 4}, {"flipvertical Pa2", 2}, {"fliphorizontal [Rr]a1", 2}, {"square x in P x attackedby N", 2}, {"square x in P #(A attacks x) == 0", 0},
    };
    for (const auto& [filter, n] : counts) CHECK(value(start, filter) == n, filter << " is " << value(start, filter) << ", not " << n);

    // what holds in a position
    const std::string pin = "4k3/4r3/8/8/8/4B3/8/4K3 w - - 0 1", mate = "R5k1/5ppp/8/8/8/8/8/6K1 b - - 0 1", stale = "k7/2Q5/1K6/8/8/8/8/8 b - - 0 1";
    CHECK(holds(pin, "pin"), "a pinned bishop"); CHECK(holds(pin, "pin == Be3"), "the pin stands for the pinned piece");
    CHECK(holds(pin, "pin from r through B to K == e7"), "with from first for the pinning one"); CHECK(!holds(pin, "pin through N"), "but no knight");
    CHECK(holds(mate, "mate check btm"), "mate"); CHECK(!holds(mate, "stalemate"), "is not stalemate"); CHECK(holds(stale, "stalemate not check"), "stalemate");
    CHECK(holds(stale, "sidetomove == black") && !holds(stale, "sidetomove != black"), "side to move");
    CHECK(holds("8/3k4/8/2pP4/1p6/8/P7/3K4 w - - 0 1", "passedpawns == (Pd5 | c5 | b4)") == false, "the a-pawn holds the b-pawn");
    CHECK(holds("8/3k4/8/2pP4/1p6/8/P7/3K4 w - - 0 1", "passedpawns == (d5 | c5)"), "passed pawns");
    CHECK(holds("4k3/p1p5/p7/8/8/8/8/4K3 w - - 0 1", "doubledpawns == a6-7 isolatedpawns == [a6,a7,c7]"), "doubled and isolated pawns");
    CHECK(holds("6k1/8/8/8/8/8/8/KR6 w - - 0 1", "flip { Rb1 Ka1 }") && holds("6RK/8/8/8/k7/8/8/8 w - - 0 1", "flip { Rb1 Ka1 }"), "turned into the other corner");
    CHECK(!holds("7K/8/7R/8/k7/8/8/8 w - - 0 1", "flip { Rb1 Ka1 }"), "but the pieces stay together");
    CHECK(holds("k7/8/3p4/4P3/8/8/8/K7 w - - 0 1", "shift { Pb2 pa3 }") && !holds("k7/8/5p2/4P3/8/8/8/K7 w - - 0 1", "shift { Pb2 pa3 }"), "shifted");
    CHECK(holds("k7/8/3p4/4P3/8/8/8/K7 w - - 0 1", "flipcolor { rank P == 3 Pd3 }"), "a rank counts from the side of the turned board");
    CHECK(holds(start, "Ke1 and Qd1 or false"), "and binds before or"); CHECK(holds(start, "not Ke2 Qd1"), "a sequence joins"); CHECK(holds(start, "K in a-h1"), "in");
    CHECK(holds(start, "cql(input x.pgn) // a comment\n P /* and\n another */ == a-h2"), "head and comments");
    CHECK(holds(start, "#P≥8 #p ≤ 8 A∩h1 #♙ == 8"), "the signs of newer versions");

    // along a game: 1.e4 e5 2.Nf3 Nc6 3.Bb5 a6 4.Bxc6 dxc6 5.O-O Qd4 6.Nxd4 exd4
    Game g;
    g.moves = "e2e4 e7e5 g1f3 b8c6 f1b5 a7a6 b5c6 d7c6 e1g1 d8d4 f3d4 e5d4";
    g.tags = {"kasparov, garry", "karpov, anatoly", "world championship", "moscow", "c69", 2700, 2720, 1985, 1};
    const std::vector<std::pair<const char*, int>> hits = {
        {"Pe4", 1}, {"Bc6", 7}, {"movenumber == 3", 4}, {"terminal", 12}, {"initial", 0}, {"move from B capture n", 6}, {"move previous from B capture n", 7}, {"move from B to c6", 6},
        {"move o-o", 8}, {"move castle", 8}, {"move o-o-o", -1}, {"move legal castle", 6}, {"move legal o-o", 6}, {"move previous castle Kg1", 9}, {"move from K to g1", 8},
        {"move capture q", 10}, {"line --> move from N capture q --> move from p", 10}, {"line --> Bb5 --> Bb5 --> Bc6", 5}, {"line --> Bb5{2} --> Bc6", 5}, {"line 4 --> Bb5+ --> Bc6", -1},
        {"line 3 --> Bb5+ --> Bc6", 5}, {"line --> (Pe4 --> .)* --> terminal", 2}, {"(line --> btm --> wtm --> btm) == 3", 1}, {"line singlecolor --> Bf1 --> Bb5 --> Bc6", 3},
        {"line singlecolor --> wtm+ --> btm", -1}, {"line <-- Bc6 <-- Bb5 <-- Bb5 <-- Bf1", 7}, {"line --> check* --> Nf3", 3}, {"line --> (check or Nf3) --> Bb5", 4},
        {"find Nd4", 0}, {"Nf3 not find Bb5", 7}, {"find <-- Bb5", 5}, {"find 3 move capture .", 0}, {"(find move capture .)", 0}, {"find 5 (move capture .)", -1}, {"(find all move capture .) == 3", 7},
        {"piece x in N { x & g1 find x & d4 }", 0}, {"piece x in q { x&d8 not find x & d4 }", -1}, {"piece x in R { x & h1 find x & f1 }", 0}, {"piece x in N { x & b1 find x & d4 }", -1},
        {"player \"Kasparov\" ", 0}, {"player black \"kasparov\"", -1}, {"flipcolor player black \"kasparov\"", 0}, {"elo white < 2710 elo black > 2710 elo == 2720", 0}, {"year == 1985 eco \"C6\" event \"World\" site \"mos\"", 0},
        {"result 1-0", 0}, {"result \"1-0\"", 0}, {"result 1/2-1/2", -1}, {"flipcolor result 0-1", 0},
    };
    for (const auto& [query, ply] : hits) CHECK(find(g, query) == ply, query << " at " << find(g, query) << ", not " << ply);
    Game ep;
    ep.fen = "4k3/P2p4/8/4P3/8/8/8/4K3 b - - 0 1";
    ep.moves = "d7d5 e5d6 e8f7 a7a8r";
    CHECK(find(ep, "move enpassant") == 1 && find(ep, "move capture pd5") == 1 && find(ep, "move previous capture pd5 enpassant") == 2, "en passant");
    CHECK(find(ep, "move promote R") == 3 && find(ep, "move promote [QN]") == -1 && find(ep, "move promote A") == 3, "promotion"); CHECK(find(ep, "(move legal promote [QRBN] count) == 1") >= 0, "counted once");
    CHECK(find(ep, "piece x in Pa7 find (x & Ra8)") == 0, "a pawn that promotes goes on");
    CHECK(find(ep, "movenumber == 2 wtm") == 1, "Black begins"); CHECK(find(ep, "movenumber == 1 btm") == 0, "move number");

    // mistakes: what, where, which word
    const std::vector<std::pair<const char*, const char*>> bad = {
        {"", "query empty 1 "}, {"  // nothing", "query empty 13 "}, {"K attacks", "query end 10 "}, {"{ K", "query end 4 "}, {"K }", "query unexpected 3 }"}, {"Kx", "query unknown 1 Kx"}, {"foo k", "query unknown 1 foo"},
        {"k comment \"x\"", "query unsupported 3 comment"}, {"check attacks k", "query set 1 check"}, {"#check", "query set 2 check"}, {"#P > check", "query number 6 check"}, {"player kasparov", "query unexpected 8 kasparov"},
        {"player \"x", "query end 10 "}, {"♔ foo", "query unknown 3 foo"}, {"move count", "query unexpected 11 "}, {"line K", "query unexpected 6 K"}, {"piece Q in A", "query unexpected 7 Q"}, {"result 2-0", "query unexpected 8 2"}, {"cql(gamenumber 3) K", "query unsupported 5 gamenumber"}};
    for (const auto& [query, text] : bad) {
        const std::string e = mistake(query);
        CHECK(e == text || (std::string(text) == "query unexpected 11 " && e == "query end 11 "), "\"" << query << "\": " << e << ", not " << text);
    }
    CHECK(mistake(std::string(5000, '(') + "K" + std::string(5000, ')')).rfind("query complex", 0) == 0, "too many brackets");
    CHECK(mistake("shift shift shift K") .rfind("query complex", 0) == 0 || mistake("shift shift shift K").empty(), "shifted three times");
    { std::string s; for (int i = 0; i < 60; ++i) s += "line --> ("; CHECK(!mistake(s + "K --> Q").empty(), "a line in a line, never closed"); }

    // the examples of the documentation
    std::ifstream doc("docs/QUERY.md");
    if (!doc) doc.open("engine/docs/QUERY.md");
    std::string l, block;
    int examples = 0;
    for (bool in = false; std::getline(doc, l);) {
        if (l == "```cql") { in = true; block.clear(); }
        else if (l == "```" && in) { in = false; ++examples; const std::string e = mistake(block); CHECK(e.empty(), "in QUERY.md: " << block << e); }
        else if (in) block += l + '\n';
    }
    CHECK(examples >= 8, "the examples of QUERY.md were read: " << examples);

    // any text gives an answer
    std::mt19937 rng(7);
    const std::vector<std::string> words = {"K", "a", "b1-3", "[Rr]", "attacks", "(", ")", "{", "}", "line", "-->", "<--", "*", "+", "3", "#", "==", "<", "find", "move", "from", "legal", "count", "pin", "ray", "up", "flip", "shift", "square", "x", "in",
        "piece", "not", "or", "&", "|", "~", "-", "rank", "max", "\"", "all", "previous", "between", "/", "%", "?", "{2,3}", "power", "♔", "\xff", "["};
    int good = 0;
    for (int i = 0; i < 60000; ++i) {
        std::string q;
        for (int n = 1 + int(rng() % 9); n > 0; --n) q += words[rng() % words.size()] + (rng() % 3 ? " " : "");
        QueryError e;
        if (PosQuery::parse(q, e, lower)) { ++good; if (good < 4000) find(g, q); } else if (e.code == QueryError::NONE) CHECK(false, "no reason for " << q);
    }
    CHECK(good > 200, "random words also make queries: " << good);

    std::cout << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

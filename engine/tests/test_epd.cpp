// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Tests for lists of positions, .epd and .fen (src/db/epdimport.cpp): the fields of a line, lines without a position,
// a second import of a longer list, an import that is stopped, and 20,000 damaged lines.
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/cbimport.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

static void save(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
static std::string u8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }
static bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

static rs::db::CbReport rep;
static std::string err;
static bool import(const fs::path& src, const fs::path& dst, bool update = false) {
    std::error_code ec;
    if (!update) fs::remove(dst, ec);
    rs::db::CbOptions opt;
    opt.update = update;
    return rs::db::cb_import(u8(src), u8(dst), opt, rep, err);
}

static const char* const START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -";
static const char* const WAC1 = "2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w - - bm Qg6; id \"WAC.001\";";
static const char* const WAC2 = "8/7p/5k2/5p2/p1p2P2/Pr1pPK2/1P1R3P/8 b - - bm Rxb2; id \"WAC.002\";";

int main() {
    rs::Bitboards::init();
    rs::Zobrist::init();
    const fs::path dir = fs::temp_directory_path() / "rsbase_epd_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path src = dir / "suite.epd", out = dir / "suite.pgn";
    // One line as a list of its own, and the game that comes out of it
    const auto one = [&](const std::string& line) { save(src, line); return import(src, out) ? slurp(out) : "FAILED " + err; };

    CHECK(rs::db::cb_is_database("a.EPD") && rs::db::cb_is_database("a.fen"), "both kinds are known by their extension");

    // ----- the fields of a line ------------------------------------------------------------------------------------
    std::string g = one(WAC1);
    CHECK(rep.format == "EPD" && rep.games == 1 && rep.setups == 1 && rep.lost.empty(), "one position, nothing lost");
    CHECK(has(g, "[Event \"suite\"]") && has(g, "[White \"WAC.001\"]") && has(g, "[Round \"1\"]"), "name of the file, id and line " << g);
    CHECK(has(g, "[FEN \"2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w - - 0 1\"]") && has(g, "1. Qg6"), "the position and its best move " << g);
    g = one(std::string(START) + " bm e4 d4; am f3; id \"two; or three\";");
    CHECK(has(g, "[White \"two; or three\"]"), "a semicolon between quotation marks " << g);
    CHECK(has(g, "1. e4 $1 ( 1. d4 $1 ) ( 1. f3 $2 )"), "good moves and one to avoid " << g);
    g = one(std::string(START) + " am f3;");
    CHECK(has(g, "1. f3") && has(g, "[White \"suite 1\"]"), "only a move to avoid, and no id " << g);
    g = one(std::string(START) + " pv e4 e5 Nf3; ce 25; c0 \"a note\";");
    CHECK(has(g, "1. e4") && has(g, "e5") && has(g, "2. Nf3") && has(g, "[%eval 0.25]") && has(g, "a note"), "a line, its evaluation and a note " << g);
    g = one("8/7p/5k2/5p2/p1p2P2/Pr1pPK2/1P1R3P/8 b - - bm Rxb2; ce 300; hmvc 7; fmvn 30;");
    CHECK(has(g, " b - - 7 30\"]") && has(g, "30... Rxb2") && has(g, "[%eval -3.00]"), "clocks, and an evaluation as White sees it " << g);
    g = one("7k/8/5K2/8/8/8/8/6Q1 w - - bm Qg7#; dm 1;");
    CHECK(has(g, "1. Qg7#") && !has(g, "%eval"), "mate in one leaves nothing to count " << g);
    g = one("k7/8/2K5/8/8/8/8/7R w - - bm Kc7; dm 2;");
    CHECK(has(g, "[%eval #1]"), "mate in two is one more move after the first " << g);
    g = one("nqrkbbrn/pppppppp/8/8/8/8/PPPPPPPP/NQRKBBRN w KQkq - bm f3;");
    CHECK(rep.chess960 == 1 && has(g, "Chess960"), "castling of Chess960 " << g);
    one(std::string(START) + " bm e5 Qxz9; foo 1; ;; bar");
    CHECK(rep.games == 1 && rep.lost["notes on moves that could not be read"] == 2 && rep.lost["annotations of an unknown kind"] == 2, "what is not carried over is counted");

    // ----- whole lists -----------------------------------------------------------------------------------------------
    save(src, std::string("\xef\xbb\xbf# a remark\r\n") + WAC1 + "\r\n\r\nno position\r\n" + WAC2 + "\r\n4k3/8/8/8/8/8/8/8 w - -\r\n");
    CHECK(import(src, out) && rep.games == 2 && rep.lost["lines that hold no position"] == 2, "Windows line ends, remarks and lines that hold nothing " << err);
    CHECK(has(slurp(out), "[Round \"5\"]"), "the number of the line stays with the position");
    save(dir / "more.fen", std::string(START) + " 0 1\n" + START + " 3 9\n");
    CHECK(import(dir / "more.fen", out) && rep.format == "FEN" && rep.games == 2 && has(slurp(out), "KQkq - 3 9"), "a list of FENs");
    save(src, "only words\nand more of them\n");
    CHECK(!import(src, out) && has(err, "no list of positions") && !fs::exists(out), "words are no list");
    save(src, std::string("\0\1\2\3", 4) + std::string(1000, '\0'));
    CHECK(!import(src, out) && !fs::exists(out), "a binary file is no list");

    // ----- a later import of a longer list -------------------------------------------------------------------------
    save(src, std::string(WAC1) + '\n');
    CHECK(import(src, out) && rep.games == 1, "one position at first");
    const std::string before = slurp(out);
    save(src, std::string(WAC2) + '\n' + WAC1 + '\n');
    CHECK(import(src, out, true) && rep.games == 1 && rep.known == 1 && slurp(out).compare(0, before.size(), before) == 0, "then only the new one");
    CHECK(import(src, out, true) && rep.games == 0 && rep.known == 2, "then none");

    // ----- stopped -------------------------------------------------------------------------------------------------
    {
        std::string many;
        for (int i = 0; i < 5000; ++i) many += std::string(WAC1) + '\n';
        save(src, many);
        const std::string kept = slurp(out);
        bool thrown = false;
        rs::db::CbOptions opt;
        opt.update = true;
        try { rs::db::cb_import(u8(src), u8(out), opt, rep, err, [](uint64_t done, uint64_t total, bool) { if (done > total / 2) throw std::runtime_error("stop"); }); } catch (const std::runtime_error&) { thrown = true; }
        CHECK(thrown && slurp(out) == kept, "a stopped import leaves the earlier one as it was");
    }

    // ----- damaged lines ---------------------------------------------------------------------------------------------
    {
        std::mt19937 rng(20261225);
        const std::string lines[] = {WAC1, WAC2, std::string(START) + " bm e4 d4; am f3; pv e4 e5 Nf3; ce 25; dm 3; c0 \"a {note}\"; hmvc 3; fmvn 8;"};
        static const char CHARS[] = "\"; /{}()12345678KQRBNPkqrbnpwb-+=#\\\t\x80\xff";
        std::string all;
        for (int i = 0; i < 20000; ++i) {
            std::string s = lines[rng() % 3];
            for (unsigned k = 0, n = 1 + rng() % 4; k < n; ++k) {
                const size_t at = rng() % s.size();
                if (rng() % 3 == 0) s.erase(at, 1 + rng() % 3); else if (rng() % 2) s[at] = CHARS[rng() % (sizeof CHARS - 1)]; else s.insert(at, 1, CHARS[rng() % (sizeof CHARS - 1)]);
                if (s.empty()) s = "x";
            }
            all += s + '\n';
        }
        save(src, all);
        CHECK(import(src, out) && rep.games > 5000 && rep.games + rep.lost["lines that hold no position"] <= 20000, "damaged lines: " << rep.games << " games " << err);
        const std::string text = slurp(out);
        size_t fens = 0, bad = 0;
        for (size_t at = 0; (at = text.find("\n[FEN \"", at)) != text.npos; ++fens) {
            at += 7;
            rs::Position p;
            const std::string fen = text.substr(at, text.find('"', at) - at);
            bad += !p.set_fen(fen);
        }
        CHECK(fens == rep.games && bad == 0, "every game that was written starts from a position (" << fens << ", " << bad << " bad)");
    }

    fs::remove_all(dir, ec);
    std::cout << "epd: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

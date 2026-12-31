// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Fuzz test for the files that come from outside: the NNUE net, the puzzle set (.rspz), the Polyglot opening book,
// the CSV of the puzzle import and the Syzygy tables. test_fuzz_parsers.cpp does the same for text (FEN, PGN, rsdb).
//
// A valid file is damaged with a seeded generator (bytes flipped, end cut off, numbers in the header replaced by
// extreme ones, chunks repeated) and loaded. If the loader accepts it, the content is used: an evaluation, a pick,
// the book moves. A crash, a hang or a sanitizer report is a failure; refusing the file is always right.
//
// From engine\ after make:
//   g++ -std=c++20 -O1 -g -Isrc -o test_fuzz_files tests/test_fuzz_files.cpp $(ls src/*/*.o | grep -v main) -pthread
//   ./test_fuzz_files [rounds] [seed] [net file]      default 2000 rounds, seed 1, rsengine.rsnnue
// Build the objects and this file with -fsanitize=address,undefined to find memory errors (Linux, macOS).

#include "../src/book/polyglot.hpp"
#include "../src/core/bitboard.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/puzzles.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/tb/syzygy.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <string>

namespace fs = std::filesystem;
using namespace rs;

static fs::path g_dir;

static std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
static fs::path write_file(const char* name, const std::string& s) {
    const fs::path p = g_dir / name;
    std::ofstream(p, std::ios::binary | std::ios::trunc).write(s.data(), std::streamsize(s.size()));
    return p;
}

// most changes go to the first bytes, where the sizes and counts are
static std::string mutate(std::string s, std::mt19937& rng, size_t header) {
    static const uint32_t extreme[] = {0, 1, 0x7f, 0xff, 0xffff, 0x7fffffff, 0x80000000u, 0xffffffffu, 0x10000000u, 65536};
    const int steps = 1 + int(rng() % 4);
    for (int k = 0; k < steps && !s.empty(); ++k) {
        const size_t zone = rng() % 4 ? std::min(header, s.size()) : s.size();
        const size_t at = rng() % zone;
        switch (rng() % 6) {
            case 0: s[at] = char(rng()); break;
            case 1: s[at] = char(s[at] ^ (1 << (rng() % 8))); break;
            case 2: s.resize(at); break;
            case 3: { const uint32_t v = extreme[rng() % std::size(extreme)]; if (at + 4 <= s.size()) std::memcpy(&s[at], &v, 4); break; }
            case 4: s.insert(at, s.substr(at, std::min<size_t>(64, s.size() - at))); break;
            default: s.erase(at, 1 + rng() % 16); break;
        }
    }
    return s;
}

static int fuzz_net(const std::string& seed, std::mt19937& rng) {
    static auto net = std::make_unique<NNUE::Network>();
    const fs::path p = write_file("net.rsnnue", mutate(seed, rng, 64));
    if (!net->load(p.string())) return 0;
    return 1;
}

static int fuzz_rspz(const std::string& seed, std::mt19937& rng) {
    const fs::path p = write_file("set.rspz", mutate(seed, rng, rng() % 2 ? 400 : seed.size()));
    db::PuzzleSet set;
    std::string err;
    if (!set.open(p.string(), err)) return 0;
    set.theme_counts();
    set.opening_counts();
    db::PuzzleQuery q;
    std::vector<db::PuzzleItem> out;
    set.pick(q, out);
    if (!set.openings().empty()) { q.opening = set.openings().back().name; set.pick(q, out); }
    return 1;
}

static int fuzz_book(const std::string& seed, std::mt19937& rng) {
    std::string s = mutate(seed, rng, seed.size());
    if (rng() % 2) s.resize(s.size() / 16 * 16);   // half of the files keep a valid size, so that the size check does
                                                   // not stop them all
    const fs::path p = write_file("book.bin", s);
    Book::PolyglotBook b;
    if (!b.load(p)) return 0;
    Position pos;
    pos.set_fen(Position::START_FEN);
    auto moves = b.probe_all(pos);
    for (const auto& [m, w] : moves) { if (!b.set_move(pos, m, uint16_t(w + 1)) || !b.remove_move(pos, m)) { std::cerr << "book: a listed move cannot be edited\n"; std::exit(1); } }
    return 1;
}

static int fuzz_csv(const std::string& seed, std::mt19937& rng) {
    const fs::path p = write_file("puzzles.csv", mutate(seed, rng, seed.size()));
    db::PuzzleImportStats st;
    std::string err;
    return db::PuzzleSet::import(p.string(), (g_dir / "out.rspz").string(), 1000, st, err) ? 1 : 0;
}

// The two tables of tests/tables.txt
static std::map<std::string, std::string> read_tables() {
    std::map<std::string, std::string> out;
    std::ifstream f("tests/tables.txt");
    const std::string digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::string line; std::getline(f, line);) {
        const size_t gap = line.find(' ');
        if (line.empty() || line[0] == '#' || gap == std::string::npos) continue;
        std::string& bytes = out[line.substr(0, gap)];
        uint32_t bits = 0;
        int n = 0;
        for (char c : line.substr(gap + 1)) {
            const size_t v = digits.find(c);
            if (v == std::string::npos) continue;   // = and the end of the line
            bits = bits << 6 | uint32_t(v);
            if ((n += 6) >= 8) bytes += char(bits >> (n -= 8));
        }
    }
    return out;
}

// One table is damaged (none without rng), the others are whole. Returns how many of the positions get a value.
static int fuzz_table(const std::map<std::string, std::string>& tables, std::mt19937* rng) {
    static const char* const positions[] = {"8/8/8/3k4/8/8/1Q6/K7 w - - 0 1", "8/8/3k4/8/8/5K2/7Q/8 b - - 0 1", "k7/8/8/8/3q4/8/8/7K b - - 0 1",
                                            "8/8/4k3/8/8/2K5/8/7R w - - 0 1", "8/2r5/8/3k4/8/8/8/K7 w - - 0 1"};
    const size_t which = rng ? (*rng)() % tables.size() : tables.size();
    size_t i = 0;
    fs::create_directories(g_dir / "tables");
    for (const auto& [name, bytes] : tables) {
        std::string s = bytes;
        if (i++ == which) {
            s = mutate(s, *rng, 100);
            if ((*rng)() % 4) s.resize(std::max<size_t>(s.size(), 80) / 64 * 64 + 16);   // the size that the loader expects
        }
        write_file(("tables/" + name).c_str(), s);
    }
    Syzygy::global_tb().init((g_dir / "tables").string());
    int known = 0;
    for (const char* fen : positions) {
        Position pos;
        pos.set_fen(fen);
        known += Syzygy::global_tb().probe_wdl(pos) != Syzygy::TB_FAILED;
    }
    Syzygy::global_tb().init("");
    return known;
}

int main(int argc, char** argv) {
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 2000;
    std::mt19937 rng(argc > 2 ? unsigned(std::atoi(argv[2])) : 1);
    const std::string net_path = argc > 3 ? argv[3] : "rsengine.rsnnue";
    Bitboards::init();
    Zobrist::init();
    g_dir = fs::temp_directory_path() / ("rs_fuzz_" + std::to_string(std::random_device{}()));
    fs::create_directories(g_dir);

    std::string csv = "PuzzleId,FEN,Moves,Rating,RatingDeviation,Popularity,NbPlays,Themes,GameUrl,OpeningTags\n";
    for (int i = 0; i < 60; ++i)
        csv += "a" + std::to_string(1000 + i) + ",4kb1r/p2B1ppp/4qn2/4p1B1/4P3/1Q6/PPP2PPP/2KR4 b k - 0 15,f6d7 b3b8 d7b8 d1d8,"
             + std::to_string(800 + 20 * i) + ",75,95,1000,mate short" + (i % 2 ? " opening" : " middlegame") + ",https://lichess.org/787zsVup/black#30,"
             + (i % 3 == 0 ? "" : i % 3 == 1 ? "Italian_Game" : "Italian_Game Italian_Game_Classical_Variation") + "\n";
    const fs::path src = write_file("seed.csv", csv);
    db::PuzzleImportStats st;
    std::string err;
    if (!db::PuzzleSet::import(src.string(), (g_dir / "seed.rspz").string(), 1000, st, err)) { std::cerr << "seed puzzles: " << err << "\n"; return 1; }
    const std::string rspz = read_file(g_dir / "seed.rspz");

    std::string book;
    {
        Position pos;
        pos.set_fen(Position::START_FEN);
        Book::PolyglotBook b;
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        for (Move m : ml) b.set_move(pos, m, uint16_t(m.to_sq()));
        Book::PolyglotBook::save(g_dir / "seed.bin", b.entries());
        book = read_file(g_dir / "seed.bin");
    }
    const std::string net = read_file(net_path);
    if (net.empty()) std::cout << "no net at " << net_path << ": the net loader is left out\n";

    int ok[4] = {}, n[4] = {};
    for (int i = 0; i < rounds; ++i) {
        // the net has 24 MB, so use it only once in 40 rounds
        const int k = !net.empty() && i % 40 == 0 ? 0 : 1 + i % 3;
        ++n[k];
        ok[k] += k == 0 ? fuzz_net(net, rng) : k == 1 ? fuzz_rspz(rspz, rng) : k == 2 ? fuzz_book(book, rng) : fuzz_csv(csv, rng);
    }
    const auto tables = read_tables();
    if (tables.size() != 2) { std::cerr << "tests/tables.txt is missing\n"; return 1; }
    const int whole = fuzz_table(tables, nullptr);
    if (whole != 5) { std::cerr << "tables: " << whole << " values from the whole ones, not 5\n"; return 1; }
    int fewer = 0;
    std::cout.setstate(std::ios::failbit);   // the loader names every damaged file
    for (int i = 0; i < rounds; ++i) fewer += fuzz_table(tables, &rng) < whole;
    std::cout.clear();
    std::cout << "tables: " << rounds << " damaged, " << fewer << " of them gave no value for some position\n";
    const char* name[] = {"net", "puzzle set", "opening book", "puzzle CSV"};
    for (int k = 0; k < 4; ++k) std::cout << name[k] << ": " << n[k] << " files, " << ok[k] << " accepted\n";
    std::error_code ec;
    fs::remove_all(g_dir, ec);
    std::cout << "fuzz (files): no crash\n";
    return 0;
}

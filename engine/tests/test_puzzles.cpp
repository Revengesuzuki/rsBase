// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The puzzle set (src/db/puzzles.cpp): importing the Lichess CSV, the .rspz file, and picking by rating and theme.
// Build and run (from engine\, after `make`):
//   g++ -std=c++20 -O2 -march=native -Isrc tests/test_puzzles.cpp src/*/*.native.o -o test_puzzles -pthread
// (use the objects of your build: *.native.o for a plain `make`, *.x86-64-avx2.o for ARCH=x86-64-avx2)
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/core/position.hpp"
#include "../src/db/puzzles.hpp"
#include "../src/db/glicko2.hpp"
#include "../src/db/pzmine.hpp"
#include "../src/data/zstd_stream.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include <cmath>
#include <cstddef>
#include <cstring>
#include <algorithm>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

namespace fs = std::filesystem;
using namespace rs::db;

int main() {
    rs::Bitboards::init();
    rs::Zobrist::init();
    const fs::path dir = fs::temp_directory_path() / "rs_puzzle_test";
    fs::create_directories(dir);
    const std::string csv = (dir / "lichess_db_puzzle.csv").string(), out = (dir / "Puzzles.rspz").string();
    {
        std::ofstream o(csv, std::ios::binary);
        o << "PuzzleId,FEN,Moves,Rating,RatingDeviation,Popularity,NbPlays,Themes,GameUrl,OpeningTags\r\n";
        // these are fine
        o << "aaaa1,r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3,g8f6 h5f7,700,75,95,5000,mate mateIn1 opening short,https://lichess.org/x,Italian_Game\r\n";
        o << "aaaa2,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,900,75,95,5000,backRankMate mate mateIn1 endgame short,u,\n";
        o << "aaaa3,r3k3/7p/8/1N6/8/8/8/4K3 b - - 0 40,h7h6 b5c7 e8d7 c7a8,1300,75,90,5000,fork advantage endgame short,u,\n";
        o << "aaaa4,rnbqkbnr/ppp1pppp/8/8/3pP3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 3,c2c4 d4c3 b1c3,1600,80,80,900,enPassant opening,u,\n";
        o << "aaaa5,8/P7/8/8/8/8/k7/4K3 b - - 0 50,a2b3 a7a8q,1800,80,80,900,promotion endgame,u,\n";
        // These must be rejected: an illegal move, no kings, too few moves, unpopular, rarely played, an unsettled
        // rating, broken fields.
        o << "bad01,r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3,g8f6 h5f8,700,75,95,5000,mate,u,\n";
        o << "bad02,8/8/8/8/8/8/8/8 w - - 0 1,e2e4 e7e5,1500,75,90,5000,fork,u,\n";
        o << "bad03,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6,900,75,95,5000,mate,u,\n";
        o << "low01,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,900,75,10,5000,mate,u,\n";
        o << "low02,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,900,75,90,12,mate,u,\n";
        o << "low03,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,900,300,90,5000,mate,u,\n";
        o << "bad04,garbage\n";
        o << "bad05,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,abc,75,95,5000,mate,u,\n";
        o << "bad!!,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,900,75,95,5000,mate,u,\n";
    }

    PuzzleImportStats st;
    std::string err;
    uint64_t last_done = 0, last_total = 0;
    bool ok = PuzzleSet::import(csv, out, 1000, st, err, [&](uint64_t d, uint64_t t) { last_done = d; last_total = t; });
    CHECK(ok, "import: " + err);
    CHECK(st.good == 5 && st.kept == 5, "five good puzzles, got " + std::to_string(st.good));
    CHECK(st.bad == 6, "six broken lines, got " + std::to_string(st.bad));
    CHECK(last_total > 0 && last_done == last_total, "progress reaches the end");

    PuzzleSet set;
    CHECK(set.open(out, err), "open: " + err);
    CHECK(set.size() == 5, "5 records");
    int lo, hi;
    set.rating_range(lo, hi);
    CHECK(lo == 700 && hi == 1800, "rating range");

    // the whole set comes out once per cycle, and every FEN and line can be played again
    PuzzleQuery q;
    q.count = 50;
    std::vector<PuzzleItem> items;
    uint64_t next = set.pick(q, items);
    CHECK(items.size() == 5, "all five in one walk");
    std::set<std::string> ids;
    for (const auto& it : items) {
        ids.insert(it.id);
        CHECK(it.plays == (it.id < "aaaa4" ? 5000u : 900u), "times played: " + std::to_string(it.plays));
        rs::Position p;
        bool fen_ok = p.set_fen(it.fen);
        CHECK(fen_ok, "fen readable: " + it.fen);
        std::deque<rs::StateInfo> sts;
        size_t a = 0, played = 0;
        while (a < it.moves.size()) {
            size_t b = it.moves.find(' ', a);
            std::string u = it.moves.substr(a, b == std::string::npos ? std::string::npos : b - a);
            rs::Move m = p.parse_uci_move(u);
            if (m == rs::MOVE_NONE) break;
            sts.emplace_back();
            p.do_move(m, sts.back());
            ++played;
            if (b == std::string::npos) break;
            a = b + 1;
        }
        CHECK(played >= 2 && played == size_t(std::count(it.moves.begin(), it.moves.end(), ' ') + 1), "moves replay: " + it.id + " " + it.moves);
    }
    CHECK(ids.size() == 5, "five different puzzles");
    (void)next;

    // FEN details survive: castling, en passant square, move number
    for (const auto& it : items) {
        if (it.id == "aaaa1") CHECK(it.fen == "r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 0 3", "fen aaaa1: " + it.fen);
        if (it.id == "aaaa5") CHECK(it.moves == "a2b3 a7a8q", "promotion kept: " + it.moves);
        if (it.id == "aaaa3") CHECK(it.themes == "fork,advantage,endgame,short" || it.themes.find("fork") != std::string::npos, "themes: " + it.themes);
    }

    // a range of ratings, and themes (any of them)
    items.clear();
    q.rating_lo = 800; q.rating_hi = 1400;
    set.pick(q, items);
    CHECK(items.size() == 2, "two between 800 and 1400");
    items.clear();
    q.rating_lo = 0; q.rating_hi = 4000; q.themes = {"promotion", "enPassant"};
    set.pick(q, items);
    CHECK(items.size() == 2, "two with promotion or en passant");
    items.clear();
    q.themes = {"noSuchTheme"};
    set.pick(q, items);
    CHECK(items.empty(), "an unknown theme matches nothing");
    items.clear();
    q.themes.clear(); q.min_popularity = 90;
    set.pick(q, items);
    CHECK(items.size() == 3, "three with popularity 90 or more, got " + std::to_string(items.size()));
    for (const auto& it : items) CHECK(it.popularity >= 90, "popularity filter: " + it.id);
    q.min_popularity = -100;

    // the cursor continues the walk, and a new cycle with the same seed repeats the order
    q.themes.clear();
    q.count = 2;
    std::vector<PuzzleItem> a1, a2, a3;
    uint64_t c1 = set.pick(q, a1);
    q.cursor = c1;
    uint64_t c2 = set.pick(q, a2);
    CHECK(a1.size() == 2 && a2.size() == 2 && a1[0].id != a2[0].id && a1[1].id != a2[0].id, "the cursor moves on");
    q.cursor = 0;
    set.pick(q, a3);
    CHECK(a3[0].id == a1[0].id, "same seed, same order");
    q.seed = 99;
    std::vector<PuzzleItem> all1, all2;
    q.count = 5; q.cursor = 0; set.pick(q, all1);
    q.seed = 1; set.pick(q, all2);
    std::string o1, o2;
    for (auto& x : all1) o1 += x.id;
    for (auto& x : all2) o2 += x.id;
    CHECK(o1.size() == o2.size(), "both seeds give all puzzles");
    (void)c2;

    // All themes at once: only aaaa2 and aaaa3 are endgame and short. With a theme that is not in the file nothing
    // matches.
    {
        PuzzleQuery qa; qa.count = 10; qa.themes = {"endgame", "short"}; qa.all_themes = true;
        std::vector<PuzzleItem> v;
        set.pick(qa, v);
        std::set<std::string> got;
        for (auto& x : v) got.insert(x.id);
        CHECK(got == std::set<std::string>({"aaaa2", "aaaa3"}), "all themes: endgame + short");
        qa.themes = {"endgame", "noSuchTheme"};
        v.clear(); set.pick(qa, v);
        CHECK(v.empty(), "all themes with an unknown theme matches nothing");
        qa.all_themes = false;
        v.clear(); set.pick(qa, v);
        CHECK(v.size() == 3, "any theme: the three endgames");
    }

    // puzzles marked as seen are skipped, and the list survives a restart because it is kept in a file
    {
        const std::string seen = (dir / "seen.txt").string();
        std::filesystem::remove(seen);
        CHECK(set.load_seen(seen, err) == 0, "no seen file yet");
        CHECK(set.mark_seen("aaaa1", err) && set.mark_seen("aaaa4", err), "mark two");
        CHECK(!set.mark_seen("zzzzz", err), "an unknown id is refused");
        PuzzleQuery qs; qs.count = 10;
        std::vector<PuzzleItem> v;
        set.pick(qs, v);
        bool none_seen = v.size() == 3;
        for (auto& x : v) if (x.id == "aaaa1" || x.id == "aaaa4") none_seen = false;
        CHECK(none_seen, "seen puzzles are skipped");
        PuzzleSet again;
        CHECK(again.open(out, err) && again.load_seen(seen, err) == 2 && again.seen_count() == 2, "the seen list survives a restart");
        qs.skip_seen = false;
        v.clear(); again.pick(qs, v);
        CHECK(v.size() == 5, "skip_seen off: all five");
    }

    // Openings and the source game. The two columns are found by their names, here behind a column that the real
    // file has at its end. The link is read with "game/" before the id, as in the file of December 2026, and without
    // it. A family matches its variations; a variation matches only itself.
    {
        const std::string csv2 = (dir / "openings.csv").string(), out2 = (dir / "Openings.rspz").string(), old = (dir / "Old.rspz").string();
        {
            std::ofstream o(csv2, std::ios::binary);
            o << "PuzzleId,FEN,Moves,Rating,RatingDeviation,Popularity,NbPlays,Themes,DailyDate,GameUrl,OpeningTags\n";
            o << "op001,r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3,g8f6 h5f7,700,75,95,5000,mate opening,,https://lichess.org/787zsVup/black#6,Italian_Game Italian_Game_Classical_Variation\n";
            o << "op002,r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3,g8f6 h5f7,800,75,95,5000,mate opening,2026-01-05,https://lichess.org/game/F8M8OS71#6,Italian_Game\n";
            o << "op003,rnbqkbnr/ppp1pppp/8/8/3pP3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 3,c2c4 d4c3 b1c3,900,80,80,900,enPassant opening,,https://lichess.org/zzzzzzzz,Caro-Kann_Defense Caro-Kann_Defense_Other_Variations\n";
            o << "op004,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,1000,75,95,5000,mate endgame,,not a link,\n";
            // a tag with a character that no opening has is dropped, the puzzle stays
            o << "op005,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,1100,75,95,5000,mate endgame,,https://lichess.org/short,Bad\tName\n";
            // "Italian_Game" is a family, so it cannot become a variation of something else
            o << "op006,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,1200,75,95,5000,mate endgame,,u,Four_Knights_Game Italian_Game\n";
        }
        PuzzleImportStats so;
        CHECK(PuzzleSet::import(csv2, out2, 1000, so, err) && so.kept == 6, "openings: import: " + err);
        PuzzleSet os;
        CHECK(os.open(out2, err) && os.size() == 6, "openings: open: " + err);
        CHECK(os.openings().size() == 5, "openings: five names, got " + std::to_string(os.openings().size()));
        std::string names;
        for (const auto& op : os.openings()) names += op.name + (op.parent == NO_OPENING ? "" : "<" + os.openings()[op.parent].name) + ";";
        CHECK(names == "Italian_Game;Italian_Game_Classical_Variation<Italian_Game;Caro-Kann_Defense;Caro-Kann_Defense_Other_Variations<Caro-Kann_Defense;Four_Knights_Game;",
              "openings: table: " + names);
        const auto oc = os.opening_counts();
        CHECK(oc.size() == 5 && oc[0] == 2 && oc[1] == 1 && oc[2] == 1 && oc[3] == 1 && oc[4] == 1, "openings: counts, a family includes its variations");

        PuzzleQuery qo; qo.count = 10;
        std::vector<PuzzleItem> v;
        os.pick(qo, v);
        CHECK(v.size() == 6, "openings: no filter gives all six");
        for (const auto& x : v) {
            if (x.id == "op001") CHECK(x.opening == "Italian_Game_Classical_Variation" && x.game == "787zsVup", "openings: op001: " + x.opening + " " + x.game);
            if (x.id == "op002") CHECK(x.opening == "Italian_Game" && x.game == "F8M8OS71", "openings: op002: " + x.opening + " " + x.game);
            if (x.id == "op003") CHECK(x.opening == "Caro-Kann_Defense_Other_Variations" && x.game == "zzzzzzzz", "openings: op003: " + x.opening + " " + x.game);
            if (x.id == "op004" || x.id == "op005") CHECK(x.opening.empty() && x.game.empty(), "openings: " + x.id + " has neither: " + x.opening + " " + x.game);
            if (x.id == "op006") CHECK(x.opening == "Four_Knights_Game", "openings: op006 keeps its family: " + x.opening);
        }
        auto ids_of = [&](const std::string& opening) {
            PuzzleQuery q2; q2.count = 10; q2.opening = opening;
            std::vector<PuzzleItem> w;
            os.pick(q2, w);
            std::set<std::string> got;
            for (const auto& x : w) got.insert(x.id);
            return got;
        };
        CHECK(ids_of("Italian_Game") == std::set<std::string>({"op001", "op002"}), "openings: a family and its variation");
        CHECK(ids_of("Italian_Game_Classical_Variation") == std::set<std::string>({"op001"}), "openings: one variation");
        CHECK(ids_of("Caro-Kann_Defense") == std::set<std::string>({"op003"}), "openings: a name with a hyphen");
        CHECK(ids_of("Sicilian_Defense").empty(), "openings: a name that is not in the file matches nothing");
        {
            PuzzleQuery q3; q3.count = 10; q3.opening = "Italian_Game"; q3.themes = {"enPassant"};
            std::vector<PuzzleItem> w;
            os.pick(q3, w);
            CHECK(w.empty(), "openings: theme and opening must both match");
        }

        // The file: header, then 104 bytes per puzzle. An RSPZ1 file has the same header without the opening table
        // and the first 96 bytes of every record.
        std::string bytes;
        { std::ifstream f(out2, std::ios::binary); bytes.assign(std::istreambuf_iterator<char>(f), {}); }
        const size_t recs_at = bytes.size() - 6 * sizeof(PuzzleRecord);
        CHECK(bytes.compare(0, 5, "RSPZ2") == 0 && bytes.size() > 6 * sizeof(PuzzleRecord), "openings: RSPZ2 with 104-byte records");
        size_t themes_end = 16;
        uint32_t nthemes = 0;
        std::memcpy(&nthemes, bytes.data() + 12, 4);
        for (uint32_t i = 0; i < nthemes; ++i) themes_end += 1 + uint8_t(bytes[themes_end]);
        {
            std::ofstream o(old, std::ios::binary);
            o << "RSPZ1" << std::string(3, '\0');
            o.write(bytes.data() + 8, std::streamsize(themes_end - 8));
            for (int i = 0; i < 6; ++i) o.write(bytes.data() + recs_at + size_t(i) * sizeof(PuzzleRecord), PUZZLE_RECORD_V1);
        }
        PuzzleSet o1;
        CHECK(o1.open(old, err) && o1.size() == 6 && o1.openings().empty(), "RSPZ1: still opens: " + err);
        v.clear();
        o1.pick(qo, v);
        bool same = v.size() == 6;
        for (const auto& x : v) if (!x.opening.empty() || !x.game.empty() || x.fen.empty() || x.moves.empty()) same = false;
        CHECK(same, "RSPZ1: six puzzles without opening and game");
        {
            PuzzleQuery q4; q4.count = 10; q4.opening = "Italian_Game";
            std::vector<PuzzleItem> w;
            o1.pick(q4, w);
            CHECK(w.empty(), "RSPZ1: an opening filter matches nothing");
            q4.opening.clear(); q4.themes = {"enPassant"};
            o1.pick(q4, w);
            CHECK(w.size() == 1 && w[0].id == "op003", "RSPZ1: themes still work");
        }

        // an opening index past the table, and a variation whose family is itself a variation, are refused
        auto broken = [&](size_t at, uint16_t value) {
            std::string b = bytes;
            std::memcpy(b.data() + at, &value, 2);
            const std::string path = (dir / "Broken.rspz").string();
            { std::ofstream o(path, std::ios::binary); o.write(b.data(), std::streamsize(b.size())); }
            PuzzleSet x;
            return !x.open(path, err);
        };
        CHECK(broken(recs_at + offsetof(PuzzleRecord, opening), 5), "damaged: opening index past the table");
        // the table starts after the count; the first entry is Italian_Game (2 + 1 + 12 bytes), the second its variation
        const size_t first_parent = themes_end + 4;
        CHECK(broken(first_parent, 1), "damaged: a family with a variation as its parent");
        CHECK(broken(first_parent + 2 + 1 + 12, 77), "damaged: a parent past the table");
    }

    // Glickman's worked example (1500/200/0.06 against 1400/30 won, 1550/100 lost, 1700/300 lost, tau 0.5) gives
    // 1464.06 / 151.52 / 0.05999. The paper rounds its steps; the exact result is 1464.05.
    {
        const Glicko r = glicko2_update({1500, 200, 0.06}, {{1400, 30, 1}, {1550, 100, 0}, {1700, 300, 0}}, 0.5);
        CHECK(std::abs(r.rating - 1464.06) < 0.05 && std::abs(r.rd - 151.52) < 0.05 && std::abs(r.vol - 0.05999) < 0.00001,
              "glicko2 example: " + std::to_string(r.rating) + " " + std::to_string(r.rd) + " " + std::to_string(r.vol));
        const Glicko w = glicko2_update({1500, 60, 0.06}, {{1500, 80, 1}});
        const Glicko l = glicko2_update({1500, 60, 0.06}, {{1500, 80, 0}});
        CHECK(w.rating > 1500 && l.rating < 1500 && std::abs((w.rating - 1500) - (1500 - l.rating)) < 0.5, "win up, loss down, symmetric");
        CHECK(w.rd >= GLICKO_RD_MIN && glicko2_update({1500, 45, 0.06}, {{1500, 80, 1}}).rd >= GLICKO_RD_MIN, "RD stays at or above 45");
        CHECK(glicko2_update({1500, 499, 0.06}, {}).rd <= GLICKO_RD_MAX, "RD stays at or below 500");
        const Glicko hard = glicko2_update({1500, 100, 0.06}, {{2300, 80, 1}});
        const Glicko easy = glicko2_update({1500, 100, 0.06}, {{900, 80, 1}});
        CHECK(hard.rating - 1500 > 5 * (easy.rating - 1500), "solving a hard puzzle counts far more than an easy one");
    }

    // with more good puzzles than the limit, a sample is kept
    {
        std::ofstream o(csv, std::ios::binary);
        for (int i = 0; i < 3000; ++i)
            o << "p" << i << ",6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8," << (600 + i) << ",75,95,5000,mate,u,\n";
    }
    PuzzleImportStats st2;
    CHECK(PuzzleSet::import(csv, out, 1000, st2, err), "import sample: " + err);
    CHECK(st2.good == 3000 && st2.kept == 1000, "1000 of 3000 kept");
    CHECK(set.open(out, err) && set.size() == 1000, "sample opened");
    set.rating_range(lo, hi);
    CHECK(lo < 900 && hi > 3300, "the sample covers the whole rating range (" + std::to_string(lo) + "-" + std::to_string(hi) + ")");

    // damaged and missing files are refused
    {
        std::fstream f(out, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(0);
        f.write("XXXX", 4);
    }
    CHECK(!set.open(out, err) && !set.is_open(), "bad magic refused");
    fs::resize_file(out, 40);
    CHECK(!set.open(out, err), "truncated file refused");
    CHECK(!set.open((dir / "none.rspz").string(), err), "missing file");
    CHECK(!PuzzleSet::import((dir / "none.csv").string(), out, 1000, st, err), "missing csv");
    if (rs::Data::ZstdLineReader::is_libzstd_available()) {
        // The same file as a .zst with two blocks that are not compressed, then cut off after the first one: a part of
        // the puzzles must not replace the set.
        std::ifstream in(csv, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string zst = (dir / "sample.csv.zst").string(), part = (dir / "part.rspz").string();
        const size_t half = text.size() / 2;
        auto block = [](const std::string& t, bool last) {
            const uint32_t h = uint32_t(t.size()) << 3 | uint32_t(last);
            return std::string{char(h & 255), char(h >> 8 & 255), char(h >> 16 & 255)} + t;
        };
        const std::string head("\x28\xB5\x2F\xFD\x00\x38", 6), one = head + block(text.substr(0, half), false);
        auto write = [&](const std::string& t) { std::ofstream(zst, std::ios::binary) << t; };
        PuzzleImportStats whole, cut;
        write(one + block(text.substr(half), true));
        CHECK(PuzzleSet::import(zst, part, 1000, whole, err) && whole.kept > 1, "a .zst file: " + err);
        fs::remove(part);
        write(one);
        CHECK(!PuzzleSet::import(zst, part, 1000, cut, err) && !fs::exists(part), "a .zst file that was cut off");
    }
    {
        std::ofstream o(csv, std::ios::binary);
        o << "PuzzleId,FEN,Moves,Rating,RatingDeviation,Popularity,NbPlays,Themes,GameUrl,OpeningTags\n";
    }
    CHECK(!PuzzleSet::import(csv, out, 1000, st, err) && err.find("No puzzles") != std::string::npos, "a file without puzzles");
#ifdef __linux__
    {
        // the import writes to "<set>.tmp" first; /dev/full takes no byte, like a full disk
        std::ofstream(csv, std::ios::binary | std::ios::app) << "aaaa2,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,900,75,95,5000,mate short,u,\n";
        std::error_code ec;
        fs::create_symlink("/dev/full", out + ".tmp", ec);
        CHECK(!PuzzleSet::import(csv, out, 1000, st, err) && fs::file_size(out, ec) == 40, "on a full disk the old set stays");
    }
#endif

    // pzmine turns the mate at the end of Morphy's Opera Game into a puzzle that the import accepts (with the
    // built-in net)
    {
        rs::Eval::init();
        (void)rs::NNUE::global_network();
        const std::string pgn = (dir / "opera.pgn").string(), mined = (dir / "mined.csv").string();
        std::ofstream(pgn) << "[Event \"x\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Nf3 d6 3. d4 Bg4 4. dxe5 Bxf3 5. Qxf3 dxe5 6. Bc4 Nf6 7. Qb3 Qe7 8. Nc3 c6 "
                              "9. Bg5 b5 10. Nxb5 cxb5 11. Bxb5+ Nbd7 12. O-O-O Rd8 13. Rxd7 Rxd7 14. Rd1 Qe6 15. Bxd7+ Nxd7 16. Qb8+ Nxb8 17. Rd8# 1-0\n";
        std::ostringstream log;
        MineStats ms;
        CHECK(mine_puzzles(pgn, mined, 5000, log, ms, err) && ms.games == 1 && ms.puzzles >= 1, "pzmine: a puzzle found (" + std::to_string(ms.puzzles) + ")");
        std::ifstream f(mined);
        const std::string all(std::istreambuf_iterator<char>(f), {});
        CHECK(all.find("d1d8") != std::string::npos && all.find("mateIn") != std::string::npos, "pzmine: Rd8 mate: " + all);
        PuzzleImportStats st3;
        CHECK(PuzzleSet::import(mined, out, 1000, st3, err) && st3.kept == ms.puzzles, "pzmine: the import reads every mined puzzle: " + err);
        CHECK(!mine_puzzles((dir / "none.pgn").string(), mined, 5000, log, ms, err), "pzmine: missing PGN");

        // Chess960: from f8 "f8g8" would be a step of the king, so castling is written as "king takes own rook"
        std::ofstream(pgn) << "[Event \"x\"]\n[White \"A\"]\n[Black \"B\"]\n[Variant \"Chess960\"]\n[SetUp \"1\"]\n[FEN \"qnr2k1r/p4ppp/8/8/8/3Q4/PPB2PPP/1N4K1 w h - 0 1\"]\n[Result \"*\"]\n\n"
             "1. Nc3 Nc6 2. Nb1 Nb8 3. Nc3 Nc6 4. Nb1 Nb8 5. Nc3 Nc6 6. Nb1 Nb8 7. a3 O-O 8. Qxh7# *\n";
        MineStats m9;
        CHECK(mine_puzzles(pgn, mined, 20000, log, m9, err) && m9.puzzles == 1, "pzmine: a puzzle in a Chess960 game (" + std::to_string(m9.puzzles) + ")");
        std::ifstream f9(mined);
        const std::string row(std::istreambuf_iterator<char>(f9), {});
        CHECK(row.find(",f8h8 d3h7,") != std::string::npos, "pzmine: castling from f8: " + row);
    }

    fs::remove_all(dir);
    std::cout << "test_puzzles: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

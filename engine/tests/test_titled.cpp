// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Tests for the titled players' database (src/db/titled.cpp): which games the filter keeps, how a game already in the
// database is recognised, and the update through the rsdb commands tdstate and tdupdate.
//
//   test_titled              the tests
//   test_titled <database>   reads a real database twice and reports how many games the second pass would add
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/data/zstd_stream.hpp"
#include "../src/db/rsdb.hpp"
#include "../src/db/titled.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace rs::db;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

static const char* MOVES_A = "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O Be7 6. Re1 b5 7. Bb3 d6 8. c3 O-O 9. h3 Na5 10. Bc2 c5";
static const char* MOVES_B = "1. d4 Nf6 2. c4 e6 3. Nc3 Bb4 4. e3 O-O 5. Bd3 d5 6. Nf3 c5 7. O-O Nc6 8. a3 Bxc3 9. bxc3 dxc4 10. Bxc4 Qc7";
static const char* MOVES_C = "1. c4 e5 2. Nc3 Nf6 3. Nf3 Nc6 4. g3 d5 5. cxd5 Nxd5 6. Bg2 Nb6 7. O-O Be7 8. d3 O-O 9. a3 Be6 10. b4 f6";

struct G {
    std::string white = "Carlsen, Magnus", black = "Caruana, Fabiano", wt = "GM", bt = "GM", result = "1-0";
    std::string date = "2026.12.05", event = "Chapter 1", broadcast = "Test Open 2026", site = "https://lichess.org/broadcast/x/y/z";
    std::string moves = MOVES_A, extra;
};

static std::string pgn(const G& g) {
    std::string s = "[Event \"" + g.event + "\"]\n[Site \"" + g.site + "\"]\n";
    if (!g.date.empty()) s += "[Date \"" + g.date + "\"]\n";
    s += "[White \"" + g.white + "\"]\n[Black \"" + g.black + "\"]\n[Result \"" + g.result + "\"]\n";
    if (!g.wt.empty()) s += "[WhiteTitle \"" + g.wt + "\"]\n";
    if (!g.bt.empty()) s += "[BlackTitle \"" + g.bt + "\"]\n";
    if (!g.broadcast.empty()) s += "[BroadcastName \"" + g.broadcast + "\"]\n";
    s += g.extra + "\n" + g.moves + " " + g.result + "\n\n";
    return s;
}

class Lines : public rs::Data::ILineReader {
public:
    explicit Lines(const std::string& text) : in_(text) {}
    bool next_line(std::string& line) override { if (!std::getline(in_, line)) return false; read_ += line.size() + 1; return true; }
    uint64_t bytes_read() const override { return read_; }
    bool is_open() const override { return true; }
private:
    std::istringstream in_;
    uint64_t read_ = 0;
};

static std::string filter(TitledGames& t, const std::string& text, const std::string& month = "") {
    Lines in(text);
    std::ostringstream out;
    t.add(in, month, out);
    return out.str();
}

static void write(const fs::path& p, const std::string& text) { std::ofstream o(p, std::ios::binary); o << text; }
static std::string read(const fs::path& p) { std::ifstream i(p, std::ios::binary); std::stringstream s; s << i.rdbuf(); return s.str(); }
static size_t count(const std::string& s, const std::string& what) { size_t n = 0; for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n; return n; }

static std::string pe(const std::string& s) {
    std::string e;
    for (unsigned char c : s) { if (std::isalnum(c) || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } }
    return e;
}

static std::string session(const std::string& commands) {
    std::stringstream in(commands + "quit\n"), out;
    rs::db::run(in, out);
    return out.str();
}

// field `at` of the row "<id>\t<type>\t<key>\t..." (type "end" has no key: pass "")
static std::string field(const std::string& out, int id, const std::string& type, const std::string& key, size_t at) {
    std::istringstream ss(out);
    for (std::string line; std::getline(ss, line); ) {
        std::vector<std::string> f;
        std::string cur;
        for (char c : line) { if (c == '\t') { f.push_back(cur); cur.clear(); } else cur += c; }
        f.push_back(cur);
        if (f.size() > at && f[0] == std::to_string(id) && f[1] == type && (key.empty() || (f.size() > 2 && f[2] == key))) return f[at];
    }
    return "?";
}

static int measure(const char* database) {
    using Clock = std::chrono::steady_clock;
    TitledGames t;
    auto t0 = Clock::now();
    if (!t.learn(fs::path(database))) { std::cerr << "cannot read " << database << "\n"; return 1; }
    const double learn_s = std::chrono::duration<double>(Clock::now() - t0).count();
    std::cout << "learn: " << t.learned() << " games in " << learn_s << " s\n";
    // the same file as a source: every game must be found again
    auto rd = rs::Data::open_local_reader(database);
    std::ostringstream out;
    t0 = Clock::now();
    t.add(*rd, "", out);
    const TitledStats& s = t.stats();
    std::cout << "second pass: read " << s.read << ", already there " << s.dup << ", would add " << s.kept << ", left out for other reasons "
              << (s.read - s.dup - s.kept) << " (online " << s.online << ", untitled " << s.untitled << ", short " << s.short_game << ", unreadable " << s.unreadable
              << ") in " << std::chrono::duration<double>(Clock::now() - t0).count() << " s\n";
    return s.kept == 0 ? 0 : 2;
}

int main(int argc, char** argv) {
    rs::Bitboards::init();
    rs::Zobrist::init();
    if (argc > 1) return measure(argv[1]);

    // ---- the filter ----
    {
        TitledGames t;
        G ok;
        const std::string out = filter(t, pgn(ok));
        CHECK(t.stats().kept == 1 && count(out, "[White \"Carlsen, Magnus\"]") == 1, "two GMs at a board: kept");
        CHECK(out.find("[Event \"Test Open 2026\"]") != std::string::npos && out.find("Chapter 1") == std::string::npos, "Event is the name of the tournament");
        CHECK(out.find("BroadcastName") == std::string::npos && out.find("10. Bc2 c5 1-0") != std::string::npos, "fixed headers, moves written again");
        CHECK(t.newest() == "2026.12.05", "the newest date is the game's");

        G g = ok; g.moves = MOVES_B; g.bt = "";
        filter(t, pgn(g));
        CHECK(t.stats().untitled == 1, "a player without a title: left out");
        g = ok; g.moves = MOVES_B; g.bt = "LM";
        filter(t, pgn(g));
        CHECK(t.stats().untitled == 2, "LM is a Lichess title: left out");
        g = ok; g.moves = MOVES_B; g.wt = "WFM"; g.bt = "CM";
        filter(t, pgn(g));
        CHECK(t.stats().kept == 2, "WFM against CM: kept");
        g = ok; g.moves = MOVES_C; g.result = "*";
        filter(t, pgn(g));
        CHECK(t.stats().no_result == 1, "a game in progress: left out");
        g = ok; g.moves = "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6";
        filter(t, pgn(g));
        CHECK(t.stats().short_game == 1, "under 10 moves: left out");
        g = ok; g.moves = MOVES_C; g.extra = "[Variant \"Chess960\"]\n";
        filter(t, pgn(g));
        CHECK(t.stats().variant == 1, "Chess960: left out");
        g = ok; g.moves = MOVES_C; g.site = "https://lichess.org/AbCd1234";
        filter(t, pgn(g));
        g = ok; g.moves = MOVES_C; g.broadcast = "Titled Tuesday 9 December";
        filter(t, pgn(g));
        g = ok; g.moves = MOVES_C; g.white = "MagzyBogues";
        filter(t, pgn(g));
        CHECK(t.stats().online == 3, "a Lichess game, an online series and an account name: left out");
        g = ok; g.moves = MOVES_C; g.broadcast = "TCEC Computer Cup";
        filter(t, pgn(g));
        CHECK(t.stats().engine == 1, "an engine event: left out");
        g = ok; g.moves = "1. e4 e5 2. Ke3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O Be7 6. Re1 b5 7. Bb3 d6 8. c3 O-O 9. h3 Na5 10. Bc2 c5";
        filter(t, pgn(g));
        CHECK(t.stats().unreadable + t.stats().short_game == 2, "an impossible move: left out");
        CHECK(t.stats().kept == 2 && t.stats().read == 12, "nothing else got through");
        g = ok; g.moves = MOVES_C; g.broadcast = "Talbot Memorial";
        filter(t, pgn(g));
        CHECK(t.stats().kept == 3 && t.stats().engine == 1, "a name that ends in \"bot\" is no engine event");
    }
    // dates: day first, UTCDate, the month of the file, and a date in the future
    {
        TitledGames t;
        t.set_latest("2026.12.17");
        G g; g.date = "05.12.2026";
        std::string out = filter(t, pgn(g));
        CHECK(out.find("[Date \"2026.12.05\"]") != std::string::npos, "a day-first date is turned round");
        g = G{}; g.moves = MOVES_B; g.date = "????.??.??"; g.extra = "[UTCDate \"2026.12.07\"]\n";
        out = filter(t, pgn(g));
        CHECK(out.find("[Date \"2026.12.07\"]") != std::string::npos, "UTCDate replaces an unknown date");
        g = G{}; g.moves = MOVES_C; g.date = "";
        out = filter(t, pgn(g), "2026.12");
        CHECK(out.find("[Date \"2026.12.??\"]") != std::string::npos, "the month of the file dates a game without a date");
        g = G{}; g.moves = MOVES_C; g.date = "2031.01.01";
        filter(t, pgn(g));
        CHECK(t.stats().kept == 4 && t.newest() == "2026.12.07", "a date after today does not count as the newest");
    }
    // the same game again: in one run, after learn(), and after the user annotated the file
    {
        TitledGames first;
        G g;
        const std::string once = filter(first, pgn(g) + pgn(g));
        CHECK(first.stats().kept == 1 && first.stats().dup == 1, "the same game twice in one run is written once");

        const fs::path dir = fs::temp_directory_path() / "rs_titled_learn";
        fs::create_directories(dir);
        G other; other.white = "Erdo\xC4\x9Fmu\xC5\x9F, Ya\xC4\x9F\xC4\xB1z Kaan"; other.moves = MOVES_B; other.result = "1/2-1/2";
        TitledGames w;
        write(dir / "db.pgn", filter(w, pgn(g) + pgn(other)));
        TitledGames again;
        CHECK(again.learn(dir / "db.pgn") && again.learned() == 2, "learn reads the two games");
        filter(again, pgn(g) + pgn(other));
        CHECK(again.stats().dup == 2 && again.stats().kept == 0, "both are found in the database");
        G third = g; third.moves = MOVES_C;
        filter(again, pgn(third));
        G swapped = g; std::swap(swapped.white, swapped.black);
        filter(again, pgn(swapped));
        G later = g; later.date = "2026.12.06";
        filter(again, pgn(later));
        CHECK(again.stats().kept == 3, "other moves, other colours or another day make a new game");

        // what a user may have done to the file since: comments, a variation, marks, Windows line ends
        std::string text = read(dir / "db.pgn");
        const size_t at = text.find("2. Nf3");
        text.insert(at, "{ the Spanish\n[%cal Ge2e4] } (2. f4 exf4 $1) ");
        const size_t q = text.find("3. Bb5");
        text.replace(q, 6, "3. Bb5!?");
        std::string crlf;
        for (char c : text) { if (c == '\n') crlf += '\r'; crlf += c; }
        write(dir / "db.pgn", crlf);
        TitledGames annotated;
        annotated.learn(dir / "db.pgn");
        filter(annotated, pgn(g) + pgn(other));
        CHECK(annotated.learned() == 2 && annotated.stats().dup == 2, "an annotated game is still recognised");
        // a comment without its end does not take the games behind it along, as in the game list
        text = read(dir / "db.pgn");
        text.insert(text.find("3. Bb5"), "{ cut off ");
        write(dir / "db.pgn", text);
        TitledGames open_comment;
        open_comment.learn(dir / "db.pgn");
        filter(open_comment, pgn(other));
        CHECK(open_comment.learned() == 2 && open_comment.stats().dup == 1, "a game behind an unclosed comment is recognised");
        TitledGames none;
        CHECK(none.learn(dir / "missing.pgn") && none.learned() == 0, "a database that does not exist yet is empty");
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    // ---- the update through the core ----
    {
        const fs::path dir = fs::temp_directory_path() / "rs_titled_update";
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
        const fs::path db = dir / "Titled_2020-02_2026-11.pgn";
        G nov; nov.date = "2026.11.20";
        G nov2 = nov; nov2.moves = MOVES_B; nov2.result = "0-1";
        { TitledGames w; write(db, filter(w, pgn(nov) + pgn(nov2))); }
        const std::string before = read(db);

        std::string o = session("1 tdstate " + pe(db.string()) + "\n");
        CHECK(field(o, 1, "td", "month", 3) == "2026-11" && field(o, 1, "td", "updated", 3).empty(), "without a state file the month comes from the name");
        o = session("1 tdstate " + pe((dir / "My games.pgn").string()) + "\n");
        CHECK(field(o, 1, "end", "", 2) == "err", "a database without a month in its name cannot be updated");

        // December: one new game, one of November again, one in progress; then a tournament with two more
        G dec; dec.moves = MOVES_C; dec.date = "2026.12.03";
        G live = dec; live.result = "*"; live.white = "Gukesh D";
        write(dir / "dec.pgn", pgn(dec) + pgn(nov) + pgn(live));
        G t1; t1.white = "Abdusattorov, Nodirbek"; t1.date = "2027.01.04"; t1.broadcast = "New Year Open";
        G t2 = t1; t2.moves = MOVES_B; t2.black = "Keymer, Vincent";
        write(dir / "tour.pgn", pgn(t1) + pgn(t2));
        write(dir / "list.txt", "month\t2026-12\t" + (dir / "dec.pgn").string() + "\ntour\tAbCd1234\t2027-01-04\t" + (dir / "tour.pgn").string() + "\n");
        o = session("1 tdupdate " + pe(db.string()) + " " + pe((dir / "list.txt").string()) + " 2027-01-05\n2 tdstate " + pe(db.string()) + "\n3 filecount " + pe(db.string()) + "\n");
        CHECK(field(o, 1, "end", "", 3) == "3" && field(o, 1, "td", "known", 3) == "1" && field(o, 1, "td", "noresult", 3) == "1", "update: 3 added, 1 known, 1 in progress");
        CHECK(field(o, 1, "td", "total", 3) == "5" && field(o, 3, "end", "", 3) == "5", "the database has 5 games, and the core counts 5 in the file");
        CHECK(field(o, 1, "td", "newest", 3) == "2027.01.04", "the newest game added");
        CHECK(field(o, 2, "td", "month", 3) == "2026-12" && field(o, 2, "tour", "AbCd1234", 3) == "2027-01-04" && field(o, 2, "td", "games", 3) == "5", "the state has the month and the tournament");
        const std::string after = read(db);
        CHECK(after.compare(0, before.size(), before) == 0 && after.find("\n\n\n") == std::string::npos, "the old games are untouched and the gaps are single");
        CHECK(!fs::exists(dir / (db.filename().string() + ".rsdb-append")) && !fs::exists(dir / (db.filename().string() + ".rsupdate-tmp")), "nothing is left beside the database");

        // the same sources again add nothing; the file does not change
        o = session("1 tdupdate " + pe(db.string()) + " " + pe((dir / "list.txt").string()) + " 2027-01-06\n");
        CHECK(field(o, 1, "end", "", 3) == "0" && field(o, 1, "td", "known", 3) == "4" && read(db) == after, "a second run with the same files adds nothing");

        // games were deleted in the app: only the number changes
        o = session("1 tdcount " + pe(db.string()) + " 3\n2 tdstate " + pe(db.string()) + "\n");
        CHECK(field(o, 1, "end", "", 2) == "ok" && field(o, 2, "td", "games", 3) == "3" && field(o, 2, "td", "month", 3) == "2026-12" && field(o, 2, "tour", "AbCd1234", 3) == "2027-01-04", "the number of games after a deletion; month and tournaments stay");

        // the file of January arrives: the tournament of 4 January is covered by it and leaves the state
        G jan; jan.white = "Firouzja, Alireza"; jan.moves = MOVES_C; jan.date = "2027.01.20";
        write(dir / "jan.pgn", pgn(t1) + pgn(t2) + pgn(jan));
        write(dir / "list.txt", "month\t2027-01\t" + (dir / "jan.pgn").string() + "\n");
        o = session("1 tdupdate " + pe(db.string()) + " " + pe((dir / "list.txt").string()) + " 2027-02-03\n2 tdstate " + pe(db.string()) + "\n");
        CHECK(field(o, 1, "end", "", 3) == "1" && field(o, 2, "td", "month", 3) == "2027-01" && field(o, 2, "tour", "AbCd1234", 3) == "?", "the monthly file replaces the tournament in the state");

        // an update that died while it appended: the note is there, the file is longer than the note says
        {
            const std::string good = read(db);
            write(dir / (db.filename().string() + ".rsdb-append"), "rsbase-append " + std::to_string(good.size()) + "\n");
            std::ofstream app(db, std::ios::binary | std::ios::app);
            app << "[Event \"half";
        }
        G feb; feb.white = "Praggnanandhaa R"; feb.date = "2027.02.01";
        write(dir / "feb.pgn", pgn(feb));
        write(dir / "list.txt", "tour\tZzZz9999\t2027-02-01\t" + (dir / "feb.pgn").string() + "\n");
        o = session("1 tdupdate " + pe(db.string()) + " " + pe((dir / "list.txt").string()) + " 2027-02-03\n2 filecount " + pe(db.string()) + "\n");
        CHECK(field(o, 1, "end", "", 3) == "1" && field(o, 2, "end", "", 3) == "7" && read(db).find("half") == std::string::npos, "what a broken append left is cut off first");

        // a source that is missing stops the update before anything is written
        const std::string kept = read(db);
        write(dir / "list.txt", "month\t2027-02\t" + (dir / "nowhere.pgn").string() + "\n");
        o = session("1 tdupdate " + pe(db.string()) + " " + pe((dir / "list.txt").string()) + " 2027-03-03\n2 tdstate " + pe(db.string()) + "\n");
        CHECK(field(o, 1, "end", "", 2) == "err" && read(db) == kept && field(o, 2, "td", "month", 3) == "2027-01", "a missing file: error, database and state unchanged");

        // the games are in but the state cannot be written: the update has worked, and the next one finds its games there
        {
            const fs::path blocked = dir / (db.filename().string() + ".rsupdate-new");
            fs::create_directories(blocked / "x");
            G mar; mar.white = "Erigaisi Arjun"; mar.moves = MOVES_B; mar.date = "2027.02.11";
            write(dir / "mar.pgn", pgn(mar));
            write(dir / "list.txt", "tour\tYyYy1111\t2027-02-11\t" + (dir / "mar.pgn").string() + "\n");
            const std::string run = "1 tdupdate " + pe(db.string()) + " " + pe((dir / "list.txt").string()) + " 2027-03-03\n2 tdstate " + pe(db.string()) + "\n";
            o = session(run);
            CHECK(field(o, 1, "end", "", 2) == "ok" && field(o, 1, "end", "", 3) == "1" && read(db).compare(0, kept.size(), kept) == 0 && read(db).size() > kept.size(), "the state cannot be written: the games are added and the update says so");
            fs::remove_all(blocked, ec);
            o = session(run);
            CHECK(field(o, 1, "end", "", 3) == "0" && field(o, 1, "td", "known", 3) == "1" && field(o, 2, "tour", "YyYy1111", 3) == "2027-02-11", "the next update finds the game and writes the state");
        }
        const std::string with_mar = read(db);

        // the database is open with unsaved changes: the update waits for the save
        write(dir / "list.txt", "tour\tQqQq0000\t2027-02-02\t" + (dir / "feb.pgn").string() + "\n");
        o = session("1 open " + pe(db.string()) + "\n2 delete 0\n3 tdupdate " + pe(db.string()) + " " + pe((dir / "list.txt").string()) + " 2027-02-03\n");
        CHECK(field(o, 3, "end", "", 2) == "err" && read(db) == with_mar, "unsaved changes in the open database: refused");
        fs::remove_all(dir, ec);
    }

    std::cout << "titled tests: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

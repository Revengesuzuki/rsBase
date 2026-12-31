// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Tests for rsdb, the database core: write a small PGN file and drive the protocol through string streams.
#include "../src/core/bitboard.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/rsdb.hpp"
#include "../src/db/timecontrol.hpp"
#include <array>
#include <atomic>
#include <deque>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <chrono>
#include <vector>

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

// Collects the rows and the final line of one request from the output
struct Reply { std::vector<std::vector<std::string>> rows; std::vector<std::string> end; };
static std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> f; std::string cur;
    for (char c : s) { if (c == '\t') { f.push_back(cur); cur.clear(); } else cur += c; }
    f.push_back(cur); return f;
}
static Reply reply_of(const std::string& out, int id) {
    Reply r; std::istringstream ss(out); std::string line;
    while (std::getline(ss, line)) {
        auto f = split(line);
        if (f.size() < 2 || f[0] != std::to_string(id)) continue;
        if (f[1] == "end") r.end = f; else r.rows.push_back(f);
    }
    return r;
}

int main() {
    rs::Bitboards::init();
    rs::Zobrist::init();
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rsdb_test";
    fs::create_directories(dir);
    const std::string pgn = (dir / "t.pgn").string();
    {
        std::ofstream o(pgn, std::ios::binary);
        o << "[Event \"Dortmund\"]\n[White \"Anand\"]\n[Black \"Kramnik\"]\n[Result \"1-0\"]\n[Date \"2001.07.10\"]\n[WhiteElo \"2790\"]\n\n"
             "1. e4 c5 2. Nf3 d6 { comment\n[%clk 0:01:00] } 3. d4 (3. Bb5+ Bd7) cxd4 4. Nxd4 Nf6 5. Nc3 a6 1-0\n\n"
             "[Event \"Dortmund\"]\n[White \"Kramnik\"]\n[Black \"Topalov\"]\n[Result \"1/2-1/2\"]\n\n1. d4 Nf6 2. c4 e6 3. Nc3 Bb4 1/2-1/2\n\n"
             "[Event \"Linares\"]\n[White \"Erdo\xC4\x9Fmu\xC5\x9F\"]\n[Black \"Anand\"]\n[Result \"0-1\"]\n\n1. e4 c5 2. Nf3 Nc6 3. d4 cxd4 0-1\n\n"
             "[Event \"Dortmund\"]\n[White \"Anand\"]\n[Black \"Kramnik\"]\n[Result \"1-0\"]\n[Date \"2001.07.10\"]\n\n1. e4 c5 2. Nf3 d6 3. d4 cxd4 4. Nxd4 Nf6 5. Nc3 a6 1-0\n\n"
             "[Event \"Broken\"]\n[White \"\xC5\x81ukasz\"]\n[Black \"X\"]\n[Result \"*\"]\n\n1. e4 ; line comment { never closed\n*\n\n"
             "[Event \"After\"]\n[White \"Y\"]\n[Black \"Z\"]\n[Result \"*\"]\n\n1. d4 { unclosed comment\n\n"
             "[Event \"EnSon\"]\n[White \"W\"]\n[Black \"V\"]\n[Result \"*\"]\n\n1. c4 *\n";
    }
    const std::string enc = [&] { std::string e; for (unsigned char c : pgn) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; }();
    const std::string sicilian = "rnbqkbnr/pp2pppp/3p4/8/3pP3/5N2/PPP2PPP/RNBQKB1R w KQkq - 0 4";

    // Round 1: opening and querying. The tree is built in the background, so it is tested in a later round.
    std::stringstream in1, out1;
    in1 << "1 open " << enc << "\n12 filter white=%C5%82UKASZ\n13 export " << enc << "\n2 filter q=anand\n3 filter white=ERDO%C4%9EMU%C5%9E\n4 filter pos=" << "rnbqkbnr%2Fpp2pppp%2F3p4%2F8%2F3pP3%2F5N2%2FPPP2PPP%2FRNBQKB1R%20w%20KQkq%20-%200%204"
        << "\n5 rows 0 10\n6 filter\n7 players n 10\n8 events n 10\n9 event Dortmund\n10 dups count\n11 game 0\n14 report anand\nquit\n";
    rs::db::run(in1, out1);
    const std::string o1 = out1.str();
    CHECK(reply_of(o1, 1).end.size() > 3 && reply_of(o1, 1).end[3] == "7", "open: 7 games (unclosed comments did not merge games)");
    CHECK(reply_of(o1, 2).end[3] == "3", "quick search: anand");
    CHECK(reply_of(o1, 3).end[3] == "1", "upper-case search with Turkish letters");
    CHECK(reply_of(o1, 4).end[3] == "2", "position search (after 3. d4 cxd4)");
    auto rows = reply_of(o1, 5).rows;
    CHECK(rows.size() == 2 && rows[0][13] == "6", "position row reports ply 6");
    CHECK(reply_of(o1, 6).end[3] == "7", "filter cleared");
    CHECK(reply_of(o1, 12).end[3] == "1", "Polish Ł case folding (found with łukasz)");
    {
        Reply rp = reply_of(o1, 14);
        int games = 0, wins = 0, ecos = 0;
        for (auto& r : rp.rows) {
            if (r.size() > 5 && r[1] == "tot") { games += std::stoi(r[3]); wins += std::stoi(r[4]); }
            if (r.size() > 3 && r[1] == "eco") ++ecos;
        }
        CHECK(games == 3, "report: Anand has 3 games");
        CHECK(rp.end.size() > 3 && rp.end[3].find("Anand") != std::string::npos, "report: player name");
        CHECK(ecos >= 1 && wins >= 1, "report: openings and results");
        int years = 0, evs = 0; std::string y2001;
        for (auto& r : rp.rows) {
            if (r.size() > 7 && r[1] == "year") { ++years; if (r[2] == "2001") y2001 = r[3] + "/" + r[4] + "/" + r[5] + "/" + r[6]; }
            if (r.size() > 7 && r[1] == "event") ++evs;
        }
        CHECK(y2001 == "2/4/2790/2790", "report: 2001 = 2 games, 2 points, peak and last Elo 2790 [" + y2001 + "]");
        CHECK(years == 1 && evs == 2, "report: one dated year, two tournaments [" + std::to_string(years) + " " + std::to_string(evs) + "]");
    }
    CHECK(reply_of(o1, 13).end[2] == "err", "export over the source file is refused");
    auto pl = reply_of(o1, 7).rows;
    CHECK(!pl.empty() && pl[0][2] == "Anand" && pl[0][3] == "3", "player index: Anand, 3 games");
    CHECK(reply_of(o1, 8).rows.size() == 5, "five tournaments");
    CHECK(reply_of(o1, 9).rows.size() == 3, "Dortmund: 3 games");
    CHECK(reply_of(o1, 10).end[3] == "1", "one duplicate game");
    bool has_comment = false;
    for (auto& r : reply_of(o1, 11).rows) if (r.size() > 2 && r[2].find("[%clk") != std::string::npos) has_comment = true;
    CHECK(has_comment, "[%clk inside a multi-line comment did not split the game");

    // Cyrillic capitals are folded as well: Карпов, карпов and КАРПОВ find the same games
    {
        const fs::path ru = dir / "ru.pgn";
        std::ofstream(ru, std::ios::binary) << "[Event \"Матч\"]\n[White \"Карпов, Анатолий\"]\n[Black \"Ёлкин, Иван\"]\n[Result \"1-0\"]\n\n"
                                               "1. e4 {Хороший ход} e5 1-0\n";
        std::stringstream in, out;
        in << "1 open " << ru.string() << "\n2 filter q=карпов\n3 filter q=КАРПОВ\n4 filter black=ёлкин\n5 filter text=хороший\n6 filter q=каспаров\nquit\n";
        rs::db::run(in, out);
        for (int k : {2, 3, 4, 5}) CHECK(reply_of(out.str(), k).end[3] == "1", "Cyrillic search " + std::to_string(k));
        CHECK(reply_of(out.str(), 6).end[3] == "0", "another Cyrillic name");
    }

    // The same moves in other notations are one line of the dossier and one game; a day that is known counts as later
    // than a year alone; and "1. ... e5" is one move for the place of a comment
    {
        const fs::path f = dir / "notation.pgn";
        std::ofstream o(f, std::ios::binary);
        auto game = [&](const char* date, const char* elo, const char* more, const char* moves) {
            o << "[White \"X\"]\n[Black \"Y\"]\n[Date \"" << date << "\"]\n[WhiteElo \"" << elo << "\"]\n" << more << "[Result \"1-0\"]\n\n" << moves << " 1-0\n\n";
        };
        game("2020.05.01", "2500", "", "1. d4 e6 2. c4 Bb4+ 3. Nc3");
        game("2020.??.??", "2300", "", "1. d4 e6 2. c4 Bb4 3. Nd2");
        game("2020.04.01", "2400", "", "1. d2-d4 1. ... e7-e6 2. c2-c4 2. \u2026 Bf8-b4 3. Nf3 {word}");
        const char* fen = "[SetUp \"1\"]\n[FEN \"6k1/8/8/8/8/8/8/K6R w - - 0 1\"]\n";
        o << "[White \"Doe, J.\"]\n[Black \"Y\"]\n\n1. e4 *\n\n[White \"Doe,J\"]\n[Black \"Y\"]\n\n1. e4 *\n\n";
        game("2020.01.01", "", fen, "1. Rh8+ Kxh8");
        game("2020.01.01", "", fen, "1. Rh8 Kxh8");
        o.close();
        std::stringstream in, out;
        in << "1 open " << f.string() << "\n2 report X\n3 prep b X\n4 dups count\n5 filter text=word\n6 rows 0 5\n"
              "7 filter\n8 openrep rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR%20b%20KQkq%20-%200%201\n"
              "9 openrep rnbqkbnr/pppppppp/8/8/3P4/8/PPP1PPPP/RNBQKBNR%20b%20KQkq%20-%200%201\nquit\n";
        rs::db::run(in, out);
        const auto o8 = reply_of(out.str(), 8), o9 = reply_of(out.str(), 9);
        for (const auto& r : o8.rows) if (r[1] == "pl" && r[2] == "w") CHECK(r[4] == "2", "two spellings, one player in the report: " + r[3] + ' ' + r[4]);
        std::string recent;
        for (const auto& r : o9.rows) if (r[1] == "gm") recent += r[9] + ' ';
        CHECK(recent == "2020.05.01 2020.04.01 2020.??.?? ", "games of the report: " + recent);
        std::vector<std::vector<std::string>> lines;
        const auto o2 = reply_of(out.str(), 2);
        for (const auto& r : o2.rows) {
            if (r[1] == "line") lines.push_back(r);
            if (r[1] == "year") CHECK(r[6] == "2500", "last rating of the year: " + r[6]);
        }
        CHECK(lines.size() == 1 && lines[0][3] == "d4 e6 c4 Bb4+" && lines[0][4] == "3", "one line in three notations");
        CHECK(reply_of(out.str(), 3).end[10] == "2500", "rating in the preparation: " + reply_of(out.str(), 3).end[10]);
        CHECK(reply_of(out.str(), 4).end[3] == "1", "a duplicate that differs in the sign of check");
        CHECK(reply_of(out.str(), 6).rows.at(0).at(13) == "5", "the comment after 3. Nf3: " + reply_of(out.str(), 6).rows.at(0).at(13));
    }

    // A part of a name counts as a whole word in every alphabet: "Иванов" is not "Иванова", "Ko" not "Košťál"
    {
        const fs::path f = dir / "words.pgn";
        std::ofstream o(f, std::ios::binary);
        for (const char* white : {"Иванова, Анна", "Иванова, Анна", "Иванов, Пётр", "Košťál, Jan", "Košťál, Jan", "Ko, Ann", "O’Kelly, Al"})
            o << "[White \"" << white << "\"]\n[Black \"?\"]\n[Result \"1-0\"]\n\n1. e4$1 e5 2. Nf3 1-0\n\n";
        o.close();
        std::stringstream in, out;
        in << "1 open " << f.string() << "\n2 report Иванов\n3 report ko\n4 report kelly\n5 report ivan\n6 filter nag=1\n7 filter moves1=2\nquit\n";
        rs::db::run(in, out);
        const char* want[] = {"Иванов, Пётр", "Ko, Ann", "O’Kelly, Al", ""};
        for (int k = 2; k < 6; ++k) CHECK(reply_of(out.str(), k).end[3] == want[k - 2], "whole words in names " + std::to_string(k) + " [" + reply_of(out.str(), k).end[3] + "]");
        // a sign right behind its move, without a space
        CHECK(reply_of(out.str(), 6).end[3] == "7", "$1 behind the move is found");
        CHECK(reply_of(out.str(), 7).end[3] == "7", "the moves before and behind $1 are read");
    }

    // Games are not copied to the end of a UTF-16 file: their UTF-8 text would be unreadable there
    {
        const fs::path wide = dir / "wide.pgn";
        const std::string before("\xFF\xFE[\0E\0", 6);
        std::ofstream(wide, std::ios::binary) << before;
        std::stringstream in, out;
        in << "1 open " << (dir / "ru.pgn").string() << "\n2 append " << wide.string() << " 0\nquit\n";
        rs::db::run(in, out);
        CHECK(reply_of(out.str(), 2).end[2] == "err", "a UTF-16 file takes no games");
        std::ifstream f(wide, std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(f), {}) == before, "and is not changed");
    }

    // An old PGN file in a Windows code page: names, searches, comments, a new spelling and the file as UTF-8
    {
        const fs::path tr = dir / "tr1254.pgn", copy = dir / "tr_utf8.pgn", out_file = dir / "tr_saved.pgn";
        // Yılmaz, Barış - Şanal, Vahap in windows-1254, and one game that was added in UTF-8
        std::ofstream(tr, std::ios::binary) << "[White \"Y\xFDlmaz, Bar\xFD\xFE\"]\n[Black \"\xDE" "anal, Vahap\"]\n[Result \"1-0\"]\n\n1. e4 {g\xFC\xE7l\xFC \x96 iyi} e5 1-0\n\n"
                                               "[White \"\xC3\x87\x61\xC4\x9F\xC4\xB1l\"]\n[Black \"?\"]\n[Result \"0-1\"]\n\n1. d4 d5 0-1\n";
        std::stringstream in, out;
        in << "1 open " << tr.string() << "\n2 report yılmaz\n3 report şanal\n4 report çağıl\n5 game 0\n6 utf8 " << tr.string() << ' ' << copy.string()
           << "\n7 rename Şanal,%20V. Şanal,%20Vahap\n8 save " << out_file.string() << "\n9 utf8 " << copy.string() << ' ' << (dir / "again.pgn").string() << "\nquit\n";
        rs::db::run(in, out);
        CHECK(reply_of(out.str(), 2).end[3] == "Yılmaz, Barış", "Turkish name [" + reply_of(out.str(), 2).end[3] + "]");
        CHECK(reply_of(out.str(), 3).end[3] == "Şanal, Vahap", "Turkish capital [" + reply_of(out.str(), 3).end[3] + "]");
        CHECK(reply_of(out.str(), 4).end[3] == "Çağıl", "UTF-8 beside it [" + reply_of(out.str(), 4).end[3] + "]");
        CHECK(out.str().find("güçlü – iyi") != std::string::npos, "the comment of the game");
        CHECK(reply_of(out.str(), 6).end[3] == "windows-1254", "the code page is named");
        CHECK(reply_of(out.str(), 7).end[3] == "1", "a name in the code page gets a new spelling");
        CHECK(reply_of(out.str(), 9).end[3] == "utf-8", "the copy is UTF-8");
        const auto text = [](const fs::path& p) { std::ifstream f(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {}); };
        CHECK(text(copy).find("Yılmaz, Barış") != std::string::npos && text(copy).find("Çağıl") != std::string::npos && text(copy) == text(dir / "again.pgn"), "the file as UTF-8");
        CHECK(text(out_file).find("Şanal, V.") != std::string::npos, "the new spelling is saved");
    }

    // Preparation finds a weak spot that the games reach after different numbers of moves
    {
        const fs::path roads = dir / "roads.pgn";
        {
            std::ofstream f(roads, std::ios::binary);
            auto game = [&](const std::string& moves, const char* result) {
                f << "[White \"Me\"]\n[Black \"Opp\"]\n[Result \"" << result << "\"]\n\n" << moves << ' ' << result << "\n\n";
            };
            for (int i = 0; i < 5; ++i) game("1. Nf3 Nf6 2. g3", "0-1");
            for (const char* w : {"Nc3", "Na3"}) for (const char* b : {"Nc6", "Na6"})
                game(std::string("1. ") + w + " Nf6 2. Nb1 " + b + " 3. Nf3 Nb8 4. a4", "1-0");
            game("1. Nf3 Nc6 2. Nc3 Nf6 3. Nb1 Nb8 4. a4", "1-0");
        }
        std::stringstream in, out;
        in << "1 open " << roads.string() << "\n2 prep w Opp\nquit\n";
        rs::db::run(in, out);
        const std::string o = out.str();
        const size_t at = o.find("\tweak\t");
        CHECK(at != std::string::npos && o.find("\tg1f3 g8f6 a2a4\t5\t0\t0\t5\t", at) != std::string::npos, "weak spot over several move orders");
    }

    // Round 2: adding a game and saving
    std::stringstream in2, out2;
    in2 << "1 open " << enc << "\n";
    // A ping first. run() handles commands one after another; only the tree has its own thread.
    in2 << "2 ping\n";
    std::string fen_enc = "rnbqkbnr%2Fpppppppp%2F8%2F8%2F8%2F8%2FPPPPPPPP%2FRNBQKBNR%20w%20KQkq%20-%200%201";
    in2 << "3 putchunk %5BEvent%20%22New%22%5D%0A%5BWhite%20%22Tester%22%5D%0A%0A1.%20e4%20e5%20*%0A\n4 putend -1\n5 filter q=tester\n";
    const std::string out_pgn = (dir / "out.pgn").string();
    in2 << "6 save " << (dir / "out.pgn").string() << "\n7 filter\nquit\n";
    rs::db::run(in2, out2);
    const std::string o2 = out2.str();
    CHECK(reply_of(o2, 4).end[2] == "ok", "game added");
    CHECK(reply_of(o2, 5).end[3] == "1", "the added game is found by search");
    CHECK(reply_of(o2, 6).end[2] == "ok" && reply_of(o2, 6).end[3] == "8", "saved 8 games");
    CHECK(reply_of(o2, 7).end[3] == "8", "the saved file was reopened");

    // Round 3: the opening tree; waittree waits until it is ready
    std::stringstream in3, out3;
    in3 << "1 open " << enc << "\n2 waittree 20000\n3 tree " << fen_enc
        << "\n4 theory test%20games - - " << fen_enc << " e2e4 e7e5"
        << "\n5 theory test%20games - - " << fen_enc << " e2e4 c7c5 g1f3 b8c6 f1b5"
        << "\n6 theory test%20games - - " << fen_enc << " e2e4 c7c5"
        << "\n7 theory test%20games - - " << fen_enc << " e2e4 e2e4"
        << "\n8 theory test%20games Anand Kramnik " << fen_enc << " e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6 b1c3 a7a6 c1e3"
        << "\n9 theory test%20games - - " << fen_enc << " e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6 b1c3 a7a6 c1e3\nquit\n";
    rs::db::run(in3, out3);
    auto t = reply_of(out3.str(), 3);
    const bool tree_ok = !t.end.empty() && t.end[2] == "ok";
    if (tree_ok) {
        CHECK(t.rows.size() == 3, "three moves from the start (e4, d4, c4)");
        CHECK(t.rows[0][2] == "e2e4" && t.rows[0][4] == "4", "e4 in four games");
    }
    CHECK(tree_ok, "opening tree became ready");
    if (tree_ok) {
        auto t4 = reply_of(out3.str(), 4);
        CHECK(t4.end.size() > 5 && t4.end[3] == "2" && t4.end[4] == "novelty", "theory: 1...e5 is new at ply 2");
        CHECK(t4.end.size() > 5 && t4.end[5].find("1...e5 is a new move") != std::string::npos && t4.end[5].find("1...c5 (3 games)") != std::string::npos,
              "theory: sentence names the move and the database move");
        CHECK(!t4.rows.empty() && t4.rows[0][1] == "th" && t4.rows[0][3] == "4", "theory: 1.e4 in four games");
        auto t5 = reply_of(out3.str(), 5);
        CHECK(t5.end.size() > 4 && t5.end[3] == "5", "theory: 3.Bb5 is the novelty after 2...Nc6");
        bool alt_d4 = false;
        for (auto& r : t5.rows) if (r.size() > 4 && r[1] == "alt" && r[3] == "d4" && r[4] == "1") alt_d4 = true;
        CHECK(alt_d4, "theory: the database move 3.d4 is listed");
        auto t6 = reply_of(out3.str(), 6);
        CHECK(t6.end.size() > 4 && t6.end[3] == "-1" && t6.end[4] == "end", "theory: a game inside the known moves");
        CHECK(reply_of(out3.str(), 7).end[2] == "err", "theory: an illegal move is rejected");
        auto t8 = reply_of(out3.str(), 8);
        CHECK(t8.end.size() > 4 && t8.end[3] == "4" && t8.end[4] == "novelty",
              "theory: the game's own two copies are not counted, so 2...d6 is the novelty");
        auto t9 = reply_of(out3.str(), 9);
        CHECK(t9.end.size() > 4 && t9.end[3] == "11", "theory: without the player names 6.Be3 is the novelty");
    }
    // games with the same names and moves from different positions are not duplicates (a set of mates in one)
    {
        const std::string mates = (dir / "mates.pgn").string();
        std::ofstream f(mates, std::ios::binary);
        for (const char* fen : {"6k1/5ppp/8/8/8/8/8/K2R4 w - - 0 1", "7k/6pp/8/8/8/8/8/K2R4 w - - 0 1", "7k/6pp/8/8/8/8/8/K2R4 w - - 3 9"})
            f << "[Event \"Mates\"]\n[White \"?\"]\n[Black \"?\"]\n[Result \"1-0\"]\n[SetUp \"1\"]\n[FEN \"" << fen << "\"]\n\n1. Rd8# 1-0\n\n";
        f.close();
        std::stringstream in, out;
        in << "1 open " << mates << "\n2 dups count\n3 waittree 20000\n4 dups count\nquit\n";
        rs::db::run(in, out);
        for (int i : {2, 4}) { const auto e = reply_of(out.str(), i).end; CHECK(e.size() > 3 && e[3] == "1", "one duplicate among three exercises"); }
    }
    // a game that repeats a position counts once in the opening tree, and not at all in the theory of itself
    {
        const std::string rep = (dir / "rep.pgn").string();
        std::ofstream(rep, std::ios::binary) <<
            "[Event \"A\"]\n[White \"Ann\"]\n[Black \"Bob\"]\n[Result \"1/2-1/2\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Ng1 Nb8 4. Nf3 Nc6 5. Ng1 Nb8 6. Nc3 1/2-1/2\n\n"
            "[Event \"B\"]\n[White \"Cid\"]\n[Black \"Dan\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Nf3 1-0\n";
        std::stringstream in, out;
        in << "1 open " << rep << "\n2 waittree 20000\n3 tree rnbqkbnr%2Fpppp1ppp%2F8%2F4p3%2F4P3%2F8%2FPPPP1PPP%2FRNBQKBNR%20w%20KQkq%20-%200%202"
           << "\n4 theory test Ann Bob " << fen_enc << " e2e4 e7e5 g1f3 b8c6 f3g1 c6b8 g1f3 b8c6 f3g1 c6b8 b1c3\nquit\n";
        rs::db::run(in, out);
        const auto t = reply_of(out.str(), 3), th = reply_of(out.str(), 4);
        CHECK(t.rows.size() == 2 && t.rows[0][3] == "Nf3" && t.rows[0][4] == "2" && t.rows[0][5] == "1" && t.rows[0][6] == "1",
              "tree: 2.Nf3 in two games, although one of them played it twice");
        CHECK(th.end.size() > 4 && th.end[3] == "4" && th.end[4] == "novelty", "theory: a repetition does not make the game's own moves known");
    }
    // Round 4: a database in memory (opentext), searches for material and pawn structure, dump
    {
        const std::string mem =
            "[Event \"A\"]\n[White \"a\"]\n[Black \"b\"]\n[Result \"*\"]\n\n1. e4 e5 2. d4 exd4 3. Qxd4 Qf6 4. Qxf6 Nxf6 *\n\n"
            "[Event \"B\"]\n[White \"c\"]\n[Black \"d\"]\n[Result \"*\"]\n\n1. d4 d5 2. c4 e6 3. Nc3 Nf6 4. cxd5 exd5 *\n\n"
            "[Event \"C\"]\n[White \"e\"]\n[Black \"f\"]\n[Result \"*\"]\n\n1. e4 d5 2. exd5 Qxd5 3. Qh5 Qxh5 *\n";
        auto pct = [](const std::string& t) {
            std::string e;
            for (unsigned char c : t) { if (std::isalnum(c)) e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } }
            return e;
        };
        std::stringstream in4, out4;
        in4 << "1 putchunk " << pct(mem) << "\n2 opentext\n"
            << "3 filter mat=" << pct("0,,,,,0,,,,") << "\n4 rows 0 10\n"
            << "5 filter mat=" << pct("0,,,,,0,,,,") << " hold=2\n"
            << "6 filter mat=" << pct("1,,,,,0,,,,") << "\n"
            << "7 filter mat=" << pct("1,,,,,0,,,,") << " rev=1\n8 rows 0 10\n"
            << "9 filter pawns=" << pct("8/4x3/4x3/3px3/3P4/8/8/8") << "\n10 rows 0 10\n"
            << "11 filter pawns=" << pct("8/pppppppp/8/8/8/8/PPPPPPPP/8") << " pexact=1\n"
            << "12 filter pawns=" << pct("8/8/8/8/8/8/8/P7") << "\n"
            << "13 filter mat=" << pct("1,2") << "\n"
            << "14 dump\n15 filter q=e\n"
            << "17 filter pcs=" << pct("8/8/5n2/8/8/2N5/8/8") << "\n18 rows 0 10\n"
            << "19 filter pcs=" << pct("8/8/8/8/3Q4/8/8/8") << "\n"
            << "20 filter pcs=" << pct("8/8/8/8/3Q4/8/8/8") << " rev=1\n21 rows 0 10\n"
            << "22 filter pcs=" << pct("8/8/8/8/8/8/8/3o4") << "\n"
            << "23 filter pcs=" << pct("8/8/8/8/8/8/8/6o1") << "\n"
            << "24 filter pcs=" << pct("8/8/5n2/3p4/3P4/2N5/8/8") << "\n25 rows 0 10\n"
            << "26 filter pcs=" << pct("8/8/8/8/8/8/8/P7") << "\n"
            << "27 filter pcs=" << pct("K7/8/8/8/8/8/8/7K") << "\n"
            << "28 filter pcs=" << pct("8/8/8/8/8/8/8/7Z") << "\n"
            << "29 filter pawns=" << pct("8/8/8/8/3P4/8/8/8") << " pcs=" << pct("8/8/8/8/3N4/8/8/8") << "\n"
            << "30 filter pawns=" << pct("8/8/8/8/3P4/8/8/8") << " pcs=" << pct("8/8/8/3p4/3P4/8/8/8") << "\n"
            << "31 filter pcs=" << pct("8/8/8/8/8/8") << "\n"
            << "16 save " << pct((dir / "mem.pgn").string()) << "\nquit\n";
        rs::db::run(in4, out4);
        const std::string o4 = out4.str();
        CHECK(reply_of(o4, 2).end.size() > 3 && reply_of(o4, 2).end[3] == "3", "opentext: 3 games in memory");
        CHECK(reply_of(o4, 3).end[3] == "1", "material: no queens -> game A");
        auto r4 = reply_of(o4, 4).rows;
        CHECK(r4.size() == 1 && r4[0][13] == "8", "material: first ply without queens is 8");
        CHECK(reply_of(o4, 5).end[3] == "0", "hold=2: the queenless position lasts only one ply");
        CHECK(reply_of(o4, 6).end[3] == "1", "material: white queen against no queen");
        CHECK(reply_of(o4, 7).end[3] == "2", "colors reversed finds the black queen against no queen too");
        auto r8 = reply_of(o4, 8).rows;
        bool c_at_6 = false;
        for (auto& r : r8) if (r.size() > 13 && r[3] == "2" && r[13] == "6") c_at_6 = true;
        CHECK(c_at_6, "reversed match in game C at ply 6");
        CHECK(reply_of(o4, 9).end[3] == "1", "pawn structure: d4 vs d5 without black e-pawn -> game B");
        auto r10 = reply_of(o4, 10).rows;
        CHECK(r10.size() == 1 && r10[0][13] == "8", "pawn structure reached after 4...exd5 (ply 8)");
        CHECK(reply_of(o4, 11).end[3] == "3", "exact start structure: all games at ply 0");
        CHECK(reply_of(o4, 12).end[2] == "err", "a pawn on the first rank is rejected");
        CHECK(reply_of(o4, 13).end[2] == "err", "a material pattern needs ten fields");
        auto d = reply_of(o4, 14).rows;
        CHECK(d.size() == 3 && d[2].size() > 2 && d[2][2].find("Qh5") != std::string::npos && d[2][2].find("%0A") != std::string::npos,
              "dump: three games, newlines encoded");
        CHECK(reply_of(o4, 15).end[3] == "1", "header search works in memory (filter is replaced, not combined)");
        CHECK(reply_of(o4, 16).end[2] == "ok" && reply_of(o4, 16).end[3] == "3", "in-memory database saved to a file");
        // piece placement (pcs=)
        auto n4 = [&](int i) { auto e = reply_of(o4, i).end; return e.size() > 3 && e[2] == "ok" ? e[3] : std::string("?"); };
        CHECK(n4(17) == "1", "pieces: Nc3 against ...Nf6 -> game B [" + n4(17) + "]");
        auto r18 = reply_of(o4, 18).rows;
        CHECK(r18.size() == 1 && r18[0][13] == "6", "pieces: game B opens after 3...Nf6 (ply 6)");
        CHECK(n4(19) == "1", "pieces: a white queen on d4 -> game A [" + n4(19) + "]");
        CHECK(n4(20) == "2", "pieces reversed: a black queen on d5 in game C too [" + n4(20) + "]");
        bool c_at_4 = false;
        for (auto& r : reply_of(o4, 21).rows) if (r.size() > 13 && r[3] == "2" && r[13] == "4") c_at_4 = true;
        CHECK(c_at_4, "pieces reversed: game C at 2...Qxd5 (ply 4)");
        CHECK(n4(22) == "2", "pieces: d1 empty in games A and C [" + n4(22) + "]");
        CHECK(n4(23) == "0", "pieces: g1 never empty [" + n4(23) + "]");
        CHECK(n4(24) == "1", "pieces with pawns: knights and the d-pawns of game B [" + n4(24) + "]");
        auto r25 = reply_of(o4, 25).rows;
        CHECK(r25.size() == 1 && r25[0][13] == "6", "pieces with pawns: already there after 3...Nf6 (ply 6)");
        CHECK(reply_of(o4, 26).end[2] == "err", "pieces: a pawn on the first rank is rejected");
        CHECK(reply_of(o4, 27).end[2] == "err", "pieces: two white kings are rejected");
        CHECK(reply_of(o4, 28).end[2] == "err", "pieces: an unknown letter is rejected");
        CHECK(reply_of(o4, 29).end[2] == "err", "pieces: a knight where the pawn structure wants a pawn is rejected");
        CHECK(n4(30) == "1", "pieces: the same pawn in both fields is fine [" + n4(30) + "]");
        CHECK(reply_of(o4, 31).end[2] == "err", "pieces: six ranks are rejected");
    }
    // Round 5: the move cache, which is built with the opening tree. Searches and the count of duplicates must give
    // the same result before and after it is ready. The file has exact copies, a copy with another result (not a
    // duplicate), a game with a broken move (compared by its text) and a game from a set-up position.
    {
        const std::string p5 = (dir / "cache.pgn").string();
        {
            std::ofstream o(p5, std::ios::binary);
            const char* g[] = {
                "[White \"A\"]\n[Black \"B\"]\n[Result \"1-0\"]\n\n1. e4 c5 2. Nf3 d6 3. d4 cxd4 4. Nxd4 Nf6 5. Nc3 a6 6. Be3 e5 7. Nb3 Be6 8. f3 Be7 9. Qd2 O-O 10. O-O-O Nbd7 11. g4 b5 12. g5 Nh5 13. Nd5 Bxd5 14. exd5 Qc7 15. Qxb5 1-0\n\n",
                "[White \"C\"]\n[Black \"D\"]\n[Result \"1/2-1/2\"]\n\n1. d4 d5 2. c4 e6 3. Nc3 Nf6 4. Bg5 Be7 5. e3 O-O 6. Nf3 h6 7. Bh4 b6 8. cxd5 Nxd5 9. Bxe7 Qxe7 10. Nxd5 exd5 11. Rc1 Be6 12. Qa4 c5 13. Qa3 Rc8 14. Bb5 a6 15. dxc5 bxc5 16. O-O Ra7 1/2-1/2\n\n",
                "[White \"E\"]\n[Black \"F\"]\n[Result \"0-1\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O Be7 6. Re1 b5 7. Bb3 d6 8. c3 O-O 9. h3 Nb8 10. d4 Nbd7 11. Zz9 Bb7 0-1\n\n",
                "[White \"G\"]\n[Black \"H\"]\n[Result \"*\"]\n[SetUp \"1\"]\n[FEN \"4k3/8/8/8/8/8/4P3/4K2R w K - 0 1\"]\n\n1. O-O Kd7 2. e4 Ke6 *\n\n",
            };
            for (int rep = 0; rep < 3; ++rep) for (const char* x : g) o << x;   // three copies of each
            o << "[White \"A\"]\n[Black \"B\"]\n[Result \"0-1\"]\n\n1. e4 c5 2. Nf3 d6 3. d4 cxd4 4. Nxd4 Nf6 5. Nc3 a6 6. Be3 e5 7. Nb3 Be6 8. f3 Be7 9. Qd2 O-O 10. O-O-O Nbd7 11. g4 b5 12. g5 Nh5 13. Nd5 Bxd5 14. exd5 Qc7 15. Qxb5 0-1\n\n";
        }
        auto penc = [](const std::string& x) { std::string e; for (unsigned char c : x) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; };
        const std::string najdorf = penc("rnbqkb1r/1p2pppp/p2p1n2/8/3NP3/2N5/PPP2PPP/R1BQKB1R w KQkq - 0 6");
        const std::string qgd = penc("rnbqkb1r/ppp2ppp/4pn2/3p4/2PP4/2N5/PP2PPPP/R1BQKBNR w KQkq - 2 4");
        const std::string ending = penc("8/3k4/8/8/4P3/8/8/5RK1 b - - 0 2");   // after 1. O-O Kd7 2. e4
        std::stringstream in5, out5;
        in5 << "1 open " << penc(p5) << "\n"
            << "2 filter pos=" << najdorf << "\n3 filter pos=" << qgd << "\n4 filter mat=" << penc("0,,,,,0,,,,") << "\n5 filter pawns=" << penc("8/8/8/3p4/3P4/8/8/8") << "\n6 filter pos=" << ending << "\n7 filter\n8 dups count\n"
            << "10 filter pcs=" << penc("8/8/5n2/8/3N4/2N5/8/8") << "\n"
            << "9 waittree 20000\n"
            << "11 filter pcs=" << penc("8/8/5n2/8/3N4/2N5/8/8") << "\n"
            << "12 filter pos=" << najdorf << "\n13 filter pos=" << qgd << "\n14 filter mat=" << penc("0,,,,,0,,,,") << "\n15 filter pawns=" << penc("8/8/8/3p4/3P4/8/8/8") << "\n16 filter pos=" << ending << "\n17 filter\n18 dups count\n"
            << "19 dups remove\n20 filter\nquit\n";
        rs::db::run(in5, out5);
        const std::string o5 = out5.str();
        auto n_of = [&](int i) { auto e = reply_of(o5, i).end; return e.size() > 3 ? e[3] : std::string("?"); };
        CHECK(n_of(1) == "13", "cache file: 13 games");
        CHECK(n_of(2) == "4", "Najdorf position: 3 copies + the copy with another result [" + n_of(2) + "]");
        CHECK(n_of(9).empty() || reply_of(o5, 9).end[2] == "ok", "move cache / tree ready");
        for (int i = 2; i <= 6; ++i) CHECK(n_of(i) == n_of(i + 10), "search " + std::to_string(i) + " same from the file and from the cache: " + n_of(i) + " vs " + n_of(i + 10));
        CHECK(n_of(8) == "8", "duplicates from the text: 2 extra copies of each of the 4 games [" + n_of(8) + "]");
        CHECK(n_of(18) == n_of(8), "duplicates from the cache agree: " + n_of(18));
        CHECK(n_of(20) == "5", "after removing the duplicates 5 games are left [" + n_of(20) + "]");
        CHECK(n_of(6) == "3", "the set-up game reaches the ending position (3 copies) [" + n_of(6) + "]");
        CHECK(n_of(10) == "4" && n_of(11) == "4", "pieces Nd4 Nc3 / ...Nf6: the four Najdorf games, from the file and the cache [" + n_of(10) + " " + n_of(11) + "]");
    }

    // Round 6: delete and undelete, and medals, which are stored as a [Medals] tag and survive saving
    {
        std::stringstream in6, out6;
        const std::string med_pgn = (dir / "medals.pgn").string();
        in6 << "1 open " << enc << "\n2 delete 1,2\n3 filter\n4 undelete 2\n5 filter\n6 medals 0 tactics,endgame,nonsense\n"
            << "7 filter medal=tactics\n8 filter medal=any\n9 rows 0 5\n10 game 0\n11 medals 0\n12 filter medal=any\n13 medals 3 best\n"
            << "14 save " << med_pgn << "\n15 filter medal=best\n16 filter\nquit\n";
        rs::db::run(in6, out6);
        const std::string o6 = out6.str();
        auto n6 = [&](int i) { auto e = reply_of(o6, i).end; return e.size() > 3 ? e[3] : std::string("?"); };
        CHECK(n6(2) == "2" && n6(3) == "5", "two games deleted, 5 left [" + n6(3) + "]");
        CHECK(n6(4) == "1" && n6(5) == "6", "one game back [" + n6(5) + "]");
        CHECK(n6(6) == "tactics,endgame", "medals set, unknown names ignored [" + n6(6) + "]");
        CHECK(n6(7) == "1" && n6(8) == "1", "medal filter");
        auto r9 = reply_of(o6, 9).rows;
        CHECK(!r9.empty() && r9[0].size() > 14 && r9[0][14] == "tactics,endgame", "medals in the row");
        bool tag = false, moves = false;
        for (auto& r : reply_of(o6, 10).rows) {
            if (r.size() > 2 && r[2] == "[Medals \"tactics endgame\"]") tag = true;
            if (r.size() > 2 && r[2].find("1. e4 c5") != std::string::npos) moves = true;
        }
        CHECK(tag && moves, "the game text has the Medals tag and keeps its moves");
        CHECK(n6(11).empty() && n6(12) == "0", "medals cleared");
        CHECK(n6(14) == "6", "saved without the deleted game [" + n6(14) + "]");
        CHECK(n6(15) == "1", "medal read back from the saved file [" + n6(15) + "]");
    }

    // Round 6b: a PGN that ChessBase wrote carries its medals as [%mdl <bits>] in a comment. They count until the
    // game has a [Medals] tag of its own.
    {
        const std::string cb_pgn = (dir / "cbmedals.pgn").string(), cb_saved = (dir / "cbmedals2.pgn").string();
        {
            std::ofstream o(cb_pgn, std::ios::binary);
            o << "\xEF\xBB\xBF[Event \"A\"]\n[White \"W1\"]\n[Black \"B1\"]\n[Result \"*\"]\n\n1. e4 {[%mdl 64]} e5 2. Nf3 {[%mdl 32768] a good move} *\n\n"
                 "[Event \"B\"]\n[White \"W2\"]\n[Black \"B2\"]\n[Result \"*\"]\n[Medals \"best\"]\n\n1. d4 {[%mdl 64]} d5 *\n\n"
                 "[Event \"C\"]\n[White \"W3\"]\n[Black \"B3\"]\n[Result \"*\"]\n\n1. c4 {[%mdl 0] [%mdl x] [%mdl 4} c5 *\n\n"
                 "[Event \"D\"]\n[White \"W4\"]\n[Black \"B4\"]\n[Result \"*\"]\n\n1. Nf3 *\n";
        }
        std::stringstream in, out;
        in << "1 open " << cb_pgn << "\n2 filter medal=any\n3 rows 0 5\n4 filter medal=tactics\n5 filter\n6 medals 0\n7 filter medal=any\n8 game 0\n"
           << "9 save " << cb_saved << "\n10 filter medal=any\n11 rows 0 5\nquit\n";
        rs::db::run(in, out);
        const std::string o = out.str();
        auto n = [&](int i) { auto e = reply_of(o, i).end; return e.size() > 3 ? e[3] : std::string("?"); };
        auto r3 = reply_of(o, 3).rows;
        CHECK(n(2) == "2", "two games have medals: one from [%mdl], one from its tag [" + n(2) + "]");
        CHECK(r3.size() == 2 && r3[0].size() > 14 && r3[0][14] == "tactics,user" && r3[1][14] == "best", "[%mdl 64] and [%mdl 32768] are tactics and user; a [Medals] tag wins over [%mdl]");
        CHECK(n(4) == "1", "the medal filter finds a medal that came from a comment [" + n(4) + "]");
        CHECK(n(6).empty() && n(7) == "1", "medals from a comment can be taken off [" + n(7) + "]");
        bool empty_tag = false;
        for (auto& r : reply_of(o, 8).rows) if (r.size() > 2 && r[2] == "[Medals \"\"]") empty_tag = true;
        CHECK(empty_tag, "an empty [Medals] tag keeps them off");
        auto r11 = reply_of(o, 11).rows;
        CHECK(n(10) == "1" && r11.size() == 1 && r11[0][14] == "best", "and they stay off after saving and reading the file again");
    }

    // Round 7: text in comments, annotation symbols, manoeuvres and sacrifices, from the file and from the move cache
    {
        const std::string ann_pgn = (dir / "ann.pgn").string();
        {
            std::ofstream o(ann_pgn, std::ios::binary);
            o << "[Event \"A\"]\n[White \"Ann\"]\n[Black \"Otto\"]\n[Result \"1-0\"]\n\n"
                 "1. e4 e5 2. Nf3 $1 { The KNIGHT develops with tempo [%clk 0:01:00] } Nc6 3. Bb5 a6?! (3... Nf6 $14 { Berlin wall [%crit endgame] }) 4. Ba4 {[%crit opening]} Nf6 1-0\n\n"
                 "[Event \"B\"]\n[White \"Man\"]\n[Black \"Oeuvre\"]\n[Result \"1/2-1/2\"]\n\n"
                 "1. d4 d5 2. Nf3 Nf6 3. e3 e6 4. Bd3 Be7 5. Nbd2 O-O 6. O-O c5 7. c3 Nc6 8. Re1 b6 9. Nf1 Bb7 10. Ng3 Qc7 1/2-1/2\n\n"
                 "[Event \"C\"]\n[White \"Greek\"]\n[Black \"Gift\"]\n[Result \"1-0\"]\n\n"
                 "1. e4 e6 2. d4 d5 3. Nc3 Nf6 4. e5 Nfd7 5. Nf3 Be7 6. Bd3 O-O 7. Bxh7+ Kxh7 8. Ng5+ Kg8 9. Qh5 Bxg5 10. Bxg5 Qe8 1-0\n\n"
                 "[Event \"D\"]\n[White \"Scholar\"]\n[Black \"Victim\"]\n[Result \"1-0\"]\n\n"
                 "1. e4 e5 2. Qh5 Nc6 3. Bc4 Nf6?? 4. Qxf7# 1-0\n";
        }
        const std::string ae = [&] { std::string e; for (unsigned char c : ann_pgn) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; }();
        const char* Q = "2 filter text=knight%20TEMPO\n3 rows 0 5\n4 filter text=berlin\n5 rows 0 5\n6 filter nag=6\n7 filter nag=%2B%3D\n8 rows 0 5\n"
                        "9 filter nag=3\n10 filter text=clk\n11 filter man=Nd2-f1-g3\n12 rows 0 5\n13 filter man=Nb1-d2-f1-g3\n14 rows 0 5\n"
                        "15 filter man=nd7-f8\n16 filter sac=2\n17 rows 0 5\n18 filter sac=5\n19 filter man=Nd2-f1-g3 text=knight\n20 filter nag=4\n"
                        "21 filter man=Xd2-f1\n22 filter text=wall nag=14\n23 filter man=nf6-d7\n"
                        "24 filter man=Ke1-g1\n25 filter man=ke8-g8\n26 filter man=Rh1-f1-e1\n27 rows 0 5\n28 filter man=Ke1-c1\n"
                        "29 filter cql=mate\n31 filter cql=Bh7%20check\n32 rows 0 5\n33 filter cql=Bh7%20chek\n34 query K%20attacks\n35 query K%0AQ\n36 filter cql=player%20%22MAN%22 man=Nd2-f1-g3\n"
                        "37 filter crit=opening\n38 rows 0 5\n39 filter crit=middlegame\n40 filter crit=middlegame,endgame\n41 rows 0 5\n42 filter crit=late\n";
        for (int round = 0; round < 2; ++round) {
            std::stringstream in7, out7;
            in7 << "1 open " << ae << "\n" << (round ? "30 waittree 20000\n" : "") << Q << "quit\n";
            rs::db::run(in7, out7);
            const std::string o7 = out7.str();
            const std::string tag = round ? " (cache)" : " (file)";
            auto n7 = [&](int i) { auto e = reply_of(o7, i).end; return e.size() > 3 ? e[3] : std::string("?"); };
            auto ply7 = [&](int i) { auto r = reply_of(o7, i).rows; return r.size() == 1 && r[0].size() > 13 ? r[0][13] + "@" + r[0][5] : std::to_string(r.size()) + " rows"; };
            CHECK(n7(2) == "1" && ply7(3) == "3@Ann", "comment text, every word, any case" + tag + " [" + ply7(3) + "]");
            CHECK(n7(4) == "1" && ply7(5) == "5@Ann", "comment in a variation opens where it branches" + tag + " [" + ply7(5) + "]");
            CHECK(n7(6) == "1", "?! as a suffix" + tag);
            CHECK(n7(7) == "1" && ply7(8) == "5@Ann", "+= as a sign: $14 in the variation" + tag + " [" + ply7(8) + "]");
            CHECK(n7(9) == "0", "no !! anywhere" + tag);
            CHECK(n7(10) == "0", "[%clk] is not comment text" + tag);
            CHECK(n7(11) == "1" && ply7(12) == "16@Man", "manoeuvre Nd2-f1-g3" + tag + " [" + ply7(12) + "]");
            CHECK(n7(13) == "1" && ply7(14) == "8@Man", "manoeuvre Nb1-d2-f1-g3 starts at 5.Nbd2" + tag + " [" + ply7(14) + "]");
            CHECK(n7(15) == "0", "black manoeuvre not played" + tag);
            CHECK(n7(29) == "1" && n7(31) == "1" && ply7(32) == "13@Greek", "a position query, opened at its first position" + tag + " [" + ply7(32) + "]");
            CHECK(n7(33) == "query unknown 5 chek" && n7(34) == "query end 10 " && reply_of(o7, 35).end[2] == "ok", "a mistake in a query" + tag + " [" + n7(33) + "]");
            CHECK(n7(36) == "1", "a query together with a manoeuvre" + tag);
            CHECK(n7(16) == "1" && ply7(17) == "12@Greek", "Greek gift found as a sacrifice, not the Scholar's mate" + tag + " [" + ply7(17) + "]");
            CHECK(n7(18) == "0", "no rook-sized sacrifice" + tag);
            CHECK(n7(19) == "0", "both parts must hold" + tag);
            CHECK(n7(20) == "1", "?? found" + tag);
            CHECK(reply_of(o7, 21).end.size() > 2 && reply_of(o7, 21).end[2] == "err", "bad piece letter is an error" + tag);
            CHECK(n7(22) == "1", "text and symbol together" + tag);
            CHECK(n7(37) == "1" && ply7(38) == "7@Ann" && n7(39) == "0" && n7(40) == "1" && ply7(41) == "5@Ann" && reply_of(o7, 42).end[2] == "err",
                  "critical positions" + tag + " [" + ply7(38) + " " + ply7(41) + "]");
            CHECK(n7(23) == "1", "black manoeuvre Nf6-d7 (4...Nfd7)" + tag);
            CHECK(n7(24) == "1" && n7(25) == "2" && n7(28) == "0", "castling moves the king" + tag + " [" + n7(24) + " " + n7(25) + " " + n7(28) + "]");
            CHECK(n7(26) == "1" && ply7(27) == "10@Man", "castling is the first move of the rook in Rh1-f1-e1" + tag + " [" + ply7(27) + "]");
        }
    }

    // Round 8: performance rating in the player dossier
    {
        const std::string tp = (dir / "tpr.pgn").string();
        {
            std::ofstream o(tp, std::ios::binary);
            const char* res[4] = {"1-0", "1/2-1/2", "1-0", "0-1"};
            for (int i = 0; i < 4; ++i)
                o << "[Event \"Open\"]\n[Date \"2020.0" << (i + 1) << ".01\"]\n[White \"Hero, A\"]\n[Black \"Opp" << i << "\"]\n[WhiteElo \"" << 2400 + i * 10
                  << "\"]\n[BlackElo \"2500\"]\n[Result \"" << res[i] << "\"]\n\n1. e4 e5 " << res[i] << "\n\n";
        }
        std::string te; for (unsigned char c : tp) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') te += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); te += b; } }
        std::stringstream in8, out8;
        in8 << "1 open " << te << "\n2 report hero\nquit\n";
        rs::db::run(in8, out8);
        std::string yr, evr;
        for (auto& r : reply_of(out8.str(), 2).rows) {
            if (r.size() > 7 && r[1] == "year") yr = r[3] + "/" + r[4] + "/" + r[5] + "/" + r[6] + "/" + r[7];
            if (r.size() > 7 && r[1] == "event") evr = r[2] + "/" + r[5] + "/" + r[6] + "/" + r[7];
        }
        // 2.5/4 = 62.5% against 2500 gives 2500 + 400·log10(0.625/0.375) = 2589. The last Elo is that of the April
        // game, 2430.
        CHECK(yr == "4/5/2430/2430/2589", "year row: games, half points, peak, last Elo, performance [" + yr + "]");
        CHECK(evr == "Open/5/2500/2589", "tournament row: score, average opponent, performance [" + evr + "]");
    }

    // Round 9: copying games to another file (append) and counting the games of a file (filecount)
    {
        const fs::path tgt = dir / "target.pgn";
        { std::ofstream o(tgt, std::ios::binary); o << "[Event \"Old\"]\n\n1. f4 *"; }   // no newline at the end
        const fs::path fresh = dir / "fresh.pgn";
        fs::remove(fresh);
        std::stringstream in9, out9;
        in9 << "1 open " << enc << "\n2 append " << tgt.string() << " 0,2,99\n3 filecount " << tgt.string()
            << "\n4 append " << fresh.string() << " 1\n5 filecount " << fresh.string() << "\n6 filecount " << (dir / "none.pgn").string()
            << "\n7 append " << enc << " 0\n8 delete 3\n9 append " << fresh.string() << " 3\n10 filecount " << enc << "\nquit\n";
        rs::db::run(in9, out9);
        const std::string o9 = out9.str();
        auto n9 = [&](int i) { auto e = reply_of(o9, i).end; return e.size() > 3 ? e[3] : std::string("?"); };
        auto st9 = [&](int i) { auto e = reply_of(o9, i).end; return e.size() > 2 ? e[2] : std::string("?"); };
        CHECK(n9(2) == "2", "append: two games, the unknown number skipped [" + n9(2) + "]");
        CHECK(n9(3) == "3", "filecount after append [" + n9(3) + "]");
        CHECK(n9(4) == "1" && n9(5) == "1", "append creates a new file");
        CHECK(n9(6) == "0" && st9(6) == "ok", "filecount of a missing file is 0");
        CHECK(st9(7) == "err", "append to the open database is refused");
        CHECK(n9(9) == "0", "a deleted game is not copied [" + n9(9) + "]");
        CHECK(n9(10) == "7", "filecount agrees with indexing, unclosed comments included [" + n9(10) + "]");
        std::ifstream f(tgt, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(text.rfind("[Event \"Old\"]\n\n1. f4 *\n\n[Event \"Dortmund\"]", 0) == 0, "old text kept, a blank line before the new game");
        CHECK(text.find("Erdo\xC4\x9Fmu\xC5\x9F") != std::string::npos, "UTF-8 names copied as they are");
    }

    // Round 10: opening report (openrep): transpositions, next moves, main lines, years, players, sample games,
    // endgames
    {
        const fs::path op = dir / "openrep.pgn";
        {
            std::ofstream o(op, std::ios::binary);
            o << "[White \"Anand\"]\n[Black \"Kramnik\"]\n[Result \"1-0\"]\n[Date \"2001.07.10\"]\n[WhiteElo \"2790\"]\n[BlackElo \"2770\"]\n\n"
                 "1. e4 c5 2. Nf3 d6 3. d4 cxd4 4. Nxd4 Nf6 1-0\n\n"
                 "[White \"Carlsen\"]\n[Black \"Caruana\"]\n[Result \"0-1\"]\n[Date \"2005.01.02\"]\n[WhiteElo \"2700\"]\n[BlackElo \"2750\"]\n\n"
                 "1. e4 c5 2. Nf3 d6 3. d4 cxd4 4. Nxd4 Nf6 5. Nc3 a6 0-1\n\n"
                 "[White \"Kramnik\"]\n[Black \"Anand\"]\n[Result \"1/2-1/2\"]\n[Date \"2010.03.03\"]\n\n1. Nf3 c5 2. e4 Nc6 1/2-1/2\n\n"
                 "[White \"Anand\"]\n[Black \"Topalov\"]\n[Result \"1-0\"]\n[Date \"2010.05.05\"]\n[WhiteElo \"2800\"]\n[BlackElo \"2780\"]\n\n1. e4 c5 2. Nf3 e6 1-0\n\n"
                 "[White \"Other\"]\n[Black \"Game\"]\n[Result \"*\"]\n\n1. d4 d5 *\n\n"
                 "[White \"R1\"]\n[Black \"R2\"]\n[Result \"1/2-1/2\"]\n[SetUp \"1\"]\n[FEN \"4k2r/8/8/8/8/8/R7/4K3 w - - 0 1\"]\n\n1. Ra8+ Ke7 1/2-1/2\n\n"
                 "[White \"Q1\"]\n[Black \"Q2\"]\n[Result \"1-0\"]\n[SetUp \"1\"]\n[FEN \"3qk3/8/8/8/8/8/8/3QK2R w K - 0 1\"]\n\n1. Qxd8+ Kxd8 2. Rh8+ Kc7 1-0\n\n"
                 "[White \"B1\"]\n[Black \"B2\"]\n[Result \"1/2-1/2\"]\n[SetUp \"1\"]\n[FEN \"4k3/8/8/3b4/8/8/8/2B1K3 w - - 0 1\"]\n\n1. Kd2 Kd7 1/2-1/2\n";
        }
        std::string oenc;
        for (unsigned char c : op.string()) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') oenc += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); oenc += b; } }
        auto fenarg = [](const std::string& f) { std::string e; for (char c : f) { if (c == ' ') e += "%20"; else if (c == '/') e += "%2F"; else e += c; } return e; };
        const std::string t = fenarg("rnbqkbnr/pp1ppppp/8/2p5/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2");
        std::stringstream in10, out10;
        in10 << "1 open " << oenc << "\n2 openrep " << t << "\n3 waittree 30000\n4 openrep " << t
             << "\n5 openrep " << fenarg("4k2r/8/8/8/8/8/R7/4K3 w - - 0 1") << "\n6 openrep " << fenarg("3qk3/8/8/8/8/8/8/3QK2R w K - 0 1")
             << "\n7 openrep " << fenarg("4k3/8/8/3b4/8/8/8/2B1K3 w - - 0 1") << "\n8 filter white=anand\n9 openrep " << t
             << "\n10 openrep nonsense\n11 filter\n12 openrep " << fenarg("8/8/8/8/8/8/8/K6k w - - 0 1") << "\nquit\n";
        rs::db::run(in10, out10);
        const std::string o10 = out10.str();
        auto r2 = reply_of(o10, 2), r4 = reply_of(o10, 4);
        auto endstr = [](const Reply& r) { std::string s; for (size_t i = 2; i < r.end.size(); ++i) s += r.end[i] + (i + 1 < r.end.size() ? "/" : ""); return s; };
        CHECK(endstr(r4) == "ok/4/2/1/1/2765/2001/2010/3/b", "openrep totals (transposition counted) [" + endstr(r4) + "]");
        CHECK(endstr(r2) == endstr(r4) && r2.rows.size() == r4.rows.size(), "same report from the file and from the move cache");
        for (size_t i = 0; i < std::min(r2.rows.size(), r4.rows.size()); ++i) { auto a2 = r2.rows[i], a4 = r4.rows[i]; a2[0] = a4[0] = ""; CHECK(a2 == a4, "same row " + std::to_string(i)); }
        auto rowsOf = [](const Reply& r, const std::string& k) { std::vector<std::string> v; for (auto& f : r.rows) if (f[1] == k) { std::string s; for (size_t i = 2; i < f.size(); ++i) s += f[i] + (i + 1 < f.size() ? "/" : ""); v.push_back(s); } return v; };
        auto mv = rowsOf(r4, "mv");
        CHECK(mv.size() == 3 && mv[0] == "d7d6/d6/2/1/0/1/2760/2001/2005" && mv[1] == "b8c6/Nc6/1/0/1/0/0/2010/2010" && mv[2] == "e7e6/e6/1/1/0/0/2780/2010/2010",
              "openrep next moves [" + (mv.empty() ? std::string() : mv[0]) + "]");
        auto ln = rowsOf(r4, "ln");
        CHECK(ln.size() == 3 && ln[0] == "d7d6/2/d6/d4/cxd4/Nxd4/Nf6", "openrep main line stops where fewer than 2 games go on [" + (ln.empty() ? std::string() : ln[0]) + "]");
        auto yr = rowsOf(r4, "yr");
        CHECK(yr.size() == 3 && yr[0] == "2001/1/1/0/0" && yr[2] == "2010/2/1/1/0", "openrep years");
        auto ym = rowsOf(r4, "ym");
        CHECK(ym.size() == 4 && ym[0] == "2001/d7d6/1", "openrep moves per year");
        auto pl = rowsOf(r4, "pl");
        CHECK(!pl.empty() && pl[0] == "w/Anand/2/4/2795", "openrep players with White [" + (pl.empty() ? std::string() : pl[0]) + "]");
        auto gm = rowsOf(r4, "gm");
        bool top_ok = gm.size() >= 3 && gm[0].rfind("top/3/Anand/Topalov", 0) == 0 && gm[1].rfind("top/0/", 0) == 0 && gm[2].rfind("top/1/", 0) == 0;
        bool recent_ok = false, no_dup = true;
        for (auto& g : gm) { if (g.rfind("recent/2/", 0) == 0) recent_ok = true; if (g.rfind("recent/3/", 0) == 0) no_dup = false; }
        CHECK(top_ok && recent_ok && no_dup, "openrep sample games: highest Elo first, recent games not repeated");
        auto eg4 = rowsOf(r4, "eg");
        CHECK(eg4.size() == 1 && eg4[0] == "none/4/2/1/1", "openrep: no endgame in the short games");
        auto eg5 = rowsOf(reply_of(o10, 5), "eg"), eg6 = rowsOf(reply_of(o10, 6), "eg"), eg7 = rowsOf(reply_of(o10, 7), "eg");
        CHECK(eg5.size() == 1 && eg5[0] == "rook/1/0/1/0", "endgame type: rook ending [" + (eg5.empty() ? std::string() : eg5[0]) + "]");
        CHECK(eg6.size() == 1 && eg6[0] == "piece-vs-pawns/1/1/0/0", "endgame type: rook against bare king after the queen trade [" + (eg6.empty() ? std::string() : eg6[0]) + "]");
        CHECK(eg7.size() == 1 && eg7[0] == "bishops-opposite/1/0/1/0", "endgame type: opposite-coloured bishops");
        CHECK(endstr(reply_of(o10, 9)).rfind("ok/3/2/1/0/", 0) == 0, "openrep counts only the games in the list (Anand with either colour) [" + endstr(reply_of(o10, 9)) + "/" + endstr(reply_of(o10, 8)) + "]");
        CHECK(reply_of(o10, 10).end.size() > 2 && reply_of(o10, 10).end[2] == "err", "openrep: a bad FEN is refused");
        CHECK(endstr(reply_of(o10, 12)).rfind("ok/0/0/0/0/0/0/0/0/w", 0) == 0, "openrep: a position no game reached");

        // Round 10b: score by Elo band of the mover, the first game with each move, upsets
        const fs::path ob = dir / "openrep_bands.pgn";
        {
            std::ofstream o(ob, std::ios::binary);
            o << "[White \"W1\"]\n[Black \"Club\"]\n[Result \"1-0\"]\n[Date \"2012.01.01\"]\n[WhiteElo \"1700\"]\n[BlackElo \"1500\"]\n\n1. e4 c5 2. Nf3 d6 1-0\n\n"
                 "[White \"W2\"]\n[Black \"Master\"]\n[Result \"0-1\"]\n[Date \"2003.05.05\"]\n[WhiteElo \"2450\"]\n[BlackElo \"2500\"]\n\n1. e4 c5 2. Nf3 d6 0-1\n\n"
                 "[White \"Low\"]\n[Black \"High\"]\n[Result \"1-0\"]\n[Date \"2008.02.02\"]\n[WhiteElo \"2100\"]\n[BlackElo \"2420\"]\n\n1. e4 c5 2. Nf3 d6 1-0\n\n"
                 "[White \"W4\"]\n[Black \"Mid\"]\n[Result \"1/2-1/2\"]\n[Date \"1999.09.09\"]\n[WhiteElo \"2200\"]\n[BlackElo \"2150\"]\n\n1. e4 c5 2. Nf3 e6 1/2-1/2\n";
        }
        std::string benc;
        for (unsigned char c : ob.string()) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') benc += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); benc += b; } }
        std::stringstream inb, outb;
        inb << "1 open " << benc << "\n2 openrep " << t << "\nquit\n";
        rs::db::run(inb, outb);
        auto rb = reply_of(outb.str(), 2);
        auto eb = rowsOf(rb, "eb"), fp = rowsOf(rb, "fp"), gb = rowsOf(rb, "gm");
        CHECK(eb.size() == 3 && eb[0] == "0/d7d6/1/1/0/0" && eb[1] == "3/d7d6/2/1/0/1" && eb[2] == "2/e7e6/1/0/1/0",
              "openrep Elo bands of the mover [" + (eb.empty() ? std::string() : eb[0] + " " + (eb.size() > 1 ? eb[1] : "")) + "]");
        CHECK(fp.size() == 2 && fp[0].rfind("d7d6/1/W2/Master/2003.05.05", 0) == 0 && fp[1].rfind("e7e6/3/W4/Mid/1999", 0) == 0,
              "openrep: first game of each move [" + (fp.empty() ? std::string() : fp[0]) + "]");
        bool up = false, up_only = true;
        for (auto& g : gb) if (g.rfind("upset/", 0) == 0) { if (g.rfind("upset/2/Low/High", 0) == 0) up = true; else up_only = false; }
        if (!(up && up_only)) for (auto& g : gb) std::cout << "  gm " << g << "\n";
        CHECK(up && up_only, "openrep: the 2100 player beating the 2420 player is the one upset");

        // Round 10c: plans, where the pieces and pawns of the position go
        auto pn = rowsOf(r4, "pn");
        CHECK(pn.size() == 3 && pn[0] == "w/P/d2 d4/2/1/0/1/1/2/0/3" && pn[1] == "b/P/d7 d6/2/1/0/1/1/2/1/3" && pn[2] == "b/N/g8 f6/2/1/0/1/3/2/1/3",
              "openrep plans: seen in two games, no captures only, a model game won by the side [" + (pn.empty() ? std::string("none") : pn[0]) + "]");
        const fs::path opl = dir / "openrep_plans.pgn";
        {
            std::ofstream o(opl, std::ios::binary);
            const std::string ruy = "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O Be7 6. Re1 b5 7. Bb3 d6 8. c3 O-O 9. d3 Na5 10. Bc2 c5 11. Nbd2 Re8 12. Nf1 Bf8 ";
            o << "[White \"A\"]\n[Black \"B\"]\n[Result \"1-0\"]\n\n" << ruy << "13. Ng3 Nc6 14. h3 h6 15. d4 1-0\n\n"
              << "[White \"C\"]\n[Black \"D\"]\n[Result \"1/2-1/2\"]\n\n" << ruy << "13. Ng3 g6 1/2-1/2\n\n"
              << "[White \"E\"]\n[Black \"F\"]\n[Result \"0-1\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Bxc6 dxc6 5. Nxe5 Qd4 6. Nf3 Qxe4+ 0-1\n";
        }
        std::string penc;
        for (unsigned char c : opl.string()) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') penc += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); penc += b; } }
        std::stringstream inp, outp;
        inp << "1 open " << penc << "\n2 openrep " << fenarg("r1bqkbnr/1ppp1ppp/p1n5/1B2p3/4P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 0 4") << "\nquit\n";
        rs::db::run(inp, outp);
        auto pp = rowsOf(reply_of(outp.str(), 2), "pn");
        auto has = [&](const std::string& x) { for (auto& q : pp) if (q == x) return true; return false; };
        std::string shown;
        for (auto& q : pp) shown += "\n    " + q;
        CHECK(has("w/OO/-/2/1/1/0/2/2/0/6") && has("b/OO/-/2/1/1/0/5/2/0/6"), "openrep plans: castling" + shown);
        CHECK(has("w/N/b1 d2 f1 g3/2/1/1/0/10/2/0/6"), "openrep plans: the way of a knight" + shown);
        CHECK(has("w/B/b5 a4 b3 c2/2/1/1/0/7/2/0/6"), "openrep plans: the way of a bishop" + shown);
        CHECK(has("w/R/f1 e1/2/1/1/0/3/2/0/6"), "openrep plans: the rook after castling" + shown);
        bool home = false;
        for (auto& q : pp) if (q.rfind("b/N/c6", 0) == 0 && q.rfind("b/N/c6 a5/", 0) != 0) home = true;
        CHECK(!home, "openrep plans: a piece that came back is not a plan" + shown);
    }

    // Round 11: strategic themes (theme=) and similar positions (similar)
    {
        const fs::path tp = dir / "themes.pgn";
        {
            std::ofstream o(tp, std::ios::binary);
            o << "[White \"Opp\"]\n[Black \"Castle\"]\n[Result \"*\"]\n\n1. e4 d5 2. exd5 Qxd5 3. Nc3 Qa5 4. d4 Nf6 5. Nf3 Bf5 6. Bd2 e6 7. Bc4 Bb4 8. Qe2 Nbd7 "
                 "9. O-O-O O-O 10. a3 Rfe8 11. h3 Rad8 12. g4 Bg6 *\n\n"
                 "[White \"Minority\"]\n[Black \"Attack\"]\n[Result \"1-0\"]\n[WhiteElo \"2700\"]\n[BlackElo \"2600\"]\n\n1. d4 d5 2. c4 e6 3. Nc3 Nf6 4. cxd5 exd5 5. Bg5 c6 6. e3 Be7 7. Bd3 O-O "
                 "8. Qc2 Nbd7 9. Nf3 Re8 10. O-O Nf8 11. Rab1 Bd6 12. b4 a6 13. a4 Ng6 14. b5 axb5 15. axb5 1-0\n\n"
                 "[White \"Short\"]\n[Black \"Game\"]\n[Result \"*\"]\n\n1. d4 d5 2. c4 e6 3. Nc3 Nf6 *\n";
        }
        std::string tenc;
        for (unsigned char c : tp.string()) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') tenc += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); tenc += b; } }
        auto fa = [](const std::string& f) { std::string e; for (char c : f) { if (c == ' ') e += "%20"; else if (c == '/') e += "%2F"; else e += c; } return e; };
        // the Carlsbad structure of the second game with the pieces on other squares; pawns and material are the same
        // from 6.e3 (ply 11) on
        const std::string carlsbad = fa("rnbq1rk1/pp2bppp/2p2n2/3p2B1/3P4/2NBP3/PP3PPP/R2QK1NR w KQ - 2 8");
        std::stringstream in11, out11;
        in11 << "1 open " << tenc << "\n2 filter theme=oppcastle\n3 rows 0 10\n4 filter theme=minority\n5 rows 0 10\n6 filter theme=minority tside=b"
             << "\n7 filter theme=kingside\n8 filter theme=nonsense\n9 filter\n10 similar " << carlsbad << " 70 1 10\n11 waittree 30000\n12 similar " << carlsbad
             << " 70 1 10\n13 similar " << carlsbad << " 100 1 10\n14 similar nonsense\n15 filter theme=minority\n16 waittree 30000\n17 filter theme=oppcastle\n18 rows 0 10\nquit\n";
        rs::db::run(in11, out11);
        const std::string o11 = out11.str();
        auto e11 = [&](int i, size_t k) { auto e = reply_of(o11, i).end; return e.size() > k ? e[k] : std::string("?"); };
        auto r3 = reply_of(o11, 3).rows, r5 = reply_of(o11, 5).rows, r18 = reply_of(o11, 18).rows;
        CHECK(e11(2, 3) == "1" && r3.size() == 1 && r3[0][5] == "Opp" && r3[0][13] == "18", "theme oppcastle: found from 9...O-O (ply 18)");
        CHECK(e11(4, 3) == "1" && r5.size() == 1 && r5[0][5] == "Minority" && r5[0][13] == "27", "theme minority: found at 14.b5 (ply 27) [" + (r5.empty() ? std::string() : r5[0][13]) + "]");
        CHECK(e11(6, 3) == "0", "theme minority for Black: none");
        CHECK(e11(7, 2) == "ok", "theme kingside runs");
        CHECK(e11(8, 2) == "err", "unknown theme refused");
        CHECK(e11(17, 3) == "1" && r18.size() == 1 && r18[0][13] == "18", "theme from the move cache: same ply");
        auto sm = [&](int i) { std::vector<std::string> v; for (auto& f : reply_of(o11, i).rows) if (f[1] == "sm") v.push_back(f[2] + "/" + f[3] + "/" + f[4]); return v; };
        auto s10 = sm(10), s12 = sm(12), s13 = sm(13);
        CHECK(s10.size() == 1 && s10[0] == "1/11/100", "similar: the Carlsbad game from 6.e3 on (same pawns, same material), 100% [" + (s10.empty() ? std::string() : s10[0]) + "]");
        CHECK(s10 == s12, "similar: same from the file and from the move cache");
        CHECK(e11(10, 3) == "1" && e11(10, 4) == "3", "similar: games found / games read");
        CHECK(s13.size() == 1, "similar at 100%");
        CHECK(e11(14, 2) == "err", "similar: bad FEN refused");
    }

    // Round 11b: the player report and the style report count one player, and named rounds are one tournament
    {
        const fs::path np = dir / "namesakes.pgn";
        {
            std::ofstream o(np, std::ios::binary);
            auto game = [&](const char* ev, const char* w, const char* b, const char* res, const char* date) {
                o << "[Event \"" << ev << "\"]\n[Date \"" << date << "\"]\n[White \"" << w << "\"]\n[Black \"" << b << "\"]\n[Result \"" << res << "\"]\n\n1. e4 e5 " << res << "\n\n";
            };
            game("Club Cup - Round 1", "Smith, John", "A", "1-0", "2020.01.01");
            game("Club Cup - Round 2", "B", "SMITH, John", "1/2-1/2", "2020.01.02");
            game("Club Cup - Round 1", "Smith, John", "C", "0-1", "2021.01.01");
            game("Open", "Smith, Jane", "Smith, John", "1-0", "2021.02.01");
            game("Open", "Smith, Jane", "D", "1-0", "2021.02.02");
            game("Mixed", "A", "B", "1-0", "2021.02.02");
            game("Mixed - Round 2", "A", "C", "1-0", "2021.02.03");
        }
        std::string e;
        for (unsigned char c : np.string()) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } }
        std::stringstream in, out;
        in << "1 open " << e << "\n2 report smith\n3 report Smith,%20Jane\n4 style smith\n5 filter white=Smith,%20John any=1 exact=1 event=Club%20Cup eventExact=1 y1=2020 y2=2020\n"
           << "6 filter event=Mixed eventExact=1\n7 report a\n8 report nobody\n"
           << "9 filter\n10 events name\n11 filter event=Club%20Cup eventExact=1\n12 event Club%20Cup\n13 filter y1=2020 y2=2020\n14 events n\nquit\n";
        rs::db::run(in, out);
        const std::string o = out.str();
        auto find = [&](int i, const std::string& type) {
            std::string s;
            for (auto& f : reply_of(o, i).rows) if (f.size() > 1 && f[1] == type) { for (size_t k = 2; k < f.size(); ++k) s += f[k] + "/"; s += ";"; }
            return s;
        };
        CHECK(find(2, "tot") == "w/2/1/0/1/;b/2/0/1/1/;", "report: only the player with the most games [" + find(2, "tot") + "]");
        CHECK(find(2, "name") == "Smith, John/4/;Smith, Jane/2/;", "report: the other names are listed [" + find(2, "name") + "]");
        CHECK(find(3, "tot") == "w/2/2/0/0/;b/0/0/0/0/;", "report: the exact name goes first [" + find(3, "tot") + "]");
        CHECK(find(2, "event") == "Open/2021/1/0///;Club Cup/2021/1/0///;Club Cup/2020/2/3///;", "report: rounds joined, one row a year [" + find(2, "event") + "]");
        CHECK(reply_of(o, 4).end[4] == "4", "style: the same games as the report");
        CHECK(reply_of(o, 5).end[3] == "2", "a joined tournament can be listed");
        CHECK(reply_of(o, 6).end[3] == "1" && find(7, "event") == "Mixed - Round 2/2021/1/2///;Mixed/2021/1/2///;Club Cup/2020/1/0///;", "a tournament with just this name keeps to itself [" + find(7, "event") + "]");
        CHECK(find(10, "ev") == "Club Cup//2020/2021/3/5/;Mixed//2021/2021/1/2/;Mixed - Round 2//2021/2021/1/2/;Open//2021/2021/2/3/;", "events: rounds joined as in the report [" + find(10, "ev") + "]");
        CHECK(reply_of(o, 10).end[3] == "4", "events: the number of tournaments");
        CHECK(reply_of(o, 11).end[3] == "3", "a joined tournament lists all its games");
        CHECK(reply_of(o, 12).rows.size() == 3 && reply_of(o, 12).end[3] == "Club Cup", "the crosstable of a joined tournament");
        CHECK(find(14, "ev") == "Club Cup//2020/2020/2/4/;", "events: only the games of the filter count [" + find(14, "ev") + "]");
        CHECK(find(8, "tot") == "w/0/0/0/0/;b/0/0/0/0/;", "report: a player with no games");
    }

    // Round 12: style report (style) and beauty stars (beauty=)
    {
        const fs::path sp = dir / "style.pgn";
        {
            std::ofstream o(sp, std::ios::binary);
            // Legal's mate: 5.Nxe5 gives up the queen (White is still 7 points down when it mates), mate on move 7
            o << "[White \"Sharp, Sam\"]\n[Black \"X\"]\n[Result \"1-0\"]\n[WhiteElo \"2400\"]\n[BlackElo \"2450\"]\n\n"
                 "1. e4 e5 2. Nf3 d6 3. Bc4 Bg4 4. Nc3 g6 5. Nxe5 Bxd1 6. Bxf7+ Ke7 7. Nd5# 1-0\n\n"
                 "[White \"Solid\"]\n[Black \"Y\"]\n[Result \"1/2-1/2\"]\n\n1. e4 e5 2. Nf3 Nc6 1/2-1/2\n\n"
                 "[White \"Z\"]\n[Black \"Solid\"]\n[Result \"1/2-1/2\"]\n\n1. d4 d5 2. c4 dxc4 3. Qa4+ Qd7 4. Qxd7+ Kxd7 5. e3 e6 1/2-1/2\n\n"
                 // the same queen given up by the side that loses: not a sacrifice, and no stars
                 "[White \"Sharp, Sam\"]\n[Black \"W\"]\n[Result \"0-1\"]\n\n1. e4 e5 2. Nf3 d6 3. Bc4 Bg4 4. Nc3 g6 5. Nxe5 Bxd1 6. Kxd1 dxe5 0-1\n";
        }
        std::string senc;
        for (unsigned char c : sp.string()) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') senc += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); senc += b; } }
        std::stringstream in12, out12;
        in12 << "1 open " << senc << "\n2 style sharp\n3 style solid\n4 style nobody\n5 style\n6 filter beauty=2\n7 rows 0 10\n8 filter beauty=3\n"
             << "9 filter beauty=7\n10 filter sac=2\n11 rows 0 10\n12 waittree 30000\n13 style sharp\n14 filter beauty=1\n15 rows 0 10\nquit\n";
        rs::db::run(in12, out12);
        const std::string o12 = out12.str();
        auto e12 = [&](int i, size_t k) { auto e = reply_of(o12, i).end; return e.size() > k ? e[k] : std::string("?"); };
        auto row = [&](int i, const std::string& type, const std::string& key) {
            for (auto& f : reply_of(o12, i).rows) if (f[1] == type && f.size() > 2 && f[2] == key) return f;
            return std::vector<std::string>{};
        };
        auto join = [](const std::vector<std::string>& f, size_t from) { std::string s; for (size_t k = from; k < f.size(); ++k) s += (k > from ? "/" : "") + f[k]; return s; };
        // sg <grp> n w d l decPlies decN drawPlies drawN shortDec shortDraw sacOwn sacOpp oppCastle ksOwn ksOpp queensEarly egN egScore2 egKnown
        const auto sa = row(2, "sg", "all"), sb = row(3, "sg", "all"), base = row(2, "sg", "base");
        CHECK(join(sa, 3) == "2/1/0/1/25/2/0/0/2/0/1/0/0/0/0/0/0/0/0", "style: Sharp's two games [" + join(sa, 3) + "]");
        CHECK(join(sb, 3) == "2/0/2/0/0/0/14/2/0/2/0/0/0/0/0/1/0/0/0", "style: Solid's two short draws, one with an early queen trade [" + join(sb, 3) + "]");
        CHECK(!base.empty() && base[3] == "8" && base[4] == "2" && base[6] == "2" && base[5] == "4" && base[14] == "1", "style: the database counted from both sides");
        CHECK(row(2, "sg", "w").size() > 3 && row(2, "sg", "w")[3] == "2" && row(2, "sg", "b")[3] == "0", "style: by colour");
        CHECK(row(2, "rk", "").size() == 3, "style: no risk index under 20 games");
        CHECK(join(row(2, "seg", "none"), 2) == "none/2/1/0/1" && join(row(2, "sl", "30"), 2) == "30/2/1/0/1", "style: endgames and lengths");
        const auto beauty = row(2, "sb", "0");
        CHECK(beauty.size() > 8 && beauty[3] == "2" && beauty[4] == "9" && beauty[5] == "8", "beauty: Legal's mate, 9 points, two stars, the sacrifice at 5.Nxe5 (ply 8)");
        CHECK(e12(2, 3) == "Sharp, Sam" && e12(2, 4) == "2", "style: name and games");
        CHECK(e12(4, 2) == "ok" && e12(4, 4) == "0", "style: a player with no games");
        CHECK(e12(5, 2) == "err", "style: no player");
        CHECK(e12(6, 3) == "1" && reply_of(o12, 7).rows.size() == 1 && reply_of(o12, 7).rows[0][13] == "8", "beauty=2: the game, opened at the sacrifice");
        CHECK(e12(8, 3) == "0", "beauty=3: none");
        CHECK(e12(9, 2) == "err", "beauty: out of range refused");
        CHECK(e12(10, 3) == "1", "sac=2 unchanged: the lost game does not count");
        std::vector<std::string> s2, s13;
        for (auto& f : reply_of(o12, 2).rows) s2.push_back(join(f, 1));
        for (auto& f : reply_of(o12, 13).rows) s13.push_back(join(f, 1));
        CHECK(s2 == s13, "style: same from the file and from the move cache");
        CHECK(e12(14, 3) == "1" && reply_of(o12, 15).rows[0][13] == "8", "beauty from the move cache");

        // Round 12b: the baseline of the whole database is counted once and reused for the next player until the
        // games change
        std::stringstream in12b, out12b;
        in12b << "1 open " << senc << "\n2 style sharp\n3 style solid\n4 delete 0\n5 style solid\n6 undelete 0\n7 style solid\nquit\n";
        rs::db::run(in12b, out12b);
        const std::string o12b = out12b.str();
        auto rows_of = [&](const std::string& o, int i) { std::vector<std::string> v; for (auto& f : reply_of(o, i).rows) v.push_back(join(f, 1)); return v; };
        auto base_of = [&](const std::string& o, int i) { for (auto& f : reply_of(o, i).rows) if (f[1] == "sg" && f.size() > 3 && f[2] == "base") return f; return std::vector<std::string>{}; };
        CHECK(rows_of(o12b, 3) == rows_of(o12, 3), "style baseline reused: the second player's report is unchanged");
        const auto b5 = base_of(o12b, 5);
        CHECK(!b5.empty() && b5[3] == "6", "style baseline counted again after a delete (3 games, both sides) [" + (b5.empty() ? "" : b5[3]) + "]");
        CHECK(rows_of(o12b, 7) == rows_of(o12, 3), "style baseline counted again after undelete: as before");
    }

    // Speed classes (filter tc=): from TimeControl, or from the Event name when the tag is missing
    {
        const std::string tp = (dir / "tc.pgn").string();
        {
            std::ofstream o(tp, std::ios::binary);
            auto g = [&](const char* ev, const char* tc) {
                o << "[Event \"" << ev << "\"]\n[White \"A\"]\n[Black \"B\"]\n[Result \"*\"]\n";
                if (*tc) o << "[TimeControl \"" << tc << "\"]\n";
                o << "\n1. e4 *\n\n";
            };
            g("Rated Bullet game", "60+0"); // bullet: on a chess site the number is in seconds
            g("x", "180+2");                // blitz (180 + 80 = 260 s)
            g("x", "600+5");                // rapid
            g("x", "40/5400+30:1800+30");   // classical; the first period counts
            g("x", "1/86400");              // correspondence (a day per move)
            g("Rated Blitz game", "");      // blitz from the Event name
            g("Club game", "?");            // unknown
        }
        std::string te; for (unsigned char c : tp) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') te += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); te += b; } }
        std::stringstream in, out;
        in << "1 open " << te << "\n2 filter tc=bullet\n3 filter tc=blitz\n4 filter tc=rapid,classical\n"
              "5 filter tc=correspondence\n6 filter tc=nonsense\n7 filter tc=unknown\n8 filter\n9 sort Time -1\n10 rows 0 9\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        auto n = [&](int id) { auto r = reply_of(ot, id); return r.end.size() > 3 ? r.end[3] : std::string("?"); };
        CHECK(n(1) == "7", "tc: 7 games");
        CHECK(n(2) == "1", "tc: one bullet game [" + n(2) + "]");
        CHECK(n(3) == "2", "tc: two blitz games, one named in the Event [" + n(3) + "]");
        CHECK(n(4) == "2", "tc: rapid or classical [" + n(4) + "]");
        CHECK(n(5) == "1", "tc: one correspondence game [" + n(5) + "]");
        CHECK(n(7) == "1", "tc: games without a known class [" + n(7) + "]");
        {
            auto rows = reply_of(ot, 10).rows;
            CHECK(rows.size() == 7 && rows[0].size() > 16 && rows[0][15] == "90+30" && rows[0][16] == "classical", "tc: longest game first, with its time control");
            CHECK(rows.size() == 7 && rows[6].size() > 16 && rows[6][15].empty() && rows[6][16].empty(), "tc: the unknown one last");
            const auto f = reply_of(ot, 8).end;
            CHECK(f.size() > 4 && f[4] == "0", "filter: no game with a medal");
        }
        CHECK(n(6) == "7", "tc: an unknown class does not filter [" + n(6) + "]");
    }

    // time controls as arbiters type them, taken from the shipped database
    {
        struct T { const char* tag; bool online; const char* want; uint8_t speed; };
        using namespace rs::db;
        const T cases[] = {
            {"90+30", false, "90+30", SPEED_CLASSICAL}, {"3+2", false, "3+2", SPEED_BLITZ}, {"15+10", false, "15+10", SPEED_RAPID},
            {"25+10", false, "25+10", SPEED_RAPID}, {"45+10", false, "45+10", SPEED_RAPID}, {"45+15", false, "45+15", SPEED_CLASSICAL},
            {"60+30", false, "60+30", SPEED_CLASSICAL}, {"5400+30", false, "90+30", SPEED_CLASSICAL}, {"180+2", false, "3+2", SPEED_BLITZ},
            {"40/5400+30:1800+30", false, "90+30", SPEED_CLASSICAL}, {"40/90 + 30 + 30s/move", false, "90+30", SPEED_CLASSICAL},
            {"3 mins +2 secs increment", false, "3+2", SPEED_BLITZ}, {"3'+2''", false, "3+2", SPEED_BLITZ}, {"15' + 10\"/move", false, "15+10", SPEED_RAPID},
            {"90'/40+30'/G+30''", false, "90+30", SPEED_CLASSICAL}, {"G:3 min + 2 seconds per move", false, "3+2", SPEED_BLITZ},
            {"40 in 100 f.b. 50 mins with 30 secs per move", false, "100+30", SPEED_CLASSICAL},
            {"40 moves in 100 minutes f.b. 50 minutes to complete the game with 30 seconds increment", false, "100+30", SPEED_CLASSICAL},
            {"90/40 + 30 min, 30 s/move", false, "90+30", SPEED_CLASSICAL}, {"1:30:30", false, "90+30", SPEED_CLASSICAL},
            {"1:30:00 +30", false, "90+30", SPEED_CLASSICAL}, {"1h30 + 30s", false, "90+30", SPEED_CLASSICAL},
            {"2x90min/40moves+30min+30s/move", false, "90+30", SPEED_CLASSICAL}, {"G/90; +30", false, "90+30", SPEED_CLASSICAL},
            {"90 minuta s dodatkom od 30 sekundi po potezu", false, "90+30", SPEED_CLASSICAL}, {"15 dakika + 10 saniye", false, "15+10", SPEED_RAPID},
            {"60+1", true, "1+1", SPEED_BULLET}, {"600+0", true, "10+0", SPEED_RAPID}, {"180", true, "3+0", SPEED_BLITZ}, {"30+0", true, "0:30+0", SPEED_BULLET},
            {"10+0.1", false, "0:10+0.1", SPEED_BULLET}, {"7.5+0.05", false, "0:07.5+0.05", SPEED_BULLET}, {"60.25+0.5", false, "1:00.25+0.5", SPEED_BULLET}, {"19.8+0", true, "0:19.8+0", SPEED_BULLET}, {"450+0.05", false, "7:30+0.05", SPEED_BLITZ}, {"400.5+1.5", false, "6:40+1.5", SPEED_BLITZ}, {"60+0.6", false, "1+0.6", SPEED_BULLET}, {"8+0.08", false, "0:08+0.08", SPEED_BULLET}, {"120+1.25", false, "2+1.25", SPEED_BULLET}, {"1/86400", true, "", SPEED_CORR}, {"-", true, "", SPEED_CORR}, {"?", false, "", SPEED_NONE},
            {"Torre Entel, Amunategui #20. Santiago", false, "", SPEED_NONE}, {"Rapid", false, "", SPEED_RAPID}, {"", false, "", SPEED_NONE},
            {"99999999999999999999+30", false, "", SPEED_CORR}, {"40/", false, "40+0", SPEED_RAPID},
        };
        for (const T& c : cases) {
            const TimeControl tc = parse_time_control(c.tag, c.online);
            const std::string got = time_control_str(tc.base, tc.inc);
            CHECK(got == c.want && tc.speed == c.speed, std::string("time control ") + c.tag + " [" + got + ", " + std::to_string(tc.speed) + "]");
        }
        CHECK(speed_in_text("Grand Rapids Open 2023") == SPEED_NONE && speed_in_text("World Rapid 2023") == SPEED_RAPID, "speed in text: Grand Rapids is a place");
        CHECK(is_online_game("https://lichess.org/abcdefgh", "x") && is_online_game("https://lichess.org/game/abcdefgh", "x") && !is_online_game("https://lichess.org/broadcast/x", "x"), "online game or relayed one");
    }

    // Spellings of names: "names" groups the spellings of one player, "rename" rewrites the tags, "save" keeps them
    {
        const std::string tp = (dir / "names.pgn").string();
        {
            std::ofstream o(tp, std::ios::binary);
            auto g = [&](const char* w, const char* b, const char* date) {
                o << "[Event \"x\"]\n[Date \"" << date << "\"]\n[White \"" << w << "\"]\n[Black \"" << b << "\"]\n[Result \"1-0\"]\n\n1. e4 e5 1-0\n\n";
            };
            for (int i = 0; i < 6; ++i) g("Carlsen, Magnus", "Kramnik, Vladimir", "2014.01.01");
            g("Carlsen, M", "Kramnik, Vladimir", "2010.01.01");
            g("Magnus Carlsen", "Kranmik, Vladimir", "2012.01.01");
            g("Ivanova, Anna", "Ivanov, Sergey", "2012.01.01");
            g("Say \\\"Hi\\\", Bob", "?", "2012.01.01");
        }
        std::string te; for (unsigned char c : tp) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') te += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); te += b; } }
        std::stringstream in, out;
        in << "1 open " << te << "\n2 names\n"
              "3 rename Carlsen%2C%20Magnus Carlsen%2C%20M Magnus%20Carlsen\n"
              "4 rename Kramnik%2C%20Vladimir Kranmik%2C%20Vladimir\n"
              "5 names\n6 players n 50\n"
              "7 rename Carlsen%2C%20Magnus Nobody\n"
              "8 rename Bob%20%22B%22%20Smith Say%20%22Hi%22%2C%20Bob\n9 game 9\n"
              "10 save " << te << "\n11 players n 50\n12 rename\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        auto end = [&](int id) { auto r = reply_of(ot, id); return r.end.size() > 3 ? r.end[3] : std::string("?"); };
        auto r2 = reply_of(ot, 2);
        CHECK(end(2) == "2", "names: two groups [" + end(2) + "]");
        bool carlsen_first = false, kram = false, ivanova = false;
        for (const auto& f : r2.rows) {
            if (f.size() < 8) continue;
            if (f[4] == "Carlsen, Magnus" && f[5] == "6") carlsen_first = true;
            if (f[4] == "Kranmik, Vladimir") kram = true;
            if (f[4] == "Ivanova, Anna" || f[4] == "Ivanov, Sergey") ivanova = true;
        }
        CHECK(carlsen_first, "names: Carlsen, Magnus with 6 games");
        CHECK(r2.rows.size() >= 5 && r2.rows[0].size() >= 8 && r2.rows[0][4] == "Carlsen, Magnus", "names: the suggested spelling first");
        CHECK(kram, "names: the typing error Kranmik is found");
        CHECK(!ivanova, "names: Ivanov and Ivanova are not grouped");
        CHECK(end(3) == "2", "rename: two games of Carlsen [" + end(3) + "]");
        CHECK(end(4) == "1", "rename: one game of Kranmik [" + end(4) + "]");
        CHECK(end(5) == "0", "names: no groups after renaming [" + end(5) + "]");
        auto pl = [&](int id, const std::string& name) {
            for (const auto& f : reply_of(ot, id).rows) if (f.size() > 3 && f[2] == name) return f[3];
            return std::string("-");
        };
        CHECK(pl(6, "Carlsen, Magnus") == "8", "players: Carlsen, Magnus has 8 games [" + pl(6, "Carlsen, Magnus") + "]");
        CHECK(pl(6, "Kramnik, Vladimir") == "8", "players: Kramnik has 8 games");
        CHECK(pl(6, "Carlsen, M") == "-", "players: the short form is gone");
        CHECK(end(7) == "0", "rename: an unknown name changes nothing");
        CHECK(end(8) == "1", "rename: a name with quotes and a comma");
        bool esc = false;
        for (const auto& f : reply_of(ot, 9).rows) if (f.size() > 2 && f[2].find("[White \"Bob \\\"B\\\" Smith\"]") != std::string::npos) esc = true;
        CHECK(esc, "rename: quotes are escaped in the tag");
        CHECK(end(10) == "10", "save: 10 games [" + end(10) + "]");
        CHECK(pl(11, "Carlsen, Magnus") == "8" && pl(11, "Bob \"B\" Smith") == "1", "after save the new spellings are in the file");
        auto r12 = reply_of(ot, 12);
        CHECK(r12.end.size() > 2 && r12.end[2] == "err", "rename without names is an error");
    }

    // "renameall": many players in one pass, the same file as one "rename" after the other, and one journal line
    {
        const fs::path rdir = dir / "renameall";
        fs::create_directories(rdir);
        auto pe = [](const std::string& v) { std::string r; for (unsigned char c : v) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') r += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); r += b; } } return r; };
        auto write = [&](const fs::path& p) {
            std::ofstream o(p, std::ios::binary);
            const char* who[] = {"Aa, B", "Aa, Bert", "Cc, D", "Cc, Dora", "Say \\\"Hi\\\", Bob", "Zz, Y"};
            for (int i = 0; i < 60; ++i)
                o << "[Event \"x\"]\n[White \"" << who[i % 6] << "\"]\n[Black \"" << who[(i / 6) % 6] << "\"]\n[Result \"1-0\"]\n\n1. e4 e5 {White \"Aa, B\"} 1-0\n\n";
        };
        auto run = [&](const std::string& cmds) { std::stringstream in(cmds), out; rs::db::run(in, out); return out.str(); };
        auto bytes = [](const fs::path& p) { std::ifstream f(p, std::ios::binary); std::stringstream b; b << f.rdbuf(); return b.str(); };
        const fs::path one = rdir / "one.pgn", all = rdir / "all.pgn", crash = rdir / "crash.pgn";
        write(one); write(all); write(crash);
        const std::string cache = "90 cachedir " + pe((rdir / "cache").string()) + "\n";
        run("1 open " + pe(one.string()) + "\n2 rename Aa%2C%20Bert Aa%2C%20B\n3 rename Cc%2C%20Dora Cc%2C%20D\n4 rename Bob%20%22B%22 Say%20%22Hi%22%2C%20Bob\n5 save " + pe(one.string()) + "\nquit\n");
        const std::string groups = pe("Aa, Bert\tAa, B\nCc, Dora\tCc, D\tNobody\nBob \"B\"\tSay \"Hi\", Bob\n");
        std::string o = run("1 open " + pe(all.string()) + "\n2 putchunk " + groups + "\n3 renameall\n4 save " + pe(all.string()) + "\n5 renameall\nquit\n");
        auto r3 = reply_of(o, 3), r5 = reply_of(o, 5);
        // 60 games with six names on each side; only the games among the three kept names stay as they were
        CHECK(r3.end.size() > 3 && r3.end[2] == "ok" && r3.end[3] == "45", "renameall: 45 games changed [" + (r3.end.size() > 3 ? r3.end[3] : std::string("?")) + "]");
        CHECK(r5.end.size() > 2 && r5.end[2] == "err", "renameall without names is an error");
        CHECK(bytes(one) == bytes(all) && bytes(all).find("{White \"Aa, B\"}") != std::string::npos, "renameall writes the same file as single renames and leaves the moves alone");
        run(cache + "1 open " + pe(crash.string()) + "\n2 putchunk " + groups + "\n3 renameall\n");
        o = run(cache + "1 open " + pe(crash.string()) + "\n2 recover apply\n3 save " + pe(crash.string()) + "\nquit\n");
        CHECK(bytes(crash) == bytes(all), "renameall comes back from the journal after a crash");
    }

    // Repertoire scan: where the games leave a repertoire sent with putchunk
    {
        const std::string tp = (dir / "rep.pgn").string();
        {
            std::ofstream o(tp, std::ios::binary);
            auto g = [&](const char* moves, const char* res, const char* extra = "") {
                o << "[Event \"x\"]\n[White \"A\"]\n[Black \"B\"]\n[Result \"" << res << "\"]\n" << extra << "\n" << moves << " " << res << "\n\n";
            };
            g("1. e4 e6 2. d4 d5", "1-0"); g("1. e4 e6 2. d4 d5", "0-1"); g("1. e4 e6 2. d4 d5", "1/2-1/2");
            g("1. e4 c5 2. Nf3 d6", "1-0");
            g("1. e4 e5 2. Nf3 Nf6 3. Nxe5 d6", "1-0"); g("1. e4 e5 2. Nf3 Nf6 3. Nxe5 d6", "1-0");
            g("1. d4 d5", "1/2-1/2");
            g("1. e4 e5 2. Nf3 Nc6 3. Bb5 a6", "1-0");
            g("1. e4 d5", "0-1");
            g("1. e4 e6", "1-0", "[FEN \"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1\"]\n[SetUp \"1\"]\n");
        }
        std::string te; for (unsigned char c : tp) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') te += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); te += b; } }
        auto enc = [](const std::string& x) { std::string r; for (unsigned char c : x) { if (std::isalnum(c) || c == '/' || c == '.' || c == '-') r += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); r += b; } } return r; };
        const std::string white_rep =
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1\te2e4\n"
            "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1\tc7c5 e7e5\n"
            "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq e6 0 2\tg1f3\n"
            "rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2\tb8c6 g8f6\n"
            "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3\tf1b5\n"
            "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/RNBQKBNR w KQkq c6 0 2\tg1f3\n";
        const std::string black_rep =
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1\te2e4 d2d4\n"
            "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1\tc7c5\n"
            "rnbqkbnr/pppppppp/8/8/3P4/8/PPP1PPPP/RNBQKBNR b KQkq d3 0 1\tg8f6\n";
        std::stringstream in, out;
        in << "1 open " << te << "\n2 waittree 5000\n";
        // the repertoire in two chunks, as the app sends it
        in << "3 putchunk " << enc(white_rep.substr(0, 100)) << "\n4 putchunk " << enc(white_rep.substr(100)) << "\n5 repscan w 50\n";
        in << "6 putchunk " << enc(black_rep) << "\n7 repscan b\n8 repscan x\n9 repscan w\n";
        in << "10 filter q=nobody\n11 putchunk " << enc(white_rep) << "\n12 repscan w\n";
        in << "13 filter\n14 putchunk " << enc(white_rep) << "\n15 repscan w 50 1000\n16 putchunk " << enc(white_rep) << "\n17 repscan w 50 5\n";
        // a repertoire from these games: with nothing prepared, on top of white_rep, for Black after 1.e4, and wrong requests
        in << "30 repbuild w 20 3 played 2000 50\n31 putchunk " << enc(white_rep) << "\n32 repbuild w 20 3 played 2000 50\n";
        in << "33 repbuild b 20 2 played 2000 50 e2e4\n34 repbuild x 20 3 played 2000 50\n35 repbuild w 20 3 best 2000 50\n36 repbuild w 20 3 played 2000 50 e2e5\n";
        in << "37 repbuild w 20 3 played 2000 50 a2a3\n38 repbuild w 20 1 played 2000 50 e2e4 e7e5\n39 repbuild w 20 3 played 2000 1\n40 repbuild w 20\n41 repbuild w 0 -5 played 0 999999999\n";
        in << "18 putchunk " << enc(white_rep) << "\n19 prep w B\n20 prep w nobody\n21 prep x B\n22 prep w B\n23 filter black=B exact=1 any=0 pos=" << enc("rnbqkbnr/pppp1ppp/4p3/8/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2") << "\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        auto r5 = reply_of(ot, 5);
        auto info = [&](const Reply& r) { std::string x; for (size_t i = 3; i < r.end.size(); ++i) { if (i > 3) x += ' '; x += r.end[i]; } return x; };
        // games entered plies*10 holes line-ends own
        CHECK(info(r5) == "9 8 25 6 2 1", "repscan w: summary [" + info(r5) + "]");
        CHECK(r5.rows.size() == 3, "repscan w: three holes [" + std::to_string(r5.rows.size()) + "]");
        if (r5.rows.size() == 3) {
            const auto& a = r5.rows[0]; const auto& b = r5.rows[1]; const auto& c = r5.rows[2];
            CHECK(a.size() >= 10 && a[2] == "1" && a[5] == "e7e6" && a[6] == "3" && a[7] == "3" && a[8] == "3" && a[4] == "e2e4", "repscan: 1...e6 not prepared, 3 games, 1.5 points");
            CHECK(b.size() >= 10 && b[2] == "2" && b[5] == "f3e5" && b[6] == "2" && b[4] == "e2e4 e7e5 g1f3 g8f6" && b[9] == "f3e5:2", "repscan: 2...Nf6 prepared without an answer, 3.Nxe5 played");
            CHECK(c.size() >= 10 && c[2] == "1" && c[5] == "d7d5" && c[6] == "1" && c[7] == "0", "repscan: 1...d5 not prepared, lost");
            CHECK(a.size() >= 10 && a[9] == "d2d4:3", "repscan: after 1...e6 the games went on with 2.d4 [" + (a.size() > 9 ? a[9] : "") + "]");
            CHECK(c.size() >= 10 && c[9].empty(), "repscan: 1...d5 ended the game, no reply listed");
            CHECK(a.size() >= 4 && a[3].rfind("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b", 0) == 0, "repscan: the FEN of the hole [" + (a.size() > 3 ? a[3] : "") + "]");
        }
        auto r7 = reply_of(ot, 7);
        CHECK(info(r7) == "9 9 11 0 1 8", "repscan b: summary [" + info(r7) + "]");
        auto r8 = reply_of(ot, 8);
        CHECK(r8.end.size() > 2 && r8.end[2] == "err", "repscan: a bad colour is an error");
        auto r9 = reply_of(ot, 9);
        CHECK(r9.end.size() > 2 && r9.end[2] == "err", "repscan: no repertoire sent is an error");
        auto r12 = reply_of(ot, 12);
        CHECK(info(r12) == "0 0 0 0 0 0" && r12.rows.empty(), "repscan: an empty filtered list [" + info(r12) + "]");
        // with a goal: of the 8 games after 1.e4, 3 go on with e6, 3 with e5 (of these 2 Nf6 and 1 Nc6), 1 with c5 and
        // 1 with d5. Every game leaves the repertoire once, so the shares add up to 1.
        auto r15 = reply_of(ot, 15);
        std::string seen;
        long sum = 0;
        for (const auto& x : r15.rows) if (x.size() >= 11) { seen += x[2] + ":" + x[5] + ":" + x[10] + " "; sum += std::stol(x[10]); }
        CHECK(r15.rows.size() == 5 && sum == 1000000 && seen.rfind("1:e7e6:375000 2:f3e5:250000 ", 0) == 0, "repscan with a goal: the shares [" + seen + "]");
        CHECK(seen.find("3:d7d6:125000 ") != std::string::npos && seen.find("3:a7a6:125000 ") != std::string::npos && seen.find("1:d7d5:125000 ") != std::string::npos, "repscan with a goal: the ends of lines [" + seen + "]");
        CHECK(info(r15) == info(r5), "repscan with a goal: the same summary [" + info(r15) + "]");
        CHECK(reply_of(ot, 17).rows.size() == 2, "repscan: only the gaps met once in 5 games");
        // rb rows: FEN, line, move, how it was found, games, points*2, known, cp, best, best cp, how often
        auto built = [&](int id) { std::string x; for (const auto& r : reply_of(ot, id).rows) if (r.size() >= 13 && r[1] == "rb") x += (r[3].empty() ? "-" : r[3]) + ">" + r[4] + ":" + r[5] + " "; return x; };
        // the engine's own moves are not named here: another network may choose others
        const std::string b30 = built(30), b32 = built(32);
        CHECK(info(reply_of(ot, 30)) == "9 0 0" && b30.rfind("->e2e4:games e2e4 e7e5>g1f3:games e2e4 e7e6>d2d4:games e2e4 c7c5>g1f3:games ", 0) == 0, "repbuild: from the games [" + b30 + "]");
        CHECK(info(reply_of(ot, 32)) == "9 4 0" && b32.rfind("->e2e4:kept e2e4 e7e5>g1f3:kept e2e4 e7e6>d2d4:games e2e4 c7c5>g1f3:kept ", 0) == 0 && b32.find("b8c6>f1b5:kept") != std::string::npos, "repbuild: prepared moves stay [" + b32 + "]");
        CHECK(built(33) == "e2e4>e7e5:games e2e4 e7e5 g1f3>g8f6:games ", "repbuild: for Black after 1.e4 [" + built(33) + "]");
        CHECK(built(39) == "->e2e4:games " && info(reply_of(ot, 39)) == "1 0 1", "repbuild: the limit of positions is reported");
        CHECK(info(reply_of(ot, 41)) == "1 0 0", "repbuild: numbers out of range are brought into it");
        auto refused = [&](int id, const char* why) { const auto r = reply_of(ot, id); return r.rows.empty() && r.end.size() > 3 && r.end[2] == "err" && r.end[3].rfind(why, 0) == 0; };
        CHECK(refused(34, "usage") && refused(35, "usage") && refused(40, "usage"), "repbuild: wrong requests");
        CHECK(refused(36, "illegal move e2e5") && refused(37, "No game of this") && refused(38, "The line is already"), "repbuild: first moves that cannot be built on");
        // Nobody reads the answers any more (the app was ended): the work stops like after a "cancel" and does not go on
        // for minutes. The same request is timed with a reader and with one that leaves when the building starts.
        struct Reader : std::stringbuf {
            bool leaves = false;
            int sync() override { return leaves && str().find("2\tend") != std::string::npos ? -1 : 0; }
        };
        auto seconds = [&](bool leaves) {
            Reader buf;
            buf.leaves = leaves;
            std::ostream to(&buf);
            std::stringstream ask;
            ask << "1 open " << te << "\n2 waittree 5000\n3 repbuild w 20 3 played 1000000 50\nquit\n";
            const auto t0 = std::chrono::steady_clock::now();
            rs::db::run(ask, to);
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        };
        const double read = seconds(false), left = seconds(true);
        CHECK(left < read / 2, "repbuild: without a reader it stops [" + std::to_string(left) + " s, with one " + std::to_string(read) + " s]");
        // preparation: all ten games are against B, who has Black. The game from a set-up position counts too.
        auto r19 = reply_of(ot, 19);
        std::string g19;
        size_t lines = 0;
        for (const auto& x : r19.rows) {
            if (x[1] == "gap" && x.size() >= 12) g19 += x[2] + ":" + x[4] + ":" + x[5] + ":" + x[6] + " ";
            lines += x[1] == "line";
        }
        CHECK(info(r19).rfind("B 10 2 2 6 0 0 0 0 1000000 0", 0) == 0, "prep: summary [" + info(r19) + "]");
        CHECK(g19.rfind("1:e2e4 e7e6:444444:4 ", 0) == 0, "prep: 1...e6 in 4 of 9 games [" + g19 + "]");
        CHECK(g19.find("2:e2e4 e7e5 g1f3 g8f6:222222:2 ") != std::string::npos && g19.find("3:e2e4 c7c5 g1f3 d7d6:111111:1 ") != std::string::npos, "prep: no answer, end of a line [" + g19 + "]");
        CHECK(lines > 0, "prep: lines to expect");
        CHECK(info(reply_of(ot, 23)) == "4 0", "prep: the filter lists the games behind a number [" + info(reply_of(ot, 23)) + "]");
        CHECK(reply_of(ot, 20).rows.empty() && reply_of(ot, 20).end.size() > 3 && reply_of(ot, 20).end[3].empty(), "prep: nobody of this name");
        CHECK(reply_of(ot, 21).end.size() > 2 && reply_of(ot, 21).end[2] == "err", "prep: a bad colour is an error");
        size_t gaps22 = 0;
        for (const auto& x : reply_of(ot, 22).rows) gaps22 += x[1] == "gap";
        CHECK(gaps22 == 0 && !reply_of(ot, 22).rows.empty(), "prep: without a repertoire there are lines and no gaps");
    }

    // ---- one player in several spellings: a comma, full stops and capitals make no other player, another word does
    {
        const fs::path f = dir / "spellings.pgn";
        std::ofstream(f) << "[White \"Gukesh D\"]\n[Black \"X\"]\n[Result \"1-0\"]\n\n1. e4 e5 1-0\n\n"
            "[White \"X\"]\n[Black \"Gukesh, D.\"]\n[Result \"0-1\"]\n\n1. e4 c5 0-1\n\n"
            "[White \"X\"]\n[Black \"Gukesh D\"]\n[Result \"1/2-1/2\"]\n\n1. d4 d5 1/2-1/2\n\n"
            "[White \"GUKESH.D\"]\n[Black \"X\"]\n[Result \"0-1\"]\n\n1. c4 e5 0-1\n\n"
            "[White \"Gukesh Dommaraju\"]\n[Black \"X\"]\n[Result \"1-0\"]\n\n1. b3 e5 1-0\n\n";
        std::stringstream in, out;
        in << "1 open " << f.string() << "\n2 prep w Gukesh%2C%20D\n3 filter white=gukesh%20d exact=1\n4 filter\n5 players n 10\n6 report Gukesh%20D\n"
              "7 prep w %2C\n8 filter white=Gukesh%2C%20D\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        auto r2 = reply_of(ot, 2), r5 = reply_of(ot, 5);
        CHECK(r2.end.size() > 7 && r2.end[3] == "Gukesh D" && r2.end[4] == "2" && r2.end[5] == "1" && r2.end[6] == "1", "spellings: both games with Black");
        CHECK(reply_of(ot, 3).end.size() > 3 && reply_of(ot, 3).end[3] == "4", "spellings: the filter for one player lists all four");
        CHECK(r5.rows.size() == 3 && r5.rows[1].size() > 3 && r5.rows[1][2] == "Gukesh D" && r5.rows[1][3] == "4", "spellings: one row in the list of players");
        auto r6 = reply_of(ot, 6);
        CHECK(!r6.rows.empty() && r6.rows.back().size() > 3 && r6.rows.back()[1] == "name" && r6.rows.back()[3] == "4", "spellings: the player report");
        CHECK(reply_of(ot, 7).rows.empty(), "spellings: a comma alone finds nobody");
        CHECK(reply_of(ot, 8).end.size() > 3 && reply_of(ot, 8).end[3] == "1", "spellings: a search as text stays literal");
    }

    // ---- sorting by interest: a win with a sacrifice by the lower rated side comes first, a short draw last
    {
        const fs::path f = dir / "interest.pgn";
        std::ofstream(f) << "[White \"A\"]\n[Black \"B\"]\n[Result \"1/2-1/2\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 1/2-1/2\n\n"
            "[White \"C\"]\n[Black \"D\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bc4 Nf6 4. d3 Be7 5. O-O O-O 6. Re1 d6 7. c3 a6 8. a4 h6 1-0\n\n"
            "[White \"Morphy\"]\n[WhiteElo \"2400\"]\n[Black \"Duke\"]\n[BlackElo \"2650\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Nf3 d6 3. d4 Bg4 4. dxe5 Bxf3 5. Qxf3 dxe5 6. Bc4 Nf6 7. Qb3 Qe7 8. Nc3 c6 "
            "9. Bg5 b5 10. Nxb5 cxb5 11. Bxb5+ Nbd7 12. O-O-O Rd8 13. Rxd7 Rxd7 14. Rd1 Qe6 15. Bxd7+ Nxd7 16. Qb8+ Nxb8 17. Rd8# 1-0\n\n";
        std::stringstream in, out;
        in << "1 open " << f.string() << "\n2 rows 0 3\n3 sort Interest -1\n4 rows 0 3\n5 sort Interest 1\n6 rows 0 1\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        auto r2 = reply_of(ot, 2), r4 = reply_of(ot, 4), r6 = reply_of(ot, 6);
        CHECK(r2.rows.size() == 3 && r2.rows[0].back().empty(), "interest: no score before the list is sorted by it");
        CHECK(r4.rows.size() == 3 && r4.rows[0][5] == "Morphy" && r4.rows[1][5] == "C" && r4.rows[2][5] == "A", "interest: order");
        CHECK(r4.rows.size() == 3 && std::stoi(r4.rows[0].back()) >= 50 && r4.rows[2].back() == "0", "interest: scores " + (r4.rows.empty() ? "" : r4.rows[0].back()));
        CHECK(r6.rows.size() == 1 && r6.rows[0][5] == "A", "interest: the other way round");
    }

    // ---- a game comes whole out of "game": tabs between the moves, and a line too long for one reply
    {
        const fs::path f = dir / "tabs.pgn";
        std::string longer;
        for (int i = 0; i < 2000; ++i) longer += "{a comment that makes the line long, " + std::to_string(i) + "} " + (i % 2 ? "Ng8 Ng1 " : "Nf6 Nf3 ");
        { std::ofstream o(f, std::ios::binary); o << "[White \"A\"]\n[Black \"B\"]\n\n1. e4\te5 2. Nf3\tNc6 *\n\n[White \"C\"]\n[Black \"D\"]\n\n" << longer << "*\n"; }
        std::stringstream in, out;
        in << "1 open " << f.string() << "\n2 game 0\n3 game 1\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        auto text = [&](int id) { std::string r; for (const auto& row : reply_of(ot, id).rows) r += (row.size() > 2 ? row[2] : std::string()) + "\n"; return r; };
        CHECK(text(2).find("1. e4 e5 2. Nf3 Nc6 *") != std::string::npos, "game: a tab in the moves does not cut the game");
        std::string got = text(3), want = longer + "*";
        std::replace(got.begin(), got.end(), '\n', ' ');
        auto squeeze = [](const std::string& x) { std::string r; for (char c : x) if (c != ' ') r += c; return r; };
        CHECK(squeeze(got).find(squeeze(want)) != std::string::npos, "game: a long line keeps every move");
        int parts = 0;
        bool whole = true;
        for (const auto& row : reply_of(ot, 3).rows) {
            if (row.size() < 3 || row[2].size() < 1000) continue;
            ++parts;
            const size_t at = want.find(row[2]);
            if (at == std::string::npos || (at + row[2].size() < want.size() && want[at + row[2].size()] != ' ')) whole = false;
        }
        CHECK(whole && parts >= 3, "game: the parts end between words");
    }

    // ---- the opening book viewer
    {
        auto enc = [](const std::string& x) { std::string r; for (unsigned char c : x) { if (std::isalnum(c) || c == '/' || c == '.' || c == '-') r += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); r += b; } } return r; };
        const std::string start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
        const std::string castle = "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1";
        const std::string file = (dir / "book \xC5\x9F.bin").string(), bad = (dir / "bad.bin").string();
        { std::ofstream f(bad, std::ios::binary); for (int i = 0; i < 64; ++i) f.put(char(255 - i)); }
        std::stringstream in, out;
        in << "1 booknew\n2 bookset " << enc(start) << " e2e4 10\n3 bookset " << enc(start) << " d2d4 5\n4 bookset " << enc(start) << " e2e5 5\n"
           << "5 bookset " << enc(castle) << " e1g1 7\n6 bookmoves " << enc(castle) << "\n7 booksave " << enc(file) << "\n8 booknew\n"
           << "9 bookmoves " << enc(start) << "\n10 bookopen " << enc(file) << "\n11 bookset " << enc(start) << " d2d4 99999\n12 bookmoves " << enc(start) << "\n"
           << "13 bookset " << enc(start) << " e2e4 -1\n14 bookset " << enc(start) << " e2e4 -1\n15 bookmoves " << enc(start) << "\n16 bookopen " << enc(bad) << "\n17 bookmoves x\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        auto ok = [&](int id) { auto r = reply_of(ot, id); return r.end.size() > 2 && r.end[2] == "ok"; };
        CHECK(ok(2) && ok(3) && !ok(4), "book: an illegal move is refused");
        auto r6 = reply_of(ot, 6);
        CHECK(r6.rows.size() == 1 && r6.rows[0].size() > 3 && r6.rows[0][2] == "e1g1" && r6.rows[0][3] == "7", "book: castling is written and read as e1g1");
        CHECK(ok(7) && reply_of(ot, 9).rows.empty(), "book: saved, and a new book is empty");
        auto r10 = reply_of(ot, 10);
        CHECK(r10.end.size() > 4 && r10.end[3] == "3" && r10.end[4] == "2", "book: 3 moves in 2 positions after opening the file again");
        auto r12 = reply_of(ot, 12);
        CHECK(r12.rows.size() == 2 && r12.rows[0][2] == "e2e4" && r12.rows[1][3] == "65535", "book: a weight above 65535 is cut to it");
        CHECK(ok(13) && !ok(14) && reply_of(ot, 15).rows.size() == 1, "book: a move is taken out once");
        CHECK(!ok(16) && !ok(17), "book: a file that is not a book and a bad FEN are errors");
#ifdef __linux__
        // The core writes to "<book>.tmp" first. /dev/full takes no byte, like a full disk.
        std::error_code ec;
        fs::create_symlink("/dev/full", file + ".tmp", ec);
        const auto before = fs::file_size(file, ec);
        std::stringstream in2("1 bookopen " + enc(file) + "\n2 booksave " + enc(file) + "\nquit\n"), out2;
        rs::db::run(in2, out2);
        const auto r2 = reply_of(out2.str(), 2);
        CHECK(r2.end.size() > 2 && r2.end[2] == "err" && fs::file_size(file, ec) == before && !ec, "book: on a full disk the old book stays");
#endif
    }

    // move numbers whose dots stand apart or are one character, and moves written with both squares
    {
        const fs::path g = dir / "dots.pgn";
        const std::vector<std::string> same = {"1. e4 e5 2. Nf3 Nc6 3. Bb5 Nf6 4. O-O", "1. e4 1. ... e5 2. Nf3 2. ... Nc6 3. Bb5 ... Nf6 4. O-O", "1. e4 e5 2. Nf3 {x} 2\xE2\x80\xA6 Nc6 3. Bb5 3\xE2\x80\xA6Nf6 4. O-O",
                                               "1. e2e4 e7e5 2. g1f3 b8c6 3. f1b5 g8f6 4. e1g1"};
        { std::ofstream o(g, std::ios::binary); for (const auto& m : same) o << "[White \"A\"]\n[Black \"B\"]\n[Result \"*\"]\n\n" << m << " *\n\n"; }
        std::stringstream in, out;
        in << "1 open " << g.string() << "\n2 filter pos=r1bqkb1r%2Fpppp1ppp%2F2n2n2%2F1B2p3%2F4P3%2F5N2%2FPPPP1PPP%2FRNBQ1RK1%20b%20kq%20-%205%204\nquit\n";
        rs::db::run(in, out);
        const auto e = reply_of(out.str(), 2).end;
        CHECK(e.size() > 3 && e[3] == "4", "dots and squares: every game reaches the position [" + (e.size() > 3 ? e[3] : "") + "]");
        { std::ofstream o(g, std::ios::binary); o << "\xFF\xFE["; o.put(0); }
        std::stringstream in2("1 open " + g.string() + "\nquit\n"), out2;
        rs::db::run(in2, out2);
        const auto e2 = reply_of(out2.str(), 1).end;
        CHECK(e2.size() > 3 && e2[2] == "err" && e2[3].find("UTF-16") != std::string::npos, "a UTF-16 file is refused with the reason");
    }

    // Chess960: a step of the king and castling have the same squares in the usual notation, so the opening
    // report and the book write such castling as "king takes own rook"
    {
        const fs::path g = dir / "castle960.pgn";
        const std::string head = "[Event \"x\"]\n[Variant \"Chess960\"]\n[SetUp \"1\"]\n[FEN \"r4k1r/pppppppp/8/8/8/8/PPPPPPPP/R4K1R w KQkq - 0 1\"]\n[Result \"1-0\"]\n\n";
        std::ofstream(g, std::ios::binary) << head << "1. O-O O-O 1-0\n\n" << head << "1. Kg1 a6 1-0\n\n" << head << "1. O-O-O a6 1-0\n";
        const std::string at = "r4k1r%2Fpppppppp%2F8%2F8%2F8%2F8%2FPPPPPPPP%2FR4K1R%20w%20KQkq%20-%200%201";
        std::stringstream in, out;
        in << "1 open " << g.string() << "\n2 openrep " << at << "\n3 booknew\n4 bookset " << at << " f1h1 5\n5 bookset " << at << " f1g1 3\n6 bookmoves " << at << "\nquit\n";
        rs::db::run(in, out);
        auto moves = [&](int id, const char* tag) {
            std::set<std::string> got;
            for (auto& f : reply_of(out.str(), id).rows) if (f.size() > 3 && f[1] == tag) got.insert(f[2] + " " + f[3]);
            std::string all;
            for (const auto& x : got) all += x + ", ";
            return all;
        };
        CHECK(moves(2, "mv") == "f1a1 O-O-O, f1g1 Kg1, f1h1 O-O, ", "opening report: castling in Chess960: " + moves(2, "mv"));
        CHECK(moves(6, "move") == "f1g1 3, f1h1 5, ", "opening book: castling in Chess960: " + moves(6, "move"));

        rs::Position p;
        const rs::Move oo = rs::Move::make(rs::SQ_E1, rs::SQ_H1, rs::CASTLING);
        CHECK(p.set_fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1") && !p.unusual_castling() && p.uci_of(oo) == "e1g1" && p.is_uci(oo, "e1g1") && p.is_uci(oo, "e1h1"), "castling from the usual squares");
        CHECK(p.set_fen("r3k1r1/8/8/8/8/8/8/R3K2R w KQkq - 0 1") && p.unusual_castling(), "a rook on g8 makes it Chess960");
        CHECK(p.set_fen("r4k1r/8/8/8/8/8/8/R3K2R w KQ - 0 1") && !p.unusual_castling(), "a king that cannot castle may stand anywhere");
    }

    // pzmine: the first games of the list are written to a file, and the mate in one of the second game is found
    {
        const fs::path g = dir / "mine.pgn", part = dir / "part.pgn";
        {
            std::ofstream o(g, std::ios::binary);
            o << "[White \"A\"]\n[Black \"B\"]\n[Result \"*\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O Be7 6. Re1 b5 7. Bb3 d6 *\n\n"
                 "[Event \"Cup\"]\n[White \"Reti\"]\n[Black \"Tartakower\"]\n[Date \"1910.01.01\"]\n[Result \"1-0\"]\n\n"
                 "1. e4 c6 2. d4 d5 3. Nc3 dxe4 4. Nxe4 Nf6 5. Qd3 e5 6. dxe5 Qa5+ 7. Bd2 Qxe5 8. O-O-O Nxe4 9. Qd8+ Kxd8 10. Bg5+ Kc7 11. Bd8# 1-0\n\n"
                 "[White \"C\"]\n[Black \"D\"]\n[Result \"*\"]\n\n1. d4 d5 *\n\n"
                 "[White \"E\"]\n[Black \"F\"]\n[Result \"*\"]\n\n1. c4 e5 *\n";
        }
        auto pe = [](const std::string& x) { std::string e; for (unsigned char c : x) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; };
        std::stringstream in, out;
        in << "1 open " << pe(g.string()) << "\n2 export " << pe(part.string()) << " 3\n3 pzmine " << pe(part.string()) << " 60000 3\n4 pzmine " << pe((dir / "none.pgn").string()) << "\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        auto e = reply_of(ot, 2);
        CHECK(e.end.size() > 3 && e.end[2] == "ok" && e.end[3] == "3", "export: at most three games");
        auto r = reply_of(ot, 3);
        CHECK(r.end.size() > 5 && r.end[2] == "ok" && r.end[3] == "2" && r.end[5] == "1", "pzmine: two games searched, one too short");
        bool reti = false;
        for (auto& f : r.rows) if (f.size() == 12 && f[1] == "puzzle" && f[7] == "Reti" && f[4].find("d3d8") != std::string::npos && f[11] == "9" && f[6].find("mate") != std::string::npos) reti = true;
        CHECK(reti, "pzmine: 9.Qd8+ with mate is found, with the players and the move number");
        CHECK(ot.find("0\tprogress\tmine\t3\t3") != std::string::npos, "pzmine: progress counts the short game too");
        CHECK(reply_of(ot, 4).end.size() > 2 && reply_of(ot, 4).end[2] == "err", "pzmine: a missing file is an error");
    }

    // The puzzle set over the protocol: pzinfo lists the openings with their family, pzpick takes "op:" and sends
    // the opening and the Lichess game with every puzzle.
    {
        const fs::path csv = dir / "pz.csv", set = dir / "pz.rspz";
        {
            std::ofstream o(csv, std::ios::binary);
            o << "PuzzleId,FEN,Moves,Rating,RatingDeviation,Popularity,NbPlays,Themes,GameUrl,OpeningTags,DailyDate\n"
                 "pz001,r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3,g8f6 h5f7,700,75,95,5000,mate opening,https://lichess.org/game/787zsVup/black#6,Italian_Game Italian_Game_Classical_Variation,\n"
                 "pz002,r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3,g8f6 h5f7,710,75,95,5000,mate opening,https://lichess.org/game/F8M8OS71#6,Italian_Game,\n"
                 "pz003,6k1/p4ppp/8/8/8/8/5PPP/3R2K1 b - - 0 30,a7a6 d1d8,720,75,95,5000,mate endgame,https://lichess.org/game/EwHRkfas#60,,\n";
        }
        auto pe = [](const std::string& x) { std::string e; for (unsigned char c : x) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; };
        std::stringstream in, out;
        in << "1 pzimport " << pe(csv.string()) << " " << pe(set.string()) << " 1000\n2 pzopen " << pe(set.string()) << "\n3 pzinfo\n"
              "4 pzpick 10 0 4000 - 1 0\n5 pzpick 10 0 4000 - 1 0 op%3AItalian_Game\n6 pzpick 10 0 4000 - 1 0 op%3AItalian_Game_Classical_Variation\n"
              "7 pzpick 10 0 4000 - 1 0 op%3ANo_Such_Opening\n8 pzpick 10 0 4000 endgame 1 0 op%3AItalian_Game\nquit\n";
        rs::db::run(in, out);
        const std::string ot = out.str();
        CHECK(reply_of(ot, 1).end.size() > 3 && reply_of(ot, 1).end[3] == "3", "puzzles: three imported");
        std::string ops;
        for (auto& f : reply_of(ot, 3).rows) if (f.size() == 5 && f[1] == "opening") ops += f[2] + "=" + f[3] + "<" + f[4] + ";";
        CHECK(ops == "Italian_Game=2<;Italian_Game_Classical_Variation=1<Italian_Game;", "pzinfo: openings with count and family: " + ops);
        auto ids = [&](int id) { std::string v; for (auto& f : reply_of(ot, id).rows) if (f.size() == 11 && f[1] == "item") v += f[2] + ":" + f[9] + ":" + f[10] + ";"; return v; };
        const std::string all = ids(4);
        CHECK(all.find("pz001:Italian_Game_Classical_Variation:787zsVup;") != std::string::npos && all.find("pz002:Italian_Game:F8M8OS71;") != std::string::npos &&
              all.find("pz003::EwHRkfas;") != std::string::npos, "pzpick: opening and game in every row: " + all);
        CHECK(ids(5).find("pz001") != std::string::npos && ids(5).find("pz002") != std::string::npos && ids(5).find("pz003") == std::string::npos, "pzpick op: a family with its variation: " + ids(5));
        CHECK(ids(6) == "pz001:Italian_Game_Classical_Variation:787zsVup;", "pzpick op: one variation: " + ids(6));
        CHECK(ids(7).empty() && reply_of(ot, 7).end.size() > 2 && reply_of(ot, 7).end[2] == "ok", "pzpick op: an unknown opening gives no puzzle and no error");
        CHECK(ids(8).empty(), "pzpick op: theme and opening must both match");
    }

    // Safe saving (safefile.hpp): backups, restoring one, the note of an unfinished append, and the journal of
    // changes that were not saved
    {
        const fs::path sdir = dir / "safe dir";
        fs::remove_all(sdir);
        fs::create_directories(sdir);
        auto pe = [](const std::string& s) { std::string e; for (unsigned char c : s) { if (std::isalnum(c) || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; };
        auto four_games = [&](const fs::path& p) {
            std::ofstream o(p, std::ios::binary);
            for (int i = 1; i <= 4; ++i) o << "[Event \"E" << i << "\"]\n[White \"W" << i << "\"]\n[Black \"B\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Nf3 Nc6 1-0\n\n";
        };
        auto games_in = [&](const fs::path& p) {
            std::stringstream in, out;
            in << "1 filecount " << pe(p.string()) << "\nquit\n";
            rs::db::run(in, out);
            auto e = reply_of(out.str(), 1).end;
            return e.size() > 3 ? e[3] : std::string("?");
        };
        auto session = [&](const std::string& commands, bool quit = true) {
            std::stringstream in, out;
            in << "90 cachedir " << pe((sdir / "cache").string()) << "\n" << commands << (quit ? "quit\n" : "");
            rs::db::run(in, out);
            return out.str();
        };
        auto list_dir_empty = [&](const fs::path& d, const std::string& prefix) {
            std::error_code e2;
            for (auto& f : fs::directory_iterator(d, e2)) if (f.path().filename().string().rfind(prefix, 0) == 0) return false;
            return true;
        };
        auto info = [&](const std::string& o, int id, size_t k = 3) { auto e = reply_of(o, id).end; return e.size() > k ? e[k] : std::string("?"); };
        const fs::path db = sdir / "my games.pgn", bdir = sdir / "rsBase backups";
        const std::string dbe = pe(db.string());
        four_games(db);

        // a save with a backup: the file before the save is kept under a dated name
        std::string o = session("1 open " + dbe + "\n2 delete 0\n3 save " + dbe + " backup 2\n4 backups\n5 filter\n");
        CHECK(info(o, 3, 2) == "ok" && info(o, 3) == "3", "save with a backup: 3 games written [" + info(o, 3) + "]");
        const std::string first_backup = info(o, 3, 4);
        CHECK(first_backup.rfind("my games 2", 0) == 0 && first_backup.size() == std::string("my games 2026-12-17 03.45.12.pgn").size(), "the backup has a dated name [" + first_backup + "]");
        CHECK(games_in(db) == "3" && games_in(bdir / first_backup) == "4", "the database has 3 games, the backup the 4 from before");
        CHECK(reply_of(o, 4).rows.size() == 1 && info(o, 4) == "1", "backups: one row");
        CHECK(info(o, 5) == "3", "the saved file was reopened");
        CHECK(!fs::exists(fs::path(db.string() + ".rsdb-tmp")), "no temporary file is left");
        CHECK(o.find("0\tchanges\t1\n") != std::string::npos && o.rfind("0\tchanges\t0\n") > o.find("0\tchanges\t1\n"), "changes: 1 after the delete, 0 after the save");

        // only the newest n backups stay; two within one second get a counter
        o = session("1 open " + dbe + "\n2 delete 0\n3 save " + dbe + " backup 2\n4 delete 0\n5 save " + dbe + " backup 2\n6 backups\n");
        auto rows = reply_of(o, 6).rows;
        CHECK(rows.size() == 2, "two backups are kept [" + std::to_string(rows.size()) + "]");
        CHECK(rows.size() == 2 && games_in(bdir / rows[0][4]) == "2" && games_in(bdir / rows[1][4]) == "3", "newest first: the files with 2 and 3 games");
        CHECK(!fs::exists(bdir / first_backup), "the oldest backup was deleted");
        CHECK(games_in(db) == "1", "the database has one game left");

        // a save without "backup" keeps none; restore puts a backup back and keeps the present file as one
        const std::string older = rows.size() == 2 ? rows[1][2] : "";
        o = session("1 open " + dbe + "\n2 save " + dbe + "\n3 backups\n4 delete 0\n5 restore " + pe(older) + "\n6 filter\n7 backups\n8 restore nothing\n");
        CHECK(info(o, 2, 4).empty() && reply_of(o, 3).rows.size() == 2, "a plain save makes no backup");
        CHECK(info(o, 5, 2) == "ok" && info(o, 5) == "3" && info(o, 6) == "3" && games_in(db) == "3", "restore: the 3 games are back [" + info(o, 5) + "]");
        CHECK(reply_of(o, 7).rows.size() == 3, "the file from before the restore is a backup as well");
        CHECK(info(o, 8, 2) == "err", "restore: an unknown backup is refused");
        CHECK(o.rfind("0\tchanges\t0\n") > o.rfind("0\tchanges\t1\n"), "restore drops the unsaved delete");

        // the backup cannot be made (a file stands where the folder should be): nothing is changed
        const fs::path lone = sdir / "lone" / "x.pgn";
        fs::create_directories(lone.parent_path());
        four_games(lone);
        { std::ofstream block(lone.parent_path() / "rsBase backups"); block << "x"; }
        o = session("1 open " + pe(lone.string()) + "\n2 delete 0\n3 save " + pe(lone.string()) + " backup 3\n");
        CHECK(info(o, 3, 2) == "err" && games_in(lone) == "4" && !fs::exists(fs::path(lone.string() + ".rsdb-tmp")), "no backup, no save: the file still has 4 games");

        // a file the user made read-only is not replaced, and a new file has the rights of the old one
        {
            const fs::path ro = sdir / "read only.pgn";
            four_games(ro);
            fs::permissions(ro, fs::perms::owner_read);
            o = session("1 open " + pe(ro.string()) + "\n2 delete 0\n3 save " + pe(ro.string()) + " backup 3\n");
            CHECK(info(o, 3, 2) == "err" && games_in(ro) == "4" && !fs::exists(fs::path(ro.string() + ".rsdb-tmp")), "a read-only file is not replaced");
#ifndef _WIN32
            fs::permissions(ro, fs::perms::owner_read | fs::perms::owner_write);
            o = session("1 open " + pe(ro.string()) + "\n2 delete 0\n3 save " + pe(ro.string()) + "\n");
            CHECK(info(o, 3) == "3" && fs::status(ro).permissions() == (fs::perms::owner_read | fs::perms::owner_write), "a save keeps the access rights");
#endif
            fs::permissions(ro, fs::perms::owner_all);
        }

        // what an interrupted save or append left behind is cleared by the next open
        const fs::path ap = sdir / "append.pgn";
        four_games(ap);
        const auto whole = fs::file_size(ap);
        { std::ofstream note(ap.string() + ".rsdb-append"); note << "rsbase-append " << whole << "\n"; }
        { std::ofstream tail(ap, std::ios::binary | std::ios::app); tail << "[Event \"half\"]\n[White \"cut"; }
        { std::ofstream tmp(ap.string() + ".rsdb-tmp"); tmp << "half a save"; }
        o = session("1 open " + pe(ap.string()) + "\n");
        CHECK(info(o, 1) == "4" && fs::file_size(ap) == whole, "open: the half game of an unfinished append is cut off");
        CHECK(!fs::exists(fs::path(ap.string() + ".rsdb-append")) && !fs::exists(fs::path(ap.string() + ".rsdb-tmp")), "open: the note and the temporary file are gone");
        o = session("1 open " + dbe + "\n2 append " + pe(ap.string()) + " 0,1\n");
        CHECK(info(o, 2) == "2" && games_in(ap) == "6" && !fs::exists(fs::path(ap.string() + ".rsdb-append")), "append: 2 games added, no note left");

        // Several programs write to one file at the same time. A game that was reported as added must be there.
        {
            const auto events = [](const fs::path& p) {
                std::set<std::string> out;
                std::ifstream in(p, std::ios::binary);
                for (std::string line; std::getline(in, line);) if (line.rfind("[Event \"", 0) == 0) out.insert(line.substr(8, line.size() - 10));
                return out;
            };
            const auto game = [](const std::string& event, size_t text) { return "[Event \"" + event + "\"]\n\n1. e4 {" + std::string(text, 'x') + "} *\n\n"; };
            const auto lost = [&](const fs::path& p, const std::vector<std::string>& said) {
                const auto there = events(p);
                return std::count_if(said.begin(), said.end(), [&](const std::string& e) { return !there.count(e); });
            };
            const fs::path shared = sdir / "shared.pgn";
            { std::ofstream f(shared, std::ios::binary); f << game("base", 5); }
            std::vector<std::string> said[3];
            std::vector<std::thread> windows;
            std::atomic<int> refused{0};
            for (int w = 0; w < 3; ++w) windows.emplace_back([&, w] {
                const fs::path own = sdir / ("window" + std::to_string(w) + ".pgn");
                std::string commands = "1 open " + pe(own.string()) + "\n";
                { std::ofstream f(own, std::ios::binary); for (int i = 0; i < 40; ++i) f << game(std::to_string(w) + "-" + std::to_string(i), 300); }
                for (int i = 0; i < 40; ++i) commands += std::to_string(i + 2) + " append " + pe(shared.string()) + " " + std::to_string(i) + "\n";
                std::stringstream in(commands + "quit\n"), out;
                rs::db::run(in, out);
                for (int i = 0; i < 40; ++i) {
                    if (reply_of(out.str(), i + 2).end.size() > 2 && reply_of(out.str(), i + 2).end[2] == "ok") said[w].push_back(std::to_string(w) + "-" + std::to_string(i));
                    else ++refused;
                }
            });
            for (auto& t : windows) t.join();
            said[0].insert(said[0].end(), said[1].begin(), said[1].end());
            said[0].insert(said[0].end(), said[2].begin(), said[2].end());
            CHECK(lost(shared, said[0]) == 0, "three windows add games: " + std::to_string(lost(shared, said[0])) + " of " + std::to_string(said[0].size()) + " are lost");
            CHECK(refused == 0 && events(shared).count("base"), "and none is refused [" + std::to_string(refused) + "]");

            // another program, which knows nothing of rsBase, adds games while rsBase adds a large one or saves
            for (const std::string what : {"append", "save"}) {
                const fs::path target = sdir / ("busy " + what + ".pgn"), source = sdir / "large.pgn";
                { std::ofstream f(target, std::ios::binary); for (int i = 0; i < 40; ++i) f << game("base" + std::to_string(i), 1000000); }
                { std::ofstream f(source, std::ios::binary); f << game("large", 60000000); }
                std::atomic<bool> stop{false};
                std::vector<std::string> theirs;
                std::thread other([&] {
                    const fs::path begun = target.string() + (what == "save" ? ".rsdb-tmp" : ".rsdb-append");
                    while (!stop && !fs::exists(begun)) std::this_thread::yield();
                    for (int i = 0; i < 5 && !stop; ++i) {
                        std::ofstream f(target, std::ios::binary | std::ios::app);
                        f << game("theirs" + std::to_string(i), 10);
                        f.flush();
                        if (f) theirs.push_back("theirs" + std::to_string(i));
                        std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    }
                });
                const std::string r = what == "save" ? session("1 open " + pe(target.string()) + "\n2 delete 0\n3 save " + pe(target.string()) + "\n")
                                                     : session("1 open " + pe(source.string()) + "\n3 append " + pe(target.string()) + " 0\n");
                stop = true;
                other.join();
                CHECK(!theirs.empty() && lost(target, theirs) == 0, what + " while another program writes: " + std::to_string(lost(target, theirs)) + " of " + std::to_string(theirs.size()) + " of its games are lost [" + info(r, 3, 2) + "]");
                CHECK(!list_dir_empty(sdir, "busy") && !fs::exists(target.string() + ".rsdb-append") && !fs::exists(target.string() + ".rsdb-tmp"), what + ": nothing is left beside the file");
                fs::remove(target);
                fs::remove(source);
            }
        }

        // An append that stopped, and then somebody else wrote to the file: nothing of theirs may be cut off.
        {
            auto text_of = [](const fs::path& p) { std::ifstream in(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
            auto put = [](const fs::path& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; };
            const std::string mine = "[Event \"mine\"]\n\n1. d4 d5 *\n", theirs = "[Event \"theirs\"]\n\n1. c4 *\n";
            four_games(ap);
            const std::string base = text_of(ap);
            const fs::path note = ap.string() + ".rsdb-append", added = ap.string() + ".rsdb-added";
            auto after = [&](const std::string& file, const std::string& rule, const std::string& text) {
                put(ap, file);
                if (!text.empty()) put(added, text);
                put(note, "rsbase-append " + std::to_string(base.size()) + (rule.empty() ? "" : " 0 " + std::to_string(mine.size()) + ' ' + rule) + "\n");
                session("1 open " + pe(ap.string()) + "\n");
                CHECK(!fs::exists(note) && !fs::exists(added), "unfinished append: nothing is left beside the file");
                return text_of(ap);
            };
            CHECK(after(base + mine.substr(0, 9), "keep", mine) == base, "a half append is cut off");
            CHECK(after(base + mine.substr(0, 9) + std::string(12, '\0'), "keep", mine) == base, "so is one that a power cut filled with zeros");
            CHECK(after(base + mine, "keep", mine) == base + mine, "a finished append stays when only its note was left");
            CHECK(after(base + mine, "cut", mine) == base, "a finished append whose list is missing is cut off");
            CHECK(after(base + theirs, "keep", mine) == base + theirs, "games of another program stay");
            CHECK(after(base + mine.substr(0, 9) + theirs, "cut", mine) == base + mine.substr(0, 9) + theirs, "also behind a half append");
            CHECK(after(base + mine + theirs, "cut", mine) == base + mine + theirs, "also behind a finished one");
            CHECK(after(base + mine.substr(0, 9), "keep", "") == base + mine.substr(0, 9), "without the text nothing is cut");
            put(ap, base);
            put(note, "rsbase-append 12");
            session("1 open " + pe(ap.string()) + "\n");
            CHECK(text_of(ap) == base, "a note that was cut short does not cut the file");
#ifndef _WIN32
            // opened through a link, a half append is found all the same
            const fs::path link = sdir / "link.pgn";
            fs::create_symlink(ap, link);
            put(ap, base + mine.substr(0, 9));
            put(added, mine);
            put(note, "rsbase-append " + std::to_string(base.size()) + " 0 " + std::to_string(mine.size()) + " keep\n");
            session("1 open " + pe(link.string()) + "\n");
            CHECK(text_of(ap) == base, "a half append is cut off when the file is opened through a link");
            fs::remove(link);
#endif
            // the note of version 2.14.0 and earlier holds only the length: the file is cut, but kept as a backup
            fs::remove_all(bdir);
            CHECK(after(base + theirs, "", "") == base, "an old note cuts the file");
            std::string kept;
            std::error_code e3;
            for (auto& f : fs::directory_iterator(bdir, e3)) kept = text_of(f.path());
            CHECK(kept == base + theirs, "and what was cut is in a backup");
        }

        // the journal: the input ends without "quit", as when the app crashes
        const fs::path jp = sdir / "journal.pgn";
        four_games(jp);
        const std::string je = pe(jp.string());
        const std::string newgame = "%5BEvent%20%22New%22%5D%0A%5BWhite%20%22N%22%5D%0A%5BBlack%20%22M%22%5D%0A%5BResult%20%22*%22%5D%0A%0A1.%20d4%20*";
        o = session("1 open " + je + "\n2 delete 1,2\n3 undelete 2\n4 medals 0 best\n5 putchunk " + newgame + "\n6 putend -1\n7 rename Wx W4\n", false);
        // changes are counted in games (2 deleted, 1 back, a medal, a new game, a name), the journal in commands
        CHECK(info(o, 1, 4) == "0" && o.find("0\tchanges\t6\n") != std::string::npos, "six changed games counted, none pending at first");
        // a line cut short by the crash is not carried out
        { std::ofstream j; for (auto& f : fs::directory_iterator(sdir / "cache")) if (f.path().filename().string().rfind("rsjournal-", 0) == 0) j.open(f.path(), std::ios::app); j << "put 3 %5BEv"; }
        o = session("1 open " + je + "\n2 filter\n3 recover apply\n4 filter\n5 filter medal=best\n6 filter white=Wx\n7 game 4\n8 recover apply\n", false);
        CHECK(info(o, 1) == "4" && info(o, 1, 4) == "5", "open reports the 5 commands of the crashed session [" + info(o, 1, 4) + "]");
        CHECK(info(o, 2) == "4" && info(o, 3) == "5" && info(o, 4) == "4", "recover apply: one game deleted, one added [" + info(o, 4) + "]");
        CHECK(info(o, 5) == "1" && info(o, 6) == "1", "recover apply: the medal and the corrected name are back");
        bool has_new = false;
        for (auto& r : reply_of(o, 7).rows) if (r.size() > 2 && r[2].find("1. d4 *") != std::string::npos) has_new = true;
        CHECK(has_new, "recover apply: the added game has its moves");
        CHECK(info(o, 8) == "0" && o.find("0\tchanges\t6\n") != std::string::npos, "a second recover does nothing; the 6 changes are unsaved again");
        // that session ended without quit too: the journal is still there, and one more change is added to it, not to the cut line
        o = session("1 open " + je + "\n2 recover apply\n3 delete 0\n", false);
        CHECK(info(o, 1, 4) == "5" && info(o, 2) == "5", "after a second crash the same 5 changes are there");
        o = session("1 open " + je + "\n2 recover apply\n3 filter\n4 save " + je + " backup 1\n");
        CHECK(info(o, 1, 4) == "6" && info(o, 3) == "3" && info(o, 4) == "3", "6 changes after the third crash; saved with 3 games [" + info(o, 1, 4) + "]");
        o = session("1 open " + je + "\n2 delete 0\n");
        CHECK(info(o, 1, 4) == "0", "nothing is pending after a save");
        o = session("1 open " + je + "\n");
        CHECK(info(o, 1, 4) == "0", "quit means the changes were given up: no journal");
        // a journal does not fit a file that was changed by another program
        o = session("1 open " + je + "\n2 delete 0\n", false);
        { std::ofstream touch(jp, std::ios::binary | std::ios::app); touch << "\n"; }
        o = session("1 open " + je + "\n");
        CHECK(info(o, 1, 4) == "0", "a changed file: the old journal is not offered");
        // "recover drop", and a new change in place of an answer, both discard the pending changes
        session("1 open " + je + "\n2 delete 0\n", false);
        o = session("1 open " + je + "\n2 recover drop\n", false);
        CHECK(info(o, 1, 4) == "1" && info(o, 2, 2) == "ok", "recover drop");
        o = session("1 open " + je + "\n2 delete 1\n", false);
        CHECK(info(o, 1, 4) == "0", "dropped changes do not come back");
        o = session("1 open " + je + "\n2 delete 2\n3 filter\n", false);
        CHECK(info(o, 1, 4) == "1" && info(o, 3) == "2", "pending change ignored: only the new delete counts");
        o = session("1 open " + je + "\n2 recover apply\n3 filter\n");
        CHECK(info(o, 2) == "1" && info(o, 2, 4) == "2" && info(o, 3) == "2", "the journal holds the new session's change alone");

        // a second core that only reads ("tree", "look") must not take the journal away from the one that has the
        // database open; the file has not changed, so the journal still fits it
        session("1 open " + je + "\n2 delete 0\n", false);
        o = session("1 open " + je + " look\n2 filter white=W4\n");
        CHECK(info(o, 1, 4) == "0" && info(o, 2) != "?", "look: nothing pending is reported, the search works [" + info(o, 1, 4) + "]");
        session("1 open " + je + " tree\n");
        o = session("1 open " + je + "\n", false);
        CHECK(info(o, 1, 4) == "1", "look and tree leave the journal alone [" + info(o, 1, 4) + "]");
        // nor may it clear away the temporary file of a save that is still going on
        const fs::path going(jp.string() + ".rsdb-tmp");
        { std::ofstream t(going); t << "half"; }
        session("1 open " + je + " look\n");
        CHECK(fs::exists(going), "look: the temporary file of a running save stays");
        session("1 open " + je + "\n");
        CHECK(!fs::exists(going), "open: the temporary file of a broken save goes");

        // A command names games by their numbers in the list it was made for. When another list has been opened before
        // the command is read, the numbers belong to other games, and nothing may happen to those.
        const fs::path second = sdir / "second.pgn";
        four_games(jp);
        four_games(second);
        const std::string se = pe(second.string()), text = "7 putchunk " + pe("[Event \"late\"]\n\n1. b3 *") + "\n";
        o = session("1 open " + je + "\n2 delete @1 0\n3 open " + se + "\n4 delete @1 1,2\n5 undelete @1 0\n6 medals @1 0 attack\n" + text +
                    "8 putend @1 1\n9 game @1 1\n10 dups @1 remove\n11 rename @1 A B\n12 filter\n13 game @2 1\n14 putend @2 1\n15 delete @2 0\n16 filter\n");
        CHECK(o.find("0\tlist\t1\n") < o.find("\n1\tend\tok") && o.find("0\tlist\t2\n") < o.find("\n3\tend\tok"), "the number of a list comes before the answer to open");
        CHECK(info(o, 2) == "1" && info(o, 3) == "4", "the open list takes its own number [" + info(o, 2) + "]");
        for (const int id : {4, 5, 6, 8, 9, 10, 11}) CHECK(info(o, id, 2) == "err" && info(o, id).rfind("Another database was opened", 0) == 0, "request " + std::to_string(id) + " for the list before is refused [" + info(o, id) + "]");
        CHECK(info(o, 12) == "4" && reply_of(o, 13).rows.size() > 0, "the other list is as it was");
        CHECK(info(o, 14, 2) == "ok" && info(o, 15) == "1" && info(o, 16) == "3", "and takes its own commands");
        // text for a refused game does not stay behind for the next one
        o = session("1 open " + je + "\n2 open " + se + "\n" + text + "3 putend @1 1\n8 putend @2 -1\n4 game 4\n");
        CHECK(o.find("late") == std::string::npos, "the text of the refused game is gone");
        // A save without the deleted games moves the others up; without deleted games every number stays.
        o = session("1 open " + je + "\n2 putchunk " + pe("[Event \"new\"]\n\n1. b3 *") + "\n3 putend @1 1\n4 save " + je + "\n5 game @1 1\n6 delete @1 0\n7 save " + je + "\n8 game @1 1\n9 game @2 0\n");
        CHECK(info(o, 5, 2) == "ok" && info(o, 8, 2) == "err" && info(o, 9, 2) == "ok" && o.find("0\tlist\t3") == std::string::npos, "a save that moves the numbers starts a new list");
        CHECK(info(session("1 open " + je + "\n2 open " + pe((sdir / "missing.pgn").string()) + "\n3 game @1 0\n"), 3, 2) == "ok", "a file that is not there leaves the list open");
        // the app sends the numbers of a long selection in parts, and "dups @1 remove" is a change like "dups remove"
        o = session("1 open " + je + "\n2 dups @1 remove\n3 dups @1 count\n");
        CHECK(info(o, 2, 2) == "ok" && info(o, 3) == "0", "duplicates are removed by the list's number");

        // a file that another program wrote to while it was open is not saved over: the offsets no longer fit
        const fs::path ext = sdir / "outside.pgn";
        four_games(ext);
        {
            // the input hands over its second part only after the file was written to, as another program would
            struct TwoParts : std::streambuf {
                std::string a, b; std::function<void()> between; int part = 0;
                int_type underflow() override {
                    if (part == 0) { part = 1; setg(a.data(), a.data(), a.data() + a.size()); return traits_type::to_int_type(a[0]); }
                    if (part == 1) { part = 2; between(); setg(b.data(), b.data(), b.data() + b.size()); return traits_type::to_int_type(b[0]); }
                    return traits_type::eof();
                }
            } buf;
            const fs::path kept = sdir / "kept.pgn", none = sdir / "none.pgn";
            buf.a = "1 open " + pe(ext.string()) + "\n4 game 1\n5 putchunk " + pe("[Event \"kept\"]\n\n1. b3 *") + "\n6 putend 1\n2 delete 0\n";
            buf.b = "3 save " + pe(ext.string()) + " backup 2\n7 game 1\n8 filter\n9 putchunk x\n10 putend 2\n11 delete 2\n12 export " + pe(none.string()) + "\n13 rescue " + pe(kept.string())
                  + "\n14 rescue " + pe(kept.string()) + "\n15 open " + pe(ext.string()) + "\n16 game 4\n17 rescue " + pe(none.string()) + "\nquit\n";
            // the requests are read ahead, so the other program waits until the second one is answered
            struct Watched : std::stringbuf {
                std::atomic<bool> deleted{false};
                std::streamsize xsputn(const char* c, std::streamsize n) override {
                    if (std::string_view(c, size_t(n)).rfind("2\tend", 0) == 0) deleted = true;
                    return std::stringbuf::xsputn(c, n);
                }
            } answers;
            buf.between = [&] { while (!answers.deleted) std::this_thread::sleep_for(std::chrono::milliseconds(1)); std::ofstream other(ext, std::ios::binary | std::ios::app); other << "[Event \"late\"]\n\n1. c4 *\n"; };
            std::istream in(&buf);
            std::ostream out(&answers);
            rs::db::run(in, out);
            CHECK(info(answers.str(), 3, 2) == "err" && games_in(ext) == "5" && list_dir_empty(sdir / "rsBase backups", "outside"), "save refuses a file changed from outside; it keeps its 5 games");
            const std::string s = answers.str();
            CHECK(info(s, 4, 2) == "ok" && info(s, 6, 2) == "ok", "the game is read and replaced before the file changes");
            for (const int id : {7, 8, 10, 11, 12})
                CHECK(info(s, id, 2) == "err" && info(s, id).rfind("Another program changed this file", 0) == 0 && reply_of(s, id).rows.empty(), "request " + std::to_string(id) + " is refused after the file changed [" + info(s, id) + "]");
            CHECK(info(s, 13) == "1" && games_in(kept) == "1" && info(s, 14, 2) == "err", "the changed game goes to a file of its own, which must be new");
            const auto late = reply_of(s, 16).rows;
            CHECK(info(s, 15) == "5" && !late.empty() && late[0].back() == "[Event \"late\"]", "opened again: the games of the file as it is now");
            CHECK(info(s, 17) == "0" && !fs::exists(none), "nothing changed: no file is made");
        }
        // save answers whether the games kept their numbers
        o = session("1 open " + pe(ext.string()) + "\n2 medals 0 best\n3 save " + pe(ext.string()) + "\n4 delete 1\n5 save " + pe(ext.string()) + "\n");
        CHECK(info(o, 3, 5) == "1" && info(o, 5, 5) == "0", "save: numbers unchanged after a medal, changed after a delete");

        // A save copies unchanged stretches of the file and keeps the game list instead of reading the new file. The
        // file must be the one that writing every game on its own gives, and the list the one a fresh open finds.
        // Games with every kind of gap between them, and replaced games that hold two games, none, or no moves.
        const fs::path mix = sdir / "mix.pgn", mix2 = sdir / "mix2.pgn";
        uint32_t seed = 88;
        auto rnd = [&](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
        auto plain_game = [&](int i) {
            static const char* lines[] = {"1. e4 e5 2. Nf3 Nc6 1-0", "1. d4 { a note\n\nover lines } d5 2. c4 1/2-1/2", "1. c4 (1. Nf3 d5) e5 {[%mdl 8]} *",
                                          "1. e4 ; rest { of line\nc5 2. Nf3 0-1", "1. e4 { never closed", "1. Nf3 d5 *"};
            return "[Event \"E" + std::to_string(i % 5) + "\"]\n[White \"W" + std::to_string(i % 7) + "\"]\n[Black \"B" + std::to_string(i) +
                   "\"]\n[Date \"20" + std::to_string(10 + i % 15) + ".01.02\"]\n[WhiteElo \"" + std::to_string(2000 + i) + "\"]\n\n" + lines[rnd(6)];
        };
        int wrong_file = 0, wrong_list = 0, bad = 0;
        std::string shown;
        for (int round = 0; round < 150; ++round) {
            const int n = 1 + int(rnd(round % 10 == 0 ? 400 : 12));
            {
                std::ofstream f(mix, std::ios::binary);
                static const char* gaps[] = {"\n\n", "\n\n", "\n\n", "\n\n\n", "\n", " \n\n", "\r\n\r\n", "\n \t\n"};
                if (round % 7 == 1) f << "\xEF\xBB\xBF";
                if (round % 11 == 2) f << "1. e4 c5 *\n\n";              // a first game without tags
                for (int i = 0; i < n; ++i) {
                    f << plain_game(i);
                    if (rnd(60) == 0) f << " {" << std::string(9000, 'x') << "}";
                    f << gaps[round % 3 ? 0 : rnd(8)];
                }
                if (round % 13 == 3) f << "[Event \"no moves\"]\n\n";   // and a last one without moves
            }
            std::string ops;
            for (int k = int(rnd(5)); k > 0; --k) {
                const int at = int(rnd(uint32_t(n)));
                const uint32_t what = rnd(8);
                if (what < 3) ops += "20 delete " + std::to_string(at) + "\n";
                else if (what == 3) ops += "21 medals " + std::to_string(at) + " best\n";
                else if (what == 4) ops += "22 rename Z" + std::to_string(at) + " W" + std::to_string(at % 7) + "\n";
                else {
                    static const char* odd[] = {"", "1. e4 *", "[Event \"only tags\"]", "\t", "[Event \"a\"]\n\n1. e4 *\n\n[Event \"b\"]\n\n1. d4 *"};
                    const std::string text = what == 7 ? odd[rnd(5)] : plain_game(1000 + at);
                    ops += (text.empty() ? std::string() : "23 putchunk " + pe(text) + "\n") + "24 putend " + (rnd(2) ? std::to_string(at) : std::string("-1")) + "\n";
                }
            }
            const bool over = rnd(2);
            const fs::path to = over ? mix : mix2;
            const std::string ask = "31 filter\n32 rows 0 2000\n33 dump\n34 players n 50\n35 filter medal=any\n36 filter q=W3\n37 rows 0 2000\n";
            o = session("1 open " + pe(mix.string()) + "\n" + ops + "30 dump\n2 save " + pe(to.string()) + "\n" + ask);
            std::string want;
            bool first = true;
            for (auto& r : reply_of(o, 30).rows) {
                std::string t;
                for (size_t i = 0; i < r[2].size(); ++i) {
                    if (r[2][i] == '%') { t += char(std::stoi(r[2].substr(i + 1, 2), nullptr, 16)); i += 2; } else t += r[2][i];
                }
                while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) t.pop_back();
                if (!first) want += "\n\n";
                want += t;
                first = false;
            }
            want += '\n';
            std::ifstream f(to, std::ios::binary);
            const std::string got((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (info(o, 2, 2) != "ok") ++bad;
            if (got != want) ++wrong_file;
            const std::string fresh = session("1 open " + pe(to.string()) + "\n" + ask);
            for (int q = 31; q <= 37; ++q) {
                const Reply x = reply_of(o, q), y = reply_of(fresh, q);
                if (x.rows != y.rows || x.end != y.end) { ++wrong_list; shown += " " + std::to_string(round) + ":" + std::to_string(q); break; }
            }
        }
        CHECK(bad == 0 && wrong_file == 0, "save: 150 files are what writing game by game gives [" + std::to_string(bad) + ", " + std::to_string(wrong_file) + "]");
        CHECK(wrong_list == 0, "save: the game list is the one a fresh open finds [" + shown + "]");
    }

    // The crosstable of a tournament whose rounds are events of their own
    {
        const fs::path file = dir / "rounds.pgn";
        {
            std::ofstream o(file, std::ios::binary);
            for (const char* e : {"Open - Round 1", "Open - Round 2", "Open: rd. 3.1", "Open (Round 12)", "Open", "Open 2024", "Openround 1", "Round 1", "Round 2", "Cup - Round 1", "Cup - Round 2"})
                o << "[Event \"" << e << "\"]\n[White \"a\"]\n[Black \"b\"]\n[Date \"2024.01.02\"]\n[Result \"1-0\"]\n\n1. e4 1-0\n\n";
        }
        const std::vector<std::array<std::string, 3>> asks = {{"Open - Round 2", "5", "Open"}, {"Open", "1", "Open"}, {"Open 2024", "1", "Open 2024"},
            {"Openround 1", "1", "Openround 1"}, {"Cup", "2", "Cup"}, {"Round 2", "1", "Round 2"}, {"none", "0", "none"}};
        auto pe = [](const std::string& x) { std::string e; for (unsigned char c : x) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; };
        std::stringstream in, out;
        in << "1 open " << pe(file.string()) << '\n';
        for (size_t i = 0; i < asks.size(); ++i) in << 10 + i << " event " << pe(asks[i][0]) << '\n';
        in << "quit\n";
        rs::db::run(in, out);
        for (size_t i = 0; i < asks.size(); ++i) {
            const Reply r = reply_of(out.str(), 10 + int(i));
            CHECK(std::to_string(r.rows.size()) == asks[i][1] && r.end.size() > 3 && r.end[3] == asks[i][2], "event " + asks[i][0] + " [" + std::to_string(r.rows.size()) + (r.end.size() > 3 ? ", " + r.end[3] : "") + "]");
            for (const auto& x : r.rows) CHECK(x.size() > 7 && x[7] == "2024.01.02", "the date of a tournament game");
        }
    }
    // Number of moves and an Elo range, before and after a game was deleted and brought back. The counts have to follow a
    // changed game, and the index cache has to give the same ones.
    {
        const fs::path file = dir / "len.pgn";
        {
            std::ofstream o(file, std::ios::binary);
            auto game = [&](const char* w, const char* b, const char* moves, const char* fen = "") {
                o << "[Event \"L\"]\n[White \"a\"]\n[Black \"b\"]\n[Result \"*\"]\n";
                if (*w) o << "[WhiteElo \"" << w << "\"]\n";
                if (*b) o << "[BlackElo \"" << b << "\"]\n";
                if (*fen) o << "[SetUp \"1\"]\n[FEN \"" << fen << "\"]\n";
                o << '\n' << moves << " *\n\n";
            };
            game("2500", "2300", "1. e4 e5 2. Nf3");                                    // 2 moves, the last one by White
            game("2700", "2650", "1. e4 e5 2. Nf3 Nc6 (2... d6 3. d4 exd4 4. Nxd4) 3. Bb5 a6");   // 3, without the variation
            game("2200", "", "1. d4 {a comment 5. Nf3} d5");                              // 1, one Elo unknown
            game("2399", "2400", "");                                                     // 0
            game("", "", "1. e4 e5 2. Ke3 Nc6 3. Nf3 Nf6");                               // 1: the king cannot go there
            game("2450", "2550", "1. Kd2 Kd7 2. Kd3 Kd6 3. Kd4", "4k3/8/8/8/8/8/8/4K3 w - - 0 1");   // 3
        }
        const std::vector<std::pair<std::string, std::string>> asks = {
            {"moves1=2", "3"}, {"moves2=1", "3"}, {"moves1=1 moves2=2", "3"}, {"moves1=3 moves2=3", "2"}, {"moves1=4", "0"},
            {"elo=2400", "4"}, {"eloMax=2399", "3"}, {"elo=2400 eloMax=2600", "3"}, {"elo=2400 eloMax=2600 eloBoth=1", "1"},
            {"eloMax=2500 eloBoth=1", "2"}, {"elo=2600 eloBoth=1", "1"}, {"eloMax=2399 moves1=2", "1"}};
        auto pe = [](const std::string& x) { std::string e; for (unsigned char c : x) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; };
        std::stringstream in, out;
        in << "1 open " << pe(file.string()) << '\n';
        for (size_t i = 0; i < asks.size(); ++i) in << 10 + i << " filter " << asks[i].first << '\n';
        in << "2 waittree 60000\n3 delete 5\n9 filter moves1=3\n4 undelete 5\n";
        for (size_t i = 0; i < asks.size(); ++i) in << 40 + i << " filter " << asks[i].first << '\n';
        in << "6 putchunk " << pe("[White \"n\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 *\n") << "\n7 putend 0\n8 filter moves1=4\nquit\n";
        rs::db::run(in, out);
        for (size_t i = 0; i < asks.size(); ++i) for (int base : {10, 40}) {
            const Reply r = reply_of(out.str(), base + int(i));
            CHECK(r.end.size() > 3 && r.end[3] == asks[i].second, "filter " + asks[i].first + " = " + asks[i].second + " [" + (r.end.size() > 3 ? r.end[3] : "?") + ", " + std::to_string(base) + "]");
        }
        const Reply r = reply_of(out.str(), 8), del = reply_of(out.str(), 9);
        CHECK(r.end.size() > 3 && r.end[3] == "1", "number of moves of a replaced game");
        CHECK(del.end.size() > 3 && del.end[3] == "1", "number of moves with a deleted game");

        // 20,002 games are enough for an index cache: game i has i % 4 + 1 moves
        const fs::path big = dir / "lenbig.pgn", cd = dir / "lencache";
        {
            std::ofstream o(big, std::ios::binary);
            const char* const mv[] = {"1. e4 e5", "1. e4 e5 2. Nf3", "1. e4 e5 2. Nf3 Nc6 3. Bb5", "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6"};
            for (int i = 0; i < 20002; ++i) o << "[Event \"L\"]\n[Round \"" << i << "\"]\n[TimeControl \"10+0.1\"]\n\n" << mv[i % 4] << " *\n\n";
        }
        for (int round = 0; round < 2; ++round) {
            std::stringstream i2, o2;
            i2 << "1 cachedir " << pe(cd.string()) << "\n2 open " << pe(big.string()) << "\n3 filter moves1=2 moves2=3\n4 rows 0 1\n5 waittree 60000\n6 filter moves1=4\nquit\n";
            rs::db::run(i2, o2);
            const Reply a = reply_of(o2.str(), 3), b = reply_of(o2.str(), 6), c = reply_of(o2.str(), 4);
            CHECK(a.end.size() > 3 && a.end[3] == "10001" && b.end.size() > 3 && b.end[3] == "5000", "number of moves, index cache round " + std::to_string(round));
            CHECK(!c.rows.empty() && c.rows[0].size() > 15 && c.rows[0][15] == "0:10+0.1", "time control with a fraction, index cache round " + std::to_string(round));
            CHECK(fs::exists(cd) && !fs::is_empty(cd), "an index cache was written");
        }
    }

    // A larger list: sorting against a plain comparison, searches that stay right when games change, and "cancel"
    {
        const fs::path file = dir / "many.pgn";
        const int N = 30000;
        auto pe = [](const std::string& x) { std::string e; for (unsigned char c : x) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; };
        {
            std::ofstream o(file, std::ios::binary);
            const char* const mv[] = {"1. e4 e5 2. Nf3 Nc6 3. Bb5 a6", "1. d4 d5 2. c4 e6 3. Nc3 Nf6 {a novelty}", "1. e4 c5 2. Nf3 d6"};
            const char* const tc[] = {"", "[TimeControl \"300+2\"]\n", "[TimeControl \"5400+30\"]\n", "[TimeControl \"300\"]\n"};
            unsigned x = 12345;
            auto r = [&](unsigned n) { x = x * 1103515245u + 12345u; return (x >> 8) % n; };
            for (int i = 0; i < N; ++i) {
                o << "[Event \"E" << r(700) << "\"]\n[Date \"" << 1990 + r(30) << '.' << 10 + r(3) << '.' << 10 + r(18) << "\"]\n[White \"P" << r(5000) << "\"]\n[Black \"P" << r(5000)
                  << "\"]\n[Result \"" << (r(3) ? "1-0" : r(2) ? "1/2-1/2" : "*") << "\"]\n";
                if (r(5)) o << "[WhiteElo \"" << 1500 + r(900) << "\"]\n[BlackElo \"" << 1500 + r(900) << "\"]\n";
                o << "[ECO \"" << char('A' + r(5)) << 10 + r(90) << "\"]\n" << tc[r(4)] << '\n' << mv[r(3)] << " *\n\n";
            }
        }
        const std::vector<std::pair<std::string, int>> cols = {{"White", 5}, {"WhiteElo", 6}, {"Black", 7}, {"BlackElo", 8}, {"ECO", 10}, {"Event", 11}, {"Date", 12}, {"n", 4}};
        std::stringstream in, out;
        in << "1 open " << pe(file.string()) << "\n";
        int id = 10;
        for (auto& [c, k] : cols) for (int d : {1, -1}) {
            in << id << " filter\n" << id + 1 << " sort n 1\n" << id + 2 << " sort " << c << ' ' << d << '\n';
            for (int p = 0; p < N / 2000; ++p) in << 1000 + id * 20 + p << " rows " << p * 2000 << " 2000\n";
            id += 3;
        }
        in << "quit\n";
        rs::db::run(in, out);
        std::map<int, std::vector<std::vector<std::string>>> got;
        { std::istringstream ss(out.str()); for (std::string l; std::getline(ss, l);) { auto f = split(l); if (f.size() > 15 && f[1] == "row") got[std::stoi(f[0])].push_back(f); } }
        id = 10;
        for (auto& [c, k] : cols) for (int d : {1, -1}) {
            std::vector<std::vector<std::string>> rows;
            for (int p = 0; p < N / 2000; ++p) for (auto& r : got[1000 + id * 20 + p]) rows.push_back(r);
            bool ok = rows.size() == size_t(N);
            auto num = [](const std::string& s) { return s.empty() ? 0 : std::stoi(s); };
            for (size_t i = 1; ok && i < rows.size(); ++i) {
                const auto &a = rows[i - 1], &b = rows[i];
                const bool number = c == "n" || c == "WhiteElo" || c == "BlackElo";
                int cmp = number ? num(a[size_t(k)]) - num(b[size_t(k)]) : a[size_t(k)].compare(b[size_t(k)]);
                if (d < 0) cmp = -cmp;
                if (!cmp && c == "Date") cmp = num(b[6]) + num(b[8]) - num(a[6]) - num(a[8]);
                ok = cmp < 0 || (cmp == 0 && num(a[4]) < num(b[4]));   // equal games stay in the order of the file
            }
            CHECK(ok, "order by " + c + (d > 0 ? " up" : " down"));
            id += 3;
        }

        // Changes with a search in place. Every answer must be the one of a database opened fresh with the same games.
        const std::string ruy = "pos=" + pe("r1bqkbnr/pppp1ppp/2n5/1B2p3/4P3/5N2/PPPP1PPP/RNBQK2R b KQkq - 3 3");
        const fs::path copy = dir / "many2.pgn";
        const std::vector<std::string> asks = {ruy, "text=novelty", "moves1=3 moves2=3", "sac=3", ruy + " text=novelty", ""};
        std::stringstream i1, o1;
        i1 << "1 open " << pe(file.string()) << "\n2 waittree 60000\n3 delete 0,1,2,3,4,5,6,7,8,9\n4 filter " << ruy << "\n5 undelete 0,1,2,3,4,5,6,7,8,9\n6 delete 20,21,22,23\n7 filter " << ruy
           << "\n8 putchunk " << pe("[White \"n\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 {a novelty} *\n") << "\n9 putend 20\n10 undelete 20\n11 putchunk " << pe("[White \"m\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 {a novelty} a6 *\n") << "\n12 putend -1\n";
        for (size_t i = 0; i < asks.size(); ++i) i1 << 20 + i << " filter " << asks[i] << '\n';
        i1 << "30 dups count\n31 waittree 60000\n32 tree " << pe("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1") << "\n33 save " << pe(copy.string()) << "\n";
        for (size_t i = 0; i < asks.size(); ++i) i1 << 40 + i << " filter " << asks[i] << '\n';
        i1 << "50 dups count\n51 waittree 60000\n52 tree " << pe("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1") << "\nquit\n";
        rs::db::run(i1, o1);
        std::stringstream i2, o2;
        i2 << "1 open " << pe(copy.string()) << '\n';
        for (size_t i = 0; i < asks.size(); ++i) i2 << 20 + i << " filter " << asks[i] << '\n';
        i2 << "30 dups count\n31 waittree 60000\n32 tree " << pe("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1") << "\nquit\n";
        rs::db::run(i2, o2);
        auto end3 = [](const std::string& o, int i) { const Reply r = reply_of(o, i); return r.end.size() > 3 && r.end[2] == "ok" ? r.end[3] : std::string("?"); };
        auto rows_of = [](const std::string& o, int i) { std::string t; for (const auto& r : reply_of(o, i).rows) for (size_t k = 1; k < r.size(); ++k) t += r[k] + '\t'; return t; };
        for (size_t i = 0; i < asks.size(); ++i) {
            const std::string want = end3(o2.str(), 20 + int(i));
            CHECK(want != "?" && end3(o1.str(), 20 + int(i)) == want && end3(o1.str(), 40 + int(i)) == want, "after changes, filter " + asks[i] + ": " + end3(o1.str(), 20 + int(i)) + ", " + end3(o1.str(), 40 + int(i)) + ", fresh " + want);
        }
        CHECK(end3(o1.str(), 30) == end3(o2.str(), 30) && end3(o1.str(), 50) == end3(o2.str(), 30), "duplicates after changes");
        CHECK(!rows_of(o2.str(), 32).empty() && rows_of(o1.str(), 32) == rows_of(o2.str(), 32) && rows_of(o1.str(), 52) == rows_of(o2.str(), 32), "the opening tree after changes");

        // "cancel": the waiting filter is dropped and the list stays; an unknown number does nothing; a delete that waits
        // is dropped whole
        std::stringstream i3, o3;
        i3 << "1 open " << pe(file.string()) << "\n2 filter white=P1\n3 filter sac=3\n4 rows 0 1\n5 delete 0\n6 cancel 3\n7 cancel 5\n8 cancel 999\n9 filter\nquit\n";
        rs::db::run(i3, o3);
        const std::string c3 = o3.str();
        CHECK(reply_of(c3, 3).end.size() > 3 && reply_of(c3, 3).end[2] == "err" && reply_of(c3, 3).end[3] == "cancelled", "a cancelled filter says so");
        CHECK(end3(c3, 4) == end3(c3, 2), "a cancelled filter leaves the list");
        CHECK(reply_of(c3, 5).end.size() > 3 && reply_of(c3, 5).end[3] == "cancelled" && end3(c3, 9) == std::to_string(N), "a cancelled delete changes nothing");
        {
            // a "cancel" that comes while the filter waits for the main lines ends the filter, and the reading goes on
            struct Later : std::streambuf {
                std::string a, b; std::atomic<bool>* go = nullptr; int part = 0;
                int_type underflow() override {
                    if (part == 2) return traits_type::eof();
                    if (part == 1) { while (!*go) std::this_thread::yield(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
                    std::string& s = part++ ? b : a;
                    setg(s.data(), s.data(), s.data() + s.size());
                    return traits_type::to_int_type(s[0]);
                }
            } later;
            struct Opened : std::stringbuf {
                std::atomic<bool> seen{false};
                std::streamsize xsputn(const char* c, std::streamsize n) override {
                    if (std::string_view(c, size_t(n)).rfind("1\tend", 0) == 0) seen = true;
                    return std::stringbuf::xsputn(c, n);
                }
            } answers;
            later.go = &answers.seen;
            later.a = "1 open " + pe(file.string()) + "\n2 filter moves1=3\n";
            later.b = "3 cancel 2\n4 filter moves1=3\n5 waittree 60000\n6 filter moves1=3\nquit\n";
            std::istream in5(&later);
            std::ostream out5(&answers);
            rs::db::run(in5, out5);
            const std::string o5 = answers.str();
            CHECK(end3(o5, 4) != "?" && end3(o5, 4) == end3(o5, 6) && reply_of(o5, 5).end.size() > 2 && reply_of(o5, 5).end[2] == "ok", "the opening tree is still built after a cancel");
        }
        std::stringstream i4, o4;
        i4 << "1 open " << pe(file.string()) << "\n2 open " << pe(file.string()) << "\n3 cancel 2\n4 filter\n5 filter white=P1\nquit\n";
        rs::db::run(i4, o4);
        CHECK(reply_of(o4.str(), 2).end.size() > 3 && reply_of(o4.str(), 2).end[3] == "cancelled" && end3(o4.str(), 4) == std::to_string(N), "an open that was still waiting is dropped");
        CHECK(reply_of(c3, 6).end.size() > 2 && reply_of(c3, 6).end[2] == "ok" && reply_of(c3, 8).end[2] == "ok", "cancel answers ok");
        // a scan that is dropped takes the text sent for it along: the next game is saved without it
        std::stringstream i6;
        std::ostringstream o6;
        i6 << "1 open " << pe(file.string()) << "\n2 putchunk repertoire\n3 repscan w\n4 cancel 3\n5 putchunk " << pe("[White \"Z\"]\n\n1. e4 *\n") << "\n6 putend @1 -1\n7 game @1 " << N << "\nquit\n";
        rs::db::run(i6, o6);
        CHECK(reply_of(o6.str(), 3).end.size() > 3 && reply_of(o6.str(), 3).end[3] == "cancelled" && reply_of(o6.str(), 6).end[2] == "ok" && o6.str().find("7\tpgn\t[White \"Z\"]") != std::string::npos
              && o6.str().find("repertoire") == std::string::npos, "a cancelled scan leaves no text for the next command");
    }

    // Figurines and German piece letters, by the same rules as in the app. Read from the file and out of the index cache.
    {
        const fs::path gdir = dir / "german";
        fs::create_directories(gdir);
        const std::string file = (gdir / "g.pgn").string();
        auto pe = [](const std::string& s) { std::string e; for (unsigned char c : s) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } } return e; };
        const std::string prom = "[SetUp \"1\"]\n[FEN \"4k3/P7/8/8/8/8/8/4K3 w - - 0 1\"]\n";
        const std::vector<std::array<std::string, 3>> games = {   // tags, moves, plies that can be played
            {"", "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Bxc6 dxc6 5. O-O Qf6 6. Re1", "11"},
            {"", "1. e4 e5 2. Sf3 Sc6 3. Lb5 (3. Lc4 Dh4 (3... Sf6 4. d3) 4. O-O) a6!! 4. Lxc6 dxc6 5. 0-0 Df6 6. Te1", "11"},
            {"", "1.e4 e5 2.\xE2\x99\x98" "f3 \xE2\x99\x9E" "c6 3.\xE2\x99\x97" "b5! a6 4.\xE2\x99\x97xc6 dxc6 5.O-O \xE2\x99\x9B" "f6 6.\xE2\x99\x96" "e1", "11"},
            {"", "1.\xE2\x99\x99" "e4 e5 2.\xE2\x99\x98\xEF\xB8\x8E" "f3", "3"},
            {prom, "1. a8=D+ Kd7 2. Dd5+", "3"},
            {prom, "1. a8\xE2\x99\x95+ Kd7 2. Qd5+", "3"},
            {"", "1. e4 e5 2. Nf3 Sc6 3. Bb5", "3"},                 // English with a wrong move
            {"", "1. e4 e5 2. Sf3 Sc6 3. Te5", "2"},                 // German that does not read to the end
            {"", "1. e4 e5 2. Sf3 Sc6 (2... Sf6 3. Tb7) 3. Lb5", "2"},   // the same in a variation
            {"", "1. e4 e5 2. Sf3 Sc6 (2... Nf6) 3. Lb5", "2"},      // two notations mixed
            {"", "1. e4 e5 2. Sf3 Sc6 (2... -- 3. Lb5) 3. Lb5 \xC2\xB1 a6 N", "6"},
            {"", "1. e4 e5 2. Cf3 Cc6", "2"},                        // Spanish letters are not read, and not taken for pawns
            {"", "1. e4 a6 2. e5 d5 3. exd6 e.p. cxd6 4. Nf3 +- Nc6 5. d4 = D 5... g6??", "10"}};
        // 20,000 games, so that the index cache is written
        {
            std::ofstream o(file, std::ios::binary);
            for (int i = 0; i < 20000; ++i) {
                const bool one = size_t(i) < games.size();
                o << "[Event \"E\"]\n[White \"" << (one ? "G" + std::to_string(i) : "Rest") << "\"]\n[Black \"B\"]\n[Result \"*\"]\n" << (one ? games[size_t(i)][0] : "") << '\n'
                  << (one ? games[size_t(i)][1] : std::string("1. d4")) << " *\n\n";
            }
        }
        const std::string ruy = "r1bqkbnr/1ppp1ppp/p1n5/1B2p3/4P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 0 4";
        auto run = [&](bool cache, const std::string& q) {
            std::stringstream in, out;
            in << (cache ? "90 cachedir " + pe((gdir / "cache").string()) + "\n" : "") << "1 open " << pe(file) << "\n" << q << "quit\n";
            rs::db::run(in, out);
            return out.str();
        };
        auto n3 = [](const std::string& o, int id) { const auto e = reply_of(o, id).end; return e.size() > 3 ? e[3] : std::string("?"); };
        std::string q = "50 filter pos=" + pe(ruy) + "\n51 filter nag=3\n52 filter nag=4\n53 rows 0 5\n54 filter man=Bf1-b5-c6\n55 filter white=Rest\n56 waittree 60000\n57 filter pos=" + pe(ruy)
                      + "\n58 tree " + pe("rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2") + "\n59 filter man=Bf1-b5-c6\n60 report G1\n";
        for (int round = 0; round < 2; ++round) {   // the second round reads the index cache
            const std::string o = run(true, q), tag = round ? " (index cache)" : " (file)";
            CHECK(n3(o, 50) == "4" && n3(o, 57) == "4", "position in English, German, figurines and with a sign" + tag + " [" + n3(o, 50) + " " + n3(o, 57) + "]");
            CHECK(n3(o, 51) == "1" && n3(o, 52) == "1", "signs behind German moves" + tag);
            const auto r = reply_of(o, 53).rows;
            CHECK(r.size() == 1 && r[0].size() > 13 && r[0][13] == "10", "words between the moves are not counted as moves" + tag + " [" + (r.size() == 1 && r[0].size() > 13 ? r[0][13] : "") + "]");
            CHECK(n3(o, 54) == "3" && n3(o, 59) == "3", "manoeuvre in three notations" + tag + " [" + n3(o, 54) + "]");
            std::string knights;
            for (const auto& t : reply_of(o, 58).rows) for (size_t k = 2; k + 1 < t.size(); ++k) if (t[k] == "g1f3") knights = t[k + 2]; else if (t[k] == "f2f3") knights = "f3 as a pawn move";
            CHECK(knights == "6", "tree: 2.Nf3 out of every notation" + tag + " [" + knights + "]");
            CHECK(o.find("e4 e5 Nf3 Nc6") != std::string::npos, "report: the opening of a German game in English" + tag);
        }
        std::string plies;
        for (size_t i = 0; i < games.size(); ++i) {
            const int n = std::stoi(games[i][2]), full = (n + 1) / 2;
            const std::string f = std::to_string(full);
            plies += std::to_string(100 + i) + " filter white=G" + std::to_string(i) + " moves1=" + f + " moves2=" + f + "\n";
        }
        const std::string o = run(false, plies);
        for (size_t i = 0; i < games.size(); ++i) {
            const auto got = n3(o, int(100 + i));
            CHECK(got != "0" && got != "?", "moves read: " + games[i][1] + " [" + got + "]");
        }
        // an index cache of the version before is not used: its games had no moves
        for (const auto& e : fs::directory_iterator(gdir / "cache")) {
            std::fstream f(e.path(), std::ios::in | std::ios::out | std::ios::binary);
            char magic[9] = {};
            f.read(magic, 8);
            CHECK(std::string(magic) == "RSIDX009", std::string("index cache version [") + magic + "]");
            f.seekp(7);
            f.put('4');
        }
        CHECK(n3(run(true, q), 57) == "4", "the older index cache is written again");
    }

    // ----- the index of the openings: ECO codes as other programs write them, and games without one --------------------
    {
        const std::string p = (dir / "eco.pgn").string();
        {
            std::ofstream o(p, std::ios::binary);
            const char* const games[][4] = {{"B90", "1-0", "2020.01.01", "2600"}, {"b90j", "1/2-1/2", "2024.05.01", "2500"}, {"B90/08", "*", "????.??.??", ""}, {"C65", "0-1", "2019.01.01", "2400"},
                                            {"B901", "1-0", "2020.01.01", ""}, {"?", "1-0", "2020.01.01", ""}, {"F10", "1-0", "2020.01.01", ""}, {"E99", "0-1", "2021.01.01", "2700"}};
            for (const auto& g : games) o << "[White \"A\"]\n[Black \"B\"]\n[ECO \"" << g[0] << "\"]\n[Result \"" << g[1] << "\"]\n[Date \"" << g[2] << "\"]\n[WhiteElo \"" << g[3] << "\"]\n\n1. e4 " << g[1] << "\n\n";
        }
        std::string path;
        for (unsigned char c : p) { char b[4]; std::snprintf(b, 4, "%%%02X", c); path += b; }
        std::stringstream in, out;
        in << "1 open " << path << "\n2 openings n\n3 openings eco 1\n4 openings elo\n5 filter eco1=B90 eco2=B90\n6 openings\n7 filter eco1=C00\n8 openings b\nquit\n";
        rs::db::run(in, out);
        const auto line = [](const std::vector<std::string>& f) { std::string s; for (size_t i = 2; i < f.size(); ++i) s += (i > 2 ? " " : "") + f[i]; return s; };
        const auto all = [&](int id) { std::string s; for (const auto& f : reply_of(out.str(), id).rows) s += line(f) + "|"; return s; };
        CHECK(all(2) == "B90 3 1 1 0 2550 2020 2024|C65 1 0 0 1 2400 2019 2019|E99 1 0 0 1 2700 2021 2021|", "openings by games [" + all(2) + "]");
        CHECK(line(reply_of(out.str(), 2).end) == "ok 3 3", "three codes, three games without one");
        CHECK(reply_of(out.str(), 3).rows.size() == 1 && all(4).rfind("E99", 0) == 0, "a limit, and the order by Elo");
        CHECK(reply_of(out.str(), 5).end[3] == "3" && all(6).rfind("B90 3 ", 0) == 0, "the filter finds the games that the index counts");
        CHECK(reply_of(out.str(), 7).end[3] == "2" && reply_of(out.str(), 8).rows.size() == 2, "the index follows the filter");
    }

    // ----- the endgame index ------------------------------------------------------------------------------------------
    {
        const std::string p = (dir / "endings.pgn").string();
        {
            std::ofstream o(p, std::ios::binary);
            const auto game = [&](const char* fen, const char* year, const char* result, const char* moves) {
                o << "[Event \"E\"]\n[Date \"" << year << "\"]\n[Result \"" << result << "\"]\n[WhiteElo \"2000\"]\n[SetUp \"1\"]\n[FEN \"" << fen << "\"]\n\n" << moves << ' ' << result << "\n\n";
            };
            const char* rooks = "4k3/r6p/8/8/8/8/R6P/4K3 w - - 0 1";
            game(rooks, "2020", "1-0", "1. Rb2 Rc7 2. Rb3 Rc6 3. Rb4 Rc5 4. Rb5");                       // 8 positions: enough
            game(rooks, "2021", "1/2-1/2", "1. Rb2 Rc7 2. Rb3 Rc6 3. Rb4 Rc5");                          // 7 are not
            game(rooks, "2022", "0-1", "1. Rxa7 Kd8 2. Ke2 Ke8 3. Ke3 Kd8 4. Ke4 Ke8 5. Rxh7 Kd8 6. Kd4 Ke8 7. Rh8+ Kd7 8. Rh7+ Kd8 9. Ke4 Ke8 10. Ke5");   // counts once
            game("4k3/P7/8/8/8/8/8/4K3 w - - 0 1", "2023", "1-0", "1. Kd2 Kd7 2. Kd3 Kd6 3. Kd4 Kd7 4. a8=Q Kd6 5. Qb7 Ke6 6. Ke4 Kd6 7. Qc8 Ke7 8. Qc7+");  // the pawn ending has 7
            o << "[Event \"E\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O *\n";
        }
        std::string f[3] = {"0,1,0,0,,0,1,0,0,", "0,1,0,0,,0,0,0,0,", "1,0,0,0,,0,0,0,0,"};
        const auto pe = [](std::string s) { for (size_t i; (i = s.find(',')) != std::string::npos;) s.replace(i, 1, "%2C"); return s; };
        std::stringstream in, out;
        in << "1 open " << p << "\n2 endings eco\n3 endings n 1\n4 filter hold%3D8 mat%3D" << pe(f[0]) << "\n5 filter hold%3D8 mat%3D" << pe(f[1]) << "\n6 filter hold%3D8 mat%3D" << pe(f[2]) << "\n7 endings\nquit\n";
        rs::db::run(in, out);
        const auto all = [&](int id) { std::string s; for (const auto& r : reply_of(out.str(), id).rows) { for (size_t i = 2; i < r.size(); ++i) s += r[i] + ' '; s += '|'; } return s; };
        CHECK(all(2) == f[1] + " 1 0 0 1 2000 2022 2022 |" + f[0] + " 1 1 0 0 2000 2020 2020 |" + f[2] + " 1 1 0 0 2000 2023 2023 |", "endgames of 8 plies [" + all(2) + "]");
        CHECK(reply_of(out.str(), 2).end[3] == "3" && reply_of(out.str(), 2).end[4] == "2", "three endgames, two games without one");
        CHECK(reply_of(out.str(), 3).rows.size() == 1, "endings takes a limit");
        for (int id : {4, 5, 6}) CHECK(reply_of(out.str(), id).end[3] == "1", "the filter finds the games that the endgame index counts");
        CHECK(all(7).rfind(f[2], 0) == 0 && reply_of(out.str(), 7).rows.size() == 1, "the endgame index follows the filter");
    }

    // ----- ECO codes for the games without one ---------------------------------------------------------------------
    {
        const std::string p = (dir / "fill.pgn").string(), to = (dir / "filled.pgn").string();
        {
            std::ofstream o(p, std::ios::binary);
            o << "[White \"A\"]\r\n[Result \"1-0\"]\r\n\r\n1. Nf3 d5 2. d4 a6 3. a3 1-0\r\n\r\n"
              << "[White \"B\"]\n[ECO \"?\"]\n[Black \"C\"]\n\n{[ECO \"X\"]} 1. e4 e5 *\n\n"
              << "[White \"D\"]\n[ECO \"A01\"]\n\n1. e4 e5 *\n\n"
              << "[White \"E\"]\n\n1. h4 *\n\n"
              << "[White \"F\"]\n[SetUp \"1\"]\n[FEN \"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1\"]\n\n1... e5 2. Nf3 *\n";
        }
        const auto pe = [](const std::string& s) { std::string r; for (unsigned char c : s) { char b[4]; std::snprintf(b, 4, "%%%02X", c); r += b; } return r; };
        std::stringstream in, out;
        in << "1 open " << pe(p) << "\n2 ecofill\n3 putchunk " << pe("D00\td4 d5\nD02\td4 d5 Nf3\nB00\te4\nC20\te4 e5\nZ99\te4 e5 Nf3\nC40\te4 e5 Nf3 Ke7 Ke3\n")
           << "\n4 ecofill\n5 openings n\n6 save " << pe(to) << "\n7 opentext\n8 putchunk " << pe("1. e4 *") << "\n9 opentext\n10 putchunk " << pe("B00\te4\n") << "\n11 ecofill\n12 game 0\nquit\n";
        rs::db::run(in, out);
        const std::string o = out.str();
        {   // the change journal: a crash (no "quit") after the change, then the same file again
            const std::string open = "9 cachedir " + pe((dir / "fill cache").string()) + "\n1 open " + pe(p) + "\n";
            std::stringstream a(open + "2 putchunk " + pe("C20\te4 e5\n") + "\n3 ecofill\n"), b(open + "2 recover apply\n3 filter eco1=C20\nquit\n"), oa, ob;
            rs::db::run(a, oa);
            rs::db::run(b, ob);
            CHECK(reply_of(oa.str(), 3).end[3] == "2" && reply_of(ob.str(), 3).end[3] == "2", "codes that were not saved come back after a crash");
        }
        CHECK(reply_of(o, 2).end[2] == "err" && reply_of(o, 4).end[3] == "3", "three games get a code, a game with one and an unknown opening do not");
        std::ifstream f(to, std::ios::binary);
        const std::string s((std::istreambuf_iterator<char>(f)), {});
        CHECK(s.find("[Result \"1-0\"]\r\n[ECO \"D02\"]\r\n\r\n1. Nf3 d5 2. d4") != std::string::npos, "the deepest position counts, in any move order, and the line ends stay");
        CHECK(s.find("[White \"B\"]\n[ECO \"C20\"]\n[Black \"C\"]\n\n{[ECO \"X\"]} 1. e4") != std::string::npos, "a ? makes room for the code, and a comment stays");
        CHECK(s.find("[White \"D\"]\n[ECO \"A01\"]\n\n1. e4") != std::string::npos && s.find("[White \"E\"]\n\n1. h4") != std::string::npos, "the others are as they were");
        CHECK(s.find("KQkq - 0 1\"]\n[ECO \"C20\"]\n\n1... e5") != std::string::npos, "a game that starts later has its opening too");
        CHECK(o.find("%5BECO%20%22B00%22%5D%0A%0A1.") != std::string::npos || o.find("[ECO \"B00\"]") != std::string::npos, "a game without tags gets a blank line after the tag");
    }

    // ----- the same text in a tag of many games ----------------------------------------------------------------------
    {
        const std::string p = (dir / "tags.pgn").string(), to = (dir / "tags2.pgn").string();
        { std::ofstream o(p, std::ios::binary); o << "[White \"A\"]\r\n[Site \"X\"]\r\n\r\n{[Site \"in a comment\"]} 1. e4 *\r\n\r\n[Event \"Old\"]\n[Annotator \"Me\"]\n\n1. d4 *\n\n[Event \"Third\"]\n\n1. c4 *\n"; }
        const auto pe = [](const std::string& s) { std::string r; for (unsigned char c : s) { char b[4]; std::snprintf(b, 4, "%%%02X", c); r += b; } return r; };
        std::stringstream in, out, in2, out2;
        in << "9 cachedir " << pe((dir / "tags cache").string()) << "\n1 open " << pe(p) << "\n2 settag 0,1,77 Event " << pe("\xC5\x9Eile \"Open\" \\ 1\n") << "\n3 settag 0,1 Site " << pe("Y") << "\n4 settag 1 Annotator\n5 settag 1 White\n6 settag 0 FEN x\n7 settag 0 Result 1-0\n";
        rs::db::run(in, out);
        const auto end = [&](int id) { return reply_of(out.str(), id).end; };
        CHECK(end(2)[3] == "2" && end(3)[3] == "2" && end(4)[3] == "1" && end(6)[2] == "err" && end(7)[2] == "err", "settag counts its games and leaves the start position and the result alone");
        // no "quit", as after a crash: the journal brings the changes back
        in2 << "9 cachedir " << pe((dir / "tags cache").string()) << "\n1 open " << pe(p) << "\n2 recover apply\n3 filter event=" << pe("open") << "\n4 save " << pe(to) << "\nquit\n";
        rs::db::run(in2, out2);
        CHECK(reply_of(out2.str(), 3).end[3] == "2", "the change comes back after a crash");
        std::ifstream f(to, std::ios::binary);
        const std::string s((std::istreambuf_iterator<char>(f)), {});
        const std::string ev = "[Event \"\xC5\x9Eile \\\"Open\\\" \\\\ 1\"]";
        CHECK(s.find(ev + "\r\n[White \"A\"]\r\n[Site \"Y\"]\r\n\r\n{[Site \"in a comment\"]} 1. e4") != std::string::npos, "a new Event comes first, another tag keeps its place, a comment is no tag");
        CHECK(s.find(ev + "\n[Site \"Y\"]\n[White \"?\"]\n\n1. d4") != std::string::npos, "an empty text takes a tag out, a needed one becomes ?");
        CHECK(s.find("[Event \"Third\"]\n\n1. c4") != std::string::npos, "a game that was not picked stays as it was");
    }

    // ----- an opening book of the games in the list --------------------------------------------------------------------
    {
        const std::string p = (dir / "mk.pgn").string(), book = (dir / "mk \xC5\x9F.bin").string();
        const std::string fen = "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1", start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", e4 = "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1";
        {
            std::ofstream o(p, std::ios::binary);
            const char* const games[][2] = {{"1. e4 e5 2. Nf3", "1-0"}, {"1. e4 (1. c4) c5 2. Nf3", "1/2-1/2"}, {"1. d4 d5", "0-1"}, {"1. e4 e5 2. Nc3", "0-1"}};
            for (const auto& g : games) o << "[White \"A\"]\n[Black \"B\"]\n[Result \"" << g[1] << "\"]\n\n" << g[0] << " " << g[1] << "\n\n";
            o << "[White \"C\"]\n[Black \"B\"]\n[Result \"1-0\"]\n[SetUp \"1\"]\n[FEN \"" << fen << "\"]\n\n1. e4 Kd7 1-0\n\n";
        }
        const auto pe = [](const std::string& s) { std::string r; for (unsigned char c : s) { char b[4]; std::snprintf(b, 4, "%%%02X", c); r += b; } return r; };
        std::stringstream in, out;
        in << "1 open " << pe(p) << "\n2 mkbook " << pe(book) << " 3 1\n3 bookopen " << pe(book) << "\n4 bookmoves " << pe(start) << "\n5 bookmoves " << pe(e4) << "\n6 bookmoves " << pe(fen)
           << "\n7 mkbook " << pe(book) << " 2 2 black\n8 bookopen " << pe(book) << "\n9 bookmoves " << pe(start) << "\n10 bookmoves " << pe(e4)
           << "\n11 mkbook " << pe(book) << " 3 9\n12 mkbook " << pe((dir / "none" / "x.bin").string()) << " 3 1\n13 filter white=C\n14 mkbook " << pe(book) << " 1 1\n15 mkbook " << pe(book) << "\nquit\n";
        rs::db::run(in, out);
        const auto moves = [&](int id) { std::string s; for (const auto& f : reply_of(out.str(), id).rows) s += f[2] + "=" + f[3] + " "; return s; };
        const auto end = [&](int id) { const auto f = reply_of(out.str(), id).end; std::string s; for (size_t i = 2; i < f.size(); ++i) s += (i > 2 ? " " : "") + f[i]; return s; };
        // start e4 d4, after e4 e5 c5, after d4 d5, after e5 Nf3 Nc3, after c5 Nf3, the position of the last game e4, then Kd7
        CHECK(end(2) == "ok 10 7 5" && end(3) == "ok 10 7", "all moves of all games [" + end(2) + "]");
        CHECK(moves(4) == "e2e4=3 d2d4=1 ", "a win counts two, a draw one, and a move that only lost stays [" + moves(4) + "]");
        CHECK(moves(5) == "e7e5=2 c7c5=1 " && moves(6) == "e2e4=2 ", "the side to move counts the points, and a game starts from its own position [" + moves(5) + "]");
        CHECK(end(7) == "ok 1 1 5" && moves(9).empty() && moves(10) == "e7e5=2 ", "only Black's moves that were played twice");
        CHECK(end(11) == "err No move was played often enough for a book" && end(12) == "err Could not write the book" && end(15).rfind("err usage", 0) == 0, "what went wrong is said");
        CHECK(end(14) == "ok 1 1 1", "the book follows the filter");
        // a book in the place of the games would delete them
        const auto text = [&] { std::ifstream f(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {}); };
        const std::string before = text(), link = (dir / "same.bin").string();
        std::error_code no;
        fs::create_hard_link(p, link, no);
        std::stringstream in2;
        out.str("");
        in2 << "1 open " << pe(p) << "\n2 mkbook " << pe(p) << " 3 1\n3 bookopen " << pe(book) << "\n4 booksave " << pe(p) << "\n5 mkbook " << pe(no ? p : link) << " 3 1\nquit\n";
        rs::db::run(in2, out);
        for (int i : {2, 4, 5}) CHECK(end(i).rfind("err Cannot export over", 0) == 0, "a book over the open database is refused [" + end(i) + "]");
        CHECK(text() == before, "and the games are still there");
    }

    std::error_code ec;
    fs::remove_all(dir, ec);
    std::cout << "rsdb tests: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

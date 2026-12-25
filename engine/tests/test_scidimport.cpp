// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Tests for the Scid import (src/db/scidimport.cpp). The two databases below were written by Scid 5.2 from four games
// made for this test, one database in the format of Scid 4 (it has no Chess960, so it holds three of them) and one in
// the format of Scid 5. The last part damages them at random: that may lose games, but must never crash the importer.
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/cbimport.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

static const char* const SI4 =
    "536369642e7369000190000000000000030000010000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000c5000000000000000100000000"
    "000000136389a88a1fd0a00a1c0a61be6686981307b37480c000000000000000c5007700088700000200030000000001000130120000800000000000000000011101060000000000000000000000013c0008000008000004000500000000010001200000"
    "00000fd0a200000000006a86a80403a390000000000000";
static const char* const SG4 =
    "f30748c3bc626e6572054d79546167036f6e6500000ccf0c0dbfbf0d610b050c0eaf0e0d0caf0c0ecf0b010b0e6722598152b20a3e512fb1436d00093463260c0f4265666f7265207468652067616d65205b25647261772066756c6c2c65342c67726565"
    "6e5d005b2564726177206172726f772c65322c65342c626c75655d2062657374206279207465737400496e6469616e00456e676c69736800697320616c736f20676f6f64005b25636c6b20313a30323a30335d205b256576616c20302e33355d00fa0131"
    "00073172326b332f5036702f382f347050322f382f382f3170362f52334b32522077204b51206536203020333100100d350231640e0d3d100c2f020e3806372e040f746865206c617374206d616e2074616b657320746865206e756d626572206f662074"
    "6865206361707475726564206f6e65000000d1cfef435f0f";
static const char* const SN4 =
    "536369642e736e000000000000000600000100000200000200000100000300000200000200020101410003010100420004010100430005010100440000010f00596c6c646c7a2c204d7573746166610001011100c59a77696572637a2c20446172697573"
    "7a00000309536369642074657374000102013f0000010a00c4b07a6d69722054555200000103332e3100010201003f";
static const char* const SI5 =
    "0000006001000030000000300000000000000000a0d0cfa1a1d01fa60000c0040080620000000000988666bea8890107b37480c000000000020000100300002000000000010000000100000000000000000000008708800100803b00c500000001110100"
    "0000030000000000000000000400000005000000000000000100000001000000a2d00f000000000008000001000004003c010000a8866a0000000203a390000000000000020000000500001001000000010000000100008021d20f000000000001008000"
    "0000310044010000a8866a00000000000000000000000000";
static const char* const SG5 =
    "f30748c3bc626e6572054d79546167036f6e6500000ccf0c0dbfbf0d610b050c0eaf0e0d0caf0c0ecf0b010b0e6722598152b20a3e512fb1436d00093463260c0f4265666f7265207468652067616d65205b25647261772066756c6c2c65342c67726565"
    "6e5d005b2564726177206172726f772c65322c65342c626c75655d2062657374206279207465737400496e6469616e00456e676c69736800697320616c736f20676f6f64005b25636c6b20313a30323a30335d205b256576616c20302e33355d00fa0131"
    "00073172326b332f5036702f382f347050322f382f382f3170362f52334b32522077204b51206536203020333100100d350231640e0d3d100c2f020e3806372e040f746865206c617374206d616e2074616b657320746865206e756d626572206f662074"
    "6865206361707475726564206f6e65000000d1cfef435f0f0756617269616e74084368657373393630fa013100016e726262716b726e2f70707070707070702f382f382f382f382f50505050505050502f4e524242514b524e2077204b516b71202d2030"
    "2031000a0d21a1ba3231b1a42cc44b447309090e0a0f";
static const char* const SN5 =
    "4953636964207465737452c4b07a6d6972205455521b332e3178596c6c646c7a2c204d7573746166618801c59a77696572637a2c204461726975737a0a3f0b3f084108420843084449467265657374796c65";

static std::string bytes(const char* hex) {
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    std::string s;
    for (; *hex; hex += 2) s += char(digit(hex[0]) * 16 + digit(hex[1]));
    return s;
}
static void save(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
static std::string u8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }
static bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }
static std::string one_line(std::string s) { for (char& c : s) if (c == '\n') c = ' '; return s; }
static std::string swapped(std::string s, const std::string& from, const std::string& to) {
    const size_t at = s.find(from);
    if (at != s.npos) s.replace(at, from.size(), to);
    return s;
}

struct Result {
    bool ok = false;
    std::string pgn, err;
    rs::db::CbReport rep;
};
static Result import(const fs::path& src, const fs::path& dst, rs::db::CbOptions opt = {}) {
    std::error_code ec;
    if (!opt.update) fs::remove(dst, ec);
    Result r;
    r.ok = rs::db::cb_import(u8(src), u8(dst), opt, r.rep, r.err);
    if (r.ok) r.pgn = slurp(dst);
    return r;
}
static void write(const fs::path& dir, const std::string& name, const std::string& version, const std::string& index, const std::string& games, const std::string& names) {
    fs::create_directories(dir);
    save(dir / (name + ".si" + version), index);
    save(dir / (name + ".sg" + version), games);
    save(dir / (name + ".sn" + version), names);
}

int main() {
    rs::Bitboards::init();
    rs::Zobrist::init();
    const fs::path dir = fs::temp_directory_path() / "rsbase_scidimport_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string si4 = bytes(SI4), sg4 = bytes(SG4), sn4 = bytes(SN4), si5 = bytes(SI5), sg5 = bytes(SG5), sn5 = bytes(SN5);
    write(dir, "four", "4", si4, sg4, sn4);
    write(dir, "five", "5", si5, sg5, sn5);

    const std::string first =
        "[Event \"Scid test\"]\n[Site \"\xc4\xb0zmir TUR\"]\n[Date \"2024.05.??\"]\n[Round \"3.1\"]\n[White \"Ylldlz, Mustafa\"]\n[Black \"\xc5\x9awiercz, Dariusz\"]\n"
        "[Result \"1-0\"]\n[ECO \"C69\"]\n[WhiteElo \"2588\"]\n[BlackElo \"2657\"]\n[EventDate \"2024.05.01\"]\n[Annotator \"H\xc3\xbc" "bner\"]\n[MyTag \"one\"]\n";
    const std::string first_moves =
        "{[%csl Ge4] Before the game} 1. e4 {[%cal Be2e4] best by test} ( 1. d4 d5 ( 1... Nf6 $5 {Indian} ) 2. c4 ) ( {English} 1. c4 {is also good} ) "
        "1... e5 $1 $14 2. Nf3 Nc6 3. Bb5 a6 4. Bxc6 dxc6 5. O-O Bg4 6. h3 h5 7. d3 Qf6 8. -- O-O-O 9. Be3 Ne7 10. Nbd2 {[%clk 1:02:03] [%eval 0.35]} 1-0";
    const std::string second =
        "[ScidFlags \"EK\"] [Medals \"endgame\"] [SetUp \"1\"] [FEN \"1r2k3/P6p/8/4pP2/8/8/1p6/R3K2R w KQ e6 0 31\"]  "
        "31. fxe6 ( 31. axb8=Q+ Ke7 32. Qxe5+ ) ( 31. a8=N Rxa8 {the last man takes the number of the captured one} 32. Rxa8+ Ke7 ) "
        "31... bxa1=R+ 32. Kd2 Rxh1 33. axb8=N Kd8 1/2-1/2";

    // ----- both formats -----------------------------------------------------------------------------------------
    for (const int version : {4, 5}) {
        const std::string v = "Scid " + std::to_string(version) + ": ";
        const Result r = import(dir / (version == 4 ? "four.si4" : "five.si5"), dir / (version == 4 ? "four.pgn" : "five.pgn"));
        const std::string line = one_line(r.pgn);
        CHECK(r.ok, v + r.err);
        CHECK(r.pgn.rfind(first, 0) == 0, v + "the tags of the first game");
        CHECK(has(line, first_moves), v + "moves, variations, symbols, marks and comments of the first game");
        CHECK(has(line, second), v + "a set-up position with castling, en passant, promotions and a capture that renumbers the men; flags");
        CHECK(!has(r.pgn, "Qh4#"), v + "a deleted game stays out");
        const uint64_t games = version == 4 ? 2 : 3;
        CHECK(r.rep.games == games && r.rep.deleted == 1 && r.rep.records == games + 1, v + "number of games");
        CHECK(r.rep.damaged == 0 && r.rep.unreadable == 0 && r.rep.setups == games - 1 && r.rep.medals == 1 && r.rep.shapes == 2, v + "counters");
        if (version == 5) CHECK(has(line, "[Variant \"Chess960\"] [SetUp \"1\"] [FEN \"nrbbqkrn/pppppppp/8/8/8/8/PPPPPPPP/NRBBQKRN w KQkq - 0 1\"]  1. O-O ( 1. c3 c6 2. Bc2 Bc7 3. d3 d6 4. Be3 Be6 5. Qd2 Qd7 6. O-O-O O-O-O ) 1... O-O *"), "Chess960 with both castlings");
        rs::db::CbOptions keep;
        keep.keep_deleted = true;
        const Result all = import(dir / (version == 4 ? "four.si4" : "five.si5"), dir / "all.pgn", keep);
        CHECK(all.ok && all.rep.games == games + 1 && has(one_line(all.pgn), "1. f3 e5 2. g4 Qh4# 0-1"), v + "deleted games when asked for");
    }

    // ----- version 3: one byte less in each record of the index -----------------------------------------------------
    {
        std::string si3 = si4.substr(0, 9) + char(44) + si4.substr(10, 118);
        si3[8] = char(300 >> 8);
        for (size_t at = 182; at < si4.size(); at += 47) si3 += si4.substr(at, 6) + si4.substr(at + 7, 40);
        write(dir, "three", "3", si3, sg4, sn4);
        const Result r = import(dir / "three.si3", dir / "three.pgn");
        CHECK(r.ok && one_line(r.pgn) == one_line(slurp(dir / "four.pgn")), "Scid 3: the same games " + r.err);
    }

    // ----- names in one byte per letter, as Scid 4 and older kept them ------------------------------------------------
    {
        write(dir, "old", "4", si4, sg4, swapped(sn4, "Ylldlz", "Y\xfdld\xfdz"));
        rs::db::CbOptions opt;
        opt.encoding = "1254";
        CHECK(has(import(dir / "old.si4", dir / "old.pgn", opt).pgn, "[White \"Y\xc4\xb1ld\xc4\xb1z, Mustafa\"]"), "a name in code page 1254");
    }

    // ----- a second import adds only what is new ----------------------------------------------------------------------
    {
        const size_t record = 56;   // of the index of version 5, which has no header
        write(dir, "grow", "5", si5.substr(0, record), sg5, sn5);
        const Result one = import(dir / "grow.si5", dir / "grow.pgn");
        CHECK(one.ok && one.rep.games == 1, "one game at first");
        std::string source;
        CHECK(rs::db::cb_sync_source(u8(dir / "grow.pgn"), source) && source == u8(dir / "grow.si5"), "the PGN knows where it came from");
        write(dir, "grow", "5", si5, sg5, sn5);
        rs::db::CbOptions again;
        again.update = true;
        const Result two = import(dir / "grow.si5", dir / "grow.pgn", again);
        CHECK(two.ok && two.rep.games == 2 && two.rep.known == 1 && one_line(two.pgn) == one_line(slurp(dir / "five.pgn")), "then the two others " + two.err);
        const Result three = import(dir / "grow.si5", dir / "grow.pgn", again);
        CHECK(three.ok && three.rep.games == 0 && three.rep.known == 3 && three.rep.undecoded == 3 && three.pgn == two.pgn, "then nothing, and no game is decoded for it");
    }

    // ----- a database in a .zip archive ---------------------------------------------------------------------------------
    {
        std::string zip, list;
        const std::pair<const char*, const std::string*> files[] = {{"club/Club.sg5", &sg5}, {"club/Club.si5", &si5}, {"club/readme.txt", &sn5}, {"club/Club.sn5", &sn5}};
        for (const auto& [name, data] : files) {
            uint32_t crc = ~0u;
            for (char c : *data) { crc ^= uint8_t(c); for (int k = 0; k < 8; ++k) crc = crc & 1 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1; }
            const auto put = [](std::string& s, uint64_t v, int n) { for (int i = 0; i < n; ++i) s += char(uint8_t(v >> (8 * i))); };
            const size_t at = zip.size(), length = std::string(name).size();
            put(list, 0x02014b50, 4); put(list, 20, 2); put(zip, 0x04034b50, 4);
            for (std::string* s : {&zip, &list}) { put(*s, 20, 2); put(*s, 0, 8); put(*s, ~crc, 4); put(*s, data->size(), 4); put(*s, data->size(), 4); put(*s, length, 2); put(*s, 0, 2); }
            put(list, 0, 8); put(list, 0, 2); put(list, at, 4);
            zip += name; zip += *data; list += name;
        }
        std::string end = "PK\5\6";
        for (const auto& [v, n] : {std::pair<size_t, int>{0, 4}, {4, 2}, {4, 2}, {list.size(), 4}, {zip.size(), 4}, {0, 2}}) for (int i = 0; i < n; ++i) end += char(uint8_t(v >> (8 * i)));
        save(dir / "club.zip", zip + list + end);
        const Result r = import(dir / "club.zip", dir / "club.pgn");
        CHECK(r.ok && r.rep.format == "ZIP SCID5" && r.pgn == slurp(dir / "five.pgn"), "a database in a .zip archive " + r.err);
        CHECK(!fs::exists(dir / "club.pgn.unpack"), "its unpacked files are gone afterwards");
    }

    // ----- an import that is cancelled: at every place where it reports how far it is ---------------------------------------
    {
        const auto listing = [&] { std::set<std::string> l; for (const auto& e : fs::recursive_directory_iterator(dir)) l.insert(u8(e.path()) + ' ' + (e.is_regular_file() ? slurp(e.path()) : "")); return l; };
        struct Cancel {};
        rs::db::CbOptions again;
        again.update = true;
        write(dir, "stop", "5", si5.substr(0, 56), sg5, sn5);
        import(dir / "stop.si5", dir / "stop.pgn");
        write(dir, "stop", "5", si5, sg5, sn5);
        const auto before = listing();
        int cancelled = 0;
        bool clean = true;
        // a new import, an unpacked archive, and an update that would have two more games
        for (const auto& [src, dst] : {std::pair{"five.si5", "new.pgn"}, {"club.zip", "new.pgn"}, {"stop.si5", "stop.pgn"}}) {
            for (int at = 1;; ++at) {
                int call = 0;
                rs::db::CbReport rep;
                std::string err;
                const auto stop = [&](uint64_t, uint64_t, bool) { if (++call == at) throw Cancel{}; };
                try { rs::db::cb_import(u8(dir / src), u8(dir / dst), again, rep, err, stop); break; } catch (const Cancel&) { ++cancelled; }
                clean = clean && listing() == before;
            }
            for (const char* made : {"new.pgn", "new.pgn.cbsync"}) fs::remove(dir / made, ec);
        }
        CHECK(cancelled >= 7 && clean, "a cancelled import leaves everything as it was (" + std::to_string(cancelled) + " places)");
        CHECK(one_line(slurp(dir / "stop.pgn")) == one_line(slurp(dir / "five.pgn")), "and the same import brings the games afterwards");
    }

    // ----- files that are missing or something else --------------------------------------------------------------------
    CHECK(rs::db::cb_is_database("a/B.SI4") && rs::db::cb_is_database("x.si5") && rs::db::cb_is_database("x.si3") && !rs::db::cb_is_database("x.sg4"), "known by the extension");
    save(dir / "alone.si4", si4);
    CHECK(!import(dir / "alone.si4", dir / "alone.pgn").ok && !fs::exists(dir / "alone.pgn"), "an index without its other files is refused");
    write(dir, "wrong", "4", "this is no index of a database, however long it may be, because its first bytes are not the ones of Scid", sg4, sn4);
    CHECK(!import(dir / "wrong.si4", dir / "wrong.pgn").ok, "a file that is no index is refused");

    // ----- damaged files --------------------------------------------------------------------------------------------------
    {
        std::mt19937 rng(20261225);
        int succeeded = 0;
        const int rounds = 3000;
        for (int round = 0; round < rounds; ++round) {
            const bool four = round % 2;
            std::string file[3] = {four ? si4 : si5, four ? sg4 : sg5, four ? sn4 : sn5};
            std::string& b = file[rng() % 3];
            const size_t at = rng() % b.size();
            switch (rng() % 4) {
                case 0: b.resize(at); break;
                case 1: for (int k = 0; k < 6; ++k) b[rng() % b.size()] = char(rng()); break;
                case 2: for (size_t k = at; k < b.size() && k < at + 4; ++k) b[k] = char(0xff); break;
                default: b[at] = char(b[at] ^ (1 << (rng() % 8)));
            }
            write(dir / "fuzz", "f", four ? "4" : "5", file[0], file[1], file[2]);
            succeeded += import(dir / "fuzz" / (four ? "f.si4" : "f.si5"), dir / "fuzz.pgn").ok;
        }
        CHECK(succeeded > rounds / 2 && succeeded < rounds, std::to_string(rounds) + " damaged databases were read without a crash (" + std::to_string(succeeded) + " gave a PGN)");
    }

    fs::remove_all(dir, ec);
    std::cout << "scidimport: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Tests for the ChessBase import (src/db/cbimport). No ChessBase database ships with rsBase, so the test writes
// small ones itself, byte by byte from the published layouts, and checks the PGN that comes out. The second half
// damages those files at random: a broken database may lose games, but it must never crash the importer.
//
//   test_cbimport            the tests
//   test_cbimport <folder>   also imports every .cbh, .2cbh and .cbv found under the folder and prints its report
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/cbimport.hpp"
#include "../src/db/des.hpp"
#include "../src/db/rsdb.hpp"
#include <cctype>
#include <cstdint>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

static void be(Bytes& b, uint64_t v, int n) { for (int i = n - 1; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i))); }
static void le(Bytes& b, uint64_t v, int n) { for (int i = 0; i < n; ++i) b.push_back(uint8_t(v >> (8 * i))); }
static void text(Bytes& b, const std::string& s) { b.insert(b.end(), s.begin(), s.end()); }
static void fixed(Bytes& b, const std::string& s, size_t width) { Bytes f(width, 0); std::memcpy(f.data(), s.data(), std::min(width, s.size())); b.insert(b.end(), f.begin(), f.end()); }
static void save(const fs::path& p, const Bytes& b) { std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size())); }
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
static Bytes slurp_bytes(const fs::path& p) { const std::string s = slurp(p); return Bytes(s.begin(), s.end()); }
// Paths go to the importer as UTF-8, on every platform.
static std::string u8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }
static bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }
// The movetext wraps at 100 columns; the checks on it should not depend on where.
static std::string one_line(std::string s) { for (char& c : s) if (c == '\n') c = ' '; return s; }

// The table that hides move bytes in the most common encoding of a classic database (mode 0).
static const uint8_t T0[256] = {
    0xa2, 0x95, 0x43, 0xf5, 0xc1, 0x3d, 0x4a, 0x6c, 0x53, 0x83, 0xcc, 0x7c, 0xff, 0xae, 0x68, 0xad,
    0xd1, 0x92, 0x8b, 0x8d, 0x35, 0x81, 0x5e, 0x74, 0x26, 0x8e, 0xab, 0xca, 0xfd, 0x9a, 0xf3, 0xa0,
    0xa5, 0x15, 0xfc, 0xb1, 0x1e, 0xed, 0x30, 0xea, 0x22, 0xeb, 0xa7, 0xcd, 0x4e, 0x6f, 0x2e, 0x24,
    0x32, 0x94, 0x41, 0x8c, 0x6e, 0x58, 0x82, 0x50, 0xbb, 0x02, 0x8a, 0xd8, 0xfa, 0x60, 0xde, 0x52,
    0xba, 0x46, 0xac, 0x29, 0x9d, 0xd7, 0xdf, 0x08, 0x21, 0x01, 0x66, 0xa3, 0xf1, 0x19, 0x27, 0xb5,
    0x91, 0xd5, 0x42, 0x0e, 0xb4, 0x4c, 0xd9, 0x18, 0x5f, 0xbc, 0x25, 0xa6, 0x96, 0x04, 0x56, 0x6a,
    0xaa, 0x33, 0x1c, 0x2b, 0x73, 0xf0, 0xdd, 0xa4, 0x37, 0xd3, 0xc5, 0x10, 0xbf, 0x5a, 0x23, 0x34,
    0x75, 0x5b, 0xb8, 0x55, 0xd2, 0x6b, 0x09, 0x3a, 0x57, 0x12, 0xb3, 0x77, 0x48, 0x85, 0x9b, 0x0f,
    0x9e, 0xc7, 0xc8, 0xa1, 0x7f, 0x7a, 0xc0, 0xbd, 0x31, 0x6d, 0xf6, 0x3e, 0xc3, 0x11, 0x71, 0xce,
    0x7d, 0xda, 0xa8, 0x54, 0x90, 0x97, 0x1f, 0x44, 0x40, 0x16, 0xc9, 0xe3, 0x2c, 0xcb, 0x84, 0xec,
    0x9f, 0x3f, 0x5c, 0xe6, 0x76, 0x0b, 0x3c, 0x20, 0xb7, 0x36, 0x00, 0xdc, 0xe7, 0xf9, 0x4f, 0xf7,
    0xaf, 0x06, 0x07, 0xe0, 0x1a, 0x0a, 0xa9, 0x4b, 0x0c, 0xd6, 0x63, 0x87, 0x89, 0x1d, 0x13, 0x1b,
    0xe4, 0x70, 0x05, 0x47, 0x67, 0x7b, 0x2f, 0xee, 0xe2, 0xe8, 0x98, 0x0d, 0xef, 0xcf, 0xc4, 0xf4,
    0xfb, 0xb0, 0x17, 0x99, 0x64, 0xf2, 0xd4, 0x2a, 0x03, 0x4d, 0x78, 0xc6, 0xfe, 0x65, 0x86, 0x88,
    0x79, 0x45, 0x3b, 0xe5, 0x49, 0x8f, 0x2d, 0xb9, 0xbe, 0x62, 0x93, 0x14, 0xe9, 0xd0, 0x38, 0x9c,
    0xb2, 0xc2, 0x59, 0x5d, 0xb6, 0x72, 0x51, 0xf8, 0x28, 0x7e, 0x61, 0x39, 0xe1, 0xdb, 0x69, 0x80,
};

// Hides a list of move codes the way mode 0 does. 254, 255 and 236 are markers and do not advance the counter;
// the two bytes after a 235 belong to the same move.
static Bytes hide(const std::vector<int>& codes) {
    uint8_t inverse[256];
    for (int i = 0; i < 256; ++i) inverse[T0[i]] = uint8_t(i);
    Bytes out;
    unsigned moves = 0;
    for (size_t i = 0; i < codes.size(); ++i) {
        const int c = codes[i];
        out.push_back(uint8_t(inverse[c] + moves));
        if (c == 235 && i + 2 < codes.size() + 0) {
            out.push_back(uint8_t(inverse[codes[i + 1]] + moves));
            out.push_back(uint8_t(inverse[codes[i + 2]] + moves));
            i += 2;
        }
        if (c != 254 && c != 255 && c != 236) ++moves;
    }
    return out;
}

static Bytes entity_file(const std::vector<Bytes>& records, size_t data_size) {
    Bytes f;
    le(f, records.size(), 4); le(f, 0, 4); le(f, 1234567890, 4); le(f, data_size, 4);
    le(f, 0xFFFFFFFFu, 4); le(f, records.size(), 4); le(f, 0, 4);
    for (const Bytes& r : records) {
        le(f, 0xFFFFFFFFu, 4); le(f, 0xFFFFFFFFu, 4); f.push_back(0);   // no children, balanced
        Bytes d = r;
        d.resize(data_size, 0);
        f.insert(f.end(), d.begin(), d.end());
    }
    return f;
}

static uint32_t date(unsigned y, unsigned m, unsigned d) { return (y << 9) | (m << 5) | d; }

struct Annotation { int pos; uint8_t type; Bytes data; };
static Bytes annotation_record(unsigned game, const std::vector<Annotation>& list) {
    Bytes body;
    for (const Annotation& a : list) {
        be(body, uint32_t(a.pos) & 0xFFFFFF, 3);
        body.push_back(a.type);
        be(body, a.data.size() + 6, 2);
        body.insert(body.end(), a.data.begin(), a.data.end());
    }
    Bytes r;
    be(r, game, 3);
    r.insert(r.end(), {0x01, 0x00, 0x0e, 0x0e});
    be(r, list.size() + 1, 3);
    be(r, body.size() + 14, 4);
    r.insert(r.end(), body.begin(), body.end());
    return r;
}

// Writes a classic database of five records into dir: an annotated game with a variation, a game from a set-up
// position, a deleted game, a database text and a game in an encoding the importer does not know.
static fs::path write_classic(const fs::path& dir) {
    fs::create_directories(dir);
    Bytes cbg(26, 0), cba(26, 0), cbh;
    cbh.insert(cbh.end(), {0x00, 0x00, 0x2c, 0x00, 0x2e, 0x01});
    cbh.resize(46, 0);

    auto move_record = [&](uint8_t flags, const Bytes& setup, const Bytes& moves) {
        const uint32_t off = uint32_t(cbg.size());
        cbg.push_back(flags);
        be(cbg, 4 + setup.size() + moves.size(), 3);
        cbg.insert(cbg.end(), setup.begin(), setup.end());
        cbg.insert(cbg.end(), moves.begin(), moves.end());
        return off;
    };
    auto header = [&](uint8_t type, uint32_t moves, uint32_t notes, unsigned result, unsigned medals) {
        Bytes r;
        r.push_back(type);
        be(r, moves, 4); be(r, notes, 4);
        be(r, 0, 3); be(r, 1, 3); be(r, 0, 3); be(r, 0, 3); be(r, 0, 3);
        be(r, date(2026, 12, 16), 3);
        r.push_back(uint8_t(result)); r.push_back(0);
        r.push_back(3); r.push_back(0);
        be(r, 2500, 2); be(r, 2400, 2);
        be(r, (220 + 1) * 128, 2);   // C20
        be(r, medals, 2);
        r.resize(46, 0);
        cbh.insert(cbh.end(), r.begin(), r.end());
    };

    // 1. e4 e5 (1... c5 2. Nf3) 2. Nf3 Nc6. Pawn codes are 111 + 4 * file (+1 for two steps); 105 is the second
    // knight to (-1, +2) and 101 the first knight to (+1, -2).
    const uint32_t m1 = move_record(0, {}, hide({128, 254, 128, 105, 101, 255, 120, 105, 255}));
    const uint32_t a1 = uint32_t(cba.size());
    Bytes best = {0x00, 42}; text(best, "Best by test");
    Bytes sicilian = {0x00, 0}; text(sicilian, "Sicilian, with \xa4" "f6 next");   // a knight figurine in a code-page comment
    Bytes german = {0x00, 53}; text(german, "Bester Zug");
    Bytes game_text = {0x00, 0}; text(game_text, "A model game");
    Bytes link = {0x00, 0x00, 19}; text(link, "https://example.org");
    link.push_back(0);
    const Bytes rec = annotation_record(1, {
        {-1, 0x02, game_text},
        {0, 0x03, {1}},
        {0, 0x02, best},
        {0, 0x02, german},
        {0, 0x05, {2, 34, 36}},                 // a green arrow e2-e4 (squares count from 1)
        {0, 0x04, {4, 36}},                     // a red square e4
        {0, 0x21, {35, 0, 0, 0, 20, 0}},        // +0.35
        {1, 0x07, {0, 1, 30, 0}},               // one and a half minutes
        {2, 0x18, {2}},                         // a critical position in the middlegame
        {3, 0x1c, link},
        {3, 0x18, {4}},                         // a kind that does not exist
        {4, 0x82, sicilian},
        {4, 0x22, {0, 0, 0, 0x40}},             // the tactics medal
    });
    cba.insert(cba.end(), rec.begin(), rec.end());
    header(0x01, m1, a1, 2, 0x02);              // "decided the tournament"

    // King and pawn against king, White to move: 1. e4 Kd7. The board is a bit stream over a1, a2, ... h8.
    Bytes setup = {1, 0, 0, 1};
    {
        std::string bits;
        for (int s = 0; s < 64; ++s) bits += s == 32 ? "10001" : s == 33 ? "10110" : s == 39 ? "11001" : "0";
        bits.resize(192, '0');
        for (int i = 0; i < 24; ++i) { uint8_t v = 0; for (int k = 0; k < 8; ++k) v = uint8_t((v << 1) | (bits[size_t(i * 8 + k)] - '0')); setup.push_back(v); }
    }
    header(0x01, move_record(0x40, setup, hide({112, 6, 255})), 0, 1, 0);
    header(0x81, move_record(0, {}, hide({128, 255})), 0, 0, 0);          // deleted
    header(0x03, 0, 0, 0, 0);                                             // a database text
    header(0x01, move_record(2, {}, hide({128, 255})), 0, 3, 0);          // mode 2: pieces numbered from h8

    Bytes white, black, event;
    fixed(white, "Kaya", 30); fixed(white, "Deniz", 20);
    fixed(black, "M\xfcller", 30); fixed(black, "Jan", 20);               // code page 1252
    fixed(event, "Test Match", 40); fixed(event, "Ankara", 30);
    le(event, date(2026, 12, 1), 4);
    event.insert(event.end(), {2, 0, 0, 0, 0, 0, 12});                    // a match of 12 rounds
    Bytes annotator;
    fixed(annotator, "Suzuki", 45);
    save(dir / "sample.cbh", cbh);
    save(dir / "sample.cbg", cbg);
    save(dir / "sample.cba", cba);
    save(dir / "sample.cbp", entity_file({white, black}, 58));
    save(dir / "sample.cbt", entity_file({event}, 90));
    save(dir / "sample.cbc", entity_file({annotator}, 53));
    return dir / "sample.cbh";
}

// Adds one more game to the classic database in dir, the way saving a new game in ChessBase does: a record at the
// end of the header file and its moves at the end of the move file.
static void add_classic_game(const fs::path& dir, const std::vector<int>& codes, unsigned result) {
    Bytes cbh = slurp_bytes(dir / "sample.cbh"), cbg = slurp_bytes(dir / "sample.cbg");
    Bytes r;
    r.push_back(0x01);
    be(r, cbg.size(), 4); be(r, 0, 4);
    be(r, 1, 3); be(r, 0, 3); be(r, 0, 3); be(r, 0, 3); be(r, 0, 3);
    be(r, date(2026, 12, 17), 3);
    r.push_back(uint8_t(result));
    r.resize(46, 0);
    cbh.insert(cbh.end(), r.begin(), r.end());
    const Bytes moves = hide(codes);
    cbg.push_back(0);
    be(cbg, 4 + moves.size(), 3);
    cbg.insert(cbg.end(), moves.begin(), moves.end());
    save(dir / "sample.cbh", cbh);
    save(dir / "sample.cbg", cbg);
}

// --- the newer format -------------------------------------------------------------------------------------------

static void str(Bytes& b, const std::string& s) { le(b, s.size(), 4); text(b, s); }

static Bytes framed(const Bytes& content, uint8_t tag0, uint8_t tag1) {
    Bytes r = {0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
    le(r, content.size(), 4); le(r, 0, 4);
    r.resize(r.size() + 8, 0);          // the checksum, which the importer does not need
    r.push_back(tag0); r.push_back(tag1);
    r.insert(r.end(), content.begin(), content.end());
    le(r, content.size() + 34, 8);
    return r;
}

// One game, 1. d4 d5 2. c4 c6, with a symbol, a comment, a web link and a quoted game. The four move words are
// the ones a real database uses for these moves.
static fs::path write_v2(const fs::path& dir) {
    fs::create_directories(dir);
    Bytes words;
    for (unsigned w : {0xfffcu, 0xace1u, 0xafcfu, 0xac83u, 0xaf72u, 0xffffu}) le(words, w, 2);
    Bytes cbg(12, 0);
    const uint64_t move_off = cbg.size();
    { const Bytes r = framed(words, 1, 0); cbg.insert(cbg.end(), r.begin(), r.end()); }

    Bytes notes;
    le(notes, 0, 4); le(notes, 2, 4);
    le(notes, 0x03, 2); notes.insert(notes.end(), {1, 0, 0});
    le(notes, 0x02, 2); le(notes, 0, 2); le(notes, 0, 2); str(notes, "Queen's pawn");
    le(notes, 1, 4); le(notes, 3, 4);
    le(notes, 0x09, 2); notes.insert(notes.end(), {0, 0, 1, 0, 0, 0}); le(notes, 45, 4); le(notes, 4, 2);   // a question
    for (const char* s : {"How does Black answer?", "Take the centre", "", ""}) {
        le(notes, *s ? 1 : 0, 2);
        if (*s) { le(notes, 0, 2); str(notes, s); }
    }
    notes.push_back(1); le(notes, 0, 4); le(notes, 1, 2); le(notes, 0, 2); str(notes, "Well done");
    le(notes, 0x1c, 2); notes.push_back(1); str(notes, "https://example.org"); str(notes, "");
    le(notes, 0x13, 2);                                    // a quoted game with two moves
    notes.push_back(1); le(notes, 2, 2); le(notes, 0, 2); le(notes, 1, 4); notes.push_back(0);
    for (const char* s : {"Fischer", "Robert", "Spassky", "Boris", "Reykjavik", "World Championship"}) {
        notes.push_back(uint8_t(std::strlen(s) + 1)); text(notes, s); notes.push_back(0);
    }
    { Bytes info(35, 0); const uint32_t d = date(1972, 7, 11); std::memcpy(info.data(), &d, 4); notes.insert(notes.end(), info.begin(), info.end()); }
    notes.resize(notes.size() + 44, 0);
    for (int i = 0; i < 2; ++i) { notes.insert(notes.end(), {1, 0, 1, 0, 0}); str(notes, "FIDE"); }
    notes.resize(notes.size() + 29, 0);
    le(notes, 2, 4); notes.resize(notes.size() + 10, 0); le(notes, 0, 4);
    le(notes, 3, 4); le(notes, 1, 4);
    le(notes, 0x02, 2); le(notes, 0, 2); le(notes, 7, 2); str(notes, "After the quoted game");
    le(notes, 0x7fffffff, 4);
    Bytes cba(12, 0);
    const uint64_t note_off = cba.size();
    { const Bytes r = framed(notes, 0x00, 0x20); cba.insert(cba.end(), r.begin(), r.end()); }

    Bytes cbh(192, 0), r(192, 0);
    r[0] = 1; r[2] = 1; r[3] = 1;
    auto put = [&](size_t off, uint64_t v, int n) { for (int i = 0; i < n; ++i) r[off + size_t(i)] = uint8_t(v >> (8 * i)); };
    put(0x08, move_off, 8); put(0x10, note_off, 8);
    put(0x18, 0, 8); put(0x20, 1, 8); put(0x28, 0, 8); put(0x30, 0, 8); put(0x38, 0, 8);
    put(0x40, uint64_t(-1), 8); put(0x48, uint64_t(-1), 8);
    r[0x58] = 3;                                           // an unfinished game
    put(0x5a, 2, 2); put(0x60, 2700, 2); put(0x70, 2650, 2);
    put(0x80, (300 + 6 + 1) * 128, 2);                     // D06
    put(0xbc, date(2026, 12, 16), 4);
    cbh.insert(cbh.end(), r.begin(), r.end());

    // The name file: a big-endian header, then block i with player i, tournament i and source i in fixed containers.
    const size_t SIZE[6] = {1024, 1120, 220, 1024, 314, 532};
    Bytes lid;
    be(lid, 184, 4); be(lid, 6, 4);
    for (size_t s : SIZE) { be(lid, s, 4); be(lid, 2, 8); be(lid, uint64_t(-1), 8); }
    lid.resize(184, 0);
    auto container = [&](const Bytes& body, size_t size) { Bytes c; le(c, body.size(), 4); c.insert(c.end(), body.begin(), body.end()); c.resize(size, 0); lid.insert(lid.end(), c.begin(), c.end()); };
    Bytes p0, p1, tour, src;
    str(p0, "\xc3\x87" "elik"); str(p0, "Ay\xc5\x9f" "e");    // UTF-8 names
    str(p1, "Ivanov"); str(p1, "");
    str(tour, "Istanbul"); str(tour, "Open");
    { Bytes tail(108, 0); const uint32_t d = date(2026, 12, 10); std::memcpy(tail.data(), &d, 4); tail[4] = 4; tail[10] = 9; tour.insert(tour.end(), tail.begin(), tail.end()); }
    str(src, "My games"); str(src, "rsBase"); le(src, date(2026, 1, 1), 4); le(src, 0, 4); le(src, 0, 4);
    container(p0, SIZE[0]); container(tour, SIZE[1]); container(src, SIZE[2]); container({}, SIZE[3]); container({}, SIZE[4]); container({}, SIZE[5]);
    container(p1, SIZE[0]);

    save(dir / "new.2cbh", cbh);
    save(dir / "new.2cbg", cbg);
    save(dir / "new.2cba", cba);
    save(dir / "new.2lid", lid);
    return dir / "new.2cbh";
}

// --- archives ---------------------------------------------------------------------------------------------------

// An LZ stream of literals only: a zero control word in front of every sixteen bytes.
static Bytes lz_literals(const Bytes& in) {
    Bytes out;
    for (size_t i = 0; i < in.size(); i += 16) {
        out.push_back(0); out.push_back(0);
        out.insert(out.end(), in.begin() + std::ptrdiff_t(i), in.begin() + std::ptrdiff_t(std::min(in.size(), i + 16)));
    }
    return out;
}

// A Huffman block in which every byte value has the 8-bit code that is its own value.
static Bytes huffman_plain(const Bytes& in) {
    std::string bits;
    for (int v = 0; v < 256; ++v) { bits += "1000"; for (int k = 7; k >= 0; --k) bits += char('0' + ((v >> k) & 1)); }
    for (uint8_t b : in) for (int k = 7; k >= 0; --k) bits += char('0' + ((b >> k) & 1));
    while (bits.size() % 8) bits += '0';
    Bytes out;
    be(out, in.size(), 2);
    for (size_t i = 0; i < bits.size(); i += 8) { uint8_t v = 0; for (int k = 0; k < 8; ++k) v = uint8_t((v << 1) | (bits[i + size_t(k)] - '0')); out.push_back(v); }
    return out;
}

struct Member { std::string name; int mode; Bytes plain; Bytes packed_override; };

static Bytes archive_of(const std::vector<Member>& members) {
    std::vector<Bytes> streams;
    for (const Member& m : members) {
        Bytes s;
        // blocks of at most 20000 plain bytes, each with its own mode byte
        for (size_t at = 0; at < m.plain.size() || (at == 0 && m.plain.empty()); at += 20000) {
            const Bytes part(m.plain.begin() + std::ptrdiff_t(at), m.plain.begin() + std::ptrdiff_t(std::min(m.plain.size(), at + 20000)));
            Bytes payload = m.mode == 0 ? part : m.mode == 1 ? lz_literals(part) : m.mode == 2 ? huffman_plain(part) : huffman_plain(lz_literals(part));
            if (!m.packed_override.empty()) payload = m.packed_override;
            le(s, payload.size() + 1, 2); le(s, 0x1234, 2);
            s.push_back(uint8_t(m.mode));
            s.insert(s.end(), payload.begin(), payload.end());
            if (m.plain.empty()) break;
        }
        streams.push_back(s);
    }
    Bytes a = {0x08, 0x00};
    le(a, members.size(), 2);
    a.insert(a.end(), {173, 0x00, 0x03, 0x00});
    uint64_t off = 8 + members.size() * 173;
    for (size_t i = 0; i < members.size(); ++i) {
        fixed(a, members[i].name, 128);
        le(a, off, 4); le(a, streams[i].size(), 4); le(a, members[i].plain.size(), 4);
        a.insert(a.end(), {1, 0, 0, 0x34, 1, 0, 0, 0, 0});
        le(a, off, 4); le(a, 0, 4); le(a, streams[i].size(), 8); le(a, members[i].plain.size(), 8);
        off += streams[i].size();
    }
    for (const Bytes& s : streams) a.insert(a.end(), s.begin(), s.end());
    return a;
}

static std::string import(const fs::path& src, const fs::path& dst, rs::db::CbReport& rep, std::string& err, bool& ok,
                          const std::string& encoding = "auto") {
    std::error_code ec;
    fs::remove(dst, ec);
    rs::db::CbOptions opt;
    opt.encoding = encoding;
    ok = rs::db::cb_import(u8(src), u8(dst), opt, rep, err);
    return ok ? slurp(dst) : std::string();
}

int main(int argc, char** argv) {
    rs::Bitboards::init();
    rs::Zobrist::init();
    const fs::path dir = fs::temp_directory_path() / "rsbase_cbimport_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    rs::db::CbReport rep;
    std::string err;
    bool ok = false;

    // ----- a classic database ------------------------------------------------------------------------------------
    const fs::path cbh = write_classic(dir / "classic");
    std::string pgn = import(cbh, dir / "classic.pgn", rep, err, ok);
    CHECK(ok, "classic import: " + err);
    CHECK(rep.format == "CBH" && rep.records == 5, "classic: format and record count");
    CHECK(rep.games == 3 && rep.deleted == 1 && rep.texts == 1, "classic: three games written, one deleted, one text");
    CHECK(rep.unreadable == 1 && rep.damaged == 0, "classic: the mode 2 game is counted as unreadable");
    CHECK(rep.setups == 1 && rep.variations == 1 && rep.moves == 8, "classic: set-up game, one variation, eight moves");
    CHECK(has(pgn, "[White \"Kaya, Deniz\"]") && has(pgn, "[Black \"M\xc3\xbcller, Jan\"]"), "classic: names, the second one converted from code page 1252");
    CHECK(has(pgn, "[Event \"Test Match\"]") && has(pgn, "[Site \"Ankara\"]") && has(pgn, "[Date \"2026.12.16\"]") && has(pgn, "[Round \"3\"]"), "classic: event, site, date, round");
    CHECK(has(pgn, "[Result \"1-0\"]") && has(pgn, "[ECO \"C20\"]") && has(pgn, "[WhiteElo \"2500\"]") && has(pgn, "[BlackElo \"2400\"]"), "classic: result, ECO, ratings");
    CHECK(has(pgn, "[Annotator \"Suzuki\"]") && has(pgn, "[EventType \"match\"]") && has(pgn, "[EventRounds \"12\"]") && has(pgn, "[EventDate \"2026.12.01\"]"), "classic: annotator and tournament details");
    CHECK(has(pgn, "[Medals \"tournament tactics\"]") && rep.medals == 1, "classic: the medal of the game and the one set on a move");
    CHECK(has(one_line(pgn), "{A model game} 1. e4 $1 {[%csl Re4][%cal Ge2e4][%eval 0.35] EN: Best by test} {DE: Bester Zug}"), "classic: game text, symbol, shapes, evaluation, comments in two languages");
    CHECK(has(one_line(pgn), "1... e5 {[%emt 0:01:30]} ( {Sicilian, with Nf6 next} 1... c5 2. Nf3 ) 2. Nf3 {[%crit middlegame]} Nc6 {https://example.org} 1-0"), "classic: time spent, variation with a comment before its move, web link");
    CHECK(rep.critical == 1 && rep.lost["critical position marks"] == 1, "classic: a critical position comes across, an unknown kind of it is reported");
    CHECK(has(pgn, "[SetUp \"1\"]") && has(pgn, "[FEN \"4k3/8/8/8/8/8/4P3/4K3 w - - 0 1\"]") && has(one_line(pgn), "1. e4 Kd7 1/2-1/2"), "classic: the set-up position and its moves");
    CHECK(rep.comments == 5 && rep.symbols == 1 && rep.shapes == 1 && rep.evals == 1 && rep.times == 1, "classic: report counters");
    CHECK(fs::exists(cbh) && fs::file_size(cbh) == 46 * 6, "classic: the source file is untouched");

    // the output must not replace a file that is already there, and must be a .pgn
    rs::db::CbOptions opt;
    CHECK(!rs::db::cb_import(u8(cbh), u8(dir / "classic.pgn"), opt, rep, err) && has(err, "already exists"), "an existing output file is refused");
    CHECK(!rs::db::cb_import(u8(cbh), u8(dir / "classic.cbg"), opt, rep, err), "an output that is not a .pgn is refused");
    CHECK(!rs::db::cb_import(u8(dir / "classic" / "sample.cbz"), u8(dir / "z.pgn"), opt, rep, err) && err == rs::db::CBZ_NEEDS_PASSWORD, "a protected archive without a password is refused with the reason");
    CHECK(rs::db::cb_is_database("a/b/Mega.CBH") && rs::db::cb_is_database("x.2cbh") && rs::db::cb_is_database("x.cbv") && !rs::db::cb_is_database("x.pgn"), "cb_is_database goes by the extension, in any case");

    // ----- training questions --------------------------------------------------------------------------------------
    // ChessBase keeps a question on the move that answers it. rsBase asks after a move and expects the next one, so
    // the question is written one move earlier: after 1. e4 when 1... e5 is the answer, and in front of the first
    // move when that is the answer. A question on a variation's first move has no such place.
    {
        const fs::path d = dir / "quiz";
        const fs::path db = write_classic(d);
        Bytes cba = slurp_bytes(d / "sample.cba"), h = slurp_bytes(d / "sample.cbh");
        auto question = [](int seconds, int points) { Bytes q(5, 0); le(q, uint64_t(seconds), 4); le(q, uint64_t(points), 2); return q; };
        auto attach = [&](unsigned game, const std::vector<Annotation>& list) {
            const size_t at = cba.size();
            const Bytes r = annotation_record(game, list);
            cba.insert(cba.end(), r.begin(), r.end());
            for (int i = 0; i < 4; ++i) h[46 * game + 5 + size_t(i)] = uint8_t(at >> (8 * (3 - i)));
        };
        attach(1, {{1, 0x09, question(30, 5)}, {4, 0x09, question(0, 2)}});   // on 1... e5, and on 1... c5 in the variation
        attach(2, {{0, 0x09, question(0, 3)}, {1, 0x09, question(90, 10)}});  // on 1. e4 and on 1... Kd7
        save(d / "sample.cba", cba);
        save(d / "sample.cbh", h);
        pgn = import(db, dir / "quiz.pgn", rep, err, ok);
        CHECK(ok && rep.training == 3, "three training questions come across [" + std::to_string(rep.training) + "]");
        CHECK(has(one_line(pgn), "1. e4 {[%quiz 5 30]} e5 ( 1... c5 2. Nf3 ) 2. Nf3 Nc6 1-0"), "a question stands after the move before its answer");
        CHECK(has(one_line(pgn), "{[%quiz 3 0]} 1. e4 {[%quiz 10 90]} Kd7 1/2-1/2"), "a question answered by the first move stands in front of it");
        CHECK(rep.lost["training questions on the first move of a variation"] == 1 && rep.examples["training questions on the first move of a variation"] == std::vector<uint64_t>{1},
              "a question on a variation's first move is reported with its game");
    }

    // ----- importing the same database again ---------------------------------------------------------------------
    {
        const fs::path d = dir / "again";
        const fs::path db = write_classic(d), out = dir / "again.pgn";
        std::string first = import(db, out, rep, err, ok);
        CHECK(ok && rep.examples["critical position marks"] == std::vector<uint64_t>{1} && rep.examples["unreadable"] == std::vector<uint64_t>{5},
              "the report names the games that lost something by their ChessBase number");
        std::string source;
        CHECK(rs::db::cb_sync_source(u8(out), source) && source == u8(db), "an import leaves the list a later update needs, with the database it came from");

        rs::db::CbOptions again;
        again.update = true;
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(ok && rep.update && rep.games == 0 && rep.known == 3 && slurp(out) == first, "an update of an unchanged database adds nothing and leaves the PGN as it was");
        CHECK(rep.undecoded == 3, "and knows every game by its stored bytes [" + std::to_string(rep.undecoded) + "]");
        // The list of version 1 had no hash of the stored bytes. Its games are found the long way once, then quickly.
        const fs::path listed = dir / "again.pgn.cbsync";
        const std::string list2 = slurp(listed);
        {
            const size_t head = list2.find('\n', list2.find('\n') + 1) + 1;
            CHECK(list2.rfind("rsbase-cbsync 2\n", 0) == 0 && list2.size() == head + 3 * 24, "the list has 24 bytes for each of the three games");
            std::string list1 = list2.substr(0, head);
            list1[14] = '1';
            for (size_t at = head; at < list2.size(); at += 24) list1 += list2.substr(at, 16);
            std::ofstream(listed, std::ios::binary) << list1;
        }
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(ok && rep.games == 0 && rep.known == 3 && rep.undecoded == 0 && slurp(out) == first, "a list of version 1 still serves: nothing is added");
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(ok && rep.games == 0 && rep.known == 3 && rep.undecoded == 3, "and the update after that decodes nothing");
        CHECK(slurp(listed) == list2, "the new lines took the place of the old ones");
        std::ofstream(listed, std::ios::binary) << list2;
        fs::last_write_time(listed, fs::file_time_type::clock::now() - std::chrono::hours(1));
        const auto stamp = fs::last_write_time(listed);   // as the disk keeps it: Windows rounds to 100 ns
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(ok && rep.games == 0 && fs::last_write_time(listed) == stamp && slurp(listed) == list2, "an update that finds nothing new leaves the list alone");

        // a new game in ChessBase: 1. e4 e5 0-1
        add_classic_game(d, {128, 128, 255}, 0);
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        std::string now = slurp(out);
        CHECK(ok && rep.games == 1 && rep.known == 3 && rep.records == 6, "an update adds the one new game");
        CHECK(now.size() > first.size() && now.compare(0, first.size(), first) == 0, "the games from before are untouched and the new one follows them");
        CHECK(has(now.substr(first.size()), "[Date \"2026.12.17\"]") && has(one_line(now.substr(first.size())), "1. e4 e5 0-1"), "the new game is the one that was added in ChessBase");
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(ok && rep.games == 0 && rep.known == 4 && slurp(out) == now, "a third run adds nothing");

        // Work done on the PGN in rsBase must not make its games look new: the list describes what ChessBase held.
        std::string edited = now;
        edited.replace(edited.find("{A model game}"), 14, "{A model game, now with my own notes}");
        while (!edited.empty() && edited.back() == '\n') edited.pop_back();   // and a file that ends without an empty line
        std::ofstream(out, std::ios::binary) << edited;
        add_classic_game(d, {120, 255}, 3);                                   // 1. c4 *
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        now = slurp(out);
        CHECK(ok && rep.games == 1 && rep.known == 4, "after the PGN was edited in rsBase an update still adds only the new game");
        CHECK(has(now, "now with my own notes") && has(now, "0-1\n\n[Event ") && has(one_line(now), "1. c4 *"), "the edit is kept and the new game starts after an empty line");

        // A corrected name changes the text of the player's games, and compacting renumbers the games. Neither
        // makes a game new.
        Bytes white, black;
        fixed(white, "Kaya", 30); fixed(white, "Deniz Can", 20);
        fixed(black, "M\xfcller", 30); fixed(black, "Jan", 20);
        save(d / "sample.cbp", entity_file({white, black}, 58));
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(ok && rep.games == 0 && rep.known == 5 && rep.undecoded == 5 && slurp(out) == now, "a player's name corrected in ChessBase does not bring the games again");
        white.clear();
        fixed(white, "Kaya", 30); fixed(white, "Deniz", 20);
        save(d / "sample.cbp", entity_file({white, black}, 58));
        {
            Bytes h = slurp_bytes(d / "sample.cbh");
            h.erase(h.begin() + 46 * 3, h.begin() + 46 * 5);   // the deleted game and the text go; later games move up
            save(d / "sample.cbh", h);
        }
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(ok && rep.games == 0 && rep.records == 5 && slurp(out) == now, "a compacted database, with its games renumbered, does not bring them again");
        CHECK(rep.undecoded < rep.known, "games with new numbers are compared by their text");
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(ok && rep.games == 0 && rep.undecoded == rep.known && slurp(out) == now, "and known by their new numbers from then on");

        // A game that got a new move in ChessBase comes again; the copy from before stays.
        {
            Bytes g = slurp_bytes(d / "sample.cbg"), h = slurp_bytes(d / "sample.cbh");
            const size_t at = g.size();
            const Bytes moves = hide({120, 128, 255});         // 1. c4 e5 *
            g.push_back(0); be(g, 4 + moves.size(), 3); g.insert(g.end(), moves.begin(), moves.end());
            const size_t last = h.size() - 46;
            for (int i = 0; i < 4; ++i) h[last + 1 + size_t(i)] = uint8_t(at >> (8 * (3 - i)));
            save(d / "sample.cbg", g); save(d / "sample.cbh", h);
        }
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        const std::string grown = slurp(out);
        CHECK(ok && rep.games == 1 && has(one_line(grown), "1. c4 *") && has(one_line(grown), "1. c4 e5 *"), "a game changed in ChessBase is added beside its earlier copy");

        // An update that fails leaves the PGN and its list exactly as they were.
        const std::string list = slurp(dir / "again.pgn.cbsync");
        add_classic_game(d, {128, 255}, 3);
        fs::rename(d / "sample.cbp", d / "sample.away");
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(!ok && slurp(out) == grown && slurp(dir / "again.pgn.cbsync") == list, "a failed update changes neither the PGN nor the list");
        CHECK(!fs::exists(dir / "again.pgn.adding") && !fs::exists(dir / "again.pgn.cbsync.part"), "a failed update leaves no working files");
        fs::rename(d / "sample.away", d / "sample.cbp");

        // Without the list there is nothing to compare with, and an update must not guess.
        fs::remove(dir / "again.pgn.cbsync");
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(!ok && has(err, "earlier ChessBase import") && slurp(out) == grown, "a PGN without its list is refused and left alone");
        // update on a path that does not exist yet is an ordinary import
        ok = rs::db::cb_import(u8(db), u8(dir / "again2.pgn"), again, rep, err);
        CHECK(ok && !rep.update && rep.games == 6 && fs::exists(dir / "again2.pgn.cbsync"), "an update with no earlier PGN imports everything");
    }

    // ----- what an update may not overlook --------------------------------------------------------------------------
    // ChessBase writes a changed record over the old one when it fits, so a game can change while its line in the
    // header file, its offsets and every file size stay the same. Here each byte of the move and note files changes
    // in turn. The update must decide about every game as an import that decodes them all.
    for (const bool newer : {false, true}) {
        const fs::path d = dir / (newer ? "bytes2" : "bytes1");
        const fs::path db = newer ? write_v2(d) : write_classic(d), out = dir / "bytes.pgn", list = dir / "bytes.pgn.cbsync";
        rs::db::CbOptions plain, again;
        again.update = true;
        auto clear = [&] { fs::remove(out); fs::remove(list); };
        clear();
        const bool made = rs::db::cb_import(u8(db), u8(out), plain, rep, err);
        const uint64_t all = rep.games;
        ok = rs::db::cb_import(u8(db), u8(out), again, rep, err);
        CHECK(made && ok && all > 0 && rep.known == all && rep.undecoded == all, "an unchanged database: no game is decoded");
        const std::string before = slurp(out), keys = slurp(list);
        // the same list without the third hash makes every game take the long way
        std::string slow;
        {
            const size_t head = keys.find('\n', keys.find('\n') + 1) + 1;
            slow = keys.substr(0, head);
            slow[14] = '1';
            for (size_t at = head; at < keys.size(); at += 24) slow += keys.substr(at, 16);
        }
        int tried = 0, differ = 0, added = 0;
        for (const std::string ext : {newer ? "new.2cbg" : "sample.cbg", newer ? "new.2cba" : "sample.cba"}) {
            const Bytes sound = slurp_bytes(d / ext);
            for (size_t i = 0; i < sound.size(); ++i) {
                Bytes b = sound;
                b[i] = uint8_t(b[i] + 1 + i % 7);
                save(d / ext, b);
                std::string result[2];
                uint64_t games[2] = {0, 0};
                for (int way = 0; way < 2; ++way) {
                    std::ofstream(out, std::ios::binary) << before;
                    std::ofstream(list, std::ios::binary) << (way ? slow : keys);
                    if (!rs::db::cb_import(u8(db), u8(out), again, rep, err)) { result[way] = "failed"; continue; }
                    result[way] = slurp(out);
                    games[way] = rep.games;
                }
                ++tried;
                differ += result[0] != result[1] || games[0] != games[1];
                added += games[0] > 0;
            }
            save(d / ext, sound);
        }
        CHECK(tried > 100 && differ == 0, "a changed byte in the stored moves or notes is noticed [" + std::to_string(differ) + " of " + std::to_string(tried) + "]");
        CHECK(added > 20, "and brings the changed game [" + std::to_string(added) + "]");
        clear();
    }

    // ----- the same through the database core, as the app asks for it -----------------------------------------------
    {
        const fs::path d = dir / "core";
        const fs::path db = write_classic(d), out = dir / "core.pgn";
        auto arg = [](const fs::path& p) {   // the protocol separates arguments by spaces
            std::string e;
            for (unsigned char c : u8(p)) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } }
            return e;
        };
        std::stringstream in, answer;
        in << "1 cbimport " << arg(db) << ' ' << arg(out) << "\n2 cbimport " << arg(db) << ' ' << arg(out) << " auto update\n3 cbimport " << arg(db) << ' ' << arg(out) << "\nquit\n";
        rs::db::run(in, answer);
        const std::string a = answer.str();
        CHECK(has(a, "1\tcb\tformat\tCBH\n") && has(a, "1\tcb\tupdate\t0\n") && has(a, "1\tcb\tgames\t3\n") && has(a, "1\tcb\tknown\t0\n") && has(a, "1\tcb\tcritical\t1\n") && has(a, "1\tend\tok\t3\n"), "cbimport reports its counters");
        CHECK(has(a, "1\tlost\tcritical position marks\t1\n") && has(a, "1\texample\tcritical position marks\t1\n") && has(a, "1\texample\tunreadable\t5\n"), "and where the losses were");
        CHECK(has(a, "2\tcb\tupdate\t1\n") && has(a, "2\tcb\tgames\t0\n") && has(a, "2\tcb\tknown\t3\n") && has(a, "2\tend\tok\t0\n"), "cbimport ... update adds nothing the second time");
        CHECK(has(a, "3\tend\terr\t") && has(a, "already exists"), "without update an existing file is still refused");
    }

    // A database whose names are Cyrillic in code page 1251 is recognised by its player names.
    {
        const fs::path d = dir / "cyr";
        write_classic(d);
        Bytes a, b;
        fixed(a, "\xca\xe0\xf0\xef\xee\xe2", 30); fixed(a, "\xc0\xed\xe0\xf2\xee\xeb\xe8\xe9", 20);   // Карпов, Анатолий
        fixed(b, "\xca\xe0\xf1\xef\xe0\xf0\xee\xe2", 30); fixed(b, "\xc3\xe0\xf0\xf0\xe8", 20);       // Каспаров, Гарри
        std::vector<Bytes> many;
        for (int i = 0; i < 6; ++i) { many.push_back(a); many.push_back(b); }
        save(d / "sample.cbp", entity_file(many, 58));
        pgn = import(d / "sample.cbh", dir / "cyr.pgn", rep, err, ok);
        CHECK(ok && rep.encoding == "windows-1251", "Cyrillic names select code page 1251");
        CHECK(has(pgn, "[White \"\xd0\x9a\xd0\xb0\xd1\x80\xd0\xbf\xd0\xbe\xd0\xb2, \xd0\x90\xd0\xbd\xd0\xb0\xd1\x82\xd0\xbe\xd0\xbb\xd0\xb8\xd0\xb9\"]"), "Cyrillic names come out as UTF-8");
        pgn = import(d / "sample.cbh", dir / "cyr2.pgn", rep, err, ok, "1252");
        CHECK(ok && rep.encoding == "windows-1252", "a code page given by the user wins over the guess");
    }

    // A database without its move file fails with a message that says which file is missing.
    {
        const fs::path d = dir / "broken";
        write_classic(d);
        fs::remove(d / "sample.cbg");
        import(d / "sample.cbh", dir / "broken.pgn", rep, err, ok);
        CHECK(!ok && has(err, ".cbg") && !fs::exists(dir / "broken.pgn"), "a missing move file is named, and no output is left behind");
    }

    // ----- the newer format --------------------------------------------------------------------------------------
    const fs::path v2 = write_v2(dir / "v2");
    pgn = import(v2, dir / "v2.pgn", rep, err, ok);
    CHECK(ok, "2CBH import: " + err);
    CHECK(rep.format == "2CBH" && rep.games == 1 && rep.damaged == 0 && rep.moves == 4, "2CBH: one game of four moves");
    CHECK(has(pgn, "[White \"\xc3\x87" "elik, Ay\xc5\x9f" "e\"]") && has(pgn, "[Black \"Ivanov\"]"), "2CBH: player names");
    CHECK(has(pgn, "[Event \"Open\"]") && has(pgn, "[Site \"Istanbul\"]") && has(pgn, "[EventType \"swiss\"]") && has(pgn, "[EventRounds \"9\"]"), "2CBH: the place is stored before the title");
    CHECK(has(pgn, "[ECO \"D06\"]") && has(pgn, "[WhiteElo \"2700\"]") && has(pgn, "[Round \"2\"]") && has(pgn, "[Result \"*\"]") && has(pgn, "[SourceTitle \"My games\"]"), "2CBH: header fields");
    CHECK(has(one_line(pgn), "1. d4 $1 {[%quiz 4 45 How does Black answer?] Queen's pawn} 1... d5 {https://example.org} {Fischer, Robert - Spassky, Boris, World Championship 1972} 2. c4 c6 {After the quoted game} *"),
          "2CBH: symbol, comment, training question, web link, quoted game, and the comment after it");
    CHECK(rep.lost["moves of games quoted inside a comment"] == 1, "2CBH: the moves of the quoted game are reported");
    CHECK(rep.training == 1 && rep.lost["help texts and feedback of training questions"] == 1, "2CBH: a question's other texts are reported once");

    // ----- archives ----------------------------------------------------------------------------------------------
    {
        std::vector<Member> members;
        const char* ext[] = {".cbh", ".cbg", ".cba", ".cbp", ".cbt", ".cbc"};
        int mode = 0;
        for (const char* e : ext) members.push_back({std::string("Packed") + e, mode++ % 4, slurp_bytes(dir / "classic" / (std::string("sample") + e)), {}});
        // members an importer must not write: a picture in a folder, and two names that try to leave the folder
        members.push_back({"Packed.bmp\\1.bmp", 0, {1, 2, 3}, {}});
        members.push_back({"..\\escape.cbh", 0, {1, 2, 3}, {}});
        members.push_back({"C:\\escape.cbh", 0, {1, 2, 3}, {}});
        save(dir / "Packed.cbv", archive_of(members));
        const std::string direct = slurp(dir / "classic.pgn");
        pgn = import(dir / "Packed.cbv", dir / "packed.pgn", rep, err, ok);
        CHECK(ok && rep.format == "CBV CBH", "archive import: " + err);
        CHECK(pgn == direct, "an archive gives the same PGN as the database it holds");
        CHECK(!fs::exists(dir / "packed.pgn.unpack") && !fs::exists(dir / "escape.cbh") && !fs::exists(dir.parent_path() / "escape.cbh"), "the unpack folder is removed and nothing was written outside it");

        // ---- the same archive protected by a password (.cbz) ----
        {
            using rs::db::Des;
            // the cipher against the worked example of the standard, and against the first block of a real .cbz
            // (password "password") as published in the cbvault notes
            uint8_t key[8] = {0x13, 0x34, 0x57, 0x79, 0x9B, 0xBC, 0xDF, 0xF1}, block[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
            const uint8_t want[8] = {0x85, 0xE8, 0x13, 0x54, 0x0F, 0x0A, 0xB4, 0x05};
            Des(key).encrypt(block);
            CHECK(std::equal(block, block + 8, want), "DES enciphers the standard example");
            Des(key).decrypt(block);
            CHECK(block[0] == 0x01 && block[7] == 0xEF, "and deciphers it again");
            uint8_t real[8] = {0x47, 0x87, 0x2B, 0x61, 0xA2, 0xDE, 0x89, 0x55};
            CHECK(rs::db::cbz_key("password", key), "a key from a password");
            Des(key).decrypt(real);
            CHECK(rs::db::cbv_header(real) && real[2] == 0x0C, "the first block of a real .cbz deciphers to an archive header with 12 files");
            const uint8_t folded[8] = {0xAA, 0x93, 0x33, 0xAB, 0xA9, 0xB3, 0xBC, 0x24};
            rs::db::cbz_key("my long password", key);
            CHECK(std::equal(key, key + 8, folded), "a password over 8 characters is folded into the key");
            rs::db::cbz_key("pass", key);
            CHECK(std::string(key, key + 8) == "passpass", "a short password is repeated");
            rs::db::cbz_key("sch\xC3\xB6n", key);   // "schön" in UTF-8 is five bytes in the Windows code page
            CHECK(std::string(key, key + 8) == "sch\xF6nsch", "a password with an umlaut is taken in the Windows code page");
            CHECK(!rs::db::cbz_key("", key), "an empty password gives no key");

            auto protect = [&](const Bytes& plain, const std::string& password) {
                Bytes out = plain;
                uint8_t k[8];
                rs::db::cbz_key(password, k);
                const Des des(k);
                for (size_t at = 0; at + 8 <= out.size(); at += 8) des.encrypt(out.data() + at);
                return out;
            };
            const Bytes plain = slurp_bytes(dir / "Packed.cbv");
            for (const std::string password : {"secret12", "pw", "a much longer pass phrase"}) {
                save(dir / "Locked.cbz", protect(plain, password));
                rs::db::CbOptions with;
                with.password = password;
                rs::db::CbReport r;
                std::string e;
                fs::remove(dir / "locked.pgn");
                fs::remove(dir / "locked.pgn.cbsync");
                const bool done = rs::db::cb_import(u8(dir / "Locked.cbz"), u8(dir / "locked.pgn"), with, r, e);
                CHECK(done && r.format == "CBV CBH" && slurp(dir / "locked.pgn") == direct, "a protected archive gives the same PGN (password of " + std::to_string(password.size()) + " characters): " + e);
                CHECK(!fs::exists(dir / "locked.pgn.unpack"), "the deciphered archive is not left behind");
            }
            rs::db::CbOptions wrong;
            wrong.password = "Secret12";
            rs::db::CbReport r;
            std::string e;
            fs::remove(dir / "locked.pgn");
            fs::remove(dir / "locked.pgn.cbsync");
            save(dir / "Locked.cbz", protect(plain, "secret12"));
            CHECK(!rs::db::cb_import(u8(dir / "Locked.cbz"), u8(dir / "locked.pgn"), wrong, r, e) && e == rs::db::CBZ_WRONG_PASSWORD, "the wrong password is told, not imported as noise");
            CHECK(!fs::exists(dir / "locked.pgn.unpack") && (!fs::exists(dir / "locked.pgn") || fs::file_size(dir / "locked.pgn") == 0), "and leaves nothing behind");
            rs::db::CbOptions none;
            CHECK(!rs::db::cb_import(u8(dir / "Locked.cbz"), u8(dir / "locked2.pgn"), none, r, e) && e == rs::db::CBZ_NEEDS_PASSWORD, "without a password the archive asks for one");
            save(dir / "Tiny.cbz", Bytes{1, 2, 3});
            CHECK(!rs::db::cb_import(u8(dir / "Tiny.cbz"), u8(dir / "tiny.pgn"), wrong, r, e) && e == rs::db::CBZ_WRONG_PASSWORD, "a file of three bytes is not an archive");
            // through the core: the password is the fifth argument
            auto pe = [](const fs::path& p) {
                std::string enc;
                for (unsigned char c : u8(p)) { if (std::isalnum(c) || c == '/' || c == '.' || c == '_' || c == '-') enc += char(c); else { char hexed[4]; std::snprintf(hexed, 4, "%%%02X", c); enc += hexed; } }
                return enc;
            };
            std::stringstream in("1 cbimport " + pe(dir / "Locked.cbz") + " " + pe(dir / "core_locked.pgn") + " auto new secret12\n2 cbimport " + pe(dir / "Locked.cbz") + " " + pe(dir / "core_locked2.pgn") + "\nquit\n"), out;
            rs::db::run(in, out);
            CHECK(has(out.str(), "1\tend\tok") && has(out.str(), "2\tend\terr\tThis archive is protected by a password") && slurp(dir / "core_locked.pgn") == direct, "the core takes the password as the fifth argument");

            rs::db::CbOptions with_password;
            with_password.password = "secret12";
            // cancelled at every place where it reports how far it is, it leaves no file behind
            struct Cancel {};
            int cancelled = 0, left = 0;
            for (const char* name : {"Locked.cbz", "Packed.cbv"}) {
                for (const char* made : {"stopped.pgn", "stopped.pgn.cbsync"}) fs::remove(dir / made);
                for (int at = 1;; ++at) {
                    int call = 0;
                    try { rs::db::cb_import(u8(dir / name), u8(dir / "stopped.pgn"), with_password, r, e, [&](uint64_t, uint64_t, bool) { if (++call == at) throw Cancel{}; }); }
                    catch (const Cancel&) { ++cancelled; }
                    if (call < at) break;   // that one ran to its end
                    for (const auto& f : fs::directory_iterator(dir)) left += has(u8(f.path().filename()), "stopped");
                }
            }
            CHECK(cancelled > 4 && left == 0, "a cancelled import of an archive leaves no file behind [" + std::to_string(cancelled) + " places, " + std::to_string(left) + " files]");
        }

        // the coded LZ tokens: a short run, a long run, a short and a long copy from earlier output
        Bytes lz = {0x00, 0xf0};                        // control word f000: four coded tokens, then literals
        lz.insert(lz.end(), {0x02, 'a'});               // run of 2 + 3 'a'
        lz.insert(lz.end(), {0x11, 0x01, 'b'});         // run of 1 + 16 + 19 'b'
        lz.insert(lz.end(), {0x52, 0x00});              // copy 5 bytes from 2 + 3 back
        lz.insert(lz.end(), {0x20, 0x00, 0x04});        // copy 4 + 16 bytes from 0 + 3 back
        lz.insert(lz.end(), {'x', 'y'});
        Bytes expect(5, 'a');
        expect.insert(expect.end(), 36, 'b');
        for (int i = 0; i < 5; ++i) expect.push_back(expect[expect.size() - 5]);
        for (int i = 0; i < 20; ++i) expect.push_back(expect[expect.size() - 3]);
        expect.push_back('x'); expect.push_back('y');
        save(dir / "Tokens.cbv", archive_of({{"Tokens.cbh", 1, expect, lz}}));
        std::string main_file;
        ok = rs::db::cbv_unpack(u8(dir / "Tokens.cbv"), u8(dir / "tokens"), main_file, err);
        CHECK(ok && slurp_bytes(dir / "tokens" / "Tokens.cbh") == expect, "LZ runs and copies unpack to the expected bytes");
    }

    // ----- damaged files -----------------------------------------------------------------------------------------
    // Every round damages one file of a fresh copy and imports it. The result does not matter; getting here does.
    {
        std::mt19937 rng(20261216);
        const fs::path sources[] = {dir / "classic", dir / "v2"};
        const char* mains[] = {"sample.cbh", "new.2cbh"};
        int rounds = 0, succeeded = 0;
        for (int round = 0; round < 1200; ++round) {
            const int which = round % 2;
            const fs::path work = dir / "fuzz";
            fs::remove_all(work, ec);
            fs::copy(sources[which], work, fs::copy_options::recursive, ec);
            std::vector<fs::path> files;
            for (const auto& e : fs::directory_iterator(work)) files.push_back(e.path());
            const fs::path victim = files[rng() % files.size()];
            Bytes b = slurp_bytes(victim);
            const int kind = int(rng() % 4);
            if (kind == 0 && !b.empty()) b.resize(rng() % b.size());                               // cut short
            else if (kind == 1) for (int k = 0; k < 6 && !b.empty(); ++k) b[rng() % b.size()] = uint8_t(rng());
            else if (kind == 2 && !b.empty()) { const size_t at = rng() % b.size(); for (size_t k = at; k < b.size() && k < at + 4; ++k) b[k] = 0xff; }   // a huge length or offset
            else if (!b.empty()) b[rng() % b.size()] ^= uint8_t(1u << (rng() % 8));
            save(victim, b);
            rs::db::CbReport r;
            std::string e;
            fs::remove(dir / "fuzz.pgn", ec);
            if (rs::db::cb_import(u8(work / mains[which]), u8(dir / "fuzz.pgn"), opt, r, e)) ++succeeded;
            ++rounds;
        }
        Bytes archive = slurp_bytes(dir / "Packed.cbv");
        for (int round = 0; round < 600; ++round) {
            Bytes b = archive;
            for (int k = 0; k < 1 + int(rng() % 5); ++k) b[rng() % b.size()] = uint8_t(rng());
            if (round % 7 == 0) b.resize(rng() % b.size());
            save(dir / "Fuzz.cbv", b);
            rs::db::CbReport r;
            std::string e;
            fs::remove(dir / "fuzzv.pgn", ec);
            if (rs::db::cb_import(u8(dir / "Fuzz.cbv"), u8(dir / "fuzzv.pgn"), opt, r, e)) ++succeeded;
            ++rounds;
        }
        CHECK(rounds == 1800, "1800 damaged databases were imported without a crash (" + std::to_string(succeeded) + " still gave a PGN)");
        CHECK(!fs::exists(dir / "fuzzv.pgn.unpack"), "no unpack folder is left behind by a damaged archive");
    }

    // ----- your own databases ------------------------------------------------------------------------------------
    if (argc > 1) {
        for (const auto& e : fs::recursive_directory_iterator(argv[1], fs::directory_options::skip_permission_denied, ec)) {
            if (!e.is_regular_file() || !rs::db::cb_is_database(u8(e.path()))) continue;
            const fs::path out = dir / (u8(e.path().stem()) + ".check.pgn");
            fs::remove(out, ec);
            rs::db::CbReport r;
            std::string e2;
            const bool good = rs::db::cb_import(u8(e.path()), u8(out), opt, r, e2);
            std::cout << u8(e.path().filename()) << ": " << (good ? "ok" : "FAILED (" + e2 + ")") << "  " << r.format << ", " << r.games << " games, "
                      << r.damaged << " damaged, " << r.unreadable << " unreadable, " << r.variations << " variations, " << r.comments << " comments\n";
            for (const auto& [what, n] : r.lost) std::cout << "    not carried over: " << what << " (" << n << ")\n";
            CHECK(good, "import of " + u8(e.path().filename()));
            fs::remove(out, ec);
        }
    }

    if (!std::getenv("RSBASE_KEEP_TEST_FILES")) fs::remove_all(dir, ec);   // set it to look at the files afterwards
    std::cout << "cbimport: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

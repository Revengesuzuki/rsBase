// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Measures the ChessBase import (src/db/cbimport) on a database of any size. No ChessBase database of ten million
// games can be shipped or downloaded freely, so the tool writes one itself from the games of a PGN file, repeated
// until the count is reached, and then times the import and checks every move that came back.
//
//   bench_cbimport make <games.pgn> <folder> <count> cbh|2cbh   write <folder>/bench.cbh (or bench.2cbh) with <count> games
//   bench_cbimport run <database> <new.pgn>                      import it; print time, games per second and peak memory
//   bench_cbimport update <database> <the.pgn>                   import it again into the PGN of an earlier run
//   bench_cbimport check <new.pgn> <folder>                      compare the moves, dates and results with what make wrote
//
// Each pass over the PGN file gets its own players and tournaments (a number after the first name, the year moved
// back by one), so the name files grow the way they do in a real database of that size.
#include "../src/core/bitboard.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/pgn.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/cbimport.hpp"
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

using namespace rs;
namespace fs = std::filesystem;

namespace {

// The most memory this process has held at once, in bytes.
uint64_t peak_memory() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    return GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc) ? uint64_t(pmc.PeakWorkingSetSize) : 0;
#else
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
#ifdef __APPLE__
    return uint64_t(u.ru_maxrss);
#else
    return uint64_t(u.ru_maxrss) * 1024;
#endif
#endif
}

std::string u8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }

void be(std::string& b, uint64_t v, int n) { for (int i = n - 1; i >= 0; --i) b.push_back(char(uint8_t(v >> (8 * i)))); }
void le(std::string& b, uint64_t v, int n) { for (int i = 0; i < n; ++i) b.push_back(char(uint8_t(v >> (8 * i)))); }
// A text field of fixed width, cut between characters so that it stays valid UTF-8.
void fixed(std::string& b, std::string s, size_t width) {
    if (s.size() > width) {
        s.resize(width);
        size_t i = s.size();
        while (i > 0 && (uint8_t(s[i - 1]) & 0xC0) == 0x80) --i;
        if (i > 0 && uint8_t(s[i - 1]) >= 0xC0) {
            const uint8_t lead = uint8_t(s[i - 1]);
            const size_t need = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : 1;
            if (s.size() - i < need) s.resize(i - 1);
        }
    }
    b += s;
    b.append(width - s.size(), '\0');
}

uint64_t fnv(uint64_t h, const std::string& s) { for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; } return h; }
constexpr uint64_t FNV0 = 1469598103934665603ull;
uint64_t mix(uint64_t total, uint64_t game, uint32_t date, int result) {
    total ^= game + 0x9e3779b97f4a7c15ull + (total << 6) + (total >> 2);
    total ^= (uint64_t(date) << 3 | uint64_t(result)) + 0x9e3779b97f4a7c15ull + (total << 6) + (total >> 2);
    return total;
}

uint32_t pack_date(const std::string& s) {   // "2020.02.18", with ?? for an unknown part
    auto part = [&](size_t at, size_t n) { unsigned v = 0; for (size_t i = at; i < at + n && i < s.size(); ++i) { if (s[i] < '0' || s[i] > '9') return 0u; v = v * 10 + unsigned(s[i] - '0'); } return v; };
    if (s.size() < 10) return 0;
    return (part(0, 4) << 9) | (part(5, 2) << 5) | part(8, 2);
}
int result_code(const std::string& s) { return s == "1-0" ? 2 : s == "1/2-1/2" ? 1 : s == "0-1" ? 0 : 3; }

// --- ChessBase's piece numbering (see CbBoard in cbimport.cpp) ---------------------------------------------------

inline int cb_file(int s) { return s >> 3; }
inline int cb_rank(int s) { return s & 7; }
inline int to_cb(Square s) { return int(file_of(s)) * 8 + int(rank_of(s)); }

struct Book {
    int8_t kind[64], num[64], where[2][7][16], count[2][7];
    void start() {
        std::memset(kind, 0, sizeof kind); std::memset(num, 0, sizeof num);
        std::memset(where, -1, sizeof where); std::memset(count, 0, sizeof count);
        static const int BACK[8] = {5, 3, 4, 2, 1, 4, 3, 5};
        for (int s = 0; s < 64; ++s) {
            const int f = cb_file(s), r = cb_rank(s);
            if (r == 0) put(s, 0, BACK[f]); else if (r == 1) put(s, 0, 6); else if (r == 6) put(s, 1, 6); else if (r == 7) put(s, 1, BACK[f]);
        }
    }
    void put(int sq, int colour, int k) { int8_t& c = count[colour][k]; where[colour][k][c] = int8_t(sq); kind[sq] = int8_t(colour * 8 + k); num[sq] = c++; }
    void take(int sq) {
        const int v = kind[sq];
        if (!v) return;
        const int colour = v >> 3, k = v & 7, n = num[sq];
        kind[sq] = 0;
        if (k == 6) { where[colour][6][n] = -1; return; }
        int8_t& c = count[colour][k];
        for (int i = n; i + 1 < c; ++i) { where[colour][k][i] = where[colour][k][i + 1]; num[where[colour][k][i]] = int8_t(i); }
        where[colour][k][--c] = -1;
    }
    void shift(int from, int to) { const int v = kind[from], n = num[from]; kind[from] = 0; kind[to] = int8_t(v); num[to] = int8_t(n); where[v >> 3][v & 7][n] = int8_t(to); }
};

// The one-byte move codes of a classic database: code_of[kind][number][dx & 7][dy & 7], or -1.
struct Codes {
    int16_t of[7][3][8][8];
    Codes() {
        std::memset(of, -1, sizeof of);
        int c = 1;
        auto piece = [&](int kind, int number, int dx, int dy) { int16_t& slot = of[kind][number][dx & 7][dy & 7]; if (slot < 0) slot = int16_t(c); ++c; };
        auto straight = [&](int kind, int number) { for (int i = 1; i <= 7; ++i) piece(kind, number, 0, i); for (int i = 1; i <= 7; ++i) piece(kind, number, i, 0); };
        auto diagonal = [&](int kind, int number) { for (int i = 1; i <= 7; ++i) piece(kind, number, i, i); for (int i = 1; i <= 7; ++i) piece(kind, number, i, -i); };
        auto queen = [&](int number) { straight(2, number); diagonal(2, number); };
        auto knight = [&](int number) { static const int D[8][2] = {{2, 1}, {1, 2}, {-1, 2}, {-2, 1}, {-2, -1}, {-1, -2}, {1, -2}, {2, -1}}; for (const auto& d : D) piece(3, number, d[0], d[1]); };
        static const int KD[8][2] = {{0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}};
        for (const auto& d : KD) piece(1, 0, d[0], d[1]);
        c += 2;                                   // 9 and 10 are the two castling moves
        queen(0); straight(5, 0); straight(5, 1); diagonal(4, 0); diagonal(4, 1); knight(0); knight(1);
        c += 32;                                  // 111-142 are the pawn moves
        queen(1); queen(2); straight(5, 2); diagonal(4, 2); knight(2);
    }
};

// The 16-bit move words of a .2cbh database: the first word of every (from, to) pair, per colour and kind.
struct Words {
    uint16_t piece[2][6][64][64];     // kinds 1 K, 2 Q, 3 N, 4 B, 5 R
    uint16_t pawn[2][64][64];         // the first word of a pawn's move from one square to another
    Words() {
        std::memset(piece, 0, sizeof piece); std::memset(pawn, 0, sizeof pawn);
        unsigned i = 1;
        static const int KING[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};
        static const int KNIGHT_D[8][2] = {{-2, -1}, {-2, 1}, {2, -1}, {2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}};
        static const int BISHOP_D[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        static const int ROOK_D[4][2] = {{-1, 0}, {0, -1}, {1, 0}, {0, 1}};
        static const int QUEEN_D[8][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}, {-1, 0}, {0, -1}, {1, 0}, {0, 1}};
        for (int colour = 0; colour < 2; ++colour) {
            auto run = [&](int kind, const int d[][2], int count, bool slides) {
                for (int from = 0; from < 64; ++from)
                    for (int k = 0; k < count; ++k)
                        for (int step = 1; step <= (slides ? 7 : 1); ++step) {
                            const int f = cb_file(from) + d[k][0] * step, r = cb_rank(from) + d[k][1] * step;
                            if (f < 0 || f > 7 || r < 0 || r > 7) break;
                            piece[colour][kind][from][f * 8 + r] = uint16_t(i);
                            i += 6;
                        }
            };
            run(1, KING, 8, false); run(2, QUEEN_D, 8, true); run(3, KNIGHT_D, 8, false); run(4, BISHOP_D, 4, true); run(5, ROOK_D, 4, true);
        }
        for (int colour = 0; colour < 2; ++colour) {
            const int dir = colour ? -1 : 1, start = colour ? 6 : 1, ep = colour ? 3 : 4, last = colour ? 1 : 6;
            for (int f = 0; f < 8; ++f)
                for (int r = 1; r <= 6; ++r) {
                    const int from = f * 8 + r;
                    if (r == start) { pawn[colour][from][f * 8 + r + 2 * dir] = uint16_t(i++); pawn[colour][from][f * 8 + r + dir] = uint16_t(i++); }
                    else { pawn[colour][from][f * 8 + r + dir] = uint16_t(i); i += r == last ? 4 : 1; }
                    for (int df = -1; df <= 1; df += 2) {
                        if (f + df < 0 || f + df > 7) continue;
                        pawn[colour][from][(f + df) * 8 + r + dir] = uint16_t(i);
                        i += r == last ? 16 : r == ep ? 6 : 5;
                    }
                }
        }
    }
};

struct PoolGame {
    uint32_t white = 0, black = 0, event = 0, date = 0;
    uint16_t welo = 0, belo = 0, eco = 0;
    uint8_t result = 3, round = 0, sub = 0;
    std::string classic;              // the move bytes of a .cbg record, already hidden
    std::string words;                // the move words of a .2cbg record
    uint64_t hash = FNV0;             // over the moves as the importer should write them
};

// Turns the moves of one PGN game into both encodings. Returns false when a move cannot be read.
bool encode(const std::vector<std::string>& sans, PoolGame& g) {
    static const Codes codes;
    static const Words words;
    static uint8_t inverse[256];
    static bool ready = false;
    static const uint8_t T0[256] = {
        0xa2, 0x95, 0x43, 0xf5, 0xc1, 0x3d, 0x4a, 0x6c, 0x53, 0x83, 0xcc, 0x7c, 0xff, 0xae, 0x68, 0xad, 0xd1, 0x92, 0x8b, 0x8d, 0x35, 0x81, 0x5e, 0x74, 0x26, 0x8e, 0xab, 0xca, 0xfd, 0x9a, 0xf3, 0xa0,
        0xa5, 0x15, 0xfc, 0xb1, 0x1e, 0xed, 0x30, 0xea, 0x22, 0xeb, 0xa7, 0xcd, 0x4e, 0x6f, 0x2e, 0x24, 0x32, 0x94, 0x41, 0x8c, 0x6e, 0x58, 0x82, 0x50, 0xbb, 0x02, 0x8a, 0xd8, 0xfa, 0x60, 0xde, 0x52,
        0xba, 0x46, 0xac, 0x29, 0x9d, 0xd7, 0xdf, 0x08, 0x21, 0x01, 0x66, 0xa3, 0xf1, 0x19, 0x27, 0xb5, 0x91, 0xd5, 0x42, 0x0e, 0xb4, 0x4c, 0xd9, 0x18, 0x5f, 0xbc, 0x25, 0xa6, 0x96, 0x04, 0x56, 0x6a,
        0xaa, 0x33, 0x1c, 0x2b, 0x73, 0xf0, 0xdd, 0xa4, 0x37, 0xd3, 0xc5, 0x10, 0xbf, 0x5a, 0x23, 0x34, 0x75, 0x5b, 0xb8, 0x55, 0xd2, 0x6b, 0x09, 0x3a, 0x57, 0x12, 0xb3, 0x77, 0x48, 0x85, 0x9b, 0x0f,
        0x9e, 0xc7, 0xc8, 0xa1, 0x7f, 0x7a, 0xc0, 0xbd, 0x31, 0x6d, 0xf6, 0x3e, 0xc3, 0x11, 0x71, 0xce, 0x7d, 0xda, 0xa8, 0x54, 0x90, 0x97, 0x1f, 0x44, 0x40, 0x16, 0xc9, 0xe3, 0x2c, 0xcb, 0x84, 0xec,
        0x9f, 0x3f, 0x5c, 0xe6, 0x76, 0x0b, 0x3c, 0x20, 0xb7, 0x36, 0x00, 0xdc, 0xe7, 0xf9, 0x4f, 0xf7, 0xaf, 0x06, 0x07, 0xe0, 0x1a, 0x0a, 0xa9, 0x4b, 0x0c, 0xd6, 0x63, 0x87, 0x89, 0x1d, 0x13, 0x1b,
        0xe4, 0x70, 0x05, 0x47, 0x67, 0x7b, 0x2f, 0xee, 0xe2, 0xe8, 0x98, 0x0d, 0xef, 0xcf, 0xc4, 0xf4, 0xfb, 0xb0, 0x17, 0x99, 0x64, 0xf2, 0xd4, 0x2a, 0x03, 0x4d, 0x78, 0xc6, 0xfe, 0x65, 0x86, 0x88,
        0x79, 0x45, 0x3b, 0xe5, 0x49, 0x8f, 0x2d, 0xb9, 0xbe, 0x62, 0x93, 0x14, 0xe9, 0xd0, 0x38, 0x9c, 0xb2, 0xc2, 0x59, 0x5d, 0xb6, 0x72, 0x51, 0xf8, 0x28, 0x7e, 0x61, 0x39, 0xe1, 0xdb, 0x69, 0x80};
    if (!ready) { for (int i = 0; i < 256; ++i) inverse[T0[i]] = uint8_t(i); ready = true; }

    Position pos;
    pos.set_fen(Position::START_FEN);
    Book book;
    book.start();
    unsigned moves = 0;
    auto hide = [&](int code) { g.classic.push_back(char(uint8_t(inverse[code] + moves))); };
    le(g.words, 0xfffc, 2);
    for (const std::string& san : sans) {
        const Move m = PGN::san_to_move(pos, san);
        if (m == MOVE_NONE) return false;
        g.hash = fnv(g.hash, PGN::move_to_san(pos, m) + " ");
        const int colour = pos.side_to_move() == WHITE ? 0 : 1;
        const int from = to_cb(m.from_sq());
        if (m.type_of() == CASTLING) {
            const bool king_side = file_of(m.to_sq()) > file_of(m.from_sq());
            hide(king_side ? 9 : 10);
            le(g.words, 0xB129u + unsigned(colour * 2 + (king_side ? 1 : 0)), 2);
            const int kto = to_cb(castling_king_to(m.from_sq(), m.to_sq())), rfrom = to_cb(m.to_sq()), rto = to_cb(castling_rook_to(m.from_sq(), m.to_sq()));
            const int kn = book.num[from], rn = book.num[rfrom], kv = book.kind[from], rv = book.kind[rfrom];
            book.kind[from] = 0; book.kind[rfrom] = 0;
            book.kind[kto] = int8_t(kv); book.num[kto] = int8_t(kn); book.where[colour][1][kn] = int8_t(kto);
            book.kind[rto] = int8_t(rv); book.num[rto] = int8_t(rn); book.where[colour][5][rn] = int8_t(rto);
        } else {
            const int to = to_cb(m.to_sq());
            const int k = book.kind[from] & 7, n = book.num[from];
            const int fx = cb_file(to) - cb_file(from), fy = cb_rank(to) - cb_rank(from);
            const bool promotes = m.type_of() == PROMOTION;
            const PieceType pt = promotes ? m.promotion_type() : QUEEN;
            const int promo = pt == ROOK ? 1 : pt == BISHOP ? 2 : pt == KNIGHT ? 3 : 0;
            static const int CAPTURED[8] = {0, 0, 1, 2, 3, 4, 5, 0};   // by ChessBase kind: queen, knight, bishop, rook, pawn
            const int victim = m.type_of() == EN_PASSANT ? 0 : CAPTURED[book.kind[to] & 7];
            int code = -1;
            if (k == 6) {
                const int d = colour ? -1 : 1, dx = fx * d, dy = fy * d;
                if (!promotes || promo == 0) code = 111 + 4 * n + (dx == 0 ? (dy == 2 ? 1 : 0) : dx == 1 ? 2 : 3);
            } else if (n < 3) {
                code = codes.of[k][n][fx & 7][fy & 7];
            }
            if (code >= 0) hide(code);
            else {
                const unsigned v = unsigned(from) | (unsigned(to) << 6) | (unsigned(promo) << 12);
                hide(235); hide(int(v >> 8)); hide(int(v & 255));
            }
            unsigned w;
            if (k == 6) {
                w = words.pawn[colour][from][to];
                static const int ORDER[4] = {0, 3, 2, 1};       // queen, knight, bishop, rook -> position in the word list
                if (fx == 0) w += promotes ? unsigned(ORDER[promo]) : 0u;
                else if (promotes) w += unsigned((victim - 1) * 4 + ORDER[promo]);
                else w += m.type_of() == EN_PASSANT ? 5u : unsigned(victim - 1);
            } else {
                w = words.piece[colour][k][from][to] + unsigned(victim);
            }
            if (w == 0 || w >= 0xB129u) return false;
            le(g.words, w, 2);
            if (m.type_of() == EN_PASSANT) book.take(cb_file(to) * 8 + cb_rank(from)); else book.take(to);
            if (promotes) { static const int KIND[4] = {2, 5, 4, 3}; book.take(from); book.put(to, colour, KIND[promo]); }
            else book.shift(from, to);
        }
        ++moves;
        pos.do_move_internal(m);
    }
    hide(255);
    le(g.words, 0xffff, 2);
    return true;
}

struct Names {
    std::vector<std::string> list;
    std::unordered_map<std::string, uint32_t> index;
    uint32_t id(const std::string& s) { auto it = index.find(s); if (it != index.end()) return it->second; index.emplace(s, uint32_t(list.size())); list.push_back(s); return uint32_t(list.size() - 1); }
};

struct Event { std::string title, place; uint32_t date = 0; };

// A file written through a large buffer; the databases here run to gigabytes.
struct Out {
    std::vector<char> buffer;   // declared before the stream: the stream still writes from it when it closes
    std::ofstream f;
    uint64_t size = 0;
    explicit Out(const fs::path& p) : buffer(size_t(8) << 20) { f.rdbuf()->pubsetbuf(buffer.data(), std::streamsize(buffer.size())); f.open(p, std::ios::binary | std::ios::trunc); }
    void write(const std::string& s) { f.write(s.data(), std::streamsize(s.size())); size += s.size(); }
};

int make(const std::string& pgn_path, const fs::path& dir, uint64_t count, bool v2) {
    std::ifstream in(pgn_path, std::ios::binary);
    if (!in) { std::cerr << "cannot open " << pgn_path << "\n"; return 1; }
    std::vector<PoolGame> pool;
    Names players;
    std::vector<Event> events;
    std::unordered_map<std::string, uint32_t> event_index;
    std::map<std::string, std::string> tags;
    std::vector<std::string> sans;
    std::string line;
    uint64_t skipped = 0;
    auto flush = [&]() {
        if (tags.empty() && sans.empty()) return;
        PoolGame g;
        if (!sans.empty() && !tags.count("FEN") && encode(sans, g)) {
            g.white = players.id(tags["White"]);
            g.black = players.id(tags["Black"]);
            g.date = pack_date(tags["Date"]);
            // Broadcast files carry a link to the game in Site; a tournament is told by its name alone.
            const std::string& key = tags["Event"];
            const std::string place = tags["Site"].rfind("http", 0) == 0 ? "" : tags["Site"];
            auto it = event_index.find(key);
            if (it == event_index.end()) { it = event_index.emplace(key, uint32_t(events.size())).first; events.push_back(Event{key, place, g.date}); }
            g.event = it->second;
            g.result = uint8_t(result_code(tags["Result"]));
            g.welo = uint16_t(std::atoi(tags["WhiteElo"].c_str()));
            g.belo = uint16_t(std::atoi(tags["BlackElo"].c_str()));
            const std::string& eco = tags["ECO"];
            if (eco.size() == 3 && eco[0] >= 'A' && eco[0] <= 'E') g.eco = uint16_t(((eco[0] - 'A') * 100 + std::atoi(eco.c_str() + 1) + 1) * 128);
            const std::string& round = tags["Round"];
            g.round = uint8_t(std::min(255, std::atoi(round.c_str())));
            if (const size_t dot = round.find('.'); dot != std::string::npos) g.sub = uint8_t(std::min(255, std::atoi(round.c_str() + dot + 1)));
            pool.push_back(std::move(g));
        } else {
            ++skipped;
        }
        tags.clear();
        sans.clear();
    };
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] == '[') {
            if (!sans.empty()) flush();
            const size_t sp = line.find(' '), q1 = line.find('"'), q2 = line.rfind('"');
            if (sp != std::string::npos && q1 != std::string::npos && q2 > q1) tags[line.substr(1, sp - 1)] = line.substr(q1 + 1, q2 - q1 - 1);
            continue;
        }
        size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && line[i] == ' ') ++i;
            size_t j = i;
            while (j < line.size() && line[j] != ' ') ++j;
            const std::string tok = line.substr(i, j - i);
            i = j;
            if (tok.empty() || tok.back() == '.' || tok == "1-0" || tok == "0-1" || tok == "1/2-1/2" || tok == "*") continue;
            sans.push_back(tok);
        }
    }
    flush();
    if (pool.empty()) { std::cerr << "no games could be read from " << pgn_path << "\n"; return 1; }
    const uint64_t cycles = (count + pool.size() - 1) / pool.size();
    std::cout << "source: " << pool.size() << " games, " << players.list.size() << " players, " << events.size() << " tournaments (" << skipped
              << " skipped); writing " << count << " games in " << cycles << " passes\n";

    fs::create_directories(dir);
    auto split = [&](const std::string& name, uint64_t cycle, std::string& last, std::string& first) {
        const size_t comma = name.find(", ");
        last = comma == std::string::npos ? name : name.substr(0, comma);
        first = comma == std::string::npos ? "" : name.substr(comma + 2);
        if (cycle) first += (first.empty() ? "" : " ") + std::to_string(cycle + 1);
    };
    auto shifted = [](uint32_t date, uint64_t cycle) { const uint32_t y = date >> 9; return y > cycle ? ((y - uint32_t(cycle)) << 9) | (date & 511) : date; };
    const uint64_t np = players.list.size(), ne = events.size();
    uint64_t total = FNV0;
    auto each_game = [&](auto&& fn) {
        for (uint64_t n = 0; n < count; ++n) {
            const uint64_t cycle = n / pool.size();
            const PoolGame& g = pool[n % pool.size()];
            const uint32_t date = shifted(g.date, cycle);
            total = mix(total, g.hash, date, g.result);
            fn(g, cycle, date);
        }
    };

    if (!v2) {
        Out cbh(dir / "bench.cbh"), cbg(dir / "bench.cbg");
        { std::string h("\x00\x00\x2c\x00\x2e\x01", 6); h.resize(46, '\0'); cbh.write(h); cbg.write(std::string(26, '\0')); }
        each_game([&](const PoolGame& g, uint64_t cycle, uint32_t date) {
            std::string r;
            r.push_back(1);
            be(r, cbg.size, 4); be(r, 0, 4);
            be(r, g.white + cycle * np, 3); be(r, g.black + cycle * np, 3); be(r, g.event + cycle * ne, 3); be(r, 0, 3); be(r, 0, 3);
            be(r, date, 3);
            r.push_back(char(g.result)); r.push_back(0); r.push_back(char(g.round)); r.push_back(char(g.sub));
            be(r, g.welo, 2); be(r, g.belo, 2); be(r, g.eco, 2); be(r, 0, 2);
            r.resize(46, '\0');
            cbh.write(r);
            std::string m;
            m.push_back(0);
            be(m, 4 + g.classic.size(), 3);
            cbg.write(m);
            cbg.write(g.classic);
        });
        auto entity_file = [&](const fs::path& p, uint64_t records, size_t data_size, auto&& record) {
            Out f(p);
            std::string h;
            le(h, records, 4); le(h, 0, 4); le(h, 1234567890, 4); le(h, data_size, 4); le(h, 0xFFFFFFFFu, 4); le(h, records, 4); le(h, 0, 4);
            f.write(h);
            for (uint64_t i = 0; i < records; ++i) {
                std::string r;
                le(r, 0xFFFFFFFFu, 4); le(r, 0xFFFFFFFFu, 4); r.push_back(0);
                record(i, r);
                r.resize(9 + data_size, '\0');
                f.write(r);
            }
        };
        entity_file(dir / "bench.cbp", np * cycles, 58, [&](uint64_t i, std::string& r) { std::string last, first; split(players.list[i % np], i / np, last, first); fixed(r, last, 30); fixed(r, first, 20); });
        entity_file(dir / "bench.cbt", ne * cycles, 90, [&](uint64_t i, std::string& r) {
            const Event& e = events[i % ne];
            fixed(r, e.title, 40); fixed(r, e.place, 30);
            le(r, shifted(e.date, i / ne), 4);
            r.push_back(3);
        });
    } else {
        Out cbh(dir / "bench.2cbh"), cbg(dir / "bench.2cbg");
        cbh.write(std::string(192, '\0'));
        cbg.write(std::string(12, '\0'));
        each_game([&](const PoolGame& g, uint64_t cycle, uint32_t date) {
            std::string r(192, '\0');
            auto put = [&](size_t off, uint64_t v, int n) { for (int i = 0; i < n; ++i) r[off + size_t(i)] = char(uint8_t(v >> (8 * i))); };
            r[0] = 1; r[2] = 1; r[3] = 1;
            put(0x08, cbg.size, 8); put(0x10, 0, 8);
            put(0x18, g.white + cycle * np, 8); put(0x20, g.black + cycle * np, 8); put(0x28, g.event + cycle * ne, 8);
            put(0x30, uint64_t(-1), 8); put(0x38, uint64_t(-1), 8); put(0x40, uint64_t(-1), 8); put(0x48, uint64_t(-1), 8);
            r[0x58] = char(g.result);
            put(0x5a, g.round, 2); put(0x5c, g.sub, 2); put(0x60, g.welo, 2); put(0x70, g.belo, 2); put(0x80, g.eco, 2);
            put(0xbc, date, 4);
            cbh.write(r);
            std::string m("\x88\x77\x66\x55\x44\x33\x22\x11", 8);
            le(m, g.words.size(), 4); le(m, 0, 4); m.append(8, '\0'); m.push_back(1); m.push_back(0);
            m += g.words;
            le(m, g.words.size() + 34, 8);
            cbg.write(m);
        });
        // The name file: block i holds player i and tournament i, each in a container of fixed size.
        static const size_t SIZE[6] = {1024, 1120, 220, 1024, 314, 532};
        Out lid(dir / "bench.2lid");
        std::string h;
        be(h, 184, 4); be(h, 6, 4);
        for (int k = 0; k < 6; ++k) { be(h, SIZE[k], 4); be(h, k == 0 ? np * cycles : k == 1 ? ne * cycles : 0, 8); be(h, uint64_t(-1), 8); }
        h.resize(184, '\0');
        lid.write(h);
        auto str = [&](std::string& b, const std::string& s) { le(b, s.size(), 4); b += s; };
        const uint64_t blocks = std::max(np, ne) * cycles;
        for (uint64_t i = 0; i < blocks; ++i) {
            std::string block;
            auto container = [&](const std::string& body, size_t size) { std::string c; le(c, body.size(), 4); c += body; c.resize(size, '\0'); block += c; };
            std::string p, t;
            if (i < np * cycles) { std::string last, first; split(players.list[i % np], i / np, last, first); str(p, last); str(p, first); }
            if (i < ne * cycles) {
                const Event& e = events[i % ne];
                str(t, e.place); str(t, e.title);
                std::string tail(108, '\0');
                const uint32_t d = shifted(e.date, i / ne);
                for (int k = 0; k < 4; ++k) tail[size_t(k)] = char(uint8_t(d >> (8 * k)));
                tail[4] = 3;
                t += tail;
            }
            container(p, SIZE[0]); container(t, SIZE[1]);
            for (int k = 2; k < 6; ++k) container("", SIZE[k]);
            lid.write(block);
        }
    }
    std::ofstream(dir / (v2 ? "bench.2cbh.sum" : "bench.cbh.sum")) << count << " " << total << "\n";
    uint64_t bytes = 0;
    for (const auto& e : fs::directory_iterator(dir)) if (e.is_regular_file() && u8(e.path().filename()).rfind("bench.", 0) == 0) bytes += e.file_size();
    std::cout << "written: " << bytes / (1 << 20) << " MB in " << u8(dir) << "\n";
    return 0;
}

int run(const std::string& src, const std::string& dst, bool update) {
    db::CbReport rep;
    db::CbOptions opt;
    opt.update = update;
    std::string err;
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = db::cb_import(src, dst, opt, rep, err);
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!ok) { std::cerr << "import failed: " << err << "\n"; return 1; }
    std::error_code ec;
    const uint64_t out = fs::file_size(fs::path(std::u8string(dst.begin(), dst.end())), ec);
    std::cout << rep.format << ": " << rep.records << " records, " << rep.games << " games, " << rep.moves << " moves, " << rep.damaged << " damaged, "
              << rep.unreadable << " unreadable, " << rep.deleted << " deleted, " << rep.texts << " texts, " << rep.known << " already imported (" << rep.undecoded << " without decoding)\n"
              << "time " << s << " s, " << uint64_t(double(rep.games) / std::max(s, 1e-9)) << " games/s, peak memory " << peak_memory() / (1 << 20)
              << " MB, PGN " << out / (1 << 20) << " MB\n";
    return 0;
}

int check(const std::string& pgn_path, const fs::path& dir) {
    std::vector<char> buffer(size_t(8) << 20);
    std::ifstream in;
    in.rdbuf()->pubsetbuf(buffer.data(), std::streamsize(buffer.size()));
    in.open(pgn_path, std::ios::binary);
    if (!in) { std::cerr << "cannot open " << pgn_path << "\n"; return 1; }
    uint64_t total = FNV0, games = 0, game = FNV0;
    uint32_t date = 0;
    int result = 3;
    bool open = false, in_moves = false;
    std::string line;
    auto flush = [&]() { if (open) { total = mix(total, game, date, result); ++games; } game = FNV0; date = 0; result = 3; open = false; in_moves = false; };
    while (std::getline(in, line)) {
        if (!line.empty() && line[0] == '[') {
            if (in_moves) flush();
            open = true;
            if (line.rfind("[Date \"", 0) == 0) date = pack_date(line.substr(7, 10));
            else if (line.rfind("[Result \"", 0) == 0) result = result_code(line.substr(9, line.rfind('"') - 9));
            continue;
        }
        size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && line[i] == ' ') ++i;
            size_t j = i;
            while (j < line.size() && line[j] != ' ') ++j;
            const std::string tok = line.substr(i, j - i);
            i = j;
            if (tok.empty()) continue;
            in_moves = true;
            if (tok.back() == '.' || tok == "1-0" || tok == "0-1" || tok == "1/2-1/2" || tok == "*") continue;
            game = fnv(game, tok + " ");
        }
    }
    flush();
    bool matched = false;
    for (const char* name : {"bench.cbh.sum", "bench.2cbh.sum"}) {
        uint64_t want_games = 0, want_total = 0;
        if (std::ifstream(dir / name) >> want_games >> want_total) matched = matched || (want_games == games && want_total == total);
    }
    std::cout << games << " games read back: " << (matched ? "every move, date and result is the one that was written" : "MISMATCH with what make wrote") << "\n";
    return matched ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    Bitboards::init();
    Zobrist::init();
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "make" && argc == 6) return make(argv[2], fs::path(std::u8string(argv[3], argv[3] + std::strlen(argv[3]))), std::strtoull(argv[4], nullptr, 10), std::string(argv[5]) == "2cbh");
    if ((cmd == "run" || cmd == "update") && argc == 4) return run(argv[2], argv[3], cmd == "update");
    if (cmd == "check" && argc == 4) return check(argv[2], fs::path(std::u8string(argv[3], argv[3] + std::strlen(argv[3]))));
    std::cerr << "usage: bench_cbimport make <games.pgn> <folder> <count> cbh|2cbh\n"
                 "       bench_cbimport run <database> <new.pgn>\n"
                 "       bench_cbimport update <database> <the.pgn>\n"
                 "       bench_cbimport check <new.pgn> <folder>\n";
    return 2;
}

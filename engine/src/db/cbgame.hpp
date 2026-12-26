// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// What the readers of foreign databases share (cbimport.cpp for ChessBase, scidimport.cpp for Scid): files read at any
// offset, a move tree with notes, and the moves played on a board. cbimport.cpp writes the tree as PGN.
#include "db/cbimport.hpp"
#include "db/charset.hpp"

#include "core/movegen.hpp"
#include "core/pgn.hpp"
#include "core/position.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace rs::db::cb {

namespace fs = std::filesystem;

inline fs::path upath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
inline std::string u8(const fs::path& p) { const auto u = p.u8string(); return std::string(u.begin(), u.end()); }

inline std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// ---------------------------------------------------------------------------------------------------------------
// Files and bytes
// ---------------------------------------------------------------------------------------------------------------

// A file read at arbitrary offsets. The move and annotation files of a large database run to gigabytes, so they are
// never loaded whole. Small reads are served from a window on the file. Games mostly lie in the order of their numbers,
// so a read shortly after the window moves it on by a large piece; a jump anywhere else loads only a small one.
class DiskFile {
public:
    bool open(const fs::path& p) {
        std::error_code ec;
        size_ = fs::file_size(p, ec);
        if (ec) return false;
        in_.rdbuf()->pubsetbuf(nullptr, 0);   // the window is the buffer
        in_.open(p, std::ios::binary);
        return bool(in_);
    }
    bool is_open() const { return in_.is_open(); }
    uint64_t size() const { return size_; }
    bool read(uint64_t off, size_t n, uint8_t* dst) {
        if (off > size_ || n > size_ - off) return false;
        if (n > AHEAD / 2) return load(off, n, dst);
        if (off < at_ || off + n > at_ + window_.size()) {
            const bool onward = off >= at_ && off <= at_ + window_.size() + AHEAD;
            const size_t want = size_t(std::min<uint64_t>(std::max(n, onward ? AHEAD : JUMP), size_ - off));
            window_.resize(want);
            at_ = off;
            if (!load(off, want, window_.data())) { window_.clear(); return false; }
        }
        std::memcpy(dst, window_.data() + (off - at_), n);
        return true;
    }
    bool read(uint64_t off, size_t n, std::vector<uint8_t>& v) {
        if (off > size_ || n > size_ - off) return false;
        v.resize(n);
        return n == 0 || read(off, n, v.data());
    }
    bool all(std::vector<uint8_t>& v, uint64_t cap) { return size_ <= cap && read(0, size_t(size_), v); }

private:
    static constexpr size_t AHEAD = size_t(256) << 10, JUMP = size_t(4) << 10;
    bool load(uint64_t off, size_t n, uint8_t* dst) {
        in_.clear();
        in_.seekg(std::streamoff(off));
        in_.read(reinterpret_cast<char*>(dst), std::streamsize(n));
        return size_t(in_.gcount()) == n;
    }
    std::ifstream in_;
    uint64_t size_ = 0;
    std::vector<uint8_t> window_;
    uint64_t at_ = 0;   // where the window starts in the file
};

inline uint64_t be(const uint8_t* p, int n) { uint64_t v = 0; for (int i = 0; i < n; ++i) v = (v << 8) | p[i]; return v; }
inline uint64_t le(const uint8_t* p, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; --i) v = (v << 8) | p[i]; return v; }
inline int32_t le32s(const uint8_t* p) { return int32_t(uint32_t(le(p, 4))); }
inline int16_t le16s(const uint8_t* p) { return int16_t(uint16_t(le(p, 2))); }
inline int64_t le64s(const uint8_t* p) { return int64_t(le(p, 8)); }

// The files that make up one database share a name and differ in the extension. On a case-sensitive file system a
// database copied from Windows may have them in any mix of cases, so the folder is listed once and matched by hand.
inline std::map<std::string, fs::path> siblings(const fs::path& main) {
    std::map<std::string, fs::path> out;
    const std::string stem = lower(u8(main.stem()));
    std::error_code ec;
    fs::path dir = main.parent_path();
    if (dir.empty()) dir = ".";
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        if (lower(u8(p.stem())) != stem) continue;
        const std::string ext = lower(u8(p.extension()));
        if (!ext.empty() && !out.count(ext)) out[ext] = p;
    }
    return out;
}

using Cp = Charset;


inline Cp code_page_option(const std::string& s, bool& is_auto) {
    is_auto = false;
    if (s == "1251") return Cp::Cyrillic;
    if (s == "1250") return Cp::Central;
    if (s == "1254") return Cp::Turkish;
    if (s != "1252") is_auto = true;
    return Cp::Western;
}

inline std::string trim(std::string s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// ChessBase and Scid pack a date into one integer: day in bits 0-4, month in 5-8, year in 9-20. A part that is zero is unknown.
inline std::string pgn_date(uint32_t v) {
    const unsigned d = v & 31, m = (v >> 5) & 15, y = (v >> 9) & 4095;
    if (y == 0 && m == 0 && d == 0) return "";
    char buf[16];
    std::string s;
    if (y) { std::snprintf(buf, sizeof buf, "%04u", y); s = buf; } else s = "????";
    if (m && m <= 12) { std::snprintf(buf, sizeof buf, ".%02u", m); s += buf; } else s += ".??";
    if (d) { std::snprintf(buf, sizeof buf, ".%02u", d); s += buf; } else s += ".??";
    return s;
}

// ---------------------------------------------------------------------------------------------------------------
// The game as the readers hand it to the PGN writer
// ---------------------------------------------------------------------------------------------------------------

struct Text { std::string lang, s; };   // a comment and the language it is marked with ("" for any)

struct Note {
    std::vector<Text> before, after;          // comments shown before and after the move
    uint8_t nag[3] = {0, 0, 0};               // the move, the position, the prefix ("better is")
    std::vector<uint8_t> nags;                // more of them, in this order
    std::string squares, arrows;              // "Ge4,Rd5" and "Ge2e4"
    std::string eval;                         // "0.35" or "#-4"
    std::string emt;                          // time spent, "0:01:30"
    int critical = 0;                         // a critical position: 1 opening, 2 middlegame, 3 endgame
    int quiz_points = -1, quiz_seconds = 0;
    std::string quiz_text;
};

struct Node {
    int parent = -1, first = -1, last = -1, next = -1;   // tree links; siblings are in the order they were stored
    int note = -1;
    std::string san;
};

struct Game {
    std::vector<Node> nodes;   // nodes[0] is the start position and holds no move
    std::vector<Note> notes;
    std::vector<std::pair<std::string, std::string>> tags;   // after the seven standard ones, in this order
    std::string white, black, event, site, date, round, result = "*";
    std::string fen;           // empty for the usual start position
    bool chess960 = false;
    int start_ply = 0;         // 0 when White makes move 1 first
    uint32_t cb_medals = 0;    // bits of ChessBase's sixteen medals, see cb_medal_name()

    Game() { nodes.emplace_back(); }
    int add(int parent, std::string san) {
        const int id = int(nodes.size());
        nodes.emplace_back();
        nodes[size_t(id)].parent = parent;
        nodes[size_t(id)].san = std::move(san);
        Node& p = nodes[size_t(parent)];
        if (p.first < 0) p.first = id; else nodes[size_t(p.last)].next = id;
        nodes[size_t(parent)].last = id;
        return id;
    }
    Note& note(int node) {
        Node& n = nodes[size_t(node)];
        if (n.note < 0) { n.note = int(notes.size()); notes.emplace_back(); }
        return notes[size_t(n.note)];
    }
    void tag(const char* key, const std::string& value) { if (!value.empty()) tags.emplace_back(key, value); }
};

// The largest game this reader will build. Real games stay far below it; a damaged record must not be able to make
// the importer allocate without end.
inline constexpr size_t MAX_NODES = 200000;
inline constexpr size_t MAX_DEPTH = 256;

// Finds the legal move with these squares and plays it. promo is the piece a pawn turns into on the last rank.
inline bool play(Position& pos, Square from, Square to, PieceType promo, std::string& san, Move* played = nullptr) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (Move m : ml) {
        if (m.type_of() == CASTLING || m.from_sq() != from || m.to_sq() != to) continue;
        if (m.type_of() == PROMOTION && m.promotion_type() != promo) continue;
        san = PGN::move_to_san(pos, m);
        pos.do_move_internal(m);
        if (played) *played = m;
        return true;
    }
    return false;
}

// Castling. rsengine writes it as the king taking its own rook, which also covers Chess960.
inline bool play_castle(Position& pos, bool king_side, std::string& san, Move* played = nullptr) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (Move m : ml) {
        if (m.type_of() != CASTLING || (file_of(m.to_sq()) > file_of(m.from_sq())) != king_side) continue;
        san = PGN::move_to_san(pos, m);
        pos.do_move_internal(m);
        if (played) *played = m;
        return true;
    }
    return false;
}

// A null move ("--" in PGN) is how an annotator shows a threat. It cannot be made while in check.
inline bool play_null(Position& pos) {
    if (pos.in_check()) return false;
    StateInfo st;
    pos.do_null_move(st);
    Position copy(pos);   // the copy keeps the state by value, so st can go out of scope
    pos = copy;
    return true;
}

inline uint64_t hash_bytes(const char* p, size_t n, uint64_t seed) {
    uint64_t h = 1469598103934665603ull ^ (seed * 0x9e3779b97f4a7c15ull);
    for (size_t i = 0; i < n; ++i) { h ^= uint8_t(p[i]); h *= 1099511628211ull; }
    h ^= h >> 33; h *= 0xff51afd7ed558ccdull; h ^= h >> 33; h *= 0xc4ceb9fe1a85ec53ull; h ^= h >> 33;
    return h;
}

// Takes the games as a reader finishes them.
class GameTaker {
public:
    virtual ~GameTaker() = default;
    // True when an earlier import has the game and its moves and notes are as they were: the reader goes on to the next.
    // stored is a hash of what the database keeps for them.
    virtual bool unchanged(uint64_t stored) = 0;
    // one holds what the reader counted for this game; id is the number of the game in its database. False when the PGN
    // cannot be written.
    virtual bool add(Game& g, uint64_t id, uint64_t stored, CbReport& one) = 0;
    // A game that is PGN already, with an empty line at its end
    virtual bool add_text(const std::string& text, uint64_t id) = 0;
};

// A Scid database: main is the index file (.si4, .si5 or .si3). See scidimport.cpp.
bool import_scid(const fs::path& main, GameTaker& sink, const CbOptions& opt, CbReport& rep, std::string& err, const CbProgress& progress);

// A list of positions, one on each line (.epd, .fen). See epdimport.cpp.
bool is_positions(const std::string& ext);
bool import_positions(const fs::path& main, GameTaker& sink, CbReport& rep, std::string& err, const CbProgress& progress);

// PGN in a .zip, .gz, .bz2 or .zst file, for the PGN file target. See pgnpack.cpp.
bool is_packed(const std::string& ext);
bool import_packed(const fs::path& main, const fs::path& target, GameTaker& sink, CbReport& rep, std::string& err, const CbProgress& progress);
// A .zip archive without a PGN file, but with a database: unpacks its files into dir and sets inner to the main one.
bool unzip_database(const fs::path& zip, const fs::path& dir, std::vector<fs::path>& written, fs::path& inner, std::string& err, const CbProgress& progress);

} // namespace rs::db::cb

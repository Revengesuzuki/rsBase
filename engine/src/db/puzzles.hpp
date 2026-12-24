// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// The puzzle set for the Training page: the Lichess puzzle database (CC0, database.lichess.org) in a compact file.
//
// Import reads lichess_db_puzzle.csv (or the .csv.zst when libzstd can be loaded), checks every line with the move
// generator and keeps at most `max` puzzles, an even sample of all good ones. The result is one binary file (.rspz):
// a header with the theme names and the opening names, followed by fixed 104-byte records.
//
// Files written before the openings were added start with "RSPZ1" and have 96-byte records, the first 96 bytes of
// today's record. They are still read; their puzzles have no opening and no game.
//
// The FEN of a Lichess line is the position one move before the puzzle. The first move is the opponent's, and the
// rest is the solution with the opponent's replies in between. Records keep this order, and the app plays the first
// move itself.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rs::db {

struct PuzzleRecord {
    uint8_t  board[32];      // two squares per byte, a1 first (the low nibble is the even square); piece codes as in
                             // rs::Piece
    uint8_t  stm;            // 0 = white, 1 = black
    uint8_t  castling;       // bits: 1 K, 2 Q, 4 k, 8 q
    uint8_t  ep;             // en passant square 0-63, 0xFF = none
    uint8_t  nmoves;         // number of entries used in `moves`
    uint16_t rating;
    int8_t   popularity;     // -100..100
    uint8_t  reserved;
    uint32_t plays;
    uint16_t moves[12];      // from | to << 6 | promotion << 12 (0 none, 1 n, 2 b, 3 r, 4 q)
    uint64_t themes[2];      // bit i = theme i of the file's theme table
    uint16_t fullmove;
    char     id[6];          // Lichess puzzle id (5 characters, zero padded)
    // the fields below are missing in an RSPZ1 file
    uint16_t opening;        // index into the file's opening table: the variation if Lichess names one, otherwise the
                             // family; NO_OPENING = none. Lichess tags only puzzles that begin before move 20.
    uint8_t  game[6];        // the Lichess game the puzzle comes from: its 8-character id read as a base-62 number,
                             // plus one, low byte first; 0 = unknown
};
static_assert(sizeof(PuzzleRecord) == 104, "puzzle records are 104 bytes");
constexpr size_t PUZZLE_RECORD_V1 = 96;
constexpr uint16_t NO_OPENING = 0xFFFF;

// An opening of the Lichess file, such as "Sicilian_Defense" (a family) or "Sicilian_Defense_Najdorf_Variation"
struct PuzzleOpening {
    std::string name;
    uint16_t parent = NO_OPENING;   // the family of a variation; NO_OPENING for a family
};

struct PuzzleImportStats {
    uint64_t lines = 0, kept = 0, good = 0, bad = 0;
};

struct PuzzleQuery {
    int rating_lo = 0, rating_hi = 4000;
    int min_popularity = -100;         // leaves out puzzles that players voted down (Lichess popularity, -100..100)
    std::vector<std::string> themes;   // any of these must match (empty = no filter), or all of them with all_themes
    bool all_themes = false;
    std::string opening;               // a family (its variations match too) or one variation; empty = no filter
    bool skip_seen = true;             // leave out puzzles marked as seen (mark_seen)
    uint32_t seed = 1;
    uint64_t cursor = 0;               // where to continue the walk through the shuffled order
    int count = 10;
};

struct PuzzleItem {
    std::string id, fen, moves, themes;   // moves: UCI, space separated; themes: comma separated
    std::string opening, game;            // opening name and Lichess game id, either may be empty
    uint32_t index = 0;                   // record number in the open file
    int rating = 0, popularity = 0;
    uint32_t plays = 0;
};

class PuzzleSet {
public:
    // Calls progress(done_bytes, total_bytes). Returns false with `err` set on failure. The target file is replaced
    // atomically.
    static bool import(const std::string& src, const std::string& dst, uint32_t max, PuzzleImportStats& st,
                       std::string& err, const std::function<void(uint64_t, uint64_t)>& progress = {});

    bool open(const std::string& path, std::string& err);
    void close() { recs_.clear(); themes_.clear(); openings_.clear(); seen_.clear(); seen_path_.clear(); }
    bool is_open() const { return !recs_.empty(); }
    size_t size() const { return recs_.size(); }
    const std::vector<std::string>& themes() const { return themes_; }
    std::vector<uint32_t> theme_counts() const;
    const std::vector<PuzzleOpening>& openings() const { return openings_; }
    // Puzzles per opening; the count of a family includes its variations.
    std::vector<uint32_t> opening_counts() const;
    void rating_range(int& lo, int& hi) const;

    // Returns matching puzzles in a shuffled order that depends only on the seed, and the cursor to continue from.
    uint64_t pick(const PuzzleQuery& q, std::vector<PuzzleItem>& out) const;

    // Seen puzzles, by Lichess id, are kept as one bit per record (500k records = 62.5 KB). load_seen reads the app's
    // file of ids (one per line) and remembers its path; mark_seen sets the bit and appends the id to that file.
    // load_seen returns how many ids matched a record of the open set.
    size_t load_seen(const std::string& path, std::string& err);
    bool mark_seen(const std::string& id, std::string& err);
    size_t seen_count() const;

    PuzzleItem item(const PuzzleRecord& r) const;
    static std::string fen_of(const PuzzleRecord& r);

private:
    int64_t find_id(const std::string& id) const;

    std::vector<PuzzleRecord> recs_;
    std::vector<std::string> themes_;
    std::vector<PuzzleOpening> openings_;
    std::vector<uint64_t> seen_;        // one bit per record
    std::string seen_path_;
};

} // namespace rs::db

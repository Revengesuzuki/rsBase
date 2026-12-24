// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Reads ChessBase opening books (.ctg) and turns them into a Polyglot book, the format rsBase's book viewer and the
// engine work with. The book file is only read.
//
// A .ctg file is a list of 4096-byte pages. Each page holds positions, written as a bit string with a short code
// for every square, and for each position the moves of the book (one byte for the move, one for its mark such as
// "!" or "?") and 33 bytes of statistics: games, wins, losses, draws, ratings and the colour the move was given
// (green for "play this", red for "do not play"). A position is always stored as seen by the side to move.
//
// The two files beside it (.cto and .ctb) are ChessBase's index for finding a position's page. They are not needed
// here: the pages are read once and indexed in memory, so a book whose index files are missing or stale opens too.
//
// The layout is the one worked out and published by others from their own books: the unofficial CTG specification
// (version 0.2) and the readers of Stephan Vermeire (Brutus) and Aaron Becker (Daydreamer). No ChessBase code is
// involved.
#include "../core/position.hpp"
#include "../core/types.hpp"
#include "polyglot.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace rs::Book {

struct CtgMove {
    Move move = MOVE_NONE;
    uint8_t mark = 0;            // 0 none, 1 "!", 2 "?", 3 "!!", 4 "??", 5 "!?", 6 "?!", 8 only move
    // from the entry of the position after the move, seen by the side that made it; all 0 when the book has no
    // entry for that position
    uint32_t games = 0, wins = 0, losses = 0, draws = 0;
    bool green = false, red = false;
};

struct CtgReport {
    uint64_t pages = 0, entries = 0;     // in the file
    uint64_t positions = 0, moves = 0;   // reached from the start position and written to the book
    // Entries of the file the walk came through. One entry serves a position and the same position with the colours
    // exchanged, so this can be less than `positions`; what is missing up to `entries` cannot be reached from the
    // start position by the book's own moves (lines from another start position, or leftovers of deleted lines).
    uint64_t reached = 0;
    uint64_t unreadable = 0;             // move bytes that are no legal move in their position
    uint64_t damaged = 0;                // pages whose contents do not add up
    int deepest = 0;                     // plies of the longest line
    bool cut = false;                    // the walk stopped at the position limit
};

class CtgBook {
public:
    // Reads the file into memory and indexes its positions. False with a message when it is not a .ctg book.
    bool open(const std::filesystem::path& file, std::string& err);

    // The book's moves in a position; empty when the position is not in the book
    std::vector<CtgMove> moves(const Position& pos) const;
    bool has(const Position& pos) const;

    uint64_t pages() const { return pages_; }
    uint64_t entries() const { return index_.size(); }

    // Walks every line of the book from the normal start position and writes it as Polyglot entries, ready for
    // PolyglotBook::save. A move's weight is its share of the games among the moves that may be played: with green
    // moves in a position only those are played, and red moves and moves marked "?" or "??" never are; such a move
    // stays in the book with weight 0. The number of games goes into the entry's learn field.
    // progress: positions done so far. max_positions bounds the walk.
    void to_polyglot(std::vector<PolyglotEntry>& out, CtgReport& report,
                     const std::function<void(uint64_t)>& progress = {}, uint64_t max_positions = 20'000'000) const;

    // The bit string of a position as the file stores it: length and flags in the first byte. with_ep adds the en
    // passant file. And the move a move byte stands for in a position, or MOVE_NONE. Both are public for the tests,
    // which write books with them.
    static std::vector<uint8_t> signature(const Position& pos, bool with_ep);
    static Move decode_move(const Position& pos, uint8_t byte);

private:
    struct Slot { uint64_t hash; uint32_t offset; };
    const uint8_t* find(const std::vector<uint8_t>& sig) const;
    const uint8_t* find(const Position& pos) const;
    std::vector<CtgMove> moves_of(const Position& position, const uint8_t* entry) const;

    std::vector<uint8_t> data_;
    std::vector<Slot> index_;    // sorted by hash
    uint64_t pages_ = 0, damaged_ = 0;
};

// True for a path with the ending .ctg
bool is_ctg(const std::string& path);

} // namespace rs::Book

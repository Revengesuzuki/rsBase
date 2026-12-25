// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "../core/types.hpp"
#include "../core/position.hpp"
#include <filesystem>
#include <string>
#include <vector>
#include <cstdint>

namespace rs::Book {

struct PolyglotEntry {
    uint64_t key    = 0;
    uint16_t move   = 0;
    uint16_t weight = 0;
    uint32_t learn  = 0;
};

class PolyglotBook {
public:
    bool load(const std::filesystem::path& path);
    void clear() { entries_.clear(); }
    // Takes entries made elsewhere (a book converted from another format) and puts them in the order of the format.
    void adopt(std::vector<PolyglotEntry> entries);
    const std::vector<PolyglotEntry>& entries() const { return entries_; }
    bool sorted_file() const { return sorted_file_; }   // whether the loaded file had its keys in order, as the format
                                                        // requires
    size_t positions() const;   // number of different positions in the book

    // Editing. set_move sets the weight of a legal move, adding it if it is new, and returns false for an illegal
    // move. remove_move returns false when the move is not in the book.
    bool set_move(const Position& pos, Move m, uint16_t weight);
    bool remove_move(const Position& pos, Move m);
    bool is_loaded() const { return !entries_.empty(); }
    size_t size() const { return entries_.size(); }

    // Polyglot's own hash of a position
    static uint64_t polyglot_key(const Position& pos);

    // Encodes a legal move in Polyglot's 16-bit format.
    static uint16_t encode_polyglot_move(const Position& pos, Move m);

    // Writes a standard Polyglot .bin file: big-endian, sorted by ascending key and descending weight.
    static bool save(const std::filesystem::path& path, std::vector<PolyglotEntry> entries);

    // A move from the book, or MOVE_NONE. With best_move the one with the highest weight, otherwise a random one by
    // weight. A move with weight 0 is never played.
    Move probe(const Position& pos, bool best_move = false) const;

    // All book moves for a position, with their weights
    std::vector<std::pair<Move, uint16_t>> probe_all(const Position& pos) const;

private:
    static Move decode_polyglot_move(const Position& pos, uint16_t pg_move);
    std::vector<PolyglotEntry> entries_;
    bool sorted_file_ = true;
};

PolyglotBook& global_book();

} // namespace rs::Book

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "../book/polyglot.hpp"
#include "../core/position.hpp"
#include "stream_parser.hpp"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rs::Data {

struct BookBuilderConfig {
    int      max_ply       = 24;     // depth of the book in plies (12 full moves)
    uint32_t min_games     = 3;      // how often a move must have been played
    float    min_score     = 0.35f;  // minimum score of the side to move: (wins + 0.5 * draws) / games
    size_t   max_entries   = 500000; // maximum size of the book
};

class BookBuilder {
public:
    explicit BookBuilder(const BookBuilderConfig& cfg = {});

    // Adds the opening moves of one game.
    void add_game(const StreamedGame& game);
    void add_game(const Position& start_pos, const std::vector<Move>& moves, int result_white);
    // One move that was played in a position; the result is 1, 0 or -1 as White sees it.
    void add_move(const Position& pos, Move m, int result_white);

    // Filters the moves, scales the weights and returns the sorted Polyglot entries.
    std::vector<Book::PolyglotEntry> build_entries() const;

    // The same, written to a Polyglot .bin file
    bool save(const std::string& path, size_t* out_entry_count = nullptr) const;

    uint64_t games_added() const { return games_added_; }
    size_t   unique_moves() const { return table_.size(); }
    void     clear() { table_.clear(); games_added_ = 0; }

private:
    struct MoveKey {
        uint64_t pos_key;
        uint16_t pg_move;
        bool operator==(const MoveKey& o) const { return pos_key == o.pos_key && pg_move == o.pg_move; }
    };

    struct MoveKeyHash {
        size_t operator()(const MoveKey& k) const noexcept {
            return static_cast<size_t>(k.pos_key ^ (uint64_t(k.pg_move) * 0x9E3779B97F4A7C15ULL));
        }
    };

    struct MoveStats {
        uint32_t wins   = 0;
        uint32_t draws  = 0;
        uint32_t losses = 0;
    };

    BookBuilderConfig cfg_;
    std::unordered_map<MoveKey, MoveStats, MoveKeyHash> table_;
    uint64_t games_added_ = 0;
};

} // namespace rs::Data

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "book_builder.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace rs::Data {

BookBuilder::BookBuilder(const BookBuilderConfig& cfg) : cfg_(cfg) {}

void BookBuilder::add_game(const StreamedGame& game) {
    if (!game.result_known || game.moves.empty()) return;
    Position pos;
    if (!pos.set_fen(game.start_fen)) return;
    add_game(pos, game.moves, game.result_white);
}

void BookBuilder::add_game(const Position& start_pos, const std::vector<Move>& moves, int result_white) {
    Position pos = start_pos;
    int limit = std::min<int>(static_cast<int>(moves.size()), cfg_.max_ply);

    for (int ply = 0; ply < limit; ++ply) {
        Move m = moves[ply];
        uint64_t key = Book::PolyglotBook::polyglot_key(pos);
        uint16_t pg  = Book::PolyglotBook::encode_polyglot_move(pos, m);

        auto& st = table_[MoveKey{key, pg}];
        Color stm = pos.side_to_move();
        if (result_white == 0) {
            st.draws++;
        } else if ((result_white == 1 && stm == WHITE) || (result_white == -1 && stm == BLACK)) {
            st.wins++;
        } else {
            st.losses++;
        }

        pos.do_move_internal(m);
    }
    games_added_++;
}

std::vector<Book::PolyglotEntry> BookBuilder::build_entries() const {
    // grouped by position, so that the weights can be scaled per position
    struct RawEntry {
        uint16_t pg_move;
        uint64_t raw_weight;
        uint32_t games;
    };
    std::unordered_map<uint64_t, std::vector<RawEntry>> by_pos;
    by_pos.reserve(table_.size() / 2 + 1);

    for (const auto& [mk, st] : table_) {
        uint32_t total = st.wins + st.draws + st.losses;
        if (total < cfg_.min_games) continue;

        float score_rate = (float(st.wins) + 0.5f * float(st.draws)) / float(total);
        if (score_rate < cfg_.min_score) continue;

        // the usual Polyglot weight, 2 * wins + draws, which rewards both frequent and successful moves
        uint64_t raw_w = uint64_t(st.wins) * 2ULL + uint64_t(st.draws);
        if (raw_w == 0) raw_w = 1;

        by_pos[mk.pos_key].push_back(RawEntry{mk.pg_move, raw_w, total});
    }

    std::vector<Book::PolyglotEntry> entries;
    entries.reserve(std::min(table_.size(), cfg_.max_entries));

    for (auto& [key, list] : by_pos) {
        uint64_t max_w = 1;
        for (const auto& r : list) max_w = std::max(max_w, r.raw_weight);

        for (const auto& r : list) {
            // scale to 1..65535 and keep the ratios
            uint16_t w = 1;
            if (max_w <= 65535ULL) {
                w = static_cast<uint16_t>(std::max<uint64_t>(1, r.raw_weight));
            } else {
                double scaled = (double(r.raw_weight) / double(max_w)) * 65535.0;
                w = static_cast<uint16_t>(std::clamp(std::lround(scaled), 1L, 65535L));
            }
            Book::PolyglotEntry e;
            e.key    = key;
            e.move   = r.pg_move;
            e.weight = w;
            e.learn  = r.games;
            entries.push_back(e);
        }
    }

    // over max_entries, keep the moves played most
    if (entries.size() > cfg_.max_entries) {
        std::nth_element(entries.begin(), entries.begin() + cfg_.max_entries, entries.end(),
                         [](const Book::PolyglotEntry& a, const Book::PolyglotEntry& b) {
                             return a.learn > b.learn;
                         });
        entries.resize(cfg_.max_entries);
    }

    std::sort(entries.begin(), entries.end(),
              [](const Book::PolyglotEntry& a, const Book::PolyglotEntry& b) {
                  if (a.key != b.key) return a.key < b.key;
                  if (a.weight != b.weight) return a.weight > b.weight;
                  return a.move < b.move;
              });

    return entries;
}

bool BookBuilder::save(const std::string& path, size_t* out_entry_count) const {
    auto entries = build_entries();
    if (out_entry_count) *out_entry_count = entries.size();
    if (entries.empty()) return false;
    return Book::PolyglotBook::save(path, std::move(entries));
}

} // namespace rs::Data

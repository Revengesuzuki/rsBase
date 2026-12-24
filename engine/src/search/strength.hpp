// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// Playing strength limit (UCI_LimitStrength / UCI_Elo).
//
// A weaker rsengine searches less deep and does not always play its best move. It looks at a few root lines (MultiPV)
// and picks among those close to the best one, with some random noise. The lower the Elo, the shallower the search,
// the wider the window and the larger the noise.
// The Elo numbers were measured in games against Stockfish's UCI_Elo levels (see engine/README.md).

#include "search.hpp"
#include <cstdint>
#include <random>

namespace rs::Search {

constexpr int ELO_MIN = 600;
constexpr int ELO_MAX = 2600;

struct StrengthPlan {
    int      depth;       // depth limit of the search
    uint64_t nodes;       // node limit of the search
    int      multi_pv;    // root lines to choose from
    int      window_cp;   // moves that are worse than the best line by more than this are never picked
    int      noise_cp;    // a random bonus of 0..noise_cp is added to each candidate's score
};

// The settings for one move. The generator decides between two depths.
StrengthPlan plan_for_elo(int elo, std::mt19937_64& rng);

// Picks the move to play from a search that ran with plan.multi_pv lines. Falls back to res.best_move when there are
// no lines, and keeps the best line when it is a forced mate.
Move pick_move(const SearchResult& res, const StrengthPlan& plan, std::mt19937_64& rng);

} // namespace rs::Search

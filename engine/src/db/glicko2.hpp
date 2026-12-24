// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Glicko-2 rating update for the puzzle trainer (Glickman, "Example of the Glicko-2 system", 2013:
// http://www.glicko.net/glicko/glicko2.pdf). Only the player's rating changes; a puzzle keeps its imported rating.

#include <vector>

namespace rs::db {

struct Glicko {
    double rating = 1500.0;
    double rd = 350.0;        // rating deviation
    double vol = 0.06;        // volatility
};

struct GlickoResult {
    double rating, rd;        // the opponent (the puzzle)
    double score;             // 1 solved, 0 failed
};

// Limits for the rating deviation. Below 45 the rating would hardly move any more, and above 500 a single puzzle
// would swing it wildly.
constexpr double GLICKO_RD_MIN = 45.0;
constexpr double GLICKO_RD_MAX = 500.0;

// One rating period with the given results. tau limits how fast the volatility changes (the paper suggests 0.3-1.2,
// the trainer uses 0.75). Without results only the deviation grows. The deviation is clamped to [rd_min, rd_max].
Glicko glicko2_update(const Glicko& player, const std::vector<GlickoResult>& results, double tau = 0.75,
                      double rd_min = GLICKO_RD_MIN, double rd_max = GLICKO_RD_MAX);

} // namespace rs::db

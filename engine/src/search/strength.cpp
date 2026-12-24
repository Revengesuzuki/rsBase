// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "strength.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>

namespace rs::Search {

// Which setting t (0 = the weak end of the formulas below, 1 = the strong end, below 0 = weaker still) plays at which
// Elo. Measured on 23 December 2026: 100 to 300 games for each point against Stockfish 16 with UCI_Elo 1320 to 2500.
// Stockfish has no level below 1320, so the lowest points come from games against the point above
// (tools/sprt_results.md).
static constexpr struct { int elo; double t; } MEASURED[] = {
    {600, -0.93}, {630, -0.89}, {780, -0.67}, {955, -0.44}, {1090, -0.22}, {1225, -0.11}, {1480, 0.0},
    {1655, 0.11}, {1960, 0.22}, {2150, 0.33}, {2290, 0.44}, {2560, 0.56}, {2600, 0.59},
};

StrengthPlan plan_for_elo(int elo, std::mt19937_64& rng) {
    elo = std::clamp(elo, ELO_MIN, ELO_MAX);
    double t = MEASURED[0].t;
    for (size_t i = 1; i < std::size(MEASURED); ++i) {
        const auto &a = MEASURED[i - 1], &b = MEASURED[i];
        if (elo >= a.elo) t = a.t + (b.t - a.t) * std::min(1.0, double(elo - a.elo) / double(b.elo - a.elo));
    }

    StrengthPlan p;
    // One ply more or less is worth about 200 Elo, so a depth between two plies is played as a mix of both.
    p.depth     = std::max(1, int(std::floor(2.0 + t * 10.0 + std::uniform_real_distribution<double>(0.0, 1.0)(rng))));   // 1 .. 8
    p.nodes     = std::max<uint64_t>(200, uint64_t(std::llround(1000.0 * std::pow(2.0, t * 11.0))));   // 200 .. ~90000
    p.multi_pv  = t < 0 ? 4 + int(std::lround(-t * 12.0)) : 4;                // 15 .. 4
    p.window_cp = int(std::lround(20.0 + (1.0 - t) * 330.0));                 // 657 .. 155
    p.noise_cp  = int(std::lround((1.0 - t) * (1.0 - t) * 260.0));            // 968 .. 44
    return p;
}

Move pick_move(const SearchResult& res, const StrengthPlan& plan, std::mt19937_64& rng) {
    if (res.lines.empty()) return res.best_move;
    const Value best = res.lines.front().first;
    // Never throw away a forced mate, and never walk into one when a line avoids it.
    if (std::abs(best) >= VALUE_MATE_IN_MAX_PLY) return res.lines.front().second;

    std::uniform_int_distribution<int> noise(0, std::max(0, plan.noise_cp));
    Move pick = res.lines.front().second;
    int  pick_score = INT32_MIN;
    for (const auto& [score, move] : res.lines) {
        if (!move.is_ok()) continue;
        if (std::abs(score) >= VALUE_MATE_IN_MAX_PLY && score < 0) continue;   // this move gets mated; skip it
        if (best - score > plan.window_cp) continue;
        const int s = int(score) + noise(rng);
        if (s > pick_score) { pick_score = s; pick = move; }
    }
    return pick;
}

} // namespace rs::Search

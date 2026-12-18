#include "strength.hpp"
#include <algorithm>
#include <cmath>

namespace rs::Search {

StrengthPlan plan_for_elo(int elo) {
    elo = std::clamp(elo, ELO_MIN, ELO_MAX);
    const double t = double(elo - ELO_MIN) / double(ELO_MAX - ELO_MIN);   // 0 = weakest, 1 = strongest

    StrengthPlan p;
    p.depth     = 2 + int(std::lround(t * 10.0));                             // 2 .. 12
    p.nodes     = uint64_t(std::llround(1000.0 * std::pow(2.0, t * 11.0)));   // 1000 .. ~2M
    p.multi_pv  = 4;
    p.window_cp = int(std::lround(20.0 + (1.0 - t) * 330.0));                 // 350 .. 20
    p.noise_cp  = int(std::lround((1.0 - t) * (1.0 - t) * 260.0));            // 260 .. 0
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

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
#include <vector>

#include "types.hpp"
#include <chrono>
#include <atomic>

namespace rs {

struct SearchLimits {
    int64_t time[COLOR_NB] = {0, 0};
    int64_t inc[COLOR_NB]  = {0, 0};
    int     movestogo      = 0;
    int     depth          = 0;
    uint64_t nodes         = 0;
    int64_t movetime       = 0;
    int     mate           = 0;
    bool    infinite       = false;
    bool    ponder         = false;
    int     move_overhead  = 30;
    bool    time_given     = false;   // "wtime" or "btime" was sent, even if it was 0 or negative
    std::vector<Move> searchmoves;    // UCI "searchmoves": search only these root moves (empty = all)
    const std::atomic<bool>* abort = nullptr;   // set from outside to end the search, for example when a deep analysis
                                                // is stopped
};

// How the time is shared out: the clock over `moves` moves (fewer later in the game, but at least `moves_min`) plus
// `inc` percent of the increment. The hard limit is `hard` percent of that. The defaults are those of tune.cpp.
struct TimeShare { int moves = 45, moves_min = 20, inc = 75, hard = 300; };

class TimeManager {
public:
    using Clock = std::chrono::steady_clock;

    // sf_formula: use Stockfish's time allocation (Tune::TmSf) instead of time / moves-to-go + 3/4 increment
    void init(const SearchLimits& limits, Color us, int ply, bool sf_formula = false, TimeShare share = {});
    void on_ponderhit();
    void new_game() { original_adjust_ = -1.0; }

    int64_t elapsed_ms() const;
    int64_t optimum_ms() const { return optimum_ms_; }
    int64_t maximum_ms() const { return maximum_ms_; }
    bool    has_time_limit() const { return has_limit_; }
    bool    should_stop_hard() const;
    bool    should_stop_soft(double stability_factor = 1.0) const;

private:
    Clock::time_point start_time_;
    int64_t optimum_ms_ = 0;
    int64_t maximum_ms_ = 0;
    bool    has_limit_  = false;
    bool    fixed_time_ = false;   // "go movetime" asks for exactly that long, so there is no early stop
    double  original_adjust_ = -1.0;   // for sf_formula: set at the first timed move of a game from the time left then
};

} // namespace rs

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "timeman.hpp"
#include <algorithm>
#include <cmath>

namespace rs {

void TimeManager::init(const SearchLimits& limits, Color us, int ply, bool sf_formula, TimeShare share) {
    start_time_ = Clock::now();
    has_limit_ = false;
    fixed_time_ = false;
    optimum_ms_ = 0;
    maximum_ms_ = 0;

    if (limits.infinite) return;

    if (limits.movetime > 0) {
        has_limit_ = true;
        fixed_time_ = true;
        int64_t safe = std::max<int64_t>(1, limits.movetime - limits.move_overhead);
        optimum_ms_ = safe;
        maximum_ms_ = safe;
        return;
    }

    int64_t my_time = limits.time[us];
    int64_t my_inc  = limits.inc[us];
    if (my_time <= 0) {
        // The clock was sent but is (almost) out: move at once. A time of 0 or less, which some GUIs send close to
        // the flag, must not be read as "no limit", or the engine would think until it loses on time.
        if (limits.time_given) {
            has_limit_ = true;
            optimum_ms_ = maximum_ms_ = 1;
        }
        return;
    }

    has_limit_ = true;
    int64_t usable = std::max<int64_t>(1, my_time - limits.move_overhead);

    if (sf_formula) {
        // Stockfish's formula (timeman.cpp, 2024-2025): spread the time, including the increments still to come, over
        // an assumed number of moves (counted in hundredths). The share for this move grows with the game ply and the
        // logarithm of the time.
        const int64_t overhead = limits.move_overhead;
        int centi_mtg = limits.movestogo > 0 ? std::min(limits.movestogo * 100, 5000) : 5051;
        if (my_time < 1000) centi_mtg = std::max(100, int(double(my_time) * 5.051));
        const int64_t time_left = std::max<int64_t>(1,
            my_time + (my_inc * (centi_mtg - 100) - overhead * (200 + centi_mtg)) / 100);
        double opt_scale, max_scale;
        if (limits.movestogo == 0) {
            if (original_adjust_ < 0) original_adjust_ = 0.3128 * std::log10(double(time_left)) - 0.4354;
            const double log_sec = std::log10(double(my_time) / 1000.0);
            const double opt_c = std::min(0.0032116 + 0.000321123 * log_sec, 0.00508017);
            const double max_c = std::max(3.3977 + 3.03950 * log_sec, 2.94761);
            opt_scale = std::min(0.0121431 + std::pow(ply + 2.94693, 0.461073) * opt_c,
                                 0.213035 * double(my_time) / double(time_left))
                      * std::clamp(original_adjust_, 0.1, 2.0);
            max_scale = std::min(6.67704, max_c + ply / 11.9847);
        } else {
            opt_scale = std::min((0.88 + ply / 116.4) / (centi_mtg / 100.0), 0.88 * double(my_time) / double(time_left));
            max_scale = 1.3 + 0.11 * (centi_mtg / 100.0);
        }
        optimum_ms_ = std::max<int64_t>(1, int64_t(opt_scale * double(time_left)));
        maximum_ms_ = int64_t(std::min(0.825179 * double(my_time) - double(overhead), max_scale * double(optimum_ms_))) - 10;
        optimum_ms_ = std::clamp<int64_t>(optimum_ms_, 1, usable);
        maximum_ms_ = std::clamp<int64_t>(maximum_ms_, optimum_ms_, usable);
        return;
    }

    int mtg = limits.movestogo > 0 ? std::min(limits.movestogo, 50) : std::max(share.moves_min, share.moves - ply / 3);
    int64_t base = usable / mtg + my_inc * share.inc / 100;

    optimum_ms_ = std::clamp<int64_t>(base, 5, usable * 60 / 100);
    maximum_ms_ = std::clamp<int64_t>(base * share.hard / 100, optimum_ms_, usable * 80 / 100);
}

void TimeManager::on_ponderhit() {
    // Nothing to do. As in Stockfish, the clock has been running since "go ponder", so the time spent pondering
    // counts. After a long ponder the move comes at once, because the limits are checked from now on.
}

int64_t TimeManager::elapsed_ms() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start_time_).count();
}

bool TimeManager::should_stop_hard() const {
    return has_limit_ && elapsed_ms() >= maximum_ms_;
}

bool TimeManager::should_stop_soft(double stability_factor) const {
    if (!has_limit_ || fixed_time_) return false;
    return elapsed_ms() >= static_cast<int64_t>(optimum_ms_ * stability_factor);
}

} // namespace rs

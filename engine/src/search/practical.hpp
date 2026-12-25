// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Practical chances: which of the good moves is hardest to answer for an opponent of a given strength.
//
// The engine takes the moves that are close to the best one and looks at the replies to each. rsengine's own playing
// level for that Elo (search/strength.hpp) says how likely the opponent is to choose which reply, and a full search says
// what each reply gives away. The sum is what the move is worth against this opponent, in points per game (win = 1,
// draw = 0.5). It is a model of a player, not a statistic about people.
//
// UCI: "go practical [elo <n>] [movetime <ms>] [lines <n>]". The result is reported as "info string practical ..." lines
// (see emit in practical.cpp) after every move that is finished, and ends with "bestmove".

#include "search.hpp"
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace rs::Search {

struct PracticalConfig {
    int     elo      = 1600;    // of the opponent (ELO_MIN..ELO_MAX)
    int64_t movetime = 10000;   // ms for the whole report
    int     lines    = 5;       // most moves to look at (1..6)
    int     depth    = 0;       // fixed depth instead of the time (used by tests)
};

struct PracticalReply {
    Move   move = MOVE_NONE;
    double chance = 0;          // how often this opponent plays it, 0..1
    double loss = 0;            // points it gives away against the best reply, 0..1
    Value  score = VALUE_NONE;  // for the side that plays the move, not for the opponent
    std::vector<Move> pv;       // the moves after the reply
};

struct PracticalMove {
    Move   move = MOVE_NONE;
    Value  score = VALUE_NONE;  // after the best reply
    double best = 0;            // points to expect when the opponent finds the best replies
    double against = 0;         // points to expect against this opponent
    double holds = 1;           // how often the opponent finds a good reply
    int    good = 0;            // good replies: 1, 2, or 3 for three and more. 0 when there is no legal reply
    int    depth = 0;
    std::vector<PracticalReply> replies;   // the best reply first, then by chance
};

class PracticalReport {
public:
    using Emit = std::function<void(const std::string&)>;

    // Runs until the report is ready, the time is up or *abort is set. Returns the move with the best chances.
    Move run(Engine& engine, const Position& root, const PracticalConfig& cfg, const SearchOptions& opts,
             const std::atomic<bool>& abort, const Emit& emit);

    const std::vector<PracticalMove>& moves() const { return moves_; }   // best chances first

private:
    struct Pick { Move move; double chance; };
    std::vector<Pick> human_picks(const Position& p, int elo, const std::atomic<bool>& abort);
    bool look_at(Engine& engine, const Position& root, Move m, const PracticalConfig& cfg, const SearchOptions& opts,
                 const std::atomic<bool>& abort, int64_t ms);
    std::string text(const PracticalConfig& cfg, size_t planned, bool done) const;

    Engine model_;   // plays the opponent. It has a table of its own, so it never sees what the full search found
    std::vector<PracticalMove> moves_;
};

} // namespace rs::Search

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// pzmine finds puzzles in games. rsengine searches for the best move and then for the best of the others; a position
// becomes a puzzle when one move clearly wins and the second best does not. The line goes on while that stays true
// for every move of the solving side. The output is a CSV file in the column order of the Lichess puzzle database, so
// the "From a file..." import in the app (pzimport) reads it.
//
// The rating is a guess from the length and the kind of the moves, since nobody has solved these puzzles yet.

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <string>
#include <vector>

namespace rs::db {

// `too_short` counts the games that end within the first six moves. Those moves are not searched.
struct MineStats { uint64_t games = 0, positions = 0, puzzles = 0, too_short = 0; };

// One puzzle and the game it came from
struct MinedPuzzle {
    std::string id, before;             // `before`: the position before the opponent's move (`moves[0]`), as in the
                                        // Lichess file
    std::string fen;                    // the position to solve
    std::vector<std::string> moves;     // UCI: the opponent's move, then the solution
    int rating = 0;
    std::string themes, url;
    std::string white, black, event, date;
    int move_no = 0;                    // move number of the first move to find
};

struct MineOptions { uint64_t nodes = 100000; uint64_t max_games = 0; };   // max_games = 0 means all of them

// `progress` is called after every game with the number of games read so far.
bool mine_puzzles(const std::string& pgn, const MineOptions& opt, const std::function<void(const MinedPuzzle&)>& found,
                  const std::function<void(uint64_t)>& progress, MineStats& st, std::string& err);

// The same, written to a CSV file. Returns false with `err` set when a file cannot be read or written. `log` gets one
// line per 100 games.
bool mine_puzzles(const std::string& pgn, const std::string& csv, uint64_t nodes, std::ostream& log, MineStats& st, std::string& err);

} // namespace rs::db

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// repbuild makes an opening repertoire from the moves that were played in a database. From a position on it answers
// every move of the opponent that comes up at least once in as many games as the user chose as the goal, and it stops
// after a number of own moves. An answer has to pass a search: a move that gives away more than MAX_LOSS of the winning
// chance against the best one is not taken, however often it was played. Moves that the user has prepared are kept, so
// the same command fills the gaps of a repertoire.

#include "core/position.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace rs::db {

// what the games did in one position; w, d and l from White's side
struct PlayedMove { uint16_t move = 0; uint32_t n = 0, w = 0, d = 0, b = 0; };
using PlayedMoves = std::function<std::vector<PlayedMove>(Key)>;

enum class BuildStyle {
    Played,   // the move that was played most
    Score,    // the move with the best results; few games are drawn towards the average
    Short,    // the move after which there is least to learn
};

struct BuildOptions {
    Color side = WHITE;
    int goal = 100;            // ready for every move that comes up once in so many games
    int own_moves = 10;        // the last own move of a line, counted from the first position
    int max_positions = 1000;  // own positions, those that come up most often first
    uint64_t nodes = 150000;   // of the search for the best move; every other move gets half
    BuildStyle style = BuildStyle::Played;
    unsigned threads = 1;
    std::unordered_map<Key, std::vector<uint16_t>> prepared;   // the user's own answers, which stay
    const std::atomic<bool>* stop = nullptr;
};

// One position in which the user is to move
struct BuiltMove {
    enum Source { Games, Engine, Kept };
    std::string fen;                 // the position
    std::vector<uint16_t> line;      // the moves from the first position to it
    uint16_t move = 0;               // the answer
    Source source = Games;           // Engine: no move of the games passed
    uint32_t n = 0, known = 0, score2 = 0;   // the games with it; score2 = 2 per win and 1 per draw of the user's side
    int cp = 0, best_cp = 0;         // the score of the move and of the best one, for the side to move
    uint16_t best = 0;
    double reach = 0;                // the share of the games in which the position comes up
};

struct BuildStats { uint32_t positions = 0, kept = 0; bool cut = false; };   // cut: max_positions was reached

constexpr double MAX_LOSS = 0.05;

// `progress` is called with the positions that are done and those known so far. False when it was stopped.
bool build_repertoire(const Position& start, const BuildOptions& opt, const PlayedMoves& played,
                      const std::function<void(const BuiltMove&)>& found,
                      const std::function<void(uint32_t, uint32_t)>& progress, BuildStats& st);

} // namespace rs::db

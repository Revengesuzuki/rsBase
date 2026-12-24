// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "zstd_stream.hpp"
#include "../core/position.hpp"
#include "../core/types.hpp"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rs::Data {

// A training position from a PGN, a Lichess cloud evaluation or a Lichess puzzle. Score and result are from the point
// of view of the side to move.
struct TrainingSampleCompact {
    std::string fen;
    Move        best_move   = MOVE_NONE;
    int16_t     eval_cp     = 0;     // score in centipawns, clamped to [-3000, 3000]
    bool        has_eval    = false; // eval_cp comes from an [%eval] comment, a cloud evaluation or a puzzle
    float       result_stm  = 0.5f;  // 1.0 = win, 0.5 = draw, 0.0 = loss for the side to move
    uint16_t    ply         = 0;
    uint16_t    avg_elo     = 0;
};

// One game from a PGN
struct StreamedGame {
    std::string start_fen = Position::START_FEN;
    std::vector<Move> moves;
    // [%eval] comments by move index: the eval after moves[i], from White's point of view
    std::vector<bool>    has_eval_after;
    std::vector<int16_t> eval_white_after;

    int white_elo = 0;
    int black_elo = 0;
    int result_white = 0; // +1 (1-0), -1 (0-1), 0 (1/2-1/2)
    bool result_known = false;
    std::string termination;
    std::string time_control;
};

struct PGNFilterConfig {
    int  min_elo          = 0;     // 0 = no limit
    bool allow_missing_elo = true; // accept games without Elo tags, such as historical games
    int  min_plies        = 12;    // skips very short or aborted games
    int  sample_min_ply   = 8;     // skips the opening when positions are taken for training
    int  sample_stride    = 2;     // takes every Nth position, because neighbours are nearly identical
    bool skip_in_check    = true;  // skips positions in check
    bool skip_captures    = true;  // skips positions in which the played move is a capture, because they are not quiet
    size_t max_games      = 0;     // 0 = unlimited
    size_t max_positions  = 0;     // 0 = unlimited
};

struct StreamStats {
    uint64_t games_seen         = 0;
    uint64_t games_accepted     = 0;
    uint64_t games_skipped_elo  = 0;
    uint64_t games_skipped_short = 0;
    uint64_t positions_extracted = 0;
    uint64_t eval_annotations   = 0;
    uint64_t parse_errors       = 0;
};

// Reads the games of a PGN one by one, with constant memory, and calls on_game(game) for each accepted one. Stops
// when on_game returns false.
void stream_pgn(ILineReader& reader,
                const PGNFilterConfig& filter,
                StreamStats& stats,
                const std::function<bool(const StreamedGame&)>& on_game);

// Appends the training positions of a game to `out`, up to `max_total_positions` if that is > 0.
size_t extract_positions_from_game(const StreamedGame& game,
                                   const PGNFilterConfig& filter,
                                   std::vector<TrainingSampleCompact>& out,
                                   size_t max_total_positions = 0);

// Reads one line of the Lichess cloud evaluations (`lichess_db_eval.jsonl.zst`). Returns only the position itself,
// scored by the first PV.
bool parse_lichess_eval_line(const std::string& line, TrainingSampleCompact& out, int min_depth = 18);

struct EvalLineOptions {
    int min_depth = 18;   // minimum depth of the deepest eval
    int pv_plies  = 0;    // also use positions up to N plies along each PV (0 = off)
    int pv_lines  = 1;    // how many PVs of the deepest eval to follow (Lichess stores up to 5)
    double pv_keep = 1.0; // share of the PV positions to keep. They are chosen by position hash, so the selection is
                          // reproducible and spread over the whole file, where a plain limit would cut off its end.
};

// Like parse_lichess_eval_line, but appends every usable position of the line to `out`: the position itself and, with
// pv_plies > 0, quiet positions along the first pv_lines PVs, each with the score of its PV. Returns the number
// appended.
size_t parse_lichess_eval_line_multi(const std::string& line,
                                     std::vector<TrainingSampleCompact>& out,
                                     const EvalLineOptions& opt);

// Reads one line of the Lichess puzzle file (`lichess_db_puzzle.csv.zst`) and appends the positions the solver faces
// to `out`.
size_t parse_lichess_puzzle_line(const std::string& line,
                                 std::vector<TrainingSampleCompact>& out,
                                 int min_rating = 1200);

} // namespace rs::Data

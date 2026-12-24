// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "dataset.hpp"
#include "stream_parser.hpp"
#include "book_builder.hpp"
#include "nnue_trainer.hpp"
#include "../az/trainer.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace rs::Data {

enum class SourceSelector {
    PGNMENTOR,
    LICHESS_STANDARD,
    LICHESS_BROADCAST,
    LICHESS_EVAL,
    LICHESS_PUZZLE,
    LOCAL_PATH,
    ALL // PGN Mentor, Lichess broadcasts, Lichess games, Lichess evaluations and Lichess puzzles together
};

struct IngestConfig {
    SourceSelector source = SourceSelector::PGNMENTOR;
    std::string    local_path;       // for LOCAL_PATH
    std::string    filter;           // optional substring of the file name (e.g. "Carlsen", "2024-01", "openings/")
    std::string    cache_dir = "data_cache"; // where downloaded .zip files are kept
    bool           keep_cache = false;

    size_t max_files     = 0;        // 0 = all files found
    size_t max_games     = 0;        // 0 = unlimited
    size_t max_positions = 50000;    // maximum number of positions kept in memory for training (0 = unlimited)

    PGNFilterConfig   pgn_filter;
    BookBuilderConfig book_cfg;
    NNUETrainConfig   nnue_cfg;

    int min_eval_depth   = 18;       // cloud evaluations: minimum depth
    int pv_plies         = 0;        // cloud evaluations: also use quiet positions up to N plies along each PV (0 = off)
    int pv_lines         = 1;        // cloud evaluations: number of PVs to follow per position (Lichess stores up to 5)
    double pv_keep       = 1.0;      // cloud evaluations: share of the PV positions to keep, chosen by position hash
    int min_puzzle_rating = 1400;    // minimum rating of a puzzle

    // output files (empty = skip this part)
    std::string book_out;            // e.g. "rsengine_book.bin"
    std::string nnue_out;            // e.g. "rsengine_trained.rsnnue"
    std::string pack_out;            // write the packed positions to this .rspack file for the GPU trainer instead of
                                     // training
    std::string az_out;              // e.g. "rsengine_trained.rsaz"

    int   az_steps       = 20;       // training steps for the ResNet, if az_out is set
    int   az_batch_size  = 16;
    float az_lr          = 1e-3f;
};

struct IngestReport {
    size_t   files_discovered   = 0;
    size_t   files_processed    = 0;
    size_t   files_failed       = 0;
    StreamStats pgn_stats;
    uint64_t eval_lines_accepted   = 0;
    uint64_t eval_lines_read       = 0;   // including lines dropped by the filter for quiet positions
    uint64_t eval_positions        = 0;   // positions taken from accepted lines; more than the lines when PVs are
                                          // followed
    uint64_t puzzle_lines_accepted = 0;
    size_t   total_positions    = 0;
    size_t   book_entries_saved = 0;
    bool     book_saved         = false;
    bool     nnue_saved         = false;
    bool     az_saved           = false;
    NNUETrainSummary nnue_summary;
    float    az_initial_loss    = 0.0f;
    float    az_final_loss      = 0.0f;
};

class DataPipeline {
public:
    static IngestReport run(const IngestConfig& cfg,
                            AZ::ReplayBuffer* az_buffer = nullptr,
                            bool verbose = true);
};

} // namespace rs::Data

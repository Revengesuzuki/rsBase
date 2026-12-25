// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
#include <random>

#include "../core/position.hpp"
#include "../core/thread.hpp"
#include "../search/search.hpp"
#include "../az/mcts.hpp"
#include "../az/trainer.hpp"
#include <atomic>
#include <string>

namespace rs::UCI {

enum class SearchMode {
    ALPHA_BETA,
    MCTS,
    HYBRID
};

class Interface {
public:
    Interface();
    ~Interface();

    void loop();
    void process_line(const std::string& line);
    void process_line_unchecked(const std::string& line);

    // The network loaded at startup (empty = built-in weights), shown as the default of EvalFile
    void set_default_eval_file(const std::string& path) { default_eval_file_ = path; }

private:
    void cmd_uci();
    void cmd_setoption(std::istringstream& is);
    void cmd_position(std::istringstream& is);
    void cmd_go(std::istringstream& is);
    void cmd_stop();
    void cmd_ponderhit();
    void cmd_bench(int depth = 7);
    void cmd_selfplay(std::istringstream& is);
    void cmd_train(std::istringstream& is);
    void cmd_pgn(std::istringstream& is);
    void cmd_datasets(std::istringstream& is);
    void cmd_ingest(std::istringstream& is);

    void join_search_thread();
    void hold_bestmove(const SearchLimits& limits);

    Position pos_;
    Search::Engine ab_engine_;
    Search::SearchOptions ab_opts_;

    SearchMode search_mode_ = SearchMode::ALPHA_BETA;
    AZ::MCTSConfig mcts_cfg_;
    AZ::ReplayBuffer replay_buffer_{50000};
    AZ::TrainerConfig trainer_cfg_;

    bool ponder_enabled_ = false;
    bool limit_strength_ = false;          // UCI_LimitStrength
    int  elo_            = 2600;           // UCI_Elo, see search/strength.hpp
    std::mt19937_64 strength_rng_{std::random_device{}()};
    int  move_overhead_  = 30;

    SearchThread search_thread_;
    std::atomic<bool> mcts_stop_{false};
    std::atomic<bool> ponder_hit_{false};
    std::atomic<bool> deep_stop_{false};   // set by "stop" during a deep analysis or a practical report

    std::string default_eval_file_;
};

} // namespace rs::UCI

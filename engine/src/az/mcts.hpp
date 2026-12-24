// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "resnet.hpp"
#include "../core/types.hpp"
#include "../core/position.hpp"
#include <vector>
#include <memory>
#include <atomic>
#include <mutex>

namespace rs::AZ {

struct MCTSConfig {
    int   simulations       = 200;
    int   threads           = 1;
    float c_puct            = 1.5f;
    float fpu_reduction     = 0.25f;
    float virtual_loss      = 1.0f;
    bool  add_dirichlet     = false;
    float dirichlet_alpha   = 0.3f;
    float dirichlet_eps     = 0.25f;
    float temperature       = 0.0f;  // 0 = always the most visited move; > 0 = sample from N^(1/tau)
    float nnue_blend        = 0.25f; // share of the regular evaluation in a leaf's value (0 = net only)
    int64_t time_limit_ms   = 0;     // 0 = limited by the number of simulations only
};

struct MCTSResult {
    Move best_move = MOVE_NONE;
    WDL  root_wdl;
    float q_value = 0.0f;
    int  simulations_done = 0;
    std::vector<std::pair<Move, float>> visit_policy; // (move, pi) pairs, the policy target for training
    std::vector<Move> pv;
};

struct MCTSNode {
    Move move = MOVE_NONE;
    float prior = 0.0f;
    MCTSNode* parent = nullptr;

    std::atomic<int>   visits{0};
    std::atomic<int>   in_flight{0};
    std::atomic<double> value_sum{0.0};
    std::atomic<double> win_sum{0.0};
    std::atomic<double> draw_sum{0.0};
    std::atomic<double> loss_sum{0.0};

    std::mutex expand_mtx;
    std::atomic<bool> expanded{false};
    bool is_terminal = false;
    WDL  terminal_wdl{};
    std::vector<std::unique_ptr<MCTSNode>> children;

    MCTSNode() = default;
    MCTSNode(Move m, float p, MCTSNode* par) : move(m), prior(p), parent(par) {}

    float q_value(float vloss) const {
        int n = visits.load(std::memory_order_relaxed);
        int infl = in_flight.load(std::memory_order_relaxed);
        int denom = n + infl;
        if (denom == 0) return 0.0f;
        double v = value_sum.load(std::memory_order_relaxed) - double(infl) * double(vloss);
        return static_cast<float>(v / double(denom));
    }
};

class MCTS {
public:
    explicit MCTS(const ResNet& net) : net_(net) {}

    MCTSResult search(const Position& root_pos, const MCTSConfig& cfg,
                      std::atomic<bool>* external_stop = nullptr, bool silent = true);

private:
    MCTSNode* select_child(MCTSNode* node, const MCTSConfig& cfg) const;
    WDL expand_and_evaluate(MCTSNode* node, const Position& pos, const MCTSConfig& cfg) const;
    void apply_dirichlet_noise(MCTSNode* root, float alpha, float eps) const;
    void backup(MCTSNode* node, WDL leaf_wdl, bool remove_vloss) const;

    const ResNet& net_;
};

} // namespace rs::AZ

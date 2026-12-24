// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "resnet.hpp"
#include "mcts.hpp"
#include <vector>
#include <mutex>
#include <string>

namespace rs::AZ {

struct TrainingSample {
    Tensor state;                                      // 1 x 18 x 8 x 8
    std::vector<std::pair<int, float>> policy_target;  // (action index, pi)
    WDL    wdl_target;                                 // result of the game for the side to move
};

class ReplayBuffer {
public:
    explicit ReplayBuffer(size_t capacity = 50000);

    void push(TrainingSample sample);
    std::vector<TrainingSample> sample_batch(size_t batch_size) const;
    size_t size() const;
    void clear();

private:
    size_t capacity_;
    size_t head_ = 0;
    bool   full_ = false;
    std::vector<TrainingSample> buffer_;
    mutable std::mutex mtx_;
};

enum class OptimizerType {
    SGD,
    ADAM
};

struct TrainerConfig {
    OptimizerType optimizer     = OptimizerType::ADAM;
    float learning_rate         = 1e-3f;
    float momentum              = 0.9f;   // SGD
    float beta1                 = 0.9f;   // Adam
    float beta2                 = 0.999f; // Adam
    float adam_eps              = 1e-8f;
    float l2_lambda             = 1e-4f;
    int   batch_size            = 16;
    int   selfplay_sims         = 32;
    int   max_game_plies        = 160;
    int   temp_drop_ply         = 20;
};

class Trainer {
public:
    Trainer(ResNet& net, ReplayBuffer& buffer, const TrainerConfig& cfg = {});

    // Plays one self-play game and stores its positions in the replay buffer. Returns the result ("1-0", "0-1",
    // "1/2-1/2").
    std::string run_self_play_game(bool verbose = false);

    // One gradient step (SGD or Adam, with L2 regularization)
    ResNet::LossInfo train_step();

    void set_config(const TrainerConfig& cfg) { cfg_ = cfg; }
    const TrainerConfig& config() const { return cfg_; }

private:
    void init_optimizer_state();
    void step_sgd();
    void step_adam();

    ResNet& net_;
    ReplayBuffer& buffer_;
    TrainerConfig cfg_;

    int step_count_ = 0;
    std::vector<std::vector<float>> m_state_; // momentum, or first moment of Adam
    std::vector<std::vector<float>> v_state_; // second moment of Adam
};

} // namespace rs::AZ

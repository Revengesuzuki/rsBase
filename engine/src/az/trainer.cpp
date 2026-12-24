// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "trainer.hpp"
#include "../core/movegen.hpp"
#include <random>
#include <cmath>
#include <iostream>
#include <algorithm>

namespace rs::AZ {

// ---------------- ReplayBuffer ----------------

ReplayBuffer::ReplayBuffer(size_t capacity) : capacity_(std::max<size_t>(1, capacity)) {
    buffer_.reserve(capacity_);
}

void ReplayBuffer::push(TrainingSample sample) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (buffer_.size() < capacity_) {
        buffer_.push_back(std::move(sample));
    } else {
        buffer_[head_] = std::move(sample);
        full_ = true;
    }
    head_ = (head_ + 1) % capacity_;
}

std::vector<TrainingSample> ReplayBuffer::sample_batch(size_t batch_size) const {
    std::lock_guard<std::mutex> lock(mtx_);
    std::vector<TrainingSample> batch;
    if (buffer_.empty()) return batch;

    size_t n = std::min(batch_size, buffer_.size());
    batch.reserve(n);
    static thread_local std::mt19937 rng(std::random_device{}());
    std::uniform_int_distribution<size_t> dist(0, buffer_.size() - 1);
    for (size_t i = 0; i < n; ++i)
        batch.push_back(buffer_[dist(rng)]);
    return batch;
}

size_t ReplayBuffer::size() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return buffer_.size();
}

void ReplayBuffer::clear() {
    std::lock_guard<std::mutex> lock(mtx_);
    buffer_.clear();
    head_ = 0;
    full_ = false;
}

// ---------------- Trainer ----------------

Trainer::Trainer(ResNet& net, ReplayBuffer& buffer, const TrainerConfig& cfg)
    : net_(net), buffer_(buffer), cfg_(cfg) {
    init_optimizer_state();
}

void Trainer::init_optimizer_state() {
    auto& params = net_.parameters();
    m_state_.resize(params.size());
    v_state_.resize(params.size());
    for (size_t i = 0; i < params.size(); ++i) {
        m_state_[i].assign(params[i].weight->size(), 0.0f);
        v_state_[i].assign(params[i].weight->size(), 0.0f);
    }
    step_count_ = 0;
}

std::string Trainer::run_self_play_game(bool verbose) {
    Position pos;
    MCTS mcts(net_);

    struct Pending {
        Tensor state;
        std::vector<std::pair<int, float>> policy;
        Color stm;
    };
    std::vector<Pending> trajectory;
    trajectory.reserve(cfg_.max_game_plies);

    std::string result_str = "1/2-1/2";
    int winner = 0; // +1 white, -1 black, 0 draw

    for (int ply = 0; ply < cfg_.max_game_plies; ++ply) {
        if (pos.is_draw(0)) { winner = 0; result_str = "1/2-1/2"; break; }

        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        if (ml.empty()) {
            if (pos.in_check()) {
                winner = (pos.side_to_move() == WHITE) ? -1 : 1;
                result_str = (winner == 1) ? "1-0" : "0-1";
            } else {
                winner = 0;
                result_str = "1/2-1/2";
            }
            break;
        }

        MCTSConfig mcfg;
        mcfg.simulations   = cfg_.selfplay_sims;
        mcfg.threads       = 1;
        mcfg.add_dirichlet = true;
        mcfg.temperature   = (ply < cfg_.temp_drop_ply) ? 1.0f : 0.1f;
        mcfg.nnue_blend    = 0.15f;

        MCTSResult res = mcts.search(pos, mcfg, nullptr, true);

        Pending p;
        p.state = ResNet::encode_position(pos);
        p.stm   = pos.side_to_move();
        for (const auto& [m, pi] : res.visit_policy)
            p.policy.emplace_back(ResNet::move_to_action_index(m, p.stm), pi);
        trajectory.push_back(std::move(p));

        if (res.best_move == MOVE_NONE) break;
        pos.do_move_internal(res.best_move);
    }

    // now that the result is known, label every position of the game and store it
    for (auto& item : trajectory) {
        WDL wdl{0.0f, 1.0f, 0.0f};
        if (winner != 0) {
            bool stm_won = (winner == 1 && item.stm == WHITE) || (winner == -1 && item.stm == BLACK);
            wdl = stm_won ? WDL{1.0f, 0.0f, 0.0f} : WDL{0.0f, 0.0f, 1.0f};
        }
        buffer_.push(TrainingSample{std::move(item.state), std::move(item.policy), wdl});
    }

    if (verbose) {
        std::cout << "info string SelfPlay game finished: " << result_str
                  << " (" << trajectory.size() << " plies, buffer=" << buffer_.size() << ")" << std::endl;
    }
    return result_str;
}

void Trainer::step_sgd() {
    auto& params = net_.parameters();
    float lr = cfg_.learning_rate;
    float mu = cfg_.momentum;

    for (size_t i = 0; i < params.size(); ++i) {
        auto& w = *params[i].weight;
        auto& g = *params[i].grad;
        auto& v = m_state_[i];
        for (size_t j = 0; j < w.size(); ++j) {
            v[j] = mu * v[j] + g[j];
            w[j] -= lr * v[j];
        }
    }
}

void Trainer::step_adam() {
    step_count_++;
    auto& params = net_.parameters();
    float lr = cfg_.learning_rate;
    float b1 = cfg_.beta1;
    float b2 = cfg_.beta2;
    float eps = cfg_.adam_eps;
    float bc1 = 1.0f - std::pow(b1, float(step_count_));
    float bc2 = 1.0f - std::pow(b2, float(step_count_));

    for (size_t i = 0; i < params.size(); ++i) {
        auto& w = *params[i].weight;
        auto& g = *params[i].grad;
        auto& m = m_state_[i];
        auto& v = v_state_[i];
        for (size_t j = 0; j < w.size(); ++j) {
            float gj = g[j];
            m[j] = b1 * m[j] + (1.0f - b1) * gj;
            v[j] = b2 * v[j] + (1.0f - b2) * gj * gj;
            float m_hat = m[j] / bc1;
            float v_hat = v[j] / bc2;
            w[j] -= lr * m_hat / (std::sqrt(v_hat) + eps);
        }
    }
}

ResNet::LossInfo Trainer::train_step() {
    auto batch = buffer_.sample_batch(static_cast<size_t>(cfg_.batch_size));
    if (batch.empty()) return {};

    int B = static_cast<int>(batch.size());
    Tensor batch_x(B, INPUT_PLANES, 8, 8, 0.0f);
    std::vector<std::vector<std::pair<int, float>>> target_policies(B);
    std::vector<WDL> target_wdls(B);

    size_t sample_floats = size_t(INPUT_PLANES) * 64;
    for (int i = 0; i < B; ++i) {
        std::memcpy(batch_x.ptr() + size_t(i) * sample_floats,
                    batch[i].state.ptr(), sample_floats * sizeof(float));
        target_policies[i] = batch[i].policy_target;
        target_wdls[i]     = batch[i].wdl_target;
    }

    net_.zero_grad();
    ForwardCache fc = net_.forward_batch(batch_x, true);
    ResNet::LossInfo loss = net_.backward_batch(fc, target_policies, target_wdls, cfg_.l2_lambda);

    if (cfg_.optimizer == OptimizerType::ADAM) step_adam();
    else                                       step_sgd();

    return loss;
}

} // namespace rs::AZ

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "tensor.hpp"
#include "../core/types.hpp"
#include "../core/position.hpp"
#include <vector>
#include <string>
#include <utility>

namespace rs::AZ {

constexpr int INPUT_PLANES = 18;   // 12 piece planes + 4 castling + 1 colour + 1 fifty-move counter
constexpr int ACTION_SPACE = 4672; // 64 squares x 73 move planes, as in AlphaZero

struct ParamView {
    std::vector<float>* weight = nullptr;
    std::vector<float>* grad   = nullptr;
    bool apply_l2 = true; // true for weights, false for biases and batch norm parameters
};

struct Conv2D {
    int in_c = 0, out_c = 0, k = 3, pad = 1;
    std::vector<float> weight, grad_w;
    std::vector<float> bias, grad_b;

    void init(int ic, int oc, int kernel, int padding, uint32_t seed);
    Tensor forward(const Tensor& x, std::vector<float>* col_cache = nullptr) const;
    Tensor backward(const Tensor& dout, const Tensor& x);
    void register_params(std::vector<ParamView>& params);
};

struct BatchNorm2D {
    int channels = 0;
    float eps = 1e-5f;
    float momentum = 0.1f;

    std::vector<float> gamma, grad_gamma;
    std::vector<float> beta, grad_beta;
    std::vector<float> running_mean, running_var;

    // kept for the backward pass
    std::vector<float> batch_mean, batch_inv_std;
    Tensor x_norm_cache;

    void init(int c);
    Tensor forward(const Tensor& x, bool training);
    Tensor backward(const Tensor& dout);
    void register_params(std::vector<ParamView>& params);
};

struct Linear {
    int in_f = 0, out_f = 0;
    std::vector<float> weight, grad_w; // [out_f x in_f]
    std::vector<float> bias, grad_b;

    void init(int in_features, int out_features, uint32_t seed);
    Tensor forward(const Tensor& x) const;
    Tensor backward(const Tensor& dout, const Tensor& x);
    void register_params(std::vector<ParamView>& params);
};

struct ResBlock {
    Conv2D conv1, conv2;
    BatchNorm2D bn1, bn2;

    // activations kept for the backward pass
    Tensor x_in, c1_out, b1_out, r1_out, c2_out, b2_out;

    void init(int channels, uint32_t seed);
    Tensor forward(const Tensor& x, bool training);
    Tensor backward(const Tensor& dout);
    void register_params(std::vector<ParamView>& params);
};

struct NetworkOutput {
    std::vector<std::pair<Move, float>> policy; // the legal moves with their probabilities
    WDL wdl;                                    // win, draw and loss probabilities
};

struct ForwardCache {
    Tensor input;
    Tensor stem_c, stem_b, stem_r;
    Tensor tower_out;
    // policy head
    Tensor p_c, p_b, p_r, p_logits;
    // value (WDL) head
    Tensor v_c, v_b, v_r, v_fc1, v_fc1_r, v_logits;
};

class ResNet {
public:
    ResNet(int num_blocks = 4, int channels = 64);

    // Encodes a position as an 18x8x8 tensor, seen from the side to move
    static Tensor encode_position(const Position& pos);

    // Index of a move among AlphaZero's 4672 actions
    static int move_to_action_index(Move m, Color stm);

    // Evaluates one position, for MCTS
    NetworkOutput evaluate(const Position& pos) const;

    // Forward and backward pass of a batch, for training
    ForwardCache forward_batch(const Tensor& batch_x, bool training);
    struct LossInfo {
        float total_loss  = 0.0f;
        float policy_loss = 0.0f;
        float value_loss  = 0.0f;
        float l2_loss     = 0.0f;
    };
    LossInfo backward_batch(const ForwardCache& cache,
                            const std::vector<std::vector<std::pair<int, float>>>& target_policies,
                            const std::vector<WDL>& target_wdls,
                            float l2_lambda);

    void zero_grad();
    std::vector<ParamView>& parameters() { return params_; }
    const std::vector<ParamView>& parameters() const { return params_; }

    int num_blocks() const { return num_blocks_; }
    int channels() const { return channels_; }

    bool save(const std::string& path) const;
    bool load(const std::string& path);

private:
    int num_blocks_;
    int channels_;

    // Stem: 3x3 convolution -> batch norm -> ReLU
    Conv2D stem_conv_;
    BatchNorm2D stem_bn_;

    // Residual blocks
    std::vector<ResBlock> blocks_;

    // Policy head: 1x1 convolution (C -> 16) -> batch norm -> ReLU -> linear (16*64 -> 4672)
    Conv2D pol_conv_;
    BatchNorm2D pol_bn_;
    Linear pol_fc_;

    // Value head: 1x1 convolution (C -> 4) -> batch norm -> ReLU -> linear (4*64 -> 64) -> ReLU -> linear (64 -> 3)
    Conv2D val_conv_;
    BatchNorm2D val_bn_;
    Linear val_fc1_;
    Linear val_fc2_;

    std::vector<ParamView> params_;
    std::vector<std::vector<float>*> running_;   // mean and variance of every batch norm, saved with the weights
};

ResNet& global_resnet();

} // namespace rs::AZ

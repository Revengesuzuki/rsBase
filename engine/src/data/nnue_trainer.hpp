// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "../eval/nnue.hpp"
#include "stream_parser.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace rs::Data {

struct NNUETrainConfig {
    int   epochs         = 5;
    int   batch_size     = 256;
    float learning_rate  = 0.05f;   // Adam step in quantized weight units
    float lr_end         = 0.0f;    // the step falls to this value along a half cosine (0 = it stays the same)
    float psqt_lr_scale  = 16.0f;   // PSQT weights are in 1/32 cp, so their step is larger
    float weight_decay   = 1e-4f;
    float eval_lambda    = 0.75f;   // target = lambda * sigmoid(eval) + (1 - lambda) * result, when there is an eval
    float wdl_scale      = 400.0f;  // scale K of the centipawn sigmoid
    bool  release_samples = false;  // free each FEN once it is converted; the caller must not use the samples afterwards
    float val_split      = 0.1f;    // share of the data kept for validation
    bool  warm_start     = true;    // start from the current NNUE::Network
    uint32_t seed        = 42;
    int   threads        = 0;
    int   ft_dim         = 0;       // width of the feature transformer for new or widened nets (0 = keep the current one)
    bool  threats        = false;   // add threat inputs (eval/nnue_threats.hpp) to a net that has none; their rows
                                    // start at 0
    int   threat_cols    = 0;       // let the threat rows reach only the N neurons that use them most (0 = all)
    bool  out_buckets    = false;   // give a net with a single head NNUE::OUT_BUCKETS copies of it; the output is
                                    // unchanged at first
    bool  squares        = false;   // add the squares of the layer 1 sums as inputs of layer 2; the output is unchanged
                                    // at first
    bool  freeze_ft      = false;   // train only the heads (L1, L2, output) and keep the feature transformer and the PSQT
    bool  qat            = false;   // Quantization-aware: the forward pass computes exactly what the engine's integer
                                    // net computes (rounded weights, >> 6, / 16, / 32), and the gradients go to the
                                    // float weights. Off by default, because it showed no gain (-4.2 +- 12.8 Elo).
};

// One training position in 32 bytes. The pieces are stored as 4-bit codes in the order of the occupied squares
// (lowest square first). Position::pieces() is walked in the same order, so the features come out in that order too.
// The training target is computed once, when the position is packed.
struct PackedSample {
    uint64_t occupied = 0;      // bitboard of the occupied squares
    uint8_t  pieces[16] = {};   // nibble i is the Piece on the i-th occupied square (low nibble first)
    float    target = 0.5f;     // win probability for the side to move
    uint8_t  stm = 0;           // 0 = WHITE, 1 = BLACK
    uint8_t  reserved[3] = {};
};
static_assert(sizeof(PackedSample) == 32, "PackedSample must stay 32 bytes");

// Number of threads for training and for reading data. requested = 0 chooses automatically.
int nnue_thread_count(int requested);

// Packs a position and computes its target. Returns false for positions the trainer cannot use (no king, or more than
// 32 pieces).
bool pack_sample(const Position& pos, const TrainingSampleCompact& raw,
                 const NNUETrainConfig& cfg, PackedSample& out);

struct NNUETrainSummary {
    size_t train_samples      = 0;
    size_t val_samples        = 0;
    float  initial_train_loss = 0.0f;
    float  final_train_loss   = 0.0f;
    float  initial_val_loss   = 0.0f;
    float  final_val_loss     = 0.0f;
    int    epochs_run         = 0;
};

// Trains a HalfKAv2_hm net. The trainer works on float copies of the weights, in the units of the quantized net, and
// updates the feature transformer and PSQT rows sparsely with AdamW.
class NNUETrainer {
public:
    NNUETrainer();

    // Starts from an existing net. break_symmetry adds noise to dead neurons of the built-in net.
    void load_from_network(const NNUE::Network& net, bool break_symmetry = true, uint32_t seed = 42);

    // Sets the width of the feature transformer (64..1024, a multiple of 64). Reallocates and zeroes all weights.
    void set_ft_dim(int d);
    // Widens the current net to d channels without changing its output. The old channels are kept; the new ones get
    // small random input weights and zero output weights.
    void widen_to(int d, uint32_t seed = 42);
    int  ft_dim() const { return ft_; }
    // Adds THREAT_DIM rows of zeros to the feature transformer and the PSQT, which leaves the output unchanged.
    void enable_threats();
    void limit_threat_cols(int n);   // threat rows reach only the first n neurons (0 = all)
    int threat_cols() const { return threat_cols_; }
    bool has_threats() const { return threats_; }
    // Replaces the single head by NNUE::OUT_BUCKETS copies of it, which leaves the output unchanged.
    void enable_buckets();
    int  heads() const { return nh_; }
    // Gives layer 2 the squares of the layer 1 sums as further inputs (see NNUE::Network::has_squares()). Their weights
    // start at 0, which leaves the output unchanged.
    void enable_squares();
    bool has_squares() const { return l2_in_ > NNUE::L1_DIM; }
    // Switches the quantization-aware forward pass on or off (see NNUETrainConfig::qat). When it is on,
    // forward_float() returns exactly what NNUE::Network::evaluate() returns for the exported net.
    void set_qat(bool on);

    // Random initialization for training from scratch (Xavier / He)
    void init_random(uint32_t seed = 42);

    // Rounds the weights and writes them to an NNUE::Network, which then counts as an external net.
    void export_to_network(NNUE::Network& net) const;

    // Writes the weights as floats (".rsf") for the GPU trainer (tools/gpu_train.py). The values are in the units the
    // engine uses, and export_to_network() only rounds them. Layout, all little-endian:
    //   char[4] "RSF1", int32 ft, int32 threats (0/1), int32 threat_cols, int32 heads, int32 n_inputs,
    //   float32 ft_weights[n_inputs][ft], ft_biases[ft], psqt[n_inputs][8],
    //   l1_w[heads][32][2*ft], l1_b[heads][32], l2_w[heads][32][32], l2_b[heads][32], out_w[heads][32], out_b[heads]
    bool save_float(const std::string& path) const;
    bool load_float(const std::string& path);
    // The float forward pass for one packed position, in centipawns. This is what the trainer optimizes.
    float forward_packed(const PackedSample& p) const;

    // Evaluates a position with the float weights, in centipawns for the side to move.
    float forward_float(const Position& pos) const;

    // Trains on unpacked samples (PGN, Lichess cloud evaluations, puzzles).
    NNUETrainSummary train(const std::vector<TrainingSampleCompact>& samples,
                           const NNUETrainConfig& cfg = {},
                           bool verbose = true);
    // The same. With cfg.release_samples the input vector is emptied while the features are extracted, so the FEN
    // strings and the converted data never have to fit in memory together.
    NNUETrainSummary train(std::vector<TrainingSampleCompact>& samples,
                           const NNUETrainConfig& cfg,
                           bool verbose);
    // The main entry point: packed samples in source order. The end of the vector becomes the validation set, and the
    // rest is shuffled in place.
    NNUETrainSummary train_packed(std::vector<PackedSample>& data,
                                  const NNUETrainConfig& cfg,
                                  bool verbose);

public:   // feature extraction, shared with the C interface for the GPU trainer (src/gpu/rsfeatures_c.cpp)
    struct SparseSample {
        // piece-square inputs first, then threat inputs (index INPUT_DIM + threat index); all of them fit in 16 bits
        uint16_t white_feats[32 + NNUE::MAX_THREAT_FEATS];
        uint16_t black_feats[32 + NNUE::MAX_THREAT_FEATS];
        uint8_t  white_cnt   = 0;
        uint8_t  black_cnt   = 0;
        uint8_t  stm         = 0; // 0 = WHITE, 1 = BLACK
        uint8_t  psqt_bucket = 0;
        float    target_wdl  = 0.5f;
    };

    static bool extract_features(const Position& pos, SparseSample& out, bool threats);
    static void unpack_features(const PackedSample& p, SparseSample& out, bool threats);
private:
    size_t n_inputs() const { return size_t(NNUE::INPUT_DIM) + (threats_ ? size_t(NNUE::THREAT_DIM) : 0); }
    // l1_out receives the clipped outputs of layer 1, their squares (the second L1_DIM) and the sums themselves within
    // +-127 (the third), which the backward pass needs
    static constexpr int L1_OUT = 3 * NNUE::L1_DIM;
    void layer2_inputs(float* l1_out) const;
    float forward_sample(const SparseSample& s,
                         float acc_stm[NNUE::MAX_FT_DIM],
                         float acc_opp[NNUE::MAX_FT_DIM],
                         float ft_out[2 * NNUE::MAX_FT_DIM],
                         float l1_out[L1_OUT],
                         float l2_out[NNUE::L2_DIM]) const;
    float forward_sample_q(const SparseSample& s,
                           float ft_out[2 * NNUE::MAX_FT_DIM],
                           float l1_out[L1_OUT],
                           float l2_out[NNUE::L2_DIM]) const;
    void quantize_row(int idx);   // one row of the feature transformer, into q_ft_w_
    void refresh_quantized();   // rounds the head weights and the biases of the feature transformer as
                                // export_to_network() does
    float evaluate_packed_loss(const PackedSample* data, size_t n, float wdl_scale, int threads) const;
    void reset_optimizer();

    int ft_ = NNUE::FT_DIM;   // width of the feature transformer
    bool threats_ = false;    // the THREAT_DIM threat rows follow the INPUT_DIM piece-square rows
    int threat_cols_ = 0;     // threat rows reach only the neurons [0, threat_cols_) (0 = all)
    int nh_ = 1;              // number of heads (1 or NNUE::OUT_BUCKETS); every dense array holds one copy per head
    int head_of(const SparseSample& s) const { return nh_ > 1 ? s.psqt_bucket : 0; }
    bool qat_ = false;        // forward passes use the rounded weights (set by train_packed from the config)
    std::vector<int16_t> q_ft_w_, q_ft_b_;
    std::vector<float> q_l1_w_, q_l1_b_, q_l2_w_, q_l2_b_, q_out_w_, q_out_b_;   // filled by refresh_quantized()
    // how many columns of input row idx are used and trained
    int row_width(int idx) const { return (threat_cols_ && idx >= NNUE::INPUT_DIM) ? threat_cols_ : ft_; }

    // float weights in the layout of NNUE::Network
    std::vector<float> ft_weights_;   // [n_inputs() * ft_]
    std::vector<float> ft_biases_;    // [ft_]
    std::vector<float> psqt_weights_; // [n_inputs() * PSQT_BUCKETS]

    std::vector<float> l1_weights_;   // [nh_][L1_DIM * 2 * ft_]
    std::vector<float> l1_biases_;    // [nh_][L1_DIM]

    std::vector<float> l2_weights_;   // [nh_][L2_DIM * l2_in_]
    int l2_in_ = NNUE::L1_DIM;        // inputs of layer 2: L1_DIM, or twice that with squares
    std::vector<float> l2_biases_;    // [nh_][L2_DIM]

    std::vector<float> out_weights_;  // [nh_][L2_DIM]
    std::vector<float> out_bias_;     // [nh_]

    // Adam state of the feature transformer and PSQT rows, with a step counter per row
    std::vector<float>    ft_m_, ft_v_;
    std::vector<uint32_t> ft_step_;
    std::vector<float>    psqt_m_, psqt_v_;
    std::vector<uint32_t> psqt_step_;

    // Adam state of the dense layers
    std::vector<float> ft_b_m_, ft_b_v_;
    std::vector<float> l1_w_m_, l1_w_v_, l1_b_m_, l1_b_v_;
    std::vector<float> l2_w_m_, l2_w_v_, l2_b_m_, l2_b_v_;
    std::vector<float> out_w_m_, out_w_v_;
    std::vector<float> out_b_m_, out_b_v_;
    uint32_t           dense_step_ = 0;
};

} // namespace rs::Data

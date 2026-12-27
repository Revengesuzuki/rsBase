// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "nnue_trainer.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <numbers>
#include <thread>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <numeric>
#include <random>

namespace rs::Data {

namespace {

// Appends the threat inputs of both sides after the piece-square inputs (index INPUT_DIM + threat index). It uses
// NNUE::threat_features(), like the engine, so the order is the same.
template <class Sample>
void add_threat_features(const Piece* board, Bitboard occ, Square wk, Square bk, Sample& out) {
    uint16_t f[NNUE::MAX_THREAT_FEATS];
    int n = NNUE::threat_features(board, occ, WHITE, wk, f);
    for (int i = 0; i < n; ++i) out.white_feats[out.white_cnt++] = uint16_t(NNUE::INPUT_DIM + f[i]);
    n = NNUE::threat_features(board, occ, BLACK, bk, f);
    for (int i = 0; i < n; ++i) out.black_feats[out.black_cnt++] = uint16_t(NNUE::INPUT_DIM + f[i]);
}

inline float sigmoid(float x) {
    if (x > 20.0f) return 1.0f;
    if (x < -20.0f) return 0.0f;
    return 1.0f / (1.0f + std::exp(-x));
}

} // anonymous namespace

NNUETrainer::NNUETrainer() {
    set_ft_dim(NNUE::FT_DIM);
}

void NNUETrainer::set_ft_dim(int d) {
    using namespace NNUE;
    if (!Network::valid_ft_dim(d)) d = FT_DIM;
    ft_ = d;
    ft_weights_.assign(n_inputs() * ft_, 0.0f);
    ft_biases_.assign(ft_, 0.0f);
    psqt_weights_.assign(n_inputs() * PSQT_BUCKETS, 0.0f);
    const size_t H = size_t(nh_);
    l1_weights_.assign(H * L1_DIM * 2 * ft_, 0.0f);
    l1_biases_.assign(H * L1_DIM, 0.0f);
    l2_weights_.assign(H * L2_DIM * l2_in_, 0.0f);
    l2_biases_.assign(H * L2_DIM, 0.0f);
    out_weights_.assign(H * L2_DIM, 0.0f);
    out_bias_.assign(H, 0.0f);
    reset_optimizer();
}

void NNUETrainer::reset_optimizer() {
    ft_m_.assign(ft_weights_.size(), 0.0f);
    ft_v_.assign(ft_weights_.size(), 0.0f);
    ft_step_.assign(n_inputs(), 0);

    psqt_m_.assign(psqt_weights_.size(), 0.0f);
    psqt_v_.assign(psqt_weights_.size(), 0.0f);
    psqt_step_.assign(n_inputs(), 0);

    ft_b_m_.assign(ft_biases_.size(), 0.0f);
    ft_b_v_.assign(ft_biases_.size(), 0.0f);
    l1_w_m_.assign(l1_weights_.size(), 0.0f);
    l1_w_v_.assign(l1_weights_.size(), 0.0f);
    l1_b_m_.assign(l1_biases_.size(), 0.0f);
    l1_b_v_.assign(l1_biases_.size(), 0.0f);
    l2_w_m_.assign(l2_weights_.size(), 0.0f);
    l2_w_v_.assign(l2_weights_.size(), 0.0f);
    l2_b_m_.assign(l2_biases_.size(), 0.0f);
    l2_b_v_.assign(l2_biases_.size(), 0.0f);
    out_w_m_.assign(out_weights_.size(), 0.0f);
    out_w_v_.assign(out_weights_.size(), 0.0f);
    out_b_m_.assign(out_bias_.size(), 0.0f);
    out_b_v_.assign(out_bias_.size(), 0.0f);
    dense_step_ = 0;
}

void NNUETrainer::enable_buckets() {
    using namespace NNUE;
    if (nh_ > 1) return;
    auto rep = [](std::vector<float>& v) {
        const size_t n = v.size();
        v.resize(n * OUT_BUCKETS);
        for (int b = 1; b < OUT_BUCKETS; ++b) std::copy(v.begin(), v.begin() + std::ptrdiff_t(n), v.begin() + std::ptrdiff_t(n * size_t(b)));
    };
    rep(l1_weights_); rep(l1_biases_); rep(l2_weights_); rep(l2_biases_); rep(out_weights_); rep(out_bias_);
    nh_ = OUT_BUCKETS;
    reset_optimizer();
}

void NNUETrainer::enable_squares() {
    using namespace NNUE;
    if (has_squares()) return;
    std::vector<float> w(l2_weights_.size() * 2, 0.0f);
    for (size_t r = 0; r < l2_weights_.size() / L1_DIM; ++r)
        std::copy_n(&l2_weights_[r * L1_DIM], L1_DIM, &w[r * 2 * L1_DIM]);
    l2_weights_ = std::move(w);
    l2_in_ = 2 * L1_DIM;
    reset_optimizer();
}

void NNUETrainer::load_from_network(const NNUE::Network& net, bool break_symmetry, uint32_t seed) {
    using namespace NNUE;
    const int nh = net.has_buckets() ? OUT_BUCKETS : 1;
    const int l2_in = net.has_squares() ? 2 * L1_DIM : L1_DIM;
    if (net.ft_dim() != ft_ || net.has_threats() != threats_ || nh != nh_ || l2_in != l2_in_) {
        threats_ = net.has_threats(); nh_ = nh; l2_in_ = l2_in; set_ft_dim(net.ft_dim());
    }
    for (size_t i = 0; i < net.ft_weights_.size(); ++i)
        ft_weights_[i] = static_cast<float>(net.ft_weights_[i]);
    for (int i = 0; i < ft_; ++i)
        ft_biases_[i] = static_cast<float>(net.ft_biases_[i]);
    for (size_t i = 0; i < net.psqt_weights_.size(); ++i)
        psqt_weights_[i] = static_cast<float>(net.psqt_weights_[i]);
    if (threats_) {   // the threat rows follow the piece-square rows
        const size_t fo = size_t(INPUT_DIM) * ft_, po = size_t(INPUT_DIM) * PSQT_BUCKETS;
        for (size_t i = 0; i < net.threat_weights_.size(); ++i) ft_weights_[fo + i] = static_cast<float>(net.threat_weights_[i]);
        for (size_t i = 0; i < net.threat_psqt_.size(); ++i) psqt_weights_[po + i] = static_cast<float>(net.threat_psqt_[i]);
    }
    // Keep the limit of the start net (in threats128 nets the threat rows reach only the first 128 neurons).
    // Otherwise the remaining columns, all zero so far, would be trained too, and the result would be a slower
    // full-width threat net.
    limit_threat_cols(threats_ ? net.threat_cols() : 0);

    for (int h = 0; h < nh_; ++h) {
        const auto& hd = net.heads_[h];
        float* l1w = &l1_weights_[size_t(h) * L1_DIM * 2 * ft_];
        float* l2w = &l2_weights_[size_t(h) * L2_DIM * l2_in_];
        for (int r = 0; r < L1_DIM; ++r) {
            l1_biases_[size_t(h) * L1_DIM + r] = static_cast<float>(hd.l1_biases_[r]);
            for (int c = 0; c < 2 * ft_; ++c)
                l1w[size_t(r) * 2 * ft_ + c] = static_cast<float>(hd.l1_weights_[r][c]);
        }
        for (int r = 0; r < L2_DIM; ++r) {
            l2_biases_[size_t(h) * L2_DIM + r] = static_cast<float>(hd.l2_biases_[r]);
            for (int c = 0; c < l2_in_; ++c)
                l2w[size_t(r) * l2_in_ + c] = static_cast<float>(c < L1_DIM ? hd.l2_weights_[r][c] : hd.sq_weights_[r][c - L1_DIM]);
        }
        for (int i = 0; i < L2_DIM; ++i)
            out_weights_[size_t(h) * L2_DIM + i] = static_cast<float>(hd.out_weights_[i]);
        out_bias_[size_t(h)] = static_cast<float>(hd.out_bias_);
    }

    // Dead neurons of the built-in net need some noise before they can learn. The size follows the quantized layout:
    // activations of the feature transformer clip at 127 and every dense layer divides by 64, so noise of about 1
    // would vanish on the way through the three layers and only the linear PSQT part would learn.
    if (break_symmetry && !net.is_external()) {
        std::mt19937 rng(seed);
        std::normal_distribution<float> ft_noise(0.0f, 3.0f);
        std::uniform_real_distribution<float> ft_bias(16.0f, 48.0f);
        std::normal_distribution<float> dense_noise(0.0f, 12.0f);
        std::normal_distribution<float> out_noise(0.0f, 8.0f);
        for (int c = 0; c < ft_; ++c) {
            bool dead = (ft_biases_[c] == 0.0f);
            if (!dead) continue;
            ft_biases_[c] = ft_bias(rng);
            for (size_t f = 0; f < size_t(INPUT_DIM); ++f)
                ft_weights_[f * ft_ + c] = ft_noise(rng);
        }
        for (size_t i = 0; i < l1_weights_.size(); ++i)
            if (l1_weights_[i] == 0.0f) l1_weights_[i] = dense_noise(rng);
        for (size_t i = 0; i < l1_biases_.size(); ++i)
            if (l1_biases_[i] == 0.0f) l1_biases_[i] = 64.0f * 16.0f;   // start in the linear range
        for (size_t i = 0; i < l2_weights_.size(); ++i)
            if (l2_weights_[i] == 0.0f) l2_weights_[i] = dense_noise(rng);
        for (size_t i = 0; i < l2_biases_.size(); ++i)
            if (l2_biases_[i] == 0.0f) l2_biases_[i] = 64.0f * 16.0f;
        for (size_t i = 0; i < out_weights_.size(); ++i)
            if (out_weights_[i] == 0.0f) out_weights_[i] = out_noise(rng);
    }

    reset_optimizer();
}

void NNUETrainer::enable_threats() {
    using namespace NNUE;
    if (threats_) return;
    threats_ = true;
    ft_weights_.resize(n_inputs() * ft_, 0.0f);
    psqt_weights_.resize(n_inputs() * PSQT_BUCKETS, 0.0f);
    reset_optimizer();
}

// Lets the threat rows reach only the first n neurons (0 = all). The other columns are set to 0 and never trained, so
// the engine updates only that part of each row in the exported net (Network::threat_cols()).
void NNUETrainer::limit_threat_cols(int n) {
    using namespace NNUE;
    threat_cols_ = (n <= 0 || n >= ft_) ? 0 : n;
    if (!threats_ || !threat_cols_) return;
    for (size_t f = size_t(INPUT_DIM); f < n_inputs(); ++f)
        for (int c = threat_cols_; c < ft_; ++c) ft_weights_[f * size_t(ft_) + size_t(c)] = 0.0f;
}

void NNUETrainer::widen_to(int d, uint32_t seed) {
    using namespace NNUE;
    if (!Network::valid_ft_dim(d) || d <= ft_) return;
    const int old = ft_;
    std::vector<float> ftw(n_inputs() * d), ftb(d), l1w(size_t(nh_) * L1_DIM * 2 * d, 0.0f);
    std::mt19937 rng(seed);
    std::normal_distribution<float> noise(0.0f, 2.0f);
    for (size_t f = 0; f < n_inputs(); ++f) {
        for (int c = 0; c < old; ++c) ftw[f * d + c] = ft_weights_[f * old + c];
        // the threat rows start at 0
        for (int c = old; c < d; ++c) ftw[f * d + c] = f < size_t(INPUT_DIM) ? noise(rng) : 0.0f;
    }
    for (int c = 0; c < old; ++c) ftb[c] = ft_biases_[c];
    for (int c = old; c < d; ++c) ftb[c] = 32.0f;   // inside the active range of the clipped ReLU
    for (int r = 0; r < nh_ * L1_DIM; ++r)   // the rows of every head
        for (int c = 0; c < old; ++c) {
            l1w[size_t(r) * 2 * d + c]     = l1_weights_[size_t(r) * 2 * old + c];         // half of the side to move
            l1w[size_t(r) * 2 * d + d + c] = l1_weights_[size_t(r) * 2 * old + old + c];   // half of the opponent
        }
    ft_ = d;
    ft_weights_ = std::move(ftw);
    ft_biases_  = std::move(ftb);
    l1_weights_ = std::move(l1w);
    reset_optimizer();
}

void NNUETrainer::init_random(uint32_t seed) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> d_ft(0.0f, 4.0f);
    std::normal_distribution<float> d_dense(0.0f, 6.0f);
    for (auto& x : ft_weights_)   x = d_ft(rng);
    for (auto& x : ft_biases_)    x = 8.0f;
    for (auto& x : psqt_weights_) x = 0.0f;
    for (auto& x : l1_weights_)   x = d_dense(rng);
    for (auto& x : l1_biases_)    x = 0.0f;
    for (auto& x : l2_weights_)   x = d_dense(rng);
    for (auto& x : l2_biases_)    x = 0.0f;
    for (auto& x : out_weights_)  x = d_dense(rng);
    for (auto& x : out_bias_)     x = 0.0f;
    reset_optimizer();
}

void NNUETrainer::export_to_network(NNUE::Network& net) const {
    using namespace NNUE;
    net.reset_to_dim(ft_);
    // With weights within [-512, 512] and biases within [-4096, 4096] the sum over 31 pieces cannot overflow int16_t
    // in simd::vec_add_i16 (31 * 512 + 4096 = 19968 < 32767).
    for (size_t i = 0; i < net.ft_weights_.size(); ++i)
        net.ft_weights_[i] = static_cast<int16_t>(std::clamp(std::lround(ft_weights_[i]), -512L, 512L));
    for (int i = 0; i < ft_; ++i)
        net.ft_biases_[i] = static_cast<int16_t>(std::clamp(std::lround(ft_biases_[i]), -4096L, 4096L));
    for (size_t i = 0; i < net.psqt_weights_.size(); ++i)
        net.psqt_weights_[i] = static_cast<int32_t>(std::lround(psqt_weights_[i]));
    if (threats_) {   // threat rows have a tighter limit, so that MAX_THREAT_FEATS of them still fit in int16
        net.enable_threats();
        const size_t fo = size_t(INPUT_DIM) * ft_, po = size_t(INPUT_DIM) * PSQT_BUCKETS;
        const long tm = THREAT_WEIGHT_MAX;
        for (size_t i = 0; i < net.threat_weights_.size(); ++i)
            net.threat_weights_[i] = static_cast<int16_t>(std::clamp(std::lround(ft_weights_[fo + i]), -tm, tm));
        for (size_t i = 0; i < net.threat_psqt_.size(); ++i)
            net.threat_psqt_[i] = static_cast<int32_t>(std::lround(psqt_weights_[po + i]));
    }

    for (int h = 0; h < nh_; ++h) {
        auto& hd = net.heads_[h];
        const float* l1w = &l1_weights_[size_t(h) * L1_DIM * 2 * ft_];
        const float* l2w = &l2_weights_[size_t(h) * L2_DIM * l2_in_];
        for (int r = 0; r < L1_DIM; ++r) {
            hd.l1_biases_[r] = static_cast<int32_t>(std::lround(l1_biases_[size_t(h) * L1_DIM + r]));
            for (int c = 0; c < 2 * ft_; ++c)
                hd.l1_weights_[r][c] = static_cast<int8_t>(std::clamp(
                    std::lround(l1w[size_t(r) * 2 * ft_ + c]), -127L, 127L));
        }
        for (int r = 0; r < L2_DIM; ++r) {
            hd.l2_biases_[r] = static_cast<int32_t>(std::lround(l2_biases_[size_t(h) * L2_DIM + r]));
            for (int c = 0; c < l2_in_; ++c)
                (c < L1_DIM ? hd.l2_weights_[r][c] : hd.sq_weights_[r][c - L1_DIM]) = static_cast<int8_t>(std::clamp(
                    std::lround(l2w[size_t(r) * l2_in_ + c]), -127L, 127L));
        }
        for (int i = 0; i < L2_DIM; ++i)
            hd.out_weights_[i] = static_cast<int8_t>(std::clamp(std::lround(out_weights_[size_t(h) * L2_DIM + i]), -127L, 127L));
        hd.out_bias_ = static_cast<int32_t>(std::lround(out_bias_[size_t(h)]));
    }
    net.squares_ = has_squares();
    if (nh_ > 1) net.buckets_ = true;
    else net.copy_head0_to_all();
    net.external_loaded_ = true;
    net.prepare_sparse();
}

bool NNUETrainer::extract_features(const Position& pos, SparseSample& out, bool threats) {
    Square wk = pos.king_square(WHITE);
    Square bk = pos.king_square(BLACK);
    if (wk == SQ_NONE || bk == SQ_NONE) return false;

    out.white_cnt = 0;
    out.black_cnt = 0;
    out.stm = (pos.side_to_move() == WHITE) ? 0 : 1;
    out.psqt_bucket = static_cast<uint8_t>(std::clamp((pos.piece_count() - 1) / 4, 0, NNUE::PSQT_BUCKETS - 1));

    Bitboard occ = pos.pieces();
    while (occ) {
        Square s = Bitboards::pop_lsb(occ);
        Piece pc = pos.piece_on(s);
        int wi = NNUE::Network::make_index(WHITE, wk, s, pc);
        if (wi >= 0 && out.white_cnt < 32)
            out.white_feats[out.white_cnt++] = static_cast<uint16_t>(wi);
        int bi = NNUE::Network::make_index(BLACK, bk, s, pc);
        if (bi >= 0 && out.black_cnt < 32)
            out.black_feats[out.black_cnt++] = static_cast<uint16_t>(bi);
    }
    if (threats) add_threat_features(pos.board(), pos.pieces(), wk, bk, out);
    return true;
}

// Fills the clipped outputs and the squares from the sums (see L1_OUT). In quantization-aware training the squares are
// rounded down as in the engine.
void NNUETrainer::layer2_inputs(float* l1_out) const {
    using namespace NNUE;
    for (int r = 0; r < L1_DIM; ++r) {
        const float t = l1_out[2 * L1_DIM + r];
        const float sq = t * t / 128.0f;
        l1_out[r] = std::max(t, 0.0f);
        l1_out[L1_DIM + r] = qat_ ? std::floor(sq) : sq;
    }
}

float NNUETrainer::forward_sample(const SparseSample& s,
                                  float acc_stm[NNUE::MAX_FT_DIM],
                                  float acc_opp[NNUE::MAX_FT_DIM],
                                  float ft_out[2 * NNUE::MAX_FT_DIM],
                                  float l1_out[L1_OUT],
                                  float l2_out[NNUE::L2_DIM]) const {
    using namespace NNUE;
    if (qat_) return forward_sample_q(s, ft_out, l1_out, l2_out);
    const uint16_t* stm_feats = (s.stm == 0) ? s.white_feats : s.black_feats;
    const int  stm_cnt   = (s.stm == 0) ? s.white_cnt   : s.black_cnt;
    const uint16_t* opp_feats = (s.stm == 0) ? s.black_feats : s.white_feats;
    const int  opp_cnt   = (s.stm == 0) ? s.black_cnt   : s.white_cnt;

    for (int i = 0; i < ft_; ++i) {
        acc_stm[i] = ft_biases_[i];
        acc_opp[i] = ft_biases_[i];
    }

    float psqt_stm = 0.0f;
    for (int f = 0; f < stm_cnt; ++f) {
        int idx = stm_feats[f];
        const float* row = &ft_weights_[size_t(idx) * ft_];
        const int w = row_width(idx);
        for (int i = 0; i < w; ++i) acc_stm[i] += row[i];
        psqt_stm += psqt_weights_[size_t(idx) * PSQT_BUCKETS + s.psqt_bucket];
    }

    float psqt_opp = 0.0f;
    for (int f = 0; f < opp_cnt; ++f) {
        int idx = opp_feats[f];
        const float* row = &ft_weights_[size_t(idx) * ft_];
        const int w = row_width(idx);
        for (int i = 0; i < w; ++i) acc_opp[i] += row[i];
        psqt_opp += psqt_weights_[size_t(idx) * PSQT_BUCKETS + s.psqt_bucket];
    }

    for (int i = 0; i < ft_; ++i) {
        ft_out[i]          = std::clamp(acc_stm[i], 0.0f, 127.0f);
        ft_out[ft_ + i] = std::clamp(acc_opp[i], 0.0f, 127.0f);
    }

    const size_t h = size_t(head_of(s));
    for (int r = 0; r < L1_DIM; ++r) {
        const float* wrow = &l1_weights_[(h * L1_DIM + size_t(r)) * 2 * ft_];
        float sum = l1_biases_[h * L1_DIM + size_t(r)];
        for (int c = 0; c < 2 * ft_; ++c) sum += wrow[c] * ft_out[c];
        l1_out[2 * L1_DIM + r] = std::clamp(sum / 64.0f, -127.0f, 127.0f);
    }
    layer2_inputs(l1_out);

    for (int r = 0; r < L2_DIM; ++r) {
        const float* wrow = &l2_weights_[(h * L2_DIM + size_t(r)) * l2_in_];
        float sum = l2_biases_[h * L2_DIM + size_t(r)];
        for (int c = 0; c < l2_in_; ++c) sum += wrow[c] * l1_out[c];
        l2_out[r] = std::clamp(sum / 64.0f, 0.0f, 127.0f);
    }

    float pos_sum = out_bias_[h];
    for (int i = 0; i < L2_DIM; ++i) pos_sum += out_weights_[h * L2_DIM + size_t(i)] * l2_out[i];
    float positional = pos_sum / 16.0f;
    float psqt = (psqt_stm - psqt_opp) / 32.0f;
    return psqt + positional + 12.0f;
}

namespace {
// Rounds a weight the way export_to_network does: lround, then clamp
inline float qround(float w, float lim) { return std::clamp(std::round(w), -lim, lim); }
}

void NNUETrainer::quantize_row(int idx) {
    const float lim = idx < NNUE::INPUT_DIM ? 512.0f : float(NNUE::THREAT_WEIGHT_MAX);
    const float* w = &ft_weights_[size_t(idx) * ft_];
    int16_t* q = &q_ft_w_[size_t(idx) * ft_];
    for (int i = 0; i < ft_; ++i) q[i] = int16_t(qround(w[i], lim));
}

void NNUETrainer::set_qat(bool on) {
    qat_ = on;
    if (!on) return;
    refresh_quantized();
    q_ft_w_.resize(ft_weights_.size());
    for (size_t idx = 0; idx < n_inputs(); ++idx) quantize_row(int(idx));
}

void NNUETrainer::refresh_quantized() {
    using namespace NNUE;
    auto q = [](const std::vector<float>& src, std::vector<float>& dst, float lim) {
        dst.resize(src.size());
        for (size_t i = 0; i < src.size(); ++i) dst[i] = qround(src[i], lim);
    };
    q_ft_b_.resize(ft_biases_.size());
    for (size_t i = 0; i < ft_biases_.size(); ++i) q_ft_b_[i] = int16_t(qround(ft_biases_[i], 4096.0f));
    q(l1_weights_, q_l1_w_, 127.0f);
    q(l1_biases_, q_l1_b_, 2147483647.0f);
    q(l2_weights_, q_l2_w_, 127.0f);
    q(l2_biases_, q_l2_b_, 2147483647.0f);
    q(out_weights_, q_out_w_, 127.0f);
    q(out_bias_, q_out_b_, 2147483647.0f);
}

// Computes exactly what NNUE::Network::evaluate() computes for the exported net: integer weights, clipped ReLU on the
// accumulators, >> 6 (floor) after L1 and L2, and integer division towards zero for the output (/ 16) and the PSQT (/
// 32). All sums stay below 2^24, so floats hold them exactly. The activations are returned for the backward pass,
// which treats the rounding as identity (straight-through) and updates the float weights.
float NNUETrainer::forward_sample_q(const SparseSample& s,
                                    float ft_out[2 * NNUE::MAX_FT_DIM],
                                    float l1_out[L1_OUT],
                                    float l2_out[NNUE::L2_DIM]) const {
    using namespace NNUE;
    const uint16_t* stm_feats = (s.stm == 0) ? s.white_feats : s.black_feats;
    const int  stm_cnt   = (s.stm == 0) ? s.white_cnt   : s.black_cnt;
    const uint16_t* opp_feats = (s.stm == 0) ? s.black_feats : s.white_feats;
    const int  opp_cnt   = (s.stm == 0) ? s.black_cnt   : s.white_cnt;

    int16_t acc16[2][MAX_FT_DIM];   // 16 bits are enough, as in the engine
    std::copy_n(q_ft_b_.data(), ft_, acc16[0]);
    std::copy_n(q_ft_b_.data(), ft_, acc16[1]);
    int64_t psqt_side[2] = {0, 0};
    for (int side = 0; side < 2; ++side) {
        const uint16_t* feats = side == 0 ? stm_feats : opp_feats;
        const int cnt = side == 0 ? stm_cnt : opp_cnt;
        int16_t* acc = acc16[side];
        for (int f = 0; f < cnt; ++f) {
            const int idx = feats[f];
            const int16_t* row = &q_ft_w_[size_t(idx) * ft_];
            const int w = row_width(idx);
            for (int i = 0; i < w; ++i) acc[i] = int16_t(acc[i] + row[i]);
            psqt_side[side] += std::lround(psqt_weights_[size_t(idx) * PSQT_BUCKETS + s.psqt_bucket]);
        }
    }
    for (int i = 0; i < ft_; ++i) {
        ft_out[i]       = std::clamp<int16_t>(acc16[0][i], 0, 127);
        ft_out[ft_ + i] = std::clamp<int16_t>(acc16[1][i], 0, 127);
    }

    const size_t h = size_t(head_of(s));
    for (int r = 0; r < L1_DIM; ++r) {
        const float* wrow = &q_l1_w_[(h * L1_DIM + size_t(r)) * 2 * ft_];
        float sum = q_l1_b_[h * L1_DIM + size_t(r)];
        for (int c = 0; c < 2 * ft_; ++c) sum += wrow[c] * ft_out[c];
        l1_out[2 * L1_DIM + r] = std::clamp(std::floor(sum / 64.0f), -127.0f, 127.0f);
    }
    layer2_inputs(l1_out);
    for (int r = 0; r < L2_DIM; ++r) {
        const float* wrow = &q_l2_w_[(h * L2_DIM + size_t(r)) * l2_in_];
        float sum = q_l2_b_[h * L2_DIM + size_t(r)];
        for (int c = 0; c < l2_in_; ++c) sum += wrow[c] * l1_out[c];
        l2_out[r] = std::clamp(std::floor(sum / 64.0f), 0.0f, 127.0f);
    }
    float pos_sum = q_out_b_[h];
    for (int i = 0; i < L2_DIM; ++i) pos_sum += q_out_w_[h * L2_DIM + size_t(i)] * l2_out[i];
    const int32_t positional = int32_t(pos_sum) / 16;
    const int32_t psqt = int32_t(psqt_side[0] - psqt_side[1]) / 32;
    return float(psqt + positional + 12);
}

bool NNUETrainer::save_float(const std::string& path) const {
    if (has_squares()) return false;   // the GPU trainer does not know them
    using namespace NNUE;
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    const int32_t hdr[5] = {ft_, threats_ ? 1 : 0, threat_cols_, nh_, int32_t(n_inputs())};
    out.write("RSF1", 4);
    out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
    auto put = [&](const std::vector<float>& v) { out.write(reinterpret_cast<const char*>(v.data()), std::streamsize(v.size() * sizeof(float))); };
    put(ft_weights_); put(ft_biases_); put(psqt_weights_);
    put(l1_weights_); put(l1_biases_); put(l2_weights_); put(l2_biases_); put(out_weights_); put(out_bias_);
    return bool(out);
}

bool NNUETrainer::load_float(const std::string& path) {
    using namespace NNUE;
    std::ifstream in(path, std::ios::binary);
    char magic[4] = {};
    int32_t hdr[5] = {};
    if (!in.read(magic, 4) || std::memcmp(magic, "RSF1", 4) != 0 || !in.read(reinterpret_cast<char*>(hdr), sizeof(hdr)))
        return false;
    const int ft = hdr[0], heads = hdr[3];
    if (!Network::valid_ft_dim(ft) || (heads != 1 && heads != OUT_BUCKETS) || hdr[2] < 0 || hdr[2] > ft) return false;
    const size_t want_inputs = size_t(INPUT_DIM) + (hdr[1] ? size_t(THREAT_DIM) : 0);
    if (size_t(hdr[4]) != want_inputs) return false;
    threats_ = hdr[1] != 0;
    threat_cols_ = hdr[2];
    nh_ = heads;
    l2_in_ = NNUE::L1_DIM;
    set_ft_dim(ft);   // allocates all arrays, including the optimizer state, for ft_, threats_ and nh_
    auto get = [&](std::vector<float>& v) { in.read(reinterpret_cast<char*>(v.data()), std::streamsize(v.size() * sizeof(float))); };
    get(ft_weights_); get(ft_biases_); get(psqt_weights_);
    get(l1_weights_); get(l1_biases_); get(l2_weights_); get(l2_biases_); get(out_weights_); get(out_bias_);
    if (!in) return false;
    for (const auto* v : {&ft_weights_, &ft_biases_, &psqt_weights_, &l1_weights_, &l1_biases_, &l2_weights_,
                          &l2_biases_, &out_weights_, &out_bias_})
        for (float x : *v) if (!std::isfinite(x)) return false;
    set_qat(qat_);
    return true;
}

float NNUETrainer::forward_packed(const PackedSample& p) const {
    using namespace NNUE;
    SparseSample s;
    unpack_features(p, s, threats_);
    alignas(64) float acc_stm[MAX_FT_DIM], acc_opp[MAX_FT_DIM];
    alignas(64) float ft_out[2 * MAX_FT_DIM], l1_out[L1_OUT], l2_out[L2_DIM];
    return forward_sample(s, acc_stm, acc_opp, ft_out, l1_out, l2_out);
}

float NNUETrainer::forward_float(const Position& pos) const {
    SparseSample s;
    if (!extract_features(pos, s, threats_)) return 0.0f;
    float acc_stm[NNUE::MAX_FT_DIM], acc_opp[NNUE::MAX_FT_DIM];
    float ft_out[2 * NNUE::MAX_FT_DIM], l1_out[L1_OUT], l2_out[NNUE::L2_DIM];
    return forward_sample(s, acc_stm, acc_opp, ft_out, l1_out, l2_out);
}

// ---------------------------------------------------------------- packed samples

bool pack_sample(const Position& pos, const TrainingSampleCompact& raw,
                 const NNUETrainConfig& cfg, PackedSample& out) {
    if (pos.king_square(WHITE) == SQ_NONE || pos.king_square(BLACK) == SQ_NONE) return false;
    Bitboard occ = pos.pieces();
    if (Bitboards::popcount(occ) > 32) return false;

    out = PackedSample{};
    out.occupied = occ;
    int i = 0;
    while (occ) {
        Square s = Bitboards::pop_lsb(occ);
        const uint8_t code = static_cast<uint8_t>(pos.piece_on(s)) & 15u;
        out.pieces[i >> 1] |= static_cast<uint8_t>(code << ((i & 1) * 4));
        ++i;
    }
    out.stm = (pos.side_to_move() == WHITE) ? 0 : 1;
    if (raw.has_eval) {
        float eval_wdl = sigmoid(float(raw.eval_cp) / cfg.wdl_scale);
        out.target = cfg.eval_lambda * eval_wdl + (1.0f - cfg.eval_lambda) * raw.result_stm;
    } else {
        out.target = raw.result_stm;
    }
    return true;
}

// The same features, in the same order, as extract_features() on the original position
void NNUETrainer::unpack_features(const PackedSample& p, SparseSample& out, bool threats) {
    Square sq[32];
    Piece  pc[32];
    int n = 0;
    Square wk = SQ_NONE, bk = SQ_NONE;
    Bitboard occ = p.occupied;
    while (occ && n < 32) {
        Square s = Bitboards::pop_lsb(occ);
        Piece  q = Piece((p.pieces[n >> 1] >> ((n & 1) * 4)) & 15);
        if (q == W_KING && wk == SQ_NONE) wk = s;
        if (q == B_KING && bk == SQ_NONE) bk = s;
        sq[n] = s;
        pc[n] = q;
        ++n;
    }

    out.white_cnt = 0;
    out.black_cnt = 0;
    out.stm = p.stm;
    out.psqt_bucket = static_cast<uint8_t>(std::clamp((n - 1) / 4, 0, NNUE::PSQT_BUCKETS - 1));
    out.target_wdl = p.target;
    for (int i = 0; i < n; ++i) {
        int wi = NNUE::Network::make_index(WHITE, wk, sq[i], pc[i]);
        if (wi >= 0 && out.white_cnt < 32)
            out.white_feats[out.white_cnt++] = static_cast<uint16_t>(wi);
        int bi = NNUE::Network::make_index(BLACK, bk, sq[i], pc[i]);
        if (bi >= 0 && out.black_cnt < 32)
            out.black_feats[out.black_cnt++] = static_cast<uint16_t>(bi);
    }
    if (threats) {
        Piece board[SQUARE_NB];
        for (int i = 0; i < SQUARE_NB; ++i) board[i] = NO_PIECE;
        for (int i = 0; i < n; ++i) board[sq[i]] = pc[i];
        add_threat_features(board, p.occupied, wk, bk, out);
    }
}

namespace {

int resolve_threads(int requested) {
    if (requested > 0) return std::min(requested, 64);
    unsigned hw = std::thread::hardware_concurrency();
    return std::clamp(int(hw / 2), 1, 64);
}

// Worker threads that live as long as the training, so a batch costs two wake-ups instead of new threads. run(f)
// calls f(t) for t = 0..size()-1, with t = 0 on the calling thread, and waits for all of them.
class WorkerPool {
public:
    explicit WorkerPool(int n) : n_(std::max(1, n)) {
        for (int t = 1; t < n_; ++t) workers_.emplace_back([this, t] { loop(t); });
    }
    ~WorkerPool() {
        {
            std::lock_guard<std::mutex> lk(m_);
            stop_ = true;
            ++gen_;
        }
        cv_.notify_all();
        for (auto& w : workers_) w.join();
    }
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    int size() const { return n_; }

    void run(const std::function<void(int)>& f) {
        if (n_ == 1) { f(0); return; }
        {
            std::lock_guard<std::mutex> lk(m_);
            job_ = &f;
            pending_ = n_ - 1;
            ++gen_;
        }
        cv_.notify_all();
        f(0);
        std::unique_lock<std::mutex> lk(m_);
        done_cv_.wait(lk, [&] { return pending_ == 0; });
        job_ = nullptr;
    }

private:
    void loop(int t) {
        uint64_t seen = 0;
        for (;;) {
            const std::function<void(int)>* job = nullptr;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [&] { return gen_ != seen; });
                seen = gen_;
                if (stop_) return;
                job = job_;
            }
            (*job)(t);
            {
                std::lock_guard<std::mutex> lk(m_);
                if (--pending_ == 0) done_cv_.notify_one();
            }
        }
    }

    int n_;
    std::vector<std::thread> workers_;
    std::mutex m_;
    std::condition_variable cv_, done_cv_;
    const std::function<void(int)>* job_ = nullptr;
    int pending_ = 0;
    uint64_t gen_ = 0;
    bool stop_ = false;
};

// Adam over n weights. With SPARSE a weight without a gradient in this batch keeps its value and its state.
template <bool SPARSE = false>
void adam_row(float* __restrict w, const float* __restrict g, float* __restrict m, float* __restrict v, size_t n,
              float lr, float decay, float bc1, float bc2, float clamp_lo, float clamp_hi) {
    constexpr float b1 = 0.9f, b2 = 0.999f, eps = 1e-8f;
    for (size_t i = 0; i < n; ++i) {
        const float nm = b1 * m[i] + (1.0f - b1) * g[i];
        const float nv = b2 * v[i] + (1.0f - b2) * g[i] * g[i];
        float nw = w[i] * (1.0f - decay) - lr * (nm / bc1) / (std::sqrt(nv / bc2) + eps);
        nw = nw < clamp_lo ? clamp_lo : nw;
        nw = nw > clamp_hi ? clamp_hi : nw;
        const bool skip = SPARSE && g[i] == 0.0f;
        m[i] = skip ? m[i] : nm;
        v[i] = skip ? v[i] : nv;
        w[i] = skip ? w[i] : nw;
    }
}

// Adam over w[lo, hi). The gradient is the sum of the buffers of all threads, added in thread order.
void adam_range(float* w, const std::vector<const float*>& grads, float* m, float* v,
                size_t lo, size_t hi, float lr, float wd, float bc1, float bc2,
                float clamp_lo, float clamp_hi) {
    constexpr size_t BLOCK = 256;   // the gradient of a block is added up first, so that both loops are vectorized
    float g[BLOCK];
    for (size_t at = lo; at < hi; at += BLOCK) {
        const size_t n = std::min(BLOCK, hi - at);
        std::copy_n(grads[0] + at, n, g);
        for (size_t t = 1; t < grads.size(); ++t) {
            const float* gt = grads[t] + at;
            for (size_t i = 0; i < n; ++i) g[i] += gt[i];
        }
        adam_row(w + at, g, m + at, v + at, n, lr, lr * wd, bc1, bc2, clamp_lo, clamp_hi);
    }
}

} // anonymous namespace

int nnue_thread_count(int requested) { return resolve_threads(requested); }

float NNUETrainer::evaluate_packed_loss(const PackedSample* data, size_t n, float wdl_scale,
                                        int threads) const {
    if (n == 0) return 0.0f;
    const int T = std::max(1, std::min<int>(threads, int(std::max<size_t>(1, n / 1024))));
    std::vector<double> part(T, 0.0);
    auto work = [&](int t) {
        size_t lo = n * size_t(t) / size_t(T), hi = n * size_t(t + 1) / size_t(T);
        float acc_stm[NNUE::MAX_FT_DIM], acc_opp[NNUE::MAX_FT_DIM];
        float ft_out[2 * NNUE::MAX_FT_DIM], l1_out[L1_OUT], l2_out[NNUE::L2_DIM];
        SparseSample s;
        double total = 0.0;
        for (size_t i = lo; i < hi; ++i) {
            unpack_features(data[i], s, threats_);
            float cp = forward_sample(s, acc_stm, acc_opp, ft_out, l1_out, l2_out);
            float p  = sigmoid(cp / wdl_scale);
            float d  = p - s.target_wdl;
            total += double(d) * double(d);
        }
        part[t] = total;
    };
    if (T == 1) {
        work(0);
    } else {
        std::vector<std::thread> th;
        for (int t = 1; t < T; ++t) th.emplace_back(work, t);
        work(0);
        for (auto& x : th) x.join();
    }
    double total = 0.0;
    for (double x : part) total += x;
    return static_cast<float>(total / double(n));
}

NNUETrainSummary NNUETrainer::train(const std::vector<TrainingSampleCompact>& samples,
                                    const NNUETrainConfig& cfg,
                                    bool verbose) {
    // the input is const, so it must not be released
    NNUETrainConfig c = cfg;
    c.release_samples = false;
    return train(const_cast<std::vector<TrainingSampleCompact>&>(samples), c, verbose);
}

NNUETrainSummary NNUETrainer::train(std::vector<TrainingSampleCompact>& samples,
                                    const NNUETrainConfig& cfg,
                                    bool verbose) {
    std::vector<PackedSample> packed;
    packed.reserve(samples.size());
    Position pos;
    PackedSample ps;
    for (auto& raw : samples) {
        const bool ok = pos.set_fen(raw.fen);
        if (cfg.release_samples) std::string().swap(raw.fen);
        if (ok && pack_sample(pos, raw, cfg, ps)) packed.push_back(ps);
    }
    if (cfg.release_samples) {
        samples.clear();
        samples.shrink_to_fit();
    }
    return train_packed(packed, cfg, verbose);
}

NNUETrainSummary NNUETrainer::train_packed(std::vector<PackedSample>& data,
                                           const NNUETrainConfig& cfg,
                                           bool verbose) {
    using namespace NNUE;
    NNUETrainSummary summary;
    if (data.empty()) return summary;

    // 1. Split into training and validation data, and shuffle only the training part. Samples arrive in game order,
    //    and neighbouring positions of a game are nearly identical. A random split would put them on both sides and
    //    make val_loss look far too good, so the validation set is the end of the data, which comes from other games.
    std::mt19937 rng(cfg.seed);
    //    Two million positions are enough to compare epochs.
    const size_t val_count = (data.size() >= 20 && cfg.val_split > 0.0f)
                           ? std::clamp<size_t>(static_cast<size_t>(data.size() * cfg.val_split), 1, 2000000)
                           : 0;
    const size_t train_count = data.size() - val_count;
    std::shuffle(data.begin(), data.begin() + train_count, rng);
    const PackedSample* train_set = data.data();
    const PackedSample* val_set   = data.data() + train_count;

    const int T = resolve_threads(cfg.threads);
    summary.train_samples = train_count;
    summary.val_samples   = val_count;
    if (verbose && val_count > 0) {   // how far the exported integer net is from the float net before training
        set_qat(false);
        const float lf = evaluate_packed_loss(val_set, val_count, cfg.wdl_scale, T);
        set_qat(true);
        const float lq = evaluate_packed_loss(val_set, val_count, cfg.wdl_scale, T);
        std::cout << "info string NNUE val_loss float net=" << lf << " integer (engine) net=" << lq
                  << (cfg.qat ? "  [quantization-aware training on]" : "  [quantization-aware training off]") << std::endl;
    }
    set_qat(cfg.qat);
    summary.initial_train_loss = evaluate_packed_loss(train_set, train_count, cfg.wdl_scale, T);
    summary.initial_val_loss   = val_count == 0 ? summary.initial_train_loss
                                                : evaluate_packed_loss(val_set, val_count, cfg.wdl_scale, T);

    if (verbose) {
        std::cout << "info string NNUE Training start: train=" << train_count
                  << " val=" << val_count
                  << " threads=" << T
                  << " data_mb=" << (data.size() * sizeof(PackedSample)) / (1024 * 1024)
                  << " init_train_loss=" << summary.initial_train_loss
                  << " init_val_loss=" << summary.initial_val_loss << std::endl;
    }

    const int batch_sz = std::max(1, cfg.batch_size);
    WorkerPool pool(T);

    // Gradients of the dense layers, one set per thread. Phase A writes them and phase C adds them up.
    struct ThreadGrads {
        std::vector<float> ft_b, l1_w, l1_b, l2_w, l2_b, out_w, out_b;
        double loss  = 0.0;
        std::vector<int> touched;   // features of this thread that occurred in the batch
        std::vector<float> rows;    // the gradients of their feature transformer rows, in the order of `touched`
    };
    std::vector<ThreadGrads> tg(T);
    for (auto& g : tg) {
        g.ft_b.assign(ft_, 0.0f);
        g.l1_w.assign(l1_weights_.size(), 0.0f);
        g.l1_b.assign(l1_biases_.size(), 0.0f);
        g.l2_w.assign(l2_weights_.size(), 0.0f);
        g.l2_b.assign(l2_biases_.size(), 0.0f);
        g.out_w.assign(out_weights_.size(), 0.0f);
        g.out_b.assign(out_bias_.size(), 0.0f);
        g.touched.reserve(4096);
    }
    auto ptrs = [&](std::vector<float> ThreadGrads::*member) {
        std::vector<const float*> v;
        for (auto& g : tg) v.push_back((g.*member).data());
        return v;
    };
    const auto g_ft_b = ptrs(&ThreadGrads::ft_b), g_l1_w = ptrs(&ThreadGrads::l1_w),
               g_l1_b = ptrs(&ThreadGrads::l1_b), g_l2_w = ptrs(&ThreadGrads::l2_w),
               g_l2_b = ptrs(&ThreadGrads::l2_b), g_out_w = ptrs(&ThreadGrads::out_w),
               g_out_b = ptrs(&ThreadGrads::out_b);

    // per-sample results of phase A that the feature transformer needs in phase C
    std::vector<SparseSample> batch_feats(batch_sz);
    std::vector<float> batch_gacc(size_t(batch_sz) * 2 * ft_);   // [side to move | opponent] per sample
    std::vector<float> batch_gpsqt(batch_sz);

    // Gradients of the feature transformer and PSQT rows. Row idx belongs to thread idx % T, so no two threads touch
    // the same row.
    std::vector<float> grad_psqt_w(psqt_weights_.size(), 0.0f);
    std::vector<int32_t> feat_slot(n_inputs(), -1);   // place of the row in ThreadGrads::rows, -1 = not in this batch

    std::vector<uint32_t> order(train_count);   // 32 bits: the positions would need 128 GB to pass that
    std::iota(order.begin(), order.end(), 0);

    // Early stopping: keep the weights of the epoch with the lowest validation loss.
    struct Snapshot {
        std::vector<float> ft_w, ft_b, psqt_w, l1_w, l1_b, l2_w, l2_b, out_w, out_b;
    } best;
    auto take_snapshot = [&]() {
        best.ft_w = ft_weights_; best.ft_b = ft_biases_; best.psqt_w = psqt_weights_;
        best.l1_w = l1_weights_; best.l1_b = l1_biases_; best.l2_w = l2_weights_;
        best.l2_b = l2_biases_;  best.out_w = out_weights_; best.out_b = out_bias_;
    };
    float best_val = summary.initial_val_loss;
    int   best_epoch = 0;
    take_snapshot();

    size_t batch_start = 0, batch_B = 0;
    float  batch_bc1 = 1.0f, batch_bc2 = 1.0f;
    float  batch_lr = cfg.learning_rate;
    float  wdl_scale = cfg.wdl_scale;

    // Phase A: forward and backward pass through the dense layers, one slice of the batch per thread
    const std::function<void(int)> phase_a = [&](int t) {
        ThreadGrads& g = tg[t];
        std::fill(g.ft_b.begin(), g.ft_b.end(), 0.0f);
        std::fill(g.l1_w.begin(), g.l1_w.end(), 0.0f);
        std::fill(g.l1_b.begin(), g.l1_b.end(), 0.0f);
        std::fill(g.l2_w.begin(), g.l2_w.end(), 0.0f);
        std::fill(g.l2_b.begin(), g.l2_b.end(), 0.0f);
        std::fill(g.out_w.begin(), g.out_w.end(), 0.0f);
        std::fill(g.out_b.begin(), g.out_b.end(), 0.0f);

        float acc_stm[MAX_FT_DIM], acc_opp[MAX_FT_DIM];
        float ft_out[2 * MAX_FT_DIM], l1_out[L1_OUT], l2_out[L2_DIM];
        float g_l2_out[L2_DIM], g_l1_out[2 * L1_DIM], g_ft_out[2 * MAX_FT_DIM];
        const float inv_B = 1.0f / float(batch_B);
        double loss = 0.0;

        const size_t lo = batch_B * size_t(t) / size_t(T), hi = batch_B * size_t(t + 1) / size_t(T);
        for (size_t bi = lo; bi < hi; ++bi) {
            SparseSample& s = batch_feats[bi];
            unpack_features(train_set[order[batch_start + bi]], s, threats_);
            float cp = forward_sample(s, acc_stm, acc_opp, ft_out, l1_out, l2_out);
            float p  = sigmoid(cp / wdl_scale);
            float diff = p - s.target_wdl;
            loss += double(diff) * double(diff);

            // dL / d(cp) = (2/B) * (p - t) * p * (1 - p) / K
            float g_cp = (2.0f * inv_B) * diff * p * (1.0f - p) / wdl_scale;

            // output layer
            const size_t h = size_t(head_of(s));
            const float* ow = &out_weights_[h * L2_DIM];
            float* gow = &g.out_w[h * L2_DIM];
            float g_out = g_cp / 16.0f;
            g.out_b[h] += g_out;
            for (int i = 0; i < L2_DIM; ++i) {
                gow[i] += g_out * l2_out[i];
                g_l2_out[i] = g_out * ow[i];
            }

            // layer 2
            std::fill(g_l1_out, g_l1_out + 2 * L1_DIM, 0.0f);
            for (int r = 0; r < L2_DIM; ++r) {
                if (l2_out[r] <= 0.0f || l2_out[r] >= 127.0f) continue;
                float g_pre = g_l2_out[r] / 64.0f;
                g.l2_b[h * L2_DIM + size_t(r)] += g_pre;
                float* gw = &g.l2_w[(h * L2_DIM + size_t(r)) * l2_in_];
                const float* w = &l2_weights_[(h * L2_DIM + size_t(r)) * l2_in_];
                for (int c = 0; c < l2_in_; ++c) {
                    gw[c]       += g_pre * l1_out[c];
                    g_l1_out[c] += g_pre * w[c];
                }
            }

            // layer 1
            std::fill(g_ft_out, g_ft_out + 2 * ft_, 0.0f);
            for (int r = 0; r < L1_DIM; ++r) {
                const float t = l1_out[2 * L1_DIM + r];
                if (t <= -127.0f || t >= 127.0f || (t <= 0.0f && !has_squares())) continue;
                const float g_pre = ((t > 0.0f ? g_l1_out[r] : 0.0f) + g_l1_out[L1_DIM + r] * t / 64.0f) / 64.0f;
                g.l1_b[h * L1_DIM + size_t(r)] += g_pre;
                float* gw = &g.l1_w[(h * L1_DIM + size_t(r)) * 2 * ft_];
                const float* w = &l1_weights_[(h * L1_DIM + size_t(r)) * 2 * ft_];
                for (int c = 0; c < 2 * ft_; ++c) {
                    gw[c]       += g_pre * ft_out[c];
                    g_ft_out[c] += g_pre * w[c];
                }
            }

            // gradient at the output of the feature transformer, applied to the rows in phase C
            float* g_acc = &batch_gacc[bi * 2 * ft_];
            for (int i = 0; i < ft_; ++i) {
                float gs = (ft_out[i] > 0.0f && ft_out[i] < 127.0f) ? g_ft_out[i] : 0.0f;
                float go = (ft_out[ft_ + i] > 0.0f && ft_out[ft_ + i] < 127.0f) ? g_ft_out[ft_ + i] : 0.0f;
                g_acc[i]          = gs;
                g_acc[ft_ + i] = go;
                g.ft_b[i] += gs + go;
            }
            batch_gpsqt[bi] = g_cp / 32.0f;
        }
        g.loss += loss;
    };

    // Phase C: the optimizer step. The dense parameters are split into T slices and the feature rows by owner (idx %
    // T), so exactly one thread writes each value.
    const std::function<void(int)> phase_c = [&](int t) {
        const float lr = batch_lr, wd = cfg.weight_decay;
        auto slice = [&](size_t len, size_t& lo, size_t& hi) {
            lo = len * size_t(t) / size_t(T);
            hi = len * size_t(t + 1) / size_t(T);
        };
        size_t lo, hi;
        slice(ft_biases_.size(), lo, hi);
        if (!cfg.freeze_ft) adam_range(ft_biases_.data(), g_ft_b, ft_b_m_.data(), ft_b_v_.data(), lo, hi, lr, 0.0f, batch_bc1, batch_bc2, -4096.0f, 4096.0f);
        slice(l1_weights_.size(), lo, hi);
        adam_range(l1_weights_.data(), g_l1_w, l1_w_m_.data(), l1_w_v_.data(), lo, hi, lr, wd, batch_bc1, batch_bc2, -127.0f, 127.0f);
        slice(l1_biases_.size(), lo, hi);
        adam_range(l1_biases_.data(), g_l1_b, l1_b_m_.data(), l1_b_v_.data(), lo, hi, lr, 0.0f, batch_bc1, batch_bc2, -32000.0f, 32000.0f);
        slice(l2_weights_.size(), lo, hi);
        adam_range(l2_weights_.data(), g_l2_w, l2_w_m_.data(), l2_w_v_.data(), lo, hi, lr, wd, batch_bc1, batch_bc2, -127.0f, 127.0f);
        slice(l2_biases_.size(), lo, hi);
        adam_range(l2_biases_.data(), g_l2_b, l2_b_m_.data(), l2_b_v_.data(), lo, hi, lr, 0.0f, batch_bc1, batch_bc2, -32000.0f, 32000.0f);
        slice(out_weights_.size(), lo, hi);
        adam_range(out_weights_.data(), g_out_w, out_w_m_.data(), out_w_v_.data(), lo, hi, lr, wd, batch_bc1, batch_bc2, -127.0f, 127.0f);
        slice(out_bias_.size(), lo, hi);
        adam_range(out_bias_.data(), g_out_b, out_b_m_.data(), out_b_v_.data(), lo, hi, lr, 0.0f, batch_bc1, batch_bc2, -32000.0f, 32000.0f);
        if (cfg.freeze_ft) return;   // only the heads are trained

        // add up the gradients of the rows that this thread owns, in sample order
        std::vector<int>& touched = tg[t].touched;
        std::vector<float>& rows = tg[t].rows;
        touched.clear();
        auto grad_row = [&](int idx) {
            int32_t& slot = feat_slot[idx];
            if (slot < 0) {
                slot = int32_t(touched.size());
                touched.push_back(idx);
                if (rows.size() < touched.size() * ft_) rows.resize(std::max(rows.size() * 2, touched.size() * ft_));
                std::fill_n(&rows[size_t(slot) * ft_], ft_, 0.0f);
            }
            return &rows[size_t(slot) * ft_];
        };
        const unsigned uT = unsigned(T), ut = unsigned(t);
        for (size_t bi = 0; bi < batch_B; ++bi) {
            const SparseSample& s = batch_feats[bi];
            const uint16_t* stm_feats = (s.stm == 0) ? s.white_feats : s.black_feats;
            const int  stm_cnt   = (s.stm == 0) ? s.white_cnt   : s.black_cnt;
            const uint16_t* opp_feats = (s.stm == 0) ? s.black_feats : s.white_feats;
            const int  opp_cnt   = (s.stm == 0) ? s.black_cnt   : s.white_cnt;
            const float* g_acc_stm = &batch_gacc[bi * 2 * ft_];
            const float* g_acc_opp = g_acc_stm + ft_;
            const float  g_psqt    = batch_gpsqt[bi];

            for (int f = 0; f < stm_cnt; ++f) {
                int idx = stm_feats[f];
                if (unsigned(idx) % uT != ut) continue;
                float* __restrict row = grad_row(idx);
                const int w = row_width(idx);
                for (int i = 0; i < w; ++i) row[i] += g_acc_stm[i];
                grad_psqt_w[size_t(idx) * PSQT_BUCKETS + s.psqt_bucket] += g_psqt;
            }
            for (int f = 0; f < opp_cnt; ++f) {
                int idx = opp_feats[f];
                if (unsigned(idx) % uT != ut) continue;
                float* __restrict row = grad_row(idx);
                const int w = row_width(idx);
                for (int i = 0; i < w; ++i) row[i] += g_acc_opp[i];
                grad_psqt_w[size_t(idx) * PSQT_BUCKETS + s.psqt_bucket] -= g_psqt;
            }
        }

        // AdamW, only for the features that occurred in this batch
        constexpr float b1 = 0.9f, b2 = 0.999f;
        const float psqt_lr = lr * cfg.psqt_lr_scale;
        for (size_t k = 0; k < touched.size(); ++k) {
            const int idx = touched[k];
            feat_slot[idx] = -1;

            // feature transformer row
            ft_step_[idx]++;
            float f_bc1 = 1.0f - std::pow(b1, float(ft_step_[idx]));
            float f_bc2 = 1.0f - std::pow(b2, float(ft_step_[idx]));
            size_t ft_off = size_t(idx) * ft_;
            const float ft_clamp = idx < INPUT_DIM ? 512.0f : float(THREAT_WEIGHT_MAX);
            const int ft_w = row_width(idx);
            adam_row<true>(&ft_weights_[ft_off], &rows[k * ft_], &ft_m_[ft_off], &ft_v_[ft_off], size_t(ft_w),
                           lr, lr * wd, f_bc1, f_bc2, -ft_clamp, ft_clamp);
            if (qat_) quantize_row(idx);

            // PSQT row
            psqt_step_[idx]++;
            float p_bc1 = 1.0f - std::pow(b1, float(psqt_step_[idx]));
            float p_bc2 = 1.0f - std::pow(b2, float(psqt_step_[idx]));
            size_t p_off = size_t(idx) * PSQT_BUCKETS;
            adam_row<true>(&psqt_weights_[p_off], &grad_psqt_w[p_off], &psqt_m_[p_off], &psqt_v_[p_off], PSQT_BUCKETS,
                           psqt_lr, lr * wd, p_bc1, p_bc2, -60000.0f, 60000.0f);
            std::fill_n(&grad_psqt_w[p_off], PSQT_BUCKETS, 0.0f);
        }
    };

    for (int epoch = 1; epoch <= cfg.epochs; ++epoch) {
        const auto t0 = std::chrono::steady_clock::now();
        std::shuffle(order.begin(), order.end(), rng);
        for (auto& g : tg) g.loss = 0.0;

        for (size_t start = 0; start < train_count; start += static_cast<size_t>(batch_sz)) {
            batch_start = start;
            batch_B = std::min(train_count, start + static_cast<size_t>(batch_sz)) - start;
            pool.run(phase_a);

            if (cfg.lr_end > 0.0f) {
                const double done = (double(epoch - 1) + double(start) / double(train_count)) / double(cfg.epochs);
                batch_lr = float(cfg.lr_end + (cfg.learning_rate - cfg.lr_end) * 0.5 * (1.0 + std::cos(std::numbers::pi * done)));
            }
            dense_step_++;
            constexpr float b1 = 0.9f, b2 = 0.999f;
            batch_bc1 = 1.0f - std::pow(b1, float(dense_step_));
            batch_bc2 = 1.0f - std::pow(b2, float(dense_step_));
            pool.run(phase_c);
            if (qat_) refresh_quantized();
        }

        double epoch_loss = 0.0;
        for (auto& g : tg) epoch_loss += g.loss;
        float train_l = static_cast<float>(epoch_loss / double(train_count));
        float val_l   = val_count == 0 ? train_l : evaluate_packed_loss(val_set, val_count, cfg.wdl_scale, T);
        summary.final_train_loss = train_l;
        summary.final_val_loss   = val_l;
        summary.epochs_run       = epoch;

        bool improved = val_l < best_val;
        if (improved) { best_val = val_l; best_epoch = epoch; take_snapshot(); }

        if (verbose) {
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::cout << "info string NNUE Epoch " << epoch << "/" << cfg.epochs
                      << " train_loss=" << train_l
                      << " val_loss=" << val_l << (improved ? " *best" : "")
                      << " time=" << int(secs) << "s" << std::endl;
        }
    }

    // Restore the best weights. If no epoch improved on the starting net, this returns the starting net.
    ft_weights_ = best.ft_w; ft_biases_ = best.ft_b; psqt_weights_ = best.psqt_w;
    l1_weights_ = best.l1_w; l1_biases_ = best.l1_b; l2_weights_ = best.l2_w;
    l2_biases_ = best.l2_b;  out_weights_ = best.out_w; out_bias_ = best.out_b;
    set_qat(qat_);
    summary.final_val_loss = best_val;
    if (verbose) {
        std::cout << "info string NNUE using weights from epoch " << best_epoch
                  << (best_epoch == 0 ? " (no improvement over the starting network)" : "")
                  << " val_loss=" << best_val << std::endl;
    }

    return summary;
}

} // namespace rs::Data

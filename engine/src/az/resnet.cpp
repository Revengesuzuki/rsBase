// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "resnet.hpp"
#include "../core/movegen.hpp"
#include "../eval/eval.hpp"
#include <random>
#include <cmath>
#include <fstream>
#include <algorithm>
#include <numeric>

namespace rs::AZ {

namespace {

constexpr uint32_t RSAZ_MAGIC   = 0x5253415A; // "RSAZ"
constexpr uint32_t RSAZ_VERSION = 2;   // 1 lacked the running statistics of the batch norms

Tensor relu_forward(const Tensor& x) {
    Tensor y = x;
    for (float& v : y.data) v = (v > 0.0f) ? v : 0.0f;
    return y;
}

Tensor relu_backward(const Tensor& dout, const Tensor& x_pre_relu) {
    Tensor dx = dout;
    for (size_t i = 0; i < dx.size(); ++i)
        if (x_pre_relu.data[i] <= 0.0f) dx.data[i] = 0.0f;
    return dx;
}

} // anonymous namespace

// ---------------- Conv2D ----------------

void Conv2D::init(int ic, int oc, int kernel, int padding, uint32_t seed) {
    in_c = ic; out_c = oc; k = kernel; pad = padding;
    size_t w_sz = size_t(oc) * ic * k * k;
    weight.resize(w_sz);
    grad_w.assign(w_sz, 0.0f);
    bias.assign(oc, 0.0f);
    grad_b.assign(oc, 0.0f);

    std::mt19937 rng(seed);
    float std_dev = std::sqrt(2.0f / float(ic * k * k));
    std::normal_distribution<float> dist(0.0f, std_dev);
    for (float& v : weight) v = dist(rng);
}

Tensor Conv2D::forward(const Tensor& x, std::vector<float>* col_cache) const {
    int N = x.n, H = x.h, W = x.w;
    int out_h = H + 2 * pad - k + 1;
    int out_w = W + 2 * pad - k + 1;
    int col_rows = in_c * k * k;
    int col_cols = out_h * out_w;

    Tensor y(N, out_c, out_h, out_w, 0.0f);
    std::vector<float> col_buf(size_t(col_rows) * col_cols);

    for (int n = 0; n < N; ++n) {
        const float* x_n = x.ptr() + size_t(n) * in_c * H * W;
        float* y_n = y.ptr() + size_t(n) * out_c * col_cols;

        if (k == 1 && pad == 0) {
            TensorOps::matmul(weight.data(), x_n, y_n, out_c, col_cols, in_c, false, false, 0.0f);
        } else {
            TensorOps::im2col(x_n, in_c, H, W, k, pad, col_buf.data());
            TensorOps::matmul(weight.data(), col_buf.data(), y_n, out_c, col_cols, col_rows, false, false, 0.0f);
        }

        for (int c = 0; c < out_c; ++c) {
            float b = bias[c];
            float* yc = y_n + size_t(c) * col_cols;
            for (int i = 0; i < col_cols; ++i) yc[i] += b;
        }
    }
    if (col_cache) *col_cache = std::move(col_buf);
    return y;
}

Tensor Conv2D::backward(const Tensor& dout, const Tensor& x) {
    int N = x.n, H = x.h, W = x.w;
    int out_h = dout.h, out_w = dout.w;
    int col_rows = in_c * k * k;
    int col_cols = out_h * out_w;

    Tensor dx(N, in_c, H, W, 0.0f);
    std::vector<float> col_buf(size_t(col_rows) * col_cols);
    std::vector<float> dcol_buf(size_t(col_rows) * col_cols);

    for (int n = 0; n < N; ++n) {
        const float* x_n = x.ptr() + size_t(n) * in_c * H * W;
        const float* dy_n = dout.ptr() + size_t(n) * out_c * col_cols;
        float* dx_n = dx.ptr() + size_t(n) * in_c * H * W;

        // bias gradient
        for (int c = 0; c < out_c; ++c) {
            const float* dyc = dy_n + size_t(c) * col_cols;
            float sum = 0.0f;
            for (int i = 0; i < col_cols; ++i) sum += dyc[i];
            grad_b[c] += sum;
        }

        if (k == 1 && pad == 0) {
            // grad_w += dy_n * x_n^T
            TensorOps::matmul(dy_n, x_n, grad_w.data(), out_c, in_c, col_cols, false, true, 1.0f);
            // dx_n = weight^T * dy_n
            TensorOps::matmul(weight.data(), dy_n, dx_n, in_c, col_cols, out_c, true, false, 0.0f);
        } else {
            TensorOps::im2col(x_n, in_c, H, W, k, pad, col_buf.data());
            TensorOps::matmul(dy_n, col_buf.data(), grad_w.data(), out_c, col_rows, col_cols, false, true, 1.0f);
            TensorOps::matmul(weight.data(), dy_n, dcol_buf.data(), col_rows, col_cols, out_c, true, false, 0.0f);
            TensorOps::col2im(dcol_buf.data(), in_c, H, W, k, pad, dx_n);
        }
    }
    return dx;
}

void Conv2D::register_params(std::vector<ParamView>& params) {
    params.push_back({&weight, &grad_w, true});
    params.push_back({&bias, &grad_b, false});
}

// ---------------- BatchNorm2D ----------------

void BatchNorm2D::init(int c) {
    channels = c;
    gamma.assign(c, 1.0f);
    grad_gamma.assign(c, 0.0f);
    beta.assign(c, 0.0f);
    grad_beta.assign(c, 0.0f);
    running_mean.assign(c, 0.0f);
    running_var.assign(c, 1.0f);
}

Tensor BatchNorm2D::forward(const Tensor& x, bool training) {
    int N = x.n, C = x.c, HW = x.h * x.w;
    int M = N * HW;
    Tensor y(N, C, x.h, x.w, 0.0f);

    if (training && M > 1) {
        batch_mean.assign(C, 0.0f);
        batch_inv_std.assign(C, 1.0f);
        x_norm_cache = Tensor(N, C, x.h, x.w, 0.0f);

        for (int c = 0; c < C; ++c) {
            double sum = 0.0;
            for (int n = 0; n < N; ++n) {
                const float* p = x.ptr() + (size_t(n) * C + c) * HW;
                for (int i = 0; i < HW; ++i) sum += p[i];
            }
            float mean = float(sum / M);
            batch_mean[c] = mean;

            double var_sum = 0.0;
            for (int n = 0; n < N; ++n) {
                const float* p = x.ptr() + (size_t(n) * C + c) * HW;
                for (int i = 0; i < HW; ++i) {
                    float d = p[i] - mean;
                    var_sum += d * d;
                }
            }
            float var = float(var_sum / M);
            float inv_std = 1.0f / std::sqrt(var + eps);
            batch_inv_std[c] = inv_std;

            running_mean[c] = (1.0f - momentum) * running_mean[c] + momentum * mean;
            running_var[c]  = (1.0f - momentum) * running_var[c]  + momentum * var;

            for (int n = 0; n < N; ++n) {
                const float* xp = x.ptr() + (size_t(n) * C + c) * HW;
                float* xnp = x_norm_cache.ptr() + (size_t(n) * C + c) * HW;
                float* yp  = y.ptr() + (size_t(n) * C + c) * HW;
                for (int i = 0; i < HW; ++i) {
                    float xn = (xp[i] - mean) * inv_std;
                    xnp[i] = xn;
                    yp[i] = gamma[c] * xn + beta[c];
                }
            }
        }
    } else {
        for (int c = 0; c < C; ++c) {
            float mean = running_mean[c];
            float inv_std = 1.0f / std::sqrt(running_var[c] + eps);
            float scale = gamma[c] * inv_std;
            float shift = beta[c] - mean * scale;
            for (int n = 0; n < N; ++n) {
                const float* xp = x.ptr() + (size_t(n) * C + c) * HW;
                float* yp = y.ptr() + (size_t(n) * C + c) * HW;
                for (int i = 0; i < HW; ++i) yp[i] = xp[i] * scale + shift;
            }
        }
    }
    return y;
}

Tensor BatchNorm2D::backward(const Tensor& dout) {
    int N = dout.n, C = dout.c, HW = dout.h * dout.w;
    int M = N * HW;
    Tensor dx(N, C, dout.h, dout.w, 0.0f);

    for (int c = 0; c < C; ++c) {
        float dg = 0.0f, db = 0.0f;
        for (int n = 0; n < N; ++n) {
            const float* dyp = dout.ptr() + (size_t(n) * C + c) * HW;
            const float* xnp = x_norm_cache.ptr() + (size_t(n) * C + c) * HW;
            for (int i = 0; i < HW; ++i) {
                db += dyp[i];
                dg += dyp[i] * xnp[i];
            }
        }
        grad_gamma[c] += dg;
        grad_beta[c]  += db;

        float scale = gamma[c] * batch_inv_std[c] / float(M);
        for (int n = 0; n < N; ++n) {
            const float* dyp = dout.ptr() + (size_t(n) * C + c) * HW;
            const float* xnp = x_norm_cache.ptr() + (size_t(n) * C + c) * HW;
            float* dxp = dx.ptr() + (size_t(n) * C + c) * HW;
            for (int i = 0; i < HW; ++i) {
                dxp[i] = scale * (float(M) * dyp[i] - db - xnp[i] * dg);
            }
        }
    }
    return dx;
}

void BatchNorm2D::register_params(std::vector<ParamView>& params) {
    params.push_back({&gamma, &grad_gamma, false});
    params.push_back({&beta, &grad_beta, false});
}

// ---------------- Linear ----------------

void Linear::init(int in_features, int out_features, uint32_t seed) {
    in_f = in_features; out_f = out_features;
    weight.resize(size_t(out_f) * in_f);
    grad_w.assign(size_t(out_f) * in_f, 0.0f);
    bias.assign(out_f, 0.0f);
    grad_b.assign(out_f, 0.0f);

    std::mt19937 rng(seed);
    float std_dev = std::sqrt(2.0f / float(in_f));
    std::normal_distribution<float> dist(0.0f, std_dev);
    for (float& v : weight) v = dist(rng);
}

Tensor Linear::forward(const Tensor& x) const {
    int N = x.n;
    Tensor y(N, out_f, 1, 1, 0.0f);
    TensorOps::matmul(x.ptr(), weight.data(), y.ptr(), N, out_f, in_f, false, true, 0.0f);
    for (int n = 0; n < N; ++n) {
        float* yn = y.ptr() + size_t(n) * out_f;
        for (int o = 0; o < out_f; ++o) yn[o] += bias[o];
    }
    return y;
}

Tensor Linear::backward(const Tensor& dout, const Tensor& x) {
    int N = x.n;
    // grad_b += sum_n dout
    for (int n = 0; n < N; ++n) {
        const float* dyn = dout.ptr() + size_t(n) * out_f;
        for (int o = 0; o < out_f; ++o) grad_b[o] += dyn[o];
    }
    // grad_w += dout^T * x  -> [out_f x in_f]
    TensorOps::matmul(dout.ptr(), x.ptr(), grad_w.data(), out_f, in_f, N, true, false, 1.0f);

    // dx = dout * weight -> [N x in_f]
    Tensor dx(N, x.c, x.h, x.w, 0.0f);
    TensorOps::matmul(dout.ptr(), weight.data(), dx.ptr(), N, in_f, out_f, false, false, 0.0f);
    return dx;
}

void Linear::register_params(std::vector<ParamView>& params) {
    params.push_back({&weight, &grad_w, true});
    params.push_back({&bias, &grad_b, false});
}

// ---------------- ResBlock ----------------

void ResBlock::init(int channels, uint32_t seed) {
    conv1.init(channels, channels, 3, 1, seed);
    bn1.init(channels);
    conv2.init(channels, channels, 3, 1, seed + 1337);
    bn2.init(channels);
}

Tensor ResBlock::forward(const Tensor& x, bool training) {
    if (training) x_in = x;
    Tensor c1 = conv1.forward(x);
    Tensor b1 = bn1.forward(c1, training);
    Tensor r1 = relu_forward(b1);
    Tensor c2 = conv2.forward(r1);
    Tensor b2 = bn2.forward(c2, training);

    Tensor pre_relu = b2;
    for (size_t i = 0; i < pre_relu.size(); ++i) pre_relu.data[i] += x.data[i];

    if (training) {
        c1_out = std::move(c1);
        b1_out = std::move(b1);
        r1_out = std::move(r1);
        c2_out = std::move(c2);
        b2_out = pre_relu;
    }
    return relu_forward(pre_relu);
}

Tensor ResBlock::backward(const Tensor& dout) {
    Tensor d_pre = relu_backward(dout, b2_out);
    Tensor d_skip = d_pre; // gradient of the skip connection
    Tensor d_c2 = bn2.backward(d_pre);
    Tensor d_r1 = conv2.backward(d_c2, r1_out);
    Tensor d_b1 = relu_backward(d_r1, b1_out);
    Tensor d_c1 = bn1.backward(d_b1);
    Tensor d_x  = conv1.backward(d_c1, x_in);

    for (size_t i = 0; i < d_x.size(); ++i) d_x.data[i] += d_skip.data[i];
    return d_x;
}

void ResBlock::register_params(std::vector<ParamView>& params) {
    conv1.register_params(params);
    bn1.register_params(params);
    conv2.register_params(params);
    bn2.register_params(params);
}

// ---------------- ResNet ----------------

ResNet::ResNet(int num_blocks, int channels)
    : num_blocks_(num_blocks), channels_(channels) {
    uint32_t seed = 42;
    stem_conv_.init(INPUT_PLANES, channels_, 3, 1, seed++);
    stem_bn_.init(channels_);

    blocks_.resize(num_blocks_);
    for (int i = 0; i < num_blocks_; ++i)
        blocks_[i].init(channels_, seed + uint32_t(i * 9973));

    // policy head
    pol_conv_.init(channels_, 16, 1, 0, seed + 100001);
    pol_bn_.init(16);
    pol_fc_.init(16 * 64, ACTION_SPACE, seed + 100002);

    // value (WDL) head
    val_conv_.init(channels_, 4, 1, 0, seed + 200001);
    val_bn_.init(4);
    val_fc1_.init(4 * 64, 64, seed + 200002);
    val_fc2_.init(64, 3, seed + 200003);

    stem_conv_.register_params(params_);
    stem_bn_.register_params(params_);
    for (auto& b : blocks_) b.register_params(params_);
    pol_conv_.register_params(params_);
    pol_bn_.register_params(params_);
    pol_fc_.register_params(params_);
    val_conv_.register_params(params_);
    val_bn_.register_params(params_);
    val_fc1_.register_params(params_);
    val_fc2_.register_params(params_);

    auto keep = [&](BatchNorm2D& bn) { running_.push_back(&bn.running_mean); running_.push_back(&bn.running_var); };
    keep(stem_bn_);
    for (auto& b : blocks_) { keep(b.bn1); keep(b.bn2); }
    keep(pol_bn_);
    keep(val_bn_);
}

Tensor ResNet::encode_position(const Position& pos) {
    Tensor t(1, INPUT_PLANES, 8, 8, 0.0f);
    Color stm = pos.side_to_move();

    for (int sq = 0; sq < 64; ++sq) {
        Piece pc = pos.piece_on(Square(sq));
        if (pc == NO_PIECE) continue;
        Square osq = (stm == WHITE) ? Square(sq) : flip_rank(Square(sq));
        int r = rank_of(osq);
        int f = file_of(osq);
        int plane = (color_of(pc) == stm ? 0 : 6) + (int(type_of(pc)) - 1);
        t.at(0, plane, r, f) = 1.0f;
    }

    int cr = pos.castling_rights();
    bool our_oo  = (stm == WHITE) ? (cr & WHITE_OO)  : (cr & BLACK_OO);
    bool our_ooo = (stm == WHITE) ? (cr & WHITE_OOO) : (cr & BLACK_OOO);
    bool opp_oo  = (stm == WHITE) ? (cr & BLACK_OO)  : (cr & WHITE_OO);
    bool opp_ooo = (stm == WHITE) ? (cr & BLACK_OOO) : (cr & WHITE_OOO);

    auto fill_plane = [&](int p, float val) {
        if (val == 0.0f) return;
        for (int i = 0; i < 64; ++i) t.ptr()[p * 64 + i] = val;
    };

    fill_plane(12, our_oo  ? 1.0f : 0.0f);
    fill_plane(13, our_ooo ? 1.0f : 0.0f);
    fill_plane(14, opp_oo  ? 1.0f : 0.0f);
    fill_plane(15, opp_ooo ? 1.0f : 0.0f);
    fill_plane(16, stm == WHITE ? 1.0f : 0.0f);
    fill_plane(17, std::min(1.0f, pos.rule50_count() / 100.0f));
    return t;
}

int ResNet::move_to_action_index(Move m, Color stm) {
    Square from = (stm == WHITE) ? m.from_sq() : flip_rank(m.from_sq());
    Square to_raw = (m.type_of() == CASTLING) ? castling_king_to(m.from_sq(), m.to_sq()) : m.to_sq();
    Square to   = (stm == WHITE) ? to_raw : flip_rank(to_raw);

    int df = file_of(to) - file_of(from);
    int dr = rank_of(to) - rank_of(from);

    int plane = 0;
    if (m.type_of() == PROMOTION && m.promotion_type() != QUEEN) {
        // underpromotions: planes 64..72 (3 directions x knight, bishop, rook)
        int dir = (df == -1) ? 0 : (df == 0 ? 1 : 2);
        int pt  = (m.promotion_type() == KNIGHT) ? 0 : (m.promotion_type() == BISHOP ? 1 : 2);
        plane = 64 + dir * 3 + pt;
    } else if ((std::abs(df) == 1 && std::abs(dr) == 2) || (std::abs(df) == 2 && std::abs(dr) == 1)) {
        // knight moves: planes 56..63
        constexpr int kd[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
        for (int i = 0; i < 8; ++i) {
            if (kd[i][0] == df && kd[i][1] == dr) { plane = 56 + i; break; }
        }
    } else {
        // queen-like moves: 8 directions x 7 distances, planes 0..55
        int sgn_f = (df > 0) ? 1 : (df < 0 ? -1 : 0);
        int sgn_r = (dr > 0) ? 1 : (dr < 0 ? -1 : 0);
        int dist  = std::max(std::abs(df), std::abs(dr));
        constexpr int qd[8][2] = {{0,1},{1,1},{1,0},{1,-1},{0,-1},{-1,-1},{-1,0},{-1,1}};
        int dir = 0;
        for (int i = 0; i < 8; ++i) {
            if (qd[i][0] == sgn_f && qd[i][1] == sgn_r) { dir = i; break; }
        }
        plane = dir * 7 + (dist - 1);
    }
    return int(from) * 73 + plane;
}

ForwardCache ResNet::forward_batch(const Tensor& batch_x, bool training) {
    ForwardCache fc;
    fc.input = batch_x;

    fc.stem_c = stem_conv_.forward(batch_x);
    fc.stem_b = stem_bn_.forward(fc.stem_c, training);
    fc.stem_r = relu_forward(fc.stem_b);

    Tensor x = fc.stem_r;
    for (auto& blk : blocks_)
        x = blk.forward(x, training);
    fc.tower_out = x;

    // policy head
    fc.p_c = pol_conv_.forward(fc.tower_out);
    fc.p_b = pol_bn_.forward(fc.p_c, training);
    fc.p_r = relu_forward(fc.p_b);
    fc.p_logits = pol_fc_.forward(fc.p_r);

    // value (WDL) head
    fc.v_c = val_conv_.forward(fc.tower_out);
    fc.v_b = val_bn_.forward(fc.v_c, training);
    fc.v_r = relu_forward(fc.v_b);
    fc.v_fc1 = val_fc1_.forward(fc.v_r);
    fc.v_fc1_r = relu_forward(fc.v_fc1);
    fc.v_logits = val_fc2_.forward(fc.v_fc1_r);

    return fc;
}

NetworkOutput ResNet::evaluate(const Position& pos) const {
    // Inference only. The const_cast is safe because batch norm changes nothing when training is false.
    Tensor x = encode_position(pos);
    ForwardCache fc = const_cast<ResNet*>(this)->forward_batch(x, false);

    NetworkOutput out;

    // softmax over the three WDL logits
    const float* vl = fc.v_logits.ptr();
    float vmax = std::max({vl[0], vl[1], vl[2]});
    float ew = std::exp(vl[0] - vmax);
    float ed = std::exp(vl[1] - vmax);
    float el = std::exp(vl[2] - vmax);
    float esum = ew + ed + el;
    out.wdl = {ew / esum, ed / esum, el / esum};

    // softmax over the legal moves only
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    if (ml.empty()) return out;

    const float* pl = fc.p_logits.ptr();
    float pmax = -1e30f;
    std::vector<float> logits(ml.size());
    for (int i = 0; i < ml.size(); ++i) {
        int idx = move_to_action_index(ml[i], pos.side_to_move());
        logits[i] = pl[idx];
        if (logits[i] > pmax) pmax = logits[i];
    }

    float psum = 0.0f;
    for (float& l : logits) { l = std::exp(l - pmax); psum += l; }

    out.policy.reserve(ml.size());
    for (int i = 0; i < ml.size(); ++i)
        out.policy.emplace_back(ml[i], logits[i] / psum);

    return out;
}

ResNet::LossInfo ResNet::backward_batch(
    const ForwardCache& fc,
    const std::vector<std::vector<std::pair<int, float>>>& target_policies,
    const std::vector<WDL>& target_wdls,
    float l2_lambda) {
    int N = fc.input.n;
    LossInfo info;

    // 1. policy: cross-entropy loss and gradient
    Tensor d_pol_logits(N, ACTION_SPACE, 1, 1, 0.0f);
    for (int n = 0; n < N; ++n) {
        const float* pl = fc.p_logits.ptr() + size_t(n) * ACTION_SPACE;
        float* dpl = d_pol_logits.ptr() + size_t(n) * ACTION_SPACE;

        float pmax = -1e30f;
        for (int a = 0; a < ACTION_SPACE; ++a) pmax = std::max(pmax, pl[a]);
        float sum = 0.0f;
        for (int a = 0; a < ACTION_SPACE; ++a) {
            dpl[a] = std::exp(pl[a] - pmax);
            sum += dpl[a];
        }
        float inv_sum = 1.0f / sum;
        for (int a = 0; a < ACTION_SPACE; ++a) dpl[a] *= inv_sum;

        for (const auto& [act, prob] : target_policies[n]) {
            if (act >= 0 && act < ACTION_SPACE && prob > 0.0f) {
                info.policy_loss -= prob * std::log(std::max(dpl[act], 1e-7f));
                dpl[act] -= prob;
            }
        }
        float inv_n = 1.0f / float(N);
        for (int a = 0; a < ACTION_SPACE; ++a) dpl[a] *= inv_n;
    }
    info.policy_loss /= float(N);

    // 2. WDL: cross-entropy loss and gradient
    Tensor d_val_logits(N, 3, 1, 1, 0.0f);
    for (int n = 0; n < N; ++n) {
        const float* vl = fc.v_logits.ptr() + size_t(n) * 3;
        float* dvl = d_val_logits.ptr() + size_t(n) * 3;

        float vmax = std::max({vl[0], vl[1], vl[2]});
        float e0 = std::exp(vl[0] - vmax);
        float e1 = std::exp(vl[1] - vmax);
        float e2 = std::exp(vl[2] - vmax);
        float s  = e0 + e1 + e2;
        float p[3] = {e0 / s, e1 / s, e2 / s};
        float t[3] = {target_wdls[n].win, target_wdls[n].draw, target_wdls[n].loss};

        for (int i = 0; i < 3; ++i) {
            if (t[i] > 0.0f) info.value_loss -= t[i] * std::log(std::max(p[i], 1e-7f));
            dvl[i] = (p[i] - t[i]) / float(N);
        }
    }
    info.value_loss /= float(N);

    // 3. back through the policy head
    Tensor d_pr = pol_fc_.backward(d_pol_logits, fc.p_r);
    Tensor d_pb = relu_backward(d_pr, fc.p_b);
    Tensor d_pc = pol_bn_.backward(d_pb);
    Tensor d_tower_p = pol_conv_.backward(d_pc, fc.tower_out);

    // 4. back through the value head
    Tensor d_vfc1r = val_fc2_.backward(d_val_logits, fc.v_fc1_r);
    Tensor d_vfc1  = relu_backward(d_vfc1r, fc.v_fc1);
    Tensor d_vr    = val_fc1_.backward(d_vfc1, fc.v_r);
    Tensor d_vb    = relu_backward(d_vr, fc.v_b);
    Tensor d_vc    = val_bn_.backward(d_vb);
    Tensor d_tower_v = val_conv_.backward(d_vc, fc.tower_out);

    // 5. add both gradients and go back through the residual blocks
    Tensor d_tower = d_tower_p;
    for (size_t i = 0; i < d_tower.size(); ++i) d_tower.data[i] += d_tower_v.data[i];

    for (int i = num_blocks_ - 1; i >= 0; --i)
        d_tower = blocks_[i].backward(d_tower);

    // 6. back through the stem
    Tensor d_sb = relu_backward(d_tower, fc.stem_b);
    Tensor d_sc = stem_bn_.backward(d_sb);
    stem_conv_.backward(d_sc, fc.input);

    // 7. L2 regularization: loss and gradient
    double l2_sum = 0.0;
    if (l2_lambda > 0.0f) {
        for (auto& pv : params_) {
            if (!pv.apply_l2) continue;
            for (size_t i = 0; i < pv.weight->size(); ++i) {
                float w = (*pv.weight)[i];
                l2_sum += double(w) * double(w);
                (*pv.grad)[i] += l2_lambda * w;
            }
        }
    }
    info.l2_loss = 0.5f * l2_lambda * float(l2_sum);
    info.total_loss = info.policy_loss + info.value_loss + info.l2_loss;
    return info;
}

void ResNet::zero_grad() {
    for (auto& pv : params_)
        std::fill(pv.grad->begin(), pv.grad->end(), 0.0f);
}

bool ResNet::save(const std::string& path) const {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    uint32_t magic = RSAZ_MAGIC, ver = RSAZ_VERSION;
    out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    out.write(reinterpret_cast<const char*>(&ver), sizeof(ver));
    out.write(reinterpret_cast<const char*>(&num_blocks_), sizeof(num_blocks_));
    out.write(reinterpret_cast<const char*>(&channels_), sizeof(channels_));
    auto put = [&](const std::vector<float>& v) {
        const uint64_t sz = v.size();
        out.write(reinterpret_cast<const char*>(&sz), sizeof(sz));
        out.write(reinterpret_cast<const char*>(v.data()), std::streamsize(sz * sizeof(float)));
    };
    for (const auto& pv : params_) put(*pv.weight);
    for (const auto* v : running_) put(*v);
    return out.good();
}

bool ResNet::load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    uint32_t magic = 0, ver = 0;
    int nb = 0, ch = 0;
    in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    in.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    in.read(reinterpret_cast<char*>(&nb), sizeof(nb));
    in.read(reinterpret_cast<char*>(&ch), sizeof(ch));
    if (magic != RSAZ_MAGIC || ver < 1 || ver > RSAZ_VERSION || nb != num_blocks_ || ch != channels_)
        return false;
    // read everything first, so that a damaged or truncated file leaves the current net untouched
    std::vector<std::vector<float>*> dest;
    for (auto& pv : params_) dest.push_back(pv.weight);
    if (ver >= 2) dest.insert(dest.end(), running_.begin(), running_.end());
    std::vector<std::vector<float>> data;
    for (const auto* v : dest) {
        uint64_t sz = 0;
        in.read(reinterpret_cast<char*>(&sz), sizeof(sz));
        if (!in || sz != v->size()) return false;
        data.emplace_back(size_t(sz));
        in.read(reinterpret_cast<char*>(data.back().data()), std::streamsize(sz * sizeof(float)));
    }
    if (!in) return false;
    for (size_t i = 0; i < dest.size(); ++i) *dest[i] = std::move(data[i]);
    return true;
}

ResNet& global_resnet() {
    static ResNet net(3, 48); // a small default net: 3 residual blocks, 48 channels
    return net;
}

} // namespace rs::AZ

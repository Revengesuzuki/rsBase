// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include <vector>
#include <cstddef>
#include <string>
#include <cmath>
#include <algorithm>
#include <cstring>

namespace rs::AZ {

enum class ComputeBackend {
    CPU_SIMD,
    CUDA_GPU,
    TPU_XLA
};

struct DeviceContext {
    ComputeBackend backend = ComputeBackend::CPU_SIMD;
    int device_id = 0;

    std::string name() const;
    static DeviceContext& global();
};

struct Tensor {
    std::vector<float> data;
    int n = 1, c = 1, h = 1, w = 1;

    Tensor() = default;
    Tensor(int n_, int c_, int h_, int w_, float init_val = 0.0f)
        : data(size_t(n_) * c_ * h_ * w_, init_val), n(n_), c(c_), h(h_), w(w_) {}

    size_t size() const { return data.size(); }
    void zero() { std::fill(data.begin(), data.end(), 0.0f); }
    void fill(float v) { std::fill(data.begin(), data.end(), v); }

    float& at(int ni, int ci, int hi, int wi) {
        return data[((size_t(ni) * c + ci) * h + hi) * w + wi];
    }
    float at(int ni, int ci, int hi, int wi) const {
        return data[((size_t(ni) * c + ci) * h + hi) * w + wi];
    }
    float* ptr() { return data.data(); }
    const float* ptr() const { return data.data(); }
};

namespace TensorOps {

// Matrix product C[M x N] = A[M x K] * B[K x N], with A and B optionally transposed, plus beta * the old C. Runs on
// the CPU; the A * B^T case uses SIMD.
void matmul(const float* A, const float* B, float* C,
            int M, int N, int K, bool transA = false, bool transB = false, float beta = 0.0f);

// im2col and its inverse, which turn a 2D convolution on NCHW tensors into a matrix product
void im2col(const float* data_im, int channels, int height, int width,
            int kernel_size, int pad, float* data_col);

void col2im(const float* data_col, int channels, int height, int width,
            int kernel_size, int pad, float* data_im);

} // namespace TensorOps

} // namespace rs::AZ

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "tensor.hpp"
#include "../eval/simd.hpp"

namespace rs::AZ {

std::string DeviceContext::name() const {
    switch (backend) {
        case ComputeBackend::CUDA_GPU:
#ifdef RS_USE_CUDA
            return "CUDA GPU (Device " + std::to_string(device_id) + ")";
#else
            return "CUDA GPU (Fallback -> CPU " + std::string(simd::backend_name()) + ")";
#endif
        case ComputeBackend::TPU_XLA:
#ifdef RS_USE_TPU
            return "TPU XLA (Core " + std::to_string(device_id) + ")";
#else
            return "TPU XLA (Fallback -> CPU " + std::string(simd::backend_name()) + ")";
#endif
        default:
            return "CPU " + std::string(simd::backend_name());
    }
}

DeviceContext& DeviceContext::global() {
    static DeviceContext ctx;
    return ctx;
}

namespace TensorOps {

void matmul(const float* A, const float* B, float* C,
            int M, int N, int K, bool transA, bool transB, float beta) {
    if (beta == 0.0f) {
        std::memset(C, 0, size_t(M) * N * sizeof(float));
    } else if (beta != 1.0f) {
        for (int i = 0; i < M * N; ++i) C[i] *= beta;
    }

    // C = A * B^T, the most common case in forward passes, as SIMD dot products
    if (!transA && transB) {
        for (int m = 0; m < M; ++m) {
            const float* a_row = A + size_t(m) * K;
            float* c_row = C + size_t(m) * N;
            for (int n = 0; n < N; ++n) {
                const float* b_row = B + size_t(n) * K;
                c_row[n] += simd::dot_f32(a_row, b_row, static_cast<size_t>(K));
            }
        }
        return;
    }

    // the loop order reads memory row by row
    if (!transA && !transB) {
        for (int m = 0; m < M; ++m) {
            const float* a_row = A + size_t(m) * K;
            float* c_row = C + size_t(m) * N;
            for (int k = 0; k < K; ++k) {
                float a_val = a_row[k];
                const float* b_row = B + size_t(k) * N;
                for (int n = 0; n < N; ++n)
                    c_row[n] += a_val * b_row[n];
            }
        }
    } else if (transA && !transB) {
        for (int k = 0; k < K; ++k) {
            const float* a_row = A + size_t(k) * M;
            const float* b_row = B + size_t(k) * N;
            for (int m = 0; m < M; ++m) {
                float a_val = a_row[m];
                float* c_row = C + size_t(m) * N;
                for (int n = 0; n < N; ++n)
                    c_row[n] += a_val * b_row[n];
            }
        }
    } else {
        for (int m = 0; m < M; ++m) {
            for (int n = 0; n < N; ++n) {
                float sum = 0.0f;
                for (int k = 0; k < K; ++k)
                    sum += A[size_t(k) * M + m] * B[size_t(n) * K + k];
                C[size_t(m) * N + n] += sum;
            }
        }
    }
}

void im2col(const float* data_im, int channels, int height, int width,
            int kernel_size, int pad, float* data_col) {
    int out_h = height + 2 * pad - kernel_size + 1;
    int out_w = width + 2 * pad - kernel_size + 1;
    int channels_col = channels * kernel_size * kernel_size;

    for (int c = 0; c < channels_col; ++c) {
        int w_offset = c % kernel_size;
        int h_offset = (c / kernel_size) % kernel_size;
        int c_im     = c / (kernel_size * kernel_size);

        for (int h = 0; h < out_h; ++h) {
            int im_row = h_offset + h - pad;
            for (int w = 0; w < out_w; ++w) {
                int im_col = w_offset + w - pad;
                int col_idx = (c * out_h + h) * out_w + w;
                if (im_row >= 0 && im_row < height && im_col >= 0 && im_col < width) {
                    data_col[col_idx] = data_im[(c_im * height + im_row) * width + im_col];
                } else {
                    data_col[col_idx] = 0.0f;
                }
            }
        }
    }
}

void col2im(const float* data_col, int channels, int height, int width,
            int kernel_size, int pad, float* data_im) {
    std::memset(data_im, 0, size_t(channels) * height * width * sizeof(float));
    int out_h = height + 2 * pad - kernel_size + 1;
    int out_w = width + 2 * pad - kernel_size + 1;
    int channels_col = channels * kernel_size * kernel_size;

    for (int c = 0; c < channels_col; ++c) {
        int w_offset = c % kernel_size;
        int h_offset = (c / kernel_size) % kernel_size;
        int c_im     = c / (kernel_size * kernel_size);

        for (int h = 0; h < out_h; ++h) {
            int im_row = h_offset + h - pad;
            for (int w = 0; w < out_w; ++w) {
                int im_col = w_offset + w - pad;
                if (im_row >= 0 && im_row < height && im_col >= 0 && im_col < width) {
                    int col_idx = (c * out_h + h) * out_w + w;
                    data_im[(c_im * height + im_row) * width + im_col] += data_col[col_idx];
                }
            }
        }
    }
}

} // namespace TensorOps

} // namespace rs::AZ

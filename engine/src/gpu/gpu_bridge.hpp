// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Exchanges data between rsengine and the GPU trainer (tools/gpu_train.py, see docs/KAGGLE_GPU_TRAINING.md).
// Everything that involves chess (feature indices, packing, quantization) stays in C++; the Python side only does the
// tensor maths on the GPU.
//
// Files:
//   .rspack  "RSPK", uint32 version (1), uint64 count, then count x Data::PackedSample (32 bytes each), shuffled
//   .rsf     float weights, see Data::NNUETrainer::save_float()
#include <cstdint>
#include <string>
#include <vector>

#include "../data/nnue_trainer.hpp"

namespace rs::GPU {

constexpr uint32_t PACK_VERSION = 1;

// Writes packed positions to an .rspack file, shuffled with `seed`.
bool write_pack(const std::string& path, std::vector<Data::PackedSample>& data, uint32_t seed);
// Number of positions in a file, read from its header (0 on error)
uint64_t pack_count(const std::string& path);

// UCI "gpu ..." commands. Returns false for an unknown subcommand.
//   gpu export <net.rsnnue> <out.rsf> [buckets]   net -> float weights (buckets: give it 8 heads first)
//   gpu import <in.rsf> <out.rsnnue>              float weights -> engine net (with the rounding of the CPU trainer)
//   gpu reference <in.rsf> <data.rspack> <n> <out.f32>
//                                                 the float forward pass of the first n positions, to check the GPU code
//   gpu info <data.rspack>                        number of positions
bool command(const std::string& args);

} // namespace rs::GPU

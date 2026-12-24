// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// C interface for tools/gpu_train.py, which loads it with ctypes. It turns packed positions into the same feature
// indices that the engine uses (HalfKAv2_hm plus optional threat inputs), so the GPU trainer does not need any chess
// logic of its own. To build it, see rsfeatures.mk (librsfeatures.so / rsfeatures.dll).
#include <algorithm>
#include <cstdint>
#include <thread>
#include <vector>

#include "../core/bitboard.hpp"
#include "../core/zobrist.hpp"
#include "../data/nnue_trainer.hpp"
#include "../eval/nnue.hpp"

#if defined(_WIN32)
#define RS_EXPORT extern "C" __declspec(dllexport)
#else
#define RS_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {
struct Init {
    Init() { rs::Bitboards::init(); rs::Zobrist::init(); }
};
Init& init_once() { static Init i; return i; }
} // namespace

RS_EXPORT int rs_api_version() { return 1; }
RS_EXPORT int rs_input_dim(int threats) { return rs::NNUE::INPUT_DIM + (threats ? rs::NNUE::THREAT_DIM : 0); }
RS_EXPORT int rs_piece_inputs() { return rs::NNUE::INPUT_DIM; }
RS_EXPORT int rs_max_feats(int threats) { return 32 + (threats ? rs::NNUE::MAX_THREAT_FEATS : 0); }
RS_EXPORT int rs_buckets() { return rs::NNUE::PSQT_BUCKETS; }
RS_EXPORT int rs_threat_weight_max() { return rs::NNUE::THREAT_WEIGHT_MAX; }

// packed:   n records of 32 bytes (Data::PackedSample)
// stm/opp:  n x max_feats int32 feature indices from the perspective of the side to move / the opponent;
//           unused slots get rs_input_dim(threats), which is a padding row of zeros on the Python side
// bucket:   n uint8 material buckets (PSQT column and output head);  target: n float win probabilities
RS_EXPORT int rs_fill_batch(const void* packed, int64_t n, int threats, int max_feats,
                            int32_t* stm, int32_t* opp, uint8_t* bucket, float* target, int threads) {
    using rs::Data::NNUETrainer;
    using rs::Data::PackedSample;
    init_once();
    if (max_feats < rs_max_feats(threats) || n < 0) return -1;
    const auto* p = static_cast<const PackedSample*>(packed);
    const int32_t pad = rs_input_dim(threats);
    threads = std::clamp(threads, 1, 64);
    auto work = [&](int64_t lo, int64_t hi) {
        NNUETrainer::SparseSample s;
        for (int64_t i = lo; i < hi; ++i) {
            NNUETrainer::unpack_features(p[i], s, threats != 0);
            const uint16_t* sf = s.stm == 0 ? s.white_feats : s.black_feats;
            const uint16_t* of = s.stm == 0 ? s.black_feats : s.white_feats;
            const int sc = s.stm == 0 ? s.white_cnt : s.black_cnt;
            const int oc = s.stm == 0 ? s.black_cnt : s.white_cnt;
            int32_t* rs_ = stm + i * max_feats;
            int32_t* ro = opp + i * max_feats;
            for (int k = 0; k < max_feats; ++k) {
                rs_[k] = k < sc ? int32_t(sf[k]) : pad;
                ro[k]  = k < oc ? int32_t(of[k]) : pad;
            }
            bucket[i] = s.psqt_bucket;
            target[i] = s.target_wdl;
        }
    };
    if (threads == 1 || n < 4096) { work(0, n); return 0; }
    std::vector<std::thread> pool;
    const int64_t step = (n + threads - 1) / threads;
    for (int t = 0; t < threads; ++t) {
        const int64_t lo = t * step, hi = std::min(n, lo + step);
        if (lo < hi) pool.emplace_back(work, lo, hi);
    }
    for (auto& th : pool) th.join();
    return 0;
}

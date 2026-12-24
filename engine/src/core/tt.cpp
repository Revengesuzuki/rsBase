// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "tt.hpp"
#include <cstring>
#include <algorithm>
#include <new>

#if defined(__x86_64__) || defined(_M_X64)
    #include <xmmintrin.h>
#endif

namespace rs {

TranspositionTable::TranspositionTable() {
    resize(64);
}

void TranspositionTable::resize(size_t mb_size) {
    mb_size = std::clamp<size_t>(mb_size, 1, 32768);
    // Try the requested size, and halve it until it fits. A Hash setting that is too large for the computer then
    // never crashes the engine; the old table stays valid until the new one is allocated.
    for (;;) {
        size_t bytes = mb_size * 1024ULL * 1024ULL;
        size_t count = bytes / sizeof(TTCluster);
        size_t pow2 = 1;   // a power of two, so that the index is a simple bit mask
        while ((pow2 << 1) <= count) pow2 <<= 1;
        try {
            std::vector<TTCluster, TableAllocator<TTCluster>> fresh(pow2);
            table_.swap(fresh);
            cluster_count_ = pow2;
            break;
        } catch (const std::bad_alloc&) {
            if (mb_size <= 1) throw;
            mb_size /= 2;
        }
    }
    generation_ = 0;
}

void TranspositionTable::clear() {
    std::fill(table_.begin(), table_.end(), TTCluster{});
    generation_ = 0;
}

void TranspositionTable::prefetch(Key key) const {
#if defined(__x86_64__) || defined(_M_X64)
    const TTCluster* c = &table_[key & (cluster_count_ - 1)];
    _mm_prefetch(reinterpret_cast<const char*>(c), _MM_HINT_T0);   // a cluster has 32 aligned bytes, so it lies in one
                                                                   // cache line
#elif defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(&table_[key & (cluster_count_ - 1)]);   // ARM (Apple Silicon)
#else
    (void)key;
#endif
}

TTEntry* TranspositionTable::probe(Key key, bool& found) const {
    TTCluster* cluster = const_cast<TTCluster*>(&table_[key & (cluster_count_ - 1)]);
    uint16_t key16 = static_cast<uint16_t>(key >> 48);

    for (int i = 0; i < TTCluster::CLUSTER_SIZE; ++i) {
        if (cluster->entries[i].key16 == key16 && cluster->entries[i].bound() != BOUND_NONE) {
            found = true;
            return &cluster->entries[i];
        }
    }

    found = false;
    TTEntry* replace = &cluster->entries[0];
    for (int i = 1; i < TTCluster::CLUSTER_SIZE; ++i) {
        // the generation advances by 8 per search; half of the difference gives an age of 4 per search
        int r_age = ((256 + generation_ - replace->generation()) & 0xF8) / 2;
        int c_age = ((256 + generation_ - cluster->entries[i].generation()) & 0xF8) / 2;
        if (replace->depth8 - r_age > cluster->entries[i].depth8 - c_age)
            replace = &cluster->entries[i];
    }
    return replace;
}

int TranspositionTable::hashfull() const {
    int cnt = 0;
    size_t sample = std::min<size_t>(1000, cluster_count_);
    for (size_t i = 0; i < sample; ++i) {
        for (int j = 0; j < TTCluster::CLUSTER_SIZE; ++j) {
            const auto& e = table_[i].entries[j];
            if (e.bound() != BOUND_NONE && e.generation() == generation_)
                cnt++;
        }
    }
    return cnt / TTCluster::CLUSTER_SIZE;
}

} // namespace rs

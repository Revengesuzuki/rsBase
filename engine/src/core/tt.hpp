// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "types.hpp"
#include <vector>
#include <cstddef>
#include <cstdlib>
#include <atomic>
#include <new>
#ifdef __linux__
    #include <sys/mman.h>
#endif

namespace rs {

enum Bound : uint8_t {
    BOUND_NONE  = 0,
    BOUND_UPPER = 1,
    BOUND_LOWER = 2,
    BOUND_EXACT = 3
};

// An entry has 10 bytes. Three entries and 2 bytes of padding fill a cluster of 32 bytes, aligned to 32 bytes, so a
// probe touches exactly one cache line.
// gen_bound: the top 5 bits hold the generation, bit 2 says "was a PV node" (Tune::TtPv), the bottom 2 bits hold the
// bound. Threads read and write entries without locks (as in Stockfish), so an entry can be torn. Its move is only
// used to order the generated legal moves, and a wrong value is as rare as a key collision.
struct TTEntry {
    uint16_t key16  = 0;
    uint16_t move16 = 0;
    int16_t  value16 = VALUE_NONE;
    int16_t  eval16  = VALUE_NONE;
    uint8_t  gen_bound = 0;
    int8_t   depth8  = 0;

    Move  move()  const { return Move(move16); }
    Value value() const { return Value(value16); }
    Value eval()  const { return Value(eval16); }
    Depth depth() const { return Depth(depth8); }
    Bound bound() const { return Bound(gen_bound & 3); }
    bool  is_pv() const { return (gen_bound & 4) != 0; }
    uint8_t generation() const { return gen_bound & 0xF8; }

    void save(Key k, Value v, Value ev, Bound b, Depth d, Move m, uint8_t gen, bool pv = false) {
        uint16_t k16 = static_cast<uint16_t>(k >> 48);
        if (m != MOVE_NONE || k16 != key16)
            move16 = m.raw();

        if (b == BOUND_EXACT || k16 != key16 || d + 3 > depth8) {
            key16 = k16;
            value16 = static_cast<int16_t>(v);
            eval16 = static_cast<int16_t>(ev);
            gen_bound = static_cast<uint8_t>(gen | (pv ? 4 : 0) | b);
            depth8 = static_cast<int8_t>(d);
        }
    }

    // Marks the entry as used by the search `gen`, so that it is not taken for an old one
    void refresh(uint8_t gen) { gen_bound = static_cast<uint8_t>(gen | (gen_bound & 7)); }
};
static_assert(sizeof(TTEntry) == 10, "TTEntry must stay 10 bytes");

struct alignas(32) TTCluster {
    static constexpr int CLUSTER_SIZE = 3;
    TTEntry entries[CLUSTER_SIZE];
    char    padding[2];
};
static_assert(sizeof(TTCluster) == 32, "a cluster must be exactly 32 bytes");

// Memory for the table. On Linux it starts at a multiple of 2 MB and the kernel is asked for 2 MB pages, because a table
// probed at random spends much of its time on address translation with the usual 4 KB pages.
template<class T>
struct TableAllocator {
    using value_type = T;
    TableAllocator() = default;
    template<class U> TableAllocator(const TableAllocator<U>&) {}
#ifdef __linux__
    static constexpr size_t PAGE = size_t(2) << 20;
    T* allocate(size_t n) {
        const size_t bytes = (n * sizeof(T) + PAGE - 1) / PAGE * PAGE;
        void* p = std::aligned_alloc(PAGE, bytes);
        if (!p) throw std::bad_alloc();
        madvise(p, bytes, MADV_HUGEPAGE);   // only a hint: without large pages the table works as before
        return static_cast<T*>(p);
    }
    void deallocate(T* p, size_t) { std::free(p); }
#else
    // at least a whole cache line, so that SIMD code never reads across two lines
    static constexpr std::align_val_t ALIGN{alignof(T) > 64 ? alignof(T) : 64};
    T* allocate(size_t n) { return static_cast<T*>(::operator new(n * sizeof(T), ALIGN)); }
    void deallocate(T* p, size_t) { ::operator delete(p, ALIGN); }
#endif
    bool operator==(const TableAllocator&) const { return true; }
};

class TranspositionTable {
public:
    TranspositionTable();

    void resize(size_t mb_size);
    void clear();
    void new_search() { generation_ = static_cast<uint8_t>((generation_ + 8) & 0xF8); }

    TTEntry* probe(Key key, bool& found) const;
    void prefetch(Key key) const;
    int hashfull() const;
    size_t size_mb() const { return cluster_count_ * sizeof(TTCluster) / (1024 * 1024); }
    uint8_t generation() const { return generation_; }

    static Value value_to_tt(Value v, int ply) {
        return v >= VALUE_MATE_IN_MAX_PLY  ? v + ply
             : v <= VALUE_MATED_IN_MAX_PLY ? v - ply : v;
    }

    static Value value_from_tt(Value v, int ply) {
        return v >= VALUE_MATE_IN_MAX_PLY  ? v - ply
             : v <= VALUE_MATED_IN_MAX_PLY ? v + ply : v;
    }

private:
    std::vector<TTCluster, TableAllocator<TTCluster>> table_;
    size_t cluster_count_ = 0;
    uint8_t generation_ = 0;
};

} // namespace rs

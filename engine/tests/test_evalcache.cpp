// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The evaluation cache of the search against an evaluation from scratch, in random games. The accumulator stack runs
// along as in the search, with positions that are skipped, taken back and reached again. Also checks the update of an
// accumulator by rows against adding and subtracting one row at a time. Build (from engine/, after `make`):
//   g++ -std=c++20 -O2 -Isrc tests/test_evalcache.cpp $(ls src/*/*.o | grep -v main) -o test_evalcache -pthread
#include "../src/core/bitboard.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/simd.hpp"
#include <cstdio>
#include <memory>
#include <random>

using namespace rs;

static std::unique_ptr<NNUE::AccumulatorStack> stack_;
static std::unique_ptr<Eval::EvalCache> cache;
static std::mt19937 rng(7);
static long checked = 0, hits = 0, bad = 0;

static void check(const Position& pos) {
    const Key k = Eval::EvalCache::key_of(pos);
    Value v;
    if (cache->probe(k, v)) hits++;
    else { v = Eval::evaluate_nnue(pos, stack_->top(pos)); cache->store(k, v); }
    checked++;
    if (v != Eval::evaluate(pos)) {
        if (bad++ < 5) std::printf("FAIL %s: %d, from scratch %d\n", pos.to_fen().c_str(), v, Eval::evaluate(pos));
    }
}

static void walk(Position& pos, int depth) {
    if (rng() % 4) check(pos);   // some positions are never evaluated, as in the search
    if (depth == 0) return;
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (int i = 0; i < 3 && !ml.empty(); ++i) {
        const Move m = ml[int(rng() % unsigned(ml.size()))];
        StateInfo st;
        pos.do_move(m, st);
        stack_->push(pos, st.dirty_piece);
        walk(pos, depth - 1);
        stack_->pop();
        pos.undo_move(m);
    }
}

static void random_games(int games) {
    cache->clear();
    for (int g = 0; g < games; ++g) {
        Position pos;
        // the second start position is far into the fifty-move count, where the evaluation depends on it
        pos.set_fen(g & 1 ? "r3k2r/pppq1ppp/2npbn2/2b1p3/2B1P3/2NPBN2/PPPQ1PPP/R3K2R w KQkq - 30 40" : Position::START_FEN);
        for (int ply = 0; ply < 120; ++ply) {
            stack_->reset(pos);
            walk(pos, 3);
            MoveList ml;
            MoveGen::generate_legal(pos, ml);
            if (ml.empty()) break;
            pos.do_move_internal(ml[int(rng() % unsigned(ml.size()))]);
        }
    }
}

static void rows() {
    constexpr size_t LEN = 512;
    alignas(64) static int16_t src[LEN], a[3][LEN], s[3][LEN], got[LEN], want[LEN];
    for (int na = 0; na <= 3; ++na)
        for (int ns = 0; ns <= 3; ++ns) {
            const int16_t* add[3] = {a[0], a[1], a[2]};
            const int16_t* sub[3] = {s[0], s[1], s[2]};
            for (size_t i = 0; i < LEN; ++i) {
                want[i] = src[i] = int16_t(rng());
                for (int k = 0; k < 3; ++k) { a[k][i] = int16_t(rng()); s[k][i] = int16_t(rng()); }
                for (int k = 0; k < na; ++k) want[i] = int16_t(want[i] + a[k][i]);
                for (int k = 0; k < ns; ++k) want[i] = int16_t(want[i] - s[k][i]);
            }
            simd::vec_copy_update_i16(got, src, add, na, sub, ns, LEN);
            for (size_t i = 0; i < LEN; ++i)
                if (got[i] != want[i]) { std::printf("FAIL %d rows added, %d removed\n", na, ns); bad++; break; }
            // rows of int8
            static int8_t a8[3][LEN], s8[3][LEN];
            const int8_t* add8[3] = {a8[0], a8[1], a8[2]};
            const int8_t* sub8[3] = {s8[0], s8[1], s8[2]};
            for (size_t i = 0; i < LEN; ++i) {
                want[i] = src[i];
                for (int k = 0; k < 3; ++k) { a8[k][i] = int8_t(rng()); s8[k][i] = int8_t(rng()); }
                for (int k = 0; k < na; ++k) want[i] = int16_t(want[i] + a8[k][i]);
                for (int k = 0; k < ns; ++k) want[i] = int16_t(want[i] - s8[k][i]);
            }
            simd::vec_copy_update_i16(got, src, add8, na, sub8, ns, LEN);
            for (size_t i = 0; i < LEN; ++i)
                if (got[i] != want[i]) { std::printf("FAIL int8: %d rows added, %d removed\n", na, ns); bad++; break; }
        }
}

int main(int argc, char** argv) {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    stack_ = std::make_unique<NNUE::AccumulatorStack>();
    cache = std::make_unique<Eval::EvalCache>();
    rows();
    const bool net = NNUE::global_network().load(argc > 1 ? argv[1] : "rsengine.rsnnue");
    std::printf("net: %s\n", net ? "loaded" : "built-in");
    for (Eval::EvalMode mode : {Eval::EvalMode::HYBRID, Eval::EvalMode::NNUE, Eval::EvalMode::CLASSICAL}) {
        Eval::eval_mode = mode;
        random_games(20);
    }
    std::printf("%ld evaluations, %ld from the cache, %ld wrong\n", checked, hits, bad);
    return bad || !hits ? 1 : 0;
}

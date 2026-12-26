// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Output buckets (layer stacks). Checks that
//  1. a net with one head turned into a bucket net evaluates exactly as before,
//  2. a bucket net survives saving and loading unchanged,
//  3. the trainer reads and exports all heads unchanged,
//  4. the trainer's quantization-aware forward pass computes exactly the engine's integer evaluation.
// Build (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tests/test_buckets.cpp $(ls src/*/*.o | grep -v main) -o test_buckets -pthread
// Run from engine\. It loads rsengine.rsnnue if present and otherwise uses the built-in net.
#include "core/bitboard.hpp"
#include "core/movegen.hpp"
#include "core/position.hpp"
#include "core/zobrist.hpp"
#include "data/nnue_trainer.hpp"
#include "eval/nnue.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace rs;

namespace {

// Network::evaluate() clamps to +-(VALUE_TB_WIN - 100); the trainer does not
constexpr int NNUE_EVAL_LIMIT = VALUE_TB_WIN - 100;

int passed = 0, failed = 0;
void check(bool ok, const char* what) {
    std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what);
    (ok ? passed : failed)++;
}

int bucket_of(const Position& pos) { return std::clamp((pos.piece_count() - 1) / 4, 0, NNUE::PSQT_BUCKETS - 1); }

// Positions from random games, spread over all material buckets. Captures are preferred, so the games lose pieces
// quickly.
std::vector<std::string> sample_fens(int games, uint32_t seed) {
    std::mt19937 rng(seed);
    std::vector<std::string> out;
    for (int g = 0; g < games; ++g) {
        Position pos;
        pos.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
        std::deque<StateInfo> states;
        for (int ply = 0; ply < 200; ++ply) {
            MoveList ml;
            MoveGen::generate_legal(pos, ml);
            if (ml.empty()) break;
            std::vector<Move> caps;
            for (Move m : ml) if (pos.is_capture(m)) caps.push_back(m);
            Move m = (!caps.empty() && rng() % 3 != 0) ? caps[rng() % caps.size()] : ml[int(rng() % unsigned(ml.size()))];
            states.emplace_back();
            pos.do_move(m, states.back());
            if (!pos.in_check()) out.push_back(pos.to_fen());
            if (pos.piece_count() <= 3) break;
        }
    }
    return out;
}

} // namespace

int main() {
    Bitboards::init();
    Zobrist::init();

    auto net = std::make_unique<NNUE::Network>();
    if (!net->load("rsengine.rsnnue")) std::printf("  (rsengine.rsnnue not found: built-in net)\n");
    const auto fens = sample_fens(400, 7);
    std::vector<int> per_bucket(NNUE::PSQT_BUCKETS, 0);
    std::vector<Value> before;
    for (const auto& f : fens) {
        Position p; p.set_fen(f);
        per_bucket[size_t(bucket_of(p))]++;
        before.push_back(net->evaluate(p));
    }
    std::printf("  %zu positions; per bucket:", fens.size());
    for (int c : per_bucket) std::printf(" %d", c);
    std::printf("\n");

    // 1. enable_buckets() changes nothing. The net that ships may have its buckets already, the built-in one has not.
    {
        auto one = std::make_unique<NNUE::Network>();
        if (!net->has_buckets()) one->load("rsengine.rsnnue");
        check(!one->has_buckets(), "a net with one head");
        std::vector<Value> single;
        for (const auto& f : fens) { Position p; p.set_fen(f); single.push_back(one->evaluate(p)); }
        one->enable_buckets();
        int diff = 0;
        for (size_t i = 0; i < fens.size(); ++i) { Position p; p.set_fen(fens[i]); diff += one->evaluate(p) != single[i]; }
        check(one->has_buckets() && diff == 0, "copied heads evaluate exactly as the single head");
    }
    if (!net->has_buckets()) net->enable_buckets();

    // 3. trainer round trip
    Data::NNUETrainer tr;
    tr.load_from_network(*net, false);
    check(tr.heads() == NNUE::OUT_BUCKETS, "trainer reads 8 heads");
    auto changed = std::make_unique<NNUE::Network>();
    {
        // a trainer round trip of an unchanged net must give the same evaluations
        tr.export_to_network(*changed);
        int d2 = 0;
        for (size_t i = 0; i < fens.size(); ++i) { Position p; p.set_fen(fens[i]); d2 += changed->evaluate(p) != before[i]; }
        check(changed->has_buckets() && d2 == 0, "trainer load + export keeps every evaluation");
    }

    // 2. save / load of a bucket net
    const char* tmp_path = "test_buckets_tmp.rsnnue";
    check(changed->save(tmp_path), "bucket net saved");
    auto reread = std::make_unique<NNUE::Network>();
    check(reread->load(tmp_path) && reread->has_buckets(), "bucket net loaded");
    std::remove(tmp_path);
    int d3 = 0;
    for (size_t i = 0; i < fens.size(); ++i) { Position p; p.set_fen(fens[i]); d3 += reread->evaluate(p) != before[i]; }
    check(d3 == 0, "save / load keeps every evaluation");

    // 4. The trainer's quantization-aware forward pass gives exactly the engine's evaluation, and the plain float
    //    pass does not. Quantization-aware training exists to remove that difference.
    {
        tr.set_qat(true);
        int d4 = 0;
        for (size_t i = 0; i < fens.size(); ++i) {
            Position p; p.set_fen(fens[i]);
            const Value e = reread->evaluate(p);
            if (std::abs(e) < NNUE_EVAL_LIMIT && tr.forward_float(p) != float(e)) ++d4;
        }
        check(d4 == 0, "quantization-aware forward pass == engine evaluation, every position");

        // 5. Squares: they change nothing at first, and with weights of their own the engine, the trainer and a saved
        //    file still agree.
        tr.enable_squares();
        tr.export_to_network(*changed);
        int d5 = 0;
        for (size_t i = 0; i < fens.size(); ++i) { Position p; p.set_fen(fens[i]); d5 += changed->evaluate(p) != before[i]; }
        check(changed->has_squares() && d5 == 0, "squares keep every evaluation at first");
        std::vector<Data::TrainingSampleCompact> data(fens.size());
        for (size_t i = 0; i < fens.size(); ++i) { data[i].fen = fens[i]; data[i].result_stm = float(i % 3) / 2.0f; }
        Data::NNUETrainConfig cfg;
        cfg.qat = true; cfg.epochs = 2; cfg.learning_rate = 1.0f; cfg.val_split = 0.0f; cfg.threads = 2;
        tr.train(data, cfg, false);
        tr.export_to_network(*changed);
        check(changed->save(tmp_path) && reread->load(tmp_path) && reread->has_squares(), "net with squares saved and loaded");
        std::remove(tmp_path);
        int moved = 0, wrong = 0;
        for (size_t i = 0; i < fens.size(); ++i) {
            Position p; p.set_fen(fens[i]);
            const Value e = reread->evaluate(p);
            moved += e != before[i];
            wrong += std::abs(e) < NNUE_EVAL_LIMIT && tr.forward_float(p) != float(e);
        }
        check(size_t(moved) > fens.size() / 2 && wrong == 0, "trained squares: quantization-aware pass == engine");
        tr.load_from_network(*net, false);
        tr.set_qat(false);
    }
    {
        int wrong = 0; double sum = 0, mx = 0;
        for (size_t i = 0; i < fens.size(); ++i) {
            Position p; p.set_fen(fens[i]);
            const float f = tr.forward_float(p);
            const Value e = reread->evaluate(p);
            const double d = std::abs(double(f) - double(e));
            sum += d; mx = std::max(mx, d);
            if (d > 12.0 && std::abs(e) < 2000) { if (wrong < 3) std::printf("    %s float %.1f int %d\n", fens[i].c_str(), f, int(e)); ++wrong; }
        }
        std::printf("    mean |float-int| %.2f cp, max %.1f, over 12 cp: %d\n", sum / double(fens.size()), mx, wrong);
        check(sum / double(fens.size()) > 0.0, "the plain float pass differs from the engine (reported above)");
    }

    std::printf("bucket tests: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}

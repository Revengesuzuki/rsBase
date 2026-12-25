// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// test_threats: the threat inputs of the NNUE (src/eval/nnue_threats.hpp).
//  1. threat_features() against a plain list made with Position::attackers_to(), on random positions
//  2. colour symmetry: White's inputs in a position equal Black's inputs with the colours reversed
//  3. a net whose threat rows are all zero evaluates exactly like the same net without them
//  4. training with threat inputs, export, saving as v3 and reloading give an identical evaluation, and the trainer's
//     float forward pass agrees with the engine's integer one
//
// Build (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tests/test_threats.cpp $(ls src/*/*.o | grep -v main) -o test_threats -pthread
// Run from engine\. It uses rsengine.rsnnue if it is there.
#include "core/bitboard.hpp"
#include "core/movegen.hpp"
#include "core/position.hpp"
#include "core/zobrist.hpp"
#include "data/nnue_trainer.hpp"
#include "eval/eval.hpp"
#include "eval/nnue.hpp"
#include "eval/nnue_threats.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace rs;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { if (cond) ++g_pass; else { ++g_fail; std::printf("FAIL: %s (line %d)\n", msg, __LINE__); } } while (0)

// positions from random games, as FENs
static std::vector<std::string> random_fens(int games, uint32_t seed) {
    std::mt19937 rng(seed);
    std::vector<std::string> out;
    for (int g = 0; g < games; ++g) {
        Position p;
        p.set_fen(Position::START_FEN);
        std::deque<StateInfo> st;
        for (int ply = 0; ply < 160; ++ply) {
            MoveList ml;
            MoveGen::generate_legal(p, ml);
            if (ml.empty()) break;
            st.emplace_back();
            p.do_move(ml[rng() % ml.size()], st.back());
            if (ply % 3 == 0) out.push_back(p.to_fen());
        }
    }
    return out;
}

// The same inputs from first principles: every pair of occupied squares where attackers_to(target) contains the
// attacker
static std::vector<uint16_t> brute_force(const Position& p, Color persp) {
    std::vector<uint16_t> v;
    const Square ksq = p.king_square(persp);
    for (int a = 0; a < 64; ++a) {
        const Piece pa = p.piece_on(Square(a));
        if (pa == NO_PIECE) continue;
        for (int t = 0; t < 64; ++t) {
            const Piece pt = p.piece_on(Square(t));
            if (pt == NO_PIECE || t == a) continue;
            if (!(p.attackers_to(Square(t)) & (Bitboard(1) << a))) continue;
            v.push_back(uint16_t((NNUE::threat_class(pa, persp) * 12 + NNUE::threat_class(pt, persp)) * 64 +
                                 NNUE::threat_orient(persp, ksq, Square(t))));
        }
    }
    return v;
}

// reverses the colours and flips the board (a1 <-> a8)
static std::string flip_colors(const std::string& fen) {
    std::string board = fen.substr(0, fen.find(' '));
    std::vector<std::string> ranks;
    size_t s = 0;
    for (size_t i = 0; i <= board.size(); ++i)
        if (i == board.size() || board[i] == '/') { ranks.push_back(board.substr(s, i - s)); s = i + 1; }
    std::string out;
    for (int r = int(ranks.size()) - 1; r >= 0; --r) {
        for (char c : ranks[size_t(r)]) out += std::isalpha(static_cast<unsigned char>(c)) ? char(std::isupper(c) ? std::tolower(c) : std::toupper(c)) : c;
        if (r) out += '/';
    }
    const char stm = fen[fen.find(' ') + 1] == 'w' ? 'b' : 'w';
    return out + ' ' + stm + " - - 0 1";
}

// Plays random moves with backtracking and evaluates some plies both through the search's AccumulatorStack and from
// scratch. Returns the number of evaluations that differ; `checked` counts the comparisons.
static int walk_compare(int games, uint32_t seed, int& checked) {
    auto stack = std::make_unique<NNUE::AccumulatorStack>();
    std::mt19937 rng(seed);
    int wrong = 0;
    checked = 0;
    for (int game = 0; game < games; ++game) {
        Position p;
        p.set_fen(Position::START_FEN);
        stack->reset(p);
        std::vector<StateInfo> st(200);
        std::vector<Move> line;
        for (int step = 0; step < 400; ++step) {
            MoveList ml;
            MoveGen::generate_legal(p, ml);
            const bool back = !line.empty() && (ml.empty() || rng() % 4 == 0 || line.size() >= 120);
            if (back) {
                p.undo_move(line.back());
                line.pop_back();
                stack->pop();
            } else {
                if (ml.empty()) break;
                const Move m = ml[rng() % ml.size()];
                p.do_move(m, st[line.size()]);
                stack->push(p, st[line.size()].dirty_piece);
                line.push_back(m);
            }
            if (rng() % 3) continue;
            const Value inc = NNUE::global_network().evaluate(p, stack->top(p));
            const Value full = NNUE::global_network().evaluate(p);
            ++checked;
            if (inc != full) ++wrong;
        }
    }
    return wrong;
}

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    const auto fens = random_fens(60, 7);

    // 1. against the plain list
    int matched = 0, capped = 0, keys_bad = 0;
    for (const auto& f : fens) {
        Position p;
        p.set_fen(f);
        for (Color c : {WHITE, BLACK}) {
            uint16_t buf[NNUE::MAX_THREAT_FEATS];
            const int n = NNUE::threat_features(p.board(), p.pieces(), c, p.king_square(c), buf);
            std::vector<uint16_t> got(buf, buf + n), want = brute_force(p, c);
            if (int(want.size()) > NNUE::MAX_THREAT_FEATS) { ++capped; continue; }
            std::sort(got.begin(), got.end());
            std::sort(want.begin(), want.end());
            if (got == want) ++matched;
            else std::printf("  differs: %s (%s)\n", f.c_str(), c == WHITE ? "white" : "black");
            for (uint16_t x : got) if (x >= NNUE::THREAT_DIM) { CHECK(false, "threat index out of range"); break; }
            // the engine's list of keys gives the same inputs in the same order and is sorted
            uint32_t keys[NNUE::MAX_THREAT_FEATS];
            const int nk = NNUE::threat_keys(p.board(), p.pieces(), keys);
            bool same_keys = nk == n && std::is_sorted(keys, keys + nk);
            const bool mir = file_of(p.king_square(c)) >= FILE_E;
            for (int i = 0; same_keys && i < nk; ++i) same_keys = NNUE::threat_key_index(keys[i], c, mir) == buf[i];
            if (!same_keys) ++keys_bad;
        }
    }
    CHECK(matched == int(fens.size()) * 2 - capped, "threat inputs = brute-force attacker/target pairs");
    std::printf("  %d positions x 2 sides compared (%d over the cap)\n", int(fens.size()), capped);
    CHECK(keys_bad == 0, "threat_keys + threat_key_index = threat_features, keys sorted");
    {
        Position p;
        p.set_fen(Position::START_FEN);
        uint16_t buf[NNUE::MAX_THREAT_FEATS];
        const int n = NNUE::threat_features(p.board(), p.pieces(), WHITE, p.king_square(WHITE), buf);
        CHECK(n == 40, "start position: 40 inputs (20 defended pieces per side)");
    }

    // 2. colour symmetry
    int sym = 0;
    for (const auto& f : fens) {
        Position p, q;
        p.set_fen(f);
        q.set_fen(flip_colors(f));
        uint16_t a[NNUE::MAX_THREAT_FEATS], b[NNUE::MAX_THREAT_FEATS];
        const int na = NNUE::threat_features(p.board(), p.pieces(), WHITE, p.king_square(WHITE), a);
        const int nb = NNUE::threat_features(q.board(), q.pieces(), BLACK, q.king_square(BLACK), b);
        std::vector<uint16_t> va(a, a + na), vb(b, b + nb);
        std::sort(va.begin(), va.end());
        std::sort(vb.begin(), vb.end());
        if (va == vb) ++sym;
    }
    CHECK(sym == int(fens.size()), "White's inputs = Black's inputs in the colour-flipped position");

    // 3. threat rows of zeros change nothing
    NNUE::Network base;
    const bool have_net = base.load("rsengine.rsnnue");
    std::printf("  net: %s\n", have_net ? "rsengine.rsnnue" : "built-in");
    Data::NNUETrainer tr;
    tr.load_from_network(base, false);
    tr.enable_threats();
    NNUE::Network zero;
    tr.export_to_network(zero);
    CHECK(zero.has_threats() && !base.has_threats(), "export carries the threat rows");
    int same = 0;
    for (const auto& f : fens) {
        Position p;
        p.set_fen(f);
        if (base.evaluate(p) == zero.evaluate(p)) ++same;
    }
    CHECK(same == int(fens.size()), "all-zero threat rows: evaluation unchanged");

    // 4. train a small net with threat inputs, export, save, reload
    std::vector<Data::TrainingSampleCompact> samples;
    {
        std::mt19937 rng(11);
        for (const auto& f : fens) {
            Position p;
            p.set_fen(f);
            Data::TrainingSampleCompact s;
            s.fen = f;
            s.has_eval = true;
            // the target is a made-up score that depends on attacked pieces, so the threat rows have something to
            // learn
            uint16_t buf[NNUE::MAX_THREAT_FEATS];
            const Color us = p.side_to_move();
            const int n = NNUE::threat_features(p.board(), p.pieces(), us, p.king_square(us), buf);
            int sc = 0;
            for (int i = 0; i < n; ++i) { const int ac = buf[i] / 64 / 12, tc = buf[i] / 64 % 12; sc += (ac < 6 && tc >= 6) ? 40 : (ac >= 6 && tc < 6) ? -40 : 0; }
            s.eval_cp = int16_t(std::clamp(sc + int(rng() % 21) - 10, -1500, 1500));
            s.result_stm = 0.5f;
            samples.push_back(s);
        }
    }
    Data::NNUETrainer small;
    small.set_ft_dim(64);
    small.init_random(5);
    small.enable_threats();
    Data::NNUETrainConfig cfg;
    cfg.epochs = 6;
    cfg.batch_size = 32;
    cfg.learning_rate = 0.2f;
    cfg.eval_lambda = 1.0f;
    cfg.val_split = 0.1f;
    cfg.threads = 1;
    auto sum = small.train(samples, cfg, false);
    std::printf("  training: loss %.5f -> %.5f (val %.5f -> %.5f)\n", sum.initial_train_loss, sum.final_train_loss,
                sum.initial_val_loss, sum.final_val_loss);
    CHECK(sum.final_train_loss < sum.initial_train_loss, "training with threat inputs lowers the loss");
    NNUE::Network t1, t2;
    small.export_to_network(t1);
    CHECK(t1.has_threats(), "trained net has threat inputs");
    const std::string path = "test_threats.rsnnue";
    CHECK(t1.save(path), "saved v3 file");
    CHECK(t2.load(path) && t2.has_threats() && t2.ft_dim() == 64, "reloaded v3 file");
    CHECK(NNUE::global_network().load(path), "trained net as the engine's net");
    std::remove(path.c_str());
    int equal = 0, close = 0, nonzero = 0;
    Data::NNUETrainer back;
    back.load_from_network(t2, false);
    for (const auto& f : fens) {
        Position p;
        p.set_fen(f);
        const Value a = t1.evaluate(p), b = t2.evaluate(p);
        if (a == b) ++equal;
        const float fl = back.forward_float(p);
        if (std::abs(fl - float(b)) <= 6.0f) ++close;
        if (a != 0) ++nonzero;
    }
    CHECK(equal == int(fens.size()), "reloaded net evaluates identically");
    CHECK(nonzero > 0, "trained net is not all zero");
    std::printf("  float vs integer forward within 6 cp: %d / %d\n", close, int(fens.size()));
    // The rounding of the integer net depends on its weights, and these come from std::normal_distribution, which every
    // C++ library implements in its own way: 96% within 4 cp with libstdc++, 90% with libc++, the largest near 6 cp.
    CHECK(close >= int(fens.size()) * 95 / 100, "trainer float forward agrees with the engine (95% within 6 cp)");

    // 5. The incremental code of the search (AccumulatorStack: lazy piece updates, threat changes from the nearest
    //    computed ply) gives exactly the evaluation from scratch, along random moves with backtracking.
    {
        auto stack = std::make_unique<NNUE::AccumulatorStack>();
        std::mt19937 rng(3);
        int checked = 0, wrong = 0;
        for (int game = 0; game < 40; ++game) {
            Position p;
            p.set_fen(Position::START_FEN);
            stack->reset(p);
            std::vector<StateInfo> st(200);
            std::vector<Move> line;
            for (int step = 0; step < 400; ++step) {
                MoveList ml;
                MoveGen::generate_legal(p, ml);
                const bool back = !line.empty() && (ml.empty() || rng() % 4 == 0 || line.size() >= 120);
                if (back) {
                    p.undo_move(line.back());
                    line.pop_back();
                    stack->pop();
                } else {
                    if (ml.empty()) break;
                    const Move m = ml[rng() % ml.size()];
                    p.do_move(m, st[line.size()]);
                    stack->push(p, st[line.size()].dirty_piece);
                    line.push_back(m);
                }
                if (rng() % 3) continue;   // evaluate only some plies, so that updates cover several moves
                const Value inc = NNUE::global_network().evaluate(p, stack->top(p));
                const Value full = NNUE::global_network().evaluate(p);
                ++checked;
                if (inc != full) ++wrong;
            }
        }
        std::printf("  incremental vs scratch: %d evaluations, %d different\n", checked, wrong);
        CHECK(checked > 1000 && wrong == 0, "incremental threat updates = evaluation from scratch");
    }

    // 6. The same around the limit of MAX_THREAT_FEATS, in crowded positions with more attacker/target pairs than
    //    that and on walks that cross it. Above the limit only the first pairs in threat_features() order count, so
    //    those states are rebuilt.
    {
        auto stack = std::make_unique<NNUE::AccumulatorStack>();
        std::mt19937 rng(11);
        const char* crowded[] = {"k7/1q1q1q1q/q1q1q1q1/8/8/1Q1Q1Q1Q/Q1Q1Q1Q1/7K w - - 0 1",
                                 "k7/qqqqqqqq/8/qqqqqqqq/QQQQQQQQ/8/QQQQQQQQ/7K w - - 0 1"};
        int checked = 0, wrong = 0, over = 0, under = 0;
        for (int game = 0; game < 30; ++game) {
            Position p;
            p.set_fen(crowded[game % 2]);
            stack->reset(p);
            std::vector<StateInfo> st(200);
            std::vector<Move> line;
            for (int step = 0; step < 300; ++step) {
                MoveList ml;
                MoveGen::generate_legal(p, ml);
                const bool back = !line.empty() && (ml.empty() || rng() % 4 == 0 || line.size() >= 60);
                if (back) {
                    p.undo_move(line.back());
                    line.pop_back();
                    stack->pop();
                } else {
                    if (ml.empty()) break;
                    const Move m = ml[rng() % ml.size()];
                    p.do_move(m, st[line.size()]);
                    stack->push(p, st[line.size()].dirty_piece);
                    line.push_back(m);
                }
                if (rng() % 3) continue;
                uint32_t keys[NNUE::MAX_THREAT_FEATS];
                if (NNUE::threat_keys(p.board(), p.pieces(), keys) == NNUE::MAX_THREAT_FEATS) ++over; else ++under;
                const Value inc = NNUE::global_network().evaluate(p, stack->top(p));
                const Value full = NNUE::global_network().evaluate(p);
                ++checked;
                if (inc != full) ++wrong;
            }
        }
        std::printf("  around the cap: %d evaluations (%d at the cap, %d below), %d different\n", checked, over, under, wrong);
        CHECK(over > 100 && under > 100 && wrong == 0, "incremental threat updates = scratch around the input cap");
    }

    // 7. Threat rows limited to the first neurons (NNUETrainer::limit_threat_cols, Network::threat_cols). The other
    //    columns stay 0 through training, the engine updates only the first part, and the result still equals the
    //    evaluation from scratch. Sorting the neurons by threat weight changes no evaluation.
    {
        Data::NNUETrainer lim;
        lim.set_ft_dim(128);
        lim.init_random(9);
        lim.enable_threats();
        lim.limit_threat_cols(64);
        CHECK(lim.threat_cols() == 64, "trainer keeps the limit");
        Data::NNUETrainConfig lc = cfg;
        lc.epochs = 3;
        const auto ls = lim.train(samples, lc, false);
        CHECK(ls.final_train_loss < ls.initial_train_loss, "training with limited threat rows lowers the loss");
        lim.export_to_network(NNUE::global_network());
        CHECK(NNUE::global_network().threat_cols() == 64, "exported net: threat rows end at neuron 64");
        int checked = 0;
        const int wrong = walk_compare(20, 17, checked);
        std::printf("  limited threat rows: %d evaluations, %d different\n", checked, wrong);
        CHECK(checked > 500 && wrong == 0, "limited threat rows: incremental = scratch");
        const std::string lp = "test_threats_lim.rsnnue";
        CHECK(NNUE::global_network().save(lp), "saved limited net");
        auto ref = std::make_unique<NNUE::Network>();
        CHECK(ref->load(lp), "reloaded limited net");
        CHECK(ref->threat_cols() == 64, "reloaded net: threat rows end at neuron 64");
        NNUE::global_network().sort_neurons_by_threats();
        int same = 0;
        for (const auto& f : fens) {
            Position p;
            p.set_fen(f);
            if (NNUE::global_network().evaluate(p) == ref->evaluate(p)) ++same;
        }
        CHECK(same == int(fens.size()), "sorting the neurons by threat weight changes no evaluation");
        CHECK(NNUE::global_network().threat_cols() == 64, "after sorting the threat neurons still come first");

        // A trainer that starts from a limited net must keep the limit. Otherwise it would train all columns and turn
        // the net into a slower full-width one.
        Data::NNUETrainer cont;
        cont.load_from_network(*ref, false);
        CHECK(cont.threat_cols() == 64, "load_from_network keeps the start net's threat limit");
        const std::string fp = "test_threats_lim.rsf";
        Data::NNUETrainer back;
        CHECK(cont.save_float(fp) && back.load_float(fp) && back.threat_cols() == 64, "the limit survives the GPU float file");
        Data::NNUETrainConfig cc = cfg;
        cc.epochs = 1;
        (void)cont.train(samples, cc, false);
        cont.export_to_network(NNUE::global_network());
        CHECK(NNUE::global_network().threat_cols() == 64, "continued training: threat rows still end at neuron 64");
        Data::NNUETrainer full;
        full.load_from_network(NNUE::global_network(), false);
        full.limit_threat_cols(0);
        CHECK(full.threat_cols() == 0, "limit 0 still means all columns");
        std::remove(fp.c_str());
        std::remove(lp.c_str());
    }

    // a net that is saved again keeps its file version, so a v2 net stays readable for older builds
    if (have_net) {
        CHECK(base.save(path), "saved again");
        const auto version = [](const char* file) {
            uint32_t hdr[2] = {0, 0};
            if (FILE* fp = std::fopen(file, "rb")) { if (std::fread(hdr, 4, 2, fp) != 2) hdr[1] = 0; std::fclose(fp); }
            return hdr[1];
        };
        CHECK(version(path.c_str()) != 0 && version(path.c_str()) == version("rsengine.rsnnue"), "the net keeps its file version");
        std::remove(path.c_str());
    }

    std::printf("threat tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

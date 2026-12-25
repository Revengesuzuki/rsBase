// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "../core/io.hpp"
#include "mcts.hpp"
#include "../core/movegen.hpp"
#include "../eval/eval.hpp"
#include <cmath>
#include <random>
#include <thread>
#include <chrono>
#include <iostream>
#include <algorithm>
#include <deque>

namespace rs::AZ {

namespace {

inline WDL flip_wdl(const WDL& w) {
    return WDL{w.loss, w.draw, w.win};
}

inline void atomic_add_double(std::atomic<double>& target, double delta) {
    double old_val = target.load(std::memory_order_relaxed);
    while (!target.compare_exchange_weak(old_val, old_val + delta, std::memory_order_relaxed)) {}
}

} // anonymous namespace

MCTSNode* MCTS::select_child(MCTSNode* node, const MCTSConfig& cfg) const {
    int parent_n = std::max(1, node->visits.load(std::memory_order_relaxed)
                               + node->in_flight.load(std::memory_order_relaxed));
    float sqrt_n = std::sqrt(static_cast<float>(parent_n));
    float parent_q = node->q_value(0.0f);
    float fpu = parent_q - cfg.fpu_reduction;

    MCTSNode* best = nullptr;
    float best_score = -1e30f;

    for (const auto& ch_ptr : node->children) {
        MCTSNode* ch = ch_ptr.get();
        int n = ch->visits.load(std::memory_order_relaxed)
              + ch->in_flight.load(std::memory_order_relaxed);
        // the child's value is from its own side to move, so negate it for the parent
        float q = (n > 0) ? -ch->q_value(cfg.virtual_loss) : fpu;
        float u = cfg.c_puct * ch->prior * sqrt_n / (1.0f + static_cast<float>(n));
        float puct = q + u;
        if (puct > best_score) {
            best_score = puct;
            best = ch;
        }
    }
    return best;
}

WDL MCTS::expand_and_evaluate(MCTSNode* node, const Position& pos, const MCTSConfig& cfg) const {
    std::lock_guard<std::mutex> lock(node->expand_mtx);
    if (node->expanded.load(std::memory_order_acquire)) {
        if (node->is_terminal) return node->terminal_wdl;
        int n = std::max(1, node->visits.load(std::memory_order_relaxed));
        return WDL{
            static_cast<float>(node->win_sum.load(std::memory_order_relaxed) / n),
            static_cast<float>(node->draw_sum.load(std::memory_order_relaxed) / n),
            static_cast<float>(node->loss_sum.load(std::memory_order_relaxed) / n)
        };
    }

    if (pos.is_draw(0)) {
        node->is_terminal = true;
        node->terminal_wdl = {0.0f, 1.0f, 0.0f};
        node->expanded.store(true, std::memory_order_release);
        return node->terminal_wdl;
    }

    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    if (ml.empty()) {
        node->is_terminal = true;
        node->terminal_wdl = pos.in_check() ? WDL{0.0f, 0.0f, 1.0f} : WDL{0.0f, 1.0f, 0.0f};
        node->expanded.store(true, std::memory_order_release);
        return node->terminal_wdl;
    }

    NetworkOutput out = net_.evaluate(pos);

    // optionally mix in the regular evaluation, which sees tactics that a young policy net misses
    WDL eval_wdl = out.wdl;
    if (cfg.nnue_blend > 0.0f) {
        Value nnue_cp = Eval::shown(Eval::evaluate(pos));
        WDL nnue_wdl = Eval::score_to_wdl(nnue_cp, pos.game_ply());
        float a = std::clamp(cfg.nnue_blend, 0.0f, 1.0f);
        eval_wdl.win  = (1.0f - a) * out.wdl.win  + a * nnue_wdl.win;
        eval_wdl.draw = (1.0f - a) * out.wdl.draw + a * nnue_wdl.draw;
        eval_wdl.loss = (1.0f - a) * out.wdl.loss + a * nnue_wdl.loss;
    }

    node->children.reserve(out.policy.size());
    for (const auto& [m, p] : out.policy) {
        node->children.push_back(std::make_unique<MCTSNode>(m, p, node));
    }

    node->expanded.store(true, std::memory_order_release);
    return eval_wdl;
}

void MCTS::apply_dirichlet_noise(MCTSNode* root, float alpha, float eps) const {
    if (root->children.empty() || eps <= 0.0f) return;
    static thread_local std::mt19937 rng(std::random_device{}());
    std::gamma_distribution<float> gamma_dist(alpha, 1.0f);

    std::vector<float> noise(root->children.size());
    float sum = 0.0f;
    for (float& x : noise) {
        x = std::max(1e-6f, gamma_dist(rng));
        sum += x;
    }
    for (size_t i = 0; i < root->children.size(); ++i) {
        float dir = noise[i] / sum;
        root->children[i]->prior = (1.0f - eps) * root->children[i]->prior + eps * dir;
    }
}

void MCTS::backup(MCTSNode* node, WDL leaf_wdl, bool remove_vloss) const {
    WDL cur = leaf_wdl;
    while (node != nullptr) {
        if (remove_vloss)
            node->in_flight.fetch_sub(1, std::memory_order_relaxed);
        node->visits.fetch_add(1, std::memory_order_relaxed);
        atomic_add_double(node->value_sum, double(cur.value()));
        atomic_add_double(node->win_sum,   double(cur.win));
        atomic_add_double(node->draw_sum,  double(cur.draw));
        atomic_add_double(node->loss_sum,  double(cur.loss));
        cur = flip_wdl(cur);
        node = node->parent;
    }
}

MCTSResult MCTS::search(const Position& root_pos, const MCTSConfig& cfg,
                        std::atomic<bool>* external_stop, bool silent) {
    auto start_tp = std::chrono::steady_clock::now();
    MCTSResult result;

    auto root = std::make_unique<MCTSNode>();
    WDL init_wdl = expand_and_evaluate(root.get(), root_pos, cfg);
    backup(root.get(), init_wdl, false);

    if (root->children.empty()) {
        result.root_wdl = init_wdl;
        return result;
    }

    if (cfg.add_dirichlet)
        apply_dirichlet_noise(root.get(), cfg.dirichlet_alpha, cfg.dirichlet_eps);

    std::atomic<int> sims_done{0};
    int num_threads = std::clamp(cfg.threads, 1, 32);

    auto worker_fn = [&]() {
        while (true) {
            if (external_stop && external_stop->load(std::memory_order_relaxed)) break;
            if (cfg.time_limit_ms > 0) {
                auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - start_tp).count();
                if (ms >= cfg.time_limit_ms) break;
            }
            int s = sims_done.fetch_add(1, std::memory_order_relaxed);
            if (cfg.simulations > 0 && s >= cfg.simulations) break;

            Position pos = root_pos;
            // a deque, because growing it never moves the StateInfo objects that Position points at
            std::deque<StateInfo> states;
            MCTSNode* cur = root.get();

            // 1. selection, with virtual loss
            cur->in_flight.fetch_add(1, std::memory_order_relaxed);
            while (cur->expanded.load(std::memory_order_acquire) && !cur->is_terminal && !cur->children.empty()) {
                MCTSNode* next = select_child(cur, cfg);
                if (!next) break;
                states.emplace_back();
                pos.do_move(next->move, states.back());
                cur = next;
                cur->in_flight.fetch_add(1, std::memory_order_relaxed);
            }

            // 2. expansion and evaluation
            WDL leaf_wdl = expand_and_evaluate(cur, pos, cfg);

            // 3. backpropagation, which also removes the virtual loss
            backup(cur, leaf_wdl, true);
        }
    };

    if (num_threads == 1) {
        worker_fn();
    } else {
        std::vector<std::thread> pool;
        pool.reserve(num_threads);
        for (int t = 0; t < num_threads; ++t) pool.emplace_back(worker_fn);
        for (auto& th : pool) th.join();
    }

    // visit distribution and temperature
    int total_child_visits = 0;
    for (const auto& ch : root->children)
        total_child_visits += ch->visits.load(std::memory_order_relaxed);

    result.simulations_done = std::min(sims_done.load(), cfg.simulations > 0 ? cfg.simulations : sims_done.load());
    result.visit_policy.reserve(root->children.size());

    if (cfg.temperature <= 1e-3f || total_child_visits == 0) {
        // greedy: the most visited child
        MCTSNode* best_ch = root->children[0].get();
        int best_v = -1;
        for (const auto& ch : root->children) {
            int v = ch->visits.load(std::memory_order_relaxed);
            float pi = (total_child_visits > 0) ? float(v) / float(total_child_visits) : ch->prior;
            result.visit_policy.emplace_back(ch->move, pi);
            if (v > best_v) { best_v = v; best_ch = ch.get(); }
        }
        result.best_move = best_ch->move;
    } else {
        // sample with a temperature: pi_i is proportional to N_i^(1 / tau)
        std::vector<double> weights(root->children.size());
        double wsum = 0.0;
        double inv_tau = 1.0 / double(cfg.temperature);
        for (size_t i = 0; i < root->children.size(); ++i) {
            int v = root->children[i]->visits.load(std::memory_order_relaxed);
            weights[i] = std::pow(double(std::max(0, v)), inv_tau);
            wsum += weights[i];
        }
        if (wsum <= 0.0) {
            for (size_t i = 0; i < root->children.size(); ++i) {
                weights[i] = 1.0;
                wsum += 1.0;
            }
        }
        for (size_t i = 0; i < root->children.size(); ++i) {
            float pi = static_cast<float>(weights[i] / wsum);
            result.visit_policy.emplace_back(root->children[i]->move, pi);
        }

        static thread_local std::mt19937 rng(std::random_device{}());
        std::discrete_distribution<size_t> dist(weights.begin(), weights.end());
        result.best_move = root->children[dist(rng)]->move;
    }

    // WDL at the root and the principal variation
    int rv = std::max(1, root->visits.load(std::memory_order_relaxed));
    result.root_wdl = WDL{
        static_cast<float>(root->win_sum.load(std::memory_order_relaxed) / rv),
        static_cast<float>(root->draw_sum.load(std::memory_order_relaxed) / rv),
        static_cast<float>(root->loss_sum.load(std::memory_order_relaxed) / rv)
    };
    result.q_value = result.root_wdl.value();

    // the PV follows the most visited children
    MCTSNode* cur = root.get();
    for (int d = 0; d < 16 && !cur->children.empty(); ++d) {
        MCTSNode* best_ch = nullptr;
        int best_v = -1;
        for (const auto& ch : cur->children) {
            int v = ch->visits.load(std::memory_order_relaxed);
            if (v > best_v) { best_v = v; best_ch = ch.get(); }
        }
        if (!best_ch || best_v <= 0) break;
        result.pv.push_back(best_ch->move);
        cur = best_ch;
    }

    if (!silent) {
        auto elapsed = std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::milliseconds>(
                                                std::chrono::steady_clock::now() - start_tp).count());
        int cp = static_cast<int>(std::round(290.0 * std::tan(1.548 * std::clamp(result.q_value, -0.99f, 0.99f))));
        int w = static_cast<int>(std::round(result.root_wdl.win * 1000.0f));
        int d = static_cast<int>(std::round(result.root_wdl.draw * 1000.0f));
        int l = std::max(0, 1000 - w - d);
        uint64_t nps = (uint64_t(result.simulations_done) * 1000ULL) / uint64_t(elapsed);

        std::lock_guard<std::recursive_mutex> io_line_(io_mutex());
        rs::out() << "info depth " << std::max<size_t>(1, result.pv.size())
                  << " score cp " << cp
                  << " wdl " << w << " " << d << " " << l
                  << " nodes " << result.simulations_done
                  << " nps " << nps
                  << " time " << elapsed
                  << " pv";
        for (Move m : result.pv) rs::out() << " " << move_to_uci(m);
        rs::out() << std::endl;
    }

    return result;
}

} // namespace rs::AZ

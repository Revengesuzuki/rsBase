// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "../version.h"
#include "../core/io.hpp"
#include "db/rsdb.hpp"
#include "board/dgt.hpp"
#include "../explain/explain.hpp"
#include "../explain/complexity.hpp"
#include "../explain/score.hpp"
#include "../explain/facts.hpp"
#include "uci.hpp"
#include "../search/strength.hpp"
#include "../search/deep.hpp"
#include "../search/practical.hpp"
#include "../search/tune.hpp"
#include "../core/movegen.hpp"
#include "../core/pgn.hpp"
#include "../eval/eval.hpp"
#include "../eval/simd.hpp"
#include "../book/polyglot.hpp"
#include "../db/pzmine.hpp"
#include "../update/update.hpp"
#include "../tb/syzygy.hpp"
#include "../az/tensor.hpp"
#include "../data/dataset.hpp"
#include "../data/pipeline.hpp"
#include "../gpu/gpu_bridge.hpp"
#include <iostream>
#include <sstream>
#include <chrono>
#include <algorithm>
#include <cctype>

namespace rs::UCI {

Interface::Interface() {
    mcts_cfg_.simulations = 200;
    mcts_cfg_.threads = 1;
    mcts_cfg_.c_puct = 1.5f;
    mcts_cfg_.temperature = 0.0f;
}

Interface::~Interface() {
    cmd_stop();
    join_search_thread();
}

void Interface::join_search_thread() {
    if (search_thread_.joinable())
        search_thread_.join();
}

// UCI: a search with "infinite" may not end before "stop", even when there is nothing left to search, and one with
// "ponder" not before "stop" or "ponderhit"
void Interface::hold_bestmove(const SearchLimits& limits) {
    while ((limits.infinite || (limits.ponder && !ponder_hit_.load(std::memory_order_relaxed))) && !mcts_stop_.load(std::memory_order_relaxed))
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
}

static bool same_text(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}

void Interface::cmd_uci() {
    std::lock_guard<std::recursive_mutex> io_uci_(io_mutex());
    rs::out() << "id name rsengine " RS_VERSION " (" << simd::backend_name()
              << (RS_USE_PEXT ? " + PEXT" : " + MagicBB") << ")\n";
    rs::out() << "id author rsengine\n";
    rs::out() << "option name Hash type spin default 64 min 1 max 32768\n";
    rs::out() << "option name Threads type spin default 1 min 1 max 256\n";
    rs::out() << "option name Ponder type check default false\n";
    rs::out() << "option name Move Overhead type spin default 30 min 0 max 5000\n";
    rs::out() << "option name MultiPV type spin default 1 min 1 max 64\n";
    rs::out() << "option name UCI_Chess960 type check default false\n";
    rs::out() << "option name UCI_LimitStrength type check default false\n";
    rs::out() << "option name UCI_Elo type spin default " << Search::ELO_MAX
              << " min " << Search::ELO_MIN << " max " << Search::ELO_MAX << "\n";
    rs::out() << "option name SearchMode type combo default AlphaBeta var AlphaBeta var MCTS var Hybrid\n";
    rs::out() << "option name EvalMode type combo default NNUE var NNUE var Hybrid var Positional\n";
    rs::out() << "option name UseNNUE type check default true\n";
    rs::out() << "option name NNUEWeight type spin default 70 min 0 max 100\n";
    rs::out() << "option name EvalFile type string default "
              << (default_eval_file_.empty() ? std::string("<builtin>") : default_eval_file_) << "\n";
    rs::out() << "option name OwnBook type check default true\n";
    rs::out() << "option name BookFile type string default <empty>\n";
    rs::out() << "option name SyzygyPath type string default <empty>\n";
    rs::out() << "option name UCI_ShowWDL type check default true\n";
    rs::out() << "option name Language type combo default en var en var tr var es var de var fr var ru var pt-BR var hi var id var fil\n";
    rs::out() << "option name MCTSSimulations type spin default 200 min 1 max 1000000\n";
    rs::out() << "option name CPuct type string default 1.5\n";
    rs::out() << "option name Temperature type string default 0.0\n";
    rs::out() << "option name DirichletNoise type check default false\n";
    rs::out() << "option name Optimizer type combo default Adam var Adam var SGD\n";
    rs::out() << "uciok" << std::endl;
}

void Interface::cmd_setoption(std::istringstream& is) {
    std::string token, name, value;
    is >> token; // "name"
    while (is >> token && token != "value") {
        if (!name.empty()) name += " ";
        name += token;
    }
    while (is >> token) {
        if (!value.empty()) value += " ";
        value += token;
    }

    // UCI: the names and values of options are not case-sensitive
    static constexpr const char* NAMES[] = {
        "Hash", "Threads", "Language", "Ponder", "Move Overhead", "UCI_Chess960", "UCI_LimitStrength", "UCI_Elo",
        "MultiPV", "SearchMode", "EvalMode", "NNUEWeight", "UseNNUE", "EvalFile", "OwnBook", "BookFile", "SyzygyPath",
        "UCI_ShowWDL", "MCTSSimulations", "CPuct", "Temperature", "DirichletNoise", "ComputeBackend", "Optimizer"};
    for (const char* n : NAMES)
        if (same_text(name, n)) { name = n; break; }
    static constexpr const char* VALUES[] = {"true", "false", "MCTS", "Hybrid", "AlphaBeta", "Positional", "Classical",
                                             "NNUE", "Adam", "SGD"};
    if (name != "EvalFile" && name != "BookFile" && name != "SyzygyPath")
        for (const char* v : VALUES)
            if (same_text(value, v)) { value = v; break; }

    if (name == "Hash") {
        const int want = std::stoi(value);
        ab_engine_.set_hash_mb(want);
        const size_t got = ab_engine_.tt().size_mb();
        if (got + 1 < size_t(std::clamp(want, 1, 32768)) / 2)   // rounding down to a power of two can halve the size at
                                                                // most; less than that means that memory ran out
            rs::out() << "info string Hash: not enough memory for " << want << " MB, using " << got << " MB" << std::endl;
    } else if (name == "Threads") {
        int t = std::clamp(std::stoi(value), 1, 256);
        ab_opts_.threads = t;
        mcts_cfg_.threads = t;
        ab_engine_.set_threads(t);
    } else if (name == "Language") {
        Explain::set_language(value);
    } else if (name == "Ponder") {
        ponder_enabled_ = (value == "true");
    } else if (name == "Move Overhead") {
        move_overhead_ = std::clamp(std::stoi(value), 0, 5000);
    } else if (name == "UCI_Chess960") {
        g_chess960 = (value == "true");
    } else if (name == "UCI_LimitStrength") {
        limit_strength_ = (value == "true");
    } else if (name == "UCI_Elo") {
        elo_ = std::clamp(std::stoi(value), Search::ELO_MIN, Search::ELO_MAX);
    } else if (name == "MultiPV") {
        ab_opts_.multi_pv = std::clamp(std::stoi(value), 1, 64);
    } else if (name == "SearchMode") {
        if (value == "MCTS") search_mode_ = SearchMode::MCTS;
        else if (value == "Hybrid") search_mode_ = SearchMode::HYBRID;
        else search_mode_ = SearchMode::ALPHA_BETA;
    } else if (name == "EvalMode") {
        if (value == "Positional" || value == "Classical") Eval::eval_mode = Eval::EvalMode::CLASSICAL;
        else if (value == "Hybrid") Eval::eval_mode = Eval::EvalMode::HYBRID;
        else Eval::eval_mode = Eval::EvalMode::NNUE;
        ab_engine_.clear_hash();
    } else if (name == "NNUEWeight") {
        Eval::nnue_weight = std::clamp(std::stoi(value), 0, 100);
        ab_engine_.clear_hash();
    } else if (name == "UseNNUE") {
        Eval::use_nnue = (value == "true");
        ab_engine_.clear_hash();
    } else if (name == "EvalFile") {
        if (value.empty() || value == "<builtin>") {
            NNUE::global_network().init_default_weights();
            ab_engine_.clear_hash();
            rs::out() << "info string Reset NNUE weights to <builtin>" << std::endl;
        } else {
            if (NNUE::global_network().load(path_arg(value))) {
                ab_engine_.clear_hash();
                rs::out() << "info string Loaded NNUE weights from " << value << std::endl;
                const auto& net = NNUE::global_network();
                if (net.has_threats())
                    rs::out() << "info string NNUE threat inputs reach " << net.threat_cols() << " of " << net.ft_dim()
                              << " neurons" << std::endl;
            } else {
                rs::out() << "info string Failed to load NNUE weights: " << value << std::endl;
            }
        }
    } else if (name == "OwnBook") {
        ab_opts_.use_book = (value == "true");
    } else if (name == "BookFile") {
        if (value.empty() || value == "<empty>") {
            Book::global_book().clear();
        } else {
            if (Book::global_book().load(path_arg(value)))
                rs::out() << "info string Loaded Polyglot book (" << Book::global_book().size() << " entries)" << std::endl;
            else
                rs::out() << "info string Failed to load Polyglot book: " << value << std::endl;
        }
    } else if (name == "SyzygyPath") {
        int n = Syzygy::global_tb().init(value);
        rs::out() << "info string Syzygy TB initialized (" << n << " tables, max_pieces="
                  << Syzygy::global_tb().max_cardinality() << ")" << std::endl;
    } else if (name == "UCI_ShowWDL") {
        ab_opts_.show_wdl = (value == "true");
    } else if (name == "MCTSSimulations") {
        mcts_cfg_.simulations = std::max(1, std::stoi(value));
    } else if (name == "CPuct") {
        mcts_cfg_.c_puct = std::stof(value);
    } else if (name == "Temperature") {
        mcts_cfg_.temperature = std::max(0.0f, std::stof(value));
    } else if (name == "DirichletNoise") {
        mcts_cfg_.add_dirichlet = (value == "true");
    } else if (Tune::set(name, value)) {
        // a search parameter for tests, not listed in the "uci" reply
        if (name == "LmrBase" || name == "LmrDiv") Search::Engine::rebuild_lmr_table();
        ab_engine_.clear_hash();
    } else if (name == "ComputeBackend") {
        if (value == "CUDA_GPU") AZ::DeviceContext::global().backend = AZ::ComputeBackend::CUDA_GPU;
        else if (value == "TPU_XLA") AZ::DeviceContext::global().backend = AZ::ComputeBackend::TPU_XLA;
        else AZ::DeviceContext::global().backend = AZ::ComputeBackend::CPU_SIMD;
        rs::out() << "info string ComputeBackend: " << AZ::DeviceContext::global().name() << std::endl;
    } else if (name == "Optimizer") {
        trainer_cfg_.optimizer = (value == "SGD") ? AZ::OptimizerType::SGD : AZ::OptimizerType::ADAM;
    } else {
        rs::out() << "info string Unknown option: " << name << std::endl;
    }
}

void Interface::cmd_position(std::istringstream& is) {
    std::string token, fen;
    is >> token;

    if (token == "startpos") {
        fen = Position::START_FEN;
        is >> token; // the optional word "moves"
    } else if (token == "fen") {
        while (is >> token && token != "moves") {
            if (!fen.empty()) fen += " ";
            fen += token;
        }
    } else {
        return;
    }

    if (!pos_.set_fen(fen)) {
        rs::out() << "info string ERROR: illegal or malformed FEN, using start position: " << fen << std::endl;
        return;
    }

    if (token == "moves") {
        while (is >> token) {
            Move m = pos_.parse_uci_move(token);
            if (m == MOVE_NONE) {
                // the moves after it belong to another position
                rs::out() << "info string ERROR: illegal move " << token << ", the rest of the line is ignored" << std::endl;
                break;
            }
            pos_.do_move_internal(m);
        }
    }
}

void Interface::cmd_go(std::istringstream& is) {
    cmd_stop();
    join_search_thread();
    // cleared here and not in the search thread, where a "stop" right after this "go" would be lost
    ab_engine_.arm();
    deep_stop_.store(false);
    mcts_stop_.store(false, std::memory_order_relaxed);
    ponder_hit_.store(false, std::memory_order_relaxed);

    SearchLimits limits;
    limits.move_overhead = move_overhead_;
    Search::DeepConfig deep;
    bool deep_mode = false;
    Search::PracticalConfig practical;
    bool practical_mode = false;

    static constexpr const char* KEYWORDS[] = {"wtime", "btime", "winc", "binc", "movestogo", "depth", "nodes",
                                               "movetime", "mate", "infinite", "ponder", "deep", "practical"};
    std::string token;
    bool have_token = false;   // the token that ended a list of searchmoves is still to be read
    while (have_token || is >> token) {
        have_token = false;
        // Deep Analysis: "go deep [movetime <ms>] [lines <n>] [size <n>]", see search/deep.hpp
        if (token == "deep")       { deep_mode = true; continue; }
        if (deep_mode && token == "lines") { is >> deep.root_lines; continue; }
        if (deep_mode && token == "size")  { is >> deep.max_size; continue; }
        // Practical chances: "go practical [elo <n>] [movetime <ms>] [lines <n>]", see search/practical.hpp
        if (token == "practical")  { practical_mode = true; continue; }
        if (practical_mode && token == "lines") { is >> practical.lines; continue; }
        if (practical_mode && token == "elo")   { is >> practical.elo; continue; }
        if (token == "wtime")      { is >> limits.time[WHITE]; limits.time_given = true; }
        else if (token == "btime") { is >> limits.time[BLACK]; limits.time_given = true; }
        else if (token == "winc")  is >> limits.inc[WHITE];
        else if (token == "binc")  is >> limits.inc[BLACK];
        else if (token == "movestogo") is >> limits.movestogo;
        else if (token == "depth") is >> limits.depth;
        else if (token == "nodes") is >> limits.nodes;
        else if (token == "movetime") is >> limits.movetime;
        else if (token == "mate")  is >> limits.mate;
        else if (token == "infinite") limits.infinite = true;
        else if (token == "ponder")   limits.ponder = true;
        else if (token == "searchmoves") {   // moves in UCI notation up to the next keyword
            while (is >> token) {
                if (std::find(std::begin(KEYWORDS), std::end(KEYWORDS), token) != std::end(KEYWORDS)) {
                    have_token = true;
                    break;
                }
                Move m = pos_.parse_uci_move(token);
                if (m != MOVE_NONE) limits.searchmoves.push_back(m);
            }
        }
    }

    Position root_copy = pos_;
    SearchMode mode = search_mode_;

    if (deep_mode) {
        deep.movetime = limits.infinite ? 0 : limits.movetime;
        search_thread_ = SearchThread([this, root_copy, deep]() {
            Search::DeepAnalysis da;
            const Move m = da.run(ab_engine_, root_copy, deep, ab_opts_, deep_stop_, [](const std::string& block) {
                std::lock_guard<std::recursive_mutex> io_block_(io_mutex());   // print the whole tree in one piece
                rs::out() << block << std::endl;
            });
            std::lock_guard<std::recursive_mutex> io_line_(io_mutex());
            rs::out() << "bestmove " << move_to_uci(m) << std::endl;
        });
        return;
    }

    if (practical_mode) {
        practical.movetime = limits.movetime;
        practical.depth = limits.depth;
        search_thread_ = SearchThread([this, root_copy, practical]() {
            const auto report = std::make_unique<Search::PracticalReport>();
            const Move m = report->run(ab_engine_, root_copy, practical, ab_opts_, deep_stop_, [](const std::string& block) {
                std::lock_guard<std::recursive_mutex> io_block_(io_mutex());
                rs::out() << block << std::endl;
            });
            std::lock_guard<std::recursive_mutex> io_line_(io_mutex());
            rs::out() << "bestmove " << move_to_uci(m) << std::endl;
        });
        return;
    }

    // Limited strength (UCI_LimitStrength): a shallower search over a few lines, then a pick among the moves close to
    // the best. Not used for "go infinite", which is analysis.
    if (limit_strength_ && !limits.infinite) {
        const Search::StrengthPlan plan = Search::plan_for_elo(elo_, strength_rng_);
        limits.depth = limits.depth > 0 ? std::min(limits.depth, plan.depth) : plan.depth;
        limits.nodes = limits.nodes > 0 ? std::min<uint64_t>(limits.nodes, plan.nodes) : plan.nodes;
        Search::SearchOptions opts = ab_opts_;
        opts.multi_pv = std::max(opts.multi_pv, plan.multi_pv);
        opts.independent_lines = true;
        search_thread_ = SearchThread([this, root_copy, limits, opts, plan]() {
            Search::SearchResult res = ab_engine_.search(root_copy, limits, opts, false);
            const Move m = Search::pick_move(res, plan, strength_rng_);
            hold_bestmove(limits);
            std::lock_guard<std::recursive_mutex> io_line_(io_mutex());
            rs::out() << "bestmove " << move_to_uci(m) << std::endl;
        });
        return;
    }

    search_thread_ = SearchThread([this, root_copy, limits, mode]() {
        if (mode == SearchMode::MCTS || mode == SearchMode::HYBRID) {
            AZ::MCTSConfig cfg = mcts_cfg_;
            cfg.nnue_blend = (mode == SearchMode::HYBRID) ? 0.5f : 0.0f;
            if (limits.nodes > 0) cfg.simulations = static_cast<int>(limits.nodes);
            if (limits.movetime > 0) cfg.time_limit_ms = limits.movetime;

            AZ::MCTS mcts(AZ::global_resnet());
            AZ::MCTSResult res = mcts.search(root_copy, cfg, &mcts_stop_, false);
            hold_bestmove(limits);
            std::lock_guard<std::recursive_mutex> io_line_(io_mutex());
            rs::out() << "bestmove " << move_to_uci(res.best_move);
            if (res.pv.size() >= 2)
                rs::out() << " ponder " << move_to_uci(res.pv[1]);
            rs::out() << std::endl;
        } else {
            Search::SearchResult res = ab_engine_.search(root_copy, limits, ab_opts_, false);
            hold_bestmove(limits);
            std::lock_guard<std::recursive_mutex> io_line_(io_mutex());
            rs::out() << "bestmove " << move_to_uci(res.best_move);
            if (res.ponder_move.is_ok())
                rs::out() << " ponder " << move_to_uci(res.ponder_move);
            rs::out() << std::endl;
        }
    });
}

void Interface::cmd_stop() {
    deep_stop_.store(true);
    ab_engine_.stop();
    mcts_stop_.store(true, std::memory_order_relaxed);
}

void Interface::cmd_ponderhit() {
    ponder_hit_.store(true, std::memory_order_relaxed);
    ab_engine_.ponderhit();
}

void Interface::cmd_bench(int depth) {
    static constexpr const char* BENCH_FENS[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8"
    };

    ab_engine_.arm();
    auto t0 = std::chrono::steady_clock::now();
    uint64_t total_nodes = 0;

    for (const char* fen : BENCH_FENS) {
        Position p;
        p.set_fen(fen);
        SearchLimits lim;
        lim.depth = depth;
        ab_engine_.clear_hash();
        auto res = ab_engine_.search(p, lim, ab_opts_, true);
        total_nodes += res.nodes;
        rs::out() << "info string Bench [" << move_to_uci(res.best_move)
                  << "] score=" << res.score << " nodes=" << res.nodes << "\n";
    }

    auto elapsed = std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::steady_clock::now() - t0).count());
    rs::out() << "===========================\n";
    rs::out() << "Total time (ms) : " << elapsed << "\n";
    rs::out() << "Nodes searched  : " << total_nodes << "\n";
    rs::out() << "Nodes/second    : " << (total_nodes * 1000ULL) / uint64_t(elapsed) << std::endl;
}

void Interface::cmd_selfplay(std::istringstream& is) {
    int games = 1;
    int sims = 16;
    is >> games;
    if (is >> sims) trainer_cfg_.selfplay_sims = std::max(4, sims);
    else trainer_cfg_.selfplay_sims = 16;

    AZ::Trainer trainer(AZ::global_resnet(), replay_buffer_, trainer_cfg_);
    for (int g = 0; g < games; ++g) {
        trainer.run_self_play_game(true);
    }
}

void Interface::cmd_train(std::istringstream& is) {
    int steps = 5;
    is >> steps;
    if (replay_buffer_.size() == 0) {
        rs::out() << "info string Replay buffer empty; generating 1 self-play game first..." << std::endl;
        AZ::Trainer sp(AZ::global_resnet(), replay_buffer_, trainer_cfg_);
        sp.run_self_play_game(true);
    }

    AZ::Trainer trainer(AZ::global_resnet(), replay_buffer_, trainer_cfg_);
    for (int s = 1; s <= steps; ++s) {
        auto loss = trainer.train_step();
        rs::out() << "info string Train step " << s << "/" << steps
                  << " total_loss=" << loss.total_loss
                  << " policy_loss=" << loss.policy_loss
                  << " value_loss=" << loss.value_loss
                  << " l2_loss=" << loss.l2_loss << std::endl;
    }
}

void Interface::cmd_pgn(std::istringstream& is) {
    std::string filepath;
    std::getline(is >> std::ws, filepath);
    auto games = PGN::parse_file(filepath);
    rs::out() << "info string Parsed " << games.size() << " PGN game(s) from " << filepath << std::endl;
    if (!games.empty()) {
        pos_.set_fen(games[0].start_fen);
        for (Move m : games[0].moves) pos_.do_move_internal(m);
        rs::out() << "info string Loaded game 1 (" << games[0].moves.size() << " plies, result="
                  << games[0].result << ")" << std::endl;
    }
}

void Interface::cmd_datasets(std::istringstream& is) {
    std::string which = "all";
    std::string filter;
    std::string tok;
    if (is >> tok) {
        if (tok == "filter") {
            is >> filter;
        } else {
            which = tok;
            while (is >> tok) {
                if (tok == "filter") is >> filter;
            }
        }
    }

    rs::out() << "info string Zstd backend: " << Data::ZstdLineReader::backend_info() << "\n";

    if (which == "lichess" || which == "all") {
        auto std_list = Data::discover_lichess_standard(filter);
        auto bc_list  = Data::discover_lichess_broadcast(filter);
        rs::out() << "info string Lichess Standard Rated (.pgn.zst): " << std_list.size() << " monthly dumps\n";
        for (size_t i = 0; i < std::min<size_t>(5, std_list.size()); ++i)
            rs::out() << "  " << std_list[i].url_or_path << "\n";
        rs::out() << "info string Lichess Broadcast GM (.pgn.zst)  : " << bc_list.size() << " monthly dumps\n";
        for (size_t i = 0; i < std::min<size_t>(5, bc_list.size()); ++i)
            rs::out() << "  " << bc_list[i].url_or_path << "\n";
        rs::out() << "info string Lichess Cloud Evals              : " << Data::lichess_eval_entry().url_or_path << "\n";
        rs::out() << "info string Lichess Puzzles                  : " << Data::lichess_puzzle_entry().url_or_path << "\n";
    }

    if (which == "pgnmentor" || which == "all") {
        auto pm_list = Data::discover_pgnmentor(filter);
        size_t players = 0, openings = 0, events = 0;
        for (const auto& e : pm_list) {
            if (e.category == "players") players++;
            else if (e.category == "openings") openings++;
            else if (e.category == "events") events++;
        }
        rs::out() << "info string PGN Mentor (.zip/.pgn): " << pm_list.size() << " collections (players="
                  << players << ", openings=" << openings << ", events=" << events << ")\n";
        for (size_t i = 0; i < std::min<size_t>(10, pm_list.size()); ++i)
            rs::out() << "  [" << pm_list[i].category << "] " << pm_list[i].url_or_path << "\n";
    }
    rs::out() << std::flush;
}

void Interface::cmd_ingest(std::istringstream& is) {
    std::string src;
    if (!(is >> src)) {
        rs::out() << "info string Usage: ingest <pgnmentor|lichess_standard|lichess_broadcast|lichess_eval|lichess_puzzle|file <path>|all> "
                     "[filter <str>] [max_files <N>] [max_games <N>] [max_positions <N>] [min_elo <N>] [min_depth <N>] [pv_plies <N>] [pv_lines <N>] [pv_keep <0-1>] [stride <N>] [min_ply <N>] "
                     "[book <out.bin>] [book_ply <N>] [min_book_games <N>] "
                     "[nnue <out.rsnnue>] [epochs <N>] [batch_size <N>] [lr <float>] [eval_lambda <float>] [threads <N>] [ft_dim <N>] [threats] [threat_cols <N>] [buckets] [squares] [heads_only] [qat] [scratch] "
                     "[az <out.rsaz>] [az_steps <N>] [keep_cache]" << std::endl;
        return;
    }

    Data::IngestConfig cfg;
    if (src == "pgnmentor")              cfg.source = Data::SourceSelector::PGNMENTOR;
    else if (src == "lichess_standard")  cfg.source = Data::SourceSelector::LICHESS_STANDARD;
    else if (src == "lichess_broadcast") cfg.source = Data::SourceSelector::LICHESS_BROADCAST;
    else if (src == "lichess_eval")      cfg.source = Data::SourceSelector::LICHESS_EVAL;
    else if (src == "lichess_puzzle")    cfg.source = Data::SourceSelector::LICHESS_PUZZLE;
    else if (src == "all")               cfg.source = Data::SourceSelector::ALL;
    else if (src == "file") {
        cfg.source = Data::SourceSelector::LOCAL_PATH;
        is >> cfg.local_path;
    } else {
        rs::out() << "info string Unknown ingest source: " << src << std::endl;
        return;
    }

    std::string tok;
    while (is >> tok) {
        if (tok == "filter")              is >> cfg.filter;
        else if (tok == "max_files")      is >> cfg.max_files;
        else if (tok == "max_games")      is >> cfg.max_games;
        else if (tok == "max_positions")  is >> cfg.max_positions;
        else if (tok == "min_elo")        is >> cfg.pgn_filter.min_elo;
        else if (tok == "min_plies")      is >> cfg.pgn_filter.min_plies;
        else if (tok == "stride")         is >> cfg.pgn_filter.sample_stride;   // PGN: use every Nth position (default 2)
        else if (tok == "min_ply")        is >> cfg.pgn_filter.sample_min_ply;  // PGN: skip the first N plies (default 8)
        else if (tok == "min_depth")      is >> cfg.min_eval_depth;   // JSONL: minimum depth of an eval (default 18)
        else if (tok == "pv_plies")       is >> cfg.pv_plies;         // JSONL: also use positions up to N plies along
                                                                      // each PV (default 0 = off)
        else if (tok == "pv_lines")       is >> cfg.pv_lines;        // JSONL: PVs to follow per position, 1-5 (default 1)
        else if (tok == "pv_keep")        is >> cfg.pv_keep;      // JSONL: share of PV positions to keep, 0-1 (default 1)
        else if (tok == "book")           is >> cfg.book_out;
        else if (tok == "book_ply")       is >> cfg.book_cfg.max_ply;
        else if (tok == "min_book_games") is >> cfg.book_cfg.min_games;
        else if (tok == "nnue")           is >> cfg.nnue_out;
        else if (tok == "pack_out")       is >> cfg.pack_out;               // write the positions for the GPU trainer
                                                                            // and train nothing
        else if (tok == "epochs")         is >> cfg.nnue_cfg.epochs;
        else if (tok == "batch_size")     is >> cfg.nnue_cfg.batch_size;
        else if (tok == "lr")             is >> cfg.nnue_cfg.learning_rate;
        else if (tok == "lr_end")         is >> cfg.nnue_cfg.lr_end;    // let the rate fall to this value (0 = constant)
        else if (tok == "eval_lambda")    is >> cfg.nnue_cfg.eval_lambda;
        else if (tok == "threads")        is >> cfg.nnue_cfg.threads;   // training threads (0 = automatic)
        else if (tok == "ft_dim")         is >> cfg.nnue_cfg.ft_dim;    // width of the net: 256, 512, 768 or 1024
        else if (tok == "threats")        cfg.nnue_cfg.threats = true;  // add threat inputs (eval/nnue_threats.hpp)
        else if (tok == "threat_cols")    is >> cfg.nnue_cfg.threat_cols;   // threat rows reach only the first N neurons
        else if (tok == "buckets")        cfg.nnue_cfg.out_buckets = true;  // NNUE::OUT_BUCKETS output heads
        else if (tok == "squares")        cfg.nnue_cfg.squares = true;      // squares of the layer 1 sums for layer 2
        else if (tok == "heads_only")     cfg.nnue_cfg.freeze_ft = true;    // train only L1, L2 and the output layer,
                                                                            // and keep the feature transformer
        else if (tok == "qat")            cfg.nnue_cfg.qat = true;          // quantization-aware training, with the
                                                                            // engine's exact integer arithmetic
        else if (tok == "no_qat")         cfg.nnue_cfg.qat = false;         // the default
        else if (tok == "scratch")        cfg.nnue_cfg.warm_start = false;
        else if (tok == "az")             is >> cfg.az_out;
        else if (tok == "az_steps")       is >> cfg.az_steps;
        else if (tok == "keep_cache")     cfg.keep_cache = true;
        else if (tok == "cache_dir")      is >> cfg.cache_dir;
    }

    // scores from the old net are no longer valid
    auto report = Data::DataPipeline::run(cfg, &replay_buffer_, true);
    if (report.nnue_saved) {
        ab_engine_.clear_hash();
    }
}

void Interface::process_line(const std::string& line) {
    // A malformed command (e.g. "setoption name Hash value abc") must not end the engine.
    try {
        process_line_unchecked(line);
    } catch (const std::exception& e) {
        rs::out() << "info string ERROR: could not process command (" << e.what() << "): " << line << std::endl;
    }
}

void Interface::process_line_unchecked(const std::string& line) {
    std::istringstream is(line);
    std::string cmd;
    if (!(is >> cmd)) return;

    // These use the hash table, the histories or the network of a running search, or replace them. "bench" during a
    // search freed the memory the search was working in.
    for (const char* c : {"bench", "pzmine", "selfplay", "train", "pgn", "datasets", "gpu", "ingest"})
        if (cmd == c) {
            cmd_stop();
            join_search_thread();
        }

    if (cmd == "uci") {
        cmd_uci();
    } else if (cmd == "isready") {
        rs::out() << "readyok" << std::endl;
    } else if (cmd == "ucinewgame") {
        cmd_stop();
        join_search_thread();
        ab_engine_.clear_hash();
        pos_.set_fen(Position::START_FEN);
    } else if (cmd == "setoption") {
        // Options such as Hash, Threads or EvalFile replace data that a running search is using, so end the search
        // first.
        cmd_stop();
        join_search_thread();
        cmd_setoption(is);
    } else if (cmd == "position") {
        cmd_position(is);
    } else if (cmd == "go") {
        cmd_go(is);
    } else if (cmd == "stop") {
        cmd_stop();
        join_search_thread();
    } else if (cmd == "ponderhit") {
        cmd_ponderhit();
    } else if (cmd == "gamestate") {
        // not part of UCI: tells match tools whether the game is over
        MoveList ml;
        MoveGen::generate_legal(pos_, ml);
        const char* st = "ongoing";
        if (ml.empty())                          st = pos_.in_check() ? "checkmate" : "stalemate";
        else if (pos_.is_insufficient_material()) st = "draw_material";
        else if (pos_.is_fifty_move_draw())       st = "draw_fifty";
        else if (pos_.is_repetition(0))           st = "draw_repetition";
        rs::out() << "gamestate " << st << " stm " << (pos_.side_to_move() == WHITE ? "w" : "b") << std::endl;
    } else if (cmd == "d") {
        rs::out() << pos_.pretty() << std::flush;
    } else if (cmd == "explain" || cmd == "describe") {
        // the comment on a move or position (src/explain), as one line; it may run short searches of its own
        std::string rest;
        std::getline(is, rest);
        rs::out() << Explain::handle_command(cmd, rest) << std::endl;
    } else if (cmd == "walk") {
        // the engine's line in words, move by move (src/explain), as one line
        std::string rest;
        std::getline(is, rest);
        rs::out() << Explain::walk_line(rest) << std::endl;
    } else if (cmd == "verdict") {
        // the verdict on a score (src/explain/score): its band and a sentence, without a search
        std::string rest;
        std::getline(is, rest);
        rs::out() << Explain::verdict_command(rest) << std::endl;
    } else if (cmd == "facts") {
        // the facts behind the comment on a move (src/explain/facts), with the same arguments; for tests and
        // debugging
        std::string rest;
        std::getline(is, rest);
        rs::out() << Explain::Facts::facts_command(rest) << std::endl;
    } else if (cmd == "complexity") {
        // how hard each position of a game is (src/explain/complexity), as one line
        std::string rest;
        std::getline(is, rest);
        rs::out() << Explain::complexity_command(rest) << std::endl;
    } else if (cmd == "eval") {
        Value active = Eval::shown(Eval::evaluate(pos_));
        Value nnue   = NNUE::global_network().evaluate(pos_);
        WDL wdl = Eval::score_to_wdl(active, pos_);
        auto az = AZ::global_resnet().evaluate(pos_);
        rs::out() << Eval::trace_eval(pos_);
        rs::out() << "Active Eval        : " << active << " cp (W=" << wdl.win << " D=" << wdl.draw << " L=" << wdl.loss << ")\n";
        rs::out() << "NNUE (HalfKAv2_hm) : " << nnue << " cp ("
                  << (NNUE::global_network().is_external() ? "external" : "builtin") << ")\n";
        rs::out() << "AlphaZero ResNet   : W=" << az.wdl.win << " D=" << az.wdl.draw << " L=" << az.wdl.loss
                  << " (V=" << az.wdl.value() << ")\n";
        rs::out() << "Compute Backend    : " << AZ::DeviceContext::global().name() << std::endl;
    } else if (cmd == "perft") {
        int depth = 4;
        is >> depth;
        auto t0 = std::chrono::steady_clock::now();
        uint64_t nodes = MoveGen::perft_divide(pos_, depth);
        auto ms = std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - t0).count());
        rs::out() << "Time: " << ms << " ms (" << (nodes * 1000ULL / uint64_t(ms)) << " nps)" << std::endl;
    } else if (cmd == "bench") {
        // "bench" searches to depth 7 and gives the reference node count; "bench 13" takes longer and is better for
        // measuring speed
        int d = 7;
        if (!(is >> d) || d < 1 || d > 40) d = 7;
        cmd_bench(d);
    } else if (cmd == "pzmine") {   // pzmine <games.pgn> <puzzles.csv> [nodes per position]
        std::string in, csv;
        uint64_t nodes = 100000;
        is >> in >> csv >> nodes;
        if (csv.empty()) { rs::out() << "info string usage: pzmine <games.pgn> <puzzles.csv> [nodes]" << std::endl; return; }
        db::MineStats st;
        std::string err;
        if (!db::mine_puzzles(in, csv, nodes ? nodes : 100000, std::cout, st, err)) rs::out() << "info string " << err << std::endl;
        else rs::out() << "info string pzmine: " << st.games << " games, " << st.positions << " positions, " << st.puzzles << " puzzles in " << csv << ", " << st.too_short << " games too short" << std::endl;
    } else if (cmd == "update") {   // the app's update from GitHub Releases (src/update/update.hpp)
        std::string rest;
        std::getline(is, rest);
        std::ostringstream answer;
        Update::command(rest, answer);
        rs::out() << answer.str() << std::flush;
    } else if (cmd == "selfplay") {
        cmd_selfplay(is);
    } else if (cmd == "train") {
        cmd_train(is);
    } else if (cmd == "pgn") {
        cmd_pgn(is);
    } else if (cmd == "datasets") {
        cmd_datasets(is);
    } else if (cmd == "gpu") {   // data exchange with the GPU trainer (docs/KAGGLE_GPU_TRAINING.md)
        std::string rest;
        std::getline(is, rest);
        if (!GPU::command(rest))
            std::cout << "info string usage: gpu export <net.rsnnue> <out.rsf> [buckets] | gpu import <in.rsf> <out.rsnnue>"
                         " | gpu reference <in.rsf> <data.rspack> <n> <out.f32> | gpu info <data.rspack>" << std::endl;
    } else if (cmd == "ingest") {
        cmd_ingest(is);
    } else if (cmd == "quit") {
        cmd_stop();
        join_search_thread();
    } else {
        // Report unknown commands. If a misspelled "setoption" were dropped silently, a training run could start from
        // the wrong network.
        rs::out() << "info string Unknown command: " << cmd << std::endl;
    }
}

void Interface::loop() {
    std::string line;
    bool first = true;
    while (std::getline(std::cin, line)) {
        // Windows PowerShell can put a UTF-8 byte order mark before the first piped line, and CRLF input leaves a
        // '\r' at the end. Either would make the command unknown.
        if (first && line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3);
        first = false;
        // cmd.exe also leaves a space at the end of every line that `echo` writes into a pipe.
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line == "quit") {
            cmd_stop();
            join_search_thread();
            break;
        }
        if (line == "dgt") {
            // from here on this process only reads a DGT board for the app (src/board/dgt.cpp)
            cmd_stop();
            join_search_thread();
            rs::dgt::run(std::cin, std::cout);
            break;
        }
        if (line == "rsdb") {
            // from here on this process is the database core and not a chess engine
            cmd_stop();
            join_search_thread();
            rs::db::run(std::cin, std::cout);
            break;
        }
        process_line(line);
    }
}

} // namespace rs::UCI

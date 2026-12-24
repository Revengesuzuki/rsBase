// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// rsengine datagen: self-play training data for the NNUE (Windows, Linux, macOS)
//
// Plays games against itself from random openings, searches every position with a node limit and writes the games as
// PGN. Every move carries rsengine's evaluation as a "{[%eval 0.31]}" comment, as on Lichess, and the game ends with
// its real result. The training pipeline reads such a file and mixes the two targets (eval_lambda * eval + (1 -
// eval_lambda) * result), so the net learns both from rsengine's search and from how the games ended.
//
//   datagen <out.pgn> [positions N] [nodes N] [depth N] [threads N] [seed N] [random_plies N]
//                     [hash MB] [open_cp N] [net file.rsnnue]
//   rsengine: ingest file <out.pgn> nnue new.rsnnue epochs 4 stride 1
//
// The file is opened for appending and written one finished game at a time. A run can be stopped at any moment
// (Ctrl+C, or the file "<out.pgn>.stop" for a clean stop after the games in progress) and continued later with the
// same command; only unfinished games are lost. "positions" is the size the file should reach, and what is already
// there counts. Without "seed" every run picks a new random seed, so a continued run does not repeat games.
//
// The older form "datagen <out.jsonl> [positions] [depth] [seed] [random_plies]" writes the JSONL format of the
// Lichess cloud evaluations, with evals but without game results.

#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "core/movegen.hpp"
#include "core/pgn.hpp"
#include "eval/eval.hpp"
#include "eval/nnue.hpp"
#include "search/search.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <unistd.h>
#endif

using namespace rs;

namespace {

struct Config {
    std::string out_path;
    bool        jsonl        = false;
    long long   positions    = 1000000;   // evaluated positions to write; the trainer filters some of them out
    uint64_t    nodes        = 5000;      // node limit per move (0 = depth only)
    int         depth        = 0;         // depth limit (0 = none; with nodes 0 the default is 7)
    int         threads      = 1;         // games played at the same time, with one search thread each
    uint32_t    seed         = 0;
    bool        seed_given   = false;
    int         random_plies = 8;         // random moves at the start (8 +- 1)
    int         hash_mb      = 16;        // per game thread
    int         open_cp      = 300;       // a game is dropped when its first search is outside +-open_cp
    std::string net;                      // NNUE file (empty = rsengine.rsnnue next to datagen or in the current folder)
};

// A game ends early when the searches of both sides have agreed for a while.
constexpr int WIN_CP        = 1500;  // |eval| at least this for WIN_PLIES plies in a row: won
constexpr int WIN_PLIES     = 6;
constexpr int DRAW_CP       = 8;     // |eval| at most this for DRAW_PLIES plies in a row, from DRAW_FROM_PLY on: draw
constexpr int DRAW_PLIES    = 10;
constexpr int DRAW_FROM_PLY = 60;
constexpr int MAX_PLIES     = 500;

std::atomic<long long> g_written{0};
std::atomic<long long> g_games{0};
std::atomic<long long> g_dropped{0};
std::atomic<long long> g_res[3] = {0, 0, 0};   // white wins, draws, black wins
std::atomic<bool>      g_stop{false};
std::mutex             g_out_mutex;

bool file_exists(const std::string& p) {
    std::ifstream f(p);
    return bool(f);
}

void lower_priority() {
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
#else
    if (nice(10) == -1) { /* not fatal */ }
#endif
}

// "[%eval 0.31]" or "[%eval #3]" from White's point of view, as Lichess writes it
std::string eval_comment(Value white_score) {
    char buf[48];
    if (std::abs(white_score) >= VALUE_MATE_IN_MAX_PLY) {
        const int plies = VALUE_MATE - std::abs(white_score);
        const int moves = (plies + 1) / 2;
        std::snprintf(buf, sizeof buf, "{[%%eval #%s%d]}", white_score < 0 ? "-" : "", std::max(1, moves));
    } else {
        std::snprintf(buf, sizeof buf, "{[%%eval %.2f]}", double(white_score) / 100.0);
    }
    return buf;
}

// Plays one game. Returns false when the game was dropped (unbalanced opening, or no legal move right away).
// result_white: 1 = White won, 0 = draw, -1 = Black won.
bool play_game(Search::Engine& engine, std::mt19937& rng, const Config& cfg,
               std::string& pgn_out, long long& evals_out) {
    Position pos;
    pos.set_fen(Position::START_FEN);
    engine.clear_hash();

    std::vector<std::string> sans;           // SAN of every move
    std::vector<std::string> comments;       // eval comment after each move ("" = none)
    sans.reserve(160);
    comments.reserve(160);

    // 1. random opening
    const int rp = std::max(0, cfg.random_plies + int(rng() % 3) - 1);
    for (int i = 0; i < rp; ++i) {
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        if (ml.empty()) return false;
        const Move m = ml[int(rng() % uint32_t(ml.size()))];
        sans.push_back(PGN::move_to_san(pos, m));
        comments.emplace_back();
        pos.do_move_internal(m);
    }

    Search::SearchOptions opts;
    opts.threads    = 1;
    opts.hash_mb    = cfg.hash_mb;
    opts.use_book   = false;
    opts.use_syzygy = false;
    opts.show_wdl   = false;

    int result_white = 0;
    bool decided = false;
    int win_run = 0, win_sign = 0, draw_run = 0;
    long long evals = 0;

    // 2. self-play
    for (int ply = 0; ply < MAX_PLIES; ++ply) {
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        if (ml.empty()) {
            if (ply == 0) return false;
            result_white = pos.in_check() ? (pos.side_to_move() == WHITE ? -1 : 1) : 0;
            decided = true;
            break;
        }
        if (pos.is_draw(0)) { result_white = 0; decided = true; break; }

        SearchLimits lim;
        lim.nodes = cfg.nodes;
        lim.depth = cfg.depth;
        const Search::SearchResult res = engine.search(pos, lim, opts, true);
        if (!res.best_move.is_ok()) return false;

        const Value sc = res.score;   // for the side to move
        const Value white_sc = (pos.side_to_move() == WHITE) ? sc : Value(-sc);

        if (ply == 0 && std::abs(sc) > cfg.open_cp) return false;   // the random opening is too unbalanced

        // the eval belongs to the position before this move, that is, after the previous one
        if (!comments.empty()) {
            comments.back() = eval_comment(white_sc);
            ++evals;
        }

        // a mate was found, so the game is decided
        if (std::abs(sc) >= VALUE_MATE_IN_MAX_PLY) {
            result_white = white_sc > 0 ? 1 : -1;
            decided = true;
            break;
        }

        // clearly won for a while
        const int sign = white_sc >= WIN_CP ? 1 : (white_sc <= -WIN_CP ? -1 : 0);
        if (sign != 0 && sign == win_sign) ++win_run;
        else { win_run = sign != 0 ? 1 : 0; win_sign = sign; }
        if (win_run >= WIN_PLIES) { result_white = win_sign; decided = true; break; }

        // drawn for a while
        if (pos.game_ply() >= DRAW_FROM_PLY && std::abs(white_sc) <= DRAW_CP) ++draw_run;
        else draw_run = 0;
        if (draw_run >= DRAW_PLIES) { result_white = 0; decided = true; break; }

        sans.push_back(PGN::move_to_san(pos, res.best_move));
        comments.emplace_back();
        pos.do_move_internal(res.best_move);
    }
    if (!decided) result_white = 0;   // too long
    if (sans.size() < 12) return false;

    const char* result = result_white > 0 ? "1-0" : (result_white < 0 ? "0-1" : "1/2-1/2");
    std::ostringstream os;
    os << "[Event \"rsengine datagen\"]\n[White \"rsengine\"]\n[Black \"rsengine\"]\n[Result \"" << result << "\"]\n"
       << "[PlyCount \"" << sans.size() << "\"]\n\n";
    int col = 0;
    for (size_t i = 0; i < sans.size(); ++i) {
        std::string tok;
        if (i % 2 == 0) tok = std::to_string(i / 2 + 1) + ". ";
        tok += sans[i];
        if (!comments[i].empty()) tok += " " + comments[i];
        if (col + int(tok.size()) > 100) { os << '\n'; col = 0; }
        else if (col > 0) { os << ' '; ++col; }
        os << tok;
        col += int(tok.size());
    }
    os << (col > 0 ? " " : "") << result << "\n\n";
    pgn_out = os.str();
    evals_out = evals;
    g_res[result_white > 0 ? 0 : (result_white < 0 ? 2 : 1)]++;
    return true;
}

void pgn_worker(const Config& cfg, int index, std::ofstream& out) {
    std::mt19937 rng(cfg.seed + 0x9E3779B9u * uint32_t(index + 1));
    Search::Engine engine;
    engine.set_hash_mb(cfg.hash_mb);
    const std::string stop_file = cfg.out_path + ".stop";

    while (!g_stop.load() && g_written.load() < cfg.positions) {
        std::string pgn;
        long long evals = 0;
        if (!play_game(engine, rng, cfg, pgn, evals)) { g_dropped++; continue; }
        {
            std::lock_guard<std::mutex> lk(g_out_mutex);
            out << pgn;
            out.flush();
        }
        g_written += evals;
        g_games++;
        if ((g_games.load() & 7) == 0 && file_exists(stop_file)) g_stop = true;
    }
}

// Evaluated positions already in the file from earlier runs, counted by their "[%eval" comments. "positions" is the
// size that the file should reach, so a continued run plays only the rest.
long long count_existing(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return 0;
    static const char pat[] = "[%eval";
    constexpr size_t L = sizeof(pat) - 1;
    std::vector<char> buf(1 << 20);
    long long n = 0;
    size_t carry = 0;
    while (in) {
        in.read(buf.data() + carry, std::streamsize(buf.size() - carry));
        const size_t got = size_t(in.gcount()) + carry;
        if (got < L) break;
        for (size_t i = 0; i + L <= got; ++i)
            if (buf[i] == '[' && std::memcmp(buf.data() + i, pat, L) == 0) ++n;
        carry = L - 1;
        std::memmove(buf.data(), buf.data() + got - carry, carry);
    }
    return n;
}

int run_pgn(const Config& cfg) {
    const long long existing = count_existing(cfg.out_path);
    if (existing >= cfg.positions) {
        std::cerr << cfg.out_path << " already holds " << existing << " positions (target " << cfg.positions
                  << "). Give a larger \"positions\" to add more.\n";
        return 0;
    }
    g_written = existing;
    std::ofstream out(cfg.out_path, std::ios::app | std::ios::binary);
    if (!out) { std::cerr << "cannot open " << cfg.out_path << "\n"; return 1; }

    std::cerr << "datagen: " << cfg.out_path << "  positions " << cfg.positions << "  nodes " << cfg.nodes
              << "  depth " << cfg.depth << "  threads " << cfg.threads << "  seed " << cfg.seed
              << "  random plies " << cfg.random_plies << "\n"
              << (existing > 0 ? "continuing: " + std::to_string(existing) + " positions already in the file\n" : std::string())
              << "Stop at any time with Ctrl+C, or create " << cfg.out_path << ".stop for a clean stop.\n";

    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> pool;
    for (int i = 0; i < cfg.threads; ++i) pool.emplace_back(pgn_worker, std::cref(cfg), i, std::ref(out));

    std::thread progress([&] {
        auto next = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!g_stop.load() && g_written.load() < cfg.positions) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            if (std::chrono::steady_clock::now() < next) continue;
            next += std::chrono::seconds(30);
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::cerr << "games " << g_games.load() << "  positions " << g_written.load() << "  ("
                      << int(double(g_written.load() - existing) / std::max(1.0, s)) << "/s)  1-0 " << g_res[0].load()
                      << "  draw " << g_res[1].load() << "  0-1 " << g_res[2].load() << std::endl;
        }
    });
    for (auto& t : pool) t.join();
    g_stop = true;
    progress.join();

    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cerr << "done: " << (g_written.load() - existing) << " new positions in " << g_games.load() << " games ("
              << g_dropped.load() << " openings dropped), " << int(s) << " s.  1-0 " << g_res[0].load()
              << "  draw " << g_res[1].load() << "  0-1 " << g_res[2].load() << ".  In the file: "
              << g_written.load() << "\n";
    return 0;
}

// The older JSONL mode: fixed depth, evals only, one thread
int run_jsonl(const Config& cfg) {
    std::ofstream out(cfg.out_path, std::ios::app);
    if (!out) { std::cerr << "cannot open " << cfg.out_path << "\n"; return 1; }
    const int depth = cfg.depth > 0 ? cfg.depth : 7;

    std::mt19937 rng(cfg.seed);
    Search::Engine engine;
    engine.set_hash_mb(16);
    Search::SearchOptions opts;
    opts.threads = 1;
    opts.use_book = false;
    opts.use_syzygy = false;
    opts.show_wdl = false;

    long long written = 0, games = 0;
    const auto t0 = std::chrono::steady_clock::now();
    while (written < cfg.positions) {
        Position pos;
        pos.set_fen(Position::START_FEN);
        engine.clear_hash();
        const int rp = cfg.random_plies + int(rng() % 3) - 1;
        bool dead = false;
        for (int i = 0; i < rp; ++i) {
            MoveList ml;
            MoveGen::generate_legal(pos, ml);
            if (ml.empty()) { dead = true; break; }
            pos.do_move_internal(ml[int(rng() % uint32_t(ml.size()))]);
        }
        if (dead) continue;
        for (int ply = 0; ply < 400 && written < cfg.positions; ++ply) {
            MoveList ml;
            MoveGen::generate_legal(pos, ml);
            if (ml.empty() || pos.is_draw(0) || pos.is_insufficient_material()) break;
            SearchLimits lim;
            lim.depth = depth;
            const Search::SearchResult res = engine.search(pos, lim, opts, true);
            if (!res.best_move.is_ok()) break;
            const Value sc = res.score;
            const bool quiet = !pos.in_check() && !pos.is_capture_or_promo(res.best_move);
            if (quiet && std::abs(sc) < 2500) {
                const int white_cp = (pos.side_to_move() == WHITE) ? sc : -sc;
                out << "{\"fen\":\"" << pos.to_fen() << "\",\"evals\":[{\"pvs\":[{\"cp\":" << white_cp
                    << ",\"line\":\"" << move_to_uci(res.best_move) << "\"}],\"knodes\":0,\"depth\":"
                    << depth << "}]}\n";
                ++written;
            }
            if (std::abs(sc) >= VALUE_MATE_IN_MAX_PLY) break;
            pos.do_move_internal(res.best_move);
        }
        ++games;
        if (games % 20 == 0) {
            out.flush();
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::cerr << "games " << games << " positions " << written << " ("
                      << int(double(written) / std::max(1.0, s)) << " pos/s)\n";
        }
    }
    out.flush();
    std::cerr << "done: " << written << " positions from " << games << " games\n";
    return 0;
}

// The net to play with: the given file, or rsengine.rsnnue next to datagen, or in the current folder. Without one the
// engine would use its built-in weights, which play much weaker.
std::string load_net(const std::string& given, const char* argv0) {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    if (!given.empty()) candidates.emplace_back(given);
    else {
        std::error_code ec;
        if (argv0 && *argv0) {
            const fs::path exe = fs::absolute(fs::path(argv0), ec);
            if (!ec) candidates.push_back(exe.parent_path() / "rsengine.rsnnue");
        }
        candidates.emplace_back("rsengine.rsnnue");
    }
    for (const fs::path& p : candidates) {
        std::error_code ec;
        if (!fs::is_regular_file(p, ec)) continue;
        std::string s;
        try { s = p.string(); } catch (...) { continue; }
        if (NNUE::global_network().load(s)) return s;
    }
    return {};
}

bool is_number(const char* s) {
    if (!*s) return false;
    for (; *s; ++s) if (*s < '0' || *s > '9') return false;
    return true;
}

void usage() {
    std::cerr << "usage: datagen <out.pgn> [positions N] [nodes N] [depth N] [threads N] [seed N]\n"
                 "                         [random_plies N] [hash MB] [open_cp N] [net file.rsnnue]\n"
                 "       datagen <out.jsonl> [positions] [depth] [seed] [random_plies]   (old form)\n";
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) { usage(); return 1; }
    Config cfg;
    cfg.out_path = argv[1];
    const std::string ext = cfg.out_path.size() >= 6 ? cfg.out_path.substr(cfg.out_path.size() - 6) : "";
    cfg.jsonl = (ext == ".jsonl");

    if (cfg.jsonl || (argc > 2 && is_number(argv[2]))) {
        // the older form with positional arguments
        cfg.positions    = (argc > 2) ? std::atoll(argv[2]) : 100000;
        cfg.depth        = (argc > 3) ? std::atoi(argv[3]) : 7;
        cfg.seed         = (argc > 4) ? uint32_t(std::strtoul(argv[4], nullptr, 10)) : 1u;
        cfg.seed_given   = true;
        cfg.random_plies = (argc > 5) ? std::atoi(argv[5]) : 8;
        cfg.nodes        = 0;
    } else {
        const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        cfg.threads = int(std::max(1u, hw / 4));
        for (int i = 2; i + 1 < argc; i += 2) {
            const std::string k = argv[i];
            const char* v = argv[i + 1];
            if      (k == "positions")    cfg.positions = std::atoll(v);
            else if (k == "nodes")        cfg.nodes = std::strtoull(v, nullptr, 10);
            else if (k == "depth")        cfg.depth = std::atoi(v);
            else if (k == "threads")      cfg.threads = std::clamp(std::atoi(v), 1, 256);
            else if (k == "seed")         { cfg.seed = uint32_t(std::strtoul(v, nullptr, 10)); cfg.seed_given = true; }
            else if (k == "random_plies") cfg.random_plies = std::clamp(std::atoi(v), 0, 40);
            else if (k == "hash")         cfg.hash_mb = std::clamp(std::atoi(v), 1, 4096);
            else if (k == "open_cp")      cfg.open_cp = std::max(0, std::atoi(v));
            else if (k == "net")          cfg.net = v;
            else { std::cerr << "unknown option: " << k << "\n"; usage(); return 1; }
        }
        if ((argc - 2) % 2 != 0) { std::cerr << "option without a value: " << argv[argc - 1] << "\n"; usage(); return 1; }
        if (cfg.nodes == 0 && cfg.depth == 0) cfg.depth = 7;
    }
    if (!cfg.seed_given) cfg.seed = std::random_device{}() ^ uint32_t(std::chrono::steady_clock::now().time_since_epoch().count());
    if (cfg.positions <= 0) { std::cerr << "positions must be positive\n"; return 1; }

    Bitboards::init();
    Zobrist::init();
    Eval::init();
    (void)NNUE::global_network();
    const std::string net = load_net(cfg.net, argv[0]);
    if (net.empty()) {
        if (!cfg.net.empty()) { std::cerr << "cannot load the net " << cfg.net << "\n"; return 1; }
        std::cerr << "warning: rsengine.rsnnue not found, playing with the built-in weights\n";
    } else {
        std::cerr << "net: " << net << "\n";
    }
    lower_priority();

    return cfg.jsonl ? run_jsonl(cfg) : run_pgn(cfg);
}

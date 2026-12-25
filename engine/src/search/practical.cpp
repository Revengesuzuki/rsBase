// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "practical.hpp"
#include "deep.hpp"
#include "strength.hpp"
#include "../core/movegen.hpp"
#include "../eval/eval.hpp"
#include "../tb/kbnk.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <random>
#include <sstream>

namespace rs::Search {

namespace {

constexpr double CLOSE_MOVE = 0.06;   // a move is looked at when it gives away at most this many points
constexpr double GOOD_REPLY = 0.04;   // the limit of a good reply, the same as in explain/complexity.hpp
constexpr double RARE       = 0.02;   // replies this opponent plays less often are left out
constexpr size_t MAX_PICKS  = 8;
constexpr int    DRAWS      = 2000;   // samples of the level's random choice

using Clock = std::chrono::steady_clock;
int64_t ms_since(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
}

// Points to expect for the side to move
double points(Value v, const Position& p) {
    if (v >= VALUE_MATE_IN_MAX_PLY) return 1.0;
    if (v <= VALUE_MATED_IN_MAX_PLY) return 0.0;
    const auto w = Eval::score_to_wdl(v, p);
    return double(w.win) + double(w.draw) / 2;
}

// A score one ply up, for the other side
Value turned(Value v) {
    if (v >= VALUE_MATE_IN_MAX_PLY) return Value(-v + 1);
    if (v <= VALUE_MATED_IN_MAX_PLY) return Value(-v - 1);
    return Value(-v);
}

bool drawn(const Position& p) { return p.is_fifty_move_draw() || p.is_insufficient_material() || p.is_repetition(1); }

struct Line { Value score; Move move; std::vector<Move> pv; };

std::vector<Line> lines_of(const SearchResult& r) {
    std::vector<Line> out;
    for (size_t i = 0; i < r.lines.size(); ++i)
        if (r.lines[i].second.is_ok())
            out.push_back({r.lines[i].first, r.lines[i].second, i < r.line_pvs.size() ? r.line_pvs[i] : std::vector<Move>{}});
    if (out.empty() && r.best_move.is_ok())
        out.push_back({r.score, r.best_move, std::vector<Move>(r.pv.moves, r.pv.moves + r.pv.length)});
    return out;
}

SearchLimits limits_for(int depth, int64_t ms, const std::atomic<bool>& abort) {
    SearchLimits lim;
    lim.abort = &abort;
    lim.move_overhead = 0;
    if (depth > 0) lim.depth = depth;
    else lim.movetime = std::max<int64_t>(20, ms);
    return lim;
}

int permille(double x) { return int(std::lround(std::clamp(x, 0.0, 1.0) * 1000)); }

} // namespace

// The replies a player of this Elo chooses and how often: the level's own search, and then its random choice drawn many
// times. The level mixes two depths, so both are searched and count as often as the level plays them.
std::vector<PracticalReport::Pick> PracticalReport::human_picks(const Position& p, int elo, const std::atomic<bool>& abort) {
    std::mt19937_64 rng(20261225);   // always the same, so the same position gives the same answer
    std::map<int, SearchResult> by_depth;
    std::map<uint32_t, std::pair<Move, int>> count;
    MoveList legal;
    MoveGen::generate_legal(p, legal);
    for (int i = 0; i < DRAWS && !abort.load(); ++i) {
        const StrengthPlan plan = plan_for_elo(elo, rng);
        auto it = by_depth.find(plan.depth);
        if (it == by_depth.end()) {
            SearchLimits lim;
            lim.depth = plan.depth;
            lim.nodes = plan.nodes;
            lim.abort = &abort;
            SearchOptions o;
            o.multi_pv = std::min(plan.multi_pv, int(legal.size()));
            o.use_book = o.use_syzygy = false;
            o.independent_lines = true;
            model_.clear_hash();
            it = by_depth.emplace(plan.depth, model_.search(p, lim, o, true)).first;
        }
        const Move m = pick_move(it->second, plan, rng);
        if (!m.is_ok()) continue;
        auto& c = count[uint32_t(m.raw())];
        c.first = m;
        c.second++;
    }
    std::vector<Pick> out;
    for (const auto& [k, c] : count) out.push_back({c.first, double(c.second) / DRAWS});
    std::stable_sort(out.begin(), out.end(), [](const Pick& a, const Pick& b) { return a.chance > b.chance; });
    while (out.size() > 1 && (out.size() > MAX_PICKS || out.back().chance < RARE)) out.pop_back();
    double sum = 0;
    for (const Pick& x : out) sum += x.chance;
    for (Pick& x : out) x.chance /= sum;
    return out;
}

bool PracticalReport::look_at(Engine& engine, const Position& root, Move m, const PracticalConfig& cfg,
                              const SearchOptions& opts, const std::atomic<bool>& abort, int64_t ms) {
    const auto t0 = Clock::now();
    Position p = root;
    p.do_move_internal(m);
    PracticalMove out;
    out.move = m;
    MoveList legal;
    MoveGen::generate_legal(p, legal);
    if (legal.empty() || drawn(p)) {
        const bool mate = legal.empty() && p.in_check();
        out.score = mate ? mate_in(1) : VALUE_DRAW;
        out.best = out.against = mate ? 1.0 : 0.5;
        moves_.push_back(out);
        return true;
    }
    const std::vector<Pick> picks = human_picks(p, cfg.elo, abort);
    if (abort.load() || picks.empty()) return false;

    // first the best replies, then the replies this opponent likes that are not among them
    SearchOptions o = opts;
    o.use_book = false;
    o.multi_pv = std::min(3, int(legal.size()));
    std::vector<Line> found;
    const int64_t left = ms - ms_since(t0);
    const SearchResult r = engine.search(p, limits_for(cfg.depth, left * 6 / 10, abort), o, true);
    found = lines_of(r);
    if (abort.load() || found.empty()) return false;
    const size_t firsts = found.size();
    const auto known = [&](Move x) { return std::any_of(found.begin(), found.end(), [&](const Line& l) { return l.move == x; }); };
    SearchLimits lim = limits_for(cfg.depth, ms - ms_since(t0), abort);
    for (const Pick& x : picks) if (!known(x.move)) lim.searchmoves.push_back(x.move);
    if (!lim.searchmoves.empty()) {
        o.multi_pv = int(lim.searchmoves.size());
        for (Line& l : lines_of(engine.search(p, lim, o, true))) if (!known(l.move)) found.push_back(std::move(l));
        if (abort.load()) return false;
    }

    // the second search can like a reply better than the first one did
    const auto top = std::max_element(found.begin(), found.end(), [](const Line& a, const Line& b) { return a.score < b.score; });
    const Move best = top->move;
    const double full = points(top->score, p);
    out.score = turned(top->score);
    out.best = 1 - full;
    out.depth = r.depth;
    out.holds = 0;
    double given = 0;
    int good = 0;
    for (size_t i = 0; i < found.size(); ++i) {
        const Line& l = found[i];
        PracticalReply x;
        x.move = l.move;
        x.score = turned(l.score);
        x.loss = std::max(0.0, full - points(l.score, p));
        for (const Pick& k : picks) if (k.move == l.move) x.chance = k.chance;
        if (x.loss <= GOOD_REPLY) { good++; out.holds += x.chance; }
        given += x.chance * x.loss;
        if (l.pv.size() > 1) x.pv.assign(l.pv.begin() + 1, l.pv.end());
        if (l.move == best || x.chance > 0 || i < firsts) out.replies.push_back(std::move(x));
    }
    out.good = std::min(good, 3);
    out.holds = std::min(1.0, out.holds);
    out.against = std::min(1.0, out.best + given);
    std::stable_sort(out.replies.begin(), out.replies.end(), [&](const PracticalReply& a, const PracticalReply& b) {
        if ((a.move == best) != (b.move == best)) return a.move == best;
        return a.chance > b.chance;
    });
    moves_.push_back(std::move(out));
    return true;
}

// The report as text. Scores and points are for the side to move in the position, all shares are in thousandths:
//   info string practical begin elo <n> moves <finished> of <planned>
//   info string practical move <uci> score <cp x | mate y> best <n> against <n> holds <n> good <n> depth <d>
//   info string practical reply <uci> chance <n> loss <n> score <cp x | mate y> pv <moves...>      (of the move above)
//   info string practical end | done
std::string PracticalReport::text(const PracticalConfig& cfg, size_t planned, bool done) const {
    std::ostringstream os;
    os << "info string practical begin elo " << cfg.elo << " moves " << moves_.size() << " of " << planned << "\n";
    for (const PracticalMove& m : moves_) {
        os << "info string practical move " << move_to_uci(m.move) << " score " << uci_score(m.score) << " best "
           << permille(m.best) << " against " << permille(m.against) << " holds " << permille(m.holds) << " good "
           << m.good << " depth " << m.depth << "\n";
        for (const PracticalReply& r : m.replies) {
            os << "info string practical reply " << move_to_uci(r.move) << " chance " << permille(r.chance) << " loss "
               << permille(r.loss) << " score " << uci_score(r.score) << " pv";
            for (size_t i = 0; i < r.pv.size() && i < 8; ++i) os << " " << move_to_uci(r.pv[i]);
            os << "\n";
        }
    }
    os << "info string practical " << (done ? "done" : "end");
    return os.str();
}

Move PracticalReport::run(Engine& engine, const Position& root, const PracticalConfig& config, const SearchOptions& opts,
                          const std::atomic<bool>& abort, const Emit& emit) {
    PracticalConfig cfg = config;
    cfg.elo = std::clamp(cfg.elo, ELO_MIN, ELO_MAX);
    cfg.lines = std::clamp(cfg.lines, 1, 6);
    if (cfg.movetime <= 0) cfg.movetime = PracticalConfig{}.movetime;
    if (KBNK::is_kbnk(root)) KBNK::ensure_built();
    model_.set_hash_mb(4);
    moves_.clear();
    const auto t0 = Clock::now();

    MoveList legal;
    MoveGen::generate_legal(root, legal);
    if (legal.empty()) { emit(text(cfg, 0, true)); return MOVE_NONE; }
    SearchOptions o = opts;
    o.use_book = false;
    o.multi_pv = std::min(cfg.lines, int(legal.size()));
    const std::vector<Line> first = lines_of(engine.search(root, limits_for(cfg.depth, cfg.movetime * 3 / 10, abort), o, true));
    if (first.empty()) { emit(text(cfg, 0, true)); return MOVE_NONE; }
    std::vector<Move> close;
    const double best = points(first[0].score, root);
    for (const Line& l : first) {
        // a forced mate is only compared with other forced mates, because nothing else is as safe
        if (first[0].score >= VALUE_MATE_IN_MAX_PLY && l.score < VALUE_MATE_IN_MAX_PLY) continue;
        if (best - points(l.score, root) <= CLOSE_MOVE) close.push_back(l.move);
    }
    for (size_t i = 0; i < close.size() && !abort.load(); ++i) {
        const int64_t left = cfg.movetime - ms_since(t0);
        if (cfg.depth <= 0 && left <= 0) break;
        if (!look_at(engine, root, close[i], cfg, opts, abort, left / int64_t(close.size() - i))) break;
        std::stable_sort(moves_.begin(), moves_.end(), [](const PracticalMove& a, const PracticalMove& b) { return a.against > b.against; });
        if (i + 1 < close.size()) emit(text(cfg, close.size(), false));
    }
    emit(text(cfg, close.size(), true));
    return moves_.empty() ? first[0].move : moves_[0].move;
}

} // namespace rs::Search

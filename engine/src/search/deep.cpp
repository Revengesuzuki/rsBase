// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "deep.hpp"
#include "../core/movegen.hpp"
#include "../tb/kbnk.hpp"
#include <algorithm>
#include <chrono>
#include <sstream>

namespace rs::Search {

namespace {

constexpr int PLY_STEP    = 8;     // cost of every move away from the start position (cp)
constexpr int ROOT_MARGIN = 60;    // a root move is kept when it is at most this much worse than the best one
constexpr int MARGIN      = 35;    // the same limit further down the tree
constexpr int MIN_DEPTH   = 6;
constexpr int MAX_DEPTH   = 99;
constexpr int64_t EMIT_MS = 1000;  // the tree is reported at most this often during a round, and after each round

bool is_mate(Value v) { return v >= VALUE_MATE_IN_MAX_PLY || v <= VALUE_MATED_IN_MAX_PLY; }

// Converts a score for the side to move into one for the side that moved into the position, one ply up, and back.
// Mate distances count plies from the position they belong to, so they change by one on the way.
Value to_parent(Value v) {
    if (v >= VALUE_MATE_IN_MAX_PLY) return Value(-v + 1);
    if (v <= VALUE_MATED_IN_MAX_PLY) return Value(-v - 1);
    return Value(-v);
}
Value to_child(Value v) {
    if (v >= VALUE_MATE_IN_MAX_PLY) return Value(-v - 1);
    if (v <= VALUE_MATED_IN_MAX_PLY) return Value(-v + 1);
    return Value(-v);
}

// Centipawns given up by playing a line with score s when the best line has score best, both for the same side
int loss_of(Value best, Value s) {
    if (best == s) return 0;
    if (is_mate(best) || is_mate(s)) return best > s ? 10000 : 0;
    return std::max(0, int(best) - int(s));
}

using Clock = std::chrono::steady_clock;
int64_t ms_since(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
}

} // namespace

std::string uci_score(Value v) {
    if (v >= VALUE_MATE_IN_MAX_PLY) return "mate " + std::to_string((VALUE_MATE - v + 1) / 2);
    if (v <= VALUE_MATED_IN_MAX_PLY) return "mate -" + std::to_string((VALUE_MATE + v + 1) / 2);
    return "cp " + std::to_string(int(v));
}

Position DeepAnalysis::position_of(int id) const {
    std::vector<Move> path;
    for (int n = id; n > 0; n = nodes_[n].parent) path.push_back(nodes_[n].move);
    Position p = root_;
    for (auto it = path.rbegin(); it != path.rend(); ++it) p.do_move_internal(*it);
    return p;
}

int DeepAnalysis::child_of(int id, Move m) {
    for (int k : nodes_[id].kids)
        if (nodes_[k].move == m) return k;
    DeepNode c;
    c.move = m;
    c.parent = id;
    c.ply = nodes_[id].ply + 1;
    nodes_.push_back(std::move(c));
    const int k = int(nodes_.size()) - 1;
    nodes_[id].kids.push_back(k);
    return k;
}

void DeepAnalysis::collect(int id, std::vector<int>& out) const {
    out.push_back(id);
    for (int k : nodes_[id].kids) collect(k, out);
}

int DeepAnalysis::size() const {
    std::vector<int> all;
    collect(0, all);
    return int(all.size());
}

void DeepAnalysis::update_costs(int id) {
    for (int k : nodes_[id].kids) {
        nodes_[k].cost = nodes_[id].cost + nodes_[k].loss + PLY_STEP;
        update_costs(k);
    }
}

// Negamax over the tree. A leaf that was searched keeps its own score, a leaf known only from its parent's search
// keeps the score of that line, and every other node takes its best child. Children are sorted best first.
Value DeepAnalysis::back_up(int id) {
    DeepNode& n = nodes_[id];
    if (n.terminal) return n.value = n.own;
    if (n.kids.empty()) return n.value = (n.depth > 0 ? n.own : n.line);
    Value best = -VALUE_INFINITE;
    for (int k : n.kids) best = std::max(best, to_parent(back_up(k)));
    std::stable_sort(n.kids.begin(), n.kids.end(), [this](int a, int b) {
        return to_parent(nodes_[a].value) > to_parent(nodes_[b].value);
    });
    // the losses now come from the tree, so later rounds spend their time on what is still close
    for (int k : n.kids) nodes_[k].loss = loss_of(best, to_parent(nodes_[k].value));
    return n.value = best;
}

void DeepAnalysis::back_up() {
    back_up(0);
    update_costs(0);
}

// Drops children that were found only by the parent's search, have fallen far behind and have nothing below them.
// Keeping them would add lines to the notation that nobody would play.
void DeepAnalysis::prune(int id) {
    DeepNode& n = nodes_[id];
    const int margin = id == 0 ? ROOT_MARGIN : MARGIN;
    std::vector<int> keep;
    for (size_t i = 0; i < n.kids.size(); ++i) {
        const DeepNode& c = nodes_[n.kids[i]];
        if (i > 0 && c.kids.empty() && c.depth == 0 && c.loss > 2 * margin) continue;
        keep.push_back(n.kids[i]);
    }
    n.kids = keep;
    for (int k : n.kids) prune(k);
}

uint64_t DeepAnalysis::search_node(Engine& engine, int id, int depth, int lines, int size_cap,
                               const SearchOptions& opts, const std::atomic<bool>& abort, int64_t remaining_ms) {
    Position p = position_of(id);
    MoveList legal;
    MoveGen::generate_legal(p, legal);
    DeepNode& n0 = nodes_[id];
    if (legal.empty()) {
        n0.terminal = true;
        n0.own = p.in_check() ? mated_in(0) : VALUE_DRAW;
        n0.depth = MAX_DEPTH;
        n0.pv.clear();
        return 0;
    }
    if (id != 0 && (p.is_fifty_move_draw() || p.is_insufficient_material() || p.is_repetition(n0.ply))) {
        n0.terminal = true;
        n0.own = VALUE_DRAW;
        n0.depth = MAX_DEPTH;
        n0.pv.clear();
        return 0;
    }

    SearchLimits lim;
    lim.depth = depth;
    lim.abort = &abort;
    lim.move_overhead = 0;   // no GUI is waiting, so only the run's own clock counts
    if (remaining_ms > 0) lim.movetime = remaining_ms;
    SearchOptions o = opts;
    o.multi_pv = std::clamp(lines, 1, int(legal.size()));
    o.use_book = false;
    const SearchResult r = engine.search(p, lim, o, true);
    // keep a search that was cut short by "stop" or the clock only if it got deeper than the one before
    if (r.depth <= 0 || r.depth <= nodes_[id].depth || !r.best_move.is_ok()) return r.nodes;

    struct Line { Value score; Move move; std::vector<Move> pv; };
    std::vector<Line> found;
    if (!r.lines.empty()) {
        for (size_t i = 0; i < r.lines.size(); ++i)
            found.push_back({r.lines[i].first, r.lines[i].second,
                             i < r.line_pvs.size() ? r.line_pvs[i] : std::vector<Move>{r.lines[i].second}});
    } else {
        found.push_back({r.score, r.best_move, std::vector<Move>(r.pv.moves, r.pv.moves + r.pv.length)});
    }

    DeepNode& n = nodes_[id];
    n.own = found[0].score;
    n.depth = r.depth;
    n.pv = found[0].pv;

    const int margin = id == 0 ? ROOT_MARGIN : MARGIN;
    int alive = size();
    for (size_t i = 0; i < found.size(); ++i) {
        const Line& L = found[i];
        if (!L.move.is_ok()) continue;
        const int loss = loss_of(found[0].score, L.score);
        if (i > 0 && loss > margin) continue;
        const bool exists = std::any_of(nodes_[id].kids.begin(), nodes_[id].kids.end(),
                                        [&](int k) { return nodes_[k].move == L.move; });
        if (!exists && alive >= size_cap) continue;
        const int k = child_of(id, L.move);   // may grow nodes_, so do not hold references across this call
        if (!exists) alive++;
        DeepNode& c = nodes_[k];
        c.line = to_child(L.score);
        c.loss = loss;
        if (c.depth == 0) c.pv.assign(L.pv.begin() + std::min<size_t>(1, L.pv.size()), L.pv.end());
    }
    return r.nodes;
}

int DeepAnalysis::pick(int depth, int cost_limit) const {
    std::vector<int> all;
    collect(0, all);
    int best = -1;
    for (int id : all) {
        const DeepNode& n = nodes_[id];
        if (n.terminal || n.cost > cost_limit) continue;
        if (n.depth >= std::max(MIN_DEPTH, depth - n.ply / 2)) continue;
        if (best < 0 || n.cost < nodes_[best].cost || (n.cost == nodes_[best].cost && n.ply < nodes_[best].ply))
            best = id;
    }
    return best;
}

// The tree as text, one node per line, parents before children and children best first:
//   info string deep begin round <r> depth <d> time <ms> nodes <n> size <nodes in the tree>
//   info string deep node <id> <parent id> <move> <depth> score <cp x | mate y> pv <moves...>
//   info string deep end
// Node 0 is the start position (parent -1, move "-"). The score is from the side to move in the node's position;
// depth 0 means the node was only seen in its parent's search. pv continues from the node's position.
void DeepAnalysis::emit_tree(const Emit& emit, int round, int depth, int64_t ms, uint64_t nodes_used) const {
    std::vector<int> all;
    collect(0, all);
    std::ostringstream os;
    os << "info string deep begin round " << round << " depth " << depth << " time " << ms
       << " nodes " << nodes_used << " size " << all.size() << "\n";
    for (int id : all) {
        const DeepNode& n = nodes_[id];
        os << "info string deep node " << id << " " << n.parent << " "
           << (id == 0 ? std::string("-") : move_to_uci(n.move)) << " " << (n.terminal ? 0 : n.depth)
           << " score " << uci_score(n.value == VALUE_NONE ? VALUE_ZERO : n.value) << " pv";
        for (size_t i = 0; i < n.pv.size() && i < 16; ++i) os << " " << move_to_uci(n.pv[i]);
        os << "\n";
    }
    os << "info string deep end";
    emit(os.str());
}

Move DeepAnalysis::run(Engine& engine, const Position& root, const DeepConfig& cfg, const SearchOptions& opts,
                       const std::atomic<bool>& abort, const Emit& emit) {
    root_ = root;
    if (KBNK::is_kbnk(root)) KBNK::ensure_built();
    nodes_.assign(1, DeepNode{});
    const auto t0 = Clock::now();
    const int root_lines = std::clamp(cfg.root_lines, 1, 5);
    const int max_size = std::clamp(cfg.max_size, 10, 200);
    uint64_t nodes_used = 0;
    auto last_emit = t0 - std::chrono::hours(1);
    int depth = std::clamp(cfg.start_depth, MIN_DEPTH, MAX_DEPTH);
    int round = 1;

    auto remaining = [&]() -> int64_t {
        if (cfg.movetime <= 0) return 0;
        return std::max<int64_t>(1, cfg.movetime - ms_since(t0));
    };
    auto out_of_time = [&]() { return abort.load() || (cfg.movetime > 0 && ms_since(t0) >= cfg.movetime); };

    while (!out_of_time() && depth <= MAX_DEPTH && (cfg.max_rounds <= 0 || round <= cfg.max_rounds)) {
        const int cost_limit = std::min(40 + 20 * round, 200);
        const int size_cap = std::min(max_size, 10 + 10 * round);
        int id;
        while (!out_of_time() && (id = pick(depth, cost_limit)) >= 0) {
            const int d = std::max(MIN_DEPTH, depth - nodes_[id].ply / 2);
            nodes_used += search_node(engine, id, d, id == 0 ? root_lines : 2, size_cap, opts, abort, remaining());
            if (out_of_time()) break;
            // the search ended before depth d by itself, for example at a mate it cannot improve on: done for this
            // round
            if (nodes_[id].depth < d && !nodes_[id].terminal) nodes_[id].depth = d;
            back_up();
            if (ms_since(last_emit) >= EMIT_MS) {
                emit_tree(emit, round, depth, ms_since(t0), nodes_used);
                last_emit = Clock::now();
            }
        }
        const bool stopped = out_of_time();
        if (!stopped) prune(0);   // a round that was cut short keeps what it has
        back_up();
        emit_tree(emit, round, depth, ms_since(t0), nodes_used);
        last_emit = Clock::now();
        if (stopped || nodes_[0].terminal) break;
        depth += 2;
        round++;
    }
    if (!nodes_[0].kids.empty()) return nodes_[nodes_[0].kids[0]].move;
    return nodes_[0].pv.empty() ? MOVE_NONE : nodes_[0].pv[0];
}

} // namespace rs::Search

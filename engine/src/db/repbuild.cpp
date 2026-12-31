// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/repbuild.hpp"

#include "core/movegen.hpp"
#include "core/thread.hpp"
#include "search/search.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_set>

namespace rs::db {

namespace {

constexpr size_t MAX_CANDIDATES = 6;

double win_of(int cp) { return 1.0 / (1.0 + std::exp(-0.00368208 * std::clamp(cp, -3000, 3000))); }

Position after(const Position& p, Move m) {
    Position q = p;
    q.do_move_internal(m);
    return q;
}

// One position where the user is to move, on its way through the build
struct Node {
    Position pos;
    std::vector<uint16_t> line;
    double reach = 0;
};

class Builder {
public:
    Builder(const BuildOptions& opt, const PlayedMoves& played, uint32_t least) : o_(opt), played_(played), least_(least) {}

    std::vector<PlayedMove> moves_of(const Position& p) const {
        std::vector<PlayedMove> v = played_(p.key());
        // two positions with one key would bring moves that cannot be played
        MoveList legal;
        MoveGen::generate_legal(p, legal);
        std::erase_if(v, [&](const PlayedMove& x) { return std::none_of(legal.begin(), legal.end(), [&](Move m) { return m.raw() == x.move; }); });
        std::sort(v.begin(), v.end(), [](const PlayedMove& x, const PlayedMove& y) { return x.n != y.n ? x.n > y.n : x.move < y.move; });
        return v;
    }

    // The opponent's moves that have to be answered, with their share
    std::vector<std::pair<Move, double>> replies(const Position& p, double reach) const {
        const auto v = moves_of(p);
        double total = 0;
        for (const auto& x : v) total += x.n;
        std::vector<std::pair<Move, double>> out;
        for (const auto& x : v)
            if (x.n >= least_ && reach * x.n / total * o_.goal >= 1 - 1e-9) out.emplace_back(Move(x.move), reach * x.n / total);
        return out;
    }

    // The own positions that would follow, when the most played moves are answered all the way
    double to_learn(const Position& p, Move m, double reach, int left) const {
        if (left <= 0) return 0;
        const Position q = after(p, m);
        double sum = 0;
        for (const auto& [r, share] : replies(q, reach)) {
            sum += 1;
            const Position next = after(q, r);
            const auto v = moves_of(next);
            if (!v.empty()) sum += to_learn(next, Move(v[0].move), share, left - 1);
        }
        return sum;
    }

    // The moves of the games worth a look, the one that the style prefers first
    std::vector<PlayedMove> candidates(const Node& n, int left) const {
        std::vector<PlayedMove> v = moves_of(n.pos);
        double total = 0, known = 0, points = 0;
        for (const auto& x : v) { total += x.n; known += x.w + x.d + x.b; points += score(x); }
        const double share = o_.style == BuildStyle::Played ? 0.01 : 0.03;
        const uint32_t few = o_.style == BuildStyle::Score ? std::max<uint32_t>(least_, 10) : least_;
        // without a move that was played often enough the most played one still gets its chance
        std::vector<PlayedMove> c;
        for (const auto& x : v) if (c.empty() || (x.n >= few && x.n >= share * total)) c.push_back(x);
        if (o_.style == BuildStyle::Score) {
            const double mean = known > 0 ? points / known : 0.5;
            const auto value = [&](const PlayedMove& x) { return (score(x) + 30 * mean) / (x.w + x.d + x.b + 30.0); };
            std::stable_sort(c.begin(), c.end(), [&](const PlayedMove& x, const PlayedMove& y) { return value(x) > value(y); });
        } else if (o_.style == BuildStyle::Short) {
            if (c.size() > MAX_CANDIDATES) c.resize(MAX_CANDIDATES);
            std::vector<std::pair<double, size_t>> by;
            for (size_t i = 0; i < c.size(); ++i) by.emplace_back(to_learn(n.pos, Move(c[i].move), n.reach, left - 1), i);
            std::sort(by.begin(), by.end());
            std::vector<PlayedMove> s;
            for (const auto& [learn, i] : by) s.push_back(c[i]);
            c = std::move(s);
        }
        if (c.size() > MAX_CANDIDATES) c.resize(MAX_CANDIDATES);
        return c;
    }

    double score(const PlayedMove& x) const { return (o_.side == WHITE ? x.w : x.b) + 0.5 * x.d; }

    std::vector<BuiltMove> decide(Search::Engine& eng, const Node& n, int left) const {
        BuiltMove base;
        base.fen = n.pos.to_fen();
        base.line = n.line;
        base.reach = n.reach;
        eng.clear_hash();   // the answer must not depend on what this thread looked at before
        const auto best = search(eng, n.pos, o_.nodes, MOVE_NONE);
        if (best.best_move == MOVE_NONE) return {};   // mate or stalemate
        base.best = best.best_move.raw();
        base.best_cp = int(best.score);
        const auto played = moves_of(n.pos);
        const auto fill = [&](uint16_t m, BuiltMove::Source s) {
            BuiltMove b = base;
            b.move = m;
            b.source = s;
            for (const auto& x : played) if (x.move == m) { b.n = x.n; b.known = x.w + x.d + x.b; b.score2 = uint32_t(std::lround(2 * score(x))); }
            // the search for one move can end above the one for all; then that one missed something
            b.cp = m == base.best ? base.best_cp : std::min(base.best_cp, int(search(eng, n.pos, o_.nodes / 2, Move(m)).score));
            return b;
        };
        std::vector<BuiltMove> out;
        if (const auto it = o_.prepared.find(n.pos.key()); it != o_.prepared.end())
            for (uint16_t m : it->second) out.push_back(fill(m, BuiltMove::Kept));
        if (!out.empty()) return out;
        for (const PlayedMove& c : candidates(n, left)) {
            const BuiltMove b = fill(c.move, BuiltMove::Games);
            if (win_of(b.best_cp) - win_of(b.cp) <= MAX_LOSS) return {b};
            if (stopped()) return {};
        }
        return {fill(base.best, BuiltMove::Engine)};
    }

    bool stopped() const { return o_.stop && o_.stop->load(std::memory_order_relaxed); }

private:
    Search::SearchResult search(Search::Engine& eng, const Position& p, uint64_t nodes, Move only) const {
        SearchLimits lim;
        lim.nodes = std::max<uint64_t>(nodes, 1000);
        if (only != MOVE_NONE) lim.searchmoves = {only};
        lim.abort = o_.stop;
        Search::SearchOptions s;
        s.use_book = false;
        s.use_syzygy = false;
        return eng.search(p, lim, s, true);
    }

    const BuildOptions& o_;
    const PlayedMoves& played_;
    const uint32_t least_;
};

} // namespace

bool build_repertoire(const Position& start, const BuildOptions& opt, const PlayedMoves& played,
                      const std::function<void(const BuiltMove&)>& found,
                      const std::function<void(uint32_t, uint32_t)>& progress, BuildStats& st) {
    st = {};
    uint64_t games = 0;
    for (const auto& x : played(start.key())) games += x.n;
    // among many games, a move that one or two of them show says nothing
    const Builder b(opt, played, games >= 1000 ? 3 : 1);

    std::vector<std::unique_ptr<Search::Engine>> engines;
    for (unsigned t = 0; t < std::max(1u, opt.threads); ++t) {
        engines.push_back(std::make_unique<Search::Engine>());
        engines.back()->set_hash_mb(16);
    }

    std::unordered_set<Key> done;    // a position that comes up again by another order of moves is answered already
    std::vector<Node> layer;         // the user's next decisions, all after the same number of own moves
    const auto add = [&](std::vector<Node>& to, std::map<Key, size_t>& at, const Position& p, std::vector<uint16_t> line, double reach) {
        if (done.count(p.key())) return;
        const auto [it, fresh] = at.try_emplace(p.key(), to.size());
        if (fresh) to.push_back({p, std::move(line), reach});
        else to[it->second].reach += reach;
    };
    const auto expand = [&](std::vector<Node>& to, std::map<Key, size_t>& at, const Position& p, const std::vector<uint16_t>& line, double reach) {
        for (const auto& [m, share] : b.replies(p, reach)) {
            std::vector<uint16_t> l = line;
            l.push_back(m.raw());
            add(to, at, after(p, m), std::move(l), share);
        }
    };
    {
        std::map<Key, size_t> at;
        if (start.side_to_move() == opt.side) add(layer, at, start, {}, 1.0);
        else expand(layer, at, start, {}, 1.0);
    }
    uint32_t known = uint32_t(layer.size());
    for (int own = 0; own < opt.own_moves && !layer.empty(); ++own) {
        std::stable_sort(layer.begin(), layer.end(), [](const Node& x, const Node& y) { return x.reach > y.reach; });
        const size_t room = size_t(std::max(0, opt.max_positions - int(st.positions)));
        if (layer.size() > room) { layer.erase(layer.begin() + std::ptrdiff_t(room), layer.end()); st.cut = true; known = uint32_t(opt.max_positions); }
        for (const Node& n : layer) done.insert(n.pos.key());
        std::vector<std::vector<BuiltMove>> answers(layer.size());
        std::atomic<size_t> next{0};
        std::mutex mx;
        uint32_t ready = st.positions;
        const auto work = [&](Search::Engine& eng) {
            for (size_t i; (i = next.fetch_add(1)) < layer.size() && !b.stopped();) {
                answers[i] = b.decide(eng, layer[i], opt.own_moves - own);
                std::lock_guard<std::mutex> lk(mx);
                progress(++ready, known);
            }
        };
        {
            std::vector<rs::SearchThread> th;   // a search needs more stack than a std::thread has on a Mac
            for (size_t t = 0; t < std::min(engines.size(), layer.size()); ++t) th.emplace_back([&, t] { work(*engines[t]); });
            for (auto& x : th) x.join();
        }
        if (b.stopped()) return false;
        std::vector<Node> following;
        std::map<Key, size_t> at;
        for (size_t i = 0; i < layer.size(); ++i) {
            const Node& n = layer[i];
            if (answers[i].empty()) continue;
            ++st.positions;
            st.kept += answers[i][0].source == BuiltMove::Kept;
            for (const BuiltMove& a : answers[i]) {
                found(a);
                if (own + 1 >= opt.own_moves) continue;
                std::vector<uint16_t> line = n.line;
                line.push_back(a.move);
                expand(following, at, after(n.pos, Move(a.move)), line, n.reach / double(answers[i].size()));
            }
        }
        layer = std::move(following);
        known = st.positions + uint32_t(layer.size());
    }
    return true;
}

} // namespace rs::db

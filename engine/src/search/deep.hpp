// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Deep Analysis: rsengine grows a tree of lines from one position on its own, deeper with every round.
//
// Each round searches the nodes of the tree again at a greater depth, the cheapest first. A node is cheap when both
// sides played close to the best moves to reach it: its cost is the centipawns given up on the way plus a small step
// per move. Every search gives a node its best moves, and those close to the best become children. The tree therefore
// follows the main line deep and branches where a position offers more than one good move. The evaluations come from
// the deepest search below each node (negamax over the tree).
//
// UCI: "go deep [movetime <ms>] [lines <n>] [size <n>]". The tree is reported as "info string deep ..." lines (see
// emit_tree in deep.cpp). The search ends on "stop" or when the time is up, with "bestmove" as usual.

#include "search.hpp"
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace rs::Search {

struct DeepConfig {
    int64_t movetime   = 0;    // ms; 0 = until "stop"
    int     root_lines = 3;    // moves kept at the starting position (1..5)
    int     max_size   = 60;   // most nodes in the tree, so the notation stays readable (10..200)
    int     max_rounds = 0;    // 0 = no limit (used by tests)
    int     start_depth = 10;
};

struct DeepNode {
    Move move = MOVE_NONE;      // the move into this node (none for the start position)
    int  parent = -1;
    int  ply = 0;               // moves from the start position
    std::vector<int> kids;      // children, best first (after each update)
    Value own = VALUE_NONE;     // from the node's own search: the best score for its side to move
    Value line = VALUE_NONE;    // from the parent's search: the score of this move, for this node's side to move
    Value value = VALUE_NONE;   // from negamax over the tree, for this node's side to move
    int  depth = 0;             // depth of the node's own search (0 = not searched yet)
    int  loss = 0;              // centipawns this move gives up against the parent's best move
    int  cost = 0;              // centipawns given up on the way from the start position, plus a step per move
    bool terminal = false;      // mate, stalemate or a draw by rule
    std::vector<Move> pv;       // the best line from this node
};

class DeepAnalysis {
public:
    using Emit = std::function<void(const std::string&)>;

    // Runs until the time is up, *abort is set or max_rounds is reached. Returns the best move at the root.
    Move run(Engine& engine, const Position& root, const DeepConfig& cfg, const SearchOptions& opts,
             const std::atomic<bool>& abort, const Emit& emit);

    const std::vector<DeepNode>& nodes() const { return nodes_; }

private:
    uint64_t search_node(Engine& engine, int id, int depth, int lines, int size_cap, const SearchOptions& opts,
                         const std::atomic<bool>& abort, int64_t remaining_ms);   // engine nodes used
    int   pick(int depth, int cost_limit) const;
    int   size() const;
    void  collect(int id, std::vector<int>& out) const;
    int   child_of(int id, Move m);
    void  update_costs(int id);
    void  back_up();
    void  prune(int id);
    Value back_up(int id);
    Position position_of(int id) const;
    void  emit_tree(const Emit& emit, int round, int depth, int64_t ms, uint64_t nodes_used) const;

    Position root_;
    std::vector<DeepNode> nodes_;
};

// A score for the side to move in UCI terms: "cp 31", "mate 4", "mate -2"
std::string uci_score(Value v);

} // namespace rs::Search

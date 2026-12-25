// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE

// Position query: a search written as text, in a subset of CQL 6 (Chess Query Language, gadycosteff.com/cql).
// "flipcolor { R attacks k  #P == 0 }" finds the games with a position in which every filter holds. What is supported
// is listed in engine/docs/QUERY.md; a word of CQL that is not is refused, never skipped.

#pragma once

#include "core/position.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rs::db {

struct QueryError {
    enum Code { NONE, EMPTY, UNEXPECTED, END, UNKNOWN, UNSUPPORTED, NEED_SET, NEED_NUMBER, COMPLEX };
    Code code = NONE;
    size_t at = 0;       // character of the query, counted from 0
    std::string word;    // what stands there
    std::string text() const;   // "query <code> <at> <word>", from which the app makes a sentence
};

// What a query can ask about the game itself. The texts are folded like those of the query.
struct QueryTags {
    std::string white, black, event, site, eco;
    int welo = 0, belo = 0, year = 0;
    int result = 0;      // 1 White won, 2 Black won, 3 draw, 0 unknown
};

// The positions of one main line, replayed as far as the query asks for them
class QueryGame {
public:
    struct Snap {
        std::array<Bitboard, PIECE_TYPE_NB> type{};
        std::array<Bitboard, COLOR_NB> color{};
        Color stm = WHITE;
        int number = 1;                                      // of the move that is next
        Bitboard all() const { return color[WHITE] | color[BLACK]; }
    };
    using Next = std::function<Move(const Position&)>;       // the next move of the game, MOVE_NONE at its end

    // `pos` is the start position and is played on by this class.
    void begin(Position& pos, Next next);
    bool has(int i);                                         // is there a position i (0: the first)?
    const Snap& snap(int i) const { return snaps_[size_t(i)]; }
    bool has_move(int i) { return has(i + 1); }              // is there a move from position i?
    Move move(int i) const { return moves_[size_t(i)]; }     // from position i to the next
    const std::vector<Move>& legal(int i);                   // of position i
    QueryTags tags;
    const std::atomic<bool>* stop = nullptr;                 // set: the search is to end, the answer no longer counts

private:
    void add();
    Position* pos_ = nullptr;
    Next next_;
    std::deque<Snap> snaps_;                                 // a deque: snap() stays valid while the game goes on
    std::vector<Move> moves_;
    std::deque<StateInfo> states_;                           // a deque: each state points at the one before
    bool ended_ = false;
    std::vector<Move> legal_;
    int legal_of_ = -1;
    std::string start_;
    Position walk_;                                          // for legal moves of a position that is not the last
    std::deque<StateInfo> walk_states_;
    int walk_at_ = -1;
};

class PosQuery {
public:
    using Fold = std::function<std::string(std::string_view)>;   // names as the search compares them
    // Null and `err` when the text is not a query.
    static std::shared_ptr<const PosQuery> parse(std::string_view text, QueryError& err, const Fold& fold);
    ~PosQuery();
    // The first position in which the query holds, or -1
    int find(QueryGame& game) const;

    struct Node;
private:
    PosQuery();
    std::vector<Node> nodes_;
    int root_ = -1;
    friend class QueryParser;
    friend class QueryEval;
};

}  // namespace rs::db

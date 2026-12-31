// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/pzmine.hpp"

#include "core/movegen.hpp"
#include "explain/motif.hpp"
#include "core/pgn.hpp"
#include "core/position.hpp"
#include "search/search.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <ostream>
#include <unordered_set>
#include <vector>

namespace rs::db {

using Bitboards::popcount;
using Search::Engine;
using Search::SearchOptions;
using Search::SearchResult;

namespace {

// book moves and the first skirmishes are skipped
constexpr int FIRST_PLY = 12;
// Win chances for "only one move wins": the best move is worth at least about +3 pawns, the second best at most about
// +1, and the gap between them is large.
constexpr double WIN_MIN = 0.75, SECOND_MAX = 0.60, GAP_MIN = 0.30;
// If this side was already winning two plies earlier, it only has to keep winning. That is no puzzle unless it is a
// mate.
constexpr double WON_BEFORE = 0.85;
constexpr int MAX_SOLVER_MOVES = 5;
constexpr int VERIFY_FACTOR = 4;

double win_of(Value v) { return 1.0 / (1.0 + std::exp(-0.00368208 * std::clamp(int(v), -3000, 3000))); }
bool is_mate_score(Value v) { return std::abs(int(v)) >= int(VALUE_MATE) - 2 * MAX_PLY; }

struct Look { Move best = MOVE_NONE; Value v1 = VALUE_ZERO; bool only = false; };

int count_value(const Position& p, Color c) {
    return popcount(p.pieces(c, PAWN)) + 3 * popcount(p.pieces(c, KNIGHT) | p.pieces(c, BISHOP)) +
           5 * popcount(p.pieces(c, ROOK)) + 9 * popcount(p.pieces(c, QUEEN));
}

class Miner {
public:
    explicit Miner(uint64_t nodes) : nodes_(nodes) { eng_.set_hash_mb(64); }

    Look look(const Position& p, uint64_t nodes) {
        MoveList ml;
        MoveGen::generate_legal(p, ml);
        Look l;
        if (ml.size() < 2) { if (ml.size() == 1) l.best = ml[0]; return l; }
        const SearchResult r = run(p, nodes);
        l.best = r.best_move;
        l.v1 = r.score;
        const double w1 = win_of(l.v1);
        if (l.best == MOVE_NONE || w1 < WIN_MIN) return l;
        // The best of the other moves gets its own search, because MultiPV stops after the first line when it finds a
        // mate.
        std::vector<Move> rest;
        for (Move m : ml) if (m != l.best) rest.push_back(m);
        const double w2 = win_of(run(p, nodes, rest).score);
        l.only = w2 <= SECOND_MAX && w1 - w2 >= GAP_MIN;
        return l;
    }

    Move reply(const Position& p) {
        MoveList ml;
        MoveGen::generate_legal(p, ml);
        if (ml.empty()) return MOVE_NONE;
        if (ml.size() == 1) return ml[0];
        return run(p, nodes_).best_move;
    }

    uint64_t nodes() const { return nodes_; }
    void new_game() { eng_.clear_hash(); }

private:
    SearchResult run(const Position& p, uint64_t nodes, std::vector<Move> only = {}) {
        SearchLimits lim;
        lim.nodes = nodes;
        lim.searchmoves = std::move(only);
        SearchOptions o;
        o.use_book = false;
        o.use_syzygy = false;
        return eng_.search(p, lim, o, true);
    }
    Engine eng_;
    uint64_t nodes_;
};

std::string id_of(uint64_t key) {
    static const char* abc = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    std::string s;
    for (int i = 0; i < 5; ++i) { s += abc[key % 62]; key /= 62; }
    return s;
}

bool gives_mate(const Position& p) {
    MoveList ml;
    MoveGen::generate_legal(p, ml);
    return p.in_check() && ml.empty();
}

} // namespace

bool mine_puzzles(const std::string& pgn, const MineOptions& opt, const std::function<void(const MinedPuzzle&)>& found,
                  const std::function<void(uint64_t)>& progress, MineStats& st, std::string& err) {
    namespace fs = std::filesystem;
    auto upath = [](const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); };
    std::ifstream in(upath(pgn), std::ios::binary);
    if (!in) { err = "Could not read " + pgn; return false; }

    auto miner = std::make_unique<Miner>(std::max<uint64_t>(opt.nodes, 1000));
    auto full = [&] { return opt.max_games && st.games >= opt.max_games; };
    std::unordered_set<uint64_t> seen;   // the same position can occur in two games

    auto game = [&](const std::string& text) {
        for (const PGNGame& g : PGN::parse_string(text)) {
            if (full()) return;
            if (g.moves.size() <= size_t(FIRST_PLY)) { ++st.too_short; progress(st.games + st.too_short); continue; }
            ++st.games;
            miner->new_game();
            Position pos;
            if (!pos.set_fen(g.start_fen)) continue;
            std::deque<StateInfo> states;
            double last_win[2] = {0.5, 0.5};   // each side's win chance when it was last to move
            std::string before;                // FEN before the opponent's move
            for (size_t i = 0; i < g.moves.size(); ++i) {
                before = pos.to_fen();
                const Move opp = g.moves[i];
                const bool took = pos.is_capture(opp);
                states.emplace_back();
                pos.do_move(opp, states.back());
                if (int(i) < FIRST_PLY) continue;
                const Color us = pos.side_to_move();
                const uint64_t key = pos.key();
                ++st.positions;
                const Look l = miner->look(pos, miner->nodes());
                const double was = last_win[us];
                last_win[us] = win_of(l.v1);
                if (!l.only || (was >= WON_BEFORE && !is_mate_score(l.v1))) continue;
                if (took && l.best.to_sq() == opp.to_sq()) continue;   // a plain recapture
                if (!seen.insert(key).second) continue;
                const Look sure = miner->look(pos, miner->nodes() * VERIFY_FACTOR);
                if (!sure.only || sure.best != l.best) continue;

                // the line alternates our only move with the best defence
                std::vector<Move> line{l.best};
                Position p = pos;
                std::deque<StateInfo> ps;
                ps.emplace_back();
                p.do_move(l.best, ps.back());
                while (int(line.size() + 1) / 2 < MAX_SOLVER_MOVES) {
                    const Move r = miner->reply(p);
                    if (r == MOVE_NONE) break;
                    Position q = p;
                    StateInfo s;
                    q.do_move(r, s);
                    const Look n = miner->look(q, miner->nodes());
                    if (!n.only) break;
                    ps.emplace_back(); p.do_move(r, ps.back());
                    ps.emplace_back(); p.do_move(n.best, ps.back());
                    line.push_back(r);
                    line.push_back(n.best);
                    seen.insert(q.key());   // the rest of this line must not become a second puzzle
                }
                const int own = int(line.size() + 1) / 2;
                const bool mate = gives_mate(p);
                // A single move that takes a loose piece is too easy for a puzzle; a single quiet move or a mate is
                // fine.
                if (own == 1 && !mate && pos.is_capture(l.best) && pos.see(l.best) >= 200) continue;

                std::string themes = own == 1 ? "oneMove" : own == 2 ? "short" : own == 3 ? "long" : "veryLong";
                if (mate) themes += " mate mateIn" + std::to_string(own);
                else themes += is_mate_score(l.v1) || int(l.v1) >= 600 ? " crushing" : " advantage";
                const int pieces = popcount(pos.pieces() & ~pos.pieces(PAWN) & ~pos.pieces(KING));
                themes += pieces <= 6 ? " endgame" : i < 30 && pieces >= 12 ? " opening" : " middlegame";
                const int balance = count_value(pos, us) - count_value(pos, ~us);
                int low = balance;
                int quiet = 0;
                {
                    Position x = pos;
                    std::deque<StateInfo> xs;
                    for (size_t k = 0; k < line.size(); ++k) {
                        const bool cap = x.is_capture(line[k]);
                        xs.emplace_back();
                        x.do_move(line[k], xs.back());
                        if (k % 2 == 0 && !cap && !x.in_check()) ++quiet;
                        if (k % 2 == 1) low = std::min(low, count_value(x, us) - count_value(x, ~us));
                    }
                }
                const bool sacrifice = low <= balance - 2;
                if (sacrifice) themes += " sacrifice";
                if (quiet) themes += " quietMove";
                // the motif that the commentary would name (motif.cpp), written as the Lichess theme
                const Motif::LineMaterial won = Motif::line_material(pos, line, us, line.size());
                if (won.settle) {
                    switch (Motif::find(pos, line, won.settle - 1, won.mate).id) {
                        case Motif::REMOVE_DEFENDER:    themes += " capturingDefender"; break;
                        case Motif::DEFLECTION:         themes += " deflection"; break;
                        case Motif::ATTRACTION:         themes += " attraction"; break;
                        case Motif::INTERFERENCE:       themes += " interference"; break;
                        case Motif::INTERMEZZO:         themes += " intermezzo"; break;
                        case Motif::DISCOVERY:          themes += " discoveredAttack"; break;
                        case Motif::CLEARANCE:          themes += " clearance"; break;
                        case Motif::SKEWER:             themes += " skewer"; break;
                        case Motif::FORK:               themes += " fork"; break;
                        case Motif::MATE_SMOTHERED:     themes += " smotheredMate"; break;
                        case Motif::MATE_BACK_RANK:     themes += " backRankMate"; break;
                        case Motif::MATE_ANASTASIA:     themes += " anastasiaMate"; break;
                        case Motif::MATE_ARABIAN:       themes += " arabianMate"; break;
                        case Motif::MATE_HOOK:          themes += " hookMate"; break;
                        case Motif::MATE_BODEN:         themes += " bodenMate"; break;
                        case Motif::MATE_DOUBLE_BISHOP: themes += " doubleBishopMate"; break;
                        case Motif::MATE_DOVETAIL:      themes += " dovetailMate"; break;
                        case Motif::NONE: break;
                    }
                }
                const int rating = std::clamp(1000 + 220 * (own - 1) + 250 * std::min(quiet, 2) + (sacrifice ? 150 : 0), 800, 2600);

                auto head = [&](const char* k) { const auto it = g.headers.find(k); return it == g.headers.end() ? std::string() : it->second; };
                auto site = g.headers.find("Site");
                const std::string url = site != g.headers.end() && site->second.rfind("https://", 0) == 0 &&
                                        site->second.find_first_of(",\" ") == std::string::npos ? site->second : std::string();
                MinedPuzzle z;
                z.id = id_of(key);
                z.before = before;
                z.fen = pos.to_fen();
                // one way of writing castling for the whole line, the one that its first position needs
                Position start;
                const bool c960 = start.set_fen(before) && start.unusual_castling();
                z.moves.push_back(move_to_uci(opp, c960));
                for (Move m : line) z.moves.push_back(move_to_uci(m, c960));
                z.rating = rating;
                z.themes = themes;
                z.url = url;
                z.white = head("White"); z.black = head("Black"); z.event = head("Event"); z.date = head("Date");
                z.move_no = std::atoi(z.fen.substr(z.fen.rfind(' ') + 1).c_str());
                found(z);
                ++st.puzzles;
            }
            progress(st.games + st.too_short);
        }
    };

    std::string line, text;
    while (!full() && std::getline(in, line)) {
        if (line.rfind("[Event ", 0) == 0 && !text.empty()) { game(text); text.clear(); }
        text += line;
        text += '\n';
    }
    if (!text.empty() && !full()) game(text);
    return true;
}

bool mine_puzzles(const std::string& pgn, const std::string& csv, uint64_t nodes, std::ostream& log, MineStats& st, std::string& err) {
    const std::filesystem::path to(std::u8string(csv.begin(), csv.end()));
    std::error_code ec;
    if (std::filesystem::equivalent(std::filesystem::path(std::u8string(pgn.begin(), pgn.end())), to, ec)) { err = "The puzzles need a file of their own"; return false; }
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!out) { err = "Could not write " + csv; return false; }
    out << "PuzzleId,FEN,Moves,Rating,RatingDeviation,Popularity,NbPlays,Themes,GameUrl,OpeningTags\n";
    MineOptions opt;
    opt.nodes = nodes;
    const bool ok = mine_puzzles(pgn, opt, [&](const MinedPuzzle& z) {
        out << z.id << ',' << z.before << ',';
        for (size_t i = 0; i < z.moves.size(); ++i) out << (i ? " " : "") << z.moves[i];
        out << ',' << z.rating << ",100,80,200," << z.themes << ',' << z.url << ",\n";
    }, [&](uint64_t games) {
        if (games % 100 == 0) log << "info string pzmine " << games << " games, " << st.puzzles << " puzzles" << std::endl;
    }, st, err);
    if (!ok) return false;
    out.flush();
    if (!out) { err = "Could not write " + csv; return false; }
    return true;
}

} // namespace rs::db

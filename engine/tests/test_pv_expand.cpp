// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Training positions taken from the PVs of Lichess cloud evaluations (parse_lichess_eval_line_multi in
// src/data/stream_parser.cpp). Build (from engine/, after `make`):
//   g++ -std=c++20 -O2 -Isrc -pthread tests/test_pv_expand.cpp $(ls src/*/*.native.o) -o tests/test_pv_expand
// (with another ARCH use the matching object files, e.g. *.x86-64-avx2.o)
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/core/position.hpp"
#include "../src/core/movegen.hpp"
#include "../src/data/stream_parser.hpp"
#include "../src/eval/eval.hpp"
#include <iostream>
#include <string>
#include <vector>

using namespace rs;
using namespace rs::Data;

static int g_passed = 0;
static int g_failed = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_passed++; } \
    else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } \
} while (0)

namespace {

struct PV { std::string score; std::string line; };   // score: "\"cp\":30" or "\"mate\":-3"
struct EvalObj { int depth; std::vector<PV> pvs; };

std::string make_line(const std::string& fen, const std::vector<EvalObj>& evals) {
    std::string s = "{\"fen\":\"" + fen + "\",\"evals\":[";
    for (size_t i = 0; i < evals.size(); ++i) {
        if (i) s += ",";
        s += "{\"pvs\":[";
        for (size_t j = 0; j < evals[i].pvs.size(); ++j) {
            if (j) s += ",";
            s += "{";
            if (!evals[i].pvs[j].score.empty()) s += evals[i].pvs[j].score + ",";
            s += "\"line\":\"" + evals[i].pvs[j].line + "\"}";
        }
        s += "],\"knodes\":123456,\"depth\":" + std::to_string(evals[i].depth) + "}";
    }
    return s + "]}";
}

std::vector<TrainingSampleCompact> run(const std::string& line, int plies, int lines, int min_depth = 18,
                                       double keep = 1.0) {
    std::vector<TrainingSampleCompact> out;
    EvalLineOptions o;
    o.pv_keep = keep;
    o.min_depth = min_depth;
    o.pv_plies = plies;
    o.pv_lines = lines;
    parse_lichess_eval_line_multi(line, out, o);
    return out;
}

// The FEN after playing `moves` (UCI, separated by spaces) from `fen`
std::string fen_after(const std::string& fen, const std::string& moves) {
    Position p;
    p.set_fen(fen);
    size_t i = 0;
    while (i < moves.size()) {
        size_t j = moves.find(' ', i);
        if (j == std::string::npos) j = moves.size();
        Move m = p.parse_uci_move(moves.substr(i, j - i));
        if (m == MOVE_NONE) return "";
        p.do_move_internal(m);
        i = j + 1;
    }
    return p.to_fen();
}

const std::string AFTER_E4 = "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1";
const std::string PV1 = "e7e5 g1f3 b8c6 f1b5 a7a6 b5a4 g8f6";
const std::string PV2 = "c7c5 g1f3 d7d6 d2d4 c5d4 f3d4";

void test_root_only() {
    const std::string line = make_line(AFTER_E4, {{30, {{"\"cp\":30", PV1}, {"\"cp\":35", PV2}}}});
    auto v = run(line, 0, 5);
    CHECK(v.size() == 1, "no expansion: only the position itself");
    if (v.size() != 1) return;
    CHECK(v[0].fen == AFTER_E4, "root FEN");
    CHECK(v[0].eval_cp == -30, "score from the side to move (black): -30");
    CHECK(v[0].has_eval, "has_eval");
    Position p; p.set_fen(AFTER_E4);
    CHECK(move_to_uci(v[0].best_move) == "e7e5", "best move = first PV move");

    TrainingSampleCompact legacy;
    CHECK(parse_lichess_eval_line(line, legacy, 18), "legacy parser accepts the line");
    CHECK(legacy.fen == v[0].fen && legacy.eval_cp == v[0].eval_cp && legacy.best_move == v[0].best_move &&
          legacy.ply == v[0].ply && legacy.result_stm == v[0].result_stm, "legacy parser = first sample");
}

void test_first_pv() {
    const std::string line = make_line(AFTER_E4, {{30, {{"\"cp\":30", PV1}, {"\"cp\":35", PV2}}}});
    auto v = run(line, 4, 1);
    CHECK(v.size() == 5, "root + 4 plies along PV 1 (all quiet), got " << v.size());
    if (v.size() != 5) return;
    const char* prefixes[4] = {"e7e5", "e7e5 g1f3", "e7e5 g1f3 b8c6", "e7e5 g1f3 b8c6 f1b5"};
    const char* nexts[4]    = {"g1f3", "b8c6", "f1b5", "a7a6"};
    for (int k = 0; k < 4; ++k) {
        CHECK(v[k + 1].fen == fen_after(AFTER_E4, prefixes[k]), "PV position " << (k + 1));
        CHECK(move_to_uci(v[k + 1].best_move) == nexts[k], "best move at ply " << (k + 1));
        const int want = (k % 2 == 0) ? 30 : -30;   // Black moves at the root, so White is to move after an odd number
                                                    // of plies
        CHECK(v[k + 1].eval_cp == want, "inherited score at ply " << (k + 1) << ": " << v[k + 1].eval_cp);
    }
}

void test_second_pv_and_capture_filter() {
    const std::string line = make_line(AFTER_E4, {{30, {{"\"cp\":30", PV1}, {"\"cp\":35", PV2}}}});
    auto v = run(line, 4, 2);
    // PV 2 gives three positions: after c7c5 (+35, next g1f3), after g1f3 (-35, next d7d6) and after d7d6 (+35, next
    // d2d4). After d2d4 the next move, c5d4, is a capture, so that position is skipped.
    CHECK(v.size() == 8, "root + 4 (PV 1) + 3 (PV 2), got " << v.size());
    if (v.size() != 8) return;
    CHECK(v[5].fen == fen_after(AFTER_E4, "c7c5") && v[5].eval_cp == 35, "PV 2 ply 1");
    CHECK(v[7].fen == fen_after(AFTER_E4, "c7c5 g1f3 d7d6") && v[7].eval_cp == 35, "PV 2 ply 3");
    for (auto& s : v) {
        Position p; p.set_fen(s.fen);
        CHECK(!p.in_check() && !p.is_capture_or_promo(s.best_move), "every sample is quiet");
    }
    CHECK(run(line, 4, 1).size() == 5 && run(line, 4, 9).size() == 8, "pv_lines beyond the PV count is harmless");
}

void test_depth_budget() {
    const std::string line = make_line(AFTER_E4, {{30, {{"\"cp\":30", PV1}}}});
    CHECK(run(line, 10, 1, 28).size() == 3, "depth 30, min 28: at most 2 plies");
    const std::string shallow = make_line(AFTER_E4, {{18, {{"\"cp\":30", PV1}}}});
    CHECK(run(shallow, 10, 1, 18).size() == 1, "depth = min_depth: no expansion");
    CHECK(run(shallow, 10, 1, 19).empty(), "below min_depth: nothing");
    CHECK(run(line, 100, 1, 1).size() == 7, "PV of 7 moves: 6 positions with a known next move + root");
}

void test_deepest_eval_wins() {
    const std::string line = make_line(AFTER_E4, {
        {22, {{"\"cp\":10", PV2}}},
        {34, {{"\"cp\":40", PV1}}},
        {40, {{"", "d7d5"}}},                 // deeper, but without a score, so it is ignored
        {34, {{"\"cp\":45", PV1}}},           // equally deep and later in the list, so it wins
    });
    auto v = run(line, 2, 1);
    CHECK(v.size() == 3, "root + 2 plies of the chosen eval");
    if (v.size() != 3) return;
    CHECK(v[0].eval_cp == -45 && move_to_uci(v[0].best_move) == "e7e5", "last of the deepest evals with a score");
}

void test_mate_and_check_root() {
    // 1.e4 d5 2.Bb5+ puts Black in check. PV: c7c6 b5a4 d5e4 ...
    const std::string fen = "rnbqkbnr/ppp1pppp/8/1B1p4/4P3/8/PPPP1PPP/RNBQK1NR b KQkq - 1 2";
    const std::string line = make_line(fen, {{30, {{"\"mate\":-7", "c7c6 b5a4 d5e4 b1c3 g8f6"}}}});
    CHECK(run(line, 0, 1).empty(), "root in check, no expansion: nothing");
    TrainingSampleCompact legacy;
    CHECK(!parse_lichess_eval_line(line, legacy, 18), "legacy parser still rejects a check position");
    auto v = run(line, 4, 1);
    // After c7c6 (next b5a4, quiet) the position is used, after b5a4 (next d5e4, a capture) it is skipped, after d5e4
    // (next b1c3) and after b1c3 (next g8f6) it is used.
    CHECK(v.size() == 3, "3 quiet positions along the PV, got " << v.size());
    if (v.size() != 3) return;
    CHECK(v[0].eval_cp == -3000, "mate for Black, White to move: -3000");
    CHECK(v[1].eval_cp == -3000, "after d5e4, White to move again: -3000");
    CHECK(v[2].eval_cp == 3000, "after b1c3, Black to move: +3000");
}

void test_root_capture_and_bad_pv() {
    // the best move at the root is a capture, so the root is dropped, but quiet positions later in the PV are used
    const std::string fen = fen_after(Position::START_FEN, "e2e4 d7d5");
    const std::string line = make_line(fen, {{30, {{"\"cp\":20", "e4d5 d8d5 b1c3 d5a5 d2d4"}}}});
    CHECK(run(line, 0, 1).empty(), "capture as best move, no expansion: nothing");
    auto v = run(line, 4, 1);
    // After e4d5 (next d8d5, a capture) skipped; after d8d5 (next b1c3), b1c3 (next d5a5) and d5a5 used.
    CHECK(v.size() == 3, "3 positions after the captures, got " << v.size());

    // an illegal move ends the walk, and nothing after it is used
    const std::string bad = make_line(AFTER_E4, {{30, {{"\"cp\":30", "e7e5 g1f3 e1e8 f1b5 a7a6"}}}});
    auto w = run(bad, 4, 1);
    CHECK(w.size() == 2, "root + the position before the illegal move's position, got " << w.size());

    CHECK(run("not json", 4, 2).empty() && run("{\"fen\":\"8/8/8/8/8/8/8/8 w - - 0 1\",\"evals\":[]}", 4, 2).empty(),
          "malformed lines give nothing");
}

void test_keep_fraction() {
    // Over many lines: pv_keep 0 keeps only the roots, 0.5 keeps about half of the PV positions, and the choice is
    // the same every time.
    const std::string line = make_line(AFTER_E4, {{40, {{"\"cp\":30", PV1}, {"\"cp\":35", PV2}}}});
    CHECK(run(line, 8, 2, 18, 0.0).size() == 1, "pv_keep 0: root only");
    CHECK(run(line, 8, 2, 18, 1.0).size() == 10, "pv_keep 1: root + 6 (PV 1) + 3 (PV 2)");
    const auto a = run(line, 8, 2, 18, 0.5), b = run(line, 8, 2, 18, 0.5);
    bool same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); ++i) same = a[i].fen == b[i].fen;
    CHECK(same, "pv_keep is deterministic");
    CHECK(!a.empty() && a[0].fen == AFTER_E4, "pv_keep never drops the root");

    size_t kept = 0, total = 0;
    // the share that the hash keeps, measured on many different PV positions
    for (const char* first : {"e7e5", "c7c5", "e7e6", "c7c6", "d7d5", "g8f6", "d7d6", "g7g6", "b7b6", "a7a6"}) {
        const std::string pv = std::string(first) + " g1f3 b8c6 b1c3 g8f6 f1e2 h7h6 a2a3 a7a5 h2h3 b7b6 c2c3";
        const std::string l = make_line(AFTER_E4, {{40, {{"\"cp\":0", pv}}}});
        total += run(l, 12, 1, 18, 1.0).size() - 1;
        kept  += run(l, 12, 1, 18, 0.5).size() - 1;
    }
    CHECK(total > 50 && kept > total / 5 && kept < total * 4 / 5, "pv_keep 0.5 keeps roughly half: " << kept << "/" << total);
}

} // namespace

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();

    test_root_only();
    test_first_pv();
    test_second_pv_and_capture_filter();
    test_depth_budget();
    test_deepest_eval_wins();
    test_mate_and_check_root();
    test_root_capture_and_bad_pv();
    test_keep_fraction();

    std::cout << "test_pv_expand: " << g_passed << " passed, " << g_failed << " failed" << std::endl;
    return g_failed == 0 ? 0 : 1;
}

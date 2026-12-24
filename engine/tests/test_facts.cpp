// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The facts behind the comment on a move (src/explain/facts): scores and loss, lines with their labels, changes in
// attacks, null-move threats, refutation, and the parser for the arguments of explain and facts.
#include "../src/core/bitboard.hpp"
#include "../src/core/position.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/explain/explain.hpp"
#include "../src/explain/facts.hpp"

#include <cmath>
#include <deque>
#include <cstdio>
#include <string>

using namespace rs;
using namespace rs::Explain;
namespace F = rs::Explain::Facts;

static int passed = 0, failed = 0;
#define CHECK(cond, what) do { if (cond) ++passed; else { ++failed; std::printf("FAIL %s\n", std::string(what).c_str()); } } while (0)

static F::MoveFacts facts(const std::string& args) {
    MoveInput in;
    if (!parse_move_input(args, in)) return F::MoveFacts();
    return F::gather(in);
}
static bool has(Bitboard b, const char* sq) { return (b & Bitboards::square_bb(str_to_square(sq))) != 0; }

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    // the net that ships with rsBase (run from engine\), because the checks on routes search with it
    rs::NNUE::global_network().load("rsengine.rsnnue");

    // ...Be7-d6 is the engine's first choice, so nothing is lost; three lines are given
    const std::string before = "r2q1rk1/1bp1bppp/p4nn1/1p1P4/3Q4/1BN1BN1P/PP3PP1/R2R2K1 b - - 0 15";
    {
        const auto f = facts("fen " + before + " played e7d6 before cp 22 after cp 22 best e7d6 f3g5 f8e8 a2a4 h7h6 g5e4 d6e5"
                             " reply f3g5 f8e8 a2a4 h7h6 g5e4 d6e5 line2 d8c8 c3e4 f8d8 e4f6 e7f6 score2 cp 29 line3 d8b8 c3e4 score3 cp 31");
        CHECK(f.ok, "golden: gathered");
        CHECK(f.lines.size() == 3, "golden: three lines");
        CHECK(f.played_rank == 0, "golden: the played move is line 1");
        CHECK(f.loss < 0.005 && f.quality == F::Q_EXCELLENT, "golden: no loss, excellent");
        CHECK(f.best_reply.is_ok() && move_to_uci(f.best_reply) == "f3g5", "golden: best reply");
        CHECK(f.refutation.empty(), "golden: no refutation for a good move");
        CHECK(f.played_line.quiet1 >= 1 && f.played_line.end >= f.played_line.quiet1, "golden: quiet nodes found");
        // the bishop on d6 attacks g3 and h2, which adds attack units on White's king zone from the first quiet
        // position to the end
        CHECK(f.lines[0].tags_them & F::T_KING_EXPOSED, "golden: White's king zone gets more attackers (" + F::tag_names(f.lines[0].tags_them) + ")");
    }

    // parser: line 2 stands in for alt when alt is not sent
    {
        MoveInput in;
        CHECK(parse_move_input("fen " + before + " played e7d6 best e7d6 line2 d8c8 c3e4 score2 cp 29", in), "parse: ok");
        CHECK(in.alt == "d8c8" && in.alt_score.known && in.alt_score.v == 29, "parse: line 2 gives alt");
        CHECK(in.more.size() == 1 && in.more[0].size() == 2, "parse: one extra line");
        CHECK(!parse_move_input("played e2e4", in), "parse: no fen");
    }

    // a blunder: the queen moves to a square where it is captured
    {
        const auto f = facts("fen 4k3/8/8/8/8/1n6/8/3QK3 w - - 0 1 played d1d4 before cp 600 after cp -400 reply b3d4");
        CHECK(f.ok && f.quality == F::Q_BLUNDER, std::string("blunder: quality ") + F::quality_name(f.quality));
        CHECK(f.refutation.size() == 1 && move_to_uci(f.refutation[0]) == "b3d4", "blunder: refutation");
        CHECK(f.threat_after.found && f.threat_after.gain >= 800, "blunder: the queen hangs after the move");
    }

    // a fork: the knight attacks rook and queen at once
    {
        const auto f = facts("fen 4k3/8/8/1r3q2/8/8/4N3/4K3 w - - 0 1 played e2d4 before cp -900 after cp -400");
        CHECK(has(f.attacks.newly_attacked, "b5") && has(f.attacks.newly_attacked, "f5"), "fork: b5 and f5 newly attacked");
        CHECK(f.our_threat.found && f.our_threat.gain >= 500, "fork: the threat after the move wins material");
    }

    // the pawn on b4 attacks the knight on c3: Nd5 meets the threat, g3 does not
    {
        const std::string fen = "4r1k1/8/8/8/1p6/2N4P/P4PP1/6K1 w - - 0 1";
        const auto f = facts("fen " + fen + " played c3d5 before cp 0 after cp 0");
        CHECK(f.threat_before.valid && f.threat_before.found, "threat: the knight is attacked before the move");
        CHECK(f.threat_after.valid && !f.threat_after.found, "threat: gone after Nd5");
        const auto g = facts("fen " + fen + " played g2g3 before cp 0 after cp -250");
        CHECK(g.threat_after.found, "threat: still there after g3");
        CHECK(g.quality == F::Q_BLUNDER || g.quality == F::Q_MISTAKE, std::string("threat: g3 loses (") + F::quality_name(g.quality) + ")");
    }

    // no null-move threat in check or in a king and pawn ending
    {
        Position p;
        p.set_fen("4k3/8/8/8/8/8/4r3/4K3 w - - 0 1");   // White is in check and cannot pass
        CHECK(!F::threat_of(p, BLACK).valid, "null move: not while in check");
        p.set_fen("4k3/4p3/8/8/8/8/4P3/4K3 w - - 0 1");
        CHECK(!F::threat_of(p, BLACK).valid, "null move: not in a king and pawn ending");
    }

    // a line with a trade: material and trade labels at the end, read only at a quiet position
    {
        Position p;
        p.set_fen("3rk3/8/8/3r4/8/8/3R4/3QK3 w - - 0 1");
        const std::vector<Move> line{p.parse_uci_move("d2d5")};
        Position q = p; StateInfo s1; q.do_move(line[0], s1);
        std::vector<Move> l2 = line;
        l2.push_back(q.parse_uci_move("d8d5"));
        StateInfo s2; q.do_move(l2[1], s2);
        l2.push_back(q.parse_uci_move("d1d5"));
        const auto L = F::read_line(p, l2, Score());
        CHECK(L.end == 3 && L.quiet1 == 3, "trade: only the end is quiet (" + std::to_string(L.quiet1) + ":" + std::to_string(L.end) + ")");
        CHECK(L.material >= 450, "trade: a rook up at the end");
        CHECK((L.tags_us & F::T_MATERIAL_UP) && (L.tags_us & F::T_TRADE), "trade: labels " + F::tag_names(L.tags_us));
    }

    // a label that does not last is dropped: a pawn is won and given back
    {
        Position p;
        p.set_fen("6k1/5ppp/8/3p4/8/8/5PPP/3R2K1 w - - 0 1");
        std::vector<std::string> u{"d1d5", "g8f8", "d5d8", "f8e7", "d8a8", "e7e6"};
        std::vector<Move> mv;
        Position q = p;
        std::deque<StateInfo> st;
        for (auto& x : u) { Move m = q.parse_uci_move(x); mv.push_back(m); st.emplace_back(); q.do_move(m, st.back()); }
        const auto L = F::read_line(p, mv, Score());
        CHECK(L.tags_us & F::T_MATERIAL_UP, "lasting: the pawn stays won (" + F::tag_names(L.tags_us) + ")");
    }

    // a gain that is given back gets no label; one that shows only at the end is in end_us and not in tags_us
    {
        auto read = [](const char* fen, std::vector<std::string> u) {
            Position p; p.set_fen(fen);
            std::vector<Move> mv; Position q = p; std::deque<StateInfo> st;
            for (auto& x : u) { Move m = q.parse_uci_move(x); mv.push_back(m); st.emplace_back(); q.do_move(m, st.back()); }
            return F::read_line(p, mv, Score());
        };
        const auto back = read("1r4k1/5ppp/8/3p4/8/8/1P3PPP/3R2K1 w - - 0 1", {"d1d5", "g8f8", "g2g3", "b8b2"});
        CHECK(!(back.tags_us & F::T_MATERIAL_UP) && !(back.end_us & F::T_MATERIAL_UP) && back.material == 0, "given back: no material label");
        const auto late = read("6k1/5ppp/8/3p4/8/8/5PPP/3R2K1 w - - 0 1", {"g2g3", "g8f8", "d1d5"});
        CHECK(!(late.tags_us & F::T_MATERIAL_UP) && (late.end_us & F::T_MATERIAL_UP), "late: outcome only (" + F::tag_names(late.tags_us) + " / " + F::tag_names(late.end_us) + ")");
    }

    // the limits of the move quality, on the expected score
    CHECK(F::quality_of(0.019) == F::Q_EXCELLENT && F::quality_of(0.02) == F::Q_GOOD && F::quality_of(0.05) == F::Q_INACCURACY &&
          F::quality_of(0.10) == F::Q_MISTAKE && F::quality_of(0.20) == F::Q_BLUNDER, "quality edges");

    // the output of the UCI command
    {
        const std::string d = F::facts_command("fen " + before + " played e7d6 before cp 22 after cp 22 best e7d6 f3g5");
        CHECK(d.rfind("facts played=e7d6", 0) == 0 && d.find(" quality=excellent") != std::string::npos, "dump: " + d.substr(0, 80));
        CHECK(F::facts_command("nonsense") == "facts", "dump: bad input");
    }

    std::printf("Fact pack: %d passed, %d failed.\n", passed, failed);
    return failed ? 1 : 0;
}

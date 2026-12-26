// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Reference positions for "describe": what a strong player would expect the text to say about each position, and what
// it must not say. The expectations come from chess and not from the current output. A failing case is therefore
// either a gap in src/explain or a wrong expectation; fix the one that is wrong.
//
// Every case also runs general checks that hold for any position (see check_general): no repeated sentence, no plans
// for pieces in endgames without pieces, no advice on castling or development in endgames, no attack on the king
// without a queen, and no sentence about who is better.
//
// Build and run (from engine\):
//   g++ -std=c++20 -O2 -Isrc tests/test_explain_ref.cpp $(ls src/*/*.cpp | grep -v main.cpp) -o test_explain_ref -pthread
//   ./test_explain_ref            all cases, failures only
//   ./test_explain_ref -v         also print the text of every case
//   ./test_explain_ref <name>     only the cases whose name contains <name>, with their text
//   ./test_explain_ref sweep [N]  the general checks on every position of N random games (default 300), seeded,
//                                 so a failure can be reproduced; prints the first failures with their FEN

#include "../src/explain/explain.hpp"
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/core/position.hpp"
#include "../src/core/movegen.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <random>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct Case {
    const char* name;
    const char* fen;
    std::vector<const char*> must;     // every phrase must appear (case-sensitive)
    std::vector<const char*> must_not; // no phrase may appear
    const char* args = nullptr;        // optional arguments after the FEN ("eval cp -10")
};

// "full 1" goes before "pv", because the line takes the rest of the arguments
std::string with_full(const std::string& args) {
    const size_t p = args.find(" pv ");
    if (args.rfind("pv ", 0) == 0) return "full 1 " + args;
    return p == std::string::npos ? args + " full 1" : args.substr(0, p) + " full 1" + args.substr(p);
}

// the text as the app shows it, at most three sentences
std::string describe(const Case& c) {
    if (!c.args) return rs::Explain::describe_position(c.fen);
    const std::string t = rs::Explain::handle_command("describe", std::string("fen ") + c.fen + " " + c.args);
    return t.substr(t.find(' ') + 1);
}
// All sentences ("full 1"). The facts of each case are checked on this text; which of them are shown is checked with
// kShown.
std::string describe_full(const Case& c) {
    if (!c.args) return rs::Explain::describe_position(c.fen, rs::Explain::Score(), {}, true, true);
    const std::string t = rs::Explain::handle_command("describe", with_full(std::string("fen ") + c.fen + " " + c.args));
    return t.substr(t.find(' ') + 1);
}

// One line per idea; the name says what the position is about. The cases with "plangate 0" test how plans are found
// (routes, targets, breaks). The app does not show these plans, because rsengine's depth-7 lines do not carry them
// out within ten plies.
const std::vector<Case> kCases = {
    // ---- openings and development
    {"start", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
     {"Material is level"},
     {"about equal", "outpost", "attack the", "isolated", "passed", "break", "better"}},
    {"ahead_in_development", "rnbqkbnr/pppp1ppp/8/4p3/2B1P3/2N2N2/PPPP1PPP/R1BQK2R b KQkq - 5 4",
     {"White is ahead in development", "Black", "finish developing the pieces"},
     {"Black is ahead", "king toward the center"}},
    {"uncastled_king", "r1bqk2r/pp2bppp/2n1pn2/2pp4/3P4/2PBPN2/PP1N1PPP/R1BQ1RK1 b kq - 1 9",
     {"king on e8 is the more exposed one, still in the center", "castle soon"},
     {"White has not castled", "Black has not castled"}},   // the exposed king already says it
    // Scheveningen with Bc4-b3: the bishop sees e6 and f7 down an open diagonal, so it is not bad even with White's
    // pawns on e4 and f4
    {"scheveningen_bb3_not_bad", "r1b2rk1/1pq1bppp/p1nppn2/8/3NPP2/1BN1B3/PPP3PP/R2Q1RK1 w - - 3 11",
     {"Scheveningen"},
     {"hemmed in", "bad bishop"}},
    // both kings uncastled behind a closed centre (d6/e5 against d3/e4): nothing about castling
    {"uncastled_closed_center", "r1bqk2r/ppp2ppp/2np1n2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQK2R w KQkq - 0 9",
     {"castle soon"},
     {"has not castled", "Neither side has castled"}, "plangate 0"},
    {"queens_gambit_breaks", "rnbqkbnr/ppp1pppp/8/3p4/3P4/8/PPP1PPPP/RNBQKBNR w KQkq - 0 2",
     {"Material is level"},
     {"isolated", "outpost on", "attack the", "e2-e4 break"}},   // c2-c4 is the break here, not e2-e4

    // ---- pawn structures
    {"iqp_white", "r2qr1k1/1b2bppp/p1n1pn2/1p6/3P4/P1N2N2/BP3PPP/R1BQR1K1 w - - 0 13",
     {"White has an isolated queen's pawn", "blockade d5", "d4-d5"},
     // the sentence about the isolated queen's pawn already says it
     {"Black has an isolated queen's pawn", "an isolated pawn on d4"}, "plangate 0"},
    // d5 is isolated, but White's own d4-pawn stands in front of it: a blocked pawn, not an IQP (Gholami - Das 2025)
    {"blocked_isolated_d5", "2bqr3/r5kp/n4pp1/p2p4/1p1P1N1P/1P2PNP1/P2Q4/2R1R1K1 w - - 3 32",
     {"pawn on e3 is backward"},
     {"isolated queen's pawn", "blockade d4"}},
    {"iqp_black", "r1bq1rk1/pp2bppp/2n2n2/3p4/8/2N1PN2/PP2BPPP/R1BQ1RK1 b - - 0 10",
     {"Black has an isolated queen's pawn", "blockade d4", "isolated pawn on d5"},
     {"White has an isolated queen's pawn", "an isolated pawn on d5 and"}},
    {"hanging_pawns", "r1bq1rk1/p3bppp/2n2n2/2pp4/8/2N1PN2/PP2BPPP/R1BQ1RK1 w - - 0 12",
     {"Black's hanging pawns", "c- and d-files"},
     {"White's hanging pawns", "isolated pawn on a7"}},   // the targets are c5 and d5, not the pawn on a7
    {"carlsbad", "r1bq1rk1/pp1nbppp/2p2n2/3p2B1/3P4/2NBP3/PPQ1NPPP/R3K2R w KQ - 0 9",
     {"Carlsbad", "minority attack", "b4-b5", "c6"},
     {"isolated"}},
    {"opposite_castling", "r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/2KR1B1R b - - 4 9",
     {"opposite wings"},
     {"castle soon", "has not castled"}},
    {"sveshnikov_d5", "r1bqkb1r/5ppp/p1np4/1p1Np3/4P3/N7/PPP2PPP/R2QKB1R w KQkq - 0 11",
     {"pawn on d6 is backward", "knight on d5", "...f7-f5"},
     {"isolated"}, "plangate 0"},
    {"kid_closed_center", "r1bq1rk1/pp2npbp/3p1np1/2pPp3/2P1P3/2N2N2/PP2BPPP/R1BQ1RK1 w - - 0 9",
     {"...f7-f5"},   // the typical break of this structure, which starts with a double step
     {"isolated", "attack the open king"}, "plangate 0"},
    {"doubled_c_pawns", "r1bqk2r/pppp1ppp/2n2n2/4p3/4P3/2P2N2/P1PP1PPP/R1BQKB1R w KQkq - 0 5",
     {"doubled pawns on the c-file", "half-open b-file"},
     {"attack the open king"}, "plangate 0"},
    {"backward_c3_open_king", "r1bq1r1k/pp3p2/2n1p3/3p4/3P4/2PB1N2/P1Q2PPP/R4RK1 w - - 0 15",
     {"attack the exposed king on h8", "pawn on c3 is backward"},
     {"White's king on g1 is the more exposed"}, "plangate 0"},
    {"rook_seventh", "3r2k1/1R3pp1/p6p/8/8/7P/5PP1/6K1 w - - 0 1",
     {"seventh rank", "b7", "passed pawn on a6"},
     {"escape square"}},
    {"queenside_majority", "2r3k1/pp3ppp/8/8/4P3/8/P4PPP/4R1K1 w - - 0 1",
     {"Black has a queenside pawn majority"},
     {"White has a queenside pawn majority"}},

    // locked pawn chains: each side strikes at the base of the other's chain
    {"french_chain", "r1bqkb1r/pp1n1ppp/2n1p3/2ppP3/3P4/2PB1N2/PP3PPP/RNBQK2R w KQkq - 0 7",
     {"The pawn chains are locked (a French-type structure): White's d4-e5 against Black's e6-d5", "White with f5 against e6"},
     {"King's Indian"}},
    {"kid_chain", "r1bq1rk1/pppnn1bp/3p2p1/3Pp3/2P1Pp2/2N2N2/PP2BBPP/R2QNRK1 w - - 0 13",
     {"(a King's Indian-type structure): White's e4-d5 against Black's d6-e5", "White with c5 against d6"},
     {"French"}},
    {"no_locked_chain", "r1bqk2r/ppp1npbp/2np2p1/4p3/2PPP3/2N2N2/PP2BPPP/R1BQK2R w KQkq - 0 7", {}, {"pawn chains"}},
    // named structures with a plan for each side; a break is named only when the pawn can walk to its square
    {"maroczy", "r2q1rk1/pp1bppbp/2np1np1/8/2PNP3/2N1B3/PP2BPPP/R2Q1RK1 w - - 2 10",
     {"White has a Maroczy bind: the pawns on c4 and e4 control d5 against Black's pawn on d6", "counterplay with ...b5"},
     {"...f5", "Hedgehog"}},   // ...f5 is blocked by the knight on f6
    {"hedgehog", "rn1q1rk1/1b2bppp/pp1ppn2/8/2P1P3/2N1QNP1/PP3PBP/R1B2RK1 w - - 2 11",
     {"Black has a Hedgehog setup (a6, b6, d6, e6) against White's pawns on c4 and e4", "...b5 or ...d5"},
     {"Maroczy", "...d6-d5 break"}},   // the break is mentioned once, in the sentence about the structure
    {"benoni", "rnbqr1k1/pp3pbp/3p1np1/2pP4/4P3/2N2N2/PP2BPPP/R1BQ1RK1 w - - 6 10",
     {"This is a Benoni structure, White's pawn on d5 against Black's pawns on c5 and d6", "White has the central majority and aims for e5",
      "Black has the queenside majority and aims for ...b5"},
     {"e4-e5 break"}},
    {"czech_benoni_is_a_chain", "r1bq1rk1/pp1nbppp/3p1n2/2pPp3/2P1P3/2N2N2/PP2BPPP/R1BQK2R w KQ - 5 8",
     {"The pawn chains are locked"}, {"Benoni structure"}},
    {"stonewall_white", "r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P1P2/2PBPN2/PP4PP/RNBQ1RK1 w - - 4 8",
     {"White has a Stonewall (c3, d4, e3, f4): a knight on e5 is the usual aim, e4 is a hole for Black's pieces",
      "White's dark-squared bishop is hemmed in by its own pawns"}, {}},
    {"stonewall_dutch", "rnb1k2r/pp2q1pp/2pbpn2/3p1p2/2PP4/1P3NP1/P3PPBP/RNBQ1RK1 w kq - 1 8",
     {"Black has a Stonewall (c6, d5, e6, f5)", "e5 is a hole for White's pieces", "Black's light-squared bishop"}, {}},
    {"colle_is_not_stonewall", "r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P4/2PBPN2/PP1N1PPP/R1BQ1RK1 w - - 5 8", {}, {"Stonewall"}},
    {"sicilian_d5_hole", "rnbq1rk1/1p2bppp/p2p1n2/4p3/4P3/1NN5/PPP1BPPP/R1BQ1RK1 w - - 4 9",
     {"In this Sicilian structure Black's pawns on d6 and e5 leave a hole on d5", "Black's freeing break is ...d5", "(Nc3-d5)"},
     {"...d6-d5 break"}, "plangate 0"},
    {"scheveningen", "r1bq1rk1/pp2bppp/2nppn2/8/3NPP2/2N5/PPP1B1PP/R1BQ1RK1 w - - 1 9",
     {"This is a Scheveningen structure: Black's pawns on d6 and e6 guard the center", "...d5 or ...e5"}, {"...d6-d5 break"}},
    {"dragon", "r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/R3KB1R w KQ - 3 9",
     {"This is a Dragon structure (Black's pawns on d6 and g6): the bishop on g7"}, {}},
    {"reversed_dragon", "r2q1rk1/ppp1b1pp/1nn1bp2/4p3/8/2NPBNP1/PP2PPBP/2RQ1RK1 w - - 2 11",
     {"reversed Dragon structure (White's pawns on d3 and g3)"}, {"Maroczy"}},
    {"classical_sicilian_unnamed", "r2qkb1r/pp1bpppp/2np1n2/6B1/3NP3/2N5/PPP2PPP/R2QKB1R w KQkq - 5 7", {},
     {"Sicilian structure", "Scheveningen", "Dragon"}},
    {"english_not_maroczy", "r1bqk1nr/pp3pbp/2np2p1/2p1p3/2P1P3/2N3P1/PP1PNPBP/R1BQK2R w KQkq - 0 7", {}, {"Maroczy", "Hedgehog"}},
    // After ...Be7-d6 the square e5 is attacked by Bd6 and Ng6 and held by the queen alone, so no knight route may go
    // through it. No white piece aims at Black's king.
    {"golden_shot_bd6", "r2q1rk1/1bp2ppp/p2b1nn1/1p1P4/3Q4/1BN1BN1P/PP3PP1/R2R2K1 w - - 0 16",
     {"pawn on c7 is backward"}, {"Nf3-e5", "Black's king on g8 is the more exposed one", "Equal", "Engine"}},
    // knight routes: to an outpost, and from the rim back into play
    {"outpost_route", "r1bq1rk1/1p2bppp/p1np1n2/4p3/4P3/1NN1B3/PPP1BPPP/R2Q1RK1 w - - 0 10",
     {"bring a knight to the outpost on d5 (Nc3-d5)"}, {}, "plangate 0"},
    {"outpost_long_route", "r1bq1rk1/pp3ppp/2pb1n2/3p4/1P1P4/NQPB1N2/P4PPP/R4RK1 w - - 0 12",
     // c4 is attacked by Na3, Bd3 and Qb3 and held by the pawn on d5 alone. A knight there loses a pawn (Bxc4 dxc4
     // Qxc4), so the route fails the exchange check.
     {"prepare the ...a7-a5 break"}, {"(Nf6-d7-b6-c4)", "outpost on c4"}, "plangate 0"},
    {"rim_knight", "r2q1rk1/pbp1bppp/1pnp1n2/4p3/2B1P3/2NP3N/PPP2PPP/R1BQ1RK1 w - - 0 9",
     {"improve the knight on h3, which has only 1 safe square (Nh3-g5-f3)"}, {}, "plangate 0 pv h3g5 h7h6 g5f3 d8d7"},
    {"no_rim_knight", "r2q1rk1/pbp1bppp/1pnp1n2/4p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1 w - - 0 9", {}, {"improve the knight"}},
    // the worst rook: behind its own pawn while no rook has a file yet, with its way to an open or half-open file
    {"rook_to_half_open", "r4rk1/1b2bppp/p2ppn2/1p6/3NP3/1BN2P2/PPP3PP/R4RK1 w - - 0 14",
     {"bring the rook on a1 to the half-open d-file (Ra1-d1)"}, {"use the half-open d-file"}, "plangate 0"},
    {"rook_to_open", "r2q1rk1/1p1bbppp/p1n1pn2/3p4/3P1B2/P1NB1N2/1P3PPP/R2Q1RK1 w - - 0 12",
     {"bring the rook on a1 to the open c-file (Ra1-c1)"}, {}, "plangate 0"},
    {"rook_already_on_file", "r2q1rk1/1p1bbppp/p1n1pn2/3p4/3P1B2/P1NB1N2/1P3PPP/2RQ1RK1 w - - 0 12",
     {"bring the rook on a8 to the open c-file (Ra8-c8)"}, {"bring the rook on f1", "bring the rook on c1"}, "plangate 0"},
    {"rook_not_while_capture", "r4rk1/1b2bppp/p2ppn2/1p6/3NP3/1BN5/PPP2PPP/R4RK1 w - - 0 14", {"Black threatens Nxe4"}, {"bring the rook on a1"}, "plangate 0"},
    {"rook_castling_pending", "r3k2r/pp1bbppp/2n1pn2/q2p4/3P1B2/2NBPN2/PP3PPP/R2QK2R w KQkq - 0 10", {}, {"bring the rook"}},
    // The worst bishop is mentioned only with an engine line that moves it. The line gives the square and the text
    // gives the reason. The rook on b1 blocks the pawn on b2, so no line pushes it; the lines keep the blockade and
    // bring up the king.
    {"plan_gate_rook_ending", "6k1/5ppp/8/8/8/8/1p3PPP/1R4K1 w - - 0 40",
     {"keep the passed pawn on b2 blockaded", "bring the king toward the center"}, {"push the passed pawn on b2"}},
    {"bishop_with_line", "4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19",
     {"improve the bishop on d7, which has only 2 safe squares (Bd7-e6)"}, {}, "plangate 0 pv h7h6 a1d1 d7e6 h3h4"},
    {"bishop_without_line", "4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19", {}, {"improve the bishop"}},
    {"bishop_line_elsewhere", "4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19", {}, {"improve the bishop"}, "pv h7h6 a1d1 d6e6 h3h4"},

    // ---- endgames
    {"rook_endgame_passer", "8/5pk1/2r3p1/P7/8/6P1/5PK1/R7 w - - 0 1",
     {"rook endgame", "passed pawn on a5", "rooks belong behind the passed pawn on a5"},
     {"castle", "finish developing", "attack the"}},
    // a textbook Lucena position: the setup is named instead of the general rule for rook endgames
    {"lucena", "1K1k4/1P6/8/8/8/8/r7/2R5 w - - 0 1",
     {"Lucena position", "the rook on c1 cuts Black's king off from the pawn", "build a bridge", "passed pawn on b7"},
     {"castle", "outside passed pawn", "Philidor"}},
    {"lucena_rook_pawn_is_not", "K7/P1k5/8/8/8/8/r7/1R6 w - - 0 1", {}, {"Lucena"}},
    {"lucena_king_not_cut_off", "2K5/2P5/3k4/8/8/8/r7/7R w - - 0 1", {}, {"Lucena", "cuts"}},
    {"philidor", "3k4/8/r7/3PK3/8/8/8/7R w - - 0 1",
     {"Black has the Philidor defence", "the rook on a6 keeps White's king back"},
     {"Lucena", "push the passed pawn"}},
    // a won K+P vs K keeps the plan to push the pawn
    {"kpk_win_keeps_push", "4k3/8/3K4/8/4P3/8/8/8 b - - 0 1", {"push the passed pawn on e4"}, {}},
    // with the pawn already on the sixth rank, next to the rook, this is not a Philidor setup
    {"philidor_pawn_on_sixth", "3k4/8/r2P4/4K3/8/8/8/7R w - - 0 1", {}, {"Philidor"}},
    {"philidor_engine_disagrees", "3k4/8/r7/3PK3/8/8/8/7R w - - 0 1", {}, {"Philidor"}, "eval cp 600"},
    // short-side defence and the rule of five (the conditions were checked against the Syzygy table KRPvKR)
    {"short_side_defence", "3K4/1r3k2/8/4P3/8/8/3R4/8 b - - 0 1",
     {"Black has the short-side defence: the king on f7", "the rook on b7 checks from the long side", "known draw"}, {"Lucena"}},
    {"short_side_pawn_on_fourth", "3K4/1r3k2/8/8/4P3/8/3R4/8 b - - 0 1", {}, {"short-side"}},
    {"rule_of_five", "5r2/8/8/1k1KP3/8/8/8/2R5 w - - 0 1",
     {"By the rule of five White wins: the pawn's rank (5) plus the files the king is cut off by (2)"}, {"known draw"}},
    {"rule_of_five_one_file_short", "3r4/8/8/8/1K1P1k2/8/8/4R3 w - - 0 1", {}, {"rule of five"}},
    {"rook_cuts_king_off", "8/8/6k1/8/3PK3/8/r7/5R2 w - - 0 1",
     {"White's rook on f1 cuts Black's king off from the pawn on d4 along the f-file"},
     {"Lucena", "Philidor"}},
    {"rook_not_cutting", "8/8/2k5/8/3PK3/8/r7/5R2 w - - 0 1", {}, {"cuts"}},

    // ---- king and pawn against king: the exact result (key squares, opposition)
    {"kpk_key_square", "4k3/8/3K4/8/4P3/8/8/8 b - - 0 1",
     {"White's king on d6 stands on a key square of the pawn on e4 (d6, e6 and f6)", "so the pawn will promote"},
     {"draw"}},
    {"kpk_opposition_draw", "8/8/4k3/8/4K3/4P3/8/8 w - - 0 1",
     {"This is a draw", "White's king cannot force its way to the key squares of the pawn on e3 (d5, e5 and f5)", "Black has the opposition"},
     {"should be winning", "The kings face each other", "stands on a key square", "push the passed pawn"}},
    // the same kings and pawn: whoever has to move must give way
    {"kpk_zugzwang_defender", "8/8/4k3/8/4K3/4P3/8/8 b - - 0 1",
     {"Black is in zugzwang: with White to move it would be a draw"}, {"This is a draw"}},
    {"kpk_zugzwang_attacker", "8/8/4k3/8/4K3/4P3/8/8 w - - 0 1",
     {"White is in zugzwang: with Black to move the pawn would promote"}, {"Black is in zugzwang"}},
    {"kpk_no_zugzwang", "4k3/8/3K4/8/4P3/8/8/8 b - - 0 1", {"key square"}, {"zugzwang"}},
    {"kpk_win_not_on_key_square", "8/4k3/8/3K4/4P3/8/8/8 w - - 0 1",
     {"passed pawn on e4"},
     {"key square", "draw"}},
    {"kpk_rook_pawn", "1k6/8/8/P7/8/1K6/8/8 w - - 0 1",
     {"This is a draw", "key squares of the pawn on a5 (b7 and b8)"},
     {"should be winning", "opposition"}},
    {"kpk_pawn_falls", "8/8/8/8/3kP3/8/8/7K b - - 0 1",
     {"This is a draw", "Black's king takes the pawn on e4"},
     {"key square", "should be winning"}},
    {"kpk_distant_opposition", "8/8/8/4k3/8/8/4P3/4K3 w - - 0 1",
     {"This is a draw", "key squares of the pawn on e2 (d4, e4 and f4), and Black has the opposition"},
     {"should be winning"}},

    // ---- the wrong bishop
    {"wrong_bishop_corner", "7k/8/6K1/7P/8/8/8/3B4 w - - 0 1",
     {"This is a draw", "White's bishop cannot control h8, where the h-pawn promotes, and Black's king holds that corner"},
     {"should be winning", "push the passed pawn"}},
    {"right_bishop", "7k/8/6K1/7P/8/8/8/2B5 w - - 0 1",
     {"passed pawn on h5"},
     {"cannot control", "draw", "corner"}},
    {"wrong_bishop_king_away", "8/8/3k4/7P/5K2/8/8/3B4 w - - 0 1",
     {"the h-pawn only wins if Black's king is kept out of the h8 corner"},
     {"This is a draw"}},
    {"wrong_bishop_black", "8/8/8/8/p7/2k5/4b3/1K6 w - - 0 1",
     {"This is a draw", "Black's bishop cannot control a1"},
     {"should be winning"}},

    // ---- bishops of opposite colours
    {"ocb_far_passers", "8/5k2/8/2P3P1/8/4B3/5K2/1b6 w - - 0 1",
     {"White's passed pawns on c5 and g5 are four files apart", "usually win"},
     {"only a draw"}},
    {"ocb_close_passers", "8/5k2/8/3PP3/8/4B3/5K2/1b6 w - - 0 1",
     {"only a draw"},
     {"files apart"}},
    {"ocb_heavy_pieces", "2r2bk1/5pp1/7p/8/2B5/8/5PPP/2R3K1 w - - 0 1",
     {"White's bishop on c4 aims at the squares around the black king on g8", "tend to favour the attacker"},
     {"only a draw"}},
    {"same_bishops_heavy_pieces", "2r3k1/1b3pp1/7p/8/2B5/8/5PPP/2R3K1 w - - 0 1", {}, {"opposite-coloured", "aims at"}},

    // ---- the engine's score, and compensation
    // the score is used, but never turned into a sentence here; test_score.cpp tests the verdict
    {"verdict_engine_winning", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", {}, {"should be winning", "+3"}, "eval cp 300"},
    {"verdict_engine_slight", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", {}, {"slightly better", "+1"}, "eval cp 100"},
    // Smith-Morra Gambit after 4.Nxc3: White is a pawn down and the engine's score is level
    {"gambit_compensation", "rnbqkbnr/pp1ppppp/8/8/4P3/2N5/PP3PPP/R1BQKBNR b KQkq - 0 4",
     {"White is a pawn down but has compensation"}, {"slightly better", "about equal"}, "eval cp -10"},
    {"gambit_no_engine_score", "rnbqkbnr/pp1ppppp/8/8/4P3/2N5/PP3PPP/R1BQKBNR b KQkq - 0 4", {}, {"compensation"}},
    {"gambit_refuted", "rnbqkbnr/pp1ppppp/8/8/4P3/2N5/PP3PPP/R1BQKBNR b KQkq - 0 4", {}, {"compensation"}, "eval cp -300"},
    // a hanging piece is not compensation, because the material is about to change
    {"no_compensation_with_captures", "rnbqkb1r/pppp1ppp/8/4p3/4P1n1/8/PPPP1PPP/RNBQKBNR w KQkq - 2 3", {}, {"compensation"}, "eval cp 250"},
    {"opposite_bishops", "8/5pk1/6p1/3b4/P7/4B1P1/5P1K/8 w - - 0 1",
     {"opposite colours", "only a draw", "White is up a pawn"},
     {"should be winning"}},
    {"bad_bishop_vs_knight", "6k1/1b3p2/p3p1p1/1p1pP2p/1P1P3P/P4NP1/5PK1/8 w - - 0 1",
     {"bishop on b7", "hemmed in", "light squares"},
     {"Black's bishop pair"}},
    {"pawn_endgame_opposition", "8/8/4k3/8/4K3/4P3/8/8 b - - 0 1",
     {"opposition", "White has the opposition"},
     {"a piece on", "Black has the opposition"}},
    {"outside_passed_pawn", "8/5ppp/8/P4k2/8/5PPP/5K2/8 w - - 0 1",
     {"passed pawn on a5", "outside passed pawn"},
     {"a piece on", "blockade"}},       // there are no pieces, so the king has to stop it
    {"king_cannot_catch", "8/1P3k2/8/8/8/8/5K2/8 w - - 0 1",
     {"passed pawn on b7", "cannot catch"},
     {"a piece on", "blockade", "outside passed pawn"}},
    {"king_takes_the_new_queen", "8/7p/8/4P2k/8/8/8/K7 w - - 0 1",
     {"can catch the passed pawn on e5"},
     {"a piece on", "cannot catch"}},   // 1.e6 Kg6 2.e7 Kf7 3.e8=Q+ Kxe8
    {"king_catches", "8/8/8/P2k4/8/8/8/6K1 b - - 0 1",
     {"passed pawn on a5"},
     {"a piece on", "cannot catch", "should be winning"}},
    {"rook_vs_rook_bare", "8/8/4k3/8/8/2K5/r7/7R w - - 0 1",
     {"Material is level"},
     {"passed", "push", "attack", "equal"}},
    {"queen_vs_bare_king", "4k3/8/8/8/8/8/8/3QK3 w - - 0 1",
     {"White is up a queen", "mate"},
     {"pawn cover", "Black's plan", "Both sides", "and bring the king toward the center", "fighting piece"}},

    // ---- tactics on the board
    {"mate_in_one", "r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4",
     {"White can mate with Qxf7#"},
     {"Black has the more dangerous threats", "slightly better", "about equal"}},
    {"mate_threat", "r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3",
     {"White threatens mate with Qxf7#"},
     {"Black can mate"}},
    {"loose_knight", "rnbqkb1r/pppp1ppp/8/4p3/4P1n1/8/PPPP1PPP/RNBQKBNR w KQkq - 2 3",
     {"knight on g4 can be taken"},
     {}},
    {"pin_on_c3", "rnbqk2r/pppp1ppp/5n2/4p3/1b1PP3/2N5/PPP2PPP/R1BQKBNR w KQkq - 1 4",
     {"knight on c3 is pinned to the king by the bishop on b4"},
     {"f2-f4"}},
    {"trapped_bishop", "rn1qkbnr/ppp1pppp/8/3p4/3P4/1P2P3/b1P2PPP/RNBQKBNR w KQkq - 0 5",
     {"bishop on a2"},
     {}},
    {"overloaded_knight", "k7/3b3p/5n2/8/8/8/2B5/3R2K1 w - - 0 1",
     {"knight on f6 is overloaded: it alone guards the bishop on d7 and the pawn on h7"},
     {}},
    {"back_rank", "6k1/5ppp/8/8/8/8/5PPP/3R2K1 b - - 0 1",
     {"back rank", "threatens mate with Rd8#"},
     {}},
    {"two_knights_draw", "8/8/8/5N2/8/8/4N3/k2K4 w - - 0 1",
     {"White is up 2 knights", "draw", "two knights cannot force mate"},
     {"Black has the better placed pieces", "should be winning"}},
    {"same_coloured_bishops", "4B3/1B6/8/k7/8/8/3K4/8 b - - 0 1",
     {"draw", "same colour"},
     {"should be winning"}},
    {"fifty_move_rule", "1K1k4/8/8/8/8/8/4r3/8 b - - 100 142",
     {"Black is up a rook", "fifty moves"},
     {}},
    {"bishop_pair_wins", "3B4/8/8/k7/8/8/3K2B1/8 b - - 0 1",   // one light-squared and one dark-squared bishop: a win
     {"White is up 2 bishops"},
     {"draw"}},
    {"no_pieces_no_activity", "8/5ppp/8/P4k2/8/5PPP/5K2/8 b - - 0 1",
     {"outside passed pawn"},
     {"pieces are more active", "better placed pieces", "freedom for the pieces", "pieces have more scope"}},
    {"checkmated", "7k/6Q1/6K1/8/8/8/8/8 b - - 0 1", {"Black is checkmated"}, {}},
    {"stalemated", "7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", {"stalemated"}, {}},
    // ---- urgent positions without long-term plans
    // White is in check and the rook on a1 hangs (Alekseenko - Vaishali 2025)
    {"in_check_no_plans", "r5k1/1p4pp/3Q4/1N1Pp3/2P4q/pP1nb2B/P5PP/R4r1K w - - 0 26",
     {"White is in check"},
     {"outpost", "plan", "wants to", "half-open"}},
    // Black's queen is attacked. The king on e8 can still castle, so nothing about the back rank (Maurizzi - Murzin
    // 2025).
    {"queen_attacked_no_plans", "2r1k2r/1b2bppp/p3p3/q1p3P1/1P2PP1P/2N1Bn2/1PP2Q2/1K1R1B1R b k - 0 19",
     {"Black must look after the queen on a5"},
     {"back rank", "plan", "break"}},
    // the king on g7 has castled long ago: exposed, but not "in the center" (Kollars - Donchenko 2025)
    {"king_g7_not_center", "2r4r/npR1bpk1/p3p1p1/1q1pP2p/3P3P/P3NN2/1PQ2PPK/2R5 b - - 5 23",
     {},
     {"still in the center"}},
};

// Comments on moves ("explain"). The lines and scores come from rsengine (depth 14, 1 thread) and are stored here, so
// the test needs no net and gives the same result on every build. Scores are from the mover's point of view, as the
// app sends them.
struct MoveCase {
    const char* name;
    const char* args;                   // the arguments of the UCI "explain" command
    std::vector<const char*> must;      // "a|b" means either a or b
    std::vector<const char*> must_not;
};
const std::vector<MoveCase> kMoveCases = {
    {"queen_blunder", "fen rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2 played d8g5 before cp -38 after cp -947 best g8f6 f3e5 d7d6 e5f3 f6e4 b1c3 e4c3 d2c3 d6d5 f1d3 reply f3g5 h7h6 g5f3 g8f6 f3e5 b8c6 e5c6 d7c6 f2f3 f8e7",
     {"Nxg5", "queen", "Better was|Stronger was|The engine prefers"},
     {"top choice", "sacrific", "The engine agrees"}},
    {"missed_mate", "fen r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4 played h5f3 before mate 1 after cp -214 best h5f7 reply c6d4 f3d1 f6e4 d2d3 e4f2 e1f2 d7d5 c4b3 f8c5 f2e1",
     {"Qxf7#", "checkmate|mate on the spot"},
     {"top choice", "The engine agrees"}},
    {"royal_fork", "fen r1b1kbnr/pppp1ppp/2n2q2/1N2p3/4P3/8/PPPP1PPP/R1BQKBNR w KQkq - 3 4 played b5c7 before cp 429 after cp 430 best b5c7 e8d8 c7a8 f6e7 g1f3 f7f5 d2d3 b7b6 a8b6 a7b6 reply e8d8 c7a8 b7b6 g1f3 f6g6 d2d3 c8b7 a8b6 a7b6 c2c3",
     {"king", "rook on a8", "Nxa8"},
     {"Better was", "Stronger was", "mistake", "top choice"}},
    {"back_rank_blunder", "fen 6k1/5ppp/8/8/8/8/r4PPP/1R4K1 w - - 0 1 played b1b7 before mate 1 after mate -2 best b1b8 reply a2a1 b7b1 a1b1",
     {"mate", "Ra1"},
     {"top choice", "The engine agrees"}},
    {"stalemate_blunder", "fen 7k/8/6K1/8/8/8/8/5Q2 w - - 0 1 played f1f7 before mate 1 best f1f8",
     {"stalemates", "drawn", "Qf8#"},
     {"top choice", "winning", "The engine agrees", "king safety"}},
    {"parry_mate", "fen r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3 played g7g6 before cp 21 after cp 10 best d8e7 h5d1 g8f6 b1c3 c6d4 g1f3 c7c6 e1g1 b7b5 c4b3 reply h5f3 d8f6 c2c3 d7d6 d2d3 a7a6 a2a4 c8e6 b1a3 f8e7",
     {"Qxf7#", "parries the threat|stops the mate threat"},
     {"ignores", "Better was", "Stronger was"}},
    {"ignore_mate", "fen r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3 played g8f6 before cp 21 after mate -1 best d8e7 h5d1 g8f6 b1c3 c6d4 g1f3 c7c6 e1g1 b7b5 c4b3 reply h5f7",
     {"mates in 1", "Qxf7#"},
     {"parries", "top choice"}},
    {"free_knight", "fen rnbqkb1r/pppp1ppp/8/4p3/4P1n1/8/PPPP1PPP/RNBQKBNR w KQkq - 2 3 played d1g4 before cp 296 after cp 275 best d1g4 b8c6 g4g3 f8e7 g3g7 e7f6 g7g3 c6d4 b1a3 h7h5 reply b8c6 g4g3 h7h5 f1c4 d8f6 c2c3 h5h4 g3f3 f6g6 d2d3",
     {"knight"},
     {"Better was", "Stronger was", "mistake", "sacrific"}},
    {"opening_e4", "fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 played e2e4 before cp 39 after cp 30 best e2e4 d7d5 e4d5 c7c6 d5c6 b8c6 b1c3 e7e5 f1b5 g8f6 reply e7e5 g1f3 b8c6 f1b5 a7a6 b5c6 d7c6 e1g1 c8g4 d2d3",
     {"center"},
     {"Better was", "Stronger was", "mistake", "blunder", "loses", "drops"}},
    {"castle_kingside", "fen r1bqk2r/pppp1ppp/2n2n2/2b1p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 4 4 played e1g1 before cp -5 after cp -40 best d2d3 d7d6 a2a4 a7a5 e1g1 e8g8 c1e3 c6d4 h2h3 c7c6 reply f6e4 b1c3 e4f6 d2d4 c5d4 f3d4 c6d4 f1e1 e8g8 e1e5",
     {"castles"},
     {"blunder", "improves White's king safety"}},
    {"promotion", "fen 8/1P3k2/8/8/8/8/5K2/8 w - - 0 1 played b7b8q before cp 2793 after cp 3073 best b7b8q f7e7 f2e3 e7d7 b8b7 d7e8 b7c6 e8e7 e3e4 e7f8 reply f7e6 b8d8 e6f7 d8d6 f7g8 d6e6 g8h8 e6f6 h8h7 f6f7",
     {"promotes to a queen"},
     {"Better was", "Stronger was", "mistake", "king safety"}},
    {"rook_hangs", "fen 4k3/8/8/3b4/8/8/8/R3K3 w - - 0 1 played a1a8 before cp 95 after cp 0 best a1a7 d5c6 e1f2 c6d7 f2g1 d7g4 g1h2 g4f5 h2g2 f5c8 reply d5a8",
     // Going from +0.95 to 0.00 in an ending of rook against bishop costs under 10 points of expected score. Like the
     // app's label, the text then says what the move leaves hanging and names the better move, without the
     // refutation.
     {"hanging", "Ra7"},
     {"top choice", "The engine agrees"}},
    {"pin_knight", "fen rnbqkb1r/pppp1ppp/5n2/4p3/3PP3/2N5/PPP2PPP/R1BQKBNR b KQkq - 0 3 played f8b4 before cp 27 after cp -118 best e5d4 d1d4 b8c6 d4d3 f8c5 c1f4 e8g8 e1c1 c5f2 d3d2 reply d4e5 f6e4 d1g4 d7d5 g4g7 h8f8 a2a3 b4c3 b2c3 d8h4",
     {"Better was|Stronger was|The engine prefers", "exd4"},
     {"top choice", "The engine agrees"}},
    {"mate_delivered", "fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1 played d1d8 before mate 1 best d1d8",
     {"Rd8#", "checkmate|mate"},
     {"Better was"}},
    {"forced_mate", "fen 5r1k/6pp/7N/8/2Q5/8/6PP/6K1 w - - 0 1 played c4g8 before mate 2 after mate 1 best c4g8 f8g8 h6f7 reply f8g8 h6f7",
     {"forces mate in 2", "Nf7#"},
     {"Better was", "sacrifice the queen on g8, a sound"}},
    // No score in the text: the text is cached while the search goes on, so a number would go out of date. The better
    // move is still named.
    {"loss_on_app_curve", "fen r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3 played d2d3 before cp 240 after cp 60 best f1b5",
     {"Bb5"}, {"+2.4", "+0.6", "evaluation goes"}},
    {"small_loss_when_winning", "fen r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3 played d2d3 before cp 500 after cp 350 best f1b5",
     // +5.0 to +3.5 costs under 2 points of expected score, so there is nothing to criticize
     {}, {"from +5.0 to +3.5", "Better was", "Stronger was"}},
    // only evaluation terms that set the played move apart from the best one are named
    {"king_safety_not_distinguishing", "fen rn1qkbnr/p1p2ppp/3p4/1p2p3/4PP1P/4KN2/PPPPb1P1/RNBQ1B1R b kq - 1 6 played d8e7 before cp 30 after cp 0 best d8d7",
     {}, {"king safety"}},
    // before castling, a developing move says nothing about the own king
    {"king_safety_before_castling", "fen rn1qkbnr/p1p2ppp/3p4/1p2p3/4PP1P/4KN2/PPPPb1P1/RNBQ1B1R b kq - 1 6 played d8e7 before cp 60 after cp -40 best a7a6",
     {}, {"improves Black's king safety"}},
    {"king_safety_distinguishing", "fen r4rk1/5pbp/4p1p1/P2p1P2/P1pPn3/2B1P2B/N4qKP/R2QR3 w - - 0 29 played g2h1 prev h4f2 prevscore cp -114 before cp 0 after cp -11 best g2h1 f2h4 d1f3 e4f2 h1g2 f2e4 reply a8b8 e1e2 f2h4 d1f1 b8b3 c3e1 h4h6 h3g2 g6f5 g2e4",
     {"improves White's king safety"}, {}},
    {"unlike_better_move", "fen rnb1kbnr/pp1p2pp/2p5/4ppq1/8/N1P2P2/PPQPP1PP/R1BK1BNR b kq - 4 7 played e8f7 before cp 30 after cp -40 best g8e7",
     {"7...Kf7 weakens Black's king position, unlike 7...Ne7"}, {}},
    {"no_unlike_when_best_also_weakens", "fen rnb1kbnr/pp1p2pp/2p5/4ppq1/8/N1P2P2/PPQPP1PP/R1BK1BNR b kq - 4 7 played e8f7 before cp 30 after cp -40 best e8e7",
     {}, {"unlike"}},
    // At most two sentences. The refutation and the better move stay; the side issue ("It also drops ...") and the
    // note about the hard position go. The refutation then has to name the move, because the first sentence is gone.
    {"main_part_two_sentences", "fen 1Q1k3r/p3npp1/2p1q3/8/1b3PPp/7P/PBPr2B1/1R4KR b - - 3 22 played d8d7 before cp 443 after cp -164 alt d8d7 altscore cp -208 best e7c8 b8e5 e6c4 b2d4 c4d4 e5d4 d2d4 g2c6 h8h6 c6g2 reply b8a7 d7e8 b2e5 f7f6 b1b4 f6e5 b4b8 e8f7 b8h8",
     {"22...Kd7 allows 23.Qxa7+", "Stronger was 22...Nc8"}, {"It also", "hard position", "It allows"}},
    // trades and the material balance: the side that is ahead trades pieces, the side that is behind trades pawns
    {"trade_queens_when_ahead", "fen 3qk3/pp3ppp/8/8/8/8/PPP2PPP/3QK3 w - - 0 1 played d1d8 before cp 120 after cp 130 best d1d8",
     {"White is a pawn up, and trading pieces usually helps the side with more material"}, {"down"}},
    {"trade_queens_when_behind_costs", "fen 3qk3/ppp2ppp/8/8/8/8/PP3PPP/3QK3 w - - 0 1 played d1d8 before cp -60 after cp -150 best e1e2",
     {"White is a pawn down; trading pieces usually helps the side with more material"}, {}},
    {"trade_queens_when_behind_engine_agrees", "fen 3qk3/ppp2ppp/8/8/8/8/PP3PPP/3QK3 w - - 0 1 played d1d8 before cp -60 after cp -60 best d1d8",
     {}, {"trading"}},
    {"trade_pawns_when_ahead_costs", "fen 4k3/p5pp/1p6/2p5/3P4/8/PP3PPP/4K3 w - - 0 1 played d4c5 before cp 120 after cp 40 best e1d2",
     {"White is a pawn up; trading pawns usually helps the side with less material"}, {}},
    {"trade_pawns_when_behind", "fen 4k3/pp4p1/8/2p5/1P6/P7/5PPP/4K3 b - - 0 1 played c5b4 before cp -100 after cp -100 best c5b4",
     {"Black is a pawn down, and trading pawns usually helps the side with less material"}, {}},
    {"threat_qh5", "fen r1bqkbnr/pppp1ppp/2n5/4p3/2B1P3/8/PPPP1PPP/RNBQK1NR w KQkq - 2 3 played d1h5 before cp 19 after cp -21 best g1f3 g8f6 d2d3 f8c5 b1c3 e8g8 e1g1 d7d6 c3a4 c5b6 reply d8e7 h5d1 g8f6 b1c3 c6d4 g1f3 c7c6 e1g1 b7b5 c4b3",
     {"threatens mate with Qxf7#"},
     {"top choice", "The engine agrees", "improves White's king safety"}},
};

// ---------------------------------------------------------------- general checks

std::vector<std::string> sentences(const std::string& t) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < t.size(); ++i) {
        cur += t[i];
        if ((t[i] == '.' || t[i] == '!' || t[i] == '?') && (i + 1 == t.size() || t[i + 1] == ' ')) {
            size_t a = cur.find_first_not_of(' ');
            if (a != std::string::npos) out.push_back(cur.substr(a));
            cur.clear();
        }
    }
    if (cur.find_first_not_of(' ') != std::string::npos) out.push_back(cur);   // text without a final full stop
    return out;
}

bool has(const std::string& s, const std::string& w) { return s.find(w) != std::string::npos; }
// "a|b|c": any of them
bool has_any(const std::string& s, const std::string& alts) {
    size_t a = 0;
    while (true) {
        size_t b = alts.find('|', a);
        if (has(s, alts.substr(a, b == std::string::npos ? std::string::npos : b - a))) return true;
        if (b == std::string::npos) return false;
        a = b + 1;
    }
}

std::vector<std::string> check_general(const std::string& fen, const std::string& t) {
    std::vector<std::string> err;
    rs::Position pos;
    pos.set_fen(fen);
    auto ss = sentences(t);
    if (ss.size() > 9) err.push_back("too long: " + std::to_string(ss.size()) + " sentences");
    for (size_t i = 0; i < ss.size(); ++i) {
        const std::string& s = ss[i];
        if (s.back() != '.' && s.back() != '!' && s.back() != '?') err.push_back("no full stop: [" + s + "]");
        if (!(s[0] >= 'A' && s[0] <= 'Z')) err.push_back("not capitalised: [" + s + "]");
        for (size_t j = 0; j < i; ++j) if (ss[j] == s) err.push_back("repeated: [" + s + "]");
    }
    const bool pieces = (pos.pieces(rs::KNIGHT) | pos.pieces(rs::BISHOP) | pos.pieces(rs::ROOK) | pos.pieces(rs::QUEEN)) != 0;
    const int np = std::popcount(pos.pieces(rs::KNIGHT, rs::BISHOP)) + 2 * std::popcount(pos.pieces(rs::ROOK)) + 4 * std::popcount(pos.pieces(rs::QUEEN));
    if (!pieces && (has(t, "a piece on") || has(t, "knight") || has(t, "rooks")) && !has(t, "is checkmated"))
        err.push_back("talks about pieces in a pawn endgame");
    if (np <= 6 && (has(t, "castle soon") || has(t, "finish developing") || has(t, "has not castled")))
        err.push_back("opening advice in an endgame");
    if (!pos.pieces(rs::QUEEN) && has(t, "attack the open king"))
        err.push_back("king attack without queens");
    // The description never says who is better. That is the job of the "verdict" command (score.cpp), which uses the
    // engine's score. A draw with its reason ("a draw, because ...") is a fact and may stay.
    for (const char* v : {"is slightly better", "stands clearly better", "is clearly better", "should be winning", "chances are about equal"})
        if (has(t, v)) err.push_back(std::string("verdict sentence in the description: \"") + v + "\"");
    return err;
}

} // namespace

// What the shown text (at most three sentences) must keep or leave out. The facts themselves are listed in kCases and
// checked on the full text.
struct ShownCase { const char* name; std::vector<const char*> must, must_not; };
const std::vector<ShownCase> kShown = {
    // the backward pawn on c7 must be shown, and nothing that holds for both sides alike
    {"golden_shot_bd6", {"pawn on c7 is backward"}, {"Material is level"}},
    // a fact that holds for both sides says nothing: level material, or the same plan for both
    {"start", {}, {"Material is level", "Both sides"}},
};

int main(int argc, char** argv) {
    rs::Bitboards::init();
    rs::Zobrist::init();
    rs::Eval::init();
    // the net that ships with rsBase (run from engine\), because the checks on routes search with it, as in the app
    rs::NNUE::global_network().load("rsengine.rsnnue");

    bool verbose = false;
    std::string only;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "-v")) verbose = true;
        else if (only.empty()) only = argv[i];
    }
    if (only == "sweep") {
        // In the random games a capture is preferred half of the time, so that all phases up to the endgame are
        // reached.
        const int games = argc > 2 ? std::atoi(argv[argc - 1]) : 300;
        std::mt19937 rng(12345);
        int positions = 0, bad = 0;
        for (int g = 0; g < std::max(1, games); ++g) {
            rs::Position pos;
            pos.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
            for (int ply = 0; ply < 300; ++ply) {
                const std::string fen = pos.to_fen();
                const std::string t = rs::Explain::describe_position(fen);
                const std::string full = rs::Explain::describe_position(fen, rs::Explain::Score(), {}, true, true);
                ++positions;
                auto err = check_general(fen, t);
                // the shown text may be empty, but the full one never is
                if (full.empty()) err.push_back("empty full text");
                for (auto& e : check_general(fen, full)) if (e.rfind("too long", 0) != 0) err.push_back("full text: " + e);
                const auto shown = sentences(t);
                if (shown.size() > 3) err.push_back("box text has " + std::to_string(shown.size()) + " sentences");
                for (auto& x : shown) if (!has(full, x)) err.push_back("box sentence not in the full text: [" + x + "]");
                if (!err.empty() && ++bad <= (verbose ? 100000 : 15)) {
                    std::cout << "FAIL " << fen << "\n       " << t << "\n";
                    for (auto& e : err) std::cout << "       - " << e << "\n";
                }
                rs::MoveList ml;
                rs::MoveGen::generate_legal(pos, ml);
                if (ml.empty()) break;
                rs::MoveList caps;
                rs::MoveGen::generate_legal(pos, caps, true);
                rs::Move m = (!caps.empty() && rng() % 2) ? caps[int(rng() % caps.size())] : ml[int(rng() % ml.size())];
                // the comment on the same move without engine lines, as with a GUI that sends none
                {
                    const std::string e = rs::Explain::handle_command("explain", "fen " + fen + " played " + rs::move_to_uci(m));
                    // an empty text is allowed here, a broken answer is not
                    if (e.rfind("explanation", 0) != 0 && ++bad <= (verbose ? 100000 : 15)) std::cout << "FAIL bad move explanation: " << fen << "\n";
                }
                // Every 5th position is also described in one of the other languages, in turn. No English word may be
                // left in a rarely used branch, and no Turkish word in the other languages.
                if (positions % 5 == 0) {
                    static const char* langs[] = {"tr", "es", "de", "fr", "ru", "pt-BR", "hi", "id", "fil"};
                    const char* lg = langs[(positions / 5) % 9];
                    const bool fil = !std::strcmp(lg, "fil");
                    rs::Explain::set_language(lg);
                    const std::string tt = rs::Explain::describe_position(fen) + " " +
                                           rs::Explain::handle_command("explain", "fen " + fen + " played " + rs::move_to_uci(m));
                    rs::Explain::set_language("en");
                    // Filipino keeps pawn, bishop and rook, so these three do not show an English branch there. It also
                    // says queenside and isolated queen's pawn, which are taken out before "queen" is looked for.
                    std::string en = tt;
                    if (fil)
                        for (const char* keep : {"queenside", "queen's pawn"})
                            for (size_t at; (at = en.find(keep)) != std::string::npos; ) en.erase(at, std::strlen(keep));
                    for (const char* w : {" the ", "White", "Black", " on ", " is ", " has ", "pawn", "knight", "bishop", "rook", "queen"}) {
                        if (fil && (!std::strcmp(w, "pawn") || !std::strcmp(w, "bishop") || !std::strcmp(w, "rook"))) continue;
                        if (has(en, w) && ++bad <= (verbose ? 100000 : 15)) { std::cout << "FAIL English in " << lg << " text (" << w << "): " << tt << "\n"; break; }
                    }
                    // Hindi has no Latin words besides moves, squares and opening names, which start with a capital:
                    // four lower-case letters in a row come from another language's branch
                    if (!std::strcmp(lg, "hi")) {
                        int run = 0;
                        bool name = false, leak = false;
                        std::string body = tt;   // without the word that starts the answer of the explain command
                        if (const size_t at = body.find(" explanation"); at != std::string::npos) body.erase(at, 12);
                        for (char ch : body) {
                            if (ch >= 'a' && ch <= 'z') { if (++run >= 4 && !name) leak = true; }
                            else { name = ch >= 'A' && ch <= 'Z'; run = 0; }
                        }
                        if (leak && ++bad <= (verbose ? 100000 : 15)) std::cout << "FAIL Latin word in hi text: " << tt << "\n";
                    }
                    // Indonesian and Filipino share the 5-language code paths, whose last branch is Portuguese
                    if (!std::strcmp(lg, "id") || fil)
                        for (const char* w : {" de ", " em ", " os ", " as ", "pe\xC3\xA3o", "pe\xC3\xB5" "es", "t\xC3\xAAm", " d\xC3\xA1 "})
                            if (has(tt, w) && ++bad <= (verbose ? 100000 : 15)) { std::cout << "FAIL Portuguese in " << lg << " text (" << w << "): " << tt << "\n"; break; }
                    // a Filipino text that took the Indonesian branch of a chain, or lost its "ay"
                    if (fil)
                        for (const char* w : {"Putih", "Hitam", "bidak", " di ", " yang ", " ay ay ", " ang ang ", " ng ng ", " sa sa "})
                            if (has(tt, w) && ++bad <= (verbose ? 100000 : 15)) { std::cout << "FAIL in fil text (" << w << "): " << tt << "\n"; break; }
                    if (std::strcmp(lg, "tr"))
                        for (const char* w : {"Beyaz", "Siyah", "piyon", "hamle", "şah"})
                            if (has(tt, w) && ++bad <= (verbose ? 100000 : 15)) { std::cout << "FAIL Turkish in " << lg << " text (" << w << "): " << tt << "\n"; break; }
                }
                rs::Position next;
                rs::StateInfo st;
                pos.do_move(m, st);
                next.set_fen(pos.to_fen());   // a new position for each ply, so that no StateInfo has to outlive the loop
                pos = next;
            }
        }
        std::cout << "Sweep: " << positions << " positions, " << bad << " with a failed general check.\n";
        return bad ? 1 : 0;
    }
    int pass = 0, fail = 0, phrases = 0, phrases_ok = 0;
    for (const Case& c : kCases) {
        if (!only.empty() && !has(c.name, only)) continue;
        const std::string full = describe_full(c);
        std::string t = describe(c);
        std::vector<std::string> err;
        // the facts are checked on the full text, because the shown one may drop a true fact for a more important one
        for (const char* w : c.must) { ++phrases; if (has(full, w)) ++phrases_ok; else err.push_back(std::string("missing: \"") + w + "\""); }
        for (const char* w : c.must_not) { ++phrases; if (!has(full, w)) ++phrases_ok; else err.push_back(std::string("must not say: \"") + w + "\""); }
        for (auto& e : check_general(c.fen, full)) if (e.rfind("too long", 0) != 0) err.push_back("full text: " + e);
        for (auto& e : check_general(c.fen, t)) err.push_back(e);
        // the shown text has at most three sentences, all from the full text; it may be empty
        const auto shown = sentences(t);
        if (shown.size() > 3) err.push_back("box text has " + std::to_string(shown.size()) + " sentences");
        for (auto& x : shown) if (!has(full, x)) err.push_back("box sentence not in the full text: [" + x + "]");
        for (const auto& k : kShown) {
            if (std::string(k.name) != c.name) continue;
            for (const char* w : k.must) { ++phrases; if (has(t, w)) ++phrases_ok; else err.push_back(std::string("box text misses: \"") + w + "\""); }
            for (const char* w : k.must_not) { ++phrases; if (!has(t, w)) ++phrases_ok; else err.push_back(std::string("box text must not say: \"") + w + "\""); }
        }
        if (err.empty()) ++pass; else ++fail;
        if (!err.empty() || verbose || !only.empty()) {
            std::cout << (err.empty() ? "ok   " : "FAIL ") << c.name << "\n       " << t << "\n";
            if (verbose || !only.empty()) std::cout << "  full " << full << "\n";
            for (auto& e : err) std::cout << "       - " << e << "\n";
        }
    }
    int mpass = 0, mfail = 0;
    for (const MoveCase& c : kMoveCases) {
        if (!only.empty() && !has(c.name, only)) continue;
        std::string t = rs::Explain::handle_command("explain", c.args);
        if (t.rfind("explanation ", 0) == 0) t = t.substr(12); else t.clear();
        std::vector<std::string> err;
        if (t.empty() && !c.must.empty()) err.push_back("empty text");
        for (const char* w : c.must) { ++phrases; if (has_any(t, w)) ++phrases_ok; else err.push_back(std::string("missing: \"") + w + "\""); }
        for (const char* w : c.must_not) { ++phrases; if (!has(t, w)) ++phrases_ok; else err.push_back(std::string("must not say: \"") + w + "\""); }
        auto ss = sentences(t);
        for (size_t i = 0; i < ss.size(); ++i) for (size_t j = 0; j < i; ++j) if (ss[i] == ss[j]) err.push_back("repeated: [" + ss[i] + "]");
        if (ss.size() > 2) err.push_back("too long: " + std::to_string(ss.size()) + " sentences (stage 3: two at most)");
        if (err.empty()) ++mpass; else ++mfail;
        if (!err.empty() || verbose || !only.empty()) {
            std::cout << (err.empty() ? "ok   " : "FAIL ") << "move:" << c.name << "\n       " << t << "\n";
            for (auto& e : err) std::cout << "       - " << e << "\n";
        }
    }
    fail += mfail;

    // Turkish: a few exact phrases (case endings on squares and pieces, Turkish piece letters), and for every case
    // above a text without any English left in it
    {
        struct TrCase { const char* cmd; const char* args; std::vector<const char*> must; };
        const std::vector<TrCase> tr_cases = {
            {"describe", "fen rnbqk2r/pppp1ppp/5n2/4p3/1b1PP3/2N5/PPP2PPP/R1BQKBNR w KQkq - 1 4", {"Beyazın c3'teki atı, b4'teki fil yüzünden şaha bağlı"}},
            {"describe", "fen 8/1P3k2/8/8/8/8/5K2/8 w - - 0 1", {"b7'de geçer piyonu var", "f7'deki şahı b7'deki geçer piyonu yakalayamaz"}},
            {"describe", "fen r1bq1rk1/pp2bppp/2n1pn2/8/3P4/2NB1N2/PP3PPP/R1BQ1RK1 w - - 0 10", {"d4'te izole vezir piyonu", "d5'i abluka"}},
            {"describe", "fen 8/8/4k3/8/8/2K5/r7/7R w - - 0 1", {"Materyal eşit"}},
            {"describe", "fen 8/8/8/5N2/8/8/4N3/k2K4 w - - 0 1", {"Beyazın 2 at fazlası var", "iki at zorla mat edemez"}},
            {"explain", "fen r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3 played g8f6 before cp 21 after mate -1 best d8e7 reply h5f7",
             {"Vxf7#", "1 hamlede mat"}},
            {"explain", "fen 8/1P3k2/8/8/8/8/5K2/8 w - - 0 1 played b7b8q before cp 2793 after cp 3073 best b7b8q", {"1.b8=V", "vezire terfi eder"}},
            {"describe", "fen 4k3/8/3K4/8/4P3/8/8/8 b - - 0 1", {"Beyazın d6'daki şahı e4'teki piyonun anahtar karelerinden birinde (d6, e6 ve f6)"}},
            {"describe", "fen 8/8/4k3/8/4K3/4P3/8/8 w - - 0 1", {"Pozisyon berabere, çünkü Beyazın şahı e3'teki piyonun anahtar karelerine (d5, e5 ve f5) zorla giremez ve opozisyon Siyahta"}},
            {"describe", "fen 7k/8/6K1/7P/8/8/8/3B4 w - - 0 1", {"Beyazın fili, h piyonunun terfi edeceği h8 karesini kontrol edemez"}},
            {"describe", "fen 3k4/8/r7/3PK3/8/8/8/7R w - - 0 1", {"Siyah Philidor savunmasını kurmuş: a6'daki kale"}},
            {"describe", "fen rnbqkbnr/pp1ppppp/8/8/4P3/2N5/PP3PPP/R1BQKBNR b KQkq - 0 4 eval cp -10", {"Beyaz bir piyon eksik ama karşılığı var"}},
            {"explain", "fen rnb1kbnr/pp1p2pp/2p5/4ppq1/8/N1P2P2/PPQPP1PP/R1BK1BNR b kq - 4 7 played e8f7 before cp 30 after cp -40 best g8e7", {"7...Ae7 hamlesi bunu yapmazdı"}},
            {"explain", "fen 3qk3/pp3ppp/8/8/8/8/PPP2PPP/3QK3 w - - 0 1 played d1d8 before cp 120 after cp 130 best d1d8", {"Beyaz bir piyon önde ve taş değişimi genellikle materyal üstünlüğü olan tarafa yarar"}},
            {"describe", "fen r2q1rk1/pbp1bppp/1pnp1n2/4p3/2B1P3/2NP3N/PPP2PPP/R1BQ1RK1 w - - 0 9 plangate 0 pv h3g5 h7h6 g5f3 d8d7", {"yalnızca 1 güvenli karesi olan h3'teki atı oyuna sokmak (Ah3-g5-f3)"}},
            {"describe", "fen r4rk1/1b2bppp/p2ppn2/1p6/3NP3/1BN2P2/PPP3PP/R4RK1 w - - 0 14 plangate 0", {"a1'deki kaleyi yarı açık d hattına getirmek (Ka1-d1)"}},
            {"describe", "fen 4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19 plangate 0 pv h7h6 a1d1 d7e6 h3h4", {"yalnızca 2 güvenli karesi olan d7'deki fili oyuna sokmak (Fd7-e6)"}},
            {"describe", "fen r1bqkb1r/pp1n1ppp/2n1p3/2ppP3/3P4/2PB1N2/PP3PPP/RNBQK2R w KQkq - 0 7", {"Fransız tipi kilitli piyon zincirleri (Beyazın d4-e5, Siyahın e6-d5)"}},
            {"describe", "fen r2q1rk1/pp1bppbp/2np1np1/8/2PNP3/2N1B3/PP2BPPP/R2Q1RK1 w - - 2 10", {"Beyazın Maroczy kıskacı var: c4 ve e4'teki piyonlar", "d5'i tutuyor"}},
            {"describe", "fen rnbqr1k1/pp3pbp/3p1np1/2pP4/4P3/2N2N2/PP2BPPP/R1BQ1RK1 w - - 6 10", {"Bu bir Benoni yapısı", "Beyaz merkezdeki piyon çoğunluğuyla e5 ilerleyişini hazırlar"}},
            {"describe", "fen rnbq1rk1/1p2bppp/p2p1n2/4p3/4P3/1NN5/PPP1BPPP/R1BQ1RK1 w - - 4 9", {"d5'te bir delik bırakıyor", "Siyah ise ...d5 kırılmasıyla rahatlamak ister"}},
        };
        const char* english[] = {" the ", "White", "Black", " on ", " and ", " is ", " has ", "pawn", "knight", "bishop", "rook", "queen"};
        rs::Explain::set_language("tr");
        int tpass = 0, tfail = 0;
        auto check_tr = [&](const std::string& what, const std::string& t, const std::vector<const char*>& must) {
            std::vector<std::string> err;
            if (t.empty()) err.push_back("empty text");
            for (const char* w : must) if (!has(t, w)) err.push_back(std::string("missing: \"") + w + "\"");
            for (const char* w : english) if (has(t, w)) err.push_back(std::string("English left: \"") + w + "\"");
            if (err.empty()) ++tpass; else ++tfail;
            if (!err.empty() || verbose) {
                std::cout << (err.empty() ? "ok   " : "FAIL ") << "tr:" << what << "\n       " << t << "\n";
                for (auto& e : err) std::cout << "       - " << e << "\n";
            }
        };
        for (const TrCase& c : tr_cases) {
            std::string t = rs::Explain::handle_command(c.cmd, std::string(c.cmd) == "describe" ? with_full(c.args) : std::string(c.args));
            t = t.substr(t.find(' ') + 1);
            check_tr(c.args, t, c.must);
        }
        for (const Case& c : kCases) check_tr(c.name, describe_full(c), {});
        for (const MoveCase& c : kMoveCases) {
            std::string t = rs::Explain::handle_command("explain", c.args);
            // nothing to say, which is allowed
            if (t.find(' ') == std::string::npos || t.substr(t.find(' ') + 1).empty()) continue;
            check_tr(c.name, t.substr(t.find(' ') + 1), {});
        }
        rs::Explain::set_language("en");
        std::cout << "Turkish commentary: " << tpass << "/" << (tpass + tfail) << " pass.\n";
        fail += tfail;
    }
    // Spanish, German, French, Russian, Portuguese: exact phrases (articles fused with prepositions, German and
    // Russian cases, local piece letters), and no English or Turkish word in any of the texts above
    {
        const char* pin = "fen rnbqk2r/pppp1ppp/5n2/4p3/1b1PP3/2N5/PPP2PPP/R1BQKBNR w KQkq - 1 4";
        const char* kpk = "fen 8/1P3k2/8/8/8/8/5K2/8 w - - 0 1";
        const char* promo = "fen 8/1P3k2/8/8/8/8/5K2/8 w - - 0 1 played b7b8q before cp 2793 after cp 3073 best b7b8q";
        const char* mate = "fen r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3 played g8f6 before cp 21 after mate -1 best d8e7 reply h5f7";
        struct LCase { const char* lang; const char* cmd; const char* args; const char* must; };
        const std::vector<LCase> cases = {
            {"es", "describe", pin, "el alfil de b4 clava al caballo de c3 contra el rey"}, {"es", "explain", promo, "1.b8=D corona dama"},
            {"es", "describe", kpk, "El rey de las negras en f7 no puede alcanzar el peón pasado de b7"}, {"es", "explain", mate, "dan mate en 1: 4.Dxf7#"},
            {"de", "describe", pin, "Der Läufer auf b4 fesselt den Springer auf c3 an den König"}, {"de", "explain", promo, "1.b8=D wandelt sich in eine Dame um"},
            {"de", "describe", kpk, "Der schwarze König auf f7 holt den Freibauern auf b7 nicht mehr ein"}, {"de", "explain", mate, "Weiß hat Matt in 1: 4.Dxf7#"},
            {"fr", "describe", pin, "Le fou en b4 cloue le cavalier en c3 devant le roi"}, {"fr", "explain", promo, "1.b8=D promeut en dame"},
            {"fr", "describe", kpk, "Le roi des Noirs en f7 ne peut pas rattraper le pion passé en b7"}, {"fr", "explain", mate, "matent en 1 : 4.Dxf7#"},
            {"ru", "describe", pin, "Слон на b4 связывает коня на c3"}, {"ru", "explain", promo, "1.b8=Ф превращается в ферзя"},
            {"ru", "describe", kpk, "Король чёрных на f7 не успевает догнать проходную на b7"}, {"ru", "explain", mate, "ставят мат в 1 ход: 4.Фxf7#"},
            {"pt-BR", "describe", pin, "O bispo de b4 crava o cavalo de c3 contra o rei"}, {"pt-BR", "explain", promo, "1.b8=D promove a dama"},
            {"pt-BR", "describe", kpk, "O rei das pretas em f7 não consegue alcançar o peão passado de b7"}, {"pt-BR", "explain", mate, "dão mate em 1: 4.Dxf7#"},
            {"de", "describe", "fen 4k3/8/3K4/8/4P3/8/8/8 b - - 0 1", "Der weiße König auf d6 steht auf einem Schlüsselfeld des Bauern auf e4"},
            {"ru", "describe", "fen 4k3/8/3K4/8/4P3/8/8/8 b - - 0 1", "Король белых на d6 стоит на ключевом поле пешки e4"},
            {"ru", "describe", "fen 8/8/4k3/8/4K3/4P3/8/8 w - - 0 1", "Это ничья: белый король не может пробиться на ключевые поля пешки e3 (d5, e5 и f5), и оппозиция у чёрных"},
            {"es", "describe", "fen 3k4/8/r7/3PK3/8/8/8/7R w - - 0 1", "Las negras tienen la defensa Philidor"},
            {"fr", "describe", "fen 8/5k2/8/2P3P1/8/4B3/5K2/1b6 w - - 0 1", "les pions passés des Blancs en c5 et g5 sont à quatre colonnes"},
            {"pt-BR", "describe", "fen 7k/8/6K1/7P/8/8/8/3B4 w - - 0 1", "o bispo das brancas não pode controlar h8"},
            {"de", "describe", "fen 1K1k4/1P6/8/8/8/8/r7/2R5 w - - 0 1", "Das ist die Lucena-Stellung: Der Turm auf c1 schneidet den schwarzen König vom Bauern ab"},
            {"es", "describe", "fen rn1q1rk1/1b2bppp/pp1ppn2/8/2P1P3/2N1QNP1/PP3PBP/R1B2RK1 w - - 2 11", "Las negras tienen un erizo (a6, b6, d6, e6)"},
            {"de", "describe", "fen rn1q1rk1/1b2bppp/pp1ppn2/8/2P1P3/2N1QNP1/PP3PBP/R1B2RK1 w - - 2 11", "Schwarz hat einen Igel (a6, b6, d6, e6) gegen die weißen Bauern auf c4 und e4"},
            {"fr", "describe", "fen rn1q1rk1/1b2bppp/pp1ppn2/8/2P1P3/2N1QNP1/PP3PBP/R1B2RK1 w - - 2 11", "Les Noirs ont un hérisson (a6, b6, d6, e6)"},
            {"ru", "describe", "fen rn1q1rk1/1b2bppp/pp1ppn2/8/2P1P3/2N1QNP1/PP3PBP/R1B2RK1 w - - 2 11", "У чёрных построение «ёж» (a6, b6, d6, e6)"},
            {"pt", "describe", "fen rn1q1rk1/1b2bppp/pp1ppn2/8/2P1P3/2N1QNP1/PP3PBP/R1B2RK1 w - - 2 11", "As pretas têm um ouriço (a6, b6, d6, e6)"},
            {"es", "describe", "fen r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P1P2/2PBPN2/PP4PP/RNBQ1RK1 w - - 4 8", "Las blancas tienen un Stonewall (c3, d4, e3, f4)"},
            {"de", "describe", "fen r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P1P2/2PBPN2/PP4PP/RNBQ1RK1 w - - 4 8", "Ein Springer auf e5 ist das übliche Ziel"},
            {"fr", "describe", "fen r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P1P2/2PBPN2/PP4PP/RNBQ1RK1 w - - 4 8", "le fou de cases noires des Blancs est enfermé"},
            {"ru", "describe", "fen r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P1P2/2PBPN2/PP4PP/RNBQ1RK1 w - - 4 8", "чернопольный слон белых заперт"},
            {"pt", "describe", "fen r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P1P2/2PBPN2/PP4PP/RNBQ1RK1 w - - 4 8", "e4 é uma casa fraca para as peças das pretas"},
            {"es", "explain", "fen rnb1kbnr/pp1p2pp/2p5/4ppq1/8/N1P2P2/PPQPP1PP/R1BK1BNR b kq - 4 7 played e8f7 before cp 30 after cp -40 best g8e7", ", a diferencia de 7...Ce7"},
            {"de", "describe", "fen rnbqkbnr/pp1ppppp/8/8/4P3/2N5/PP3PPP/R1BQKBNR b KQkq - 0 4 eval cp -10", "Weiß hat einen Bauern weniger, aber Kompensation"},
            {"ru", "describe", "fen r2q1rk1/pbp1bppp/1pnp1n2/4p3/2B1P3/2NP3N/PPP2PPP/R1BQ1RK1 w - - 0 9 plangate 0 pv h3g5 h7h6 g5f3 d8d7", "улучшить коня на h3, у которого всего 1 безопасное поле (Кh3-g5-f3)"},
            {"de", "describe", "fen r1bq1rk1/pppnn1bp/3p2p1/3Pp3/2P1Pp2/2N2N2/PP2BBPP/R2QNRK1 w - - 0 13", "Die Bauernketten sind blockiert (Struktur königsindischen Typs)"},
            {"es", "describe", "fen r2q1rk1/1p1bbppp/p1n1pn2/3p4/3P1B2/P1NB1N2/1P3PPP/R2Q1RK1 w - - 0 12 plangate 0", "llevar la torre de a1 a la columna c abierta (Ta1-c1)"},
            {"de", "describe", "fen r2q1rk1/1p1bbppp/p1n1pn2/3p4/3P1B2/P1NB1N2/1P3PPP/R2Q1RK1 w - - 0 12 plangate 0", "den Turm von a1 auf die offene c-Linie bringen (Ta1-c1)"},
            {"fr", "describe", "fen r2q1rk1/1p1bbppp/p1n1pn2/3p4/3P1B2/P1NB1N2/1P3PPP/R2Q1RK1 w - - 0 12 plangate 0", "amener la tour en a1 sur la colonne c ouverte (Ta1-c1)"},
            {"ru", "describe", "fen r2q1rk1/1p1bbppp/p1n1pn2/3p4/3P1B2/P1NB1N2/1P3PPP/R2Q1RK1 w - - 0 12 plangate 0", "перевести ладью с a1 на открытую вертикаль c (Лa1-c1)"},
            {"pt", "describe", "fen r2q1rk1/1p1bbppp/p1n1pn2/3p4/3P1B2/P1NB1N2/1P3PPP/R2Q1RK1 w - - 0 12 plangate 0", "levar a torre de a1 à coluna c aberta (Ta1-c1)"},
            {"es", "describe", "fen 4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19 plangate 0 pv h7h6 a1d1 d7e6 h3h4", "mejorar el alfil de d7, que solo tiene 2 casillas seguras (Ad7-e6)"},
            {"de", "describe", "fen 4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19 plangate 0 pv h7h6 a1d1 d7e6 h3h4", "den Läufer auf d7 verbessern, der nur 2 sichere Felder hat (Ld7-e6)"},
            {"fr", "describe", "fen 4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19 plangate 0 pv h7h6 a1d1 d7e6 h3h4", "améliorer le fou en d7, qui n'a que 2 cases sûres (Fd7-e6)"},
            {"ru", "describe", "fen 4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19 plangate 0 pv h7h6 a1d1 d7e6 h3h4", "улучшить слона на d7, у которого всего 2 безопасных поля (Сd7-e6)"},
            {"pt", "describe", "fen 4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19 plangate 0 pv h7h6 a1d1 d7e6 h3h4", "melhorar o bispo de d7, que tem só 2 casas seguras (Bd7-e6)"},
        };
        const char* foreign[] = {" the ", "White", "Black", " on ", " and ", " is ", " has ", "pawn", "knight", "bishop", "rook", "queen",
                                 "Beyaz", "Siyah", "piyon", "hamle"};
        int lpass = 0, lfail = 0;
        auto check = [&](const std::string& what, const std::string& t, const char* must) {
            std::vector<std::string> err;
            if (t.empty()) err.push_back("empty text");
            if (must && !has(t, must)) err.push_back(std::string("missing: \"") + must + "\"");
            for (const char* w : foreign) if (has(t, w)) err.push_back(std::string("foreign word left: \"") + w + "\"");
            if (err.empty()) ++lpass; else ++lfail;
            if (!err.empty() || verbose) {
                std::cout << (err.empty() ? "ok   " : "FAIL ") << what << "\n       " << t << "\n";
                for (auto& e : err) std::cout << "       - " << e << "\n";
            }
        };
        for (const LCase& c : cases) {
            rs::Explain::set_language(c.lang);
            std::string t = rs::Explain::handle_command(c.cmd, std::string(c.cmd) == "describe" ? with_full(c.args) : std::string(c.args));
            check(std::string(c.lang) + ":" + c.args, t.substr(t.find(' ') + 1), c.must);
        }
        for (const char* lg : {"es", "de", "fr", "ru", "pt-BR"}) {
            rs::Explain::set_language(lg);
            for (const Case& c : kCases) check(std::string(lg) + ":" + c.name, describe_full(c), nullptr);
            for (const MoveCase& c : kMoveCases) {
                std::string t = rs::Explain::handle_command("explain", c.args);
                // nothing to say, which is allowed
                if (t.find(' ') == std::string::npos || t.substr(t.find(' ') + 1).empty()) continue;
                check(std::string(lg) + ":" + c.name, t.substr(t.find(' ') + 1), nullptr);
            }
        }
        rs::Explain::set_language("en");
        std::cout << "Commentary in es/de/fr/ru/pt-BR: " << lpass << "/" << (lpass + lfail) << " pass.\n";
        fail += lfail;
    }
    std::cout << "Move explanations: " << mpass << "/" << (mpass + mfail) << " pass.\n";
    std::cout << "Explanation reference set: " << pass << "/" << (pass + fail - mfail) << " positions pass, "
              << phrases_ok << "/" << phrases << " expectations met.\n";
    return fail ? 1 : 0;
}

// Tests for the comments on moves and positions (src/explain). The engine lines and scores are given by hand. Only
// the checks on routes and plans run short searches of their own.
#include "../src/explain/explain.hpp"
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include <iostream>
#include <sstream>
#include <string>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, msg) do { if (c) ++g_pass; else { ++g_fail; std::cout << "FAIL: " << msg << "\n"; } } while (0)
static bool has(const std::string& s, const std::string& w) { return s.find(w) != std::string::npos; }

static std::string ex(const std::string& args) { return rs::Explain::handle_command("explain", args); }

int main() {
    rs::Bitboards::init();
    rs::Zobrist::init();
    rs::Eval::init();
    // the net that ships with rsBase (run from engine\), because those checks search with it, as in the app
    rs::NNUE::global_network().load("rsengine.rsnnue");

    // Sethuraman - Bai 2024, 17.Re2??: the bishop on d3 simply takes the rook. The comment must not say that the move
    // "prepares cxd3", since cxd3 was possible at once and Black moves first. The description must not praise White's
    // pieces or threats while Black is a piece up and winning.
    {
        std::string m = ex("fen r2k3r/1pp2ppp/p5n1/8/8/2Nb2P1/PPPK1P1P/4R2R w - - 0 17 played e1e2 before cp 20 after cp -608 best c2d3 d8d7");
        CHECK(!has(m, "prepares cxd3") && !has(m, "threatens cxd3"), "no stale threat after 17.Re2: " + m);
        CHECK(has(m, "cxd3"), "better move named after 17.Re2: " + m);
        const std::string fen = "fen r2k3r/1pp2ppp/p5n1/8/8/2Nb2P1/PPPKRP1P/7R b - - 1 17";
        for (const char* e : {"", " eval cp -592"}) {
            std::string d = rs::Explain::handle_command("describe", fen + e);
            CHECK(!has(d, "White's pieces") && !has(d, "White has the better placed") && !has(d, "White has the more dangerous")
                  && !has(d, "White has more freedom"), std::string("no praise for the losing side") + e + ": " + d);
            CHECK(!has(d, "must look after the bishop"), std::string("the bishop answers by taking") + e + ": " + d);
        }
    }

    // A missed chance (prevscore): 2...Qh4?? hangs the queen and 3.d3 lets it go. When the gift is smaller, or the
    // score before the opponent's move is unknown, the usual "Stronger was" sentence is used.
    {
        const std::string base = "fen rnb1kbnr/pppp1ppp/8/4p3/4P2q/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3 played d2d3 prev d8h4 ";
        std::string m = ex(base + "prevscore cp 30 before cp 880 after cp 40 best f3h4 g8f6 reply h4g5 g1f3");
        CHECK(has(m, "last move was a mistake") && has(m, "3.Nxh4 would have won the queen"), "missed chance, queen: " + m);
        CHECK(!has(m, "Better was") && !has(m, "Stronger was") && !has(m, "engine prefers"), "missed chance names the move once: " + m);
        m = ex(base + "prevscore cp 30 before cp 120 after cp 20 best b1c3 g8f6 reply h4g5 g1f3");
        CHECK(!has(m, "mistake") && has(m, "3.Nc3"), "small gift is no missed chance: " + m);
        m = ex(base + "before cp 880 after cp 40 best f3h4 g8f6 reply h4g5 g1f3");
        CHECK(!has(m, "mistake") && has(m, "3.Nxh4"), "no prevscore, no missed chance: " + m);
        m = ex(base + "prevscore cp 950 before cp 980 after cp 40 best f3h4 g8f6 reply h4g5 g1f3");
        CHECK(!has(m, "opponent's last move"), "already winning before: " + m);
        m = ex(base + "prevscore cp 30 before cp 880 after cp 860 best f3h4 g8f6 reply h4g5 g1f3");
        CHECK(!has(m, "opponent's last move"), "the chance kept: " + m);
        m = ex("fen r1bqkbnr/pppp1ppp/8/4N3/2BnP3/8/PPPP1PPP/RNBQK2R b KQkq - 0 4 played g8f6 prev f3e5 prevscore cp -30 "
               "before cp 150 after cp -20 best d8g5 e5f7 g5g2 h1f1 g2e4 c4e2 d4f3");
        CHECK(has(m, "4...Qg5 would have punished it") && !has(m, "-1.5") && !has(m, "-0.2"), "missed chance, no score in the move text: " + m);
        rs::Explain::set_language("tr");
        m = ex(base + "prevscore cp 30 before cp 880 after cp 40 best f3h4 g8f6 reply h4g5 g1f3");
        CHECK(has(m, "Rakibin son hamlesi bir hataydı") && has(m, "3.Axh4 ile Beyaz"), "missed chance, Turkish: " + m);
        rs::Explain::set_language("en");
    }

    // "Why not X": 7.fxg5 wins a pawn by static exchange, but then the queen takes the knight on g1. It is not
    // mentioned when the played move is itself a bigger capture, or when the capture only loses what was lost anyway.
    {
        const std::string fen = "fen r1b1kbnr/ppp1pp1p/n7/2qp2p1/P4P1P/1R6/1PPPP1P1/RNBQKBN1 w Qkq - 5 7 ";
        std::string m = ex(fen + "played d2d4 before cp 40 after cp 40 best d2d4 c5b6");
        CHECK(has(m, "7.fxg5 does not work: after 7.fxg5 Qxg1"), "why not fxg5: " + m);
        m = ex(fen + "played d2d4 before cp 40 after cp 40 best d2d4 c5b6 alt f4g5 altscore cp 35");
        CHECK(!has(m, "7.fxg5 does not work"), "engine's second choice is the capture and nearly as good: " + m);
        m = ex("fen rQq1kb1r/2p1p1pp/2b2p1n/pp1p4/1n2PPP1/1PPP4/P2K3P/RNB2BNR w k - 2 14 played b8c8 before cp 300 after cp 300 best b8c8 c6d7");
        CHECK(has(m, "14.Qxc8+") && !has(m, "14.Qxc8+ does not work"), "the played capture is fine: " + m);
        rs::Explain::set_language("tr");
        m = ex(fen + "played d2d4 before cp 40 after cp 40 best d2d4 c5b6");
        CHECK(has(m, "7.fxg5 olmaz: 7.fxg5 Vxg1 sonrasında Beyaz"), "why not, Turkish: " + m);
        rs::Explain::set_language("en");
    }

    // checkmate
    std::string t = ex("fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1 played d1d8 before mate 1 after mate 1");
    CHECK(has(t, "Rd8#") && (has(t, "checkmate") || has(t, "mate")), "mate: " + t);

    // a queen blunder: the reply wins the queen, and the better move was mate
    t = ex("fen r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4 played d2d3 before mate 1 after cp -900 best h5f7 reply f6h5 g1f3");
    CHECK(has(t, "Nxh5") && has(t, "queen"), "queen loss explained: " + t);
    CHECK(has(t, "Qxf7#"), "missed mate named: " + t);

    // a move that allows mate
    t = ex("fen r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 3 3 played g8f6 before cp -10 after mate -1 best d8e7 reply h5f7");
    CHECK(has(t, "mates in 1") && has(t, "Qxf7#"), "allows mate: " + t);
    CHECK(has(t, "Qe7"), "better move: " + t);

    // fork
    t = ex("fen r1bqk2r/pppp1ppp/2n2n2/2b1p1N1/2B1P3/8/PPPP1PPP/RNBQK2R w KQkq - 6 5 played g5f7 before cp 50 after cp 50");
    CHECK(has(t, "queen on d8") && has(t, "rook on h8"), "fork targets: " + t);

    // pin
    t = ex("fen rnbqkb1r/ppp2ppp/3p1n2/4p3/4P3/2N5/PPPP1PPP/R1BQKBNR w KQkq - 0 4 played f1b5 before cp 30 after cp 30");
    CHECK(!t.empty() && has(t, "Bb5"), "quiet move text: " + t);

    // invalid input gives an empty text and no crash
    t = ex("fen 8/8/8/8/8/8/8/8 w - - 0 1 played e2e4");
    CHECK(t == "explanation ", "invalid input: [" + t + "]");
    t = ex("fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 played e2e5 before cp 0 after cp 0");
    CHECK(t == "explanation ", "illegal move: [" + t + "]");

    // description of a position
    std::string d = rs::Explain::handle_command("describe", "fen r2q1rk1/ppp2ppp/2np1n2/2b1p1B1/2B1P1b1/2NP1N2/PPP2PPP/R2Q1RK1 w - - 0 8");
    // The pin is mentioned. The breaks d3-d4 and ...d6-d5 are not, because d4 at once costs about two pawns (at depth
    // 14 rsengine gives +0.84 for Nd5 and -1.21 for d4) and the check on breaks finds that loss. With only the pin
    // left to say, "Material is level" stays.
    CHECK(has(d, "pinned") && !has(d, "d3-d4") && !has(d, "d6-d5"), "describe: " + d);
    // The next blocks test the checks on routes and targets with a given line. "plangate 0" switches off the stricter
    // check that searches on its own for the moves of a plan.
    {   // a route is a plan only when the engine's line backs it: line 1 plays Nc3xd5 after ...d6-d5, line 3 never
        // moves the knight (rsengine at depth 14, MultiPV 3)
        const std::string f = "fen r1bq1rk1/1p2bppp/p1np1n2/4p3/4P3/1NN1B3/PPP1BPPP/R2Q1RK1 w - - 0 10";
        const std::string a = rs::Explain::handle_command("describe", f + " plangate 0 pv a2a3 c8e6 d1d3 d6d5 e4d5 f6d5 c3d5 d8d5");
        const std::string b = rs::Explain::handle_command("describe", f + " plangate 0 pv g1h1 c8e6 d1d2 a6a5 a2a4 c6b4 f2f4 d6d5 f4f5 d5d4");
        CHECK(has(a, "(Nc3-d5)"), "route backed by the line: " + a);
        CHECK(!has(b, "(Nc3-d5)"), "route not in the line: " + b);
    }
    {   // A route is played out against the opponent's real replies. Nh3-g5-f3 passes the exchange test on g5 (Be7xg5
        // Bc1xg5 is even), but rsengine answers Ng5 with ...Bxg5 and the knight never reaches f3. With the knight on d7
        // instead of f6 (rim_knight in test_explain_ref.cpp) the route stays.
        const std::string a = rs::Explain::handle_command("describe", "fen r2q1rk1/pbpnbppp/1pnp4/4p3/2B1P3/2NP3N/PPP2PPP/R1BQ1RK1 w - - 0 9");
        CHECK(!has(a, "Nh3-g5"), "route taken on the way: " + a);
    }
    {   // An isolated pawn is a target when the engine's line piles up on it. Only one black piece can reach d4 in one
        // move (...Qb6), so counting attackers says nothing. In the line, ...Nb8-c6 brings the knight and frees the
        // d-file for the queen.
        const std::string f = "fen r1bq1rk1/pp1nbppp/4pn2/8/3P4/2NB1N2/PP3PPP/R1BQ1RK1 b - - 0 10";
        const std::string a = rs::Explain::handle_command("describe", f + " plangate 0");
        const std::string b = rs::Explain::handle_command("describe", f + " plangate 0 pv d7b8 f1e1 b8c6");
        const std::string c = rs::Explain::handle_command("describe", f + " plangate 0 pv d7b6 f1e1 f6d5");
        CHECK(!has(a, "pile up on the isolated pawn on d4"), "no target without evidence: " + a);
        CHECK(has(b, "pile up on the isolated pawn on d4"), "target from the line: " + b);
        CHECK(!has(c, "pile up on the isolated pawn on d4"), "line that does not hit the pawn: " + c);
    }
    d = rs::Explain::handle_command("describe", "fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1");
    CHECK(has(d, "White is up a rook") && has(d, "Rd8#"), "describe material + mate: " + d);

    // skewer
    t = ex("fen 4q3/8/8/4k3/8/8/8/R5K1 w - - 0 1 played a1e1 before cp 0 after cp 800");
    CHECK(has(t, "skewers") && has(t, "queen on e8") && !has(t, "pins the king"), "skewer: " + t);
    // a weak back rank and a threat in the description
    d = rs::Explain::handle_command("describe", "fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 b - - 0 1");
    CHECK(has(d, "back rank") && has(d, "threatens mate with Rd8#"), "back rank: " + d);
    // a recapture, worded with the help of the previous move
    t = ex("fen rn1qkbnr/ppp2ppp/3p4/4P3/4P3/5b2/PPP2PPP/RNBQKB1R w KQkq - 0 5 played d1f3 prev g4f3 before cp 80 after cp 80");
    // White is a pawn up here (e4 and e5), so it must not say "level again"
    CHECK(has(t, "recaptures the bishop on f3") && !has(t, "level again"), "recapture: " + t);
    {   // the same in Turkish: the recaptured piece and the level material
        rs::Explain::set_language("tr");
        const std::string u = ex("fen rn1qkbnr/ppp2ppp/3p4/4P3/4P3/5b2/PPP2PPP/RNBQKB1R w KQkq - 0 5 played d1f3 prev g4f3 before cp 80 after cp 80");
        rs::Explain::set_language("en");
        CHECK(has(u, "f3'teki fili geri alır") && !has(u, "eşit"), "recapture tr: " + u);
    }
    // a bishop-for-knight trade that leaves material level: the recapture says so
    t = ex("fen r1b1kb1r/pp3ppp/1qn1p3/2Bp4/3P4/2N2N2/PPP2PPP/R2QKB1R b KQkq - 0 8 played f8c5 prev e3c5 before cp 0 after cp 0");
    CHECK(has(t, "recaptures the bishop on c5, and material is level again"), "recapture level: " + t);

    // piece roles and placement: each kind of sentence once, in English and Turkish
    {
        // "full 1" keeps every sentence, because these cases test that a sentence is written and not whether it
        // survives the length limit
        auto D = [](const std::string& fen) { return rs::Explain::handle_command("describe", "fen " + fen + " full 1"); };
        // only the knight on f6 stops Qxh7#; the queen and the bishop form a battery against h7
        d = D("5rk1/ppp2ppp/5n2/8/8/3Q4/PPB2PPP/6K1 w - - 0 20");
        CHECK(has(d, "The knight on f6 is the only piece stopping Qxh7 mate"), "mate guard: " + d);
        // the battery aims at the same square h7, so there is one sentence and not two
        CHECK(!has(d, "line up against h7"), "battery said twice: " + d);
        // Nd5 looks defended by Bc6, but that bishop is pinned to the king by Ba4
        d = D("r3k2r/pp3ppp/2b5/3n4/B4N2/8/PP3PPP/3R2K1 w kq - 0 15");
        CHECK(has(d, "The knight on d5 is defended only by the bishop on c6, which is pinned to the king"), "pinned guard: " + d);
        // Black threatens the fork ...Nc2+
        d = D("4k3/pppp1ppp/8/4p3/1n2P3/8/PP3PPP/R3KB1R w KQ - 0 12");
        CHECK(has(d, "Black threatens Nc2+, forking the king on e1 and the rook on a1"), "fork threat: " + d);
        // a discovered check is ready
        d = D("8/6k1/8/4N3/8/8/1B3PPP/6K1 w - - 0 30");
        CHECK(has(d, "Any move of the knight on e5 uncovers the bishop on b2 against the king on g7, a discovered check"), "discovery: " + d);
        // the dark squares in front of Black's king, without a dark-squared bishop
        d = D("6k1/pp1q1p1p/6p1/8/8/2B1Q3/PP3PPP/6K1 w - - 0 25");
        CHECK(has(d, "dark squares f6, g7 and h6 in front of Black's king"), "weak colour: " + d);
        // doubled rooks on the open d-file
        d = D("3r2k1/pp3pp1/7p/8/8/8/PP1R1PPP/3R2K1 w - - 0 25");
        CHECK(has(d, "White's rooks are doubled on the open d-file"), "doubled rooks: " + d);
        // the active king in a pawn ending with level material
        d = D("8/5ppp/8/4k3/8/8/5PPP/6K1 w - - 0 40");
        CHECK(has(d, "Black's king on e5 is much closer to the centre than White's king on g1"), "active king: " + d);
        // the rook behind the passed pawn is mentioned within the sentence on rook endgames
        d = D("8/5pk1/2r3p1/P7/8/6P1/5PK1/R7 w - - 0 1");
        CHECK(has(d, "rooks belong behind the passed pawn on a5, and White's rook on a1 is already there"), "rook behind passer: " + d);
        rs::Explain::set_language("tr");
        d = D("5rk1/ppp2ppp/5n2/8/8/3Q4/PPB2PPP/6K1 w - - 0 20");
        CHECK(has(d, "Siyahın f6'daki atı, Vxh7 matını önleyen tek taş."), "mate guard tr: " + d);
        d = D("4k3/pppp1ppp/8/4p3/1n2P3/8/PP3PPP/R3KB1R w KQ - 0 12");
        CHECK(has(d, "Siyah, Ac2+ hamlesiyle e1'deki şahı ve a1'deki kaleyi çatallamayı tehdit ediyor."), "fork tr: " + d);
        d = D("r3k2r/pp3ppp/2b5/3n4/B4N2/8/PP3PPP/3R2K1 w kq - 0 15");
        CHECK(has(d, "d5'teki siyah atı yalnızca c6'daki fil koruyor, o da şaha bağlı."), "pinned guard tr: " + d);
        rs::Explain::set_language("de");
        d = D("r3k2r/pp3ppp/2b5/3n4/B4N2/8/PP3PPP/3R2K1 w kq - 0 15");
        CHECK(has(d, "wird nur vom Läufer auf c6 gedeckt"), "pinned guard de: " + d);
        rs::Explain::set_language("en");
    }

    // plans that follow from the pawn structure
    d = rs::Explain::handle_command("describe", "fen r1bq1rk1/pp2bppp/2n1pn2/8/3P4/2NB1N2/PP3PPP/R1BQ1RK1 w - - 0 10");
    CHECK(has(d, "isolated queen's pawn"), "IQP plan: " + d);

    {
        // the engine's line is not presented as a plan
        const std::string f = "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3";
        const std::vector<std::string> pv = {"f1b5", "a7a6", "b5c6", "d7c6", "e1g1", "c8g4", "d2d3", "f8d6", "h2h3", "g4f3", "d1f3", "d8f6"};
        const std::string d = rs::Explain::describe_position(f, rs::Explain::Score(), pv, true);
        CHECK(!has(d, "plan in the engine line"), "no engine-line plan: " + d);
        // A plan is mentioned only when the engine's best lines carry it out. In this position with an isolated
        // queen's pawn the lines play Be3, Re1 or Bf4 and no d4-d5 within ten plies, so the break is not offered as
        // White's plan. The sentence about the structure stays.
        const std::string iqp = rs::Explain::describe_position("r1bq1rk1/pp2bppp/2n1pn2/8/3P4/2NB1N2/PP3PPP/R1BQ1RK1 w - - 0 10", rs::Explain::Score(), {}, true, true);
        CHECK(has(iqp, "isolated queen's pawn"), "IQP structure kept: " + iqp);
        CHECK(!has(iqp, "d4-d5 break"), "plan gate drops the break the engine does not play: " + iqp);
        // a plan that passes: the rook stays in front of the b-pawn and the black king walks in
        const std::string re = rs::Explain::describe_position("6k1/5ppp/8/8/8/8/1p3PPP/1R4K1 w - - 0 40", rs::Explain::Score(), {}, true, true);
        CHECK(has(re, "keep the passed pawn on b2 blockaded"), "plan gate keeps the blockade: " + re);
        CHECK(has(re, "bring the king toward the center"), "plan gate keeps the king walk: " + re);
        // the rook on b1 blocks the pawn on b2, so "push the passed pawn" would be wrong, and no line does it
        CHECK(!has(re, "push the passed pawn on b2"), "plan gate drops the blocked pawn push: " + re);
        const std::string re0 = rs::Explain::handle_command("describe", "fen 6k1/5ppp/8/8/8/8/1p3PPP/1R4K1 w - - 0 40 full 1 plangate 0");
        CHECK(has(re0, "push the passed pawn on b2"), "plangate 0 turns the gate off: " + re0);
    }
    {
        // an overloaded defender: the knight on f6 alone guards the bishop on d7 (against Rd1) and the pawn on h7
        // (against Bc2)
        const std::string d = rs::Explain::describe_position("k7/3b3p/5n2/8/8/8/2B5/3R2K1 w - - 0 1");
        CHECK(has(d, "The knight on f6 is overloaded: it alone guards the bishop on d7 and the pawn on h7."), "overloaded: " + d);
        // with a second guard on d7 the knight is not overloaded
        const std::string d2 = rs::Explain::describe_position("k7/2rb3p/5n2/8/8/8/2B5/3R2K1 w - - 0 1");
        CHECK(!has(d2, "overloaded"), "two guards, not overloaded: " + d2);
    }
    {
        // piece roles in the comment on a move
        // taking the only guard of h7: the text names the mate threat through the guard and not as a plain threat
        std::string t = ex("fen 5rk1/ppp2ppp/5n2/6B1/8/3Q4/PPB2PPP/6K1 w - - 0 20 played g5f6 before cp 500 after cp 500");
        CHECK(has(t, "removes the only piece stopping Qxh7 mate"), "guard taken: " + t);
        CHECK(!has(t, "threatens mate") && !has(t, "mating threat"), "no second mate-threat clause: " + t);
        // moving the guard away allows mate at once
        t = ex("fen 5rk1/ppp2ppp/5n2/8/8/3Q4/PPB2PPP/6K1 b - - 0 20 played f6d5 before cp -50 after mate -1 reply d3h7");
        CHECK(has(t, "pulls away the knight that alone stopped Qxh7 mate"), "guard left: " + t);
        // with a second guard of h7 (a knight on f8) there is no such clause
        t = ex("fen 5nk1/ppp2ppp/5n2/8/8/3Q4/PPB2PPP/6K1 b - - 0 20 played f6d5 before cp 0 after cp 0");
        CHECK(!has(t, "alone stopped"), "two guards, no clause: " + t);
        // the only defender of d5 is pinned, so Bxd5 cannot answer Nxd5
        t = ex("fen r3k2r/pp3ppp/2b5/3n4/B4N2/8/PP3PPP/3R2K1 w kq - 0 15 played f4d5 before cp 300 after cp 300");
        CHECK(has(t, "exploits the pin that stops the bishop on c6 from taking back"), "pinned guard move: " + t);
        CHECK(!has(t, "piles up on the pinned"), "pin named once: " + t);
        // the same capture without the pin: the bishop takes back, so there is no clause
        t = ex("fen r3k2r/pp3ppp/2b5/3n4/5N2/8/PP3PPP/3R2K1 w kq - 0 15 played f4d5 before cp 0 after cp 0");
        CHECK(!has(t, "exploits the pin"), "unpinned guard: " + t);
        rs::Explain::set_language("tr");
        t = ex("fen 5rk1/ppp2ppp/5n2/6B1/8/3Q4/PPB2PPP/6K1 w - - 0 20 played g5f6 before cp 500 after cp 500");
        CHECK(has(t, "Vxh7 matını önleyen tek taşı ortadan kaldırır"), "guard taken tr: " + t);
        t = ex("fen 5rk1/ppp2ppp/5n2/8/8/3Q4/PPB2PPP/6K1 b - - 0 20 played f6d5 before cp -50 after mate -1 reply d3h7");
        CHECK(has(t, "Vxh7 matını tek başına önleyen atı görevinden ayırır"), "guard left tr: " + t);
        t = ex("fen r3k2r/pp3ppp/2b5/3n4/B4N2/8/PP3PPP/3R2K1 w kq - 0 15 played f4d5 before cp 300 after cp 300");
        CHECK(has(t, "c6'daki filin bağlı olup geri alamamasından yararlanır"), "pinned guard move tr: " + t);
        rs::Explain::set_language("de");
        t = ex("fen r3k2r/pp3ppp/2b5/3n4/B4N2/8/PP3PPP/3R2K1 w kq - 0 15 played f4d5 before cp 300 after cp 300");
        CHECK(has(t, "nutzt die Fesselung des Läufers auf c6 aus (er kann nicht zurückschlagen)"), "pinned guard move de: " + t);
        rs::Explain::set_language("en");
    }

    // Prevention: 30.Rd3 guards e3, so the fork ...Ne3+ no longer wins the rook. Not mentioned for a move that makes
    // a threat of its own (32.Kf1 attacks the knight, which may only gain a tempo) or gives check.
    {
        std::string t = ex("fen 4r1r1/p1k2p1p/8/P4np1/8/7P/6K1/3R4 w - - 5 30 played d1d3 before cp 0 after cp 0");
        CHECK(has(t, "30.Rd3 stops 30...Ne3+, which would have won a rook"), "prevention: " + t);
        t = ex("fen 1k4n1/8/8/3p4/8/8/7R/1N2K1n1 w - - 1 32 played e1f1 before cp 0 after cp 0");
        CHECK(!has(t, "stops"), "no prevention claim for a move with its own threat: " + t);
        t = ex("fen rnQ5/pp1p1k1p/2p1p1pn/5p2/7P/2q2P2/1NP1P1P1/R1BK1B1R b - - 1 14 played c3d4 before cp 0 after cp 0");
        CHECK(!has(t, "stops"), "no prevention claim for a check: " + t);
        t = ex("fen 4r1r1/p1k2p1p/8/P4np1/8/7P/6K1/3R4 w - - 5 30 played d1d3 before cp 0 after cp -200");
        CHECK(!has(t, "stops"), "no prevention praise for a move that loses: " + t);
        rs::Explain::set_language("tr");
        t = ex("fen 4r1r1/p1k2p1p/8/P4np1/8/7P/6K1/3R4 w - - 5 30 played d1d3 before cp 0 after cp 0");
        CHECK(has(t, "30.Kd3 30...Ae3+ ile kale kazanma tehdidini önler"), "prevention tr: " + t);
        rs::Explain::set_language("de");
        t = ex("fen 4r1r1/p1k2p1p/8/P4np1/8/7P/6K1/3R4 w - - 5 30 played d1d3 before cp 0 after cp 0");
        CHECK(has(t, "verhindert 30...Se3+, das einen Turm gewonnen hätte"), "prevention de: " + t);
        rs::Explain::set_language("en");
    }
    // At most two sentences about a move and three about a position. "full 1" keeps all, and "keys 1" adds one fact
    // key per sentence.
    {
        const std::string m = ex("fen 1Q1k3r/p3npp1/2p1q3/8/1b3PPp/7P/PBPr2B1/1R4KR b - - 3 22 played d8d7 before cp 443 after cp -164 alt d8d7 altscore cp -208 best e7c8 b8e5 e6c4 b2d4 c4d4 e5d4 d2d4 g2c6 h8h6 c6g2 reply b8a7 d7e8 b2e5 f7f6 b1b4 f6e5 b4b8 e8f7 b8h8");
        CHECK(has(m, "22...Kd7 allows 23.Qxa7+") && has(m, "Stronger was 22...Nc8 (the only move that kept the evaluation)") && !has(m, "hard position"), "two sentences: " + m);
        const std::string f = "fen r1bq1rk1/pp2bppp/2n1pn2/8/3P4/2NB1N2/PP3PPP/R1BQ1RK1 w - - 0 10";
        const std::string a = rs::Explain::handle_command("describe", f), b = rs::Explain::handle_command("describe", f + " full 1"),
                          k = rs::Explain::handle_command("describe", f + " keys 1");
        CHECK(b.size() > a.size(), "full keeps more: " + a + " | " + b);
        const size_t tab = k.find('\t');
        CHECK(tab != std::string::npos, "keys: tab: " + k);
        if (tab != std::string::npos) {
            size_t sents = 1, keys = 0;
            for (size_t i = 0; i < tab; ++i) sents += k[i] == '\x1e';
            std::istringstream ks(k.substr(tab + 1));
            for (std::string x; ks >> x; ) ++keys;
            CHECK(sents == keys, "one key per sentence: " + k);
            // the plain text: sentences joined by a space, without the other forms of a plan (after '\x1f' or '\x1d')
            std::string plain;
            bool alt = false;
            for (char c : k.substr(0, tab)) {
                if (c == '\x1e') { plain += ' '; alt = false; }
                else if (c == '\x1f' || c == '\x1d') alt = true;
                else if (!alt) plain += c;
            }
            CHECK(plain == a, "keyed text is the same text: " + plain + " | " + a);
        }
    }
    // The text measures the loss on rsengine's WDL scale, like the move label. Black's ...Nc6 from -0.44 to -0.93 is
    // ?! on that scale, so the text names the better move and does not praise the knight move without its price.
    {
        const std::string a = ex("fen rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1 played b8c6 before cp -44 after cp -93 best e7e5 g1f3 b8c6");
        CHECK(a.find("1...e5") != std::string::npos, "?! on the WDL scale names the better move: " + a);
        CHECK(a.find("knight") == std::string::npos && a.find("develops") == std::string::npos, "no praise for a ?! move: " + a);
        const std::string b = ex("fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 played b1c3 before cp 30 after cp 25 best e2e4 e7e5 g1f3");
        CHECK(b.find("Nc3") != std::string::npos && b.find("knight") != std::string::npos, "a good move keeps its own sentence: " + b);
        // no clause without a piece, a square or a file
        for (const char* w : {"more active", "more scope", "piece placement", "gains space", "gives up space", "hems in", "passive"}) {
            CHECK(a.find(w) == std::string::npos && b.find(w) == std::string::npos, std::string("no filler clause: ") + w);
        }
    }

    // the goals of a plan follow its value: "plan:<squares>=<value>/<side>:<goal>,..."
    {
        auto Dk = [](const std::string& args) { return rs::Explain::handle_command("describe", args); };
        // Black's king stops the d5 pawn, so the goal is the square in front of it or its capture
        const std::string k = Dk("fen 6k1/5ppp/8/3P4/8/8/5PPP/6K1 b - - 0 1 keys 1 full 1");
        CHECK(has(k, "plan:d5=Pip/b:Kd6|xd5"), "king stops the pawn: goal: " + k);
        // an isolated queen's pawn: Black's rook goes to the half-open d-file
        const std::string q = Dk("fen r1bq1rk1/pp2bppp/2n1pn2/8/3P4/2NB1N2/PP3PPP/R1BQ1RK1 w - - 0 10 keys 1 full 1");
        CHECK(has(q, "/b:Rd"), "rook to the d-file: goal: " + q);
        // plans without an end point ("finish developing") have no goal
        const std::string d = Dk("fen r1bqkb1r/pppp1ppp/2n2n2/4p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 4 4 keys 1 full 1");
        CHECK(has(d, "plan_both:") && !has(d, "/w:") && !has(d, "/b:"), "no goal for development: " + d);
    }

    // the key defender, the passive rook, the second weakness, the protected passed pawn, the bishop pair
    {
        auto D = [](const std::string& args) { return rs::Explain::handle_command("describe", args); };
        std::string d = D("fen 6k1/5pbp/1n4p1/1Nq1p3/p3P3/P5PP/5PK1/3Q1B2 b - - 3 33 full 1");
        CHECK(has(d, "White's bishop on f1 is the key defender: without it, 33...Qxb5 wins a piece."), "key defender: " + d);
        d = D("fen r2qk2r/ppp1bppp/2np1n2/4p3/2B1P3/P1NP1Q1P/1PP2PP1/R1B1K2R b KQkq - 0 8 full 1");
        CHECK(has(d, "Black's knight on f6 is the key defender: without it, 9.Qxf7+"), "key defender, the opponent's number: " + d);
        d = D("fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 full 1");
        CHECK(!has(d, "key defender"), "no key defender in the first position: " + d);
        d = D("fen r5k1/p4ppp/8/8/R7/8/P4PPP/6K1 w - - 0 1");
        CHECK(has(d, "Black's rook on a8 is passive: it has to guard the pawn on a7 against the rook on a4."), "passive rook: " + d);
        d = D("fen r7/pk3ppp/8/8/R7/8/P4PPP/6K1 w - - 0 1 full 1");
        CHECK(!has(d, "is passive"), "the king near the pawn: " + d);
        const std::string w = "fen 2r3k1/5p1p/2p1n1p1/8/2RP3P/2N3P1/5PK1/8 w - - 0 1 eval cp 250";
        d = D(w + " pv h4h5 c8c7 g2f3 g8g7");
        CHECK(has(d, "The pawn on c6 is weak but well guarded; with h4-h5 White can open a second front on the kingside."), "second weakness: " + d);
        CHECK(!has(D(w + " pv c4c5 c8c7 g2f3 g8g7"), "second front"), "no break in the line, no second front");
        CHECK(!has(D("fen 2r3k1/5p1p/2p1n1p1/8/2RP3P/2N3P1/5PK1/8 w - - 0 1 eval cp 40 pv h4h5 c8c7 g2f3 g8g7"), "second front"), "not winning, no second front");
        d = D("fen 4k3/5ppp/8/3P4/4P3/8/5PPP/4K3 w - - 0 1 full 1");
        CHECK(has(d, "a protected passed pawn on d5"), "protected passed pawn: " + d);
        d = D("fen 4k3/5ppp/8/3P4/8/8/5PPP/4K3 w - - 0 1 full 1");
        CHECK(has(d, "a passed pawn on d5") && !has(d, "protected"), "a passed pawn without a guard: " + d);
    }

    // "why not" for the engine's earlier choice and for its second and third lines
    {
        // 46.Re7 was the engine's move a turn earlier; after ...Ra3 it would lose the a-pawn
        const std::string a = "fen 8/R6p/6pk/P7/8/r7/6K1/8 w - - 1 46 played a5a6 prev b3a3 before cp -340 after cp -340 best a5a6 g6g5 reply g6g5 g2f2 h6g6";
        CHECK(has(ex(a + " was a7e7"), "46.Re7 no longer works: after 46.Re7 Ra2+"), "the earlier choice: " + ex(a + " was a7e7"));
        CHECK(!has(ex(a), "no longer works"), "nothing without was: " + ex(a));
        CHECK(!has(ex(a + " was a5a6"), "no longer works"), "the move played is no contrast");
        rs::Explain::set_language("tr");
        CHECK(has(ex(a + " was a7e7"), "46.Ke7 artık olmaz"), "the earlier choice, Turkish");
        rs::Explain::set_language("en");
        // the third line itself loses a pawn; a line with a close score is not mentioned
        const std::string b = "fen r2rq1k1/4b1pp/np2pp2/p6P/4P1N1/PP3QP1/1B3PK1/R2R4 b - - 0 24 played h7h6 prev h4h5 before cp -76 after cp -94 "
                              "best a6c5 h5h6 e8g6 h6g7 c5e4 reply g4f6 g7f6 f3g4 g8h7 g4e6 line2 e6e5 h5h6 a6c5 h6g7 g8g7 score2 cp -80 "
                              "line3 b6b5 d1d8 a8d8 b2f6 e8f7 f6e7 f7e7 a1d1 d8d1 score3 cp ";
        CHECK(has(ex(b + "-207"), "24...b5 does not work: after 24...b5 25.Rxd8 Rxd8 26.Bxf6, Black has lost a pawn."), "the third line: " + ex(b + "-207"));
        CHECK(!has(ex(b + "-90"), "does not work"), "a close score is no mistake: " + ex(b + "-90"));
    }

    // the values of facts, and sentences about what the last move changed
    {
        auto Dk = [](const std::string& args) { return rs::Explain::handle_command("describe", args); };
        const std::string f = "fen 6k1/5ppp/8/3P4/8/8/5PPP/6K1 b - - 0 1";
        const std::string prev = " prev 6k1/5ppp/4p3/3P4/8/8/5PPP/3R2K1 w - - 0 1";
        // the pawn on d5 became passed when ...e6 was played: said once, as a change
        const std::string a = Dk(f + prev);
        CHECK(has(a, "White's pawn on d5 is now passed."), "event: pawn now passed: " + a);
        CHECK(!has(a, "White has a passed pawn on d5"), "the standing fact is not said beside the event: " + a);
        CHECK(!has(Dk(f), "now passed"), "no event without prev: " + Dk(f));
        // the same position after a quiet king move: nothing changed, so no such sentence
        CHECK(!has(Dk(f + " prev 6k1/5ppp/8/3P4/8/8/5PPP/5K2 w - - 0 1"), "now passed"), "no event when nothing changed");
        // keys with values: the material always has the same key with the balance as its value, and a fact about
        // squares carries what stands on them
        const std::string k = Dk(f + " keys 1 full 1");
        CHECK(has(k, "\tmaterial=P+1") || has(k, " material=P+1"), "material key and value: " + k);
        CHECK(has(k, "term_passed_w:d5=Pip"), "value of a square fact: " + k);
        // the bishop pair is gone, material is level again, a pawn is no longer isolated; also the Turkish wording
        CHECK(has(Dk("fen 4k3/8/8/8/8/8/8/2B1K1N1 b - - 0 1 prev 2b1k3/8/8/8/8/8/8/1BB1K1N1 w - - 0 1 full 1"), "White no longer has the bishop pair."), "event: bishop pair");
        CHECK(has(Dk("fen 4k3/pp6/8/8/8/8/PP6/4K3 b - - 0 1 prev 4k3/pp6/8/8/8/8/PP1p4/4K3 w - - 0 1 full 1"), "Material is level again."), "event: material level again");
        CHECK(has(Dk("fen 4k3/8/8/8/8/2P5/3P4/4K3 b - - 0 1 prev 4k3/8/8/8/8/8/2PP4/4K3 w - - 0 1 full 1"), "") , "sanity");
        CHECK(has(Dk("fen 4k3/p7/8/8/3P4/2P5/8/4K3 b - - 0 1 prev 4k3/p7/8/8/3P4/8/2P5/4K3 w - - 0 1 full 1"), "") , "sanity 2");
        CHECK(has(Dk("fen 4k3/6p1/8/8/3P4/4P3/8/4K3 b - - 0 1 prev 4k3/6p1/8/8/3P4/8/4P3/4K3 w - - 0 1 full 1"), "") , "sanity 3");
        // the comparison of lines mentions that the played line gives up the bishop pair
        const std::string bp = ex("fen r2qk2r/ppp1nppp/2np1n2/1B2p3/4P1b1/2NP1N2/PPP2PPP/R1BQ1RK1 w kq - 0 7 played b5c6 before cp 80 after cp -40 best h2h3 g4h5 c1g5 h7h6 g5h4 reply e7c6 h2h3 g4h5 c1g5 h7h6");
        CHECK(has(bp, "gives up the bishop pair"), "line comparison: bishop pair: " + bp);
        // The ordinary tension of the opening is no tactic. After 3...c5 in the London, dxc5 is possible but the pawn
        // is won back, so the text does not say "The pawn on c5 can be taken".
        const std::string lon = Dk("fen rnbqkb1r/pp2pppp/5n2/2pp4/3P1B2/5N2/PPP1PPPP/RN1QKB1R w KQkq - 0 4 full 1");
        CHECK(!has(lon, "can be taken") && !has(lon, "look after"), "tension is no tactic: " + lon);
        // a piece that really hangs is still mentioned: the knight on e5 against the queen on g5, with either side to
        // move
        const std::string hang = Dk("fen 4k3/8/8/4N1q1/8/8/8/4K3 w - - 0 1 full 1");
        CHECK(has(hang, "White must look after the knight on e5"), "a real loose piece is said: " + hang);
        CHECK(has(Dk("fen 4k3/8/8/4N1q1/8/8/8/4K3 b - - 0 1 full 1"), "The knight on e5 can be taken."), "and it can be taken");
        // An exchange in progress: after 1.e4 d5 2.exd5 the text says neither "White is up a pawn" nor "the pawn on
        // d5 can be taken", because 2...Qxd5 only takes it back. A piece taken for free is still news.
        const std::string xd = Dk("fen rnbqkbnr/ppp1pppp/8/3P4/8/8/PPPP1PPP/RNBQKBNR b KQkq - 0 2 prev rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2 full 1");
        CHECK(!has(xd, "up a pawn") && !has(xd, "can be taken"), "exchange in progress: " + xd);
        // 4...Nxe4 in the Two Knights: Nxe4 wins back the knight and keeps the pawn, so the gain counts from the
        // balance before the capture
        const std::string fr = Dk("fen r1bqkb1r/pppp1ppp/2n5/4p3/2B1n3/2N2N2/PPPP1PPP/R1BQK2R w KQkq - 0 5 prev r1bqkb1r/pppp1ppp/2n2n2/4p3/2B1P3/2N2N2/PPPP1PPP/R1BQK2R b KQkq - 4 4 full 1");
        CHECK(has(fr, "The knight on e4 can be taken.") && !has(fr, "up a pawn"), "a capture that loses the piece back is said: " + fr);
        const std::string lv = Dk("fen 4k3/pp6/8/8/8/8/PP6/4K3 b - - 0 1 prev 4k3/pp6/8/8/8/8/PP1p4/4K3 w - - 0 1 keys 1 full 1");
        CHECK(has(lv, "event:level"), "level again has its own key for the app: " + lv);
        // A plan that names no square is identified by its side and ideas and not by the verb. "Black should finish
        // developing" (6.exd4 to come) and "Black aims to finish developing" (after it) are one fact.
        {
            auto plan_key = [&](const std::string& fen, const std::string& words) {
                const std::string d = Dk("fen " + fen + " keys 1 full 1");
                const size_t tab = d.find('\t');
                if (tab == std::string::npos) return std::string();
                std::vector<std::string> sents, keys;
                std::string cur;
                for (char ch : d.substr(12, tab - 12)) { if (ch == '\x1e') { sents.push_back(cur); cur.clear(); } else cur += ch; }
                sents.push_back(cur);
                std::istringstream ks(d.substr(tab + 1));
                for (std::string k; ks >> k;) keys.push_back(k);
                for (size_t i = 0; i < sents.size() && i < keys.size(); ++i) if (has(sents[i], words)) return keys[i];
                return std::string();
            };
            const std::string a = plan_key("r1bqkb1r/pp2pppp/2n2n2/3p4/3p1B2/4PN2/PPPN1PPP/R2QKB1R w KQkq - 0 6", "Black should finish developing the pieces.");
            const std::string b = plan_key("r1bqkb1r/pp2pppp/2n2n2/3p4/3P1B2/5N2/PPPN1PPP/R2QKB1R b KQkq - 0 6", "Black aims to finish developing the pieces.");
            // the order of the verbs after '~' depends on the position; the key and the ideas do not
            auto core = [](const std::string& k) { return k.substr(0, k.find('~')); };
            CHECK(!a.empty() && core(a) == core(b), "one plan, one key: " + a + " / " + b);
        }
        // A plan with two ideas sends one id per idea after '#', and each idea alone after a '\x1f'. The same idea
        // has the same id in another position and inside another plan.
        {
            const std::string d1 = Dk("fen r1bq1rk1/pp1pppbp/2n2np1/8/3NP3/1BN1B3/PPP2PPP/R2QK2R b KQ - 6 8 keys 1 full 1");
            const std::string d2 = Dk("fen r1bqkb1r/pp2pppp/2n2n2/3p4/3p1B2/4PN2/PPPN1PPP/R2QKB1R w KQkq - 0 6 keys 1 full 1");
            CHECK(has(d1, "White wants to castle soon and use the half-open d-file for the rooks.\x1fWhite wants to castle soon.\x1fWhite wants to use the half-open d-file for the rooks."),
                  "one-idea sentences: " + d1);
            auto ids_of = [](const std::string& d, const std::string& goal) {
                const size_t g = d.find(goal);
                if (g == std::string::npos) return std::string();
                const size_t h = d.find('#', g), e = d.find('~', g);
                return h == std::string::npos || (e != std::string::npos && h > e) ? std::string() : d.substr(h + 1, e == std::string::npos ? std::string::npos : e - h - 1);
            };
            const std::string i1 = ids_of(d1, "/w:Kg1|Kc1,Rd"), i2 = ids_of(d2, "/w:Pc3,Rd");
            CHECK(i1.size() == 19 && i1[9] == ',' && i2.size() == 19, "two ids: " + i1 + " / " + i2);
            CHECK(i1.size() == 19 && i2.size() == 19 && i1.substr(10) == i2.substr(10), "the d-file idea has one id: " + i1 + " / " + i2);
            // the plan with all three verbs, the chosen one first, and the verbs after '~'
            CHECK(has(d1, "\x1dWhite should castle soon and use the half-open d-file for the rooks.\x1fWhite should castle soon.") &&
                  has(d1, "\x1dWhite aims to castle soon and use the half-open d-file for the rooks.") && has(d1, "Rd#w") && has(d1, "~102"),
                  "three verbs: " + d1);
            rs::Explain::set_language("tr");
            const std::string t1 = Dk("fen r1bq1rk1/pp1pppbp/2n2np1/8/3NP3/1BN1B3/PPP2PPP/R2QK2R b KQ - 6 8 keys 1 full 1");
            CHECK(has(t1, "~01 ") && has(t1, "~10"), "Turkish has two frames, each sent once: " + t1);
            rs::Explain::set_language("en");
        }
        rs::Explain::set_language("tr");
        CHECK(has(Dk(f + prev), "Beyazın d5'teki piyonu artık geçer piyon."), "Turkish event: " + Dk(f + prev));
        rs::Explain::set_language("en");
    }

    // No "idea" sentence when the follow-up only takes back what the reply took (4.d4 cxd4 5.Nxd4). A follow-up that
    // takes something else is mentioned (15.Ne5 O-O 16.Bxc6).
    {
        const std::string back = ex("fen r1bqkbnr/pp1ppp1p/2n3p1/2p5/4P3/2N2N2/PPPP1PPP/R1BQKB1R w KQkq - 0 4 played d2d4 before cp 30 after cp 30 best d2d4 c5d4 f3d4 reply c5d4 f3d4");
        CHECK(!has(back, "5.Nxd4"), "a recapture is no idea: " + back);
        const std::string other = ex("fen r3k2r/ppq2ppp/2n1pn2/1B6/P1NP4/8/1P1Q1PPP/R3K2R w KQkq - 1 15 played c4e5 before cp 60 after cp 60 best c4e5 e8g8 b5c6 reply e8g8 b5c6");
        CHECK(has(other, "16.Bxc6"), "another capture is still the idea: " + other);
    }

    // "forms 1" sends the text with every wording of its first clause, rsengine's choice first, and a frame for each.
    // Without it only the chosen text is sent.
    {
        const std::string cap = "fen rnbqkbnr/pp1ppppp/8/2p5/3PP3/8/PPP2PPP/RNBQKBNR b KQkq - 0 2 played c5d4";
        const std::string rec = "fen rnbqkbnr/pp1p1ppp/4p3/8/3pP3/5N2/PPP2PPP/RNBQKB1R w KQkq - 0 4 played f3d4 prev c5d4";
        const std::string plain = ex(rec);
        const std::string f = ex(rec + " forms 1");
        CHECK(plain == "explanation 4.Nxd4 recaptures the pawn on d4, and material is level again." || has(plain, "4.Nxd4 recaptures the pawn on d4"), "plain recapture unchanged: " + plain);
        CHECK(f.rfind(plain + "\x1d", 0) == 0 && has(f, "\x1d" "4.Nxd4 takes back the pawn on d4") && has(f, "\x1d" "4.Nxd4 replies by taking the pawn on d4"), "recapture forms: " + f);
        const size_t tab = f.find('\t');
        CHECK(tab != std::string::npos && f.find(' ', tab) != std::string::npos && f.substr(tab + 1, 2) == "1.", "two frames, recapture kind: " + f);
        const std::string c = ex(cap + " forms 1");
        CHECK(has(c, "2...cxd4 takes the pawn on d4.\x1d" "2...cxd4 captures the pawn on d4."), "capture forms: " + c);
        // "forms" may stand after "played", where the app puts it, or before it
        CHECK(ex("fen rnbqkbnr/pp1ppppp/8/2p5/3PP3/8/PPP2PPP/RNBQKBNR b KQkq - 0 2 forms 1 played c5d4") == c, "forms before played");
        // a first clause with a single wording gives one text with frame "-"
        const std::string m = ex("fen r1bqkbnr/pppp1Qpp/2n5/4p3/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 0 4 played e8e7 forms 1");
        CHECK(m.find('\x1d') == std::string::npos, "one wording only: " + m);
        // Two parts with several wordings, the first clause and the sentence about the engine's choice: every
        // combination is sent, the written text first, and its frame has two parts.
        const std::string two = ex(rec + " forms 1 before cp 30 after cp 30 best f3d4 g8f6");
        size_t n = 1;
        for (char ch : two) n += ch == '\x1d';
        // three wordings of the recapture, times three of the agreement plus the text without that sentence ("a.-")
        CHECK(n == 12 && two.find("+a.") != std::string::npos && has(two, "takes back the pawn on d4, and material is level again. The engine agrees.") &&
              has(two, "replies by taking the pawn on d4, and material is level again.\t") && has(two, "+a.-"),
              "twelve mixes of two parts: " + two);
        CHECK(two.rfind(ex(rec + " before cp 30 after cp 30 best f3d4 g8f6") + "\x1d", 0) == 0, "written text first: " + two);
        rs::Explain::set_language("tr");
        const std::string t = ex(rec + " forms 1");
        CHECK(has(t, "d4'teki piyonu geri alır") && has(t, "\x1d" "4.Axd4 d4'teki piyonu alarak karşılık verir"), "Turkish recapture forms: " + t);
        rs::Explain::set_language("de");
        const std::string d = ex(rec + " forms 1");
        CHECK(has(d, "schlägt den Bauern auf d4 zurück") && has(d, "holt sich den Bauern auf d4 zurück"), "German recapture forms: " + d);
        rs::Explain::set_language("en");
    }
    // Hindi, Indonesian and Filipino: the code is accepted, the text is in that language, and a clause after the move
    // keeps its word order (Hindi ends with the verb, Filipino joins the move and the clause with "ay")
    {
        const std::string rec = "fen r1bqkbnr/pppp1ppp/2n5/8/3pP3/5N2/PPP2PPP/RNBQKB1R w KQkq - 0 4 played f3d4 prev e5d4";
        rs::Explain::set_language("hi");
        CHECK(rs::Explain::language() == "hi", "hi is a commentary language");
        const std::string h = ex(rec + " before cp 30 after cp 30 best f3d4 g8f6");
        CHECK(has(h, "4.Nxd4 d4 का प्यादा") && has(h, "लेता है") && !has(h, "pawn") && !has(h, "peão"), "Hindi recapture: " + h);
        const std::string hd = rs::Explain::describe_position("1K1k4/1P6/8/8/8/8/r7/2R5 w - - 0 1");
        CHECK(has(hd, "सफ़ेद एक प्यादा आगे है.") && has(hd, "Lucena स्थिति"), "Hindi description: " + hd);
        rs::Explain::set_language("id");
        CHECK(rs::Explain::language() == "id", "id is a commentary language");
        const std::string i = ex(rec + " before cp 30 after cp 30 best f3d4 g8f6");
        CHECK(has(i, "4.Nxd4 ") && has(i, " bidak di d4") && !has(i, "pawn") && !has(i, "peão"), "Indonesian recapture: " + i);
        const std::string idd = rs::Explain::describe_position("1K1k4/1P6/8/8/8/8/r7/2R5 w - - 0 1");
        CHECK(has(idd, "Putih unggul satu bidak.") && has(idd, "posisi Lucena"), "Indonesian description: " + idd);
        rs::Explain::set_language("fil");
        CHECK(rs::Explain::language() == "fil", "fil is a commentary language");
        const std::string f = ex(rec + " before cp 30 after cp 30 best f3d4 g8f6");
        CHECK(has(f, "4.Nxd4 ay ") && has(f, " pawn sa d4") && has(f, "pantay na ulit ang materyal") && !has(f, " the ") && !has(f, "bidak") && !has(f, "peão"), "Filipino recapture: " + f);
        const std::string fd = rs::Explain::describe_position("1K1k4/1P6/8/8/8/8/r7/2R5 w - - 0 1");
        CHECK(has(fd, "Ang Puti ay lamang ng isang pawn.") && has(fd, "posisyong Lucena"), "Filipino description: " + fd);
        // a sentence that is not the first names the move with "Ito ay"; when the first one is dropped, the move takes its place
        const std::string fb = ex("fen r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3 played f1b5");
        CHECK(has(fb, "3.Bb5 ay ") && !has(fb, "Ito ay ay") && !has(fb, " ay ay "), "Filipino move sentence: " + fb);
        rs::Explain::set_language("tl");
        CHECK(rs::Explain::language() == "fil", "tl, the older code for Tagalog, gives Filipino");
        rs::Explain::set_language("xx");
        CHECK(rs::Explain::language() == "en", "an unknown code gives English");
        rs::Explain::set_language("en");
    }

    // What a line wins is named by the pieces, since a knight for a pawn is worth about as much as two pawns
    {
        const std::string n = ex("fen r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3 played f3e5 before cp 30 after cp -250 best f1b5 a7a6 reply c6e5 d2d4");
        CHECK(has(n, "Black wins a piece for a pawn") && !has(n, "two pawns"), "a knight for a pawn: " + n);
        CHECK(has(ex("fen r1bqk1nr/ppppbppp/2n5/8/2BpP3/5N2/PPP2PPP/RNBQK2R w KQkq - 0 5 played c1h6 before cp 59 after cp -378 best e1g1 g8f6 reply g8h6 e1g1 e8g8"),
                  "Black wins a piece."), "a bishop for nothing");
        CHECK(has(ex("fen rn1qkb1r/pbpp1ppp/1p2pn2/8/2PP4/P4N2/1PQ1PPPP/RNB1KB1R w KQkq - 3 6 played c2h7 before cp 63 after cp -732 best b1c3 d7d5 reply h8h7 b1c3"),
                  "Black wins the queen for a pawn."), "the queen for a pawn");
        CHECK(has(ex("fen 2r3k1/p4pb1/1n4pp/8/qQpp4/5PP1/P1RB2KP/2R5 b - - 1 29 played a4c2 before cp 402 after cp -265 best a4b4 d2b4 reply c1c2 b6d5"),
                  "White wins the queen for a rook."), "the queen for a rook");
        CHECK(has(ex("fen 8/pp3q1k/3Q2n1/3b1p2/P2Pp2P/6R1/5PP1/6K1 b - - 3 33 played a7a6 before cp -27 after cp -341 best f5f4 g3g5 reply g3g6 f7g6 d6d5 g6g4"),
                  "White wins two pieces for a rook."), "two pieces for a rook");
        rs::Explain::set_language("de");
        const std::string g = ex("fen r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3 played f3e5 before cp 30 after cp -250 best f1b5 a7a6 reply c6e5 d2d4");
        CHECK(has(g, "gewinnt eine Figur für einen Bauern"), "German, a piece for a pawn: " + g);
        rs::Explain::set_language("en");
    }
    // Compensation needs something to compensate with, and a lead that could be used
    {
        auto de = [](const std::string& a) { return rs::Explain::handle_command("describe", "fen " + a + " full 1"); };
        for (const char* f : {"8/8/4k3/8/3b4/8/8/4K3 w - - 0 1 eval cp 0",            // a bare king against a bishop
                              "8/8/4k3/8/3bn3/8/8/4K3 w - - 0 1 eval cp 0",           // a bare king against bishop and knight
                              "8/8/4k3/8/3b4/8/4P3/4K3 w - - 0 1 eval cp 0",          // a lone bishop cannot win against a pawn
                              "8/8/4k3/8/3nn3/8/4P3/4K3 w - - 0 1 eval cp 0",         // nor can two knights
                              "k7/8/8/P7/8/3B4/8/6K1 b - - 0 1 eval cp 0",            // the wrong bishop
                              "k7/7p/8/P7/8/3B4/8/6K1 b - - 0 1 eval cp 0",           // the wrong bishop, with a black pawn
                              "8/8/4k3/4r3/8/3B4/8/4K2R w - - 0 1 eval cp 0",
                              "8/4r3/4k3/8/8/3B4/4K3/8 b - - 0 1 eval cp 0",          // rook against bishop
                              "8/5pk1/5np1/4q2p/4P2P/4QPN1/6PK/8 b - - 0 44 eval cp 45",   // only a drawish ending
                              "8/4r3/4k3/4n3/8/8/4K2R/8 w - - 0 1 eval cp 0",         // rook and knight against rook
                              "3r2k1/1rbn1pp1/p1q2n1p/1p2pN2/1P6/P2BP3/1B3PPP/R2R2K1 w - - 0 22 eval cp 128"})   // Ne7+ wins the queen back
            CHECK(!has(de(f), "compensation"), std::string("no compensation in ") + f + ": " + de(f));
        CHECK(has(de("8/8/4k3/8/3b4/8/8/4K3 w - - 0 1 eval cp 0"), "a lone bishop cannot mate"), "the draw is still named");
        // with pieces on the board and an attack it stays
        CHECK(has(de("2q2n2/1r3k1p/1Rp1p1p1/p1PpQp2/P2P3P/6P1/4BP2/6K1 b - - 1 34 eval cp -47"), "White is a pawn down but has compensation: the more exposed black king."), "real compensation");
    }

    std::cout << "Explain tests: " << g_pass << " passed, " << g_fail << " failed.\n";
    return g_fail ? 1 : 0;
}

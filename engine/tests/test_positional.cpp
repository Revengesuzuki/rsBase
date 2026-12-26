// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/core/position.hpp"
#include "../src/core/movegen.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/search/search.hpp"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <cctype>
#include <cmath>
#include <cassert>
#include <cstdio>

using namespace rs;

static int g_passed = 0;
static int g_failed = 0;

#define CHECK(cond, msg) do { \
    if (cond) { \
        g_passed++; \
    } else { \
        g_failed++; \
        std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; \
    } \
} while (0)

// The same position with colours reversed and the board flipped vertically
static std::string mirror_fen(const std::string& fen) {
    std::istringstream ss(fen);
    std::string board, stm, castling, ep;
    int halfmove = 0, fullmove = 1;
    ss >> board >> stm >> castling >> ep >> halfmove >> fullmove;

    // split into ranks
    std::vector<std::string> ranks;
    std::stringstream bs(board);
    std::string r;
    while (std::getline(bs, r, '/')) ranks.push_back(r);

    // reverse the ranks and swap the colour of the pieces
    std::string mboard;
    for (int i = int(ranks.size()) - 1; i >= 0; --i) {
        if (!mboard.empty()) mboard += '/';
        for (char c : ranks[i]) {
            if (std::isupper(static_cast<unsigned char>(c)))
                mboard += char(std::tolower(static_cast<unsigned char>(c)));
            else if (std::islower(static_cast<unsigned char>(c)))
                mboard += char(std::toupper(static_cast<unsigned char>(c)));
            else
                mboard += c;
        }
    }

    std::string mstm = (stm == "w") ? "b" : "w";

    std::string mcast;
    if (castling == "-") {
        mcast = "-";
    } else {
        // swap the castling rights and keep the usual order KQkq
        bool wk = castling.find('k') != std::string::npos;
        bool wq = castling.find('q') != std::string::npos;
        bool bk = castling.find('K') != std::string::npos;
        bool bq = castling.find('Q') != std::string::npos;
        if (wk) mcast += 'K';
        if (wq) mcast += 'Q';
        if (bk) mcast += 'k';
        if (bq) mcast += 'q';
        if (mcast.empty()) mcast = "-";
    }

    std::string mep = "-";
    if (ep != "-" && ep.size() == 2) {
        mep = std::string(1, ep[0]) + char('1' + ('8' - ep[1]));
    }

    std::ostringstream out;
    out << mboard << " " << mstm << " " << mcast << " " << mep << " " << halfmove << " " << fullmove;
    return out.str();
}

static Value eval_fen(const std::string& fen) {
    Position p;
    bool ok = p.set_fen(fen);
    assert(ok);
    (void)ok;
    return Eval::evaluate_classical(p);
}

static Eval::EvalTrace trace_fen(const std::string& fen) {
    Position p;
    bool ok = p.set_fen(fen);
    assert(ok);
    (void)ok;
    return Eval::evaluate_trace(p);
}

static void test_color_symmetry() {
    std::vector<std::string> fens = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/R3KB1R w KQ - 2 9",
        "r2q1rk1/ppp2ppp/2n1bn2/3Np3/2P1P3/8/PP1NBPPP/R2Q1RK1 w - - 0 11",
        "8/5pk1/6p1/3P4/8/6P1/5PK1/8 w - - 0 40",
        "8/5pk1/6p1/3P4/8/6P1/5PK1/8 b - - 0 40",
        "4k3/8/8/2b5/8/8/4P3/4K1B1 w - - 0 1", // opposite-coloured bishops
        "4k3/8/8/8/8/8/8/3QK3 w - - 0 1",     // queen and king against king: mop-up
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
        "r3k2r/pppq1ppp/2n1b3/3p4/3P4/2N1B3/PPPQ1PPP/R3K2R w KQkq - 0 10",
        "6k1/5ppp/8/8/8/8/5PPP/4R1K1 w - - 60 50", // fifty-move damping
        "4k3/p7/8/8/8/8/P7/4K3 w - - 0 1",
        "r1bqk2r/pppp1ppp/2n2n2/2b1p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 4 4",
        "2r3k1/1q3ppp/p3p3/3n4/3N4/P3P3/1Q3PPP/2R3K1 b - - 0 20",
        "r4rk1/ppp2ppp/8/8/8/8/PPP2PPP/R5RK w - - 0 15",
        "4k3/8/8/8/8/4B3/8/2B1K3 w - - 0 1",
        "7k/8/8/8/8/8/7P/5BK1 w - - 0 1",
        "4k3/8/5p2/4p3/3P4/8/8/4K3 w - - 0 1"
    };

    for (const auto& f : fens) {
        std::string mf = mirror_fen(f);
        Value v1 = eval_fen(f);
        Value v2 = eval_fen(mf);
        CHECK(v1 == v2, "Color-flip symmetry failed for FEN: " + f + " (" + std::to_string(v1) + " vs " + std::to_string(v2) + ")");
    }
}

static void test_pawn_structure() {
    // 1. isolated pawns against connected pawns, three each
    Value v_connected = eval_fen("4k3/ppp5/8/8/8/8/2PPP3/4K3 w - - 0 1");
    Value v_isolated  = eval_fen("4k3/ppp5/8/8/8/8/P2P2P1/4K3 w - - 0 1");
    CHECK(v_connected > v_isolated + 25, "Connected pawns should beat isolated pawns (" + std::to_string(v_connected) + " vs " + std::to_string(v_isolated) + ")");

    // 2. doubled pawns against healthy pawns
    Value v_healthy = eval_fen("4k3/ppp5/8/8/8/8/PPP5/4K3 w - - 0 1");
    Value v_doubled = eval_fen("4k3/ppp5/8/8/8/1P6/PP6/4K3 w - - 0 1");
    CHECK(v_healthy > v_doubled + 15, "Healthy pawns should beat doubled pawns (" + std::to_string(v_healthy) + " vs " + std::to_string(v_doubled) + ")");

    // 3. backward pawn against a supported pawn
    Value v_good_struct = eval_fen("4k3/pp1p4/2p5/8/3P4/2P5/PP6/4K3 w - - 0 1");
    Value v_backward    = eval_fen("4k3/pp1p4/2p5/4p3/3P4/2P5/PP2P3/4K3 w - - 0 1");
    // a pawn on d2 left behind by its neighbours, against the same pawn on d4 in a phalanx
    Value v_bw_bad  = eval_fen("4k3/8/8/2p1p3/2P1P3/8/3P4/4K3 w - - 0 1");
    Value v_bw_good = eval_fen("4k3/8/8/2p1p3/2PPP3/8/8/4K3 w - - 0 1");
    (void)v_good_struct; (void)v_backward;
    CHECK(v_bw_good > v_bw_bad + 20, "Phalanx pawns should beat backward pawn (" + std::to_string(v_bw_good) + " vs " + std::to_string(v_bw_bad) + ")");

    // 4. a passed pawn is worth more on a higher rank
    Value v_pass_3 = eval_fen("4k3/8/8/8/8/3P4/8/4K3 w - - 0 1");
    Value v_pass_6 = eval_fen("4k3/8/3P4/8/8/8/8/4K3 w - - 0 1");
    CHECK(v_pass_6 > v_pass_3 + 70, "6th-rank passer should be much stronger than 3rd-rank passer (" + std::to_string(v_pass_6) + " vs " + std::to_string(v_pass_3) + ")");

    // 5. a protected passed pawn is worth more than an unprotected one
    Value v_prot   = eval_fen("4k3/8/8/3P4/2P5/8/8/4K3 w - - 0 1");
    Value v_unprot = eval_fen("4k3/8/8/3P4/8/P7/8/4K3 w - - 0 1");
    CHECK(v_prot > v_unprot + 20, "Protected passer should beat unprotected passer");

    // 6. Tarrasch rule: a rook behind the passed pawn is better than one in front of it. The black pawn on h7 is
    //    there because the rule for lone kings would otherwise replace the normal evaluation.
    Value v_rook_behind = eval_fen("6k1/7p/3P4/8/8/8/3R4/6K1 w - - 0 1");
    Value v_rook_front  = eval_fen("6k1/3R3p/3P4/8/8/8/8/6K1 w - - 0 1");
    CHECK(v_rook_behind > v_rook_front + 15, "Rook behind passer should beat rook in front (" + std::to_string(v_rook_behind) + " vs " + std::to_string(v_rook_front) + ")");

    // 7. rule of the square: an unstoppable passed pawn
    Value v_unstoppable = eval_fen("7k/8/8/P7/8/8/8/7K w - - 0 1");
    Value v_caught      = eval_fen("1k6/8/8/P7/8/8/8/7K w - - 0 1");
    CHECK(v_unstoppable > v_caught + 250, "Unstoppable passer (Rule of the Square) should get huge bonus (" + std::to_string(v_unstoppable) + " vs " + std::to_string(v_caught) + ")");

    // 8. A candidate passed pawn needs support. With d4 and e5 both isolated neither gets the bonus and the score is
    //    0/0. With e5 supported by f6, Black's pawn gets it (+10/+20) and White's does not, which gives -45/-52.
    auto t_iso_sym   = trace_fen("4k3/8/8/4p3/3P4/8/8/4K3 w - - 0 1");
    auto t_iso_lever = trace_fen("4k3/8/5p2/4p3/3P4/8/8/4K3 w - - 0 1");
    CHECK(t_iso_sym.pawns.mg == 0 && t_iso_sym.pawns.eg == 0,
          "Symmetric isolated d4 vs e5 must have 0 pawn score");
    CHECK(t_iso_lever.pawns.mg == -45 && t_iso_lever.pawns.eg == -52,
          "Isolated d4 must not get candidate passer bonus against supported e5+f6 (got "
          + std::to_string(t_iso_lever.pawns.mg) + "/" + std::to_string(t_iso_lever.pawns.eg) + ")");
}

static void test_pieces_and_outposts() {
    // 1. a knight on the outpost d5, supported by c4 and e4, against a knight on the rim
    Value v_outpost = eval_fen("r2q1rk1/pp3ppp/2n5/3N4/2P1P3/8/PP3PPP/R2Q1RK1 w - - 0 15");
    Value v_rim     = eval_fen("r2q1rk1/pp3ppp/2n5/8/2P1P3/N7/PP3PPP/R2Q1RK1 w - - 0 15");
    CHECK(v_outpost > v_rim + 50, "Central knight outpost should strongly beat rim knight (" + std::to_string(v_outpost) + " vs " + std::to_string(v_rim) + ")");

    // 2. the bishop pair in an open position
    Value v_bpair = eval_fen("4k3/p6p/8/8/8/8/P6P/2B1KB2 w - - 0 1");
    Value v_bn    = eval_fen("4k3/p6p/8/8/8/8/P6P/2B1KN2 w - - 0 1");
    CHECK(v_bpair > v_bn + 40, "Bishop pair in open position should beat B+N (" + std::to_string(v_bpair) + " vs " + std::to_string(v_bn) + ")");

    // 3. Good bishop against bad bishop. The bishop on f1 runs on light squares. Pawns on b4, c3, d4, e3 and f4 are
    //    all on dark squares and leave it free; pawns on c4, d3, e4, f3 and g4 are all on light squares and shut it
    //    in.
    Value v_good_b = eval_fen("4k3/8/8/8/1P1P1P2/2P1P3/8/4KB2 w - - 0 1");
    Value v_bad_b  = eval_fen("4k3/8/8/8/2P1P1P1/3P1P2/8/4KB2 w - - 0 1");
    CHECK(v_good_b > v_bad_b + 15, "Good bishop (pawns on opposite color) should beat bad bishop (" + std::to_string(v_good_b) + " vs " + std::to_string(v_bad_b) + ")");

    // 4. a rook is best on an open file, then on a half-open one, then on a closed one
    Value v_open     = eval_fen("4k3/p5pp/8/8/8/8/P5PP/3R2K1 w - - 0 1");
    Value v_semiopen = eval_fen("4k3/p2p2pp/8/8/8/8/P5PP/3R2K1 w - - 0 1");
    Value v_closed   = eval_fen("4k3/p2p2pp/8/8/8/8/P2P2PP/3R2K1 w - - 0 1");
    auto t_open     = trace_fen("4k3/p5pp/8/8/8/8/P5PP/3R2K1 w - - 0 1");
    auto t_semiopen = trace_fen("4k3/p2p2pp/8/8/8/8/P5PP/3R2K1 w - - 0 1");
    auto t_closed   = trace_fen("4k3/p2p2pp/8/8/8/8/P2P2PP/3R2K1 w - - 0 1");
    (void)v_open; (void)v_semiopen; (void)v_closed;
    CHECK(t_open.pieces.mg > t_semiopen.pieces.mg && t_semiopen.pieces.mg > t_closed.pieces.mg,
          "Rook open file > semi-open > closed in pieces MG (" + std::to_string(t_open.pieces.mg)
          + " > " + std::to_string(t_semiopen.pieces.mg) + " > " + std::to_string(t_closed.pieces.mg) + ")");

    // 5. a rook on the 7th rank
    Value v_7th = eval_fen("6k1/3R1ppp/8/8/8/8/5PPP/6K1 w - - 0 1");
    Value v_1st = eval_fen("6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1");
    CHECK(v_7th > v_1st + 35, "Rook on 7th rank should beat rook on 1st (" + std::to_string(v_7th) + " vs " + std::to_string(v_1st) + ")");

    // 6. a rook trapped behind its uncastled king, but not in the case of Kh1 + Rg1 or Ka1 + Rb1
    auto t_trapped = trace_fen("r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R4K1R w - - 0 1");
    auto t_castled = trace_fen("r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R4RK1 w - - 0 1");
    CHECK(t_castled.pieces.mg > t_trapped.pieces.mg + 30, "Castled rook should beat trapped rook behind Kf1");

    auto t_kh1_rg1 = trace_fen("r4rk1/ppp2ppp/8/8/8/8/PPP2PPP/R5RK w - - 0 15");
    CHECK(t_kh1_rg1.pieces.mg == 0, "Kh1+Rg1 must NOT be penalized as trapped rook (got " + std::to_string(t_kh1_rg1.pieces.mg) + ")");

    auto t_ka1_rb1 = trace_fen("r4rk1/ppp2ppp/8/8/8/8/PPP2PPP/KR3R2 w - - 0 15");
    CHECK(t_ka1_rb1.pieces.mg == 0, "Ka1+Rb1 must NOT be penalized as trapped rook (got " + std::to_string(t_ka1_rb1.pieces.mg) + ")");
}

static void test_king_safety_space_threats() {
    // 1. an intact pawn shield against a broken one
    auto t_shield = trace_fen("r1bq1rk1/ppp2ppp/2n2n2/3p4/3P4/2N2N2/PPP2PPP/R1BQ1RK1 w - - 0 10");
    auto t_broken = trace_fen("r1bq1rk1/ppp2ppp/2n2n2/3p4/3P4/2N2N2/PPP5/R1BQ1RK1 w - - 0 10");
    CHECK(t_shield.king_safety.mg > t_broken.king_safety.mg + 80,
          "Intact king shield should strongly beat broken shield (" + std::to_string(t_shield.king_safety.mg)
          + " vs " + std::to_string(t_broken.king_safety.mg) + ")");

    // 2. many enemy pieces aimed at White's castled king
    auto t_safe     = trace_fen("r4rk1/ppp2ppp/8/8/8/8/PPP2PPP/R4RK1 w - - 0 15");
    auto t_attacked = trace_fen("5rk1/ppp2ppp/8/6q1/7n/5r2/PPP2PPP/R4RK1 w - - 0 15");
    CHECK(t_safe.king_safety.mg > t_attacked.king_safety.mg + 40,
          "Safe king should beat king under Q+R+N attack (" + std::to_string(t_safe.king_safety.mg)
          + " vs " + std::to_string(t_attacked.king_safety.mg) + ")");

    // 3. space in the middlegame
    auto t_space = trace_fen("r1bq1rk1/pp2bppp/2nppn2/8/2PPP3/2N2N2/PP2BPPP/R1BQ1RK1 w - - 0 9");
    CHECK(t_space.space.mg > 0, "White Maroczy-style center should have positive space score (" + std::to_string(t_space.space.mg) + ")");

    // 4. a pawn attacks an enemy knight
    auto t_threat    = trace_fen("4k3/8/8/3n4/4P3/8/8/4K3 w - - 0 1");
    auto t_no_threat = trace_fen("4k3/8/8/3n4/8/4P3/8/4K3 w - - 0 1");
    CHECK(t_threat.threats.mg > t_no_threat.threats.mg + 30,
          "Pawn attacking enemy knight should register strong threat (" + std::to_string(t_threat.threats.mg) + ")");
}

static void test_endgame_knowledge() {
    // 1. The scale factor of opposite-coloured bishops. The bishop on c1 runs on dark squares, the one on c8 on light
    //    squares and the one on f8 on dark squares.
    auto tr_ocb = trace_fen("2b1k3/8/8/8/4P3/8/8/2B1K3 w - - 0 1");
    auto tr_scb = trace_fen("4kb2/8/8/8/4P3/8/8/2B1K3 w - - 0 1");
    CHECK(tr_ocb.scale_factor < tr_scb.scale_factor && tr_ocb.total_white < tr_scb.total_white,
          "OCB endgame should be scaled down vs SCB (" + std::to_string(tr_ocb.scale_factor) + " vs " + std::to_string(tr_scb.scale_factor) + ")");

    // 2. too little material to mate: KNN vs K, KN vs K, KB vs K
    auto tr_knn = trace_fen("4k3/8/8/8/8/8/8/2N1KN2 w - - 0 1");
    auto tr_kb  = trace_fen("4k3/8/8/8/8/8/8/2B1K3 w - - 0 1");
    CHECK(tr_knn.scale_factor == 0 && tr_knn.total_white == 0, "KNN vs K should scale to 0");
    CHECK(tr_kb.scale_factor == 0 && tr_kb.total_white == 0, "KB vs K should scale to 0");

    // 3. mop-up (KQ vs K): the weak king is worse off in the corner, and the strong king is better close to it
    Value v_corner = eval_fen("k7/8/2K5/8/8/8/8/3Q4 w - - 0 1");
    Value v_center = eval_fen("8/8/8/4k3/8/8/8/K2Q4 w - - 0 1");
    CHECK(v_corner > v_center + 60, "Mop-up should strongly prefer enemy king in corner + own king close (" + std::to_string(v_corner) + " vs " + std::to_string(v_center) + ")");

    // 4. fifty-move damping
    Value v_r0  = eval_fen("6k1/5ppp/8/8/8/8/4PPPP/4R1K1 w - - 0 50");
    Value v_r80 = eval_fen("6k1/5ppp/8/8/8/8/4PPPP/4R1K1 w - - 80 50");
    CHECK(v_r0 > v_r80 + 100, "50-move rule dampening should reduce score magnitude (" + std::to_string(v_r0) + " vs " + std::to_string(v_r80) + ")");

    // 5. two bishops of one colour against a lone king: no bishop pair, no mop-up, scale 0
    auto tr_scbb = trace_fen("4k3/8/8/8/8/4B3/8/2B1K3 w - - 0 1");
    CHECK(tr_scbb.pieces.mg == 0 && tr_scbb.mopup == 0 && tr_scbb.scale_factor == 0 && tr_scbb.total_white == 0,
          "Same-colored bishops vs K must not get bishop pair/mop-up and must scale to 0 (pieces="
          + std::to_string(tr_scbb.pieces.mg) + " mopup=" + std::to_string(tr_scbb.mopup)
          + " scale=" + std::to_string(tr_scbb.scale_factor) + ")");

    // 6. a rook pawn with a bishop that does not control h8 is a draw
    auto tr_wrong_bp = trace_fen("7k/8/8/8/8/8/7P/5BK1 w - - 0 1");
    auto tr_right_bp = trace_fen("7k/8/8/8/8/8/7P/2B3K1 w - - 0 1"); // a bishop on dark squares does control h8
    CHECK(tr_wrong_bp.scale_factor == 0 && tr_wrong_bp.total_white == 0,
          "Wrong-color bishop + h-pawn vs Kh8 must scale to 0 (got scale=" + std::to_string(tr_wrong_bp.scale_factor) + ")");
    CHECK(tr_right_bp.scale_factor == 64 && tr_right_bp.total_white > 300,
          "Right-color bishop + h-pawn vs Kh8 should remain winning (got " + std::to_string(tr_right_bp.total_white) + ")");
}

static void test_pawn_hash_consistency() {
    // 1. a position without pawns, where pawn_key is 0
    Value v_zero = eval_fen("4k3/8/8/8/8/8/8/3QK3 w - - 0 1");
    Value v_zero2 = eval_fen("4k3/8/8/8/8/8/8/3QK3 w - - 0 1");
    CHECK(v_zero == v_zero2 && v_zero > 800, "Zero-pawn position evaluates consistently");

    // 2. pawn moves made and taken back (normal, capture, promotion, en passant) must give the evaluation of a fresh
    //    set_fen
    Position p;
    p.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    std::vector<std::string> uci_moves = {"e2e4", "d7d5", "e4e5", "f7f5", "e5f6", "g7f6"};
    for (const auto& ms : uci_moves) {
        Move m = p.parse_uci_move(ms);
        assert(m != MOVE_NONE);
        p.do_move_internal(m);
        Value v_inc = Eval::evaluate_classical(p);
        Position fresh;
        fresh.set_fen(p.to_fen());
        Value v_fresh = Eval::evaluate_classical(fresh);
        CHECK(v_inc == v_fresh, "Pawn hash consistency failed after move " + ms + " (" + std::to_string(v_inc) + " vs " + std::to_string(v_fresh) + ")");
    }
}

static void test_search_and_smp() {
    Search::Engine eng;
    eng.set_hash_mb(16);
    eng.set_threads(4);

    // 1. a search with several threads, which use separate pawn tables
    Position p;
    p.set_fen("r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/R3KB1R w KQ - 2 9");
    SearchLimits lim;
    lim.depth = 7;
    Search::SearchOptions opts;
    opts.threads = 4;
    opts.use_book = false;
    auto res = eng.search(p, lim, opts, true);
    CHECK(res.best_move.is_ok() && res.nodes > 1000, "4-thread Lazy SMP search completed cleanly");

    // 2. the search must find the mate in KQ vs K without tablebases
    Position kqk;
    kqk.set_fen("7k/8/5K2/8/8/8/8/6Q1 w - - 0 1");
    SearchLimits lim2;
    lim2.depth = 6;
    opts.use_syzygy = false;
    eng.clear_hash();
    auto res2 = eng.search(kqk, lim2, opts, true);
    CHECK(res2.best_move.is_ok() && res2.score > VALUE_MATE_IN_MAX_PLY,
          "KQ vs K should find forced mate (score=" + std::to_string(res2.score) + ")");

    // 3. switching EvalMode between CLASSICAL, HYBRID and NNUE
    Position sp;
    sp.set_fen(Position::START_FEN);
    Eval::eval_mode = Eval::EvalMode::CLASSICAL;
    Value vc = Eval::evaluate(sp);
    Eval::eval_mode = Eval::EvalMode::NNUE;
    Value vn = Eval::evaluate(sp);
    Eval::eval_mode = Eval::EvalMode::HYBRID;
    Value vh = Eval::evaluate(sp);
    CHECK(vc == 12 && vn == 12 && vh == 12, "Without a net file every EvalMode evaluates startpos to +12 tempo");

    // 4. saving and loading an external net, the 70/30 blend of HYBRID, and the way back to the built-in net
    const std::string tmp_nnue = "tests/tmp_test_ext.nnue";
    bool saved = NNUE::global_network().save(tmp_nnue);
    bool loaded = saved && NNUE::global_network().load(tmp_nnue);
    CHECK(loaded && NNUE::global_network().is_external() && Eval::needs_nnue_accumulator(),
          "External NNUE save/load activates external_loaded_ and needs_nnue_accumulator()");
    Position mid;
    mid.set_fen("r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/R3KB1R w KQ - 2 9");
    Value hc = Eval::evaluate_classical(mid);
    Value nn = NNUE::global_network().evaluate(mid);
    const int mat_scale = Tune::MatScale;
    Tune::MatScale = 0;
    Eval::eval_mode = Eval::EvalMode::HYBRID;
    Value hyb = Eval::evaluate(mid);
    CHECK(hyb == (nn * 7 + hc * 3) / 10, "Hybrid mode blends 70% external NNUE + 30% Positional HCE");
    Eval::eval_mode = Eval::EvalMode::NNUE;
    CHECK(Eval::evaluate(mid) == nn, "NNUE mode is the net alone");
    Tune::MatScale = 50;   // 14 pawns, 8 minor pieces, 4 rooks and 2 queens are 76 points, 26 above the middle: 26% more
    CHECK(Eval::evaluate(mid) == nn * (5000 + 50 * 26) / 5000, "MatScale: the net counts more with much material");
    Tune::MatScale = mat_scale;
    NNUE::global_network().init_default_weights();
    CHECK(Eval::evaluate(mid) == hc, "NNUE mode without a net file uses the classical evaluation");
    Eval::eval_mode = Eval::EvalMode::HYBRID;
    std::remove(tmp_nnue.c_str());
    CHECK(!NNUE::global_network().is_external() && !Eval::needs_nnue_accumulator(),
          "Resetting to builtin weights clears is_external() and disables NNUE accumulator in Hybrid mode");
}

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    (void)NNUE::global_network();

    test_color_symmetry();
    test_pawn_structure();
    test_pieces_and_outposts();
    test_king_safety_space_threats();
    test_endgame_knowledge();
    test_pawn_hash_consistency();
    test_search_and_smp();

    std::cout << "Positional Test Suite: " << g_passed << " passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? 0 : 1;
}

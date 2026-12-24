// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "facts.hpp"

#include "refute.hpp"
#include "../core/bitboard.hpp"
#include "../core/movegen.hpp"
#include "../eval/eval.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <sstream>

namespace rs::Explain::Facts {

namespace {

using namespace Bitboards;

constexpr int VAL[PIECE_TYPE_NB] = {0, 100, 320, 330, 500, 900, 0};

int material(const Position& p, Color c) {
    int v = 0;
    for (int pt = PAWN; pt <= QUEEN; ++pt) v += popcount(p.pieces(c, PieceType(pt))) * VAL[pt];
    return v;
}
int non_pawn(const Position& p, Color c) { return material(p, c) - popcount(p.pieces(c, PAWN)) * VAL[PAWN]; }

int blend(const Eval::EvalTerm& t, int phase) { return (t.mg * phase + t.eg * (24 - phase)) / 24; }

Bitboard adjacent_files(File f) {
    Bitboard b = 0;
    if (f > FILE_A) b |= file_bb(File(f - 1));
    if (f < FILE_H) b |= file_bb(File(f + 1));
    return b;
}
// the squares in front of `s` on the given files, from `c`'s side
Bitboard ahead(Color c, Square s, Bitboard files) {
    Bitboard r = 0;
    const int rk = rank_of(s);
    for (int x = 0; x < 8; ++x)
        if (c == WHITE ? x > rk : x < rk) r |= rank_bb(Rank(x));
    return r & files;
}

bool passed(const Position& p, Color c, Square s) {
    const Bitboard files = file_bb(file_of(s)) | adjacent_files(file_of(s));
    return !(ahead(c, s, files) & p.pieces(~c, PAWN));
}
int passers(const Position& p, Color c) {
    int n = 0;
    for (Bitboard b = p.pieces(c, PAWN); b; ) n += passed(p, c, pop_lsb(b));
    return n;
}
// doubled pawns (every pawn behind another on its file) plus isolated pawns
int weak_pawns(const Position& p, Color c) {
    const Bitboard pw = p.pieces(c, PAWN);
    int n = 0;
    for (int f = 0; f < 8; ++f) {
        const int k = popcount(pw & file_bb(File(f)));
        if (k > 1) n += k - 1;
        if (k && !(pw & adjacent_files(File(f)))) n += k;
    }
    return n;
}

Bitboard attacks_from(const Position& p, Square s, Bitboard occ) {
    const Piece pc = p.piece_on(s);
    const PieceType pt = type_of(pc);
    if (pt == PAWN) return pawn_attacks_bb(color_of(pc), s);
    if (pt == KING) return king_attacks_bb(s);
    return attacks_bb(pt, s, occ);
}
Bitboard attack_map(const Position& p, Color c) {
    Bitboard a = 0;
    for (Bitboard b = p.pieces(c); b; ) a |= attacks_from(p, pop_lsb(b), p.pieces());
    return a;
}

// attack units on `c`'s king zone: minor piece 2, rook 3, queen 5 (Chess Programming Wiki, King Safety)
int king_units(const Position& p, Color c) {
    const Square k = p.king_square(c);
    const Bitboard zone = king_attacks_bb(k) | square_bb(k);
    int u = 0;
    for (Bitboard b = p.pieces(~c) & ~p.pieces(PAWN) & ~p.pieces(KING); b; ) {
        const Square s = pop_lsb(b);
        if (!(attacks_from(p, s, p.pieces()) & zone)) continue;
        const PieceType pt = type_of(p.piece_on(s));
        u += pt == QUEEN ? 5 : pt == ROOK ? 3 : 2;
    }
    return u;
}

// An outpost (Chess Programming Wiki): ranks 4-6 seen from `c`, defended by an own pawn, and no enemy pawn can ever
// attack the square
bool outpost(const Position& p, Color c, Square s) {
    const int r = relative_rank(c, s);
    if (r < RANK_4 || r > RANK_6) return false;
    if (!(pawn_attacks_bb(~c, s) & p.pieces(c, PAWN))) return false;
    return !(ahead(c, s, adjacent_files(file_of(s))) & p.pieces(~c, PAWN));
}
int outposts(const Position& p, Color c) {
    int n = 0;
    for (Bitboard b = p.pieces(c, KNIGHT, BISHOP); b; ) n += outpost(p, c, pop_lsb(b));
    return n;
}
int open_file_heavies(const Position& p, Color c) {
    int n = 0;
    for (Bitboard b = p.pieces(c, ROOK, QUEEN); b; ) n += !(file_bb(file_of(pop_lsb(b))) & p.pieces(PAWN));
    return n;
}

bool no_legal(const Position& p) {
    MoveList ml;
    MoveGen::generate_legal(p, ml);
    return ml.size() == 0;
}

// the features of a position that the labels compare
struct Shape {
    int mat[COLOR_NB] = {}, np[COLOR_NB] = {}, pass[COLOR_NB] = {}, weak[COLOR_NB] = {}, units[COLOR_NB] = {}, outp[COLOR_NB] = {}, open[COLOR_NB] = {};
};
Shape shape_of(const Position& p) {
    Shape s;
    for (Color c : {WHITE, BLACK}) {
        s.mat[c] = material(p, c);
        s.np[c] = non_pawn(p, c);
        s.pass[c] = passers(p, c);
        s.weak[c] = weak_pawns(p, c);
        s.units[c] = king_units(p, c);
        s.outp[c] = outposts(p, c);
        s.open[c] = open_file_heavies(p, c);
    }
    return s;
}
uint32_t tags_for(const Shape& a, const Shape& b, Color c) {
    uint32_t t = 0;
    const int d = (b.mat[c] - b.mat[~c]) - (a.mat[c] - a.mat[~c]);
    if (d >= 80) t |= T_MATERIAL_UP;
    if (d <= -80) t |= T_MATERIAL_DOWN;
    if (b.np[c] < a.np[c] && b.np[~c] < a.np[~c]) t |= T_TRADE;
    if (b.pass[c] > a.pass[c]) t |= T_NEW_PASSER;
    if (b.weak[c] != a.weak[c]) t |= T_PAWN_SHAPE;
    if (b.units[c] - a.units[c] >= 2) t |= T_KING_EXPOSED;
    if (a.units[c] - b.units[c] >= 2) t |= T_KING_SAFER;
    if (b.outp[c] > a.outp[c]) t |= T_OUTPOST;
    if (b.open[c] > a.open[c]) t |= T_OPEN_FILE;
    return t;
}

Move parse(const Position& p, const std::string& u) {
    Move m = p.parse_uci_move(u);
    return m.is_ok() && p.is_pseudo_legal(m) && p.is_legal(m) ? m : Move();
}
std::vector<Move> parse_line(const Position& start, const std::vector<std::string>& uci) {
    std::vector<Move> out;
    Position p = start;
    std::deque<StateInfo> st;
    for (const auto& u : uci) {
        Move m = parse(p, u);
        if (!m.is_ok()) break;
        out.push_back(m);
        st.emplace_back();
        p.do_move(m, st.back());
    }
    return out;
}

// converts a score from the mover's point of view into a report from White's
ScoreReport report(const Position& p, const Score& s, Color mover) {
    if (!s.known) return ScoreReport();
    const int sg = mover == WHITE ? 1 : -1;
    return make_report(p, s.mate ? 0 : sg * s.v, s.mate ? sg * s.v : 0);
}
double e_for(const ScoreReport& r, Color c) { return c == WHITE ? expected(r) : 1.0 - expected(r); }

} // namespace

std::string tag_names(uint32_t t) {
    static const char* names[] = {"material_up", "material_down", "trade", "new_passer", "pawn_shape", "mate", "promotion",
                                  "king_safer", "king_exposed", "outpost", "open_file", "repetition"};
    std::string s;
    for (int i = 0; i < 12; ++i)
        if (t & (1u << i)) s += (s.empty() ? "" : ",") + std::string(names[i]);
    return s.empty() ? "-" : s;
}

Quality quality_of(double loss) {
    // the same limits as LOSS_* in the app's commentary.rs
    if (loss >= 0.20) return Q_BLUNDER;
    if (loss >= 0.10) return Q_MISTAKE;
    if (loss >= 0.05) return Q_INACCURACY;
    if (loss < 0.02) return Q_EXCELLENT;
    return Q_GOOD;
}
const char* quality_name(Quality q) {
    static const char* n[] = {"excellent", "good", "inaccuracy", "mistake", "blunder", "unknown"};
    return n[q];
}

Terms terms_of(const Position& pos, Color side) {
    const auto t = Eval::evaluate_trace(pos);
    const int sg = side == WHITE ? 1 : -1, ph = t.phase;
    Terms r;
    r.king = sg * blend(t.king_safety, ph);
    r.passed = sg * blend(t.passed, ph);
    r.pawns = sg * blend(t.pawns, ph);
    r.mobility = sg * blend(t.mobility, ph);
    r.pieces = sg * blend(t.pieces, ph);
    r.space = sg * blend(t.space, ph);
    r.threats = sg * blend(t.threats, ph);
    r.total = sg * t.total_white;
    return r;
}

Line read_line(const Position& start, const std::vector<Move>& line, Score score) {
    Line L;
    L.moves = line;
    L.score = score;
    const Color us = start.side_to_move();
    L.at_start = terms_of(start, us);
    if (line.empty()) return L;

    const Shape s0 = shape_of(start);
    Position p = start;
    std::deque<StateInfo> st;
    std::vector<Key> keys{start.key()};
    bool repeated = false, mated_them = false, mated_us = false;
    bool promo[COLOR_NB] = {};
    uint32_t q1_us = 0, q1_them = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        const Move m = line[i];
        if (m.type_of() == PROMOTION) promo[p.side_to_move()] = true;
        st.emplace_back();
        p.do_move(m, st.back());
        if (std::find(keys.begin(), keys.end(), p.key()) != keys.end()) repeated = true;
        keys.push_back(p.key());
        if (p.in_check()) {
            if (no_legal(p)) { (p.side_to_move() == us ? mated_us : mated_them) = true; break; }
            continue;
        }
        bool quiet;
        if (i + 1 < line.size()) quiet = !p.is_capture_or_promo(line[i + 1]);
        else {
            quiet = true;
            MoveList ml;
            MoveGen::generate_legal(p, ml, true);
            for (Move x : ml) if (p.see(x) > 0) { quiet = false; break; }
        }
        if (!quiet) continue;
        const Shape s = shape_of(p);
        uint32_t tu = tags_for(s0, s, us), tt = tags_for(s0, s, ~us);
        if (promo[us]) tu |= T_PROMOTION;
        if (promo[~us]) tt |= T_PROMOTION;
        if (repeated) { tu |= T_REPETITION; tt |= T_REPETITION; }
        if (!L.quiet1) {
            L.quiet1 = i + 1;
            L.at_quiet1 = terms_of(p, us);
            q1_us = tu; q1_them = tt;
        }
        L.end = i + 1;
        L.at_end = terms_of(p, us);
        L.material = (s.mat[us] - s.mat[~us]) - (s0.mat[us] - s0.mat[~us]);
        L.tags_us = q1_us & tu;
        L.tags_them = q1_them & tt;
        L.end_us = tu;
        L.end_them = tt;
    }
    if (mated_them) { L.tags_us |= T_MATE; L.end_us |= T_MATE; }
    if (mated_us) { L.tags_them |= T_MATE; L.end_them |= T_MATE; }
    return L;
}

Threat threat_of(const Position& pos, Color side) {
    Threat t;
    const Color victim = ~side;
    // "What if you passed?" is misleading in zugzwang-prone endings and impossible in check
    if (!pos.has_non_pawn_material(side)) return t;
    Position p = pos;
    StateInfo st;
    if (p.side_to_move() == victim) {
        if (p.in_check() || !p.has_non_pawn_material(victim)) return t;
        p.do_null_move(st);
    }
    t.valid = true;
    const int diff = material(p, victim) - material(p, side);
    const auto r = Refute::refute(p, diff, diff, 80, 20000);
    if (!r.found) return t;
    t.found = true;
    t.mate = r.mate;
    t.gain = r.loss;
    t.line = r.line;
    return t;
}

MoveFacts gather(const MoveInput& in) {
    MoveFacts f;
    Position pos;
    if (!pos.set_fen(in.fen)) return f;
    const Move m = parse(pos, in.played);
    if (!m.is_ok()) return f;
    const Color us = pos.side_to_move();
    f.played = m;
    Position after = pos;
    StateInfo st;
    after.do_move(m, st);

    f.before = report(pos, in.before, us);
    f.after = report(after, in.after, us);
    if (f.before.known && f.after.known) {
        f.e_before = e_for(f.before, us);
        f.e_after = e_for(f.after, us);
        f.loss = std::max(0.0, f.e_before - f.e_after);
        f.quality = quality_of(f.loss);
    }

    // the engine's lines before the move
    std::vector<std::vector<std::string>> uci{in.best};
    std::vector<Score> sc{in.before};
    for (size_t i = 0; i < in.more.size() && i < 2; ++i) {
        uci.push_back(in.more[i]);
        sc.push_back(i < in.more_scores.size() ? in.more_scores[i] : Score());
    }
    for (size_t i = 0; i < uci.size(); ++i) {
        const auto mv = parse_line(pos, uci[i]);
        if (mv.empty()) continue;
        f.lines.push_back(read_line(pos, mv, sc[i]));
        if (mv[0] == m && f.played_rank < 0) f.played_rank = int(f.lines.size() - 1);
    }

    // the played move and the reply to it
    std::vector<Move> pl{m};
    const auto reply = parse_line(after, in.reply);
    pl.insert(pl.end(), reply.begin(), reply.end());
    f.played_line = read_line(pos, pl, in.after);
    if (!reply.empty()) f.best_reply = reply[0];
    if (f.quality == Q_MISTAKE || f.quality == Q_BLUNDER)
        f.refutation.assign(reply.begin(), reply.begin() + std::min<size_t>(3, reply.size()));

    // changes in the attack map; the moved piece is compared with itself on its old square
    const Bitboard a0 = attack_map(pos, us), a1 = attack_map(after, us);
    f.attacks.newly_attacked = after.pieces(~us) & a1 & ~a0;
    for (Bitboard b = after.pieces(us); b; ) {
        const Square s = pop_lsb(b);
        const Square was = s == m.to_sq() && m.type_of() != CASTLING ? m.from_sq() : s;
        const bool def1 = (a1 & square_bb(s)) != 0;
        const bool def0 = !pos.empty(was) && color_of(pos.piece_on(was)) == us && (a0 & square_bb(was)) != 0;
        if (def1 && !def0) f.attacks.newly_defended |= square_bb(s);
        if (!def1 && def0) f.attacks.no_longer_defended |= square_bb(s);
    }

    f.threat_before = threat_of(pos, ~us);
    f.threat_after = threat_of(after, ~us);
    f.our_threat = threat_of(after, us);
    f.ok = true;
    return f;
}

std::string facts_command(const std::string& args) {
    MoveInput in;
    if (!parse_move_input(args, in)) return "facts";
    const MoveFacts f = gather(in);
    if (!f.ok) return "facts";
    Position pos;
    pos.set_fen(in.fen);
    std::ostringstream o;
    auto line_str = [](const std::vector<Move>& v, size_t n) {
        std::string s;
        for (size_t i = 0; i < v.size() && i < n; ++i) s += (s.empty() ? "" : ",") + move_to_uci(v[i]);
        return s.empty() ? std::string("-") : s;
    };
    auto terms = [](const Terms& t) {
        return std::to_string(t.king) + "/" + std::to_string(t.passed) + "/" + std::to_string(t.pawns) + "/" + std::to_string(t.mobility) + "/" +
               std::to_string(t.pieces) + "/" + std::to_string(t.space) + "/" + std::to_string(t.threats);
    };
    auto line = [&](const char* name, const Line& L) {
        o << " " << name << "=" << line_str(L.moves, 99) << " " << name << ".quiet=" << L.quiet1 << ":" << L.end
          << " " << name << ".material=" << L.material << " " << name << ".us=" << tag_names(L.tags_us)
          << " " << name << ".them=" << tag_names(L.tags_them) << " " << name << ".end_us=" << tag_names(L.end_us)
          << " " << name << ".end_them=" << tag_names(L.end_them) << " " << name << ".terms=" << terms(L.at_start) << ">"
          << terms(L.at_quiet1) << ">" << terms(L.at_end);
    };
    auto threat = [&](const char* name, const Threat& t) {
        o << " " << name << "=" << (!t.valid ? "na" : !t.found ? "none" : t.mate ? "mate" : std::to_string(t.gain));
        if (t.found) o << ":" << line_str(t.line, 6);
    };
    auto squares = [](Bitboard b) {
        std::string s;
        while (b) s += (s.empty() ? "" : ",") + square_to_str(pop_lsb(b));
        return s.empty() ? std::string("-") : s;
    };
    o << "facts played=" << move_to_uci(f.played);
    char buf[64];
    std::snprintf(buf, sizeof buf, " e=%.3f>%.3f loss=%.3f", f.e_before, f.e_after, f.loss);
    o << buf << " quality=" << quality_name(f.quality) << " rank=" << f.played_rank;
    for (size_t i = 0; i < f.lines.size(); ++i) line(("line" + std::to_string(i + 1)).c_str(), f.lines[i]);
    line("played", f.played_line);
    o << " reply=" << (f.best_reply.is_ok() ? move_to_uci(f.best_reply) : "-") << " refutation=" << line_str(f.refutation, 3);
    o << " attacks=" << squares(f.attacks.newly_attacked) << " defends=" << squares(f.attacks.newly_defended)
      << " undefends=" << squares(f.attacks.no_longer_defended);
    threat("threat_before", f.threat_before);
    threat("threat_after", f.threat_after);
    threat("our_threat", f.our_threat);
    return o.str();
}

} // namespace rs::Explain::Facts

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Checks the claims in the commentary (src/explain): every fact in the English text that can be checked is compared
// with the board, with code that shares nothing with src/explain. The texts name squares, pieces, material, files and
// kinds of pawns; a sentence that names a piece that is not there, or calls a pawn passed that is not, is a wrong
// claim.
//
// What is checked (in English; the other languages are built from the same facts):
//   pieces       "White's knight on f3", "the rook on b7", "The bishop on e7 ...": that piece stands there
//                (for move texts before or after the move, since "wins the rook on b7" names the square of the capture)
//   pawns        "passed pawn on g5", "isolated pawn on f2", "White's pawns on c4 and g5 are isolated",
//                "isolated queen's pawn", "two squares from promotion"
//   material     "Material is level", "White is up a bishop and 2 pawns", "Black has 2 knights for a rook"
//   files        "The a-file is open", "use the half-open d-file" (for the side that is the subject of the sentence)
//   state        "White is in check", "has the bishop pair", "bishops of opposite colours"
//   tactics      "The knight on b1 is pinned to the king by the queen on a1", "can be taken", "under attack",
//                "leaves the bishop on b5 hanging / en prise", "attacks / goes after the queen on g4"
//   moves        "23...bxa3": the number and the move are those of the played move
//   roles        "the only piece stopping Qxh7 mate" (without it the move mates), "defended only by ..., which is
//                pinned to the king", "threatens Nc2+, forking ...", "Any move of ... uncovers ...", a battery
//                against a square next to the king, doubled rooks, a weak colour complex, the more central king,
//                a rook behind a passed pawn
//   endgames     key squares and the opposition (K+P vs K), the wrong bishop, passed pawns files apart and a bishop
//                aiming at the king with opposite-coloured bishops, Lucena / Philidor / a king cut off
//   plans        locked pawn chains and their breaks, knight routes (outposts, a knight on the rim), bishop and
//                rook routes (a shut-in bishop, a rook behind its own pawn), the named
//                structures (Hedgehog, Maroczy, Benoni, Stonewall, Sicilian hole, Scheveningen, Dragon) and their breaks
//   material     "is a pawn down but has compensation", "is a pawn up, and trading pieces usually helps ..."
//   Random endgames of those kinds are described too (games * 20), half of them with a score.
//
// Build and run (from engine\, after make):
//   make -f Makefile -f tests/explain-tests.mk explain-claims
//   ./test_explain_claims [games]     random games (seeded, default 300); prints the first failures with their FEN
//   ./test_explain_claims -v [games]  also prints how often each kind of claim was checked

#include "../src/explain/explain.hpp"
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/core/position.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/pgn.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <random>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace rs;
using Bitboards::FileABB;
using Bitboards::FileDBB;
using PGN::move_to_san;

std::string sqname(int sq) { return std::string{char('a' + (sq & 7)), char('1' + (sq >> 3))}; }

std::map<std::string, int> g_checked;   // kind of claim -> how often it was checked
std::map<std::string, int> g_failed;    // kind of claim -> how often it was wrong
std::map<std::string, std::vector<std::string>> g_samples;   // a few texts of some kinds, printed with -v
size_t g_sample_cap = std::getenv("RS_SAMPLES") ? size_t(std::atoi(std::getenv("RS_SAMPLES"))) : 4;   // how many of them

int sq_of(const std::string& s) { return (s[0] - 'a') + 8 * (s[1] - '1'); }

PieceType type_of_word(const std::string& w) {
    if (w == "pawn" || w == "pawns") return PAWN;
    if (w == "knight" || w == "knights") return KNIGHT;
    if (w == "bishop" || w == "bishops") return BISHOP;
    if (w == "rook" || w == "rooks") return ROOK;
    if (w == "queen" || w == "queens") return QUEEN;
    if (w == "king") return KING;
    return NO_PIECE_TYPE;
}

Color color_of_word(const std::string& w) { return w == "White" ? WHITE : BLACK; }

bool has_piece(const Position& p, int sq, PieceType pt, int color /* -1 any */) {
    Bitboard b = color < 0 ? p.pieces(pt) : p.pieces(Color(color), pt);
    return (b >> sq) & 1;
}

int owner(const Position& p, int sq) {
    if ((p.pieces(WHITE) >> sq) & 1) return WHITE;
    if ((p.pieces(BLACK) >> sq) & 1) return BLACK;
    return -1;
}

// Passed: no enemy pawn in front of it on its own or a neighbouring file
bool is_passed(const Position& p, int sq, Color c) {
    const int f = sq & 7, r = sq >> 3;
    Bitboard them = p.pieces(~c, PAWN);
    for (int ff = std::max(0, f - 1); ff <= std::min(7, f + 1); ++ff)
        for (int rr = 0; rr < 8; ++rr) {
            const bool ahead = c == WHITE ? rr > r : rr < r;
            if (ahead && ((them >> (rr * 8 + ff)) & 1)) return false;
        }
    return true;
}

// Isolated: no pawn of its own side on a neighbouring file
bool is_isolated(const Position& p, int sq, Color c) {
    const int f = sq & 7;
    Bitboard us = p.pieces(c, PAWN);
    for (int ff : {f - 1, f + 1})
        if (ff >= 0 && ff <= 7 && (us & (FileABB << ff))) return false;
    return true;
}

int count(const Position& p, Color c, PieceType pt) { return std::popcount(p.pieces(c, pt)); }

// "a bishop, a knight and 2 pawns" -> count per piece type; false if a part is not understood
bool parse_list(std::string s, int out[7]) {
    for (int i = 0; i < 7; ++i) out[i] = 0;
    s = std::regex_replace(s, std::regex(" and "), ", ");
    std::regex item(R"(^\s*(a|an|\d+)\s+(pawns?|knights?|bishops?|rooks?|queens?)\s*$)");
    size_t a = 0;
    bool any = false;
    while (a <= s.size()) {
        size_t b = s.find(',', a);
        std::string part = s.substr(a, b == std::string::npos ? std::string::npos : b - a);
        if (part.find_first_not_of(' ') != std::string::npos) {
            std::smatch m;
            if (!std::regex_match(part, m, item)) return false;
            const int n = (m[1] == "a" || m[1] == "an") ? 1 : std::atoi(m[1].str().c_str());
            out[type_of_word(m[2])] += n;
            any = true;
        }
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return any;
}

std::vector<std::string> split_sentences(const std::string& t) {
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
    if (cur.find_first_not_of(' ') != std::string::npos) out.push_back(cur);
    return out;
}

std::vector<int> squares_in(const std::string& s) {
    std::vector<int> v;
    static const std::regex sq(R"(\b([a-h][1-8])\b)");
    for (auto it = std::sregex_iterator(s.begin(), s.end(), sq); it != std::sregex_iterator(); ++it) v.push_back(sq_of((*it)[1]));
    return v;
}

// Is the piece on `mid` between `a` and `b` on one line, with nothing else between?
bool between_alone(const Position& p, int a, int mid, int b) {
    if (!Bitboards::aligned(Square(a), Square(b), Square(mid))) return false;
    const int fa = a & 7, ra = a >> 3, fb = b & 7, rb = b >> 3;
    const int df = (fb > fa) - (fb < fa), dr = (rb > ra) - (rb < ra);
    if (df && dr && std::abs(fb - fa) != std::abs(rb - ra)) return false;
    if (!df && !dr) return false;
    bool seen = false;
    for (int f = fa + df, r = ra + dr; f != fb || r != rb; f += df, r += dr) {
        const int s = r * 8 + f;
        if (s == mid) { seen = true; continue; }
        if ((p.pieces() >> s) & 1) return false;
    }
    return seen;
}

bool attacked_by(const Position& p, int sq, Color by) { return (p.attackers_to(Square(sq)) & p.pieces(by)) != 0; }


// The legal moves of `c` in SAN, without + and #. If it is not c's turn, the other side passes first.
std::vector<std::string> sans_for(const Position& p, Color c) {
    std::string fen = p.to_fen();
    if (p.side_to_move() != c) {
        // change the side to move in "w KQkq e3 0 1" and remove the en passant square
        std::vector<std::string> f;
        size_t a = 0;
        while (a <= fen.size()) { size_t b = fen.find(' ', a); f.push_back(fen.substr(a, b - a)); if (b == std::string::npos) break; a = b + 1; }
        if (f.size() < 4) return {};
        f[1] = c == WHITE ? "w" : "b";
        f[3] = "-";
        fen.clear();
        for (size_t i = 0; i < f.size(); ++i) fen += (i ? " " : "") + f[i];
    }
    Position q;
    if (!q.set_fen(fen)) return {};
    if (q.side_to_move() == p.side_to_move() && p.side_to_move() != c) return {};
    // after the pass, the side that is not to move must not be in check
    if (q.attackers_to(q.king_square(~c)) & q.pieces(c)) return {};
    MoveList ml;
    MoveGen::generate_legal(q, ml);
    std::vector<std::string> out;
    for (int i = 0; i < int(ml.size()); ++i) {
        std::string s = move_to_san(q, ml[i]);
        while (!s.empty() && (s.back() == '+' || s.back() == '#')) s.pop_back();
        out.push_back(s);
    }
    return out;
}

bool contains(const std::vector<std::string>& v, std::string x) {
    while (!x.empty() && (x.back() == '+' || x.back() == '#')) x.pop_back();
    for (auto& y : v) if (y == x) return true;
    return false;
}

// ---- the checks ------------------------------------------------------------------------------------------------

// Pieces named with a square. `alt` is the other position of a move text, or nullptr.
void check_pieces(const Position& p, const Position* alt, const std::string& t, std::vector<std::string>& err) {
    static const std::regex owned(R"(\b(White|Black)'s (pawn|knight|bishop|rook|queen|king) on ([a-h][1-8])\b)");
    static const std::regex any(R"(\b[Tt]he (pawn|knight|bishop|rook|queen|king) on ([a-h][1-8])\b)");
    for (auto it = std::sregex_iterator(t.begin(), t.end(), owned); it != std::sregex_iterator(); ++it) {
        const auto& m = *it;
        const int sq = sq_of(m[3]);
        const PieceType pt = type_of_word(m[2]);
        const Color c = color_of_word(m[1]);
        ++g_checked["piece (owned)"];
        if (!has_piece(p, sq, pt, c) && !(alt && has_piece(*alt, sq, pt, c))) err.push_back("no " + m.str());
    }
    for (auto it = std::sregex_iterator(t.begin(), t.end(), any); it != std::sregex_iterator(); ++it) {
        const auto& m = *it;
        const int sq = sq_of(m[2]);
        const PieceType pt = type_of_word(m[1]);
        ++g_checked["piece"];
        if (!has_piece(p, sq, pt, -1) && !(alt && has_piece(*alt, sq, pt, -1))) err.push_back("no " + m.str());
    }
}


// ---- helpers for the claims about piece roles

// The FEN of `p` without the piece on `remove` (-1: keep all) and with `side` to move, no castling, no en passant
std::string fen_edit(const Position& p, int remove, Color side) {
    std::string b;
    for (int r = 7; r >= 0; --r) {
        int e = 0;
        for (int f = 0; f < 8; ++f) {
            const int sq = r * 8 + f;
            const Piece pc = sq == remove ? NO_PIECE : p.piece_on(Square(sq));
            if (pc == NO_PIECE) { ++e; continue; }
            if (e) b += char('0' + e);
            e = 0;
            const char* letters = " PNBRQK";
            char ch = letters[type_of(pc)];
            if (color_of(pc) == BLACK) ch = char(ch - 'A' + 'a');
            b += ch;
        }
        if (e) b += char('0' + e);
        if (r) b += '/';
    }
    return b + (side == WHITE ? " w - - 0 1" : " b - - 0 1");
}

std::string no_marks(std::string s) {
    while (!s.empty() && (s.back() == '+' || s.back() == '#')) s.pop_back();
    return s;
}

// The legal move with this SAN in `q`, ignoring marks, or Move()
Move find_san(const Position& q, const std::string& san) {
    MoveList ml;
    MoveGen::generate_legal(q, ml);
    for (int i = 0; i < int(ml.size()); ++i) if (no_marks(move_to_san(q, ml[i])) == no_marks(san)) return ml[i];
    return Move();
}

bool mates(const std::string& fen, const std::string& san) {
    Position q;
    if (!q.set_fen(fen)) return false;
    if (q.attackers_to(q.king_square(~q.side_to_move())) & q.pieces(q.side_to_move())) return false;
    const Move m = find_san(q, san);
    if (!m.is_ok()) return false;
    StateInfo st;
    q.do_move(m, st);
    MoveList ml;
    MoveGen::generate_legal(q, ml);
    return q.in_check() && ml.size() == 0;
}

// Does a slider of type `pt` move along the line from a to b (diagonals for bishops, files and ranks for rooks)?
bool slides(PieceType pt, int a, int b) {
    const int df = std::abs((a & 7) - (b & 7)), dr = std::abs((a >> 3) - (b >> 3));
    const bool diag = df == dr && df > 0, straight = (df == 0) != (dr == 0);
    return pt == QUEEN ? (diag || straight) : pt == BISHOP ? diag : pt == ROOK ? straight : false;
}

// Squares attacked by the piece on `sq`
Bitboard attacks_from(const Position& p, int sq) {
    const Piece pc = p.piece_on(Square(sq));
    if (pc == NO_PIECE) return 0;
    Bitboard out = 0;
    for (int t = 0; t < 64; ++t) if ((p.attackers_to(Square(t)) >> sq) & 1) out |= Bitboard(1) << t;
    return out;
}

int centre_dist(int sq) {
    const int f = sq & 7, r = sq >> 3;
    return std::max(f < 4 ? 3 - f : f - 4, r < 4 ? 3 - r : r - 4);
}

bool dark_sq(int sq) { return (((sq & 7) + (sq >> 3)) & 1) == 0; }

void check_roles(const Position& p, const std::string& s, std::vector<std::string>& err) {
    std::smatch m;
    // "The knight on f6 is the only piece stopping Qxh7 mate": without that piece one side mates with this move, with
    // it the move does not mate, and the piece attacks the mating square
    static const std::regex guard(R"([Tt]he (\w+) on ([a-h][1-8]) is the only piece stopping (\S+) mate)");
    if (std::regex_search(s, m, guard)) {
        ++g_checked["mate guard"];
        const int g = sq_of(m[2]);
        const int c = owner(p, g);
        bool ok = false;
        if (c >= 0) {
            const Color att = ~Color(c);
            ok = mates(fen_edit(p, g, att), m[3]) && !mates(fen_edit(p, -1, att), m[3]);
            Position q;
            if (ok && q.set_fen(fen_edit(p, -1, att))) {
                const Move mv = find_san(q, m[3]);
                ok = mv.is_ok() && ((attacks_from(p, g) >> int(mv.to_sq())) & 1);
            }
        }
        if (!ok) err.push_back("not the only guard of a mate: [" + s + "]");
    }
    // "The knight on d5 is defended only by the bishop on c6, which is pinned to the king"
    static const std::regex fg(R"([Tt]he (\w+) on ([a-h][1-8]) is defended only by the (\w+) on ([a-h][1-8]), which is pinned to the king)");
    if (std::regex_search(s, m, fg)) {
        ++g_checked["pinned guard"];
        const int x = sq_of(m[2]), g = sq_of(m[4]);
        const int c = owner(p, x);
        bool ok = c >= 0 && owner(p, g) == c && attacked_by(p, x, ~Color(c)) &&
                  (p.attackers_to(Square(x)) & p.pieces(Color(c))) == (Bitboard(1) << g);
        bool pinned = false;
        if (ok) {
            const int k = p.king_square(Color(c));
            for (Bitboard b = p.pieces(~Color(c)); b; b &= b - 1) {
                const int sl = std::countr_zero(b);
                if (slides(type_of(p.piece_on(Square(sl))), sl, k) && between_alone(p, k, g, sl)) pinned = true;
            }
        }
        if (!ok || !pinned) err.push_back("not a pinned only guard: [" + s + "]");
    }
    // "Black threatens Nc2+, forking the king on e1 and the rook on a1"
    static const std::regex fork(R"(^(White|Black) threatens (\S+), forking the (\w+) on ([a-h][1-8]) and the (\w+) on ([a-h][1-8]))");
    if (std::regex_search(s, m, fork)) {
        ++g_checked["fork threat"];
        const Color c = color_of_word(m[1]);
        Position q;
        bool ok = q.set_fen(fen_edit(p, -1, c));
        Move mv;
        if (ok) { mv = find_san(q, m[2]); ok = mv.is_ok(); }
        if (ok) {
            StateInfo st;
            q.do_move(mv, st);
            for (int i : {4, 6}) {
                const int t = sq_of(m[i]);
                ok = ok && owner(q, t) == ~c && type_of(q.piece_on(Square(t))) == type_of_word(m[i - 1]) &&
                     ((attacks_from(q, int(mv.to_sq())) >> t) & 1);
            }
        }
        if (!ok) err.push_back("no such fork: [" + s + "]");
    }
    // "Any move of the knight on e5 uncovers the bishop on b2 against the king on g7"
    static const std::regex disc(R"(Any move of the (\w+) on ([a-h][1-8]) uncovers the (\w+) on ([a-h][1-8]) against the (king|queen) on ([a-h][1-8]))");
    if (std::regex_search(s, m, disc)) {
        ++g_checked["discovery"];
        const int mid = sq_of(m[2]), sl = sq_of(m[4]), t = sq_of(m[6]);
        const int c = owner(p, sl);
        const bool ok = c >= 0 && owner(p, mid) == c && owner(p, t) == ~Color(c) && slides(type_of(p.piece_on(Square(sl))), sl, t) &&
                        between_alone(p, t, mid, sl) && type_of(p.piece_on(Square(t))) == type_of_word(m[5]);
        if (!ok) err.push_back("no such discovery: [" + s + "]");
    }
    // "White's bishop on c2 and queen on d3 line up against h7, next to Black's king"
    static const std::regex bat(R"((White|Black)'s (\w+) on ([a-h][1-8]) and (\w+) on ([a-h][1-8]) line up against ([a-h][1-8]), next to (White|Black)'s king)");
    if (std::regex_search(s, m, bat)) {
        ++g_checked["battery"];
        const Color c = color_of_word(m[1]);
        const int r = sq_of(m[3]), f = sq_of(m[5]), t = sq_of(m[6]);
        const Color k = color_of_word(m[7]);
        bool ok = k == ~c && has_piece(p, r, type_of_word(m[2]), c) && has_piece(p, f, type_of_word(m[4]), c) &&
                  slides(type_of(p.piece_on(Square(r))), r, t) && slides(type_of(p.piece_on(Square(f))), f, t) &&
                  ((attacks_from(p, f) >> t) & 1) &&
                  Bitboards::distance(Square(t), p.king_square(k)) == 1 && Bitboards::aligned(Square(r), Square(f), Square(t));
        // the front piece stands between the rear piece and the target, with nothing between the two
        ok = ok && (Bitboards::between_bb(Square(r), Square(t)) & (Bitboard(1) << f)) && !(Bitboards::between_bb(Square(r), Square(f)) & p.pieces());
        if (!ok) err.push_back("no such battery: [" + s + "]");
    }
    // "White's rooks are doubled on the open d-file"
    static const std::regex dbl(R"((White|Black)'s rooks are doubled on the (open|half-open) ([a-h])-file)");
    if (std::regex_search(s, m, dbl)) {
        ++g_checked["doubled rooks"];
        const Color c = color_of_word(m[1]);
        const int f = m[3].str()[0] - 'a';
        const Bitboard file = FileABB << f;
        const Bitboard r = p.pieces(c, ROOK) & file;
        bool ok = std::popcount(r) >= 2 && !(p.pieces(c, PAWN) & file) && ((m[2] == "open") == !(p.pieces(~c, PAWN) & file));
        if (ok) {
            bool pair = false;
            for (Bitboard a = r; a; a &= a - 1)
                for (Bitboard b = a & (a - 1); b; b &= b - 1)
                    pair |= !(Bitboards::between_bb(Square(std::countr_zero(a)), Square(std::countr_zero(b))) & p.pieces());
            ok = pair;
        }
        if (!ok) err.push_back("rooks not doubled: [" + s + "]");
    }
    // "No black pawn covers the dark squares f6, g7 and h6 in front of Black's king, and Black has no dark-squared bishop"
    static const std::regex weak(R"(No (white|black) pawn covers the (dark|light) squares (.+?) in front of (White|Black)'s king, and (White|Black) has no (dark|light)-squared bishop)");
    if (std::regex_search(s, m, weak)) {
        ++g_checked["weak colour"];
        const Color c = color_of_word(m[4]);
        const bool dark = m[2] == "dark";
        bool ok = (m[1] == "white") == (c == WHITE) && color_of_word(m[5]) == c && m[2] == m[6];
        for (Bitboard b = p.pieces(c, BISHOP); b; b &= b - 1) if (dark_sq(std::countr_zero(b)) == dark) ok = false;
        const int k = p.king_square(c);
        const std::string list = m[3];
        int n = 0;
        static const std::regex sqre(R"([a-h][1-8])");
        for (auto it = std::sregex_iterator(list.begin(), list.end(), sqre); it != std::sregex_iterator(); ++it) {
            const int x = sq_of(it->str());
            ++n;
            const int ahead = c == WHITE ? (x >> 3) - (k >> 3) : (k >> 3) - (x >> 3);
            ok = ok && dark_sq(x) == dark && ahead >= 1 && ahead <= 2 && std::abs((x & 7) - (k & 7)) <= 1 && !has_piece(p, x, PAWN, c);
            for (Bitboard b = p.pieces(c, PAWN); b; b &= b - 1) {
                const int ps = std::countr_zero(b);
                const int fwd = c == WHITE ? 1 : -1;
                if ((x >> 3) == (ps >> 3) + fwd && std::abs((x & 7) - (ps & 7)) == 1) ok = false;
            }
        }
        if (!ok || n < 2) err.push_back("not a weak colour complex: [" + s + "]");
    }
    // "Black's king on e5 is much closer to the centre than White's king on g1"
    static const std::regex act(R"((White|Black)'s king on ([a-h][1-8]) is much closer to the centre than (White|Black)'s king on ([a-h][1-8]))");
    if (std::regex_search(s, m, act)) {
        ++g_checked["active king"];
        if (centre_dist(sq_of(m[2])) + 2 > centre_dist(sq_of(m[4])) || m[1] == m[3]) err.push_back("king not more central: [" + s + "]");
    }
    // "... the rooks belong behind the passed pawn on a5, and White's rook on a1 is already there"
    static const std::regex there(R"(behind the passed pawn on ([a-h][1-8]), and (White|Black)'s rook on ([a-h][1-8]) is already there)");
    if (std::regex_search(s, m, there)) {
        ++g_checked["rook behind passer"];
        const int pw = sq_of(m[1]), r = sq_of(m[3]);
        const Color c = color_of_word(m[2]);
        const bool ok = has_piece(p, pw, PAWN, c) && has_piece(p, r, ROOK, c) && (r & 7) == (pw & 7) &&
                        (c == WHITE ? (r >> 3) < (pw >> 3) : (r >> 3) > (pw >> 3)) && !(Bitboards::between_bb(Square(r), Square(pw)) & p.pieces());
        if (!ok) err.push_back("rook not behind the passed pawn: [" + s + "]");
    }
    // "White's rook on a1 stands behind its passed pawn on a5" / "Black's rook on a1 attacks White's passed pawn on a5 from behind"
    static const std::regex behind(R"((White|Black)'s rook on ([a-h][1-8]) (?:stands behind its|attacks (White|Black)'s) passed pawn on ([a-h][1-8]))");
    if (std::regex_search(s, m, behind)) {
        ++g_checked["rook behind passer"];
        const int r = sq_of(m[2]), pw = sq_of(m[4]);
        const int pc = owner(p, pw);
        bool ok = pc >= 0 && has_piece(p, pw, PAWN, pc) && (r & 7) == (pw & 7) &&
                  (pc == WHITE ? (r >> 3) < (pw >> 3) : (r >> 3) > (pw >> 3)) &&
                  !(Bitboards::between_bb(Square(r), Square(pw)) & p.pieces()) && is_passed(p, pw, Color(pc));
        if (m[3].matched) ok = ok && color_of_word(m[3]) == Color(pc) && color_of_word(m[1]) != Color(pc);
        else ok = ok && color_of_word(m[1]) == Color(pc);
        if (!ok) err.push_back("rook not behind the passed pawn: [" + s + "]");
    }
}

// ---- endgame knowledge and compensation

int fdist(int a, int b) { return std::abs((a & 7) - (b & 7)); }
int rdist(int a, int b) { return std::abs((a >> 3) - (b >> 3)); }
int kdist(int a, int b) { return std::max(fdist(a, b), rdist(a, b)); }
int rel_rank(Color c, int sq) { return c == WHITE ? (sq >> 3) : 7 - (sq >> 3); }   // 0 = the side's own first rank
int sq_at(int file, int rel, Color c) { return file + 8 * (c == WHITE ? rel : 7 - rel); }
int count_all(const Position& p) { return std::popcount(p.pieces()); }

// the key squares of a pawn of colour c on `sq`, as a sorted list of names
std::vector<std::string> key_set(Color c, int sq) {
    std::vector<int> k;
    const int f = sq & 7, r = rel_rank(c, sq);
    if (f == 0 || f == 7) { k = {sq_at(f == 0 ? 1 : 6, 6, c), sq_at(f == 0 ? 1 : 6, 7, c)}; }
    else if (r >= 1 && r <= 3) { for (int x = f - 1; x <= f + 1; ++x) k.push_back(sq_at(x, r + 2, c)); }
    else if (r == 4 || r == 5) { for (int x = f - 1; x <= f + 1; ++x) { k.push_back(sq_at(x, r + 1, c)); k.push_back(sq_at(x, r + 2, c)); } }
    std::sort(k.begin(), k.end());
    std::vector<std::string> out;
    for (int x : k) out.push_back(sqname(x));
    return out;
}
std::vector<std::string> names_in(const std::string& s) {
    std::vector<int> v = squares_in(s);
    std::sort(v.begin(), v.end());
    std::vector<std::string> out;
    for (int x : v) out.push_back(sqname(x));
    return out;
}
// kings on one line with an odd number of squares between them
bool in_opposition(int a, int b) {
    const int df = fdist(a, b), dr = rdist(a, b);
    if (df == 0 || dr == 0) return (df + dr) % 2 == 0 && df + dr >= 2;
    return df == dr && df % 2 == 0;
}
int value_of(const Position& p, Color c) {
    return std::popcount(p.pieces(c, PAWN)) + 3 * (std::popcount(p.pieces(c, KNIGHT)) + std::popcount(p.pieces(c, BISHOP))) +
           5 * std::popcount(p.pieces(c, ROOK)) + 9 * std::popcount(p.pieces(c, QUEEN));
}
int number_word(const std::string& w) {
    static const char* n[] = {"zero", "one", "two", "three", "four", "five", "six", "seven"};
    for (int i = 0; i < 8; ++i) if (w == n[i]) return i;
    return -1;
}

void check_endgames(const Position& p, const std::string& s, std::vector<std::string>& err) {
    std::smatch m;
    const Bitboard dark = 0xAA55AA55AA55AA55ULL;
    auto is_dark = [&](int sq) { return ((dark >> sq) & 1) != 0; };
    // "White's king on d6 stands on a key square of the pawn on e4 (d6, e6 and f6)"
    static const std::regex key1(R"((White|Black)'s king on ([a-h][1-8]) stands on a key square of the pawn on ([a-h][1-8]) \(([^)]*)\))");
    if (std::regex_search(s, m, key1)) {
        ++g_checked["key square"];
        const Color c = color_of_word(m[1]);
        const int k = sq_of(m[2]), pw = sq_of(m[3]);
        const auto ks = key_set(c, pw);
        bool ok = count_all(p) == 3 && has_piece(p, pw, PAWN, c) && has_piece(p, k, KING, c) && names_in(m[4]) == ks &&
                  std::find(ks.begin(), ks.end(), sqname(k)) != ks.end();
        if (!ok) err.push_back("not on a key square: [" + s + "]");
    }
    // "White's king cannot force its way to the key squares of the pawn on e3 (d5, e5 and f5), and Black has the opposition"
    static const std::regex key2(R"((White|Black)'s king cannot force its way to the key squares of the pawn on ([a-h][1-8]) \(([^)]*)\)(, and (White|Black) has the opposition)?)");
    if (std::regex_search(s, m, key2)) {
        ++g_checked["key squares (draw)"];
        const Color c = color_of_word(m[1]);
        const int pw = sq_of(m[2]);
        const auto ks = key_set(c, pw);
        const int ak = std::countr_zero(p.pieces(c, KING)), dk = std::countr_zero(p.pieces(~c, KING));
        bool ok = count_all(p) == 3 && has_piece(p, pw, PAWN, c) && names_in(m[3]) == ks &&
                  std::find(ks.begin(), ks.end(), sqname(ak)) == ks.end() &&   // a king on a key square would win
                  fdist(dk, pw) <= 1 && rel_rank(c, dk) > rel_rank(c, pw);   // the defending king is in front of the pawn
        if (m[4].matched) ok = ok && color_of_word(m[5]) == ~c && p.side_to_move() == c && in_opposition(ak, dk);
        if (!ok) err.push_back("key squares / opposition: [" + s + "]");
    }
    // "Black's king takes the pawn on e4"
    static const std::regex takes(R"((White|Black)'s king takes the pawn on ([a-h][1-8]))");
    if (std::regex_search(s, m, takes)) {
        ++g_checked["king takes pawn"];
        const Color c = color_of_word(m[1]);
        const int pw = sq_of(m[2]), k = std::countr_zero(p.pieces(c, KING));
        const bool ok = has_piece(p, pw, PAWN, ~c) && kdist(k, pw) == 1 && p.side_to_move() == c && !attacked_by(p, pw, ~c);
        if (!ok) err.push_back("king cannot take the pawn: [" + s + "]");
    }
    // the wrong bishop: "White's bishop cannot control h8, where the h-pawn promotes, and Black's king holds that corner"
    static const std::regex wb(R"((White|Black)'s bishop cannot control ([a-h][1-8]), where the ([a-h])-pawn promotes, and (White|Black)'s king holds that corner)");
    static const std::regex wb2(R"((White|Black)'s bishop does not control ([a-h][1-8]), the ([a-h])-pawn only wins if (White|Black)'s king is kept out of the ([a-h][1-8]) corner)");
    for (const std::regex* r : {&wb, &wb2})
        if (std::regex_search(s, m, *r)) {
            ++g_checked["wrong bishop"];
            const Color c = color_of_word(m[1]);
            const int q = sq_of(m[2]);
            const int f = m[3].str()[0] - 'a';
            const Bitboard pw = p.pieces(c, PAWN), b = p.pieces(c, BISHOP);
            bool ok = std::popcount(b) == 1 && is_dark(std::countr_zero(b)) != is_dark(q) && pw && !(pw & ~(FileABB << f)) &&
                      (f == 0 || f == 7) && q == sq_at(f, 7, c) && std::popcount(p.pieces(~c)) == 1 && color_of_word(m[4]) == ~c &&
                      !p.pieces(c, KNIGHT) && !p.pieces(c, ROOK) && !p.pieces(c, QUEEN);
            const int dk = std::countr_zero(p.pieces(~c, KING));
            if (r == &wb) ok = ok && kdist(dk, q) <= 1;
            else ok = ok && kdist(dk, q) > 1 && m[5] == m[2];
            if (!ok) err.push_back("no wrong bishop: [" + s + "]");
        }
    // bishops of opposite colours: "White's passed pawns on c5 and g5 are four files apart"
    static const std::regex far(R"((White|Black)'s passed pawns on ([a-h][1-8]) and ([a-h][1-8]) are (\w+) files apart)");
    if (std::regex_search(s, m, far)) {
        ++g_checked["passed pawns apart"];
        const Color c = color_of_word(m[1]);
        const int a = sq_of(m[2]), b = sq_of(m[3]);
        const Bitboard wbb = p.pieces(WHITE, BISHOP), bbb = p.pieces(BLACK, BISHOP);
        const bool ok = has_piece(p, a, PAWN, c) && has_piece(p, b, PAWN, c) && is_passed(p, a, c) && is_passed(p, b, c) &&
                        fdist(a, b) == number_word(m[4]) && std::popcount(wbb) == 1 && std::popcount(bbb) == 1 &&
                        is_dark(std::countr_zero(wbb)) != is_dark(std::countr_zero(bbb));
        if (!ok) err.push_back("passed pawns apart: [" + s + "]");
    }
    // "White's bishop on c4 aims at the squares around the black king on g8" (with rooks or queens on the board)
    static const std::regex aim(R"((White|Black)'s bishop on ([a-h][1-8]) aims at the squares around the (white|black) king on ([a-h][1-8]))");
    if (std::regex_search(s, m, aim)) {
        ++g_checked["bishop aims at the king"];
        const Color c = color_of_word(m[1]);
        const int b = sq_of(m[2]), k = sq_of(m[4]);
        bool hits = false;
        const Bitboard a = attacks_from(p, b);
        for (int x = 0; x < 64; ++x) if (((a >> x) & 1) && kdist(x, k) <= 1) hits = true;
        const Bitboard wbb = p.pieces(WHITE, BISHOP), bbb = p.pieces(BLACK, BISHOP);
        const bool ok = has_piece(p, b, BISHOP, c) && has_piece(p, k, KING, ~c) && hits && (m[3] == "white") == (c == BLACK) &&
                        std::popcount(wbb) == 1 && std::popcount(bbb) == 1 && is_dark(std::countr_zero(wbb)) != is_dark(std::countr_zero(bbb)) &&
                        (p.pieces(ROOK) | p.pieces(QUEEN));
        if (!ok) err.push_back("bishop does not aim at the king: [" + s + "]");
    }
    // rook endings with one pawn
    static const std::regex lucena(R"(This is the Lucena position: the rook on ([a-h][1-8]) cuts (White|Black)'s king off from the pawn)");
    if (std::regex_search(s, m, lucena)) {
        ++g_checked["Lucena"];
        const Color d = color_of_word(m[2]), a = ~d;
        const int r = sq_of(m[1]);
        bool ok = std::popcount(p.pieces(PAWN)) == 1 && std::popcount(p.pieces(a, PAWN)) == 1 && has_piece(p, r, ROOK, a);
        if (ok) {
            const int pw = std::countr_zero(p.pieces(a, PAWN)), ak = std::countr_zero(p.pieces(a, KING)), dk = std::countr_zero(p.pieces(d, KING));
            const int pf = pw & 7, rf = r & 7, kf = dk & 7;
            ok = rel_rank(a, pw) == 6 && pf != 0 && pf != 7 && ak == sq_at(pf, 7, a) && ((pf < rf && rf < kf) || (kf < rf && rf < pf));
        }
        if (!ok) err.push_back("not a Lucena position: [" + s + "]");
    }
    static const std::regex philidor(R"((White|Black) has the Philidor defence: the rook on ([a-h][1-8]) keeps (White|Black)'s king back)");
    if (std::regex_search(s, m, philidor)) {
        ++g_checked["Philidor"];
        const Color d = color_of_word(m[1]), a = ~d;
        const int r = sq_of(m[2]);
        bool ok = std::popcount(p.pieces(PAWN)) == 1 && std::popcount(p.pieces(a, PAWN)) == 1 && has_piece(p, r, ROOK, d) && color_of_word(m[3]) == a;
        if (ok) {
            const int pw = std::countr_zero(p.pieces(a, PAWN)), ak = std::countr_zero(p.pieces(a, KING)), dk = std::countr_zero(p.pieces(d, KING));
            ok = rel_rank(a, pw) <= 4 && rel_rank(a, ak) <= 4 && rel_rank(a, r) == 5 && fdist(dk, pw) <= 1 && rel_rank(a, dk) >= 6;
        }
        if (!ok) err.push_back("not a Philidor setup: [" + s + "]");
    }
    static const std::regex five(R"(rule of five (White|Black) wins: the pawn's rank \((\d)\) plus the files the king is cut off by \((\d)\))", std::regex::icase);
    if (std::regex_search(s, m, five)) {
        ++g_checked["rule of five"];
        const Color a = color_of_word(m[1]), d = ~a;
        bool ok = std::popcount(p.pieces(PAWN)) == 1 && std::popcount(p.pieces(a, PAWN)) == 1 && p.side_to_move() == a;
        if (ok) {
            const int pw = std::countr_zero(p.pieces(a, PAWN)), r = std::countr_zero(p.pieces(a, ROOK)), dk = std::countr_zero(p.pieces(d, KING));
            const int rank = std::stoi(m[2]), files = std::stoi(m[3]);
            ok = rel_rank(a, pw) + 1 == rank && fdist(r, pw) == files && fdist(dk, pw) > files && fdist(dk, r) < fdist(dk, pw) && rank + files > 5;
        }
        if (!ok) err.push_back("the rule of five does not fit: [" + s + "]");
    }
    static const std::regex shortside(R"((White|Black) has the short-side defence: the king on ([a-h][1-8]) stands on the short side of the pawn and the rook on ([a-h][1-8]))");
    if (std::regex_search(s, m, shortside)) {
        ++g_checked["short-side defence"];
        const Color d = color_of_word(m[1]), a = ~d;
        const int k = sq_of(m[2]), r = sq_of(m[3]);
        bool ok = std::popcount(p.pieces(PAWN)) == 1 && std::popcount(p.pieces(a, PAWN)) == 1 && has_piece(p, k, KING, int(d)) && has_piece(p, r, ROOK, int(d));
        if (ok) {
            const int pf = std::countr_zero(p.pieces(a, PAWN)) & 7, kf = k & 7, rf = r & 7;
            ok = pf <= 3 ? kf < pf && rf > pf : kf > pf && rf < pf;
        }
        if (!ok) err.push_back("not a short-side defence: [" + s + "]");
    }
    static const std::regex cut(R"((White|Black)'s rook on ([a-h][1-8]) cuts (White|Black)'s king off from the pawn on ([a-h][1-8]) along the ([a-h])-file)");
    if (std::regex_search(s, m, cut)) {
        ++g_checked["king cut off"];
        const Color a = color_of_word(m[1]), d = color_of_word(m[3]);
        const int r = sq_of(m[2]), pw = sq_of(m[4]);
        const int dk = std::countr_zero(p.pieces(d, KING));
        const int pf = pw & 7, rf = r & 7, kf = dk & 7;
        const bool ok = a != d && has_piece(p, r, ROOK, a) && has_piece(p, pw, PAWN, a) && m[5].str()[0] - 'a' == rf &&
                        ((pf < rf && rf < kf) || (kf < rf && rf < pf)) && std::popcount(p.pieces() & (FileABB << rf)) == 1;
        if (!ok) err.push_back("king not cut off: [" + s + "]");
    }
    // Knight routes: "bring a knight to the outpost on d5 (Nc3-e2-f4-d5)" / "improve the knight on a6, which has only
    // 2 safe squares (Na6-b8-c6)". Every step is a knight move to an empty square that no enemy pawn attacks. An
    // outpost is supported by an own pawn and can never be attacked by an enemy pawn. The knight on the rim has the
    // stated number of safe squares.
    static const std::regex route(R"((outpost on ([a-h][1-8])|improve the knight on ([a-h][1-8]), which has (?:only (\d) safe squares?|no safe square)) \(N([a-h][1-8])((?:-[a-h][1-8])+)\))");
    for (auto it = std::sregex_iterator(s.begin(), s.end(), route); it != std::sregex_iterator(); ++it) {
        const auto& r = *it;
        ++g_checked["knight route"];
        const int from = sq_of(r[5]);
        const int c = owner(p, from);
        bool ok = c >= 0 && has_piece(p, from, KNIGHT, c);
        Bitboard pawn_hits = 0;
        if (ok)
            for (Bitboard b = p.pieces(~Color(c), PAWN); b; b &= b - 1) {
                // the direction from which enemy pawns attack
                const int x = std::countr_zero(b), dir = c == WHITE ? -1 : 1;
                for (int df : {-1, 1}) { const int f = (x & 7) + df, rr = (x >> 3) + dir; if (f >= 0 && f < 8 && rr >= 0 && rr < 8) pawn_hits |= Bitboard(1) << (rr * 8 + f); }
            }
        auto safe = [&](int sq) { return !((pawn_hits >> sq) & 1) && owner(p, sq) != c; };
        int prev = from;
        for (int sq : squares_in(r[6])) {
            const int df = fdist(prev, sq), dr = rdist(prev, sq);
            ok = ok && ((df == 1 && dr == 2) || (df == 2 && dr == 1)) && owner(p, sq) < 0 && !((pawn_hits >> sq) & 1);
            prev = sq;
        }
        if (ok && r[2].matched) {   // the outpost is the last square of the route
            const int o = sq_of(r[2]);
            bool support = false, attackable = false;
            for (Bitboard b = p.pieces(Color(c), PAWN); b; b &= b - 1) { const int x = std::countr_zero(b); if (fdist(x, o) == 1 && (c == WHITE ? (o >> 3) - (x >> 3) == 1 : (x >> 3) - (o >> 3) == 1)) support = true; }
            for (Bitboard b = p.pieces(~Color(c), PAWN); b; b &= b - 1) { const int x = std::countr_zero(b); if (fdist(x, o) == 1 && (c == WHITE ? (x >> 3) > (o >> 3) : (x >> 3) < (o >> 3))) attackable = true; }
            ok = prev == o && support && !attackable;
        }
        if (ok && r[3].matched) {   // the knight on the rim and its safe squares
            const int k = sq_of(r[3]);
            int n = 0;
            for (int x = 0; x < 64; ++x) { const int df = fdist(k, x), dr = rdist(k, x); if (((df == 1 && dr == 2) || (df == 2 && dr == 1)) && safe(x)) ++n; }
            ok = k == from && n == (r[4].matched ? std::atoi(r[4].str().c_str()) : 0) && ((k & 7) == 0 || (k & 7) == 7 || rel_rank(Color(c), k) == 7);
        }
        if (!ok) err.push_back("bad knight route: [" + s + "]");
        if (r[3].matched && g_samples["knight route"].size() < g_sample_cap) g_samples["knight route"].push_back(p.to_fen() + "  |  " + r.str());
    }
    // Bishop and rook routes: "improve the bishop on e2, which has only 2 safe squares (Be2-d1-b3)" / "bring the rook
    // on a1 to the open d-file (Ra1-d1)". Every step is a bishop or rook move to an empty square that no enemy pawn
    // attacks, with nothing in between (the piece's own starting square counts as empty). The bishop has the stated
    // number of safe squares (no own piece, not attacked by an enemy pawn) and at least three more at the end. The
    // rook starts behind an own pawn on its file and ends on a file that is open (no pawns) or half-open for it (only
    // enemy pawns).
    static const std::regex sroute(R"((?:improve the bishop on ([a-h][1-8]), which has (?:only (\d) safe squares?|no safe square)|bring the rook on ([a-h][1-8]) to the (open|half-open) ([a-h])-file) \(([BR])([a-h][1-8])((?:-[a-h][1-8])+)\))");
    for (auto it = std::sregex_iterator(s.begin(), s.end(), sroute); it != std::sregex_iterator(); ++it) {
        const auto& r = *it;
        const bool bishop = r[1].matched;
        ++g_checked[bishop ? "bishop route" : "rook route"];
        const int from = sq_of(r[7]);
        const int c = owner(p, from);
        const PieceType pt = bishop ? BISHOP : ROOK;
        bool ok = c >= 0 && has_piece(p, from, pt, c) && (r[6] == "B") == bishop && from == sq_of(bishop ? r[1] : r[3]);
        Bitboard pawn_hits = 0;
        if (ok)
            for (Bitboard b = p.pieces(~Color(c), PAWN); b; b &= b - 1) {
                const int x = std::countr_zero(b), dir = c == WHITE ? -1 : 1;
                for (int df : {-1, 1}) { const int f = (x & 7) + df, rr = (x >> 3) + dir; if (f >= 0 && f < 8 && rr >= 0 && rr < 8) pawn_hits |= Bitboard(1) << (rr * 8 + f); }
            }
        // the squares between a and b on a line are empty; `from` counts as empty
        auto clear = [&](int a, int b) {
            const int df = (b & 7) - (a & 7), dr = (b >> 3) - (a >> 3);
            const int sf = (df > 0) - (df < 0), sr = (dr > 0) - (dr < 0);
            for (int f = (a & 7) + sf, rr = (a >> 3) + sr; f != (b & 7) || rr != (b >> 3); f += sf, rr += sr) {
                const int x = rr * 8 + f;
                if (x != from && owner(p, x) >= 0) return false;
            }
            return true;
        };
        auto step_ok = [&](int a, int b) {
            const int df = fdist(a, b), dr = rdist(a, b);
            const bool shape = bishop ? (df == dr && df > 0) : ((df == 0) != (dr == 0));
            return shape && clear(a, b);
        };
        // the safe squares of a bishop on `at` after it has left `from`
        auto bishop_safe = [&](int at) {
            int n = 0;
            for (int x = 0; x < 64; ++x) {
                if (x == at || fdist(at, x) != rdist(at, x)) continue;
                const int df = (x & 7) - (at & 7), dr = (x >> 3) - (at >> 3);
                bool blocked = false;
                for (int k = 1; k < std::abs(df); ++k) { const int y = at + (df > 0 ? k : -k) + 8 * (dr > 0 ? k : -k); if (y != from && owner(p, y) >= 0) blocked = true; }
                if (blocked || (x != from && owner(p, x) == c) || ((pawn_hits >> x) & 1)) continue;
                ++n;
            }
            return n;
        };
        int prev = from;
        for (int x : squares_in(r[8])) {
            ok = ok && step_ok(prev, x) && owner(p, x) < 0 && !((pawn_hits >> x) & 1);
            prev = x;
        }
        if (ok && bishop) {
            const int n = r[2].matched ? std::atoi(r[2].str().c_str()) : 0;
            ok = bishop_safe(from) == n && bishop_safe(prev) >= n + 3;
        }
        if (ok && !bishop) {
            const int f = r[5].str()[0] - 'a';
            const Bitboard fb = FileABB << f;
            bool closed = false;
            for (int x = from + (c == WHITE ? 8 : -8); x >= 0 && x < 64; x += (c == WHITE ? 8 : -8)) if (has_piece(p, x, PAWN, c)) closed = true;
            const bool open = !(p.pieces(PAWN) & fb), half = !(p.pieces(Color(c), PAWN) & fb) && (p.pieces(~Color(c), PAWN) & fb);
            ok = closed && (prev & 7) == f && (r[4] == "open" ? open : half);
        }
        if (!ok) err.push_back(std::string(bishop ? "bad bishop route" : "bad rook route") + ": [" + s + "]");
        if (g_samples[bishop ? "bishop route" : "rook route"].size() < g_sample_cap) g_samples[bishop ? "bishop route" : "rook route"].push_back(p.to_fen() + "  |  " + r.str());
    }
    // locked pawn chains: "White's d4-e5 against Black's e6-d5; ..., White with f5 against e6, Black with ...c5 against d4"
    static const std::regex chain(R"((White|Black)'s ([a-h][1-8])-([a-h][1-8]) against (White|Black)'s ([a-h][1-8])-([a-h][1-8]))");
    if (std::regex_search(s, m, chain)) {
        ++g_checked["pawn chain"];
        const Color a = color_of_word(m[1]), b = color_of_word(m[4]);
        const int base = sq_of(m[2]), head = sq_of(m[3]), bh = sq_of(m[5]), bb = sq_of(m[6]);
        const int fwd = a == WHITE ? 8 : -8;
        const bool ok = a != b && has_piece(p, base, PAWN, a) && has_piece(p, head, PAWN, a) && has_piece(p, bh, PAWN, b) && has_piece(p, bb, PAWN, b) &&
                        rel_rank(a, base) == 3 && rel_rank(a, head) == 4 && fdist(base, head) == 1 && bb == base + fwd && bh == head + fwd;
        if (!ok) err.push_back("no locked chain: [" + s + "]");
        static const std::regex brk(R"((White|Black) with (?:\.\.\.)?([a-h][1-8]) against ([a-h][1-8]))");
        for (auto it = std::sregex_iterator(s.begin(), s.end(), brk); it != std::sregex_iterator(); ++it) {
            ++g_checked["chain break"];
            const Color c = color_of_word((*it)[1]);
            const int to = sq_of((*it)[2]), target = sq_of((*it)[3]);
            const int step = c == WHITE ? 8 : -8;
            // a pawn of c stands behind `to` on its file with nothing in between, and from `to` it attacks the enemy
            // pawn on `target`
            bool path = false;
            for (int x = to - step; x >= 0 && x < 64; x -= step) {
                if (has_piece(p, x, PAWN, c)) { path = true; break; }
                if (owner(p, x) >= 0 && has_piece(p, x, PAWN, -1)) break;
            }
            const bool hits = fdist(to, target) == 1 && target == to + step + ((target & 7) - (to & 7)) && has_piece(p, target, PAWN, ~c) && owner(p, to) < 0;
            if (!path || !hits) err.push_back("bad chain break: [" + s + "]");
        }
    }
    // Named structures (Hedgehog, Maroczy, Benoni, Stonewall, Sicilian): the named pawns are there, and for every
    // break in the sentence an own pawn stands behind its square on the same file with nothing in between.
    auto pawn_of = [&](Color c, int x) { return has_piece(p, x, PAWN, c); };
    auto file_has = [&](Color c, int f) { for (int r = 0; r < 8; ++r) if (pawn_of(c, f + 8 * r)) return true; return false; };
    auto reaches = [&](Color c, int to) {
        const int step = c == WHITE ? 8 : -8;
        for (int x = to; x >= 0 && x < 64; x -= step) {
            if (x != to && pawn_of(c, x)) return true;
            if (owner(p, x) >= 0) return false;
        }
        return false;
    };
    auto check_breaks = [&](const std::string& part, Color c, const char* what) {
        static const std::regex mv(R"((\.\.\.)?([a-h][1-8]))");
        for (auto it = std::sregex_iterator(part.begin(), part.end(), mv); it != std::sregex_iterator(); ++it) {
            ++g_checked["structure break"];
            const bool dots = (*it)[1].matched;
            if (dots != (c == BLACK) || !reaches(c, sq_of((*it)[2]))) err.push_back(std::string("bad ") + what + " break: [" + s + "]");
        }
    };
    static const std::regex maroczy(R"((White|Black) has a Maroczy bind: the pawns on ([a-h][1-8]) and ([a-h][1-8]) control ([a-h][1-8]) against (White|Black)'s pawn on ([a-h][1-8])(?:, and (?:White|Black) looks for counterplay with ([^.]*))?)");
    if (std::regex_search(s, m, maroczy)) {
        ++g_checked["Maroczy"];
        const Color a = color_of_word(m[1]), b = color_of_word(m[5]);
        const int c4 = sq_of(m[2]), e4 = sq_of(m[3]), d5 = sq_of(m[4]), d6 = sq_of(m[6]);
        const bool ok = a != b && pawn_of(a, c4) && pawn_of(a, e4) && pawn_of(b, d6) && !file_has(a, 3) && !file_has(b, 2) &&
                        fdist(c4, d5) == 1 && fdist(e4, d5) == 1 && d5 == c4 + (a == WHITE ? 9 : -7);
        if (!ok) err.push_back("no Maroczy bind: [" + s + "]");
        if (m[7].matched) check_breaks(m[7].str(), b, "Maroczy");
    }
    static const std::regex hedgehog(R"((White|Black) has a Hedgehog setup \(([a-h][1-8]), ([a-h][1-8]), ([a-h][1-8]), ([a-h][1-8])\) against (White|Black)'s pawns on ([a-h][1-8]) and ([a-h][1-8]):[^.]*?waits behind the pawns for ([^.]*))");
    if (std::regex_search(s, m, hedgehog)) {
        ++g_checked["Hedgehog"];
        const Color b = color_of_word(m[1]), a = color_of_word(m[6]);
        bool ok = a != b && pawn_of(a, sq_of(m[7])) && pawn_of(a, sq_of(m[8])) && !file_has(a, 3) && !file_has(b, 2);
        for (int i = 2; i <= 5; ++i) ok = ok && pawn_of(b, sq_of(m[i])) && rel_rank(b, sq_of(m[i])) == 2;
        if (!ok) err.push_back("no Hedgehog: [" + s + "]");
        if (m[9].str().rfind("the right moment", 0) != 0) check_breaks(m[9].str(), b, "Hedgehog");
    }
    static const std::regex benoni(R"(This is a Benoni structure, (White|Black)'s pawn on ([a-h][1-8]) against (White|Black)'s pawns on ([a-h][1-8]) and ([a-h][1-8]): (?:White|Black) has the central majority( and aims for [^,]*)?, (?:White|Black) has the queenside majority( and aims for [^.]*)?)");
    if (std::regex_search(s, m, benoni)) {
        ++g_checked["Benoni"];
        const Color a = color_of_word(m[1]), b = color_of_word(m[3]);
        auto files = [&](Color c, int f0, int f1) { int n = 0; for (int f = f0; f <= f1; ++f) for (int r = 0; r < 8; ++r) n += pawn_of(c, f + 8 * r); return n; };
        const bool ok = a != b && pawn_of(a, sq_of(m[2])) && pawn_of(b, sq_of(m[4])) && pawn_of(b, sq_of(m[5])) &&
                        files(a, 3, 5) > files(b, 3, 5) && files(b, 0, 2) > files(a, 0, 2);
        if (!ok) err.push_back("no Benoni structure: [" + s + "]");
        if (m[6].matched) check_breaks(m[6].str().substr(14), a, "Benoni");
        if (m[7].matched) check_breaks(m[7].str().substr(14), b, "Benoni");
    }
    static const std::regex stonewall(R"((White|Black) has a Stonewall \(([a-h][1-8]), ([a-h][1-8]), ([a-h][1-8]), ([a-h][1-8])\): ([^.]*))");
    if (std::regex_search(s, m, stonewall)) {
        ++g_checked["Stonewall"];
        const Color a = color_of_word(m[1]);
        bool ok = true;
        for (int i = 2; i <= 5; ++i) ok = ok && pawn_of(a, sq_of(m[i]));
        const std::string rest = m[6].str();
        std::smatch k;
        static const std::regex hole(R"(([a-h][1-8]) is a hole for (?:White|Black)'s pieces)");
        if (std::regex_search(rest, k, hole)) {   // no pawn of a can ever attack the square
            const int h = sq_of(k[1]);
            for (int x = 0; x < 64; ++x)
                if (pawn_of(a, x) && fdist(x, h) == 1 && rel_rank(a, x) < rel_rank(a, h)) ok = false;
        }
        static const std::regex bish(R"((dark|light)-squared bishop is hemmed in)");
        if (std::regex_search(rest, k, bish)) {
            bool found = false;
            for (int x = 0; x < 64; ++x) if (has_piece(p, x, BISHOP, a) && dark_sq(x) == (k[1] == "dark") && dark_sq(x) == dark_sq(sq_of(m[3]))) found = true;
            ok = ok && found;
        }
        static const std::regex kn(R"(a knight on ([a-h][1-8]) is the usual aim)");
        if (std::regex_search(rest, k, kn)) ok = ok && count(p, a, KNIGHT) > 0 && owner(p, sq_of(k[1])) < 0;
        if (!ok) err.push_back("bad Stonewall: [" + s + "]");
    }
    static const std::regex sic_hole(R"((White|Black)'s pawns on ([a-h][1-8]) and ([a-h][1-8]) leave a hole on ([a-h][1-8])(?:: (?:White|Black) wants a piece there)?(?:, and (?:White|Black)'s freeing break is ([^.]*))?)");
    if (std::regex_search(s, m, sic_hole)) {
        ++g_checked["Sicilian hole"];
        const Color b = color_of_word(m[1]);
        const int h = sq_of(m[4]);
        bool ok = pawn_of(b, sq_of(m[2])) && pawn_of(b, sq_of(m[3]));
        for (int x = 0; x < 64; ++x)   // no pawn of b can ever attack the hole
            if (pawn_of(b, x) && fdist(x, h) == 1 && rel_rank(b, x) < rel_rank(b, h)) ok = false;
        if (!ok) err.push_back("no Sicilian hole: [" + s + "]");
        if (m[5].matched) check_breaks(m[5].str(), b, "Sicilian");
    }
    static const std::regex schev(R"(Scheveningen structure: (White|Black)'s pawns on ([a-h][1-8]) and ([a-h][1-8]) guard the center(?:, and (?:White|Black) opens it at the right moment with ([^.]*))?)");
    if (std::regex_search(s, m, schev)) {
        ++g_checked["Scheveningen"];
        const Color b = color_of_word(m[1]);
        if (!pawn_of(b, sq_of(m[2])) || !pawn_of(b, sq_of(m[3])) || file_has(b, 2)) err.push_back("no Scheveningen: [" + s + "]");
        if (m[4].matched) check_breaks(m[4].str(), b, "Scheveningen");
    }
    static const std::regex dragon(R"(Dragon structure \((White|Black)'s pawns on ([a-h][1-8]) and ([a-h][1-8])\): the bishop on ([a-h][1-8]))");
    if (std::regex_search(s, m, dragon)) {
        ++g_checked["Dragon"];
        const Color b = color_of_word(m[1]);
        if (!pawn_of(b, sq_of(m[2])) || !pawn_of(b, sq_of(m[3])) || !has_piece(p, sq_of(m[4]), BISHOP, b) || file_has(b, 2))
            err.push_back("no Dragon: [" + s + "]");
    }
    // "White is a pawn down but has compensation": that side really has less material
    static const std::regex comp(R"(^(White|Black) is (.+?) down but has compensation)");
    if (std::regex_search(s, m, comp)) {
        ++g_checked["compensation"];
        const Color c = color_of_word(m[1]);
        if (value_of(p, c) >= value_of(p, ~c)) err.push_back("not down material: [" + s + "]");
        // nothing to compensate with, or a lead that cannot win: a bare king, or a lone minor piece without pawns
        const int minors = std::popcount(p.pieces(~c, KNIGHT)) + std::popcount(p.pieces(~c, BISHOP));
        if (std::popcount(p.pieces(c)) == 1 || std::popcount(p.pieces(~c)) == 1 + minors * (minors < 2))
            err.push_back("no compensation possible: [" + s + "]");
    }
}

// Sentences about what the last move changed ("describe ... prev <fen>"): compared with the positions before and
// after the move, with this checker's own pawn tests
static bool t_pawn(const Position& p, Color c, Square s) { return p.piece_on(s) == make_piece(c, PAWN); }
static bool t_passed(const Position& p, Color c, Square s) {
    for (int f = int(file_of(s)) - 1; f <= int(file_of(s)) + 1; ++f) {
        if (f < 0 || f > 7) continue;
        for (int r = 0; r < 8; ++r) {
            const bool ahead = c == WHITE ? r > int(rank_of(s)) : r < int(rank_of(s));
            if (ahead && p.piece_on(make_square(File(f), Rank(r))) == make_piece(~c, PAWN)) return false;
        }
    }
    return true;
}
static bool t_isolated(const Position& p, Color c, Square s) {
    for (int f : {int(file_of(s)) - 1, int(file_of(s)) + 1}) {
        if (f < 0 || f > 7) continue;
        for (int r = 0; r < 8; ++r) if (p.piece_on(make_square(File(f), Rank(r))) == make_piece(c, PAWN)) return false;
    }
    return true;
}
static bool t_pair(const Position& p, Color c) {
    bool light = false, dark = false;
    for (int i = 0; i < 64; ++i) if (p.piece_on(Square(i)) == make_piece(c, BISHOP)) ((((i >> 3) + (i & 7)) & 1) ? light : dark) = true;
    return light && dark;
}
static bool t_level(const Position& p) {
    for (int pt = PAWN; pt <= QUEEN; ++pt) {
        int d = 0;
        for (int i = 0; i < 64; ++i) {
            if (p.piece_on(Square(i)) == make_piece(WHITE, PieceType(pt))) ++d;
            if (p.piece_on(Square(i)) == make_piece(BLACK, PieceType(pt))) --d;
        }
        if (d) return false;
    }
    return true;
}
// Goals of plans ("describe ... keys 1"): every goal is well formed, and none of its alternatives already holds on
// the board. The app ignores a goal that holds from the start, so such a goal means that side_plans named the wrong
// end point.
static int g_goals = 0;
static void check_goals(const Position& pos, const std::string& keyed, std::vector<std::string>& err) {
    const size_t tab = keyed.find('\t');
    if (tab == std::string::npos) return;
    std::istringstream ks(keyed.substr(tab + 1));
    for (std::string k; ks >> k; ) {
        if (k.rfind("plan:", 0) != 0) continue;
        const size_t slash = k.find('/');
        if (slash == std::string::npos) continue;
        // the ids of the ideas after '#' are not goals
        const std::string g = k.substr(slash + 1, k.find('#') == std::string::npos ? std::string::npos : k.find('#') - slash - 1);
        if (g.size() < 3 || (g[0] != 'w' && g[0] != 'b') || g[1] != ':') { err.push_back("goal: bad side [" + k + "]"); continue; }
        const Color us = g[0] == 'w' ? WHITE : BLACK;
        std::istringstream gs(g.substr(2));
        for (std::string goal; std::getline(gs, goal, ','); ) {
            ++g_goals;
            std::istringstream as(goal);
            for (std::string alt; std::getline(as, alt, '|'); ) {
                auto square = [&](size_t i) -> Square {
                    if (alt.size() != i + 2 || alt[i] < 'a' || alt[i] > 'h' || alt[i + 1] < '1' || alt[i + 1] > '8') return SQ_NONE;
                    return make_square(File(alt[i] - 'a'), Rank(alt[i + 1] - '1'));
                };
                static const std::string letters = "PNBRQK";
                bool met = false, ok = true;
                if (!alt.empty() && alt[0] == 'x') {
                    const Square s = square(1);
                    ok = s != SQ_NONE;
                    // there must be something to capture
                    if (ok && (pos.piece_on(s) == NO_PIECE || color_of(pos.piece_on(s)) == us)) err.push_back("goal: nothing to capture [" + k + "]");
                } else if (!alt.empty() && alt[0] == '*') {
                    const Square s = square(1);
                    ok = s != SQ_NONE;
                    met = ok && pos.piece_on(s) != NO_PIECE && color_of(pos.piece_on(s)) == us && type_of(pos.piece_on(s)) != PAWN;
                } else if (alt.size() == 2 && letters.find(alt[0]) != std::string::npos && alt[1] >= 'a' && alt[1] <= 'h') {
                    const PieceType pt = PieceType(letters.find(alt[0]) + 1);
                    met = (pos.pieces(us, pt) & Bitboards::file_bb(File(alt[1] - 'a'))) != 0;
                } else if (alt.size() == 3 && letters.find(alt[0]) != std::string::npos) {
                    const Square s = square(1);
                    ok = s != SQ_NONE;
                    met = ok && pos.piece_on(s) == make_piece(us, PieceType(letters.find(alt[0]) + 1));
                } else ok = false;
                if (!ok) err.push_back("goal: bad goal [" + k + "]");
                else if (met) err.push_back("goal: already reached [" + k + "]");
            }
        }
    }
}

static void check_events(const Position& before, const Position& pos, const std::string& t, std::vector<std::string>& err) {
    static const std::regex pawn_ev("(White|Black)'s pawn on ([a-h][1-8]) is (now passed|no longer isolated)");
    for (std::sregex_iterator it(t.begin(), t.end(), pawn_ev), end; it != end; ++it) {
        ++g_checked["event (pawn)"];
        const Color c = (*it)[1] == "White" ? WHITE : BLACK;
        const std::string q = (*it)[2];
        const Square s = make_square(File(q[0] - 'a'), Rank(q[1] - '1'));
        if (!t_pawn(before, c, s) || !t_pawn(pos, c, s)) { err.push_back("event pawn not standing on " + q + ": [" + t + "]"); continue; }
        if ((*it)[3] == "now passed" && !(t_passed(pos, c, s) && !t_passed(before, c, s))) err.push_back("event passed wrong " + q + ": [" + t + "]");
        if ((*it)[3] == "no longer isolated" && !(t_isolated(before, c, s) && !t_isolated(pos, c, s))) err.push_back("event isolated wrong " + q + ": [" + t + "]");
    }
    static const std::regex pair_ev("(White|Black) no longer has the bishop pair");
    for (std::sregex_iterator it(t.begin(), t.end(), pair_ev), end; it != end; ++it) {
        ++g_checked["event (bishop pair)"];
        const Color c = (*it)[1] == "White" ? WHITE : BLACK;
        if (!(t_pair(before, c) && !t_pair(before, ~c) && !t_pair(pos, c))) err.push_back("event bishop pair wrong: [" + t + "]");
    }
    if (t.find("Material is level again.") != std::string::npos) {
        ++g_checked["event (material)"];
        if (!(t_level(pos) && !t_level(before))) err.push_back("event material wrong: [" + t + "]");
    }
}

void check_position_text(const Position& p, const std::string& t, std::vector<std::string>& err) {
    check_pieces(p, nullptr, t, err);
    for (const std::string& s : split_sentences(t)) {
        std::smatch m;
        const bool subj_white = s.rfind("White", 0) == 0, subj_black = s.rfind("Black", 0) == 0;
        // passed pawns: "a passed pawn on g5", "passed pawns on a6 and b5"
        static const std::regex passed(R"(passed pawns? on ([a-h][1-8](?:(?:, | and )[a-h][1-8])*))");
        for (auto it = std::sregex_iterator(s.begin(), s.end(), passed); it != std::sregex_iterator(); ++it) {
            const std::string list = (*it)[1];
            for (int sq : squares_in(list)) {
                ++g_checked["passed pawn"];
                const int c = owner(p, sq);
                if (!has_piece(p, sq, PAWN, -1)) { err.push_back("passed pawn on " + list + ": no pawn there"); continue; }
                if (!is_passed(p, sq, Color(c))) err.push_back("pawn on " + sqname(sq) + " is not passed: [" + s + "]");
                if ((subj_white || subj_black) && std::regex_search(s, std::regex(R"(^(White|Black) has (a )?passed pawn)")) && c != (subj_white ? WHITE : BLACK))
                    err.push_back("passed pawn of the wrong side: [" + s + "]");
            }
        }
        // isolated: "isolated pawn on f2", "White's pawns on c4 and g5 are isolated", "Black's pawn on d5 is isolated"
        static const std::regex iso1(R"(isolated pawns? on ([a-h][1-8](?:(?:, | and )[a-h][1-8])*))");
        for (auto it = std::sregex_iterator(s.begin(), s.end(), iso1); it != std::sregex_iterator(); ++it)
            for (int sq : squares_in((*it)[1])) {
                ++g_checked["isolated pawn"];
                if (!has_piece(p, sq, PAWN, -1)) err.push_back("isolated pawn: no pawn on " + sqname(sq));
                else if (!is_isolated(p, sq, Color(owner(p, sq)))) err.push_back("pawn on " + sqname(sq) + " is not isolated: [" + s + "]");
            }
        static const std::regex iso2(R"((White|Black)'s pawns? on ([a-h][1-8](?:(?:, | and )[a-h][1-8])*) (?:is|are) isolated)");
        if (std::regex_search(s, m, iso2))
            for (int sq : squares_in(m[2])) {
                ++g_checked["isolated pawn"];
                const Color c = color_of_word(m[1]);
                if (!has_piece(p, sq, PAWN, c)) err.push_back("no " + m[1].str() + " pawn on " + sqname(sq));
                else if (!is_isolated(p, sq, c)) err.push_back("pawn on " + sqname(sq) + " is not isolated: [" + s + "]");
            }
        static const std::regex iqp(R"((White|Black) has an isolated queen's pawn)");
        if (std::regex_search(s, m, iqp)) {
            ++g_checked["isolated queen's pawn"];
            const Color c = color_of_word(m[1]);
            const Bitboard d = p.pieces(c, PAWN) & FileDBB;
            if (std::popcount(d) != 1 || !is_isolated(p, std::countr_zero(d), c)) err.push_back("no isolated d-pawn: [" + s + "]");
        }
        // "passed pawn on e6, two squares from promotion"
        static const std::regex promo(R"(pawn on ([a-h][1-8]), (one|two|three) squares? from promotion)");
        if (std::regex_search(s, m, promo)) {
            ++g_checked["squares from promotion"];
            const int sq = sq_of(m[1]);
            const int c = owner(p, sq);
            const int n = m[2] == "one" ? 1 : m[2] == "two" ? 2 : 3;
            const int dist = c == WHITE ? 7 - (sq >> 3) : (sq >> 3);
            if (c < 0 || dist != n) err.push_back("promotion distance: [" + s + "]");
        }
        // "White has 4 isolated pawns (b2, e2, e4 and 1 more), and it has doubled pawns on the b-file"
        static const std::regex isoN(R"(^(White|Black) has (\d+) isolated pawns \(([^)]*)\))");
        if (std::regex_search(s, m, isoN)) {
            ++g_checked["isolated pawn count"];
            const Color c = color_of_word(m[1]);
            int n = 0;
            for (Bitboard b = p.pieces(c, PAWN); b; b &= b - 1) n += is_isolated(p, std::countr_zero(b), c);
            if (n != std::atoi(m[2].str().c_str())) err.push_back("isolated pawn count: [" + s + "]");
            for (int sq : squares_in(m[3]))
                if (!has_piece(p, sq, PAWN, c) || !is_isolated(p, sq, c)) err.push_back("listed pawn is not isolated: [" + s + "]");
        }
        static const std::regex dbl(R"(^(White|Black) .*doubled pawns on the ([a-h])-file)");
        if (std::regex_search(s, m, dbl)) {
            ++g_checked["doubled pawns"];
            const Color c = color_of_word(m[1]);
            if (std::popcount(p.pieces(c, PAWN) & (FileABB << (m[2].str()[0] - 'a'))) < 2) err.push_back("no doubled pawns: [" + s + "]");
        }
        // "Black threatens dxe4." / "the mate threat Qg3#": a legal move of that side
        static const std::regex threat(R"(^(White|Black) threatens ([KQRBN]?[a-h]?[1-8]?x?[a-h][1-8](?:=[QRBN])?[+#]?|O-O(?:-O)?)\.)");
        if (std::regex_search(s, m, threat)) {
            ++g_checked["threat move"];
            if (!contains(sans_for(p, color_of_word(m[1])), m[2])) err.push_back("threat is not a legal move: [" + s + "]");
        }
        // material
        int diff[7];
        for (int pt = PAWN; pt <= QUEEN; ++pt) diff[pt] = count(p, WHITE, PieceType(pt)) - count(p, BLACK, PieceType(pt));
        auto value = [&](const int d[7]) { return d[PAWN] + 3 * (d[KNIGHT] + d[BISHOP]) + 5 * d[ROOK] + 9 * d[QUEEN]; };
        if (s.rfind("Material is level", 0) == 0) {
            ++g_checked["material level"];
            if (value(diff) != 0) err.push_back("material is not level: [" + s + "]");
        }
        static const std::regex up(R"(^(White|Black) is up (.+?)\.$)");
        if (std::regex_match(s, m, up)) {
            int want[7];
            if (parse_list(m[2], want)) {
                ++g_checked["material up"];
                const int sign = m[1] == "White" ? 1 : -1;
                for (int pt = PAWN; pt <= QUEEN; ++pt)
                    if (sign * diff[pt] != want[pt]) { err.push_back("material does not match: [" + s + "]"); break; }
            }
        }
        static const std::regex for_(R"(^(White|Black) has (.+?) for (.+?)\.$)");
        if (std::regex_match(s, m, for_)) {
            int give[7], get[7];
            if (parse_list(m[2], give) && parse_list(m[3], get)) {
                ++g_checked["material for"];
                const int sign = m[1] == "White" ? 1 : -1;
                for (int pt = PAWN; pt <= QUEEN; ++pt)
                    if (sign * diff[pt] != give[pt] - get[pt]) { err.push_back("material does not match: [" + s + "]"); break; }
            }
        }
        // files
        static const std::regex open(R"(\b[Tt]he ([a-h])-file is open)");
        if (std::regex_search(s, m, open)) {
            ++g_checked["open file"];
            if (p.pieces(PAWN) & (FileABB << (m[1].str()[0] - 'a'))) err.push_back("file is not open: [" + s + "]");
        }
        static const std::regex half(R"(half-open ([a-h])-file)");
        if ((subj_white || subj_black) && std::regex_search(s, m, half)) {
            ++g_checked["half-open file"];
            const Color c = subj_white ? WHITE : BLACK;
            const Bitboard f = FileABB << (m[1].str()[0] - 'a');
            if ((p.pieces(c, PAWN) & f) || !(p.pieces(~c, PAWN) & f)) err.push_back("file is not half-open for " + std::string(c == WHITE ? "White" : "Black") + ": [" + s + "]");
        }
        // state
        static const std::regex check(R"(^(White|Black) is in check\.)");
        if (std::regex_search(s, m, check)) {
            ++g_checked["in check"];
            if (!p.in_check() || p.side_to_move() != color_of_word(m[1])) err.push_back("not in check: [" + s + "]");
        }
        static const std::regex pair(R"(^(White|Black) has the bishop pair)");
        if (std::regex_search(s, m, pair)) {
            ++g_checked["bishop pair"];
            const Color c = color_of_word(m[1]);
            constexpr Bitboard Dark = 0xAA55AA55AA55AA55ULL;
            auto both = [&](Color x) { Bitboard b = p.pieces(x, BISHOP); return (b & Dark) && (b & ~Dark); };
            if (!both(c) || both(~c)) err.push_back("no bishop pair: [" + s + "]");
        }
        if (s.find("bishops of opposite colo") != std::string::npos) {
            ++g_checked["opposite bishops"];
            constexpr Bitboard Dark = 0xAA55AA55AA55AA55ULL;
            const Bitboard w = p.pieces(WHITE, BISHOP), b = p.pieces(BLACK, BISHOP);
            if (std::popcount(w) != 1 || std::popcount(b) != 1 || (((w & Dark) != 0) == ((b & Dark) != 0))) err.push_back("bishops are not of opposite colours: [" + s + "]");
        }
        // tactics: "The knight on b1 is pinned to the king by the queen on a1"
        static const std::regex pin(R"([Tt]he (\w+) on ([a-h][1-8]) is pinned to the (king|queen) by the (\w+) on ([a-h][1-8]))");
        if (std::regex_search(s, m, pin)) {
            ++g_checked["pin"];
            const int mid = sq_of(m[2]), by = sq_of(m[5]);
            const int c = owner(p, mid);
            const Bitboard target = c < 0 ? 0 : p.pieces(Color(c), type_of_word(m[3]));
            bool ok = false;
            for (Bitboard b = target; b; b &= b - 1) ok |= between_alone(p, std::countr_zero(b), mid, by);
            if (!ok || owner(p, by) == c) err.push_back("no such pin: [" + s + "]");
        }
        static const std::regex taken(R"([Tt]he (\w+) on ([a-h][1-8]) (?:can be taken|is hanging|, which is under attack|is under attack))");
        if (std::regex_search(s, m, taken)) {
            ++g_checked["attacked piece"];
            const int sq = sq_of(m[2]);
            const int c = owner(p, sq);
            if (c < 0 || !attacked_by(p, sq, ~Color(c))) err.push_back("piece is not attacked: [" + s + "]");
        }
        // "The knight on f6 is overloaded: it alone guards the bishop on d7 and the rook on e8": each guarded piece
        // is attacked by the other side and has no other defender
        static const std::regex overload(R"([Tt]he (\w+) on ([a-h][1-8]) is overloaded: it alone guards the (\w+) on ([a-h][1-8]) and the (\w+) on ([a-h][1-8]))");
        if (std::regex_search(s, m, overload)) {
            ++g_checked["overloaded"];
            const int g = sq_of(m[2]);
            const int c = owner(p, g);
            for (int i : {4, 6}) {
                const int t = sq_of(m[i]);
                const bool ok = c >= 0 && owner(p, t) == c && attacked_by(p, t, ~Color(c)) &&
                                (p.attackers_to(Square(t)) & p.pieces(Color(c))) == (Bitboard(1) << g);
                if (!ok) err.push_back("not an overloaded guard: [" + s + "]");
            }
        }
        // "bring the knight from b1 to g3": a piece of that kind stands on b1 now
        static const std::regex route(R"(bring the (\w+) from ([a-h][1-8]) to ([a-h][1-8]))");
        for (auto it = std::sregex_iterator(s.begin(), s.end(), route); it != std::sregex_iterator(); ++it) {
            ++g_checked["plan route"];
            const int from = sq_of((*it)[2]);
            const Piece pc = p.piece_on(Square(from));
            if (pc == NO_PIECE || type_of(pc) != type_of_word((*it)[1])) err.push_back("no such piece for the plan: [" + s + "]");
        }
        check_roles(p, s, err);
        check_endgames(p, s, err);
        // "White's bishop on f1 is the key defender: without it, 33...Qxb5 wins a piece": a minor piece of that side,
        // the first move of the line is legal for the other side once the piece is gone, and the piece guards a square
        // that the other side goes to in the line
        static const std::regex key_def(R"((White|Black)'s (\w+) on ([a-h][1-8]) is the key defender: without it, (\d+\.+[^ ]+.*?) (?:wins|is mate))");
        if (std::regex_search(s, m, key_def)) {
            ++g_checked["key defender"];
            const Color c = color_of_word(m[1]);
            const int x = sq_of(m[3]);
            const PieceType pt = type_of_word(m[2]);
            bool ok = (pt == KNIGHT || pt == BISHOP) && has_piece(p, x, pt, c);
            Position q;
            if (ok && q.set_fen(fen_edit(p, x, ~c))) {
                std::istringstream words(m[4].str());
                std::deque<StateInfo> st;
                bool guards = false;
                for (std::string w; ok && words >> w; ) {
                    w.erase(0, w.find_first_not_of("0123456789."));
                    if (w.empty()) continue;
                    MoveList ml;
                    MoveGen::generate_legal(q, ml);
                    Move next;
                    for (Move k : ml) if (move_to_san(q, k) == w) next = k;
                    if (!next.is_ok()) { ok = false; break; }
                    if (q.side_to_move() == ~c) {   // where the piece would stand, seen on the board of this moment
                        for (int d : pt == KNIGHT ? std::vector<int>{} : std::vector<int>{-1, 1}) for (int e : {-1, 1})
                            for (int f = x % 8 + d, r = x / 8 + e; f >= 0 && f < 8 && r >= 0 && r < 8; f += d, r += e) {
                                if (r * 8 + f == int(next.to_sq())) guards = true;
                                if (owner(q, r * 8 + f) >= 0) break;
                            }
                        const int df = std::abs(x % 8 - int(next.to_sq()) % 8), dr = std::abs(x / 8 - int(next.to_sq()) / 8);
                        if (pt == KNIGHT && df * dr == 2) guards = true;
                    }
                    st.emplace_back();
                    q.do_move(next, st.back());
                }
                ok = ok && guards;
            }
            if (!ok) err.push_back("no such key defender: [" + s + "]");
        }
        static const std::regex passive(R"((White|Black)'s rook on ([a-h][1-8]) is passive: it has to guard the pawn on ([a-h][1-8]) against the rook on ([a-h][1-8]))");
        if (std::regex_search(s, m, passive)) {
            ++g_checked["passive rook"];
            const Color c = color_of_word(m[1]);
            const int r = sq_of(m[2]), w = sq_of(m[3]), o = sq_of(m[4]);
            int guards = 0;
            for (int x = 0; x < 64; ++x) {
                if (owner(p, x) != int(c)) continue;
                if (has_piece(p, x, KING, c)) { if (kdist(x, w) == 1) ++guards; continue; }
                Position q;
                q.set_fen(fen_edit(p, x, p.side_to_move()));
                if (attacked_by(p, w, c) && !attacked_by(q, w, c)) ++guards;   // without this piece nobody guards the pawn
            }
            if (!has_piece(p, r, ROOK, c) || !has_piece(p, w, PAWN, c) || !has_piece(p, o, ROOK, ~c) || !attacked_by(p, w, ~c) || guards != 1)
                err.push_back("rook is not passive: [" + s + "]");
        }
        static const std::regex prot(R"((White|Black) has a protected passed pawn on ([a-h][1-8]))");
        if (std::regex_search(s, m, prot)) {
            ++g_checked["protected passer"];
            const Color c = color_of_word(m[1]);
            const int x = sq_of(m[2]), f = x % 8, b = x / 8 + (c == WHITE ? -1 : 1);
            if (!((f > 0 && has_piece(p, b * 8 + f - 1, PAWN, c)) || (f < 7 && has_piece(p, b * 8 + f + 1, PAWN, c)))) err.push_back("passer is not protected: [" + s + "]");
        }
        static const std::regex lookafter(R"(must look after the (\w+) on ([a-h][1-8]), which is under attack)");
        if (std::regex_search(s, m, lookafter)) {
            ++g_checked["attacked piece"];
            const int sq = sq_of(m[2]);
            const int c = owner(p, sq);
            if (c < 0 || !attacked_by(p, sq, ~Color(c))) err.push_back("piece is not attacked: [" + s + "]");
        }
    }
}

void check_move_text(const Position& before, Move mv, const std::string& text, std::vector<std::string>& err) {
    Position after;
    {
        Position tmp;
        tmp.set_fen(before.to_fen());
        StateInfo st;
        tmp.do_move(mv, st);
        after.set_fen(tmp.to_fen());
    }
    std::string t = text;
    if (t.rfind("explanation ", 0) == 0) t = t.substr(12);
    check_pieces(after, &before, t, err);
    const Color us = before.side_to_move();
    // the move number and move: "23...bxa3" / "28.Nxb7"
    std::smatch m;
    static const std::regex head(R"(^(\d+)(\.\.\.|\.)(\S+?)(?=[ ,.]|$))");
    if (std::regex_search(t, m, head)) {
        ++g_checked["move number"];
        const std::string san = move_to_san(before, mv);
        std::string moveno = before.to_fen();
        const int full = std::atoi(moveno.substr(moveno.rfind(' ') + 1).c_str());
        const bool dots_ok = (m[2] == "...") == (us == BLACK);
        // A text that opens with a different move of the same number is a "why not" sentence about a move that fails
        // ("28...Rxb5 does not work: ..."). A quiet move gets no other sentence before it.
        const std::string rest = t.substr(m.length());
        const bool why_not = std::atoi(m[1].str().c_str()) == full && dots_ok &&
                             (rest.rfind(" does not work", 0) == 0 || rest.rfind(" no longer works", 0) == 0 || rest.rfind(" runs into mate", 0) == 0);
        if (!why_not && (std::atoi(m[1].str().c_str()) != full || !dots_ok || m[3] != san))
            err.push_back("move named as " + m.str() + ", played " + std::to_string(full) + (us == WHITE ? "." : "...") + san);
    }
    // trades and the material balance: "White is a pawn up, and trading pieces usually helps ..." (before the move)
    static const std::regex trade(R"((White|Black) is (.+?) (up|down)(?:, and |; )trading (pieces|pawns) usually)");
    if (std::regex_search(t, m, trade)) {
        ++g_checked["move: trade advice"];
        const Color c = color_of_word(m[1]);
        const int d = value_of(before, c) - value_of(before, ~c);
        const PieceType a = type_of(before.piece_on(mv.from_sq())), b = type_of(before.piece_on(mv.to_sq()));
        const bool pieces = m[4] == "pieces";
        bool ok = c == us && (m[3] == "up" ? d >= 1 : d <= -1) && before.is_capture(mv) && (pieces ? (a != PAWN && b != PAWN) : (a == PAWN && b == PAWN));
        if (!ok) err.push_back("no such trade: [" + m.str() + "]");
    }
    // piece roles in the comment on a move
    // "removes the only piece stopping Qh7 mate": a capture after which the mover, to move again, mates with that
    // move; before the capture the same move did not mate
    static const std::regex took_guard(R"(removes the only piece stopping (\S+) mate)");
    if (std::regex_search(t, m, took_guard)) {
        ++g_checked["move: mate guard taken"];
        const bool ok = before.is_capture(mv) && mates(fen_edit(after, -1, us), m[1]) && !mates(fen_edit(before, -1, us), m[1]);
        if (!ok) err.push_back("took no mate guard: [" + m.str() + "]");
    }
    // "pulls away the knight that alone stopped Qh7 mate": after the move the other side mates with that move, and
    // before it, with the other side to move, it did not
    static const std::regex left_guard(R"(pulls away the (\w+) that alone stopped (\S+) mate)");
    if (std::regex_search(t, m, left_guard)) {
        ++g_checked["move: mate guard left"];
        const bool ok = type_of(before.piece_on(mv.from_sq())) == type_of_word(m[1]) && mates(fen_edit(after, -1, ~us), m[2]) &&
                        !mates(fen_edit(before, -1, ~us), m[2]);
        if (!ok) err.push_back("left no mate guard: [" + m.str() + "]");
    }
    // "exploits the pin that stops the bishop on c6 from taking back": a capture on a square that the named piece
    // attacked before the move, and to which it has no legal move afterwards
    static const std::regex pin_guard(R"(exploits the pin that stops the (\w+) on ([a-h][1-8]) from taking back)");
    if (std::regex_search(t, m, pin_guard)) {
        ++g_checked["move: pinned guard"];
        const int g = sq_of(m[2]);
        bool ok = before.is_capture(mv) && has_piece(after, g, type_of_word(m[1]), int(~us)) &&
                  ((attacks_from(before, g) >> int(mv.to_sq())) & 1);
        if (ok) {
            MoveList l;
            MoveGen::generate_legal(after, l);
            for (Move x : l) if (int(x.from_sq()) == g && x.to_sq() == mv.to_sq()) ok = false;
        }
        if (!ok) err.push_back("no pinned guard: [" + m.str() + "]");
    }
    // "prepares Bxf6, winning a pawn" / "threatens fxe4": a legal move of the mover in the position after the move
    static const std::regex next(R"((?:prepares|threatens) ([KQRBN]?[a-h]?[1-8]?x?[a-h][1-8](?:=[QRBN])?[+#]?)(?=[ ,.]))");
    for (auto it = std::sregex_iterator(t.begin(), t.end(), next); it != std::sregex_iterator(); ++it) {
        ++g_checked["follow-up move"];
        if (!contains(sans_for(after, us), (*it)[1])) err.push_back("follow-up is not a legal move: [" + (*it).str() + "]");
    }
    // "stops the mate threat Qg6#": the opponent had this move before; "ignores ...": it is still there afterwards
    static const std::regex mth(R"((stops the mate threat|parries the threat of|ignores the mate threat) ([KQRBN]?[a-h]?[1-8]?x?[a-h][1-8](?:=[QRBN])?#))");
    for (auto it = std::sregex_iterator(t.begin(), t.end(), mth); it != std::sregex_iterator(); ++it) {
        ++g_checked["mate threat"];
        const Position& where = (*it)[1] == "ignores the mate threat" ? after : before;
        if (!contains(sans_for(where, ~us), (*it)[2])) err.push_back("mate threat is not a legal move: [" + (*it).str() + "]");
    }
    // "leaves the bishop on b5 hanging / en prise / under attack": the opponent attacks it after the move
    static const std::regex leaves(R"(leaves the (\w+) on ([a-h][1-8]) (?:hanging|en prise|under attack))");
    for (auto it = std::sregex_iterator(t.begin(), t.end(), leaves); it != std::sregex_iterator(); ++it) {
        ++g_checked["left hanging"];
        const int sq = sq_of((*it)[2]);
        if (owner(after, sq) != us || !attacked_by(after, sq, ~us)) err.push_back("not left attacked: [" + (*it).str() + "]");
    }
    // "attacks the queen on g4" / "goes after the rook on h8": the mover attacks it after the move
    static const std::regex hits(R"((?:attacks|goes after) the (\w+) on ([a-h][1-8]))");
    for (auto it = std::sregex_iterator(t.begin(), t.end(), hits); it != std::sregex_iterator(); ++it) {
        ++g_checked["attacks"];
        const int sq = sq_of((*it)[2]);
        if (owner(after, sq) != ~us || !attacked_by(after, sq, us)) err.push_back("does not attack: [" + (*it).str() + "]");
    }
    // "wins / takes / grabs the pawn on a3": the moved piece took a piece of that kind on that square
    static const std::regex takes(R"((?:wins|takes|grabs) the (\w+) on ([a-h][1-8]))");
    for (auto it = std::sregex_iterator(t.begin(), t.end(), takes); it != std::sregex_iterator(); ++it) {
        const PieceType pt = type_of_word((*it)[1]);
        if (pt == NO_PIECE_TYPE) continue;
        ++g_checked["captures"];
        const int sq = sq_of((*it)[2]);
        const bool direct = int(mv.to_sq()) == sq && has_piece(before, sq, pt, ~us);
        const bool ep = mv.type_of() == EN_PASSANT && pt == PAWN;
        // a capture later in the engine's line also names a square of the position before
        if (!direct && !ep && !has_piece(before, sq, pt, ~us)) err.push_back("nothing to take: [" + (*it).str() + "]");
    }
}

// Random endgames of the kinds that have their own sentences (seeded): king and pawn against king, bishop and rook's
// pawns against king, rook and pawn against rook, opposite-coloured bishops with and without rooks. Random games
// reach these only rarely.
std::string random_endgame(std::mt19937& rng) {
    for (int tries = 0; tries < 1000; ++tries) {
        char board[64];
        std::fill(std::begin(board), std::end(board), '.');
        const int kind = int(rng() % 5);
        auto empty_sq = [&](int lo_rank, int hi_rank, int file = -1) {
            for (int k = 0; k < 200; ++k) {
                const int f = file >= 0 ? file : int(rng() % 8), r = lo_rank + int(rng() % (hi_rank - lo_rank + 1));
                if (board[r * 8 + f] == '.') return r * 8 + f;
            }
            return -1;
        };
        auto put = [&](char pc, int lo = 0, int hi = 7, int file = -1) { const int x = empty_sq(lo, hi, file); if (x >= 0) board[x] = pc; return x; };
        const bool white_strong = rng() % 2;
        auto S = [&](char pc) { return white_strong ? char(std::toupper(pc)) : char(std::tolower(pc)); };
        auto W = [&](char pc) { return white_strong ? char(std::tolower(pc)) : char(std::toupper(pc)); };
        put('K'); put('k');
        if (kind == 0) put(S('p'), 1, 6);
        else if (kind == 1) { const int f = rng() % 2 ? 0 : 7; put(S('p'), 1, 6, f); if (rng() % 3 == 0) put(S('p'), 1, 6, f); put(S('b')); }
        else if (kind == 2) { put(S('p'), 1, 6); put(S('r')); put(W('r')); }
        else {
            const int a = put('B');
            int b = -1;
            for (int k = 0; k < 100 && b < 0; ++k) { const int x = put('b'); if (x < 0) break; if ((((a & 7) + (a >> 3) + (x & 7) + (x >> 3)) & 1) == 0) { board[x] = '.'; continue; } b = x; }
            if (b < 0) continue;
            for (int i = int(rng() % 4); i > 0; --i) put('P', 1, 6);
            for (int i = int(rng() % 4); i > 0; --i) put('p', 1, 6);
            if (kind == 4) { put('R'); put('r'); if (rng() % 3 == 0) { put('Q'); put('q'); } }
        }
        std::string fen;
        for (int r = 7; r >= 0; --r) {
            int e = 0;
            for (int f = 0; f < 8; ++f) {
                const char c = board[r * 8 + f];
                if (c == '.') { ++e; continue; }
                if (e) { fen += char('0' + e); e = 0; }
                fen += c;
            }
            if (e) fen += char('0' + e);
            if (r) fen += '/';
        }
        fen += rng() % 2 ? " w - - 0 1" : " b - - 0 1";
        Position q;
        if (!q.set_fen(fen)) continue;
        // the side that is not to move must not be in check, and the kings must not stand next to each other
        const int wk = std::countr_zero(q.pieces(WHITE, KING)), bk = std::countr_zero(q.pieces(BLACK, KING));
        if (kdist(wk, bk) <= 1) continue;
        if (attacked_by(q, q.side_to_move() == WHITE ? bk : wk, q.side_to_move())) continue;
        return fen;
    }
    return "8/8/4k3/8/4K3/4P3/8/8 w - - 0 1";
}

} // namespace

int main(int argc, char** argv) {
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    // the net that ships with rsBase (run from engine\), because the checks on routes search with it, as in the app
    rs::NNUE::global_network().load("rsengine.rsnnue");
    bool verbose = false;
    int games = 300;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "-v")) verbose = true;
        else games = std::max(1, std::atoi(argv[i]));
    }
    std::mt19937 rng(4242);
    long positions = 0, moves = 0, bad = 0;
    // The named pawn structures from known openings, each also with colours reversed. The random games below almost
    // never reach them.
    static const char* kStructures[] = {
        "r2q1rk1/pp1bppbp/2np1np1/8/2PNP3/2N1B3/PP2BPPP/R2Q1RK1 w - - 2 10",
        "r2q1rk1/pp2bppp/2n1b3/2pnp3/8/2NP1NP1/PP1BPPBP/R2Q1RK1 b - - 2 10",
        "rn1q1rk1/1b2bppp/pp1ppn2/8/2P1P3/2N1QNP1/PP3PBP/R1B2RK1 w - - 2 11",
        "r1b2rk1/pp3pbp/2n1qnp1/2p1p3/8/PP1PPN2/1B2BPPP/RN1Q1RK1 b - - 2 11",
        "rnbqr1k1/pp3pbp/3p1np1/2pP4/4P3/2N2N2/PP2BPPP/R1BQ1RK1 w - - 6 10",
        "r1bq1rk1/pp2bppp/2n2n2/4p3/2Pp4/3P1NP1/PP3PBP/RNBQR1K1 b - - 6 10",
        "rnb1k2r/pp2q1pp/2pbpn2/3p1p2/2PP4/1P3NP1/P3PPBP/RNBQ1RK1 w kq - 1 8",
        "rnbq1rk1/p3ppbp/1p3np1/2pp4/3P1P2/2PBPN2/PP2Q1PP/RNB1K2R b KQ - 1 8",
        "r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P1P2/2PBPN2/PP4PP/RNBQ1RK1 w - - 4 8",
        "rnbq1rk1/pp4pp/2pbpn2/3p1p2/2PP4/2NBPN2/PP3PPP/R1BQ1RK1 b - - 4 8",
        "rnbq1rk1/1p2bppp/p2p1n2/4p3/4P3/1NN5/PPP1BPPP/R1BQ1RK1 w - - 4 9",
        "r1bq1rk1/ppp1bppp/1nn5/4p3/4P3/P2P1N2/1P2BPPP/RNBQ1RK1 b - - 4 9",
        "r1bq1rk1/pp2bppp/2nppn2/8/3NPP2/2N5/PPP1B1PP/R1BQ1RK1 w - - 1 9",
        "r1bq1rk1/ppp1b1pp/2n5/3npp2/8/2NPPN2/PP2BPPP/R1BQ1RK1 b - - 1 9",
        "r1bq1rk1/pp2ppbp/2np1np1/8/3NP3/2N1BP2/PPPQ2PP/R3KB1R w KQ - 3 9",
        "r3kb1r/pppq2pp/2n1bp2/3np3/8/2NP1NP1/PP2PPBP/R1BQ1RK1 b kq - 3 9",
        "r1bqk2r/2p1bppp/p1np1n2/1p2p3/4P3/1B3N2/PPPP1PPP/RNBQR1K1 w kq - 0 8",
        "rnbqr1k1/pppp1ppp/1b3n2/4p3/1P2P3/P1NP1N2/2P1BPPP/R1BQK2R b KQ - 0 8",
        "r1bqk1nr/pp3pbp/2np2p1/2p1p3/2P1P3/2N3P1/PP1PNPBP/R1BQK2R w KQkq - 0 7",
        "r1bqk2r/pp1pnpbp/2n3p1/2p1p3/2P1P3/2NP2P1/PP3PBP/R1BQK1NR b KQkq - 0 7",
        "r1bq1rk1/pp1nbppp/3p1n2/2pPp3/2P1P3/2N2N2/PP2BPPP/R1BQK2R w KQ - 5 8",
        "r1bqk2r/pp2bppp/2n2n2/2p1p3/2PpP3/3P1N2/PP1NBPPP/R1BQ1RK1 b kq - 5 8",
        "r1bq1rk1/pp3ppp/2nbpn2/2pp4/3P4/2PBPN2/PP1N1PPP/R1BQ1RK1 w - - 5 8",
        "r1bq1rk1/pp1n1ppp/2pbpn2/3p4/2PP4/2NBPN2/PP3PPP/R1BQ1RK1 b - - 5 8",
        "r2qkb1r/pp1bpppp/2np1n2/6B1/3NP3/2N5/PPP2PPP/R2QKB1R w KQkq - 5 7",
        "r2qkb1r/ppp2ppp/2n5/3np3/6b1/2NP1N2/PP1BPPPP/R2QKB1R b KQkq - 5 7",
        "r2q1rk1/ppp1b1pp/1nn1bp2/4p3/8/2NPBNP1/PP2PPBP/2RQ1RK1 w - - 2 11",
        "2rq1rk1/pp2ppbp/2npbnp1/8/4P3/1NN1BP2/PPP1B1PP/R2Q1RK1 b - - 2 11",
    };
    for (const char* fen : kStructures) {
        Position pos;
        pos.set_fen(fen);
        std::vector<std::string> err;
        const std::string t = Explain::describe_position(fen, Explain::Score{}, {}, true, true);   // every sentence (full)
        ++positions;
        check_position_text(pos, t, err);
        for (auto& x : err) ++g_failed[x.substr(0, x.find_first_of(":[0123456789"))];
        if (!err.empty() && ++bad <= 20) {
            std::cout << "FAIL " << fen << "\n       " << t << "\n";
            for (auto& x : err) std::cout << "       - " << x << "\n";
        }
    }
    // Positions with an engine line (rsengine at depth 10) that mention a bishop route, each also with colours
    // reversed. Random lines almost never move a shut-in bishop to a better square.
    static const std::pair<const char*, const char*> kLines[] = {
        {"4rr1k/p2b2pp/1ppq4/5p2/3P4/1BP2Q1P/P4PP1/R3R1K1 b - - 0 19", "h7h6 a1d1 d7e6 f3g3 d6g3 f2g3 e6b3 a2b3 a7a5 g1f2 e8e1 d1e1"},
        {"r3r1k1/p4pp1/1bp2q1p/3p4/5P2/1PPQ4/P2B2PP/4RR1K w - - 0 19", "h2h3 a8d8 d2e3 f6g6 d3g6 f7g6 e3b6 a7b6 a2a4 g8f7 e1e8 d8e8"},
        {"r3rbk1/1pq2pp1/2b2n1p/2np1N2/p6Q/P1N1PP2/1P4PP/1BBR1R1K b - - 1 21", "c7e5 c1d2 c6d7 f3f4 e5e6 f5h6 g7h6 f4f5 e6e5 c3d5 f6d5"},
        {"1bbr1r1k/1p4pp/p1n1pp2/P6q/2NP1n2/2B2N1P/1PQ2PP1/R3RBK1 w - - 1 21", "c2e4 c8d7 c3d2 f6f5 e4e3 f4h3 g2h3 f5f4 e3e4 c6d4 f3d4"},
        {"rn6/1b6/p1p5/5k2/5P2/4K1P1/Pb3R2/R1B5 b - - 4 31", "b2a1 c1b2 a1b2 f2b2 b7c8 b2d2 f5f6 d2d6 f6e7 d6h6 c8e6 g3g4"},
        {"r1b5/pB3r2/4k1p1/5p2/5K2/P1P5/1B6/RN6 w - - 4 31", "b7a8 c8b7 a8b7 f7b7 b2c1 b7d7 f4f3 d7d3 f3e2 d3h3 c1e3 g6g5"},
    };
    for (const auto& [fen, pvs] : kLines) {
        Position pos;
        pos.set_fen(fen);
        std::vector<std::string> err;
        // the route is checked against the given line, so the search for plans is switched off
        const std::string a = Explain::handle_command("describe", std::string("fen ") + fen + " full 1 plangate 0 pv " + pvs);
        const std::string t = a.substr(a.find(' ') + 1);
        ++positions;
        if (t.find("improve the bishop") == std::string::npos) err.push_back("bishop route expected: [" + t + "]");
        check_position_text(pos, t, err);
        for (auto& x : err) ++g_failed[x.substr(0, x.find_first_of(":[0123456789"))];
        if (!err.empty() && ++bad <= 20) {
            std::cout << "FAIL " << fen << "\n       " << t << "\n";
            for (auto& x : err) std::cout << "       - " << x << "\n";
        }
    }
    for (int g = 0; g < games; ++g) {
        Position pos;
        pos.set_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
        std::string prev_fen;   // with the position before the last move the description says what the move changed
        Position before;
        for (int ply = 0; ply < 300; ++ply) {
            const std::string fen = pos.to_fen();
            std::vector<std::string> err;
            // every 4th position also gets a line of random legal moves, with its own generator, for the sentences
            // about plans
            std::vector<std::string> line;
            if (ply % 4 == 0) {
                static std::mt19937 rng2(777);
                Position q;
                q.set_fen(fen);
                std::vector<StateInfo> st(10);
                for (int k = 0; k < 10; ++k) {
                    MoveList l;
                    MoveGen::generate_legal(q, l);
                    if (l.empty()) break;
                    const Move x = l[int(rng2() % l.size())];
                    line.push_back(move_to_uci(x));
                    q.do_move(x, st[k]);
                }
            }
            // every third position gets a score (the static evaluation stands in for the engine's), for the sentence
            // about compensation
            Explain::Score sc;
            if (ply % 3 == 2) { sc.known = true; sc.v = Eval::evaluate_trace(pos).total_white; }
            const std::string t = Explain::describe_position(fen, sc, line, true, true, prev_fen);
            ++positions;
            check_position_text(pos, t, err);
            if (!prev_fen.empty()) check_events(before, pos, t, err);
            if (ply % 4 == 0) {
                std::string args = "fen " + fen + " full 1 keys 1";
                if (!line.empty()) { args += " pv"; for (auto& u : line) args += " " + u; }
                check_goals(pos, Explain::handle_command("describe", args), err);
            }
            for (auto& x : err) ++g_failed[x.substr(0, x.find_first_of(":[0123456789"))];
            MoveList ml;
            MoveGen::generate_legal(pos, ml);
            if (!ml.empty()) {
                MoveList caps;
                MoveGen::generate_legal(pos, caps, true);
                const Move mv = (!caps.empty() && rng() % 2) ? caps[int(rng() % caps.size())] : ml[int(rng() % ml.size())];
                // every third move gets scores that say it keeps the evaluation, which the advice on trades needs
                const std::string e = Explain::handle_command("explain", "fen " + fen + " played " + move_to_uci(mv) + (ply % 3 == 1 ? " before cp 30 after cp 30" : ""));
                ++moves;
                std::vector<std::string> merr;
                check_move_text(pos, mv, e, merr);
                for (auto& x : merr) ++g_failed["move: " + x.substr(0, x.find_first_of(":[0123456789"))];
                if (!merr.empty() && ++bad <= 20) {
                    std::cout << "FAIL move " << move_to_uci(mv) << " in " << fen << "\n       " << e << "\n";
                    for (auto& x : merr) std::cout << "       - " << x << "\n";
                }
                if (!err.empty() && ++bad <= 20) {
                    std::cout << "FAIL " << fen << "\n       " << t << "\n";
                    for (auto& x : err) std::cout << "       - " << x << "\n";
                }
                prev_fen = fen;
                before.set_fen(fen);
                StateInfo st;
                pos.do_move(mv, st);
                Position next;
                next.set_fen(pos.to_fen());
                pos = next;
            } else {
                if (!err.empty() && ++bad <= 20) {
                    std::cout << "FAIL " << fen << "\n       " << t << "\n";
                    for (auto& x : err) std::cout << "       - " << x << "\n";
                }
                break;
            }
        }
    }
    // random endgames (as many as games * 20), described with and without a score
    {
        std::mt19937 erng(2026);
        for (int i = 0; i < games * 20; ++i) {
            const std::string fen = random_endgame(erng);
            Position pos;
            pos.set_fen(fen);
            Explain::Score sc;
            if (i % 2) { sc.known = true; sc.v = Eval::evaluate_trace(pos).total_white; }
            const std::string t = Explain::describe_position(fen, sc, {}, true, true);
            ++positions;
            std::vector<std::string> err;
            check_position_text(pos, t, err);
            for (auto& x : err) ++g_failed[x.substr(0, x.find_first_of(":[0123456789"))];
            if (!err.empty() && ++bad <= 20) {
                std::cout << "FAIL " << fen << "\n       " << t << "\n";
                for (auto& x : err) std::cout << "       - " << x << "\n";
            }
        }
    }
    long checked = 0;
    for (auto& [k, n] : g_failed) std::cout << "  wrong: " << k << " x" << n << "\n";
    for (auto& [k, n] : g_checked) checked += n;
    if (verbose) for (auto& [k, n] : g_checked) std::cout << "  " << k << ": " << n << "\n";
    if (verbose) for (auto& [k, v] : g_samples) for (auto& x : v) std::cout << "  sample " << k << ": " << x << "\n";
    std::cout << "Claims: " << positions << " positions and " << moves << " moves, " << checked << " claims checked, "
              << bad << " texts with a wrong claim.\n";
    std::cout << "Plan goals checked: " << g_goals << ".\n";
    return bad ? 1 : 0;
}

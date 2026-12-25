// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE

#include "db/posquery.hpp"

#include "core/bitboard.hpp"
#include "core/movegen.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <set>

namespace rs::db {

using namespace Bitboards;

namespace {

enum Type : uint8_t { BOOL, SET, NUM };

enum Op : uint8_t {
    // sets
    PIECES, VARIABLE, UNION, INTERSECT, COMPLEMENT, ATTACKS, ATTACKED_BY, BETWEEN, RAY, STEP, LIGHT, DARK, PIN,
    PASSED, ISOLATED, DOUBLED, CONNECTED, ANY_SET,
    // numbers
    CONST, COUNT, POWER, RANK, FILE_OF, ADD, SUB, MUL, DIV, MOD, NEGATE, ABS, MAX, MIN, MOVE_NUMBER, PLY, YEAR, ELO, SIDE, ANY_NUM,
    // yes or no
    AND, OR, NOT, IN, COMPARE, SAME, DIFFERENT, CHECK, MATE, STALEMATE, WTM, INITIAL, TERMINAL, TRUE_, FALSE_, TAG, RESULT, ALWAYS_ALL,
    // along the game
    MOVE, LINE, STEP_OF_LINE, GROUP, FIND,
};

enum : uint8_t { ANY_DIRECTION = 0xFF, ORTHOGONAL = 0x0F, DIAGONAL = 0xF0 };
constexpr int DX[8] = {0, 1, 0, -1, 1, 1, -1, -1}, DY[8] = {1, 0, -1, 0, 1, -1, -1, 1};   // up right down left ne se sw nw
constexpr Bitboard LIGHT_SQUARES = 0x55AA55AA55AA55AAULL, ALL = ~Bitboard(0);
constexpr int NO_LIMIT = 1 << 30;

// One step in a direction; what would leave the board is dropped
Bitboard step(Bitboard b, int d) {
    if (DX[d] > 0) b &= ~FileHBB; else if (DX[d] < 0) b &= ~FileABB;
    const int n = DX[d] + 8 * DY[d];
    return n > 0 ? b << n : b >> -n;
}

}  // namespace

struct PosQuery::Node {
    Op op;
    Type type;
    std::vector<int> kids;
    Bitboard squares = 0;        // PIECES
    uint16_t men = 0;            // PIECES: bit piece type + 8 for Black, bit 0 for an empty square
    int64_t a = 0, b = 0;        // numbers and ranges
    uint8_t dirs = 0;
    uint32_t flags = 0;
    std::string text{};          // TAG
    int kid(size_t i) const { return kids[i]; }
};

namespace {

// ALWAYS_ALL, ANY_SET (square and piece): flags
enum : uint32_t { TRACK = 1, EVERY = 2 };
// MOVE: flags. The sets are the kids, in the order from, to, capture; -1 where there is none.
enum : uint32_t { PREVIOUS = 1, LEGAL = 2, HOW_MANY = 4, EN_PASSANT_ONLY = 8, SHORT = 16, LONG = 32, PROMOTES = 64, GIVES_FROM = 128, GIVES_TO = 256, GIVES_CAPTURE = 512 };
// LINE: flags
enum : uint32_t { BACKWARD = 1, ONE_COLOR = 2 };
// FIND: flags as LINE, and
enum : uint32_t { NUMBERED = 4 };
// PIN: which squares it stands for
enum : uint32_t { PIN_THROUGH, PIN_FROM, PIN_TO };
// COMPARE: a
enum : int64_t { LESS, LESS_EQUAL, EQUAL, GREATER_EQUAL, GREATER, UNEQUAL };

}  // namespace

std::string QueryError::text() const {
    static constexpr const char* NAMES[] = {"none", "empty", "unexpected", "end", "unknown", "unsupported", "set", "number", "complex"};
    return std::string("query ") + NAMES[code] + ' ' + std::to_string(at + 1) + ' ' + word;
}

// ---- reading a query ----

class QueryParser {
public:
    QueryParser(std::string_view text, const PosQuery::Fold& fold) : fold_(fold) { to_ascii(text); }
    std::shared_ptr<const PosQuery> run(QueryError& err) {
        std::shared_ptr<PosQuery> q(new PosQuery);
        nodes_ = &q->nodes_;
        try {
            header();
            space();
            if (at_ >= s_.size()) fail(QueryError::EMPTY);
            q->root_ = sequence();
            if (at_ < s_.size()) fail(QueryError::UNEXPECTED);
        } catch (const QueryError& e) { err = e; return nullptr; }
        err = QueryError{};
        return q;
    }

private:
    using Node = PosQuery::Node;
    static constexpr size_t MAX_NODES = 40000;
    std::string s_;                  // the query with ASCII signs only
    std::vector<size_t> where_;      // for each byte of s_ the character of the query it came from
    const PosQuery::Fold& fold_;
    size_t at_ = 0;
    int depth_ = 0;
    std::vector<Node>* nodes_ = nullptr;
    std::vector<std::pair<std::string, int>> vars_;   // name, number
    int var_count_ = 0;

    // The signs of CQL 6.2 (♕ △ □ ∩ ∪ ≤ → ...) have older forms in ASCII
    void to_ascii(std::string_view t) {
        static const std::map<std::string_view, std::string_view> SIGNS = {
            {"♔", "K"}, {"♕", "Q"}, {"♖", "R"}, {"♗", "B"}, {"♘", "N"}, {"♙", "P"}, {"♚", "k"}, {"♛", "q"}, {"♜", "r"}, {"♝", "b"}, {"♞", "n"}, {"♟", "p"},
            {"△", "A"}, {"▲", "a"}, {"□", "_"}, {"◭", "Aa"}};
        static const std::map<std::string_view, std::string_view> WORDS = {
            {"∩", "&"}, {"∪", "|"}, {"≤", "<="}, {"≥", ">="}, {"≠", "!="}, {"→", " attacks "}, {"←", " attackedby "}, {"✵", " flip "}, {"⬓", " flipcolor "}};
        size_t character = 0;
        bool list = false, men = false;       // inside [ ], after a chess piece sign
        const auto put = [&](std::string_view x) { s_ += x; where_.insert(where_.end(), x.size(), character); };
        for (size_t i = 0; i < t.size(); ++character) {
            const unsigned char c = static_cast<unsigned char>(t[i]);
            const size_t len = std::min(t.size() - i, size_t(c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4));
            const std::string_view one = t.substr(i, len);
            i += len;
            const auto sign = SIGNS.find(one);
            if (men && sign == SIGNS.end()) { put("]"); men = false; }
            if (sign != SIGNS.end()) { if (!list && !men) { put("["); men = true; } put(sign->second); continue; }
            if (c == '[') list = true; else if (c == ']') list = false;
            const auto w = WORDS.find(one);
            put(w == WORDS.end() ? one : w->second);
        }
        if (men) put("]");
        where_.push_back(character);
    }

    [[noreturn]] void fail(QueryError::Code code) { fail(code, at_); }
    [[noreturn]] void fail(QueryError::Code code, size_t at) {
        QueryError e;
        e.code = code;
        e.at = where_[std::min(at, s_.size())];
        size_t end = at;
        const auto letter = [&](size_t k) { const unsigned char c = static_cast<unsigned char>(s_[k]); return std::isalnum(c) || c >= 0x80 || c == '_'; };
        while (end < s_.size() && letter(end)) ++end;
        if (end == at && at < s_.size()) ++end;
        if (end - at > 40) for (end = at + 40; (static_cast<unsigned char>(s_[end]) & 0xC0) == 0x80;) --end;   // whole characters
        e.word = s_.substr(std::min(at, s_.size()), end - at);
        if (code == QueryError::UNEXPECTED && at >= s_.size()) e.code = QueryError::END;
        throw e;
    }

    // ---- characters and words ----
    void space() {
        while (at_ < s_.size()) {
            if (std::isspace(static_cast<unsigned char>(s_[at_]))) ++at_;
            else if (starts("//")) while (at_ < s_.size() && s_[at_] != '\n') ++at_;
            else if (starts("/*")) { const size_t e = s_.find("*/", at_ + 2); at_ = e == std::string::npos ? s_.size() : e + 2; }
            else break;
        }
    }
    bool starts(std::string_view x) const { return s_.compare(at_, x.size(), x) == 0; }
    bool sign(std::string_view x) { space(); if (!starts(x)) return false; at_ += x.size(); return true; }
    void need(std::string_view x) { if (!sign(x)) fail(QueryError::UNEXPECTED); }
    static bool word_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; }
    // The word that begins here, without reading it. "o-o" and "o-o-o" are words too.
    std::string_view peek() {
        space();
        for (std::string_view castle : {"o-o-o", "o-o", "O-O-O", "O-O"})
            if (starts(castle) && (at_ + castle.size() >= s_.size() || !word_char(s_[at_ + castle.size()]))) return castle;
        size_t e = at_;
        while (e < s_.size() && word_char(s_[e])) ++e;
        return std::string_view(s_).substr(at_, e - at_);
    }
    bool word(std::string_view w) { if (peek() != w) return false; at_ += w.size(); return true; }
    bool digit() { space(); return at_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[at_])); }
    int64_t number() {
        if (!digit()) fail(QueryError::NEED_NUMBER);
        int64_t v = 0;
        while (at_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[at_]))) { v = std::min<int64_t>(v * 10 + (s_[at_] - '0'), NO_LIMIT); ++at_; }
        return v;
    }
    // "3", "-2" or nothing
    bool signed_number(int64_t& v) {
        space();
        const bool minus = at_ + 1 < s_.size() && s_[at_] == '-' && std::isdigit(static_cast<unsigned char>(s_[at_ + 1]));
        if (minus) ++at_;
        if (!digit()) return false;
        v = number();
        if (minus) v = -v;
        return true;
    }
    std::string quoted() {
        need("\"");
        const size_t e = s_.find('"', at_);
        if (e == std::string::npos) fail(QueryError::END, s_.size());
        std::string x = s_.substr(at_, e - at_);
        at_ = e + 1;
        return x;
    }

    // ---- nodes ----
    int add(Node n) { if (nodes_->size() >= MAX_NODES) fail(QueryError::COMPLEX); nodes_->push_back(std::move(n)); return int(nodes_->size()) - 1; }
    int add(Op op, Type t, std::vector<int> kids = {}) { Node n{op, t, std::move(kids)}; return add(std::move(n)); }
    Type type(int k) const { return (*nodes_)[size_t(k)].type; }
    int set_from(size_t at, int k) { if (type(k) != SET) fail(QueryError::NEED_SET, at); return k; }
    int set(int (QueryParser::*level)()) { space(); const size_t at = at_; return set_from(at, (this->*level)()); }
    // A set where a number is wanted counts its squares
    int as_number(size_t at, int k) {
        if (type(k) == SET) return add(COUNT, NUM, {k});
        if (type(k) != NUM) fail(QueryError::NEED_NUMBER, at);
        return k;
    }
    int number_at(int (QueryParser::*level)()) { space(); const size_t at = at_; return as_number(at, (this->*level)()); }

    struct Deeper {
        QueryParser& p;
        explicit Deeper(QueryParser& q) : p(q) { if (++p.depth_ > 120) p.fail(QueryError::COMPLEX); }
        ~Deeper() { --p.depth_; }
    };

    // ---- grammar, from the weakest binding to the strongest ----

    // cql(input x.pgn): only what does not change the search
    void header() {
        if (!word("cql")) return;
        need("(");
        while (!sign(")")) {
            if (word("input") || word("output")) {
                space();
                if (at_ < s_.size() && s_[at_] == '"') { quoted(); continue; }
                while (at_ < s_.size() && !std::isspace(static_cast<unsigned char>(s_[at_])) && s_[at_] != ')') ++at_;
            } else if (!word("silent") && !word("quiet")) fail(at_ < s_.size() ? QueryError::UNSUPPORTED : QueryError::UNEXPECTED);
        }
    }

    int sequence() {
        Deeper d(*this);
        std::vector<int> k;
        do { k.push_back(expression()); space(); } while (at_ < s_.size() && s_[at_] != '}');
        if (k.size() == 1) return k[0];
        const Type t = type(k.back());
        return add(AND, t, std::move(k));
    }

    int expression() {
        Deeper d(*this);
        std::vector<int> k{conjunction()};
        while (word("or")) k.push_back(conjunction());
        return k.size() == 1 ? k[0] : add(OR, BOOL, std::move(k));
    }
    int conjunction() {
        std::vector<int> k{negation()};
        while (word("and")) k.push_back(negation());
        return k.size() == 1 ? k[0] : add(AND, BOOL, std::move(k));
    }
    int negation() {
        Deeper d(*this);
        if (word("not")) return add(NOT, BOOL, {negation()});
        space();
        const size_t at = at_;
        const int a = relation();
        if (!word("in")) return a;
        set_from(at, a);
        return add(IN, BOOL, {a, set(&QueryParser::relation)});
    }
    int relation() {
        space();
        const size_t at = at_;
        const int a = sum();
        space();
        if (starts("<--")) return a;
        static constexpr std::pair<std::string_view, int64_t> OPS[] = {{"<=", LESS_EQUAL}, {">=", GREATER_EQUAL}, {"==", EQUAL}, {"!=", UNEQUAL}, {"<", LESS}, {">", GREATER}};
        for (const auto& [s, op] : OPS) {
            if (!sign(s)) continue;
            space();
            const size_t at2 = at_;
            const bool side = (*nodes_)[size_t(a)].op == SIDE;
            if (side) {
                const bool white = word("white");
                if ((op != EQUAL && op != UNEQUAL) || (!white && !word("black"))) fail(QueryError::UNEXPECTED);
                (*nodes_)[size_t(a)] = Node{WTM, BOOL, {}};
                (*nodes_)[size_t(a)].a = white == (op == EQUAL) ? WHITE : BLACK;
                return a;
            }
            const int b = sum();
            if (type(a) == SET && type(b) == SET && (op == EQUAL || op == UNEQUAL)) return add(op == EQUAL ? SAME : DIFFERENT, BOOL, {a, b});
            Node n{COMPARE, BOOL, {as_number(at, a), as_number(at2, b)}};
            n.a = op;
            return add(std::move(n));
        }
        if ((*nodes_)[size_t(a)].op == SIDE) fail(QueryError::UNEXPECTED);
        return a;
    }
    int sum() {
        space();
        const size_t at = at_;
        int a = product();
        while (true) {
            space();
            if (type(a) != NUM || starts("-->")) return a;
            const Op op = times("+") ? ADD : sign("-") ? SUB : AND;
            if (op == AND) return a;
            a = as_number(at, a);
            a = add(op, NUM, {a, number_at(&QueryParser::product)});
        }
    }
    // "+" or "*" as arithmetic. Before an arrow, a closing bracket or the end it says how often a part of a line repeats.
    bool times(std::string_view x) {
        const size_t back = at_;
        if (!sign(x)) return false;
        space();
        if (at_ < s_.size() && s_[at_] != ')' && s_[at_] != '}' && !starts("-->") && !starts("<--")) return true;
        at_ = back;
        return false;
    }
    int product() {
        int a = unary();
        while (type(a) == NUM) {
            space();
            const Op op = times("*") ? MUL : sign("%") ? MOD : sign("/") ? DIV : AND;
            if (op == AND) break;
            a = add(op, NUM, {a, number_at(&QueryParser::unary)});
        }
        return a;
    }
    int unary() {
        Deeper d(*this);
        space();
        if (at_ < s_.size() && s_[at_] == '-' && !starts("-->")) { ++at_; return add(NEGATE, NUM, {number_at(&QueryParser::unary)}); }
        if (sign("#")) return add(COUNT, NUM, {set(&QueryParser::set_union)});
        if (word("power")) return add(POWER, NUM, {set(&QueryParser::set_union)});
        if (word("rank")) return add(RANK, NUM, {set(&QueryParser::set_union)});
        if (word("file")) return add(FILE_OF, NUM, {set(&QueryParser::set_union)});
        if (word("abs")) return add(ABS, NUM, {number_at(&QueryParser::unary)});
        for (const auto& [w, op] : {std::pair{"max", MAX}, std::pair{"min", MIN}})
            if (word(w)) {
                need("(");
                std::vector<int> k;
                do k.push_back(number_at(&QueryParser::expression)); while (!sign(")"));
                return add(op, NUM, std::move(k));
            }
        return set_union();
    }
    int set_union() {
        space();
        const size_t at = at_;
        const int a = intersection();
        if (!sign("|")) return a;
        std::vector<int> k{set_from(at, a)};
        do k.push_back(set(&QueryParser::intersection)); while (sign("|"));
        return add(UNION, SET, std::move(k));
    }
    int intersection() {
        space();
        const size_t at = at_;
        const int a = complement();
        if (!sign("&")) return a;
        std::vector<int> k{set_from(at, a)};
        do k.push_back(set(&QueryParser::complement)); while (sign("&"));
        return add(INTERSECT, SET, std::move(k));
    }
    int complement() {
        Deeper d(*this);
        if (sign("~")) return add(COMPLEMENT, SET, {set(&QueryParser::complement)});
        space();
        const size_t at = at_;
        int a = directed();
        while (true) {
            const Op op = word("attacks") ? ATTACKS : word("attackedby") ? ATTACKED_BY : AND;
            if (op == AND) return a;
            a = add(op, SET, {set_from(at, a), set(&QueryParser::directed)});
        }
    }
    bool direction(uint8_t& dirs) {
        static constexpr std::pair<std::string_view, uint8_t> WORDS[] = {
            {"up", 1}, {"right", 2}, {"down", 4}, {"left", 8}, {"northeast", 16}, {"southeast", 32}, {"southwest", 64}, {"northwest", 128},
            {"vertical", 5}, {"horizontal", 10}, {"orthogonal", ORTHOGONAL}, {"diagonal", DIAGONAL}, {"anydirection", ANY_DIRECTION}};
        for (const auto& [w, d] : WORDS) if (word(w)) { dirs = d; return true; }
        return false;
    }
    int directed() {
        Deeper d(*this);
        uint8_t dirs = 0;
        if (direction(dirs)) {
            Node n{STEP, SET, {}};
            n.dirs = dirs;
            n.a = 1; n.b = 7;
            if (signed_number(n.a)) { n.b = n.a; signed_number(n.b); }
            if (n.a > n.b) std::swap(n.a, n.b);
            n.a = std::max<int64_t>(n.a, -7); n.b = std::min<int64_t>(n.b, 7);
            n.kids = {set(&QueryParser::directed)};
            return add(std::move(n));
        }
        if (word("light")) return add(LIGHT, SET, {set(&QueryParser::directed)});
        if (word("dark")) return add(DARK, SET, {set(&QueryParser::directed)});
        return primary();
    }

    // A piece designator: [RQ]h1-8, Pa2, k, _d4, a-h4, [a1,h8]. Lower-case a and b are pieces unless a rank or a "-"
    // follows. False when the text here is something else.
    bool designator(Node& n) {
        static constexpr std::string_view MEN = "PNBRQK";
        const auto man = [&](char c) -> uint16_t {
            if (c == '_') return 1;
            if (c == 'A') return 0x7E;
            if (c == 'a') return 0x7E00;
            const size_t k = MEN.find(char(std::toupper(static_cast<unsigned char>(c))));
            return k == MEN.npos ? 0 : uint16_t(1u << (k + 1 + (std::islower(static_cast<unsigned char>(c)) ? 8 : 0)));
        };
        const auto is_file = [&](size_t k) { return k < s_.size() && s_[k] >= 'a' && s_[k] <= 'h'; };
        const auto is_rank = [&](size_t k) { return k < s_.size() && s_[k] >= '1' && s_[k] <= '8'; };
        const auto minus = [&](size_t k) { return k < s_.size() && s_[k] == '-'; };
        size_t i = at_;
        // files and ranks from i on
        const auto squares = [&](Bitboard& out) {
            const size_t from = i;
            Bitboard files = ALL, ranks = ALL;
            if (is_file(i)) {
                int a = s_[i] - 'a', b = a;
                ++i;
                if (minus(i) && is_file(i + 1)) { b = s_[i + 1] - 'a'; i += 2; }
                if (a > b) std::swap(a, b);
                files = 0;
                for (int f = a; f <= b; ++f) files |= file_bb(File(f));
            }
            if (is_rank(i)) {
                int a = s_[i] - '1', b = a;
                ++i;
                if (minus(i) && is_rank(i + 1)) { b = s_[i + 1] - '1'; i += 2; }
                if (a > b) std::swap(a, b);
                ranks = 0;
                for (int r = a; r <= b; ++r) ranks |= rank_bb(Rank(r));
            }
            if (i == from) return false;
            out |= files & ranks;
            return true;
        };
        // [a1,h1,c-d4]
        const auto list = [&](Bitboard& out) {
            const size_t from = i;
            if (i >= s_.size() || s_[i] != '[') return false;
            do { ++i; if (!squares(out)) { i = from; return false; } } while (i < s_.size() && s_[i] == ',');
            if (i < s_.size() && s_[i] == ']') { ++i; return true; }
            i = from;
            return false;
        };
        const auto ends = [&] { return i >= s_.size() || !word_char(s_[i]); };
        const auto done = [&](uint16_t men, Bitboard sq) { n = Node{PIECES, SET, {}}; n.men = men; n.squares = sq; at_ = i; return true; };
        constexpr uint16_t EVERYTHING = 0x7E7F;
        if (i >= s_.size()) return false;
        Bitboard sq = 0;
        if (s_[i] == '.') { ++i; if (squares(sq) || list(sq)) return ends() && done(EVERYTHING, sq); return ends() && done(EVERYTHING, ALL); }
        const bool file_here = is_file(i) && (is_rank(i + 1) || (minus(i + 1) && is_file(i + 2)));
        if (!file_here) {
            uint16_t men = 0;
            if (s_[i] == '[') {
                // [Rq] pieces, also [b]; anything else is a list of squares
                size_t e = i + 1;
                while (e < s_.size() && man(s_[e])) men |= man(s_[e++]);
                if (men && e < s_.size() && s_[e] == ']') i = e + 1;
                else { men = 0; if (!list(sq)) return false; }
            } else { men = man(s_[i]); if (men) ++i; }
            if (men) {
                if (!squares(sq) && !list(sq)) sq = ALL;
                return ends() && done(men, sq);
            }
            if (sq) return ends() && done(EVERYTHING, sq);
        }
        if (is_rank(i)) return false;                       // a number; the first rank is a-h1
        return squares(sq) && ends() && done(EVERYTHING, sq);
    }

    int primary() {
        Deeper d(*this);
        space();
        const size_t start = at_;
        if (sign("{")) { const int k = sequence(); need("}"); return k; }
        if (sign("(")) { const int k = expression(); need(")"); return k; }
        if (digit()) { Node n{CONST, NUM, {}}; n.a = number(); return add(std::move(n)); }
        Node man{PIECES, SET, {}};
        if (designator(man)) return add(std::move(man));
        at_ = start;
        const std::string w(peek());
        for (auto v = vars_.rbegin(); v != vars_.rend(); ++v)
            if (v->first == w) { at_ += w.size(); Node n{VARIABLE, SET, {}}; n.a = v->second; return add(std::move(n)); }
        static const std::map<std::string_view, std::pair<Op, Type>> PLAIN = {
            {"check", {CHECK, BOOL}}, {"mate", {MATE, BOOL}}, {"stalemate", {STALEMATE, BOOL}}, {"initial", {INITIAL, BOOL}}, {"terminal", {TERMINAL, BOOL}},
            {"true", {TRUE_, BOOL}}, {"false", {FALSE_, BOOL}}, {"mainline", {TRUE_, BOOL}}, {"variation", {FALSE_, BOOL}},
            {"passedpawns", {PASSED, SET}}, {"isolatedpawns", {ISOLATED, SET}}, {"doubledpawns", {DOUBLED, SET}}, {"connectedpawns", {CONNECTED, SET}},
            {"movenumber", {MOVE_NUMBER, NUM}}, {"ply", {PLY, NUM}}, {"year", {YEAR, NUM}}, {"sidetomove", {SIDE, BOOL}}};
        if (const auto p = PLAIN.find(w); p != PLAIN.end()) { at_ += w.size(); return add(p->second.first, p->second.second); }
        if (w == "wtm" || w == "btm") { at_ += 3; Node n{WTM, BOOL, {}}; n.a = w == "wtm" ? WHITE : BLACK; return add(std::move(n)); }
        if (word("between")) { need("("); const int a = set(&QueryParser::expression), b = set(&QueryParser::expression); need(")"); return add(BETWEEN, SET, {a, b}); }
        if (word("ray")) {
            Node n{RAY, SET, {}};
            n.dirs = ANY_DIRECTION;
            if (direction(n.dirs)) for (uint8_t more = 0; direction(more);) n.dirs |= more;
            need("(");
            do n.kids.push_back(set(&QueryParser::expression)); while (!sign(")"));
            if (n.kids.size() < 2) fail(QueryError::UNEXPECTED, at_ - 1);
            return add(std::move(n));
        }
        if (word("pin")) return pin();
        if (word("move")) return move();
        if (word("line")) return line();
        if (word("find")) return find();
        if (word("square") || word("piece")) return each(w == "piece");
        if (word("elo")) { Node n{ELO, NUM, {}}; n.a = word("white") ? 1 : word("black") ? 2 : 0; return add(std::move(n)); }
        if (word("player")) { Node n{TAG, BOOL, {}}; n.a = word("white") ? 1 : word("black") ? 2 : 0; n.text = fold_(quoted()); return add(std::move(n)); }
        for (const auto& [tag, k] : {std::pair{"event", 3}, std::pair{"site", 4}, std::pair{"eco", 5}})
            if (word(tag)) { Node n{TAG, BOOL, {}}; n.a = k; n.text = fold_(quoted()); return add(std::move(n)); }
        if (word("result")) {
            Node n{RESULT, BOOL, {}};
            const bool quote = sign("\"");
            n.a = sign("1/2-1/2") ? 3 : sign("1-0") ? 1 : sign("0-1") ? 2 : 0;
            if (!n.a) fail(QueryError::UNEXPECTED);
            if (quote) need("\"");
            return add(std::move(n));
        }
        if (w == "flipcolor" || w == "flip" || w == "flipvertical" || w == "fliphorizontal" || w == "rotate90" || w == "shift" || w == "shiftvertical" || w == "shifthorizontal") {
            at_ += w.size();
            return transform(w);
        }
        static const std::set<std::string_view> OTHER = {
            "rotate45", "reversecolor", "echo", "comment", "message", "sort", "loop", "while", "if", "function", "child", "parent", "position", "positionid", "currentposition",
            "ancestor", "descendant", "distance", "lca", "fen", "date", "gamenumber", "originalcomment", "tag", "str", "int", "string", "xray", "type", "colortype", "pieceid",
            "makesquare", "sqrt", "depth", "persistent", "consecutivemoves", "similarposition", "path", "focus", "dictionary", "virtualmainline", "notransform", "variations",
            "currentmove", "puremate", "idealmate", "modelmate", "eventdate", "initialposition", "hhdb", "assert"};
        fail(at_ >= s_.size() ? QueryError::UNEXPECTED : OTHER.count(w) ? QueryError::UNSUPPORTED : w.empty() ? QueryError::UNEXPECTED : QueryError::UNKNOWN);
    }

    int pin() {
        Node n{PIN, SET, {-1, -1, -1}};       // from, through, to
        bool first = true;
        while (true) {
            const int k = word("from") ? 0 : word("through") ? 1 : word("to") ? 2 : -1;
            if (k < 0) break;
            if (first) n.flags = k == 0 ? PIN_FROM : k == 2 ? PIN_TO : PIN_THROUGH;
            first = false;
            n.kids[size_t(k)] = set(&QueryParser::set_union);
        }
        return add(std::move(n));
    }

    int move() {
        Node n{MOVE, BOOL, {-1, -1, -1}};     // from, to, capture
        bool first = true;
        while (true) {
            const int k = word("from") ? 0 : word("to") ? 1 : word("capture") ? 2 : -1;
            if (k >= 0) {
                if (first) { n.flags |= k == 0 ? GIVES_FROM : k == 1 ? GIVES_TO : GIVES_CAPTURE; n.type = SET; }
                n.kids[size_t(k)] = set(&QueryParser::set_union);
            } else if (word("previous")) { n.flags |= PREVIOUS; continue; }
            else if (word("legal")) { n.flags |= LEGAL; continue; }
            else if (word("count")) { n.flags |= HOW_MANY; n.type = NUM; continue; }
            else if (word("primary")) continue;                       // every move of a main line is one
            else if (word("enpassant")) n.flags |= EN_PASSANT_ONLY;
            else if (word("castle")) n.flags |= SHORT | LONG;
            else if (word("o-o-o") || word("O-O-O")) n.flags |= LONG;
            else if (word("o-o") || word("O-O")) n.flags |= SHORT;
            else if (word("promote")) {
                space();
                const size_t at = at_;
                Node man{PIECES, SET, {}};
                if (!designator(man) || man.squares != ALL) fail(QueryError::UNEXPECTED, at);
                n.flags |= PROMOTES;
                n.men = uint16_t((man.men | man.men >> 8) & 0x7E);
            } else break;
            first = false;
        }
        if ((n.flags & HOW_MANY) && !(n.flags & LEGAL)) fail(QueryError::UNEXPECTED);
        return add(std::move(n));
    }

    // A range of numbers after line, find and the like; without one 1 to any
    bool range(Node& n) {
        n.a = 1; n.b = NO_LIMIT;
        if (!digit()) return false;
        n.a = number();
        n.b = digit() ? number() : NO_LIMIT;
        return true;
    }

    int line() {
        Node n{LINE, NUM, {}};
        n.a = 1; n.b = NO_LIMIT;
        while (true) {
            if (digit()) { n.a = number(); if (digit()) n.b = number(); }
            else if (word("singlecolor")) n.flags |= ONE_COLOR;
            else if (!word("primary") && !word("quiet") && !word("nestban")) break;
        }
        space();
        const std::string arrow = starts("<--") ? "<--" : "-->";
        if (arrow == "<--") n.flags |= BACKWARD;
        need(arrow);
        do n.kids.push_back(part(arrow)); while (sign(arrow));
        return add(std::move(n));
    }
    // A filter or a group in brackets, with how often it repeats
    int part(const std::string& arrow) {
        Deeper d(*this);
        Node n{STEP_OF_LINE, BOOL, {}};
        n.a = n.b = 1;
        space();
        const size_t start = at_, vars = vars_.size();
        const int depth = depth_;
        try { n.kids.push_back(expression()); }
        catch (const QueryError& first) {
            // "(a --> b)+" is no expression: a group of parts
            at_ = start; depth_ = depth;
            vars_.resize(vars);
            if (first.code == QueryError::COMPLEX || !sign("(")) throw;
            try {
                Node g{GROUP, BOOL, {}};
                do g.kids.push_back(part(arrow)); while (sign(arrow));
                need(")");
                n.kids.push_back(add(std::move(g)));
            } catch (const QueryError& second) { throw second.at > first.at || second.code == QueryError::COMPLEX ? second : first; }
        }
        space();
        if (starts("*") || starts("+") || starts("?")) { n.a = s_[at_] == '+'; n.b = s_[at_] == '?' ? 1 : NO_LIMIT; ++at_; }
        else if (starts("{") ) {
            const size_t back = at_++;
            const bool low = digit();
            n.a = low ? number() : 0;
            n.b = n.a;
            const bool comma = sign(",");
            if (comma) n.b = digit() ? number() : NO_LIMIT;
            if ((!low && !comma) || !sign("}")) { at_ = back; n.a = n.b = 1; }
        }
        return add(std::move(n));
    }

    int find() {
        Node n{FIND, BOOL, {}};
        n.a = 1; n.b = NO_LIMIT;
        if (word("all") || range(n)) { n.type = NUM; n.flags |= NUMBERED; }
        word("quiet");
        if (sign("<--")) n.flags |= BACKWARD;
        n.kids = {expression()};
        return add(std::move(n));
    }

    // square x in SET FILTER, square all x in SET FILTER, piece ...
    int each(bool track) {
        Node n{ANY_SET, SET, {}};
        if (word("all")) { n.flags |= EVERY; n.op = ALWAYS_ALL; n.type = BOOL; }
        if (track) n.flags |= TRACK;
        const std::string name(peek());
        if (name.empty() || std::isdigit(static_cast<unsigned char>(name[0]))) fail(QueryError::UNEXPECTED);
        { Node man{PIECES, SET, {}}; const size_t at = at_; if (designator(man)) fail(QueryError::UNEXPECTED, at); }
        at_ += name.size();
        if (!word("in")) fail(QueryError::UNEXPECTED);
        const int in = set(&QueryParser::set_union);
        n.a = var_count_++;
        vars_.push_back({name, int(n.a)});
        const int f = expression();
        vars_.pop_back();
        n.kids = {in, f};
        return add(std::move(n));
    }

    // ---- transforms: the filter and its images, joined by "or" ----
    struct Change { bool swap_colors = false; int d4 = 0; int dx = 0, dy = 0; };   // d4: bit 0 mirrors the files, bit 1 the ranks, bit 2 swaps both first

    static int turned(int d, int d4) {
        int x = DX[d], y = DY[d];
        if (d4 & 4) std::swap(x, y);
        if (d4 & 1) x = -x;
        if (d4 & 2) y = -y;
        for (int k = 0; k < 8; ++k) if (DX[k] == x && DY[k] == y) return k;
        return d;
    }
    static Bitboard turned(Bitboard b, int d4) {
        Bitboard out = 0;
        while (b) {
            const Square s = pop_lsb(b);
            int f = file_of(s), r = rank_of(s);
            if (d4 & 4) std::swap(f, r);
            if (d4 & 1) f = 7 - f;
            if (d4 & 2) r = 7 - r;
            out |= square_bb(make_square(File(f), Rank(r)));
        }
        return out;
    }
    // Whole files stay where they are when the squares move up or down, and whole ranks when they move sideways.
    static Bitboard shifted(Bitboard b, int dx, int dy) {
        const auto along = [](Bitboard x, int n, bool files) {
            Bitboard stay = 0;
            for (int k = 0; k < 8; ++k) { const Bitboard l = files ? file_bb(File(k)) : rank_bb(Rank(k)); if ((x & l) == l) stay |= l; }
            Bitboard go = x & ~stay;
            const int d = files ? (n > 0 ? 0 : 2) : (n > 0 ? 1 : 3);
            for (int k = std::abs(n); k > 0; --k) go = step(go, d);
            return stay | go;
        };
        return along(along(b, dy, true), dx, false);
    }

    // The image of a filter as a new filter; -1 when a square has left the board
    int image(int k, const Change& c) {
        if (k < 0) return k;
        Node n = (*nodes_)[size_t(k)];
        if (n.op == PIECES) {
            n.squares = shifted(turned(n.squares, c.d4), c.dx, c.dy);
            if (!n.squares) return -1;
            if (c.swap_colors) n.men = uint16_t((n.men & 1) | (n.men & 0x7E) << 8 | (n.men >> 8 & 0x7E));
        }
        if (n.dirs) { uint8_t d = 0; for (int i = 0; i < 8; ++i) if (n.dirs >> i & 1) d |= uint8_t(1u << turned(i, c.d4)); n.dirs = d; }
        // "rank x > 4" speaks of the square as it was before the board was turned, and so do light and dark
        if (n.op == RANK || n.op == FILE_OF) {
            if (c.d4 & 4) n.op = n.op == RANK ? FILE_OF : RANK;
            if (c.d4 & (n.op == RANK ? 2 : 1)) n.a = !n.a;
        }
        if ((n.op == LIGHT || n.op == DARK) && ((c.d4 & 1) != (c.d4 >> 1 & 1))) n.op = n.op == LIGHT ? DARK : LIGHT;
        if (c.swap_colors) {
            if (n.op == WTM) n.a = n.a == WHITE ? BLACK : WHITE;
            if ((n.op == RESULT || n.op == ELO || n.op == TAG) && (n.a == 1 || n.a == 2)) n.a = 3 - n.a;
        }
        for (int& kid : n.kids) { if (kid < 0) continue; kid = image(kid, c); if (kid < 0) return -1; }
        return add(std::move(n));
    }
    // The filter as text, to leave out images that are the same
    std::string spell(int k) const {
        if (k < 0) return "-";
        const Node& n = (*nodes_)[size_t(k)];
        std::string x = std::to_string(n.op) + ',' + std::to_string(n.squares) + ',' + std::to_string(n.men) + ',' + std::to_string(n.a) + ',' + std::to_string(n.b) + ',' +
                        std::to_string(n.dirs) + ',' + std::to_string(n.flags) + ',' + n.text + '(';
        for (int kid : n.kids) x += spell(kid) + ' ';
        return x + ')';
    }
    int transform(const std::string& w) {
        const int f = expression();
        std::vector<Change> all;
        const auto change = [&](bool colors, int d4, int dx, int dy) { Change c; c.swap_colors = colors; c.d4 = d4; c.dx = dx; c.dy = dy; all.push_back(c); };
        if (w == "flipcolor") change(true, 2, 0, 0);
        else if (w == "fliphorizontal") change(false, 2, 0, 0);
        else if (w == "flipvertical") change(false, 1, 0, 0);
        else if (w == "flip") for (int d = 1; d < 8; ++d) change(false, d, 0, 0);
        else if (w == "rotate90") for (int d : {5, 3, 6}) change(false, d, 0, 0);
        else for (int x = -7; x <= 7; ++x) for (int y = -7; y <= 7; ++y)
            if ((x || y) && (w == "shift" || (w == "shiftvertical" ? !x : !y))) change(false, 0, x, y);
        std::vector<int> k{f};
        std::set<std::string> seen{spell(f)};
        for (const Change& c : all) { const int i = image(f, c); if (i >= 0 && seen.insert(spell(i)).second) k.push_back(i); }
        if (k.size() == 1) return f;
        const Type t = type(f);
        return add(t == SET ? UNION : t == NUM ? ANY_NUM : OR, t, std::move(k));
    }
};

// ---- the positions of a game ----

void QueryGame::begin(Position& pos, Next next) {
    pos_ = &pos;
    next_ = std::move(next);
    snaps_.clear(); moves_.clear(); states_.clear();
    ended_ = false;
    legal_of_ = walk_at_ = -1;
    start_.clear();
    add();
}

void QueryGame::add() {
    Snap s;
    for (int t = PAWN; t <= KING; ++t) s.type[size_t(t)] = pos_->pieces(PieceType(t));
    s.color = {pos_->pieces(WHITE), pos_->pieces(BLACK)};
    s.stm = pos_->side_to_move();
    s.number = pos_->game_ply() / 2 + 1;
    snaps_.push_back(s);
}

bool QueryGame::has(int i) {
    if (i < 0) return false;
    while (int(snaps_.size()) <= i && !ended_) {
        const Move m = next_(*pos_);
        if (m == MOVE_NONE) { ended_ = true; break; }
        if (start_.empty()) start_ = pos_->to_fen();         // for legal(), before the first move
        states_.emplace_back();
        pos_->do_move(m, states_.back());
        moves_.push_back(m);
        add();
    }
    return i < int(snaps_.size());
}

const std::vector<Move>& QueryGame::legal(int i) {
    if (legal_of_ == i) return legal_;
    const Position* p = pos_;
    if (i + 1 != int(snaps_.size())) {
        if (walk_at_ < 0 || walk_at_ > i) { walk_.set_fen(start_); walk_states_.clear(); walk_at_ = 0; }
        for (; walk_at_ < i; ++walk_at_) { walk_states_.emplace_back(); walk_.do_move(moves_[size_t(walk_at_)], walk_states_.back()); }
        p = &walk_;
    }
    MoveList ml;
    MoveGen::generate_legal(*p, ml);
    legal_.assign(ml.begin(), ml.end());
    legal_of_ = i;
    return legal_;
}

// ---- asking the query ----

namespace {

struct Value { bool ok = false; Bitboard set = 0; int64_t num = 0; };

Bitboard attacks_from(const QueryGame::Snap& s, Square sq) {
    const Bitboard b = square_bb(sq);
    if (b & s.type[PAWN]) return pawn_attacks_bb(s.color[WHITE] & b ? WHITE : BLACK, sq);
    for (int t = KNIGHT; t <= KING; ++t) if (b & s.type[size_t(t)]) return attacks_bb(PieceType(t), sq, s.all());
    return 0;
}

Bitboard men_of(const QueryGame::Snap& s, uint16_t men) {
    Bitboard b = men & 1 ? ~s.all() : 0;
    for (int t = PAWN; t <= KING; ++t) {
        if (men >> t & 1) b |= s.type[size_t(t)] & s.color[WHITE];
        if (men >> (t + 8) & 1) b |= s.type[size_t(t)] & s.color[BLACK];
    }
    return b;
}

// All squares in front of the pawns of a side, on their file and the ones beside it
Bitboard fronts(Bitboard pawns, bool white) {
    Bitboard f = pawns | step(pawns, 1) | step(pawns, 3), out = 0;
    for (int k = 0; k < 7; ++k) { f = step(f, white ? 0 : 2); out |= f; }
    return out;
}

Bitboard files_of(Bitboard b) { for (int k = 0; k < 3; ++k) b |= b << (8 << k) | b >> (8 << k); return b; }

bool attacked(const QueryGame::Snap& s, Square sq, Color by) {
    const Bitboard c = s.color[by], occ = s.all();
    return (pawn_attacks_bb(~by, sq) & c & s.type[PAWN]) || (knight_attacks_bb(sq) & c & s.type[KNIGHT]) || (king_attacks_bb(sq) & c & s.type[KING]) ||
           (bishop_attacks_bb(sq, occ) & c & (s.type[BISHOP] | s.type[QUEEN])) || (rook_attacks_bb(sq, occ) & c & (s.type[ROOK] | s.type[QUEEN]));
}

}  // namespace

class QueryEval {
public:
    QueryEval(const PosQuery& q, QueryGame& g) : q_(q), g_(g) {}
    bool holds(int k, int i) {
        if (g_.stop && g_.stop->load(std::memory_order_relaxed)) return false;
        const Value v = eval(k, i);
        return q_.nodes_[size_t(k)].type == SET ? v.set != 0 : v.ok;
    }

private:
    using Node = PosQuery::Node;
    const PosQuery& q_;
    QueryGame& g_;
    struct Var { Bitboard set = 0; int since = -1; };        // since: the position in which a tracked piece stood there
    std::vector<Var> vars_;

    static Value yes(bool b) { return {b, 0, 0}; }
    static Value squares(Bitboard b) { return {b != 0, b, 0}; }
    static Value number(int64_t n) { return {true, 0, n}; }
    Bitboard set(int k, int i) { return eval(k, i).set; }

    // Where the piece that stood on `sq` in position `from` stands in position `to`; 0 when it has been captured. A pawn
    // that promotes goes on as the new piece.
    Bitboard track(Bitboard b, int from, int to) {
        if (!b) return 0;
        Square sq = lsb(b);
        for (; from < to; ++from) {
            if (!g_.has(from + 1)) return 0;
            const Move m = g_.move(from);
            if (m.type_of() == CASTLING) {
                const bool king = sq == m.from_sq(), rook = sq == m.to_sq(), right = m.to_sq() > m.from_sq();
                if (king || rook) sq = make_square(king == right ? (king ? FILE_G : FILE_D) : (king ? FILE_C : FILE_F), rank_of(sq));
            } else if (sq == m.from_sq()) sq = m.to_sq();
            else if (sq == m.to_sq() || (m.type_of() == EN_PASSANT && sq == make_square(file_of(m.to_sq()), rank_of(m.from_sq())))) return 0;
        }
        for (; from > to; --from) {
            const Move m = g_.move(from - 1);
            if (m.type_of() == CASTLING) {
                const bool right = m.to_sq() > m.from_sq();
                const Rank r = rank_of(m.from_sq());
                if (sq == make_square(right ? FILE_G : FILE_C, r)) sq = m.from_sq();
                else if (sq == make_square(right ? FILE_F : FILE_D, r)) sq = m.to_sq();
            } else if (sq == m.to_sq()) sq = m.from_sq();
        }
        return square_bb(sq);
    }

    Value eval(int k, int i) {
        const Node& n = q_.nodes_[size_t(k)];
        const QueryGame::Snap& s = g_.snap(i);
        switch (n.op) {
            // ---- sets ----
            case PIECES: return squares(men_of(s, n.men) & n.squares);
            case VARIABLE: {
                const Var& v = vars_[size_t(n.a)];
                return squares(v.since < 0 ? v.set : track(v.set, v.since, i));
            }
            case UNION: { Bitboard b = 0; for (int c : n.kids) b |= set(c, i); return squares(b); }
            case INTERSECT: { Bitboard b = ALL; for (int c : n.kids) { b &= set(c, i); if (!b) break; } return squares(b); }
            case COMPLEMENT: return squares(~set(n.kid(0), i));
            case ATTACKS: {
                Bitboard from = set(n.kid(0), i) & s.all(), out = 0;
                if (!from) return {};
                const Bitboard to = set(n.kid(1), i);
                while (to && from) { const Square sq = pop_lsb(from); if (attacks_from(s, sq) & to) out |= square_bb(sq); }
                return squares(out);
            }
            case ATTACKED_BY: {
                const Bitboard to = set(n.kid(0), i);
                Bitboard out = 0;
                if (to) for (Bitboard from = set(n.kid(1), i) & s.all(); from;) out |= attacks_from(s, pop_lsb(from));
                return squares(out & to);
            }
            case BETWEEN: {
                const Bitboard a = set(n.kid(0), i), b = set(n.kid(1), i);
                Bitboard out = 0;
                for (int d = 0; d < 8 && a && b; ++d) {
                    // squares that have a of A behind them and one of B in front, in this direction
                    Bitboard after = 0, before = 0;
                    for (Bitboard x = step(a, d); x; x = step(x, d)) after |= x;
                    for (Bitboard x = step(b, opposite(d)); x; x = step(x, opposite(d))) before |= x;
                    out |= after & before;
                }
                return squares(out);
            }
            case RAY: {
                std::vector<Bitboard> sets;
                for (int c : n.kids) { sets.push_back(set(c, i)); if (!sets.back()) return {}; }
                Bitboard out = 0;
                const Bitboard empty = ~s.all();
                for (int d = 0; d < 8; ++d) {
                    if (!(n.dirs >> d & 1)) continue;
                    Bitboard at = sets[0];
                    for (size_t j = 1; j < sets.size() && at; ++j) {
                        Bitboard reach = 0;
                        for (Bitboard x = step(at, d); x; x = step(x & empty, d)) reach |= x;
                        at = reach & sets[j];
                    }
                    out |= at;
                }
                return squares(out);
            }
            case STEP: {
                const Bitboard from = set(n.kid(0), i);
                Bitboard out = 0;
                for (int d = 0; d < 8; ++d) {
                    if (!(n.dirs >> d & 1)) continue;
                    for (int64_t r = n.a; r <= n.b; ++r) {
                        Bitboard x = from;
                        for (int64_t j = std::abs(r); j > 0; --j) x = step(x, r > 0 ? d : opposite(d));
                        out |= x;
                    }
                }
                return squares(out);
            }
            case LIGHT: return squares(set(n.kid(0), i) & LIGHT_SQUARES);
            case DARK: return squares(set(n.kid(0), i) & ~LIGHT_SQUARES);
            case PIN: return squares(pinned(n, i));
            case PASSED: {
                const Bitboard w = s.type[PAWN] & s.color[WHITE], b = s.type[PAWN] & s.color[BLACK];
                return squares((w & ~fronts(b, false)) | (b & ~fronts(w, true)));
            }
            case ISOLATED: case CONNECTED: case DOUBLED: {
                Bitboard out = 0;
                for (Color c : {WHITE, BLACK}) {
                    const Bitboard p = s.type[PAWN] & s.color[c], f = files_of(p);
                    if (n.op == DOUBLED) {
                        Bitboard above = 0, below = 0;
                        for (Bitboard x = p << 8; x; x <<= 8) above |= x;
                        for (Bitboard x = p >> 8; x; x >>= 8) below |= x;
                        out |= p & (above | below);
                    } else {
                        const Bitboard beside = p & (step(f, 1) | step(f, 3));
                        out |= n.op == CONNECTED ? beside : p & ~beside;
                    }
                }
                return squares(out);
            }
            case ANY_SET: case ALWAYS_ALL: {
                Bitboard in = set(n.kid(0), i), out = 0;
                if (n.flags & TRACK) in &= s.all();
                if (vars_.size() <= size_t(n.a)) vars_.resize(size_t(n.a) + 1);
                const Var before = vars_[size_t(n.a)];
                const Bitboard all = in;
                while (in) {
                    const Square sq = pop_lsb(in);
                    vars_[size_t(n.a)] = {square_bb(sq), n.flags & TRACK ? i : -1};
                    if (holds(n.kid(1), i)) out |= square_bb(sq);
                    else if (n.op == ALWAYS_ALL) break;
                }
                vars_[size_t(n.a)] = before;
                return n.op == ALWAYS_ALL ? yes(out == all) : squares(out);
            }

            // ---- numbers ----
            case CONST: return number(n.a);
            case COUNT: return number(popcount(set(n.kid(0), i)));
            case POWER: {
                static constexpr int WORTH[] = {0, 1, 3, 3, 5, 9, 0};
                const Bitboard b = set(n.kid(0), i);
                int64_t p = 0;
                for (int t = PAWN; t <= QUEEN; ++t) p += WORTH[t] * popcount(b & s.type[size_t(t)]);
                return number(p);
            }
            case RANK: case FILE_OF: {
                const Bitboard b = set(n.kid(0), i);
                if (popcount(b) != 1) return {};
                const int v = 1 + (n.op == RANK ? int(rank_of(lsb(b))) : int(file_of(lsb(b))));
                return number(n.a ? 9 - v : v);              // counted from the other edge in a turned filter
            }
            case ADD: case SUB: case MUL: case DIV: case MOD: {
                const Value a = eval(n.kid(0), i), b = eval(n.kid(1), i);
                if (!a.ok || !b.ok) return {};
                switch (n.op) {
                    case ADD: return number(small(a.num + b.num));
                    case SUB: return number(small(a.num - b.num));
                    case MUL: return number(small(a.num * b.num));
                    default:  return b.num ? number(n.op == DIV ? a.num / b.num : a.num % b.num) : Value{};
                }
            }
            case NEGATE: { Value a = eval(n.kid(0), i); a.num = -a.num; return a; }
            case ABS: { Value a = eval(n.kid(0), i); a.num = std::abs(a.num); return a; }
            case MAX: case MIN: case ANY_NUM: {
                Value best;
                for (int c : n.kids) {
                    const Value v = eval(c, i);
                    if (!v.ok) { if (n.op == ANY_NUM) continue; return {}; }
                    if (!best.ok || (n.op == MIN ? v.num < best.num : v.num > best.num)) best = v;
                }
                return best;
            }
            case MOVE_NUMBER: return number(s.number);
            case PLY: return number(i);
            case YEAR: return g_.tags.year > 0 ? number(g_.tags.year) : Value{};
            case ELO: {
                const int e = n.a == 1 ? g_.tags.welo : n.a == 2 ? g_.tags.belo : std::max(g_.tags.welo, g_.tags.belo);
                return e > 0 ? number(e) : Value{};
            }

            // ---- yes or no ----
            case AND: {
                Value v;
                for (int c : n.kids) { v = eval(c, i); if (q_.nodes_[size_t(c)].type == SET ? !v.set : !v.ok) return {}; }
                return n.type == BOOL ? yes(true) : v;
            }
            case OR: for (int c : n.kids) if (holds(c, i)) return yes(true); return {};
            case NOT: return yes(!holds(n.kid(0), i));
            case IN: return yes(!(set(n.kid(0), i) & ~set(n.kid(1), i)));
            case SAME: return yes(set(n.kid(0), i) == set(n.kid(1), i));
            case DIFFERENT: return yes(set(n.kid(0), i) != set(n.kid(1), i));
            case COMPARE: {
                const Value a = eval(n.kid(0), i), b = a.ok ? eval(n.kid(1), i) : Value{};
                if (!a.ok || !b.ok) return {};
                switch (n.a) {
                    case LESS: return yes(a.num < b.num);
                    case LESS_EQUAL: return yes(a.num <= b.num);
                    case EQUAL: return yes(a.num == b.num);
                    case GREATER_EQUAL: return yes(a.num >= b.num);
                    case GREATER: return yes(a.num > b.num);
                    default: return yes(a.num != b.num);
                }
            }
            case CHECK: return yes(in_check(s));
            case MATE: return yes(in_check(s) && !g_.has(i + 1) && g_.legal(i).empty());
            case STALEMATE: return yes(!g_.has(i + 1) && !in_check(s) && g_.legal(i).empty());
            case WTM: return yes(s.stm == Color(n.a));
            case INITIAL: return yes(i == 0);
            case TERMINAL: return yes(!g_.has(i + 1));
            case TRUE_: return yes(true);
            case SIDE: case FALSE_: return {};
            case TAG: {
                const QueryTags& t = g_.tags;
                const auto has = [&](const std::string& x) { return x.find(n.text) != std::string::npos; };
                switch (n.a) {
                    case 0: return yes(has(t.white) || has(t.black));
                    case 1: return yes(has(t.white));
                    case 2: return yes(has(t.black));
                    case 3: return yes(has(t.event));
                    case 4: return yes(has(t.site));
                    default: return yes(t.eco.compare(0, n.text.size(), n.text) == 0);
                }
            }
            case RESULT: return yes(g_.tags.result == n.a);

            // ---- along the game ----
            case MOVE: return move(n, i);
            case LINE: return line(n, i);
            case FIND: {
                int64_t count = 0;
                const int step = n.flags & BACKWARD ? -1 : 1;
                for (int j = i; g_.has(j); j += step) {
                    if (!holds(n.kid(0), j)) continue;
                    ++count;
                    if (!(n.flags & NUMBERED)) return yes(true);
                    if (count > n.b) break;
                }
                return {count >= n.a && count <= n.b, 0, count};
            }
            case STEP_OF_LINE: case GROUP: break;            // read by line()
        }
        return {};
    }

    static int opposite(int d) { return d < 4 ? (d + 2) % 4 : 4 + (d - 4 + 2) % 4; }
    static int64_t small(int64_t x) { return std::clamp<int64_t>(x, -(int64_t(1) << 31), int64_t(1) << 31); }
    static bool in_check(const QueryGame::Snap& s) {
        const Bitboard king = s.color[s.stm] & s.type[KING];
        return king && attacked(s, lsb(king), ~s.stm);
    }

    Bitboard pinned(const Node& n, int i) {
        const QueryGame::Snap& s = g_.snap(i);
        const Bitboard from = n.kid(0) < 0 ? s.all() : set(n.kid(0), i), through = n.kid(1) < 0 ? s.all() : set(n.kid(1), i), to = n.kid(2) < 0 ? s.type[KING] : set(n.kid(2), i);
        const Bitboard occ = s.all(), sliders = s.type[QUEEN] | s.type[ROOK] | s.type[BISHOP];
        Bitboard out = 0;
        for (Bitboard f = from & sliders; f;) {
            const Square a = pop_lsb(f);
            const Color them = s.color[WHITE] & square_bb(a) ? BLACK : WHITE;
            for (int d = 0; d < 8; ++d) {
                if (!(square_bb(a) & (s.type[QUEEN] | s.type[d < 4 ? ROOK : BISHOP]))) continue;
                Bitboard x = step(square_bb(a), d);
                while (x && !(x & occ)) x = step(x, d);
                if (!(x & s.color[them] & through)) continue;
                const Bitboard man = x;
                Bitboard behind = 0;
                for (x = step(x, d); x; x = step(x, d)) {
                    if (x & to && !(x & occ & ~s.color[them])) behind |= x;
                    if (x & occ) break;
                }
                if (behind) out |= n.flags == PIN_FROM ? square_bb(a) : n.flags == PIN_TO ? behind : man;
            }
        }
        return out;
    }

    Value move(const Node& n, int i) {
        if (n.flags & PREVIOUS) { if (i == 0) return {}; --i; }
        const bool legal = n.flags & LEGAL;
        if (!legal && !g_.has_move(i)) return {};
        const Bitboard from = n.kid(0) < 0 ? ALL : set(n.kid(0), i), to = n.kid(1) < 0 ? ALL : set(n.kid(1), i), captured = n.kid(2) < 0 ? 0 : set(n.kid(2), i);
        const Bitboard occ = g_.snap(i).all();
        Bitboard out = 0;
        std::set<std::pair<int, int>> count;
        bool any = false;
        const auto test = [&](Move m) {
            const bool castles = m.type_of() == CASTLING, right = m.to_sq() > m.from_sq();
            const Square a = m.from_sq(), b = castles ? make_square(right ? FILE_G : FILE_C, rank_of(a)) : m.to_sq();
            const Bitboard taken = castles ? 0 : m.type_of() == EN_PASSANT ? square_bb(make_square(file_of(b), rank_of(a))) : square_bb(b) & occ;
            if (!(square_bb(a) & from) || !(square_bb(b) & to) || (n.kid(2) >= 0 && !(taken & captured))) return;
            if ((n.flags & EN_PASSANT_ONLY) && m.type_of() != EN_PASSANT) return;
            if ((n.flags & (SHORT | LONG)) && !(castles && (n.flags & (right ? SHORT : LONG)))) return;
            if ((n.flags & PROMOTES) && !(m.type_of() == PROMOTION && (n.men >> m.promotion_type() & 1))) return;
            any = true;
            out |= n.flags & GIVES_FROM ? square_bb(a) : n.flags & GIVES_TO ? square_bb(b) : taken;
            if (n.flags & HOW_MANY) count.insert({a, m.to_sq()});
        };
        if (legal) { const std::vector<Move> all = g_.legal(i); for (Move m : all) test(m); }
        else test(g_.move(i));
        if (n.flags & HOW_MANY) return number(int64_t(count.size()));
        return {any, out, 0};
    }

    // The positions that can come after the parts of a line, from those where they begin. Sorted.
    std::vector<int> after(const std::vector<int>& parts, std::vector<int> at, int step) {
        for (int p : parts) {
            const Node& n = q_.nodes_[size_t(p)];
            std::vector<int> out, now = std::move(at);
            std::set<int> seen;
            if (n.a == 0) { out = now; seen.insert(now.begin(), now.end()); }
            for (int64_t times = 1; times <= n.b && !now.empty(); ++times) {
                std::vector<int> next;
                const Node& c = q_.nodes_[size_t(n.kid(0))];
                if (c.op == GROUP) next = after(c.kids, now, step);
                else for (int j : now) if (g_.has(j) && holds(n.kid(0), j)) next.push_back(j + step);
                if (times >= n.a) {
                    // a position that was reached before leads nowhere new
                    std::vector<int> fresh;
                    for (int j : next) if (seen.insert(j).second) { out.push_back(j); fresh.push_back(j); }
                    next = std::move(fresh);
                }
                now = std::move(next);
            }
            std::sort(out.begin(), out.end());
            at = std::move(out);
            if (at.empty()) break;
        }
        return at;
    }
    Value line(const Node& n, int i) {
        const int step = (n.flags & BACKWARD ? -1 : 1) * (n.flags & ONE_COLOR ? 2 : 1);
        int64_t best = 0;
        for (int j : after(n.kids, {i}, step)) {
            const int64_t length = std::abs(j - i) / std::abs(step);
            if (length >= n.a && length <= n.b) best = std::max(best, length);
        }
        return {best > 0, 0, best};
    }
};

PosQuery::PosQuery() = default;
PosQuery::~PosQuery() = default;

std::shared_ptr<const PosQuery> PosQuery::parse(std::string_view text, QueryError& err, const Fold& fold) { return QueryParser(text, fold).run(err); }

int PosQuery::find(QueryGame& game) const {
    QueryEval e(*this, game);
    for (int i = 0; game.has(i); ++i) if (e.holds(root_, i)) return i;
    return -1;
}

}  // namespace rs::db

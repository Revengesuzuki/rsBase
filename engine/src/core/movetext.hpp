// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// How the text of a PGN game is read: tags, moves, figurines and German piece letters. The database core and
// PGN::parse_string share these rules, and chess/pgn.rs in the app has the same ones.

#include "movegen.hpp"
#include "pgn.hpp"
#include "position.hpp"

#include <array>
#include <cctype>
#include <cstdint>
#include <deque>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rs::movetext {

// Reads a tag line: [Key "Value"]
inline bool parse_tag(std::string_view line, std::string& key, std::string& val) {
    size_t i = line.find('[');
    if (i == std::string_view::npos) return false;
    ++i;
    size_t k0 = i;
    while (i < line.size() && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '_')) ++i;
    if (i == k0) return false;
    key.assign(line.substr(k0, i - k0));
    size_t q = line.find('"', i);
    if (q == std::string_view::npos) return false;
    val.clear();
    for (size_t j = q + 1; j < line.size(); ++j) {
        char c = line[j];
        if (c == '\\' && j + 1 < line.size()) { val += line[++j]; continue; }
        if (c == '"') return true;
        val += c;
    }
    return true;
}

inline bool is_tag_line(std::string_view line) {
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    return i + 1 < line.size() && line[i] == '[' && std::isalpha(static_cast<unsigned char>(line[i + 1]));
}

// What the bytes of a move say about its notation: a piece letter that only German uses (D T L S), one that only English
// uses (Q R B N), or a byte outside ASCII, which may belong to a figurine.
inline constexpr uint8_t SAN_GERMAN = 1, SAN_ENGLISH = 2, SAN_WIDE = 4;
inline constexpr std::array<uint8_t, 256> SAN_CLASS = [] {
    std::array<uint8_t, 256> t{};
    for (char c : {'D', 'T', 'L', 'S'}) t[size_t(c)] = SAN_GERMAN;
    for (char c : {'Q', 'R', 'B', 'N'}) t[size_t(c)] = SAN_ENGLISH;
    for (size_t i = 128; i < 256; ++i) t[i] = SAN_WIDE;
    return t;
}();

// The piece letters K Q R B N in place of figurines. A pawn has no letter. Returns the class of the new text.
inline uint8_t from_figurines(std::string& t) {
    std::string out;
    uint8_t cls = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        const unsigned char a = t[i], b = i + 2 < t.size() ? t[i + 1] : 0, c = i + 2 < t.size() ? t[i + 2] : 0;
        if (a == 0xE2 && b == 0x99 && c >= 0x94 && c <= 0x9F) {   // U+2654 to U+265F: K Q R B N P, white and then black
            if (const char k = "KQRBN"[(c - 0x94) % 6]) out += k;
            i += 2;
        } else if (a == 0xEF && b == 0xB8 && (c == 0x8E || c == 0x8F)) i += 2;   // the variation selectors after a figurine
        else out += char(a);
    }
    t.swap(out);
    for (unsigned char c : t) cls |= SAN_CLASS[c];
    return cls;
}

// Words and signs that some programs and older files write between the moves. They are no moves.
inline bool between_moves(std::string_view t) {
    const unsigned char c = t.empty() ? 0 : t[0];
    if (c == 'N' || c == 'D') return t.size() == 1;
    if (c == 'e') return t == "ep" || t == "e.p." || t == "e.p";
    if (c != '=' && c != '+' && c != '-' && c != '#' && c < 128) return false;
    for (const char* w : {"=", "==", "\xE2\x88\x9E", "+=", "\xE2\xA9\xB2", "=+", "\xE2\xA9\xB1", "+/-", "\xC2\xB1", "-/+", "\xE2\x88\x93", "+-",
                          "+\xE2\x88\x92", "-+", "\xE2\x88\x92+", "+", "#", "++"})
        if (t == w) return true;
    return false;
}

// Takes the move number and its dots off a word: "12.", "12...Nf6". The dots may also stand alone ("2. ... Nc6") or be
// one character (U+2026).
inline void drop_number(std::string& t) {
    size_t p = 0;
    while (p < t.size() && std::isdigit(static_cast<unsigned char>(t[p]))) ++p;
    size_t d = p;
    while (d < t.size() && (t[d] == '.' || t.compare(d, 3, "\xE2\x80\xA6") == 0)) d += t[d] == '.' ? 1 : 3;
    if (d > p) t.erase(0, d);
}

// Takes "ep", "e.p" or "e.p." off a pawn capture that is written with it in one word: "exd6e.p.", "exd6ep+"
inline void drop_en_passant(std::string& t) {
    if (t.size() < 6) return;
    const size_t end = t.find_last_not_of("+#") + 1;
    for (const std::string_view w : {"e.p.", "e.p", "ep"})
        if (end > w.size() && t.compare(end - w.size(), w.size(), w) == 0) { t.erase(end - w.size(), w.size()); return; }
}

// Goes through the move text and calls on(kind, move, class) for every move ('m'), without comments, move numbers and
// NAGs and with figurines as letters. ALL: also inside variations, for their brackets and for null moves ('0');
// otherwise only the main line up to a null move. The result ends the game.
template <bool ALL, class F> void walk_moves(std::string_view text, F on) {
    size_t i = 0, n = text.size();
    while (i < n) {
        size_t e = text.find('\n', i);
        if (e == std::string_view::npos) e = n;
        std::string_view line = text.substr(i, e - i);
        if (is_tag_line(line) || line.find_first_not_of(" \t\r") == std::string_view::npos) { i = e + 1; continue; }
        break;
    }
    int depth = 0;
    std::string tok;
    uint8_t cls = 0;
    auto flush = [&]() -> bool {
        if (tok.empty()) return true;
        std::string t;
        t.swap(tok);
        uint8_t k = cls;
        cls = 0;
        if (!ALL && depth) return true;
        if (k & SAN_WIDE) k = from_figurines(t);
        size_t p = 0;
        while (p < t.size() && std::isdigit(static_cast<unsigned char>(t[p]))) ++p;
        if (p == t.size() && t != "0000") return true;    // just a number; 0000 is a null move
        drop_number(t);
        if (t.empty() || t[0] == '$') return true;
        if (t == "1-0" || t == "0-1" || t == "1/2-1/2" || t == "*") return depth > 0;
        if (t == "--" || t == "Z0" || t == "0000") { if (ALL) on('0', t, k); return ALL; }
        while (!t.empty() && (t.back() == '!' || t.back() == '?')) t.pop_back();
        drop_en_passant(t);
        if (!t.empty() && !between_moves(t)) on('m', t, k);
        return true;
    };
    for (; i < n; ++i) {
        char c = text[i];
        if (c == '{') { if (!flush()) return; size_t e = text.find('}', i); if (e == std::string_view::npos) return; i = e; continue; }
        if (c == ';') { if (!flush()) return; size_t e = text.find('\n', i); if (e == std::string_view::npos) return; i = e; continue; }
        if (c == '(' || c == ')') {
            if (!flush()) return;
            if (ALL) on(c, tok, uint8_t(0));
            if (c == '(') ++depth; else if (depth) --depth;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { if (!flush()) return; continue; }
        if (c == '$' && !flush()) return;   // "Nf3$1"
        tok += c;
        cls |= SAN_CLASS[static_cast<unsigned char>(c)];
    }
    flush();
}

// A move of the game text. PGN::san_to_move takes a capital it does not know for a pawn ("Sf3" would be f3); here the
// move is unreadable.
inline Move read_san(const Position& pos, const std::string& san) {
    constexpr uint32_t KNOWN = 1u << ('K' - 'A') | 1u << ('Q' - 'A') | 1u << ('R' - 'A') | 1u << ('B' - 'A') | 1u << ('N' - 'A') | 1u << ('O' - 'A') | 1u << ('P' - 'A');
    const unsigned c = unsigned(san.empty() ? 0 : san[0]) - 'A';
    if (c < 26 && !(KNOWN >> c & 1)) return MOVE_NONE;
    const Move m = PGN::san_to_move(pos, san);
    if (m != MOVE_NONE || c < 26) return m;
    // both squares, as in UCI ("g1f3", "e1g1")
    if (san.size() >= 4 && san[0] >= 'a' && san[0] <= 'h' && san[1] >= '1' && san[1] <= '8' && san[2] >= 'a' && san[2] <= 'h') {
        const std::string uci = san.substr(0, san.find_last_not_of("+#") + 1);
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        for (Move x : ml) if (pos.is_uci(x, uci)) return x;
        return m;
    }
    const size_t k = san.find_last_not_of("+#");   // a promotion without its sign: "a8Q", or a figurine behind the square
    if (k == std::string::npos || k < 2 || !(SAN_CLASS[static_cast<unsigned char>(san[k])] & SAN_ENGLISH) || (san[k - 1] != '1' && san[k - 1] != '8')) return m;
    return PGN::san_to_move(pos, san.substr(0, k) + '=' + san.substr(k));
}

inline void to_english(std::string& san) {
    for (char& c : san) c = c == 'D' ? 'Q' : c == 'T' ? 'R' : c == 'L' ? 'B' : c == 'S' ? 'N' : c;
}

// Keeps the en passant square of a FEN only if a capture is possible, so that the key matches the app's FEN and
// do_move
inline bool set_normalized(Position& pos, const std::string& fen) {
    if (!pos.set_fen(fen)) return false;
    if (pos.ep_square() == SQ_NONE) return true;
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (Move m : ml) if (m.type_of() == EN_PASSANT) return true;
    std::istringstream ss(fen);
    std::string parts[6];
    for (auto& p : parts) ss >> p;
    std::string f = parts[0] + ' ' + parts[1] + ' ' + parts[2] + " - " + (parts[4].empty() ? "0" : parts[4]) + ' ' + (parts[5].empty() ? "1" : parts[5]);
    return pos.set_fen(f);
}

// Does the game read from start to end with German piece letters, variations included? One letter that only English uses
// is enough for no, so the two are never mixed.
inline bool reads_in_german(std::string_view text) {
    std::string fen = Position::START_FEN, key, val;
    for (size_t i = 0; i < text.size(); ) {
        const size_t e = std::min(text.find('\n', i), text.size());
        const std::string_view line = text.substr(i, e - i);
        if (is_tag_line(line)) { if (parse_tag(line, key, val) && key == "FEN") fen = val; }
        else if (line.find_first_not_of(" \t\r") != std::string_view::npos) break;
        i = e + 1;
    }
    Position pos, before;   // before: the position before the last move, where a variation starts
    if (!set_normalized(pos, fen)) return false;
    before = pos;
    const bool variations = text.find('(') != std::string_view::npos;
    std::vector<std::pair<Position, Position>> stack;
    std::deque<StateInfo> states;
    bool ok = true;
    walk_moves<true>(text, [&](char kind, std::string& t, uint8_t cls) {
        if (!ok) return;
        if (kind == '(') { stack.emplace_back(before, pos); pos = before; return; }
        if (kind == ')') { if (!stack.empty()) { before = stack.back().first; pos = stack.back().second; stack.pop_back(); } return; }
        if (cls & SAN_ENGLISH) { ok = false; return; }
        Move m = MOVE_NONE;
        if (kind == '0') ok = !pos.in_check();
        else { to_english(t); m = read_san(pos, t); ok = m != MOVE_NONE; }
        if (!ok) return;
        if (variations) before = pos;
        states.emplace_back();
        if (kind == '0') pos.do_null_move(states.back()); else pos.do_move(m, states.back());
    });
    return ok;
}

// SAN moves of the main line, up to a null move, with English piece letters. The same rules as in the app (chess/pgn.rs):
// figurines are always read. A move with D T L S cannot be read in English; the letters are taken as German when the whole
// game then reads from start to end.
inline void mainline_sans(std::string_view text, std::vector<std::string>& out) {
    out.clear();
    uint8_t all = 0;
    walk_moves<false>(text, [&](char, std::string& t, uint8_t cls) { all |= cls; out.push_back(std::move(t)); });
    if ((all & (SAN_GERMAN | SAN_ENGLISH)) == SAN_GERMAN && reads_in_german(text)) for (auto& s : out) to_english(s);
}

} // namespace rs::movetext

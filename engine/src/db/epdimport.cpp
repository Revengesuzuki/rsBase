// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Reads lists of positions: EPD (Extended Position Description, part of the PGN standard of 1994), one position on each
// line with fields such as  bm Nf3; id "WAC.001"; c0 "a note";  and plain lists of FENs. Test suites for engines come in
// this form. Each position becomes a game that starts from it. The best move is its first move, other good moves and
// moves to avoid are variations.
#include "db/cbgame.hpp"

#include "core/movetext.hpp"

#include <charconv>
#include <string_view>

namespace rs::db::cb {
namespace {

struct Field { std::string name; std::vector<std::string> values; };

// The four parts of a FEN that an EPD line begins with; at moves behind them. The other two are optional.
bool take_position(std::string_view line, size_t& at, std::string& fen) {
    const auto word = [&](size_t from, size_t& end) {
        const size_t a = line.find_first_not_of(" \t", from);
        if (a == line.npos) { end = line.size(); return std::string_view(); }
        end = std::min(line.find_first_of(" \t;", a), line.size());
        return line.substr(a, end - a);
    };
    fen.clear();
    for (int i = 0; i < 4; ++i) {
        const std::string_view w = word(at, at);
        if (w.empty()) return false;
        (fen += i ? " " : "") += w;
    }
    for (int i = 0; i < 2; ++i) {   // the clocks, in a FEN
        size_t end = 0;
        const std::string_view w = word(at, end);
        if (w.empty() || w.size() > 5 || w.find_first_not_of("0123456789") != w.npos) break;
        (fen += ' ') += w;
        at = end;
    }
    return true;
}

// "bm Nf3 Qd2; id \"a; b\";" as fields. The last one may lack its semicolon.
std::vector<Field> take_fields(std::string_view s) {
    std::vector<Field> out;
    Field f;
    std::string w;
    bool quoted = false, open = false;
    const auto end_word = [&] {
        if (!open) return;
        if (f.name.empty()) f.name = w; else f.values.push_back(w);
        w.clear();
        open = false;
    };
    for (const char c : s) {
        if (c == '"') { if (quoted) end_word(); else { end_word(); open = true; } quoted = !quoted; }
        else if (quoted) w += c;
        else if (c == ';') { end_word(); if (!f.name.empty()) out.push_back(std::move(f)); f = {}; }
        else if (c == ' ' || c == '\t') end_word();
        else { w += c; open = true; }
    }
    end_word();
    if (!f.name.empty()) out.push_back(std::move(f));
    return out;
}

bool number(const std::string& s, int& v) {
    const size_t from = !s.empty() && s[0] == '+' ? 1 : 0;
    const auto r = std::from_chars(s.data() + from, s.data() + s.size(), v);
    return r.ec == std::errc() && r.ptr == s.data() + s.size() && s.size() > from;
}

// Castling with a king or a rook that does not stand where a usual game has it
bool castles_like_960(const Position& pos) {
    for (const int right : {WHITE_OO, WHITE_OOO, BLACK_OO, BLACK_OOO}) {
        if (!(pos.castling_rights() & right)) continue;
        const Color c = right == WHITE_OO || right == WHITE_OOO ? WHITE : BLACK;
        if (file_of(pos.king_square(c)) != FILE_E || file_of(pos.castling_rook_square(right)) != (right == WHITE_OO || right == BLACK_OO ? FILE_H : FILE_A)) return true;
    }
    return false;
}

} // namespace

bool is_positions(const std::string& ext) { return ext == ".epd" || ext == ".fen"; }

bool import_positions(const fs::path& main, GameTaker& sink, CbReport& rep, std::string& err, const CbProgress& progress) {
    std::error_code ec;
    const uint64_t total = fs::file_size(main, ec);
    std::ifstream in(main, std::ios::binary);
    if (ec || !in) { err = "The file cannot be read."; return false; }
    rep.format = lower(u8(main.extension())) == ".fen" ? "FEN" : "EPD";
    const std::string name = u8(main.stem());
    const auto lose = [&](const char* what, uint64_t line) {
        ++rep.lost[what];
        std::vector<uint64_t>& v = rep.examples[what];
        if (v.size() < 20 && (v.empty() || v.back() != line)) v.push_back(line);
    };

    std::string line, fen;
    uint64_t done = 0, count = 0;
    for (uint64_t no = 1; std::getline(in, line); ++no) {
        done += line.size() + 1;
        if (progress && no % 1024 == 1) progress(std::min(done, total), total, false);
        if (no == 1 && line.compare(0, 3, "\xef\xbb\xbf") == 0) line.erase(0, 3);
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line.size() > 65536 || line.find('\0') != line.npos) { err = "This file holds no list of positions."; return false; }
        if (!valid_utf8(line)) line = to_utf8(line, Cp::Western);
        size_t at = 0;
        Position pos;
        if (!take_position(line, at, fen) || !movetext::set_normalized(pos, fen)) { lose("lines that hold no position", no); continue; }

        Game g;
        std::vector<Move> best, avoid, line_moves;
        int score = 0, mate = 0, value = 0;
        bool scored = false;
        std::string clocks[2];
        for (const Field& f : take_fields(std::string_view(line).substr(at))) {
            const std::string first = f.values.empty() ? "" : f.values[0];
            if (f.name == "bm" || f.name == "am") {
                for (const std::string& san : f.values) {
                    const Move m = movetext::read_san(pos, san.substr(0, san.find_last_not_of("!?,") + 1));
                    std::vector<Move>& to = f.name == "bm" ? best : avoid;
                    if (m == MOVE_NONE) lose("notes on moves that could not be read", no);
                    else if (std::find(to.begin(), to.end(), m) == to.end()) to.push_back(m);
                }
            } else if (f.name == "pv" || f.name == "sv") {
                Position p(pos);
                if (f.name == "pv") for (const std::string& san : f.values) {
                    const Move m = movetext::read_san(p, san);
                    if (m == MOVE_NONE) { lose("notes on moves that could not be read", no); break; }
                    line_moves.push_back(m);
                    p.do_move_internal(m);
                }
            } else if (f.name == "id") g.white = first;
            else if (f.name.size() == 2 && f.name[0] == 'c' && f.name[1] >= '0' && f.name[1] <= '9') {
                std::string text;
                for (const std::string& v : f.values) (text += text.empty() ? "" : " ") += v;
                if (!text.empty()) g.note(0).before.push_back({"", text});
            } else if (f.name == "ce" && number(first, value) && std::abs(value) < 30000) { score = value; scored = true; }
            else if (f.name == "dm" && number(first, value) && value > 0 && value < 1000) mate = value;
            else if (f.name == "hmvc" && number(first, value) && value >= 0) clocks[0] = first;
            else if (f.name == "fmvn" && number(first, value) && value > 0) clocks[1] = first;
            else lose("annotations of an unknown kind", no);
        }
        if (!clocks[0].empty() || !clocks[1].empty()) {
            fen = pos.to_fen();
            fen.resize(fen.rfind(' ', fen.rfind(' ') - 1) + 1);
            pos.set_fen(fen + (clocks[0].empty() ? "0" : clocks[0]) + ' ' + (clocks[1].empty() ? "1" : clocks[1]));
        }

        // The line that is given goes behind its first move. Without a best move it is the main line.
        if (best.empty() && !line_moves.empty() && std::find(avoid.begin(), avoid.end(), line_moves[0]) == avoid.end()) best.push_back(line_moves[0]);
        const bool white = pos.side_to_move() == WHITE;
        const auto add = [&](Move m, uint8_t nag, bool with_eval) {
            Position p(pos);
            int node = g.add(0, PGN::move_to_san(p, m));
            if (nag) g.note(node).nag[0] = nag;
            if (with_eval && mate > 1) g.note(node).eval = (white ? "#" : "#-") + std::to_string(mate - 1);
            else if (with_eval && !mate && scored) {
                char buf[16];
                std::snprintf(buf, sizeof buf, "%.2f", (white ? score : -score) / 100.0);
                g.note(node).eval = buf;
            }
            p.do_move_internal(m);
            if (line_moves.empty() || line_moves[0] != m) return;
            for (size_t i = 1; i < line_moves.size(); ++i) {
                node = g.add(node, PGN::move_to_san(p, line_moves[i]));
                p.do_move_internal(line_moves[i]);
            }
        };
        for (const Move m : best) add(m, 1, m == best[0]);
        for (const Move m : avoid) add(m, 2, false);

        ++count;
        g.fen = pos.to_fen();
        g.start_ply = pos.game_ply();
        g.chess960 = castles_like_960(pos);
        g.event = name;
        g.round = std::to_string(no);
        if (g.white.empty()) g.white = name + ' ' + g.round;
        CbReport one;
        one.setups = 1;
        one.chess960 = g.chess960;
        // the key of an earlier import: the position, because a line has no number that lasts
        if (!sink.add(g, hash_bytes(g.fen.data(), g.fen.size(), 0), 0, one)) { err = "Writing the PGN file failed (is the disk full?)."; return false; }
    }
    rep.records = count;
    if (!count) { err = "This file holds no list of positions."; return false; }
    if (progress) progress(total, total, false);
    return true;
}

} // namespace rs::db::cb

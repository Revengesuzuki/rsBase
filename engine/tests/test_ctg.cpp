// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Tests for the reader of ChessBase opening books (src/book/ctg.cpp).
//
// There is one real file to test against, a four-position book written by the ctgexporter tool; its only data page
// is included below. Everything else is a book this test writes itself, with the reader's own encoding of positions
// and a search for the byte of each move, so it checks that reading is the reverse of writing and that the walk,
// the weights and the handling of damaged files are right. It cannot show that a large book from ChessBase reads
// correctly; `test_ctg <book.ctg>` prints what the reader finds in one.
#include "../src/book/ctg.hpp"
#include "../src/book/polyglot.hpp"
#include "../src/core/bitboard.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/pgn.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/rsdb.hpp"

#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace rs;
using Book::CtgBook;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

// The data page of examples/simple.ctg from github.com/sshivaji/ctgexporter (234 bytes in use): the start position
// with 1.e4 and 1.d4, the positions after each, and the one after 1.d4 d5.
static const char* SAMPLE_PAGE =
    "000400ea"
    "56b60f7960f3a60f58b078e0c721a60f5960f3b60f7f" "01" "000001000000000000000000000000000000000000000000000000000000000000"
    "56b60f7960f3a60f58b078e0c1e1a60f5960f3b60f7f" "055fe0e6e0" "000002000000000000000000000000000000000000000000000000000000000000"
    "56b60f7960f3a60f58b1c8e0c1e1a60f5960f3b60f7f" "03e6e0" "000001000000000000000000000000000000000000000000000000000000000000"
    "56b60f7960f3a60f588dc8e0c1e1a60f5960f3b60f7f" "01" "000001000000000000000000000000000000000000000000000000000000000000";

static std::vector<uint8_t> unhex(const std::string& s) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(uint8_t(std::stoi(s.substr(i, 2), nullptr, 16)));
    return out;
}

static std::string hex(const std::vector<uint8_t>& v) {
    std::string s;
    char b[3];
    for (uint8_t c : v) { std::snprintf(b, 3, "%02x", c); s += b; }
    return s;
}

// ---- a writer for test books ----

struct Stats { uint32_t games = 0, stm_wins = 0, stm_losses = 0, draws = 0; uint8_t colour = 0; };

struct Writer {
    struct Pos { std::vector<uint8_t> sig; std::vector<std::pair<uint8_t, uint8_t>> moves; Stats stats; };
    std::vector<Pos> list;
    std::map<std::string, size_t> at;

    Pos& entry(const Position& pos, bool with_ep = false) {
        const auto sig = CtgBook::signature(pos, with_ep);
        const std::string k(sig.begin(), sig.end());
        auto it = at.find(k);
        if (it == at.end()) { it = at.emplace(k, list.size()).first; list.push_back({sig, {}, {}}); }
        return list[it->second];
    }

    static int byte_of(const Position& pos, Move m) {
        for (int b = 0; b < 256; ++b) if (CtgBook::decode_move(pos, uint8_t(b)) == m) return b;
        return -1;
    }

    // Adds a line from the start position: SAN moves, each optionally followed by a mark ("e4!", "Qh5?"). Returns
    // false when a move cannot be written.
    bool line(const std::string& text, const std::string& fen = Position::START_FEN) {
        Position pos;
        pos.set_fen(fen);
        std::deque<StateInfo> st;
        entry(pos).stats.games += 1;
        std::istringstream in(text);
        for (std::string tok; in >> tok; ) {
            uint8_t mark = 0;
            if (tok.size() > 2 && tok.substr(tok.size() - 2) == "!!") { mark = 3; tok.resize(tok.size() - 2); }
            else if (tok.size() > 2 && tok.substr(tok.size() - 2) == "??") { mark = 4; tok.resize(tok.size() - 2); }
            else if (tok.back() == '!') { mark = 1; tok.pop_back(); }
            else if (tok.back() == '?') { mark = 2; tok.pop_back(); }
            const Move m = PGN::san_to_move_reference(pos, tok);
            if (m == MOVE_NONE) return false;
            const int b = byte_of(pos, m);
            if (b < 0) return false;
            Pos& e = entry(pos);
            bool have = false;
            for (auto& mv : e.moves) if (mv.first == b) { have = true; if (mark) mv.second = mark; }
            if (!have) e.moves.emplace_back(uint8_t(b), mark);
            st.emplace_back();
            pos.do_move(m, st.back());
            entry(pos).stats.games += 1;
        }
        return true;
    }

    Stats& stats_after(const std::string& text) {
        Position pos;
        pos.set_fen(Position::START_FEN);
        std::deque<StateInfo> st;
        std::istringstream in(text);
        for (std::string tok; in >> tok; ) { st.emplace_back(); pos.do_move(PGN::san_to_move_reference(pos, tok), st.back()); }
        return entry(pos).stats;
    }

    std::vector<uint8_t> file() const {
        std::vector<uint8_t> out(4096, 0);
        std::vector<uint8_t> page(4096, 0);
        size_t used = 4, count = 0;
        auto flush = [&] {
            page[0] = uint8_t(count >> 8); page[1] = uint8_t(count);
            page[2] = uint8_t(used >> 8); page[3] = uint8_t(used);
            out.insert(out.end(), page.begin(), page.end());
            std::fill(page.begin(), page.end(), 0);
            used = 4; count = 0;
        };
        for (const Pos& p : list) {
            const size_t need = p.sig.size() + 1 + 2 * p.moves.size() + 33;
            if (used + need > 4096) flush();
            std::copy(p.sig.begin(), p.sig.end(), page.begin() + used);
            used += p.sig.size();
            page[used++] = uint8_t(1 + 2 * p.moves.size());
            for (auto [b, mark] : p.moves) { page[used++] = b; page[used++] = mark; }
            auto put24 = [&](uint32_t v) { page[used++] = uint8_t(v >> 16); page[used++] = uint8_t(v >> 8); page[used++] = uint8_t(v); };
            put24(p.stats.games); put24(p.stats.stm_wins); put24(p.stats.stm_losses); put24(p.stats.draws);
            used += 18;
            page[used++] = p.stats.colour;
            used += 2;
            ++count;
        }
        flush();
        return out;
    }
};

static void write(const fs::path& p, const std::vector<uint8_t>& d) { std::ofstream o(p, std::ios::binary); o.write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size())); }

static Position after(const std::string& text) {
    static std::deque<StateInfo> st;
    Position pos;
    pos.set_fen(Position::START_FEN);
    std::istringstream in(text);
    for (std::string tok; in >> tok; ) { st.emplace_back(); pos.do_move(PGN::san_to_move_reference(pos, tok), st.back()); }
    Position copy;
    copy.set_fen(pos.to_fen());
    return copy;
}

static std::string sans(const CtgBook& b, const Position& pos) {
    std::string s;
    for (const auto& m : b.moves(pos)) s += (s.empty() ? "" : " ") + (m.move == MOVE_NONE ? std::string("??") : PGN::move_to_san(pos, m.move));
    return s;
}

static std::string pe(const std::string& s) {
    std::string e;
    for (unsigned char c : s) { if (std::isalnum(c) || c == '.' || c == '_' || c == '-') e += char(c); else { char b[4]; std::snprintf(b, 4, "%%%02X", c); e += b; } }
    return e;
}

static std::string field(const std::string& out, int id, const std::string& type, const std::string& key, size_t at) {
    std::istringstream ss(out);
    for (std::string line; std::getline(ss, line); ) {
        std::vector<std::string> f;
        std::string cur;
        for (char c : line) { if (c == '\t') { f.push_back(cur); cur.clear(); } else cur += c; }
        f.push_back(cur);
        if (f.size() > at && f[0] == std::to_string(id) && f[1] == type && (key.empty() || (f.size() > 2 && f[2] == key))) return f[at];
    }
    return "?";
}

static int show(const char* file) {
    CtgBook b;
    std::string err;
    if (!b.open(fs::path(file), err)) { std::cerr << err << "\n"; return 1; }
    std::cout << b.pages() << " pages, " << b.entries() << " positions in the file\n";
    Position pos;
    pos.set_fen(Position::START_FEN);
    for (const auto& m : b.moves(pos))
        std::cout << "  " << (m.move == MOVE_NONE ? std::string("??") : PGN::move_to_san(pos, m.move)) << "  games " << m.games << "  +" << m.wins << " =" << m.draws << " -" << m.losses
                  << (m.green ? "  green" : "") << (m.red ? "  red" : "") << (m.mark ? "  mark " + std::to_string(m.mark) : "") << "\n";
    std::vector<Book::PolyglotEntry> out;
    Book::CtgReport r;
    b.to_polyglot(out, r);
    std::cout << r.positions << " positions and " << r.moves << " moves reached from the start (" << r.reached << " of the file's entries), longest line " << r.deepest << " plies, " << r.unreadable
              << " unreadable move bytes, " << r.damaged << " damaged pages" << (r.cut ? ", stopped at the limit" : "") << "\n";
    return 0;
}

int main(int argc, char** argv) {
    Bitboards::init();
    Zobrist::init();
    if (argc > 1) return show(argv[1]);
    const fs::path dir = fs::temp_directory_path() / "rs_ctg_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);

    // ---- the real sample ----
    {
        Position start;
        start.set_fen(Position::START_FEN);
        CHECK(hex(CtgBook::signature(start, false)) == "56b60f7960f3a60f58b078e0c1e1a60f5960f3b60f7f", "the start position is written as in the real file");
        CHECK(hex(CtgBook::signature(after("e4"), false)) == "56b60f7960f3a60f58b078e0c721a60f5960f3b60f7f", "after 1.e4, seen from Black's side");
        CHECK(hex(CtgBook::signature(after("d4 d5"), false)) == "56b60f7960f3a60f588dc8e0c1e1a60f5960f3b60f7f", "after 1.d4 d5");
        std::vector<uint8_t> file(4096, 0), page = unhex(SAMPLE_PAGE);
        page.resize(4096, 0);
        file.insert(file.end(), page.begin(), page.end());
        write(dir / "simple.ctg", file);
        CtgBook b;
        std::string err;
        CHECK(b.open(dir / "simple.ctg", err) && b.pages() == 1 && b.entries() == 4, "the sample opens: one page, four positions");
        CHECK(sans(b, start) == "e4 d4", "its start position has 1.e4 and 1.d4");
        CHECK(sans(b, after("d4")) == "d5" && sans(b, after("e4")).empty() && b.has(after("e4")), "1.d4 d5 is in it; after 1.e4 the book ends");
        const auto mv = b.moves(start);
        CHECK(mv.size() == 2 && mv[0].games == 1 && mv[1].games == 1, "each first move has one game");
        std::vector<Book::PolyglotEntry> out;
        Book::CtgReport r;
        b.to_polyglot(out, r);
        CHECK(r.positions == 2 && r.moves == 3 && r.unreadable == 0 && r.damaged == 0 && r.deepest == 1, "the walk finds two positions with three moves");
    }

    // ---- every move byte and its move ----
    {
        // each legal move of a set of positions has exactly one byte, promotions to the queen only
        const char* fens[] = {
            Position::START_FEN,
            "r3k2r/pppq1ppp/2npbn2/2b1p3/2B1P3/2NPBN2/PPPQ1PPP/R3K2R w KQkq - 0 8",
            "r3k2r/pppq1ppp/2npbn2/2b1p3/2B1P3/2NPBN2/PPPQ1PPP/R3K2R b KQkq - 0 8",
            "8/P4k2/8/3pP3/8/8/5K2/8 w - d6 0 1",
            "4k3/8/8/8/3Pp3/8/p7/2K5 b - d3 0 1",
            "3QQ3/8/8/1k6/8/5K2/Q7/8 w - - 0 1",
            "8/8/1k6/8/8/2K5/8/R6R w - - 0 1"};
        int moves = 0, without = 0, doubled = 0;
        for (const char* fen : fens) {
            Position pos;
            pos.set_fen(fen);
            MoveList legal;
            MoveGen::generate_legal(pos, legal);
            for (Move m : legal) {
                if (m.type_of() == PROMOTION && m.promotion_type() != QUEEN) continue;
                int n = 0;
                for (int b = 0; b < 256; ++b) n += CtgBook::decode_move(pos, uint8_t(b)) == m;
                ++moves;
                without += n == 0;
                doubled += n > 1;
            }
        }
        CHECK(moves > 150 && without == 0, "every legal move has a byte (" + std::to_string(without) + " of " + std::to_string(moves) + " without)");
        CHECK(doubled == 0, "and only one");
    }

    // ---- a book written here ----
    Writer w;
    bool written = true;
    written &= w.line("e4 e5 Nf3 Nc6 Bb5 a6 Ba4 Nf6 O-O Be7 Re1 b5 Bb3 d6 c3 O-O h3");
    written &= w.line("e4 e5 Nf3 Nc6 Bc4 Bc5 c3 Nf6 d4 exd4 cxd4 Bb4+ Nc3 Nxe4 O-O");
    written &= w.line("e4 c5 Nf3 d6 d4 cxd4 Nxd4 Nf6 Nc3 a6 Be3 e5 Nb3 Be6 f3 Be7 Qd2 O-O O-O-O");
    written &= w.line("e4 e5 Qh5? Nc6 Bc4 g6 Qf3 Nf6");
    written &= w.line("d4! d5 c4 e6 Nc3 Nf6 Bg5 Be7 e3 O-O Nf3 h6 Bh4 b6");
    written &= w.line("d4 Nf6 c4 e6 Nf3 b6 g3 Ba6 b3 Bb4+ Bd2 Be7");
    written &= w.line("e4 e6 d4 d5 e5 c5 c3 Nc6 Nf3 Qb6 a3 c4");            // a transposition target below
    written &= w.line("d4 e6 e4 d5 e5 c5 c3 Nc6 Nf3 Qb6 a3 Nh6");            // reaches the French by another order
    written &= w.line("e4 d5 exd5 Qxd5 Nc3 Qa5 d4 c6 Nf3 Nf6 Bc4 Bf5 Bd2 e6 Nd5 Qd8 Nxf6+ gxf6");
    written &= w.line("e4 e5 f4 exf4 Nf3 g5 h4 g4 Ne5 d6 Nxg4 Be7 d4 Bxh4+ Nf2 Qg5");
    // en passant that can be taken, and a king that has walked to the queen's side without castling rights
    written &= w.line("e4 Nf6 e5 d5 exd6 exd6 d4 Be7 Nf3 O-O");
    written &= w.line("e4 e5 Ke2 Ke7 Kd3 Kd6 Kc3 Kc6 Kb3 Kb6 Nf3 Nf6 Nc3 Nc6 d4 d5");
    // a pawn that queens
    written &= w.line("e4 d5 exd5 c6 dxc6 Nf6 cxb7 Nbd7 bxa8=Q Qc7 Qxa7");
    CHECK(written, "the test book could be written");
    // many more positions, so that the file has several pages
    {
        std::mt19937 rng(7);
        for (int g = 0; g < 400; ++g) {
            Position pos;
            pos.set_fen(Position::START_FEN);
            std::string text;
            std::deque<StateInfo> st;
            for (int ply = 0; ply < 24; ++ply) {
                MoveList legal;
                MoveGen::generate_legal(pos, legal);
                if (legal.empty()) break;
                Move m = legal[int(rng() % uint32_t(legal.size()))];
                if (m.type_of() == PROMOTION && m.promotion_type() != QUEEN) break;
                text += PGN::move_to_san(pos, m) + " ";
                st.emplace_back();
                pos.do_move(m, st.back());
            }
            written &= w.line(text);
        }
        CHECK(written, "400 random lines could be written");
    }
    // colours and results: 1.e4 e5 2.Nf3 is green, 2.f4 red; 1.d4 has 30 games with 15 wins for White
    w.stats_after("e4 e5 Nf3").colour = 0x80;
    w.stats_after("e4 e5 f4").colour = 0x40;
    w.stats_after("e4 e5 Nf3").games = 50;
    w.stats_after("e4 e5 Qh5").games = 9;
    w.stats_after("e4 e5 f4").games = 20;
    w.stats_after("e4 e5 Ke2").games = 3;
    { Stats& s = w.stats_after("d4"); s.games = 30; s.stm_losses = 15; s.stm_wins = 5; s.draws = 10; }
    w.stats_after("e4").games = 70000;
    w.stats_after("Nf3").games = 0;
    const std::vector<uint8_t> book_bytes = w.file();
    write(dir / "book.ctg", book_bytes);

    CtgBook book;
    std::string err;
    CHECK(book.open(dir / "book.ctg", err) && book.pages() >= 3 && book.entries() == w.list.size(), "the book opens with all its positions on several pages");
    CHECK(sans(book, after("e4 e5 Nf3 Nc6 Bb5 a6 Ba4 Nf6")) == "O-O", "castling short is read");
    CHECK(sans(book, after("e4 c5 Nf3 d6 d4 cxd4 Nxd4 Nf6 Nc3 a6 Be3 e5 Nb3 Be6 f3 Be7 Qd2 O-O")) == "O-O-O", "castling long is read");
    CHECK(sans(book, after("e4 e5 Nf3 Nc6 Bb5 a6 Ba4 Nf6 O-O")).find("Be7") != std::string::npos, "a move of Black is read from Black's side");
    CHECK(sans(book, after("e4 Nf6 e5 d5")).find("exd6") != std::string::npos, "the capture en passant is read");
    CHECK(sans(book, after("e4 e5 Ke2 Ke7 Kd3 Kd6 Kc3 Kc6 Kb3 Kb6 Nf3 Nf6 Nc3 Nc6")).find("d4") != std::string::npos, "a position with the king on the b-file, stored with the files turned round");
    CHECK(sans(book, after("e4 d5 exd5 c6 dxc6 Nf6 cxb7 Nbd7")).find("bxa8=Q") != std::string::npos, "a pawn queens");
    {
        const auto mv = book.moves(after("e4 e5"));
        bool nf3 = false, f4 = false, qh5 = false;
        Position p = after("e4 e5");
        for (const auto& m : mv) {
            const std::string san = PGN::move_to_san(p, m.move);
            if (san == "Nf3") nf3 = m.green && !m.red && m.games == 50;
            if (san == "f4") f4 = m.red && !m.green && m.games == 20;
            if (san == "Qh5") qh5 = m.mark == 2 && m.games == 9;
        }
        CHECK(nf3 && f4 && qh5, "green, red and the mark ? come through with the number of games");
        Position start;
        start.set_fen(Position::START_FEN);
        bool d4 = false;
        for (const auto& m : book.moves(start)) if (PGN::move_to_san(start, m.move) == "d4") d4 = m.mark == 1 && m.games == 30 && m.wins == 15 && m.losses == 5 && m.draws == 10;
        CHECK(d4, "1.d4!: 30 games, 15 won by White, 5 lost, 10 drawn");
    }

    // the walk and the weights
    std::vector<Book::PolyglotEntry> entries;
    Book::CtgReport rep;
    book.to_polyglot(entries, rep);
    CHECK(rep.unreadable == 0 && rep.damaged == 0 && !rep.cut && rep.positions > 5000 && rep.moves == entries.size(), "the walk reads every move (" + std::to_string(rep.positions) + " positions)");
    {
        // Every entry of the file is reached. The walk counts more positions than there are entries with moves,
        // because an entry also serves the same position with the colours exchanged (1.e3 e5 2.e4 and 1.e4 e5 with
        // the other side to move), and the walk meets both.
        size_t with_moves = 0;
        for (const auto& p : w.list) with_moves += !p.moves.empty();
        CHECK(rep.reached == w.list.size() && rep.positions >= with_moves, "it comes through all " + std::to_string(w.list.size()) + " entries (" + std::to_string(rep.reached) + ")");
    }
    Book::PolyglotBook poly;
    poly.adopt(entries);
    {
        Position p = after("e4 e5");
        std::map<std::string, int> wt;
        for (const auto& [m, weight] : poly.probe_all(p)) wt[PGN::move_to_san(p, m)] = weight;
        CHECK(wt.size() == 4 && wt["Nf3"] == 50 && wt["f4"] == 0 && wt["Qh5"] == 0 && wt["Ke2"] == 0, "with a green move only that one is played; red and ? moves stay with weight 0");
        bool only = true;
        for (int i = 0; i < 400; ++i) only = only && PGN::move_to_san(p, poly.probe(p)) == "Nf3";
        CHECK(only, "the engine never plays a move with weight 0");
        Book::PolyglotBook red = poly;
        for (const auto& [m, weight] : poly.probe_all(p)) red.set_move(p, m, 0);
        CHECK(red.probe(p) == MOVE_NONE && red.probe(p, true) == MOVE_NONE, "with nothing but such moves the book has no answer");
        Position start;
        start.set_fen(Position::START_FEN);
        wt.clear();
        for (const auto& [m, weight] : poly.probe_all(start)) wt[PGN::move_to_san(start, m)] = weight;
        CHECK(wt["e4"] == 65535 && wt["d4"] == 28 && wt["Nf3"] == 1, "over 65,535 games the weights keep their proportions; a move without games gets 1");
        Position french = after("e4 e6 d4 d5 e5 c5 c3 Nc6 Nf3 Qb6 a3");
        CHECK(poly.probe_all(french).size() == 2, "a position reached by two move orders is in the book once, with both moves");
    }
    CHECK(Book::PolyglotBook::save(dir / "book.bin", poly.entries()), "the result is saved as a Polyglot book");

    // ---- through the core ----
    {
        const std::string start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
        std::stringstream in("1 bookopen " + pe((dir / "book.ctg").string()) + "\n2 bookmoves " + pe(start) + "\n3 booksave " + pe((dir / "core.bin").string()) +
                             "\n4 bookopen " + pe((dir / "core.bin").string()) + "\n5 bookmoves " + pe(start) + "\n6 bookopen " + pe((dir / "simple.ctg").string()) + "\nquit\n"), out;
        rs::db::run(in, out);
        const std::string o = out.str();
        CHECK(field(o, 1, "end", "", 2) == "ok" && field(o, 1, "ctg", "positions", 3) == std::to_string(rep.positions) && field(o, 1, "ctg", "unreadable", 3) == "0", "bookopen reads a .ctg and reports the walk");
        CHECK(field(o, 2, "move", "e2e4", 3) == "65535" && field(o, 5, "move", "e2e4", 3) == "65535" && field(o, 5, "move", "d2d4", 3) == "28", "the moves are there, and again after saving as .bin and opening that");
        CHECK(field(o, 4, "end", "", 3) == field(o, 1, "end", "", 3), "the saved book has as many entries");
        CHECK(field(o, 6, "end", "", 2) == "ok" && field(o, 6, "ctg", "moves", 3) == "3", "the real sample opens through the core");
        std::ifstream a(dir / "book.ctg", std::ios::binary);
        std::vector<uint8_t> now((std::istreambuf_iterator<char>(a)), std::istreambuf_iterator<char>());
        CHECK(now == book_bytes, "the .ctg file itself is unchanged");
    }

    // ---- files that are not books, and damaged ones ----
    {
        CtgBook b;
        write(dir / "empty.ctg", {});
        CHECK(!b.open(dir / "empty.ctg", err), "an empty file is refused");
        write(dir / "text.ctg", std::vector<uint8_t>(10000, 'x'));
        CHECK(!b.open(dir / "text.ctg", err) && err == "This is not a ChessBase opening book", "a file of text is refused");
        CHECK(!b.open(dir / "none.ctg", err), "a file that does not exist is refused");
        std::vector<uint8_t> cut(book_bytes.begin(), book_bytes.begin() + 4096 * 2 + 1000);
        write(dir / "cut.ctg", cut);
        CHECK(b.open(dir / "cut.ctg", err) && b.pages() == 1, "a file cut in the middle of a page opens with its whole pages");
        // pages overwritten with noise: the others are still read, and nothing crashes
        std::mt19937 rng(11);
        int opened = 0, walked = 0;
        for (int round = 0; round < 300; ++round) {
            std::vector<uint8_t> d = book_bytes;
            const int hits = 1 + int(rng() % 40);
            for (int i = 0; i < hits; ++i) d[4096 + rng() % (d.size() - 4096)] = uint8_t(rng());
            if (round % 3 == 0) { const size_t page = 4096 * (1 + rng() % (d.size() / 4096 - 1)); for (size_t i = 0; i < 4096; ++i) d[page + i] = uint8_t(rng()); }
            write(dir / "noise.ctg", d);
            CtgBook n;
            if (!n.open(dir / "noise.ctg", err)) continue;
            ++opened;
            std::vector<Book::PolyglotEntry> e;
            Book::CtgReport r;
            n.to_polyglot(e, r, {}, 3000);
            walked += r.positions > 0;
        }
        // a copy whose first page was hit can have lost the start position; then there is nothing to walk
        CHECK(opened == 300 && walked >= 280, "300 damaged copies open and are walked without a crash (" + std::to_string(opened) + " opened, " + std::to_string(walked) + " walked)");
    }

    if (!std::getenv("KEEP")) fs::remove_all(dir, ec);
    std::cout << "ctg tests: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

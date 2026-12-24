// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Fuzz test for everything that reads text from outside: FEN (Position::set_fen), SAN (PGN::san_to_move), PGN
// (PGN::parse_string), the rsdb database core (PGN text opened as a database, then listed, searched, exported) and
// the commentary commands (explain and describe with broken arguments).
//
// Valid FENs and PGNs are damaged with a seeded generator: flipped and inserted bytes, cut texts, repeated chunks,
// huge numbers, stray brackets and quotes, NUL and UTF-8 bytes, very long lines. A crash, a hang or (under
// -fsanitize=address,undefined) a memory error is a failure. Results that are wrong but harmless are not checked
// here.
//
// Plain build (any compiler, also MinGW; libFuzzer is not needed), from engine\ after make:
//   g++ -std=c++20 -O1 -g -Isrc -o test_fuzz_parsers tests/test_fuzz_parsers.cpp $(ls src/*/*.o | grep -v main) -pthread
//   ./test_fuzz_parsers [rounds] [seed]          default 3000 rounds, seed 1
// With sanitizers (Linux, macOS):
//   add -fsanitize=address,undefined -fno-omit-frame-pointer to the line above and build the objects the same way
// As a libFuzzer target (clang): -DRS_LIBFUZZER -fsanitize=fuzzer,address; the first byte of the input selects the
// parser.

#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/core/position.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/pgn.hpp"
#include "../src/db/rsdb.hpp"
#include "../src/eval/eval.hpp"
#include "../src/explain/explain.hpp"
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace rs;

const std::vector<std::string> kFens = {
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "r1bqk2r/pp2bppp/2n1pn2/2pp4/3P4/2PBPN2/PP1N1PPP/R1BQ1RK1 b kq - 1 9",
    "8/8/8/4k3/8/8/4P3/4K3 w - - 0 1",
    "rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3",
    "4k3/1P6/8/8/8/8/6p1/4K3 b - - 0 70",
    "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
};

const std::vector<std::string> kPgns = {
    "[Event \"Test\"]\n[White \"A\"]\n[Black \"B\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 {comment} 4. Ba4 (4. Bxc6 dxc6) Nf6 5. O-O Be7 1-0\n",
    "[Event \"Var\"]\n[FEN \"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1\"]\n[SetUp \"1\"]\n\n1. O-O-O O-O 2. Rh7 $1 Rxh7 $2 *\n",
    "[White \"Löwe, Ünal\"]\n[Black \"Иванов\"]\n[Result \"1/2-1/2\"]\n\n1. d4 d5 2. c4 e6 3. Nc3 Nf6 {[%clk 1:59:58] [%eval 0.31]} 4. Bg5 1/2-1/2\n",
    "1. e4 c5 2. Nf3 d6 3. d4 cxd4 4. Nxd4 Nf6 5. Nc3 a6 6. Be3 e5 7. Nb3 Be6 8. f3 h5 9. Qd2 Nbd7 10. O-O-O b5 11. g4 hxg4 12. h4 *\n",
    "[Event \"Promo\"]\n[FEN \"4k3/1P6/8/8/8/8/6p1/4K3 w - - 0 1\"]\n\n1. b8=Q+ Kd7 2. Qb7+ Ke6 3. Qc6+ Kf5 4. Kf2 g1=N 5. Kxg1 *\n",
};

const std::vector<std::string> kJunk = {"{", "}", "(", ")", "[", "]", "\"", "\\", "$", "$255", "999999999999", "-1", "=", "=K", "O-O-O-O",
                                        "\n", "\r\n", "\t", " ", "..", "...", "1.", "0-1", "*", "#", "+", "!!", "??", "%", ";", "\xc3\xbc",
                                        "\xff", "\xe2\x80\x94", std::string(1, '\0'), "[FEN \"\"]", "[SetUp \"1\"]", "Kx", "e9", "i4", "P@e4"};

std::string mutate(std::string s, std::mt19937& rng) {
    const int ops = 1 + int(rng() % 6);
    for (int k = 0; k < ops; ++k) {
        const size_t n = s.size();
        switch (rng() % 9) {
            case 0: if (n) s[rng() % n] = char(rng() % 256); break;                                   // flip a byte
            case 1: s.insert(n ? rng() % n : 0, 1, char(rng() % 256)); break;                          // insert a byte
            case 2: if (n) s.erase(rng() % n, 1 + rng() % 8); break;                                   // drop a few
            case 3: if (n) s.resize(rng() % n); break;                                                 // cut the end
            case 4: s.insert(n ? rng() % n : 0, kJunk[rng() % kJunk.size()]); break;                   // a stray token
            case 5: if (n > 4) { size_t a = rng() % n, l = 1 + rng() % std::min<size_t>(64, n - a); std::string c = s.substr(a, l); for (int r = int(rng() % 40); r; --r) s.insert(a, c); } break;
            case 6: s.insert(n ? rng() % n : 0, std::to_string(uint64_t(rng()) * rng())); break;       // a big number
            case 7: s.insert(n ? rng() % n : 0, std::string(1 + rng() % 5000, char("a1 -/"[rng() % 5]))); break;   // a long run
            case 8: if (n > 2) std::swap(s[rng() % n], s[rng() % n]); break;
        }
    }
    return s;
}

std::string pct(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += char(c);
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

// set_fen must never leave a broken position behind; on any error it falls back to the start position
void fuzz_fen(const std::string& fen) {
    Position p;
    p.set_fen(fen);
    MoveList ml;
    MoveGen::generate_legal(p, ml);
    if (ml.size() > 218) { std::cerr << "too many moves after set_fen(" << fen << ")\n"; std::abort(); }
    for (int i = 0; i < int(ml.size()) && i < 8; ++i) {
        StateInfo st;
        Position q;
        q.set_fen(p.to_fen());
        q.do_move(ml[i], st);
        (void)q.to_fen();
    }
}

void fuzz_san(const std::string& fen, const std::string& san) {
    Position p;
    p.set_fen(fen);
    const Move m = PGN::san_to_move(p, san);
    if (m.is_ok()) {
        MoveList ml;
        MoveGen::generate_legal(p, ml);
        bool legal = false;
        for (int i = 0; i < int(ml.size()); ++i) legal |= ml[i] == m;
        if (!legal) { std::cerr << "san_to_move returned an illegal move for [" << san << "] in " << fen << "\n"; std::abort(); }
    }
}

void fuzz_pgn(const std::string& text) {
    auto games = PGN::parse_string(text);
    for (auto& g : games) (void)PGN::export_pgn(g);
}

// The database core: open the text, list, search, export, close. Long texts are sent in chunks, as the app does.
void fuzz_rsdb(const std::string& text, std::mt19937& rng) {
    std::ostringstream cmd;
    long id = 1;
    for (size_t i = 0; i < text.size(); i += 900) cmd << id++ << " putchunk " << pct(text.substr(i, 900)) << "\n";
    cmd << id++ << " opentext\n";
    cmd << id++ << " waittree 2000\n";
    cmd << id++ << " rows 0 50\n";
    cmd << id++ << " game " << (rng() % 4) << "\n";
    cmd << id++ << " filter q=" << pct(text.substr(0, 20)) << " white=" << pct(text.substr(rng() % (text.size() + 1), 8)) << "\n";
    cmd << id++ << " sort " << (rng() % 2 ? "Date" : "White") << " -1\n";
    cmd << id++ << " tree " << pct(kFens[rng() % kFens.size()]) << "\n";
    cmd << id++ << " tree " << pct(mutate(kFens[0], rng)) << "\n";
    cmd << id++ << " players n 20\n";
    cmd << id++ << " report " << pct(text.substr(rng() % (text.size() + 1), 6)) << "\n";
    cmd << id++ << " style A\n";
    cmd << id++ << " dups count\n";
    cmd << id++ << " dump\n";
    cmd << id++ << " " << pct(mutate("rows 0 10", rng)) << "\n";          // a broken command
    cmd << id++ << " filter pos=" << pct(mutate(kFens[1], rng)) << "\n";
    cmd << id++ << " rows 0 5\n";
    cmd << "quit\n";
    std::istringstream in(cmd.str());
    std::ostringstream out;
    db::run(in, out);
}

void fuzz_explain(const std::string& fen, std::mt19937& rng) {
    (void)Explain::describe_position(fen);
    static const char* moves[] = {"e2e4", "e7e8q", "a1h8", "e1g1", "zz", "", "e2e4e5", "h7h8n"};
    std::string args = "fen " + fen + " played " + moves[rng() % 8] + " before cp " + std::to_string(int(rng() % 4000) - 2000);
    if (rng() % 2) args += " best e2e4 d7d5 xx";
    if (rng() % 2) args += " reply " + std::string(moves[rng() % 8]);
    (void)Explain::handle_command("explain", mutate(args, rng));
    (void)Explain::handle_command("describe", "fen " + mutate(fen, rng));
}

void init_once() {
    static bool done = false;
    if (done) return;
    Bitboards::init();
    Zobrist::init();
    Eval::init();
    done = true;
}

} // namespace

#ifdef RS_LIBFUZZER
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    init_once();
    if (!size) return 0;
    std::mt19937 rng(data[0]);
    const std::string s(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 5) {
        case 0: fuzz_fen(s); break;
        case 1: fuzz_san(kFens[data[0] % kFens.size()], s); break;
        case 2: fuzz_pgn(s); break;
        case 3: if (size < 20000) fuzz_rsdb(s, rng); break;
        case 4: fuzz_explain(s, rng); break;
    }
    return 0;
}
#else
int main(int argc, char** argv) {
    init_once();
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 3000;
    const unsigned seed = argc > 2 ? unsigned(std::atoi(argv[2])) : 1u;
    std::mt19937 rng(seed);
    const auto t0 = std::chrono::steady_clock::now();
    long fens = 0, sans = 0, pgns = 0, dbs = 0, explains = 0;
    static const char* sanBase[] = {"e4", "Nf3", "O-O", "O-O-O", "exd5", "b8=Q", "Qxe7+", "Raxd1", "N1d2", "Kxe2#"};
    for (int r = 0; r < rounds; ++r) {
        const std::string fen = mutate(kFens[rng() % kFens.size()], rng);
        fuzz_fen(fen); ++fens;
        fuzz_san(kFens[rng() % kFens.size()], mutate(sanBase[rng() % 10], rng)); ++sans;
        std::string pgn = kPgns[rng() % kPgns.size()];
        if (rng() % 3 == 0) pgn += "\n\n" + kPgns[rng() % kPgns.size()];
        pgn = mutate(pgn, rng);
        fuzz_pgn(pgn); ++pgns;
        if (r % 10 == 0) { fuzz_rsdb(pgn, rng); ++dbs; }
        if (r % 3 == 0) { fuzz_explain(fen, rng); ++explains; }
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "Fuzz (seed " << seed << "): " << fens << " FENs, " << sans << " SAN moves, " << pgns << " PGN texts, " << dbs
              << " databases, " << explains << " commentary commands in " << s << " s: no crash.\n";
    return 0;
}
#endif

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// bench_rsdb: speed and memory of the rsdb database core on a big PGN file, driven through its real protocol. Prints
// the time of every command (from the end of the previous one to its own "end" line) and the peak memory.
//
// Build (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tests/bench_rsdb.cpp $(ls src/*/*.o | grep -v main) -o bench_rsdb -pthread
// Run:
//   bench_rsdb <file.pgn>
// tools/make_bigdb.cpp makes a big test file. This is a test tool and not part of rsBase.

#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "db/rsdb.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <streambuf>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// Output buffer that records the time of every "<id>\tend\t..." line and keeps its first fields
class TimingBuf : public std::streambuf {
public:
    struct End { double ms; std::string line; };
    std::map<int, End> ends;
    Clock::time_point t0 = Clock::now();
protected:
    int overflow(int c) override {
        if (c == EOF) return 0;
        if (c == '\n') { line_done(); line_.clear(); } else if (line_.size() < 400) line_ += char(c);
        return c;
    }
    std::streamsize xsputn(const char* s, std::streamsize n) override {
        for (std::streamsize i = 0; i < n; ++i) overflow(static_cast<unsigned char>(s[i]));
        return n;
    }
private:
    std::string line_;
    void line_done() {
        const size_t a = line_.find('\t');
        if (a == std::string::npos || line_.compare(a + 1, 4, "end\t") != 0) return;
        const int id = std::atoi(line_.substr(0, a).c_str());
        ends[id] = {std::chrono::duration<double, std::milli>(Clock::now() - t0).count(), line_};
    }
};

std::string pct(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += char(c);
        else { char b[4]; std::snprintf(b, 4, "%%%02X", c); o += b; }
    }
    return o;
}

long peak_kb() {
    std::ifstream f("/proc/self/status");
    for (std::string l; std::getline(f, l); )
        if (l.rfind("VmHWM:", 0) == 0) return std::atol(l.c_str() + 6);
    return -1;   // not Linux
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::cerr << "usage: bench_rsdb <file.pgn>\n"; return 1; }
    rs::Bitboards::init();
    rs::Zobrist::init();
    const std::string start = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    const std::string najdorf = "rnbqkb1r/1p2pppp/p2p1n2/8/3NP3/2N5/PPP2PPP/R1BQKB1R w KQkq - 0 6";
    const std::string sicilian = "rnbqkbnr/pp2pppp/3p4/2p5/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 0 3";
    // The searches run twice, first on the file while the opening tree and move cache are not ready, then on the
    // cache. Both rounds must find the same games.
    const std::vector<std::pair<std::string, std::string>> searches = {
        {"filter", "pos=" + pct(sicilian)},
        {"filter", "pos=" + pct(najdorf)},
        {"filter", "pos=" + pct("r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3")},
        {"filter", "mat=" + pct("0,1,,,,0,1,,,")},            // queens off, one rook each
        {"filter", "mat=" + pct("0,1,,,,0,1,,,") + " hold=6"},
        {"filter", "pawns=" + pct("8/8/8/8/3P4/8/8/8")},
        {"filter", "pawns=" + pct("8/pp3ppp/2p5/3p4/3P4/8/PP3PPP/8") + " rev=1"},
    };
    std::vector<std::pair<std::string, std::string>> cmds = {
        {"open", pct(argv[1])},
        {"rows", "0 50"},
        {"filter", "q=" + pct("Player 1234")},
        {"filter", "white=" + pct("Player 0042, Test")},
        {"filter", "y1=2010 y2=2015 elo=2600"},
        {"sort", "WhiteElo -1"},
        {"rows", "100000 50"},
        {"sort", "n 1"},
    };
    const size_t first_search = cmds.size() + 1;
    for (auto& c : searches) cmds.push_back(c);
    cmds.push_back({"filter", ""});
    cmds.push_back({"waittree", "1800000"});
    const size_t second_search = cmds.size() + 1;
    for (auto& c : searches) cmds.push_back(c);
    for (auto& c : std::vector<std::pair<std::string, std::string>>{
             {"filter", ""},
             {"tree", pct(start)},
             {"tree", pct(sicilian)},
             {"tree", pct(najdorf)},
             {"theory", "big - - " + pct(start) + " e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6 b1c3 a7a6 h2h3"},
             {"players", "n 50"},
             {"events", "n 50"},
             {"dups", "count"},
             {"game", "5000"},
             // the larger reports: opening report, player report, style, similar positions
             {"openrep", pct(start)},
             {"openrep", pct(sicilian)},
             {"report", pct("Player 0042, Test")},
             {"style", pct("Player 0042, Test")},
             {"style", pct("Player 1234, Test")},
             {"similar", pct(najdorf) + " 70 1 100"}})
        cmds.push_back(c);
    std::stringstream in;
    for (size_t i = 0; i < cmds.size(); ++i) in << (i + 1) << ' ' << cmds[i].first << (cmds[i].second.empty() ? "" : " ") << cmds[i].second << '\n';
    in << "quit\n";

    TimingBuf buf;
    std::ostream out(&buf);
    rs::db::run(in, out);

    double prev = 0;
    std::printf("%-3s %-9s %10s  %s\n", "id", "command", "ms", "result");
    for (size_t i = 0; i < cmds.size(); ++i) {
        auto it = buf.ends.find(int(i + 1));
        if (it == buf.ends.end()) { std::printf("%-3zu %-9s %10s  (no end line)\n", i + 1, cmds[i].first.c_str(), "-"); continue; }
        std::string res = it->second.line;
        for (char& c : res) if (c == '\t') c = ' ';
        if (res.size() > 90) res.resize(90);
        std::printf("%-3zu %-9s %10.0f  %s\n", i + 1, cmds[i].first.c_str(), it->second.ms - prev, res.c_str());
        prev = it->second.ms;
    }
    // the two rounds of searches must agree
    int differ = 0;
    for (size_t i = 0; i < searches.size(); ++i) {
        auto a = buf.ends.find(int(first_search + i)), b = buf.ends.find(int(second_search + i));
        if (a == buf.ends.end() || b == buf.ends.end() || a->second.line.substr(a->second.line.find('\t')) != b->second.line.substr(b->second.line.find('\t'))) {
            ++differ;
            std::printf("DIFFERENT: search %zu\n", i + 1);
        }
    }
    std::printf("searches from the file and from the cache: %s\n", differ ? "DIFFERENT" : "same results");
    const long kb = peak_kb();
    if (kb > 0) std::printf("peak memory: %.0f MB\n", kb / 1024.0);
    return differ ? 1 : 0;
}

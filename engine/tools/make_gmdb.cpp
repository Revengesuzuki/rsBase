// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// make_gmdb: builds the "Titled players" database of rsBase from Lichess broadcast files. It keeps games in which
// both players have a FIDE title for over-the-board chess (GM, IM, FM, CM, WGM, WIM, WFM, WCM) when run with
// --titled, and games between two GMs without it. The rules are in src/db/titled.cpp, which the app's own update
// (rsdb command "tdupdate") uses as well, so a database updated in the app equals one built here.
// Inputs are read in the order given, oldest first: .pgn or .pgn.zst (through the engine's reader). Event: the name
// of the tournament. Lichess broadcast files keep it in BroadcastName, while their Event tag is often the title of a
// chapter ("Round 3: Tari, Aryan - Matviishen, Viktor"), so BroadcastName is preferred. A missing Date is taken from
// UTCDate. UTF-8 that was encoded twice in a header is repaired.
// Running the tool on an existing database file (.pgn) applies these repairs to it as well.
//
// Build (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tools/make_gmdb.cpp $(ls src/*/*.o | grep -v main) -o make_gmdb -pthread
// Run:
//   make_gmdb [--titled] <out.pgn> <in1.pgn.zst> [in2 ...]
// A tool for the shipped database (license of the result: CC BY-SA 4.0, as the source).

#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "data/zstd_stream.hpp"
#include "db/titled.hpp"

#include <fstream>
#include <iostream>
#include <string>

using namespace rs;

int main(int argc, char** argv) {
    bool titled = false;
    if (argc > 1 && std::string(argv[1]) == "--titled") { titled = true; --argc; ++argv; }
    if (argc < 3) { std::cerr << "usage: make_gmdb [--titled] <out.pgn> <in1.pgn[.zst]> [in2 ...]\n"; return 1; }
    Bitboards::init();
    Zobrist::init();
    std::ofstream out(argv[1], std::ios::binary);
    if (!out) { std::cerr << "cannot write " << argv[1] << "\n"; return 1; }
    db::TitledGames games(!titled);

    for (int a = 2; a < argc; ++a) {
        auto rd = Data::open_local_reader(argv[a]);
        if (!rd || !rd->is_open()) { std::cerr << "cannot read " << argv[a] << "\n"; return 1; }
        // the month in the name of a Lichess file (lichess_db_broadcast_2024-06.pgn.zst), the last resort for a game
        // without a date
        std::string month;
        const std::string f = argv[a];
        const size_t at = f.find("broadcast_");
        if (at != std::string::npos && at + 17 <= f.size() && f[at + 14] == '-') month = f.substr(at + 10, 4) + "." + f.substr(at + 15, 2);
        const uint64_t before = games.stats().kept;
        games.add(*rd, month, out);
        std::cerr << argv[a] << ": " << (games.stats().kept - before) << " games kept\n";
    }
    const db::TitledStats& s = games.stats();
    std::cerr << "read " << s.read << ", kept " << s.kept << (titled ? " (not both titled " : " (not both GM ") << s.untitled << ", no result " << s.no_result
              << ", variant / set-up " << s.variant << ", engine events " << s.engine << ", played online " << s.online << ", unreadable " << s.unreadable
              << ", under 10 moves " << s.short_game << ", duplicates " << s.dup << ")\n";
    return out ? 0 : 1;
}

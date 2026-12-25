// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// DGT board mode (src/board/dgt): reading messages, board dumps in both orientations, and the tracker that turns
// settled boards into moves, takebacks and new games. No serial port is needed.
// Build (from engine/): g++ -std=c++20 -O2 -Isrc tests/test_dgt.cpp $(ls src/*/*.cpp | grep -v main.cpp) -o test_dgt
// -pthread
#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "core/position.hpp"
#include "board/dgt.hpp"
#include "board/serial.hpp"
#include <cstdio>
#include <string>
#include <vector>

using namespace rs;
static int fails = 0, checks = 0;
#define CHECK(c, msg) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL: %s\n", std::string(msg).c_str()); } } while (0)

// The board after UCI-style position arguments ("startpos moves ..." or "fen <fen> moves ...")
static dgt::Placement after(const std::string& position_args) {
    Position pos;
    pos.set_fen(Position::START_FEN);
    const std::string& rest = position_args;
    const auto mv = rest.find("moves ");
    if (rest.rfind("fen ", 0) == 0) pos.set_fen(rest.substr(4, mv == std::string::npos ? std::string::npos : mv - 4));
    if (mv != std::string::npos) {
        size_t i = mv + 6;
        while (i < rest.size()) {
            size_t j = rest.find(' ', i);
            if (j == std::string::npos) j = rest.size();
            pos.do_move_internal(pos.parse_uci_move(rest.substr(i, j - i)));
            i = j + 1;
        }
    }
    return dgt::placement_of(pos);
}

static std::string join(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : " | ") + x;
    return s;
}

int main() {
    Bitboards::init();
    Zobrist::init();

    // parser: messages in pieces, garbage in between, incomplete messages
    {
        dgt::Parser p;
        std::vector<dgt::Message> out;
        const uint8_t a[] = { 0x12, 0x93, 0x00, 0x05, 0x01, 0x07, 0x8e, 0x00 };
        p.feed(a, int(sizeof(a)), out);
        CHECK(out.size() == 1 && out[0].id == dgt::MSG_VERSION && out[0].data == std::vector<uint8_t>({ 1, 7 }),
              "version message after a garbage byte");
        const uint8_t b[] = { 0x05, 0x0c, 0x01 };
        p.feed(b, int(sizeof(b)), out);
        CHECK(out.size() == 2 && out[1].id == dgt::MSG_FIELD_UPDATE && out[1].data[0] == 0x0c && out[1].data[1] == 0x01,
              "field update split over two reads");
        std::vector<uint8_t> dump = { 0x86, 0x00, 67 };
        dump.resize(67, 0);
        out.clear();
        p.feed(dump.data(), int(dump.size()), out);
        CHECK(out.size() == 1 && out[0].id == dgt::MSG_BOARD_DUMP && out[0].data.size() == 64, "board dump");
    }

    // order of the dump (a8 first) and rotation
    {
        uint8_t d[64] = {};
        d[0] = 8;    // a8: black rook
        d[63] = 5;   // h1: white king
        d[12] = 13;  // e7: a code that is not a chess piece
        const dgt::Placement p = dgt::placement_from_dump(d, false);
        CHECK(p[SQ_A8] == B_ROOK && p[SQ_H1] == W_KING && p[SQ_E7] == dgt::UNKNOWN_PIECE, "dump squares");
        const dgt::Placement r = dgt::placement_from_dump(d, true);
        CHECK(r[SQ_H1] == B_ROOK && r[SQ_A8] == W_KING, "rotated dump");
        CHECK(dgt::placement_fen(p) == "r7/4?3/8/8/8/8/8/7K", "placement FEN");
    }

    // tracker
    {
        dgt::Tracker t;
        t.set_position("startpos");
        CHECK(join(t.on_board(after("startpos"), false)) == "state in-sync", "start position in sync");
        CHECK(join(t.on_board(after("startpos moves e2e4"))) == "move e2e4", "a move");
        CHECK(join(t.on_board(after("startpos moves e2e4 e7e5"))) == "move e7e5", "the reply");
        CHECK(join(t.on_board(after("startpos moves e2e4"))) == "takeback", "takeback");
        CHECK(join(t.on_board(after("startpos moves e2e4 d7d5"))) == "move d7d5", "another reply");
        CHECK(join(t.on_board(after("startpos moves e2e4 c7c5"))) == "takeback | move c7c5", "corrected move replaced");
        dgt::Placement odd = after("startpos moves e2e4 c7c5");
        odd[SQ_A1] = NO_PIECE;
        CHECK(join(t.on_board(odd)) == "state differs", "a missing rook: differs");
        CHECK(join(t.on_board(after("startpos moves e2e4 c7c5"))) == "state in-sync", "back in sync");
        CHECK(join(t.on_board(after("startpos"))) == "newgame", "start position: new game");
        CHECK(t.moves_played() == 0, "new game has no moves");

        // castling with the rook moved first
        const std::string base = "startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 g8f6";
        t.set_position(base);
        CHECK(join(t.on_board(after(base), false)) == "state in-sync", "set position");
        CHECK(join(t.on_board(after(base + " h1f1"))) == "move h1f1", "rook first");
        CHECK(join(t.on_board(after(base + " e1g1"))) == "takeback | move e1g1", "then the king: castling");

        // the same in the app, which sends the game back after every move
        t.set_position(base);
        t.on_board(after(base + " h1f1"));
        t.set_position(base + " h1f1");
        CHECK(join(t.on_board(after(base + " e1g1"))) == "takeback | move e1g1 | state in-sync", "castling after the app's answer");
        t.set_position(base + " h1f1");
        CHECK(join(t.on_board(after(base + " e1g1"))) == "state differs", "a move of the app is not replaced");

        // a move that the app made is not reported again when it is copied on the board
        t.set_position(base + " e1g1 f6e4");
        CHECK(join(t.on_board(after(base + " e1g1"), false)) == "state differs", "app move not on the board yet");
        CHECK(join(t.on_board(after(base + " e1g1 f6e4"))) == "state in-sync", "app move copied");

        // promotion, and a rotated board
        t.set_position("fen 8/4P3/8/8/8/k7/8/K7 w - - 0 1");
        CHECK(join(t.on_board(after("fen 8/4P3/8/8/8/k7/8/K7 w - - 0 1 moves e7e8n"))) == "move e7e8n | state in-sync",
              "promotion to a knight");
        t.set_position("startpos");
        CHECK(join(t.on_board(dgt::rotate(after("startpos")), false)) == "state in-sync" && t.rotated(),
              "rotated start recognised");
        CHECK(join(t.on_board(dgt::rotate(after("startpos moves g1f3")))) == "move g1f3", "move on a rotated board");
        CHECK(!t.set_position("fen not-a-fen") && t.moves_played() == 1, "bad FEN leaves the game alone");
    }

    // port names that the app may open
    {
#ifdef _WIN32
        CHECK(serial::valid_port_name("COM3") && serial::valid_port_name("COM256"), "COM names");
        CHECK(!serial::valid_port_name("COM0") && !serial::valid_port_name("COM257") && !serial::valid_port_name("C:\\x"), "bad names");
#else
        CHECK(serial::valid_port_name("/dev/ttyUSB0") && serial::valid_port_name("/dev/cu.usbserial-1410"), "device names");
        CHECK(!serial::valid_port_name("/dev/../etc/passwd") && !serial::valid_port_name("/etc/passwd")
              && !serial::valid_port_name("/dev/sda"), "bad names");
#endif
    }

    std::printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}

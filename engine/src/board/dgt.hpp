// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Support for DGT electronic boards (USB or serial). When rsengine receives the "dgt" command in its UCI loop it
// switches to this mode: it talks to the board over the serial port and tells the app, line by line, which move was
// played. The protocol is documented at the top of dgt.cpp.
#include "../core/position.hpp"
#include <array>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

namespace rs::dgt {

// What stands on each square, indexed by Square (a1 = 0): a Piece, or UNKNOWN_PIECE for a code from the board that is
// not a chess piece.
constexpr int UNKNOWN_PIECE = -1;
using Placement = std::array<int, 64>;

// DGT message ids (the first byte of a message without its top bit) and commands to the board
enum : uint8_t {
    MSG_BOARD_DUMP = 0x06, MSG_BWTIME = 0x0d, MSG_FIELD_UPDATE = 0x0e, MSG_VERSION = 0x13,
    CMD_RESET = 0x40, CMD_SEND_BOARD = 0x42, CMD_UPDATE_BOARD = 0x44, CMD_SEND_VERSION = 0x4d,
};

struct Message {
    uint8_t id = 0;               // without the top bit
    std::vector<uint8_t> data;    // the bytes after the 3-byte header
};

// Cuts the byte stream from the board into messages. A message starts with an id byte that has the top bit set,
// followed by the total length in two 7-bit bytes.
class Parser {
public:
    void feed(const uint8_t* bytes, int n, std::vector<Message>& out);
private:
    std::vector<uint8_t> buf_;
};

// Decodes the 64 bytes of a board dump (a8, b8 .. h8, a7 .. h1). rotated: the board stands the other way round.
Placement placement_from_dump(const uint8_t* data, bool rotated);
Placement placement_of(const Position& pos);
Placement rotate(const Placement& p);
std::string placement_fen(const Placement& p);   // the piece field of a FEN ("?" for unknown pieces)

// Follows the game: compares each settled board with the game shown in the app and works out what happened.
class Tracker {
public:
    Tracker();
    // Sets the game: "startpos [moves ...]" or "fen <fen> [moves ...]", as in UCI. Returns false for a bad FEN and
    // keeps the old game.
    bool set_position(const std::string& args);
    // Returns the lines for the app about this board: "move <uci>", "takeback", "newgame", "state in-sync|differs".
    // When allow_moves is false, as right after the app set a new position, only the state is reported.
    std::vector<std::string> on_board(const Placement& raw, bool allow_moves = true);
    bool rotated() const { return rotated_; }
    // The board seen from White's side, with any rotation undone
    Placement oriented(const Placement& raw) const { return rotated_ ? rotate(raw) : raw; }
    int moves_played() const { return int(moves_.size()); }

private:
    void build(Position& pos, int n_moves) const;
    std::string state_line(bool in_sync);

    std::string start_fen_;
    std::vector<Move> moves_;
    bool last_from_board_ = false;
    bool rotated_ = false;
    std::string last_state_;
};

// Handles commands from `in` and messages from the board until "quit" arrives or the input ends.
void run(std::istream& in, std::ostream& out);

} // namespace rs::dgt

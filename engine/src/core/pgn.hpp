// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "types.hpp"
#include "position.hpp"
#include <string>
#include <vector>
#include <map>

namespace rs {

struct PGNGame {
    std::map<std::string, std::string> headers;
    std::vector<Move> moves;
    std::string result = "*";
    std::string start_fen = Position::START_FEN;
};

namespace PGN {

std::string move_to_san(const Position& pos, Move m);
Move san_to_move(const Position& pos, const std::string& san);
// The plain version, which generates every legal move. It is the reference for the tests and also handles castling.
Move san_to_move_reference(const Position& pos, const std::string& san);

std::vector<PGNGame> parse_string(const std::string& pgn_text);
std::vector<PGNGame> parse_file(const std::string& filepath);
std::string export_pgn(const PGNGame& game);

} // namespace PGN

} // namespace rs

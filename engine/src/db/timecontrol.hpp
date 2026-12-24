// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Reads the TimeControl tag of a PGN game and puts the game in a speed class.
//
// The PGN standard uses seconds ("5400+30", "40/5400+30:1800+30"), but arbiters type what they like: "90+30",
// "3 mins +2 secs increment", "90'/40+30'/G+30''", "40 moves in 100 minutes f.b. 50 minutes".
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace rs::db {

enum Speed : uint8_t { SPEED_NONE = 0, SPEED_BULLET, SPEED_BLITZ, SPEED_RAPID, SPEED_CLASSICAL, SPEED_CORR };

struct TimeControl {
    uint16_t base = 0;   // seconds of the first period, 0 = unknown; see tc_base_hundredths for a fraction
    uint16_t inc = 0;    // hundredths of a second added per move
    uint8_t  speed = SPEED_NONE;
};

// A base with a fraction ("7.5+0.05", engine matches) is kept in hundredths of a second with the top bit set. That has
// room for 327 seconds; a longer base is kept in whole seconds, which never reach the top bit.
constexpr uint16_t TC_FRACTION = 0x8000;
constexpr uint32_t tc_base_hundredths(uint16_t base) { return base & TC_FRACTION ? base & 0x7FFFu : base * 100u; }

// `online`: the game was played on a chess site, where a small number means seconds. "60+1" is a one-minute game
// there and 60 minutes in a tournament.
TimeControl parse_time_control(std::string_view tag, bool online);

// The speed named in a text ("Rated Blitz game", "World Rapid Championship"), or SPEED_NONE
uint8_t speed_in_text(std::string_view text);

// True for a game played on lichess.org or Chess.com, but not for a tournament relayed there
bool is_online_game(std::string_view site, std::string_view event);

// "90+30", "3+2", "0:30+1", "0:10+0.1"; inc in hundredths of a second. A base under a minute, or not in whole minutes, is written m:ss, with a fraction of a second if it has one ("0:07.5+0.05"). Empty when unknown.
std::string time_control_str(uint16_t base, uint16_t inc);

}  // namespace rs::db

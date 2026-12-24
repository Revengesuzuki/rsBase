// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// The games of titled players: the filter that makes rsBase's shipped database from Lichess broadcast files, and the
// update that adds newer games to it.
//
// A game is kept when both players have a FIDE title for over-the-board chess (GM, IM, FM, CM, WGM, WIM, WFM, WCM;
// the titles LM and BOT exist only on Lichess and do not count), it is standard chess from the normal start with a
// result and at least 10 moves, and it was not played online or between engines. The moves are written again from
// the board, without comments, clock times, evaluations or variations, and with a fixed set of headers.
//
// engine/tools/make_gmdb.cpp builds the whole database with this; the rsdb command "tdupdate" adds to it.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <string>
#include <unordered_set>
#include <vector>

namespace rs::Data { class ILineReader; }

namespace rs::db {

struct TitledStats {
    uint64_t read = 0, kept = 0;
    // why the others were left out; a game counts once, under the first reason that applies
    uint64_t untitled = 0, no_result = 0, variant = 0, engine = 0, online = 0, unreadable = 0, short_game = 0, dup = 0;
};

class TitledGames {
public:
    // gm_only: both players must be GM (the first shipped database was made that way)
    explicit TitledGames(bool gm_only = false) : gm_only_(gm_only) {}

    // Remembers the games of a database written by this class, so that add() leaves them out. Works on the text
    // alone and tolerates comments and variations a user added later. False when the file cannot be read; a file
    // that does not exist counts as empty.
    bool learn(const std::filesystem::path& pgn, const std::function<void(uint64_t bytes)>& tick = {});

    // Reads PGN and writes the games that pass to out. month ("2026.12" or "") dates a game that has no date of its
    // own, as the month in the name of a Lichess file does.
    void add(Data::ILineReader& in, const std::string& month, std::ostream& out,
             const std::function<void(uint64_t bytes)>& tick = {});

    const TitledStats& stats() const { return stats_; }
    uint64_t learned() const { return learned_; }               // games read by learn()
    const std::string& newest() const { return newest_; }       // the latest complete date among the games kept
    // A game dated after this day ("2026.12.17") has a wrong date and does not count for newest().
    void set_latest(const std::string& day) { latest_ = day; }

private:
    void finish(const std::vector<std::pair<std::string, std::string>>& tags, const std::string& text,
                const std::string& month, std::ostream& out);
    void saw_date(const std::string& date);

    bool gm_only_;
    TitledStats stats_;
    std::unordered_set<uint64_t> keys_;
    uint64_t learned_ = 0;
    std::string newest_, latest_;
};

// ---- the update of a shipped database ----

// What an update has brought in so far. It is kept beside the database as <database>.rsupdate.
struct TitledState {
    std::string month;                                           // "2026-11": monthly files up to here are in
    std::vector<std::pair<std::string, std::string>> tours;      // tournaments taken one by one since: id, last day
    std::string updated;                                         // "2026-12-17", "" before the first update
    uint64_t games = 0;                                          // games in the database after the last update
};

// Reads the state. Without a state file the month comes from the name of the database
// (rsBase_Titled_2020-02_2026-11.pgn). False when neither says up to where the database goes.
// Writes the number of games into the state file, after games were deleted in the app.
bool titled_count(const std::filesystem::path& database, uint64_t games, std::string& err);
bool titled_state(const std::filesystem::path& database, TitledState& st);

// One input of an update
struct TitledSource {
    bool month = false;     // a monthly file of Lichess; otherwise the games of one tournament
    std::string key;        // "2026-12", or the tournament's id
    std::string day;        // tournaments: the day of the last round, "2026-12-14"
    std::string file;       // plain PGN
};

struct TitledUpdate {
    TitledStats stats;
    uint64_t total = 0;     // games in the database afterwards
    std::string newest;     // the latest date among the games added
};

// Adds the games of the sources that pass the filter and are not in the database yet, and records the sources in
// the state file. The database is only ever appended to, under an append note (safefile.hpp), so a crash leaves it
// as it was. today: "2026-12-17". progress: bytes done and bytes in all.
bool titled_update(const std::filesystem::path& database, const std::vector<TitledSource>& sources,
                   const std::string& today, TitledUpdate& result, std::string& err,
                   const std::function<void(uint64_t done, uint64_t total)>& progress = {});

} // namespace rs::db

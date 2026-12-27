// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Reads databases of ChessBase and Scid and writes them out as PGN, so a collection kept there can be opened in rsBase.
//
//   .cbh   the classic database (with its .cbg .cba .cbp .cbt .cbc .cbs .cbe .cbj files beside it)
//   .2cbh  the format ChessBase 17 and later write (.2cbg .2cba .2lid beside it)
//   .cbv   the single-file archive of either one; it is unpacked into a folder next to the output first
//   .cbz   the same archive protected by a password (des.hpp); it is deciphered into that folder, then unpacked
//   .si4   Scid 4 (with .sg4 and .sn4 beside it), .si5 Scid 5 (.sg5, .sn5) and .si3 (.sg3, .sn3); see scidimport.cpp
//   .zip   PGN files in an archive, or one of the databases above; .gz, .bz2 and .zst: a packed PGN file (pgnpack.cpp)
//   .epd   a list of positions with their best moves, .fen: a list of positions (epdimport.cpp)
//
// The source files are only ever read. What a database holds that PGN or rsBase has no place for is counted in the
// report, so the person importing sees what did not come across instead of finding out later.
//
// The file layouts are the ones published by people who worked them out from their own databases: the Morphy
// project's format notes, cbh2pgn (MIT) and the cbvault notes (MIT). No ChessBase code is involved.
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace rs::db {

struct CbOptions {
    // Code page of names and comments that are not UTF-8: "auto", "1252" (Western), "1251" (Cyrillic), "1254" (Turkish) or
    // "1250" (Central European). ChessBase does not store which one a database uses; "auto" looks at the player names.
    std::string encoding = "auto";
    bool keep_deleted = false;   // also write the games that are marked as deleted
    // When the PGN file exists and came from an earlier import: add only the games that import did not write.
    // A game that changed in ChessBase since then is added as a new game; the earlier copy is left alone.
    bool update = false;
    // The password of a .cbz archive, as UTF-8. Without one such an archive is refused with CBZ_NEEDS_PASSWORD, and
    // with the wrong one with CBZ_WRONG_PASSWORD.
    std::string password;
};

inline const char* const CBZ_NEEDS_PASSWORD = "This archive is protected by a password";
inline const char* const CBZ_WRONG_PASSWORD = "The password is not the one this archive was protected with";

struct CbReport {
    std::string format;          // "CBH", "2CBH", "SCID3" to "SCID5", "ZIP", "GZ", "BZ2", "ZST", "EPD" or "FEN"; with "CBV " or "ZIP " in front when it came out of an archive
    std::string encoding;        // the code page used for text that was not UTF-8
    uint64_t records = 0;        // records in the header file
    bool update = false;         // the games were added to the PGN of an earlier import
    uint64_t known = 0;          // games an earlier import already wrote, left out this time
    uint64_t undecoded = 0;      // of those, the ones recognised by their stored bytes, without decoding a move
    uint64_t games = 0;          // games written
    uint64_t deleted = 0;        // marked as deleted there and left out
    uint64_t texts = 0;          // database texts (not games) left out
    uint64_t damaged = 0;        // games whose moves stop early: written as far as they could be read
    uint64_t unreadable = 0;     // games in a move encoding this reader does not know: written without moves
    uint64_t moves = 0;          // main-line and variation moves written
    uint64_t variations = 0;
    uint64_t comments = 0;
    uint64_t symbols = 0;        // moves with !, ?, +/- and the like
    uint64_t shapes = 0;         // moves with arrows or coloured squares
    uint64_t medals = 0;         // games with at least one medal
    uint64_t evals = 0;          // moves with an engine evaluation
    uint64_t times = 0;          // moves with the time spent
    uint64_t training = 0;       // training questions
    uint64_t critical = 0;       // moves marked as a critical position
    uint64_t setups = 0;         // games that start from a set-up position
    uint64_t chess960 = 0;
    std::map<std::string, uint64_t> lost;   // what was not carried over, by kind
    // numbers in the source of the first few games behind each entry of lost, and behind "damaged" and "unreadable"
    std::map<std::string, std::vector<uint64_t>> examples;
};

// done and total are in records of the header file (or bytes while an archive is unpacked, with unpacking = true).
// It may throw to end the import: then no file is left behind, an earlier import stays as it was, and the exception
// goes on to the caller.
using CbProgress = std::function<void(uint64_t done, uint64_t total, bool unpacking)>;

// rsBase's name for one of ChessBase's sixteen medals (bit 0 to 15 of the medal value in a database and of
// [%mdl <value>] in a PGN file ChessBase wrote), or null for the three rsBase has no counterpart for.
const char* cb_medal_name(int bit);

// True for a path this importer handles, going by its extension.
bool cb_is_database(const std::string& path);

// Converts src (any of the files above) into the new PGN file dst, which must not exist yet unless opt.update is set.
// Returns false with a message in err when nothing usable could be read; a database with some broken games still
// succeeds and reports them. Beside dst it writes dst + ".cbsync", the list a later update needs.
bool cb_import(const std::string& src, const std::string& dst, const CbOptions& opt, CbReport& rep, std::string& err,
               const CbProgress& progress = {});

// True when pgn came from an import that an update can add to; source receives the database it was read from.
bool cb_sync_source(const std::string& pgn, std::string& source);

// Unpacks the database files of a .cbv archive into dir (which is created). Pictures, sounds and HTML texts in the
// archive are skipped. main_file receives the path of the unpacked .cbh or .2cbh.
bool cbv_unpack(const std::string& archive, const std::string& dir, std::string& main_file, std::string& err,
                const CbProgress& progress = {});

} // namespace rs::db

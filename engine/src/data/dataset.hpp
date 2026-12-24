// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include <string>
#include <vector>

namespace rs::Data {

enum class DatasetKind {
    LICHESS_STANDARD_PGN,
    LICHESS_BROADCAST_PGN,
    LICHESS_CLOUD_EVAL,
    LICHESS_PUZZLE_CSV,
    PGNMENTOR_ZIP,
    PGNMENTOR_PGN,
    LOCAL_PGN,
    LOCAL_EVAL_JSONL,
    LOCAL_PUZZLE_CSV
};

struct DatasetEntry {
    std::string url_or_path;
    std::string name;
    std::string category; // for example "standard", "broadcast", "players", "openings", "events"
    DatasetKind kind = DatasetKind::LOCAL_PGN;
    bool is_remote = true;
    bool is_zst    = false;
    bool is_zip    = false;
};

// Downloads a text over HTTP(S) with curl.
std::string http_get_text(const std::string& url, int timeout_sec = 30);

// Downloads a file with curl. Returns true on success.
bool http_download_file(const std::string& url, const std::string& out_path, int timeout_sec = 180);

// Monthly PGN.zst files with rated standard games, from https://database.lichess.org/standard/list.txt
std::vector<DatasetEntry> discover_lichess_standard(const std::string& filter = "");

// PGN.zst files with tournament broadcasts, from https://database.lichess.org/broadcast/list.txt
std::vector<DatasetEntry> discover_lichess_broadcast(const std::string& filter = "");

// The Lichess cloud evaluations (JSONL.zst) and the puzzle file (CSV.zst), which have fixed addresses
DatasetEntry lichess_eval_entry();
DatasetEntry lichess_puzzle_entry();

// All .zip collections listed on https://www.pgnmentor.com/files.html (players/*.zip, openings/*.zip, events/*.zip).
// The optional filter is a substring, compared without case.
std::vector<DatasetEntry> discover_pgnmentor(const std::string& filter = "");

// Extracts the links from that page; separate so that it can be tested.
std::vector<DatasetEntry> parse_pgnmentor_html(const std::string& html, const std::string& filter = "");

// Local files: a single file, or everything below a folder
std::vector<DatasetEntry> discover_local(const std::string& path);

} // namespace rs::Data

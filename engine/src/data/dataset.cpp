// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "dataset.hpp"
#include "zstd_stream.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace rs::Data {

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool contains_ci(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    return to_lower(haystack).find(to_lower(needle)) != std::string::npos;
}

bool ends_with_ci(const std::string& s, const std::string& suf) {
    if (s.size() < suf.size()) return false;
    return to_lower(s.substr(s.size() - suf.size())) == to_lower(suf);
}

std::string basename_of(const std::string& url_or_path) {
    size_t pos = url_or_path.find_last_of("/\\");
    return (pos == std::string::npos) ? url_or_path : url_or_path.substr(pos + 1);
}

std::vector<DatasetEntry> parse_lichess_list(const std::string& list_text,
                                             DatasetKind kind,
                                             const std::string& category,
                                             const std::string& filter) {
    std::vector<DatasetEntry> out;
    std::istringstream ss(list_text);
    std::string line;
    while (std::getline(ss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        if (line.empty()) continue;
        if (line.rfind("http://", 0) != 0 && line.rfind("https://", 0) != 0) continue;
        if (!contains_ci(line, filter)) continue;

        DatasetEntry e;
        e.url_or_path = line;
        e.name        = basename_of(line);
        e.category    = category;
        e.kind        = kind;
        e.is_remote   = true;
        e.is_zst      = ends_with_ci(line, ".zst");
        e.is_zip      = ends_with_ci(line, ".zip");
        out.push_back(std::move(e));
    }
    return out;
}

} // anonymous namespace

std::string http_get_text(const std::string& url, int timeout_sec) {
    if (!is_safe_http_url(url)) return {};
    std::ostringstream cmd;
#ifdef _WIN32
    cmd << "curl.exe -sSL --fail --connect-timeout 15 --max-time " << timeout_sec
        << " " << shell_quote(url) << " 2>NUL";
    FILE* fp = _popen(cmd.str().c_str(), "rb");
#else
    cmd << "curl -sSL --fail --connect-timeout 15 --max-time " << timeout_sec
        << " " << shell_quote(url) << " 2>/dev/null";
    FILE* fp = popen(cmd.str().c_str(), "r");  // popen on POSIX does not accept "rb"
#endif
    if (!fp) return {};

    std::string body;
    char buf[16384];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0) {
        body.append(buf, n);
    }
#ifdef _WIN32
    _pclose(fp);
#else
    pclose(fp);
#endif
    return body;
}

bool http_download_file(const std::string& url, const std::string& out_path, int timeout_sec) {
    if (!is_safe_http_url(url)) return false;
    std::ostringstream cmd;
#ifdef _WIN32
    cmd << "curl.exe -sSL --fail --connect-timeout 15 --max-time " << timeout_sec
        << " -o " << shell_quote(out_path) << " " << shell_quote(url) << " 2>NUL";
#else
    cmd << "curl -sSL --fail --connect-timeout 15 --max-time " << timeout_sec
        << " -o " << shell_quote(out_path) << " " << shell_quote(url) << " 2>/dev/null";
#endif
    int rc = std::system(cmd.str().c_str());
    std::error_code ec;
    if (rc != 0) {
        // the start of a file whose transfer broke off would be taken for the whole file in the next run
        fs::remove(out_path, ec);
        return false;
    }
    return fs::exists(out_path, ec) && fs::file_size(out_path, ec) > 0;
}

std::vector<DatasetEntry> discover_lichess_standard(const std::string& filter) {
    std::string txt = http_get_text("https://database.lichess.org/standard/list.txt", 30);
    return parse_lichess_list(txt, DatasetKind::LICHESS_STANDARD_PGN, "standard", filter);
}

std::vector<DatasetEntry> discover_lichess_broadcast(const std::string& filter) {
    std::string txt = http_get_text("https://database.lichess.org/broadcast/list.txt", 30);
    return parse_lichess_list(txt, DatasetKind::LICHESS_BROADCAST_PGN, "broadcast", filter);
}

DatasetEntry lichess_eval_entry() {
    DatasetEntry e;
    e.url_or_path = "https://database.lichess.org/lichess_db_eval.jsonl.zst";
    e.name        = "lichess_db_eval.jsonl.zst";
    e.category    = "eval";
    e.kind        = DatasetKind::LICHESS_CLOUD_EVAL;
    e.is_remote   = true;
    e.is_zst      = true;
    e.is_zip      = false;
    return e;
}

DatasetEntry lichess_puzzle_entry() {
    DatasetEntry e;
    e.url_or_path = "https://database.lichess.org/lichess_db_puzzle.csv.zst";
    e.name        = "lichess_db_puzzle.csv.zst";
    e.category    = "puzzle";
    e.kind        = DatasetKind::LICHESS_PUZZLE_CSV;
    e.is_remote   = true;
    e.is_zst      = true;
    e.is_zip      = false;
    return e;
}

std::vector<DatasetEntry> parse_pgnmentor_html(const std::string& html, const std::string& filter) {
    std::vector<DatasetEntry> out;
    std::set<std::string> seen;

    std::string html_low = to_lower(html);
    size_t pos = 0;
    const size_t n = html.size();
    while (pos < n) {
        size_t href = html_low.find("href=", pos);
        if (href == std::string::npos) break;
        pos = href + 5;
        while (pos < n && std::isspace(static_cast<unsigned char>(html[pos]))) ++pos;
        if (pos >= n) break;

        char quote = html[pos];
        if (quote != '"' && quote != '\'') continue;
        ++pos;
        size_t end = html.find(quote, pos);
        if (end == std::string::npos) break;

        std::string link = html.substr(pos, end - pos);
        pos = end + 1;

        bool is_zip = ends_with_ci(link, ".zip");
        bool is_pgn = ends_with_ci(link, ".pgn");
        if (!is_zip && !is_pgn) continue;

        // make relative links absolute: https://www.pgnmentor.com/<link>
        std::string full_url;
        if (link.rfind("http://", 0) == 0 || link.rfind("https://", 0) == 0) {
            full_url = link;
        } else {
            while (!link.empty() && link.front() == '/') link.erase(link.begin());
            full_url = "https://www.pgnmentor.com/" + link;
        }

        if (!seen.insert(full_url).second) continue;
        if (!contains_ci(full_url, filter)) continue;

        std::string cat = "other";
        std::string low = to_lower(link);
        if (low.find("players/") != std::string::npos) cat = "players";
        else if (low.find("openings/") != std::string::npos) cat = "openings";
        else if (low.find("events/") != std::string::npos) cat = "events";

        DatasetEntry e;
        e.url_or_path = full_url;
        e.name        = basename_of(full_url);
        e.category    = cat;
        e.kind        = is_zip ? DatasetKind::PGNMENTOR_ZIP : DatasetKind::PGNMENTOR_PGN;
        e.is_remote   = true;
        e.is_zst      = false;
        e.is_zip      = is_zip;
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<DatasetEntry> discover_pgnmentor(const std::string& filter) {
    std::string html = http_get_text("https://www.pgnmentor.com/files.html", 30);
    return parse_pgnmentor_html(html, filter);
}

std::vector<DatasetEntry> discover_local(const std::string& path) {
    std::vector<DatasetEntry> out;
    std::error_code ec;

    auto classify_file = [&](const fs::path& p) {
        std::string s = p.string();
        std::string low = to_lower(s);

        DatasetEntry e;
        e.url_or_path = s;
        e.name        = p.filename().string();
        e.category    = "local";
        e.is_remote   = false;
        e.is_zst      = ends_with_ci(low, ".zst");
        e.is_zip      = ends_with_ci(low, ".zip");

        if (low.find(".jsonl") != std::string::npos) {
            e.kind = DatasetKind::LOCAL_EVAL_JSONL;
            out.push_back(std::move(e));
        } else if (low.find(".csv") != std::string::npos) {
            e.kind = DatasetKind::LOCAL_PUZZLE_CSV;
            out.push_back(std::move(e));
        } else if (ends_with_ci(low, ".pgn") || ends_with_ci(low, ".pgn.zst") || ends_with_ci(low, ".zip")) {
            e.kind = DatasetKind::LOCAL_PGN;
            out.push_back(std::move(e));
        }
    };

    fs::path root(path);
    if (!fs::exists(root, ec)) return out;

    if (fs::is_regular_file(root, ec)) {
        classify_file(root);
    } else if (fs::is_directory(root, ec)) {
        for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
            if (entry.is_regular_file(ec)) {
                classify_file(entry.path());
            }
        }
    }
    std::sort(out.begin(), out.end(),
              [](const DatasetEntry& a, const DatasetEntry& b) { return a.url_or_path < b.url_or_path; });
    return out;
}

} // namespace rs::Data

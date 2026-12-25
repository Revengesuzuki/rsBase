// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// PGN files as they are offered for download: .zip, .gz, .bz2 and .zst. The games go into the new PGN file one by one,
// so that a later import of the same archive under update adds only what is new in it. A .zip archive without a PGN
// file may hold a database of ChessBase or Scid instead.
#include "core/movetext.hpp"
#include "db/cbgame.hpp"
#include "db/unpack.hpp"

#include <memory>
#include <string_view>

namespace rs::db::cb {
namespace {

using movetext::is_tag_line;

// Cuts PGN text into games by the rule of the database core (Database::scan in rsdb.cpp): a tag begins a new game when
// moves came before it and it is outside a comment, or right after an empty line.
class Splitter {
public:
    // False when the PGN could not be written
    bool line(std::string_view l, GameTaker& sink, uint64_t& id) {
        if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
        const bool blank = l.find_first_not_of(" \t") == l.npos;
        bool good = true;
        if (is_tag_line(l) && (brace_ == 0 || blank_before_)) {
            if (moves_) good = end(sink, id);
            brace_ = 0;
            tags_ = true;
        } else if (!blank && tags_) {
            moves_ = true;
            for (const char c : l) {
                if (c == ';' && brace_ == 0) break;
                if (c == '{') ++brace_; else if (c == '}' && brace_) --brace_;
            }
        }
        blank_before_ = blank;
        if (!tags_) return good;   // text in front of the first game
        text_ += l;
        text_ += '\n';
        return good;
    }
    bool end(GameTaker& sink, uint64_t& id) {
        bool good = true;
        while (!text_.empty() && (text_.back() == '\n' || text_.back() == ' ' || text_.back() == '\t')) text_.pop_back();
        if (tags_) { text_ += "\n\n"; good = sink.add_text(text_, ++id); }
        text_.clear();
        tags_ = moves_ = false;
        blank_before_ = true;
        brace_ = 0;
        return good;
    }

private:
    std::string text_;
    bool tags_ = false, moves_ = false, blank_before_ = true;
    int brace_ = 0;
};

constexpr size_t LONGEST_LINE = size_t(64) << 20;            // no PGN file has one; something else was packed
constexpr uint64_t KEEP_FREE = uint64_t(256) << 20;          // on the disk

// ".pgn" of "folder/Games.PGN"; empty for what a Mac adds to an archive
std::string kind_of(const std::string& name) {
    const std::string file = name.substr(name.rfind('/') + 1);
    const size_t dot = file.rfind('.');
    return dot == file.npos || file.compare(0, 2, "._") == 0 ? "" : lower(file.substr(dot));
}
std::string stem_of(const std::string& name) { return lower(name.substr(0, name.size() - kind_of(name).size())); }

} // namespace

bool is_packed(const std::string& ext) { return ext == ".zip" || ext == ".gz" || ext == ".bz2" || ext == ".zst"; }

bool import_packed(const fs::path& main, const fs::path& target, GameTaker& sink, CbReport& rep, std::string& err, const CbProgress& progress) {
    const std::string ext = lower(u8(main.extension()));
    std::error_code ec;
    const uint64_t total = fs::file_size(main, ec);
    uint64_t done = 0, id = 0;
    std::vector<ZipEntry> files;
    if (ext == ".zip") {
        if (!zip_entries(main, files, err)) return false;
        const size_t all = files.size();
        std::erase_if(files, [](const ZipEntry& e) { return kind_of(e.name) != ".pgn"; });
        if (files.empty()) { err = "This archive holds no PGN file and no database."; return false; }
        if (all > files.size()) rep.lost["other files in the archive"] = all - files.size();
    } else files.resize(1);
    rep.format = ext.substr(1);
    for (char& c : rep.format) if (c >= 'a') c = char(c - 'a' + 'A');

    std::vector<uint8_t> piece(size_t(1) << 20);
    uint64_t checked = 0;
    for (const ZipEntry& e : files) {
        std::unique_ptr<ByteStream> in = ext == ".zip" ? zip_open(main, e, err, &done)
            : unpacked(file_part(main, 0, total, &done), ext == ".gz" ? Packing::Gzip : ext == ".bz2" ? Packing::Bzip2 : Packing::Zstd);
        if (!in) return false;
        Splitter games;
        std::string rest;
        bool first = true, good = true;
        for (size_t got; good && (got = in->read(piece.data(), piece.size())) > 0;) {
            if (progress) progress(done, total, false);
            if ((checked += got) > KEEP_FREE / 8) {
                checked = 0;
                if (const auto s = fs::space(target.parent_path(), ec); !ec && s.available < KEEP_FREE) { err = "The disk is nearly full. The games were not imported."; return false; }
            }
            rest.append(reinterpret_cast<const char*>(piece.data()), got);
            if (first && rest.compare(0, 3, "\xef\xbb\xbf") == 0) rest.erase(0, 3);
            first = false;
            size_t at = 0;
            for (size_t e2; good && (e2 = rest.find('\n', at)) != rest.npos; at = e2 + 1) good = games.line(std::string_view(rest).substr(at, e2 - at), sink, id);
            rest.erase(0, at);
            if (rest.size() > LONGEST_LINE) { err = "This file holds no games in PGN format."; return false; }
        }
        if (!in->failed().empty()) { err = "This file is damaged or cut short. Download it again."; return false; }
        if (good && !rest.empty()) good = games.line(rest, sink, id);
        if (!good || !games.end(sink, id)) { err = "Writing the PGN file failed (is the disk full?)."; return false; }
    }
    rep.records = id;
    if (!id) { err = "This file holds no games in PGN format."; return false; }
    if (progress) progress(total, total, false);
    return true;
}

bool unzip_database(const fs::path& zip, const fs::path& dir, std::vector<fs::path>& written, fs::path& inner, std::string& err, const CbProgress& progress) {
    std::vector<ZipEntry> files;
    if (!zip_entries(zip, files, err)) return false;
    const ZipEntry* found = nullptr;
    for (const ZipEntry& e : files) {
        const std::string kind = kind_of(e.name);
        if (kind == ".pgn") return true;   // import_packed takes it from here
        if (!found && !is_packed(kind) && kind != ".cbz" && cb_is_database("x" + kind)) found = &e;
    }
    if (!found) return true;
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string stem = stem_of(found->name);
    std::vector<uint8_t> piece(size_t(1) << 20);
    uint64_t done = 0, total = 0;
    std::erase_if(files, [&](const ZipEntry& e) { return stem_of(e.name) != stem; });
    for (const ZipEntry& e : files) total += e.packed;
    for (const ZipEntry& e : files) {
        const fs::path p = dir / ("database" + kind_of(e.name));
        std::unique_ptr<ByteStream> in = zip_open(zip, e, err, &done);
        if (!in) return false;
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        written.push_back(p);
        for (size_t got; (got = in->read(piece.data(), piece.size())) > 0;) {
            out.write(reinterpret_cast<const char*>(piece.data()), std::streamsize(got));
            if (progress) progress(done, total, true);
        }
        out.close();
        if (!in->failed().empty()) { err = "This file is damaged or cut short. Download it again."; return false; }
        if (!out) { err = "A file could not be written while unpacking the archive (is the disk full?)."; return false; }
        if (cb_is_database(u8(p)) && inner.empty()) inner = p;
    }
    return true;
}

} // namespace rs::db::cb

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/safefile.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <system_error>
#include <thread>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <unistd.h>
#endif

namespace rs::db {

namespace fs = std::filesystem;

namespace {

fs::path with_suffix(const fs::path& p, const char* suffix) {
    fs::path q = p;
    q += suffix;
    return q;
}

// "2026-12-17 03.45.12" or "2026-12-17 03.45.12-2" (a second backup within the same second)
bool is_stamp(std::string_view s) {
    static const char shape[] = "dddd-dd-dd dd.dd.dd";
    if (s.size() < 19) return false;
    for (size_t i = 0; i < 19; ++i) {
        const bool digit = s[i] >= '0' && s[i] <= '9';
        if (shape[i] == 'd' ? !digit : s[i] != shape[i]) return false;
    }
    if (s.size() == 19) return true;
    if (s[19] != '-' || s.size() == 20) return false;
    return std::all_of(s.begin() + 20, s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::string u8(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

}  // namespace

bool sync_file(const fs::path& file) {
#ifdef _WIN32
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
#else
    const int fd = ::open(file.c_str(), O_RDONLY);
    if (fd < 0) return false;
#  ifdef __APPLE__
    // on macOS fsync leaves the data in the drive's own cache; F_FULLFSYNC empties that too
    bool ok = ::fcntl(fd, F_FULLFSYNC) == 0 || ::fsync(fd) == 0;
#  else
    bool ok = ::fsync(fd) == 0;
#  endif
    ::close(fd);
    return ok;
#endif
}

void sync_dir(const fs::path& dir) {
#ifdef _WIN32
    (void)dir;   // NTFS writes the folder entry with the rename (MOVEFILE_WRITE_THROUGH)
#else
    const int fd = ::open(dir.empty() ? "." : dir.c_str(), O_RDONLY);
    if (fd < 0) return;
    ::fsync(fd);
    ::close(fd);
#endif
}

bool replace_file(const fs::path& from, const fs::path& to, std::string& err) {
#ifdef _WIN32
    DWORD code = 0;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        code = GetLastError();
        if (code != ERROR_SHARING_VIOLATION && code != ERROR_ACCESS_DENIED && code != ERROR_LOCK_VIOLATION) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    err = std::error_code(int(code), std::system_category()).message();
    while (!err.empty() && (err.back() == '\n' || err.back() == '\r' || err.back() == ' ')) err.pop_back();
    if (code == ERROR_SHARING_VIOLATION || code == ERROR_ACCESS_DENIED || code == ERROR_LOCK_VIOLATION)
        err += " (another program has the file open)";
    return false;
#else
    std::error_code ec;
    fs::rename(from, to, ec);
    if (ec) { err = ec.message(); return false; }
    sync_dir(to.parent_path());
    return true;
#endif
}

std::string backup_stamp(std::time_t when) {
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &when);
#else
    localtime_r(&when, &tm);
#endif
    char buf[80];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d.%02d.%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

fs::path backup_folder(const fs::path& database) { return database.parent_path() / "rsBase backups"; }

bool make_backup(const fs::path& database, const std::string& stamp, bool copy, fs::path& made, std::string& err) {
    std::error_code ec;
    const fs::path dir = backup_folder(database);
    fs::create_directories(dir, ec);
    if (ec) { err = ec.message(); return false; }
    const std::string stem = u8(database.stem()), ext = u8(database.extension());
    fs::path target;
    for (int n = 1; n < 1000; ++n) {
        const std::string name = stem + ' ' + stamp + (n > 1 ? '-' + std::to_string(n) : std::string()) + ext;
        target = dir / fs::path(std::u8string(name.begin(), name.end()));
        if (!fs::exists(target, ec)) break;
    }
    if (!copy) {
        fs::create_hard_link(database, target, ec);
        if (!ec) { sync_dir(dir); made = target; return true; }
        ec.clear();   // FAT, exFAT and some network drives have no hard links: copy
    }
    const fs::path part = with_suffix(target, ".part");
    fs::copy_file(database, part, fs::copy_options::overwrite_existing, ec);
    if (ec || !sync_file(part)) {
        err = ec ? ec.message() : "the copy could not be written to the disk";
        fs::remove(part, ec);
        return false;
    }
    if (!replace_file(part, target, err)) { fs::remove(part, ec); return false; }
    made = target;
    return true;
}

std::vector<BackupInfo> list_backups(const fs::path& database) {
    std::vector<BackupInfo> out;
    std::error_code ec;
    const std::string prefix = u8(database.stem()) + ' ', ext = u8(database.extension());
    for (fs::directory_iterator it(backup_folder(database), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string name = u8(it->path().filename());
        if (name.size() <= prefix.size() + ext.size() || name.compare(0, prefix.size(), prefix) != 0) continue;
        if (name.compare(name.size() - ext.size(), ext.size(), ext) != 0) continue;
        const std::string stamp = name.substr(prefix.size(), name.size() - prefix.size() - ext.size());
        if (!is_stamp(stamp)) continue;
        BackupInfo b;
        b.file = it->path();
        b.stamp = stamp;
        b.size = uint64_t(it->file_size(ec));
        if (ec) { ec.clear(); b.size = 0; }
        out.push_back(std::move(b));
    }
    // "…12-2" is later than "…12": compare the 19 date characters, then the counter as a number
    auto counter = [](const std::string& s) { return s.size() > 20 ? std::stoul(s.substr(20)) : 1ul; };
    std::sort(out.begin(), out.end(), [&](const BackupInfo& a, const BackupInfo& b) {
        const int c = a.stamp.compare(0, 19, b.stamp, 0, 19);
        return c != 0 ? c > 0 : counter(a.stamp) > counter(b.stamp);
    });
    return out;
}

int prune_backups(const fs::path& database, int keep) {
    const auto all = list_backups(database);
    int gone = 0;
    std::error_code ec;
    for (size_t i = size_t(std::max(keep, 0)); i < all.size(); ++i)
        if (fs::remove(all[i].file, ec)) ++gone;
    return gone;
}

// ---- appends ----

bool append_recover(const fs::path& file) {
    const fs::path note = with_suffix(file, ".rsdb-append");
    std::error_code ec;
    if (!fs::exists(note, ec)) return false;
    unsigned long long before = 0;
    bool known = false;
    {
        std::ifstream in(note);
        std::string word;
        known = bool(in >> word >> before) && word == "rsbase-append";
    }
    bool cut = false;
    // A note that was itself cut short says nothing about the file; then the file is left alone.
    if (known) {
        const auto now = fs::file_size(file, ec);
        if (!ec && now > before) {
            fs::resize_file(file, before, ec);
            cut = !ec;
            if (cut) sync_file(file);
        }
    }
    fs::remove(note, ec);
    return cut;
}

bool append_begin(const fs::path& file) {
    append_recover(file);
    std::error_code ec;
    auto size = fs::file_size(file, ec);
    if (ec) size = 0;   // the file does not exist yet
    const fs::path note = with_suffix(file, ".rsdb-append");
    {
        std::ofstream o(note, std::ios::trunc);
        o << "rsbase-append " << size << '\n';
        o.flush();
        if (!o) { o.close(); fs::remove(note, ec); return false; }
    }
    if (!sync_file(note)) { fs::remove(note, ec); return false; }
    sync_dir(file.parent_path());
    return true;
}

void append_end(const fs::path& file) {
    sync_file(file);
    std::error_code ec;
    fs::remove(with_suffix(file, ".rsdb-append"), ec);
}

} // namespace rs::db

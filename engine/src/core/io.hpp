// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// A single lock for all output. The search thread (info, bestmove) and the main thread (readyok, info string) write
// to std::cout at the same time, and with sync_with_stdio(false) std::cout is not thread-safe.
//
//   rs::out() << "readyok" << std::endl;     the lock is held until the end of the expression
//
// When a line is built from several statements, take std::lock_guard<std::recursive_mutex> lk(rs::io_mutex()) before
// the first one. The lock is recursive, so nested rs::out() calls cannot deadlock.
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>

namespace rs {

inline std::recursive_mutex& io_mutex() {
    static std::recursive_mutex m;
    return m;
}

class LockedOut {
public:
    LockedOut() : lock_(io_mutex()) {}
    template <class T>
    LockedOut& operator<<(const T& v) { std::cout << v; return *this; }
    LockedOut& operator<<(std::ostream& (*manip)(std::ostream&)) { std::cout << manip; return *this; }
private:
    std::unique_lock<std::recursive_mutex> lock_;
};

// std::cout with the lock held. The temporary is destroyed at the end of the full expression and releases the lock.
inline LockedOut out() { return LockedOut(); }

// A path in a UCI command as a file name. rsBase sends UTF-8. On Windows a string would be read in the ANSI code page,
// which is what older chess programs send, so that is the second try.
inline std::filesystem::path path_arg(const std::string& s) {
#ifdef _WIN32
    try {
        const std::filesystem::path p(std::u8string(s.begin(), s.end()));
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) return p;
    } catch (const std::exception&) {}   // not UTF-8
#endif
    return std::filesystem::path(s);
}

} // namespace rs

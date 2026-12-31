// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "zstd_stream.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX   // windows.h must not define min and max as macros, which would break std::min and std::max
#endif
#include <windows.h>
#define RS_POPEN  _popen
#define RS_PCLOSE _pclose
#define RS_POPEN_READ "rb"   // binary mode, because CRLF translation corrupts .zst data on Windows
#else
#include <dlfcn.h>
#define RS_POPEN  popen
#define RS_PCLOSE pclose
#define RS_POPEN_READ "r"    // popen on POSIX knows only "r" and "w" (macOS rejects "rb" with EINVAL)
#endif

namespace rs::Data {

namespace {

// the few ZSTD definitions needed here, with the same layout as in zstd.h
struct ZSTD_inBuffer {
    const void* src;
    size_t size;
    size_t pos;
};

struct ZSTD_outBuffer {
    void* dst;
    size_t size;
    size_t pos;
};

using FnCreateDStream     = void* (*)();
using FnFreeDStream       = size_t (*)(void*);
using FnInitDStream       = size_t (*)(void*);
using FnDecompressStream  = size_t (*)(void*, ZSTD_outBuffer*, ZSTD_inBuffer*);
using FnIsError           = unsigned (*)(size_t);
using FnDStreamInSize     = size_t (*)();
using FnDStreamOutSize    = size_t (*)();

struct ZstdLib {
    bool loaded = false;
    std::string loaded_path;
#ifdef _WIN32
    HMODULE handle = nullptr;
#else
    void* handle = nullptr;
#endif
    FnCreateDStream    createDStream = nullptr;
    FnFreeDStream      freeDStream = nullptr;
    FnInitDStream      initDStream = nullptr;
    FnDecompressStream decompressStream = nullptr;
    FnIsError          isError = nullptr;
    FnDStreamInSize    dStreamInSize = nullptr;
    FnDStreamOutSize   dStreamOutSize = nullptr;

    bool try_load(const char* path) {
#ifdef _WIN32
        // By name only from the folder of this program and from System32, never from the current folder
        const bool full = std::strchr(path, '\\') != nullptr;
        HMODULE h = LoadLibraryExA(path, nullptr, full ? LOAD_WITH_ALTERED_SEARCH_PATH : LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!h) return false;
        auto sym = [h](const char* name) -> void* {
            return reinterpret_cast<void*>(GetProcAddress(h, name));
        };
#else
        void* h = dlopen(path, RTLD_LAZY);
        if (!h) return false;
        auto sym = [h](const char* name) -> void* { return dlsym(h, name); };
#endif
        auto c = reinterpret_cast<FnCreateDStream>(sym("ZSTD_createDStream"));
        auto f = reinterpret_cast<FnFreeDStream>(sym("ZSTD_freeDStream"));
        auto i = reinterpret_cast<FnInitDStream>(sym("ZSTD_initDStream"));
        auto d = reinterpret_cast<FnDecompressStream>(sym("ZSTD_decompressStream"));
        auto e = reinterpret_cast<FnIsError>(sym("ZSTD_isError"));
        auto in_sz = reinterpret_cast<FnDStreamInSize>(sym("ZSTD_DStreamInSize"));
        auto out_sz = reinterpret_cast<FnDStreamOutSize>(sym("ZSTD_DStreamOutSize"));

        if (!c || !f || !i || !d || !e) {
#ifdef _WIN32
            FreeLibrary(h);
#else
            dlclose(h);
#endif
            return false;
        }
        handle = h;
        createDStream = c;
        freeDStream = f;
        initDStream = i;
        decompressStream = d;
        isError = e;
        dStreamInSize = in_sz;
        dStreamOutSize = out_sz;
        loaded = true;
        loaded_path = path;
        return true;
    }

    ZstdLib() {
#ifdef _WIN32
        std::vector<std::string> candidates = {
            "libzstd.dll",
            "zstd.dll",
            "C:\\Program Files\\Git\\ucrt64\\bin\\libzstd.dll",
            "C:\\Program Files\\Git\\mingw64\\bin\\libzstd.dll"
        };
        if (const char* localapp = std::getenv("LOCALAPPDATA")) {
            std::string base(localapp);
            candidates.push_back(base + "\\Programs\\Git\\mingw64\\bin\\libzstd.dll");
            candidates.push_back(base + "\\Programs\\Git\\ucrt64\\bin\\libzstd.dll");
        }
        for (const auto& p : candidates) {
            if (try_load(p.c_str())) break;
        }
#else
        const char* candidates[] = {
#ifdef __APPLE__
            // Full paths only: for a bare name dlopen on macOS also looks in the current folder, and it does not look
            // in the folders of Homebrew and MacPorts by itself
            "/opt/homebrew/lib/libzstd.1.dylib",   // Homebrew, Apple Silicon
            "/opt/homebrew/lib/libzstd.dylib",
            "/usr/local/lib/libzstd.1.dylib",      // Homebrew, Intel Mac
            "/usr/local/lib/libzstd.dylib",
            "/opt/local/lib/libzstd.1.dylib"       // MacPorts
#else
            "libzstd.so.1",
            "libzstd.so",
            "/usr/lib/x86_64-linux-gnu/libzstd.so.1",
            "/usr/lib/aarch64-linux-gnu/libzstd.so.1"
#endif
        };
        for (const char* p : candidates) {
            if (try_load(p)) break;
        }
#endif
    }
};

const ZstdLib& zstd_lib() {
    static const ZstdLib lib;
    return lib;
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        char a = s[off + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = char(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = char(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

} // anonymous namespace

bool is_safe_http_url(const std::string& url) {
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0)
        return false;
    if (url.size() <= 8) return false;
    for (unsigned char c : url) {
        if (c <= 0x20 || c == 0x7F) return false; // control characters and spaces
        if (c == '"' || c == '\'' || c == '`' || c == '$' || c == ';'
            || c == '|' || c == '<' || c == '>' || c == '^' || c == '\\')
            return false;
    }
    return true;
}

std::string shell_quote(const std::string& s) {
#ifdef _WIN32
    std::string out = "\"";
    for (char c : s) {
        if (c == '\r' || c == '\n' || c == '\0' || c == '"') continue;
        out += c;
    }
    out += "\"";
    return out;
#else
    std::string out = "'";
    for (char c : s) {
        if (c == '\0') continue;
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
#endif
}

// ---------------- PlainLineReader ----------------

PlainLineReader::PlainLineReader(FILE* fp, bool is_pipe)
    : fp_(fp), is_pipe_(is_pipe), buf_(65536) {}

PlainLineReader::~PlainLineReader() {
    if (fp_) {
        if (is_pipe_) RS_PCLOSE(fp_);
        else std::fclose(fp_);
        fp_ = nullptr;
    }
}

bool PlainLineReader::next_line(std::string& line) {
    line.clear();
    if (!fp_) return false;

    while (true) {
        if (buf_pos_ < buf_len_) {
            const char* start = buf_.data() + buf_pos_;
            size_t avail = buf_len_ - buf_pos_;
            const void* nl = std::memchr(start, '\n', avail);
            if (nl) {
                size_t chunk = static_cast<const char*>(nl) - start;
                line.append(start, chunk);
                buf_pos_ += chunk + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                return true;
            } else {
                line.append(start, avail);
                buf_pos_ = buf_len_;
            }
        }

        if (eof_) {
            if (!line.empty()) {
                if (line.back() == '\r') line.pop_back();
                return true;
            }
            return false;
        }

        buf_len_ = std::fread(buf_.data(), 1, buf_.size(), fp_);
        buf_pos_ = 0;
        bytes_read_ += buf_len_;
        if (buf_len_ == 0) {
            eof_ = true;
        }
    }
}

// ---------------- ZstdLineReader ----------------

bool ZstdLineReader::is_libzstd_available() {
    return zstd_lib().loaded;
}

std::string ZstdLineReader::backend_info() {
    const auto& lib = zstd_lib();
    if (lib.loaded) return "libzstd (" + lib.loaded_path + ")";
    return "unavailable (zstd CLI fallback)";
}

ZstdLineReader::ZstdLineReader(FILE* fp, bool is_pipe)
    : fp_(fp), is_pipe_(is_pipe) {
    const auto& lib = zstd_lib();
    if (!fp_ || !lib.loaded) return;

    dstream_ = lib.createDStream();
    if (!dstream_) return;
    size_t init_res = lib.initDStream(dstream_);
    if (lib.isError(init_res)) {
        lib.freeDStream(dstream_);
        dstream_ = nullptr;
        return;
    }

    size_t in_cap  = lib.dStreamInSize  ? lib.dStreamInSize()  : size_t(131072);
    size_t out_cap = lib.dStreamOutSize ? lib.dStreamOutSize() : size_t(131072);
    in_buf_.resize(std::max<size_t>(in_cap, 65536));
    out_buf_.resize(std::max<size_t>(out_cap, 65536));
}

ZstdLineReader::~ZstdLineReader() {
    if (dstream_ && zstd_lib().loaded) {
        zstd_lib().freeDStream(dstream_);
        dstream_ = nullptr;
    }
    if (fp_) {
        if (is_pipe_) RS_PCLOSE(fp_);
        else std::fclose(fp_);
        fp_ = nullptr;
    }
}

bool ZstdLineReader::refill_output() {
    if (!dstream_ || !fp_ || stream_error_) return false;
    const auto& lib = zstd_lib();

    out_pos_ = 0;
    out_size_ = 0;

    while (out_size_ == 0) {
        if (in_pos_ >= in_size_ && !input_eof_) {
            in_size_ = std::fread(in_buf_.data(), 1, in_buf_.size(), fp_);
            in_pos_ = 0;
            bytes_read_ += in_size_;
            if (in_size_ == 0) {
                input_eof_ = true;
            }
        }

        if (input_eof_ && in_pos_ >= in_size_) {
            // return what is still buffered in dstream_ before ending
            if (last_ret_ == 0) return false;
            ZSTD_inBuffer  empty_in { nullptr, 0, 0 };
            ZSTD_outBuffer out      { out_buf_.data(), out_buf_.size(), 0 };
            size_t ret = lib.decompressStream(dstream_, &out, &empty_in);
            out_size_ = out.pos;
            if (lib.isError(ret)) {
                stream_error_ = true;
                return out_size_ > 0;
            }
            last_ret_ = ret;
            if (out_size_ == 0) return false;
            return true;
        }

        ZSTD_inBuffer  in  { in_buf_.data(),  in_size_, in_pos_ };
        ZSTD_outBuffer out { out_buf_.data(), out_buf_.size(), 0 };

        size_t ret = lib.decompressStream(dstream_, &out, &in);
        in_pos_ = in.pos;
        out_size_ = out.pos;

        if (lib.isError(ret)) {
            stream_error_ = true;
            return out_size_ > 0;
        }
        last_ret_ = ret;
    }
    return out_size_ > 0;
}

bool ZstdLineReader::next_line(std::string& line) {
    line.clear();
    if (!is_open()) return false;

    while (true) {
        if (out_pos_ < out_size_) {
            const char* start = out_buf_.data() + out_pos_;
            size_t avail = out_size_ - out_pos_;
            const void* nl = std::memchr(start, '\n', avail);
            if (nl) {
                size_t chunk = static_cast<const char*>(nl) - start;
                line.append(start, chunk);
                out_pos_ += chunk + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                return true;
            } else {
                line.append(start, avail);
                out_pos_ = out_size_;
            }
        }

        if (!refill_output()) {
            if (!line.empty()) {
                if (line.back() == '\r') line.pop_back();
                return true;
            }
            return false;
        }
    }
}

// ---------------- Factory Helpers ----------------

std::unique_ptr<ILineReader> open_local_reader(const std::string& path) {
    if (ends_with_ci(path, ".zst")) {
        if (ZstdLineReader::is_libzstd_available()) {
            FILE* fp = std::fopen(path.c_str(), "rb");
            if (!fp) return nullptr;
            auto reader = std::make_unique<ZstdLineReader>(fp, false);
            return reader->is_open() ? std::move(reader) : nullptr;
        } else {
            // without libzstd, use the zstd command line tool
            std::string cmd = "zstd -dc " + shell_quote(path);
            FILE* fp = RS_POPEN(cmd.c_str(), RS_POPEN_READ);
            if (!fp) return nullptr;
            return std::make_unique<PlainLineReader>(fp, true);
        }
    }

    if (ends_with_ci(path, ".zip")) {
#ifdef _WIN32
        std::string cmd = "tar.exe -xOf " + shell_quote(path) + " 2>NUL";
#else
        std::string cmd = "unzip -p " + shell_quote(path) + " 2>/dev/null";
#endif
        FILE* fp = RS_POPEN(cmd.c_str(), RS_POPEN_READ);
        if (!fp) return nullptr;
        return std::make_unique<PlainLineReader>(fp, true);
    }

    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return nullptr;
    return std::make_unique<PlainLineReader>(fp, false);
}

std::unique_ptr<ILineReader> open_url_reader(const std::string& url, bool is_zst) {
    if (!is_safe_http_url(url)) return nullptr;
#ifdef _WIN32
    std::string curl_cmd = "curl.exe -sSL --fail --connect-timeout 20 " + shell_quote(url) + " 2>NUL";
#else
    std::string curl_cmd = "curl -sSL --fail --connect-timeout 20 " + shell_quote(url) + " 2>/dev/null";
#endif
    if (is_zst) {
        if (ZstdLineReader::is_libzstd_available()) {
            FILE* fp = RS_POPEN(curl_cmd.c_str(), RS_POPEN_READ);
            if (!fp) return nullptr;
            auto reader = std::make_unique<ZstdLineReader>(fp, true);
            return reader->is_open() ? std::move(reader) : nullptr;
        } else {
            std::string cmd = curl_cmd + " | zstd -dc";
            FILE* fp = RS_POPEN(cmd.c_str(), RS_POPEN_READ);
            if (!fp) return nullptr;
            return std::make_unique<PlainLineReader>(fp, true);
        }
    } else {
        FILE* fp = RS_POPEN(curl_cmd.c_str(), RS_POPEN_READ);
        if (!fp) return nullptr;
        return std::make_unique<PlainLineReader>(fp, true);
    }
}

} // namespace rs::Data

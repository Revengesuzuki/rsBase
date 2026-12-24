// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include <cstdio>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rs::Data {

// Reads lines from plain files, .zst files, .zip archives or downloads.
class ILineReader {
public:
    virtual ~ILineReader() = default;

    // Reads the next line without its line ending. Returns false at the end or on an error.
    virtual bool next_line(std::string& line) = 0;

    // Bytes of input read so far (compressed size for .zst)
    virtual uint64_t bytes_read() const = 0;

    // Was the input opened successfully?
    virtual bool is_open() const = 0;
};

// Reads lines from a FILE*, which can be a file or the output of a process.
class PlainLineReader : public ILineReader {
public:
    PlainLineReader(FILE* fp, bool is_pipe);
    ~PlainLineReader() override;

    PlainLineReader(const PlainLineReader&) = delete;
    PlainLineReader& operator=(const PlainLineReader&) = delete;

    bool next_line(std::string& line) override;
    uint64_t bytes_read() const override { return bytes_read_; }
    bool is_open() const override { return fp_ != nullptr; }

private:
    FILE* fp_ = nullptr;
    bool is_pipe_ = false;
    uint64_t bytes_read_ = 0;
    std::vector<char> buf_;
    size_t buf_pos_ = 0;
    size_t buf_len_ = 0;
    bool eof_ = false;
};

// Decompresses .zst data from a file or a download. libzstd is loaded at run time, so it is not needed to build
// rsengine.
class ZstdLineReader : public ILineReader {
public:
    ZstdLineReader(FILE* fp, bool is_pipe);
    ~ZstdLineReader() override;

    ZstdLineReader(const ZstdLineReader&) = delete;
    ZstdLineReader& operator=(const ZstdLineReader&) = delete;

    bool next_line(std::string& line) override;
    uint64_t bytes_read() const override { return bytes_read_; }
    bool is_open() const override { return fp_ != nullptr && dstream_ != nullptr; }
    // after the last line: the file has an error or was cut off, so lines are missing
    bool damaged() const { return stream_error_ || (input_eof_ && last_ret_ != 0); }

    static bool is_libzstd_available();
    static std::string backend_info();

private:
    bool refill_output();

    FILE* fp_ = nullptr;
    bool is_pipe_ = false;
    void* dstream_ = nullptr;
    uint64_t bytes_read_ = 0;

    std::vector<uint8_t> in_buf_;
    size_t in_pos_ = 0;
    size_t in_size_ = 0;

    std::vector<char> out_buf_;
    size_t out_pos_ = 0;
    size_t out_size_ = 0;

    bool input_eof_ = false;
    bool stream_error_ = false;
    size_t last_ret_ = 0;
};

// Accepts only http:// and https:// URLs without characters that could break out of the shell quoting.
bool is_safe_http_url(const std::string& url);

// Quotes a path or URL for a popen command.
std::string shell_quote(const std::string& s);

// Opens a local file (.pgn, .jsonl, .csv, .zst, .zip).
std::unique_ptr<ILineReader> open_local_reader(const std::string& path);

// Opens a file on the web (.zst or plain text).
std::unique_ptr<ILineReader> open_url_reader(const std::string& url, bool is_zst);

} // namespace rs::Data

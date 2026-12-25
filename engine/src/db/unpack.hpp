// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Unpacks the formats in which games are offered for download: gzip (.gz), bzip2 (.bz2), Zstandard (.zst) and the
// files of a .zip archive. Everything is read as a stream, so a file may be larger than the memory. Written from the
// public descriptions: RFC 1950 to 1952 (deflate, gzip), RFC 8878 (Zstandard), PKWARE's APPNOTE (zip) and, for bzip2,
// the format as its own program reads it. Checksums are compared, and a damaged file ends with an error instead of
// wrong text.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace rs {

// Bytes that come one after another. read() gives fewer than n only at the end; a damaged input ends early as well,
// and then failed() says why.
class ByteStream {
public:
    virtual ~ByteStream() = default;
    virtual size_t read(uint8_t* to, size_t n) = 0;
    virtual const std::string& failed() const = 0;   // empty while all is well
};

enum class Packing : uint8_t { Stored, Deflate, Gzip, Bzip2, Zstd };

// The unpacked bytes of in
std::unique_ptr<ByteStream> unpacked(std::unique_ptr<ByteStream> in, Packing how);

// A part of a file. done, when given, follows how far it was read.
std::unique_ptr<ByteStream> file_part(const std::filesystem::path& p, uint64_t from, uint64_t size, uint64_t* done = nullptr);

struct ZipEntry {
    std::string name;            // as stored, "/" between folders
    uint64_t packed = 0, size = 0;
    uint64_t header = 0;         // where its local header is in the archive
    uint32_t crc = 0;
    uint16_t method = 0;
    bool encrypted = false;
};

// The files of a .zip archive, folders left out. False with a message when it is none or it is damaged.
bool zip_entries(const std::filesystem::path& zip, std::vector<ZipEntry>& out, std::string& err);

// One of them, unpacked. Null with a message for a method that is not known or an encrypted file.
std::unique_ptr<ByteStream> zip_open(const std::filesystem::path& zip, const ZipEntry& e, std::string& err, uint64_t* done = nullptr);

}  // namespace rs

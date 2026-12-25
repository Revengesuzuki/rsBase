// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// The update of rsBase from GitHub Releases. The app asks GitHub, downloads and unpacks; what can go wrong for good is
// here: which release is newer, whether a download is whole, and putting the new files in the place of the old ones.
//
// The new files are unpacked into a work folder on the same disk as the program:
//
//   work/new/...      the new files
//   work/old/...      the old ones, once they have been replaced
//   work/journal      which files are to be replaced, written before the first one is moved
//   work/ready        the version in work/new and the SHA-256 of each of its files, once they are complete and tried
//
// The new version can wait there for days until rsBase is closed, and a computer that goes off can leave files that were
// never written to the disk. So work/ready is written last, and compared before anything is replaced.
//
// Every step is a rename. When one fails, or the computer goes off between two of them, undo() puts the old files back,
// so there is either the whole old version or the whole new one. The program itself comes last.
#include <array>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rs::Update {

// SHA-256 (FIPS 180-4) as lower-case hex
class Sha256 {
public:
    void add(const void* data, size_t n);
    std::string hex();

private:
    void block(const uint8_t* p);
    std::array<uint32_t, 8> h_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::array<uint8_t, 64> buf_{};
    size_t used_ = 0;
    uint64_t len_ = 0;
};
std::string sha256_file(const std::filesystem::path& p);   // "" when the file cannot be read

struct Release {
    std::string version;       // "2.9.0"
    std::string name;          // the package for this system; empty when the release has none
    uint64_t size = 0;
    std::string sha256;        // as GitHub gives it, or empty
    std::string notes;         // readable text without Markdown
};

// The release in GitHub's answer when it is newer than `own` and has a package for `system` ("windows-x64" ...). A
// draft, a pre-release and a version that is not newer give nothing; err says when the answer makes no sense.
std::optional<Release> newest(std::string_view json, const std::string& own, const std::string& system, std::string& err);

// The small package: everything but the puzzles and the tablebases, which stay as they are
std::string package_name(const std::string& system);

// Release notes for reading in the app: no tables, no link targets, "• " for list items
std::string plain_notes(std::string_view markdown);

// Is the download the file of the release? `sums` is the text of SHA256SUMS-app.txt, `digest` what GitHub said (may be
// empty). The size, the list and the digest all have to agree.
bool verify(const std::filesystem::path& file, uint64_t size, const std::string& digest, const std::string& sums, std::string& err);

// Puts the files of work/new into root and keeps the old ones in work/old. A file that exists in a folder for data
// (keeps_own) stays as it is, and nothing that is not in work/new is touched. `last` is moved last. False: everything is as it was,
// or, if `err` says so, undo() has to try again later.
bool install(const std::filesystem::path& work, const std::filesystem::path& root, const std::string& last, std::string& err);

// Finishes nothing, takes back everything: for an install that did not get to its end, or with `finished` also for one
// that did, when the new version does not open. True when root holds one whole version (also when there was nothing to
// take back).
bool undo(const std::filesystem::path& work, const std::filesystem::path& root, std::string& err, bool finished = false);

// Writes work/new to the disk for good and then work/ready about it.
bool seal(const std::filesystem::path& work, const std::string& version, std::string& err);
// The version that waits in work, when it is newer than `own` and every file is as seal() found it. Otherwise "".
std::string sealed(const std::filesystem::path& work, const std::string& own, std::string& err);

// Folders whose files may be the user's by now
bool keeps_own(std::string_view path);

// "update <what> <arguments>", every argument percent-encoded:
//   update newest <own version> <system> <file with GitHub's answer>
//                                     newest <version> <package> <size> <sha256 or -> <notes>  |  newest none
//   update verify <file> <size> <sha256 or -> <file with the list of sums>             verified
//   update install <work> <root> <last file>                                           installed
//   update undo <work> <root>                                                          undone
//   update back <work> <root>            undo, also after a finished install           undone
//   update seal <work> <version>                                                       sealed <version>
//   update sealed <work> <own version>                                                 sealed <version>
// or "error <text>"
void command(const std::string& line, std::ostream& out);

} // namespace rs::Update

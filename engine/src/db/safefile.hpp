// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Writing a database so that a crash or a power cut cannot damage it, and keeping dated copies of what was there
// before.
//
// A file is replaced in three steps: the new text goes to a temporary file beside it, that file is flushed to the
// disk, and a rename puts it in place. At every moment the name holds either the whole old file or the whole new
// one. Before the rename the old file can be kept as a backup in the folder "rsBase backups" beside the database:
//
//   games\My games.pgn
//   games\rsBase backups\My games 2026-12-17 03.45.12.pgn
//
// Appending to a file cannot be done that way without copying it, so an append leaves a small note with the old
// length while it runs (<file>.rsdb-append). If the note is still there later, the append did not finish and the
// file is cut back to that length.
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace rs::db {

// Asks the system to write a closed file (or a folder entry) to the disk. False when that failed.
bool sync_file(const std::filesystem::path& file);
void sync_dir(const std::filesystem::path& dir);

// Puts `from` in the place of `to` in one step; `to` may exist. On failure both files are as they were and err has
// the reason. A file held open for a moment by another program (a virus scanner, the search index) is retried for
// about a second.
bool replace_file(const std::filesystem::path& from, const std::filesystem::path& to, std::string& err);

// ---- backups ----

struct BackupInfo {
    std::filesystem::path file;
    std::string stamp;        // "2026-12-17 03.45.12", local time; sorts by age
    uint64_t size = 0;
};

std::string backup_stamp(std::time_t when);
std::filesystem::path backup_folder(const std::filesystem::path& database);

// Keeps the present `database` file under a dated name. This is a hard link where the disk allows one (no time, and
// no space until the database is replaced) and a full copy elsewhere. A hard link is only right when the database
// is replaced by a rename afterwards; pass copy = true when the file will be changed in place.
bool make_backup(const std::filesystem::path& database, const std::string& stamp, bool copy,
                 std::filesystem::path& made, std::string& err);

// The backups of one database, newest first
std::vector<BackupInfo> list_backups(const std::filesystem::path& database);

// Deletes all but the newest `keep` backups of one database; returns how many were deleted
int prune_backups(const std::filesystem::path& database, int keep);

// ---- one writer at a time ----

// Held while a database file is written. Several cores can be at work on one file: an import runs in its own process,
// and so does an update of the titled players' games. The lock is an empty file in the system's temporary folder, and
// the system lets go of it when the program ends, also after a crash. It keeps out rsBase only; other programs do not
// know it. Where no lock can be made, held() is true and everything works as it would without one.
class WriteLock {
public:
    WriteLock(const std::filesystem::path& database, int wait_ms);
    ~WriteLock();
    WriteLock(const WriteLock&) = delete;
    WriteLock& operator=(const WriteLock&) = delete;
    bool held() const { return held_; }

private:
    std::filesystem::path file_;
    intptr_t handle_ = -1;
    bool held_ = false;
};

constexpr int WRITE_WAIT_MS = 10000;

// ---- appends ----
//
// To add games to a file: take the WriteLock, append_recover(file), write them to append_text(file), then append_join
// and append_end.

// Where the text to add is written first
std::filesystem::path append_text(const std::filesystem::path& file);

// Adds the text to the end of the file, behind one empty line. When it fails, the part that was written is taken out
// again, unless another program has written behind it, and nothing is left beside the file. If the program dies on the way, the next append_recover takes the part that was written out again.
// It does so with a finished append only if cut_whole is set, for a caller with more to write before append_end.
bool append_join(const std::filesystem::path& file, bool cut_whole);
void append_end(const std::filesystem::path& file);

// Cuts off what an unfinished append left behind, and nothing else: bytes that are not from append_text stay. True when
// the file was cut.
bool append_recover(const std::filesystem::path& file);

} // namespace rs::db

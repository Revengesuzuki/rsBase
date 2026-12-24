# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Builds rsBase's "Grandmaster games" database from the Lichess broadcast files (CPU only, needs no GPU quota).
# Input: the rsengine-src dataset. Needs internet access (database.lichess.org). Output: the .pgn and a log in
# /kaggle/working. make_gmdb.cpp is embedded, because the source in the dataset may be too old to take the tournament
# name from BroadcastName.
FIRST, LAST = (2025, 1), (2026, 10)
OUT = '/kaggle/working/rsBase_Grandmasters_2025-01_2026-10.pgn'
MAKE_GMDB = r'''// make_gmdb: builds the "Grandmaster games" database of rsBase from Lichess broadcast files.
// Keeps the games in which both players have the GM title, standard chess from the normal start, with a result and
// at least 10 moves; drops engine / computer events and duplicates (same players, date and moves); writes the moves
// again from the board (no comments, clock times, engine evaluations or variations) with a fixed set of headers.
// Inputs are read in the order given (oldest first): .pgn or .pgn.zst (zstd through the engine's reader).
// Event: the tournament name. Lichess broadcast files keep it in BroadcastName; their Event tag is often the
// chapter title ("Round 3: Tari, Aryan - Matviishen, Viktor"), so BroadcastName wins when present. A missing Date
// is taken from UTCDate. Doubly encoded UTF-8 in a header is repaired.
// Running it on an existing database file (.pgn) applies the repairs to it as well.
//
// Build (from engine\\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tools/make_gmdb.cpp $(ls src/*/*.o | grep -v main) -o make_gmdb -pthread
// Run:
//   make_gmdb <out.pgn> <in1.pgn.zst> [in2 ...]
// Not part of rsBase itself: a tool for the shipped database (license of the result: CC BY-SA 4.0, as the source).

#include "core/bitboard.hpp"
#include "core/pgn.hpp"
#include "core/position.hpp"
#include "core/zobrist.hpp"
#include "data/zstd_stream.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

using namespace rs;

namespace {

const char* KEEP[] = {"Event", "Site", "Date", "Round", "White", "Black", "Result", "WhiteElo", "BlackElo",
                      "WhiteTitle", "BlackTitle", "ECO", "Opening", "TimeControl"};

// Some feeds encode UTF-8 twice ("2025å¹´..." for "2025年..."): every character is then below U+0100. Read as
// bytes, such a text is valid UTF-8 again; a real Latin-1 name ("Müller") is not, so it stays as it is.
std::string fix_double_utf8_once(const std::string& s) {
    std::string bytes;
    bool high = false;
    for (size_t i = 0; i < s.size(); ) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { bytes += char(c); ++i; continue; }
        if ((c == 0xC2 || c == 0xC3) && i + 1 < s.size() && (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80) {
            bytes += char(((c & 0x03) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F));
            high = true;
            i += 2;
            continue;
        }
        return s;   // a character from U+0100 up: not a doubly encoded text
    }
    if (!high) return s;
    // the bytes must be valid UTF-8 with at least one multi-byte character
    for (size_t i = 0; i < bytes.size(); ) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        const int n = c < 0x80 ? 0 : (c >= 0xC2 && c <= 0xDF) ? 1 : (c >= 0xE0 && c <= 0xEF) ? 2 : (c >= 0xF0 && c <= 0xF4) ? 3 : -1;
        if (n < 0) return s;
        for (int k = 1; k <= n; ++k)
            if (i + k >= bytes.size() || (static_cast<unsigned char>(bytes[i + k]) & 0xC0) != 0x80) return s;
        i += 1 + n;
    }
    return bytes;
}

// some feeds did it more than once ("Ã¥Â¼Â ..." for "张...": three layers); undo layer by layer
std::string fix_double_utf8(const std::string& s) {
    std::string cur = s;
    for (int i = 0; i < 4; ++i) {
        std::string next = fix_double_utf8_once(cur);
        if (next == cur) break;
        cur = std::move(next);
    }
    return cur;
}

std::string lower(std::string s) { for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }

struct Stats { long read = 0, kept = 0, not_gm = 0, no_result = 0, short_game = 0, variant = 0, engine = 0, bad_moves = 0, dup = 0; };

// Movetext from the board, wrapped at 80 columns like the rest of the file
std::string movetext(const std::vector<Move>& moves, const std::string& result) {
    Position pos;
    pos.set_fen(Position::START_FEN);
    std::deque<StateInfo> st;
    std::string out, line;
    auto put = [&](const std::string& tok) {
        if (!line.empty() && line.size() + 1 + tok.size() > 80) { out += line; out += '\\n'; line.clear(); }
        if (!line.empty()) line += ' ';
        line += tok;
    };
    for (Move m : moves) {
        if (pos.side_to_move() == WHITE) put(std::to_string(pos.game_ply() / 2 + 1) + ".");
        put(PGN::move_to_san(pos, m));
        st.emplace_back();
        pos.do_move(m, st.back());
    }
    put(result);
    out += line;
    out += '\\n';
    return out;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) { std::cerr << "usage: make_gmdb <out.pgn> <in1.pgn[.zst]> [in2 ...]\\n"; return 1; }
    Bitboards::init();
    Zobrist::init();
    std::ofstream out(argv[1], std::ios::binary);
    if (!out) { std::cerr << "cannot write " << argv[1] << "\\n"; return 1; }
    Stats s;
    std::unordered_set<std::string> seen;

    for (int a = 2; a < argc; ++a) {
        auto rd = Data::open_local_reader(argv[a]);
        if (!rd || !rd->is_open()) { std::cerr << "cannot read " << argv[a] << "\\n"; return 1; }
        const long before = s.kept;
        std::map<std::string, std::string> tags;
        std::string text;   // the whole game, for the PGN parser
        bool in_moves = false;
        auto finish = [&] {
            if (tags.empty()) { text.clear(); return; }
            ++s.read;
            auto tag = [&](const char* k) { auto it = tags.find(k); return it == tags.end() ? std::string() : it->second; };
            const std::string res = tag("Result"), variant = lower(tag("Variant")), ev = lower(tag("Event") + " " + tag("BroadcastName"));
            if (tag("WhiteTitle") != "GM" || tag("BlackTitle") != "GM") ++s.not_gm;
            else if (res != "1-0" && res != "0-1" && res != "1/2-1/2") ++s.no_result;
            else if ((!variant.empty() && variant != "standard") || !tag("FEN").empty() || tag("SetUp") == "1") ++s.variant;
            else if (ev.find("engine") != std::string::npos || ev.find("computer") != std::string::npos ||
                     ev.find("tcec") != std::string::npos || ev.find("bot ") != std::string::npos) ++s.engine;
            else {
                auto games = PGN::parse_string(text);
                if (games.size() != 1) ++s.bad_moves;
                else if (games[0].moves.size() < 19) ++s.short_game;   // 10 moves: White's 10th move is ply 19
                else {
                    std::string key = tag("White") + '|' + tag("Black") + '|' + tag("Date") + '|';
                    for (Move m : games[0].moves) { key += char(m.raw() & 0xFF); key += char(m.raw() >> 8); }
                    if (!seen.insert(key).second) ++s.dup;
                    else {
                        for (const char* k : KEEP) {
                            std::string v = fix_double_utf8(tag(k));
                            if (std::string(k) == "Event" && !tag("BroadcastName").empty()) v = fix_double_utf8(tag("BroadcastName"));
                            if (std::string(k) == "Date" && (v.empty() || v.find('?') != std::string::npos) && !tag("UTCDate").empty()) v = tag("UTCDate");
                            // some feeds write 2025-01-31; PGN (and the year filter) wants 2025.01.31
                            if (std::string(k) == "Date") for (char& c : v) if (c == '-' || c == '/') c = '.';
                            if (v.empty() && std::string(k) != "Event" && std::string(k) != "Result") continue;
                            out << '[' << k << " \\"" << v << "\\"]\\n";
                        }
                        out << '\\n' << movetext(games[0].moves, res) << '\\n';
                        ++s.kept;
                    }
                }
            }
            tags.clear();
            text.clear();
            in_moves = false;
        };
        for (std::string line; rd->next_line(line); ) {
            if (!line.empty() && line[0] == '[') {
                if (in_moves) finish();
                // [Key "Value"]
                const size_t sp = line.find(' '), q1 = line.find('"'), q2 = line.rfind('"');
                if (sp != std::string::npos && q1 != std::string::npos && q2 > q1) tags[line.substr(1, sp - 1)] = line.substr(q1 + 1, q2 - q1 - 1);
            } else if (!line.empty()) in_moves = true;
            text += line;
            text += '\\n';
        }
        finish();
        std::cerr << argv[a] << ": " << (s.kept - before) << " games kept\\n";
    }
    std::cerr << "read " << s.read << ", kept " << s.kept << " (not both GM " << s.not_gm << ", no result " << s.no_result
              << ", variant / set-up " << s.variant << ", engine events " << s.engine << ", unreadable " << s.bad_moves
              << ", under 10 moves " << s.short_game << ", duplicates " << s.dup << ")\\n";
    return out ? 0 : 1;
}
'''
import ctypes.util, glob, os, shutil, subprocess, sys, threading, time, urllib.request

t0 = time.time()
mk = [p for p in glob.glob('/kaggle/input/**/Makefile', recursive=True) if os.path.isdir(os.path.join(os.path.dirname(p), 'src'))]
assert mk, 'rsengine-src not attached'
work = '/kaggle/temp/engine'
shutil.copytree(os.path.dirname(mk[0]), work, dirs_exist_ok=True)
os.makedirs(os.path.join(work, 'tools'), exist_ok=True)
open(os.path.join(work, 'tools', 'make_gmdb.cpp'), 'w').write(MAKE_GMDB.replace('\\\\', '\\'))
r = subprocess.run('make -j4 rsengine ARCH=native', shell=True, cwd=work, capture_output=True, text=True)
print(r.stdout[-800:], r.stderr[-800:])
objs = [o for o in glob.glob(os.path.join(work, 'src', '*', '*.native.o'))]
r = subprocess.run(['g++', '-std=c++20', '-O2', '-Isrc', 'tools/make_gmdb.cpp', *objs, '-o', 'make_gmdb', '-pthread', '-ldl'],
                   cwd=work, capture_output=True, text=True)
print(r.stderr[-1500:])
exe = os.path.join(work, 'make_gmdb')
assert os.path.isfile(exe), 'make_gmdb build failed'
print('build', round(time.time() - t0), 's', flush=True)

months = []
y, m = FIRST
while (y, m) <= LAST:
    months.append(f'{y}-{m:02d}')
    y, m = (y + 1, 1) if m == 12 else (y, m + 1)
dl = '/kaggle/temp/broadcast'
os.makedirs(dl, exist_ok=True)
files = []
for mo in months:
    name = f'lichess_db_broadcast_{mo}.pgn.zst'
    dst = os.path.join(dl, name)
    if not os.path.exists(dst):
        for url in (f'https://database.lichess.org/broadcast/{name}', f'https://database.lichess.org/standard/{name}'):
            try:
                urllib.request.urlretrieve(url, dst + '.part')
                os.rename(dst + '.part', dst)
                break
            except Exception as e:
                print('  ', url, e)
    assert os.path.exists(dst), 'download failed: ' + name
    print(f'{mo}: {os.path.getsize(dst) / 1e6:7.1f} MB  ({time.time() - t0:.0f} s)', flush=True)
    files.append(dst)

inputs = files
if not ctypes.util.find_library('zstd') and not shutil.which('zstd'):
    # There is neither libzstd.so.1 nor a zstd command, so decompress each month into a named pipe when make_gmdb
    # opens it.
    subprocess.run([sys.executable, '-m', 'pip', 'install', '-q', 'zstandard'], check=True)
    import zstandard
    inputs = []
    for f in files:
        fifo = f[:-4]
        if os.path.exists(fifo): os.remove(fifo)
        os.mkfifo(fifo)
        inputs.append(fifo)
    def feed():
        for f, fifo in zip(files, inputs):
            with open(f, 'rb') as src, open(fifo, 'wb') as dst:
                zstandard.ZstdDecompressor().copy_stream(src, dst)
    threading.Thread(target=feed, daemon=True).start()

log = open('/kaggle/working/make_gmdb.log', 'w')
r = subprocess.run([exe, OUT, *inputs], cwd=work, stdout=log, stderr=subprocess.STDOUT)
log.close()
print(open('/kaggle/working/make_gmdb.log').read()[-3000:])
assert r.returncode == 0, 'make_gmdb failed'
ev = [l for l in open(OUT, encoding='utf-8', errors='replace') if l.startswith('[Event ')]
chapter = sum(1 for l in ev if l.startswith('[Event "Round ') or l.startswith('[Event "Game '))
print(f'done: {len(ev)} games, {chapter} with a chapter title as Event, {os.path.getsize(OUT) / 1e6:.1f} MB, {(time.time() - t0) / 60:.1f} min')

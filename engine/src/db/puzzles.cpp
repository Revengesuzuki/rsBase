// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/puzzles.hpp"

#include "core/movegen.hpp"
#include "core/position.hpp"
#include "data/zstd_stream.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numeric>
#include <random>
#include <string_view>
#include <unordered_map>

namespace rs::db {

namespace {

namespace fs = std::filesystem;

constexpr char MAGIC_V1[8] = {'R', 'S', 'P', 'Z', '1', 0, 0, 0};
constexpr char MAGIC[8] = {'R', 'S', 'P', 'Z', '2', 0, 0, 0};
constexpr size_t MAX_THEMES = 128;
constexpr size_t MAX_OPENINGS = 8192;      // the Lichess file of December 2026 has 1,567
constexpr size_t MAX_OPENING_NAME = 100;
constexpr size_t MAX_MOVES = 12;
constexpr uint32_t MAX_RECORDS = 6000000;

// Which Lichess puzzles are worth keeping: not disliked, played often enough, and with a settled rating
constexpr int MIN_POPULARITY = 50;
constexpr uint32_t MIN_PLAYS = 200;
constexpr int MAX_DEVIATION = 110;

fs::path upath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

bool ends_with_ci(const std::string& s, std::string_view suf) {
    if (s.size() < suf.size()) return false;
    for (size_t i = 0; i < suf.size(); ++i) {
        char a = s[s.size() - suf.size() + i];
        if (a >= 'A' && a <= 'Z') a = char(a + 32);
        if (a != suf[i]) return false;
    }
    return true;
}

// Reads the CSV line by line, either from a plain file through std::filesystem (so Unicode paths work on Windows) or
// from a .zst stream through libzstd when it can be loaded. No shell is involved, so a path can never turn into a
// command.
class LineSource {
public:
    bool open(const std::string& path, std::string& err) {
        std::error_code ec;
        total_ = fs::file_size(upath(path), ec);
        if (ec) { err = "The file could not be read"; return false; }
        if (ends_with_ci(path, ".zst")) {
            if (!rs::Data::ZstdLineReader::is_libzstd_available()) {
                err = "This computer cannot unpack .zst files here. Unpack it first (for example with 7-Zip ZS, "
                      "PeaZip or zstd -d) and choose the .csv file";
                return false;
            }
#ifdef _WIN32
            FILE* fp = _wfopen(upath(path).c_str(), L"rb");
#else
            FILE* fp = std::fopen(path.c_str(), "rb");
#endif
            if (!fp) { err = "The file could not be opened"; return false; }
            zst_ = std::make_unique<rs::Data::ZstdLineReader>(fp, false);
            if (!zst_->is_open()) { err = "The .zst file could not be unpacked"; return false; }
            return true;
        }
        in_.open(upath(path), std::ios::binary);
        if (!in_) { err = "The file could not be opened"; return false; }
        return true;
    }
    bool next(std::string& line) {
        if (zst_) return zst_->next_line(line);
        if (!std::getline(in_, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    }
    uint64_t done() {
        if (zst_) return zst_->bytes_read();
        auto p = in_.tellg();
        return p < 0 ? total_ : uint64_t(p);
    }
    uint64_t total() const { return total_; }
    bool damaged() const { return zst_ && zst_->damaged(); }

private:
    std::ifstream in_;
    std::unique_ptr<rs::Data::ZstdLineReader> zst_;
    uint64_t total_ = 0;
};

std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    size_t a = 0;
    for (;;) {
        size_t b = s.find(sep, a);
        if (b == std::string_view::npos) { out.push_back(s.substr(a)); return out; }
        out.push_back(s.substr(a, b - a));
        a = b + 1;
    }
}

bool to_num(std::string_view s, int64_t& v) {
    if (s.empty() || s.size() > 10) return false;
    bool neg = s[0] == '-';
    size_t i = neg ? 1 : 0;
    if (i == s.size()) return false;
    int64_t r = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        r = r * 10 + (s[i] - '0');
    }
    v = neg ? -r : r;
    return true;
}

uint16_t pack_move(const std::string& u) {
    // the move generator has validated the move before this is called
    int from = (u[0] - 'a') + 8 * (u[1] - '1');
    int to = (u[2] - 'a') + 8 * (u[3] - '1');
    int promo = 0;
    if (u.size() == 5) promo = u[4] == 'n' ? 1 : u[4] == 'b' ? 2 : u[4] == 'r' ? 3 : 4;
    return uint16_t(from | (to << 6) | (promo << 12));
}

std::string unpack_move(uint16_t m) {
    std::string s;
    int from = m & 63, to = (m >> 6) & 63, promo = (m >> 12) & 7;
    s += char('a' + (from & 7)); s += char('1' + (from >> 3));
    s += char('a' + (to & 7)); s += char('1' + (to >> 3));
    if (promo) s += "nbrq"[promo - 1];
    return s;
}

bool valid_move_text(std::string_view u) {
    if (u.size() != 4 && u.size() != 5) return false;
    for (int k : {0, 2}) if (u[k] < 'a' || u[k] > 'h' || u[k + 1] < '1' || u[k + 1] > '8') return false;
    return u.size() == 4 || std::string_view("nbrq").find(u[4]) != std::string_view::npos;
}

// Theme names are short words of letters and digits (Lichess uses camelCase)
bool valid_theme(std::string_view t) {
    if (t.empty() || t.size() > 40) return false;
    for (char c : t) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    return true;
}

// Opening names are the keys Lichess uses: words joined by "_", with "-", "'" and "." inside some of them
bool valid_opening(std::string_view t) {
    if (t.empty() || t.size() > MAX_OPENING_NAME) return false;
    for (char c : t)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '\'' || c == '.')) return false;
    return true;
}

int digit62(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
    if (c >= 'a' && c <= 'z') return 36 + (c - 'a');
    return -1;
}

// "https://lichess.org/game/787zsVup/black#48" -> the number of "787zsVup" plus one; 0 when the text is not such a
// link. The id is also found without "game/" in front. 62^8 is below 2^48, so the number fits into the six bytes of
// the record.
uint64_t pack_game(std::string_view url) {
    constexpr std::string_view host = "lichess.org/", folder = "game/";
    const size_t a = url.find(host);
    if (a == std::string_view::npos) return 0;
    std::string_view id = url.substr(a + host.size());
    if (id.substr(0, folder.size()) == folder) id.remove_prefix(folder.size());
    id = id.substr(0, id.find_first_of("/#?"));
    if (id.size() != 8) return 0;
    uint64_t v = 0;
    for (char c : id) {
        const int d = digit62(c);
        if (d < 0) return 0;
        v = v * 62 + uint64_t(d);
    }
    return v + 1;
}

std::string unpack_game(const uint8_t g[6]) {
    uint64_t v = 0;
    for (int i = 5; i >= 0; --i) v = (v << 8) | g[i];
    if (v == 0) return {};
    --v;
    std::string s(8, '0');
    for (int i = 7; i >= 0; --i) { s[size_t(i)] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"[v % 62]; v /= 62; }
    return v ? std::string() : s;   // a number of 62^8 or more is not an id
}

// The name tables that grow during an import, and where the two optional columns are in this file
struct ImportTables {
    std::vector<std::string> themes;
    std::unordered_map<std::string, int> theme_ix;
    std::vector<PuzzleOpening> openings;
    std::unordered_map<std::string, int> opening_ix;
    size_t col_url = 8, col_opening = 9;

    // Returns the index of a name, adding it when it is new; NO_OPENING when the name is unusable or the table is full
    uint16_t opening(std::string_view name, uint16_t parent) {
        if (!valid_opening(name)) return NO_OPENING;
        std::string key(name);
        if (auto it = opening_ix.find(key); it != opening_ix.end()) return uint16_t(it->second);
        if (openings.size() >= MAX_OPENINGS) return NO_OPENING;
        openings.push_back({key, parent});
        opening_ix.emplace(std::move(key), int(openings.size() - 1));
        return uint16_t(openings.size() - 1);
    }
};

// Turns one CSV line into a record. Returns false for anything that is not a playable, well-rated puzzle.
bool parse_line(const std::string& line, PuzzleRecord& r, ImportTables& tab, bool& rejected_by_quality) {
    std::vector<std::string>& themes = tab.themes;
    std::unordered_map<std::string, int>& theme_ix = tab.theme_ix;
    rejected_by_quality = false;
    auto f = split(line, ',');
    if (f.size() < 8) return false;
    std::string_view id = f[0], fen = f[1], moves = f[2];
    int64_t rating, dev, pop, plays;
    if (id.empty() || id.size() > 6) return false;
    for (char c : id) if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    if (!to_num(f[3], rating) || !to_num(f[4], dev) || !to_num(f[5], pop) || !to_num(f[6], plays)) return false;
    if (rating < 100 || rating > 4000 || pop < -100 || pop > 100 || plays < 0) return false;
    if (pop < MIN_POPULARITY || plays < int64_t(MIN_PLAYS) || dev > MAX_DEVIATION) { rejected_by_quality = true; return false; }

    std::memset(&r, 0, sizeof r);
    Position pos;
    if (fen.size() > 100 || !pos.set_fen(std::string(fen))) return false;
    auto mv = split(moves, ' ');
    if (mv.size() < 2 || mv.size() > MAX_MOVES) return false;

    for (int s = 0; s < 64; ++s) {
        uint8_t pc = uint8_t(pos.piece_on(Square(s)) & 15);
        r.board[s >> 1] |= (s & 1) ? uint8_t(pc << 4) : pc;
    }
    r.stm = pos.side_to_move() == WHITE ? 0 : 1;
    // castling rights from the FEN text (standard chess only); the moves below are checked against the position
    auto ff = split(fen, ' ');
    if (ff.size() < 4) return false;
    for (char c : ff[2]) r.castling |= c == 'K' ? 1 : c == 'Q' ? 2 : c == 'k' ? 4 : c == 'q' ? 8 : 0;
    r.ep = pos.ep_square() == SQ_NONE ? 0xFF : uint8_t(pos.ep_square());
    int64_t full = 1;
    if (ff.size() >= 6 && to_num(ff[5], full) && full >= 1 && full <= 9999) r.fullmove = uint16_t(full);
    else r.fullmove = 1;

    std::deque<StateInfo> states;
    for (size_t i = 0; i < mv.size(); ++i) {
        if (!valid_move_text(mv[i])) return false;
        std::string u(mv[i]);
        Move m = pos.parse_uci_move(u);
        if (m == MOVE_NONE) return false;
        r.moves[i] = pack_move(u);
        states.emplace_back();
        pos.do_move(m, states.back());
    }
    r.nmoves = uint8_t(mv.size());
    r.rating = uint16_t(rating);
    r.popularity = int8_t(pop);
    r.plays = uint32_t(std::min<int64_t>(plays, UINT32_MAX));
    std::memcpy(r.id, id.data(), id.size());

    for (auto t : split(f[7], ' ')) {
        if (!valid_theme(t)) continue;
        std::string name(t);
        auto it = theme_ix.find(name);
        int ix;
        if (it != theme_ix.end()) ix = it->second;
        else {
            if (themes.size() >= MAX_THEMES) continue;
            ix = int(themes.size());
            themes.push_back(name);
            theme_ix.emplace(name, ix);
        }
        r.themes[ix >> 6] |= uint64_t(1) << (ix & 63);
    }

    if (tab.col_url < f.size()) {
        const uint64_t g = pack_game(f[tab.col_url]);
        for (int i = 0; i < 6; ++i) r.game[i] = uint8_t(g >> (8 * i));
    }
    // Lichess writes the family first and the variation second: "Sicilian_Defense Sicilian_Defense_Najdorf_Variation"
    r.opening = NO_OPENING;
    if (tab.col_opening < f.size() && !f[tab.col_opening].empty()) {
        const auto tags = split(f[tab.col_opening], ' ');
        const uint16_t family = tab.opening(tags[0], NO_OPENING);
        r.opening = family;
        // a variation is added only under a family, and a name keeps the place it had when it was first seen, so no
        // family ever has a parent
        if (family != NO_OPENING && tab.openings[family].parent == NO_OPENING && tags.size() > 1) {
            const uint16_t var = tab.opening(tags[1], family);
            if (var != NO_OPENING && var != family && tab.openings[var].parent == family) r.opening = var;
        }
    }
    return true;
}

constexpr const char* DAMAGED = "The puzzle file is damaged; import it again";

template <class T> void put(std::ostream& o, const T& v) { o.write(reinterpret_cast<const char*>(&v), sizeof v); }
template <class T> bool get(std::istream& i, T& v) { return bool(i.read(reinterpret_cast<char*>(&v), sizeof v)); }

} // namespace

bool PuzzleSet::import(const std::string& src, const std::string& dst, uint32_t max, PuzzleImportStats& st,
                       std::string& err, const std::function<void(uint64_t, uint64_t)>& progress) {
    max = std::clamp<uint32_t>(max, 1, MAX_RECORDS);
    LineSource in;
    if (!in.open(src, err)) return false;

    std::vector<PuzzleRecord> keep;
    ImportTables tab;
    std::vector<std::string>& themes = tab.themes;
    // Reservoir sampling gives every good puzzle the same chance to be kept, in one pass and with bounded memory.
    std::mt19937_64 rng(0x5eed1234abcdULL);
    std::string line;
    PuzzleRecord r;
    bool first = true, header_seen = false;
    while (in.next(line)) {
        ++st.lines;
        if (first) {
            first = false;
            if (line.rfind("PuzzleId,", 0) == 0) {
                // The first eight columns have kept their place since the file exists. The two after them are looked
                // up by name, because Lichess has added a column since (DailyDate) and may add another.
                header_seen = true;
                tab.col_url = tab.col_opening = size_t(-1);
                const auto cols = split(line, ',');
                for (size_t i = 8; i < cols.size(); ++i) {
                    if (cols[i] == "GameUrl") tab.col_url = i;
                    else if (cols[i] == "OpeningTags") tab.col_opening = i;
                }
                continue;
            }
        }
        bool quality = false;
        if (!parse_line(line, r, tab, quality)) { if (!quality) ++st.bad; continue; }
        if (st.good < max) keep.push_back(r);
        else {
            uint64_t j = rng() % (st.good + 1);
            if (j < max) keep[j] = r;
        }
        ++st.good;
        if (progress && (st.lines & 0xFFFF) == 0) progress(in.done(), in.total());
    }
    (void)header_seen;
    if (in.damaged()) { err = "The .zst file could not be unpacked"; return false; }
    if (keep.empty()) {
        err = st.lines ? "No puzzles found: is this the Lichess puzzle file (lichess_db_puzzle.csv)?" : "The file is empty";
        return false;
    }
    // sorted from easy to hard; pick() walks the records in a shuffled order, so the user never notices
    std::stable_sort(keep.begin(), keep.end(), [](const PuzzleRecord& a, const PuzzleRecord& b) { return a.rating < b.rating; });
    st.kept = keep.size();

    fs::path target = upath(dst), tmp = target;
    tmp += ".tmp";
    std::error_code ec;
    if (target.has_parent_path()) fs::create_directories(target.parent_path(), ec);
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        if (!o) { err = "Could not write the puzzle file"; return false; }
        o.write(MAGIC, sizeof MAGIC);
        put(o, uint32_t(keep.size()));
        put(o, uint32_t(themes.size()));
        for (const auto& t : themes) { put(o, uint8_t(t.size())); o.write(t.data(), std::streamsize(t.size())); }
        put(o, uint32_t(tab.openings.size()));
        for (const auto& op : tab.openings) {
            put(o, op.parent);
            put(o, uint8_t(op.name.size()));
            o.write(op.name.data(), std::streamsize(op.name.size()));
        }
        o.write(reinterpret_cast<const char*>(keep.data()), std::streamsize(keep.size() * sizeof(PuzzleRecord)));
        o.flush();
        if (!o) { o.close(); fs::remove(tmp, ec); err = "Could not write the puzzle file (disk full?)"; return false; }
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::copy_file(tmp, target, fs::copy_options::overwrite_existing, ec);
        std::error_code ec2;
        fs::remove(tmp, ec2);
        if (ec) { err = "Could not replace the puzzle file: " + ec.message(); return false; }
    }
    if (progress) progress(in.total(), in.total());
    return true;
}

bool PuzzleSet::open(const std::string& path, std::string& err) {
    close();
    std::ifstream in(upath(path), std::ios::binary);
    if (!in) { err = "No puzzle file yet"; return false; }
    char magic[8];
    uint32_t n = 0, nt = 0;
    if (!in.read(magic, 8)) { err = DAMAGED; return false; }
    const bool v1 = std::memcmp(magic, MAGIC_V1, 8) == 0;
    if ((!v1 && std::memcmp(magic, MAGIC, 8) != 0) || !get(in, n) || !get(in, nt) ||
        n == 0 || n > MAX_RECORDS || nt > MAX_THEMES) { err = DAMAGED; return false; }
    std::vector<std::string> themes;
    for (uint32_t i = 0; i < nt; ++i) {
        uint8_t len = 0;
        if (!get(in, len) || len == 0 || len > 40) { err = DAMAGED; return false; }
        std::string t(len, '\0');
        if (!in.read(t.data(), len) || !valid_theme(t)) { err = DAMAGED; return false; }
        themes.push_back(std::move(t));
    }
    std::vector<PuzzleOpening> openings;
    if (!v1) {
        uint32_t no = 0;
        if (!get(in, no) || no > MAX_OPENINGS) { err = DAMAGED; return false; }
        for (uint32_t i = 0; i < no; ++i) {
            PuzzleOpening op;
            uint8_t len = 0;
            if (!get(in, op.parent) || !get(in, len) || len == 0) { err = DAMAGED; return false; }
            op.name.assign(len, '\0');
            if (!in.read(op.name.data(), len) || !valid_opening(op.name)) { err = DAMAGED; return false; }
            openings.push_back(std::move(op));
        }
        // a variation belongs to a family, and a family to nothing
        for (const auto& op : openings)
            if (op.parent != NO_OPENING && (op.parent >= openings.size() || openings[op.parent].parent != NO_OPENING)) { err = DAMAGED; return false; }
    }
    std::vector<PuzzleRecord> recs(n);
    if (v1) {
        // the old record is the beginning of the new one
        std::vector<char> buf(PUZZLE_RECORD_V1 * 65536);
        for (size_t done = 0; done < n; ) {
            const size_t k = std::min<size_t>(65536, n - done);
            if (!in.read(buf.data(), std::streamsize(k * PUZZLE_RECORD_V1))) { err = DAMAGED; return false; }
            for (size_t i = 0; i < k; ++i) {
                PuzzleRecord& r = recs[done + i];
                std::memcpy(static_cast<void*>(&r), buf.data() + i * PUZZLE_RECORD_V1, PUZZLE_RECORD_V1);
                r.opening = NO_OPENING;
                std::memset(r.game, 0, sizeof r.game);
            }
            done += k;
        }
    } else if (!in.read(reinterpret_cast<char*>(recs.data()), std::streamsize(size_t(n) * sizeof(PuzzleRecord)))) {
        err = DAMAGED;
        return false;
    }
    // A damaged file must not cause an out-of-range index later, so check the fields that are used as one.
    for (auto& r : recs) {
        if (r.nmoves < 2 || r.nmoves > MAX_MOVES || r.stm > 1 || (r.ep != 0xFF && r.ep > 63)) { err = DAMAGED; return false; }
        for (int k = 0; k < r.nmoves; ++k) if (((r.moves[k] >> 12) & 7) > 4) { err = DAMAGED; return false; }
        if (r.opening != NO_OPENING && r.opening >= openings.size()) { err = DAMAGED; return false; }
        r.id[5] = 0;
    }
    recs_ = std::move(recs);
    themes_ = std::move(themes);
    openings_ = std::move(openings);
    return true;
}

std::vector<uint32_t> PuzzleSet::theme_counts() const {
    std::vector<uint32_t> c(themes_.size(), 0);
    for (const auto& r : recs_)
        for (size_t i = 0; i < themes_.size(); ++i)
            if (r.themes[i >> 6] >> (i & 63) & 1) ++c[i];
    return c;
}

std::vector<uint32_t> PuzzleSet::opening_counts() const {
    std::vector<uint32_t> c(openings_.size(), 0);
    for (const auto& r : recs_) {
        if (r.opening == NO_OPENING) continue;
        ++c[r.opening];
        if (openings_[r.opening].parent != NO_OPENING) ++c[openings_[r.opening].parent];
    }
    return c;
}

void PuzzleSet::rating_range(int& lo, int& hi) const {
    lo = 4000; hi = 0;
    for (const auto& r : recs_) { lo = std::min<int>(lo, r.rating); hi = std::max<int>(hi, r.rating); }
    if (recs_.empty()) lo = hi = 0;
}

std::string PuzzleSet::fen_of(const PuzzleRecord& r) {
    static const char* pc = " PNBRQK  pnbrqk ";
    std::string s;
    for (int rank = 7; rank >= 0; --rank) {
        int empty = 0;
        for (int file = 0; file < 8; ++file) {
            int sq = rank * 8 + file;
            int p = (sq & 1) ? (r.board[sq >> 1] >> 4) : (r.board[sq >> 1] & 15);
            char c = pc[p & 15];
            if (c == ' ') { ++empty; continue; }
            if (empty) { s += char('0' + empty); empty = 0; }
            s += c;
        }
        if (empty) s += char('0' + empty);
        if (rank) s += '/';
    }
    s += r.stm ? " b " : " w ";
    std::string cas;
    if (r.castling & 1) cas += 'K';
    if (r.castling & 2) cas += 'Q';
    if (r.castling & 4) cas += 'k';
    if (r.castling & 8) cas += 'q';
    s += cas.empty() ? "-" : cas;
    s += ' ';
    if (r.ep == 0xFF) s += '-';
    else { s += char('a' + (r.ep & 7)); s += char('1' + (r.ep >> 3)); }
    s += " 0 " + std::to_string(std::max<int>(1, r.fullmove));
    return s;
}

PuzzleItem PuzzleSet::item(const PuzzleRecord& r) const {
    PuzzleItem it;
    it.id = std::string(r.id, strnlen(r.id, 6));
    it.fen = fen_of(r);
    for (int i = 0; i < r.nmoves; ++i) { if (i) it.moves += ' '; it.moves += unpack_move(r.moves[i]); }
    for (size_t i = 0; i < themes_.size(); ++i)
        if (r.themes[i >> 6] >> (i & 63) & 1) { if (!it.themes.empty()) it.themes += ','; it.themes += themes_[i]; }
    if (r.opening != NO_OPENING) it.opening = openings_[r.opening].name;
    it.game = unpack_game(r.game);
    it.rating = r.rating;
    it.popularity = r.popularity;
    it.plays = r.plays;
    return it;
}

uint64_t PuzzleSet::pick(const PuzzleQuery& q, std::vector<PuzzleItem>& out) const {
    const uint64_t n = recs_.size();
    if (!n || q.count <= 0) return q.cursor;
    uint64_t mask[2] = {0, 0};
    for (const auto& t : q.themes)
        for (size_t i = 0; i < themes_.size(); ++i)
            if (themes_[i] == t) mask[i >> 6] |= uint64_t(1) << (i & 63);
    const bool any_theme = !q.themes.empty();
    if (any_theme && !mask[0] && !mask[1]) return q.cursor;   // none of the themes is in this file
    // with all_themes, every requested theme must exist in the file, otherwise nothing can match
    if (q.all_themes && any_theme && size_t(std::popcount(mask[0]) + std::popcount(mask[1])) < q.themes.size()) return q.cursor;
    // the opening asked for, and the variations of it when it is a family
    std::vector<uint8_t> in_opening;
    if (!q.opening.empty()) {
        in_opening.assign(openings_.size(), 0);
        bool known = false;
        for (size_t i = 0; i < openings_.size(); ++i) {
            if (openings_[i].name != q.opening) continue;
            known = true;
            in_opening[i] = 1;
            for (size_t k = 0; k < openings_.size(); ++k) if (openings_[k].parent == i) in_opening[k] = 1;
        }
        if (!known) return q.cursor;
    }

    // index(i) = (a * i + b) mod n with gcd(a, n) = 1 is a permutation of 0..n-1, so each seed gives a fixed
    // "shuffle".
    std::mt19937_64 g(q.seed);
    uint64_t a = (g() % n) | 1, b = g() % n;
    if (a >= n) a = 1;
    while (std::gcd(a, n) != 1) a = a + 1 < n ? a + 1 : 1;
    uint64_t c = q.cursor % n;
    for (uint64_t k = 0; k < n && int(out.size()) < q.count; ++k, c = (c + 1) % n) {
        const PuzzleRecord& r = recs_[(a * c + b) % n];   // n < 2^23, so a * c + b cannot overflow
        if (r.rating < q.rating_lo || r.rating > q.rating_hi || r.popularity < q.min_popularity) continue;
        const uint64_t ix = (a * c + b) % n;
        if (any_theme) {
            if (q.all_themes ? ((r.themes[0] & mask[0]) != mask[0] || (r.themes[1] & mask[1]) != mask[1])
                             : (!(r.themes[0] & mask[0]) && !(r.themes[1] & mask[1]))) continue;
        }
        if (!in_opening.empty() && (r.opening == NO_OPENING || !in_opening[r.opening])) continue;
        if (q.skip_seen && !seen_.empty() && (seen_[ix >> 6] >> (ix & 63) & 1)) continue;
        out.push_back(item(r));
        out.back().index = uint32_t(ix);
    }
    return c;
}

int64_t PuzzleSet::find_id(const std::string& id) const {
    if (id.empty() || id.size() > 6) return -1;
    for (size_t i = 0; i < recs_.size(); ++i)
        if (std::string(recs_[i].id, strnlen(recs_[i].id, sizeof recs_[i].id)) == id) return int64_t(i);
    return -1;
}

size_t PuzzleSet::load_seen(const std::string& path, std::string& err) {
    seen_.assign((recs_.size() + 63) / 64, 0);
    seen_path_ = path;
    std::ifstream in(upath(path));
    if (!in) return 0;   // no file yet, so nothing has been seen
    // one pass over the records with a hash map is cheaper than a search per id
    std::unordered_map<std::string, uint32_t> ix;
    ix.reserve(recs_.size());
    for (size_t i = 0; i < recs_.size(); ++i) ix.emplace(std::string(recs_[i].id, strnlen(recs_[i].id, sizeof recs_[i].id)), uint32_t(i));
    size_t hit = 0;
    for (std::string line; std::getline(in, line); ) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        auto it = ix.find(line);
        if (it == ix.end()) continue;
        uint64_t& w = seen_[it->second >> 6];
        const uint64_t bit = uint64_t(1) << (it->second & 63);
        if (!(w & bit)) { w |= bit; ++hit; }
    }
    (void)err;
    return hit;
}

bool PuzzleSet::mark_seen(const std::string& id, std::string& err) {
    const int64_t i = find_id(id);
    if (i < 0) { err = "Unknown puzzle id"; return false; }
    if (seen_.empty()) seen_.assign((recs_.size() + 63) / 64, 0);
    seen_[size_t(i) >> 6] |= uint64_t(1) << (i & 63);
    if (!seen_path_.empty()) {
        std::ofstream out(upath(seen_path_), std::ios::app);
        if (!out) { err = "Cannot write " + seen_path_; return false; }
        out << id << '\n';
    }
    return true;
}

size_t PuzzleSet::seen_count() const {
    size_t n = 0;
    for (uint64_t w : seen_) n += size_t(std::popcount(w));
    return n;
}

} // namespace rs::db

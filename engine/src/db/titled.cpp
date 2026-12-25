// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/titled.hpp"

#include "core/pgn.hpp"
#include "core/position.hpp"
#include "data/zstd_stream.hpp"
#include "db/safefile.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <fstream>
#include <map>
#include <ostream>
#include <string_view>

namespace rs::db {

namespace {

namespace fs = std::filesystem;

const char* KEEP[] = {"Event", "Site", "Date", "Round", "White", "Black", "Result", "WhiteElo", "BlackElo",
                      "WhiteTitle", "BlackTitle", "ECO", "Opening", "TimeControl"};

// Some feeds encode UTF-8 twice ("2025å¹´..." for "2025年..."). Every character is then below U+0100, and read as
// bytes the text is valid UTF-8 again. A real Latin-1 name ("Müller") is not valid UTF-8 as bytes, so it stays as it
// is.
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
        return s;   // a character from U+0100 up, so the text was not encoded twice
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

// some feeds did it several times (three layers in "Ã¥Â¼Â ..." for "张..."), so undo one layer at a time
std::string fix_double_utf8(const std::string& s) {
    std::string cur = s;
    for (int i = 0; i < 4; ++i) {
        std::string next = fix_double_utf8_once(cur);
        if (next == cur) break;
        cur = std::move(next);
    }
    return cur;
}

const char* OTB_TITLES[] = {"GM", "IM", "FM", "CM", "WGM", "WIM", "WFM", "WCM"};
bool otb_title(const std::string& t) { for (const char* x : OTB_TITLES) if (t == x) return true; return false; }

// Turns the dates that feeds write into the PGN form YYYY.MM.DD: 2025-01-31 and 2025/01/31 get dots, and 31.01.2025
// is turned round. Returns "" for anything else, for 1899.12.30 (day zero of a spreadsheet) and for years outside
// 1990-2035, so that the caller can fall back to UTCDate.
std::string norm_date(std::string v) {
    for (char& c : v) if (c == '-' || c == '/') c = '.';
    auto digits = [&](size_t at, size_t n) { if (at + n > v.size()) return false; for (size_t i = at; i < at + n; ++i) if (!std::isdigit(static_cast<unsigned char>(v[i]))) return false; return true; };
    if (v.size() == 10 && v[2] == '.' && v[5] == '.' && digits(0, 2) && digits(3, 2) && digits(6, 4)) v = v.substr(6, 4) + '.' + v.substr(3, 2) + '.' + v.substr(0, 2);
    if (v.size() != 10 || v[4] != '.' || v[7] != '.' || !digits(0, 4)) return "";
    const int y = std::stoi(v.substr(0, 4));
    if (y < 1990 || y > 2035) return "";
    // month and day may be "??"
    for (size_t at : {size_t(5), size_t(8)}) if (!digits(at, 2) && v.substr(at, 2) != "??") return "";
    return v;
}

std::string lower(std::string s) { for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }

bool alnum(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }

// True when `w` occurs in `s` without a letter or digit right before or after it ("cct", but not "accts")
bool has_word(const std::string& s, const std::string& w) {
    for (size_t at = s.find(w); at != std::string::npos; at = s.find(w, at + 1)) {
        const bool l = at == 0 || !alnum(s[at - 1]);
        const bool r = at + w.size() >= s.size() || !alnum(s[at + w.size()]);
        if (l && r) return true;
    }
    return false;
}

// Lichess broadcasts also relay games that were played online, and the data does not say so directly. Three signs are
// used, each checked against the archive from 2020 to 2026:
//  1. Site is a single Lichess game ("https://lichess.org/AbCd1234" or ".../game/AbCd1234"), so it was played on Lichess. Games relayed from
//     a real board have the broadcast page or the venue as Site.
//  2. The event is a known online series or says so ("Online", "Champions Chess Tour", "Chess.com ..."). The finals
//     of the Champions Chess Tour from 2022 on and the FTX Crypto Cup 2022 were played at a board and stay.
//  3. A player has an account name ("MagzyBogues", "Vladimir_Kramnik", "penguingm1"): no space or comma, and either
//     a lower-case letter followed by a capital, a digit or an underscore.
// Site alone says nothing for chess24.com, Chess.com, Tornelo and the like, because they also relay events played at
// a board (Norway Chess 2022 has Site "chess24.com").
const char* ONLINE_WORDS[] = {"online", "internet", "virtual", "bullet", "cct"};
const char* ONLINE_EVENTS[] = {"champions chess tour", "speed chess championship", "titled tuesday", "titled arena",
                               "titled cup", "esports", "e-sports", "chessable masters", "airthings", "aimchess",
                               "magnus invitational", "legends of chess", "lindores abbey", "opera euro",
                               "new in chess classic", "skilling", "goldmoney", "generation cup", "meltwater",
                               "carlsen tour", "charity cup", "mrdodgy", "chess.com", "play russia", "ftx crypto cup"};

bool lichess_game_link(const std::string& site) {
    const std::string s = lower(site);
    for (const char* p : {"https://lichess.org/", "http://lichess.org/", "https://lichess.dev/"}) {
        const std::string pre = p;
        if (s.rfind(pre, 0) != 0) continue;
        const size_t at = pre.size() + (s.compare(pre.size(), 5, "game/") == 0 ? 5 : 0);
        if (site.size() != at + 8) continue;
        bool id = true;
        for (size_t i = at; i < site.size(); ++i) id = id && alnum(site[i]);
        if (id) return true;
    }
    return false;
}

bool account_name(const std::string& n) {
    if (n.empty() || n.find(' ') != std::string::npos || n.find(',') != std::string::npos) return false;
    for (size_t i = 0; i < n.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(n[i]);
        if (std::isdigit(c) || c == '_') return true;
        if (i > 0 && std::isupper(c) && std::islower(static_cast<unsigned char>(n[i - 1]))) return true;
    }
    return false;
}

// event: name of the tournament (BroadcastName if there is one); year: the first four characters of the date
bool online_game(const std::string& event, const std::string& year, const std::string& site,
                 const std::string& white, const std::string& black) {
    if (lichess_game_link(site) || account_name(white) || account_name(black)) return true;
    const std::string ev = lower(event);
    bool hit = false;
    for (const char* w : ONLINE_WORDS) hit = hit || has_word(ev, w);
    for (const char* e : ONLINE_EVENTS) hit = hit || ev.find(e) != std::string::npos;
    if (!hit) return false;
    const bool tour = ev.find("champions chess tour") != std::string::npos || has_word(ev, "cct") || ev.find("meltwater") != std::string::npos;
    if (tour && ev.find("final") != std::string::npos && year >= "2022" && !has_word(ev, "online")) return false;
    if (ev.find("ftx crypto cup") != std::string::npos && year == "2022") return false;
    return true;
}

// The moves written from the board, wrapped at 80 columns
std::string movetext(const std::vector<Move>& moves, const std::string& result) {
    Position pos;
    pos.set_fen(Position::START_FEN);
    std::deque<StateInfo> st;
    std::string out, line;
    auto put = [&](const std::string& tok) {
        if (!line.empty() && line.size() + 1 + tok.size() > 80) { out += line; out += '\n'; line.clear(); }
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
    out += '\n';
    return out;
}

// ---- telling whether a game is already in the database ----
//
// Two games are the same when the players, the date and the moves agree. The moves are compared as the SAN words
// of the move text, without numbers, comments, variations, marks and the result. That way a game reads the same
// whether this code wrote it a moment ago or it comes from a file the user has annotated since.

struct Fnv {
    uint64_t h = 1469598103934665603ull;
    void byte(unsigned char c) { h ^= c; h *= 1099511628211ull; }
    void text(std::string_view s) { for (char c : s) byte(static_cast<unsigned char>(c)); }
};

// Feeds the SAN words of some lines of move text to the hash. brace and depth carry a comment or a variation over
// from one call to the next.
void hash_moves(std::string_view text, Fnv& h, bool& brace, int& depth) {
    size_t i = 0;
    const size_t n = text.size();
    while (i < n) {
        const char c = text[i];
        if (brace) { if (c == '}') brace = false; ++i; continue; }
        if (c == '{') { brace = true; ++i; continue; }
        if (c == ';') { while (i < n && text[i] != '\n') ++i; continue; }
        if (c == '(') { ++depth; ++i; continue; }
        if (c == ')') { if (depth > 0) --depth; ++i; continue; }
        if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
        size_t j = i;
        while (j < n && !std::isspace(static_cast<unsigned char>(text[j])) && text[j] != '{' && text[j] != '(' && text[j] != ')' && text[j] != ';') ++j;
        std::string_view tok = text.substr(i, j - i);
        i = j;
        if (depth > 0 || tok[0] == '$' || tok == "*") continue;
        // "12." and "12..." in front of a move, or alone
        size_t k = 0;
        while (k < tok.size() && std::isdigit(static_cast<unsigned char>(tok[k]))) ++k;
        if (k > 0) {
            if (k < tok.size() && (tok[k] == '-' || tok[k] == '/')) continue;   // 1-0, 0-1, 1/2-1/2
            while (k < tok.size() && tok[k] == '.') ++k;
            tok.remove_prefix(k);
        }
        while (!tok.empty() && (tok.back() == '!' || tok.back() == '?')) tok.remove_suffix(1);
        if (tok.empty()) continue;
        h.text(tok);
        h.byte(' ');
    }
}

Fnv key_start(const std::string& white, const std::string& black, const std::string& date) {
    Fnv h;
    h.text(white); h.byte('|'); h.text(black); h.byte('|'); h.text(date); h.byte('|');
    return h;
}

bool tag_line(std::string_view line, std::string& key, std::string& value) {
    if (line.empty() || line[0] != '[') return false;
    const size_t sp = line.find(' '), q1 = line.find('"'), q2 = line.rfind('"');
    if (sp == std::string_view::npos || q1 == std::string_view::npos || q2 <= q1) return false;
    key = std::string(line.substr(1, sp - 1));
    value = std::string(line.substr(q1 + 1, q2 - q1 - 1));
    return true;
}

// A plain PGN file read line by line. Paths go through std::filesystem, so names outside the system's code page
// work on Windows as well.
class FileLines : public Data::ILineReader {
public:
    explicit FileLines(const fs::path& p) : in_(p, std::ios::binary) {}
    bool next_line(std::string& line) override {
        if (!std::getline(in_, line)) return false;
        read_ += line.size() + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    }
    uint64_t bytes_read() const override { return read_; }
    bool is_open() const override { return in_.is_open(); }
private:
    std::ifstream in_;
    uint64_t read_ = 0;
};

fs::path with_suffix(fs::path p, const char* suffix) { p += suffix; return p; }

std::string u8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }

// "2026-11" from "..._2026-11.pgn"
std::string month_in_name(const fs::path& database) {
    const std::string stem = u8(database.stem());
    if (stem.size() < 8) return "";
    const std::string m = stem.substr(stem.size() - 7);
    const bool ok = stem[stem.size() - 8] == '_' && m[4] == '-' && std::all_of(m.begin(), m.begin() + 4, ::isdigit) &&
                    std::isdigit(static_cast<unsigned char>(m[5])) && std::isdigit(static_cast<unsigned char>(m[6]));
    return ok ? m : "";
}

} // namespace

// ---- TitledGames ----

bool TitledGames::learn(const fs::path& pgn, const std::function<void(uint64_t)>& tick) {
    std::error_code ec;
    if (!fs::exists(pgn, ec)) return true;
    FileLines in(pgn);
    if (!in.is_open()) return false;
    std::string white, black, date, key, value;
    Fnv h;
    bool in_moves = false, have = false, brace = false, after_blank = true;
    int depth = 0;
    uint64_t lines = 0;
    auto close = [&] {
        if (have) { keys_.insert(h.h); ++learned_; }
        white.clear(); black.clear(); date.clear();
        have = in_moves = brace = false;
        depth = 0;
    };
    for (std::string line; in.next_line(line); ) {
        if ((++lines & 0xFFFF) == 0 && tick) tick(in.bytes_read());
        // A line that starts with [ inside a comment belongs to the comment. Behind an empty line it is a tag all the
        // same, as in the game list: a comment without its end must not swallow the games that follow.
        const bool blank = line.empty();
        const bool tag = (!brace || after_blank) && tag_line(line, key, value);
        after_blank = blank;
        if (tag) {
            if (in_moves) close();
            have = true;
            if (key == "White") white = value; else if (key == "Black") black = value; else if (key == "Date") date = value;
            continue;
        }
        if (line.empty() && !in_moves) continue;
        if (!in_moves) { in_moves = true; h = key_start(white, black, date); }
        hash_moves(line, h, brace, depth);
    }
    close();
    if (tick) tick(in.bytes_read());
    return true;
}

void TitledGames::saw_date(const std::string& date) {
    if (date.find('?') != std::string::npos) return;
    if (!latest_.empty() && date > latest_) return;
    if (date > newest_) newest_ = date;
}

void TitledGames::finish(const std::vector<std::pair<std::string, std::string>>& tag_list, const std::string& text,
                         const std::string& month, std::ostream& out) {
    if (tag_list.empty()) return;
    ++stats_.read;
    std::map<std::string, std::string> tags;
    for (const auto& [k, v] : tag_list) tags[k] = v;
    auto tag = [&](const char* k) { auto it = tags.find(k); return it == tags.end() ? std::string() : it->second; };
    const std::string res = tag("Result"), variant = lower(tag("Variant")), ev = lower(tag("Event") + " " + tag("BroadcastName"));
    const bool players_ok = gm_only_ ? tag("WhiteTitle") == "GM" && tag("BlackTitle") == "GM"
                                     : otb_title(tag("WhiteTitle")) && otb_title(tag("BlackTitle"));
    if (!players_ok) { ++stats_.untitled; return; }
    if (res != "1-0" && res != "0-1" && res != "1/2-1/2") { ++stats_.no_result; return; }
    if ((!variant.empty() && variant != "standard") || !tag("FEN").empty() || tag("SetUp") == "1") { ++stats_.variant; return; }
    if (ev.find("engine") != std::string::npos || ev.find("computer") != std::string::npos ||
        ev.find("tcec") != std::string::npos || has_word(ev, "bot") || has_word(ev, "bots")) { ++stats_.engine; return; }

    // the Date tag if it is a real, complete date, otherwise UTCDate, otherwise the month of the file
    std::string date = norm_date(tag("Date"));
    if (date.empty() || date.find('?') != std::string::npos) { const std::string u = norm_date(tag("UTCDate")); if (!u.empty()) date = u; }
    if ((date.empty() || date.substr(0, 4) == "????") && !month.empty()) date = month + ".??";
    if (date.empty()) date = "????.??.??";

    const std::string event = fix_double_utf8(tag("BroadcastName").empty() ? tag("Event") : tag("BroadcastName"));
    if (online_game(tag("BroadcastName").empty() ? tag("Event") : tag("BroadcastName"), date.substr(0, 4),
                    tag("Site"), tag("White"), tag("Black"))) { ++stats_.online; return; }

    auto games = PGN::parse_string(text);
    if (games.size() != 1) { ++stats_.unreadable; return; }
    if (games[0].moves.size() < 19) { ++stats_.short_game; return; }   // 10 moves: White's 10th move is ply 19

    const std::string white = fix_double_utf8(tag("White")), black = fix_double_utf8(tag("Black"));
    const std::string moves = movetext(games[0].moves, res);
    Fnv h = key_start(white, black, date);
    bool brace = false;
    int depth = 0;
    hash_moves(moves, h, brace, depth);
    if (!keys_.insert(h.h).second) { ++stats_.dup; return; }

    for (const char* k : KEEP) {
        const std::string name = k;
        std::string v = name == "Event" ? event : name == "Date" ? date : name == "White" ? white : name == "Black" ? black : fix_double_utf8(tag(k));
        if (v.empty() && name != "Event" && name != "Result") continue;
        out << '[' << k << " \"" << v << "\"]\n";
    }
    out << '\n' << moves << '\n';
    ++stats_.kept;
    saw_date(date);
}

void TitledGames::add(Data::ILineReader& in, const std::string& month, std::ostream& out,
                      const std::function<void(uint64_t)>& tick) {
    std::vector<std::pair<std::string, std::string>> tags;
    std::string text, key, value;
    bool in_moves = false;
    uint64_t lines = 0;
    for (std::string line; in.next_line(line); ) {
        if ((++lines & 0x3FFF) == 0 && tick) tick(in.bytes_read());
        if (!line.empty() && line[0] == '[') {
            if (in_moves) { finish(tags, text, month, out); tags.clear(); text.clear(); in_moves = false; }
            if (tag_line(line, key, value)) tags.emplace_back(key, value);
        } else if (!line.empty()) in_moves = true;
        text += line;
        text += '\n';
    }
    finish(tags, text, month, out);
    if (tick) tick(in.bytes_read());
}

// ---- the state file and the update ----

bool titled_state(const fs::path& database, TitledState& st) {
    st = TitledState{};
    std::ifstream in(with_suffix(database, ".rsupdate"), std::ios::binary);
    for (std::string line; in && std::getline(in, line); ) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t sp = line.find(' ');
        if (sp == std::string::npos) continue;
        const std::string k = line.substr(0, sp), v = line.substr(sp + 1);
        if (k == "month") st.month = v;
        else if (k == "updated") st.updated = v;
        else if (k == "games") st.games = std::strtoull(v.c_str(), nullptr, 10);
        else if (k == "tour") {
            const size_t s2 = v.find(' ');
            if (s2 != std::string::npos) st.tours.emplace_back(v.substr(0, s2), v.substr(s2 + 1));
        }
    }
    if (st.month.empty()) st.month = month_in_name(database);
    return !st.month.empty();
}

namespace {

bool write_state(const fs::path& database, const TitledState& st, std::string& err) {
    const fs::path file = with_suffix(database, ".rsupdate"), tmp = with_suffix(database, ".rsupdate-new");
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        o << "rsBase update 1\nmonth " << st.month << '\n';
        for (const auto& [id, day] : st.tours) o << "tour " << id << ' ' << day << '\n';
        o << "updated " << st.updated << "\ngames " << st.games << '\n';
        o.flush();
        if (!o) { err = "Could not write the file"; return false; }
    }
    sync_file(tmp);
    return replace_file(tmp, file, err);
}

// Does the file end with an empty line, as a PGN file must before the next game?
int trailing_newlines(const fs::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? std::streamoff(in.tellg()) : 0;
    if (size <= 0) return 2;   // nothing there yet: no gap needed
    char tail[4] = {0, 0, 0, 0};
    const std::streamoff n = std::min<std::streamoff>(size, 4);
    in.seekg(size - n);
    in.read(tail, n);
    int lines = 0;
    for (std::streamoff i = n - 1; i >= 0 && (tail[i] == '\n' || tail[i] == '\r'); --i) lines += tail[i] == '\n';
    return lines;
}

} // namespace

bool titled_count(const fs::path& database, uint64_t games, std::string& err) {
    TitledState st;
    if (!titled_state(database, st)) { err = "This database cannot be updated"; return false; }
    st.games = games;
    return write_state(database, st, err);
}

bool titled_update(const fs::path& database, const std::vector<TitledSource>& sources, const std::string& today,
                   TitledUpdate& result, std::string& err, const std::function<void(uint64_t, uint64_t)>& progress) {
    result = TitledUpdate{};
    TitledState st;
    if (!titled_state(database, st)) { err = "This database cannot be updated"; return false; }
    std::error_code ec;
    append_recover(database);
    const uint64_t db_size = fs::exists(database, ec) ? uint64_t(fs::file_size(database, ec)) : 0;
    uint64_t total = db_size;
    for (const TitledSource& s : sources) {
        const fs::path p(std::u8string(s.file.begin(), s.file.end()));
        if (!fs::exists(p, ec)) { err = "A downloaded file is missing"; return false; }
        total += uint64_t(fs::file_size(p, ec));
    }
    uint64_t base = 0;
    auto tick = [&](uint64_t bytes) { if (progress) progress(std::min(base + bytes, total), total); };

    TitledGames games;
    std::string limit = today;   // "2026-12-17" as a PGN date: a game dated later than today has a wrong date
    std::replace(limit.begin(), limit.end(), '-', '.');
    games.set_latest(limit);
    if (!games.learn(database, tick)) { err = "Could not read the database"; return false; }
    base = db_size;

    const fs::path tmp = with_suffix(database, ".rsupdate-tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) { err = "Could not write the file"; return false; }
        for (const TitledSource& s : sources) {
            const fs::path p(std::u8string(s.file.begin(), s.file.end()));
            FileLines in(p);
            if (!in.is_open()) { out.close(); fs::remove(tmp, ec); err = "A downloaded file could not be read"; return false; }
            std::string month = s.month ? s.key : std::string();
            std::replace(month.begin(), month.end(), '-', '.');
            games.add(in, month, out, tick);
            base += uint64_t(fs::file_size(p, ec));
        }
        out.flush();
        if (!out) { out.close(); fs::remove(tmp, ec); err = "Could not write the file (is the disk full?)"; return false; }
    }

    result.stats = games.stats();
    result.newest = games.newest();
    result.total = games.learned() + result.stats.kept;

    if (result.stats.kept > 0) {
        const int gap = trailing_newlines(database);
        if (!append_begin(database)) { fs::remove(tmp, ec); err = "Could not write the database"; return false; }
        bool ok = false;
        {
            std::ifstream in(tmp, std::ios::binary);
            std::ofstream out(database, std::ios::binary | std::ios::app);
            if (in && out) {
                for (int i = gap; i < 2; ++i) out << '\n';
                out << in.rdbuf();
                out.flush();
                ok = bool(out);
            }
        }
        if (ok) ok = sync_file(database);
        if (!ok) { append_recover(database); fs::remove(tmp, ec); err = "Could not write the database (is the disk full?)"; return false; }
        append_end(database);
    }
    fs::remove(tmp, ec);

    // The sources go into the state only now that their games are in the file. If the program dies in between, the
    // next update reads the same sources again and finds every game present.
    for (const TitledSource& s : sources) {
        if (s.month) { if (s.key > st.month) st.month = s.key; }
        else if (std::none_of(st.tours.begin(), st.tours.end(), [&](const auto& t) { return t.first == s.key; })) st.tours.emplace_back(s.key, s.day);
    }
    // a tournament that ended in a month whose file is in no longer needs its own entry
    std::erase_if(st.tours, [&](const auto& t) { return t.second.substr(0, 7) <= st.month; });
    st.updated = today;
    st.games = result.total;
    return write_state(database, st, err);
}

} // namespace rs::db

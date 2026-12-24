// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/timecontrol.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <vector>

namespace rs::db {

namespace {

enum Unit : uint8_t { U_NONE, U_SEC, U_MIN, U_HOUR, U_DAY, U_MOVES };

struct Num {
    double v = 0;
    Unit unit = U_NONE;
    char before = 0;        // the last character that mattered before the number: + / : , ; or 0
    bool after_move = false;   // "move 1", "x 40": the number is a move number or a move count
    bool then_slash = false;   // "40/90": a slash follows
    bool then_in = false;      // "40 in 100", "40 moves in 100"
    bool times = false;        // "2x90" is a number of games, "R1-4" are round numbers
    bool clock = false;        // written as h:mm or h:mm:ss, with v in seconds
};

bool starts(std::string_view w, std::string_view p) { return w.substr(0, p.size()) == p; }
bool has(std::string_view s, std::string_view p) { return s.find(p) != std::string_view::npos; }

// Lower case, with typographic quotes turned into ' and "
std::string normalise(std::string_view in) {
    std::string s;
    for (size_t i = 0; i < in.size(); ++i) {
        const std::string_view r = in.substr(i);
        if (starts(r, "\xE2\x80\x99") || starts(r, "\xE2\x80\x98") || starts(r, "\xE2\x80\xB2")) { s += '\''; i += 2; }
        else if (starts(r, "\xE2\x80\x9D") || starts(r, "\xE2\x80\x9C") || starts(r, "\xE2\x80\xB3")) { s += '"'; i += 2; }
        else if (starts(r, "\xC2\xB4")) { s += '\''; i += 1; }
        else if (in[i] == '`') s += '\'';
        else if (in[i] == '\\') continue;
        else s += char(std::tolower(static_cast<unsigned char>(in[i])));
    }
    return s;
}

bool letter(char c) { return std::isalpha(static_cast<unsigned char>(c)) || (static_cast<unsigned char>(c) & 0x80); }
bool digit(char c) { return c >= '0' && c <= '9'; }

Unit unit_of(std::string_view w) {
    if (w.empty()) return U_NONE;
    if (starts(w, "mov") || starts(w, "mouv") || starts(w, "mv") || starts(w, "z\xC3\xBCg") || starts(w, "hamle") ||
        starts(w, "jug") || starts(w, "coup") || starts(w, "lance") || starts(w, "potez") || starts(w, "\xD1\x85\xD0\xBE\xD0\xB4"))
        return U_MOVES;
    if (w == "m" || starts(w, "mi") || w == "mn" || w == "mns" || w == "mts" || starts(w, "dk") || starts(w, "dak") ||
        starts(w, "\xD0\xBC\xD0\xB8\xD0\xBD"))
        return U_MIN;
    if (starts(w, "day") || starts(w, "tag") || starts(w, "jour")) return U_DAY;
    if (w == "h" || starts(w, "hour") || w == "hr" || w == "hrs" || w == "std" || starts(w, "stunde") || starts(w, "saat") || starts(w, "hora"))
        return U_HOUR;
    if (w == "s" || starts(w, "se") || w == "sn" || w == "ss" || starts(w, "saniy") || starts(w, "\xD1\x81\xD0\xB5\xD0\xBA")) return U_SEC;
    return U_NONE;
}

std::vector<Num> numbers_in(const std::string& s) {
    std::vector<Num> out;
    std::string word;       // the last word before the number
    char sign = 0;
    size_t i = 0;
    const size_t n = s.size();
    auto read_int = [&](size_t& k) {
        double v = 0;
        while (k < n && digit(s[k])) { v = std::min(v * 10 + (s[k] - '0'), 1e9); ++k; }
        return v;
    };
    while (i < n) {
        const char c = s[i];
        if (letter(c)) {
            size_t j = i;
            while (j < n && letter(s[j])) ++j;
            word = s.substr(i, j - i);
            if (word == "plus") sign = '+';
            if (word == "in" && !out.empty() && sign == 0) out.back().then_in = true;
            i = j;
            continue;
        }
        if (!digit(c)) {
            if (c == '+' || c == '/' || c == ':' || c == ',' || c == ';' || c == '&') sign = c == '&' ? '+' : c;
            if (c == '/' && !out.empty()) out.back().then_slash = true;
            if (c != ' ' && c != '.') word.clear();      // in "... 40 moves; 30 seconds" the 30 is not a move number
            ++i;
            continue;
        }
        Num x;
        x.before = sign;
        x.times = word == "r" || word == "round" || word == "rounds" || (!out.empty() && out.back().times && i && s[i - 1] == '-');
        if (word == "sec") x.unit = U_SEC;               // "sec30/move"
        x.after_move = (word == "x" && !(!out.empty() && out.back().times)) || word == "no" || unit_of(word) == U_MOVES;
        sign = 0;
        word.clear();
        size_t j = i;
        x.v = read_int(j);
        // 1:30, 1:30:00, 0:00:30
        if (j - i <= 2 && x.v < 10 && j + 2 < n && s[j] == ':' && digit(s[j + 1]) && digit(s[j + 2]) && (j + 3 >= n || !digit(s[j + 3]))) {
            size_t k = j + 1;
            const double mm = read_int(k);
            double sec = x.v * 3600 + mm * 60;
            if (k + 2 < n && s[k] == ':' && digit(s[k + 1]) && digit(s[k + 2])) { ++k; sec += read_int(k); }
            x.v = sec;
            x.clock = true;
            j = k;
        } else if (j + 1 < n && (s[j] == '.' || s[j] == ',') && digit(s[j + 1])) {
            size_t k = j + 1;
            const size_t from = k;
            const double frac = read_int(k);
            x.v += frac / std::pow(10.0, double(k - from));
            j = k;
        }
        // the unit: '' " ' or a word
        size_t k = j;
        while (k < n && (s[k] == ' ' || s[k] == '.' || s[k] == '-')) ++k;
        if (k < n && s[k] == '"') { x.unit = U_SEC; j = k + 1; }
        else if (k + 1 < n && s[k] == '\'' && s[k + 1] == '\'') { x.unit = U_SEC; j = k + 2; }
        else if (k < n && s[k] == '\'') { x.unit = U_MIN; j = k + 1; }
        else if (k < n && letter(s[k])) {
            size_t e = k;
            while (e < n && letter(s[e])) ++e;
            const std::string_view w = std::string_view(s).substr(k, e - k);
            if (w == "x" && e < n && digit(s[e])) x.times = true;
            else if (const Unit u = unit_of(w); u != U_NONE) { x.unit = u; j = e; }
        }
        out.push_back(x);
        i = j;
    }
    return out;
}

}  // namespace

static uint8_t speed_of(double base, double inc) {
    // Bullet and blitz end where Lichess ends them: base plus 40 moves of increment under 3 and 8 minutes. Classical
    // starts where FIDE rated play does, at 60 minutes counted as base plus 60 moves of increment, so 25+10 and 45+10
    // are rapid.
    if (base + 40 * inc < 180) return SPEED_BULLET;
    if (base + 40 * inc < 480) return SPEED_BLITZ;
    return base + 60 * inc < 3600 ? SPEED_RAPID : SPEED_CLASSICAL;
}

TimeControl parse_time_control(std::string_view tag, bool online) {
    TimeControl tc;
    const std::string s = normalise(tag);
    const size_t a = s.find_first_not_of(" \t:");
    if (a == std::string::npos || s[a] == '?' || s[a] == '*') return tc;
    if (s.substr(a) == "-") { tc.speed = SPEED_CORR; return tc; }
    const std::vector<Num> nums = numbers_in(s);
    // "60+0.6": only engine matches use fractions of a second, and their tags are in seconds
    const bool fraction = nums.size() == 2 && nums[1].before == '+' && !nums[0].clock && nums[0].unit == U_NONE && nums[1].unit == U_NONE &&
        nums[1].v != std::floor(nums[1].v);

    // the base time is the first number that is not a move count
    size_t b = nums.size();
    for (size_t i = 0; i < nums.size(); ++i) {
        const Num& x = nums[i];
        if (x.unit == U_DAY) { tc.speed = SPEED_CORR; return tc; }
        if (x.unit == U_MOVES || x.after_move || x.times || x.v <= 0) continue;
        const bool more = i + 1 < nums.size();
        if (x.then_in && more) continue;
        if (x.then_slash && more && x.unit == U_NONE && !x.clock && nums[i + 1].v > x.v && nums[i + 1].unit != U_MOVES) continue;   // 40/90, 40/5400
        b = i;
        break;
    }
    if (b == nums.size()) { tc.speed = speed_in_text(s); return tc; }

    const Num& x = nums[b];
    // a lone number in a longer text ("Main street 20, Santiago") is not a time control
    if (nums.size() == 1 && x.unit == U_NONE && !x.clock && s.size() > 16) { tc.speed = speed_in_text(s); return tc; }
    double base = x.v;
    size_t next = b + 1;
    if (x.clock || x.unit == U_SEC) {}
    else if (x.unit == U_HOUR) {
        base *= 3600;
        if (next < nums.size() && nums[next].before == 0 && nums[next].v < 60 && (nums[next].unit == U_MIN || nums[next].unit == U_NONE))
            base += 60 * nums[next++].v;        // 1h30
    }
    else if (x.unit == U_MIN) base *= 60;
    else if (base > 1 && base < 2 && s.find("1.30") != std::string::npos) base = 5400;   // 1.30 meaning 1 h 30
    else if (!fraction && base < (online ? 15 : 180)) base *= 60;
    if (base >= 86400) { tc.speed = SPEED_CORR; return tc; }
    if (base > 5 * 3600) { tc.speed = speed_in_text(s); return tc; }

    // the increment is the first number in seconds after the base, or else the first small number without a unit
    double inc = -1;
    if (x.clock && nums.size() == 1 && std::fmod(base, 60) > 0 && base > 3600) {   // 1:30:30 meaning 90+30
        inc = std::fmod(base, 60);
        base -= inc;
    }
    if (x.clock && next < nums.size() && nums[next].clock && nums[next].v <= 60) inc = nums[next].v;
    for (size_t i = next; i < nums.size() && inc < 0; ++i)
        if (nums[i].unit == U_SEC && !nums[i].after_move && nums[i].v <= 180) inc = nums[i].v;
    for (size_t i = next; i < nums.size() && inc < 0; ++i) {
        const Num& y = nums[i];
        if (y.unit == U_NONE && !y.after_move && !y.clock && y.before != '/' && !y.then_slash && y.v <= 60) inc = y.v;
    }
    if (inc < 0) inc = 0;
    tc.base = uint16_t(base);
    if (const long h = std::lround(base * 100); h % 100 && h < TC_FRACTION) tc.base = uint16_t(TC_FRACTION | h);
    tc.inc = uint16_t(std::lround(inc * 100));
    tc.speed = speed_of(base, inc);
    return tc;
}

uint8_t speed_in_text(std::string_view text) {
    const std::string f = normalise(text);
    if (has(f, "bullet")) return SPEED_BULLET;
    if (has(f, "blitz") || has(f, "armageddon") || has(f, "\xD0\xB1\xD0\xBB\xD0\xB8\xD1\x86")) return SPEED_BLITZ;
    // Grand Rapids and Rapid City are places
    for (size_t i = f.find("rapid"); i != std::string::npos; i = f.find("rapid", i + 5))
        if (!starts(std::string_view(f).substr(i), "rapids") && !starts(std::string_view(f).substr(i), "rapid city")) return SPEED_RAPID;
    if (has(f, "schnellschach") || has(f, "r\xC3\xA1pid")) return SPEED_RAPID;
    if (has(f, "correspondence") || has(f, "daily")) return SPEED_CORR;
    if (has(f, "classical") || has(f, "klassi")) return SPEED_CLASSICAL;
    return SPEED_NONE;
}

bool is_online_game(std::string_view site, std::string_view event) {
    const std::string s = normalise(site), e = normalise(event);
    if (has(s, "lichess.org")) return !has(s, "/broadcast");
    if (starts(s, "chess.com")) return true;                 // Chess.com writes this site tag only for games played there
    if (starts(e, "rsbase ")) return true;                       // games played in this app store seconds
    return starts(e, "rated ") || starts(e, "casual ") || starts(e, "live chess") || starts(e, "let's play");
}

std::string time_control_str(uint16_t base, uint16_t inc) {
    if (!base) return "";
    const auto fraction = [](uint32_t f) {
        std::string s;
        if (f) { s += '.'; s += char('0' + f / 10); if (f % 10) s += char('0' + f % 10); }
        return s;
    };
    const uint32_t h = tc_base_hundredths(base), sec = h / 100, r = sec % 60;
    std::string s = std::to_string(sec / 60);
    if (r || h % 100) s += (r < 10 ? ":0" : ":") + std::to_string(r) + fraction(h % 100);
    return s + "+" + std::to_string(inc / 100) + fraction(inc % 100);
}

}  // namespace rs::db

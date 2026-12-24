// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// See names.hpp for the rules.
#include "db/names.hpp"

#include <algorithm>
#include <numeric>
#include <unordered_map>
#include <unordered_set>

namespace rs::db {

namespace {

// ASCII spelling of U+00C0..U+017F ("" = not a letter)
constexpr const char* LATIN[] = {
    // U+00C0
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
    "d", "n", "o", "o", "o", "o", "o", "", "o", "u", "u", "u", "u", "y", "th", "ss",
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
    "d", "n", "o", "o", "o", "o", "o", "", "o", "u", "u", "u", "u", "y", "th", "y",
    // U+0100
    "a", "a", "a", "a", "a", "a", "c", "c", "c", "c", "c", "c", "c", "c", "d", "d",
    "d", "d", "e", "e", "e", "e", "e", "e", "e", "e", "e", "e", "g", "g", "g", "g",
    "g", "g", "g", "g", "h", "h", "h", "h", "i", "i", "i", "i", "i", "i", "i", "i",
    "i", "i", "ij", "ij", "j", "j", "k", "k", "k", "l", "l", "l", "l", "l", "l", "l",
    "l", "l", "l", "n", "n", "n", "n", "n", "n", "n", "n", "n", "o", "o", "o", "o",
    "o", "o", "oe", "oe", "r", "r", "r", "r", "r", "r", "s", "s", "s", "s", "s", "s",
    "s", "s", "t", "t", "t", "t", "t", "t", "u", "u", "u", "u", "u", "u", "u", "u",
    "u", "u", "u", "u", "w", "w", "y", "y", "y", "z", "z", "z", "z", "z", "z", "s",
};
static_assert(sizeof(LATIN) / sizeof(LATIN[0]) == 0x180 - 0xC0);

// Next code point of UTF-8 text; invalid bytes are read as Latin-1
uint32_t next_cp(std::string_view s, size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    auto cont = [&](size_t k) { return i + k < s.size() && (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80; };
    if (c < 0x80) { ++i; return c; }
    if ((c >> 5) == 0x6 && cont(1)) { uint32_t cp = ((c & 0x1Fu) << 6) | (s[i + 1] & 0x3F); i += 2; return cp; }
    if ((c >> 4) == 0xE && cont(1) && cont(2)) {
        uint32_t cp = ((c & 0x0Fu) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3F); i += 3; return cp;
    }
    if ((c >> 3) == 0x1E && cont(1) && cont(2) && cont(3)) {
        uint32_t cp = ((c & 0x07u) << 18) | ((s[i + 1] & 0x3Fu) << 12) | ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3F);
        i += 4; return cp;
    }
    ++i;
    return c;
}

void put_cp(std::string& out, uint32_t cp) {
    if (cp < 0x80) out += char(cp);
    else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
    else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
}

bool is_title(const std::string& w) {
    static const std::unordered_set<std::string> T{"gm", "im", "fm", "cm", "nm", "wgm", "wim", "wfm", "wcm"};
    return T.count(w) != 0;
}

bool has_digit(std::string_view s) { return std::any_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }); }

// True when the Damerau-Levenshtein distance is at most 1: one letter changed, inserted or deleted, or two neighbours
// swapped
bool within_one(const std::string& a, const std::string& b) {
    if (a == b) return true;
    const size_t n = a.size(), m = b.size();
    if (n == m) {
        size_t i = 0;
        while (i < n && a[i] == b[i]) ++i;
        if (a.compare(i + 1, std::string::npos, b, i + 1, std::string::npos) == 0) return true;      // one letter changed
        return i + 1 < n && a[i] == b[i + 1] && a[i + 1] == b[i] && a.compare(i + 2, std::string::npos, b, i + 2, std::string::npos) == 0;
    }
    if (n + 1 != m && m + 1 != n) return false;
    const std::string& s = n < m ? a : b;
    const std::string& l = n < m ? b : a;
    size_t i = 0;
    while (i < s.size() && s[i] == l[i]) ++i;
    return s.compare(i, std::string::npos, l, i + 1, std::string::npos) == 0;
}

struct Parse {
    std::string surname;                 // the words of the surname joined ("vachierlagrave")
    std::vector<std::string> given;      // given names or initials
};

struct Info {
    std::vector<std::string> words;
    std::vector<Parse> parses;
    std::string key;                     // all words, sorted: names with the same key consist of the same words
    bool digits = false;
    bool usable = false;
};

// True when a is a shorter (or equal) form of b: the same surname, and every given name of a is the corresponding one
// of b or its initial
bool covers(const Parse& a, const Parse& b) {
    if (a.surname != b.surname || a.given.size() > b.given.size()) return false;
    for (size_t i = 0; i < a.given.size(); ++i) {
        const std::string& x = a.given[i];
        const std::string& y = b.given[i];
        if (x == y) continue;
        if (x.size() == 1 && y.size() > 1 && y[0] == x[0]) continue;
        return false;
    }
    return true;
}

// True when a is a shorter form of b in some reading of both
bool shorter(const Info& a, const Info& b) {
    if (a.key == b.key) return false;
    for (const Parse& p : a.parses)
        for (const Parse& q : b.parses)
            if (covers(p, q) && !covers(q, p)) return true;
    return false;
}

bool years_meet(const NameStat& a, const NameStat& b, int slack) {
    if (!a.first || !b.first) return true;
    return a.first - slack <= b.last && b.first - slack <= a.last;
}

// How fully the given names are written: first by how many there are, then by how many are written out
int full_given(const Info& x) {
    int best = 0;
    for (const Parse& p : x.parses) {
        int k = 0;
        for (const auto& g : p.given) if (g.size() > 1) ++k;
        best = std::max(best, int(p.given.size()) * 16 + k);
    }
    return best;
}

struct Dsu {
    std::vector<uint32_t> p;
    explicit Dsu(size_t n) : p(n) { std::iota(p.begin(), p.end(), 0u); }
    uint32_t find(uint32_t x) { while (p[x] != x) x = p[x] = p[p[x]]; return x; }
    void join(uint32_t a, uint32_t b) { a = find(a); b = find(b); if (a != b) p[std::max(a, b)] = std::min(a, b); }
};

}  // namespace

std::vector<std::string> name_words(std::string_view name, bool* had_comma) {
    std::vector<std::string> words;
    std::string cur;
    bool comma = false;
    int depth = 0;
    auto flush = [&] { if (!cur.empty()) { words.push_back(std::move(cur)); cur.clear(); } };
    size_t i = 0;
    while (i < name.size()) {
        uint32_t cp = next_cp(name, i);
        if (cp == '(' || cp == '[') { flush(); ++depth; continue; }
        if (cp == ')' || cp == ']') { flush(); if (depth) --depth; continue; }
        if (depth) continue;
        if (cp == ',') { flush(); if (!comma && !words.empty()) { comma = true; words.push_back(","); } continue; }
        // O'Kelly and OKelly are the same
        if (cp == '\'' || cp == '`' || cp == 0x2019 || cp == 0x2018 || cp == 0xB4) continue;
        if (cp >= 'A' && cp <= 'Z') { cur += char(cp + 32); continue; }
        if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) { cur += char(cp); continue; }
        if (cp >= 0xC0 && cp < 0x180) {
            const char* m = LATIN[cp - 0xC0];
            if (*m) { cur += m; continue; }
            flush();
            continue;
        }
        if (cp >= 0x410 && cp <= 0x42F) { put_cp(cur, cp + 0x20); continue; }   // Cyrillic capitals
        if (cp >= 0x400 && cp <= 0x40F) { put_cp(cur, cp + 0x50); continue; }
        if (cp >= 0x430 && cp <= 0x45F) { put_cp(cur, cp); continue; }
        if (cp > 0x24F && cp != 0x2010 && cp != 0x2013 && cp != 0x2014 && cp != 0x3000 && cp != 0xA0) { put_cp(cur, cp); continue; }
        flush();   // space, dot, hyphen or other punctuation ends the word
    }
    flush();
    if (!words.empty() && words.back() == ",") { words.pop_back(); comma = false; }
    // drop title words, as long as other words remain
    std::vector<std::string> kept;
    int real = 0;
    for (const auto& w : words) if (w != "," && !is_title(w)) ++real;
    for (auto& w : words) if (!(real >= 2 && is_title(w))) kept.push_back(std::move(w));
    if (!kept.empty() && kept.front() == ",") { kept.erase(kept.begin()); comma = false; }
    if (had_comma) *had_comma = comma;
    return kept;
}

std::vector<NameGroup> group_name_variants(const std::vector<NameStat>& names) {
    const size_t n = names.size();
    std::vector<Info> info(n);
    for (size_t i = 0; i < n; ++i) {
        Info& x = info[i];
        bool comma = false;
        std::vector<std::string> w = name_words(names[i].name, &comma);
        x.digits = has_digit(names[i].name);
        std::vector<std::string> plain;
        for (const auto& s : w) if (s != ",") plain.push_back(s);
        if (plain.empty()) continue;
        size_t letters = 0;
        for (const auto& s : plain) letters += s.size();
        if (letters < 2 || (plain.size() == 2 && plain[0] == "n" && plain[1] == "n")) continue;   // "?", "N.N."
        x.usable = true;
        std::vector<std::string> sorted = plain;
        std::sort(sorted.begin(), sorted.end());
        for (const auto& s : sorted) { x.key += s; x.key += ' '; }
        x.words = plain;
        if (x.digits) continue;
        if (comma) {
            Parse p;
            size_t k = 0;
            for (; k < w.size() && w[k] != ","; ++k) p.surname += w[k];
            for (++k; k < w.size(); ++k) p.given.push_back(w[k]);
            if (p.surname.size() > 1) x.parses.push_back(std::move(p));
        } else if (plain.size() == 1) {
            if (plain[0].size() > 1) x.parses.push_back(Parse{plain[0], {}});
        } else {
            // "Carlsen Magnus" or "Magnus Carlsen": the surname may be the first or the last word, but never an
            // initial
            if (plain.back().size() > 1) {
                Parse p{plain.back(), {}};
                p.given.assign(plain.begin(), plain.end() - 1);
                x.parses.push_back(std::move(p));
            }
            if (plain.front().size() > 1) {
                Parse p{plain.front(), {}};
                p.given.assign(plain.begin() + 1, plain.end());
                x.parses.push_back(std::move(p));
            }
        }
    }

    Dsu dsu(n);
    std::vector<uint8_t> why(n, 0);   // how each name joined its group
    // 1. the same words
    {
        std::unordered_map<std::string, uint32_t> by_key;
        for (uint32_t i = 0; i < n; ++i) {
            if (!info[i].usable) continue;
            auto [it, fresh] = by_key.try_emplace(info[i].key, i);
            if (!fresh) { dsu.join(it->second, i); why[i] |= NAME_SAME; why[it->second] |= NAME_SAME; }
        }
    }
    // one representative for each class found in step 1
    std::vector<uint32_t> reps;
    for (uint32_t i = 0; i < n; ++i) if (info[i].usable && dsu.find(i) == i) reps.push_back(i);
    // all members of a class have the same words, so the representative stands for them
    auto cls_shorter = [&](uint32_t a, uint32_t b) { return shorter(info[a], info[b]); };
    auto cls_years = [&](uint32_t a, uint32_t b, int slack) { return years_meet(names[a], names[b], slack); };

    // 2. shorter forms: only names that share a surname are compared
    std::unordered_map<std::string, std::vector<uint32_t>> by_surname;
    for (uint32_t r : reps)
        for (const Parse& p : info[r].parses) {
            auto& v = by_surname[p.surname];
            if (v.empty() || v.back() != r) v.push_back(r);
        }
    std::vector<std::pair<uint32_t, uint32_t>> short_links;
    for (uint32_t r : reps) {
        // A bare surname ("Carlsen", possibly an online account) is never joined to a player; at least an initial is
        // needed.
        bool any_given = false;
        for (const Parse& p : info[r].parses) if (!p.given.empty()) any_given = true;
        if (!any_given) continue;
        std::vector<uint32_t> cand;
        for (const Parse& p : info[r].parses) {
            auto it = by_surname.find(p.surname);
            if (it == by_surname.end()) continue;
            for (uint32_t o : it->second)
                if (o != r && std::find(cand.begin(), cand.end(), o) == cand.end() && cls_shorter(r, o)) cand.push_back(o);
        }
        if (cand.empty() || cand.size() > 64) continue;
        // ignore candidates that are themselves a shorter form of another candidate
        std::vector<uint32_t> top;
        for (uint32_t c : cand) {
            bool dominated = false;
            for (uint32_t d : cand) if (d != c && cls_shorter(c, d)) { dominated = true; break; }
            if (!dominated) top.push_back(c);
        }
        if (top.size() != 1) continue;
        // If the candidates differ, several players share the short form, and nothing is joined.
        bool one = true;
        for (uint32_t c : cand) if (c != top[0] && !cls_shorter(c, top[0])) { one = false; break; }
        if (!one || !cls_years(r, top[0], 10)) continue;
        short_links.emplace_back(r, top[0]);
    }
    for (auto [a, b] : short_links) { dsu.join(a, b); why[a] |= NAME_SHORT; why[b] |= NAME_SHORT; }

    // 3. typing errors in the surname: classes with the same given names and surnames one edit apart. To find them
    //    quickly, every surname is indexed with each of its letters deleted; two surnames one edit apart share such a
    //    key.
    {
        // (hash of the given names and the surname with one letter deleted, rep, parse), sorted by the hash
        struct Del { uint64_t h; uint32_t rep; uint16_t parse; };
        std::vector<Del> del;
        for (uint32_t r : reps) {
            const Info& x = info[r];
            for (uint16_t pi = 0; pi < x.parses.size(); ++pi) {
                const Parse& p = x.parses[pi];
                if (p.surname.size() < 6 || p.given.empty()) continue;
                bool full = true;
                for (const auto& g : p.given) if (g.size() < 2) { full = false; break; }
                if (!full) continue;
                uint64_t gh = 1469598103934665603ULL;
                for (const auto& g : p.given) { for (char c : g) gh = (gh ^ uint8_t(c)) * 1099511628211ULL; gh = (gh ^ 0x20) * 1099511628211ULL; }
                for (size_t k = 0; k <= p.surname.size(); ++k) {
                    uint64_t h = (gh ^ 0x7C) * 1099511628211ULL;
                    for (size_t c = 0; c < p.surname.size(); ++c)
                        if (c != k) h = (h ^ uint8_t(p.surname[c])) * 1099511628211ULL;
                    del.push_back(Del{h, r, pi});
                }
            }
        }
        std::sort(del.begin(), del.end(), [](const Del& x, const Del& y) { return x.h < y.h; });
        std::unordered_set<uint64_t> tried;
        for (size_t lo = 0; lo < del.size();) {
            size_t hi = lo + 1;
            while (hi < del.size() && del[hi].h == del[lo].h) ++hi;
            const size_t end = std::min(hi, lo + 32);
            for (size_t i = lo; i < end; ++i)
                for (size_t j = i + 1; j < end; ++j) {
                    uint32_t a = del[i].rep, b = del[j].rep;
                    if (a == b) continue;
                    const Parse& pa = info[a].parses[del[i].parse];
                    const Parse& pb = info[b].parses[del[j].parse];
                    if (pa.given != pb.given) continue;
                    if (!tried.insert((uint64_t(std::min(a, b)) << 32) | std::max(a, b)).second) continue;
                    const std::string& sa = pa.surname;
                    const std::string& sb = pb.surname;
                    if (sa == sb || !within_one(sa, sb)) continue;
                    // a final "a" marks a different player: Ivanov / Ivanova, Kosintsev / Kosintseva
                    const std::string& lo = sa.size() < sb.size() ? sa : sb;
                    const std::string& hi = sa.size() < sb.size() ? sb : sa;
                    if (hi.size() == lo.size() + 1 && hi.back() == 'a' && hi.compare(0, lo.size(), lo) == 0) continue;
                    const uint32_t ga = names[a].games, gb = names[b].games;
                    const uint32_t few = std::min(ga, gb), many = std::max(ga, gb);
                    if (!(few <= 2 || few * 4 <= many)) continue;
                    if (!cls_years(a, b, 2)) continue;
                    dsu.join(a, b); why[a] |= NAME_TYPO; why[b] |= NAME_TYPO;
                }
            lo = hi;
        }
    }

    std::unordered_map<uint32_t, std::vector<uint32_t>> groups;
    for (uint32_t i = 0; i < n; ++i) if (info[i].usable) groups[dsu.find(i)].push_back(i);
    std::vector<NameGroup> out;
    for (auto& [root, m] : groups) {
        if (m.size() < 2) continue;
        // Safety check: two members that are not directly related (same words, shorter form, one edit) must both be
        // related to a third one, the spelling they were joined through. Otherwise a chain of spellings has joined
        // two players, and the group is dropped.
        auto related = [&](uint32_t x, uint32_t y) {
            const Info& a = info[x];
            const Info& b = info[y];
            if (a.key == b.key || shorter(a, b) || shorter(b, a)) return true;
            for (const Parse& p : a.parses)
                for (const Parse& q : b.parses) {
                    if (!within_one(p.surname, q.surname)) continue;
                    if (p.given == q.given) return true;
                    Parse pp = p; pp.surname = q.surname;   // "Kasparow, G" goes with "Kasparov, Garry"
                    Parse qq = q; qq.surname = p.surname;
                    if (covers(pp, q) || covers(qq, p)) return true;
                }
            return false;
        };
        bool clash = m.size() > 64;
        for (size_t i = 0; i < m.size() && !clash; ++i)
            for (size_t j = i + 1; j < m.size() && !clash; ++j) {
                if (related(m[i], m[j])) continue;
                bool via = false;
                for (size_t k = 0; k < m.size() && !via; ++k)
                    if (k != i && k != j && related(m[i], m[k]) && related(m[j], m[k])) via = true;
                if (!via) clash = true;
            }
        if (clash) continue;
        // The suggested spelling has the most given names (written out), then the most games, then a comma. A spelling
        // with less than a twentieth of the games of the most common one comes last, however full it is: 600 games of
        // "Carlsen, Magnus" are not renamed after a handful of "Magnus Øen Carlsen".
        uint32_t top = 0;
        for (uint32_t x : m) top = std::max(top, names[x].games);
        auto rare = [&](uint32_t x) { return uint64_t(names[x].games) * 20 < top; };
        std::sort(m.begin(), m.end(), [&](uint32_t a, uint32_t b) {
            if (rare(a) != rare(b)) return rare(b);
            const int fa = full_given(info[a]), fb = full_given(info[b]);
            if (fa != fb) return fa > fb;
            if (names[a].games != names[b].games) return names[a].games > names[b].games;
            const bool ca = names[a].name.find(',') != std::string::npos, cb = names[b].name.find(',') != std::string::npos;
            if (ca != cb) return ca;
            return names[a].name < names[b].name;
        });
        NameGroup g;
        g.members = m;
        for (uint32_t x : m) g.kind |= why[x];
        out.push_back(std::move(g));
    }
    auto total = [&](const NameGroup& g) { uint64_t s = 0; for (uint32_t x : g.members) s += names[x].games; return s; };
    std::sort(out.begin(), out.end(), [&](const NameGroup& a, const NameGroup& b) {
        const uint64_t ta = total(a), tb = total(b);
        if (ta != tb) return ta > tb;
        return names[a.members[0]].name < names[b.members[0]].name;
    });
    return out;
}

}  // namespace rs::db

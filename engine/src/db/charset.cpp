// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE

#include "db/charset.hpp"

#include <algorithm>
#include <istream>

namespace rs {

using namespace std::string_view_literals;

namespace {

// The upper halves of the code pages. 0xFFFD: not in use.
constexpr uint16_t CP1252[128] = {
    0x20ac, 0x0081, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039,
    0x0152, 0x008d, 0x017d, 0x008f, 0x0090, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x009d, 0x017e, 0x0178, 0x00a0, 0x00a1, 0x00a2, 0x00a3,
    0x00a4, 0x00a5, 0x00a6, 0x00a7, 0x00a8, 0x00a9, 0x00aa, 0x00ab, 0x00ac, 0x00ad, 0x00ae, 0x00af,
    0x00b0, 0x00b1, 0x00b2, 0x00b3, 0x00b4, 0x00b5, 0x00b6, 0x00b7, 0x00b8, 0x00b9, 0x00ba, 0x00bb,
    0x00bc, 0x00bd, 0x00be, 0x00bf, 0x00c0, 0x00c1, 0x00c2, 0x00c3, 0x00c4, 0x00c5, 0x00c6, 0x00c7,
    0x00c8, 0x00c9, 0x00ca, 0x00cb, 0x00cc, 0x00cd, 0x00ce, 0x00cf, 0x00d0, 0x00d1, 0x00d2, 0x00d3,
    0x00d4, 0x00d5, 0x00d6, 0x00d7, 0x00d8, 0x00d9, 0x00da, 0x00db, 0x00dc, 0x00dd, 0x00de, 0x00df,
    0x00e0, 0x00e1, 0x00e2, 0x00e3, 0x00e4, 0x00e5, 0x00e6, 0x00e7, 0x00e8, 0x00e9, 0x00ea, 0x00eb,
    0x00ec, 0x00ed, 0x00ee, 0x00ef, 0x00f0, 0x00f1, 0x00f2, 0x00f3, 0x00f4, 0x00f5, 0x00f6, 0x00f7,
    0x00f8, 0x00f9, 0x00fa, 0x00fb, 0x00fc, 0x00fd, 0x00fe, 0x00ff,
};

constexpr uint16_t CP1251[128] = {
    0x0402, 0x0403, 0x201a, 0x0453, 0x201e, 0x2026, 0x2020, 0x2021, 0x20ac, 0x2030, 0x0409, 0x2039,
    0x040a, 0x040c, 0x040b, 0x040f, 0x0452, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0xfffd, 0x2122, 0x0459, 0x203a, 0x045a, 0x045c, 0x045b, 0x045f, 0x00a0, 0x040e, 0x045e, 0x0408,
    0x00a4, 0x0490, 0x00a6, 0x00a7, 0x0401, 0x00a9, 0x0404, 0x00ab, 0x00ac, 0x00ad, 0x00ae, 0x0407,
    0x00b0, 0x00b1, 0x0406, 0x0456, 0x0491, 0x00b5, 0x00b6, 0x00b7, 0x0451, 0x2116, 0x0454, 0x00bb,
    0x0458, 0x0405, 0x0455, 0x0457, 0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417,
    0x0418, 0x0419, 0x041a, 0x041b, 0x041c, 0x041d, 0x041e, 0x041f, 0x0420, 0x0421, 0x0422, 0x0423,
    0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429, 0x042a, 0x042b, 0x042c, 0x042d, 0x042e, 0x042f,
    0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043a, 0x043b,
    0x043c, 0x043d, 0x043e, 0x043f, 0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
    0x0448, 0x0449, 0x044a, 0x044b, 0x044c, 0x044d, 0x044e, 0x044f,
};

constexpr uint16_t CP1250[128] = {
    0x20ac, 0xfffd, 0x201a, 0xfffd, 0x201e, 0x2026, 0x2020, 0x2021, 0xfffd, 0x2030, 0x0160, 0x2039,
    0x015a, 0x0164, 0x017d, 0x0179, 0xfffd, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0xfffd, 0x2122, 0x0161, 0x203a, 0x015b, 0x0165, 0x017e, 0x017a, 0x00a0, 0x02c7, 0x02d8, 0x0141,
    0x00a4, 0x0104, 0x00a6, 0x00a7, 0x00a8, 0x00a9, 0x015e, 0x00ab, 0x00ac, 0x00ad, 0x00ae, 0x017b,
    0x00b0, 0x00b1, 0x02db, 0x0142, 0x00b4, 0x00b5, 0x00b6, 0x00b7, 0x00b8, 0x0105, 0x015f, 0x00bb,
    0x013d, 0x02dd, 0x013e, 0x017c, 0x0154, 0x00c1, 0x00c2, 0x0102, 0x00c4, 0x0139, 0x0106, 0x00c7,
    0x010c, 0x00c9, 0x0118, 0x00cb, 0x011a, 0x00cd, 0x00ce, 0x010e, 0x0110, 0x0143, 0x0147, 0x00d3,
    0x00d4, 0x0150, 0x00d6, 0x00d7, 0x0158, 0x016e, 0x00da, 0x0170, 0x00dc, 0x00dd, 0x0162, 0x00df,
    0x0155, 0x00e1, 0x00e2, 0x0103, 0x00e4, 0x013a, 0x0107, 0x00e7, 0x010d, 0x00e9, 0x0119, 0x00eb,
    0x011b, 0x00ed, 0x00ee, 0x010f, 0x0111, 0x0144, 0x0148, 0x00f3, 0x00f4, 0x0151, 0x00f6, 0x00f7,
    0x0159, 0x016f, 0x00fa, 0x0171, 0x00fc, 0x00fd, 0x0163, 0x02d9,
};

uint32_t code_point(unsigned char c, Charset cs) {
    if (c < 0x80) return c;
    switch (cs) {
        case Charset::Central:  return CP1250[c - 0x80];
        case Charset::Cyrillic: return CP1251[c - 0x80];
        case Charset::Turkish:                              // Western but for six letters
            switch (c) {
                case 0xD0: return 0x11E;   // Ğ
                case 0xDD: return 0x130;   // İ
                case 0xDE: return 0x15E;   // Ş
                case 0xF0: return 0x11F;   // ğ
                case 0xFD: return 0x131;   // ı
                case 0xFE: return 0x15F;   // ş
                default: break;
            }
            [[fallthrough]];
        case Charset::Western: break;
    }
    return CP1252[c - 0x80];
}

// The letters outside ASCII that a language writes, small ones only. Where two languages explain a file equally well,
// the first of the list is taken.
enum { GERMAN, FRENCH, SPANISH, PORTUGUESE, ITALIAN, SWEDISH, DANISH, DUTCH, CATALAN, TURKISH, ICELANDIC, CROATIAN, HUNGARIAN,
       POLISH, CZECH, SLOVAK, ROMANIAN, ESTONIAN, CYRILLIC, COUNT };
struct Language { Charset cs; std::u32string_view letters; };
constexpr Language LANGS[COUNT] = {
    {Charset::Western, U"äöüß"},                       // German
    {Charset::Western, U"àâçèéêëîïôœùûüÿ"},            // French
    {Charset::Western, U"áéíóúüñ"},                    // Spanish
    {Charset::Western, U"àáâãçéêíóôõúü"},              // Portuguese
    {Charset::Western, U"àèéìîòóù"},                   // Italian
    {Charset::Western, U"åäöéü"},                      // Swedish, Finnish
    {Charset::Western, U"æøåéóòôü"},                   // Danish, Norwegian
    {Charset::Western, U"éèëêïöüçáóú"},                // Dutch
    {Charset::Western, U"àáéèíïòóúüçñ"},               // Catalan
    {Charset::Turkish, U"çğıöşüâîû"},                  // Turkish, Azerbaijani without ə
    {Charset::Western, U"áðéíóúýþæö"},                 // Icelandic
    {Charset::Central, U"čćđšž"},                      // Croatian, Bosnian, Serbian, Slovene
    {Charset::Central, U"áéíóöőúüű"},                  // Hungarian
    {Charset::Central, U"ąćęłńóśźż"},                  // Polish
    {Charset::Central, U"áčďéěíňóřšťúůýž"},            // Czech
    {Charset::Central, U"áäčďéíĺľňóôŕšťúýž"},          // Slovak
    {Charset::Central, U"ăâîşţ"},                      // Romanian
    {Charset::Western, U"äöõüšž"},                     // Estonian
    {Charset::Cyrillic, U""},                          // every language with Cyrillic letters
};

// Small form of the letters above
uint32_t small(uint32_t c) {
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 0x20;
    if (c == 0x130) return 'i';
    if (c == 0x178) return 0xFF;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) return c | 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c + (c & 1);
    return c;
}

bool ascii_letter(unsigned char c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }

// Signs in all four code pages: quotation marks, dashes, © and the like. They end a word as a space does.
bool sign(unsigned char c) {
    return (c >= 0x82 && c <= 0x89 && c != 0x83) || c == 0x8B || (c >= 0x91 && c <= 0x99) || c == 0x9B || c == 0xA0 || c == 0xA4 ||
           c == 0xA6 || c == 0xA7 || c == 0xA9 || (c >= 0xAB && c <= 0xAE) || c == 0xB0 || c == 0xB1 || (c >= 0xB5 && c <= 0xB7) || c == 0xBB;
}

// Is the letter in a place where the language never has it? Small letters; 0 stands for the edge of the word.
bool misplaced(size_t lang, uint32_t c, uint32_t before, uint32_t after) {
    const auto vowel = [](uint32_t x) { return x && U"aeiouyöüıâîû"sv.find(char32_t(x)) != std::u32string_view::npos; };
    switch (lang) {
        case FRENCH: case DUTCH: case CATALAN:
                         return c == U'è' && (!after || vowel(after));   // where it does, it is the č of "Kovač"
        case ITALIAN:    return c == U'è' && (vowel(after) || (!after && (before == 'a' || before == 'i')));
        case SPANISH:    return c == U'ñ' && !vowel(after);              // the ń of "Gdańsk"
        case PORTUGUESE: return (c == U'õ' && after != 'e') || (c == U'ã' && after != 'e' && after != 'o');
        case DANISH:     return c == U'æ' && !after;                     // the ć of "Petrović"
        case TURKISH:    return c == U'ğ' && !vowel(before);
        case ICELANDIC:  return (c == U'þ' && before) || (c == U'ð' && !before) || (c == U'æ' && !after);
        case ESTONIAN:   return c == U'õ' && !after;
        case HUNGARIAN:  return c == U'ő' && vowel(after);
        default:         return false;
    }
}

bool writes(size_t lang, std::string_view w) {
    const Language& l = LANGS[lang];
    if (l.cs == Charset::Cyrillic) {
        // Cyrillic letters throughout, and capitals either at the start only or everywhere
        size_t capitals = 0;
        for (size_t i = 0; i < w.size(); ++i) {
            const uint32_t c = code_point(static_cast<unsigned char>(w[i]), l.cs);
            if (c < 0x400 || c > 0x4FF) return false;
            if (c < 0x430 || c == 0x490) { if (i && capitals != i) return false; ++capitals; }
        }
        return w.size() > 1 && (capitals <= 1 || capitals == w.size());
    }
    const auto at = [&](size_t i) { return small(code_point(static_cast<unsigned char>(w[i]) | (ascii_letter(static_cast<unsigned char>(w[i])) ? 32 : 0), l.cs)); };
    for (size_t i = 0; i < w.size(); ++i) {
        if (static_cast<unsigned char>(w[i]) < 0x80) continue;
        const uint32_t c = at(i);
        if (c != 'i' && l.letters.find(char32_t(c)) == l.letters.npos) return false;
        if (misplaced(lang, c, i ? at(i - 1) : 0, i + 1 < w.size() ? at(i + 1) : 0)) return false;
    }
    return true;
}

}  // namespace

bool valid_utf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { ++i; continue; }
        const size_t len = c >= 0xC2 && c <= 0xDF ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
        if (!len || i + len > s.size()) return false;
        for (size_t k = 1; k < len; ++k) if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        i += len;
    }
    return true;
}

void put_utf8(std::string& out, uint32_t c) {
    if (c < 0x80) out += char(c);
    else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 0x3F)); }
    else { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F)); }
}

std::string to_utf8(std::string_view s, Charset cs) {
    if (valid_utf8(s)) return std::string(s);
    std::string out;
    out.reserve(s.size() + s.size() / 4);
    for (char c : s) put_utf8(out, code_point(static_cast<unsigned char>(c), cs));
    return out;
}

const char* charset_name(Charset cs) {
    switch (cs) {
        case Charset::Central:  return "windows-1250";
        case Charset::Cyrillic: return "windows-1251";
        case Charset::Turkish:  return "windows-1254";
        case Charset::Western:  break;
    }
    return "windows-1252";
}

void CharsetGuess::word(std::string_view w) {
    if (std::none_of(w.begin(), w.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; })) return;
    std::array<bool, 4> any{};
    for (size_t l = 0; l < LANGUAGES; ++l)
        if (writes(l, w)) { ++by_language_[l]; any[size_t(LANGS[l].cs)] = true; }
    for (size_t c = 0; c < any.size(); ++c) by_charset_[c] += any[c];
}

void CharsetGuess::add(std::string_view text) {
    for (size_t i = 0; i < text.size();) {
        const size_t e = std::min(text.find('\n', i), text.size());
        const std::string_view line = text.substr(i, e - i);
        i = e + 1;
        if (valid_utf8(line)) continue;                                     // also every line in plain ASCII
        size_t from = 0;
        for (size_t k = 0; k <= line.size(); ++k) {
            const unsigned char c = k < line.size() ? static_cast<unsigned char>(line[k]) : ' ';
            if (ascii_letter(c) || (c >= 0x80 && !sign(c))) continue;
            if (k > from) word(line.substr(from, k - from));
            from = k + 1;
        }
    }
}

Charset CharsetGuess::best() const {
    // A file is mostly in one language; one with games from many countries still has words that only the right code
    // page explains. So both count: the words of the best language, and those of all languages together.
    Charset cs = Charset::Western;
    uint32_t top = 0;
    for (size_t l = 0; l < LANGUAGES; ++l) {
        const uint32_t score = by_language_[l] + by_charset_[size_t(LANGS[l].cs)];
        if (score > top) { top = score; cs = LANGS[l].cs; }
    }
    return cs;
}

Charset guess_charset(std::istream& in, uint64_t size) {
    constexpr uint64_t PIECE = 1 << 16, PIECES = 64;
    CharsetGuess g;
    std::string buf;
    for (uint64_t k = 0; k < PIECES && k * PIECE < size; ++k) {
        const uint64_t at = size <= PIECE * PIECES ? k * PIECE : size / PIECES * k;
        in.clear();
        in.seekg(std::streamoff(at));
        buf.resize(size_t(std::min(PIECE, size - at)));
        if (!in.read(buf.data(), std::streamsize(buf.size()))) break;
        const size_t a = at ? buf.find('\n') : 0, b = buf.rfind('\n');      // whole lines only
        if (a != std::string::npos && b != std::string::npos && a < b) g.add(std::string_view(buf).substr(a, b - a));
        else if (size <= PIECE) g.add(buf);
    }
    in.clear();
    in.seekg(0);
    return g.best();
}

}  // namespace rs

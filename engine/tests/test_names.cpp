// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Spellings of player names (src/db/names.cpp): which names are grouped and which are kept apart.
// Build: g++ -std=c++20 -O2 -Isrc tests/test_names.cpp src/db/names.cpp -o test_names
#include "../src/db/names.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

using rs::db::NameStat;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

// the groups as lists of names, the suggested spelling first
static std::vector<std::vector<std::string>> groups(const std::vector<NameStat>& in) {
    std::vector<std::vector<std::string>> out;
    for (const auto& g : rs::db::group_name_variants(in)) {
        std::vector<std::string> v;
        for (uint32_t m : g.members) v.push_back(in[m].name);
        out.push_back(v);
    }
    return out;
}
static bool together(const std::vector<std::vector<std::string>>& gs, const std::string& a, const std::string& b) {
    for (const auto& g : gs)
        if (std::find(g.begin(), g.end(), a) != g.end() && std::find(g.begin(), g.end(), b) != g.end()) return true;
    return false;
}
static bool alone(const std::vector<std::vector<std::string>>& gs, const std::string& a) {
    for (const auto& g : gs) if (std::find(g.begin(), g.end(), a) != g.end()) return false;
    return true;
}
static std::string first_of(const std::vector<std::vector<std::string>>& gs, const std::string& a) {
    for (const auto& g : gs) if (std::find(g.begin(), g.end(), a) != g.end()) return g[0];
    return "";
}
static std::string words(const std::string& s) {
    bool comma = false;
    std::string out;
    for (const auto& w : rs::db::name_words(s, &comma)) { out += w; out += '|'; }
    return out + (comma ? "c" : "");
}

int main() {
    // folding a name into words
    CHECK(words("Carlsen, Magnus") == "carlsen|,|magnus|c", "comma form [" + words("Carlsen, Magnus") + "]");
    CHECK(words("Vachier-Lagrave, M.") == "vachier|lagrave|,|m|c", "hyphen and dot");
    CHECK(words("Rapport, Rich\xC3\xA1rd") == "rapport|,|richard|c", "accent");
    CHECK(words("\xC3\x96zt\xC3\xBCrk, \xC5\x9E\x65hri") == "ozturk|,|sehri|c", "Turkish letters");
    CHECK(words("GM Carlsen, Magnus (NOR)") == "carlsen|,|magnus|c", "title and country in brackets");
    CHECK(words("O'Kelly de Galway, Alberic") == "okelly|de|galway|,|alberic|c", "apostrophe");
    CHECK(words("\xD0\x9A\xD0\x90\xD0\xA0\xD0\xAF\xD0\x9A\xD0\x98\xD0\x9D") == "\xD0\xBA\xD0\xB0\xD1\x80\xD1\x8F\xD0\xBA\xD0\xB8\xD0\xBD|", "Cyrillic lower case");
    CHECK(words("GM") == "gm|", "a title alone stays");

    // the same words
    {
        std::vector<NameStat> in = {
            {"Carlsen, Magnus", 900, 2004, 2026}, {"Carlsen,Magnus", 12, 2010, 2012}, {"Magnus Carlsen", 30, 2015, 2024},
            {"CARLSEN Magnus", 4, 2019, 2019}, {"Carlsen, Magnus (NOR)", 2, 2020, 2020}, {"Kasparov, Garry", 2000, 1975, 2005},
        };
        auto gs = groups(in);
        CHECK(gs.size() == 1, "one group of Carlsen spellings [" + std::to_string(gs.size()) + "]");
        CHECK(gs.size() == 1 && gs[0].size() == 5, "five spellings");
        CHECK(first_of(gs, "Magnus Carlsen") == "Carlsen, Magnus", "the spelling with the most games first");
        CHECK(alone(gs, "Kasparov, Garry"), "Kasparov alone");
    }
    // accents: both spellings are the same player
    {
        std::vector<NameStat> in = {{"Rapport, Rich\xC3\xA1rd", 300, 2010, 2026}, {"Rapport, Richard", 200, 2010, 2026}};
        auto gs = groups(in);
        CHECK(together(gs, "Rapport, Richard", "Rapport, Rich\xC3\xA1rd"), "accent variants");
    }
    // shorter forms
    {
        std::vector<NameStat> in = {
            {"Carlsen, Magnus", 900, 2004, 2026}, {"Carlsen, M", 20, 2006, 2010}, {"Carlsen M.", 3, 2008, 2008},
            {"Ivanov, Alexander", 100, 1990, 2010}, {"Ivanov, Andrei", 80, 1995, 2012}, {"Ivanov, A", 40, 1999, 2003},
            {"Ivanov, Alexander V", 50, 1985, 1999},
            {"Polgar, Judit", 500, 1986, 2014}, {"Polgar, Zsuzsa", 300, 1980, 2004}, {"Polgar, J", 10, 1990, 1992},
            {"Carlsen", 7, 2020, 2021},
            {"Smith, J", 3, 1890, 1891}, {"Smith, John", 20, 2015, 2018},
        };
        auto gs = groups(in);
        CHECK(together(gs, "Carlsen, Magnus", "Carlsen, M"), "Carlsen, M -> Carlsen, Magnus");
        CHECK(together(gs, "Carlsen, Magnus", "Carlsen M."), "Carlsen M. -> Carlsen, Magnus");
        CHECK(first_of(gs, "Carlsen, M") == "Carlsen, Magnus", "the full name is suggested");
        CHECK(alone(gs, "Ivanov, A"), "Ivanov, A fits two players: left alone");
        CHECK(alone(gs, "Ivanov, Andrei"), "Ivanov, Andrei is another player");
        CHECK(!together(gs, "Ivanov, Alexander", "Ivanov, Andrei"), "two Ivanovs stay apart");
        CHECK(together(gs, "Ivanov, Alexander", "Ivanov, Alexander V"), "Ivanov, Alexander -> Ivanov, Alexander V");
        CHECK(first_of(gs, "Ivanov, Alexander") == "Ivanov, Alexander V", "the fuller form first");
        CHECK(together(gs, "Polgar, Judit", "Polgar, J"), "Polgar, J -> Judit (Zsuzsa has another initial)");
        CHECK(alone(gs, "Polgar, Zsuzsa"), "Zsuzsa alone");
        CHECK(alone(gs, "Carlsen"), "a bare surname is never joined");
        CHECK(alone(gs, "Smith, J"), "a hundred years apart: not joined");
    }
    // typing errors
    {
        std::vector<NameStat> in = {
            {"Nepomniachtchi, Ian", 800, 2005, 2026}, {"Nepomniachtch, Ian", 3, 2019, 2019}, {"Nepomniahctchi, Ian", 2, 2021, 2021},
            {"Ivanov, Sergey", 100, 2000, 2010}, {"Ivanova, Sergey", 10, 2000, 2010},
            {"Nielsen, Peter", 300, 1990, 2010}, {"Nilsen, Peter", 200, 1990, 2010},
            {"Kramnik, Vladimir", 2500, 1990, 2020}, {"Kranmik, Vladimir", 1, 2001, 2001},
            {"Topalov, Veselin", 2000, 1990, 2020}, {"Topalov, Veslin", 1, 2001, 2001},
            {"Stockfish 15", 300, 2022, 2023}, {"Stockfish 16", 300, 2023, 2024},
            {"Leko, Peter", 900, 1993, 2020}, {"Lekoo, Peter", 1, 1900, 1900},
        };
        auto gs = groups(in);
        CHECK(together(gs, "Nepomniachtchi, Ian", "Nepomniachtch, Ian"), "a dropped letter");
        CHECK(together(gs, "Nepomniachtchi, Ian", "Nepomniahctchi, Ian"), "two letters swapped");
        CHECK(alone(gs, "Ivanova, Sergey"), "a final a: another player");
        CHECK(alone(gs, "Nilsen, Peter"), "two common spellings with many games each stay apart");
        CHECK(together(gs, "Kramnik, Vladimir", "Kranmik, Vladimir"), "Kranmik -> Kramnik");
        CHECK(first_of(gs, "Kranmik, Vladimir") == "Kramnik, Vladimir", "the common spelling first");
        CHECK(alone(gs, "Topalov, Veslin"), "a typing error in the given name is not guessed");
        CHECK(alone(gs, "Stockfish 16"), "engine versions stay apart");
        CHECK(alone(gs, "Lekoo, Peter"), "years far apart: not joined");
    }
    // a shorter form of a misspelt name joins through it, but two players behind one short form are never joined
    {
        std::vector<NameStat> in = {
            {"Kasparov, Garry", 2000, 1975, 2005}, {"Kasparov, G", 30, 1980, 1985}, {"Kasparow, Garry", 2, 1984, 1984},
        };
        auto gs = groups(in);
        CHECK(gs.size() == 1 && gs[0].size() == 3, "three Kasparov spellings in one group");
    }
    // a fuller spelling that hardly anyone uses is not suggested
    {
        auto gs = groups({{"Carlsen, Magnus", 620, 2000, 2026}, {"Magnus Øen Carlsen", 9, 2023, 2023}, {"Carlsen, M", 40, 2005, 2010}});
        CHECK(first_of(gs, "Magnus Øen Carlsen") == "Carlsen, Magnus", "nine games do not rename six hundred");
    }
    // nothing to group
    {
        CHECK(groups({}).empty(), "no names");
        CHECK(groups({{"?", 5, 0, 0}, {"N.N.", 3, 0, 0}, {"NN", 2, 0, 0}}).empty(), "unknown players are not grouped");
    }
    // speed: 200,000 names
    {
        std::vector<NameStat> in;
        const char* given[] = {"Alexander", "Andrei", "Sergey", "Peter", "John", "Maria", "Anna", "Ivan"};
        uint32_t seed = 12345;
        auto rnd = [&] { seed = seed * 1103515245u + 12345u; return (seed >> 8) & 0xFFFFFF; };
        for (int i = 0; i < 200000; ++i) {
            std::string sur;
            for (int k = 0; k < 7; ++k) sur += char('a' + rnd() % 26);
            sur[0] = char(sur[0] - 32);
            in.push_back({sur + ", " + given[rnd() % 8], 1 + rnd() % 50, 2000, 2010});
        }
        auto t0 = std::chrono::steady_clock::now();
        auto gs = rs::db::group_name_variants(in);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::cout << "200,000 names: " << gs.size() << " groups in " << ms << " ms\n";
        CHECK(ms < 5000, "200,000 names in under 5 s");
    }

    std::cout << "name tests: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

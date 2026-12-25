// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The code page of text that is not UTF-8 (src/db/charset.cpp), found from the names in it.
// Build: g++ -std=c++20 -O2 -Isrc tests/test_charset.cpp src/db/charset.cpp -o test_charset
#include "../src/db/charset.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace rs;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

// UTF-8 text in a code page; the reverse of to_utf8
static std::string encode(const std::string& s, Charset cs) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : 3;
        const std::string one = s.substr(i, len);
        i += len;
        if (len == 1) { out += one; continue; }
        bool found = false;
        for (int b = 0x80; b < 0x100 && !found; ++b)
            if (to_utf8(std::string(1, char(b)), cs) == one) { out += char(b); found = true; }
        if (!found) { std::cerr << "not in " << charset_name(cs) << ": " << one << '\n'; ++g_failed; }
    }
    return out;
}

static Charset guess(const std::string& bytes) {
    std::istringstream in(bytes);
    return guess_charset(in, bytes.size());
}

int main() {
    struct Case { Charset cs; const char* what; std::vector<const char*> names; };
    const std::vector<Case> cases = {
        {Charset::Turkish, "Turkish", {"Yılmaz, Mustafa", "Şanal, Vahap", "İpatov", "Erdoğmuş, Yağız Kaan", "Gürel, Ediz", "Çağıl"}},
        {Charset::Cyrillic, "Russian", {"Карпов, Анатолий", "Каспаров", "ТАЛЬ", "Ёлкин"}},
        {Charset::Cyrillic, "Ukrainian", {"Іванчук, Василь", "Пономарьов", "Їжак"}},
        {Charset::Cyrillic, "Serbian in Cyrillic", {"Глигорић, Светозар", "Љубојевић"}},
        {Charset::Central, "Serbian and Croatian", {"Petrović", "Ljubojević", "Šarić", "Kovačević", "Đurić"}},
        {Charset::Central, "Polish", {"Duda, Jan-Krzysztof", "Wojtaszek, Radosław", "Świercz", "Dębski", "Żuk"}},
        {Charset::Central, "Czech", {"Navara, David", "Hráček, Zbyněk", "Štohl", "Šimáček", "Dvořák"}},
        {Charset::Central, "Hungarian", {"Rapport, Richárd", "Szőke", "Győző", "Erdős, Viktor", "Fűzi"}},
        {Charset::Central, "Romanian", {"Vlăduţ", "Băeş", "Ştefan", "Mitică"}},
        {Charset::Western, "German", {"Hübner, Robert", "Größe", "Unzicker, Wolfgang", "Schäfer"}},
        {Charset::Western, "French", {"Fressinet", "Hélène", "Bérénice", "François", "Mégaranto", "Lève"}},
        {Charset::Western, "Spanish", {"Vallejo Pons", "Muñoz", "Peña", "Andrés"}},
        {Charset::Western, "Portuguese", {"Guimarães", "Simões", "João", "Conceição"}},
        {Charset::Western, "Scandinavian", {"Sørensen", "Åkesson, Ralf", "Næss", "Östersund", "Mæhlum"}},
        {Charset::Western, "Icelandic", {"Guðmundsson", "Hjörvar Steinn Grétarsson", "Þröstur Þórhallsson", "Björnsson"}},
        {Charset::Western, "Italian", {"Caruana", "Nicolò", "Città", "Noè"}},
    };
    for (const Case& c : cases) {
        std::string all;
        for (const char* n : c.names) {
            const std::string b = encode(n, c.cs);
            CHECK(to_utf8(b, c.cs) == n, std::string(c.what) + ": " + n + " reads as " + to_utf8(b, c.cs));
            all += "[White \"" + b + "\"]\n";
        }
        CHECK(guess(all) == c.cs, std::string(c.what) + " was taken for " + charset_name(guess(all)));
        // the same names in a large file with plain games around them
        std::string big;
        for (int i = 0; i < 60; ++i) { big += all; for (int k = 0; k < 3000; ++k) big += "[White \"Carlsen, Magnus\"]\n1. e4 e5 2. Nf3 Nc6 *\n"; }
        CHECK(guess(big) == c.cs, std::string(c.what) + " in " + std::to_string(big.size() >> 20) + " MB was taken for " + charset_name(guess(big)));
    }
    // one name is enough where its letters tell
    for (const char* n : {"Yılmaz", "Barış", "Şahin", "Doğan"}) CHECK(guess(encode(n, Charset::Turkish)) == Charset::Turkish, std::string(n) + " alone");
    for (const char* n : {"Petrović", "Kovač", "Wołek", "Dvořák", "Őze"}) CHECK(guess(encode(n, Charset::Central)) == Charset::Central, std::string(n) + " alone");
    for (const char* n : {"Müller", "García", "Nuñez", "Magalhães", "Sørensen", "Sigurður", "André", "Ångström"}) CHECK(guess(encode(n, Charset::Western)) == Charset::Western, std::string(n) + " alone");

    // quotation marks and dashes of Windows, which Latin-1 has no letters for, tell nothing about the language
    const std::string marks = encode("{„better” – White’s move… 100 €}", Charset::Western);
    CHECK(guess(marks) == Charset::Western && to_utf8(marks, Charset::Western) == "{„better” – White’s move… 100 €}", "Windows punctuation");
    // UTF-8 is never converted, also beside text that is not
    CHECK(to_utf8("Yılmaz, Карпов", Charset::Western) == "Yılmaz, Карпов", "UTF-8 stays");
    CHECK(guess(std::string("[White \"Карпов\"]\n[White \"Карпов\"]\n[Black \"") + encode("Yılmaz", Charset::Turkish) + "\"]\n") == Charset::Turkish, "UTF-8 lines do not count");
    CHECK(guess("") == Charset::Western && guess("[White \"Carlsen\"]\n") == Charset::Western, "nothing to go by");
    CHECK(!valid_utf8("\xC0\x80") && !valid_utf8("a\xE2\x82") && valid_utf8("\xE2\x82\xAC"), "UTF-8 check");

    std::cout << "charset: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

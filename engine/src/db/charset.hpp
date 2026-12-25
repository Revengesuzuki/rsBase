// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE

// Text from files that do not say how it is encoded. PGN files and ChessBase databases hold UTF-8 or one of the
// Windows code pages, with nothing in the file to tell which. A piece of text that is valid UTF-8 is taken as such;
// for the rest the code page is found from the words of the file, by the letters that each language writes.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>

namespace rs {

enum class Charset : uint8_t { Western, Central, Cyrillic, Turkish };   // Windows-1252, 1250, 1251, 1254

bool valid_utf8(std::string_view s);
void put_utf8(std::string& out, uint32_t code_point);
std::string to_utf8(std::string_view s, Charset cs);
const char* charset_name(Charset cs);   // "windows-1252" ...

class CharsetGuess {
public:
    // A piece of the file. A word that is cut at an edge may count wrongly, so cut between lines.
    void add(std::string_view text);
    Charset best() const;

private:
    static constexpr size_t LANGUAGES = 19;
    void word(std::string_view w);
    std::array<uint32_t, LANGUAGES> by_language_{};   // words that the language can write
    std::array<uint32_t, 4> by_charset_{};            // words that a language of the code page can write
};

// The code page of a file: reads all of a small file and evenly spaced pieces of a large one
Charset guess_charset(std::istream& in, uint64_t size);

}  // namespace rs

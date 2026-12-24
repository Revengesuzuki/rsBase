// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Finds the names in a database that are the same player written in different ways.
//
// A variant is one of:
//   - the same words after folding. Case, accents (Latin-1 and Latin Extended-A), dots, hyphens, apostrophes, title
//     words (GM, IM, ...) and a part in brackets are ignored, and the order of the words does not matter ("Carlsen,
//     Magnus", "Magnus Carlsen", "CARLSEN Magnus", "Carlsen, Magnus (NOR)").
//   - a shorter form of a fuller name: initials or fewer given names ("Carlsen, M", "Carlsen M.", "Carlsen, Magnus"
//     next to "Carlsen, Magnus Oen"), when exactly one fuller spelling fits and the years overlap. "Ivanov, A" next
//     to "Ivanov, Alexander" and "Ivanov, Andrei" is left alone. A bare surname such as "Carlsen" is never joined,
//     because it may be an online account.
//   - a typing error in the surname: one letter changed, added or dropped, or two letters swapped. The surname must
//     have at least six letters, the given names must match, the years must overlap, and the rarer spelling may have
//     at most a quarter of the games (or two games). A final "a" alone is never treated as an error, because Ivanov
//     and Ivanova are two players.
// Names with digits (engines, "Player 1") are grouped only with names that have the same words.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rs::db {

struct NameStat {
    std::string name;      // as written in the games (UTF-8)
    uint32_t games = 0;
    int first = 0, last = 0;   // years of the first and last game (0 = unknown)
};

struct NameGroup {
    std::vector<uint32_t> members;   // indices into the input, the suggested spelling first
    uint8_t kind = 0;                // why the members were joined: NAME_SAME | NAME_SHORT | NAME_TYPO bits
};

enum : uint8_t { NAME_SAME = 1, NAME_SHORT = 2, NAME_TYPO = 4 };

// Returns the groups with two or more spellings, most games first.
std::vector<NameGroup> group_name_variants(const std::vector<NameStat>& names);

// The folded words of a name, exposed for the tests: lower-case ASCII where a mapping exists, one entry per word,
// with the surname first when the name has a comma
std::vector<std::string> name_words(std::string_view name, bool* had_comma = nullptr);

}  // namespace rs::db

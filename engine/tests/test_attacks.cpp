// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The tables behind the moves of rook and bishop: for every square and every arrangement of the pieces that can stand
// in the way, the table must give the same squares as walking along the lines one step at a time. A collision between
// two magic numbers shows up here.
#include "../src/core/bitboard.hpp"

#include <cstdio>
#include <cstdint>

using namespace rs;

static Bitboard walk(Square s, Bitboard occupied, bool rook) {
    static constexpr int DIR[2][4][2] = {{{1, 1}, {1, -1}, {-1, 1}, {-1, -1}}, {{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    Bitboard out = 0;
    for (const auto& d : DIR[rook]) {
        int f = file_of(s) + d[0], r = rank_of(s) + d[1];
        for (; f >= 0 && f < 8 && r >= 0 && r < 8; f += d[0], r += d[1]) {
            const Bitboard b = Bitboards::square_bb(make_square(File(f), Rank(r)));
            out |= b;
            if (occupied & b) break;
        }
    }
    return out;
}

int main() {
    Bitboards::init();
    long checked = 0, wrong = 0;
    uint64_t noise = 0x9E3779B97F4A7C15ULL;
    for (int i = 0; i < 64; ++i) {
        const Square s = Square(i);
        for (const bool rook : {false, true}) {
            const Bitboard lines = walk(s, 0, rook);
            Bitboard blockers = 0;
            do {
                // pieces off the lines must change nothing
                noise ^= noise << 13; noise ^= noise >> 7; noise ^= noise << 17;
                const Bitboard occupied = blockers | (noise & ~lines);
                const Bitboard got = rook ? Bitboards::rook_attacks_bb(s, occupied) : Bitboards::bishop_attacks_bb(s, occupied);
                ++checked;
                if (got != walk(s, occupied, rook) && ++wrong <= 5)
                    std::printf("FAIL %s on square %d, blockers %016llx\n", rook ? "rook" : "bishop", i, static_cast<unsigned long long>(blockers));
                blockers = (blockers - lines) & lines;
            } while (blockers);
        }
    }
    std::printf("Attack tests: %ld arrangements, %ld wrong.\n", checked, wrong);
    return wrong ? 1 : 0;
}

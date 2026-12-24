// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "kpk.hpp"

#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <vector>

namespace rs::KPK {

namespace {

// Squares are 0..63 with a1 = 0: file = s & 7, rank = s >> 3. White has the pawn, on files a-d and ranks 2-7.
enum Result : uint8_t { INVALID = 0, UNKNOWN = 1, DRAW = 2, WIN = 4 };
constexpr int SIZE = 2 * 64 * 64 * 24;

std::vector<uint8_t> g_table;
std::once_flag g_once;

int file(int s) { return s & 7; }
int rank(int s) { return s >> 3; }
int dist(int a, int b) { return std::max(std::abs(file(a) - file(b)), std::abs(rank(a) - rank(b))); }
bool pawn_hits(int p, int s) { return rank(s) == rank(p) + 1 && std::abs(file(s) - file(p)) == 1; }

// stm 0 = White (the side with the pawn) to move, 1 = Black
int index(int stm, int wk, int bk, int p) { return stm + 2 * (wk + 64 * (bk + 64 * ((rank(p) - 1) * 4 + file(p)))); }

uint8_t initial(int stm, int wk, int bk, int p) {
    if (wk == bk || wk == p || bk == p || dist(wk, bk) <= 1) return INVALID;
    if (stm == 0 && pawn_hits(p, bk)) return INVALID;   // Black is in check although it is White's move
    if (stm == 0 && rank(p) == 6) {
        // the pawn promotes and the new queen cannot be taken
        const int q = p + 8;
        if (wk != q && bk != q && (dist(bk, q) > 1 || dist(wk, q) <= 1)) return WIN;
    }
    if (stm == 1) {
        bool any = false;
        for (int d = 0; d < 64 && !any; ++d)
            if (dist(bk, d) == 1 && dist(wk, d) > 1 && !pawn_hits(p, d)) any = true;
        if (!any) return DRAW;                          // stalemate; a king and an unpromoted pawn cannot force mate here
        if (dist(bk, p) == 1 && dist(wk, p) > 1) return DRAW;     // the pawn is lost
    }
    return UNKNOWN;
}

uint8_t classify(int stm, int wk, int bk, int p) {
    uint8_t r = INVALID;
    if (stm == 0) {
        for (int d = 0; d < 64; ++d)
            if (dist(wk, d) == 1 && d != p && dist(d, bk) > 1) r |= g_table[index(1, d, bk, p)];
        const int one = p + 8;
        if (rank(p) < 6 && one != wk && one != bk) {
            r |= g_table[index(1, wk, bk, one)];
            const int two = p + 16;
            if (rank(p) == 1 && two != wk && two != bk) r |= g_table[index(1, wk, bk, two)];
        }
        return (r & WIN) ? WIN : (r & UNKNOWN) ? UNKNOWN : DRAW;
    }
    for (int d = 0; d < 64; ++d)
        if (dist(bk, d) == 1 && d != p && dist(d, wk) > 1 && !pawn_hits(p, d)) r |= g_table[index(0, wk, d, p)];
    return (r & DRAW) ? DRAW : (r & UNKNOWN) ? UNKNOWN : WIN;
}

void build() {
    g_table.assign(SIZE, INVALID);
    std::vector<int> todo;
    for (int pr = 1; pr <= 6; ++pr)
        for (int pf = 0; pf < 4; ++pf)
            for (int wk = 0; wk < 64; ++wk)
                for (int bk = 0; bk < 64; ++bk)
                    for (int stm = 0; stm < 2; ++stm) {
                        const int p = pr * 8 + pf;
                        const int i = index(stm, wk, bk, p);
                        g_table[i] = initial(stm, wk, bk, p);
                        if (g_table[i] == UNKNOWN) todo.push_back(i);
                    }
    // repeat until nothing changes; whatever is still unknown is a draw
    for (bool changed = true; changed; ) {
        changed = false;
        std::vector<int> next;
        next.reserve(todo.size());
        for (int i : todo) {
            const int stm = i & 1, wk = (i >> 1) & 63, bk = (i >> 7) & 63, pi = i >> 13;
            const int p = (pi / 4 + 1) * 8 + pi % 4;
            const uint8_t r = classify(stm, wk, bk, p);
            if (r != UNKNOWN) { g_table[i] = r; changed = true; }
            else next.push_back(i);
        }
        todo.swap(next);
    }
    for (int i : todo) g_table[i] = DRAW;
}

} // namespace

bool probe(const Position& pos, bool& strong_wins) {
    using namespace Bitboards;
    if (popcount(pos.pieces()) != 3 || popcount(pos.pieces(PAWN)) != 1) return false;
    const Square ps = lsb(pos.pieces(PAWN));
    const Color strong = color_of(pos.piece_on(ps));
    std::call_once(g_once, build);
    // mirror the board so that the side with the pawn is White and the pawn stands on files a-d
    auto norm = [&](Square s) {
        int x = int(s);
        if (strong == BLACK) x ^= 56;
        if (file_of(ps) > FILE_D) x ^= 7;
        return x;
    };
    const int wk = norm(pos.king_square(strong)), bk = norm(pos.king_square(~strong)), p = norm(ps);
    const int stm = pos.side_to_move() == strong ? 0 : 1;
    const uint8_t r = g_table[index(stm, wk, bk, p)];
    strong_wins = r == WIN;
    return r != INVALID;
}

} // namespace rs::KPK

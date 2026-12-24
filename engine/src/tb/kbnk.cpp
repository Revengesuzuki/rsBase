// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "kbnk.hpp"
#include "../core/bitboard.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace rs::KBNK {

namespace {

using namespace Bitboards;

// The index is made of strong king, weak king, bishop (one of 32 dark squares) and knight. The strong side is White.
constexpr int N_POS = 64 * 64 * 32 * 64;
constexpr uint8_t UNKNOWN = 255;   // in the final tables: no forced mate
constexpr uint8_t ESCAPE  = 255;   // in the move counters: the weak king can take a piece or has no move

std::vector<uint8_t> wtm_;         // strong side to move: plies to mate (odd)
std::vector<uint8_t> btm_;         // weak side to move: plies to mate (even)
std::once_flag built_once_;
std::atomic<bool> ready_{false};

// The thread of prepare(). It is joined when the program ends, before the tables above are freed.
struct Background {
    std::once_flag started;
    std::thread thread;
    ~Background() { if (thread.joinable()) thread.join(); }
} background_;

inline bool is_dark(int s) { return ((s & 7) + (s >> 3)) % 2 == 0; }
inline int dark_index(int s) { return (s >> 3) * 4 + (s & 7) / 2; }
inline int dark_square(int i) { const int r = i / 4; return r * 8 + 2 * (i % 4) + (r & 1); }

inline uint32_t index(int sk, int wk, int b, int n) {
    return ((uint32_t(sk) * 64 + uint32_t(wk)) * 32 + uint32_t(dark_index(b))) * 64 + uint32_t(n);
}
inline void decode(uint32_t i, int& sk, int& wk, int& b, int& n) {
    n = int(i % 64); i /= 64;
    b = dark_square(int(i % 32)); i /= 32;
    wk = int(i % 64); sk = int(i / 64);
}

inline Bitboard bb(int s) { return square_bb(Square(s)); }

// Does the strong side attack square t? occ is the occupancy for the bishop's lines.
inline bool attacked(int t, int sk, int b, int n, Bitboard occ) {
    return (king_attacks_bb(Square(sk)) & bb(t)) || (knight_attacks_bb(Square(n)) & bb(t))
        || (bishop_attacks_bb(Square(b), occ) & bb(t));
}

void build() {
    wtm_.assign(N_POS, UNKNOWN);
    btm_.assign(N_POS, UNKNOWN);
    std::vector<uint8_t> moves_left(N_POS, ESCAPE);
    std::vector<uint32_t> frontier, next;

    // Weak side to move: count the king's moves. If it can capture or is stalemated, there is no forced mate.
    for (uint32_t i = 0; i < uint32_t(N_POS); ++i) {
        int sk, wk, b, n;
        decode(i, sk, wk, b, n);
        if (sk == wk || sk == b || sk == n || wk == b || wk == n || b == n) continue;
        if (king_attacks_bb(Square(sk)) & bb(wk)) continue;
        const Bitboard occ = bb(sk) | bb(wk) | bb(b) | bb(n);
        const Bitboard occ_no_wk = occ ^ bb(wk);
        int count = 0;
        bool escape = false;
        Bitboard to = king_attacks_bb(Square(wk)) & ~king_attacks_bb(Square(sk));
        while (to) {
            const int t = pop_lsb(to);
            if (t == n) {
                if (!(bishop_attacks_bb(Square(b), occ_no_wk) & bb(t))) escape = true;
            } else if (t == b) {
                if (!(knight_attacks_bb(Square(n)) & bb(t))) escape = true;
            } else if (!(knight_attacks_bb(Square(n)) & bb(t)) && !(bishop_attacks_bb(Square(b), occ_no_wk) & bb(t))) {
                count++;
            }
        }
        if (escape) continue;
        if (count > 0) { moves_left[i] = uint8_t(count); continue; }
        if (attacked(wk, sk, b, n, occ)) { btm_[i] = 0; frontier.push_back(i); }   // mate; otherwise it is stalemate
    }

    for (int d = 0; !frontier.empty(); d += 2) {
        // strong side to move, one move before a lost position: mate in d + 1
        next.clear();
        for (uint32_t i : frontier) {
            int sk, wk, b, n;
            decode(i, sk, wk, b, n);
            const Bitboard occ = bb(sk) | bb(wk) | bb(b) | bb(n);
            auto mark = [&](int sk2, int b2, int n2) {
                const Bitboard occ2 = bb(sk2) | bb(wk) | bb(b2) | bb(n2);
                if (attacked(wk, sk2, b2, n2, occ2)) return;   // the weak king would be in check with White to move
                const uint32_t j = index(sk2, wk, b2, n2);
                if (wtm_[j] == UNKNOWN) { wtm_[j] = uint8_t(d + 1); next.push_back(j); }
            };
            Bitboard from = king_attacks_bb(Square(sk)) & ~occ & ~king_attacks_bb(Square(wk));
            while (from) mark(pop_lsb(from), b, n);
            from = knight_attacks_bb(Square(n)) & ~occ;
            while (from) mark(sk, b, pop_lsb(from));
            from = bishop_attacks_bb(Square(b), occ) & ~occ;
            while (from) mark(sk, pop_lsb(from), n);
        }

        // weak side to move: lost in d + 2 once every king move leads to a won position
        frontier.clear();
        for (uint32_t i : next) {
            int sk, wk, b, n;
            decode(i, sk, wk, b, n);
            const Bitboard occ = bb(sk) | bb(wk) | bb(b) | bb(n);
            Bitboard from = king_attacks_bb(Square(wk)) & ~occ & ~king_attacks_bb(Square(sk));
            while (from) {
                const uint32_t j = index(sk, pop_lsb(from), b, n);
                if (moves_left[j] == ESCAPE || moves_left[j] == 0) continue;
                if (--moves_left[j] == 0) { btm_[j] = uint8_t(d + 2); frontier.push_back(j); }
            }
        }
    }
    ready_.store(true, std::memory_order_release);
}

} // namespace

bool is_kbnk(const Position& pos) {
    if (pos.piece_count() != 4) return false;
    for (Color c : {WHITE, BLACK})
        if (Bitboards::popcount(pos.pieces(c, BISHOP)) == 1 && Bitboards::popcount(pos.pieces(c, KNIGHT)) == 1)
            return true;
    return false;
}

void ensure_built() {
    std::call_once(built_once_, build);
}

void prepare(const Position& pos) {
    if (ready_.load(std::memory_order_acquire) || pos.piece_count() > 6) return;
    for (Color c : {WHITE, BLACK}) {
        if (Bitboards::popcount(pos.pieces(c, BISHOP)) != 1 || Bitboards::popcount(pos.pieces(c, KNIGHT)) != 1) continue;
        std::call_once(background_.started, [] { background_.thread = std::thread(ensure_built); });
        return;
    }
}

bool probe(const Position& pos, int& plies, bool& stm_wins) {
    if (!ready_.load(std::memory_order_acquire) || !is_kbnk(pos)) return false;
    const Color strong = pos.pieces(WHITE, BISHOP) ? WHITE : BLACK;
    int sk = pos.king_square(strong), wk = pos.king_square(~strong);
    int b = Bitboards::lsb(pos.pieces(strong, BISHOP)), n = Bitboards::lsb(pos.pieces(strong, KNIGHT));
    if (strong == BLACK) { sk ^= 56; wk ^= 56; b ^= 56; n ^= 56; }        // make the strong side White
    if (!is_dark(b))     { sk ^= 7;  wk ^= 7;  b ^= 7;  n ^= 7;  }        // put the bishop on the dark squares
    stm_wins = pos.side_to_move() == strong;
    const uint8_t v = (stm_wins ? wtm_ : btm_)[index(sk, wk, b, n)];
    plies = v == UNKNOWN ? -1 : int(v);
    return true;
}

} // namespace rs::KBNK

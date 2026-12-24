// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/des.hpp"

#include <cstring>

namespace rs::db {

namespace {

// The tables of the standard. Bits are numbered from 1, the highest bit of the input first.
const uint8_t IP[64] = {
    58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4, 62, 54, 46, 38, 30, 22, 14, 6, 64, 56, 48, 40, 32, 24, 16, 8,
    57, 49, 41, 33, 25, 17, 9,  1, 59, 51, 43, 35, 27, 19, 11, 3, 61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7};
const uint8_t P[32] = {16, 7, 20, 21, 29, 12, 28, 17, 1, 15, 23, 26, 5, 18, 31, 10, 2, 8, 24, 14, 32, 27, 3, 9, 19, 13, 30, 6, 22, 11, 4, 25};
const uint8_t PC1[56] = {
    57, 49, 41, 33, 25, 17, 9,  1,  58, 50, 42, 34, 26, 18, 10, 2,  59, 51, 43, 35, 27, 19, 11, 3,  60, 52, 44, 36,
    63, 55, 47, 39, 31, 23, 15, 7,  62, 54, 46, 38, 30, 22, 14, 6,  61, 53, 45, 37, 29, 21, 13, 5,  28, 20, 12, 4};
const uint8_t PC2[48] = {
    14, 17, 11, 24, 1,  5,  3,  28, 15, 6,  21, 10, 23, 19, 12, 4,  26, 8,  16, 7,  27, 20, 13, 2,
    41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32};
const uint8_t SHIFTS[16] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};
const uint8_t SBOX[8][64] = {
    {14, 4,  13, 1,  2,  15, 11, 8,  3,  10, 6,  12, 5,  9,  0,  7,  0,  15, 7,  4,  14, 2,  13, 1,  10, 6,  12, 11, 9,  5,  3,  8,
     4,  1,  14, 8,  13, 6,  2,  11, 15, 12, 9,  7,  3,  10, 5,  0,  15, 12, 8,  2,  4,  9,  1,  7,  5,  11, 3,  14, 10, 0,  6,  13},
    {15, 1,  8,  14, 6,  11, 3,  4,  9,  7,  2,  13, 12, 0,  5,  10, 3,  13, 4,  7,  15, 2,  8,  14, 12, 0,  1,  10, 6,  9,  11, 5,
     0,  14, 7,  11, 10, 4,  13, 1,  5,  8,  12, 6,  9,  3,  2,  15, 13, 8,  10, 1,  3,  15, 4,  2,  11, 6,  7,  12, 0,  5,  14, 9},
    {10, 0,  9,  14, 6,  3,  15, 5,  1,  13, 12, 7,  11, 4,  2,  8,  13, 7,  0,  9,  3,  4,  6,  10, 2,  8,  5,  14, 12, 11, 15, 1,
     13, 6,  4,  9,  8,  15, 3,  0,  11, 1,  2,  12, 5,  10, 14, 7,  1,  10, 13, 0,  6,  9,  8,  7,  4,  15, 14, 3,  11, 5,  2,  12},
    {7,  13, 14, 3,  0,  6,  9,  10, 1,  2,  8,  5,  11, 12, 4,  15, 13, 8,  11, 5,  6,  15, 0,  3,  4,  7,  2,  12, 1,  10, 14, 9,
     10, 6,  9,  0,  12, 11, 7,  13, 15, 1,  3,  14, 5,  2,  8,  4,  3,  15, 0,  6,  10, 1,  13, 8,  9,  4,  5,  11, 12, 7,  2,  14},
    {2,  12, 4,  1,  7,  10, 11, 6,  8,  5,  3,  15, 13, 0,  14, 9,  14, 11, 2,  12, 4,  7,  13, 1,  5,  0,  15, 10, 3,  9,  8,  6,
     4,  2,  1,  11, 10, 13, 7,  8,  15, 9,  12, 5,  6,  3,  0,  14, 11, 8,  12, 7,  1,  14, 2,  13, 6,  15, 0,  9,  10, 4,  5,  3},
    {12, 1,  10, 15, 9,  2,  6,  8,  0,  13, 3,  4,  14, 7,  5,  11, 10, 15, 4,  2,  7,  12, 9,  5,  6,  1,  13, 14, 0,  11, 3,  8,
     9,  14, 15, 5,  2,  8,  12, 3,  7,  0,  4,  10, 1,  13, 11, 6,  4,  3,  2,  12, 9,  5,  15, 10, 11, 14, 1,  7,  6,  0,  8,  13},
    {4,  11, 2,  14, 15, 0,  8,  13, 3,  12, 9,  7,  5,  10, 6,  1,  13, 0,  11, 7,  4,  9,  1,  10, 14, 3,  5,  12, 2,  15, 8,  6,
     1,  4,  11, 13, 12, 3,  7,  14, 10, 15, 6,  8,  0,  5,  9,  2,  6,  11, 13, 8,  1,  4,  10, 7,  9,  5,  0,  15, 14, 2,  3,  12},
    {13, 2,  8,  4,  6,  15, 11, 1,  10, 9,  3,  14, 5,  0,  12, 7,  1,  15, 13, 8,  10, 3,  7,  4,  12, 5,  6,  11, 0,  14, 9,  2,
     7,  11, 4,  1,  9,  12, 14, 2,  0,  6,  10, 13, 15, 3,  5,  8,  2,  1,  14, 7,  4,  10, 8,  13, 15, 12, 9,  0,  3,  5,  6,  11}};

// Worked out once from the tables above: the two permutations of a whole block, a byte at a time, and each S-box
// together with the permutation P that follows it.
struct Tables {
    uint64_t ip[8][256], fp[8][256];
    uint32_t sp[8][64];
    Tables() {
        uint8_t inverse[64];
        for (int i = 0; i < 64; ++i) inverse[IP[i] - 1] = uint8_t(i + 1);
        for (int byte = 0; byte < 8; ++byte)
            for (int v = 0; v < 256; ++v) {
                uint64_t a = 0, b = 0;
                for (int out = 0; out < 64; ++out) {
                    // output bit `out` takes input bit IP[out]; is that bit in this byte, and set?
                    auto set = [&](int in) { return (in - 1) / 8 == byte && ((v >> (7 - (in - 1) % 8)) & 1); };
                    if (set(IP[out])) a |= 1ull << (63 - out);
                    if (set(inverse[out])) b |= 1ull << (63 - out);
                }
                ip[byte][v] = a;
                fp[byte][v] = b;
            }
        for (int box = 0; box < 8; ++box)
            for (int x = 0; x < 64; ++x) {
                const int row = ((x & 0x20) >> 4) | (x & 1), col = (x >> 1) & 15;
                const uint32_t s = uint32_t(SBOX[box][row * 16 + col]) << (28 - 4 * box);
                uint32_t out = 0;
                for (int i = 0; i < 32; ++i) if (s & (1u << (32 - P[i]))) out |= 1u << (31 - i);
                sp[box][x] = out;
            }
    }
};

const Tables& tables() { static const Tables t; return t; }

} // namespace

Des::Des(const uint8_t key[8]) {
    // 56 of the key's 64 bits are used (the lowest bit of each byte is a parity bit nobody checks)
    uint32_t c = 0, d = 0;
    for (int i = 0; i < 28; ++i) {
        auto bit = [&](int in) { return uint32_t((key[(in - 1) / 8] >> (7 - (in - 1) % 8)) & 1); };
        c |= bit(PC1[i]) << (27 - i);
        d |= bit(PC1[28 + i]) << (27 - i);
    }
    for (int round = 0; round < 16; ++round) {
        for (int s = 0; s < SHIFTS[round]; ++s) {
            c = ((c << 1) | (c >> 27)) & 0x0FFFFFFF;
            d = ((d << 1) | (d >> 27)) & 0x0FFFFFFF;
        }
        const uint64_t cd = (uint64_t(c) << 28) | d;
        for (int chunk = 0; chunk < 8; ++chunk) {
            uint8_t k = 0;
            for (int i = 0; i < 6; ++i) k = uint8_t((k << 1) | ((cd >> (56 - PC2[chunk * 6 + i])) & 1));
            keys_[round][chunk] = k;
        }
    }
}

void Des::crypt(uint8_t block[8], bool backwards) const {
    const Tables& t = tables();
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= t.ip[i][block[i]];
    uint32_t l = uint32_t(v >> 32), r = uint32_t(v);
    for (int round = 0; round < 16; ++round) {
        const uint8_t* k = keys_[backwards ? 15 - round : round];
        // The expansion E reads the half block as eight windows of six bits, each starting four bits after the
        // one before and the first one bit before the start.
        const uint32_t w = (r >> 1) | (r << 31);
        uint32_t f = t.sp[7][(((w & 15) << 2) | (w >> 30)) ^ k[7]];
        for (int box = 0; box < 7; ++box) f |= t.sp[box][((w >> (26 - 4 * box)) & 63) ^ k[box]];
        const uint32_t next = l ^ f;
        l = r;
        r = next;
    }
    const uint64_t pre = (uint64_t(r) << 32) | l;
    uint64_t out = 0;
    for (int i = 0; i < 8; ++i) out |= t.fp[i][(pre >> (56 - 8 * i)) & 0xFF];
    for (int i = 0; i < 8; ++i) block[i] = uint8_t(out >> (56 - 8 * i));
}

bool cbz_key(const std::string& password, uint8_t key[8]) {
    // UTF-8 to Latin-1 when every character fits; otherwise the bytes as they are
    std::string bytes;
    bool latin = true;
    for (size_t i = 0; i < password.size() && latin; ) {
        const unsigned char c = static_cast<unsigned char>(password[i]);
        if (c < 0x80) { bytes += char(c); ++i; }
        else if ((c == 0xC2 || c == 0xC3) && i + 1 < password.size() && (static_cast<unsigned char>(password[i + 1]) & 0xC0) == 0x80) {
            bytes += char(((c & 3) << 6) | (static_cast<unsigned char>(password[i + 1]) & 0x3F));
            i += 2;
        } else latin = false;
    }
    if (!latin) bytes = password;
    if (bytes.empty()) return false;
    if (bytes.size() <= 8) {
        for (size_t i = 0; i < 8; ++i) key[i] = uint8_t(bytes[i % bytes.size()]);
        return true;
    }
    std::memset(key, 0, 8);
    for (size_t i = 0; i < bytes.size(); ++i) key[i % 8] = uint8_t((key[i % 8] << 1) ^ uint8_t(bytes[i]));
    return true;
}

bool cbv_header(const uint8_t p[8]) {
    return p[0] == 0x08 && p[1] == 0x00 && p[4] == 0xAD && p[5] == 0x00 && p[6] == 0x03 && p[7] == 0x00;
}

} // namespace rs::db

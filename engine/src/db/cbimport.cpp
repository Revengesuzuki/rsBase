// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// ChessBase database import. See cbimport.hpp for what it reads and where the layouts come from.
//
// The work is split in four: the two header-and-move readers (classic .cbh and the newer .2cbh), the .cbv unpacker,
// and the part they share, which is a move tree with notes on its moves and a PGN writer for it.
//
// Both readers replay every move on a Position. The files store moves in a way that needs the board to make sense
// of them, and a move that turns out to be illegal is the only sign that a record is damaged or in an encoding this
// reader does not know, so the replay is also the check.
#include "db/cbimport.hpp"
#include "db/des.hpp"
#include "db/safefile.hpp"

#include "core/movegen.hpp"
#include "core/pgn.hpp"
#include "core/position.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rs::db {
namespace {

namespace fs = std::filesystem;

fs::path upath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string u8(const fs::path& p) { const auto u = p.u8string(); return std::string(u.begin(), u.end()); }

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// The four tables ChessBase hides move bytes behind (one per encoding mode in use), and the Windows code pages
// its older databases store text in, upper half only.
constexpr uint8_t T0[256] = {
    0xa2, 0x95, 0x43, 0xf5, 0xc1, 0x3d, 0x4a, 0x6c, 0x53, 0x83, 0xcc, 0x7c, 0xff, 0xae, 0x68, 0xad,
    0xd1, 0x92, 0x8b, 0x8d, 0x35, 0x81, 0x5e, 0x74, 0x26, 0x8e, 0xab, 0xca, 0xfd, 0x9a, 0xf3, 0xa0,
    0xa5, 0x15, 0xfc, 0xb1, 0x1e, 0xed, 0x30, 0xea, 0x22, 0xeb, 0xa7, 0xcd, 0x4e, 0x6f, 0x2e, 0x24,
    0x32, 0x94, 0x41, 0x8c, 0x6e, 0x58, 0x82, 0x50, 0xbb, 0x02, 0x8a, 0xd8, 0xfa, 0x60, 0xde, 0x52,
    0xba, 0x46, 0xac, 0x29, 0x9d, 0xd7, 0xdf, 0x08, 0x21, 0x01, 0x66, 0xa3, 0xf1, 0x19, 0x27, 0xb5,
    0x91, 0xd5, 0x42, 0x0e, 0xb4, 0x4c, 0xd9, 0x18, 0x5f, 0xbc, 0x25, 0xa6, 0x96, 0x04, 0x56, 0x6a,
    0xaa, 0x33, 0x1c, 0x2b, 0x73, 0xf0, 0xdd, 0xa4, 0x37, 0xd3, 0xc5, 0x10, 0xbf, 0x5a, 0x23, 0x34,
    0x75, 0x5b, 0xb8, 0x55, 0xd2, 0x6b, 0x09, 0x3a, 0x57, 0x12, 0xb3, 0x77, 0x48, 0x85, 0x9b, 0x0f,
    0x9e, 0xc7, 0xc8, 0xa1, 0x7f, 0x7a, 0xc0, 0xbd, 0x31, 0x6d, 0xf6, 0x3e, 0xc3, 0x11, 0x71, 0xce,
    0x7d, 0xda, 0xa8, 0x54, 0x90, 0x97, 0x1f, 0x44, 0x40, 0x16, 0xc9, 0xe3, 0x2c, 0xcb, 0x84, 0xec,
    0x9f, 0x3f, 0x5c, 0xe6, 0x76, 0x0b, 0x3c, 0x20, 0xb7, 0x36, 0x00, 0xdc, 0xe7, 0xf9, 0x4f, 0xf7,
    0xaf, 0x06, 0x07, 0xe0, 0x1a, 0x0a, 0xa9, 0x4b, 0x0c, 0xd6, 0x63, 0x87, 0x89, 0x1d, 0x13, 0x1b,
    0xe4, 0x70, 0x05, 0x47, 0x67, 0x7b, 0x2f, 0xee, 0xe2, 0xe8, 0x98, 0x0d, 0xef, 0xcf, 0xc4, 0xf4,
    0xfb, 0xb0, 0x17, 0x99, 0x64, 0xf2, 0xd4, 0x2a, 0x03, 0x4d, 0x78, 0xc6, 0xfe, 0x65, 0x86, 0x88,
    0x79, 0x45, 0x3b, 0xe5, 0x49, 0x8f, 0x2d, 0xb9, 0xbe, 0x62, 0x93, 0x14, 0xe9, 0xd0, 0x38, 0x9c,
    0xb2, 0xc2, 0x59, 0x5d, 0xb6, 0x72, 0x51, 0xf8, 0x28, 0x7e, 0x61, 0x39, 0xe1, 0xdb, 0x69, 0x80,
};

constexpr uint8_t T4[256] = {
    0x58, 0xa3, 0xee, 0x72, 0x47, 0xb9, 0x1f, 0xa0, 0x26, 0xfd, 0xdc, 0x6d, 0xf1, 0xe3, 0xcb, 0xc5,
    0xe2, 0xd0, 0x29, 0xe7, 0x89, 0xe1, 0xae, 0x7b, 0x34, 0x41, 0x35, 0x4b, 0xa5, 0x7c, 0xf6, 0xe5,
    0xdb, 0x8c, 0x5f, 0x37, 0x05, 0xbb, 0x32, 0x54, 0x4c, 0xef, 0x5d, 0x2a, 0x7f, 0xd3, 0x81, 0x86,
    0xdf, 0x18, 0xc3, 0x44, 0x16, 0xf7, 0x85, 0x0f, 0x4d, 0x30, 0x79, 0x14, 0x45, 0xaa, 0xa2, 0x6c,
    0x15, 0x92, 0xa6, 0x62, 0x48, 0x19, 0xe9, 0x3c, 0x38, 0x94, 0x28, 0xa8, 0x66, 0x09, 0x03, 0x63,
    0x20, 0x7d, 0x36, 0xd7, 0x2e, 0x98, 0xec, 0xda, 0x01, 0x13, 0x24, 0x73, 0xcd, 0x9e, 0xcf, 0xd9,
    0xd5, 0x68, 0x8b, 0xd2, 0xab, 0x5b, 0x69, 0xb0, 0x27, 0xfc, 0x31, 0x1b, 0x53, 0x7e, 0x65, 0x76,
    0x55, 0x75, 0xaf, 0x0a, 0xcc, 0xc7, 0xc4, 0xb2, 0xb5, 0x22, 0xe8, 0xa7, 0xbe, 0xf5, 0x00, 0x5a,
    0x21, 0xd1, 0x74, 0x8e, 0xde, 0x9c, 0xe4, 0x42, 0x2b, 0xb1, 0x9b, 0x93, 0xc1, 0x78, 0x70, 0xd6,
    0xb6, 0xad, 0x4e, 0x6a, 0x64, 0x7a, 0x57, 0x49, 0x11, 0x9d, 0x12, 0xc0, 0x3a, 0x2f, 0xe6, 0x84,
    0xc6, 0x07, 0xce, 0x08, 0x82, 0x04, 0x90, 0xb8, 0x87, 0xca, 0x6e, 0x1e, 0x40, 0x1a, 0x50, 0xb4,
    0x10, 0xbc, 0x43, 0x8a, 0x71, 0x0b, 0x8d, 0x5c, 0x3b, 0x3f, 0x88, 0xba, 0xf4, 0xf3, 0x61, 0x1d,
    0xf9, 0xfe, 0x25, 0x51, 0x0d, 0xeb, 0xc8, 0x59, 0x17, 0x46, 0xa4, 0xf2, 0x56, 0xb7, 0x02, 0x2d,
    0x33, 0x9f, 0xd8, 0x83, 0xfb, 0xbf, 0xea, 0xed, 0xac, 0x60, 0x67, 0x39, 0xdd, 0x96, 0x6b, 0xa9,
    0xc2, 0x77, 0x0c, 0x0e, 0x91, 0xfa, 0x99, 0x9a, 0xe0, 0xa1, 0xf0, 0x5e, 0xc9, 0x06, 0x4f, 0xbd,
    0x52, 0x80, 0xd4, 0xf8, 0x97, 0x23, 0x3e, 0x1c, 0x2c, 0x95, 0x4a, 0x8f, 0x3d, 0x6f, 0xff, 0xb3,
};

constexpr uint8_t T5[256] = {
    0xe0, 0x1b, 0x97, 0x86, 0xa2, 0x48, 0xf0, 0x23, 0x01, 0x37, 0xfa, 0xeb, 0x50, 0x76, 0x5d, 0xcd,
    0x80, 0x1a, 0x31, 0x5c, 0xff, 0xbc, 0x78, 0xda, 0xe5, 0xa3, 0x75, 0xb3, 0x71, 0xe1, 0xa1, 0x0e,
    0x56, 0x41, 0x3f, 0xe3, 0x0d, 0xc4, 0x25, 0xe6, 0x88, 0x89, 0x70, 0xdc, 0x99, 0xa6, 0x0b, 0x9a,
    0x14, 0x2c, 0x57, 0x9e, 0x69, 0x7a, 0xdf, 0x55, 0xad, 0x73, 0x7c, 0xc5, 0x03, 0x72, 0xf5, 0x45,
    0x62, 0x8e, 0xaf, 0x5f, 0xcc, 0xc0, 0x5e, 0xf3, 0x18, 0x13, 0xb5, 0x38, 0x09, 0x28, 0x3c, 0xbd,
    0x10, 0x8b, 0xe9, 0xdd, 0x8c, 0x94, 0x08, 0x81, 0xa7, 0xfe, 0x24, 0x79, 0x44, 0x2b, 0xc1, 0x36,
    0x32, 0x7f, 0x67, 0xe4, 0xfd, 0x49, 0x4b, 0x21, 0xa9, 0x5b, 0x77, 0x1f, 0x1c, 0xf6, 0x40, 0x65,
    0x3d, 0xf9, 0x5a, 0xf8, 0x47, 0x26, 0x53, 0xd4, 0x20, 0xd2, 0xd8, 0x4f, 0x27, 0xae, 0xfb, 0xb6,
    0x9b, 0x74, 0xb8, 0x42, 0xfc, 0x16, 0x6f, 0xd7, 0x9f, 0xb9, 0x7b, 0x60, 0xde, 0xc2, 0x46, 0x06,
    0x9c, 0xd3, 0x2a, 0xc7, 0x05, 0x85, 0x3e, 0xb1, 0x00, 0x15, 0xd1, 0x96, 0xce, 0x90, 0x95, 0x11,
    0x33, 0x8f, 0xc6, 0x82, 0x84, 0xb7, 0x39, 0xa0, 0xe8, 0x34, 0x1e, 0x7d, 0xa8, 0xd0, 0xea, 0xe2,
    0xef, 0x4c, 0xc3, 0x58, 0x4e, 0x02, 0x1d, 0xb2, 0x7e, 0x98, 0x2d, 0x07, 0xd5, 0xca, 0x68, 0xcb,
    0x30, 0xb4, 0xac, 0x83, 0x63, 0xec, 0x87, 0xee, 0x2e, 0xbe, 0xcf, 0x6d, 0x4d, 0x8a, 0xd6, 0x04,
    0xb0, 0x35, 0xc8, 0xc9, 0x12, 0x17, 0x61, 0x8d, 0x64, 0x0f, 0xa5, 0x54, 0x29, 0x3a, 0x4a, 0x6b,
    0xbb, 0x2f, 0xd9, 0x3b, 0x93, 0x6a, 0xaa, 0xa4, 0x22, 0xf4, 0x19, 0x43, 0x6e, 0xf1, 0xf7, 0xdb,
    0x92, 0xed, 0x66, 0x59, 0x0a, 0xbf, 0x6c, 0x51, 0x91, 0x52, 0xf2, 0x0c, 0x9d, 0xab, 0xba, 0xe7,
};

constexpr uint8_t T10[256] = {
    0x38, 0x50, 0x64, 0xcc, 0x9f, 0x56, 0x6f, 0x73, 0x4d, 0x41, 0x66, 0xa2, 0xc6, 0xb9, 0x96, 0x47,
    0xee, 0xcf, 0xb1, 0x6d, 0x48, 0x4f, 0x44, 0x20, 0x15, 0xbe, 0x82, 0x09, 0x34, 0x99, 0xeb, 0x1a,
    0x33, 0x7c, 0xab, 0x59, 0x00, 0x22, 0x24, 0xb0, 0xb4, 0xfa, 0x85, 0xdd, 0x57, 0xf3, 0xd9, 0xd2,
    0x8a, 0x8d, 0x70, 0xb5, 0x6e, 0x43, 0xa7, 0x0b, 0x27, 0x08, 0xea, 0xb3, 0x94, 0x1c, 0x63, 0x1b,
    0x2b, 0xc5, 0x0c, 0xd4, 0x3f, 0x37, 0xe8, 0xde, 0xa6, 0x23, 0xef, 0x06, 0xfd, 0x3e, 0xc1, 0x40,
    0x32, 0xdf, 0x2d, 0xc8, 0xd0, 0x0f, 0xf1, 0xe2, 0x7a, 0x95, 0xec, 0x3c, 0xca, 0x49, 0x11, 0xe0,
    0x25, 0xd8, 0x30, 0xfe, 0x2e, 0xba, 0xdc, 0xaa, 0x53, 0x4c, 0xd1, 0x5e, 0x67, 0x8b, 0x0d, 0x9e,
    0xa9, 0xbf, 0x05, 0x78, 0x35, 0xc4, 0xb6, 0xa4, 0x4b, 0xd6, 0x04, 0x52, 0xa8, 0x76, 0x2c, 0xbd,
    0xae, 0x39, 0xb2, 0xe3, 0x03, 0x81, 0x17, 0x9a, 0x3d, 0x68, 0xc0, 0x65, 0x92, 0xc9, 0xf7, 0x77,
    0x16, 0xff, 0xf5, 0xe1, 0x1e, 0x36, 0xbb, 0x86, 0x8e, 0xf9, 0x9d, 0xd5, 0x6b, 0xf4, 0x74, 0x80,
    0x2f, 0x7b, 0x14, 0x97, 0x29, 0xe5, 0x4a, 0x02, 0x93, 0x5c, 0xcb, 0xa1, 0x58, 0x79, 0xf8, 0x5f,
    0x26, 0x28, 0x8f, 0x7e, 0xa5, 0xed, 0xd3, 0x89, 0xc7, 0x88, 0x9b, 0x54, 0x87, 0x60, 0xda, 0xf0,
    0x45, 0x3a, 0xc2, 0x84, 0x90, 0x21, 0xf6, 0xf2, 0x5a, 0x2a, 0x55, 0x18, 0x61, 0x01, 0xfb, 0xe6,
    0x8c, 0x6a, 0x12, 0xb8, 0x62, 0x83, 0x98, 0x10, 0x71, 0x5b, 0xe4, 0xad, 0xdb, 0x42, 0x0a, 0xcd,
    0x46, 0xd7, 0x72, 0x07, 0xce, 0x19, 0xb7, 0x3b, 0x31, 0x9c, 0x51, 0xc3, 0x69, 0xa3, 0x91, 0xe9,
    0x0e, 0x1f, 0xfc, 0x75, 0x6c, 0x1d, 0x7d, 0xe7, 0xaf, 0x5d, 0xa0, 0xbc, 0x13, 0x7f, 0xac, 0x4e,
};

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

// ---------------------------------------------------------------------------------------------------------------
// Files and bytes
// ---------------------------------------------------------------------------------------------------------------

// A file read at arbitrary offsets. The move and annotation files of a large database run to gigabytes, so they are
// never loaded whole. Small reads are served from a window on the file. Games mostly lie in the order of their numbers,
// so a read shortly after the window moves it on by a large piece; a jump anywhere else loads only a small one.
class DiskFile {
public:
    bool open(const fs::path& p) {
        std::error_code ec;
        size_ = fs::file_size(p, ec);
        if (ec) return false;
        in_.rdbuf()->pubsetbuf(nullptr, 0);   // the window is the buffer
        in_.open(p, std::ios::binary);
        return bool(in_);
    }
    bool is_open() const { return in_.is_open(); }
    uint64_t size() const { return size_; }
    bool read(uint64_t off, size_t n, uint8_t* dst) {
        if (off > size_ || n > size_ - off) return false;
        if (n > AHEAD / 2) return load(off, n, dst);
        if (off < at_ || off + n > at_ + window_.size()) {
            const bool onward = off >= at_ && off <= at_ + window_.size() + AHEAD;
            const size_t want = size_t(std::min<uint64_t>(std::max(n, onward ? AHEAD : JUMP), size_ - off));
            window_.resize(want);
            at_ = off;
            if (!load(off, want, window_.data())) { window_.clear(); return false; }
        }
        std::memcpy(dst, window_.data() + (off - at_), n);
        return true;
    }
    bool read(uint64_t off, size_t n, std::vector<uint8_t>& v) {
        if (off > size_ || n > size_ - off) return false;
        v.resize(n);
        return n == 0 || read(off, n, v.data());
    }
    bool all(std::vector<uint8_t>& v, uint64_t cap) { return size_ <= cap && read(0, size_t(size_), v); }

private:
    static constexpr size_t AHEAD = size_t(256) << 10, JUMP = size_t(4) << 10;
    bool load(uint64_t off, size_t n, uint8_t* dst) {
        in_.clear();
        in_.seekg(std::streamoff(off));
        in_.read(reinterpret_cast<char*>(dst), std::streamsize(n));
        return size_t(in_.gcount()) == n;
    }
    std::ifstream in_;
    uint64_t size_ = 0;
    std::vector<uint8_t> window_;
    uint64_t at_ = 0;   // where the window starts in the file
};

inline uint64_t be(const uint8_t* p, int n) { uint64_t v = 0; for (int i = 0; i < n; ++i) v = (v << 8) | p[i]; return v; }
inline uint64_t le(const uint8_t* p, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; --i) v = (v << 8) | p[i]; return v; }
inline int32_t le32s(const uint8_t* p) { return int32_t(uint32_t(le(p, 4))); }
inline int16_t le16s(const uint8_t* p) { return int16_t(uint16_t(le(p, 2))); }
inline int64_t le64s(const uint8_t* p) { return int64_t(le(p, 8)); }

// The files that make up one database share a name and differ in the extension. On a case-sensitive file system a
// database copied from Windows may have them in any mix of cases, so the folder is listed once and matched by hand.
std::map<std::string, fs::path> siblings(const fs::path& main) {
    std::map<std::string, fs::path> out;
    const std::string stem = lower(u8(main.stem()));
    std::error_code ec;
    fs::path dir = main.parent_path();
    if (dir.empty()) dir = ".";
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        if (lower(u8(p.stem())) != stem) continue;
        const std::string ext = lower(u8(p.extension()));
        if (!ext.empty() && !out.count(ext)) out[ext] = p;
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------------------------------------------

enum class Cp { W1252, W1251, W1250 };

bool valid_utf8(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n;) {
        const uint8_t c = p[i];
        if (c < 0x80) { ++i; continue; }
        const size_t extra = (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 0;
        if (extra == 0 || c < 0xC2 || extra > n - i - 1) return false;
        for (size_t k = 1; k <= extra; ++k) if ((p[i + k] & 0xC0) != 0x80) return false;
        i += extra + 1;
    }
    return true;
}

void put_utf8(std::string& s, uint32_t c) {
    if (c < 0x80) s += char(c);
    else if (c < 0x800) { s += char(0xC0 | (c >> 6)); s += char(0x80 | (c & 0x3F)); }
    else { s += char(0xE0 | (c >> 12)); s += char(0x80 | ((c >> 6) & 0x3F)); s += char(0x80 | (c & 0x3F)); }
}

// Text is UTF-8 in newer databases and a Windows code page in older ones, and nothing in the file says which. A
// string that is valid UTF-8 is taken as such: a code-page string with accented letters almost never happens to be.
std::string to_utf8(const uint8_t* p, size_t n, Cp cp) {
    while (n > 0 && p[n - 1] == 0) --n;
    if (valid_utf8(p, n)) return std::string(reinterpret_cast<const char*>(p), n);
    const uint16_t* t = cp == Cp::W1251 ? CP1251 : cp == Cp::W1250 ? CP1250 : CP1252;
    std::string out;
    out.reserve(n + n / 4);
    for (size_t i = 0; i < n; ++i) {
        if (p[i] < 0x80) out += char(p[i]);
        else put_utf8(out, t[p[i] - 0x80]);
    }
    return out;
}

// A fixed-width field: the text ends at the first zero byte, or fills the field.
std::string field(const uint8_t* p, size_t width, Cp cp) {
    size_t n = 0;
    while (n < width && p[n] != 0) ++n;
    return to_utf8(p, n, cp);
}

std::string trim(std::string s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string player_name(const std::string& last, const std::string& first) {
    const std::string l = trim(last), f = trim(first);
    return f.empty() ? l : l.empty() ? f : l + ", " + f;
}

// A PGN tag value: one line, with backslash and quote escaped.
std::string tag_value(const std::string& in) {
    std::string out;
    for (char ch : trim(in)) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20) { out += ' '; continue; }
        if (ch == '\\' || ch == '"') out += '\\';
        out += ch;
    }
    return out;
}

// A PGN comment cannot hold a closing brace, and line breaks inside one only confuse readers.
std::string comment_text(const std::string& in) {
    std::string out;
    bool space = false;
    for (char ch : in) {
        const unsigned char c = static_cast<unsigned char>(ch);
        char o = ch;
        if (c < 0x20) o = ' ';
        else if (ch == '{') o = '(';
        else if (ch == '}') o = ')';
        if (o == ' ') { space = !out.empty(); continue; }
        if (space) { out += ' '; space = false; }
        out += o;
    }
    return out;
}

// ChessBase packs a date into one integer: day in bits 0-4, month in 5-8, year in 9-20. A part that is zero is unknown.
std::string pgn_date(uint32_t v) {
    const unsigned d = v & 31, m = (v >> 5) & 15, y = (v >> 9) & 4095;
    if (y == 0 && m == 0 && d == 0) return "";
    char buf[16];
    std::string s;
    if (y) { std::snprintf(buf, sizeof buf, "%04u", y); s = buf; } else s = "????";
    if (m && m <= 12) { std::snprintf(buf, sizeof buf, ".%02u", m); s += buf; } else s += ".??";
    if (d) { std::snprintf(buf, sizeof buf, ".%02u", d); s += buf; } else s += ".??";
    return s;
}

std::string eco_code(unsigned v) {
    if (v == 0 || v >= 64576) return "";
    const unsigned e = v / 128;
    if (e < 1 || e > 500) return "";
    char buf[8];
    std::snprintf(buf, sizeof buf, "%c%02u", char('A' + (e - 1) / 100), (e - 1) % 100);
    return buf;
}

const char* result_text(unsigned r) {
    switch (r) {
        case 0: case 4: return "0-1";
        case 1: case 5: return "1/2-1/2";
        case 2: case 6: return "1-0";
        default: return "*";   // 3 is an unfinished line; 7, lost by both, has no PGN result
    }
}

// ChessBase has sixteen medals and rsBase eleven. Three have no counterpart; the two kinds of blunder share one.
const char* const MEDAL_OF_BIT[16] = {
    "best", nullptr /* decided the tournament */, "opening" /* model game */, "novelty", "strategy" /* pawn structure */,
    "strategy", "tactics", "attack", "defence", "sacrifice", nullptr /* material */, nullptr /* piece play */,
    "endgame", "blunder", "blunder", "user"};

std::string event_type(unsigned b) {
    static const char* const kind[] = {"", "game", "match", "tourn", "swiss", "team", "k.o.", "simul", "schev"};
    const unsigned k = b & 31;
    std::string s = k < 9 ? kind[k] : "";
    const char* speed = (b & 0x20) ? "blitz" : (b & 0x40) ? "rapid" : (b & 0x80) ? "corr" : "";
    if (*speed) s += (s.empty() ? "" : " ") + std::string("(") + speed + ")";
    return s;
}

// ---------------------------------------------------------------------------------------------------------------
// The game as both readers hand it to the PGN writer
// ---------------------------------------------------------------------------------------------------------------

struct Text { std::string lang, s; };   // a comment and the language it is marked with ("" for any)

struct Note {
    std::vector<Text> before, after;          // comments shown before and after the move
    uint8_t nag[3] = {0, 0, 0};               // the move, the position, the prefix ("better is")
    std::string squares, arrows;              // "Ge4,Rd5" and "Ge2e4"
    std::string eval;                         // "0.35" or "#-4"
    std::string emt;                          // time spent, "0:01:30"
    int quiz_points = -1, quiz_seconds = 0;
    std::string quiz_text;
};

struct Node {
    int parent = -1, first = -1, last = -1, next = -1;   // tree links; siblings are in the order they were stored
    int note = -1;
    std::string san;
};

struct Game {
    std::vector<Node> nodes;   // nodes[0] is the start position and holds no move
    std::vector<Note> notes;
    std::vector<std::pair<std::string, std::string>> tags;   // after the seven standard ones, in this order
    std::string white, black, event, site, date, round, result = "*";
    std::string fen;           // empty for the usual start position
    bool chess960 = false;
    int start_ply = 0;         // 0 when White makes move 1 first
    uint32_t cb_medals = 0;

    Game() { nodes.emplace_back(); }
    int add(int parent, std::string san) {
        const int id = int(nodes.size());
        nodes.emplace_back();
        nodes[size_t(id)].parent = parent;
        nodes[size_t(id)].san = std::move(san);
        Node& p = nodes[size_t(parent)];
        if (p.first < 0) p.first = id; else nodes[size_t(p.last)].next = id;
        nodes[size_t(parent)].last = id;
        return id;
    }
    Note& note(int node) {
        Node& n = nodes[size_t(node)];
        if (n.note < 0) { n.note = int(notes.size()); notes.emplace_back(); }
        return notes[size_t(n.note)];
    }
    void tag(const char* key, const std::string& value) { if (!value.empty()) tags.emplace_back(key, value); }
};

// The largest game this reader will build. Real games stay far below it; a damaged record must not be able to make
// the importer allocate without end.
constexpr size_t MAX_NODES = 200000;
constexpr size_t MAX_DEPTH = 256;

// ChessBase stores a training question on the move that answers it. rsBase asks its question after a move and takes
// the next move of the game as the answer, so the question goes to the move before (the start position when the
// first move is the answer). A question whose answer starts a variation has no such place and is reported.
void place_quiz(Game& g, int node, int seconds, int points, std::string text, CbReport& rep) {
    const int parent = g.nodes[size_t(node)].parent;
    if (parent < 0 || g.nodes[size_t(parent)].first != node) { ++rep.lost["training questions on the first move of a variation"]; return; }
    Note& nt = g.note(parent);
    nt.quiz_seconds = std::clamp(seconds, 0, 3600);
    nt.quiz_points = std::clamp(points, 1, 10);
    nt.quiz_text = std::move(text);
}

char colour_letter(unsigned c) { return c == 2 ? 'G' : c == 3 ? 'Y' : c == 4 ? 'R' : 'B'; }

// Squares in ChessBase files count a1, a2, ... a8, b1, ...: the file is the high part. rsengine counts a1, b1, ...
inline int cb_file(int s) { return s >> 3; }
inline int cb_rank(int s) { return s & 7; }
inline Square to_engine(int s) { return make_square(File(cb_file(s)), Rank(cb_rank(s))); }
inline int to_cb(Square s) { return int(file_of(s)) * 8 + int(rank_of(s)); }
std::string cb_square_name(int s) { std::string r; r += char('a' + cb_file(s)); r += char('1' + cb_rank(s)); return r; }

// Coloured squares and arrows are lists of (colour, square) and (colour, from, to), with squares counted from 1.
void add_squares(Note& n, const uint8_t* p, size_t len) {
    for (size_t i = 0; i + 1 < len; i += 2) {
        if (p[i + 1] < 1 || p[i + 1] > 64) continue;
        if (!n.squares.empty()) n.squares += ',';
        n.squares += colour_letter(p[i]);
        n.squares += cb_square_name(p[i + 1] - 1);
    }
}
void add_arrows(Note& n, const uint8_t* p, size_t len) {
    for (size_t i = 0; i + 2 < len; i += 3) {
        if (p[i + 1] < 1 || p[i + 1] > 64 || p[i + 2] < 1 || p[i + 2] > 64) continue;
        if (!n.arrows.empty()) n.arrows += ',';
        n.arrows += colour_letter(p[i]);
        n.arrows += cb_square_name(p[i + 1] - 1) + cb_square_name(p[i + 2] - 1);
    }
}

std::string eval_text(int value, int kind) {
    char buf[24];
    if (kind == 1) std::snprintf(buf, sizeof buf, "#%d", value);
    else std::snprintf(buf, sizeof buf, "%.2f", value / 100.0);
    return buf;
}

std::string hms(unsigned h, unsigned m, unsigned s) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%u:%02u:%02u", h, m % 60, s % 60);
    return buf;
}

// The PGN TimeControl tag from ChessBase's three stages (times in hundredths of a second).
std::string time_control(const int32_t init[3], const int32_t inc[3], const int moves[3], const int kind[3]) {
    std::string out;
    for (int i = 0; i < 3; ++i) {
        if (init[i] <= 0 && inc[i] <= 0) continue;
        if (kind[i] == 5) continue;
        std::string s;
        if (kind[i] == 1 && moves[i] > 0 && moves[i] < 1000) s = std::to_string(moves[i]) + "/";
        s += std::to_string(init[i] / 100);
        if (inc[i] > 0) s += "+" + std::to_string(inc[i] / 100);
        out += (out.empty() ? "" : ":") + s;
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// PGN output
// ---------------------------------------------------------------------------------------------------------------

// Writes one game as PGN text. The text goes into a string and the counts into a report of that game alone, because
// the caller may still decide to leave the game out (an update skips the games an earlier import brought).
class PgnWriter {
public:
    // Returns where the movetext starts in out.
    size_t write(Game& g, std::string& out, CbReport& rep) {
        out_ = &out;
        rep_ = &rep;
        std::string medals;
        for (int b = 0; b < 16; ++b) {
            if (!(g.cb_medals & (1u << b))) continue;
            const char* m = MEDAL_OF_BIT[b];
            if (!m) { ++rep_->lost["medals rsBase has no counterpart for"]; continue; }
            if ((" " + medals + " ").find(std::string(" ") + m + " ") == std::string::npos) medals += (medals.empty() ? "" : " ") + std::string(m);
        }
        if (!medals.empty()) ++rep_->medals;

        tag("Event", g.event.empty() ? "?" : g.event);
        tag("Site", g.site.empty() ? "?" : g.site);
        tag("Date", g.date.empty() ? "????.??.??" : g.date);
        tag("Round", g.round.empty() ? "?" : g.round);
        tag("White", g.white.empty() ? "?" : g.white);
        tag("Black", g.black.empty() ? "?" : g.black);
        tag("Result", g.result);
        for (const auto& [k, v] : g.tags) tag(k.c_str(), v);
        if (!medals.empty()) tag("Medals", medals);
        if (g.chess960) tag("Variant", "Chess960");
        if (!g.fen.empty()) { tag("SetUp", "1"); tag("FEN", g.fen); }
        *out_ += '\n';
        const size_t movetext = out_->size();

        line_.clear();
        g_ = &g;
        if (g.nodes[0].note >= 0) {
            const Note& n = g.notes[size_t(g.nodes[0].note)];
            for (const Text& t : n.before) { comment(t.s); ++rep_->comments; }
            for (const Text& t : n.after) { comment(t.s); ++rep_->comments; }
            if (n.quiz_points >= 0) { word("{" + quiz_command(n) + "}"); ++rep_->training; }   // the first move is the answer
        }
        if (g.nodes[0].first >= 0) sequence(g.nodes[0].first, g.start_ply, 0);
        word(g.result);
        flush();
        *out_ += '\n';
        ++rep_->games;
        return movetext;
    }

private:
    static std::string quiz_command(const Note& n) {
        std::string cmd = "[%quiz " + std::to_string(n.quiz_points) + " " + std::to_string(n.quiz_seconds);
        std::string q = comment_text(n.quiz_text);
        std::replace(q.begin(), q.end(), ']', ')');
        if (!q.empty()) cmd += " " + q;
        return cmd + "]";
    }

    void tag(const char* key, const std::string& value) { *out_ += '['; *out_ += key; *out_ += " \""; *out_ += tag_value(value); *out_ += "\"]\n"; }

    void word(const std::string& w) {
        if (w.empty()) return;
        if (!line_.empty() && line_.size() + 1 + w.size() > 100) flush();
        if (!line_.empty()) line_ += ' ';
        line_ += w;
    }
    void flush() { if (!line_.empty()) { *out_ += line_; *out_ += '\n'; line_.clear(); } }

    // A comment is written word by word so that long ones wrap like the moves do.
    void comment(const std::string& text) {
        const std::string t = comment_text(text);
        if (t.empty()) return;
        size_t a = 0;
        bool first = true;
        while (a < t.size()) {
            size_t b = t.find(' ', a);
            if (b == std::string::npos) b = t.size();
            std::string w = t.substr(a, b - a);
            if (first) { w = "{" + w; first = false; }
            if (b == t.size()) w += "}";
            word(w);
            a = b + 1;
        }
    }

    void move(int id, int ply, bool number) {
        const Game& g = *g_;
        const Node& n = g.nodes[size_t(id)];
        const Note* note = n.note >= 0 ? &g.notes[size_t(n.note)] : nullptr;
        if (note && !note->before.empty()) {
            for (const Text& t : note->before) { comment(t.s); ++rep_->comments; }
            number = true;
        }
        std::string w;
        if (ply % 2 == 0) w = std::to_string(ply / 2 + 1) + ".";
        else if (number) w = std::to_string(ply / 2 + 1) + "...";
        if (!w.empty()) word(w);
        word(n.san);
        ++rep_->moves;
        if (!note) return;
        bool any_nag = false;
        for (uint8_t v : note->nag) if (v) { word("$" + std::to_string(v)); any_nag = true; }
        if (any_nag) ++rep_->symbols;
        std::string cmd;
        if (!note->squares.empty()) cmd += "[%csl " + note->squares + "]";
        if (!note->arrows.empty()) cmd += "[%cal " + note->arrows + "]";
        if (!note->squares.empty() || !note->arrows.empty()) ++rep_->shapes;
        if (!note->eval.empty()) { cmd += "[%eval " + note->eval + "]"; ++rep_->evals; }
        if (!note->emt.empty()) { cmd += "[%emt " + note->emt + "]"; ++rep_->times; }
        if (note->quiz_points >= 0) { cmd += quiz_command(*note); ++rep_->training; }
        // The commands share a comment with the first text, the way ChessBase and Lichess write them.
        bool first = true;
        for (const Text& t : note->after) {
            const std::string c = comment_text(t.s);
            if (c.empty()) continue;
            comment(first && !cmd.empty() ? cmd + " " + c : c);
            first = false;
            ++rep_->comments;
        }
        if (first && !cmd.empty()) word("{" + cmd + "}");
    }

    // Writes the line that starts with move id. The alternatives to a move follow it in parentheses, each with
    // everything that comes after it, before the line itself goes on. Only the alternatives recurse, so a main line
    // of any length costs no stack.
    void sequence(int id, int ply, size_t depth) {
        const Game& g = *g_;
        // A variation's first move is an alternative itself: its siblings belong to the line it branches from.
        bool number = true, with_alternatives = depth == 0;
        while (id >= 0) {
            move(id, ply, number);
            number = g.nodes[size_t(id)].note >= 0 && !g.notes[size_t(g.nodes[size_t(id)].note)].after.empty();
            if (with_alternatives) {
                for (int alt = g.nodes[size_t(id)].next; alt >= 0; alt = g.nodes[size_t(alt)].next) {
                    ++rep_->variations;
                    if (depth + 1 >= MAX_DEPTH) continue;
                    word("(");
                    sequence(alt, ply, depth + 1);
                    line_ += " )";
                    number = true;
                }
            }
            id = g.nodes[size_t(id)].first;
            with_alternatives = true;
            ++ply;
        }
    }

    std::string* out_ = nullptr;
    CbReport* rep_ = nullptr;
    std::string line_;
    const Game* g_ = nullptr;
};

// --- which games an earlier import already brought ----------------------------------------------------------------
//
// Beside the PGN of an import lies a small file (<name>.pgn.cbsync) with three numbers for every game that was written.
//   whole      a hash of the game's whole text
//   numbered   a hash of its ChessBase game number and its movetext
//   stored     a hash of its ChessBase game number and the bytes ChessBase keeps for its moves and notes
// On a later import of the same database a game is left out when any of them is known:
//   - a game that was not touched has its stored number, which is found without decoding a move;
//   - correcting a player's name in ChessBase changes the text of every game of that player, but not the other two;
//   - compacting the database renumbers the games, but leaves the first number alone.
// A game whose moves or notes changed has none of them and is written again, beside the copy from before. The numbers
// describe what ChessBase held, so editing the PGN in rsBase does not confuse a later update.
//
// A game found by one of the first two numbers only gets a new line, so the next update finds it by the third. That
// happens once after the database was compacted, and once with a list of version 1, which had no third number. When
// it was found by the second number, the new line takes the place of the old one.

constexpr const char* SYNC_MAGIC = "rsbase-cbsync 2";
constexpr const char* SYNC_MAGIC_1 = "rsbase-cbsync 1";
constexpr size_t SYNC_ROW = 24, SYNC_ROW_1 = 16;

uint64_t hash_bytes(const char* p, size_t n, uint64_t seed) {
    uint64_t h = 1469598103934665603ull ^ (seed * 0x9e3779b97f4a7c15ull);
    for (size_t i = 0; i < n; ++i) { h ^= uint8_t(p[i]); h *= 1099511628211ull; }
    h ^= h >> 33; h *= 0xff51afd7ed558ccdull; h ^= h >> 33; h *= 0xc4ceb9fe1a85ec53ull; h ^= h >> 33;
    return h;
}

// Everything the movetext of a game is made from: its records in the move and note files, the result, and the code
// page comments are read in. A null record is one that could not be read. Never 0, which stands for "not known".
uint64_t stored_hash(uint64_t id, const std::vector<uint8_t>* moves, int moves_tag, const std::vector<uint8_t>* notes, int notes_tag,
                     uint8_t result, Cp cp) {
    auto add = [](uint64_t h, const std::vector<uint8_t>* v) {
        return v ? hash_bytes(reinterpret_cast<const char*>(v->data()), v->size(), h) : hash_bytes("-", 1, h);
    };
    const char rest[6] = {char(result), char(cp), char(moves_tag), char(moves_tag >> 8), char(notes_tag), char(notes_tag >> 8)};
    const uint64_t h = hash_bytes(rest, sizeof rest, add(add(id, moves), notes));
    return h ? h : 1;
}

struct Known {
    std::vector<uint64_t> whole, numbered, stored;   // sorted
    static bool in(const std::vector<uint64_t>& v, uint64_t x) { return std::binary_search(v.begin(), v.end(), x); }
    std::vector<bool> replaced;                      // for each entry of numbered: its line in the list is out of date
    size_t line_of(uint64_t b) const {               // the place in numbered, or its size when b is not there
        const size_t i = size_t(std::lower_bound(numbered.begin(), numbered.end(), b) - numbered.begin());
        return i < numbered.size() && numbered[i] == b ? i : numbered.size();
    }
};

// The first two lines of a .cbsync file: its version and the database it was written for
bool read_sync_head(std::istream& in, int& version, std::string& source) {
    std::string magic;
    if (!in || !std::getline(in, magic) || (magic != SYNC_MAGIC && magic != SYNC_MAGIC_1) || !std::getline(in, source)) return false;
    version = magic == SYNC_MAGIC ? 2 : 1;
    return true;
}

// Calls row(whole, numbered, stored) for every line after the head; stored is 0 in a version 1 file.
template <class F> void read_sync_rows(std::istream& in, int version, F&& row) {
    const size_t width = version == 1 ? SYNC_ROW_1 : SYNC_ROW;
    std::vector<char> block(width << 16);
    for (;;) {
        in.read(block.data(), std::streamsize(block.size()));
        const size_t got = size_t(in.gcount()) / width * width;
        for (size_t i = 0; i < got; i += width) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(block.data()) + i;
            row(le(p, 8), le(p + 8, 8), version == 1 ? 0 : le(p + 16, 8));
        }
        if (got < block.size()) break;
    }
}

bool read_sync(const fs::path& p, std::string& source, int& version, Known* known) {
    std::ifstream in(p, std::ios::binary);
    if (!read_sync_head(in, version, source)) return false;
    if (!known) return true;
    std::error_code ec;
    const uint64_t bytes = fs::file_size(p, ec);
    if (!ec) {
        const size_t rows = size_t(bytes / (version == 1 ? SYNC_ROW_1 : SYNC_ROW));
        known->whole.reserve(rows); known->numbered.reserve(rows);
        if (version != 1) known->stored.reserve(rows);
    }
    read_sync_rows(in, version, [&](uint64_t a, uint64_t b, uint64_t c) {
        known->whole.push_back(a);
        known->numbered.push_back(b);
        if (c) known->stored.push_back(c);
    });
    for (auto* v : {&known->whole, &known->numbered, &known->stored}) std::sort(v->begin(), v->end());
    known->replaced.assign(known->numbered.size(), false);
    return true;
}

// Writes the list for this import to a file of its own, which takes the place of the old one at the end. An update
// ends it with what still holds of the old list. It writes nothing at all when there is nothing to add: the list of a
// database of ten million games is 240 MB, and most updates change nothing in it.
class SyncWriter {
public:
    // old is the list of the earlier import and known what was read from it; both are empty for a first import.
    SyncWriter(fs::path part, fs::path old, const Known* known, std::string source)
        : part_(std::move(part)), old_(std::move(old)), known_(known), source_(std::move(source)) {}

    void begin() {
        if (begun_) return;
        begun_ = true;
        out_.open(part_, std::ios::binary | std::ios::trunc);
        out_ << SYNC_MAGIC << '\n' << source_ << '\n';
    }
    void add(uint64_t a, uint64_t b, uint64_t c) { begin(); put(a, b, c); }
    bool begun() const { return begun_; }
    bool finish() {
        if (!begun_) return true;
        bool ok = true;
        if (known_) {
            std::ifstream in(old_, std::ios::binary);
            std::string line;
            int version = 0;
            ok = read_sync_head(in, version, line);
            if (ok) read_sync_rows(in, version, [&](uint64_t a, uint64_t b, uint64_t c) {
                const size_t i = known_->line_of(b);
                if (i == known_->numbered.size() || !known_->replaced[i]) put(a, b, c);
            });
        }
        out_.flush();
        ok = ok && bool(out_);
        out_.close();
        return ok;
    }

private:
    void put(uint64_t a, uint64_t b, uint64_t c) {
        char k[SYNC_ROW];
        for (int i = 0; i < 8; ++i) { k[i] = char(uint8_t(a >> (8 * i))); k[8 + i] = char(uint8_t(b >> (8 * i))); k[16 + i] = char(uint8_t(c >> (8 * i))); }
        out_.write(k, SYNC_ROW);
    }
    fs::path part_, old_;
    const Known* known_;
    std::string source_;
    std::ofstream out_;
    bool begun_ = false;
};

// The first game numbers kept for every kind of loss, so that the report can say where to look.
constexpr size_t MAX_EXAMPLES = 20;

// Takes the games as the readers finish them: writes each one, or leaves it out when an earlier import has it.
class GameSink {
public:
    GameSink(std::ostream& out, SyncWriter& list, Known* known, CbReport& rep) : out_(out), list_(list), known_(known), rep_(rep) {}

    // True when the game was imported before and ChessBase has not touched its moves and notes since: the reader can
    // go on to the next one. Counts the game.
    bool unchanged(uint64_t stored) {
        if (!known_ || !Known::in(known_->stored, stored)) return false;
        ++rep_.known;
        ++rep_.undecoded;
        return true;
    }

    // one holds what the reader counted for this game; id is the game's number in ChessBase.
    bool add(Game& g, uint64_t id, uint64_t stored, CbReport& one) {
        text_.clear();
        const size_t movetext = writer_.write(g, text_, one);
        const uint64_t a = hash_bytes(text_.data(), text_.size(), 0);
        const uint64_t b = hash_bytes(text_.data() + movetext, text_.size() - movetext, id);
        list_.add(a, b, stored);
        if (known_) {
            const size_t line = known_->line_of(b);
            const bool numbered = line < known_->numbered.size();
            if (numbered) known_->replaced[line] = true;
            if (numbered || Known::in(known_->whole, a)) { ++rep_.known; return true; }
        }
        out_.write(text_.data(), std::streamsize(text_.size()));
        merge(one, id);
        return bool(out_);
    }

private:
    void example(const std::string& what, uint64_t id) {
        std::vector<uint64_t>& v = rep_.examples[what];
        if (v.size() < MAX_EXAMPLES) v.push_back(id);
    }
    void merge(const CbReport& one, uint64_t id) {
        rep_.games += one.games; rep_.damaged += one.damaged; rep_.unreadable += one.unreadable; rep_.moves += one.moves;
        rep_.variations += one.variations; rep_.comments += one.comments; rep_.symbols += one.symbols; rep_.shapes += one.shapes;
        rep_.medals += one.medals; rep_.evals += one.evals; rep_.times += one.times; rep_.training += one.training;
        rep_.setups += one.setups; rep_.chess960 += one.chess960;
        if (one.damaged) example("damaged", id);
        if (one.unreadable) example("unreadable", id);
        for (const auto& [what, n] : one.lost) { rep_.lost[what] += n; example(what, id); }
    }

    std::ostream& out_;
    SyncWriter& list_;
    Known* known_;
    CbReport& rep_;
    PgnWriter writer_;
    std::string text_;
};

// ---------------------------------------------------------------------------------------------------------------
// Playing moves
// ---------------------------------------------------------------------------------------------------------------

std::string fen_of(const int8_t board[64] /* engine squares; 0 empty, else colour*8 + kind */, bool black, const std::string& castling,
                   int ep_file, int move_no) {
    static const char L[] = " KQNBRP";
    std::string f;
    for (int r = 7; r >= 0; --r) {
        int empty = 0;
        for (int c = 0; c < 8; ++c) {
            const int8_t v = board[r * 8 + c];
            if (!v) { ++empty; continue; }
            if (empty) { f += char('0' + empty); empty = 0; }
            const char ch = L[v & 7];
            f += (v & 8) ? char(ch - 'A' + 'a') : ch;
        }
        if (empty) f += char('0' + empty);
        if (r) f += '/';
    }
    f += black ? " b " : " w ";
    f += castling.empty() ? "-" : castling;
    f += ' ';
    if (ep_file >= 0 && ep_file < 8) { f += char('a' + ep_file); f += black ? '3' : '6'; } else f += '-';
    f += " 0 " + std::to_string(std::max(1, move_no));
    return f;
}

// The start position of Chess960 game n (0-959), in the usual numbering: bishops, queen, knights, then rook-king-rook.
void chess960_rank(int n, int8_t kinds[8]) {
    static const int KN[10][2] = {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {1, 2}, {1, 3}, {1, 4}, {2, 3}, {2, 4}, {3, 4}};
    std::fill(kinds, kinds + 8, int8_t(0));
    kinds[2 * (n % 4) + 1] = 4; n /= 4;
    kinds[2 * (n % 4)] = 4; n /= 4;
    auto nth_free = [&](int k) { for (int i = 0; i < 8; ++i) if (!kinds[i] && k-- == 0) return i; return 0; };
    kinds[nth_free(n % 6)] = 2; n /= 6;
    const int a = nth_free(KN[n % 10][0]), b = nth_free(KN[n % 10][1]);
    kinds[a] = 3; kinds[b] = 3;
    kinds[nth_free(0)] = 5; kinds[nth_free(0)] = 1; kinds[nth_free(0)] = 5;
}

// Finds the legal move with these squares and plays it. promo is the piece a pawn turns into on the last rank.
bool play(Position& pos, Square from, Square to, PieceType promo, std::string& san, Move* played = nullptr) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (Move m : ml) {
        if (m.type_of() == CASTLING || m.from_sq() != from || m.to_sq() != to) continue;
        if (m.type_of() == PROMOTION && m.promotion_type() != promo) continue;
        san = PGN::move_to_san(pos, m);
        pos.do_move_internal(m);
        if (played) *played = m;
        return true;
    }
    return false;
}

// Castling. rsengine writes it as the king taking its own rook, which also covers Chess960.
bool play_castle(Position& pos, bool king_side, std::string& san, Move* played = nullptr) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (Move m : ml) {
        if (m.type_of() != CASTLING || (file_of(m.to_sq()) > file_of(m.from_sq())) != king_side) continue;
        san = PGN::move_to_san(pos, m);
        pos.do_move_internal(m);
        if (played) *played = m;
        return true;
    }
    return false;
}

// A null move ("--" in PGN) is how an annotator shows a threat. It cannot be made while in check.
bool play_null(Position& pos) {
    if (pos.in_check()) return false;
    StateInfo st;
    pos.do_null_move(st);
    Position copy(pos);   // the copy keeps the state by value, so st can go out of scope
    pos = copy;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Classic databases (.cbh)
// ---------------------------------------------------------------------------------------------------------------

// A move in a .cbg file names its piece by number: "the second rook moves three squares up". Which rook is the
// second depends on where the pieces stood at the start and on what has been captured since, so the reader keeps
// ChessBase's own bookkeeping beside the real position.
//
// Pieces of a kind are numbered in the order a scan of the start position finds them (a1, a2, ... h8). When one is
// captured, the ones numbered above it move down. A pawn keeps its number for the whole game, and a promoted piece
// goes to the end of its kind's list.
struct CbBoard {
    int8_t kind[64];          // by ChessBase square; 0 empty, else colour * 8 + kind (1 K, 2 Q, 3 N, 4 B, 5 R, 6 P)
    int8_t num[64];           // the piece's number within its kind
    int8_t where[2][7][16];   // square of piece n of a kind, -1 when it is gone
    int8_t count[2][7];

    void clear() {
        std::memset(kind, 0, sizeof kind);
        std::memset(num, 0, sizeof num);
        std::memset(where, -1, sizeof where);
        std::memset(count, 0, sizeof count);
    }
    bool put(int sq, int colour, int k) {
        int8_t& c = count[colour][k];
        if (c >= 16) return false;
        where[colour][k][c] = int8_t(sq);
        kind[sq] = int8_t(colour * 8 + k);
        num[sq] = c++;
        return true;
    }
    void take(int sq) {
        const int v = kind[sq];
        if (!v) return;
        const int colour = v >> 3, k = v & 7, n = num[sq];
        kind[sq] = 0;
        if (k == 6) { where[colour][6][n] = -1; return; }
        int8_t& c = count[colour][k];
        for (int i = n; i + 1 < c; ++i) {
            where[colour][k][i] = where[colour][k][i + 1];
            num[where[colour][k][i]] = int8_t(i);
        }
        where[colour][k][--c] = -1;
    }
    void shift(int from, int to) {   // the target square is already empty
        const int v = kind[from], n = num[from];
        kind[from] = 0;
        kind[to] = int8_t(v);
        num[to] = int8_t(n);
        where[v >> 3][v & 7][n] = int8_t(to);
    }
    void castle(int kfrom, int kto, int rfrom, int rto) {
        const int kv = kind[kfrom], kn = num[kfrom], rv = kind[rfrom], rn = num[rfrom];
        kind[kfrom] = 0;
        kind[rfrom] = 0;
        kind[kto] = int8_t(kv); num[kto] = int8_t(kn); where[kv >> 3][1][kn] = int8_t(kto);
        kind[rto] = int8_t(rv); num[rto] = int8_t(rn); where[rv >> 3][5][rn] = int8_t(rto);
    }
    bool load(const Position& pos) {
        clear();
        for (int s = 0; s < 64; ++s) {
            const Piece pc = pos.piece_on(to_engine(s));
            if (pc == NO_PIECE) continue;
            static const int K[] = {0, 6, 3, 4, 5, 2, 1};   // PieceType (pawn, knight, bishop, rook, queen, king) -> kind
            const int pt = int(type_of(pc));
            if (pt < 1 || pt > 6 || !put(s, color_of(pc) == WHITE ? 0 : 1, K[pt])) return false;
        }
        return true;
    }
};

// What a one-byte move code means once the obfuscation is taken off.
struct Op {
    enum Type : uint8_t { Unused, Null, Piece, Pawn, Short, Long, Escape, Skip, Push, Pop } type = Unused;
    uint8_t kind = 0, number = 0;
    int8_t dx = 0, dy = 0;   // files and ranks to add, each taken modulo 8
};

std::array<Op, 256> build_ops() {
    std::array<Op, 256> ops{};
    int c = 0;
    auto piece = [&](int kind, int number, int dx, int dy) { ops[size_t(c++)] = Op{Op::Piece, uint8_t(kind), uint8_t(number), int8_t(dx), int8_t(dy)}; };
    auto straight = [&](int kind, int number) { for (int i = 1; i <= 7; ++i) piece(kind, number, 0, i); for (int i = 1; i <= 7; ++i) piece(kind, number, i, 0); };
    auto diagonal = [&](int kind, int number) { for (int i = 1; i <= 7; ++i) piece(kind, number, i, i); for (int i = 1; i <= 7; ++i) piece(kind, number, i, -i); };
    auto queen = [&](int number) { straight(2, number); diagonal(2, number); };
    auto knight = [&](int number) {
        static const int D[8][2] = {{2, 1}, {1, 2}, {-1, 2}, {-2, 1}, {-2, -1}, {-1, -2}, {1, -2}, {2, -1}};
        for (const auto& d : D) piece(3, number, d[0], d[1]);
    };
    ops[size_t(c++)].type = Op::Null;                                                                    // 0
    static const int KD[8][2] = {{0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}};
    for (const auto& d : KD) piece(1, 0, d[0], d[1]);                                                    // 1-8
    ops[size_t(c++)].type = Op::Short;                                                                   // 9
    ops[size_t(c++)].type = Op::Long;                                                                    // 10
    queen(0);                                                                                            // 11-38
    straight(5, 0); straight(5, 1);                                                                      // 39-66
    diagonal(4, 0); diagonal(4, 1);                                                                      // 67-94
    knight(0); knight(1);                                                                                // 95-110
    for (int p = 0; p < 8; ++p) {                                                                        // 111-142
        // one step, two steps, capture to the player's right, capture to the left; mirrored for Black when played
        ops[size_t(c++)] = Op{Op::Pawn, 6, uint8_t(p), 0, 1};
        ops[size_t(c++)] = Op{Op::Pawn, 6, uint8_t(p), 0, 2};
        ops[size_t(c++)] = Op{Op::Pawn, 6, uint8_t(p), 1, 1};
        ops[size_t(c++)] = Op{Op::Pawn, 6, uint8_t(p), -1, 1};
    }
    queen(1); queen(2);                                                                                  // 143-198
    straight(5, 2);                                                                                      // 199-212
    diagonal(4, 2);                                                                                      // 213-226
    knight(2);                                                                                           // 227-234
    ops[235].type = Op::Escape;
    ops[236].type = Op::Skip;
    ops[254].type = Op::Push;
    ops[255].type = Op::Pop;
    return ops;
}
const std::array<Op, 256>& ops() { static const std::array<Op, 256> t = build_ops(); return t; }

enum class Decoded { Ok, Damaged, Unknown };

struct Cursor {   // where the reader is in the game: both boards and the node the next move hangs from
    CbBoard cb;
    Position pos;
    int node = 0;
};

// Plays one move given by its ChessBase squares and keeps both boards in step. promo is 0 queen, 1 rook, 2 bishop,
// 3 knight, and only matters for a pawn reaching the last rank.
bool step(Cursor& cur, Game& g, int from, int to, int promo) {
    static const PieceType PROMO[4] = {QUEEN, ROOK, BISHOP, KNIGHT};
    static const int PROMO_KIND[4] = {2, 5, 4, 3};
    const int v = cur.cb.kind[from];
    const int colour = v >> 3;
    std::string san;
    Move m;
    // Chess960 writes castling as a move from and to the square the king ends on, whatever stands there. A king
    // that moves two files is castling written out in full, which a two-byte move may do in ordinary chess.
    const bool castles = from == to || ((v & 7) == 1 && std::abs(cb_file(from) - cb_file(to)) == 2 && cb_rank(from) == cb_rank(to));
    if (!castles && !v) return false;
    if (castles) {
        const bool king_side = from == to ? cb_file(to) == 6 : cb_file(to) > cb_file(from);
        if (!play_castle(cur.pos, king_side, san, &m)) return false;
        cur.cb.castle(to_cb(m.from_sq()), to_cb(castling_king_to(m.from_sq(), m.to_sq())),
                      to_cb(m.to_sq()), to_cb(castling_rook_to(m.from_sq(), m.to_sq())));
    } else {
        if (!play(cur.pos, to_engine(from), to_engine(to), PROMO[promo & 3], san, &m)) return false;
        if (m.type_of() == EN_PASSANT) cur.cb.take(cb_file(to) * 8 + cb_rank(from));
        else cur.cb.take(to);
        if (m.type_of() == PROMOTION) {
            cur.cb.take(from);
            if (!cur.cb.put(to, colour, PROMO_KIND[promo & 3])) return false;
        } else {
            cur.cb.shift(from, to);
        }
    }
    cur.node = g.add(cur.node, std::move(san));
    return true;
}

bool step_null(Cursor& cur, Game& g) {
    if (!play_null(cur.pos)) return false;
    cur.node = g.add(cur.node, "--");
    return true;
}

// The 28-byte block that gives a start position, plus 8 more bytes in a Chess960 game.
bool read_setup(const uint8_t* p, size_t n, bool chess960, Game& g, size_t& used) {
    if (n < 28 || (chess960 && n < 36)) return false;
    const int ep = p[1] & 15;
    const bool black = (p[1] & 16) != 0;
    const int rights = p[2];
    const int move_no = p[3] ? p[3] : 1;
    int8_t board[64] = {0};
    size_t bit = 0;
    auto next = [&]() { const int b = (p[4 + bit / 8] >> (7 - bit % 8)) & 1; ++bit; return b; };
    for (int s = 0; s < 64; ++s) {
        if (bit >= 192) break;
        if (!next()) continue;
        if (bit + 4 > 192) return false;
        const int colour = next();
        const int k = (next() << 2) | (next() << 1) | next();
        if (k < 1 || k > 6) return false;
        board[int(to_engine(s))] = int8_t(colour * 8 + k);
    }
    std::string castling;
    if (chess960) {
        // The six squares after the board say which rooks castle; the FEN names them by file (Shredder style).
        const int wk_rook = p[30], wq_rook = p[31], bk_rook = p[32], bq_rook = p[33];
        auto ok = [](int s) { return s >= 0 && s < 64; };
        if ((rights & 2) && ok(wk_rook)) castling += char('A' + cb_file(wk_rook));
        if ((rights & 1) && ok(wq_rook)) castling += char('A' + cb_file(wq_rook));
        if ((rights & 8) && ok(bk_rook)) castling += char('a' + cb_file(bk_rook));
        if ((rights & 4) && ok(bq_rook)) castling += char('a' + cb_file(bq_rook));
        used = 36;
    } else {
        if (rights & 2) castling += 'K';
        if (rights & 1) castling += 'Q';
        if (rights & 8) castling += 'k';
        if (rights & 4) castling += 'q';
        used = 28;
    }
    g.fen = fen_of(board, black, castling, ep >= 1 && ep <= 8 ? ep - 1 : -1, move_no);
    g.start_ply = (move_no - 1) * 2 + (black ? 1 : 0);
    g.chess960 = chess960;
    return true;
}

// Decodes the move record of one game (the 4-byte head included) into g.
Decoded decode_classic(const uint8_t* rec, size_t n, Game& g) {
    if (n < 4) return Decoded::Damaged;
    const int mode = rec[0] & 63;
    const uint8_t* table = nullptr;
    bool post = false, simple = false;
    switch (mode) {
        case 0: table = T0; break;
        case 4: table = T4; post = true; break;
        case 5: table = T5; post = true; simple = true; break;
        case 10: table = T10; post = true; break;
        default: return Decoded::Unknown;   // mirrored piece order, losing chess and other variants
    }
    const uint8_t* p = rec + 4;
    size_t left = n - 4;
    if (rec[0] & 0x40) {
        size_t used = 0;
        if (!read_setup(p, left, mode == 10, g, used)) return Decoded::Damaged;
        p += used;
        left -= used;
    } else if (mode == 10) {
        return Decoded::Damaged;   // a Chess960 game always carries its start position
    }

    auto cur = std::make_unique<Cursor>();
    if (!cur->pos.set_fen(g.fen.empty() ? Position::START_FEN : g.fen) || !cur->cb.load(cur->pos)) return Decoded::Damaged;
    std::vector<std::unique_ptr<Cursor>> stack;

    // Every byte is hidden behind a table and a counter of the moves decoded so far (variations included).
    unsigned moves = 0;
    auto clear = [&](uint8_t b) { return post ? uint8_t(table[b] - moves) : table[uint8_t(b - moves)]; };
    auto push = [&]() {
        if (stack.size() >= MAX_DEPTH * 4) return false;
        stack.push_back(std::make_unique<Cursor>(*cur));
        return true;
    };

    if (simple) {
        // Two bytes a move: from, to, promotion, and two bits for where variations start and end.
        for (size_t i = 0; i + 1 < left; i += 2) {
            const unsigned v = (unsigned(clear(p[i])) << 8) | clear(p[i + 1]);
            const int from = int(v & 63), to = int((v >> 6) & 63);
            if (g.nodes.size() >= MAX_NODES) return Decoded::Damaged;
            if ((v & 0x8000) && !push()) return Decoded::Damaged;
            if (from == 0 && to == 0 ? !step_null(*cur, g) : !step(*cur, g, from, to, int((v >> 12) & 3))) return Decoded::Damaged;
            ++moves;
            if (v & 0x4000) {
                if (stack.empty()) return Decoded::Ok;
                cur = std::move(stack.back());
                stack.pop_back();
            }
        }
        return Decoded::Ok;
    }

    const auto& table_ops = ops();
    for (size_t i = 0; i < left;) {
        const Op op = table_ops[clear(p[i++])];
        switch (op.type) {
            case Op::Push:
                if (!push()) return Decoded::Damaged;
                continue;
            case Op::Pop:
                if (stack.empty()) return Decoded::Ok;
                cur = std::move(stack.back());
                stack.pop_back();
                continue;
            case Op::Skip: continue;
            case Op::Unused: return Decoded::Damaged;
            default: break;
        }
        if (g.nodes.size() >= MAX_NODES) return Decoded::Damaged;
        const int colour = cur->pos.side_to_move() == WHITE ? 0 : 1;
        bool ok = false;
        if (op.type == Op::Null) {
            ok = step_null(*cur, g);
        } else if (op.type == Op::Short || op.type == Op::Long) {
            const int k = cur->cb.where[colour][1][0];
            ok = k >= 0 && step(*cur, g, k, ((op.type == Op::Short ? 6 : 2) << 3) | cb_rank(k), 0);
        } else if (op.type == Op::Escape) {
            if (i + 1 >= left) return Decoded::Damaged;
            const unsigned v = (unsigned(clear(p[i])) << 8) | clear(p[i + 1]);
            i += 2;
            ok = step(*cur, g, int(v & 63), int((v >> 6) & 63), int((v >> 12) & 3));
        } else {
            const int from = op.number < 16 ? cur->cb.where[colour][op.kind][op.number] : -1;
            if (from >= 0) {
                // A pawn's four moves are given from its own side of the board.
                const int dx = op.type == Op::Pawn && colour ? -op.dx : op.dx;
                const int dy = op.type == Op::Pawn && colour ? -op.dy : op.dy;
                const int to = (((cb_file(from) + dx) & 7) << 3) | ((cb_rank(from) + dy) & 7);
                ok = step(*cur, g, from, to, 0);
            }
        }
        if (!ok) return Decoded::Damaged;
        ++moves;
    }
    // The record ended without the closing marker. What was read is kept.
    return Decoded::Damaged;
}

// The language byte of a classic comment, as the short code ChessBase users know it by.
std::string nation_language(unsigned code) {
    switch (code) {
        case 42: return "EN"; case 43: return "ES"; case 49: return "FR"; case 53: return "DE";
        case 70: return "IT"; case 103: return "NL"; case 117: return "PT";
        default: return "";
    }
}

// When a move carries the same comment in several languages, each one is marked so they can be told apart.
void label_languages(Game& g) {
    for (Note& n : g.notes) {
        std::string first;
        bool mixed = false;
        for (const auto* list : {&n.before, &n.after})
            for (const Text& t : *list) {
                if (t.lang.empty()) continue;
                if (first.empty()) first = t.lang; else if (t.lang != first) mixed = true;
            }
        if (!mixed) continue;
        for (auto* list : {&n.before, &n.after})
            for (Text& t : *list) if (!t.lang.empty()) t.s = t.lang + ": " + t.s;
    }
}

// ChessBase shows a handful of characters in comments as chess pieces and evaluation signs, with a font of its own.
// Anywhere else they are currency and section signs, so they are spelled out: "Â¤f3" becomes "Nf3".
std::string spell_figurines(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == 0xC2 && i + 1 < in.size()) {
            const char* r = nullptr;
            switch (static_cast<unsigned char>(in[i + 1])) {
                case 0xA2: r = "K"; break; case 0xA3: r = "Q"; break; case 0xA4: r = "N"; break;
                case 0xA5: r = "B"; break; case 0xA6: r = "R"; break; case 0xA7: r = "P"; break;
                case 0xB1: r = "+/-"; break; case 0xB2: r = "+/="; break; case 0xB3: r = "=/+"; break; case 0xB5: r = "-/+"; break;
                default: break;
            }
            if (r) { out += r; ++i; continue; }
        }
        // The same pieces as private-use characters U+E024 to U+E029, which newer versions write.
        if (c == 0xEE && i + 2 < in.size() && static_cast<unsigned char>(in[i + 1]) == 0x80) {
            const unsigned char k = static_cast<unsigned char>(in[i + 2]);
            if (k >= 0xA4 && k <= 0xA9) { out += "KQRBNP"[k - 0xA4]; i += 2; continue; }
        }
        out += in[i];
    }
    return out;
}

std::string comment_utf8(const uint8_t* p, size_t n, Cp cp) {
    // Byte 9e marks "show a diagram here" in a code-page comment, and newer versions write "[#]" for it. Neither is text.
    std::vector<uint8_t> clean;
    if (!valid_utf8(p, n)) {
        clean.assign(p, p + n);
        clean.erase(std::remove(clean.begin(), clean.end(), uint8_t(0x9e)), clean.end());
        p = clean.data();
        n = clean.size();
    }
    std::string s = spell_figurines(to_utf8(p, n, cp));
    for (size_t at; (at = s.find("[#]")) != std::string::npos;) s.erase(at, 3);
    return trim(s);
}

// Reads the annotation record of one game (.cba) into the notes of g.
void annotations_classic(const uint8_t* a, size_t n, Game& g, Cp cp, CbReport& rep) {
    if (n < 14) return;
    std::vector<std::string> main_eval;   // evaluations of the main line that came as one list
    for (size_t i = 14; i + 6 <= n;) {
        int pos = int(be(a + i, 3));
        if (pos & 0x800000) pos -= 0x1000000;
        const unsigned type = a[i + 3];
        const size_t size = size_t(be(a + i + 4, 2));
        if (size < 6 || size > n - i) break;
        const uint8_t* d = a + i + 6;
        const size_t len = size - 6;
        i += size;
        // Positions count the moves in the order the move file stores them, which is the order the nodes were made.
        const int node = pos + 1;
        if (node < 0 || size_t(node) >= g.nodes.size()) { ++rep.lost["notes on moves that could not be read"]; continue; }
        switch (type) {
            case 0x02: case 0x82: {
                if (len < 2) break;
                Text t{nation_language(d[1]), comment_utf8(d + 2, len - 2, cp)};
                if (t.s.empty()) break;
                Note& nt = g.note(node);
                (type == 0x82 && node > 0 ? nt.before : nt.after).push_back(std::move(t));
                break;
            }
            case 0x03: {
                Note& nt = g.note(node);
                for (size_t k = 0; k < len && k < 3; ++k) nt.nag[k] = d[k];
                break;
            }
            case 0x04: add_squares(g.note(node), d, len); break;
            case 0x05: add_arrows(g.note(node), d, len); break;
            case 0x07: if (len >= 3 && node > 0) g.note(node).emt = hms(d[0], d[1], d[2]); break;
            case 0x09:
                // Only the time and the points of a classic training question are understood; its text is not.
                if (len >= 11 && node > 0) {
                    place_quiz(g, node, le32s(d + 5), le16s(d + 9), "", rep);
                    ++rep.lost["text of training questions (classic format)"];
                }
                break;
            case 0x21:
                if (len >= 6 && node > 0) g.note(node).eval = eval_text(le16s(d), le16s(d + 2));
                break;
            case 0x22: if (len >= 4) g.cb_medals |= uint32_t(be(d, 4)) & 0xFFFF; break;
            case 0x24:
                if (len >= 33) {
                    int32_t init[3], inc[3];
                    int moves[3], kind[3];
                    for (int s = 0; s < 3; ++s) {
                        init[s] = int32_t(be(d + s * 11, 4));
                        inc[s] = int32_t(be(d + s * 11 + 4, 4));
                        moves[s] = int(be(d + s * 11 + 8, 2));
                        kind[s] = d[s * 11 + 10];
                    }
                    g.tag("TimeControl", time_control(init, inc, moves, kind));
                }
                break;
            case 0x26:
                if (len >= 2) {
                    const size_t count = std::min<size_t>(size_t(be(d, 2)), (len - 2) / 4);
                    for (size_t k = 0; k < count; ++k) {
                        const uint8_t* e = d + 2 + k * 4;
                        main_eval.push_back(e[0] == 0xff ? std::string() : eval_text(int16_t(be(e + 2, 2)), e[0]));
                    }
                }
                break;
            case 0x16: case 0x17: break;   // the clocks at the end of the game; the time control tag covers their use
            case 0x08: case 0x1a: break;   // nobody knows what these two hold
            case 0x10: case 0x11: case 0x20: case 0x25: ++rep.lost["sound, pictures and video"]; break;
            case 0x13: {
                // A quoted game: only the two names at its start are understood. They are kept as a comment.
                std::string name[2];
                size_t at = 6;
                for (std::string& s : name) {
                    if (at >= len) break;
                    const size_t l = d[at];
                    if (at + 1 + l > len) break;
                    s = trim(to_utf8(d + at + 1, l, cp));
                    if (const size_t comma = s.find(','); comma != std::string::npos && comma + 1 < s.size() && s[comma + 1] != ' ') s.insert(comma + 1, " ");
                    at += 1 + l + 1;
                }
                if (!name[0].empty() && !name[1].empty()) g.note(node).after.push_back(Text{"", name[0] + " - " + name[1]});
                ++rep.lost["moves of games quoted inside a comment"];
                break;
            }
            case 0x14: case 0x15: ++rep.lost["pawn structure and piece path marks"]; break;
            case 0x18: ++rep.lost["critical position marks"]; break;
            case 0x19: ++rep.lost["correspondence move data"]; break;
            case 0x1c:
                // A web link: a 16-bit size, then the address with a length byte in front of it.
                if (len >= 3 && size_t(3) + d[2] <= len) {
                    const std::string url = trim(to_utf8(d + 3, d[2], cp));
                    if (!url.empty()) g.note(node).after.push_back(Text{"", url});
                }
                break;
            case 0x23: ++rep.lost["variation colours"]; break;
            default: ++rep.lost["annotations of an unknown kind"]; break;
        }
    }
    // The list has one entry for the start position and one for each main-line move.
    int node = g.nodes[0].first;
    for (size_t k = 1; k < main_eval.size() && node >= 0; ++k, node = g.nodes[size_t(node)].first) {
        if (main_eval[k].empty()) continue;
        Note& nt = g.note(node);
        if (nt.eval.empty()) nt.eval = main_eval[k];
    }
}

// Players, tournaments, annotators, sources and teams each live in a file of fixed-size records, numbered from 0.
// The records also form a search tree; reading by number does not need it.
class Entities {
public:
    bool load(const fs::path& p) {
        DiskFile f;
        if (!f.open(p) || !f.all(d_, uint64_t(1) << 31) || d_.size() < 28) return false;
        const uint64_t extra = le(d_.data() + 0x18, 4);
        head_ = 28 + (extra <= 4 ? size_t(extra) : 0);
        rec_ = size_t(le(d_.data() + 0x0c, 4)) + 9;
        return rec_ > 9 && rec_ < 4096;
    }
    // The data of record id (after the 9 bytes of tree links), or null.
    const uint8_t* get(uint64_t id, size_t need) const {
        if (rec_ == 0 || need + 9 > rec_) return nullptr;
        const uint64_t off = head_ + id * rec_;
        if (off + rec_ > d_.size()) return nullptr;
        if (le32s(d_.data() + off) == -999) return nullptr;   // a deleted record
        return d_.data() + off + 9;
    }
    size_t records() const { return rec_ ? (d_.size() - std::min(d_.size(), head_)) / rec_ : 0; }

private:
    std::vector<uint8_t> d_;
    size_t head_ = 0, rec_ = 0;
};

// Guesses the code page from the player names. In a Cyrillic database nearly every letter of a name is a high
// byte; in a Western one only the odd accented letter is.
Cp guess_code_page(const Entities& players) {
    uint64_t high = 0, ascii = 0;
    const size_t n = std::min<size_t>(players.records(), 20000);
    for (size_t id = 0; id < n; ++id) {
        const uint8_t* p = players.get(id, 50);
        if (!p) continue;
        size_t len = 0;
        while (len < 30 && p[len]) ++len;
        if (valid_utf8(p, len)) { for (size_t i = 0; i < len; ++i) if (p[i] < 0x80 && ((p[i] | 32) >= 'a' && (p[i] | 32) <= 'z')) ++ascii; continue; }
        for (size_t i = 0; i < len; ++i) {
            if (p[i] >= 0xC0) ++high;
            else if ((p[i] | 32) >= 'a' && (p[i] | 32) <= 'z') ++ascii;
        }
    }
    return high > ascii && high > 20 ? Cp::W1251 : Cp::W1252;
}

Cp code_page_option(const std::string& s, bool& is_auto) {
    is_auto = false;
    if (s == "1251") return Cp::W1251;
    if (s == "1250") return Cp::W1250;
    if (s == "1252") return Cp::W1252;
    is_auto = true;
    return Cp::W1252;
}
const char* code_page_name(Cp cp) { return cp == Cp::W1251 ? "windows-1251" : cp == Cp::W1250 ? "windows-1250" : "windows-1252"; }

std::string round_text(unsigned round, unsigned sub) {
    if (!round && !sub) return "";
    std::string s = std::to_string(round);
    if (sub) s += "." + std::to_string(sub);
    return s;
}

bool import_classic(const fs::path& main, GameSink& sink, const CbOptions& opt, CbReport& rep, std::string& err,
                    const CbProgress& progress) {
    auto files = siblings(main);
    DiskFile h, moves, notes, extra;
    if (!h.open(main) || h.size() < 46) { err = "The .cbh file could not be read."; return false; }
    if (!files.count(".cbg") || !moves.open(files[".cbg"])) { err = "The move file (.cbg) that belongs to this database is missing. All files of the database must be in the same folder."; return false; }
    Entities players, tournaments, annotators, sources, teams;
    if (!files.count(".cbp") || !players.load(files[".cbp"])) { err = "The player file (.cbp) that belongs to this database is missing."; return false; }
    if (files.count(".cbt")) tournaments.load(files[".cbt"]);
    if (files.count(".cbc")) annotators.load(files[".cbc"]);
    if (files.count(".cbs")) sources.load(files[".cbs"]);
    if (files.count(".cbe")) teams.load(files[".cbe"]);
    if (files.count(".cba")) notes.open(files[".cba"]);
    size_t extra_rec = 0;
    if (files.count(".cbj") && extra.open(files[".cbj"]) && extra.size() >= 32) {
        uint8_t hd[32];
        if (extra.read(0, 32, hd)) extra_rec = size_t(le(hd + 4, 4));
        if (extra_rec < 8 || extra_rec > 4096) extra_rec = 0;
    }

    bool auto_cp = false;
    Cp cp = code_page_option(opt.encoding, auto_cp);
    if (auto_cp) cp = guess_code_page(players);
    rep.format = "CBH";
    rep.encoding = code_page_name(cp);

    const uint64_t total = h.size() / 46 - 1;
    rep.records = total;
    std::vector<uint8_t> block, rec, ann;
    const uint64_t CHUNK = 4096;
    for (uint64_t first = 1; first <= total; first += CHUNK) {
        const uint64_t count = std::min<uint64_t>(CHUNK, total - first + 1);
        if (!h.read(first * 46, size_t(count * 46), block)) break;
        if (progress) progress(first - 1, total, false);
        for (uint64_t k = 0; k < count; ++k) {
            const uint8_t* r = block.data() + k * 46;
            const uint64_t id = first + k;
            if (!(r[0] & 1)) continue;                       // an empty slot
            if (r[0] & 2) { ++rep.texts; continue; }         // a database text, not a game
            if ((r[0] & 0x80) && !opt.keep_deleted) { ++rep.deleted; continue; }

            // The offsets first, then the stored moves and notes: an update can tell from those bytes that it knows the game.
            uint64_t move_off = be(r + 1, 4), note_off = be(r + 5, 4);
            uint8_t j[46];
            const bool has_extra = extra_rec && extra.read(32 + extra_rec * (id - 1), std::min<size_t>(extra_rec, sizeof j), j);
            if (has_extra) {
                // Files past 4 GB keep the real offsets here; the header only has room for 32 bits.
                if (extra_rec >= 38 && moves.size() > 0xFFFFFFFFull && be(j + 0x1e, 8)) move_off = be(j + 0x1e, 8);
                if (extra_rec >= 20 && notes.size() > 0xFFFFFFFFull && be(j + 0x0c, 8)) note_off = be(j + 0x0c, 8);
            }
            uint8_t head[4], ah[14];
            bool has_moves = false, has_notes = false;
            if (moves.read(move_off, 4, head)) {
                const size_t len = size_t(be(head + 1, 3));
                has_moves = len >= 4 && moves.read(move_off, len, rec);
            }
            if (note_off && notes.is_open() && notes.read(note_off, 14, ah)) {
                const size_t len = size_t(be(ah + 10, 4));
                has_notes = len >= 14 && len <= (size_t(64) << 20) && notes.read(note_off, len, ann);
            }
            const uint64_t stored = stored_hash(id, has_moves ? &rec : nullptr, 0, has_notes ? &ann : nullptr, 0, r[0x1b], cp);
            if (sink.unchanged(stored)) continue;

            Game g;
            CbReport one;
            if (const uint8_t* p = players.get(be(r + 0x09, 3), 50)) g.white = player_name(field(p, 30, cp), field(p + 30, 20, cp));
            if (const uint8_t* p = players.get(be(r + 0x0c, 3), 50)) g.black = player_name(field(p, 30, cp), field(p + 30, 20, cp));
            g.date = pgn_date(uint32_t(be(r + 0x18, 3)));
            g.result = result_text(r[0x1b]);
            g.round = round_text(r[0x1d], r[0x1e]);
            g.cb_medals = uint32_t(be(r + 0x25, 2));
            const unsigned eco = unsigned(be(r + 0x23, 2));
            g.tag("ECO", eco_code(eco));
            if (const unsigned e = unsigned(be(r + 0x1f, 2))) g.tag("WhiteElo", std::to_string(e));
            if (const unsigned e = unsigned(be(r + 0x21, 2))) g.tag("BlackElo", std::to_string(e));
            if (const uint8_t* p = annotators.get(be(r + 0x12, 3), 45)) g.tag("Annotator", trim(field(p, 45, cp)));
            if (const uint8_t* p = tournaments.get(be(r + 0x0f, 3), 0x52)) {
                g.event = trim(field(p, 40, cp));
                g.site = trim(field(p + 0x28, 30, cp));
                g.tag("EventDate", pgn_date(uint32_t(le(p + 0x46, 4))));
                g.tag("EventType", event_type(p[0x4a]));
                if (p[0x50]) g.tag("EventRounds", std::to_string(p[0x50]));
                if (p[0x4e]) g.tag("EventCategory", std::to_string(p[0x4e]));
            }
            if (const uint8_t* p = sources.get(be(r + 0x15, 3), 0x33)) {
                g.tag("SourceTitle", trim(field(p, 25, cp)));
                g.tag("Source", trim(field(p + 0x19, 16, cp)));
                g.tag("SourceDate", pgn_date(uint32_t(le(p + 0x29, 4))));
            }
            if (has_extra) {
                for (int side = 0; side < 2; ++side) {
                    const int32_t team = int32_t(uint32_t(be(j + side * 4, 4)));
                    const uint8_t* p = team >= 0 ? teams.get(uint64_t(team), 0x37) : nullptr;
                    if (!p) continue;
                    std::string name = trim(field(p, 45, cp));
                    if (const int32_t no = le32s(p + 0x2d); no > 0 && !name.empty()) name += " " + std::to_string(no);
                    g.tag(side ? "BlackTeam" : "WhiteTeam", name);
                }
            }

            const Decoded d = has_moves ? decode_classic(rec.data(), rec.size(), g) : Decoded::Damaged;
            if (d == Decoded::Unknown) ++one.unreadable;
            else if (d == Decoded::Damaged) ++one.damaged;
            if (!g.fen.empty()) ++one.setups;
            if (g.chess960) ++one.chess960;
            if (has_notes) annotations_classic(ann.data(), ann.size(), g, cp, one);
            label_languages(g);
            if (!sink.add(g, id, stored, one)) { err = "Writing the PGN file failed (is the disk full?)."; return false; }
        }
    }
    if (progress) progress(total, total, false);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// The newer format (.2cbh), written by ChessBase 17 and later
// ---------------------------------------------------------------------------------------------------------------

// A move is one 16-bit word. ChessBase numbered every move a piece can make on an empty board, with every piece it
// could capture there and every piece a pawn could turn into, and a word is a number from that list. The same word
// means the same move in any position, so the list is built once.
struct Word {
    uint8_t from = 0, to = 0;   // ChessBase squares
    uint8_t promo = 0;          // 0 queen, 1 rook, 2 bishop, 3 knight (the order step() takes)
    uint8_t valid = 0;
};

constexpr unsigned FIRST_CASTLING = 0xB129, FIRST_960_CASTLING = 0xB12D, FIRST_PLACEMENT = 0xC02D, LAST_PLACEMENT = 0xC30C;

std::vector<Word> build_words() {
    std::vector<Word> w(FIRST_CASTLING);
    unsigned i = 1;
    static const int KING[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};
    static const int KNIGHT_D[8][2] = {{-2, -1}, {-2, 1}, {2, -1}, {2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}};
    static const int BISHOP_D[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    static const int ROOK_D[4][2] = {{-1, 0}, {0, -1}, {1, 0}, {0, 1}};
    // the queen's directions are the bishop's four and then the rook's four
    static const int QUEEN_D[8][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}, {-1, 0}, {0, -1}, {1, 0}, {0, 1}};
    auto run = [&](const int d[][2], int count, bool slides) {
        for (int from = 0; from < 64; ++from)
            for (int k = 0; k < count; ++k)
                for (int step = 1; step <= (slides ? 7 : 1); ++step) {
                    const int f = cb_file(from) + d[k][0] * step, r = cb_rank(from) + d[k][1] * step;
                    if (f < 0 || f > 7 || r < 0 || r > 7) break;
                    // six words: the plain move, then the move capturing a queen, knight, bishop, rook, pawn
                    for (int c = 0; c < 6; ++c) w[i++] = Word{uint8_t(from), uint8_t(f * 8 + r), 0, 1};
                }
    };
    for (int colour = 0; colour < 2; ++colour) {
        run(KING, 8, false);
        run(QUEEN_D, 8, true);
        run(KNIGHT_D, 8, false);
        run(BISHOP_D, 4, true);
        run(ROOK_D, 4, true);
    }
    // Promotions are listed queen, knight, bishop, rook.
    static const uint8_t PROMO[4] = {0, 3, 2, 1};
    for (int colour = 0; colour < 2; ++colour) {
        const int dir = colour ? -1 : 1, start = colour ? 6 : 1, ep = colour ? 3 : 4, last = colour ? 1 : 6;
        for (int f = 0; f < 8; ++f)
            for (int r = 1; r <= 6; ++r) {
                const int from = f * 8 + r;
                if (r == start) {
                    w[i++] = Word{uint8_t(from), uint8_t(f * 8 + r + 2 * dir), 0, 1};
                    w[i++] = Word{uint8_t(from), uint8_t(f * 8 + r + dir), 0, 1};
                } else if (r == last) {
                    for (int p = 0; p < 4; ++p) w[i++] = Word{uint8_t(from), uint8_t(f * 8 + r + dir), PROMO[p], 1};
                } else {
                    w[i++] = Word{uint8_t(from), uint8_t(f * 8 + r + dir), 0, 1};
                }
                for (int df = -1; df <= 1; df += 2) {
                    if (f + df < 0 || f + df > 7) continue;
                    const uint8_t to = uint8_t((f + df) * 8 + r + dir);
                    if (r == last) {
                        for (int c = 0; c < 4; ++c) for (int p = 0; p < 4; ++p) w[i++] = Word{uint8_t(from), to, PROMO[p], 1};
                    } else {
                        const int n = r == ep ? 6 : 5;   // the sixth is the en passant capture
                        for (int c = 0; c < n; ++c) w[i++] = Word{uint8_t(from), to, 0, 1};
                    }
                }
            }
    }
    if (i != FIRST_CASTLING) w.clear();   // the list must end exactly where the castling words begin
    return w;
}
const std::vector<Word>& words() { static const std::vector<Word> t = build_words(); return t; }

// The start-position section of a game: the words between the fffb marker and the moves.
bool read_setup_v2(const std::vector<unsigned>& s, bool chess960, Game& g) {
    int8_t board[64] = {0};
    if (s.size() == 1) {
        // A Chess960 game from its numbered start position.
        if (s[0] > 959) return false;
        int8_t rank[8];
        chess960_rank(int(s[0]), rank);
        for (int f = 0; f < 8; ++f) {
            board[f] = rank[f];
            board[8 + f] = 6;
            board[48 + f] = int8_t(8 + 6);
            board[56 + f] = int8_t(8 + rank[f]);
        }
        g.fen = fen_of(board, false, "KQkq", -1, 1);
        g.chess960 = true;
        return true;
    }
    size_t at = 0;
    if (chess960 && !s.empty() && s[0] == 1000) at = 1;   // a Chess960 game that also starts from a set-up position
    if (s.size() < at + 3) return false;
    const int move_no = int(s[at]) ? int(s[at]) : 1;
    const bool black = (s[at + 1] & 0xff) == 1;
    const int ep = int(s[at + 1] >> 8);
    const unsigned rights = s[at + 2];
    static const int KIND[5] = {1, 2, 3, 4, 5};   // king, queen, knight, bishop, rook
    for (size_t i = at + 3; i < s.size(); ++i) {
        const unsigned v = s[i];
        if (v < FIRST_PLACEMENT || v > LAST_PLACEMENT) return false;
        unsigned k = v - FIRST_PLACEMENT;
        int colour, kind, sq;
        if (k < 640) { colour = int(k / 320); k %= 320; kind = KIND[k / 64]; sq = int(k % 64); }
        else { k -= 640; colour = int(k / 48); k %= 48; kind = 6; sq = int(k / 6) * 8 + int(k % 6) + 1; }
        board[int(to_engine(sq))] = int8_t(colour * 8 + kind);
    }
    std::string castling;
    if (rights & 2) castling += 'K';
    if (rights & 1) castling += 'Q';
    if (rights & 8) castling += 'k';
    if (rights & 4) castling += 'q';
    g.fen = fen_of(board, black, castling, ep >= 1 && ep <= 8 ? ep - 1 : -1, move_no);
    g.start_ply = (move_no - 1) * 2 + (black ? 1 : 0);
    g.chess960 = chess960;
    return true;
}

// Decodes the content of a game's move record. variant is the record's tag: 1 normal chess, 2 Chess960.
Decoded decode_v2(const uint8_t* c, size_t n, int variant, Game& g) {
    const auto& table = words();
    if (table.empty()) return Decoded::Unknown;
    const size_t count = n / 2;
    auto word = [&](size_t i) { return unsigned(le(c + i * 2, 2)); };
    size_t i = 0;
    if (i < count && word(i) == 0xfffb) {
        std::vector<unsigned> s;
        for (++i; i < count && word(i) != 0xfffc; ++i) s.push_back(word(i));
        if (!read_setup_v2(s, variant == 2, g)) return Decoded::Damaged;
    }
    if (i >= count || word(i) != 0xfffc) return Decoded::Damaged;
    ++i;

    struct Branch { Position pos; int node; };
    Position pos;
    if (!pos.set_fen(g.fen.empty() ? Position::START_FEN : g.fen)) return Decoded::Damaged;
    int node = 0;
    std::vector<std::unique_ptr<Branch>> stack;
    Move last_move;        // the move just made, so the position before it can be found again
    bool last_null = false;
    int last_parent = -1;

    for (; i < count; ++i) {
        const unsigned v = word(i);
        if (v == 0xffff) {
            // End of the line. The next move is the next alternative at the most recent branching point.
            if (stack.empty()) return Decoded::Ok;
            pos = stack.back()->pos;
            node = stack.back()->node;
            stack.pop_back();
            last_parent = -1;
            continue;
        }
        if (v == 0xfffd) {
            // The move just made has another alternative stored later: remember the position it was made from.
            if (last_parent < 0 || stack.size() >= MAX_DEPTH * 4) return Decoded::Damaged;
            auto b = std::make_unique<Branch>(Branch{pos, last_parent});
            if (last_null) b->pos.undo_null_move(); else b->pos.undo_move(last_move);
            stack.push_back(std::move(b));
            continue;
        }
        if (g.nodes.size() >= MAX_NODES) return Decoded::Damaged;
        std::string san;
        bool ok = false;
        last_null = false;
        if (v == 0xfffa) {
            // A null move is undone on a copy later, so it is made with a state that lives in the position.
            ok = play_null(pos);
            san = "--";
            last_null = true;
        } else if (v >= FIRST_CASTLING && v < FIRST_PLACEMENT) {
            const unsigned k = v < FIRST_960_CASTLING ? v - FIRST_CASTLING : (v - FIRST_960_CASTLING) % 4;
            // in order: White O-O-O, White O-O, Black O-O-O, Black O-O
            if ((k >= 2) == (pos.side_to_move() == BLACK)) ok = play_castle(pos, k % 2 == 1, san, &last_move);
        } else if (v >= 1 && v < FIRST_CASTLING && table[v].valid) {
            static const PieceType PROMO[4] = {QUEEN, ROOK, BISHOP, KNIGHT};
            ok = play(pos, to_engine(table[v].from), to_engine(table[v].to), PROMO[table[v].promo], san, &last_move);
        }
        if (!ok) return Decoded::Damaged;
        last_parent = node;
        node = g.add(node, std::move(san));
    }
    return Decoded::Damaged;   // the stream ended without closing its last line
}

std::string small_language(int code) {
    switch (code) {
        case 0: return "EN"; case 1: return "DE"; case 2: return "FR"; case 3: return "ES"; case 4: return "IT";
        case 5: return "NL"; case 6: return "PT"; case 12: return "PL"; case 18: return "EL";
        default: return "";
    }
}

// The moves in the order a PGN lists them, which is how this format numbers the moves its annotations sit on.
void pgn_order(const Game& g, int id, bool with_alternatives, size_t depth, std::vector<int>& out) {
    while (id >= 0) {
        out.push_back(id);
        if (with_alternatives && depth + 1 < MAX_DEPTH)
            for (int alt = g.nodes[size_t(id)].next; alt >= 0; alt = g.nodes[size_t(alt)].next) pgn_order(g, alt, false, depth + 1, out);
        id = g.nodes[size_t(id)].first;
        with_alternatives = true;
    }
}

// A reader over a byte range that turns running off the end into a flag instead of a crash.
struct Bytes {
    const uint8_t* p;
    size_t n, at = 0;
    bool bad = false;
    const uint8_t* take(size_t k) {
        if (bad || k > n - at) { bad = true; return nullptr; }
        const uint8_t* r = p + at;
        at += k;
        return r;
    }
    int u8() { const uint8_t* r = take(1); return r ? r[0] : 0; }
    int i16() { const uint8_t* r = take(2); return r ? le16s(r) : 0; }
    int32_t i32() { const uint8_t* r = take(4); return r ? le32s(r) : 0; }
};

// A list inside a training question: texts, arrows and coloured squares. Returns the first text.
bool training_list(Bytes& b, Cp cp, std::string* text) {
    const int count = b.i16();
    if (b.bad || count < 0 || count > 64) return false;
    for (int k = 0; k < count; ++k) {
        const int kind = b.i16();
        const int32_t len = b.i32();
        if (b.bad || len < 0) return false;
        const uint8_t* d = b.take(size_t(len));
        if (!d) return false;
        if (kind == 0 && text && text->empty()) *text = comment_utf8(d, size_t(len), cp);
    }
    return true;
}

// Reads the content of a game's annotation record. Annotations here have no length in front of them, so one of a
// kind this reader cannot measure ends the reading for that game; what came before it is kept.
void annotations_v2(const uint8_t* c, size_t n, Game& g, Cp cp, CbReport& rep) {
    std::vector<int> order;
    pgn_order(g, g.nodes[0].first, true, 0, order);
    Bytes b{c, n};
    std::vector<std::string> main_eval;
    bool cut = false;
    while (!cut) {
        const int32_t pos = b.i32();
        if (b.bad || pos == 0x7fffffff) break;
        const int32_t count = b.i32();
        if (b.bad || count < 0 || count > 4096) break;
        int node = -1;
        if (pos == -1) node = 0;
        else if (pos >= 0 && size_t(pos) < order.size()) node = order[size_t(pos)];
        for (int32_t k = 0; k < count && !cut; ++k) {
            const int type = b.i16() & 0xffff;
            if (b.bad) { cut = true; break; }
            // Every case reads its bytes even when the move is unknown, to stay in step with the stream.
            switch (type) {
                case 0x02: case 0x82: {
                    b.i16();
                    const int lang = b.i16();
                    const int32_t len = b.i32();
                    const uint8_t* d = len >= 0 ? b.take(size_t(len)) : nullptr;
                    if (!d) { cut = true; break; }
                    Text t{small_language(lang), comment_utf8(d, size_t(len), cp)};
                    if (node < 0 || t.s.empty()) break;
                    Note& nt = g.note(node);
                    (type == 0x82 && node > 0 ? nt.before : nt.after).push_back(std::move(t));
                    break;
                }
                case 0x03: {
                    const uint8_t* d = b.take(3);
                    if (d && node >= 0) { Note& nt = g.note(node); for (int j = 0; j < 3; ++j) nt.nag[j] = d[j]; }
                    break;
                }
                case 0x04: case 0x05: case 0x15: {
                    const int32_t len = b.i32();
                    const uint8_t* d = len >= 0 ? b.take(size_t(len)) : nullptr;
                    if (!d) { cut = true; break; }
                    if (type == 0x15) { ++rep.lost["pawn structure and piece path marks"]; break; }
                    if (node < 0) break;
                    if (type == 0x04) add_squares(g.note(node), d, size_t(len)); else add_arrows(g.note(node), d, size_t(len));
                    break;
                }
                case 0x07: {
                    const uint8_t* d = b.take(4);
                    if (d && node > 0) g.note(node).emt = hms(d[3], d[2], d[1]);
                    break;
                }
                case 0x08: b.take(4); break;
                case 0x09: {
                    const uint8_t* head = b.take(6);
                    if (!head || head[2] != 1) { cut = true; break; }
                    const int32_t seconds = b.i32();
                    const int points = b.i16();
                    std::string question;
                    bool ok = training_list(b, cp, &question);
                    for (int j = 0; j < 3 && ok; ++j) ok = training_list(b, cp, nullptr);
                    const int solutions = ok ? b.u8() : 0;
                    for (int j = 0; j < solutions && ok; ++j) { b.take(4); ok = training_list(b, cp, nullptr); }
                    if (!ok || b.bad) { cut = true; break; }
                    if (node > 0) place_quiz(g, node, seconds, points, question, rep);
                    break;
                }
                case 0x14: b.take(1); ++rep.lost["pawn structure and piece path marks"]; break;
                case 0x16: case 0x17: b.take(4); break;   // the clocks at the end of the game
                case 0x18: b.take(1); ++rep.lost["critical position marks"]; break;
                case 0x21: {
                    const uint8_t* d = b.take(6);
                    if (d && node > 0 && (le16s(d + 2) == 0 || le16s(d + 2) == 1)) g.note(node).eval = eval_text(le16s(d), le16s(d + 2));
                    break;
                }
                case 0x22: { const uint8_t* d = b.take(4); if (d) g.cb_medals |= uint32_t(le(d, 4)) & 0xFFFF; break; }
                case 0x23: b.take(4); ++rep.lost["variation colours"]; break;
                case 0x24: {
                    const uint8_t* d = b.take(38);
                    if (!d) break;
                    int32_t init[3], inc[3];
                    int moves[3], kind[3];
                    for (int s = 0; s < 3; ++s) {
                        init[s] = le32s(d + 1 + s * 11);
                        inc[s] = le32s(d + 1 + s * 11 + 4);
                        moves[s] = le16s(d + 1 + s * 11 + 8);
                        kind[s] = d[1 + s * 11 + 10];
                    }
                    g.tag("TimeControl", time_control(init, inc, moves, kind));
                    break;
                }
                case 0x25: b.take(4); ++rep.lost["sound, pictures and video"]; break;
                case 0x26: {
                    b.take(1);
                    const int32_t len = b.i32();
                    const uint8_t* d = len >= 2 ? b.take(size_t(len)) : nullptr;
                    if (!d) { cut = true; break; }
                    const size_t entries = std::min<size_t>(size_t(le(d, 2)), (size_t(len) - 2) / 4);
                    for (size_t j = 0; j < entries; ++j) {
                        const uint8_t* e = d + 2 + j * 4;
                        main_eval.push_back(e[3] == 0 || e[3] == 1 ? eval_text(le16s(e), e[3]) : std::string());
                    }
                    break;
                }
                case 0x13: {
                    // A game quoted in a comment. Its players and event are kept as a comment; its moves are not.
                    b.take(1);
                    const int kind = b.i16();
                    b.take(7);
                    std::string name[6];   // white last and first name, black last and first name, site, event
                    for (std::string& s : name) {
                        const int len = b.u8();
                        const uint8_t* d = b.take(size_t(len));
                        if (d && len > 0) s = trim(to_utf8(d, size_t(len) - 1, cp));
                    }
                    const uint8_t* info = b.take(35);
                    b.take(44);
                    for (int j = 0; j < 2; ++j) { b.take(5); const int32_t len = b.i32(); if (len < 0 || !b.take(size_t(len))) b.bad = true; }
                    b.take(29);
                    const int32_t moves = b.i32();
                    if (b.bad || moves < 0 || !b.take(size_t(moves) * 5)) { cut = true; break; }
                    b.take(4);
                    if (b.bad) { cut = true; break; }
                    if (kind == 2) ++rep.lost["moves of games quoted inside a comment"];
                    if (node < 0) break;
                    std::string text = player_name(name[0], name[1]) + " - " + player_name(name[2], name[3]);
                    if (!name[5].empty()) text += ", " + name[5]; else if (!name[4].empty()) text += ", " + name[4];
                    if (const unsigned year = (unsigned(le(info, 4)) >> 9) & 4095) text += " " + std::to_string(year);
                    g.note(node).after.push_back(Text{"", text});
                    break;
                }
                case 0x1c: {
                    // A web link: the address, then a caption that is usually empty.
                    b.take(1);
                    std::string part[2];
                    for (std::string& s : part) {
                        const int32_t len = b.i32();
                        const uint8_t* d = len >= 0 ? b.take(size_t(len)) : nullptr;
                        if (!d) { b.bad = true; break; }
                        s = trim(to_utf8(d, size_t(len), cp));
                    }
                    if (b.bad) { cut = true; break; }
                    if (node >= 0 && !part[0].empty()) g.note(node).after.push_back(Text{"", part[1].empty() ? part[0] : part[1] + " " + part[0]});
                    break;
                }
                default:
                    // Video (20) and anything newer: their length is not known.
                    cut = true;
                    break;
            }
            if (b.bad) cut = true;
        }
    }
    if (cut) ++rep.lost["games whose notes stop at one this reader cannot measure (video and newer kinds)"];
    int node = g.nodes[0].first;
    for (size_t k = 1; k < main_eval.size() && node >= 0; ++k, node = g.nodes[size_t(node)].first) {
        if (main_eval[k].empty()) continue;
        Note& nt = g.note(node);
        if (nt.eval.empty()) nt.eval = main_eval[k];
    }
}

// Players, tournaments, sources and teams of a .2cbh database share one file. Entity number i of every kind sits
// in block i, each kind in a container of fixed size, so one seek finds any of them.
class Entities2 {
public:
    enum Kind { Player = 0, Tournament = 1, Source = 2, Team = 4 };

    bool open(const fs::path& p) {
        uint8_t h[8];
        if (!f_.open(p) || !f_.read(0, 8, h)) return false;
        head_ = be(h, 4);
        const uint64_t kinds = be(h + 4, 4);
        if (kinds < 5 || kinds > 32 || head_ < 8 + 20 * kinds || head_ > 65536) return false;
        std::vector<uint8_t> t;
        if (!f_.read(8, size_t(20 * kinds), t)) return false;
        uint64_t off = 0;
        for (uint64_t i = 0; i < kinds; ++i) {
            const uint64_t size = be(t.data() + 20 * i, 4);
            if (size < 4 || size > (1u << 20)) return false;
            offset_.push_back(off);
            size_.push_back(size);
            off += size;
        }
        block_ = off;
        return true;
    }

    // The record of one entity without its length word, or false when there is none.
    bool record(Kind kind, int64_t id, std::vector<uint8_t>& out) {
        if (id < 0 || size_t(kind) >= size_.size()) return false;
        const uint64_t off = head_ + uint64_t(id) * block_ + offset_[size_t(kind)];
        uint8_t l[4];
        if (!f_.read(off, 4, l)) return false;
        const uint64_t len = le(l, 4);
        if (len == 0 || len > size_[size_t(kind)] - 4) return false;
        return f_.read(off + 4, size_t(len), out);
    }

private:
    DiskFile f_;
    uint64_t head_ = 0, block_ = 0;
    std::vector<uint64_t> offset_, size_;
};

// A string in an entity record: a 32-bit length, then that many bytes.
std::string entity_string(Bytes& b, Cp cp) {
    const int32_t len = b.i32();
    const uint8_t* d = len >= 0 ? b.take(size_t(len)) : nullptr;
    if (!d) { b.bad = true; return ""; }
    return trim(to_utf8(d, size_t(len), cp));
}

struct Tournament2 { std::string title, place, date, type; int rounds = 0, category = 0; };
struct Source2 { std::string title, publisher, date; };

bool import_v2(const fs::path& main, GameSink& sink, const CbOptions& opt, CbReport& rep, std::string& err,
               const CbProgress& progress) {
    auto files = siblings(main);
    DiskFile h, moves, notes;
    if (!h.open(main) || h.size() < 192) { err = "The .2cbh file could not be read."; return false; }
    if (!files.count(".2cbg") || !moves.open(files[".2cbg"])) { err = "The move file (.2cbg) that belongs to this database is missing. All files of the database must be in the same folder."; return false; }
    Entities2 ent;
    if (!files.count(".2lid") || !ent.open(files[".2lid"])) { err = "The name file (.2lid) that belongs to this database is missing."; return false; }
    if (files.count(".2cba")) notes.open(files[".2cba"]);

    bool auto_cp = false;
    const Cp cp = code_page_option(opt.encoding, auto_cp);   // names here are UTF-8; only old comments may not be
    rep.format = "2CBH";
    rep.encoding = code_page_name(cp);

    // Names repeat from game to game, so each one is read from the file once.
    std::unordered_map<int64_t, std::string> player_cache, team_cache;
    std::unordered_map<int64_t, Tournament2> tournament_cache;
    std::unordered_map<int64_t, Source2> source_cache;
    std::vector<uint8_t> buf;
    auto player = [&](int64_t id) -> const std::string& {
        auto it = player_cache.find(id);
        if (it != player_cache.end()) return it->second;
        std::string name;
        if (ent.record(Entities2::Player, id, buf)) {
            Bytes b{buf.data(), buf.size()};
            const std::string last = entity_string(b, cp), first = entity_string(b, cp);
            name = player_name(last, first);
        }
        return player_cache.emplace(id, std::move(name)).first->second;
    };
    auto tournament = [&](int64_t id) -> const Tournament2& {
        auto it = tournament_cache.find(id);
        if (it != tournament_cache.end()) return it->second;
        Tournament2 t;
        if (ent.record(Entities2::Tournament, id, buf)) {
            Bytes b{buf.data(), buf.size()};
            t.place = entity_string(b, cp);   // the place comes before the title
            t.title = entity_string(b, cp);
            if (const uint8_t* tail = b.take(11)) {
                t.date = pgn_date(uint32_t(le(tail, 4)));
                t.type = event_type(tail[4]);
                t.category = tail[8];
                t.rounds = tail[10];
            }
        }
        return tournament_cache.emplace(id, std::move(t)).first->second;
    };
    auto source = [&](int64_t id) -> const Source2& {
        auto it = source_cache.find(id);
        if (it != source_cache.end()) return it->second;
        Source2 s;
        if (ent.record(Entities2::Source, id, buf)) {
            Bytes b{buf.data(), buf.size()};
            s.title = entity_string(b, cp);
            s.publisher = entity_string(b, cp);
            if (const uint8_t* d = b.take(4)) s.date = pgn_date(uint32_t(le(d, 4)));
        }
        return source_cache.emplace(id, std::move(s)).first->second;
    };
    auto team = [&](int64_t id) -> const std::string& {
        auto it = team_cache.find(id);
        if (it != team_cache.end()) return it->second;
        std::string name;
        if (ent.record(Entities2::Team, id, buf)) {
            Bytes b{buf.data(), buf.size()};
            name = entity_string(b, cp);
            if (const int no = b.u8(); no > 0 && !b.bad && !name.empty()) name += " " + std::to_string(no);
        }
        return team_cache.emplace(id, std::move(name)).first->second;
    };

    // A record of the move or annotation file: an 8-byte mark, two sizes, a checksum, a 2-byte tag, then the content.
    auto content = [&](DiskFile& f, uint64_t off, std::vector<uint8_t>& dst, int& tag) {
        static const uint8_t MARK[8] = {0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
        uint8_t hd[26];
        if (!f.is_open() || !f.read(off, 26, hd) || std::memcmp(hd, MARK, 8) != 0) return false;
        const int32_t size = le32s(hd + 8);
        if (size < 0 || size > (64 << 20)) return false;
        tag = hd[24] | (hd[25] << 8);
        return f.read(off + 26, size_t(size), dst);
    };

    const uint64_t total = h.size() / 192 - 1;
    rep.records = total;
    std::vector<uint8_t> block, rec, ann;
    const uint64_t CHUNK = 2048;
    for (uint64_t first = 1; first <= total; first += CHUNK) {
        const uint64_t count = std::min<uint64_t>(CHUNK, total - first + 1);
        if (!h.read(first * 192, size_t(count * 192), block)) break;
        if (progress) progress(first - 1, total, false);
        for (uint64_t k = 0; k < count; ++k) {
            const uint8_t* r = block.data() + k * 192;
            if (!(r[0] & 1)) continue;
            if (r[2] == 2) { ++rep.lost["analysis records"]; continue; }
            if (r[0] & 2) { ++rep.texts; continue; }
            if ((r[0] & 0x80) && !opt.keep_deleted) { ++rep.deleted; continue; }

            // The stored moves and notes first: an update can tell from those bytes that it knows the game.
            int moves_tag = 0, notes_tag = 0;
            const bool has_moves = content(moves, le(r + 0x08, 8), rec, moves_tag);
            const bool has_notes = content(notes, le(r + 0x10, 8), ann, notes_tag);
            const uint64_t stored = stored_hash(first + k, has_moves ? &rec : nullptr, moves_tag, has_notes ? &ann : nullptr, notes_tag, r[0x58], cp);
            if (sink.unchanged(stored)) continue;

            Game g;
            CbReport one;
            g.white = player(le64s(r + 0x18));
            g.black = player(le64s(r + 0x20));
            const Tournament2& t = tournament(le64s(r + 0x28));
            g.event = t.title;
            g.site = t.place;
            g.date = pgn_date(uint32_t(le(r + 0xbc, 4)));
            g.result = result_text(r[0x58]);
            g.round = round_text(unsigned(std::max(0, int(le16s(r + 0x5a)))), unsigned(std::max(0, int(le16s(r + 0x5c)))));
            g.cb_medals = uint32_t(le(r + 0x82, 2));
            g.tag("ECO", eco_code(unsigned(le(r + 0x80, 2))));
            if (const int e = le16s(r + 0x60); e > 0) g.tag("WhiteElo", std::to_string(e));
            if (const int e = le16s(r + 0x70); e > 0) g.tag("BlackElo", std::to_string(e));
            g.tag("Annotator", player(le64s(r + 0x30)));
            g.tag("EventDate", t.date);
            g.tag("EventType", t.type);
            if (t.rounds) g.tag("EventRounds", std::to_string(t.rounds));
            if (t.category) g.tag("EventCategory", std::to_string(t.category));
            const Source2& s = source(le64s(r + 0x38));
            g.tag("SourceTitle", s.title);
            g.tag("Source", s.publisher);
            g.tag("SourceDate", s.date);
            if (const int64_t id = le64s(r + 0x40); id >= 0) g.tag("WhiteTeam", team(id));
            if (const int64_t id = le64s(r + 0x48); id >= 0) g.tag("BlackTeam", team(id));

            Decoded d = Decoded::Damaged;
            if (has_moves) d = moves_tag == 1 || moves_tag == 2 ? decode_v2(rec.data(), rec.size(), moves_tag, g) : Decoded::Unknown;
            if (d == Decoded::Unknown) ++one.unreadable;
            else if (d == Decoded::Damaged) ++one.damaged;
            if (!g.fen.empty()) ++one.setups;
            if (g.chess960) ++one.chess960;

            if (has_notes && notes_tag == 0x2000) annotations_v2(ann.data(), ann.size(), g, cp, one);
            label_languages(g);
            if (!sink.add(g, first + k, stored, one)) { err = "Writing the PGN file failed (is the disk full?)."; return false; }
        }
    }
    if (progress) progress(total, total, false);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Archives (.cbv)
// ---------------------------------------------------------------------------------------------------------------

// A .cbv holds the files of one database in one file: an 8-byte header, a table with one 173-byte record per
// member, then each member's data as a run of blocks. A block is stored as it is, packed with an LZ scheme, packed
// with a Huffman code, or both, and says which in its first byte.

// The unpacked bytes of one member on their way to disk. An LZ block may copy from up to 4 KB back, also across
// blocks, so the tail of what was written stays in memory.
class Sink {
public:
    bool open(const fs::path& p) { out_.open(p, std::ios::binary | std::ios::trunc); return bool(out_); }
    void put(uint8_t b) { buf_.push_back(b); }
    void run(uint8_t b, size_t n) { buf_.insert(buf_.end(), n, b); }
    bool back(size_t distance, size_t len) {
        if (distance == 0 || distance > buf_.size()) return false;
        size_t from = buf_.size() - distance;
        for (size_t i = 0; i < len; ++i) buf_.push_back(buf_[from++]);   // may run into the bytes it is writing
        return true;
    }
    void append(const uint8_t* p, size_t n) { buf_.insert(buf_.end(), p, p + n); }
    // Called between blocks: writes out everything but the window.
    void settle() {
        const size_t KEEP = 8192;
        if (buf_.size() < (size_t(1) << 20)) return;
        const size_t n = buf_.size() - KEEP;
        out_.write(reinterpret_cast<const char*>(buf_.data()), std::streamsize(n));
        buf_.erase(buf_.begin(), buf_.begin() + std::ptrdiff_t(n));
    }
    bool close() {
        out_.write(reinterpret_cast<const char*>(buf_.data()), std::streamsize(buf_.size()));
        buf_.clear();
        out_.close();
        return !out_.fail();
    }

private:
    std::ofstream out_;
    std::vector<uint8_t> buf_;
};

// The LZ stream: groups of a 16-bit control word and up to sixteen tokens, the highest bit first. A 0 bit is a
// literal byte. A 1 bit is a coded token whose first byte splits into a high and a low half:
//   high 0   a run of (low + 3) copies of the next byte
//   high 1   a run of (low + 16 * b1 + 19) copies of b2
//   high 2   a copy of (b2 + 16) bytes from (16 * b1 + low + 3) back
//   else     a copy of (high) bytes from (16 * b1 + low + 3) back
// The stream ends where the input does; the unused bits of the last control word mean nothing.
bool unpack_lz(const uint8_t* in, size_t n, Sink& out) {
    size_t at = 0;
    while (at + 2 <= n) {
        const unsigned control = unsigned(le(in + at, 2));
        at += 2;
        for (int bit = 15; bit >= 0; --bit) {
            if (at >= n) return true;
            const uint8_t first = in[at++];
            if (!(control & (1u << bit))) { out.put(first); continue; }
            const unsigned high = first >> 4, low = first & 15;
            if (high == 0) {
                if (at >= n) return true;
                out.run(in[at++], low + 3);
            } else if (high == 1) {
                if (at + 1 >= n) return true;
                out.run(in[at + 1], low + (size_t(in[at]) << 4) + 0x13);
                at += 2;
            } else if (high == 2) {
                if (at + 1 >= n) return true;
                if (!out.back((size_t(in[at]) << 4) + low + 3, size_t(in[at + 1]) + 0x10)) return false;
                at += 2;
            } else {
                if (at >= n) return true;
                if (!out.back((size_t(in[at]) << 4) + low + 3, high)) return false;
                at += 1;
            }
        }
    }
    if (at < n) out.put(in[at]);   // a single byte left over is a last literal
    return true;
}

// The Huffman block: the unpacked length (16 bits, big-endian), a table with one entry for each of the 256 byte
// values (4 bits for the length of its code, then the code itself), and the codes. Nothing is byte-aligned.
bool unpack_huffman(const uint8_t* in, size_t n, std::vector<uint8_t>& out) {
    if (n < 2) return false;
    const size_t want = size_t(be(in, 2));
    const uint8_t* p = in + 2;
    const size_t bits = (n - 2) * 8;
    size_t at = 0;
    auto bit = [&]() { const int b = (p[at / 8] >> (7 - at % 8)) & 1; ++at; return b; };
    struct TreeNode { int child[2] = {-1, -1}; int value = -1; };
    std::vector<TreeNode> tree(1);
    for (int value = 0; value < 256; ++value) {
        if (at + 4 > bits) return false;
        int len = 0;
        for (int k = 0; k < 4; ++k) len = (len << 1) | bit();
        if (len == 0) continue;
        if (at + size_t(len) > bits) return false;
        int node = 0;
        for (int k = 0; k < len; ++k) {
            const int b = bit();
            if (tree[size_t(node)].value >= 0) return false;   // a code that runs through another one
            if (tree[size_t(node)].child[b] < 0) { tree[size_t(node)].child[b] = int(tree.size()); tree.emplace_back(); }
            node = tree[size_t(node)].child[b];
        }
        tree[size_t(node)].value = value;
    }
    out.clear();
    out.reserve(want);
    while (out.size() < want) {
        int node = 0;
        // a table with a single entry gives that byte a code of length 1; an empty code cannot occur
        while (tree[size_t(node)].value < 0) {
            if (at >= bits) return false;
            node = tree[size_t(node)].child[bit()];
            if (node < 0) return false;
        }
        if (node == 0) return false;
        out.push_back(uint8_t(tree[size_t(node)].value));
    }
    return true;
}

bool wanted_member(const std::string& ext) {
    static const char* const EXT[] = {".cbh", ".cbg", ".cba", ".cbp", ".cbt", ".cbc", ".cbs", ".cbe", ".cbj",
                                      ".2cbh", ".2cbg", ".2cba", ".2lid"};
    for (const char* e : EXT) if (ext == e) return true;
    return false;
}

bool unpack_archive(const fs::path& archive, const fs::path& dir, std::vector<fs::path>& written, fs::path& main_file,
                    std::string& err, const CbProgress& progress) {
    DiskFile f;
    uint8_t hd[8];
    if (!f.open(archive) || !f.read(0, 8, hd) || hd[0] != 0x08 || hd[1] != 0x00) { err = "This is not a ChessBase archive (.cbv)."; return false; }
    const size_t count = size_t(le(hd + 2, 2)), rec = hd[4];
    if (rec < 140) { err = "This ChessBase archive has a layout that is not supported."; return false; }
    std::vector<uint8_t> table;
    if (!f.read(8, count * rec, table)) { err = "The ChessBase archive is cut short."; return false; }

    struct Member { std::string name; uint64_t offset, packed; };
    std::vector<Member> members;
    uint64_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* r = table.data() + i * rec;
        size_t len = 0;
        while (len < 128 && r[len]) ++len;
        std::string name = to_utf8(r, len, Cp::W1252);
        // Only the database files at the top level are taken. A name with a folder in it is a picture or a text page,
        // and never becoming a path is also what keeps a hostile archive from writing outside the folder.
        if (name.empty() || name.find_first_of("\\/:") != std::string::npos || name == "." || name == "..") continue;
        if (!wanted_member(lower(u8(upath(name).extension())))) continue;
        Member m{name, le(r + 128, 4), le(r + 132, 4)};
        if (rec >= 173) {   // the 64-bit copies, which large archives need
            if (const uint64_t o = le(r + 149, 8)) m.offset = o;
            if (const uint64_t p = le(r + 157, 8)) m.packed = p;
        }
        if (m.offset > f.size() || m.packed > f.size() - m.offset) { err = "The ChessBase archive is cut short."; return false; }
        total += m.packed;
        members.push_back(std::move(m));
    }
    if (members.empty()) { err = "The archive holds no database files."; return false; }

    std::error_code ec;
    fs::create_directories(dir, ec);
    uint64_t done = 0;
    std::vector<uint8_t> block, stage;
    for (const Member& m : members) {
        const fs::path target = dir / upath(m.name);
        Sink sink;
        if (!sink.open(target)) { err = "A file could not be written while unpacking the archive."; return false; }
        written.push_back(target);
        for (uint64_t at = 0; at + 4 <= m.packed;) {
            uint8_t bh[4];
            if (!f.read(m.offset + at, 4, bh)) { err = "The ChessBase archive is cut short."; return false; }
            const size_t len = size_t(le(bh, 2));
            if (len == 0 || at + 4 + len > m.packed || !f.read(m.offset + at + 4, len, block)) { err = "The ChessBase archive is damaged."; return false; }
            at += 4 + len;
            const uint8_t* p = block.data() + 1;
            const size_t n = len - 1;
            bool ok = true;
            switch (block[0]) {
                case 0: sink.append(p, n); break;
                case 1: ok = unpack_lz(p, n, sink); break;
                case 2: ok = unpack_huffman(p, n, stage); if (ok) sink.append(stage.data(), stage.size()); break;
                case 3: ok = unpack_huffman(p, n, stage) && unpack_lz(stage.data(), stage.size(), sink); break;
                default: ok = false;
            }
            if (!ok) { err = "The ChessBase archive is damaged (a block could not be unpacked)."; return false; }
            sink.settle();
            if (progress) progress(done + at, total, true);
        }
        if (!sink.close()) { err = "A file could not be written while unpacking the archive (is the disk full?)."; return false; }
        done += m.packed;
        const std::string ext = lower(u8(target.extension()));
        if (ext == ".cbh" || ext == ".2cbh") main_file = target;
    }
    if (main_file.empty()) { err = "The archive holds no database header file."; return false; }
    return true;
}

void remove_unpacked(const std::vector<fs::path>& written, const fs::path& dir) {
    std::error_code ec;
    for (const fs::path& p : written) fs::remove(p, ec);
    fs::remove(dir, ec);   // only goes when it is empty
}

} // namespace

const char* cb_medal_name(int bit) { return bit >= 0 && bit < 16 ? MEDAL_OF_BIT[bit] : nullptr; }

bool cb_is_database(const std::string& path) {
    const std::string ext = lower(u8(upath(path).extension()));
    return ext == ".cbh" || ext == ".2cbh" || ext == ".cbv" || ext == ".cbz";
}

bool cbv_unpack(const std::string& archive, const std::string& dir, std::string& main_file, std::string& err,
                const CbProgress& progress) {
    std::vector<fs::path> written;
    fs::path main;
    if (!unpack_archive(upath(archive), upath(dir), written, main, err, progress)) {
        remove_unpacked(written, upath(dir));
        return false;
    }
    main_file = u8(main);
    return true;
}

bool cb_sync_source(const std::string& pgn, std::string& source) {
    int version = 0;
    return read_sync(upath(pgn + ".cbsync"), source, version, nullptr);
}

namespace {

// Deciphers a .cbz archive into the plain archive dst. The password is checked on the first eight bytes, before
// anything is written.
bool cbz_decipher(const fs::path& src, const fs::path& dst, const std::string& password, std::string& err, const CbProgress& progress) {
    uint8_t key[8];
    if (!cbz_key(password, key)) { err = CBZ_NEEDS_PASSWORD; return false; }
    std::ifstream in(src, std::ios::binary);
    if (!in) { err = "Cannot open the archive."; return false; }
    std::error_code ec;
    const uint64_t total = uint64_t(fs::file_size(src, ec));
    const Des des(key);
    std::vector<uint8_t> buf(1 << 20);
    std::ofstream out;
    uint64_t done = 0;
    while (in) {
        in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()));
        const size_t got = size_t(in.gcount());
        if (got == 0) break;
        // whole blocks only; a file that does not end on a block keeps its last bytes as they are
        for (size_t at = 0; at + 8 <= got; at += 8) des.decrypt(buf.data() + at);
        if (done == 0) {
            if (got < 8 || !cbv_header(buf.data())) { err = CBZ_WRONG_PASSWORD; return false; }
            out.open(dst, std::ios::binary | std::ios::trunc);
            if (!out) { err = "The archive could not be unpacked: the folder cannot be written."; return false; }
        }
        out.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(got));
        done += got;
        if (progress) progress(done, total, true);
    }
    if (done == 0) { err = CBZ_WRONG_PASSWORD; return false; }
    out.flush();
    if (!out) { out.close(); fs::remove(dst, ec); err = "The archive could not be unpacked: the disk is full or the folder cannot be written."; return false; }
    return true;
}

} // namespace

bool cb_import(const std::string& src, const std::string& dst, const CbOptions& opt, CbReport& rep, std::string& err,
               const CbProgress& progress) {
    rep = CbReport();
    fs::path main = upath(src);
    const fs::path target = upath(dst);
    std::string ext = lower(u8(main.extension()));
    if (ext != ".cbh" && ext != ".2cbh" && ext != ".cbv" && ext != ".cbz") { err = "Not a ChessBase database: choose the .cbh, .2cbh, .cbv or .cbz file."; return false; }
    if (ext == ".cbz" && opt.password.empty()) { err = CBZ_NEEDS_PASSWORD; return false; }
    if (lower(u8(target.extension())) != ".pgn") { err = "The output file must be a .pgn file."; return false; }

    // An update adds to the PGN of an earlier import. It needs the list of what that import wrote.
    std::error_code ec;
    const fs::path sync = upath(dst + ".cbsync"), sync_part = upath(dst + ".cbsync.part"), adding = upath(dst + ".adding");
    const bool update = opt.update && fs::exists(target, ec);
    // an earlier update that died while it added its games: take them out again, the list does not know them
    if (update) append_recover(target);
    Known known;
    std::string source;
    if (update) {
        int version = 0;
        if (!read_sync(sync, source, version, &known)) { err = "This PGN file has no record of an earlier ChessBase import, so nothing can be added to it."; return false; }
        rep.update = true;
    } else if (fs::exists(target, ec)) {
        err = "The output file already exists.";
        return false;
    }

    std::vector<fs::path> unpacked;
    const fs::path unpack_dir = upath(dst + ".unpack");
    const bool protected_archive = ext == ".cbz";
    const bool archive = ext == ".cbv" || protected_archive;
    if (archive) {
        fs::path inner, plain;
        if (protected_archive) {
            // the deciphered archive lives in the unpack folder only until its files are out
            fs::create_directories(unpack_dir, ec);
            plain = unpack_dir / "archive.cbv";
            if (!cbz_decipher(main, plain, opt.password, err, progress)) { fs::remove(plain, ec); fs::remove(unpack_dir, ec); return false; }
            main = plain;
        }
        const bool unpacked_ok = unpack_archive(main, unpack_dir, unpacked, inner, err, progress);
        if (protected_archive) fs::remove(plain, ec);
        if (!unpacked_ok) { remove_unpacked(unpacked, unpack_dir); return false; }
        main = inner;
        ext = lower(u8(main.extension()));
    }

    // New games go to their own file first. An update joins it to the PGN only when everything was read, so a
    // failed run leaves the earlier import exactly as it was.
    const fs::path fresh = update ? adding : target;
    bool ok = false, created = false, list_ok = false, list_new = false;
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        SyncWriter list(sync_part, sync, update ? &known : nullptr, src);
        created = bool(out);
        if (!update || source != src) list.begin();   // the list names the database, so a new path is written down too
        if (!out) err = "The PGN file could not be created.";
        else {
            GameSink sink(out, list, update ? &known : nullptr, rep);
            ok = ext == ".2cbh" ? import_v2(main, sink, opt, rep, err, progress) : import_classic(main, sink, opt, rep, err, progress);
        }
        if (ok) { out.flush(); if (!out) { ok = false; err = "Writing the PGN file failed (is the disk full?)."; } }
        list_ok = list.finish();
        list_new = list.begun();
    }
    // Without the new list the next update would bring the games of this one a second time, so they are not added.
    if (ok && update && !list_ok) { ok = false; err = "Writing the PGN file failed (is the disk full?)."; }
    if (archive) { remove_unpacked(unpacked, unpack_dir); rep.format = "CBV " + rep.format; }

    if (ok && update && rep.games > 0) {
        // Join the new games to the PGN. If that fails half way, the PGN is cut back to its old length.
        // The note written here (safefile.hpp) stays until the list of imported games is in place as well. A crash
        // before that makes the next open cut the PGN back, so the PGN and the list always describe the same games.
        const uint64_t before = fs::file_size(target, ec);
        bool joined = false;
        if (!ec && append_begin(target)) {
            std::ifstream in(adding, std::ios::binary);
            std::fstream pgn(target, std::ios::binary | std::ios::in | std::ios::out);
            if (in && pgn && !ec) {
                // games are separated by an empty line, whatever the file ended with
                char end[4] = {0, 0, 0, 0};
                const uint64_t tail = std::min<uint64_t>(before, 4);
                pgn.seekg(std::streamoff(before - tail));
                pgn.read(end, std::streamsize(tail));
                int line_ends = 0;
                for (uint64_t i = tail; i > 0 && (end[i - 1] == '\n' || end[i - 1] == '\r'); --i) line_ends += end[i - 1] == '\n';
                pgn.clear();
                pgn.seekp(0, std::ios::end);
                if (before > 0 && line_ends < 2) pgn << (line_ends == 1 ? "\n" : "\n\n");
                pgn << in.rdbuf();
                pgn.flush();
                joined = bool(pgn);
            }
        }
        if (!joined) {
            append_recover(target);
            fs::resize_file(target, before, ec);
            ok = false;
            err = "Adding the new games to the PGN file failed (is the disk full?).";
        }
    }
    if (update) fs::remove(adding, ec);
    if (!ok && created && !update) fs::remove(target, ec);   // a half-written file is worse than none

    // The list of what was written is only replaced once the PGN is complete.
    if (ok && list_ok && list_new) {
        std::string why;
        sync_file(sync_part);
        if (!replace_file(sync_part, sync, why)) { fs::remove(sync, ec); fs::rename(sync_part, sync, ec); }
    }
    fs::remove(sync_part, ec);
    if (update) append_end(target);
    return ok;
}

} // namespace rs::db

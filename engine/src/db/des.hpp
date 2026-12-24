// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// DES, the block cipher of FIPS 46-3, in the one mode ChessBase uses it: each block of eight bytes by itself (ECB).
// A password-protected archive (.cbz) is a .cbv archive enciphered this way from its first byte to its last.
//
// DES is long retired as protection and is here only to read such files. The scheme and the way the key is made
// from the password are as published in the cbvault project's notes on the archive format; no ChessBase code is
// involved.
#include <cstdint>
#include <string>

namespace rs::db {

class Des {
public:
    explicit Des(const uint8_t key[8]);
    void encrypt(uint8_t block[8]) const { crypt(block, false); }
    void decrypt(uint8_t block[8]) const { crypt(block, true); }

private:
    void crypt(uint8_t block[8], bool backwards) const;
    uint8_t keys_[16][8];   // the sixteen round keys, six bits in each byte
};

// The key of a .cbz archive for a password (given as UTF-8). ChessBase takes the password's bytes in the Windows
// code page, so a password whose characters all fit into Latin-1 is turned into those bytes first.
//   exactly 8 bytes    the bytes themselves
//   fewer              the password repeated until there are 8
//   more               folded: byte i goes into place i mod 8, which is doubled and then XORed with it
// False for an empty password.
bool cbz_key(const std::string& password, uint8_t key[8]);

// True when eight deciphered bytes look like the start of an archive (08 00, the number of files, AD 00 03 00).
// The format has no other check, so this is how a wrong password is told.
bool cbv_header(const uint8_t first[8]);

} // namespace rs::db

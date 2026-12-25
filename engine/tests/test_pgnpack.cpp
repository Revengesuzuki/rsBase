// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Tests for packed PGN files (src/db/unpack.cpp and src/db/pgnpack.cpp). The files below hold the nine games of plain(),
// packed by gzip, bzip2, zstd and zip. The last part damages them: whatever is still taken must have the right games.
//
//   test_pgnpack                     the tests
//   test_pgnpack <packed> <plain>    unpacks one file and compares it with what was packed
#include "../src/db/cbimport.hpp"
#include "../src/db/unpack.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

static int g_passed = 0, g_failed = 0;
#define CHECK(cond, msg) do { if (cond) g_passed++; else { g_failed++; std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; } } while (0)

static const char* const GZ =
    "1f8b0800000000000203cdd5416f82301407f0bb9fe21f4e5b944e0a543deca0d3c366a28b6ed9c178a850d1e86aa268d8967df7bd12b6548f982c1c28e59157f8f15ec36c70523a85f3b03d2ea068bed68933afcda6eb54c1e9ea8ddc4bbcbc4e4cac2f"
    "4d8c37b9601e674dcfc426bba38ee1e4f3b7559e34941fb2813e2df569a2bdad8c36701e4f52ef4e0d3cab749f27aac3714b0ff6dc265dd63c06154085e00ca3a58f5124e033f41621a44040b38c22b1194286b13bc6524030c49494d1d0a234738e42d0"
    "8ab5daacbc8b5b2e6eb92e0505ec82fbeb6aba5ee1a2b78a735744ef9aaba28c02ca0c41ce8e331a8865a27eae12747bc9eb8635541ccb2cf1ee4775b4cda567f205e80157317d8be95bccd1ee24370d3c492d2de5f47d9dae1ae86a7d56bc3beed25140"
    "c9f795ae14063ad9ae0f2bccf42e85442a93f9b7298c296df457dac4472270e333c6cc6731254ef86d71a6a38562f5ab9481a50c2ce5b9a7405ed0abdba2a1a50a4b6fbdcab7a8b098a2f44eac7e93b62c67abec56ac5c93b62d55bbe4d6ab7c8b762c64"
    "a7fc4ff07f5af4079289ed3bed070000";
static const char* const BZ2 =
    "425a683931415926535926fc7b2c000250df800010506fffe23e39de8a3fef9f7a40029dc6430103294d930a7a9a680f50340006800001cc00000000000000008a41a4a9b53da5334da903469a188d341a64d01ea08a2291b2691a1a000341a001a34191"
    "d6861bb0ccccccd50a88421008677be063c10858428841f6618208208370ee74610a21b181a30e8c3a3c4d587686e43858689a980a212308513ad0fab9ba9b8f03bda3b581ab03ada376a34187e6851ab67a5cd975af2b302492a2e303f4f81dc304e404"
    "a624213411146b73a492187174203151b54b6b1b2968339801291780f643c1ae0ac1b25e68901e69150c3b1a3932c3e46cc386ae8dd861942e8581f68f0bcee094216cf2b0e77961e742c356aca1a3ee61c9a395ecf7b61c21a90ba1286197bdc9b5f087"
    "4387de840e1a30ccc8351bb71e6606664726ce1c30c3e668f030d9cafdf1c4858d6b51999666e610a007c210ca128481084a484240e56019087618033217946a14433214431aab46aaadae4428e40d292fd2195e70f7084c887aa1993421ecf6b68303a4"
    "78d0a0eb21419421860610b947b9b068d5856e4302421e28674a885e703236a146e1a0c373574b857f10a21b2fe21890d0154c88581285a86f38d0fb42c0bc1a81543421fae517f88f33295430f22109a06d4ba1e2650e24250ff3a32848a6f709843910"
    "c086f4b21b10eb77357361d06cd1f93ad35a66ef7fe2ee48a70a1204df8f6580";
static const char* const ZST =
    "28b52ffd64ed067d0c004651392110b38e01bca85f120236ac4ca8959d95fac5bd142bb0b2041f89d117110000d18132002e002e009f4e67c5a7ebb90eae223dd39d2f22ab3865b4b39a5711a14c7e3737a30fd2f3ee2496e8226dbacbc774bc84f4ad33"
    "b8b0040feaf1686561bdbdb73088477a8bb1530d7b9cb7f26b7e94514549e9dbeb70f26667c827f0d3176448cfe0eb21021ac9d5b7f12973c10fa3f456122ec00c720bb5cfec104ccdd29ac3ace610e34c52d59c51740b5f617ecd1eedadf6850281705d"
    "d65a56adbf0273cb8f3152c0ed76ba61fcd065bbfbf7fbd396739ccedbf4e299db206a0eb43e7ce276174ba8315da624928816a6b4d018a0448864560772a94c0411300c1f99f8ff274596f610c5c6aeaccad43af80ddf0d9e380ef956a8e4d838fea9f0"
    "ea37ccdf9872fc2dba4c2397654a8fad61dd3dc5e87ce61c8159ef8d1c136c16dac00f0c278d2d76a975207d0c9e24427355b2405981d6af5782796a64f52f1d3653d308b6484e723b15438602b6f3ac2a6eb5fe0a02b2a51a945222cef39b12bef121e9"
    "9a0ec079b0ff91e50753f367bd";
static const char* const ZIP =
    "504b0304140000000800e582995d9289ed3b8e010000ed0700000d0000007375622f47616d65732e50474ecdd5416f82301407f0bb9fe21f4e5b944e0a543deca0d3c366a28b6ed9c178a850d1e86aa268d8967df7bd12b6548f982c1c28e59157f8f15e"
    "c36c70523a85f3b03d2ea068bed68933afcda6eb54c1e9ea8ddc4bbcbc4e4cac2f4d8c37b9601e674dcfc426bba38ee1e4f3b7559e34941fb2813e2df569a2bdad8c36701e4f52ef4e0d3cab749f27aac3714b0ff6dc265dd63c06154085e00ca3a58f51"
    "24e033f41621a44040b38c22b1194286b13bc6524030c49494d1d0a234738e42d08ab5daacbc8b5b2e6eb92e0505ec82fbeb6aba5ee1a2b78a735744ef9aaba28c02ca0c41ce8e331a8865a27eae12747bc9eb8635541ccb2cf1ee4775b4cda567f205e8"
    "0157317d8be95bccd1ee24370d3c492d2de5f47d9dae1ae86a7d56bc3beed25140c9f795ae14063ad9ae0f2bccf42e85442a93f9b7298c296df457dac4472270e333c6cc6731254ef86d71a6a38562f5ab9481a50c2ce5b9a7405ed0abdba2a1a50a4b6f"
    "bdcab7a8b098a2f44eac7e93b62c67abec56ac5c93b62d55bbe4d6ab7c8b762c64a7fc4ff07f5af407504b03040a0000000000b182995d05a6a1e50800000008000000080000006e6f74652e74787472656164206d650a504b01021e03140000000800e5"
    "82995d9289ed3b8e010000ed0700000d0000000000000001000000a481000000007375622f47616d65732e50474e504b01021e030a0000000000b182995d05a6a1e50800000008000000080000000000000001000000a481b90100006e6f74652e747874"
    "504b0506000000000200020071000000e70100000000";

static std::string plain(int games = 9) {
    static const char* const NAMES[4] = {"Kaya, Deniz", "Ivanov, Petr", "Novak, Jana", "Smith, Ann"};
    static const char* const LINES[3] = {"1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Bxc6 dxc6 5. O-O f6 6. d4 exd4 7. Nxd4 c5",
                                         "1. d4 d5 2. c4 e6 3. cxd5 exd5 4. e4 dxe4 5. d5 e3 6. d6 exf2+ 7. Ke2 fxg1=N+ 8. Ke1 cxd6",
                                         "1. c4 {the English [not a tag]} c5 2. Nc3 Nc6 3. g3 g6 (3... e6 4. Bg2) 4. Bg2 Bg7"};
    static const char* const RESULTS[3] = {"1-0", "0-1", "1/2-1/2"};
    std::ostringstream s;
    for (int i = 0; i < games; ++i)
        s << "[Event \"Club evening\"]\n[Site \"Ankara TUR\"]\n[Date \"2026.12." << (i + 1 < 10 ? "0" : "") << i + 1 << "\"]\n[Round \"" << i + 1 << "\"]\n[White \""
          << NAMES[i % 4] << "\"]\n[Black \"" << NAMES[(i * 3 + 1) % 4] << "\"]\n[Result \"" << RESULTS[i % 3] << "\"]\n\n" << LINES[i % 3] << ' ' << RESULTS[i % 3] << "\n\n";
    return s.str();
}

static std::string bytes(const char* hex) {
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    std::string s;
    for (; *hex; hex += 2) s += char(digit(hex[0]) * 16 + digit(hex[1]));
    return s;
}
static void save(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
static std::string u8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }
static bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

// A .zip archive with one file that is stored as it is; the checksum is the caller's
static std::string stored_zip(const std::string& name, const std::string& data, uint32_t crc, int flags = 0) {
    std::string s;
    auto put = [&](uint64_t v, int n) { for (int i = 0; i < n; ++i) s += char(uint8_t(v >> (8 * i))); };
    auto common = [&] { put(uint64_t(flags), 2); put(0, 2); put(0, 4); put(crc, 4); put(data.size(), 4); put(data.size(), 4); put(name.size(), 2); put(0, 2); };
    put(0x04034b50, 4); put(20, 2); common(); s += name; s += data;
    const size_t list = s.size();
    put(0x02014b50, 4); put(20, 2); put(20, 2); common(); put(0, 2); put(0, 2); put(0, 2); put(0, 4); put(0, 4); s += name;
    const size_t end = s.size();
    put(0x06054b50, 4); put(0, 4); put(1, 2); put(1, 2); put(end - list, 4); put(list, 4); put(0, 2);
    return s;
}
static uint32_t crc32(const std::string& s) {
    uint32_t v = ~0u;
    for (char c : s) { v ^= uint8_t(c); for (int k = 0; k < 8; ++k) v = v & 1 ? (v >> 1) ^ 0xEDB88320u : v >> 1; }
    return ~v;
}

static rs::db::CbReport rep;
static std::string err;
static bool import(const fs::path& src, const fs::path& dst, bool update = false) {
    std::error_code ec;
    if (!update) fs::remove(dst, ec);
    rs::db::CbOptions opt;
    opt.update = update;
    return rs::db::cb_import(u8(src), u8(dst), opt, rep, err);
}

static int compare(const fs::path& packed, const fs::path& with) {
    const std::string ext = u8(packed.extension());
    std::vector<rs::ZipEntry> files;
    std::unique_ptr<rs::ByteStream> in;
    if (ext == ".zip") { if (rs::zip_entries(packed, files, err) && !files.empty()) in = rs::zip_open(packed, files[0], err); }
    else in = rs::unpacked(rs::file_part(packed, 0, fs::file_size(packed)), ext == ".gz" ? rs::Packing::Gzip : ext == ".bz2" ? rs::Packing::Bzip2 : rs::Packing::Zstd);
    std::ifstream f(with, std::ios::binary);
    std::vector<uint8_t> a(100003), b(a.size());
    uint64_t at = 0;
    bool same = bool(in) && bool(f);
    while (same) {
        const size_t n = in->read(a.data(), a.size());
        f.read(reinterpret_cast<char*>(b.data()), std::streamsize(b.size()));
        same = size_t(f.gcount()) == n && std::equal(a.begin(), a.begin() + std::ptrdiff_t(n), b.begin()) && in->failed().empty();
        at += n;
        if (n < a.size()) break;
    }
    std::cout << u8(packed.filename()) << ": " << (same ? "the same " : "DIFFERENT after ") << at << " bytes " << err << (in ? in->failed() : "") << '\n';
    return same ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc == 3) return compare(argv[1], argv[2]);
    const fs::path dir = fs::temp_directory_path() / "rsbase_pgnpack_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string text = plain();
    const fs::path out = dir / "out.pgn";
    const std::pair<const char*, const char*> packed[] = {{"p.pgn.gz", GZ}, {"p.pgn.bz2", BZ2}, {"p.pgn.zst", ZST}, {"p.zip", ZIP}};

    // ----- what the usual programs packed -------------------------------------------------------------------------
    for (const auto& [name, hex] : packed) {
        save(dir / name, bytes(hex));
        const bool ok = import(dir / name, out);
        CHECK(ok && rep.games == 9 && slurp(out) == text, name << ": nine games, letter for letter " << err);
        CHECK(rs::db::cb_is_database(name), name << " is known by its extension");
    }
    CHECK(rep.format == "ZIP" && rep.lost["other files in the archive"] == 1, "the text file in the archive is reported");
    save(dir / "twice.gz", bytes(GZ) + bytes(GZ));
    CHECK(import(dir / "twice.gz", out) && rep.games == 18 && slurp(out) == text + text, "two packed files one behind the other");

    // ----- a later import of the same archive ------------------------------------------------------------------------
    {
        auto pack = [&](const std::string& pgn) { save(dir / "mine.zip", stored_zip("mine.pgn", pgn, crc32(pgn))); };
        pack(plain(4));
        CHECK(import(dir / "mine.zip", dir / "mine.pgn") && rep.games == 4, "four games at first");
        std::string crlf = "\xef\xbb\xbf";   // the same games and more, as a Windows program writes them
        for (char c : plain(9)) { if (c == '\n') crlf += '\r'; crlf += c; }
        pack(crlf);
        CHECK(import(dir / "mine.zip", dir / "mine.pgn", true) && rep.games == 5 && rep.known == 4 && slurp(dir / "mine.pgn") == text, "then the five new ones " << err);
        CHECK(import(dir / "mine.zip", dir / "mine.pgn", true) && rep.games == 0 && rep.known == 9 && slurp(dir / "mine.pgn") == text, "then none");
    }

    // ----- what cannot be taken ----------------------------------------------------------------------------------------
    save(dir / "bad.zip", stored_zip("a.pgn", text, 1));
    CHECK(!import(dir / "bad.zip", out) && has(err, "damaged") && !fs::exists(out), "a wrong checksum");
    save(dir / "locked.zip", stored_zip("a.pgn", text, crc32(text), 1));
    CHECK(!import(dir / "locked.zip", out) && has(err, "password"), "a password");
    save(dir / "other.zip", stored_zip("a.txt", text, crc32(text)));
    CHECK(!import(dir / "other.zip", out) && has(err, "no PGN"), "no PGN file in it");
    save(dir / "words.zip", stored_zip("a.pgn", "only words\n", crc32("only words\n")));
    CHECK(!import(dir / "words.zip", out) && has(err, "no games") && !fs::exists(out), "no games in it");
    save(dir / "none.zip", text);
    CHECK(!import(dir / "none.zip", out) && has(err, "could not be read"), "no archive at all");

    // ----- damaged files --------------------------------------------------------------------------------------------------
    {
        std::mt19937 rng(20261225);
        int taken = 0, wrong = 0;
        const int rounds = 4000;
        for (int round = 0; round < rounds; ++round) {
            const auto& [name, hex] = packed[round % 4];
            std::string b = bytes(hex);
            const size_t at = rng() % b.size();
            if (rng() % 4 == 0) b.resize(at);
            else for (unsigned k = 0, n = 1 + rng() % 3; k < n; ++k) { char& c = b[rng() % b.size()]; c = char(c ^ (1 << (rng() % 8))); }
            const fs::path p = dir / (std::string("hurt-") + name);
            save(p, b);
            if (import(p, out)) { ++taken; wrong += slurp(out) != text; }
        }
        CHECK(wrong == 0 && taken < rounds / 4, rounds << " damaged files: no wrong game (" << taken << " were hurt where it does not matter, " << wrong << " wrong)");
    }

    fs::remove_all(dir, ec);
    std::cout << "pgnpack: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}

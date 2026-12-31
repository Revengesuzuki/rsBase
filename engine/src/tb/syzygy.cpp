// Syzygy tablebase probing for rsengine.
//
// File format by Ronald de Man. The decoding below follows the well-known reference
// algorithm (as used by Stockfish's and Fathom's probers), adapted to rsengine's types.
// Files are read into 64-byte aligned memory on first access (the format's internal
// alignment rules assume an aligned base address); this works the same on Windows,
// Linux and macOS without platform-specific mmap code.

#include "syzygy.hpp"
#include "../core/movegen.hpp"
#include "../core/bitboard.hpp"
#include "../core/io.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace rs::Syzygy {

namespace {

constexpr int TBPIECES = 7;

enum WDLScore : int { WDLLoss = -2, WDLBlessedLoss = -1, WDLDraw = 0, WDLCursedWin = 1, WDLWin = 2 };
inline WDLScore operator-(WDLScore d) { return WDLScore(-int(d)); }

enum TBType { WDL, DTZ };
enum TBFlag { STM = 1, Mapped = 2, WinPlies = 4, LossPlies = 8, Wide = 16, SingleValue = 128 };
enum ProbeState { FAIL = 0, OK = 1, CHANGE_STM = -1, ZEROING_BEST_MOVE = 2 };

// ---------------------------------------------------------------- small helpers
// Squares are 0..63 with A1 = 0, as in rsengine. Pieces use the tablebase codes: PAWN..KING = 1..6, +8 for Black.
// These are the same values as in the Piece enum, but they are kept as plain ints because colours are flipped with
// XOR 8.
inline int sq_file(int s) { return s & 7; }
inline int sq_rank(int s) { return s >> 3; }
inline int flip_file(int s) { return s ^ 7; }
inline int flip_rank(int s) { return s ^ 56; }
inline int off_A1H8(int s) { return sq_rank(s) - sq_file(s); }
inline int map_to_queenside(int f) { return std::min(f, 7 - f); }

template<typename T> inline T read_le(const void* p) {
    T v; std::memcpy(&v, p, sizeof(T));
    // All supported targets (x86, ARM) are little-endian.
    return v;
}
template<typename T> inline T read_be(const void* p) {
    uint8_t b[sizeof(T)]; std::memcpy(b, p, sizeof(T));
    T v = 0;
    for (size_t i = 0; i < sizeof(T); ++i) v = T((v << 8) | b[i]);
    return v;
}

int MapPawns[64];
int MapB1H1H7[64];
int MapA1D1D4[64];
int MapKK[10][64];
int Binomial[6][64];
int LeadPawnIdx[6][64];
int LeadPawnsSize[6][4];
bool g_tables_initialized = false;

bool pawns_comp(int i, int j) { return MapPawns[i] < MapPawns[j]; }

using Sym = uint16_t;

struct LR {
    uint8_t lr[3];
    Sym left()  const { return Sym(((lr[1] & 0xF) << 8) | lr[0]); }
    Sym right() const { return Sym((lr[2] << 4) | (lr[1] >> 4)); }
};
static_assert(sizeof(LR) == 3, "LR must be 3 bytes");

struct SparseEntry { char block[4]; char offset[2]; };
static_assert(sizeof(SparseEntry) == 6, "SparseEntry must be 6 bytes");

// A table can be damaged or made to do harm, so every number in it is checked before it is used. Reading the header of
// such a file throws this, and a position whose value would lie outside the file counts as not in the tables.
struct Damaged {};
inline void check(bool ok) { if (!ok) throw Damaged(); }
constexpr int NO_VALUE = -1;

struct PairsData {
    uint8_t  flags = 0;
    uint8_t  maxSymLen = 0;
    uint8_t  minSymLen = 0;
    uint32_t numBlocks = 0;
    size_t   sizeofBlock = 0;
    size_t   span = 0;
    const uint8_t* lowestSym = nullptr;   // array of little-endian Sym
    const LR* btree = nullptr;
    const uint8_t* blockLength = nullptr; // array of little-endian uint16
    uint32_t blockLengthSize = 0;
    const SparseEntry* sparseIndex = nullptr;
    size_t   sparseIndexSize = 0;
    const uint8_t* data = nullptr;
    const uint8_t* end = nullptr;         // end of the file in memory
    std::vector<uint64_t> base64;
    std::vector<uint8_t>  symlen;
    int      pieces[TBPIECES] = {};
    uint64_t groupIdx[TBPIECES + 1] = {};
    int      groupLen[TBPIECES + 1] = {};
    uint16_t map_idx[4] = {};

    uint16_t block_len(uint32_t i) const { return read_le<uint16_t>(blockLength + 2 * size_t(i)); }
    Sym lowest(int i) const { return read_le<Sym>(lowestSym + 2 * size_t(i)); }
};

// Material signature: 4 bits for the count of each piece type of each colour
using MatKey = uint64_t;
inline MatKey material_key(const int cnt[2][7]) {
    MatKey k = 0;
    for (int c = 0; c < 2; ++c)
        for (int pt = 1; pt <= 6; ++pt)
            k |= MatKey(cnt[c][pt] & 0xF) << (4 * (c * 6 + pt - 1));
    return k;
}
MatKey material_key(const Position& pos) {
    int cnt[2][7] = {};
    for (int c = 0; c < 2; ++c)
        for (int pt = 1; pt <= 6; ++pt)
            cnt[c][pt] = Bitboards::popcount(pos.pieces(Color(c), PieceType(pt)));
    return material_key(cnt);
}

constexpr char PieceChar[] = " PNBRQK";

struct TBTableBase {
    std::atomic<bool> ready{false};
    std::unique_ptr<uint8_t[]> raw;  // owns the bytes of the file, with some slack for the alignment
    uint8_t* fileData = nullptr;     // start of the file data, aligned to 64 bytes
    const uint8_t* end = nullptr;    // its end
    uint8_t  material[16] = {};      // how many of each piece code the name has
    void need(const uint8_t* p, uint64_t n) const { check(p <= end && n <= uint64_t(end - p)); }
    bool     loaded = false;
    MatKey   key = 0, key2 = 0;
    int      pieceCount = 0;
    bool     hasPawns = false;
    bool     hasUniquePieces = false;
    uint8_t  pawnCount[2] = {};      // [leading colour, other colour]
    std::string name;                // e.g. "KRvK"
    std::string dir;                 // folder of the files
};

template<TBType Type>
struct TBTable : TBTableBase {
    static constexpr int Sides = (Type == WDL) ? 2 : 1;
    PairsData items[Sides][4];
    const uint8_t* map = nullptr;    // value maps of the DTZ table

    PairsData* get(int stm, int f) { return &items[stm % Sides][hasPawns ? f : 0]; }
};

// ---------------------------------------------------------------- reading the file header
template<TBType Type>
void set_groups(TBTable<Type>& e, PairsData* d, const int order[], int f) {
    int n = 0, firstLen = e.hasPawns ? 0 : e.hasUniquePieces ? 3 : 2;
    d->groupLen[n] = 1;
    for (int i = 1; i < e.pieceCount; ++i)
        if (--firstLen > 0 || d->pieces[i] == d->pieces[i - 1])
            d->groupLen[n]++;
        else
            d->groupLen[++n] = 1;
    d->groupLen[++n] = 0;

    bool pp = e.hasPawns && e.pawnCount[1];
    int next = pp ? 2 : 1;
    int freeSquares = 64 - d->groupLen[0] - (pp ? d->groupLen[1] : 0);
    uint64_t idx = 1;

    for (int k = 0; next < n || k == order[0] || k == order[1]; ++k) {
        if (k == order[0]) {
            d->groupIdx[0] = idx;
            idx *= e.hasPawns ? LeadPawnsSize[d->groupLen[0]][f]
                 : e.hasUniquePieces ? 31332 : 462;
        } else if (k == order[1]) {
            d->groupIdx[1] = idx;
            idx *= Binomial[d->groupLen[1]][48 - d->groupLen[0]];
        } else {
            d->groupIdx[next] = idx;
            idx *= Binomial[d->groupLen[next]][freeSquares];
            freeSquares -= d->groupLen[next++];
        }
    }
    d->groupIdx[n] = idx;
}

// visited: 0 = not yet, 1 = its parts are being measured, 2 = done. A symbol that contains itself would never end.
void set_symlen(PairsData* d, Sym s, std::vector<uint8_t>& visited) {
    if (visited[s] == 2) return;
    check(visited[s] == 0);
    visited[s] = 1;
    const Sym sr = d->btree[s].right(), sl = d->btree[s].left();
    if (sr != 0xFFF) {
        check(sl < visited.size() && sr < visited.size());
        set_symlen(d, sl, visited);
        set_symlen(d, sr, visited);
        const int len = d->symlen[sl] + d->symlen[sr] + 1;
        check(len <= 255);
        d->symlen[s] = uint8_t(len);
    }
    visited[s] = 2;
}

const uint8_t* set_sizes(const TBTableBase& e, PairsData* d, const uint8_t* data) {
    e.need(data, 2);
    d->end = e.end;
    d->flags = *data++;
    if (d->flags & SingleValue) {
        d->numBlocks = 0; d->span = 0; d->blockLengthSize = 0; d->sparseIndexSize = 0;
        d->minSymLen = *data++;   // the only value in the table
        return data;
    }
    int nGroups = int(std::find(d->groupLen, d->groupLen + 7, 0) - d->groupLen);
    uint64_t tbSize = d->groupIdx[nGroups];

    e.need(data, 9);
    check(data[0] < 32 && data[1] < 32);
    d->sizeofBlock = size_t(1) << *data++;
    d->span = size_t(1) << *data++;
    d->sparseIndexSize = size_t((tbSize + d->span - 1) / d->span);
    uint8_t padding = *data++;
    d->numBlocks = read_le<uint32_t>(data); data += 4;
    check(d->numBlocks <= 0xFFFFFFFFu - padding);
    d->blockLengthSize = d->numBlocks + padding;
    d->maxSymLen = *data++;
    d->minSymLen = *data++;
    d->lowestSym = data;
    check(d->minSymLen >= 1 && d->maxSymLen >= d->minSymLen && d->maxSymLen <= 32);
    d->base64.assign(size_t(int(d->maxSymLen) - int(d->minSymLen) + 1), 0);
    e.need(data, d->base64.size() * sizeof(Sym) + 2);

    for (int i = int(d->base64.size()) - 2; i >= 0; --i)
        d->base64[i] = (d->base64[i + 1] + d->lowest(i) - d->lowest(i + 1)) / 2;
    for (size_t i = 0; i < d->base64.size(); ++i)
        d->base64[i] <<= 64 - i - d->minSymLen;

    data += d->base64.size() * sizeof(Sym);
    d->symlen.assign(read_le<uint16_t>(data), 0); data += 2;
    d->btree = reinterpret_cast<const LR*>(data);

    check(d->symlen.size() <= 0xFFF);
    e.need(data, d->symlen.size() * sizeof(LR) + (d->symlen.size() & 1));
    std::vector<uint8_t> visited(d->symlen.size());
    for (size_t sym = 0; sym < d->symlen.size(); ++sym) set_symlen(d, Sym(sym), visited);

    return data + d->symlen.size() * sizeof(LR) + (d->symlen.size() & 1);
}

const uint8_t* set_dtz_map(TBTable<WDL>&, const uint8_t* data, int) { return data; }

const uint8_t* set_dtz_map(TBTable<DTZ>& e, const uint8_t* data, int maxFile) {
    e.map = data;
    for (int f = 0; f <= maxFile; ++f) {
        uint8_t flags = e.get(0, f)->flags;
        if (flags & Mapped) {
            if (flags & Wide) {
                data += uintptr_t(data) & 1;   // align to 2 bytes
                for (int i = 0; i < 4; ++i) {
                    e.need(data, 2);
                    e.get(0, f)->map_idx[i] = uint16_t((data - e.map) / 2 + 1);
                    data += 2 * size_t(read_le<uint16_t>(data)) + 2;
                }
            } else {
                for (int i = 0; i < 4; ++i) {
                    e.need(data, 1);
                    e.get(0, f)->map_idx[i] = uint16_t(data - e.map + 1);
                    data += *data + 1;
                }
            }
        }
    }
    return data + (uintptr_t(data) & 1);
}

// The pieces in the header must be those of the name, and with pawns the leading ones come first.
void check_pieces(const TBTableBase& e, const PairsData& d) {
    uint8_t count[16] = {};
    for (int k = 0; k < e.pieceCount; ++k) ++count[d.pieces[k]];
    check(std::equal(count, count + 16, e.material));
    if (!e.hasPawns) return;
    const int lead = d.pieces[0];
    check((lead & 7) == PAWN && e.material[lead] == e.pawnCount[0]);
    for (int k = 0; k < e.pawnCount[0] + e.pawnCount[1]; ++k) check(d.pieces[k] == (k < e.pawnCount[0] ? lead : lead ^ 8));
}

template<TBType Type>
void set(TBTable<Type>& e, const uint8_t* data) {
    data++;   // flags byte (split, has pawns)
    const int sides = (TBTable<Type>::Sides == 2 && e.key != e.key2) ? 2 : 1;
    const int maxFile = e.hasPawns ? 3 : 0;
    bool pp = e.hasPawns && e.pawnCount[1];

    for (int f = 0; f <= maxFile; ++f) {
        for (int i = 0; i < sides; ++i) *e.get(i, f) = PairsData();
        e.need(data, 2 + uint64_t(e.pieceCount));
        int order[2][2] = { { *data & 0xF, pp ? *(data + 1) & 0xF : 0xF },
                            { *data >> 4,  pp ? *(data + 1) >> 4  : 0xF } };
        data += 1 + pp;
        for (int k = 0; k < e.pieceCount; ++k, ++data)
            for (int i = 0; i < sides; ++i)
                e.get(i, f)->pieces[k] = i ? (*data >> 4) : (*data & 0xF);
        for (int i = 0; i < sides; ++i) {
            check_pieces(e, *e.get(i, f));
            set_groups(e, e.get(i, f), order[i], f);
        }
    }
    data += uintptr_t(data) & 1;

    for (int f = 0; f <= maxFile; ++f)
        for (int i = 0; i < sides; ++i)
            data = set_sizes(e, e.get(i, f), data);

    data = set_dtz_map(e, data, maxFile);

    for (int f = 0; f <= maxFile; ++f)
        for (int i = 0; i < sides; ++i) {
            PairsData* d = e.get(i, f);
            check(d->sparseIndexSize <= size_t(e.end - e.fileData));
            e.need(data, d->sparseIndexSize * sizeof(SparseEntry));
            d->sparseIndex = reinterpret_cast<const SparseEntry*>(data);
            data += d->sparseIndexSize * sizeof(SparseEntry);
        }
    for (int f = 0; f <= maxFile; ++f)
        for (int i = 0; i < sides; ++i) {
            PairsData* d = e.get(i, f);
            e.need(data, uint64_t(d->blockLengthSize) * 2);
            d->blockLength = data;
            data += size_t(d->blockLengthSize) * 2;
        }
    for (int f = 0; f <= maxFile; ++f)
        for (int i = 0; i < sides; ++i) {
            data = reinterpret_cast<const uint8_t*>((uintptr_t(data) + 0x3F) & ~uintptr_t(0x3F));
            PairsData* d = e.get(i, f);
            if (d->numBlocks) e.need(data, uint64_t(d->numBlocks) * d->sizeofBlock);
            d->data = data;
            data += size_t(d->numBlocks) * d->sizeofBlock;
        }
}

// ---------------------------------------------------------------- registry of the tables
struct TableEntry {
    std::unique_ptr<TBTable<WDL>> wdl;
    std::unique_ptr<TBTable<DTZ>> dtz;
};

std::vector<std::unique_ptr<TableEntry>> g_entries;
std::unordered_map<MatKey, TableEntry*> g_by_key;
std::mutex g_load_mutex;

bool load_file(TBTableBase& e, TBType type) {
    std::string fname = e.name + (type == WDL ? ".rtbw" : ".rtbz");
    std::filesystem::path p = path_arg(e.dir) / fname;
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return false;
    std::streamoff size = f.tellg();
    if (size < 16 || size % 64 != 16) {
        rs::out() << "info string Syzygy: corrupt file " << p.string() << std::endl;
        return false;
    }
    e.raw.reset(new uint8_t[size_t(size) + 64]);
    e.fileData = reinterpret_cast<uint8_t*>((uintptr_t(e.raw.get()) + 63) & ~uintptr_t(63));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(e.fileData), size);
    if (!f) return false;
    e.end = e.fileData + size;
    static const uint8_t Magics[2][4] = { { 0xD7, 0x66, 0x0C, 0xA5 },    // DTZ
                                          { 0x71, 0xE8, 0x23, 0x5D } };  // WDL
    if (std::memcmp(e.fileData, Magics[type == WDL], 4) != 0) {
        rs::out() << "info string Syzygy: bad magic in " << p.string() << std::endl;
        return false;
    }
    return true;
}

template<TBType Type>
bool mapped(TBTable<Type>& e) {
    if (e.ready.load(std::memory_order_acquire)) return e.loaded;
    std::lock_guard<std::mutex> lk(g_load_mutex);
    if (e.ready.load(std::memory_order_relaxed)) return e.loaded;
    if (load_file(e, Type)) {
        // the has-pawns flag in the header must match the material
        uint8_t flags = e.fileData[4];
        if (bool(flags & 2) == e.hasPawns) {
            try {
                set(e, e.fileData + 4);
                e.loaded = true;
            } catch (const Damaged&) {
                rs::out() << "info string Syzygy: corrupt file " << e.name << (Type == WDL ? ".rtbw" : ".rtbz") << std::endl;
            }
        }
    }
    if (!e.loaded) e.raw.reset();
    e.ready.store(true, std::memory_order_release);
    return e.loaded;
}

// ---------------------------------------------------------------- decompression
// NO_VALUE if the way to the value leaves the file
int decompress_pairs(PairsData* d, uint64_t idx) {
    if (d->flags & SingleValue) return d->minSymLen;

    const uint64_t k = idx / d->span;
    if (k >= d->sparseIndexSize) return NO_VALUE;
    uint32_t block = read_le<uint32_t>(&d->sparseIndex[k].block);
    int offset     = read_le<uint16_t>(&d->sparseIndex[k].offset);
    int diff = int(idx % d->span) - int(d->span / 2);
    offset += diff;

    if (block >= d->blockLengthSize) return NO_VALUE;
    while (offset < 0) {
        if (block == 0) return NO_VALUE;
        offset += d->block_len(--block) + 1;
    }
    while (offset > d->block_len(block)) {
        offset -= d->block_len(block++) + 1;
        if (block >= d->blockLengthSize) return NO_VALUE;
    }

    if (block >= d->numBlocks) return NO_VALUE;
    const uint8_t* ptr = d->data + uint64_t(block) * d->sizeofBlock;
    if (d->end - ptr < 8) return NO_VALUE;
    uint64_t buf64 = read_be<uint64_t>(ptr); ptr += 8;
    int buf64Size = 64;
    Sym sym;

    while (true) {
        int len = 0;
        while (buf64 < d->base64[len]) ++len;
        sym = Sym((buf64 - d->base64[len]) >> (64 - len - d->minSymLen));
        sym = Sym(sym + d->lowest(len));
        if (sym >= d->symlen.size()) return NO_VALUE;
        if (offset < d->symlen[sym] + 1) break;
        offset -= d->symlen[sym] + 1;
        len += d->minSymLen;
        buf64 <<= len;
        buf64Size -= len;
        if (buf64Size <= 32) {
            if (d->end - ptr < 4) return NO_VALUE;
            buf64Size += 32;
            buf64 |= uint64_t(read_be<uint32_t>(ptr)) << (64 - buf64Size);
            ptr += 4;
        }
    }

    while (d->symlen[sym]) {
        Sym left = d->btree[sym].left();
        if (offset < d->symlen[left] + 1)
            sym = left;
        else {
            offset -= d->symlen[left] + 1;
            sym = d->btree[sym].right();
        }
    }
    return d->btree[sym].left();
}

bool check_dtz_stm(TBTable<WDL>*, int, int) { return true; }
bool check_dtz_stm(TBTable<DTZ>* e, int stm, int f) {
    uint8_t flags = e->get(stm, f)->flags;
    return (flags & STM) == stm || (e->key == e->key2 && !e->hasPawns);
}

WDLScore map_score(TBTable<WDL>*, int, int value, WDLScore, ProbeState* result) {
    if (value < 0 || value > 4) { *result = FAIL; return WDLDraw; }
    return WDLScore(value - 2);
}
int map_score(TBTable<DTZ>* e, int f, int value, WDLScore wdl, ProbeState* result) {
    if (value < 0) { *result = FAIL; return 0; }
    constexpr int WDLMap[] = { 1, 3, 0, 2, 0 };
    uint8_t flags = e->get(0, f)->flags;
    const uint8_t* map = e->map;
    uint16_t* idx = e->get(0, f)->map_idx;
    if (flags & Mapped) {
        const size_t at = size_t(idx[WDLMap[wdl + 2]]) + size_t(value), size = flags & Wide ? 2 : 1;
        if (size_t(e->end - map) < (at + 1) * size) { *result = FAIL; return 0; }
        value = flags & Wide ? read_le<uint16_t>(map + 2 * at) : map[at];
    }
    if ((wdl == WDLWin && !(flags & WinPlies)) || (wdl == WDLLoss && !(flags & LossPlies))
        || wdl == WDLCursedWin || wdl == WDLBlessedLoss)
        value *= 2;
    return value + 1;
}

// ---------------------------------------------------------------- indexing a position and probing one table
inline int tb_code(Piece p) { return int(p); }   // the Piece values are the tablebase codes

template<TBType Type>
auto do_probe_table(const Position& pos, TBTable<Type>* entry, WDLScore wdl, ProbeState* result) {
    using Ret = std::conditional_t<Type == WDL, WDLScore, int>;
    int squares[TBPIECES];
    int pieces[TBPIECES];
    uint64_t idx;
    int next = 0, size = 0, leadPawnsCnt = 0;
    Bitboard b, leadPawns = 0;
    int tbFile = 0;

    MatKey mk = material_key(pos);
    int stmColor = int(pos.side_to_move());
    bool symmetricBlackToMove = (entry->key == entry->key2 && stmColor == BLACK);
    bool blackStronger = (mk != entry->key);
    bool flip = symmetricBlackToMove || blackStronger;
    int flipColor   = flip ? 8 : 0;
    int flipSquares = flip ? 56 : 0;
    int stm         = int(flip) ^ stmColor;

    if (entry->hasPawns) {
        int pc = entry->get(0, 0)->pieces[0] ^ flipColor;   // piece code of the leading pawn, in its actual colour
        Color leadColor = Color(pc >> 3);
        leadPawns = b = pos.pieces(leadColor, PAWN);
        do {
            squares[size++] = int(Bitboards::lsb(b)) ^ flipSquares;
            b &= b - 1;
        } while (b);
        leadPawnsCnt = size;
        std::swap(squares[0], *std::max_element(squares, squares + leadPawnsCnt, pawns_comp));
        tbFile = map_to_queenside(sq_file(squares[0]));
    }

    if (!check_dtz_stm(entry, stm, tbFile)) { *result = CHANGE_STM; return Ret(); }

    b = pos.pieces() ^ leadPawns;
    do {
        Square s = Bitboards::lsb(b);
        b &= b - 1;
        squares[size] = int(s) ^ flipSquares;
        pieces[size++] = tb_code(pos.piece_on(s)) ^ flipColor;
    } while (b);

    PairsData* d = entry->get(stm, tbFile);

    for (int i = leadPawnsCnt; i < size - 1; ++i)
        for (int j = i + 1; j < size; ++j)
            if (d->pieces[i] == pieces[j]) {
                std::swap(pieces[i], pieces[j]);
                std::swap(squares[i], squares[j]);
                break;
            }

    if (sq_file(squares[0]) > 3)
        for (int i = 0; i < size; ++i) squares[i] = flip_file(squares[i]);

    if (entry->hasPawns) {
        idx = LeadPawnIdx[leadPawnsCnt][squares[0]];
        std::stable_sort(squares + 1, squares + leadPawnsCnt, pawns_comp);
        for (int i = 1; i < leadPawnsCnt; ++i)
            idx += Binomial[i][MapPawns[squares[i]]];
    } else {
        if (sq_rank(squares[0]) > 3)
            for (int i = 0; i < size; ++i) squares[i] = flip_rank(squares[i]);

        for (int i = 0; i < d->groupLen[0]; ++i) {
            if (!off_A1H8(squares[i])) continue;
            if (off_A1H8(squares[i]) > 0)
                for (int j = i; j < size; ++j)
                    squares[j] = ((squares[j] >> 3) | (squares[j] << 3)) & 63;
            break;
        }

        if (entry->hasUniquePieces) {
            int adjust1 = (squares[1] > squares[0]);
            int adjust2 = (squares[2] > squares[0]) + (squares[2] > squares[1]);
            if (off_A1H8(squares[0]))
                idx = (uint64_t(MapA1D1D4[squares[0]]) * 63 + (squares[1] - adjust1)) * 62
                      + squares[2] - adjust2;
            else if (off_A1H8(squares[1]))
                idx = (uint64_t(6) * 63 + sq_rank(squares[0]) * 28 + MapB1H1H7[squares[1]]) * 62
                      + squares[2] - adjust2;
            else if (off_A1H8(squares[2]))
                idx = uint64_t(6) * 63 * 62 + 4 * 28 * 62
                      + sq_rank(squares[0]) * 7 * 28
                      + (sq_rank(squares[1]) - adjust1) * 28
                      + MapB1H1H7[squares[2]];
            else
                idx = uint64_t(6) * 63 * 62 + 4 * 28 * 62 + 4 * 7 * 28
                      + sq_rank(squares[0]) * 7 * 6
                      + (sq_rank(squares[1]) - adjust1) * 6
                      + (sq_rank(squares[2]) - adjust2);
        } else {
            idx = MapKK[MapA1D1D4[squares[0]]][squares[1]];
        }
    }

    idx *= d->groupIdx[0];
    int* groupSq = squares + d->groupLen[0];
    bool remainingPawns = entry->hasPawns && entry->pawnCount[1];

    while (d->groupLen[++next]) {
        std::stable_sort(groupSq, groupSq + d->groupLen[next]);
        uint64_t n = 0;
        for (int i = 0; i < d->groupLen[next]; ++i) {
            int adjust = int(std::count_if(squares, groupSq, [&](int s) { return groupSq[i] > s; }));
            const int free = groupSq[i] - adjust - 8 * remainingPawns;
            if (free < 0) { *result = FAIL; return Ret(); }   // only when the groups of a damaged file fit nothing
            n += Binomial[i + 1][free];
        }
        remainingPawns = false;
        idx += n * d->groupIdx[next];
        groupSq += d->groupLen[next];
    }

    return map_score(entry, tbFile, decompress_pairs(d, idx), wdl, result);
}

template<TBType Type>
auto probe_table(const Position& pos, ProbeState* result, WDLScore wdl = WDLDraw) {
    using Ret = std::conditional_t<Type == WDL, WDLScore, int>;
    if (pos.piece_count() == 2) return Ret(WDLDraw);   // KvK
    auto it = g_by_key.find(material_key(pos));
    if (it == g_by_key.end()) { *result = FAIL; return Ret(); }
    TBTable<Type>* entry;
    if constexpr (Type == WDL) entry = it->second->wdl.get();
    else                       entry = it->second->dtz.get();
    if (!entry || !mapped(*entry)) { *result = FAIL; return Ret(); }
    return do_probe_table<Type>(pos, entry, wdl, result);
}

int dtz_before_zeroing(WDLScore wdl) {
    return wdl == WDLWin ? 1 : wdl == WDLCursedWin ? 101 : wdl == WDLBlessedLoss ? -101 : wdl == WDLLoss ? -1 : 0;
}
template<typename T> int sign_of(T v) { return (T(0) < v) - (v < T(0)); }

inline bool is_zeroing(const Position& pos, Move m) {
    return pos.is_capture(m) || type_of(pos.piece_on(m.from_sq())) == PAWN;
}

// For positions in which the side to move has a winning capture the tables hold arbitrary values, and they may hold a
// loss where a drawing capture exists. So captures are searched and combined with the value from the table.
// CheckZeroingMoves adds pawn moves.
template<bool CheckZeroingMoves>
WDLScore search(Position& pos, ProbeState* result) {
    WDLScore value, bestValue = WDLLoss;
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    size_t totalCount = size_t(ml.size()), moveCount = 0;

    for (int i = 0; i < ml.size(); ++i) {
        Move m = ml[i];
        if (!pos.is_capture(m) && (!CheckZeroingMoves || type_of(pos.piece_on(m.from_sq())) != PAWN))
            continue;
        moveCount++;
        StateInfo st;
        pos.do_move(m, st);
        value = -search<false>(pos, result);
        pos.undo_move(m);
        if (*result == FAIL) return WDLDraw;
        if (value > bestValue) {
            bestValue = value;
            if (value >= WDLWin) { *result = ZEROING_BEST_MOVE; return value; }
        }
    }

    bool noMoreMoves = (moveCount && moveCount == totalCount);
    if (noMoreMoves)
        value = bestValue;
    else {
        value = probe_table<WDL>(pos, result);
        if (*result == FAIL) return WDLDraw;
    }

    if (bestValue >= value) {
        *result = (bestValue > WDLDraw || noMoreMoves) ? ZEROING_BEST_MOVE : OK;
        return bestValue;
    }
    *result = OK;
    return value;
}

int probe_dtz_impl(Position& pos, ProbeState* result) {
    *result = OK;
    WDLScore wdl = search<true>(pos, result);
    if (*result == FAIL || wdl == WDLDraw) return 0;
    if (*result == ZEROING_BEST_MOVE) return dtz_before_zeroing(wdl);

    int dtz = probe_table<DTZ>(pos, result, wdl);
    if (*result == FAIL) return 0;
    if (*result != CHANGE_STM)
        return (dtz + 100 * (wdl == WDLBlessedLoss || wdl == WDLCursedWin)) * sign_of(int(wdl));

    // the DTZ table holds only the other side to move, so search one ply for the best DTZ
    int minDTZ = 0xFFFF;
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (int i = 0; i < ml.size(); ++i) {
        Move m = ml[i];
        bool zeroing = is_zeroing(pos, m);
        StateInfo st;
        pos.do_move(m, st);
        dtz = zeroing ? -dtz_before_zeroing(search<false>(pos, result))
                      : -probe_dtz_impl(pos, result);
        if (dtz == 1 && pos.in_check()) {
            MoveList replies;
            MoveGen::generate_legal(pos, replies);
            if (replies.empty()) minDTZ = 1;   // this move mates
        }
        if (!zeroing) dtz += sign_of(dtz);
        if (dtz < minDTZ && sign_of(dtz) == sign_of(int(wdl))) minDTZ = dtz;
        pos.undo_move(m);
        if (*result == FAIL) return 0;
    }
    return minDTZ == 0xFFFF ? -1 : minDTZ;
}

void init_indices() {
    if (g_tables_initialized) return;
    int code = 0;
    for (int s = 0; s < 64; ++s)
        if (off_A1H8(s) < 0) MapB1H1H7[s] = code++;

    std::vector<int> diagonal;
    code = 0;
    const int tri[] = { 0, 1, 2, 3, 8, 9, 10, 11, 16, 17, 18, 19, 24, 25, 26, 27 };   // A1..D4
    for (int s : tri) {
        if (off_A1H8(s) < 0) MapA1D1D4[s] = code++;
        else if (!off_A1H8(s)) diagonal.push_back(s);
    }
    for (int s : diagonal) MapA1D1D4[s] = code++;

    std::vector<std::pair<int, int>> bothOnDiagonal;
    code = 0;
    for (int idx = 0; idx < 10; ++idx)
        for (int s1 = 0; s1 <= 27; ++s1)
            if (MapA1D1D4[s1] == idx && (idx || s1 == 1)) {   // B1 is mapped to 0
                for (int s2 = 0; s2 < 64; ++s2) {
                    Bitboard near = Bitboards::king_attacks_bb(Square(s1)) | Bitboards::square_bb(Square(s1));
                    if (near & Bitboards::square_bb(Square(s2))) continue;
                    if (!off_A1H8(s1) && off_A1H8(s2) > 0) continue;
                    if (!off_A1H8(s1) && !off_A1H8(s2)) bothOnDiagonal.emplace_back(idx, s2);
                    else MapKK[idx][s2] = code++;
                }
            }
    for (auto& p : bothOnDiagonal) MapKK[p.first][p.second] = code++;

    Binomial[0][0] = 1;
    for (int n = 1; n < 64; ++n)
        for (int k = 0; k < 6 && k <= n; ++k)
            Binomial[k][n] = (k > 0 ? Binomial[k - 1][n - 1] : 0) + (k < n ? Binomial[k][n - 1] : 0);

    int availableSquares = 47;
    for (int leadPawnsCnt = 1; leadPawnsCnt <= 5; ++leadPawnsCnt)
        for (int f = 0; f <= 3; ++f) {
            int idx = 0;
            for (int r = 1; r <= 6; ++r) {
                int sq = r * 8 + f;
                if (leadPawnsCnt == 1) {
                    MapPawns[sq] = availableSquares--;
                    MapPawns[flip_file(sq)] = availableSquares--;
                }
                LeadPawnIdx[leadPawnsCnt][sq] = idx;
                idx += Binomial[leadPawnsCnt - 1][MapPawns[sq]];
            }
            LeadPawnsSize[leadPawnsCnt][f] = idx;
        }
    g_tables_initialized = true;
}

// Reads a name such as "KRPvKB" into piece counts. Returns false if it is malformed.
bool parse_name(const std::string& name, int cnt[2][7]) {
    std::memset(cnt, 0, sizeof(int) * 14);
    size_t v = name.find('v');
    if (v == std::string::npos || name.empty() || name[0] != 'K' || v + 1 >= name.size() || name[v + 1] != 'K')
        return false;
    for (size_t i = 0; i < name.size(); ++i) {
        if (i == v) continue;
        int c = (i < v) ? 0 : 1;
        const char* p = std::strchr(PieceChar + 1, name[i]);
        if (!p) return false;
        cnt[c][p - PieceChar]++;
    }
    return cnt[0][KING] == 1 && cnt[1][KING] == 1;
}

} // namespace

// ---------------------------------------------------------------- public API
size_t Tablebase::table_count() const { return g_entries.size(); }

int Tablebase::init(const std::string& paths) {
    init_indices();
    {
        std::lock_guard<std::mutex> lk(g_load_mutex);
        g_by_key.clear();
        g_entries.clear();
    }
    max_pieces_ = 0;
    if (paths.empty() || paths == "<empty>") return 0;

#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::stringstream ss(paths);
    std::string dir;
    while (std::getline(ss, dir, sep)) {
        if (dir.empty()) continue;
        std::error_code ec;
        const std::filesystem::path folder = path_arg(dir);
        if (!std::filesystem::is_directory(folder, ec)) {
            rs::out() << "info string Syzygy: not a directory: " << dir << std::endl;
            continue;
        }
        for (const auto& de : std::filesystem::directory_iterator(folder, ec)) {
            if (!de.is_regular_file(ec) || de.path().extension() != ".rtbw") continue;
            std::string name = de.path().stem().string();
            int cnt[2][7];
            if (!parse_name(name, cnt)) continue;

            auto te = std::make_unique<TableEntry>();
            te->wdl = std::make_unique<TBTable<WDL>>();
            te->dtz = std::make_unique<TBTable<DTZ>>();
            int swapped[2][7];
            for (int pt = 0; pt < 7; ++pt) { swapped[0][pt] = cnt[1][pt]; swapped[1][pt] = cnt[0][pt]; }

            for (TBTableBase* e : { static_cast<TBTableBase*>(te->wdl.get()), static_cast<TBTableBase*>(te->dtz.get()) }) {
                e->name = name;
                e->dir = dir;
                e->key = material_key(cnt);
                e->key2 = material_key(swapped);
                e->pieceCount = 0;
                for (int c = 0; c < 2; ++c) for (int pt = 1; pt <= 6; ++pt) { e->pieceCount += cnt[c][pt]; e->material[c * 8 + pt] = uint8_t(cnt[c][pt]); }
                e->hasPawns = (cnt[0][PAWN] + cnt[1][PAWN]) > 0;
                e->hasUniquePieces = false;
                for (int c = 0; c < 2; ++c) for (int pt = PAWN; pt < KING; ++pt) if (cnt[c][pt] == 1) e->hasUniquePieces = true;
                // The leading colour is the side with fewer pawns if both have some, otherwise the side with pawns.
                bool whiteLeads = !cnt[1][PAWN] || (cnt[0][PAWN] && cnt[1][PAWN] >= cnt[0][PAWN]);
                e->pawnCount[0] = uint8_t(whiteLeads ? cnt[0][PAWN] : cnt[1][PAWN]);
                e->pawnCount[1] = uint8_t(whiteLeads ? cnt[1][PAWN] : cnt[0][PAWN]);
            }
            if (g_by_key.count(te->wdl->key)) continue;   // the same table in two folders
            int pc = te->wdl->pieceCount;
            if (pc > TBPIECES) continue;
            max_pieces_ = std::max(max_pieces_, pc);
            g_by_key[te->wdl->key] = te.get();
            g_by_key[te->wdl->key2] = te.get();
            g_entries.push_back(std::move(te));
        }
    }
    return int(g_entries.size());
}

WDLResult Tablebase::probe_wdl(Position& pos) const {
    if (max_pieces_ == 0 || pos.piece_count() > max_pieces_ || pos.castling_rights() != NO_CASTLING)
        return TB_FAILED;
    ProbeState result = OK;
    WDLScore v = search<false>(pos, &result);
    if (result == FAIL) return TB_FAILED;
    return WDLResult(int(v));
}

int Tablebase::probe_dtz(Position& pos, bool& ok) const {
    ok = false;
    if (max_pieces_ == 0 || pos.piece_count() > max_pieces_ || pos.castling_rights() != NO_CASTLING)
        return 0;
    ProbeState result = OK;
    int dtz = probe_dtz_impl(pos, &result);
    ok = (result != FAIL);
    return dtz;
}

bool Tablebase::rank_root_moves(Position& pos, std::vector<RootMoveRank>& out) const {
    out.clear();
    if (max_pieces_ == 0 || pos.piece_count() > max_pieces_ || pos.castling_rights() != NO_CASTLING)
        return false;

    constexpr int MAX_DTZ = 1 << 18;
    int cnt50 = pos.rule50_count();
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (int i = 0; i < ml.size(); ++i) {
        Move m = ml[i];
        ProbeState result = OK;
        int dtz;
        StateInfo st;
        pos.do_move(m, st);
        if (pos.rule50_count() == 0) {
            WDLScore wdl = -search<false>(pos, &result);   // a capture or pawn move
            dtz = dtz_before_zeroing(wdl);
        } else if (pos.is_draw(1)) {
            dtz = 0;                                         // repetition or 50-move draw
        } else {
            dtz = -probe_dtz_impl(pos, &result);
            dtz = dtz > 0 ? dtz + 1 : dtz < 0 ? dtz - 1 : dtz;
        }
        if (dtz == 2 && pos.in_check()) {
            MoveList replies;
            MoveGen::generate_legal(pos, replies);
            if (replies.empty()) dtz = 1;                     // mate in one
        }
        pos.undo_move(m);
        if (result == FAIL) { out.clear(); return false; }

        // All wins that can be converted before the 50-move rule rank equally at the top. Among the others a shorter
        // way is better, and for losses a longer one.
        int r = dtz > 0 ? (dtz + cnt50 <= 99 ? MAX_DTZ : MAX_DTZ - (dtz + cnt50))
              : dtz < 0 ? (-dtz * 2 + cnt50 < 100 ? -MAX_DTZ : -MAX_DTZ + (-dtz + cnt50))
              : 0;
        out.push_back({ m, dtz, r });
    }
    return !out.empty();
}

Tablebase& global_tb() {
    static Tablebase tb;
    return tb;
}

} // namespace rs::Syzygy

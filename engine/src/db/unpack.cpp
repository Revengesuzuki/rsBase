// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/unpack.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace rs {
namespace {

namespace fs = std::filesystem;

// Thrown inside the decoders and caught in Unpacker::read
struct Damaged : std::runtime_error {
    using std::runtime_error::runtime_error;
};
const char* const CUT_SHORT = "The file is cut short";
const char* const BROKEN = "The file is damaged";
void check(bool good) { if (!good) throw Damaged(BROKEN); }

uint64_t le(const uint8_t* p, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; --i) v = (v << 8) | p[i]; return v; }

// ---------------------------------------------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------------------------------------------

class FilePart final : public ByteStream {
public:
    FilePart(const fs::path& p, uint64_t from, uint64_t size, uint64_t* done) : in_(p, std::ios::binary), left_(size), done_(done) {
        if (!in_.seekg(std::streamoff(from))) error_ = "The file could not be read";
    }
    size_t read(uint8_t* to, size_t n) override {
        n = size_t(std::min<uint64_t>(n, left_));
        if (!n || !error_.empty()) return 0;
        in_.read(reinterpret_cast<char*>(to), std::streamsize(n));
        const size_t got = size_t(in_.gcount());
        if (got < n) error_ = CUT_SHORT;
        left_ -= got;
        if (done_) *done_ += got;
        return got;
    }
    const std::string& failed() const override { return error_; }

private:
    std::ifstream in_;
    uint64_t left_;
    uint64_t* done_;
    std::string error_;
};

// The packed bytes, one after another or many at once
class Input {
public:
    explicit Input(ByteStream& in) : in_(in), buf_(size_t(1) << 16) {}
    bool at_end() { return at_ == have_ && !fill(); }
    uint8_t byte() {
        if (at_end()) throw Damaged(CUT_SHORT);
        return buf_[at_++];
    }
    void bytes(uint8_t* to, size_t n) {
        while (n) {
            if (at_end()) throw Damaged(CUT_SHORT);
            const size_t k = std::min(n, have_ - at_);
            std::memcpy(to, &buf_[at_], k);
            at_ += k; to += k; n -= k;
        }
    }
    uint64_t number(int n) { uint8_t b[8]; bytes(b, size_t(n)); return le(b, n); }

private:
    bool fill() {
        have_ = in_.read(buf_.data(), buf_.size());
        at_ = 0;
        if (!have_ && !in_.failed().empty()) throw Damaged(in_.failed());
        return have_ > 0;
    }
    ByteStream& in_;
    std::vector<uint8_t> buf_;
    size_t at_ = 0, have_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------
// Checksums
// ---------------------------------------------------------------------------------------------------------------

struct CrcTables {
    uint32_t low[256], high[256];   // lowest bit first (gzip, zip) and highest bit first (bzip2)
    constexpr CrcTables() : low(), high() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t a = i, b = i << 24;
            for (int k = 0; k < 8; ++k) { a = a & 1 ? (a >> 1) ^ 0xEDB88320u : a >> 1; b = b >> 31 ? (b << 1) ^ 0x04C11DB7u : b << 1; }
            low[i] = a;
            high[i] = b;
        }
    }
};
constexpr CrcTables CRC;

class Crc32 {
public:
    void add(const uint8_t* p, size_t n) { for (size_t i = 0; i < n; ++i) v_ = CRC.low[(v_ ^ p[i]) & 255] ^ (v_ >> 8); }
    uint32_t value() const { return ~v_; }

private:
    uint32_t v_ = ~0u;
};

// XXH64 with seed 0, whose low half ends a Zstandard frame
class Xxh64 {
public:
    void add(const uint8_t* p, size_t n) {
        total_ += n;
        while (n) {
            if (!held_ && n >= 32) { block(p); p += 32; n -= 32; continue; }
            const size_t k = std::min(n, 32 - held_);
            std::memcpy(hold_ + held_, p, k);
            held_ += k; p += k; n -= k;
            if (held_ == 32) { block(hold_); held_ = 0; }
        }
    }
    uint64_t value() const {
        uint64_t h = P5;
        if (total_ >= 32) {
            h = std::rotl(v_[0], 1) + std::rotl(v_[1], 7) + std::rotl(v_[2], 12) + std::rotl(v_[3], 18);
            for (uint64_t v : v_) h = (h ^ round(0, v)) * P1 + P4;
        }
        h += total_;
        size_t i = 0;
        for (; i + 8 <= held_; i += 8) h = std::rotl(h ^ round(0, le(hold_ + i, 8)), 27) * P1 + P4;
        if (i + 4 <= held_) { h = std::rotl(h ^ (le(hold_ + i, 4) * P1), 23) * P2 + P3; i += 4; }
        for (; i < held_; ++i) h = std::rotl(h ^ (hold_[i] * P5), 11) * P1;
        h = (h ^ (h >> 33)) * P2;
        h = (h ^ (h >> 29)) * P3;
        return h ^ (h >> 32);
    }

private:
    static constexpr uint64_t P1 = 0x9E3779B185EBCA87, P2 = 0xC2B2AE3D27D4EB4F, P3 = 0x165667B19E3779F9, P4 = 0x85EBCA77C2B2AE63, P5 = 0x27D4EB2F165667C5;
    static uint64_t round(uint64_t acc, uint64_t x) { return std::rotl(acc + x * P2, 31) * P1; }
    void block(const uint8_t* p) { for (int i = 0; i < 4; ++i) v_[i] = round(v_[i], le(p + 8 * i, 8)); }
    uint64_t v_[4] = {P1 + P2, P2, 0, 0 - P1};
    uint64_t total_ = 0;
    uint8_t hold_[32] = {};
    size_t held_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------
// Output: what the decoders have in common
// ---------------------------------------------------------------------------------------------------------------

// A decoder puts a piece of text into out_ with every call of more(). The last window_ bytes stay there, because
// copies reach back into them.
class Unpacker : public ByteStream {
public:
    explicit Unpacker(std::unique_ptr<ByteStream> in) : packed_(std::move(in)), in_(*packed_) {}
    size_t read(uint8_t* to, size_t n) override {
        size_t got = 0;
        while (got < n) {
            if (given_ == out_.size()) {
                if (ended_) break;
                if (out_.size() > window_ + std::max(window_, size_t(4) << 20)) {   // moved down only now and then
                    out_.erase(out_.begin(), out_.end() - std::ptrdiff_t(window_));
                    given_ = out_.size();
                }
                try { ended_ = !more(); }
                catch (const Damaged& e) { error_ = e.what(); ended_ = true; }
                continue;
            }
            const size_t k = std::min(n - got, out_.size() - given_);
            std::memcpy(to + got, &out_[given_], k);
            given_ += k; got += k;
        }
        return got;
    }
    const std::string& failed() const override { return error_; }

protected:
    virtual bool more() = 0;   // false at the end
    void copy(size_t back, size_t n) {
        check(back > 0 && back <= out_.size());
        const size_t from = out_.size() - back;
        out_.resize(out_.size() + n);
        uint8_t* p = &out_[from];
        if (back >= n) std::memcpy(p + back, p, n);
        else for (size_t i = 0; i < n; ++i) p[back + i] = p[i];
    }

    std::unique_ptr<ByteStream> packed_;
    Input in_;
    std::vector<uint8_t> out_;
    size_t window_ = 0;

private:
    size_t given_ = 0;
    bool ended_ = false;
    std::string error_;
};

// ---------------------------------------------------------------------------------------------------------------
// Deflate and gzip
// ---------------------------------------------------------------------------------------------------------------

class Inflater final : public Unpacker {
public:
    Inflater(std::unique_ptr<ByteStream> in, bool gzip) : Unpacker(std::move(in)), gzip_(gzip) { window_ = size_t(32) << 10; }

private:
    // A code table: for the next `bits` bits of input, the symbol and how many of them it takes
    struct Codes {
        std::vector<uint16_t> at;   // symbol << 4 | length; 0 where no code begins like this
        int bits = 0;
        void build(const uint8_t* length, int n) {
            int count[16] = {}, next[16] = {};
            bits = 0;
            for (int i = 0; i < n; ++i) { ++count[length[i]]; bits = std::max<int>(bits, length[i]); }
            count[0] = 0;
            int code = 0;
            for (int b = 1; b <= 15; ++b) { code = (code + count[b - 1]) << 1; next[b] = code; check(code + count[b] <= 1 << b); }
            at.assign(size_t(1) << bits, 0);
            for (int i = 0; i < n; ++i) {
                const int len = length[i];
                if (!len) continue;
                uint32_t reversed = 0;
                for (int b = 0, c = next[len]++; b < len; ++b) reversed |= uint32_t(c >> b & 1) << (len - 1 - b);
                for (size_t k = reversed; k < at.size(); k += size_t(1) << len) at[k] = uint16_t(i << 4 | len);
            }
        }
    };

    void need(int n) {   // at the end of the input zeros follow; taking one of them is an error
        while (held_ < n) {
            if (in_.at_end()) beyond_ += 8; else bits_ |= uint64_t(in_.byte()) << held_;
            held_ += 8;
        }
    }
    void drop(int n) {
        bits_ >>= n;
        held_ -= n;
        if (held_ < beyond_) throw Damaged(CUT_SHORT);
    }
    uint32_t take(int n) {
        need(n);
        const uint32_t v = uint32_t(bits_ & ((uint64_t(1) << n) - 1));
        drop(n);
        return v;
    }
    int symbol(const Codes& c) {
        need(c.bits);
        const uint16_t e = c.at[size_t(bits_ & (c.at.size() - 1))];
        check(e != 0);
        drop(e & 15);
        return e >> 4;
    }
    uint8_t whole_byte() { return uint8_t(take(8)); }   // on a byte boundary

    bool gzip_header() {
        if (held_ == beyond_ && in_.at_end()) return false;
        if (members_ && (whole_byte() != 0x1f || whole_byte() != 0x8b)) return false;   // zeros or something else behind the last member
        if (!members_) check(whole_byte() == 0x1f && whole_byte() == 0x8b);
        check(whole_byte() == 8);
        const uint8_t flags = whole_byte();
        for (int i = 0; i < 6; ++i) whole_byte();
        if (flags & 4) for (uint32_t n = take(16); n; --n) whole_byte();
        if (flags & 8) while (whole_byte()) {}
        if (flags & 16) while (whole_byte()) {}
        if (flags & 2) take(16);
        return true;
    }

    bool more() override {
        if (state_ == Head) {
            if (gzip_ ? !gzip_header() : members_ > 0) return false;
            ++members_;
            crc_ = Crc32();
            size_ = 0;
            state_ = Between;
            last_ = false;
        }
        const size_t before = out_.size();
        if (state_ == Between) {
            if (last_) {
                drop(held_ & 7);
                if (gzip_) check(take(16) == (crc_.value() & 0xffff) && take(16) == crc_.value() >> 16 && take(16) == (size_ & 0xffff) && take(16) == size_ >> 16);
                state_ = Head;
                return true;
            }
            last_ = take(1);
            const uint32_t kind = take(2);
            check(kind != 3);
            if (kind == 0) {
                drop(held_ & 7);
                stored_ = take(16);
                check((take(16) ^ stored_) == 0xffff);
                state_ = Stored;
            } else {
                if (kind == 1) fixed(); else dynamic();
                state_ = Coded;
            }
        }
        if (state_ == Stored) {
            while (stored_ && held_ > beyond_) { out_.push_back(whole_byte()); --stored_; }
            const size_t at = out_.size();
            out_.resize(at + stored_);
            if (stored_) in_.bytes(&out_[at], stored_);
            stored_ = 0;
            state_ = Between;
        } else {
            static constexpr uint16_t LENGTH[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
            static constexpr uint16_t BACK[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
            while (out_.size() < before + (size_t(1) << 18)) {
                const int s = symbol(literals_);
                if (s < 256) { out_.push_back(uint8_t(s)); continue; }
                if (s == 256) { state_ = Between; break; }
                check(s < 286);
                const int l = s - 257;
                const size_t n = LENGTH[l] + take(l < 8 || l == 28 ? 0 : (l - 4) / 4);
                const int d = symbol(distances_);
                check(d < 30);
                copy(BACK[d] + take(d < 4 ? 0 : (d - 2) / 2), n);
            }
        }
        const size_t n = out_.size() - before;
        if (gzip_ && n) crc_.add(&out_[before], n);
        size_ += uint32_t(n);
        return true;
    }

    void fixed() {
        uint8_t len[288];
        for (int i = 0; i < 288; ++i) len[i] = uint8_t(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
        literals_.build(len, 288);
        std::fill(len, len + 30, uint8_t(5));
        distances_.build(len, 30);
    }
    void dynamic() {
        static constexpr uint8_t ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nl = int(take(5)) + 257, nd = int(take(5)) + 1, nc = int(take(4)) + 4;
        uint8_t len[320 + 138] = {};
        for (int i = 0; i < nc; ++i) len[ORDER[i]] = uint8_t(take(3));
        Codes lengths;
        lengths.build(len, 19);
        std::fill(std::begin(len), std::end(len), uint8_t(0));
        for (int i = 0; i < nl + nd;) {
            const int s = symbol(lengths);
            if (s < 16) { len[i++] = uint8_t(s); continue; }
            check(s != 16 || i > 0);
            const uint8_t v = s == 16 ? len[i - 1] : 0;
            for (uint32_t n = s == 16 ? 3 + take(2) : s == 17 ? 3 + take(3) : 11 + take(7); n; --n) len[i++] = v;
            check(i <= nl + nd);
        }
        literals_.build(len, nl);
        distances_.build(len + nl, nd);
    }

    enum State : uint8_t { Head, Between, Stored, Coded } state_ = Head;
    bool gzip_, last_ = false;
    int members_ = 0;
    uint64_t bits_ = 0;
    int held_ = 0, beyond_ = 0;
    uint32_t stored_ = 0, size_ = 0;
    Codes literals_, distances_;
    Crc32 crc_;
};

// ---------------------------------------------------------------------------------------------------------------
// bzip2
// ---------------------------------------------------------------------------------------------------------------

class Bunzip final : public Unpacker {
public:
    using Unpacker::Unpacker;

private:
    uint32_t take(int n) {   // highest bit first, at most 32
        while (held_ < n) { bits_ = (bits_ << 8) | in_.byte(); held_ += 8; }
        held_ -= n;
        return uint32_t(bits_ >> held_ & ((uint64_t(1) << n) - 1));
    }

    // Codes of at most 20 bits. They are in order of their length, so the length is found by comparing.
    struct Codes {
        int32_t limit[22], base[22];   // the last code of a length (-1: none), and what leads from a code to its place in order
        std::array<uint16_t, 258> order;
        void build(const uint8_t* length, int n) {
            int at = 0;
            int32_t code = 0;
            for (int b = 1; b <= 20; ++b) {
                const int first = at;
                for (int i = 0; i < n; ++i) if (length[i] == b) order[size_t(at++)] = uint16_t(i);
                base[b] = first - code;
                code += at - first;
                limit[b] = code - 1;
                code <<= 1;
            }
        }
    };
    int symbol(const Codes& c, int n) {
        int32_t code = 0;
        for (int b = 1; b <= 20; ++b) {
            code = code << 1 | int32_t(take(1));
            if (code <= c.limit[b]) {
                const int32_t at = code + c.base[b];
                check(at >= 0 && at < n);
                return c.order[size_t(at)];
            }
        }
        throw Damaged(BROKEN);
    }

    bool more() override {
        if (!level_) {
            if (held_ < 8 && in_.at_end()) return false;
            if (files_ && take(8) != 'B') return false;   // something else behind the last stream
            if (!files_) check(take(8) == 'B');
            check(take(8) == 'Z' && take(8) == 'h');
            level_ = int(take(8)) - '0';
            check(level_ >= 1 && level_ <= 9);
            ++files_;
            whole_ = 0;
        }
        const uint32_t a = take(24), b = take(24);
        if (a == 0x177245 && b == 0x385090) {
            check(take(32) == whole_);
            held_ -= held_ % 8;
            level_ = 0;
            return true;
        }
        check(a == 0x314159 && b == 0x265359);
        const uint32_t crc = take(32);
        block();
        uint32_t c = ~0u;
        for (uint8_t x : out_part()) c = (c << 8) ^ CRC.high[(c >> 24) ^ x];
        check(~c == crc);
        whole_ = (whole_ << 1 | whole_ >> 31) ^ crc;
        return true;
    }

    struct Part { const uint8_t *a, *b; const uint8_t* begin() const { return a; } const uint8_t* end() const { return b; } };
    Part out_part() const { return {out_.data() + from_, out_.data() + out_.size()}; }

    void block() {
        from_ = out_.size();
        const bool randomised = take(1);
        check(!randomised);   // only a version before 1996 wrote such blocks
        const uint32_t origin = take(24);
        // the bytes that occur
        std::vector<uint8_t> front;
        const uint32_t groups = take(16);
        for (int g = 0; g < 16; ++g) if (groups >> (15 - g) & 1) {
            const uint32_t used = take(16);
            for (int i = 0; i < 16; ++i) if (used >> (15 - i) & 1) front.push_back(uint8_t(g * 16 + i));
        }
        check(!front.empty());
        const int symbols = int(front.size()) + 2;
        const int tables = int(take(3)), choices = int(take(15));
        check(tables >= 2 && tables <= 6 && choices >= 1);
        std::vector<uint8_t> choice(static_cast<size_t>(choices));
        uint8_t recent[6] = {0, 1, 2, 3, 4, 5};
        for (uint8_t& c : choice) {
            int j = 0;
            while (take(1)) check(++j < tables);
            c = recent[j];
            for (; j > 0; --j) recent[j] = recent[j - 1];
            recent[0] = c;
        }
        std::array<Codes, 6> codes;
        for (int t = 0; t < tables; ++t) {
            uint8_t length[258];
            int v = int(take(5));
            for (int i = 0; i < symbols; ++i) {
                for (;;) {
                    check(v >= 1 && v <= 20);
                    if (!take(1)) break;
                    v += take(1) ? -1 : 1;
                }
                length[i] = uint8_t(v);
            }
            codes[size_t(t)].build(length, symbols);
        }
        // the sorted block: runs, and places in the list of recent bytes
        const size_t most = size_t(level_) * 100000;
        next_.clear();
        uint32_t count[256] = {};
        size_t run = 0, weight = 1;
        const auto end_run = [&] {
            if (!run) return;
            check(run <= most - next_.size());
            count[front[0]] += uint32_t(run);
            next_.insert(next_.end(), run, front[0]);
            run = 0;
            weight = 1;
        };
        for (size_t group = 0, left = 0;;) {
            if (!left) { check(group < choice.size()); ++group; left = 50; }
            --left;
            const int s = symbol(codes[choice[group - 1]], symbols);
            if (s <= 1) { check(weight <= most); run += weight << s; weight <<= 1; continue; }
            end_run();
            if (s == symbols - 1) break;
            check(next_.size() < most);
            const uint8_t c = front[size_t(s) - 1];
            front.erase(front.begin() + (s - 1));
            front.insert(front.begin(), c);
            ++count[c];
            next_.push_back(c);
        }
        // undo the sorting: the upper bits of next_ link each byte to the one that follows it
        check(origin < next_.size());
        uint32_t start[256], sum = 0;
        for (int i = 0; i < 256; ++i) { start[i] = sum; sum += count[i]; }
        for (uint32_t i = 0; i < next_.size(); ++i) next_[start[next_[i] & 255]++] |= i << 8;
        // four equal bytes are followed by how many more there are
        uint32_t at = next_[origin] >> 8;
        int same = 0, before = -1;
        for (size_t i = 0; i < next_.size(); ++i) {
            const uint32_t e = next_[at];
            at = e >> 8;
            const uint8_t c = uint8_t(e);
            if (same == 4) { out_.insert(out_.end(), c, uint8_t(before)); same = 0; before = -1; continue; }
            same = c == before ? same + 1 : 1;
            before = c;
            out_.push_back(c);
        }
    }

    uint64_t bits_ = 0;
    int held_ = 0, level_ = 0, files_ = 0;
    uint32_t whole_ = 0;
    size_t from_ = 0;
    std::vector<uint32_t> next_;
};

// ---------------------------------------------------------------------------------------------------------------
// Zstandard
// ---------------------------------------------------------------------------------------------------------------

class Unzstd final : public Unpacker {
public:
    using Unpacker::Unpacker;

private:
    static constexpr size_t BLOCK = size_t(128) << 10;
    using View = std::pair<const uint8_t*, size_t>;   // bytes and how many

    // Bits from the end of a piece to its start; the highest set bit of the last byte marks where they begin.
    class Backward {
    public:
        explicit Backward(View v) : p_(v.first) {
            check(v.second > 0 && v.first[v.second - 1] != 0);
            left_ = int64_t(v.second) * 8 - std::countl_zero(v.first[v.second - 1]) - 1;
            size_ = v.second;
        }
        // The next n bits (at most 57). Below the start of the piece there are zeros.
        uint64_t peek(int n) const {
            if (!n || left_ <= 0) return 0;
            const int64_t from = left_ - n;
            if (from >= 0 && size_t(from >> 3) + 8 <= size_) return (load(p_ + (from >> 3)) >> (from & 7)) & mask(n);
            uint64_t v = 0;
            const int64_t first = std::max<int64_t>(from, 0);
            int got = 0;
            for (int64_t b = first >> 3; b < int64_t(size_) && got < 64; ++b, got += 8) v |= uint64_t(p_[b]) << got;
            v >>= first & 7;
            const int real = int(left_ - first);
            return (v & mask(real)) << (first - from);
        }
        uint64_t take(int n) { const uint64_t v = peek(n); left_ -= n; return v; }
        void drop(int n) { left_ -= n; }
        int64_t left() const { return left_; }

    private:
        static uint64_t mask(int n) { return n >= 64 ? ~uint64_t(0) : (uint64_t(1) << n) - 1; }
        static uint64_t load(const uint8_t* p) {
            if constexpr (std::endian::native == std::endian::little) { uint64_t v; std::memcpy(&v, p, 8); return v; }
            else return le(p, 8);
        }
        const uint8_t* p_;
        int64_t left_ = 0;
        size_t size_ = 0;
    };

    // A table of a finite state code: each state gives a symbol and the way to the next state
    struct States {
        struct Entry { uint8_t symbol, bits; uint16_t next; };
        std::vector<Entry> at;
        int log = 0;
        void one(uint8_t symbol) { log = 0; at.assign(1, {symbol, 0, 0}); }
        void build(const int16_t* share, int n, int table_log) {
            log = table_log;
            const uint32_t size = 1u << log, mask = size - 1, step = (size >> 1) + (size >> 3) + 3;
            at.assign(size, {});
            uint16_t next[256];
            uint32_t high = size, pos = 0;
            for (int s = 0; s < n; ++s) if (share[s] == -1) { at[--high].symbol = uint8_t(s); next[s] = 1; }
            for (int s = 0; s < n; ++s) {
                if (share[s] <= 0) continue;
                next[s] = uint16_t(share[s]);
                for (int i = 0; i < share[s]; ++i) {
                    at[pos].symbol = uint8_t(s);
                    do pos = (pos + step) & mask; while (pos >= high);
                }
            }
            check(pos == 0);
            for (Entry& e : at) {
                const uint16_t k = next[e.symbol]++;
                e.bits = uint8_t(log - (std::bit_width(k) - 1));
                e.next = uint16_t((uint32_t(k) << e.bits) - size);
            }
        }
        // Reads the description of a table; returns how many bytes it took.
        size_t read(View v, int most_log, int most_symbols) {
            int64_t bit = 0;
            const auto take = [&](int n) {
                uint32_t x = 0;
                for (int i = 0; i < n; ++i, ++bit) { check(size_t(bit >> 3) < v.second); x |= uint32_t(v.first[bit >> 3] >> (bit & 7) & 1) << i; }
                return int(x);
            };
            const int table_log = take(4) + 5;
            check(table_log <= most_log);
            int16_t share[256] = {};
            int left = 1 << table_log, n = 0;
            while (left > 0) {
                check(n < most_symbols);
                const int bits = std::bit_width(unsigned(left + 1));
                // the lower values are one bit shorter
                int x = take(bits - 1);
                const int shorter = (1 << bits) - 1 - (left + 1);
                if (x >= shorter) { x |= take(1) << (bits - 1); if (x >= 1 << (bits - 1)) x -= shorter; }
                const int s = x - 1;
                share[n++] = int16_t(s);
                left -= s < 0 ? 1 : s;
                if (s == 0) for (int more = 3; more == 3;) { more = take(2); n += more; check(n <= most_symbols); }
            }
            check(left == 0);
            build(share, n, table_log);
            return size_t((bit + 7) >> 3);
        }
    };

    // The Huffman code of the literals
    struct Literals {
        std::vector<uint16_t> at;   // symbol << 8 | bits
        int log = 0;
        size_t read(View v) {
            check(v.second > 0);
            uint8_t weight[256] = {};
            int n = 0;
            const uint8_t head = v.first[0];
            size_t used = 1;
            if (head >= 128) {
                n = head - 127;
                used += size_t(n + 1) / 2;
                check(used <= v.second);
                for (int i = 0; i < n; ++i) weight[i] = uint8_t(v.first[1 + i / 2] >> (i % 2 ? 0 : 4) & 15);
            } else {
                used += head;
                check(used <= v.second);
                States t;
                const size_t table = t.read({v.first + 1, head}, 6, 13);
                check(table < head);
                Backward b({v.first + 1 + table, head - table});
                size_t s[2];
                for (size_t& x : s) x = size_t(b.take(t.log));
                check(b.left() >= 0);
                for (int turn = 0;; turn ^= 1) {
                    const auto& e = t.at[s[turn]];
                    check(n < 254);
                    weight[n++] = e.symbol;
                    s[turn] = e.next + size_t(b.take(e.bits));
                    if (b.left() < 0) { weight[n++] = t.at[s[turn ^ 1]].symbol; break; }
                }
            }
            // the weight of the last symbol fills the table up
            uint32_t sum = 0;
            for (int i = 0; i < n; ++i) { check(weight[i] <= 12); if (weight[i]) sum += 1u << (weight[i] - 1); }
            check(sum > 0);
            log = std::bit_width(sum);
            check(log <= 11);
            const uint32_t rest = (1u << log) - sum;
            check(std::has_single_bit(rest));
            weight[n++] = uint8_t(std::bit_width(rest));
            at.clear();
            at.reserve(size_t(1) << log);
            for (int w = 1; w <= log; ++w)
                for (int s = 0; s < n; ++s) if (weight[s] == w) at.insert(at.end(), size_t(1) << (w - 1), uint16_t(s << 8 | (log + 1 - w)));
            check(at.size() == size_t(1) << log);
            return used;
        }
        void decode(View v, uint8_t* to, size_t n) const {
            Backward b(v);
            const uint16_t* const table = at.data();
            for (size_t i = 0; i < n; ++i) {
                const uint16_t e = table[b.peek(log)];
                to[i] = uint8_t(e >> 8);
                b.drop(e & 255);
            }
            check(b.left() == 0);
        }
    };

    bool more() override {
        if (!in_frame_) return frame();
        const uint32_t head = uint32_t(in_.number(3));
        const uint32_t kind = head >> 1 & 3, size = head >> 3;
        const size_t before = out_.size();
        check(kind != 3 && size <= BLOCK);
        if (kind == 0) { out_.resize(before + size); if (size) in_.bytes(&out_[before], size); }
        else if (kind == 1) out_.insert(out_.end(), size, in_.byte());
        else { block_.resize(size); check(size > 0); in_.bytes(block_.data(), size); coded({block_.data(), size}); }
        const size_t n = out_.size() - before;
        check(n <= BLOCK);
        if (n && sum_) hash_.add(&out_[before], n);
        frame_size_ += n;
        if (head & 1) {
            if (sum_) check(in_.number(4) == (hash_.value() & 0xffffffff));
            check(!sized_ || frame_size_ == expected_);
            in_frame_ = false;
        }
        return true;
    }

    bool frame() {
        if (in_.at_end()) return false;
        const uint32_t magic = uint32_t(in_.number(4));
        if ((magic & 0xfffffff0) == 0x184d2a50) {   // a frame for other programs
            for (uint32_t n = uint32_t(in_.number(4)); n; --n) in_.byte();
            return true;
        }
        check(magic == 0xfd2fb528);
        const uint8_t head = in_.byte();
        check(!(head & 8));
        const bool single = head & 32;
        uint64_t window = 0;
        if (!single) {
            const uint8_t b = in_.byte();
            const uint64_t base = uint64_t(1) << (10 + (b >> 3));
            window = base + base / 8 * (b & 7);
        }
        static constexpr int DICTIONARY[4] = {0, 1, 2, 4};
        if (head & 3) check(in_.number(DICTIONARY[head & 3]) == 0);   // packed with a dictionary that is not here
        const int size_bytes = head >> 6 ? 1 << (head >> 6) : single;
        sized_ = size_bytes > 0;
        expected_ = sized_ ? in_.number(size_bytes) + (size_bytes == 2 ? 256 : 0) : 0;
        if (single) window = expected_;
        if (window > uint64_t(1) << 31) throw Damaged("The file needs too much memory to unpack");
        window_ = size_t(window);
        sum_ = head & 4;
        hash_ = Xxh64();
        frame_size_ = 0;
        recent_[0] = 1; recent_[1] = 4; recent_[2] = 8;
        huffman_.log = 0;
        for (States& t : tables_) t.at.clear();
        in_frame_ = true;
        return true;
    }

    void coded(View v) {
        const uint8_t* p = v.first;
        const uint8_t* const end = p + v.second;
        // ----- the literals
        const int kind = p[0] & 3, form = p[0] >> 2 & 3;
        size_t n = 0;
        if (kind < 2) {
            const int bytes = form == 1 ? 2 : form == 3 ? 3 : 1;
            check(end - p >= bytes);
            n = size_t(le(p, bytes) >> (form & 1 ? 4 : 3));
            p += bytes;
            check(n <= BLOCK);
            if (kind == 0) { check(size_t(end - p) >= n); literal_.assign(p, p + n); p += n; }
            else { check(end > p); literal_.assign(n, *p++); }
        } else {
            const int bytes = form < 2 ? 3 : form + 2, bits = form < 2 ? 10 : form == 2 ? 14 : 18;
            check(end - p >= bytes);
            const uint64_t h = le(p, bytes) >> 4;
            n = size_t(h & ((1u << bits) - 1));
            size_t packed = size_t(h >> bits & ((1u << bits) - 1));
            p += bytes;
            check(n <= BLOCK && size_t(end - p) >= packed);
            const uint8_t* const next = p + packed;
            if (kind == 2) { const size_t used = huffman_.read({p, packed}); p += used; packed -= used; }
            check(huffman_.log > 0);
            literal_.resize(n);
            if (form == 0) huffman_.decode({p, packed}, literal_.data(), n);
            else {
                check(packed >= 6);
                size_t part[4] = {size_t(le(p, 2)), size_t(le(p + 2, 2)), size_t(le(p + 4, 2)), 0};
                check(part[0] + part[1] + part[2] + 6 <= packed);
                part[3] = packed - 6 - part[0] - part[1] - part[2];
                p += 6;
                const size_t quarter = (n + 3) / 4;
                check(quarter * 3 <= n);
                for (size_t i = 0; i < 4; ++i) {
                    huffman_.decode({p, part[i]}, literal_.data() + i * quarter, i < 3 ? quarter : n - 3 * quarter);
                    p += part[i];
                }
            }
            p = next;
        }
        // ----- the sequences: some literals, then a copy
        check(p < end);
        size_t count = *p++;
        if (count >= 128) {
            const bool longer = count == 255;
            check(end - p >= (longer ? 2 : 1));
            count = longer ? size_t(le(p, 2)) + 0x7f00 : ((count - 128) << 8) + p[0];
            p += longer ? 2 : 1;
        }
        if (!count) { check(p == end); out_.insert(out_.end(), literal_.begin(), literal_.end()); return; }
        check(p < end);
        const uint8_t modes = *p++;
        check(!(modes & 3));
        for (size_t t = 0; t < 3; ++t) p += table(t, modes >> (6 - 2 * t) & 3, {p, size_t(end - p)});
        Backward b({p, size_t(end - p)});
        const States &ll = tables_[0], &of = tables_[1], &ml = tables_[2];
        size_t sl = size_t(b.take(ll.log)), so = size_t(b.take(of.log)), sm = size_t(b.take(ml.log)), used = 0;
        const size_t start = out_.size();
        out_.reserve(start + BLOCK);
        while (count--) {
            const auto el = ll.at[sl], eo = of.at[so], em = ml.at[sm];
            check(el.symbol < 36 && eo.symbol < 32 && em.symbol < 53);
            const uint64_t value = (uint64_t(1) << eo.symbol) + b.take(eo.symbol);
            const size_t match = MATCH[em.symbol] + size_t(b.take(MATCH_BITS[em.symbol]));
            const size_t run = RUN[el.symbol] + size_t(b.take(RUN_BITS[el.symbol]));
            if (count) {
                sl = el.next + size_t(b.take(el.bits));
                sm = em.next + size_t(b.take(em.bits));
                so = eo.next + size_t(b.take(eo.bits));
            }
            check(b.left() >= 0);
            uint64_t back;
            if (value > 3) { back = value - 3; recent_[2] = recent_[1]; recent_[1] = recent_[0]; recent_[0] = back; }
            else {
                const size_t i = size_t(value) - 1 + (run == 0);
                back = i < 3 ? recent_[i] : recent_[0] - 1;
                if (i > 1) recent_[2] = recent_[1];
                if (i > 0) { recent_[1] = recent_[0]; recent_[0] = back; }
            }
            check(run <= literal_.size() - used && out_.size() - start + run + match <= BLOCK);
            out_.insert(out_.end(), literal_.begin() + std::ptrdiff_t(used), literal_.begin() + std::ptrdiff_t(used + run));
            used += run;
            check(back <= frame_size_ + (out_.size() - start));
            copy(size_t(back), match);
        }
        check(b.left() == 0);
        out_.insert(out_.end(), literal_.begin() + std::ptrdiff_t(used), literal_.end());
    }

    // Prepares the table for the lengths of literals (0), the distances (1) or the lengths of copies (2)
    size_t table(size_t which, int mode, View v) {
        static constexpr int LOG[3] = {6, 5, 6}, MOST_LOG[3] = {9, 8, 9}, SYMBOLS[3] = {36, 32, 53}, USUAL_SYMBOLS[3] = {36, 29, 53};
        static constexpr int16_t USUAL[3][53] = {
            {4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1},
            {1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1},
            {1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1}};
        States& t = tables_[which];
        if (mode == 0) { t.build(USUAL[which], USUAL_SYMBOLS[which], LOG[which]); return 0; }
        if (mode == 1) { check(v.second > 0); t.one(v.first[0]); return 1; }
        if (mode == 2) return t.read(v, MOST_LOG[which], SYMBOLS[which]);
        check(!t.at.empty());   // the one of the block before
        return 0;
    }

    static constexpr uint32_t RUN[36] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536};
    static constexpr uint8_t RUN_BITS[36] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    static constexpr uint32_t MATCH[53] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
                                           35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539};
    static constexpr uint8_t MATCH_BITS[53] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                               1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

    bool in_frame_ = false, sum_ = false, sized_ = false;
    uint64_t frame_size_ = 0, expected_ = 0;
    uint64_t recent_[3] = {1, 4, 8};
    std::vector<uint8_t> block_, literal_;
    Literals huffman_;
    States tables_[3];
    Xxh64 hash_;
};

// ---------------------------------------------------------------------------------------------------------------
// zip
// ---------------------------------------------------------------------------------------------------------------

// Compares a file of a zip archive with the size and checksum in the archive's list
class Checked final : public ByteStream {
public:
    Checked(std::unique_ptr<ByteStream> in, uint64_t size, uint32_t crc) : in_(std::move(in)), left_(size), crc_(crc) {}
    size_t read(uint8_t* to, size_t n) override {
        const size_t got = in_->read(to, n);
        sum_.add(to, got);
        if (error_.empty()) error_ = in_->failed();
        if (error_.empty() && (got > left_ || (got < n && (got < left_ || sum_.value() != crc_)))) error_ = BROKEN;
        left_ -= std::min<uint64_t>(left_, got);
        return got;
    }
    const std::string& failed() const override { return error_; }

private:
    std::unique_ptr<ByteStream> in_;
    uint64_t left_;
    uint32_t crc_;
    Crc32 sum_;
    std::string error_;
};

}  // namespace

std::unique_ptr<ByteStream> unpacked(std::unique_ptr<ByteStream> in, Packing how) {
    switch (how) {
        case Packing::Deflate: return std::make_unique<Inflater>(std::move(in), false);
        case Packing::Gzip: return std::make_unique<Inflater>(std::move(in), true);
        case Packing::Bzip2: return std::make_unique<Bunzip>(std::move(in));
        case Packing::Zstd: return std::make_unique<Unzstd>(std::move(in));
        default: return in;
    }
}

std::unique_ptr<ByteStream> file_part(const fs::path& p, uint64_t from, uint64_t size, uint64_t* done) {
    return std::make_unique<FilePart>(p, from, size, done);
}

bool zip_entries(const fs::path& zip, std::vector<ZipEntry>& out, std::string& err) {
    out.clear();
    std::error_code ec;
    const uint64_t size = fs::file_size(zip, ec);
    std::ifstream in(zip, std::ios::binary);
    err = "This .zip archive could not be read.";
    if (ec || !in || size < 22) return false;
    const auto load = [&](uint64_t at, uint64_t n, std::vector<uint8_t>& v) {
        if (at > size || n > size - at) return false;
        v.resize(size_t(n));
        in.clear();
        in.seekg(std::streamoff(at));
        in.read(reinterpret_cast<char*>(v.data()), std::streamsize(n));
        return uint64_t(in.gcount()) == n;
    };
    // the end of the archive says where its list is; a comment of up to 64 KB may follow
    std::vector<uint8_t> d;
    const uint64_t tail = std::min<uint64_t>(size, 22 + 0xffff);
    if (!load(size - tail, tail, d)) return false;
    size_t at = d.size() - 22;
    while (le(&d[at], 4) != 0x06054b50) if (at-- == 0) return false;
    uint64_t count = le(&d[at + 10], 2), length = le(&d[at + 12], 4), from = le(&d[at + 16], 4);
    if (count == 0xffff || length == 0xffffffff || from == 0xffffffff) {   // the larger numbers of zip64
        if (at < 20 || le(&d[at - 20], 4) != 0x07064b50 || !load(le(&d[at - 12], 8), 56, d) || le(&d[0], 4) != 0x06064b50) return false;
        count = le(&d[32], 8); length = le(&d[40], 8); from = le(&d[48], 8);
    }
    if (!load(from, length, d)) return false;
    at = 0;
    for (; count; --count) {
        if (d.size() - at < 46 || le(&d[at], 4) != 0x02014b50) return false;
        ZipEntry e;
        e.encrypted = d[at + 8] & 1;
        e.method = uint16_t(le(&d[at + 10], 2));
        e.crc = uint32_t(le(&d[at + 16], 4));
        e.packed = le(&d[at + 20], 4);
        e.size = le(&d[at + 24], 4);
        const size_t name = size_t(le(&d[at + 28], 2)), extra = size_t(le(&d[at + 30], 2)), comment = size_t(le(&d[at + 32], 2));
        e.header = le(&d[at + 42], 4);
        at += 46;
        if (d.size() - at < name + extra + comment) return false;
        e.name.assign(reinterpret_cast<const char*>(d.data()) + at, name);
        std::replace(e.name.begin(), e.name.end(), '\\', '/');
        for (size_t x = at + name, end = x + extra; end - x >= 4;) {
            const size_t id = size_t(le(&d[x], 2)), n = size_t(le(&d[x + 2], 2));
            x += 4;
            if (n > end - x) break;
            if (id == 1) {
                size_t k = x;
                for (uint64_t* v : {&e.size, &e.packed, &e.header}) if (*v == 0xffffffff && k + 8 <= x + n) { *v = le(&d[k], 8); k += 8; }
            }
            x += n;
        }
        at += name + extra + comment;
        if (!e.name.empty() && e.name.back() != '/') out.push_back(std::move(e));
    }
    err.clear();
    return true;
}

std::unique_ptr<ByteStream> zip_open(const fs::path& zip, const ZipEntry& e, std::string& err, uint64_t* done) {
    if (e.encrypted) { err = "The files in this archive are protected by a password. Unpack it first."; return nullptr; }
    Packing how;
    switch (e.method) {
        case 0: how = Packing::Stored; break;
        case 8: how = Packing::Deflate; break;
        case 12: how = Packing::Bzip2; break;
        case 93: how = Packing::Zstd; break;
        default: err = "This .zip archive is packed in a way rsBase does not know. Unpack it first."; return nullptr;
    }
    uint8_t head[30] = {};
    if (file_part(zip, e.header, sizeof head)->read(head, sizeof head) < sizeof head || le(head, 4) != 0x04034b50) { err = "This .zip archive could not be read."; return nullptr; }
    const uint64_t from = e.header + sizeof head + le(head + 26, 2) + le(head + 28, 2);
    return std::make_unique<Checked>(unpacked(file_part(zip, from, e.packed, done), how), e.size, e.crc);
}

}  // namespace rs

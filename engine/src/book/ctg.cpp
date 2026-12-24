// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "book/ctg.hpp"

#include "core/movegen.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>
#include <fstream>
#include <unordered_set>

namespace rs::Book {

namespace {

namespace fs = std::filesystem;

const size_t PAGE = 4096;
const size_t STATS = 33;   // bytes after the moves of a position

// One entry for every value of a move byte. Piece: P N B R Q K, or x for a value no move uses.
const char PIECE[257] =
    "PNxQPQPxQBKxPBRNxxBKPBxxPxQBxBxxxRBQPxBPQQNxxPBQNQBxNxNQQQBQBxxx"
    "xQQxKQxxxxPQNQxxRxRxBPxxxxxxPxxPxQPQxxBKxRBxxxRQxxBxQxxxxBRRPRQR"
    "QRPxxNRRxxNPKxQQxxQxQxPKRRQPxQxBQxQPxRxxxRxQxRQxQPBxxRxQxBxPQQKx"
    "xBBBRRQPPQBPBRxPxPNNxxxQRQNPxxPKNRxRxQPQRNxPPQQRQQxNRBxNQQQQxQQx";
// which of the mover's pieces of that kind, counting a1, a2, ... a8, b1, ...
const int8_t NTH[256] = {
     5,  2,  9,  2,  2,  1,  4,  9,  2,  2,  1,  9,  1,  1,  2,  1,
     9,  9,  1,  1,  8,  1,  9,  9,  7,  9,  2,  1,  9,  2,  9,  9,
     9,  2,  2,  2,  8,  9,  1,  3,  1,  1,  2,  9,  9,  6,  1,  1,
     2,  1,  2,  9,  1,  9,  1,  1,  2,  1,  1,  2,  1,  9,  9,  9,
     9,  2,  1,  9,  1,  1,  9,  9,  9,  9,  8,  1,  2,  2,  9,  9,
     1,  9,  1,  9,  2,  3,  9,  9,  9,  9,  9,  9,  7,  9,  9,  5,
     9,  1,  2,  2,  9,  9,  1,  1,  9,  2,  1,  0,  9,  9,  1,  2,
     9,  9,  2,  9,  1,  9,  9,  9,  9,  2,  1,  2,  3,  2,  1,  1,
     1,  1,  6,  9,  9,  1,  1,  1,  9,  9,  1,  1,  1,  9,  2,  1,
     9,  9,  2,  9,  1,  9,  2,  1,  1,  1,  1,  3,  9,  1,  9,  2,
     2,  9,  1,  8,  9,  2,  9,  9,  9,  2,  9,  2,  9,  2,  2,  9,
     2,  6,  1,  9,  9,  2,  9,  1,  9,  2,  9,  5,  2,  2,  1,  9,
     9,  1,  2,  1,  2,  2,  2,  7,  7,  2,  2,  6,  2,  1,  9,  4,
     9,  2,  2,  2,  9,  9,  9,  1,  2,  1,  1,  1,  9,  9,  5,  1,
     2,  1,  9,  2,  9,  1,  4,  1,  1,  1,  9,  4,  1,  1,  2,  1,
     2,  1,  9,  2,  2,  2,  0,  1,  2,  2,  2,  2,  9,  1,  2,  9,
};
// ranks towards the opponent, to be taken modulo 8
const int8_t FORWARD[256] = {
     1, -1,  9,  0,  1,  1,  1,  9,  0,  6, -1,  9,  1,  3,  0, -1,
     9,  9,  7,  1,  1,  5,  9,  9,  1,  9,  6,  1,  9,  7,  9,  9,
     9,  0,  2,  6,  1,  9,  7,  1,  5,  0, -2,  9,  9,  1,  1,  0,
    -2,  0,  5,  9,  2,  9,  1,  4,  4,  0,  6,  5,  5,  9,  9,  9,
     9,  5,  7,  9, -1,  3,  9,  9,  9,  9,  2,  5,  2,  1,  9,  9,
     6,  9,  0,  9,  1,  1,  9,  9,  9,  9,  9,  9,  1,  9,  9,  2,
     9,  6,  2,  7,  9,  9,  3,  1,  9,  7,  4,  0,  9,  9,  0,  7,
     9,  9,  7,  9,  0,  9,  9,  9,  9,  6,  3,  6,  1,  1,  3,  0,
     6,  1,  1,  9,  9,  2,  0,  5,  9,  9, -2,  1, -1,  9,  2,  0,
     9,  9,  1,  9,  3,  9,  1,  0,  0,  4,  6,  2,  9,  2,  9,  4,
     3,  9,  2,  1,  9,  5,  9,  9,  9,  0,  9,  6,  9,  0,  3,  9,
     4,  2,  6,  9,  9,  0,  9,  5,  9,  3,  9,  1,  0,  2,  0,  9,
     9,  2,  2,  2,  0,  4,  5,  1,  2,  7,  3,  1,  5,  0,  9,  1,
     9,  1,  1,  1,  9,  9,  9,  1,  0,  2, -2,  2,  9,  9,  1,  1,
    -1,  7,  9,  3,  9,  0,  2,  4,  2, -1,  9,  1,  1,  7,  1,  0,
     0,  1,  9,  2,  2,  1,  0,  1,  0,  6,  0,  2,  9,  7,  3,  9,
};
// files towards the a-file, to be taken modulo 8
const int8_t LEFT[256] = {
    -1,  2,  9, -2,  0,  0,  1,  9, -4, -6,  0,  9,  1, -3, -3,  2,
     9,  9, -7,  0, -1, -5,  9,  9,  0,  9,  0,  1,  9, -7,  9,  9,
     9, -7,  2, -6,  1,  9,  7,  1, -5, -6, -1,  9,  9, -1, -1, -1,
     1, -3, -5,  9, -1,  9, -2,  0,  4, -5, -6,  5,  5,  9,  9,  9,
     9, -5,  7,  9, -1, -3,  9,  9,  9,  9,  0,  5, -1,  0,  9,  9,
     0,  9, -6,  9,  1,  0,  9,  9,  9,  9,  9,  9, -1,  9,  9,  0,
     9, -6,  0,  7,  9,  9,  3, -1,  9,  0, -4,  0,  9,  9, -5, -7,
     9,  9,  7,  9, -2,  9,  9,  9,  9,  6,  0,  0, -1,  0,  3, -1,
     6,  0,  1,  9,  9,  1, -7,  0,  9,  9, -1, -1,  1,  9,  2, -7,
     9,  9, -1,  9,  0,  9, -1,  1, -3,  0,  0,  0,  9,  0,  9,  4,
     0,  9, -2,  0,  9,  0,  9,  9,  9, -2,  9,  6,  9, -4, -3,  9,
     0,  0,  6,  9,  9, -5,  9,  0,  9, -3,  9,  0, -5,  0, -1,  9,
     9, -2, -2,  2, -1,  0,  0,  1,  0,  0,  3,  0,  5, -2,  9,  0,
     9,  1, -2,  2,  9,  9,  9,  1, -6,  2,  1,  0,  9,  9,  1,  1,
    -2,  0,  9,  0,  9, -4,  0, -4,  0, -2,  9, -1,  0, -7,  1, -4,
    -7, -1,  9,  1,  0, -1,  0,  2, -1,  0, -3, -2,  9,  0,  3,  9,
};

uint32_t be16(const uint8_t* p) { return (uint32_t(p[0]) << 8) | p[1]; }
uint32_t be24(const uint8_t* p) { return (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2]; }

uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

// How the file sees a position: always with the side to move playing up the board, and with the files turned
// round when that side's king stands on the a- to d-file and nobody can castle any more.
struct View {
    bool flip, mirror;
    explicit View(const Position& pos)
        : flip(pos.side_to_move() == BLACK),
          mirror(file_of(pos.king_square(pos.side_to_move())) < FILE_E && pos.castling_rights() == NO_CASTLING) {}
    Square real(int file, int rank) const { return make_square(File(mirror ? 7 - file : file), Rank(flip ? 7 - rank : rank)); }
};

// The piece on a square of the file's board; "ours" is the side to move
struct Seen { PieceType type; bool ours; };
Seen seen(const Position& pos, const View& v, int file, int rank) {
    const Piece pc = pos.piece_on(v.real(file, rank));
    if (pc == NO_PIECE) return {NO_PIECE_TYPE, false};
    return {type_of(pc), color_of(pc) == pos.side_to_move()};
}

// Writes the low `count` bits of `bits`, lowest first, at bit `at` of the string (the first bit of a byte is its
// highest).
void put_bits(uint8_t* buf, int at, unsigned bits, int count) {
    for (int i = 0; i < count; ++i, bits >>= 1)
        if (bits & 1) buf[(at + i) / 8] |= uint8_t(1u << (7 - (at + i) % 8));
}

// Can the side to move take en passant, going by the pawns alone?
bool ep_capturable(const Position& pos) {
    const Square ep = pos.ep_square();
    if (ep == SQ_NONE) return false;
    const Color us = pos.side_to_move();
    const int rank = int(rank_of(ep)) + (us == WHITE ? -1 : 1);
    for (int df : {-1, 1}) {
        const int file = int(file_of(ep)) + df;
        if (file < 0 || file > 7 || rank < 0 || rank > 7) continue;
        if (pos.piece_on(make_square(File(file), Rank(rank))) == make_piece(us, PAWN)) return true;
    }
    return false;
}

// The move a byte stands for in this position, or MOVE_NONE
Move decode(const Position& pos, uint8_t byte) {
    const View v(pos);
    const Color us = pos.side_to_move();
    MoveList legal;
    MoveGen::generate_legal(pos, legal);
    if (byte == 107 || byte == 246) {   // castling short and long
        const Square target = make_square(byte == 107 ? FILE_G : FILE_C, us == WHITE ? RANK_1 : RANK_8);
        for (Move m : legal)
            if (m.type_of() == CASTLING && castling_king_to(m.from_sq(), m.to_sq()) == target) return m;
        return MOVE_NONE;
    }
    PieceType want = NO_PIECE_TYPE;
    switch (PIECE[byte]) {
        case 'P': want = PAWN; break;
        case 'N': want = KNIGHT; break;
        case 'B': want = BISHOP; break;
        case 'R': want = ROOK; break;
        case 'Q': want = QUEEN; break;
        case 'K': want = KING; break;
        default: return MOVE_NONE;
    }
    int from_file = -1, from_rank = -1, count = 0;
    for (int file = 0; file < 8 && from_file < 0; ++file)
        for (int rank = 0; rank < 8; ++rank) {
            const Seen s = seen(pos, v, file, rank);
            if (s.ours && s.type == want && ++count == NTH[byte]) { from_file = file; from_rank = rank; break; }
        }
    if (from_file < 0) return MOVE_NONE;
    const int to_file = (from_file - LEFT[byte] + 8) % 8, to_rank = (from_rank + FORWARD[byte] + 8) % 8;
    const Square from = v.real(from_file, from_rank), to = v.real(to_file, to_rank);
    Move found = MOVE_NONE;
    for (Move m : legal) {
        if (m.type_of() == CASTLING || m.from_sq() != from || m.to_sq() != to) continue;
        // the byte does not say what a pawn becomes; books mean the queen
        if (m.type_of() != PROMOTION || m.promotion_type() == QUEEN) return m;
        found = m;
    }
    return found;
}

// The parts of one position entry
struct Entry {
    const uint8_t* moves;   // pairs of move byte and mark
    int count;
    const uint8_t* stats;
    explicit Entry(const uint8_t* e) {
        const int sig = e[0] & 31, len = e[sig];
        moves = e + sig + 1;
        count = (len - 1) / 2;
        stats = e + sig + len;
    }
};

} // namespace

Move CtgBook::decode_move(const Position& pos, uint8_t byte) { return decode(pos, byte); }

bool is_ctg(const std::string& path) {
    if (path.size() < 4) return false;
    std::string end = path.substr(path.size() - 4);
    for (char& c : end) c = char(std::tolower(static_cast<unsigned char>(c)));
    return end == ".ctg";
}

std::vector<uint8_t> CtgBook::signature(const Position& pos, bool with_ep) {
    const View v(pos);
    uint8_t buf[64] = {};
    int at = 8;   // the first byte is filled in last
    for (int file = 0; file < 8; ++file)
        for (int rank = 0; rank < 8; ++rank) {
            const Seen s = seen(pos, v, file, rank);
            unsigned bits = 0;
            int count = 1;
            switch (s.type) {
                case PAWN:   bits = s.ours ? 0x03 : 0x07; count = 3; break;
                case KNIGHT: bits = s.ours ? 0x09 : 0x19; count = 5; break;
                case BISHOP: bits = s.ours ? 0x05 : 0x15; count = 5; break;
                case ROOK:   bits = s.ours ? 0x0D : 0x1D; count = 5; break;
                case QUEEN:  bits = s.ours ? 0x11 : 0x31; count = 6; break;
                case KING:   bits = s.ours ? 0x01 : 0x21; count = 6; break;
                default: break;
            }
            put_bits(buf, at, bits, count);
            at += count;
        }
    // Castling rights and the en passant file end the string, flush with the end of its last byte.
    const Color us = pos.side_to_move();
    const int rights = pos.castling_rights();
    unsigned castle = 0;
    if (rights & (us == WHITE ? WHITE_OO : BLACK_OO)) castle |= 4;
    if (rights & (us == WHITE ? WHITE_OOO : BLACK_OOO)) castle |= 8;
    if (rights & (us == WHITE ? BLACK_OO : WHITE_OO)) castle |= 1;
    if (rights & (us == WHITE ? BLACK_OOO : WHITE_OOO)) castle |= 2;
    const bool ep = with_ep && pos.ep_square() != SQ_NONE;
    unsigned flags = castle;
    int flag_len = castle ? 4 : 0;
    if (ep) {
        int file = file_of(pos.ep_square());
        if (v.mirror) file = 7 - file;
        flags <<= 3;
        for (int i = 0; i < 3; ++i) if (file & (1 << i)) flags |= 1u << (2 - i);
        flag_len += 3;
    }
    if (8 - at % 8 < flag_len) at += 8 - at % 8;   // the flags do not fit into this byte any more
    int pad = 8 - at % 8 - flag_len;
    if (pad < 0) pad += 8;
    at += pad;
    put_bits(buf, at, flags, flag_len);
    at += flag_len;
    const int len = (at + 7) / 8;
    buf[0] = uint8_t(len | (ep ? 0x20 : 0) | (castle ? 0x40 : 0));
    return std::vector<uint8_t>(buf, buf + len);
}

bool CtgBook::open(const fs::path& file, std::string& err) {
    data_.clear();
    index_.clear();
    pages_ = damaged_ = 0;
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    if (ec) { err = "Could not open the book"; return false; }
    if (size < PAGE) { err = "This is not a ChessBase opening book"; return false; }
    if (size > (2ull << 30)) { err = "This book is larger than 2 GB, which is more than can be read"; return false; }
    {
        std::ifstream in(file, std::ios::binary);
        data_.resize(size_t(size));
        if (!in || !in.read(reinterpret_cast<char*>(data_.data()), std::streamsize(size))) { data_.clear(); err = "Could not open the book"; return false; }
    }
    // The first page is the file's own header. Every further page: the number of positions, the bytes in use, and
    // the positions one after another.
    for (size_t page = PAGE; page + PAGE <= data_.size(); page += PAGE) {
        ++pages_;
        const uint8_t* p = data_.data() + page;
        const size_t count = be16(p), used = be16(p + 2);
        if (used < 4 || used > PAGE) { ++damaged_; continue; }
        size_t at = 4;
        for (size_t i = 0; i < count; ++i) {
            if (at >= used) { ++damaged_; break; }
            const size_t sig = p[at] & 31;
            if (sig < 2 || at + sig >= used) { ++damaged_; break; }
            const size_t moves = p[at + sig];
            if (moves < 1 || moves % 2 == 0 || at + sig + moves + STATS > used) { ++damaged_; break; }
            index_.push_back({fnv(p + at, sig), uint32_t(page + at)});
            at += sig + moves + STATS;
        }
    }
    if (index_.empty()) { data_.clear(); err = "This is not a ChessBase opening book"; return false; }
    std::sort(index_.begin(), index_.end(), [](const Slot& a, const Slot& b) { return a.hash < b.hash; });
    return true;
}

const uint8_t* CtgBook::find(const std::vector<uint8_t>& sig) const {
    const uint64_t h = fnv(sig.data(), sig.size());
    auto it = std::lower_bound(index_.begin(), index_.end(), h, [](const Slot& s, uint64_t v) { return s.hash < v; });
    for (; it != index_.end() && it->hash == h; ++it) {
        const uint8_t* e = data_.data() + it->offset;
        // the first byte holds the length and the two flags, so comparing the bytes compares those as well
        if (std::memcmp(e, sig.data(), sig.size()) == 0) return e;
    }
    return nullptr;
}

// The file notes the en passant file only when the pawn can be taken. Books written by other programs are not
// always that strict, so the other spelling is tried as well.
const uint8_t* CtgBook::find(const Position& pos) const {
    if (index_.empty()) return nullptr;
    const bool ep = ep_capturable(pos);
    if (const uint8_t* e = find(signature(pos, ep))) return e;
    if (pos.ep_square() == SQ_NONE) return nullptr;
    return find(signature(pos, !ep));
}

bool CtgBook::has(const Position& pos) const { return find(pos) != nullptr; }

std::vector<CtgMove> CtgBook::moves(const Position& position) const { return moves_of(position, find(position)); }

std::vector<CtgMove> CtgBook::moves_of(const Position& position, const uint8_t* e) const {
    std::vector<CtgMove> out;
    if (!e) return out;
    Position pos;
    if (!pos.set_fen(position.to_fen())) return out;
    const Entry entry(e);
    for (int i = 0; i < entry.count; ++i) {
        CtgMove m;
        m.move = decode(pos, entry.moves[2 * i]);
        m.mark = entry.moves[2 * i + 1];
        if (m.move != MOVE_NONE) {
            StateInfo st;
            pos.do_move(m.move, st);
            if (const uint8_t* child = find(pos)) {
                // the entry counts for the side to move there, which is the opponent of the one who made the move
                const uint8_t* s = Entry(child).stats;
                m.games = be24(s);
                m.losses = be24(s + 3);
                m.wins = be24(s + 6);
                m.draws = be24(s + 9);
                m.green = (s[30] & 0x80) != 0;
                m.red = (s[30] & 0x40) != 0;
            }
            pos.undo_move(m.move);
        }
        out.push_back(m);
    }
    return out;
}

void CtgBook::to_polyglot(std::vector<PolyglotEntry>& out, CtgReport& report, const std::function<void(uint64_t)>& progress,
                          uint64_t max_positions) const {
    report = CtgReport{};
    report.pages = pages_;
    report.entries = index_.size();
    report.damaged = damaged_;
    std::unordered_set<uint64_t> seen_keys;
    std::unordered_set<const uint8_t*> reached;
    Position pos;
    pos.set_fen(Position::START_FEN);

    // Depth first, with the line kept on a list of its own: a book line can be two hundred plies long, and the
    // positions of a large book would not fit on the program's stack as nested calls.
    struct Frame { std::vector<Move> todo; size_t next = 0; Move came = MOVE_NONE; };
    std::vector<Frame> line;
    std::deque<StateInfo> states;

    auto visit = [&](Move came) {
        Frame f;
        f.came = came;
        const uint64_t key = PolyglotBook::polyglot_key(pos);
        if (!seen_keys.insert(key).second) { line.push_back(std::move(f)); return; }
        if (report.positions >= max_positions) { report.cut = true; line.push_back(std::move(f)); return; }
        const uint8_t* e = find(pos);
        if (e) reached.insert(e);
        std::vector<CtgMove> all = moves_of(pos, e);
        std::vector<CtgMove> good;
        for (const CtgMove& m : all) { if (m.move == MOVE_NONE) ++report.unreadable; else good.push_back(m); }
        if (!good.empty()) {
            ++report.positions;
            report.deepest = std::max(report.deepest, int(line.size()));
            if (progress && (report.positions & 0xFFF) == 0) progress(report.positions);
            auto playable = [](const CtgMove& m) { return !m.red && m.mark != 2 && m.mark != 4; };
            bool any_green = false;
            for (const CtgMove& m : good) any_green = any_green || (m.green && playable(m));
            auto plays = [&](const CtgMove& m) { return playable(m) && (!any_green || m.green); };
            uint64_t most = 1;
            for (const CtgMove& m : good) if (plays(m)) most = std::max<uint64_t>(most, m.games);
            for (const CtgMove& m : good) {
                uint64_t w = 0;
                if (plays(m)) {
                    const uint64_t games = std::max<uint64_t>(m.games, 1);
                    // the number of games itself while it fits into 16 bits, the same proportions otherwise
                    w = most <= 65535 ? games : std::max<uint64_t>(1, (games * 65535 + most / 2) / most);
                }
                out.push_back({key, PolyglotBook::encode_polyglot_move(pos, m.move), uint16_t(w), m.games});
                ++report.moves;
                f.todo.push_back(m.move);
            }
        }
        line.push_back(std::move(f));
    };

    visit(MOVE_NONE);
    while (!line.empty()) {
        Frame& f = line.back();
        if (f.next < f.todo.size() && line.size() < 600) {
            const Move m = f.todo[f.next++];
            states.emplace_back();
            pos.do_move(m, states.back());
            visit(m);
        } else {
            const Move came = f.came;
            line.pop_back();
            if (came != MOVE_NONE) { pos.undo_move(came); states.pop_back(); }
        }
    }
    report.reached = reached.size();
    if (progress) progress(report.positions);
}

} // namespace rs::Book

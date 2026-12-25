// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// Reads Scid databases: version 4 (.si4 with .sg4 and .sn4), version 5 (.si5, .sg5, .sn5) and the older version 3.
//
// The index file (.si) has one record of fixed size for each game: numbers of names, date, result, ratings, flags, and
// where the game lies in the game file. The name file (.sn) holds the names. A record of the game file (.sg) has the
// tags that are not in the index, the start position, the moves with symbols and variations in the order of a PGN file,
// and all comments at its end. The layouts are described in the source code of Scid (scid.sourceforge.net); this
// reader is written from that description.
#include "db/cbgame.hpp"

#include <array>
#include <string_view>

namespace rs::db::cb {
namespace {

std::string_view view(const uint8_t* p, size_t n) { return {reinterpret_cast<const char*>(p), n}; }

enum Names { PLAYER, EVENT, SITE, ROUND, KINDS };
using NameTable = std::array<std::vector<std::string>, KINDS>;

// Version 3 and 4: names in alphabetical order, each stored as what differs from the one before, with its number.
bool read_names_4(const std::vector<uint8_t>& d, NameTable& names) {
    if (d.size() < 36 || std::memcmp(d.data(), "Scid.sn", 8) != 0) return false;
    size_t at = 36;
    for (size_t kind = 0; kind < KINDS; ++kind) {
        const size_t count = size_t(be(&d[12 + kind * 3], 3)), most = size_t(be(&d[24 + kind * 3], 3));
        const size_t id_bytes = count >= 65536 ? 3 : 2, skip = most >= 65536 ? 3 : most >= 256 ? 2 : 1;   // how often a name is used, no longer true
        if (count > d.size()) return false;
        names[kind].resize(count);
        std::string name;
        for (size_t i = 0; i < count; ++i) {
            if (at + id_bytes + skip + 2 > d.size() + (i == 0)) return false;
            const size_t id = size_t(be(&d[at], int(id_bytes)));
            at += id_bytes + skip;
            const size_t length = d[at++], same = i ? d[at++] : 0;
            if (same > length || same > name.size() || at + (length - same) > d.size() || id >= count) return false;
            name.resize(same);
            name += view(&d[at], length - same);
            at += length - same;
            names[kind][id] = name;
        }
    }
    return true;
}

// Version 5: a list that only grows. Each entry is a number of variable length (kind in 3 bits, length above) and the
// text; the first name of a kind has number 0. Kind 4 is about the database itself.
bool read_names_5(const std::vector<uint8_t>& d, NameTable& names) {
    for (size_t at = 0; at < d.size();) {
        uint64_t v = 0;
        int shift = 0;
        do {
            if (at >= d.size() || shift > 42) return false;
            v |= uint64_t(d[at] & 127) << shift;
            shift += 7;
        } while (d[at++] & 128);
        const uint64_t kind = v & 7, length = v >> 3;
        if (kind > KINDS || length > d.size() - at) return false;
        if (kind < KINDS) names[size_t(kind)].emplace_back(view(d.data() + at, size_t(length)));
        at += size_t(length);
    }
    return true;
}

// One record of the index
struct Entry {
    uint64_t offset = 0;
    uint32_t length = 0, flags = 0, date = 0, event_date = 0;
    uint32_t name[4] = {0, 0, 0, 0};           // White, Black, event, site
    uint32_t round = 0;
    int elo[2] = {0, 0}, rating[2] = {0, 0};   // the number, and which kind of rating it is
    unsigned eco = 0, result = 0;
    bool chess960 = false;
};

Entry entry_4(const uint8_t* p, bool v3) {
    Entry e;
    e.offset = be(p, 4);
    e.length = uint32_t(be(p + 4, 2));
    p += 6;
    if (!v3) { e.length |= uint32_t(*p & 0x80) << 9; e.flags = uint32_t(*p & 0x3F) << 16; ++p; }
    e.flags |= uint32_t(be(p, 2));
    e.name[0] = uint32_t(p[2] & 0xF0) << 12 | uint32_t(be(p + 3, 2));
    e.name[1] = uint32_t(p[2] & 0x0F) << 16 | uint32_t(be(p + 5, 2));
    e.name[2] = uint32_t(p[7] & 0xE0) << 11 | uint32_t(be(p + 8, 2));
    e.name[3] = uint32_t(p[7] & 0x1C) << 14 | uint32_t(be(p + 10, 2));
    e.round = uint32_t(p[7] & 0x03) << 16 | uint32_t(be(p + 12, 2));
    e.result = p[14] >> 4;
    e.eco = unsigned(be(p + 16, 2));
    const uint32_t dates = uint32_t(be(p + 18, 4));
    e.date = dates & 0xFFFFF;
    // the year of the event is stored as the distance to the year of the game, plus 4
    const int near = int(dates >> 29), year = int(e.date >> 9) + near - 4;
    if (near && year > 0) e.event_date = uint32_t(year) << 9 | (dates >> 20 & 0x1FF);
    for (int c = 0; c < 2; ++c) { const unsigned v = unsigned(be(p + 22 + c * 2, 2)); e.elo[c] = int(v & 0xFFF); e.rating[c] = int(v >> 12); }
    return e;
}

Entry entry_5(const uint8_t* p) {
    Entry e;
    const auto word = [&](int i) { return uint32_t(le(p + i * 4, 4)); };
    for (int i = 0; i < 3; ++i) e.name[i] = word(i) & 0x0FFFFFFF;
    e.name[3] = word(3);
    e.chess960 = word(4) >> 31;
    e.round = word(4) & 0x7FFFFFFF;
    e.elo[0] = int(word(5) >> 20); e.date = word(5) & 0xFFFFF;
    e.elo[1] = int(word(6) >> 20); e.event_date = word(6) & 0xFFFFF;
    e.flags = word(7) & 0x3FFFFF;
    e.length = word(8) >> 15;
    e.offset = uint64_t(word(8) & 0x7FFF) << 32 | word(9);
    const uint32_t last = word(11);
    e.eco = last & 0xFFFF;
    e.result = last >> 16 & 3;
    e.rating[1] = int(last >> 18 & 7); e.rating[0] = int(last >> 21 & 7);
    return e;
}

// A00 is 1 and every code has 131 numbers, for the finer codes of Scid ("B90a1") that nothing else knows
std::string eco_code(unsigned v) {
    if (v == 0 || (v - 1) / 131 >= 500) return "";
    const unsigned e = (v - 1) / 131;
    char buf[8];
    std::snprintf(buf, sizeof buf, "%c%02u", char('A' + e / 100), e % 100);
    return buf;
}

// The men of one side in the order in which the moves name them: the king is always first, and when a man is captured
// the last one takes its number.
struct Men {
    std::array<uint8_t, 16> sq{};
    int n = 0;
    void add(Square s, bool king) {
        if (n >= 16) return;
        sq[size_t(n)] = uint8_t(s);
        if (king) std::swap(sq[0], sq[size_t(n)]);
        ++n;
    }
    int find(Square s) const { for (int i = 0; i < n; ++i) if (sq[size_t(i)] == uint8_t(s)) return i; return -1; }
    void take(Square s) { if (const int i = find(s); i > 0) sq[size_t(i)] = sq[size_t(--n)]; }
};

struct Cursor {
    Position pos;
    std::array<Men, 2> men;
    int node = 0, slot = 0;       // the last move, and its place in the list of comments
    // the move before the last one: where a variation begins
    std::array<Men, 2> men_before;
    int parent = -1;
    Move last;
};

std::array<Men, 2> men_of(const Position& pos, bool standard) {
    std::array<Men, 2> m;
    if (standard) {
        for (int c = 0; c < 2; ++c) {
            const Rank back = c ? RANK_8 : RANK_1;
            m[size_t(c)].add(make_square(FILE_E, back), true);
            for (int f = 0; f < 8; ++f) if (f != FILE_E) m[size_t(c)].add(make_square(File(f), back), false);
            for (int f = 0; f < 8; ++f) m[size_t(c)].add(make_square(File(f), c ? RANK_7 : RANK_2), false);
        }
        return m;
    }
    for (int r = 7; r >= 0; --r) for (int f = 0; f < 8; ++f) {
        const Square s = make_square(File(f), Rank(r));
        if (const Piece p = pos.piece_on(s); p != NO_PIECE) m[size_t(color_of(p))].add(s, type_of(p) == KING);
    }
    return m;
}

// Plays the move of the byte v, and of the one at `at` for a queen that moves diagonally
bool step(Cursor& cur, Game& g, uint8_t v, const uint8_t* d, size_t n, size_t& at) {
    const Color us = cur.pos.side_to_move();
    Men& own = cur.men[us];
    const int who = v >> 4, code = v & 15;
    if (who >= own.n) return false;
    const int from = own.sq[size_t(who)], file = from & 7;
    const Piece piece = cur.pos.piece_on(Square(from));
    if (piece == NO_PIECE) return false;
    int to = -1;
    PieceType promo = NO_PIECE_TYPE;
    std::string san;
    const std::array<Men, 2> before = cur.men;
    if (type_of(piece) == KING && (code == 0 || code == 9 || code == 10)) {
        if (code == 0) {
            if (!play_null(cur.pos)) return false;
            cur.last = MOVE_NONE;
            san = "--";
        } else {
            if (!play_castle(cur.pos, code == 10, san, &cur.last)) return false;
            const int rook = own.find(cur.last.to_sq());
            own.sq[size_t(who)] = uint8_t(castling_king_to(cur.last.from_sq(), cur.last.to_sq()));
            if (rook > 0) own.sq[size_t(rook)] = uint8_t(castling_rook_to(cur.last.from_sq(), cur.last.to_sq()));
        }
    } else {
        switch (type_of(piece)) {
            case PAWN: {
                static constexpr PieceType PROMO[5] = {QUEEN, QUEEN, ROOK, BISHOP, KNIGHT};
                const int forward = code == 15 ? 16 : 7 + code % 3;
                to = us == WHITE ? from + forward : from - forward;
                if (code < 15) promo = PROMO[code / 3];
                break;
            }
            case KNIGHT: { static constexpr int D[16] = {0, -17, -15, -10, -6, 6, 10, 15, 17}; to = from + D[code]; break; }
            case BISHOP: { const int right = (code & 7) - file; to = code >= 8 ? from - 7 * right : from + 9 * right; break; }
            case QUEEN:
                if (code == file) { if (at >= n) return false; to = int(d[at++]) - 64; break; }
                [[fallthrough]];
            case ROOK: to = code >= 8 ? (code - 8) * 8 + file : (from & ~7) + code; break;
            case KING: { static constexpr int D[16] = {0, -9, -8, -7, -1, 1, 7, 8, 9}; to = from + D[code]; break; }
            default: return false;
        }
        if (to < 0 || to > 63 || to == from || !play(cur.pos, Square(from), Square(to), promo, san, &cur.last)) return false;
        cur.men[~us].take(cur.last.type_of() == EN_PASSANT ? make_square(file_of(Square(to)), rank_of(Square(from))) : Square(to));
        own.sq[size_t(who)] = uint8_t(to);
    }
    cur.men_before = before;
    cur.parent = cur.node;
    cur.node = g.add(cur.node, std::move(san));
    return true;
}

// The place of a comment: after a move (node 0: before the first one) or, in front of a variation, before one
struct Slot { int node; bool before; };

enum class Decoded { Ok, Damaged, Unknown };

// The record of a game: tags, start position, moves, comments. The texts stay as they are stored. comment(slot, text)
template <class F> Decoded decode(const uint8_t* d, size_t n, Game& g, F&& comment) {
    static constexpr const char* COMMON[] = {"WhiteCountry", "BlackCountry", "Annotator", "PlyCount", "EventDate", "Opening", "Variation", "Setup", "Source", "SetUp"};
    size_t at = 0;
    for (;;) {
        if (at >= n) return Decoded::Unknown;
        const size_t len = d[at++];
        if (len == 0) break;
        std::string tag;
        if (len > 240) { if (len <= 250) tag = COMMON[len - 241]; }
        else { if (at + len >= n) return Decoded::Unknown; tag = view(d + at, len); at += len; }
        if (at >= n) return Decoded::Unknown;
        const size_t size = len == 255 ? 3 : d[at++];       // 255: a date in three bytes, from Scid 2
        if (at + size >= n) return Decoded::Unknown;
        if (!tag.empty()) g.tags.emplace_back(std::move(tag), std::string(view(d + at, size)));
        at += size;
    }
    if (at >= n) return Decoded::Unknown;
    const bool own_start = d[at++] & 1;
    if (own_start) {
        const uint8_t* end = std::find(d + at, d + n, uint8_t(0));
        if (end == d + n) return Decoded::Unknown;
        g.fen = view(d + at, size_t(end - (d + at)));
        at = size_t(end - d) + 1;
    }
    Cursor cur;
    if (!cur.pos.set_fen(own_start ? g.fen : Position::START_FEN)) { g.fen.clear(); return Decoded::Unknown; }
    if (own_start) g.start_ply = cur.pos.game_ply();
    cur.men = men_of(cur.pos, !own_start);

    std::vector<Slot> slots{{0, false}};
    std::vector<int> marked;                                // slots that have a comment
    std::vector<Cursor> stack;
    bool fresh = false;                                     // at the beginning of a variation
    bool ended = false;
    while (at < n && !ended) {
        const uint8_t v = d[at++];
        switch (v) {
            case 11: {                                      // a symbol
                if (at >= n || fresh) return Decoded::Damaged;
                const uint8_t nag = d[at++];
                if (nag) g.note(cur.node).nags.push_back(nag == 201 ? 220 : nag);   // a diagram
                break;
            }
            case 12: marked.push_back(cur.slot); break;
            case 13:
                if (cur.parent < 0 || fresh || stack.size() >= MAX_DEPTH - 1) return Decoded::Damaged;
                stack.push_back(cur);
                if (cur.last == MOVE_NONE) cur.pos.undo_null_move(); else cur.pos.undo_move(cur.last);
                cur.men = cur.men_before;
                cur.node = cur.parent;
                cur.parent = -1;
                cur.slot = int(slots.size());
                slots.push_back({-1, true});
                fresh = true;
                break;
            case 14:
                if (stack.empty()) return Decoded::Damaged;
                if (fresh) slots.back() = {stack.back().node, false};   // a variation without moves: its comment goes to the move
                fresh = false;
                cur = std::move(stack.back());
                stack.pop_back();
                break;
            case 15: ended = true; break;
            default:
                if (g.nodes.size() >= MAX_NODES || !step(cur, g, v, d, n, at)) return Decoded::Damaged;
                if (fresh) slots.back() = {cur.node, true};
                fresh = false;
                cur.slot = int(slots.size());
                slots.push_back({cur.node, false});
        }
    }
    if (!ended || !stack.empty()) return Decoded::Damaged;

    // The comments belong to the marked places and then to all places after the last of these.
    size_t next = marked.empty() ? 0 : size_t(marked.back()) + 1;
    for (size_t k = 0; at < n; ++k) {
        const uint8_t* end = std::find(d + at, d + n, uint8_t(0));
        if (end == d + n) return Decoded::Damaged;
        const size_t place = k < marked.size() ? size_t(marked[k]) : next++;
        if (place >= slots.size()) return Decoded::Damaged;
        if (end != d + at) comment(slots[place], std::string(view(d + at, size_t(end - (d + at)))));
        at = size_t(end - d) + 1;
    }
    return Decoded::Ok;
}

bool is_square(std::string_view s) { return s.size() == 2 && s[0] >= 'a' && s[0] <= 'h' && s[1] >= '1' && s[1] <= '8'; }

// Scid's own commands for marks and arrows, [%draw arrow,e2,e4,red], [%mark e4 green] and [%arrow c4 f7], become the
// squares and arrows that every other program knows. Everything else in the comment stays.
std::string take_marks(const std::string& in, Note& note) {
    std::string out;
    for (size_t at = 0; at < in.size();) {
        const size_t a = in.find("[%", at), b = a == std::string::npos ? a : in.find(']', a);
        if (b == std::string::npos) { out += in.substr(at); break; }
        const std::string cmd = in.substr(a + 2, b - a - 2);
        std::vector<std::string> words;
        for (size_t i = 0; i < cmd.size();) {
            size_t e = cmd.find_first_of(" ,", i);
            if (e == std::string::npos) e = cmd.size();
            if (e > i) words.push_back(cmd.substr(i, e - i));
            i = e + 1;
        }
        std::vector<std::string> squares;
        std::string color;
        if (!words.empty()) for (size_t i = 1; i < words.size(); ++i) { if (is_square(words[i])) squares.push_back(words[i]); else if (!squares.empty()) color = lower(words[i]); }
        out += in.substr(at, a - at);
        at = b + 1;
        if (words.empty() || squares.empty() || squares.size() > 2 || (words[0] != "draw" && words[0] != "mark" && words[0] != "arrow")) { out += in.substr(a, b + 1 - a); continue; }
        std::string& list = squares.size() == 2 ? note.arrows : note.squares;
        list += (list.empty() ? "" : ",") + std::string(1, color == "green" ? 'G' : color == "yellow" ? 'Y' : color == "blue" ? 'B' : 'R') + squares[0] + (squares.size() == 2 ? squares[1] : "");
    }
    return out;
}

bool all_of(const fs::path& p, std::vector<uint8_t>& d) { DiskFile f; return f.open(p) && f.all(d, uint64_t(2) << 30); }

} // namespace

bool import_scid(const fs::path& main, GameTaker& sink, const CbOptions& opt, CbReport& rep, std::string& err, const CbProgress& progress) {
    auto files = siblings(main);
    const std::string ext = lower(u8(main.extension()));
    const char version = ext.back();
    const std::string games_ext = std::string(".sg") + version, names_ext = std::string(".sn") + version;
    DiskFile index, games;
    const auto broken = [&](const std::string& what) { err = "A file of this database could not be read: " + what; return false; };
    if (!index.open(main)) return broken(ext);
    size_t head = 0, width = 56;
    uint64_t total = index.size() / width;
    bool v3 = false;
    if (version != '5') {
        uint8_t h[17];
        if (!index.read(0, sizeof h, h) || std::memcmp(h, "Scid.si", 8) != 0) return broken(ext);
        v3 = be(h + 8, 2) < 400;
        head = v3 ? 128 : 182;
        width = v3 ? 46 : 47;
        total = index.size() < head ? 0 : std::min<uint64_t>((index.size() - head) / width, be(h + 14, 3));
    }
    const auto missing = [&](const std::string& what) { err = "A file is missing, all files of the database must be in the same folder: " + what; return false; };
    if (!files.count(games_ext) || !games.open(files[games_ext])) return missing(games_ext);
    if (!files.count(names_ext)) return missing(names_ext);
    NameTable names;
    {
        std::vector<uint8_t> d;
        if (!all_of(files[names_ext], d) || !(version == '5' ? read_names_5(d, names) : read_names_4(d, names))) return broken(names_ext);
    }

    std::vector<uint8_t> block, rec;
    const auto entry = [&](const uint8_t* p) { return version == '5' ? entry_5(p) : entry_4(p, v3); };
    const auto load = [&](const Entry& e) { return games.read(e.offset, e.length, rec); };

    // Scid writes UTF-8; older databases have whatever the PGN files had that went into them. The names tell which code
    // page it was, and the first comments when all names are plain.
    bool auto_cp = false;
    Charset cp = code_page_option(opt.encoding, auto_cp);
    if (auto_cp) {
        CharsetGuess guess;
        bool any = false;
        const auto look = [&](const std::string& s) { if (!valid_utf8(s)) { any = true; guess.add(s); } };
        for (const auto& list : names) for (const std::string& s : list) look(s);
        const uint64_t some = std::min<uint64_t>(total, 2000);
        if (!any && index.read(head, size_t(some * width), block))
            for (uint64_t k = 0; k < some; ++k)
                if (load(entry(block.data() + k * width))) { Game g; decode(rec.data(), rec.size(), g, [&](Slot, const std::string& s) { look(s); }); }
        cp = guess.best();
    }
    rep.format = std::string("SCID") + version;
    rep.encoding = charset_name(cp);
    rep.records = total;

    const auto name = [&](size_t kind, uint32_t id) { return id < names[kind].size() ? to_utf8(names[kind][id], cp) : std::string(); };
    const uint64_t CHUNK = 4096;
    for (uint64_t first = 0; first < total; first += CHUNK) {
        const uint64_t count = std::min<uint64_t>(CHUNK, total - first);
        if (!index.read(head + first * width, size_t(count * width), block)) break;
        if (progress) progress(first, total, false);
        for (uint64_t k = 0; k < count; ++k) {
            const uint64_t id = first + k + 1;
            const uint8_t* p = block.data() + k * width;
            const Entry e = entry(p);
            if ((e.flags & 8) && !opt.keep_deleted) { ++rep.deleted; continue; }
            const bool has = load(e);
            const char tail[2] = {char(e.result), char(cp)};
            uint64_t stored = has ? hash_bytes(reinterpret_cast<const char*>(rec.data()), rec.size(), id) : id;
            stored = hash_bytes(tail, sizeof tail, stored) | 1;
            if (sink.unchanged(stored)) continue;

            Game g;
            CbReport one;
            static constexpr const char* RESULT[4] = {"*", "1-0", "0-1", "1/2-1/2"};
            g.white = name(PLAYER, e.name[0]);
            g.black = name(PLAYER, e.name[1]);
            g.event = name(EVENT, e.name[2]);
            g.site = name(SITE, e.name[3]);
            g.round = name(ROUND, e.round);
            g.date = pgn_date(e.date);
            g.result = RESULT[e.result & 3];
            g.chess960 = e.chess960;
            g.tag("ECO", eco_code(e.eco));
            static constexpr const char* RATING[8] = {"Elo", "Rating", "Rapid", "ICCF", "USCF", "DWZ", "ECF", "Elo"};
            for (int c = 0; c < 2; ++c) if (e.elo[c]) g.tag((std::string(c ? "Black" : "White") + RATING[e.rating[c] & 7]).c_str(), std::to_string(e.elo[c]));
            g.tag("EventDate", pgn_date(e.event_date));
            // Scid's flags: medals where rsBase has one, and all of them in the tag that Scid writes to PGN files
            static constexpr const char* LETTERS = "WBMENPTKQ!?U123456";
            static constexpr int MEDAL[12] = {2, 2, -1, 12, 3, 5, 6, -1, -1, 0, 13, 15};   // bits of cb_medal_name()
            std::string flags;
            for (int b = 0; b < 18; ++b) if (e.flags >> (b + 4) & 1) { flags += LETTERS[b]; if (b < 12 && MEDAL[b] >= 0) g.cb_medals |= 1u << MEDAL[b]; }
            g.tag("ScidFlags", flags);

            const size_t from_index = g.tags.size();
            const Decoded done = has ? decode(rec.data(), rec.size(), g, [&](Slot at, const std::string& raw) {
                Note& note = g.note(at.node);
                // marks belong to the position after a move; in front of the first one they stay in the text
                const bool front = at.before || at.node == 0;
                Note loose;
                Note& marks = front ? loose : note;
                std::string text = trim(take_marks(to_utf8(raw, cp), marks));
                const bool plain = marks.squares.empty() && marks.arrows.empty();
                if (front && !plain) {
                    const std::string words = text;
                    text = loose.squares.empty() ? "" : "[%csl " + loose.squares + "]";
                    if (!loose.arrows.empty()) text += "[%cal " + loose.arrows + "]";
                    if (!words.empty()) text += " " + words;
                }
                // the writer counts the marks of a note, and these are the ones that stay in the text
                if ((front || plain) && (text.find("[%csl") != text.npos || text.find("[%cal") != text.npos)) ++one.shapes;
                if (text.find("[%eval") != text.npos) ++one.evals;
                if (text.find("[%emt") != text.npos || text.find("[%clk") != text.npos) ++one.times;
                if (!text.empty()) (at.before ? note.before : note.after).push_back({"", text});
            }) : Decoded::Unknown;
            if (done == Decoded::Unknown) ++one.unreadable; else if (done == Decoded::Damaged) ++one.damaged;

            // the tags of the record that say something the index does not
            std::vector<std::pair<std::string, std::string>> tags(g.tags.begin(), g.tags.begin() + std::ptrdiff_t(from_index));
            for (size_t i = from_index; i < g.tags.size(); ++i) {
                auto& [key, value] = g.tags[i];
                if (key == "Variant" && lower(value).find("960") != value.npos) g.chess960 = true;
                const bool known = std::any_of(tags.begin(), tags.end(), [&](const auto& t) { return t.first == key; });
                if (known || key == "SetUp" || key == "Setup" || key == "FEN" || key == "Variant" || key == "Medals" || key.find_first_of(" \t\"\\[]") != key.npos) continue;
                tags.emplace_back(key, to_utf8(value, cp));
            }
            g.tags = std::move(tags);
            if (!g.fen.empty()) ++one.setups;
            if (g.chess960) ++one.chess960;
            if (!sink.add(g, id, stored, one)) { err = "Writing the PGN file failed (is the disk full?)."; return false; }
        }
    }
    if (progress) progress(total, total, false);
    return true;
}

} // namespace rs::db::cb

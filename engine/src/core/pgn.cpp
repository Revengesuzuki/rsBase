// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "pgn.hpp"
#include "movegen.hpp"
#include "movetext.hpp"
#include <fstream>
#include <sstream>
#include <cctype>

namespace rs::PGN {

namespace {

char pt_to_san_char(PieceType pt) {
    constexpr char c[] = {' ', ' ', 'N', 'B', 'R', 'Q', 'K'};
    return c[pt];
}

PieceType san_char_to_pt(char c) {
    switch (c) {
        case 'N': return KNIGHT;
        case 'B': return BISHOP;
        case 'R': return ROOK;
        case 'Q': return QUEEN;
        case 'K': return KING;
        default:  return PAWN;
    }
}

} // anonymous namespace

std::string move_to_san(const Position& pos, Move m) {
    if (m.type_of() == CASTLING) {
        std::string s = (m.to_sq() > m.from_sq()) ? "O-O" : "O-O-O";
        Position copy = pos;
        StateInfo st;
        copy.do_move(m, st);
        if (copy.in_check()) {
            MoveList ml;
            MoveGen::generate_legal(copy, ml);
            s += ml.empty() ? "#" : "+";
        }
        return s;
    }

    Square from = m.from_sq();
    Square to = m.to_sq();
    PieceType pt = type_of(pos.piece_on(from));
    bool is_cap = pos.is_capture(m);
    std::string san;

    if (pt != PAWN) {
        san += pt_to_san_char(pt);
        // disambiguation: another piece of the same type could reach the square
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        bool same_dest = false, same_file = false, same_rank = false;
        for (int i = 0; i < ml.size(); ++i) {
            Move o = ml[i];
            if (o != m && o.to_sq() == to && type_of(pos.piece_on(o.from_sq())) == pt) {
                same_dest = true;
                if (file_of(o.from_sq()) == file_of(from)) same_file = true;
                if (rank_of(o.from_sq()) == rank_of(from)) same_rank = true;
            }
        }
        if (same_dest) {
            if (!same_file) san += char('a' + file_of(from));
            else if (!same_rank) san += char('1' + rank_of(from));
            else san += square_to_str(from);
        }
    } else if (is_cap) {
        san += char('a' + file_of(from));
    }

    if (is_cap) san += 'x';
    san += square_to_str(to);

    if (m.type_of() == PROMOTION) {
        san += '=';
        san += pt_to_san_char(m.promotion_type());
    }

    Position copy = pos;
    StateInfo st;
    copy.do_move(m, st);
    if (copy.in_check()) {
        MoveList ml;
        MoveGen::generate_legal(copy, ml);
        san += ml.empty() ? "#" : "+";
    }
    return san;
}

Move san_to_move_reference(const Position& pos, const std::string& raw_san) {
    std::string san = raw_san;
    while (!san.empty() && (san.back() == '+' || san.back() == '#' || san.back() == '!' || san.back() == '?'))
        san.pop_back();
    if (san.empty()) return MOVE_NONE;

    MoveList ml;
    MoveGen::generate_legal(pos, ml);

    if (san == "O-O" || san == "0-0") {
        for (int i = 0; i < ml.size(); ++i)
            if (ml[i].type_of() == CASTLING && ml[i].to_sq() > ml[i].from_sq())
                return ml[i];
        return MOVE_NONE;
    }
    if (san == "O-O-O" || san == "0-0-0") {
        for (int i = 0; i < ml.size(); ++i)
            if (ml[i].type_of() == CASTLING && ml[i].to_sq() < ml[i].from_sq())
                return ml[i];
        return MOVE_NONE;
    }

    PieceType promo = NO_PIECE_TYPE;
    size_t eq = san.find('=');
    if (eq != std::string::npos && eq + 1 < san.size()) {
        promo = san_char_to_pt(san[eq + 1]);
        san = san.substr(0, eq);
    }

    PieceType pt = PAWN;
    size_t idx = 0;
    if (std::isupper(static_cast<unsigned char>(san[0]))) {
        pt = san_char_to_pt(san[0]);
        idx = 1;
    }

    // drop the 'x'
    std::string rest;
    for (size_t i = idx; i < san.size(); ++i)
        if (san[i] != 'x') rest += san[i];

    if (rest.size() < 2) return MOVE_NONE;
    Square to = str_to_square(rest.substr(rest.size() - 2));
    if (to == SQ_NONE) return MOVE_NONE;

    std::string disambig = rest.substr(0, rest.size() - 2);
    int req_file = -1, req_rank = -1;
    for (char c : disambig) {
        if (c >= 'a' && c <= 'h') req_file = c - 'a';
        if (c >= '1' && c <= '8') req_rank = c - '1';
    }

    for (int i = 0; i < ml.size(); ++i) {
        Move m = ml[i];
        if (m.to_sq() != to) continue;
        if (type_of(pos.piece_on(m.from_sq())) != pt) continue;
        if (promo != NO_PIECE_TYPE && (m.type_of() != PROMOTION || m.promotion_type() != promo)) continue;
        if (promo == NO_PIECE_TYPE && m.type_of() == PROMOTION) continue;
        if (req_file != -1 && file_of(m.from_sq()) != req_file) continue;
        if (req_rank != -1 && rank_of(m.from_sq()) != req_rank) continue;
        return m;
    }
    return MOVE_NONE;
}

// Fast SAN decoding. It looks only at the pieces that can reach the target square and tests legality with a single
// attack check on the own king, instead of generating every legal move. It gives the same move as
// san_to_move_reference; tests/test_san.cpp checks that on real games and on every legal move of their positions.
// Castling and anything unusual go to the reference.
namespace {
using namespace Bitboards;
bool king_safe_after(const Position& pos, Square from, Square to, Square capsq) {
    const Color us = pos.side_to_move(), them = ~us;
    const Square ksq = type_of(pos.piece_on(from)) == KING ? to : pos.king_square(us);
    Bitboard occ = (pos.pieces() ^ square_bb(from)) | square_bb(to);
    if (capsq != SQ_NONE) occ &= ~square_bb(capsq);
    Bitboard att = pos.attackers_to(ksq, occ) & pos.pieces(them) & ~square_bb(to);
    if (capsq != SQ_NONE) att &= ~square_bb(capsq);
    return !att;
}
}

namespace {
Move san_to_move_fast(const Position& pos, const std::string& raw_san) {
    using namespace Bitboards;
    size_t n = raw_san.size();
    while (n && (raw_san[n - 1] == '+' || raw_san[n - 1] == '#' || raw_san[n - 1] == '!' || raw_san[n - 1] == '?')) --n;
    if (n < 2) return MOVE_NONE;
    const char* s = raw_san.data();
    if (s[0] == 'O' || s[0] == '0') return MOVE_NONE;

    const Color us = pos.side_to_move();
    PieceType promo = NO_PIECE_TYPE;
    if (n >= 4 && s[n - 2] == '=') { promo = san_char_to_pt(s[n - 1]); if (promo == NO_PIECE_TYPE || promo == PAWN || promo == KING) return MOVE_NONE; n -= 2; }
    else if (n >= 3 && std::isupper(static_cast<unsigned char>(s[n - 1])) && s[n - 1] != 'O') return MOVE_NONE;   // "e8Q"
    PieceType pt = PAWN;
    size_t i = 0;
    if (std::isupper(static_cast<unsigned char>(s[0]))) { pt = san_char_to_pt(s[0]); if (pt == NO_PIECE_TYPE || pt == PAWN) return MOVE_NONE; i = 1; }
    // what is left without the 'x': a file and/or rank for disambiguation, then the target square
    char rest[8]; size_t r = 0;
    for (; i < n; ++i) { if (s[i] == 'x' || s[i] == '-' || s[i] == ':') continue; if (r == 8) return MOVE_NONE; rest[r++] = s[i]; }
    if (r < 2) return MOVE_NONE;
    const char tf = rest[r - 2], tr = rest[r - 1];
    if (tf < 'a' || tf > 'h' || tr < '1' || tr > '8') return MOVE_NONE;
    const Square to = make_square(File(tf - 'a'), Rank(tr - '1'));
    int req_file = -1, req_rank = -1;
    for (size_t k = 0; k + 2 < r; ++k) {
        if (rest[k] >= 'a' && rest[k] <= 'h') req_file = rest[k] - 'a';
        else if (rest[k] >= '1' && rest[k] <= '8') req_rank = rest[k] - '1';
        else return MOVE_NONE;
    }
    const Piece at_to = pos.piece_on(to);
    if (at_to != NO_PIECE && (color_of(at_to) == us || type_of(at_to) == KING)) return MOVE_NONE;
    const bool last_rank = relative_rank(us, to) == RANK_8;
    if (promo != NO_PIECE_TYPE && (pt != PAWN || !last_rank)) return MOVE_NONE;

    if (pt == PAWN) {
        if (last_rank && promo == NO_PIECE_TYPE) return MOVE_NONE;
        const int push = pawn_push(us);
        Square from = SQ_NONE, capsq = SQ_NONE;
        MoveType mt = promo != NO_PIECE_TYPE ? PROMOTION : NORMAL;
        if (req_file >= 0 && req_file != int(file_of(to))) {   // a pawn capture, which names the file it comes from
            if (std::abs(req_file - int(file_of(to))) != 1) return MOVE_NONE;
            from = Square(int(make_square(File(req_file), rank_of(to))) - push);
            if (at_to == NO_PIECE) {
                if (to != pos.ep_square()) return MOVE_NONE;
                mt = EN_PASSANT; capsq = Square(int(to) - push);
            }
        } else {
            if (at_to != NO_PIECE || req_rank >= 0) return MOVE_NONE;
            from = Square(int(to) - push);
            if (from < SQ_A1 || from > SQ_H8) return MOVE_NONE;
            if (pos.piece_on(from) == NO_PIECE && relative_rank(us, to) == RANK_4) from = Square(int(from) - push);
        }
        if (from < SQ_A1 || from > SQ_H8 || pos.piece_on(from) != make_piece(us, PAWN)) return MOVE_NONE;
        if (std::abs(int(to) - int(from)) == 16 && pos.piece_on(Square(int(from) + push)) != NO_PIECE) return MOVE_NONE;
        if (!king_safe_after(pos, from, to, capsq)) return MOVE_NONE;
        return Move::make(from, to, mt, promo == NO_PIECE_TYPE ? KNIGHT : promo);
    }

    if (pt < KNIGHT || pt > KING) return MOVE_NONE;   // also tells the compiler that the index is in range
    Bitboard cand = attacks_bb(pt, to, pos.pieces()) & pos.pieces(us, pt);
    if (pt == KING) cand = king_attacks_bb(to) & pos.pieces(us, KING);
    Move found = MOVE_NONE;
    while (cand) {
        const Square from = pop_lsb(cand);
        if (req_file >= 0 && int(file_of(from)) != req_file) continue;
        if (req_rank >= 0 && int(rank_of(from)) != req_rank) continue;
        if (!king_safe_after(pos, from, to, SQ_NONE)) continue;
        if (found != MOVE_NONE) return MOVE_NONE;   // ambiguous, so let the reference decide
        found = Move::make(from, to);
    }
    return found;
}
} // namespace

// Whatever the fast path cannot read (castling, ambiguous or loose notation such as "Pe4", broken input) goes to the
// reference, so the result never differs from it.
Move san_to_move(const Position& pos, const std::string& raw_san) {
    const Move m = san_to_move_fast(pos, raw_san);
    return m != MOVE_NONE ? m : san_to_move_reference(pos, raw_san);
}

// The end of the tag pair that starts before `i`: the first ']' outside the quoted value. A tag with a missing quote
// ends at the first ']' of its line.
static size_t tag_end(const std::string& s, size_t i) {
    const size_t line_end = std::min(s.find('\n', i), s.size());
    bool quoted = false;
    for (size_t k = i; k < line_end; ++k) {
        if (quoted && s[k] == '\\') ++k;
        else if (s[k] == '"') quoted = !quoted;
        else if (s[k] == ']' && !quoted) return k;
    }
    return s.find(']', i);
}

// The moves of the main line, from the words between them. The rules are those of the database core: figurines are always
// read, D T L S as German letters when the whole game then reads from start to end, and the line ends at the first word that
// is no move.
static void play_words(PGNGame& game, std::vector<std::string>& words, std::string_view text) {
    using namespace movetext;
    uint8_t all = 0;
    for (std::string& w : words) all |= from_figurines(w);
    const bool german = (all & (SAN_GERMAN | SAN_ENGLISH)) == SAN_GERMAN && reads_in_german(text);
    Position pos;
    pos.set_fen(game.start_fen);
    for (std::string& w : words) {
        while (!w.empty() && (w.back() == '!' || w.back() == '?')) w.pop_back();
        if (w.empty() || between_moves(w)) continue;
        if (german) to_english(w);
        const Move m = read_san(pos, w);
        if (m == MOVE_NONE) break;
        game.moves.push_back(m);
        pos.do_move_internal(m);
    }
}

std::vector<PGNGame> parse_string(const std::string& pgn_text) {
    std::vector<PGNGame> games;
    PGNGame current;
    std::vector<std::string> words;
    size_t game_start = 0;
    bool in_moves = false;
    bool has_data = false;

    size_t i = 0, n = pgn_text.size();
    auto flush_game = [&]() {
        if (has_data) {
            play_words(current, words, std::string_view(pgn_text).substr(game_start, i - game_start));
            words.clear();
            game_start = i;
            games.push_back(current);
            current = PGNGame{};
            in_moves = false;
            has_data = false;
        }
    };

    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(pgn_text[i]))) ++i;
        if (i >= n) break;

        // a line that starts with '%' is not part of the game
        if (pgn_text[i] == '%' && (i == 0 || pgn_text[i - 1] == '\n')) {
            i = std::min(pgn_text.find('\n', i), n);
            continue;
        }

        // tag pair: [Key "Value"]
        if (pgn_text[i] == '[') {
            if (in_moves) flush_game();
            has_data = true;
            ++i;
            size_t end = tag_end(pgn_text, i);
            if (end == std::string::npos) break;
            std::string tag = pgn_text.substr(i, end - i);
            i = end + 1;
            size_t sp = tag.find(' ');
            size_t q1 = tag.find('"');
            size_t q2 = tag.rfind('"');
            if (sp != std::string::npos && q1 != std::string::npos && q2 != std::string::npos && q2 > q1) {
                std::string key = tag.substr(0, sp);
                std::string val;
                for (size_t k = q1 + 1; k < q2; ++k) {
                    if (tag[k] == '\\' && k + 1 < q2 && (tag[k + 1] == '"' || tag[k + 1] == '\\')) ++k;
                    val += tag[k];
                }
                current.headers[key] = val;
                if (key == "FEN") {
                    current.start_fen = val;
                } else if (key == "Result") {
                    current.result = val;
                }
            }
            continue;
        }

        // comment: { ... }
        if (pgn_text[i] == '{') {
            size_t end = pgn_text.find('}', i + 1);
            i = (end == std::string::npos) ? n : end + 1;
            continue;
        }

        // variation: ( ... )
        if (pgn_text[i] == '(') {
            int depth = 1;
            ++i;
            while (i < n && depth > 0) {
                // brackets inside a comment do not count
                if (pgn_text[i] == '{') { i = std::min(pgn_text.find('}', i), n - 1) + 1; continue; }
                if (pgn_text[i] == ';') { i = std::min(pgn_text.find('\n', i), n - 1) + 1; continue; }
                if (pgn_text[i] == '(') depth++;
                else if (pgn_text[i] == ')') depth--;
                ++i;
            }
            continue;
        }

        // comment to the end of the line: ; ...
        if (pgn_text[i] == ';') {
            size_t end = pgn_text.find('\n', i + 1);
            i = (end == std::string::npos) ? n : end + 1;
            continue;
        }

        size_t start = i;
        while (i < n && !std::isspace(static_cast<unsigned char>(pgn_text[i]))
               && (i == start || pgn_text[i] != '$') && pgn_text[i] != '{' && pgn_text[i] != '(' && pgn_text[i] != '[')
            ++i;
        std::string tok = pgn_text.substr(start, i - start);
        if (tok.empty()) continue;

        // NAG: $1, $2, ...
        if (tok[0] == '$') continue;

        if (tok == "1-0" || tok == "0-1" || tok == "1/2-1/2" || tok == "*") {
            current.result = tok;
            has_data = true;
            flush_game();
            continue;
        }

        // drop a leading move number such as "1." or "12..."
        size_t dot = tok.rfind('.');
        if (dot != std::string::npos) {
            tok = tok.substr(dot + 1);
            if (tok.empty()) continue;
        }
        if (tok.find_first_not_of("0123456789") == std::string::npos) continue;   // just a number

        in_moves = true;
        has_data = true;
        words.push_back(std::move(tok));
    }

    flush_game();
    return games;
}

std::vector<PGNGame> parse_file(const std::string& filepath) {
    std::ifstream in(filepath);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return parse_string(ss.str());
}

std::string export_pgn(const PGNGame& game) {
    std::ostringstream ss;
    for (const auto& [k, v] : game.headers) {
        ss << "[" << k << " \"";
        for (char c : v) {
            if (c == '"' || c == '\\') ss << '\\';
            ss << c;
        }
        ss << "\"]\n";
    }
    if (game.headers.find("Result") == game.headers.end()) {
        ss << "[Result \"" << game.result << "\"]\n";
    }
    ss << "\n";

    Position pos;
    pos.set_fen(game.start_fen);
    for (size_t i = 0; i < game.moves.size(); ++i) {
        if (pos.side_to_move() == WHITE) {
            ss << (pos.game_ply() / 2 + 1) << ". ";
        } else if (i == 0) {
            ss << (pos.game_ply() / 2 + 1) << "... ";
        }
        ss << move_to_san(pos, game.moves[i]) << " ";
        pos.do_move_internal(game.moves[i]);
    }
    ss << game.result << "\n";
    return ss.str();
}

} // namespace rs::PGN

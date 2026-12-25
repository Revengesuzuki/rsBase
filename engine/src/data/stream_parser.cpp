// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "stream_parser.hpp"
#include "../core/movetext.hpp"
#include "../core/movegen.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace rs::Data {

namespace {

int parse_int_safe(const std::string& s) {
    if (s.empty()) return 0;
    int val = 0;
    bool neg = false;
    size_t i = 0;
    if (s[0] == '-') { neg = true; i = 1; }
    else if (s[0] == '+') { i = 1; }
    bool any = false;
    for (; i < s.size(); ++i) {
        if (s[i] >= '0' && s[i] <= '9') {
            val = val * 10 + (s[i] - '0');
            any = true;
        } else {
            break;
        }
    }
    if (!any) return 0;
    return neg ? -val : val;
}

// Reads an eval from a Lichess comment: "{ [%eval 0.35] ... }" or "{ [%eval #-3] }". Returns true if there is one and
// writes it to out_cp, in centipawns from White's point of view.
bool parse_lichess_eval_comment(const std::string& comment, int16_t& out_cp) {
    size_t pos = comment.find("[%eval ");
    if (pos == std::string::npos) return false;
    pos += 7;
    while (pos < comment.size() && comment[pos] == ' ') ++pos;
    if (pos >= comment.size()) return false;

    size_t end = comment.find(']', pos);
    if (end == std::string::npos) end = comment.size();
    std::string val = comment.substr(pos, end - pos);
    while (!val.empty() && std::isspace(static_cast<unsigned char>(val.back()))) val.pop_back();
    if (val.empty()) return false;

    if (val[0] == '#') {
        int mate = parse_int_safe(val.substr(1));
        if (mate == 0) return false;
        out_cp = (mate > 0) ? int16_t(3000) : int16_t(-3000);
        return true;
    }

    char* endptr = nullptr;
    double pawns = std::strtod(val.c_str(), &endptr);
    if (endptr == val.c_str() || !std::isfinite(pawns)) return false;
    int cp = static_cast<int>(std::lround(pawns * 100.0));
    out_cp = static_cast<int16_t>(std::clamp(cp, -3000, 3000));
    return true;
}

int parse_result_str(const std::string& r, bool& known) {
    if (r == "1-0") { known = true; return 1; }
    if (r == "0-1") { known = true; return -1; }
    if (r == "1/2-1/2") { known = true; return 0; }
    known = false;
    return 0;
}

// Finds the matching '}' or ']' and skips JSON strings and escapes.
size_t json_find_matching(const std::string& s, size_t open_pos, size_t limit) {
    if (open_pos >= limit) return std::string::npos;
    char open_ch = s[open_pos];
    char close_ch = (open_ch == '{') ? '}' : (open_ch == '[' ? ']' : '\0');
    if (close_ch == '\0') return std::string::npos;

    int depth = 0;
    bool in_str = false;
    for (size_t i = open_pos; i < limit; ++i) {
        char c = s[i];
        if (in_str) {
            if (c == '\\' && i + 1 < limit) { ++i; continue; }
            if (c == '"') in_str = false;
        } else {
            if (c == '"') {
                in_str = true;
            } else if (c == open_ch) {
                depth++;
            } else if (c == close_ch) {
                depth--;
                if (depth == 0) return i;
            }
        }
    }
    return std::string::npos;
}

// Finds `"key":"value"` within [from, limit). Much faster than parsing the whole JSON line.
bool json_extract_string(const std::string& s, const std::string& key, size_t from, size_t limit,
                         std::string& out, size_t* end_pos = nullptr) {
    std::string pat = "\"" + key + "\"";
    size_t k = s.find(pat, from);
    if (k == std::string::npos || k >= limit) return false;
    size_t colon = s.find(':', k + pat.size());
    if (colon == std::string::npos || colon >= limit) return false;
    size_t p = colon + 1;
    while (p < limit && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
    if (p >= limit || s[p] != '"') return false;
    ++p;
    std::string res;
    while (p < limit) {
        char c = s[p++];
        if (c == '\\' && p < limit) {
            res.push_back(s[p++]);
        } else if (c == '"') {
            out = std::move(res);
            if (end_pos) *end_pos = p;
            return true;
        } else {
            res.push_back(c);
        }
    }
    return false;
}

// Finds `"key":123` within [from, limit).
bool json_extract_int(const std::string& s, const std::string& key, size_t from, size_t limit,
                      int& out, size_t* end_pos = nullptr) {
    std::string pat = "\"" + key + "\"";
    size_t k = s.find(pat, from);
    if (k == std::string::npos || k >= limit) return false;
    size_t colon = s.find(':', k + pat.size());
    if (colon == std::string::npos || colon >= limit) return false;
    size_t p = colon + 1;
    while (p < limit && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
    if (p >= limit) return false;
    if (s[p] != '-' && !std::isdigit(static_cast<unsigned char>(s[p]))) return false;
    bool neg = false;
    if (s[p] == '-') { neg = true; ++p; }
    int val = 0;
    bool any = false;
    while (p < limit && std::isdigit(static_cast<unsigned char>(s[p]))) {
        val = val * 10 + (s[p] - '0');
        any = true;
        ++p;
    }
    if (!any) return false;
    out = neg ? -val : val;
    if (end_pos) *end_pos = p;
    return true;
}

} // anonymous namespace

void stream_pgn(ILineReader& reader,
                const PGNFilterConfig& filter,
                StreamStats& stats,
                const std::function<bool(const StreamedGame&)>& on_game) {
    StreamedGame game;
    Position pos;
    pos.set_fen(Position::START_FEN);

    bool has_data = false;
    bool in_moves = false;
    bool in_comment = false;
    int  rav_depth = 0;
    bool game_broken = false;
    std::string comment_buf;
    bool stop_requested = false;

    auto reset_game = [&]() {
        game = StreamedGame{};
        pos.set_fen(Position::START_FEN);
        has_data = false;
        in_moves = false;
        in_comment = false;
        rav_depth = 0;
        game_broken = false;
        comment_buf.clear();
    };

    auto flush_game = [&]() {
        if (!has_data) return;
        stats.games_seen++;

        bool ok = !game_broken && game.result_known;
        if (ok && static_cast<int>(game.moves.size()) < filter.min_plies) {
            stats.games_skipped_short++;
            ok = false;
        }
        if (ok && filter.min_elo > 0) {
            if (game.white_elo == 0 || game.black_elo == 0) {
                if (!filter.allow_missing_elo) {
                    stats.games_skipped_elo++;
                    ok = false;
                }
            } else if (game.white_elo < filter.min_elo || game.black_elo < filter.min_elo) {
                stats.games_skipped_elo++;
                ok = false;
            }
        }

        if (ok) {
            stats.games_accepted++;
            if (!on_game(game)) {
                stop_requested = true;
            }
            if (filter.max_games > 0 && stats.games_accepted >= filter.max_games) {
                stop_requested = true;
            }
        }
        reset_game();
    };

    std::string line;
    while (!stop_requested && reader.next_line(line)) {
        // skip a UTF-8 byte order mark
        if (line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        if (line.empty()) continue;

        size_t first_ns = 0;
        while (first_ns < line.size() && (line[first_ns] == ' ' || line[first_ns] == '\t'))
            ++first_ns;
        if (first_ns >= line.size()) continue;

        // lines that start with '%' are PGN escape lines
        if (!in_comment && line[first_ns] == '%') continue;

        // tag pair: [Key "Value"]
        if (!in_comment && rav_depth == 0 && line[first_ns] == '[') {
            if (in_moves) {
                flush_game();
                if (stop_requested) break;
            }
            has_data = true;
            size_t end = line.rfind(']');
            if (end == std::string::npos || end <= first_ns) continue;
            size_t sp = line.find(' ', first_ns + 1);
            size_t q1 = line.find('"', first_ns + 1);
            size_t q2 = line.rfind('"', end);
            if (sp != std::string::npos && q1 != std::string::npos && q2 != std::string::npos && q2 > q1) {
                std::string key = line.substr(first_ns + 1, sp - (first_ns + 1));
                std::string val = line.substr(q1 + 1, q2 - q1 - 1);
                if (key == "WhiteElo") game.white_elo = parse_int_safe(val);
                else if (key == "BlackElo") game.black_elo = parse_int_safe(val);
                else if (key == "Result") game.result_white = parse_result_str(val, game.result_known);
                else if (key == "Termination") game.termination = val;
                else if (key == "TimeControl") game.time_control = val;
                else if (key == "Variant") {
                    std::string vlow = val;
                    for (char& ch : vlow) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    if (!vlow.empty() && vlow != "standard" && vlow != "from position") {
                        game_broken = true;
                    }
                } else if (key == "FEN") {
                    game.start_fen = val;
                    if (!pos.set_fen(val)) game_broken = true;
                }
            }
            continue;
        }

        // move text
        in_moves = true;
        has_data = true;

        size_t i = 0;
        const size_t n = line.size();
        while (i < n && !stop_requested) {
            if (in_comment) {
                size_t close = line.find('}', i);
                if (close == std::string::npos) {
                    comment_buf.append(line, i, n - i);
                    comment_buf.push_back(' ');
                    i = n;
                } else {
                    comment_buf.append(line, i, close - i);
                    in_comment = false;
                    i = close + 1;
                    // an [%eval ...] belongs to the latest move of the main line
                    if (rav_depth == 0 && !game_broken && !game.moves.empty()) {
                        int16_t ev = 0;
                        if (parse_lichess_eval_comment(comment_buf, ev)) {
                            game.has_eval_after.back() = true;
                            game.eval_white_after.back() = ev;
                            stats.eval_annotations++;
                        }
                    }
                    comment_buf.clear();
                }
                continue;
            }

            char c = line[i];
            if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
            if (c == ';') break; // the rest of the line is a comment
            if (c == '{') {
                in_comment = true;
                comment_buf.clear();
                ++i;
                continue;
            }
            if (c == '(') { rav_depth++; ++i; continue; }
            if (c == ')') { if (rav_depth > 0) rav_depth--; ++i; continue; }

            size_t start = i;
            while (i < n && !std::isspace(static_cast<unsigned char>(line[i])) && (i == start || line[i] != '$')
                   && line[i] != '{' && line[i] != '}' && line[i] != '(' && line[i] != ')' && line[i] != ';')
                ++i;

            if (rav_depth > 0) continue; // skip variations

            std::string tok = line.substr(start, i - start);
            if (tok.empty() || tok[0] == '$') continue;

            // a result ends the game
            if (tok == "1-0" || tok == "0-1" || tok == "1/2-1/2" || tok == "*") {
                bool k = false;
                int r = parse_result_str(tok, k);
                if (k) {
                    game.result_white = r;
                    game.result_known = true;
                }
                flush_game();
                break;
            }

            if (game_broken) continue;

            // drop a leading move number such as "1." or "12..."
            size_t dot = tok.rfind('.');
            if (dot != std::string::npos) {
                tok = tok.substr(dot + 1);
                if (tok.empty()) continue;
            }

            // skip move numbers on their own, but not castling written with zeros (0-0, 0-0+, 0-0-0#)
            if (std::isdigit(static_cast<unsigned char>(tok[0])) && tok.rfind("0-0", 0) != 0)
                continue;

            if (std::any_of(tok.begin(), tok.end(), [](char x) { return static_cast<unsigned char>(x) >= 128; }))
                movetext::from_figurines(tok);
            // a German "Sf3" makes the game unreadable; it must not pass for the pawn move f3
            Move m = movetext::read_san(pos, tok);
            if (m == MOVE_NONE) {
                stats.parse_errors++;
                game_broken = true;
                continue;
            }
            game.moves.push_back(m);
            game.has_eval_after.push_back(false);
            game.eval_white_after.push_back(0);
            pos.do_move_internal(m);
        }
    }

    if (!stop_requested) {
        flush_game();
    }
}

size_t extract_positions_from_game(const StreamedGame& game,
                                   const PGNFilterConfig& filter,
                                   std::vector<TrainingSampleCompact>& out,
                                   size_t max_total_positions) {
    if (!game.result_known || game.moves.empty()) return 0;

    Position pos;
    if (!pos.set_fen(game.start_fen)) return 0;

    uint16_t avg_elo = 0;
    if (game.white_elo > 0 && game.black_elo > 0)
        avg_elo = static_cast<uint16_t>((game.white_elo + game.black_elo) / 2);

    size_t added = 0;
    const int stride = std::max(1, filter.sample_stride);

    for (size_t ply = 0; ply < game.moves.size(); ++ply) {
        if (max_total_positions > 0 && out.size() >= max_total_positions)
            break;

        Move played = game.moves[ply];

        // the eval of this position is attached to the move before it
        bool has_ev = (ply > 0 && game.has_eval_after[ply - 1]);
        int16_t white_ev = has_ev ? game.eval_white_after[ply - 1] : int16_t(0);

        bool take = (static_cast<int>(ply) >= filter.sample_min_ply)
                 && (static_cast<int>(ply - filter.sample_min_ply) % stride == 0);

        if (take && filter.skip_in_check && pos.in_check())
            take = false;
        if (take && filter.skip_captures && (pos.is_capture(played) || played.type_of() == PROMOTION))
            take = false;

        if (take) {
            TrainingSampleCompact s;
            s.fen = pos.to_fen();
            s.best_move = played;
            s.ply = static_cast<uint16_t>(ply);
            s.avg_elo = avg_elo;

            Color stm = pos.side_to_move();
            if (game.result_white == 0) s.result_stm = 0.5f;
            else s.result_stm = ((game.result_white == 1 && stm == WHITE) || (game.result_white == -1 && stm == BLACK))
                                ? 1.0f : 0.0f;

            if (has_ev) {
                s.has_eval = true;
                s.eval_cp = (stm == WHITE) ? white_ev : static_cast<int16_t>(-white_ev);
            }
            out.push_back(std::move(s));
            added++;
        }

        pos.do_move_internal(played);
    }
    return added;
}

namespace {

// One principal variation of a cloud evaluation: its score from White's point of view and its moves
struct EvalPV {
    int white_cp = 0;
    std::string line;
};

// Splits a list of UCI moves at the spaces, up to max_moves.
void split_uci_moves(const std::string& line, size_t max_moves, std::vector<std::string>& out) {
    out.clear();
    size_t i = 0;
    while (i < line.size() && out.size() < max_moves) {
        while (i < line.size() && line[i] == ' ') ++i;
        if (i >= line.size()) break;
        size_t j = line.find(' ', i);
        if (j == std::string::npos) j = line.size();
        out.emplace_back(line, i, j - i);
        i = j;
    }
}

void fill_eval_sample(const Position& board, int white_cp, Move best, TrainingSampleCompact& s) {
    s = TrainingSampleCompact{};
    s.fen = board.to_fen();
    s.best_move = best;
    s.has_eval = true;
    const int stm_cp = (board.side_to_move() == WHITE) ? white_cp : -white_cp;
    s.eval_cp = static_cast<int16_t>(std::clamp(stm_cp, -3000, 3000));
    s.result_stm = 1.0f / (1.0f + std::exp(-float(s.eval_cp) / 400.0f));
    s.ply = static_cast<uint16_t>(board.game_ply());
}

// Decides whether to keep a PV position. The Zobrist key is hashed to [0, 1), so the same position always gets the
// same answer.
bool keep_by_hash(Key key, double keep) {
    if (keep >= 1.0) return true;
    if (keep <= 0.0) return false;
    uint64_t z = uint64_t(key) + 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return double(z >> 11) * (1.0 / 9007199254740992.0) < keep;
}

} // namespace

size_t parse_lichess_eval_line_multi(const std::string& line,
                                     std::vector<TrainingSampleCompact>& out,
                                     const EvalLineOptions& opt) {
    if (line.size() < 20 || line[0] != '{') return 0;

    std::string fen;
    size_t pos = 0;
    if (!json_extract_string(line, "fen", 0, line.size(), fen, &pos)) return 0;

    Position board;
    if (!board.set_fen(fen)) return 0;
    // Use quiet positions only. A static evaluation cannot see tactics, so positions in check, and below also
    // positions whose best move is a capture or promotion, would only add noise. Without following PVs nothing else
    // can come from this line.
    const bool root_in_check = board.in_check();
    if (root_in_check && opt.pv_plies <= 0) return 0;

    // find the "evals" array and go through its objects
    size_t evals_key = line.find("\"evals\"", pos);
    if (evals_key == std::string::npos) return 0;
    size_t arr_open = line.find('[', evals_key + 7);
    if (arr_open == std::string::npos) return 0;
    size_t arr_close = json_find_matching(line, arr_open, line.size());
    if (arr_close == std::string::npos) return 0;

    // Take the deepest eval whose first PV has a score (the last one if several are equally deep), and keep its PVs
    // in Lichess order, best first.
    const size_t want_pvs = size_t(std::max(1, opt.pv_lines));
    int best_depth = -1;
    std::vector<EvalPV> best_pvs;
    std::vector<EvalPV> cand;

    size_t cur = arr_open + 1;
    while (cur < arr_close) {
        size_t obj_open = line.find('{', cur);
        if (obj_open == std::string::npos || obj_open >= arr_close) break;
        size_t obj_close = json_find_matching(line, obj_open, arr_close);
        if (obj_close == std::string::npos) break;

        int depth = 0;
        json_extract_int(line, "depth", obj_open, obj_close, depth);

        if (depth >= best_depth) {
            size_t pvs_key = line.find("\"pvs\"", obj_open);
            if (pvs_key != std::string::npos && pvs_key < obj_close) {
                size_t pv_arr_open = line.find('[', pvs_key + 5);
                if (pv_arr_open != std::string::npos && pv_arr_open < obj_close) {
                    cand.clear();
                    size_t pv_cur = pv_arr_open + 1;
                    while (cand.size() < want_pvs) {
                        size_t pv_open = line.find('{', pv_cur);
                        if (pv_open == std::string::npos || pv_open >= obj_close) break;
                        size_t pv_close = json_find_matching(line, pv_open, obj_close);
                        if (pv_close == std::string::npos) break;
                        int score_val = 0;
                        bool got_score = false;
                        if (json_extract_int(line, "cp", pv_open, pv_close, score_val)) {
                            score_val = std::clamp(score_val, -3000, 3000);
                            got_score = true;
                        } else if (json_extract_int(line, "mate", pv_open, pv_close, score_val)) {
                            score_val = (score_val > 0) ? 3000 : -3000;
                            got_score = true;
                        }
                        if (!got_score) break;   // a PV without a score ends the usable list
                        EvalPV pv;
                        pv.white_cp = score_val;
                        json_extract_string(line, "line", pv_open, pv_close, pv.line);
                        cand.push_back(std::move(pv));
                        pv_cur = pv_close + 1;
                    }
                    if (!cand.empty()) {
                        best_depth = depth;
                        best_pvs.swap(cand);
                    }
                }
            }
        }
        cur = obj_close + 1;
    }

    if (best_pvs.empty() || best_depth < opt.min_depth) return 0;

    const size_t before = out.size();
    std::vector<std::string> moves;

    // 1. the position itself, scored by the first PV
    if (!root_in_check) {
        Move best = MOVE_NONE;
        bool quiet = true;
        if (!best_pvs[0].line.empty()) {
            split_uci_moves(best_pvs[0].line, 1, moves);
            if (!moves.empty()) {
                best = board.parse_uci_move(moves[0]);
                if (best != MOVE_NONE && board.is_capture_or_promo(best)) quiet = false;
            }
        }
        if (quiet) {
            out.emplace_back();
            fill_eval_sample(board, best_pvs[0].white_cp, best, out.back());
        }
    }

    // 2. Positions along the PVs. The minimax value stays the same along a principal variation, so every position on
    //    it inherits the score of the line. Each ply costs one ply of search depth, so the walk stops before the
    //    remaining depth falls below min_depth. The same filter applies: not in check, and the next move of the PV is
    //    not a capture or promotion. The last position is not used, because its best move is unknown.
    if (opt.pv_plies > 0) {
        const int max_plies = std::min(opt.pv_plies, best_depth - opt.min_depth);
        std::vector<StateInfo> states(size_t(std::max(0, max_plies)));
        for (const EvalPV& pv : best_pvs) {
            if (max_plies <= 0) break;
            split_uci_moves(pv.line, size_t(max_plies) + 1, moves);
            Position walk(board);
            for (int k = 1; k <= max_plies && size_t(k) < moves.size(); ++k) {
                const Move m = walk.parse_uci_move(moves[size_t(k) - 1]);
                if (m == MOVE_NONE) break;
                walk.do_move(m, states[size_t(k) - 1]);
                const Move next = walk.parse_uci_move(moves[size_t(k)]);
                if (next == MOVE_NONE) break;
                if (walk.in_check() || walk.is_capture_or_promo(next)) continue;
                if (!keep_by_hash(walk.key(), opt.pv_keep)) continue;
                out.emplace_back();
                fill_eval_sample(walk, pv.white_cp, next, out.back());
            }
        }
    }
    return out.size() - before;
}

bool parse_lichess_eval_line(const std::string& line, TrainingSampleCompact& out, int min_depth) {
    thread_local std::vector<TrainingSampleCompact> tmp;
    tmp.clear();
    EvalLineOptions opt;
    opt.min_depth = min_depth;
    if (parse_lichess_eval_line_multi(line, tmp, opt) == 0) return false;
    out = std::move(tmp[0]);
    return true;
}

size_t parse_lichess_puzzle_line(const std::string& line,
                                 std::vector<TrainingSampleCompact>& out,
                                 int min_rating) {
    if (line.empty()) return 0;
    // CSV header
    if (line.rfind("PuzzleId,", 0) == 0) return 0;

    // columns: PuzzleId, FEN, Moves, Rating, ...
    size_t c1 = line.find(',');
    if (c1 == std::string::npos) return 0;
    size_t c2 = line.find(',', c1 + 1);
    if (c2 == std::string::npos) return 0;
    size_t c3 = line.find(',', c2 + 1);
    if (c3 == std::string::npos) return 0;
    size_t c4 = line.find(',', c3 + 1);

    std::string fen = line.substr(c1 + 1, c2 - c1 - 1);
    std::string moves_str = line.substr(c2 + 1, c3 - c2 - 1);
    std::string rating_str = (c4 == std::string::npos) ? line.substr(c3 + 1) : line.substr(c3 + 1, c4 - c3 - 1);

    int rating = parse_int_safe(rating_str);
    if (rating < min_rating) return 0;

    Position pos;
    if (!pos.set_fen(fen)) return 0;

    std::istringstream ms(moves_str);
    std::string uci;
    std::vector<std::string> uci_moves;
    while (ms >> uci) uci_moves.push_back(uci);
    if (uci_moves.size() < 2) return 0;

    // the first move is the opponent's mistake
    Move setup = pos.parse_uci_move(uci_moves[0]);
    if (setup == MOVE_NONE) return 0;
    pos.do_move_internal(setup);

    size_t added = 0;
    for (size_t i = 1; i < uci_moves.size(); ++i) {
        Move m = pos.parse_uci_move(uci_moves[i]);
        if (m == MOVE_NONE) break;

        // moves at odd indices (1, 3, 5, ...) are the solver's
        if (i % 2 == 1) {
            TrainingSampleCompact s;
            s.fen        = pos.to_fen();
            s.best_move  = m;
            s.has_eval   = true;
            s.eval_cp    = 450; // a fixed value for "the solver is winning"
            s.result_stm = 1.0f;
            s.ply        = static_cast<uint16_t>(pos.game_ply());
            s.avg_elo    = static_cast<uint16_t>(std::clamp(rating, 0, 4000));
            out.push_back(std::move(s));
            added++;
        }
        pos.do_move_internal(m);
    }
    return added;
}

} // namespace rs::Data

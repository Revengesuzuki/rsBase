// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// Comments on moves and positions, built from what is on the board: tactics (hanging pieces, forks, pins, discovered
// attacks, mate threats), the material outcome of the engine's lines, and positional changes (king safety, pawn
// structure, activity) measured with the evaluation's own terms. There are no stock sentences; every clause names
// concrete pieces, squares and moves.
// Languages (UCI option Language): en, tr, es, de, fr, ru, pt-BR, hi, id, fil. Any other code gives English.

#include <string>
#include <vector>

namespace rs::Explain {

// An engine score from the point of view of a given side.
struct Score {
    bool known = false;
    bool mate = false;   // v = moves to mate (positive: this side mates, negative: this side gets mated)
    int  v = 0;          // centipawns when !mate
};

struct MoveInput {
    std::string fen;                      // position before the move
    std::string played;                   // the move that was played (UCI)
    std::vector<std::string> best;        // engine line from the position before the move (UCI)
    std::vector<std::string> reply;       // engine line from the position after the move (UCI)
    std::string prev;                     // the move that led to `fen` (UCI, optional); needed to recognize recaptures
    std::string was;                      // rsengine's choice at this side's previous turn, if another move was played
                                          // (UCI, optional). The text mentions it when it no longer works.
    Score before;                         // best score before the move, mover's point of view
    Score after;                          // score after the move, mover's point of view
    std::string alt;                      // the engine's second choice in the position before (UCI, optional)
    Score alt_score;                      // its score, mover's point of view; used for the "only move" sentences
    Score prev_best;                      // best score before the opponent's last move (`prev`), mover's point of
                                          // view. With it, a move that fails to punish the opponent's mistake is
                                          // called a missed chance.
    std::vector<std::vector<std::string>> more;   // the engine's lines 2 and 3 before the move (MultiPV, UCI)
    std::vector<Score> more_scores;               // their scores, mover's point of view
    bool forms = false;                           // "forms 1": return every wording of the first clause
    bool in_line = false;                         // a move of an engine line: "the engine agrees" says nothing there
    bool no_gain = false;                         // with in_line: leave out what the rest of the line wins
};
// Parses the arguments of the "explain" command (see handle_command below) into `in`.
// line2/score2 and line3/score3 fill `more`. Without "alt", the first move and score of line 2 stand in for it.
bool parse_move_input(const std::string& args, MoveInput& in);

// The language of the comments: en, tr, es, de, fr, ru, pt-BR, hi or id; anything else means English.
void set_language(const std::string& code);
const std::string& language();

// The "walk" command: the engine's line in words, a text for each move and one for the position at its end.
//   walk fen <FEN> [score cp|mate <n>] [prev <uci>] [plies <n>] line <uci>...
// The answer is "walkthrough <uci>U+001F<text>U+001E<uci>U+001F<text>...<tab><text about the end>". The score is that
// of the line, from the side to move. A move without a provable purpose has an empty text.
std::string walk_line(const std::string& args);

// One or more sentences about the played move. Empty if the input is invalid.
std::string explain_move(const MoveInput& in);
// The same comment with every available wording of its first clause, the default choice first, as (frame, text)
// pairs. Two texts with the same frame open the same way; the frame is "-" when the clause has only one wording.
std::vector<std::pair<std::string, std::string>> explain_move_forms(const MoveInput& in, bool* sacrifice = nullptr);

// A short description of a position: material, tactics, weaknesses, threats, plans. eval_white: the engine's score
// from White's point of view, if known. It is never printed. It decides which evaluation terms may be mentioned (no
// praise for the side that is clearly worse) and whether to say that a side has compensation for missing material.
// Who stands better is left to the "verdict" command (score.hpp), so the app says it only once. A draw with its
// reason ("a draw, because ...") is a fact and stays in the text. pv: the engine's line from this position (UCI,
// optional). Its quiet plan for the side to move is named last. with_verdict: ignored, kept so that older callers
// still compile. "verdict 0" in the command is accepted and ignored. At most three sentences (two facts and a plan,
// or three facts in a tactical position); `full` keeps them all. prev_fen: the position before the last move
// (optional). With it the text says what that move changed ("Material is level again.", "White's pawn on d5 is now
// passed.", "Black no longer has the bishop pair.").
std::string describe_position(const std::string& fen, const Score& eval_white = Score(), const std::vector<std::string>& pv = {},
                              bool with_verdict = true, bool full = false, const std::string& prev_fen = "");

// UCI front end:
//   explain fen <FEN> played <uci> [forms 1] before <cp N|mate N> after <cp N|mate N> [prev <uci> [prevscore <cp N|mate N>]] [was <uci>] [alt <uci> altscore <cp N|mate N>]
//           [best <uci>...] [reply <uci>...] [line2 <uci>... score2 <cp N|mate N>] [line3 <uci>... score3 <cp N|mate N>]
//           forms 1: the wordings separated by U+001D, then a tab and their frames, then a tab and "sacrifice" when the
//           move gives up a piece and that is sound
//   describe fen <FEN> [eval <cp N|mate N>] [prev <FEN>] [keys 1] [pv <uci>...]
//           keys 1: sentences separated by U+001E, then a tab and one "key" or "key=value" per sentence
// Prints one line: "explanation <text>" or "description <text>".
// The verdict line has its own command in score.hpp: verdict fen <FEN> (cp N | mate N) [prev B].
std::string handle_command(const std::string& cmd, const std::string& args);

} // namespace rs::Explain

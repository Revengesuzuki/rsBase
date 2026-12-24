// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

// One score and one way to put it into words.
//
// Every text that says how a position stands starts from the same ScoreReport, for example the verdict line above the
// position text ("Equal (+0.28)."). The words depend only on the expected score E = W + D/2 of rsengine's WDL model
// (Eval::score_to_wdl, which also produces the "wdl" in the engine's info lines), cut into bands. The static
// evaluation is never shown.
//
// Bands, for the side that is better (E from that side's point of view):
//   0  E below 55%          equal
//   1  55% to 65%           slightly better
//   2  65% to 80%           clearly better
//   3  80% to 95%           winning advantage
//   4  95% and up, a mate, or a tablebase win
// The edges were set by hand; no published source gives them. When the band shown
// before for the same position is passed as `prev`, the word changes only once E is 3 points past an edge, so the
// text does not flicker as the search gets deeper.

#include "../core/position.hpp"

#include <string>

namespace rs::Explain {

constexpr int BAND_NONE = 99;   // no earlier band, so no hysteresis

struct ScoreReport {
    bool known = false;
    int  cp = 0;          // White's point of view (when !mate and !tb)
    int  mate = 0;        // moves to mate, White's point of view (+ White mates); 0 = no mate
    int  tb = 0;          // tablebase result for White: +1 win, -1 loss, 2 draw, 0 = not probed or not in the tables
    float w = 0.5f, d = 0.0f, l = 0.5f;   // WDL for White, filled in by make_report
};

// Builds the report for `pos` from an engine score in White's view. A cp value in the tablebase range counts as a
// tablebase result. With `probe_tb`, a probe decides if the tables are loaded and cover the position.
ScoreReport make_report(const Position& pos, int cp, int mate, bool probe_tb = true);

// E = W + D/2 for White, 0..1
double expected(const ScoreReport& r);

// -4..4, positive = White better. prev: the band shown before for this position, or BAND_NONE.
int band_of(const ScoreReport& r, int prev = BAND_NONE);

// "+0.28", "−1.20" (with U+2212, like the app's notation and evaluation bar), "#3", "#-3"; empty for a tablebase
// result
std::string format_score(const ScoreReport& r);

// The verdict in the commentary language: "Equal (+0.28).", "Black is clearly better (−1.85).", "White mates in 3.",
// "Tablebase: White wins."
std::string verdict_sentence(const ScoreReport& r, int band);

// The same verdict together with the score before the last move: "Black is slightly better (+0.44 → −0.93)." Used
// after a mistake to show what the move changed. Mates and tablebase results keep their own words.
std::string verdict_change_sentence(const ScoreReport& r, int band, int from_cp, int from_mate);

// UCI: verdict fen <FEN> (cp N | mate N) [prev B] [from (cp M | mate M)]   ->   "verdict <band> <sentence>"
// With "from", a second sentence in the "before → after" form follows after U+001E. The scores are from White's point
// of view, like those of "describe ... eval". Unusable input gives a bare "verdict".
std::string verdict_command(const std::string& args);

} // namespace rs::Explain

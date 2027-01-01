// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// Search parameters that can be changed at run time with "setoption name <Name> value <int>". They are not listed in
// the "uci" reply, so normal users never see them. They exist so that engine-vs-engine tests (tools/sprt_queue.py)
// can try values without recompiling. The defaults are the values the engine ships with.
#include <string>
#include <vector>

namespace rs::Tune {

extern int FailLowTt;                       // 1: a node that fails low stores no best move in the TT, because all its
                                            // scores are only upper bounds
extern int TtRule50;                        // 1: no TT cutoff from 90 half-moves without a capture or pawn move on,
                                            // where a stored win can hide the draw
extern int CutFirst;                        // 1: the first move of a node expected to fail low leads to a cut node
extern int NmpGuard;                        // 1: the verification search after a null move does not try one itself

struct Param {
    const char* name;
    int*        value;
    int         min, max;
};

// Pruning and reductions
extern int RfpMargin, RfpDepth;
extern int RazorBase, RazorMult, RazorDepth;
extern int NmpBase, NmpDepthDiv, NmpEvalDiv, NmpMinDepth;
extern int FutBase, FutMult, FutDepth;
extern int LmpBase, LmpDepth;
extern int SeeCapMargin, SeeCapDepth;
extern int LmrBase, LmrDiv, LmrHistDiv;     // LMR table: Base/100 + ln(d)*ln(m) / (Div/100)
extern int IirDepth;
extern int SingDepth, SingMargin;
extern int HistBonusMult;
extern int AspDelta;
extern int QsDeltaMargin;
// Time management
extern int TmEffortBase, TmEffortMult;      // scale of the soft stop = (Base + Mult * (1 - best_move_node_share)) / 100
extern int TmMoves, TmMovesMin, TmInc, TmHard;   // struct TimeShare in core/timeman.hpp
// The soft stop also depends on how many iterations the best move has stood (Base percent, Step tenths of a percent less
// for each, at least Min percent) and on a falling score (1 + drop / FallDiv).
extern int TmStabBase, TmStabStep, TmStabMin, TmFallDiv;
// Features that can be switched off for long tests. On by default, because they gained Elo in SPRT matches at 10+0.1
// (tools/sprt_results.md): ProbCut, SingExt2, CorrHist (max 64), UpcomingRep, CapLmr, QuietSee. Off,
// because they gained nothing: HistPrune, DrawJitter, CorrMinor, CorrNonPawn, CorrCont.
extern int ProbCut, ProbCutMargin;
extern int HistPrune, HistPruneMult;
extern int CapLmr;
extern int QuietSee, QuietSeeMult;
extern int SingExt2;                        // double / negative extensions + multi-cut
extern int SmpVote;                         // Lazy SMP: choose the move by a thread vote (1) or main thread only (0)
extern int CorrHist, CorrHistMax;          // correction of the static eval by pawn structure (0 = off), and its maximum
                                           // in cp
// Draws and checks, and more correction histories:
extern int MatScale;                        // the net counts more with much material on the board and less with little (percent at full board / 2)
extern int R50From;                         // number of half moves without progress after which the eval shrinks towards 0
extern int ShownScale;                      // the scores that leave the search in percent of the scores inside it, when the
                                            // net is in use: it keeps a net on the centipawns that the WDL model and the
                                            // commentary were set for. Shrinking the net itself cost 7.9 +/- 5.1 Elo.
extern int DrawJitter;                      // 1: a repetition scores 0 +- 1 depending on the node count, so that the
                                            // search does not fix on one line of perpetual check ("3-fold blindness")
extern int CorrMinor, CorrNonPawn, CorrCont;  // further correction histories: by the key of kings, knights and bishops,
                                              // by each side's non-pawn key, and by the last two moves. The correction
                                              // is the average of the tables in use (as in Sirius, Starzix and
                                              // Stockfish).
extern int CorrShared;                      // 1: all threads share one set of correction histories (pawn, minor,
                                            // non-pawn)
extern int UpcomingRep;                     // 1: a node where a move repeats a position of the line raises alpha to a
                                            // draw (cuckoo tables, as in Stockfish)

// Use of the transposition table. LmrTtCap is on, the other two are off.
extern int TtEval;                          // 1: a TT score whose bound fits replaces the static eval for pruning (RFP,
                                            // razoring, null move, futility). The stored eval stays unchanged.
extern int TtMoveFirst;                     // 1: search a legal TT move before generating and scoring the others. This
                                            // saves the work when it cuts off, and otherwise the rest is scored with
                                            // fresh history.
extern int LmrTtCap;                        // 1: when the TT move is a capture, quiet moves are reduced one ply more

// EvalHist, RfpBlend and Improving4 are on; LmrDeeper and Cont4 are off.
extern int Cont4;                           // 1: continuation history also relative to our move two moves back (4 plies)
extern int LmrDeeper;                       // 1: after a reduced search beats alpha, the full-depth search goes one ply
                                            // deeper when the score is far above the best so far, and one shallower
                                            // when it is barely above
extern int Improving4;                      // 1: "improving" compares with 4 plies back when the side was in check 2
                                            // plies back
extern int RfpBlend;                        // 1: reverse futility returns (eval + beta) / 2 instead of eval
extern int EvalHist;                        // 1: the opponent's last quiet move gets a history bonus or malus,
                                            // depending on how much the static eval changed with it

// Ideas from Stockfish. Only AspDyn gained and is on; the results are in engine/tools/sprt_results.md.
extern int TtPv;                            // 1: the TT keeps a "was on a PV" bit, and moves of such nodes are reduced
                                            // one ply less. 2: only in non-PV nodes (with 1, PV nodes get two plies
                                            // less in total).
extern int LowPlyHist;                      // 1: a separate quiet history for the first 4 plies of the search, cleared
                                            // at every move, is added to the move order there
extern int Cont6;                           // 1: continuation history also relative to our move three moves back (6
                                            // plies, with half-weight updates). Together with Cont4 this gives
                                            // Stockfish's set of 1, 2, 4 and 6 plies.
extern int AspDyn;                          // 1: the aspiration window starts wider for large scores, and after a fail
                                            // high the next try searches up to 3 plies shallower (Stockfish's
                                            // failedHighCnt)
extern int TmSf;                            // 1: Stockfish's time allocation (log of the remaining time, game ply,
                                            // increment) instead of time / moves-to-go + 3/4 increment
// Off by default; the matches showed no clear gain (tools/sprt_results.md).
extern int FhBlend;                         // 1: a fail high in a non-PV node returns (score * depth + beta) / (depth +
                                            // 1), which is closer to beta in shallower nodes (as in Stockfish)
extern int TtCutHist;                       // 1: a TT cutoff with a quiet TT move gives that move a history bonus, so
                                            // the move order also learns from cutoffs that never search a move

extern int FutHist, FutHistDiv;             // 1: futility margin + (history + continuation history) / FutHistDiv.
                                            // Off by default, no gain.

// On by default.
extern int PriorBonus;                      // 1: when a node fails low, the opponent's quiet move that led to it gets a
                                            // history bonus for refuting everything we tried (Stockfish's prior
                                            // countermove bonus)

// On by default; the searches of the commentary and of UCI_LimitStrength go without them.
extern int ThreatHist;                      // 1: the quiet history also depends on whether the move leaves a square the
                                            // opponent attacks and whether it goes to one (4 tables instead of 1)
extern int PawnHist;                        // 1: a quiet history by pawn structure is added to move ordering and LMR
                                            // (as in Stockfish)
extern int LdPrune, LdFutBase, LdFutMult;   // 1: futility and SEE pruning of quiet moves go by the depth that is left
                                            // after the late move reduction, so that late moves are also pruned
                                            // further from the leaves (as in Stockfish)
extern int LmrChecks;                       // 1: quiet moves that give check or leave check are reduced too, one ply
                                            // less than the others

// The searches of the commentary and of UCI_LimitStrength go without these. tune.cpp has the defaults and the results.
extern int ChkOrder, ChkOrderBonus;         // 1: quiet moves that give check and lose at most 75 cp by exchanges get
                                            // ChkOrderBonus in the move order (as in Stormphrax and Stockfish)
extern int AlphaRed;                        // when a move raises alpha without a cutoff at depth 3 to 13, the moves after
                                            // it are searched this many plies shallower (as in Berserk and Stockfish)
extern int QsBlend;                         // 1: a quiescence node whose static eval reaches beta returns (eval + beta)
                                            // / 2 (as in Berserk). 2: also when a capture reaches beta (as in Stockfish).
extern int LmrDrop;                         // 1: late moves are reduced from depth 2 on, and the reduction may lead
                                            // straight into the quiescence search (as in Berserk)
extern int SingTriple, SingTripleMargin;    // 1: a quiet TT move that beats the alternatives by SingTripleMargin cp more
                                            // than the singular test asks for is extended three plies (as in Berserk)
extern int CutCnt;                          // 1: late moves are reduced one ply more when more than two nodes at the next
                                            // ply have failed high since the parent of this node was entered (as in
                                            // Stockfish). 2: only the children of this node count.
extern int CorrLmr, CorrLmrMin;             // 1: late moves are reduced one ply less where the correction history changes
                                            // the static eval by CorrLmrMin cp or more (as in Stockfish)
extern int QsTtEval;                        // 1: in the quiescence search a TT score whose bound fits replaces the static
                                            // eval as the stand pat score (as in Stockfish). The margin for hopeless
                                            // captures still starts from the static eval.
extern int LmpDeep;                         // 1: late move pruning at every depth instead of up to LmpDepth (as in
                                            // Alexandria)
extern int ProbCutGuard;                    // 1: ProbCut is only tried when the TT score reaches its bound, or without
                                            // a TT score when the static eval reaches beta (as in Reckless)
extern int QsEvade;                         // 1: when a move in the quiescence search avoids the mate, the other quiet
                                            // evasions are skipped (as in Berserk)
extern int NmpTtCap;                        // 1: no null move when the TT move captures a knight or more and its score
                                            // is exact or a lower bound (as in Seer and Reckless)

extern int FutBest;                         // 1: a quiet move skipped by futility pruning raises the best score of the
                                            // node to its futility value, so that a node that fails low does not
                                            // return a score below what the skipped moves may reach (as in Stockfish,
                                            // Reckless and Alexandria)
extern int LesserOrder, LesserOrderMult;    // 1: a quiet move that takes a piece away from the attack of a less
                                            // valuable one gets LesserOrderMult x the value of the piece in the move
                                            // order, and a move into such an attack loses as much (as in Stockfish and
                                            // Reckless)
extern int RazorTtQuiet;                    // 1: no razoring when the TT move is quiet, because the quiescence search
                                            // would not try it (as in Reckless)
extern int LmrCutNoTt;                      // late quiet moves of a node expected to fail high are reduced this many
                                            // plies more when it has no TT move (as in Stockfish and Reckless)
extern int CapFut, CapFutBase, CapFutMult;  // 1: a late capture is skipped when the static eval, the captured piece,
                                            // its capture history and a margin by the depth left after the reduction do
                                            // not reach alpha (as in Stockfish)
extern int SmallPc, SmallPcMargin;          // 1: a node returns beta + SmallPcMargin at once when a TT score from at
                                            // most four plies less depth reaches that as a lower bound, also in check
                                            // (Stockfish's small ProbCut)
// Off by default (HistAge: 100):
extern int PartialIter;                     // 1: when the time runs out in the middle of an iteration, a new best move
                                            // that it has already found is played, instead of the move of the last
                                            // finished iteration (as in Stockfish)
extern int PvPrune;                         // 1: the late quiet moves and losing captures of PV nodes are pruned like
                                            // those of other nodes, except at the root (as in Stockfish)
extern int CountAll;                        // 1: late move pruning and reductions count the pruned moves too when they
                                            // ask how late a move comes (as in Stockfish)
extern int HistAge;                         // the quiet history keeps this many percent of its values from one move of
                                            // the game to the next, 100 = all of them (75 in Stockfish)
extern int QsCount;                         // after this many moves in a quiescence node only recaptures, promotions and
                                            // checks are searched, 0 = no limit (as in Stockfish)
extern int OppWorse;                        // the reverse futility margin shrinks by this many percent of RfpMargin when
                                            // the eval went up with the opponent's last move (as in Stockfish)
extern int IirTt;                           // internal iterative reduction also when the TT entry is more than this many
                                            // plies shallower than the node, 0 = only without a TT move
extern int LmrCont;                         // 1: a quiet move searched again at full depth after its reduction gets a
                                            // continuation history bonus if it beats alpha again and a malus if not
                                            // (as in Stockfish)
extern int KillClear;                       // 1: a node forgets the killer moves of its grandchildren, which come from
                                            // another part of the tree
extern int PvHist;                          // 1: the histories also learn from a quiet move that raised alpha without a
                                            // cutoff (as in Stockfish)
extern int TtAge;                           // 1: a deeper TT entry that is kept counts as used by the current search
extern int HistMax;                         // the largest history bonus of one cutoff; 16384, the range of the table,
                                            // means no limit
extern int HistMalus;                       // the quiet moves tried before the one that cuts off lose this many percent
                                            // of its bonus (Stockfish has two separate formulas)
extern int Optimism;                        // up to this many cp are added to the eval of the side that was better in
                                            // the last iteration, by how much better it was (as in Stockfish)
extern int NmpStatic;                       // above 0: a null move also needs a static eval of at least beta +
                                            // NmpStatic - 10 * depth (as in Stockfish)
extern int SingPv;                          // above 0: PV nodes may extend a singular move twice too, when it beats the
                                            // alternatives by this many cp more
extern int RazorMax;                        // no razoring where alpha is this far from 0: the quiescence search does not see
                                            // quiet moves, so a winning side never found its mates there
extern int SingTtPv;                        // 1: the singular margin is twice as large where the position was on a PV
                                            // before, but is not now (as in Stockfish)

// The margins that the tuning runs 2 to 4 changed (+10.4 +/- 4.6 and +14.2 +/- 4.6 Elo in 12000 games each, and +11.9
// +/- 5.5 in 6400 games at 3+0.03, see tools/sprt_results.md). The searches of the commentary and of UCI_LimitStrength keep the values from before: their
// search is short and has a fixed size, and the playing levels were measured with them.
struct Margins {
    int RfpMargin, RazorBase, RazorMult, NmpEvalDiv, FutBase, FutMult, SeeCapMargin,
        LmrHistDiv, AspDelta, QsDeltaMargin, ProbCutMargin, QuietSeeMult, LdFutBase, LdFutMult,
        HistBonusMult, CorrHistMax;
};
Margins margins(bool independent);
inline constexpr int INDEPENDENT_LMR_BASE = 75, INDEPENDENT_LMR_DIV = 225;

const std::vector<Param>& params();
// Sets a parameter by name, ignoring case. Returns false if the name is unknown.
bool set(const std::string& name, const std::string& value);

} // namespace rs::Tune

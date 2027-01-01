// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "tune.hpp"
#include <algorithm>
#include <cctype>

namespace rs::Tune {

int RfpMargin = 87, RfpDepth = 7;
int RazorBase = 125, RazorMult = 95, RazorDepth = 3;
int NmpBase = 3, NmpDepthDiv = 4, NmpEvalDiv = 192, NmpMinDepth = 3;
int FutBase = 102, FutMult = 106, FutDepth = 4;
int LmpBase = 3, LmpDepth = 5;
int SeeCapMargin = 43, SeeCapDepth = 4;
int LmrBase = 106, LmrDiv = 182, LmrHistDiv = 9276;
int IirDepth = 4;
int SingDepth = 7, SingMargin = 2;
int HistBonusMult = 31;
int AspDelta = 20;
int QsDeltaMargin = 366;
int TmEffortBase = 53, TmEffortMult = 161;
int TmMoves = 39, TmMovesMin = 15, TmInc = 84, TmHard = 387;
int TmStabBase = 131, TmStabStep = 79, TmStabMin = 67, TmFallDiv = 144;
int ProbCut = 1, ProbCutMargin = 227;
int HistPrune = 0, HistPruneMult = 3000;
int CapLmr = 1;                        // SPRT: +6.6 Elo
int QuietSee = 1, QuietSeeMult = 21;   // SPRT: +4.6 Elo
int SingExt2 = 1;
int SmpVote = 1;
// SPRT: +19.1 Elo, and another +14.1 with a maximum of 64 instead of 32 (60 since the third tuning run).
int CorrHist = 1, CorrHistMax = 57;
int ShownScale = 80;
int MatScale = 50, R50From = 20;
int DrawJitter = 0;
int CorrMinor = 0, CorrNonPawn = 0, CorrCont = 0;
int UpcomingRep = 1;                   // SPRT: +5.1 Elo
int CorrShared = 0;
int TtEval = 0, TtMoveFirst = 0;   // tested without a gain
int Cont4 = 0, LmrDeeper = 0;     // no clear gain in 5000 games each: Cont4 +5.0 +/- 7.4 Elo (+2.5 +/- 4.6 in 12000 later), LmrDeeper -0.5 +/- 7.4 Elo
int RfpBlend = 1;                  // +13.0 +/- 8.3 Elo in 3916 games
int Improving4 = 1;                // +5.2 +/- 7.4 Elo in 5000 games
int EvalHist = 1;                  // +10.3 +/- 7.5 Elo in 5000 games
int LmrTtCap = 1;                  // +21.1 +/- 11.0 Elo in 2436 games
int TtPv = 0, LowPlyHist = 0, Cont6 = 0, AspDyn = 1, TmSf = 0;
int FhBlend = 0, TtCutHist = 0;   // no clear gain in 1500 to 2600 games each (+3.2 and -2.8 Elo)
int PriorBonus = 1;               // with NmpStatic +4.1 +/- 3.2 Elo in 19200 games at 3+0.03
int ThreatHist = 1, PawnHist = 1;                 // +6.3 +/- 3.3 Elo together, in 19200 games at 3+0.03
int FutHist = 0, FutHistDiv = 160;                // no gain (-1.6 Elo in 2200 games)
int FailLowTt = 1;   // SPRT [0, 5] passed at 1+0.01, see tools/sprt_results.md
int CutFirst = 1;    // SPRT [0, 5] passed at 1+0.01, see tools/sprt_results.md
int TtRule50 = 0;   // +0.5 +/- 4.3 Elo in 12000 games, no gain
int NmpGuard = 0;   // +2.8 +/- 4.2 Elo in 12000 games, not clear
int LdPrune = 1, LdFutBase = 107, LdFutMult = 109;   // +23.0 +/- 4.9 Elo in 12000 games, see tools/sprt_results.md
int LmrChecks = 1;                                   // +16.7 +/- 4.8 Elo in 12000 games
int ChkOrder = 0, ChkOrderBonus = 12000;
int AlphaRed = 0, QsBlend = 0, CutCnt = 0;   // no clear gain in 12000 games each (-0.2, -1.2 and +3.1 Elo)
int LmrDrop = 1;                             // +9.1 +/- 4.7 Elo in 12000 games
int SingTriple = 0, SingTripleMargin = 80;
int CorrLmr = 0, CorrLmrMin = 32;
int QsTtEval = 1;                            // +8.4 +/- 4.5 Elo in 12000 games
int LmpDeep = 0, ProbCutGuard = 0;           // no gain in 12000 games each (+0.8 and -0.9 Elo)
int QsEvade = 1, NmpTtCap = 1;               // small alone (+3.6 and +4.5 Elo), see PartialIter
int FutBest = 0, RazorTtQuiet = 0, LmrCutNoTt = 0;
int LesserOrder = 1, LesserOrderMult = 22;   // +9.0 +/- 4.6 Elo in 12000 games
int CapFut = 1, CapFutBase = 204, CapFutMult = 219;   // small alone (+3.2 Elo), see PartialIter
int SmallPc = 0, SmallPcMargin = 400;
int PartialIter = 1, CountAll = 1, LmrCont = 1;   // small alone (+3.9, +1.7 and +2.9 Elo). These three, CapFut, QsEvade
                                                  // and NmpTtCap together: +9.8 +/- 5.7 Elo in 6400 games at 3+0.03
int PvPrune = 0;                                  // no gain (-1.7 Elo)
int QsCount = 0;                                  // no gain (-1.1 Elo)
int PvHist = 0;                                   // no clear gain in 12000 games (+3.9 Elo)
int OppWorse = 0, IirTt = 0, KillClear = 0;       // not clear in 12000 games each (+2.3, +0.7 and +3.0 Elo).
                                                  // PvHist, OppWorse and KillClear together: -4.0 +/- 3.2 in 19200 games
int HistAge = 100, TtAge = 0;                     // 75 lost 5.7 Elo; TtAge gained nothing (+0.8)
int HistMax = 16384, HistMalus = 100, Optimism = 0, SingPv = 0, SingTtPv = 0;   // no gain
int RazorMax = 1500;  // finds mates that were missed, see tools/sprt_results.md
int NmpStatic = 60;                               // see PriorBonus

Margins margins(bool independent) {
    if (independent) return {85, 220, 140, 200, 100, 120, 50, 8192, 25, 200, 200, 25, 100, 120, 16, 64};
    return {RfpMargin, RazorBase, RazorMult, NmpEvalDiv, FutBase, FutMult, SeeCapMargin,
            LmrHistDiv, AspDelta, QsDeltaMargin, ProbCutMargin, QuietSeeMult, LdFutBase, LdFutMult,
            HistBonusMult, CorrHistMax};
}

const std::vector<Param>& params() {
    static const std::vector<Param> list = {
        {"RfpMargin", &RfpMargin, 20, 300},                 {"RfpDepth", &RfpDepth, 1, 16},
        {"RazorBase", &RazorBase, 0, 1000},                 {"RazorMult", &RazorMult, 0, 600},
        {"RazorDepth", &RazorDepth, 0, 10},                 {"NmpBase", &NmpBase, 1, 8},
        {"NmpDepthDiv", &NmpDepthDiv, 1, 16},               {"NmpEvalDiv", &NmpEvalDiv, 50, 1000},
        {"NmpMinDepth", &NmpMinDepth, 1, 10},               {"FutBase", &FutBase, 0, 600},
        {"FutMult", &FutMult, 20, 600},                     {"FutDepth", &FutDepth, 0, 16},
        {"LmpBase", &LmpBase, 0, 20},                       {"LmpDepth", &LmpDepth, 0, 16},
        {"SeeCapMargin", &SeeCapMargin, 0, 300},            {"SeeCapDepth", &SeeCapDepth, 0, 16},
        {"ShownScale", &ShownScale, 10, 400},               {"LmrBase", &LmrBase, 0, 300},
        {"LmrDiv", &LmrDiv, 100, 600},                      {"LmrHistDiv", &LmrHistDiv, 1000, 50000},
        {"IirDepth", &IirDepth, 2, 16},                     {"SingDepth", &SingDepth, 4, 16},
        {"SingMargin", &SingMargin, 1, 8},                  {"HistBonusMult", &HistBonusMult, 1, 64},
        {"AspDelta", &AspDelta, 5, 200},                    {"QsDeltaMargin", &QsDeltaMargin, 0, 1000},
        {"TmEffortBase", &TmEffortBase, 0, 200},            {"TmEffortMult", &TmEffortMult, 0, 400},
        {"TmMoves", &TmMoves, 10, 100},                     {"TmMovesMin", &TmMovesMin, 5, 60},
        {"TmInc", &TmInc, 0, 100},                          {"TmHard", &TmHard, 100, 1000},
        {"TmStabBase", &TmStabBase, 50, 250},               {"TmStabStep", &TmStabStep, 0, 300},
        {"TmStabMin", &TmStabMin, 20, 100},                 {"TmFallDiv", &TmFallDiv, 30, 1000},
        {"ProbCut", &ProbCut, 0, 1},                        {"ProbCutMargin", &ProbCutMargin, 50, 600},
        {"HistPrune", &HistPrune, 0, 1},                    {"HistPruneMult", &HistPruneMult, 500, 20000},
        {"CapLmr", &CapLmr, 0, 1},                          {"QuietSee", &QuietSee, 0, 1},
        {"QuietSeeMult", &QuietSeeMult, 5, 200},            {"SingExt2", &SingExt2, 0, 1},
        {"SmpVote", &SmpVote, 0, 1},                        {"CorrHist", &CorrHist, 0, 1},
        {"CorrHistMax", &CorrHistMax, 8, 128},              {"MatScale", &MatScale, 0, 200},
        {"R50From", &R50From, 0, 100},                      {"DrawJitter", &DrawJitter, 0, 1},
        {"CorrMinor", &CorrMinor, 0, 1},                    {"CorrNonPawn", &CorrNonPawn, 0, 1},
        {"CorrCont", &CorrCont, 0, 1},                      {"UpcomingRep", &UpcomingRep, 0, 1},
        {"CorrShared", &CorrShared, 0, 1},                  {"TtEval", &TtEval, 0, 1},
        {"TtMoveFirst", &TtMoveFirst, 0, 1},                {"LmrTtCap", &LmrTtCap, 0, 1},
        {"Cont4", &Cont4, 0, 1},                            {"LmrDeeper", &LmrDeeper, 0, 1},
        {"Improving4", &Improving4, 0, 1},                  {"RfpBlend", &RfpBlend, 0, 1},
        {"EvalHist", &EvalHist, 0, 1},                      {"TtPv", &TtPv, 0, 2},
        {"LowPlyHist", &LowPlyHist, 0, 1},                  {"Cont6", &Cont6, 0, 1},
        {"AspDyn", &AspDyn, 0, 1},                          {"TmSf", &TmSf, 0, 1},
        {"FhBlend", &FhBlend, 0, 1},                        {"PriorBonus", &PriorBonus, 0, 1},
        {"TtCutHist", &TtCutHist, 0, 1},                    {"ThreatHist", &ThreatHist, 0, 1},
        {"PawnHist", &PawnHist, 0, 1},                      {"FutHist", &FutHist, 0, 1},
        {"FutHistDiv", &FutHistDiv, 20, 2000},              {"FailLowTt", &FailLowTt, 0, 1},
        {"TtRule50", &TtRule50, 0, 1},                      {"NmpGuard", &NmpGuard, 0, 1},
        {"CutFirst", &CutFirst, 0, 1},                      {"LdPrune", &LdPrune, 0, 1},
        {"LdFutBase", &LdFutBase, 0, 600},                  {"LdFutMult", &LdFutMult, 20, 600},
        {"LmrChecks", &LmrChecks, 0, 1},                    {"ChkOrder", &ChkOrder, 0, 1},
        {"ChkOrderBonus", &ChkOrderBonus, 0, 60000},        {"AlphaRed", &AlphaRed, 0, 2},
        {"QsBlend", &QsBlend, 0, 2},                        {"LmrDrop", &LmrDrop, 0, 1},
        {"SingTriple", &SingTriple, 0, 1},                  {"SingTripleMargin", &SingTripleMargin, 20, 400},
        {"CutCnt", &CutCnt, 0, 2},                          {"CorrLmr", &CorrLmr, 0, 1},
        {"CorrLmrMin", &CorrLmrMin, 1, 128},                {"QsTtEval", &QsTtEval, 0, 1},
        {"LmpDeep", &LmpDeep, 0, 1},                        {"ProbCutGuard", &ProbCutGuard, 0, 1},
        {"QsEvade", &QsEvade, 0, 1},                        {"NmpTtCap", &NmpTtCap, 0, 1},
        {"FutBest", &FutBest, 0, 1},                        {"RazorTtQuiet", &RazorTtQuiet, 0, 1},
        {"LmrCutNoTt", &LmrCutNoTt, 0, 2},                  {"LesserOrder", &LesserOrder, 0, 1},
        {"LesserOrderMult", &LesserOrderMult, 0, 60},       {"CapFut", &CapFut, 0, 1},
        {"CapFutBase", &CapFutBase, 0, 1000},               {"CapFutMult", &CapFutMult, 0, 1000},
        {"SmallPc", &SmallPc, 0, 1},                        {"SmallPcMargin", &SmallPcMargin, 50, 1500},
        {"PartialIter", &PartialIter, 0, 1},                {"PvPrune", &PvPrune, 0, 1},
        {"CountAll", &CountAll, 0, 1},                      {"HistAge", &HistAge, 0, 100},
        {"QsCount", &QsCount, 0, 16},                       {"OppWorse", &OppWorse, 0, 200},
        {"IirTt", &IirTt, 0, 16},                           {"LmrCont", &LmrCont, 0, 1},
        {"KillClear", &KillClear, 0, 1},                    {"PvHist", &PvHist, 0, 1},
        {"TtAge", &TtAge, 0, 1},                            {"HistMax", &HistMax, 500, 16384},
        {"HistMalus", &HistMalus, 0, 300},                  {"Optimism", &Optimism, 0, 100},
        {"NmpStatic", &NmpStatic, 0, 500},                  {"SingPv", &SingPv, 0, 500},
        {"SingTtPv", &SingTtPv, 0, 1},                      {"RazorMax", &RazorMax, 0, 32000},
    };
    return list;
}

bool set(const std::string& name, const std::string& value) {
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return s;
    };
    const std::string n = lower(name);
    for (const auto& p : params()) {
        if (lower(p.name) != n) continue;
        int v = std::stoi(value);
        *p.value = std::clamp(v, p.min, p.max);
        return true;
    }
    return false;
}

} // namespace rs::Tune

# SPRT results

| candidate | options | games | Elo | result | date |
|--|--|--|--|--|--|
| probcut | ProbCut=1 | 3698 | +12.7 +/- 8.0 | H1 (gain) | 2026-11-27 22:42 |
| singext2 | SingExt2=1 | 2734 | +15.6 +/- 9.3 | H1 (gain) | 2026-11-28 00:25 |
| corrhist | CorrHist=1 | 2240 | +19.1 +/- 10.2 | H1 (gain) | 2026-11-28 15:15 |
| corrhist_64 | CorrHist=1 CorrHistMax=64 | 3183 | +14.1 +/- 8.6 | H1 (gain) | 2026-11-28 17:14 |
| draw_jitter | DrawJitter=1 | 6700 | -2.8 +/- 5.9 | H0 (no gain) | 2026-11-29 17:29 |
| upcoming_rep | UpcomingRep=1 | 14095 | +5.1 +/- 4.1 | H1 (gain) | 2026-11-30 02:10 |
| corr_extra | CorrMinor=1 CorrNonPawn=1 CorrCont=1 | 20142 | +0.7 +/- 3.3 | H0 (no gain) | 2026-11-30 14:34 |
| checkext_limited | CheckExt=2 | 7210 | +7.0 +/- 5.5 | H1 (gain) | 2026-11-30 18:58 |
| histprune | HistPrune=1 | 9864 | -1.0 +/- 4.8 | H0 (no gain) | 2026-12-01 01:00 |
| caplmr | CapLmr=1 | 8431 | +6.6 +/- 5.2 | H1 (gain) | 2026-12-01 06:11 |
| quietsee | QuietSee=1 | 16422 | +4.6 +/- 3.7 | H1 (gain) | 2026-12-01 16:16 |
| tt_move_first | TtMoveFirst=1 | 3401 | -0.8 +/- 9.3 | stopped, no gain (cloud; 03.12 cloud run: 5544 games +4.3) | 2026-12-04 17:30 |
| tt_eval | TtEval=1 | 3481 | -6.0 +/- 9.3 | stopped, LLR -1.90 (cloud) | 2026-12-04 19:05 |
| lmr_tt_cap | LmrTtCap=1 | 2436 | +21.1 +/- 11.0 | H1 (gain), now default (cloud) | 2026-12-04 19:50 |
| net_all_512 | EvalFile=rs_lichess_all_512.rsnnue | 2617 | +20.7 +/- 10.9 | H1, now rsengine.rsnnue (cloud) | 2026-12-04 23:00 |
| net_threats | EvalFile=rs_lichess_all_512_threats.rsnnue | 866 | -55.8 +/- 19.8 | H0 (cloud, 1+0.01); at 20k nodes per move +60.8 +/- 30.5 over 300 games, so the loss is speed | 2026-12-06 14:50 |
| net_threats128 | EvalFile=rs_lichess_all_512_threats128.rsnnue | 1101 | -42.2 +/- 17.2 | H0 (cloud, 1+0.01); at 20k nodes per move +75.3 +/- 33.3 over 300 games; 68% of the speed | 2026-12-06 20:10 |
| net_threats128_5s | EvalFile=rs_lichess_all_512_threats128.rsnnue, 5+0.05 | 1014 | -31.6 +/- 16.6 | stopped, LLR -2.42 (cloud) | 2026-12-06 22:20 |
| checkext_max4 | CheckExtMax=4 (+ lone-king eval in the same build) | 4000 | +6.2 +/- 8.6 | inconclusive at the game limit (LLR +1.95 of 2.94, SPRT -3 3, LOS 92%), adopted as default (cloud, 1+0.01) | 2026-12-07 21:10 |
| nnue_only | EvalMode=NNUE (net rsengine.rsnnue) | 531 | -91.7 +/- 26.4 | H0 (cloud, 1+0.01); Hybrid stays | 2026-12-08 01:45 |
| eval_hist | EvalHist=1 | 5000 | +10.3 +/- 7.5 | inconclusive at the game limit (LLR +2.68 of 2.94, SPRT 0 5, LOS 99.6%), adopted as default (cloud, 1+0.01) | 2026-12-08 04:45 |
| lmr_deeper | LmrDeeper=1 (base: EvalHist on) | 5000 | -0.5 +/- 7.4 | inconclusive at the game limit (LLR -1.06), stays off (cloud, 1+0.01) | 2026-12-08 16:50 |
| improving4 | Improving4=1 (base: EvalHist on) | 5000 | +5.2 +/- 7.4 | inconclusive at the game limit (LLR +0.94, LOS 91.5%), adopted (cloud, 1+0.01) | 2026-12-08 19:15 |
| rfp_blend | RfpBlend=1 (base: EvalHist on) | 3916 | +13.0 +/- 8.3 | H1 (cloud, 1+0.01) | 2026-12-08 21:50 |
| cont4 | Cont4=1 (base: EvalHist on) | 5000 | +5.0 +/- 7.4 | inconclusive at the game limit (LLR +0.88, LOS 90.8%), stays off, retest on the new base (cloud, 1+0.01) | 2026-12-09 00:45 |
| combo_0812 | new defaults (EvalHist + RfpBlend + Improving4) vs the morning build (EvalHist only) | 1738 | +27.2 +/- 12.8 | H1 (cloud, 1+0.01) | 2026-12-09 01:45 |
| tt_pv | TtPv=1 | 541 | -36.7 +/- 23.1 | stopped, LLR -1.45 (cloud, 1+0.01); PV nodes were reduced two plies less (pv_node and the bit) | 2026-12-09 08:05 |
| tt_pv2 | TtPv=2 (only non-PV nodes) | 2221 | -9.1 +/- 11.1 | stopped, LOS 5.4%, LLR -1.82 (cloud, 1+0.01); stays off | 2026-12-09 08:55 |
| fh_blend | FhBlend=1 | 2571 | +3.2 +/- 10.2 | stopped, inconclusive (LOS 73%, cloud, 1+0.01); in the fh_prior combination | 2026-12-09 10:00 |
| prior_bonus | PriorBonus=1 | 2231 | +2.0 +/- 11.1 | stopped, inconclusive (LOS 64%, cloud, 1+0.01); in the fh_prior combination | 2026-12-09 11:00 |
| tt_cut_hist | TtCutHist=1 | 1486 | -2.8 +/- 13.8 | stopped, no sign of a gain (LOS 35%, cloud, 1+0.01); stays off | 2026-12-09 11:40 |
| fh_prior | FhBlend=1 PriorBonus=1 | 1864 | +1.1 +/- 12.3 | stopped, no gain together (LOS 57%, cloud, 1+0.01); both stay off | 2026-12-09 12:45 |
| threat_hist | ThreatHist=1 | 2206 | +2.7 +/- 11.3 | stopped, inconclusive (LOS 68%, cloud, 1+0.01); in the laptop queue as hist_combo | 2026-12-09 15:45 |
| pawn_hist | PawnHist=1 | 1567 | +0.7 +/- 13.6 | stopped, no sign of a gain at 1+0.01 (LOS 54%, cloud); in the laptop queue as hist_combo | 2026-12-09 16:20 |
| fut_hist | FutHist=1 (FutHistDiv 160) | 1968 | -1.6 +/- 11.9 | stopped, no gain (LOS 40%, cloud, 1+0.01); stays off, not queued | 2026-12-09 16:50 |
| net_threats128_fast | EvalFile=rs_lichess_all_512_threats128.rsnnue (faster threat code, same net as 06.12) | 3000 | +12.5 +/- 10.0 | inconclusive at the game limit (LLR +1.94, LOS 99.3%, cloud, 1+0.01); was -42.2 with the old code; laptop check queued | 2026-12-09 18:25 |
| threats512_vs_128 | EvalFile=threats512 vs EvalFile=threats128 (new code) | 445 | -64.0 +/- 26.3 | stopped, the full 512-column threat net is clearly worse (cloud, 1+0.01) | 2026-12-09 21:00 |
| nnueweight_85_t128 | threats128 net, NNUEWeight=85 vs 70 | 814 | -42.5 +/- 18.9 | stopped (LLR -2.47), worse; 70 stays (cloud, 1+0.01) | 2026-12-09 21:20 |
| nnueweight_60_t128 | threats128 net, NNUEWeight=60 vs 70 | 399 | +0.9 +/- 26.0 | stopped, no difference; 70 stays (cloud, 1+0.01) | 2026-12-09 21:30 |
| net_threats128_fast_3s | EvalFile=threats128 vs rsengine.rsnnue, new code, 3+0.03 | 1824 | +15.8 +/- 12.1 | stopped at the end of the day, LOS 99.5%, LLR +1.76 (cloud); laptop check at 10+0.1 still queued | 2026-12-09 23:05 |

## 10 December 2026 — self-play head tuning, QAT, output buckets (cloud, 1+0.01, SPRT [0, 5])
| candidate | vs | result | games | verdict |
|---|---|---|---|---|
| A: 8 buckets + QAT, heads only, 1.4M self-play | rsengine.rsnnue | +32.1 +- 14.0 | 1606 | H1 |
| B: 1 head + QAT, heads only, 1.4M self-play (`rs_selfplay_heads_qat.rsnnue`) | rsengine.rsnnue | +43.9 +- 16.7 | 1090 | H1 |
| A | B | -30.8 +- 19.2 | 781 | stopped (B better) |
| B | D (same, QAT off) | -4.2 +- 12.8 | 1747 | stopped: no effect (QAT now off by default) |
| T: threat128 + heads only, 1.4M self-play | B | +3.3 +- 26.7 | 425 | running (10 Dec afternoon) |

## 11 December 2026 — Kaggle GPU nets (11 h, 2 x T4, Lichess data only; cloud, 1+0.01, SPRT [0, 5])
Both nets came out with threat rows on all 512 neurons (bug in `gpu export`, fixed the same day), ~12% slower than threats128.
| candidate | vs | result | games | verdict |
|---|---|---|---|---|
| K_buckets: `run_buckets/best.rsnnue` (val 0.005775) | B (`rs_selfplay_heads_qat.rsnnue`) | -58.9 +- 29.6 | 387 | stopped, clearly worse |
| K_buckets | threats128 (its start net) | -23.3 +- 29.4 | 373 | stopped, no gain |
| K_full: `run_full/best.rsnnue` (val 0.005924) | threats128 (its start net) | +4.7 +- 29.5 | 372 | stopped, no gain |

## 22 December 2026: no best move in the TT after a fail-low (cloud, 1+0.01, SPRT [0, 5])
| candidate | options | games | Elo | result | date |
|---|---|---|---|---|---|
| faillow_tt | FailLowTt=1 | 1076 | +44.8 +/- 16.8 | H1 (gain), LLR +2.96; default since 22 Dec. Bench 46630 -> 37345 | 2026-12-22 00:23 |

The commentary plans and `UCI_LimitStrength` (`SearchOptions::independent_lines`) still search without it.

## 22 December 2026: soft time limit (cloud, 1+0.01, SPRT [0, 5])
| candidate | options | games | Elo | result | date |
|---|---|---|---|---|---|
| tm_sf | TmSf=1 | 189 | 0 wins, 1 draw, 188 losses | H0. It used only about 2 ms per move at this time control | 2026-12-22 |

## 22 December 2026: the first move of an expected fail-low node is a cut node (cloud, 1+0.01, SPRT [0, 5])
| candidate | options | games | Elo | result | date |
|---|---|---|---|---|---|
| cutfirst | CutFirst=1 | 5496 | +10.4 +/- 7.2 | H1 (gain), LLR +2.95; default since 22 Dec. Bench 37345 -> 37315, bench 13 3000930 -> 2249814 | 2026-12-22 |

The commentary plans and `UCI_LimitStrength` search without it, as with FailLowTt.

## 22 December 2026: both changes at 10+0.1 (cloud, fixed 400 games)
| candidate | options | games | Elo | result | date |
|---|---|---|---|---|---|
| default | against FailLowTt=0 CutFirst=0 | 400 | +41.0 +/- 24.2 | +124 =199 -77 (two of the losses on time; the probable cause, the KBNK table being built on the clock, is fixed in 1.0.0), the gain holds at the longer time control | 2026-12-22 |

## 23 December 2026: history bonus and IIR (cloud, 1+0.01, SPRT [0, 5], stopped early)
| candidate | options | games | Elo | result | date |
|---|---|---|---|---|---|
| hist_cap | HistBonusCap=1200 (the bonus depth^2 * 16 ends there; code removed again) | 1540 | -5.4 +/- 13.5 | stopped, no sign of a gain, LLR -0.84 | 2026-12-23 |
| iir6 | IirDepth=6 (default 4) | 1521 | +0.5 +/- 13.6 | stopped, no sign of a gain, LLR -0.21 | 2026-12-23 |

## 23 December 2026: three search changes (four GitHub machines, 1+0.01, fixed 12000 games each)
Against f9476d8 with the options off. Elo by pairs of games.
| candidate | options | games | Elo | result | date |
|---|---|---|---|---|---|
| ldprune | LdPrune=1 | 12000 | +23.0 +/- 4.8 | gain, LLR +16.70; default since 23 Dec | 2026-12-23 |
| lmrchecks | LmrChecks=1 | 12000 | +16.7 +/- 4.7 | gain, LLR +11.63; default since 23 Dec | 2026-12-23 |
| ttcutnode | TtCutNode=1 (a TT cutoff up to depth 5 had to agree with the expected node type; code removed again) | 12000 | -2.9 +/- 4.7 | no gain, LLR -4.42 | 2026-12-23 |
| nmpguard | NmpGuard=1, both sides with LdPrune=1 LmrChecks=1 | 12000 | +2.8 +/- 4.2 | not clear, LLR +0.21; stays off | 2026-12-23 |
| ttrule50 | TtRule50=1, against 2.2.0 | 12000 | +0.5 +/- 4.3 | no gain; stays off | 2026-12-23 |
| cont4_retest | Cont4=1, against 2.2.0 | 12000 | +2.5 +/- 4.6 | not clear; stays off | 2026-12-23 |
| asp_dyn | AspDyn=1, against 2.2.0 | 12000 | +11.4 +/- 4.6 | gain; default since 23 Dec (bench 13 1852651 -> 1398601) | 2026-12-23 |
| low_ply | LowPlyHist=1, against 2.2.0 | 12000 | -1.4 +/- 4.7 | no gain; stays off | 2026-12-23 |
| cut_cnt | CutCnt=1, against c0b0a41 | 12000 | +3.1 +/- 4.6 | no clear gain; stays off | 2026-12-23 |
| chk_order | ChkOrder=1, against c0b0a41 | 12000 | -18.2 +/- 4.8 | loss; stays off | 2026-12-23 |
| alpha_red | AlphaRed=1, against 0ce33dc | 12000 | -0.2 +/- 4.8 | no gain; stays off | 2026-12-23 |
| qs_blend | QsBlend=1, against 0ce33dc | 12000 | -1.2 +/- 4.7 | no gain; stays off | 2026-12-23 |
| lmr_drop | LmrDrop=1, against 0ce33dc | 12000 | +9.1 +/- 4.7 | default since 2.4.0 | 2026-12-23 |
| hindsight | Hindsight=1, against 350a50a | 12000 | -8.7 +/- 4.6 | loses; removed from the code | 2026-12-23 |
| corr_lmr | CorrLmr=1, against 350a50a | 12000 | -1.8 +/- 4.7 | no gain; stays off | 2026-12-23 |
| sing_triple | SingTriple=1, against 930d61d | 12000 | -5.4 +/- 4.4 | loses; stays off | 2026-12-23 |
| cont4_6 | Cont4=1 Cont6=1, against 930d61d | 12000 | +2.5 +/- 4.5 | no clear gain; stays off | 2026-12-23 |
| lmp_deep | LmpDeep=1, against 4e5aa58 | 12000 | +0.8 +/- 4.6 | no gain; stays off | 2026-12-23 |
| probcut_guard | ProbCutGuard=1, against 4e5aa58 | 12000 | -0.9 +/- 4.5 | no gain; stays off | 2026-12-23 |
| tune_3 | the averages of the third tuning run (18 values, with HistBonusMult and CorrHistMax), against c5ea8d0 | 12000 | +14.2 +/- 4.6 | gain; default since 2.5.0. The commentary and `UCI_LimitStrength` keep the old values | 2026-12-23 |
| lesser_order | LesserOrder=1, against c5ea8d0 | 12000 | +9.0 +/- 4.6 | gain; default since 2.5.0 | 2026-12-23 |
| qs_tt_eval | QsTtEval=1, against c5ea8d0 | 12000 | +8.4 +/- 4.5 | gain; default since 2.5.0 | 2026-12-23 |
| nmp_tt_cap | NmpTtCap=1, against c5ea8d0 | 12000 | +4.5 +/- 4.6 | not clear; stays off, to be measured again with QsEvade | 2026-12-23 |
| qs_evade | QsEvade=1, against c5ea8d0 | 12000 | +3.6 +/- 4.6 | not clear; stays off, see nmp_tt_cap | 2026-12-23 |
| lmr_cut_no_tt | LmrCutNoTt=1, against 471c701 | 12000 | -1.2 +/- 4.5 | no gain; stays off | 2026-12-23 |
| fut_best | FutBest=1, against 471c701 | 12000 | -7.2 +/- 4.5 | loses; stays off | 2026-12-23 |
| small_pc | SmallPc=1, against 471c701 | 12000 | -12.7 +/- 4.5 | loses; stays off | 2026-12-23 |
| razor_tt_quiet | RazorTtQuiet=1, against 471c701 | 12000 | -1.9 +/- 4.1 | no gain; stays off | 2026-12-23 |
| cap_fut | CapFut=1, against 471c701 | 12000 | +3.2 +/- 4.3 | not clear; stays off | 2026-12-23 |
| qs_evade + nmp_tt_cap | QsEvade=1 NmpTtCap=1, against 471c701 | 12000 | +2.3 +/- 4.5 | not clear together either; both stay off | 2026-12-23 |
| partial_iter | PartialIter=1, against ac531be | 12000 | +3.9 +/- 3.9 | not clear; stays off | 2026-12-23 |
| count_all | CountAll=1, against ac531be | 12000 | +1.7 +/- 4.5 | no clear gain; stays off | 2026-12-23 |
| lmr_cont | LmrCont=1, against ac531be | 12000 | +2.9 +/- 4.4 | not clear; stays off | 2026-12-23 |
| pv_prune | PvPrune=1, against ac531be | 12000 | -1.7 +/- 4.5 | no gain; stays off | 2026-12-23 |
| qs_count | QsCount=2, against 3c3ef69 | 12000 | -1.1 +/- 4.4 | no gain; stays off | 2026-12-23 |
| pv_hist | PvHist=1, against ad7914f | 12000 | +3.9 +/- 4.5 | not clear; stays off | 2026-12-23 |
| small_gains | PartialIter, CountAll, LmrCont, CapFut, QsEvade and NmpTtCap together at 3+0.03, against 3c3ef69 | 6400 | +9.8 +/- 5.7 | gain; default since 2.7.0 | 2026-12-23 |
| tune_4 | the averages of the fourth tuning run (19 values, with LesserOrderMult) at 3+0.03, against ad7914f | 6400 | +11.9 +/- 5.5 | gain; default since 2.7.0, bench with small_gains 26182 -> 23888, bench 13 1009272 -> 843224. The commentary and `UCI_LimitStrength` keep the old values | 2026-12-23 |
| v270 | all new defaults of 2.7.0 together (tune_4 and small_gains) at 10+0.1, against ad7914f | 3200 | +18.0 +/- 7.3 | confirmed at the longer time control | 2026-12-24 |
| kill_clear | KillClear=1, against ad7914f | 12000 | +3.0 +/- 4.4 | not clear; stays off | 2026-12-24 |
| opp_worse | OppWorse=33, against 9dc38cd | 12000 | +2.3 +/- 4.4 | not clear; stays off | 2026-12-24 |
| iir_tt | IirTt=4, against 9dc38cd | 12000 | +0.7 +/- 4.4 | no gain; stays off | 2026-12-24 |
| hist_age | HistAge=75, against 51381ac | 12000 | -5.7 +/- 4.5 | loses; stays at 100 | 2026-12-24 |
| tt_age | TtAge=1, against 51381ac | 12000 | +0.8 +/- 4.0 | no gain; stays off | 2026-12-24 |
| small_gains_2 | PvHist=1 KillClear=1 OppWorse=33 together at 3+0.03, against 51381ac | 6400 | +4.3 +/- 5.7 | not clear; all three stay off | 2026-12-24 |
| version 2.5.0 | 471c701 against v2.4.0 at 10+0.1 | 2400 | +4.6 +/- 8.1 | the gains at 1+0.01 (+14.2, +9.0, +8.4 one by one) are not clear at the longer time control | 2026-12-23 |
| version 2.4.0 | 930d61d against v2.3.0 at 10+0.1 | 2400 | +40.4 +/- 8.9 | all changes of 2.4.0 together, speed included | 2026-12-23 |
| tune_2 | the averages of the second tuning run (16 values: margins, LmrBase, LmrDiv, AspDelta), against 0ce33dc | 12000 | +10.4 +/- 4.6 | gain; defaults since 23 Dec, bench 37636 -> 29357, bench 13 1398601 -> 968667. The commentary and `UCI_LimitStrength` keep the old values | 2026-12-23 |
| ldprune + lmrchecks | LdPrune=1 LmrChecks=1 at 10+0.1 | 1600 | +27.2 +/- 11.0 | the gain holds at the longer time control, no loss on time | 2026-12-23 |
| low_ply_2 | LowPlyHist=1 at 3+0.03, against c5affd2 (2.8.1) | 6400 | -2.9 +/- 6.0 | no gain, LLR -2.94; stays off | 2026-12-24 |
| lmr_fine | LmrFine=1, against 2.9.1 | 12000 | +7.7 +/- 4.6 | gain at 1+0.01, but not at 3+0.03 (next lines) | 2026-12-25 |
| sing_neg | SingNeg=2, against 2.9.1 | 12000 | +8.2 +/- 4.6 | gain at 1+0.01, but not at 3+0.03 (next lines) | 2026-12-25 |
| lmr_fine + sing_neg | LmrFine=1 SingNeg=2 together at 3+0.03, against 2.9.1 | 6400 | +0.4 +/- 5.9 | no gain at the longer time control | 2026-12-25 |
| lmr_fine + sing_neg | the same at 10+0.1 | 3200 | -1.5 +/- 8.0 | no gain | 2026-12-25 |
| lmr_fine | LmrFine=1 at 3+0.03, against 2.9.1 | 12000 | -4.2 +/- 4.3 | no gain, LLR -6.92; taken out of the code | 2026-12-25 |
| sing_neg | SingNeg=2 at 3+0.03, against 2.9.1 | 12000 | -2.3 +/- 4.3 | no gain, LLR -4.94; taken out of the code | 2026-12-25 |
| tm_change | more time for a move while the best root move keeps changing (TmChange=100 TmChangeBase=92) at 3+0.03, against 2.9.1 | 6400 | -3.4 +/- 6.1 | no gain; taken out of the code | 2026-12-25 |
| net rs_sp45_heads | output layers trained on 45.6M positions of rsengine's own games, one head, QAT, at 3+0.03, against 2.9.1 | 6400 | +50.7 +/- 6.5 | gain | 2026-12-25 |
| net rs_sp45_heads8 | the same with eight heads by material at 3+0.03, against 2.9.1 | 6400 | +55.4 +/- 6.5 | gain, LLR +24.95 | 2026-12-25 |
| net rs_sp45_heads8 | the same at 10+0.1, against 2.10.0 | 4000 | +46.0 +/- 7.8 | gain, LLR +14.20; default since 2.12.0, bench 23888 -> 25767 | 2026-12-26 |
| net_scale | the output of the new net at 80 percent in the search, at 3+0.03 | 8000 | -7.9 +/- 5.1 | loses; the search keeps the full numbers, only the shown scores are scaled (ShownScale=86) | 2026-12-26 |
| net_scale_115 | the output of the new net at 115 percent in the search, at 3+0.03 | 6400 | +0.3 +/- 5.8 | no difference; 100 stays | 2026-12-26 |
| nnueweight_85 | new net, NNUEWeight=85 vs 70, at 3+0.03 | 6400 | -1.2 +/- 6.0 | no difference; 70 stays | 2026-12-26 |
| net rs_sp45_full | the whole net trained further on the 45.6M positions (one epoch, lr 0.002, QAT; the next two epochs overfitted), at 3+0.03, against 2.12.0 | 6400 | +10.8 +/- 6.2 | gain, LLR +4.21; much more with a falling learning rate, see below | 2026-12-26 |
| net rs_sp45_threats128 | the same with threat inputs for 128 neurons, at 3+0.03, against 2.12.0 | 6400 | -40.2 +/- 6.3 | loses: a lower loss (0.00849 against 0.00855) does not pay for the slower evaluation | 2026-12-26 |
| net rs_sp93_heads8 | the output layers trained further on 92.8M positions of the new net's own games (lr 0.003, 2 epochs, QAT), at 3+0.03, against 2.12.0 | 6400 | -11.3 +/- 5.9 | loses, although the loss fell from 0.00971 to 0.00934 | 2026-12-26 |
| net rs_sp45_full_e1 | the whole net on the 45.6M positions with a falling learning rate: 1 epoch, 0.002 -> 0.0001, QAT, at 3+0.03, against 2.12.0 | 6400 | +35.6 +/- 6.0 | gain, LLR +18.09 | 2026-12-26 |
| net rs_sp45_full_e2 | the same with 2 epochs, 0.001 -> 0.0001 | 6400 | +39.5 +/- 6.0 | gain, LLR +20.39 | 2026-12-26 |
| net rs_sp45_full_e1_l50 | 1 epoch, 0.002 -> 0.0001, half of the target is the result of the game (eval_lambda 0.5) | 6400 | +36.2 +/- 6.2 | gain, LLR +17.17 | 2026-12-26 |
| net rs_sp45_full_e2 | the same net at 10+0.1, against 2.12.0 | 4000 | +25.1 +/- 7.1 | gain, LLR +8.72 | 2026-12-26 |
| net rs_sp138_full | the whole net on 138.4M positions, 2 epochs, 0.002 -> 0.0001, QAT, at 3+0.03, against 2.12.0 | 6400 | +49.6 +/- 6.2 | gain, LLR +24.17; default since 2.13.0 | 2026-12-26 |
| spsa_1 | the 18 values of the tuning below, on rs_sp45_full_e2, at 3+0.03 | 6400 | +6.3 +/- 5.7 | gain, LLR +2.22; default since 2.13.0, bench 25767 -> 27598 with the net | 2026-12-26 |
| net + spsa_1 | rs_sp138_full and the 18 values together, at 10+0.1, against 2.12.0 | 4000 | +42.1 +/- 7.3 | gain, LLR +14.54 | 2026-12-26 |
| nnue_only | EvalMode=NNUE against Hybrid with rs_sp138_full, at 3+0.03 | 6400 | +56.7 +/- 6.1 | gain, LLR +29.41; the net alone is the default since 2.13.0, bench 27598 -> 23235, ShownScale 81 -> 72 | 2026-12-26 |
| v2130 | the net, the tuned values and the net alone together, at 10+0.1, against 2.12.0 | 4000 | +97.1 +/- 7.6 | gain, LLR +35.45 | 2026-12-26 |
| corr_tables | CorrMinor=1 CorrNonPawn=1 CorrCont=1 with the net alone, at 3+0.03 | 6400 | +0.4 +/- 5.7 | no gain; stays off | 2026-12-26 |
| corr_raw | the correction history learns from the uncorrected eval, so that it reaches the whole error instead of half of it, at 3+0.03 | 6400 | -10.3 +/- 5.7 | loses; taken out of the code | 2026-12-26 |
| mat_scale | MatScale=15: the net counts 8% more with all pieces on the board and up to 15% less with few, at 3+0.03 | 6400 | +6.6 +/- 5.6 | gain, LLR +2.47 | 2026-12-26 |
| mat_scale_30 | MatScale=30 against MatScale=15, at 3+0.03 | 6400 | +10.9 +/- 5.5 | gain, LLR +5.31 | 2026-12-26 |
| check_ext_0 | CheckExt=0, no extension for a side in check, at 3+0.03 | 6400 | +14.0 +/- 5.7 | gain, LLR +6.80; the extension is taken out of the code. Together with mat_scale_50 and spsa_2: bench 23235 -> 15232 | 2026-12-26 |
| nmp_base | NmpBase=4, at 3+0.03 | 6400 | +2.3 +/- 5.7 | not clear; stays at 3 | 2026-12-26 |
| rfp_depth | RfpDepth=10, at 3+0.03 | 6400 | -4.6 +/- 5.7 | no gain; stays at 7 | 2026-12-26 |
| mat_scale_50 | MatScale=50 against MatScale=30, both with CheckExt=0, at 3+0.03 | 6400 | +5.7 +/- 5.6 | gain, LLR +1.94 | 2026-12-26 |
| spsa_2 | the 20 values of the second tuning below, both sides with MatScale=30 CheckExt=0, at 3+0.03 | 6400 | +11.3 +/- 5.8 | gain, LLR +5.11 | 2026-12-26 |
| r50_from_0 | R50From=0: the score shrinks from the first quiet move on, at 3+0.03 | 6400 | +1.2 +/- 5.8 | no difference; stays as it is | 2026-12-26 |
| sing_depth_6 | SingDepth=6, at 3+0.03 | 6400 | -0.0 +/- 5.7 | no difference; stays as it is | 2026-12-26 |
| int8_rows | the net's first layer also in 8-bit numbers for the updates (3318353), against 33b0903 at 3+0.03 | 6400 | -0.9 +/- 5.7 | no difference; taken out again, because the wider nets did not win either | 2026-12-26 |
| mat_scale_75 | MatScale=75 against 50, at 3+0.03 | 6400 | -11.3 +/- 5.8 | loses; stays at 50 | 2026-12-26 |
| hist_combo | ThreatHist=1 PawnHist=1, at 3+0.03 | 6400 | +4.9 +/- 5.7 | not clear; a longer match follows | 2026-12-26 |
| lazy_quiets | quiet moves get their scores only when they are needed (bb0017e, about 3% faster), against 2989c00 at 3+0.03 | 6400 | +0.9 +/- 5.7 | not clear; a longer match follows | 2026-12-26 |
| hist_max | HistMax=3000, at 3+0.03 | 6400 | +1.2 +/- 5.7 | no difference; stays off | 2026-12-26 |
| hist_malus_70 | HistMalus=70, at 3+0.03 | 6400 | -5.7 +/- 5.7 | loses; the other direction (140) follows | 2026-12-26 |
| optimism | Optimism=12, at 3+0.03 | 6400 | -3.7 +/- 5.7 | no gain; stays off | 2026-12-26 |
| nmp_static | NmpStatic=60, at 3+0.03 | 6400 | +2.3 +/- 5.7 | not clear; stays off | 2026-12-26 |
| sing_pv | SingPv=60, at 3+0.03 | 6400 | -0.3 +/- 5.5 | no difference; stays off | 2026-12-26 |
| sing_tt_pv | SingTtPv=1, at 3+0.03 | 6400 | -2.2 +/- 5.7 | no gain; stays off | 2026-12-27 |
| hist_malus_140 | HistMalus=140, at 3+0.03 | 6400 | -1.2 +/- 5.7 | no gain; stays at 100 | 2026-12-27 |
| hist_combo_long | ThreatHist=1 PawnHist=1, at 3+0.03 | 19200 | +6.3 +/- 3.3 | on by default | 2026-12-27 |
| lazy_quiets_long | quiet moves get their scores only when they are needed (bb0017e), against 2989c00 at 3+0.03 | 19200 | +5.4 +/- 3.3 | stays | 2026-12-27 |
| net_sp259 | the net rs_sp259_full_qat (see NETS.md) against rs_sp138_full_qat, at 3+0.03 | 6400 | +53.5 +/- 6.2 | new default net | 2026-12-27 |
| small_gains_3 | PvHist=1 KillClear=1 OppWorse=33 together at 3+0.03 | 19200 | -4.0 +/- 3.2 | loses; all three stay off | 2026-12-27 |
| small_gains_4 | NmpGuard=1 CutCnt=1 Cont4=1 FhBlend=1 together at 3+0.03 | 19200 | -7.6 +/- 3.2 | loses; all four stay off | 2026-12-27 |
| small_gains_5 | NmpStatic=60 PriorBonus=1 together at 3+0.03 | 19200 | +4.1 +/- 3.2 | both on by default | 2026-12-27 |
| net_sp366 | the net rs_sp366_sq_qat (see NETS.md) against rs_sp259_full_qat, at 3+0.03 | 6400 | +41.0 +/- 5.9 | new default net | 2026-12-27 |
| v2140 | everything since 2.13.0 together, at 10+0.1, against 2.13.0 | 4000 | +119.6 +/- 7.9 | gain, LLR +43.33 | 2026-12-27 |

The last three candidates: LmrFine added up the parts of the late move reduction in 1/1024 of a ply and rounded once at
the end, SingNeg took two plies instead of one off a TT move that is not singular where the node is expected to fail
high, TmChange gave a move more time while the best root move kept changing. The code is in commit b8a2cc4. A gain of
about 8 Elo at 1+0.01 was gone at 3+0.03, so a candidate for the search now has to win at 3+0.03 as well.

Both new defaults together: bench 37315 -> 36710, bench 13 2249814 -> 1852651. The commentary and `UCI_LimitStrength`
search without them, as with FailLowTt and CutFirst.

## 23 December 2026: SPSA tuning of 13 search values (four GitHub machines, 1+0.01, 5000 pairs each)
The four machines ended close to the values they started from (RazorBase 220 -> 213, LmrDiv 225 -> 220, the others within
2 %), so no match was played and the defaults stay. With 5000 pairs the learning rate of 0.002 is too low to move far:
the next run uses 0.01 and adds LdFutBase, LdFutMult and QuietSeeMult, which came with LdPrune.

## 26 December 2026: SPSA tuning of the search for the new nets
The average of four GitHub machines (Actions run 51881085531), started from the defaults of 2.12.0: RfpMargin 89 -> 84, FutBase 107 -> 104, FutMult 111 -> 109,
RazorBase 154 -> 135, RazorMult 120 -> 117, NmpEvalDiv 200 -> 203, LmrBase 108 -> 106, LmrHistDiv 9216 -> 9343,
QsDeltaMargin 287 -> 316, ProbCutMargin 222 -> 218, LdFutBase 103 -> 104, LdFutMult 114 -> 113, QuietSeeMult 24 -> 22,
HistBonusMult 26 -> 29, CorrHistMax 60 -> 58, LesserOrderMult 20 -> 18, CapFutBase 200 -> 210, CapFutMult 200 -> 205.
SeeCapMargin, LmrDiv and AspDelta stayed where they were.

The second tuning on the same day, for the net alone (EvalMode=NNUE, rs_sp138_full; average of four machines, Actions run
51965391563): RfpMargin 84 -> 87, FutBase 104 -> 102, FutMult 109 -> 106, RazorBase 135 -> 125, RazorMult 117 -> 95,
NmpEvalDiv 203 -> 192, SeeCapMargin 44 -> 43, LmrDiv 181 -> 182, LmrHistDiv 9343 -> 9276, AspDelta 19 -> 20,
QsDeltaMargin 316 -> 366, ProbCutMargin 218 -> 227, LdFutBase 104 -> 107, LdFutMult 113 -> 109, QuietSeeMult 22 -> 21,
HistBonusMult 29 -> 31, CorrHistMax 58 -> 57, LesserOrderMult 18 -> 22, CapFutBase 210 -> 204, CapFutMult 205 -> 219.

## 24 December 2026: SPSA tuning of the time management (four GitHub machines, 2+0.02, 5000 pairs each)
Ten numbers (`spsa_time.txt`), the average of the four machines: TmMoves 45 -> 39, TmMovesMin 20 -> 15, TmInc 75 -> 84,
TmHard 300 -> 387, TmStabBase 115 -> 131, TmStabStep 80 -> 79, TmStabMin 65 -> 67, TmFallDiv 150 -> 144,
TmEffortBase 50 -> 53, TmEffortMult 160 -> 161. The engine thinks longer early in the game and when the best move changes.
Against 425fbef with the old numbers, Elo by pairs of games. No game was lost on time.
| candidate | time control | games | Elo | result | date |
|---|---|---|---|---|---|
| spsa_time | 3+0.03 | 6400 | +23.7 +/- 5.5 | gain | 2026-12-24 |
| spsa_time | 10+0.1 | 3200 | +20.8 +/- 7.2 | gain; default since 24 Dec | 2026-12-24 |

## 24 and 25 December 2026: several threads (four GitHub machines, one game at a time on 4 cores)
| candidate | time control | games | Elo | result | date |
|---|---|---|---|---|---|
| threads4 | Threads=4 against Threads=1, 10+0.1 | 480 | +91.1 +/- 18.9 | the app keeps half the cores as its default | 2026-12-24 |
| smp_vote | SmpVote=1 against 0, Threads=4, 3+0.03 | 6000 | -1.2 +/- 5.8 | no difference; stays on | 2026-12-25 |

## 23 December 2026: the playing levels (UCI_Elo) against Stockfish 16
rsengine with a level of the old scale against Stockfish 16 (Ubuntu package) with `UCI_Elo`, 1+0.01 to 8+0.08, book off,
`match.py`. The levels below 800 were an extension for this test: 1 ply, more root lines, a wider window, more noise.

| old level | opponent | games | Elo difference | plays like |
|---|---|---|---|---|
| -800 | old -400 | 300 | -150 +/- 43 | 630 |
| -400 | old 0 | 300 | -173 +/- 44 | 780 |
| 0 | old 400 | 300 | -135 +/- 42 | 955 |
| 400 | 1320 | 300 | -232 +/- 48 | 1090 |
| 600 | 1320 | 300 | -96 +/- 41 | 1225 |
| 800 | 1500 | 300 | -17 +/- 39 | 1480 |
| 1000 | 1700 | 200 | -45 +/- 47 | 1655 |
| 1200 | 1900 | 200 | +58 +/- 47 | 1960 |
| 1400 | 2100 | 200 | +49 +/- 48 | 2150 |
| 1600 | 2250 | 200 | +37 +/- 47 | 2290 |
| 1800 | 2500 | 160 | +61 +/- 52 | 2560 |

Old level 2000 gave no usable point: 28 wins and 2 losses against 2500, but 25 wins, 7 draws and 35 losses against 2700
(both stopped early). At the top the steps of Stockfish's levels are uneven, so 2400 to 2600 are the least certain.

The new scale, checked against the level of the same number:

| level | games | Elo difference |
|---|---|---|
| 1320 | 200 | -53 +/- 48 |
| 1600 | 200 | -5 +/- 47 |
| 2000 | 200 | -69 +/- 48 |
| 2400 | 160 | -46 +/- 52 |

Neighbouring new levels against each other, 200 games each: 800 against 600 +171 +/- 54, 1000 against 800 +238 +/- 59,
1200 against 1000 +115 +/- 50.

26 December 2026: the same levels of 2.13.0 (new net, the net alone) against those of 2.11.0, 8+0.08, book off. The scale
stays as it is.

| level | games | Elo difference |
|---|---|---|
| 600 | 1000 | -59 +/- 21 |
| 955 | 1000 | -36 +/- 21 |
| 1225 | 1000 | -21 +/- 21 |
| 1480 | 1000 | +13 +/- 21 |
| 1655 | 1000 | -10 +/- 21 |
| 1960 | 1000 | -5 +/- 20 |
| 2150 | 600 | -21 +/- 26 |
| 2290 | 600 | -4 +/- 26 |
| 2560 | 600 | +2 +/- 26 |

27 December 2026: the levels of 2.14.0 (net rs_sp366_sq) against those of 2.11.0, 8+0.08, book off. The scale stays as
it is.

| level | games | Elo difference |
|---|---|---|
| 600 | 600 | -42 +/- 28 |
| 1225 | 600 | -11 +/- 27 |
| 1655 | 600 | +16 +/- 27 |
| 2150 | 600 | 0 +/- 26 |
| 2560 | 600 | +23 +/- 26 |

## 1 January 2027: short mates that were missed (one machine, 4 cores)
Razoring sent a node in the last three plies straight to the quiescence search, which sees no quiet moves. A side that
was far ahead has a high alpha there, so its quiet mating moves were never tried. `RazorMax` turns razoring off where
alpha is further than that from 0. Mates found: 1,200 random mates in 2 or 3 at 100,000 nodes, 172 mates in 2 to 6 from
real games at 300,000 nodes, 324 hard ones at 50,000 nodes.
| RazorMax | random | real games | hard |
|---|---|---|---|
| 32000 (off, as before) | 1190 | 159 | 272 |
| 2500 | 1194 | 161 | |
| **1500** | 1198 | 165 | 290 |
| 1000 | 1197 | 164 | |
| 700 | 1199 | 168 | 292 |

| candidate | vs | test | result |
|---|---|---|---|
| 700 | 32000 | 0.5+0.005, 282 games | -13.6 +- 29.6, stopped for the narrower limit |
| 1500 | 32000 | 0.5+0.005, 939 games | -8.9 +- 16.4, stopped for the test below |
| 1500 | 32000 | 6,000 nodes a move, 1,559 openings with both colours | +0.7 +- 1.9; 419 pairs had the same moves, 54 another result (30 better, 24 worse) |

At a fixed number of nodes both settings play the same moves until the limit matters, so the error is much smaller.

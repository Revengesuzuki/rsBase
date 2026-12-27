# rsengine nets

Every `.rsnnue` file that has been used or tested, where its data came from, and how it was measured.
Newest first. The default net is `rsengine.rsnnue`; the engine loads it from its own folder on start.

## Where the weights come from

The first nets were trained on the Lichess evaluation database (<https://database.lichess.org/#evals>, CC0).
Lichess describes those evaluations as positions "evaluated with Stockfish", so the labels of the first generation are
Stockfish's output, even though the file itself is Lichess's and public domain. Every later net in this list starts
from one of those weights. The self-play nets (B, `rs_sp36_*`, `rs_sp45_*`, `rs_sp93_*`, `rs_sp138_*`, `rs_sp259_*`, `rs_sp366_*`) were then trained further on positions scored
by rsengine's own search. The default has been one of them since 26 December 2026. In version 2.14.0 all its layers were
trained further, last on 366 million positions of rsengine's own games, but it still grew out of the Lichess net.

There is no net trained from rsengine's own data only (generation 0 labelled by the classical evaluation, then
self-play), and none is in training. Each generation needs 100 million positions or more. A two-core machine labels
about 180 positions per second and thread, so one generation takes over three days there without a break, and then
training on a GPU, which the development machine does not have, and matches. Several generations are needed
before such a net could match the default, and it cannot be ready by the end of development, on 20 January 2027. So the
work was not started (decided on 25 December 2026).

## Acceptance rule

A net replaces the default only after an SPRT win: H1 with bounds [0, 5] Elo (or [-5, 0] for a same-strength
replacement), alpha = beta = 0.05, LLR ±2.94, `tools/match.py --sprt 0 5`. The bench signature is written down and
the engine is checked with a 4 GB hash. The old default is renamed, never deleted.

## Default

| File | SHA-256 (first 16) | Since |
|---|---|---|
| `rsengine.rsnnue` = copy of `rs_sp366_sq_qat.rsnnue` | `523b651d1b764ffe` | 27 Dec 2026, version 2.14.0 |
| before: `rs_sp138_full_qat.rsnnue` | `30bd32a65b9b9a8a` | 26 Dec 2026, version 2.13.0 |
| before: `rs_sp45_heads8_qat.rsnnue` | `581db05be57c4686` | 26 Dec 2026, version 2.12.0 |
| before: `rs_lichess_all_512.rsnnue` | `34884b0cc9b1e336` | 4 Dec 2026, up to version 2.11.0 |

The nets before are `engine/rsengine.rsnnue` of the tags [v2.13.0](https://github.com/Revengesuzuki/rsBase/tree/v2.13.0/engine),
[v2.12.0](https://github.com/Revengesuzuki/rsBase/tree/v2.12.0/engine)
and [v2.11.0](https://github.com/Revengesuzuki/rsBase/tree/v2.11.0/engine).

`bench` with the defaults: 14119 nodes since version 2.14.0 (23235 in 2.13.0, 25767 in 2.12.0, 23888 from 2.8.0 to 2.11.0). The number changes with the
search too; its changes are in `tools/sprt_results.md`.

**Scale.** A net can be stronger and still give larger numbers for the same position. The win/draw/loss model, the
words of the commentary and the numbers in the app were set with the net before, so the scores that leave the search are
multiplied by `ShownScale` in `src/search/tune.cpp` (80 percent for the present net, whose scores in searches of 900 positions
from master games were about a quarter larger than those of the net of 2.11.0). The search itself works with the full numbers: shrinking the
output of the net to 80 percent cost 7.9 ± 5.1 Elo in 8000 games. Check the scale again for every new net.

## All nets

| Net | Width | Data | Start | Training | Result | SHA-256 (first 16) |
|---|---|---|---|---|---|---|
| `rs_sp366_sq_qat.rsnnue` | 512, 8 heads, squares | 365.7M self-play positions (3,915,084 games: runs 51847095130, 51916959627 and 51993489539) | `rs_sp259_full_qat` | whole net, QAT, lr 0.02 falling to 0.0001, 3 epochs, `squares`; val 0.00780 → 0.00748 | vs `rs_sp259_full_qat`: **+41.0 ± 5.9, 6400 games** (3+0.03) | `523b651d1b764ffe` |
| `rs_sp366_sq_lr01_qat.rsnnue` | 512, 8 heads, squares | same 365.7M positions | `rs_sp259_full_qat` | lr 0.01 falling to 0.0001, 3 epochs, `squares`; val 0.00752 | vs `rs_sp259_full_qat`: +33.6 ± 5.9, 6400 games (3+0.03) | |
| `rs_sp366_lr01_qat.rsnnue` | 512, 8 heads | same 365.7M positions | `rs_sp259_full_qat` | lr 0.01 falling to 0.0001, 3 epochs; val 0.00754 | vs `rs_sp259_full_qat`: +32.6 ± 5.8, 6400 games (3+0.03) | |
| `rs_sp366_l09_qat.rsnnue` | 512, 8 heads | same 365.7M positions | `rs_sp259_full_qat` | as before with `eval_lambda 0.9` | vs `rs_sp259_full_qat`: +25.3 ± 5.7, 6400 games (3+0.03) | |
| `rs_sp366_l06_qat.rsnnue` | 512, 8 heads | same 365.7M positions | `rs_sp259_full_qat` | as before with `eval_lambda 0.6` | vs `rs_sp259_full_qat`: +7.8 ± 5.9, 6400 games (3+0.03) | |
| `rs_sp259_full_qat.rsnnue` | 512, 8 heads | 259.2M self-play positions (2,830,980 games: the 138.4M of `rs_sp138_full_qat` and those of run 51916959627) | `rs_sp138_full_qat` | whole net, QAT, lr 0.01 falling to 0.0001, 4 epochs; val 0.00789 → 0.00750 | vs `rs_sp138_full_qat`: **+53.5 ± 6.2, 6400 games** (3+0.03) | `29c234e44094a8bc` |
| `rs_sp259_lr03_qat.rsnnue` | 512, 8 heads | same 259.2M positions | `rs_sp138_full_qat` | lr 0.03 falling to 0.0002, 4 epochs; val 0.00748 | vs `rs_sp138_full_qat`: +52.6 ± 6.3, 6400 games (3+0.03) | |
| `rs_sp259_lr004_qat.rsnnue` | 512, 8 heads | same 259.2M positions | `rs_sp138_full_qat` | lr 0.004 falling to 0.0001, 4 epochs; val 0.00754 | vs `rs_sp138_full_qat`: +39.1 ± 6.1, 6400 games (3+0.03) | |
| `rs_sp259_lr002_qat.rsnnue` | 512, 8 heads | same 259.2M positions | `rs_sp138_full_qat` | lr 0.002 falling to 0.0001, 4 epochs; val 0.00758 | vs `rs_sp138_full_qat`: +36.2 ± 5.9, 6400 games (3+0.03) | |
| `rs_sp259_768_qat.rsnnue` | 768, 8 heads | same 259.2M positions | `rs_sp138_full_qat` widened | lr 0.002 falling to 0.0001, 3 epochs; val 0.00759 | vs `rs_sp138_full_qat`: +0.2 ± 6.0, 6400 games (3+0.03): no better on the validation set than the narrow net, and slower | |
| `rs_sp259_1024_qat.rsnnue` | 1024, 8 heads | same 259.2M positions | `rs_sp138_full_qat` widened | lr 0.002 falling to 0.0001, 2 epochs; val 0.00761 | vs `rs_sp138_full_qat`: -27.5 ± 5.9, 6400 games (3+0.03) | |
| `rs_sp138_full_qat.rsnnue` | 512, 8 heads | 138.4M self-play positions (1,534,219 games: the 45.6M of `rs_sp45_heads8_qat` and the 92.8M of `rs_sp93_heads8_qat`) | `rs_sp45_heads8_qat` | whole net, QAT, lr 0.002 falling to 0.0001, 2 epochs; val 0.00859 | vs `rs_sp45_heads8_qat`: **+49.6 ± 6.2, 6400 games** (3+0.03), +42.1 ± 7.3, 4000 games (10+0.1, with the tuned margins). Default since 2.13.0 | `30bd32a65b9b9a8a` |
| `rs_sp45_full_e2_qat.rsnnue` | 512, 8 heads | same 45.6M positions as `rs_sp45_heads8_qat` | `rs_sp45_heads8_qat` | whole net, QAT, lr 0.001 falling to 0.0001, 2 epochs | vs `rs_sp45_heads8_qat`: +39.5 ± 6.0, 6400 games (3+0.03), +25.1 ± 7.1, 4000 games (10+0.1) | `98a64a9c6597ce04` |
| `rs_sp45_full_e1_qat.rsnnue` | 512, 8 heads | same 45.6M positions | `rs_sp45_heads8_qat` | whole net, QAT, lr 0.002 falling to 0.0001, 1 epoch (with `eval_lambda 0.5`: +36.2 ± 6.2) | vs `rs_sp45_heads8_qat`: +35.6 ± 6.0, 6400 games (3+0.03) | |
| `rs_sp93_heads8_qat.rsnnue` | 512, 8 heads | 92,794,062 self-play positions (1,017,845 games of `rs_sp45_heads8_qat`, GitHub Actions run 51847095130, 5000 nodes a move) | `rs_sp45_heads8_qat` | heads only, QAT, lr 0.003, 2 epochs; val 0.00971 → 0.00934 | vs `rs_sp45_heads8_qat`: -11.3 ± 5.9, 6400 games (3+0.03) | |
| `rs_sp45_full_qat.rsnnue` | 512, 8 heads | same 45.6M positions as `rs_sp45_heads8_qat` | `rs_sp45_heads8_qat` | whole net, QAT, lr 0.002, best of 3 epochs (the first); val 0.00894 → 0.00855 | vs `rs_sp45_heads8_qat`: +10.8 ± 6.2, 6400 games (3+0.03) | |
| `rs_sp45_threats128_qat.rsnnue` | 512, 8 heads, threat inputs for 128 neurons | same 45.6M positions | `rs_sp45_heads8_qat` | whole net, QAT, lr 0.002, best of 3 epochs (the first); val 0.00894 → 0.00849 | vs `rs_sp45_heads8_qat`: -40.2 ± 6.3, 6400 games (3+0.03) | |
| `rs_sp45_heads8_qat.rsnnue` | 512, 8 heads by material | 45,617,042 self-play positions (516,374 games, all from GitHub Actions run 51804358025, 5000 nodes a move) | `rs_lichess_all_512` | heads only, QAT, lr 0.003, 4 epochs | vs `rs_lichess_all_512`: **+55.4 ± 6.5, 6400 games** (3+0.03), +46.0 ± 7.8, 4000 games (10+0.1). Default of 2.12.0 | `581db05be57c4686` |
| `rs_sp45_heads_qat.rsnnue` | 512 | same 45.6M positions | `rs_lichess_all_512` | heads only, QAT, lr 0.003, 4 epochs | vs `rs_lichess_all_512`: +50.7 ± 6.5, 6400 games (3+0.03) | |
| `rs_sp36_full.rsnnue` | 512 | 13,001,866 self-play positions (294,137 games from three Kaggle runs, every second position) | B | whole net, no QAT, lr 0.001, 4 epochs; val 0.00985 → 0.00919 | vs B (1+0.01): +11.3 ± 15.0 after 1292 games, LLR +0.76, not decided yet. Earlier: +16.5 ± 22.5 after 591 games | `b382537c03a304b9` |
| `rs_sp36_heads_qat.rsnnue` | 512 | same 13.0M positions | `rsengine.rsnnue` | heads only, QAT, lr 0.003, 4 epochs; val 0.01189 → 0.00969 | vs B: -0.8 ± 18.4 after 844 games, stopped (no gain) | |
| `rs_selfplay_heads_qat.rsnnue` (**B**) | 512 | 1,411,953 self-play positions (11,321 games, `datagen`) | `rsengine.rsnnue` | heads only, QAT, lr 0.003, 4 epochs | vs `rsengine.rsnnue`: **+43.9 ± 16.7, 1090 games, H1** (1+0.01). The match at 10+0.1 is still to be played | `e1251d8ec297cbf0` |
| `rs_lichess_all_512_threats128.rsnnue` | 512 + 128 threat inputs | Lichess evals, all | `rs_lichess_all_512` | threat rows from zero, 2 epochs | vs `rsengine.rsnnue` +12.5 ± 10.0 (1+0.01, 3000 games), +15.8 ± 12.1 (3+0.03, 1824 games) with the faster threat code; not switched before a match at 10+0.1 | |
| `rs_lichess_all_512_threats.rsnnue` | 512 + 512 threat inputs | Lichess evals, all | `rs_lichess_all_512` | | +60 at equal nodes, slower per node | |
| `rs_lichess_all_512.rsnnue` | 512 | Lichess evals, all: 283.8M positions | `rs_lichess_160m_512` | 5 epochs; val 0.010633 → 0.009616 | vs the 160M net: **+20.7 ± 10.9, 2,617 games, H1** (1+0.01). Default since 4 Dec | `34884b0cc9b1e336` |
| `rs_lichess_160m_512.rsnnue` | 512 | Lichess evals, 160M positions | `rs_lichess_160m_q` widened | 5 epochs; val 0.01050 → 0.00973 | beat the 256-wide 160M net; default until 4 Dec | |
| `rs_lichess_160m_q.rsnnue` | 256 | Lichess evals, 160M | `rs_lichess_80m_q` | val 0.01133 → 0.00999 | vs 80M: +32.2 ± 25.4, 400 games (10+0.1) | |
| `rs_lichess_80m_q.rsnnue` | 256 | Lichess evals, 80M | `rs_lichess_40m_q` | 5 epochs, lr 0.003; val 0.01265 → 0.01122 | vs 40M: +76.4 ± 43.8, 134 games | |
| `rs_lichess_40m_q.rsnnue` | 256 | Lichess evals, 40M | | | vs the built-in net: +101.8 ± 45.8, 200 games | |
| `rs_lichess_20m_q.rsnnue`, `rs_lichess_10m.rsnnue`, `rs_lichess.rsnnue` | 256 | Lichess evals, first runs | | | superseded | |

Blank cells: not recorded at the time. Nets other than `rsengine.rsnnue` stay on the development
machine and are not in the repository (`.gitignore`).

## License

The nets are part of rsengine and are under the same license as the code (GPL-3.0-or-later).

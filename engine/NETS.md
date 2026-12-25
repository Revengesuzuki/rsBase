# rsengine nets

Every `.rsnnue` file that has been used or tested, where its data came from, and how it was measured.
Newest first. The default net is `rsengine.rsnnue`; the engine loads it from its own folder on start.

## Where the weights come from

The first nets were trained on the Lichess evaluation database (<https://database.lichess.org/#evals>, CC0).
Lichess describes those evaluations as positions "evaluated with Stockfish", so the labels of the first generation are
Stockfish's output, even though the file itself is Lichess's and public domain. Every later net in this list starts
from one of those weights. The self-play nets (B, `rs_sp36_*`) were then trained further on positions scored by
rsengine's own search.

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
| `rsengine.rsnnue` = copy of `rs_lichess_all_512.rsnnue` | `34884b0cc9b1e336` | 4 Dec 2026 |

`bench` with the defaults: 23888 nodes since version 2.8.0. The number changes with the search too; its changes are in
`tools/sprt_results.md`.

## All nets

| Net | Width | Data | Start | Training | Result | SHA-256 (first 16) |
|---|---|---|---|---|---|---|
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

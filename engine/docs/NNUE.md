<p align="center"><a href="../README.md">rsengine</a> &nbsp;/&nbsp; The network</p>

# The network

Training data, the trainer and its options, and the matches that decide whether a net or a search change is kept.
The steps in order are in [TRAINING.md](../TRAINING.md). Run the commands in the `engine` folder.

## Requirements for downloading data

| | curl | zstd | unzip |
|---|---|---|---|
| Windows 10/11 | built in (`curl.exe`) | `zstd.exe` or `libzstd.dll` next to the exe | built in (`tar.exe`) |
| Linux | `curl` | `libzstd1` | `unzip` |
| macOS | built in | `brew install zstd` | built in |

Run `rsengine datasets lichess` to check; the first line says whether zstd was found.

## Training

> Training is not needed to use the app; a ready net ships with the engine. This section is for people who want
> to train their own net and is outside the system requirements (large runs need many cores and 16 GB+ RAM).

### 1) From the internet (best quality: Stockfish scores)
One script does everything: on Windows double-click `train_lichess.bat`, on Linux/macOS run `./train_lichess.sh`.
It builds, downloads zstd if needed (Windows), trains on 3 million positions and, if Python is installed,
tests the new net against the old evaluation in 200 games.
Memory: 32 bytes per position (20 million ≈ 0.6 GB).

Only quiet positions are taken from the Lichess data: positions in check and positions whose best move is a capture or
a promotion are skipped (a static evaluation cannot see tactics; they add noise to training).
`eval_lines_read` is the number of lines read, `eval_lines` the number accepted.

To continue from an existing net use `train_continue.bat` / `train_continue.sh`
(`train_continue.bat START_NET OUT_NET POSITIONS [FT_DIM]`): it loads the net with `setoption name EvalFile`, trains,
then plays the new net against the start net in 400 games. The one-line `rsengine ingest ...` command starts from the
default net the engine loads on start (`rsengine.rsnnue`, see below), or from the built-in net if that file is missing.
Add `scratch` at the end of the command to start from random weights.
On start rsengine looks for `rsengine.rsnnue` next to its own exe, then in the app bundle's resource folder (macOS
`../Resources`, Linux `../lib/rsBase`), then
in the current folder. The UCI option `EvalFile` shows the net that was loaded (`<builtin>` if none).

By hand:
```
rsengine ingest lichess_eval max_positions 2000000 nnue rs.rsnnue epochs 4
```
`max_positions` defaults to 50000; always raise it for a real run.

PV expansion (Lichess eval file only): `pv_plies <N>` also uses the positions up to N plies along each Stockfish
line, each with that line's score (the minimax value stays the same along a principal variation). `pv_lines <1-5>`
walks the first 1-5 lines of a position (default 1), `pv_keep <0-1>` keeps that fraction of the line positions,
picked by position hash so the choice is the same every run and spread over the whole file (default 1). A walk
never goes deeper than the eval depth minus `min_depth`, and the quiet filter applies to every position (not in
check, next line move not a capture or promotion). Off by default; without these options the data is byte-for-byte
the same as before. Example: `ingest lichess_eval max_positions 0 pv_plies 4 pv_lines 2 pv_keep 0.15 nnue x pack_out
lichess_eval.rspack`.

Training is multi-threaded: `threads <N>` sets the thread count (default: half of the logical cores).
`threads 1` produces a net byte-for-byte identical to the old single-threaded trainer. When only NNUE is trained
(no `az`), positions are packed into 32 bytes as soon as they are read: 80M positions ≈ 2.5 GB, 160M ≈ 5 GB.

**Net width:** the feature transformer width is chosen at run time (`ft_dim`, a multiple of 64, at most 1024;
by default the width of the start net). 256-wide nets are saved in the old format (v1), others in the v2 format (the width is in the header); the
engine reads both. To move from an existing net to a wider one, add `ft_dim 512`: the net is widened without changing
its output (old channels are kept, the new channels' output weights start at zero) and training continues from there.
Together with `scratch` it trains that width from scratch. The 512-wide net is about 20% slower in search.

**Threat inputs (experimental):** `threats` adds 9,216 inputs to the net, one per (attacking piece, attacked or
defended piece, target square) seen from each side (`src/eval/nnue_threats.hpp`). They are extra rows of the same
feature transformer and start at zero, so a net gets them without changing its output and training continues from
there. Such nets are saved as v3 (width + flags in the header); nets without them keep v1/v2. In search the threat part
is updated per ply from the pairs that changed: each ply keeps what every piece attacks, and only the attack sets of
the squares whose piece changed and of the pieces attacking a changed square are worked out again; the diff visits
only those squares. The threat rows are int8 (weights within +-127) and `evaluate()` adds the threat part to the
piece-square part while applying the clipped ReLU (no combined copy). With `rs_lichess_all_512_threats128.rsnnue`
(threat rows on the first 128 neurons) search runs at about 72-76% of the plain net's speed and, since 9 December
2026, beats `rsengine.rsnnue`: +12.5 ± 10.0 at 1+0.01 (3000 games), +15.8 ± 12.1 at 3+0.03 (1824 games).
It is not the default yet, because the match at a longer time control (10+0.1) has not been played. The full
512-column threat net is slower and lost to the 128 one by about 64 Elo at 1+0.01. `tests/test_threats.cpp` checks the inputs,
the file format and that the incremental update equals a full evaluation (also around the 96-input cap);
`tests/bench_threats.cpp` measures the speed of the search's accumulator path (its checksum must not change).

### 2) Self-play data: the engine's own games (no download)
```
make datagen                                    # Windows: selfplay_data.bat does this and the next line
datagen selfplay.pgn positions 50000000 threads 4
rsengine: setoption name EvalFile value rsengine.rsnnue
          ingest file selfplay.pgn max_positions 0 stride 1 nnue rs_selfplay_1.rsnnue epochs 4 lr 0.002
```
`datagen` plays rsengine against itself with the current net (`rsengine.rsnnue`, or `net <file>`): 8 ± 1
random moves first (an opening whose first search is outside ±3.00 is dropped), then 5000 nodes a move. Every move gets
rsengine's evaluation as a `{[%eval 0.31]}` comment and every game its result. Games end by the rules, at a mate score,
when both sides see ±15.00 for 6 plies, or as a draw when both see ±0.08 or less for 10 plies after move 30.
The PGN reader of `ingest` takes both, and the target of each position is
`eval_lambda × eval + (1 − eval_lambda) × result` (0.75 by default), so the net learns from the search and from how the
games ended. `stride 1` keeps every position (the default 2 is meant for human games); captures, checks and the first 8
plies are skipped as with any PGN.

- The file only grows, one finished game at a time. "positions" is the size the file should reach: run the same
  command again and it carries on. Stop with Ctrl+C or by creating `selfplay.pgn.stop` (clean stop after the games
  in progress). Without `seed` every run starts from a new seed.
- Runs at low priority. Threads default to a quarter of the logical cores. About 180 positions per second per thread
  on a 2-core machine; roughly 23 bytes of PGN per position (50 million ≈ 1.2 GB).
- `train_selfplay.bat [START_NET] [OUT_NET] [DATA_FILE] [THREADS]` trains. It plays no match; do that with `match_nets.bat`.
- The old form `datagen out.jsonl [positions] [depth] [seed] [random_plies]` still writes eval-only JSONL. Until
  December 2026 it did not load `rsengine.rsnnue` and played with the built-in weights at depth 7; that is why the
  November test of it (390k positions) gave a net 130 Elo weaker than the classical evaluation.

### Using a trained net
On start the engine loads **`rsengine.rsnnue`** from the exe's folder by itself (otherwise from the working folder,
otherwise the built-in net). The loaded file shows up as the default of the `EvalFile` option in the `uci` output.
The rsBase app uses this net too.

If a new net beats the current one in a match, copy it to `rsengine.rsnnue`.
The current `rsengine.rsnnue` is `rs_sp138_full_qat.rsnnue`: 512 neurons wide, eight output heads chosen by the number of
pieces, all layers trained further on 138.4 million positions of rsengine's own games (default since version 2.13.0, see
[NETS.md](../NETS.md)).

To pick another net by hand or go back to the built-in net:
```
setoption name EvalFile value rs_lichess_40m_q.rsnnue
setoption name EvalFile value <builtin>
```
A partial or broken net file is not loaded; the engine prints `Failed to load` and falls back to the built-in net.
`EvalMode` defaults to `NNUE`, the net alone, since version 2.13.0. `Hybrid` blends it with the classical evaluation
(70% and 30%, option `NNUEWeight`), `Positional` is the classical evaluation alone. Without a net file all three use the
classical evaluation. The scores shown in `Hybrid` are about 11% lower than those of the net alone, because `ShownScale`
is set for the net alone.

## Training on a GPU (Kaggle, free 2 x T4)

The NNUE can be trained on a GPU with `tools/gpu_train.py` (PyTorch). Chess logic stays in C++: `make -f rsfeatures.mk`
builds `librsfeatures.so` (feature indices from the engine's own code), `ingest ... pack_out <file.rspack>` writes the
training positions, `gpu export | import | reference | info` move weights between the engine and the GPU trainer.
Step-by-step guide with the two Kaggle notebooks: [KAGGLE_GPU_TRAINING.md](KAGGLE_GPU_TRAINING.md).

## Did it really get stronger? Match testing

```
python tools/match.py --a ./rsengine --a-opt EvalFile=rs.rsnnue --b ./rsengine --games 200 --tc 10+0.1 --concurrency 2
```
If `--b` gets no options it also opens with `rsengine.rsnnue`, so you compare the new net with the current best.
To measure against the built-in net add `--b-opt "EvalFile=<builtin>"` (quotes are required on Windows, otherwise
`<` and `>` are treated as redirection). `match_nets.bat NET_A NET_B [GAMES]` does the same for two net files.

The Elo difference and its error margin are printed. The `val_loss` printed during training is measured on games never
seen in training, and the weights of the best epoch are kept automatically. If the error margin is larger than the
Elo difference, more games are needed. You can also compare two different exes (`--a new --b old`, or `match_build.bat`).

Use SPRT before accepting a change; it stops by itself once the result is statistically clear:
```
python tools/match.py --a ./rsengine_new --b ./rsengine_old --sprt 0 5 --games 20000 --tc 8+0.08 --concurrency 4
```
`H1 accepted` = the change makes it stronger, `H0 accepted` = it does not (revert it).
With `--state runs/x.state` every finished game is written to that file; running the same command again after a
crash or restart skips those games and continues the count.
`sprt_candidates.bat` runs a queue of hidden search options (`tools/candidates.txt`) this way, one after another,
and writes the results to `tools/sprt_results.md`. On by default after their tests: `UpcomingRep` (cuckoo tables),
`CapLmr` and `QuietSee`. The extension for a side in check, on from November to 2.13, is gone: since the net judges
alone, the engine was 14.0 ± 5.7 Elo stronger without it. Off, because they gained nothing: `DrawJitter`, `CorrMinor` / `CorrNonPawn` / `CorrCont` (extra correction histories) and `HistPrune`.
`SmpVote` (several threads choose the move by a vote) is on; a match showed no difference, -1.2 ± 5.8 in 6000 games
with 4 threads at 3+0.03. The values of `TmEffort*` were tuned for 2.8.0.
On since 8 December: `EvalHist` (the opponent's last quiet move gets a history bonus or malus from the change in
static eval), `RfpBlend` (reverse futility returns (eval + beta) / 2), `Improving4` (compare with 4 plies back when
2 plies back was in check). Off: `LmrDeeper` (no gain), `Cont4` (+5.0 ± 7.4 in 5000 games, +2.5 ± 4.6 in another 12000).
Ideas from a comparison with Stockfish's feature list. Only `AspDyn` (the aspiration window starts at 15 cp near 0 and
grows with the square of the score; after a fail high the next try is up to 3 plies shallower) gained, +11.4 ± 4.6 Elo,
and is on. The others are off. `TtPv` (the TT keeps a "was on a PV" bit, and LMR reduces the moves of such positions one
ply less) lost Elo in both variants. `LowPlyHist` (a quiet-move history for the first 4 plies, cleared every move) gained
nothing in two matches: -1.4 ± 4.7 in 12000 games at 1+0.01, and -2.9 ± 6.0 in 6400 games at 3+0.03 against 2.8.1.
`Cont6` (continuation history also from our move three moves back; with `Cont4` this is Stockfish's 1/2/4/6 set) reached
+2.5 ± 4.5 together with `Cont4`, which proves no gain. `TmSf` (Stockfish's time allocation formula) lost almost every
game. All results are in `engine/tools/sprt_results.md`.

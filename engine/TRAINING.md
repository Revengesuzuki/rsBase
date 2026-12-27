# Training rsengine's net

This is for people who want to make rsengine stronger with their own computer time. Using rsBase does not need any
of it. The full command reference is in [docs/NNUE.md](docs/NNUE.md); this page is the
order of the steps.

## First: your hardware

Data generation and training keep every core they are given at 100% for hours. On the laptop rsBase is developed on,
data generation took the CPU to 89–96 °C. So:

- `selfplay_data.bat`, `train_selfplay.bat`, `sprt_candidates.bat` and `gauntlet.bat` use a quarter of the logical
  processors by default. The other training scripts use half, and `match_nets.bat`, `match_build.bat` and `spsa_tune.bat`
  about half. Use more only if your cooling can take it.
- Long runs are better in the cloud (Kaggle notebooks in `tools/kaggle/`, `docs/KAGGLE_GPU_TRAINING.md`).
- Nothing here changes power plans, fan curves or clock speeds, and you should not need to. rsengine does not read
  temperatures; watch them yourself with your system's tools.
- Data generation and matches can be stopped and continued: `datagen` stops when a file `<output>.stop` appears, matches
  resume from their `--state` file. Training (`ingest`) starts over.

## The loop

1. **Data from self-play.** `selfplay_data.bat [positions] [threads] [output]` (Windows) builds `datagen` and plays
   rsengine against itself with the current net: `datagen selfplay.pgn positions 50000000 threads 4 net rsengine.rsnnue`.
   Each position is scored by rsengine's own search.
2. **Training.** `train_selfplay.bat` continues from a net on that data
   (`ingest file selfplay.pgn ... nnue rs_selfplay_1.rsnnue epochs 4`). The target mixes rsengine's evaluation (75%)
   with the game result (25%). On a small data set, training only the output layers (option `heads_only`) worked
   better than the whole net (net B in `NETS.md`); with tens of millions of positions the whole net can be trained.
   `lr_end 0.0001` lets the learning rate fall from `lr` to that value in the course of the training.
   The net of 2.13.0 was made with `epochs 2 lr 0.002 lr_end 0.0001 qat` on 138 million positions. On the same data as
   before, the falling learning rate alone was worth about 25 Elo. The net after it: `epochs 4 lr 0.01 lr_end 0.0001 qat`
   on 259 million; with lr 0.002 the gain was a third smaller. Nets of 768 and 1024 neurons did not win on these data.
   Then `epochs 3 lr 0.02 lr_end 0.0001 qat squares` on 366 million positions. Other shares of the game result in the
   target (`eval_lambda 0.9` and `0.6`) were worse than 0.75.
   A net of 512 neurons trains on about 95,000 positions per second with four threads.
3. **Test.** A new net replaces the default only after it wins an SPRT against it:
   ```
   python tools/match.py --a ./rsengine --a-opt EvalFile=rs_selfplay_1.rsnnue --b ./rsengine --sprt 0 5 \
       --games 20000 --tc 10+0.1 --concurrency 4 --state runs/new_net.state
   ```
   H1 accepted: copy the net to `rsengine.rsnnue` (rename the old one first, never delete it), note the `bench` node
   count, and add a row to `NETS.md`.
   On GitHub, Actions > net does the three steps on its own machines: self-play, training from the current net, and a
   match of 6,400 games at 3+0.03. It can also train on the games of earlier runs (`data_run`).
4. **Measure.** Now and then, `gauntlet.bat` (or `tools/gauntlet.py`) plays a fixed set of anchor engines and gives
   a rating estimate. Use the same anchors and time control each time, or the numbers cannot be compared.

## Rules this project keeps

- Data comes from Lichess (CC0) and from rsengine itself. No other engine's nets, and no data labelled by another
  engine beyond what `NETS.md` already declares about the first generation.
- `[%eval]` comments in PGN files (broadcasts, Lichess exports) are never used as training targets.
- A net is only as good as its SPRT result. Loss curves alone decide nothing.

## When something stops

- `datagen` ended early: it writes what it has after every game; start it again with the same output file to add to it.
- A match window closed: run the same command again; the `--state` file has every finished game.
- `ingest` ran out of memory: lower `max_positions` or use `stride 2` (every second position; neighbours are nearly
  the same anyway).

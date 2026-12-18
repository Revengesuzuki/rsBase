# Training rsengine's NNUE on Kaggle (free "GPU T4 x2")

This guide trains the engine's network on Kaggle's free GPUs instead of your own CPU. Same network, same inputs,
same loss and same weight limits as the C++ trainer, only much faster: one 12-hour session is many full passes over
all Lichess positions, where a laptop CPU does about 2 passes in 2.5 hours.

Status (11 Dec 2026): the first full run (11 hours on both GPUs) is done. Its two nets gained nothing over their start
net ([results](../tools/sprt_results.md)). The notebook **checks the PyTorch code against the C++ trainer on both GPUs
before training starts** and stops if anything differs.

## What Kaggle gives (check your own account, the numbers change)

- **GPU T4 x2**: two NVIDIA T4, 16 GB each. About **30 GPU hours per week** (shown under *Settings -> Quotas*),
  at most **12 hours per session**. A session counts against the quota while it is open, even when idle.
- About 29-30 GB RAM and 4 CPU cores per notebook.
- **/kaggle/working**: 20 GB, saved as the notebook's *Output* when a version is committed. Other folders
  (`/kaggle/temp`) are bigger but deleted after the session.
- GPU, internet and the larger quotas need a **phone-verified** account.
- CPU-only notebooks (no accelerator) do **not** use the GPU quota. Notebook 1 below is CPU-only.
- The P100 option is gone (Sept 2026); "GPU T4 x2" is the GPU choice. The TPU queue is not needed.

## How the pieces fit

```
your computer                Kaggle notebook 1 (CPU, internet)        Kaggle notebook 2 (GPU T4 x2)
make_kaggle_upload.bat  -->  rsengine ingest lichess_eval ...    -->  rsengine gpu export   (net -> start.rsf)
  rsengine-src.zip           pack_out lichess_eval.rspack (~9 GB)     gpu_train.py --selfcheck (GPU == C++ ?)
  (dataset upload)                                                    gpu_train.py on cuda:0 and cuda:1
                                                                      rsengine gpu import  (best.rsf -> best.rsnnue)
```

- `src/gpu/rsfeatures_c.cpp` -> `librsfeatures.so` (`make -f rsfeatures.mk`): the engine's own C++ code turns packed
  positions into feature indices (HalfKAv2_hm + threat inputs). Python never re-implements chess.
- `src/gpu/gpu_bridge.cpp`: UCI commands `gpu export | import | reference | info` and `ingest ... pack_out <file>`.
- `tools/gpu_train.py` (PyTorch) + `tools/rsgpu_common.py`: the tensor maths only.
- `.rspack`: shuffled packed positions, 32 bytes each. `.rsf`: float weights (layout in `nnue_trainer.hpp`).
- The finished net is quantized by `rsengine gpu import`, the same code as the CPU trainer's export.

## Step by step

### 0. Once: account
1. Sign in at kaggle.com, *Settings -> Phone verification* (needed for GPU and internet).
2. *Settings -> Quotas* shows the weekly GPU hours left.

### 1. Upload the engine
1. Double-click `engine\make_kaggle_upload.bat`. It only packs files into `engine\kaggle_upload\rsengine-src.zip`.
2. kaggle.com -> *Datasets* -> *New Dataset* -> drop the zip -> title **rsengine-src** -> **Private** -> *Create*.
   Kaggle unpacks the zip by itself. After code changes, upload a new version of the same dataset.

### 2. Notebook 1: training data (CPU, about 2-5 hours, no GPU quota)
1. kaggle.com -> *Code* -> *New Notebook* -> *File -> Import Notebook* -> `engine\tools\kaggle\rsengine_kaggle_data.ipynb`.
2. Right panel: *Accelerator* **None**, *Internet* **On**, *Add Input* -> *Datasets* -> your **rsengine-src**.
3. *Save Version* -> **Save & Run All (Commit)**. It runs on Kaggle's side; the browser can be closed.
4. When it has finished, the *Output* tab shows `lichess_eval.rspack` (about 9 GB for ~280 M positions without
   PV expansion; with the notebook's defaults expect more, up to the 500 M cap = 16 GB).
   This is done once; every GPU run reuses it.
5. PV expansion (cell 2: `PV_PLIES`, `PV_LINES`, `PV_KEEP`): positions along each Stockfish line of the eval file
   are added with the line's score. The last log line shows `eval_positions=` (all found) and `positions=` (kept).
   If `positions` equals `POSITIONS`, the cap cut off the end of the file: lower `PV_KEEP` and run it again.
   `PV_PLIES = 0` gives exactly the old data.

### 3. Notebook 2: training (GPU T4 x2, up to 12 hours per session)
1. *New Notebook* -> *Import Notebook* -> `engine\tools\kaggle\rsengine_kaggle_gpu_train.ipynb`.
2. Right panel: *Accelerator* **GPU T4 x2**. *Add Input*: **rsengine-src** (dataset) and, under *Notebooks*,
   the data notebook from step 2 (its output holds the .rspack).
3. First time only: run the cells one by one up to the self-check (interactive session, a few minutes). Both GPUs
   must print `OK`. If one prints `MISMATCH`, stop and open an issue with the output. Then stop the interactive session
   (it uses quota while open).
4. *Save Version* -> **Save & Run All (Commit)**. Two trainings run in parallel:
   - `run_full` on GPU 0: the whole net, one head.
   - `run_buckets` on GPU 1: the same with 8 output heads (needs lots of data; this is where it has it).
   Both stop by themselves after `HOURS` (11), save every epoch (`EPOCH_SIZE` positions) and write
   `run_*/best.rsnnue` at the end.
5. Download `run_full/best.rsnnue` and `run_buckets/best.rsnnue` from the *Output* tab into `engine\`.

### 4. Longer training over several sessions
Set `TOTAL_HOURS` to the whole plan (for example 22 for two sessions) and keep `HOURS = 11`. After the first
session, add the notebook's own output as an input (*Add Input -> Notebooks -> this notebook*), set
`RESUME_FROM` to that input folder (shown in the input panel, e.g. `/kaggle/input/rsengine-gpu-train`) and commit
again. The learning rate continues along the same curve. Weekly quota: about two 11-hour sessions per week
(both GPUs run in one session, so a session costs its hours once).

### 5. Testing the result (nothing changes until a net passes)
Each new net is a candidate, never the default straight away. Run an SPRT with `tools/match.py`
(1+0.01, then 3+0.03): `best.rsnnue` against the current net. Only a net that passes becomes `rsengine.rsnnue`.
After a full-net run, the cheap self-play head tuning (net B in `NETS.md`, +44 Elo) can be applied
on top of it again.

## Settings and what they do

| setting | default | notes |
|---|---|---|
| `START_NET` | `rsengine.rsnnue` | any `.rsnnue` in the upload, for example a net with threat inputs |
| `--lr` / `--lr-end` | 0.005 / 0.0002 | cosine over `TOTAL_HOURS`, in the engine's weight units. Fine-tuning a trained net: keep these. Training from scratch would need ~0.05 |
| `--batch` | 16384 | per step; 16 GB T4s have plenty of room |
| `EPOCH_SIZE` | 50 M | positions between saves / validation |
| `--val` | 0.005 | the last 0.5 % of the pack is held out |
| `--buckets` | off | 8 heads by piece count |
| `--heads-only` | off | train L1/L2/output only |
| `--threads` | 2 per run | CPU threads for the C++ feature library (4 cores, 2 runs) |

What to watch in `run_*/train.log`: `pos/s` (speed), and `val` going down over epochs with `*best` marks. If
`val` rises for several epochs in a row, the lr is too high.

## Limits
- More passes over the same 280 M Lichess positions help only up to a point; the data, not the GPU, becomes the
  limit. Next steps after the first runs: more data (self-play, packed with `pack_out`) and/or a
  wider net (768/1024 neurons: the engine supports it, the GPU path needs a widen step first; it costs engine speed
  and must win an SPRT).
- Never trust a lower validation loss alone: only the SPRT decides.
- Kaggle's quotas and hardware change; the numbers above are from December 2026.

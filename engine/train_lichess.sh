#!/bin/sh
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# rsengine - NNUE training on the Lichess open evaluation database, starting from rsengine.rsnnue (Linux / macOS)
# Source: https://database.lichess.org/lichess_db_eval.jsonl.zst (CC0)
set -e
cd "$(dirname "$0")"
POSITIONS=${POSITIONS:-3000000}
EPOCHS=${EPOCHS:-4}
mkdir -p logs
echo "[1/4] Building..."; make
echo "[2/4] Checking zstd..."
if ! command -v zstd >/dev/null 2>&1 && ! ls /usr/lib/*/libzstd.so.1 /opt/homebrew/lib/libzstd.dylib /usr/local/lib/libzstd.dylib >/dev/null 2>&1; then
  echo "zstd not found. Install it: sudo apt install zstd  (Linux)  /  brew install zstd  (macOS)"; exit 1
fi
echo "[3/4] Training on $POSITIONS positions, $EPOCHS epochs (this can take hours)..."
./rsengine ingest lichess_eval max_positions "$POSITIONS" nnue rs_lichess.rsnnue epochs "$EPOCHS" lr 0.01 2>&1 | tee logs/training_lichess.txt
[ -f rs_lichess.rsnnue ] || { echo "Training failed, see logs/training_lichess.txt"; exit 1; }
echo "[4/4] Match test: new net vs the current evaluation..."
if command -v python3 >/dev/null 2>&1; then
  python3 tools/match.py --a ./rsengine --a-opt EvalFile=rs_lichess.rsnnue --b ./rsengine --games 200 --tc 10+0.1 --concurrency 2 | tee logs/match_lichess.txt | tail -5
fi
echo "Done: rs_lichess.rsnnue  (setoption name EvalFile value rs_lichess.rsnnue)"

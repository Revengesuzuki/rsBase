#!/bin/sh
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Continues the training of an NNUE net (Linux / macOS).
# Usage: ./train_continue.sh [START_NET] [OUT_NET] [POSITIONS] [FT_DIM]
set -e
cd "$(dirname "$0")"
START_NET=${1:-rsengine.rsnnue}
OUT_NET=${2:-rs_lichess_next.rsnnue}
POSITIONS=${3:-160000000}
FT_DIM=${4:-}
EPOCHS=${EPOCHS:-5}
LR=${LR:-0.003}
mkdir -p logs
LOG="logs/training_${OUT_NET%.rsnnue}.txt"
MATCH="logs/match_${OUT_NET%.rsnnue}_vs_${START_NET%.rsnnue}.txt"
WIDEN=""
[ -n "$FT_DIM" ] && WIDEN=" ft_dim $FT_DIM"
THREADS=$(( $(getconf _NPROCESSORS_ONLN) / 2 )); [ "$THREADS" -ge 1 ] || THREADS=1

make
[ -x ./rsengine ] || { echo "rsengine not found, run make first"; exit 1; }
[ -f "$START_NET" ] || { echo "$START_NET not found"; exit 1; }
echo "[1/2] Training: $POSITIONS positions, $EPOCHS epochs, lr $LR, from $START_NET$WIDEN"
printf '%s\n' \
  "setoption name EvalFile value $START_NET" \
  "ingest lichess_eval max_positions $POSITIONS nnue $OUT_NET epochs $EPOCHS lr $LR threads $THREADS$WIDEN" \
  "quit" | ./rsengine 2>&1 | tee "$LOG"
[ -f "$OUT_NET" ] || { echo "Training failed, see $LOG"; exit 1; }
grep -q "Loaded NNUE weights" "$LOG" || echo "WARNING: the start net was not loaded; training may have started from scratch."

echo "[2/2] Match: $OUT_NET vs $START_NET (400 games)"
if command -v python3 >/dev/null 2>&1; then
  python3 tools/match.py --a ./rsengine --a-opt EvalFile="$OUT_NET" --b ./rsengine --b-opt EvalFile="$START_NET" \
    --games 400 --tc 10+0.1 --concurrency 2 | tee "$MATCH" | tail -5
fi
echo "Done: $OUT_NET"

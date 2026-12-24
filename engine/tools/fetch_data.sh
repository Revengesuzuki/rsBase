#!/usr/bin/env bash
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Gets the large files that rsBase ships with but git does not hold, and puts them where the app looks for them:
#   databases/rsBase_Titled_*.pgn   unpacked from the .pgn.zst in the repository
#   databases/Puzzles.rspz          built by rsengine from the Lichess puzzle file (about 300 MB of download)
#   tablebases/syzygy/              the 3-4-5 piece tables from the Lichess mirror (about 1 GB), checked by SHA-256
# What is already there is left alone, so the script can be run again after an interruption. The release workflow runs
# it too (.github/workflows/app.yml).
#
#   engine/tools/fetch_data.sh [games] [puzzles] [tablebases]     without arguments: all three
#
# Needs bash, curl and zstd (on Windows: Git Bash or MSYS2; engine/zstd.exe is used when it is there). The puzzles also
# need a built rsengine (run `make` in engine/ first).
set -euo pipefail
cd "$(dirname "$0")/../.."
what=" ${*:-games puzzles tablebases} "

zstd=zstd
command -v zstd >/dev/null || { [ -f engine/zstd.exe ] && zstd=engine/zstd.exe; }
command -v "$zstd" >/dev/null || { echo "zstd was not found. Install it and run this again."; exit 1; }
sums() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
get() { curl -sSL --fail --retry 5 --retry-delay 3 --connect-timeout 30 -o "$2.part" "$1" && mv "$2.part" "$2"; }

if [[ $what == *" games "* ]]; then
    for z in databases/*.pgn.zst; do
        [ -f "$z" ] || { echo "databases/*.pgn.zst is missing"; exit 1; }
        [ -f "${z%.zst}" ] || "$zstd" -d -q "$z" -o "${z%.zst}"
        echo "games: ${z%.zst}"
    done
fi

if [[ $what == *" puzzles "* ]]; then
    if [ ! -f databases/Puzzles.rspz ]; then
        exe=$(ls engine/rsengine engine/rsengine.exe engine/rsengine-* 2>/dev/null | head -1 || true)
        [ -n "$exe" ] || { echo "Build rsengine first (make in engine/)."; exit 1; }
        tmp=databases/lichess_db_puzzle.csv
        get https://database.lichess.org/lichess_db_puzzle.csv.zst "$tmp.zst"
        "$zstd" -d -q -f "$tmp.zst" -o "$tmp"
        out=$(printf 'rsdb\n1 pzimport %s databases/Puzzles.rspz 6000000\nquit\n' "$tmp" | "$exe")
        rm -f "$tmp" "$tmp.zst"
        # the line "1 <tab> end <tab> ok <tab> kept <tab> good <tab> lines" means success
        n=$(printf '%s\n' "$out" | tr -d '\r' | awk -F'\t' '$1 == "1" && $2 == "end" && $3 == "ok" { print $4 }')
        [ -n "$n" ] || { echo "The puzzle import failed:"; printf '%s\n' "$out" | tail -3; exit 1; }
        echo "puzzles: $n"
    fi
    echo "puzzles: databases/Puzzles.rspz"
fi

if [[ $what == *" tablebases "* ]]; then
    dir=tablebases/syzygy
    mkdir -p "$dir"
    while read -r _ f; do
        [ -f "$dir/$f" ] && continue
        case "$f" in *.rtbw) sub=3-4-5-wdl ;; *) sub=3-4-5-dtz ;; esac
        get "https://tablebase.lichess.ovh/tables/standard/$sub/$f" "$dir/$f"
    done < tablebases/SHA256SUMS
    (cd "$dir" && sums -c --quiet ../SHA256SUMS) || { echo "A table is damaged. Delete the files named above and run this again."; exit 1; }
    echo "tablebases: $(ls "$dir" | wc -l | tr -d ' ') files"
fi

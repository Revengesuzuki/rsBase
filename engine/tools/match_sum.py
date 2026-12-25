#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Adds up the games of several match.py runs of one test (their --state files) and writes the result as Markdown.

  python tools/match_sum.py --name cutfirst --sprt 0 5 part1/games.txt part2/games.txt

The files hold one line for each game: number, score of A, reason. A game counts once for each file, so the runs need
different seeds. Used by .github/workflows/match.yml.
"""
import argparse
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from match import elo_stats, sprt_llr  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("files", nargs="+")
    ap.add_argument("--name", default="A")
    ap.add_argument("--sprt", nargs=2, type=float, default=[0, 5])
    args = ap.parse_args()
    res = {1.0: 0, 0.5: 0, 0.0: 0}
    reasons = {}
    pairs = []
    for path in args.files:
        games = {}
        with open(path) as f:
            for line in f:
                parts = line.strip().split(None, 2)
                if len(parts) != 3:
                    continue
                games[int(parts[0])] = float(parts[1])
                reasons[parts[2]] = reasons.get(parts[2], 0) + 1
        for s in games.values():
            res[s] += 1
        # games 2k and 2k+1 share an opening, with colours swapped
        pairs += [games[i] + games[i + 1] for i in games if i % 2 == 0 and i + 1 in games]
    w, d, l = res[1.0], res[0.5], res[0.0]
    n = w + d + l
    if not n:
        sys.exit("no games")
    elo, err, los = elo_stats(w, d, l)
    llr = sprt_llr(w, d, l, *args.sprt)
    print(f"| candidate | games | wins, draws, losses | Elo (95%) | LOS | LLR [{args.sprt[0]:g}, {args.sprt[1]:g}] |")
    print("|---|---|---|---|---|---|")
    print(f"| {args.name} | {n} | +{w} ={d} -{l} | {elo:+.1f} +/- {err:.1f} | {los * 100:.1f}% | {llr:+.2f} |")
    if len(pairs) > 1:
        # the two games of a pair depend on each other through the opening, so their sum gives the better error
        m = sum(pairs) / len(pairs) / 2
        sd = math.sqrt(sum((p / 2 - m) ** 2 for p in pairs) / (len(pairs) - 1) / len(pairs))
        m = min(max(m, 1e-6), 1 - 1e-6)
        slope = 400 / math.log(10) / (m * (1 - m))
        print(f"\nBy pairs of games: {-400 * math.log10(1 / m - 1):+.1f} +/- {1.96 * sd * slope:.1f} Elo in {len(pairs)} pairs")
        print("\nPairs with 0, 0.5, 1, 1.5, 2 points: " + ", ".join(str(sum(p == k / 2 for p in pairs)) for k in range(5)))
    print("\nEndings: " + ", ".join(f"{k} {v}" for k, v in sorted(reasons.items(), key=lambda x: -x[1])))


if __name__ == "__main__":
    main()

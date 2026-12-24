#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Estimates the rating of rsengine from matches against engines with a known rating (used by .github/workflows/rating.yml).

  python tools/rating_sum.py stash35=3345:12=stash35.pgn frozenight=3362:8=frozenight.pgn

Every argument is name=rating:error=PGN file, with the rating of the opponent and its 95% error from the list. In the PGN
each opening is played twice in a row, with colours swapped (games with the same Round number, as fastchess writes them).

An opponent gives rating + Elo difference. The opponents are combined by inverse variance, where the error of the
opponent's own rating counts too. The opponents seldom agree as well as those errors say, because an engine suits some
opponents better than others and the list is played under other conditions, so the spread between them is shown as well
and the larger of the two errors is the one to quote.
"""
import math
import re
import sys

ENGINE = "rsengine"


def games_of(text):
    """(round, score of rsengine, termination) of every finished game"""
    out = []
    for part in re.split(r"(?m)^(?=\[Event )", text):
        tag = dict(re.findall(r'(?m)^\[(\w+) "([^"]*)"\]', part))
        points = {"1-0": 1.0, "0-1": 0.0, "1/2-1/2": 0.5}.get(tag.get("Result"))
        if points is None or ENGINE not in (tag.get("White"), tag.get("Black")):
            continue
        out.append((tag.get("Round", "?"), points if tag["White"] == ENGINE else 1 - points, tag.get("Termination", "?")))
    return out


def elo(score):
    score = min(max(score, 1e-6), 1 - 1e-6)
    return -400 * math.log10(1 / score - 1)


def difference(games):
    """Elo difference and its 95% error. The two games of a pair depend on each other, so pairs are counted."""
    pairs = {}
    for rnd, score, _ in games:
        pairs.setdefault(rnd, []).append(score)
    means = [sum(p) / 2 for p in pairs.values() if len(p) == 2]
    if len(means) < 2:
        sys.exit("too few pairs of games")
    m = sum(means) / len(means)
    if not 0 < m < 1:
        sys.exit("one side won every game, which gives no rating")
    sd = math.sqrt(sum((x - m) ** 2 for x in means) / (len(means) - 1) / len(means))
    return elo(m), 1.96 * sd * 400 / math.log(10) / (m * (1 - m))


def combine(rows):
    """(rating, error from the games and the list, error from the spread) of [(rating, error)]"""
    w = [1 / e ** 2 for _, e in rows]
    mean = sum(r * x for (r, _), x in zip(rows, w)) / sum(w)
    known = 1 / math.sqrt(sum(w))
    if len(rows) < 2:
        return mean, known, None
    sd = math.sqrt(sum(x * (r - mean) ** 2 for (r, _), x in zip(rows, w)) / sum(w) / (len(rows) - 1))
    # 95% points of Student's t for the few opponents there are
    t = {1: 12.71, 2: 4.30, 3: 3.18, 4: 2.78, 5: 2.57}.get(len(rows) - 1, 2.4)
    return mean, known, t * sd


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    rows, ends = [], {}
    print("| opponent | its rating | games | wins, draws, losses | score | Elo difference (95%) | gives |")
    print("|---|---|---|---|---|---|---|")
    for arg in sys.argv[1:]:
        name, rating, path = arg.split("=", 2)
        rating, error = (float(x) for x in rating.split(":"))
        with open(path, encoding="utf-8", errors="replace") as f:
            games = games_of(f.read())
        diff, err = difference(games)
        s = [g[1] for g in games]
        for g in games:
            ends[g[2]] = ends.get(g[2], 0) + 1
        rows.append((rating + diff, math.hypot(err, error)))
        print(f"| {name} | {rating:.0f} +/- {error:.0f} | {len(s)} | +{s.count(1.0)} ={s.count(0.5)} -{s.count(0.0)} "
              f"| {100 * sum(s) / len(s):.1f}% | {diff:+.1f} +/- {err:.1f} | {rating + diff:.0f} |")
    mean, known, spread = combine(rows)
    print(f"\nTogether: **{mean:.0f}**, +/- {known:.0f} from the games and the errors of the list", end="")
    print("." if spread is None else f", +/- {spread:.0f} from the spread between the opponents.")
    print("\nEndings: " + ", ".join(f"{k} {v}" for k, v in sorted(ends.items(), key=lambda x: -x[1])))


if __name__ == "__main__":
    main()

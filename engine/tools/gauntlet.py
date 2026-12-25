#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Plays rsengine against a list of engines with known ratings (anchors), one match per anchor, and estimates its rating
from all of them together.

Every match is an ordinary tools/match.py run with its own --state file, so a gauntlet can be stopped at any time
(Ctrl+C, the --until clock, switching the computer off) and the same command continues where it stopped.

Anchors come from a text file, one per line:
    name | path to the exe | UCI options separated by ";" | rating
for example
    sf2800 | ..\\..\\stockfish\\stockfish.exe | UCI_LimitStrength=true;UCI_Elo=2800 | 2800
Lines starting with # are ignored. tools/anchors.txt lists Stockfish at several UCI_Elo levels. UCI_Elo is Stockfish's own
calibration and not a CCRL rating, so a result against it is only a rough guide; engines with a CCRL Blitz rating give a
better number.

Example (from engine\\):
    python tools/gauntlet.py --engine rsengine.exe --anchors tools/anchors.txt --games 400 --tc 10+0.1 ^
        --concurrency 4 --until 18:00 --out runs/gauntlet_base

The estimate: for each anchor, rsengine's performance is the anchor's rating plus the Elo difference of the match. The
anchors are combined by inverse-variance weighting. Matches with a score under 5% or over 95% say little and are left out
of the combined number.
"""
import argparse
import datetime
import math
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def read_anchors(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for raw in f:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) != 4:
                sys.exit(f"anchors: a line needs 4 fields separated by |: {line}")
            name, exe, opts, rating = parts
            out.append({"name": name, "exe": exe, "opts": [o for o in opts.split(";") if o], "rating": float(rating)})
    return out


def find_exe(path):
    """The path of an anchor's exe. The official Stockfish download is named after the build
    (stockfish-windows-x86-64-avx2.exe), so if the exact name is missing, the only exe in the same folder
    whose name starts the same way is used."""
    path = path.replace("\\", os.sep)
    if os.path.isfile(path):
        return path
    folder, name = os.path.split(path)
    stem = os.path.splitext(name)[0].lower()
    if not os.path.isdir(folder or "."):
        sys.exit(f"ERROR: folder not found: {os.path.abspath(folder or '.')}\nEdit the path in tools/anchors.txt.")
    found = sorted(f for f in os.listdir(folder or ".")
                   if f.lower().startswith(stem) and f.lower().endswith(".exe"))
    if len(found) == 1:
        return os.path.join(folder, found[0])
    why = "more than one match: " + ", ".join(found) if found else f"no {stem}*.exe in that folder"
    sys.exit(f"ERROR: anchor engine not found: {os.path.abspath(path)}\n({why})\n"
             "Write the exact file name in tools/anchors.txt.")


def score_of(state_path, games):
    """(wins, draws, losses) of the candidate, from a state file of match.py"""
    w = d = l = 0
    seen = set()
    if not os.path.isfile(state_path):
        return 0, 0, 0
    with open(state_path) as f:
        for line in f:
            p = line.strip().split(None, 2)
            if len(p) != 3:
                continue
            i, sc = int(p[0]), float(p[1])
            if i in seen or i >= games:
                continue
            seen.add(i)
            if sc == 1.0:
                w += 1
            elif sc == 0.5:
                d += 1
            else:
                l += 1
    return w, d, l


def elo_and_error(w, d, l):
    """Elo difference and its 95% error, from the score and its variance (normal approximation)"""
    n = w + d + l
    if n == 0:
        return None
    s = (w + d / 2) / n
    if s <= 0.0 or s >= 1.0:
        return None
    var = (w * (1 - s) ** 2 + d * (0.5 - s) ** 2 + l * (0 - s) ** 2) / n
    elo = -400 * math.log10(1 / s - 1)
    se = math.sqrt(var / n)
    # derivative of the Elo curve at s
    k = 400 / (math.log(10) * s * (1 - s))
    return elo, 1.96 * se * k, s


def past(until):
    if not until:
        return False
    h, m = (int(x) for x in until.split(":"))
    now = datetime.datetime.now()
    return (now.hour, now.minute) >= (h, m)


def run_match(args, anchor, state):
    cmd = [sys.executable, os.path.join(HERE, "match.py"), "--a", args.engine, "--b", anchor["exe"],
           "--games", str(args.games), "--tc", args.tc, "--concurrency", str(args.concurrency), "--state", state]
    for o in args.engine_opt or []:
        cmd += ["--a-opt", o]
    for o in anchor["opts"]:
        cmd += ["--b-opt", o]
    if args.book:
        cmd += ["--book", args.book]
    flags = 0
    if os.name == "nt":
        flags = 0x00004000  # BELOW_NORMAL_PRIORITY_CLASS, inherited by the engines, so the computer stays usable
    proc = subprocess.Popen(cmd, creationflags=flags)
    try:
        while proc.poll() is None:
            if past(args.until):
                print(f"\n{args.until} reached: stopping; run the same command again to continue.", flush=True)
                proc.terminate()
                proc.wait(timeout=30)
                return False
            time.sleep(5)
    except KeyboardInterrupt:
        proc.terminate()
        proc.wait(timeout=30)
        raise
    return True


def report(args, anchors):
    rows, num, den = [], 0.0, 0.0
    for a in anchors:
        w, d, l = score_of(os.path.join(args.out, a["name"] + ".state"), args.games)
        e = elo_and_error(w, d, l)
        if e is None:
            rows.append(f"{a['name']:>12}  {a['rating']:6.0f}  {w:4d} {d:4d} {l:4d}   –")
            continue
        elo, err, s = e
        perf = a["rating"] + elo
        rows.append(f"{a['name']:>12}  {a['rating']:6.0f}  {w:4d} {d:4d} {l:4d}  {s * 100:5.1f}%  {elo:+7.1f} ± {err:5.1f}  -> {perf:6.0f}")
        if 0.05 <= s <= 0.95 and err > 0:
            num += perf / err ** 2
            den += 1 / err ** 2
    text = ["anchor        rating     W    D    L   score    Elo diff        performance"] + rows
    if den > 0:
        text.append(f"\nrsengine estimate: {num / den:.0f} ± {1 / math.sqrt(den):.0f} (95%, anchors combined)")
    out = "\n".join(text)
    print(out, flush=True)
    with open(os.path.join(args.out, "result.txt"), "w", encoding="utf-8") as f:
        f.write(out + "\n")


def main():
    ap = argparse.ArgumentParser(description="rsengine gauntlet against anchor engines")
    ap.add_argument("--engine", required=True, help="rsengine executable")
    ap.add_argument("--engine-opt", action="append", help="UCI option for rsengine, e.g. EvalFile=x.rsnnue")
    ap.add_argument("--anchors", default=os.path.join(HERE, "anchors.txt"))
    ap.add_argument("--games", type=int, default=400, help="games per anchor")
    ap.add_argument("--tc", default="10+0.1")
    ap.add_argument("--concurrency", type=int, default=4, help="two engines run per game, so a quarter of the threads is enough")
    ap.add_argument("--book", default=None)
    ap.add_argument("--until", default=None, help="HH:MM: stop at this time of day (the state files keep the games)")
    ap.add_argument("--out", default="runs/gauntlet")
    ap.add_argument("--report", action="store_true", help="only print the result of the games played so far")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    anchors = read_anchors(args.anchors)
    if not args.report:
        for a in anchors:  # check all of them before the first game, so a wrong path shows at once
            a["exe"] = find_exe(a["exe"])
        for exe in sorted({a["exe"] for a in anchors}):
            print(f"anchor engine: {exe}", flush=True)
        for a in anchors:
            if past(args.until):
                print(f"{args.until} reached; nothing started.", flush=True)
                break
            print(f"\n=== {a['name']} ({a['rating']:.0f}) ===", flush=True)
            if not run_match(args, a, os.path.join(args.out, a["name"] + ".state")):
                break
    report(args, anchors)


if __name__ == "__main__":
    main()

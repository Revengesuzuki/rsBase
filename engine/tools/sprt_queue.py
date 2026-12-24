#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Runs a queue of SPRT tests between engine configurations, one candidate after another.

Each candidate is a set of search options that are not listed in the "uci" reply (see src/search/tune.hpp). Engine A is the
exe with the candidate's options, engine B the same exe with the defaults. A test ends when the SPRT decides:
  H1 -> the candidate is better (keep it), H0 -> it is not.
Finished candidates are written to the results file and skipped next time, so the queue can be stopped (close the window)
and started again at any time.

Format of the queue file (one candidate per line, '#' = comment):
    name: Option=Value [Option=Value ...]
An option written as @Name=Value is given to both engines (e.g. @Threads=4 for a test with several threads).
Example:
    probcut: ProbCut=1
    rfp_70: RfpMargin=70
"""
import argparse
import datetime
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def read_queue(path):
    items = []
    with open(path, encoding="utf-8") as f:
        for raw in f:
            line = raw.split("#", 1)[0].strip()
            if not line or ":" not in line:
                continue
            name, opts = line.split(":", 1)
            opts = opts.split()
            if all("=" in o for o in opts) and opts:
                items.append((name.strip(), opts))
    return items


def done_names(path):
    names = set()
    if os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            for line in f:
                if line.startswith("|") and not line.startswith("| candidate") and not line.startswith("| aday") and not line.startswith("|--"):
                    names.add(line.split("|")[1].strip())
    return names


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", required=True)
    ap.add_argument("--opt", action="append", default=[], help="option for BOTH engines, Name=Value")
    ap.add_argument("--queue", default=os.path.join(HERE, "candidates.txt"))
    ap.add_argument("--results", default=os.path.join(HERE, "sprt_results.md"))
    ap.add_argument("--tc", default="10+0.1")
    ap.add_argument("--concurrency", type=int, default=4)
    ap.add_argument("--elo0", type=float, default=0.0)
    ap.add_argument("--elo1", type=float, default=5.0)
    ap.add_argument("--max-games", type=int, default=30000)
    args = ap.parse_args()

    queue = read_queue(args.queue)
    done = done_names(args.results)
    todo = [q for q in queue if q[0] not in done]
    print(f"{len(queue)} candidates, {len(queue) - len(todo)} already done, {len(todo)} to run", flush=True)
    if not os.path.isfile(args.results):
        with open(args.results, "w", encoding="utf-8") as f:
            f.write("# SPRT results\n\n| candidate | options | games | Elo | result | date |\n|--|--|--|--|--|--|\n")

    for name, opts in todo:
        print(f"\n=== {name}: {' '.join(opts)} ===", flush=True)
        cmd = [sys.executable, os.path.join(HERE, "match.py"), "--a", args.engine, "--b", args.engine,
               "--games", str(args.max_games), "--tc", args.tc, "--concurrency", str(args.concurrency),
               "--sprt", str(args.elo0), str(args.elo1)]
        for o in args.opt:
            cmd += ["--a-opt", o, "--b-opt", o]
        for o in opts:
            if o.startswith("@"):          # @Name=Value is for both engines (e.g. @Threads=4)
                cmd += ["--a-opt", o[1:], "--b-opt", o[1:]]
            else:
                cmd += ["--a-opt", o]
        games, elo, verdict = "?", "?", "inconclusive"
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
        for line in p.stdout:
            line = line.rstrip()
            if line.startswith("game "):
                m = re.match(r"game\s+(\d+)/", line)
                if m:
                    games = m.group(1)
                if int(games) % 50 == 0:
                    print(line, flush=True)
            elif line.startswith("Elo difference:"):
                elo = line.split(":", 1)[1].split("(")[0].strip()
                print(line, flush=True)
            elif line.startswith("SPRT"):
                verdict = "H1 (gain)" if "H1" in line else "H0 (no gain)" if "H0" in line else "no decision"
                print(line, flush=True)
            elif line.startswith("openings:"):
                print(line, flush=True)
        p.wait()
        if p.returncode != 0:
            print(f"match.py failed for {name} (exit {p.returncode}); stopping", flush=True)
            return 1
        with open(args.results, "a", encoding="utf-8") as f:
            f.write(f"| {name} | {' '.join(opts)} | {games} | {elo} | {verdict} | "
                    f"{datetime.datetime.now():%Y-%m-%d %H:%M} |\n")
    print("\nqueue finished", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())

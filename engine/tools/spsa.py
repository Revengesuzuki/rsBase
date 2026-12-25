#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Tunes rsengine's search parameters (src/search/tune.cpp) with SPSA.

SPSA (simultaneous perturbation stochastic approximation) is the usual way to tune the numbers in an engine's search
(Fishtest for Stockfish, OpenBench for many others). Every step moves all parameters a little up or down at random, plays
a pair of games between the "+" and the "-" version (same opening, colours swapped) and nudges the values towards the side
that scored better. After a few thousand pairs the values settle.

Needs only Python 3.8+ and tools/match.py in the same folder. The engine does not have to be rebuilt, because the values
are sent with "setoption". The run can be stopped at any time (Ctrl+C or closing the window) and continues where it
stopped, because its state is kept in tools/spsa_state.json.

The results are only suggestions. Check the final values with an SPRT against the defaults (the script prints a line for
tools/candidates.txt) before making them the new defaults.

Examples
  # tune the parameters in tools/spsa_params.txt, 3000 game pairs, 4 games at a time
  python tools/spsa.py --engine engine/rsengine.exe --pairs 3000 --tc 4+0.04 --concurrency 4

  # show the current values of a run without playing
  python tools/spsa.py --engine engine/rsengine.exe --status
"""
import argparse
import json
import os
import random
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import match  # noqa: E402  (Engine, play_game, OPENINGS)

# the values Fishtest uses
ALPHA, GAMMA = 0.602, 0.101


def load_params(path):
    """Reads lines of the form: Name start min max c_end r_end   (# starts a comment)."""
    params = []
    with open(path) as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            name, start, lo, hi, c_end, r_end = line.split()
            params.append({"name": name, "start": float(start), "min": float(lo), "max": float(hi),
                           "c_end": float(c_end), "r_end": float(r_end)})
    if not params:
        raise SystemExit(f"no parameters in {path}")
    return params


class Spsa:
    def __init__(self, params, pairs, state_path, status=False):
        self.params = params
        self.N = pairs
        self.A = 0.1 * pairs
        self.state_path = state_path
        self.k = 0
        self.theta = {p["name"]: p["start"] for p in params}
        self.score = [0, 0, 0]   # pairs won by +, drawn pairs, pairs won by -
        if os.path.isfile(state_path):
            with open(state_path) as f:
                st = json.load(f)
            same = st.get("names") == [p["name"] for p in params]
            if status:                 # only looks at the run, so --pairs is not needed and the file stays
                if not same:
                    raise SystemExit(f"{state_path} belongs to another parameter list (--params)")
                self.N = pairs = st["pairs"]
            same = same and st.get("pairs") == pairs
            if same:
                self.k, self.theta, self.score = st["k"], st["theta"], st.get("score", [0, 0, 0])
                print(f"resuming at pair {self.k}/{pairs}", flush=True)
            else:
                print("the parameter list or --pairs changed: starting a new run "
                      f"(the old state stays in {state_path}.old)", flush=True)
                os.replace(state_path, state_path + ".old")
        self.lock = threading.Lock()

    def coeffs(self, p, k):
        c = p["c_end"] * self.N ** GAMMA
        a = p["r_end"] * p["c_end"] ** 2 * (self.A + self.N) ** ALPHA
        c_k = c / (k + 1) ** GAMMA
        a_k = a / (self.A + k + 1) ** ALPHA
        return c_k, a_k / c_k ** 2   # size of the perturbation, learning rate R_k

    def next_job(self):
        """Values for the + and the - engine in the next pair, or None when finished"""
        with self.lock:
            if self.k >= self.N:
                return None
            k = self.k
            self.k += 1
            plus, minus, flips = {}, {}, {}
            for p in self.params:
                c_k, _ = self.coeffs(p, k)
                d = random.choice((-1, 1))
                flips[p["name"]] = d
                t = self.theta[p["name"]]
                plus[p["name"]] = int(round(min(p["max"], max(p["min"], t + c_k * d))))
                minus[p["name"]] = int(round(min(p["max"], max(p["min"], t - c_k * d))))
            return k, plus, minus, flips

    def update(self, k, flips, result):
        """result: score of + minus score of - over the pair (-2..2)"""
        with self.lock:
            for p in self.params:
                c_k, R_k = self.coeffs(p, k)
                t = self.theta[p["name"]] + R_k * c_k * result * flips[p["name"]]
                self.theta[p["name"]] = min(p["max"], max(p["min"], t))
            self.score[0 if result > 0 else 2 if result < 0 else 1] += 1
            self.save()

    def save(self):
        tmp = self.state_path + ".tmp"
        with open(tmp, "w") as f:
            json.dump({"names": [p["name"] for p in self.params], "pairs": self.N, "k": self.k,
                       "theta": self.theta, "score": self.score}, f, indent=1)
        os.replace(tmp, self.state_path)

    def values(self):
        return {n: int(round(v)) for n, v in self.theta.items()}


def main():
    ap = argparse.ArgumentParser(description="SPSA tuner for rsengine search parameters")
    ap.add_argument("--engine", required=True, help="rsengine executable")
    ap.add_argument("--params", default=os.path.join(HERE, "spsa_params.txt"))
    ap.add_argument("--state", default=os.path.join(HERE, "spsa_state.json"))
    ap.add_argument("--pairs", type=int, default=3000, help="game pairs (2 games each)")
    ap.add_argument("--tc", default="4+0.04", help="base+inc in seconds; short is fine for SPSA")
    ap.add_argument("--concurrency", type=int, default=2)
    ap.add_argument("--opt", action="append", help="UCI option for both sides, e.g. Threads=1")
    ap.add_argument("--max-plies", type=int, default=400)
    ap.add_argument("--resign-cp", type=int, default=1000)
    ap.add_argument("--margin-ms", type=int, default=50)
    ap.add_argument("--status", action="store_true", help="print the current values and stop")
    args = ap.parse_args()
    base, inc = args.tc.split("+") if "+" in args.tc else (args.tc, "0")
    args.base_ms, args.inc_ms, args.movetime = int(float(base) * 1000), int(float(inc) * 1000), 0

    params = load_params(args.params)
    spsa = Spsa(params, args.pairs, args.state, args.status)
    if args.status:
        report(spsa, params)
        return

    openings = match.OPENINGS
    book = os.path.join(HERE, "openings.txt")
    if os.path.isfile(book):
        with open(book) as f:
            lines = [l.strip() for l in f if l.strip() and not l.startswith("#")]
        if lines:
            openings = lines
    common = match.parse_opts(args.opt)
    t0 = time.time()
    done = {"n": 0}

    def worker():
        plus = match.Engine([args.engine], common, "plus")
        minus = match.Engine([args.engine], common, "minus")
        ref = match.Engine([args.engine], {}, "referee")
        try:
            while True:
                job = spsa.next_job()
                if job is None:
                    return
                k, pv, mv, flips = job
                for e, vals in ((plus, pv), (minus, mv)):
                    for n, v in vals.items():
                        e.send(f"setoption name {n} value {v}")
                    e.send("isready")
                    e.wait_for("readyok")
                opening = random.choice(openings)
                r1, _ = match.play_game(plus, minus, ref, opening, args)        # + plays White
                r2, _ = match.play_game(minus, plus, ref, opening, args)        # + plays Black
                result = (r1 + (1.0 - r2)) - ((1.0 - r1) + r2)
                spsa.update(k, flips, result)
                with spsa.lock:
                    done["n"] += 1
                    n = done["n"]
                if n % 10 == 0:
                    rate = n / max(1.0, time.time() - t0)
                    left = (args.pairs - spsa.k) / max(rate, 1e-9) / 3600
                    vals = " ".join(f"{k2}={v2}" for k2, v2 in spsa.values().items())
                    print(f"pair {spsa.k}/{args.pairs}  (+{spsa.score[0]} ={spsa.score[1]} -{spsa.score[2]})  "
                          f"~{left:.1f} h left  {vals}", flush=True)
        finally:
            for e in (plus, minus, ref):
                e.quit()

    threads = [threading.Thread(target=worker, daemon=True) for _ in range(max(1, args.concurrency))]
    for t in threads:
        t.start()
    try:
        while any(t.is_alive() for t in threads):
            time.sleep(0.5)
    except KeyboardInterrupt:
        print("\nstopped; run the same command again to continue", flush=True)
    report(spsa, params)


def report(spsa, params):
    print(f"\n=== SPSA after {spsa.k}/{spsa.N} pairs ===")
    vals = spsa.values()
    changed = []
    for p in params:
        v = vals[p["name"]]
        mark = "" if v == int(p["start"]) else f"   (start {int(p['start'])})"
        print(f"  {p['name']:<16} {v}{mark}")
        if v != int(p["start"]):
            changed.append(f"{p['name']}={v}")
    if changed:
        print("\nCheck it with an SPRT: add this line to tools/candidates.txt")
        print("  spsa_tuned: " + " ".join(changed))


if __name__ == "__main__":
    main()

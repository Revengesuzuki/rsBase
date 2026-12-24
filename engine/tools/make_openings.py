#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Generates balanced openings for engine matches.

Each opening is a few random legal moves from the start position. It is kept only if the engine scores the final position
as roughly balanced. Usage:
    python tools/make_openings.py --engine ./rsengine --out tools/openings.txt --count 3000
"""
import argparse
import random
import re
import subprocess

MOVE_RE = re.compile(r"[a-h][1-8][a-h][1-8][qrbn]?")


class UCI:
    def __init__(self, path, options):
        self.p = subprocess.Popen([path], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  universal_newlines=True, bufsize=1)
        self.send("uci"); self.wait("uciok")
        for k, v in options.items():
            self.send(f"setoption name {k} value {v}")
        self.send("isready"); self.wait("readyok")

    def send(self, s):
        self.p.stdin.write(s + "\n"); self.p.stdin.flush()

    def wait(self, prefix):
        out = []
        while True:
            line = self.p.stdout.readline()
            if not line:
                raise RuntimeError("engine exited")
            line = line.strip(); out.append(line)
            if line.startswith(prefix):
                return out

    def legal_moves(self, moves):
        self.send("position startpos moves " + " ".join(moves) if moves else "position startpos")
        self.send("perft 1")
        out = self.wait("Total")   # perft prints "<move>: <count>" lines and then "Total: N"
        moves = []
        for l in out:
            m = l.split(":")[0].strip()
            if MOVE_RE.fullmatch(m):
                moves.append(m)
        return moves

    def score(self, moves, depth):
        self.send("position startpos moves " + " ".join(moves))
        self.send(f"go depth {depth}")
        sc = None
        for l in self.wait("bestmove"):
            if " score cp " in l:
                sc = int(l.split(" score cp ")[1].split()[0])
            elif " score mate " in l:
                sc = 100000
        return sc

    def quit(self):
        try:
            self.send("quit"); self.p.wait(timeout=5)
        except Exception:
            self.p.kill()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", required=True)
    ap.add_argument("--opt", action="append", default=[], help="UCI option Name=Value")
    ap.add_argument("--out", default="tools/openings.txt")
    ap.add_argument("--count", type=int, default=3000)
    ap.add_argument("--plies", type=int, default=8, help="random plies per opening (default 8)")
    ap.add_argument("--depth", type=int, default=8)
    ap.add_argument("--max-cp", type=int, default=60, help="keep |score| <= this (default 60)")
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    opts = dict(o.split("=", 1) for o in args.opt)
    rng = random.Random(args.seed)
    eng = UCI(args.engine, opts)
    seen, out = set(), []
    tries = 0
    while len(out) < args.count and tries < args.count * 20:
        tries += 1
        moves = []
        for _ in range(args.plies):
            legal = eng.legal_moves(moves)
            if not legal:
                break
            moves.append(rng.choice(legal))
        if len(moves) < args.plies:
            continue
        key = " ".join(moves)
        if key in seen:
            continue
        seen.add(key)
        sc = eng.score(moves, args.depth)
        if sc is not None and abs(sc) <= args.max_cp:
            out.append(key)
            if len(out) % 250 == 0:
                print(f"{len(out)} openings ({tries} tried)", flush=True)
    eng.quit()
    with open(args.out, "w") as f:
        f.write("\n".join(out) + "\n")
    print(f"wrote {len(out)} openings to {args.out}")


if __name__ == "__main__":
    main()

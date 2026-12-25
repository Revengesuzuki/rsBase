#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Plays matches between two builds or configurations of rsengine (Windows / Linux / macOS).

Needs only Python 3.8+, no extra packages. Each opening is played twice with colours swapped. rsengine itself decides when
a game is over (mate, stalemate, repetition, 50 moves, material) through its "gamestate" command, so the rules are exactly
the engine's.

Examples
  # new NNUE vs built-in evaluation, 10s+0.1s, 2 games in parallel
  python tools/match.py --a ./rsengine --a-opt "EvalFile=rs.rsnnue" --b ./rsengine \
                        --games 200 --tc 10+0.1 --concurrency 2

  # two different executables (old vs new build)
  python tools/match.py --a ./rsengine_new --b ./rsengine_old --games 100 --tc 5+0.05

  # SPRT: keep playing until it is statistically clear whether A is better
  # (H0: A is not better than elo0, H1: A is at least elo1 better). --games is the upper limit.
  python tools/match.py --a ./rsengine_new --b ./rsengine_old --sprt 0 5 --games 20000 --tc 8+0.08
"""
import argparse
import math
import random
import os
import queue
import subprocess
import sys
import threading
import time

# balanced, common opening lines (UCI)
OPENINGS = [
    "e2e4 e7e5 g1f3 b8c6", "e2e4 e7e5 g1f3 b8c6 f1b5 a7a6", "e2e4 e7e5 g1f3 b8c6 f1c4 f8c5",
    "e2e4 e7e5 g1f3 g8f6", "e2e4 c7c5 g1f3 d7d6", "e2e4 c7c5 g1f3 b8c6", "e2e4 c7c5 g1f3 e7e6",
    "e2e4 c7c5 b1c3 b8c6", "e2e4 e7e6 d2d4 d7d5", "e2e4 c7c6 d2d4 d7d5", "e2e4 d7d6 d2d4 g8f6",
    "e2e4 g7g6 d2d4 f8g7", "e2e4 d7d5 e4d5 d8d5", "e2e4 g8f6 e4e5 f6d5", "d2d4 d7d5 c2c4 e7e6",
    "d2d4 d7d5 c2c4 c7c6", "d2d4 d7d5 c2c4 d5c4", "d2d4 g8f6 c2c4 e7e6", "d2d4 g8f6 c2c4 g7g6",
    "d2d4 g8f6 c2c4 c7c5", "d2d4 g8f6 g1f3 e7e6", "d2d4 d7d5 g1f3 g8f6", "d2d4 f7f5 g2g3 g8f6",
    "d2d4 g8f6 c1g5 e7e6", "c2c4 e7e5 b1c3 g8f6", "c2c4 g8f6 b1c3 e7e6", "c2c4 c7c5 g1f3 b8c6",
    "g1f3 d7d5 g2g3 g8f6", "g1f3 g8f6 c2c4 g7g6", "g2g3 d7d5 f1g2 g8f6", "b2b3 e7e5 c1b2 b8c6",
    "e2e4 e7e5 f2f4 e5f4", "e2e4 e7e5 b1c3 g8f6", "d2d4 e7e6 c2c4 f8b4", "e2e4 b7b6 d2d4 c8b7",
    "d2d4 d7d5 c1f4 g8f6", "e2e4 c7c5 c2c3 g8f6", "e2e4 e7e5 d2d4 e5d4", "c2c4 e7e6 g1f3 d7d5",
    "d2d4 g8f6 g1f3 g7g6",
]


class Engine:
    def __init__(self, cmd, options, name):
        self.name = name
        self.time_used = 0.0
        self.moves = 0
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, text=True, bufsize=1)
        self.send("uci")
        self.wait_for("uciok")
        for k, v in options.items():
            self.send(f"setoption name {k} value {v}")
        self.send("isready")
        self.wait_for("readyok")

    def send(self, s):
        self.p.stdin.write(s + "\n")
        self.p.stdin.flush()

    def wait_for(self, prefix):
        lines = []
        while True:
            line = self.p.stdout.readline()
            if not line:
                raise RuntimeError(f"{self.name} exited unexpectedly")
            line = line.strip()
            lines.append(line)
            if line.startswith(prefix):
                return line, lines

    def new_game(self):
        self.send("ucinewgame")
        self.send("isready")
        self.wait_for("readyok")

    def go(self, moves, wtime, btime, inc_ms, movetime):
        self.send("position startpos moves " + " ".join(moves) if moves else "position startpos")
        if movetime:
            self.send(f"go movetime {movetime}")
        else:
            self.send(f"go wtime {max(1, int(wtime))} btime {max(1, int(btime))} winc {inc_ms} binc {inc_ms}")
        line, lines = self.wait_for("bestmove")
        score = None
        for l in reversed(lines):
            if " score cp " in l:
                score = int(l.split(" score cp ")[1].split()[0]); break
            if " score mate " in l:
                m = int(l.split(" score mate ")[1].split()[0]); score = 100000 if m > 0 else -100000; break
        parts = line.split()
        return (parts[1] if len(parts) > 1 else "0000"), score

    def gamestate(self, moves):
        self.send("position startpos moves " + " ".join(moves) if moves else "position startpos")
        self.send("gamestate")
        line, _ = self.wait_for("gamestate")
        parts = line.split()
        return parts[1], parts[3]

    def quit(self):
        try:
            self.send("quit")
            self.p.wait(timeout=5)
        except Exception:
            self.p.kill()


def parse_opts(lst):
    d = {}
    for item in lst or []:
        k, v = item.split("=", 1)
        d[k] = v
    return d


def play_game(white, black, referee, opening, args):
    """Returns 1.0 / 0.5 / 0.0 from White's point of view, and the reason as a string."""
    moves = opening.split()
    base_ms, inc_ms = args.base_ms, args.inc_ms
    clock = {"w": base_ms, "b": base_ms}
    adj_count, adj_white = 0, None
    for e in (white, black):
        e.new_game()
    while True:
        state, stm = referee.gamestate(moves)
        if state == "checkmate":
            return (0.0 if stm == "w" else 1.0), "checkmate"
        if state != "ongoing":
            return 0.5, state
        if len(moves) >= args.max_plies:
            return 0.5, "max_plies"
        eng = white if stm == "w" else black
        t0 = time.perf_counter()
        mv, score = eng.go(moves, clock["w"], clock["b"], inc_ms, args.movetime)
        used = (time.perf_counter() - t0) * 1000.0
        eng.time_used += used
        eng.moves += 1
        if not args.movetime:
            clock[stm] -= used
            if clock[stm] < -args.margin_ms:
                print(f"time forfeit ({eng.name}): {used:.0f} ms for the move, {clock[stm] + used:.0f} ms were left; "
                      f"position startpos moves {' '.join(moves)}", flush=True)
                return (0.0 if stm == "w" else 1.0), f"time forfeit ({eng.name})"
            clock[stm] += inc_ms
        if mv in ("0000", "(none)"):
            return 0.5, f"no move from {eng.name}"
        moves.append(mv)
        # resignation: both engines have reported a decisive score for the same side, several moves in a row
        if score is not None and abs(score) >= args.resign_cp:
            white_wins = (stm == "w") == (score > 0)
            adj_count = adj_count + 1 if white_wins == adj_white else 1
            adj_white = white_wins
            if adj_count >= 6:
                return (1.0 if white_wins else 0.0), "adjudicated"
        else:
            adj_count = 0


def elo_stats(w, d, l):
    n = w + d + l
    if n == 0:
        return 0.0, 0.0, 0.5
    score = (w + 0.5 * d) / n
    score_c = min(max(score, 1e-6), 1 - 1e-6)
    elo = -400.0 * math.log10(1.0 / score_c - 1.0)
    var = (w * (1 - score) ** 2 + d * (0.5 - score) ** 2 + l * (0 - score) ** 2) / n
    se = math.sqrt(var / n) if n > 1 else 0.5
    lo = min(max(score - 1.96 * se, 1e-6), 1 - 1e-6)
    hi = min(max(score + 1.96 * se, 1e-6), 1 - 1e-6)
    err = (-400.0 * math.log10(1.0 / hi - 1.0) - -400.0 * math.log10(1.0 / lo - 1.0)) / 2.0
    los = 0.5 * (1 + math.erf((w - l) / math.sqrt(2.0 * (w + l)))) if (w + l) > 0 else 0.5
    return elo, err, los


def sprt_llr(w, d, l, elo0, elo1):
    """Log-likelihood ratio of the generalized SPRT (trinomial normal approximation, as used by fishtest)"""
    n = w + d + l
    if n == 0 or w + l == 0:
        return 0.0
    x = (w + 0.5 * d) / n
    var = (w * (1 - x) ** 2 + d * (0.5 - x) ** 2 + l * x ** 2) / n
    if var <= 0:
        return 0.0
    s0 = 1.0 / (1.0 + 10 ** (-elo0 / 400.0))
    s1 = 1.0 / (1.0 + 10 ** (-elo1 / 400.0))
    return n * (s1 - s0) * (2 * x - s0 - s1) / (2 * var)


def main():
    ap = argparse.ArgumentParser(description="rsengine match runner")
    ap.add_argument("--a", required=True, help="engine A executable (the candidate)")
    ap.add_argument("--b", required=True, help="engine B executable (the baseline)")
    ap.add_argument("--a-opt", action="append", help="UCI option for A, e.g. EvalFile=rs.rsnnue")
    ap.add_argument("--b-opt", action="append", help="UCI option for B")
    ap.add_argument("--games", type=int, default=100)
    ap.add_argument("--tc", default="10+0.1", help="base+inc in seconds (e.g. 10+0.1)")
    ap.add_argument("--movetime", type=int, default=0, help="fixed ms per move instead of --tc")
    ap.add_argument("--concurrency", type=int, default=1)
    ap.add_argument("--max-plies", type=int, default=400)
    ap.add_argument("--resign-cp", type=int, default=1000)
    ap.add_argument("--margin-ms", type=int, default=30, help="allowed clock overrun before forfeit")
    ap.add_argument("--sprt", nargs=2, type=float, metavar=("ELO0", "ELO1"),
                    help="stop early via SPRT, e.g. --sprt 0 5")
    ap.add_argument("--book", default=None,
                    help="opening file, one line of UCI moves each (default: tools/openings.txt if present, "
                         "else the built-in 40 lines)")
    ap.add_argument("--seed", type=int, default=0, help="shuffle seed for the opening order")
    ap.add_argument("--state", default=None,
                    help="file that records every finished game; running again with the same file and the same "
                         "settings skips those games and continues the count (survives a crash or restart)")
    ap.add_argument("--alpha", type=float, default=0.05)
    ap.add_argument("--beta", type=float, default=0.05)
    args = ap.parse_args()
    lower = math.log(args.beta / (1 - args.alpha))
    upper = math.log((1 - args.beta) / args.alpha)
    stop = threading.Event()
    verdict = {"v": None}
    base, inc = args.tc.split("+") if "+" in args.tc else (args.tc, "0")
    args.base_ms, args.inc_ms = int(float(base) * 1000), int(float(inc) * 1000)

    openings = OPENINGS
    book = args.book or os.path.join(os.path.dirname(os.path.abspath(__file__)), "openings.txt")
    if os.path.isfile(book):
        with open(book) as f:
            lines = [l.strip() for l in f if l.strip() and not l.startswith("#")]
        if lines:
            openings = lines
            random.Random(args.seed).shuffle(openings)
    print(f"openings: {len(openings)} ({book if openings is not OPENINGS else 'built-in'})", flush=True)

    res = {"w": 0, "d": 0, "l": 0}
    reasons = {}
    done = set()
    if args.state and os.path.isfile(args.state):
        with open(args.state) as f:
            for line in f:
                parts = line.strip().split(None, 2)       # the reason can have spaces
                if len(parts) != 3:
                    continue                              # a line cut off by the restart
                i, sc, why = int(parts[0]), float(parts[1]), parts[2]
                if i in done or i >= args.games:
                    continue
                done.add(i)
                res["w" if sc == 1.0 else "d" if sc == 0.5 else "l"] += 1
                reasons[why] = reasons.get(why, 0) + 1
        if done:
            print(f"resumed: {len(done)} games from {args.state}", flush=True)
    state_f = open(args.state, "a") if args.state else None

    jobs = queue.Queue()
    for i in range(args.games):
        if i not in done:
            jobs.put((i, openings[(i // 2) % len(openings)], i % 2 == 0))  # every opening twice, with colours swapped
    timing = {"A": [0.0, 0], "B": [0.0, 0]}
    lock = threading.Lock()
    a_opts, b_opts = parse_opts(args.a_opt), parse_opts(args.b_opt)

    def worker():
        a = Engine([args.a], a_opts, "A")
        b = Engine([args.b], b_opts, "B")
        ref = Engine([args.a], {}, "referee")
        try:
            while not stop.is_set():
                try:
                    i, opening, a_white = jobs.get_nowait()
                except queue.Empty:
                    return
                white, black = (a, b) if a_white else (b, a)
                r, why = play_game(white, black, ref, opening, args)
                a_score = r if a_white else 1.0 - r
                if stop.is_set() and verdict["v"]:
                    return                                 # the SPRT has already decided, so do not count games that
                                                           # end later
                with lock:
                    if state_f:
                        state_f.write(f"{i} {a_score} {why}\n"); state_f.flush()
                    res["w" if a_score == 1.0 else "d" if a_score == 0.5 else "l"] += 1
                    reasons[why] = reasons.get(why, 0) + 1
                    n = res["w"] + res["d"] + res["l"]
                    elo, err, los = elo_stats(res["w"], res["d"], res["l"])
                    extra = ""
                    if args.sprt and not stop.is_set():
                        llr = sprt_llr(res["w"], res["d"], res["l"], args.sprt[0], args.sprt[1])
                        extra = f"  LLR {llr:+.2f} [{lower:.2f},{upper:.2f}]"
                        if llr >= upper:
                            verdict["v"] = "H1 accepted: A is better (keep the change)"; stop.set()
                        elif llr <= lower:
                            verdict["v"] = "H0 accepted: A is not better (reject the change)"; stop.set()
                    print(f"game {n:4d}/{args.games}  A +{res['w']} ={res['d']} -{res['l']}  "
                          f"Elo {elo:+.1f} +/- {err:.1f}  LOS {los*100:.1f}%{extra}  [{why}]", flush=True)
        finally:
            with lock:
                for e in (a, b):
                    timing[e.name][0] += e.time_used
                    timing[e.name][1] += e.moves
            for e in (a, b, ref):
                e.quit()

    if args.sprt and done:
        llr = sprt_llr(res["w"], res["d"], res["l"], args.sprt[0], args.sprt[1])
        if llr >= upper:
            verdict["v"] = "H1 accepted: A is better (keep the change)"; stop.set()
        elif llr <= lower:
            verdict["v"] = "H0 accepted: A is not better (reject the change)"; stop.set()
    threads = [threading.Thread(target=worker) for _ in range(max(1, args.concurrency))]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    elo, err, los = elo_stats(res["w"], res["d"], res["l"])
    print("\n=== Result (A vs B) ===")
    print(f"A wins {res['w']}, draws {res['d']}, losses {res['l']}")
    print(f"Elo difference: {elo:+.1f} +/- {err:.1f} (95%),  LOS {los*100:.1f}%")
    print("Endings:", ", ".join(f"{k}={v}" for k, v in sorted(reasons.items())))
    for k in ("A", "B"):
        t, m = timing[k]
        if m:
            print(f"Engine {k}: {t / m:.1f} ms per move on average ({m} moves)")
    if args.sprt:
        llr = sprt_llr(res["w"], res["d"], res["l"], args.sprt[0], args.sprt[1])
        print(f"SPRT [{args.sprt[0]:g}, {args.sprt[1]:g}]: LLR {llr:+.2f} -> "
              + (verdict["v"] or "inconclusive (game limit reached)"))


if __name__ == "__main__":
    main()

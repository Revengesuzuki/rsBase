# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Asks rsengine for the texts about real games in the same way as the app. For every position it runs a short search
# (score and PV) and then "describe fen F eval cp S prev P keys 1 pv ...", and for every move "explain fen F played M
# forms 1 prev P before S after S best ... reply ...". It writes one JSON line per game ({"game", "moves", "texts",
# "move_texts"}), which two tests in the app's commentary.rs read (plan_events_over_a_corpus,
# sentence_rates_over_a_corpus). A test tool that is not shipped.
#   python tools/describe_corpus.py <games.pgn> <out.jsonl> <games> <max plies> <depth>
#   (after make; needs python-chess: pip install chess; every 97th game of 40+ plies is taken)
import chess, chess.pgn, json, os, subprocess, sys
pgn_path, out_path, n_games, max_plies, depth = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
engine_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
exe = os.path.join(engine_dir, "rsengine.exe" if os.name == "nt" else "rsengine")
eng = subprocess.Popen([exe], cwd=engine_dir, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
def send(s): eng.stdin.write(s + "\n"); eng.stdin.flush()
def until(prefix):
    while True:
        l = eng.stdout.readline()
        if not l: raise SystemExit("engine died")
        if l.startswith(prefix): return l.rstrip("\n")
send("uci"); until("uciok"); send("setoption name Threads value 1"); send("isready"); until("readyok")
games = []
with open(pgn_path, encoding="utf-8", errors="replace") as f:
    i = 0
    while len(games) < n_games:
        g = chess.pgn.read_game(f)
        if g is None: break
        i += 1
        if i % 97 == 0 and len(list(g.mainline_moves())) >= 40: games.append(g)
out = open(out_path, "w")
for gi, g in enumerate(games):
    b = g.board(); moves = []; texts = []; prev = None; fens = []; scores = []; pvs = []
    for ply in range(max_plies + 1):
        fen = b.fen()
        send("position fen " + fen); send(f"go depth {depth}")
        score, pv = None, []
        while True:
            l = eng.stdout.readline().split()
            if not l: continue
            if l[0] == "bestmove": break
            if l[0] == "info" and "score" in l and "pv" in l:
                k = l.index("score"); kind, val = l[k+1], int(l[k+2])
                if b.turn == chess.BLACK: val = -val
                score = f"{kind} {val}"; pv = l[l.index("pv")+1:]
        fens.append(fen); scores.append(score); pvs.append(pv)
        cmd = f"describe fen {fen}" + (f" eval {score}" if score else "") + (f" prev {prev}" if prev else "") + " keys 1" + (" pv " + " ".join(pv[:16]) if pv else "")
        send(cmd)
        texts.append(eng.stdout.readline().rstrip("\n"))
        if ply == max_plies or b.is_game_over(): break
        mv = list(g.mainline_moves())[ply] if ply < len(list(g.mainline_moves())) else None
        if mv is None: break
        prev = fen; moves.append(mv.uci()); b.push(mv)
    # the texts about the moves, requested as the app does: scores from the mover's point of view, and the engine's
    # line before the move ("best") and after it ("reply")
    def mover_score(sc, white):
        if not sc: return None
        kind, v = sc.split()
        return f"{kind} {int(v) if white else -int(v)}"
    move_texts = []
    for i, mv in enumerate(moves):
        if i + 1 >= len(fens): break
        white = " w " in fens[i]
        cmd = f"explain fen {fens[i]} played {mv} forms 1"
        if i > 0:
            cmd += f" prev {moves[i-1]}"
            ps = mover_score(scores[i-1], white)
            if ps: cmd += f" prevscore {ps}"
        for word, sc in (("before", scores[i]), ("after", scores[i+1])):
            ms = mover_score(sc, white)
            if ms: cmd += f" {word} {ms}"
        if pvs[i]: cmd += " best " + " ".join(pvs[i][:10])
        if pvs[i+1]: cmd += " reply " + " ".join(pvs[i+1][:10])
        send(cmd)
        move_texts.append(eng.stdout.readline().rstrip("\n"))
    out.write(json.dumps({"game": f'{g.headers.get("White")} - {g.headers.get("Black")}', "moves": moves, "texts": texts, "move_texts": move_texts}) + "\n"); out.flush()
    print(gi, len(moves), flush=True)
send("quit")

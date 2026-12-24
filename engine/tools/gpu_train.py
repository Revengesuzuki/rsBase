#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""GPU trainer for rsengine's NNUE (PyTorch). Made for Kaggle's free "GPU T4 x2" notebooks, works on any CUDA GPU.

Trains exactly the network the C++ trainer trains (same inputs, layers, loss, weight limits), only much faster.
Chess logic stays in C++: feature indices come from librsfeatures (make -f rsfeatures.mk), the start weights from
`rsengine gpu export`, and the finished net is quantized by `rsengine gpu import` (the same rounding as the CPU
trainer). Guide: docs/KAGGLE_GPU_TRAINING.md

  python gpu_train.py --data train.rspack --init start.rsf --out-dir run1 --rsengine ../rsengine
  python gpu_train.py --selfcheck --init start.rsf --data train.rspack --reference ref.f32

Progress is saved after every epoch (run1/last.rsf, run1/best.rsf, run1/state.pt); --resume continues a run
that hit Kaggle's 12-hour limit.
"""
import argparse
import json
import math
import os
import queue
import subprocess
import sys
import threading
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rsgpu_common as C  # noqa: E402

try:
    import torch
    import torch.nn.functional as F
except ImportError:  # pragma: no cover
    print("PyTorch is needed (Kaggle notebooks have it)."); raise


# --------------------------------------------------------------------------------------------------- model
class RsNet(torch.nn.Module):
    """NNUETrainer::forward_sample in PyTorch, on whole batches. All weights are in the engine's units."""

    def __init__(self, w, piece_inputs, threat_w_max):
        super().__init__()
        self.ft, self.heads, self.threats = w["ft"], w["heads"], w["threats"]
        self.threat_cols, self.n_inputs, self.piece_inputs = w["threat_cols"], w["n_inputs"], piece_inputs
        self.threat_w_max = float(threat_w_max)
        pad = lambda a: np.vstack([a, np.zeros((1, a.shape[1]), np.float32)])  # row n_inputs = padding (always 0)
        P = lambda a: torch.nn.Parameter(torch.from_numpy(np.ascontiguousarray(a, dtype=np.float32)))
        self.ft_w, self.ft_b, self.psqt = P(pad(w["ft_w"])), P(w["ft_b"]), P(pad(w["psqt"]))
        H = self.heads
        self.l1_w = P(w["l1_w"].reshape(H * C.L1, 2 * self.ft)); self.l1_b = P(w["l1_b"].reshape(H * C.L1))
        self.l2_w = P(w["l2_w"]); self.l2_b = P(w["l2_b"])
        self.out_w = P(w["out_w"]); self.out_b = P(w["out_b"])
        self.clamp_()

    def forward(self, stm, opp, bucket):
        pad = self.n_inputs
        a_s = F.embedding_bag(stm, self.ft_w, mode="sum", padding_idx=pad) + self.ft_b
        a_o = F.embedding_bag(opp, self.ft_w, mode="sum", padding_idx=pad) + self.ft_b
        x = torch.cat([a_s.clamp(0, 127), a_o.clamp(0, 127)], 1)
        B = x.shape[0]
        h = bucket.long() if self.heads > 1 else torch.zeros(B, dtype=torch.long, device=x.device)
        # L1 of every head at once, then keep the sample's own head (with 8 heads this is 8 times a tiny product)
        l1_all = (x @ self.l1_w.t() + self.l1_b).view(B, self.heads, C.L1)
        l1 = torch.gather(l1_all, 1, h.view(B, 1, 1).expand(B, 1, C.L1)).squeeze(1)
        l1 = (l1 / 64.0).clamp(0, 127)
        l2 = (torch.bmm(self.l2_w[h], l1.unsqueeze(2)).squeeze(2) + self.l2_b[h]) / 64.0
        l2 = l2.clamp(0, 127)
        pos = ((self.out_w[h] * l2).sum(1) + self.out_b[h]) / 16.0
        b = bucket.long().view(B, 1)
        ps = F.embedding_bag(stm, self.psqt, mode="sum", padding_idx=pad).gather(1, b) \
            - F.embedding_bag(opp, self.psqt, mode="sum", padding_idx=pad).gather(1, b)
        return ps.squeeze(1) / 32.0 + pos + 12.0

    @torch.no_grad()
    def clamp_(self):
        """Applies the weight limits of the C++ trainer (the engine stores int16 / int8 / int32)."""
        pi = self.piece_inputs
        self.ft_w[:pi].clamp_(-512, 512)
        if self.threats:
            self.ft_w[pi:self.n_inputs].clamp_(-self.threat_w_max, self.threat_w_max)
            if self.threat_cols:
                self.ft_w[pi:self.n_inputs, self.threat_cols:] = 0
        self.ft_w[self.n_inputs].zero_()
        self.psqt[self.n_inputs].zero_()
        self.ft_b.clamp_(-4096, 4096)
        self.psqt.clamp_(-60000, 60000)
        for p in (self.l1_w, self.l2_w, self.out_w):
            p.clamp_(-127, 127)
        for p in (self.l1_b, self.l2_b, self.out_b):
            p.clamp_(-32000, 32000)

    def to_dict(self):
        g = lambda p: p.detach().float().cpu().numpy()
        H = self.heads
        return {"ft": self.ft, "threats": self.threats, "threat_cols": self.threat_cols, "heads": H,
                "n_inputs": self.n_inputs, "ft_w": g(self.ft_w)[:-1], "ft_b": g(self.ft_b), "psqt": g(self.psqt)[:-1],
                "l1_w": g(self.l1_w).reshape(H, C.L1, 2 * self.ft), "l1_b": g(self.l1_b).reshape(H, C.L1),
                "l2_w": g(self.l2_w), "l2_b": g(self.l2_b), "out_w": g(self.out_w), "out_b": g(self.out_b)}


def expand_heads(w, n):
    """One head -> n copies. The output stays the same, and the heads can then specialize by material."""
    if w["heads"] != 1:
        return w
    w = dict(w)
    for k in ("l1_w", "l1_b", "l2_w", "l2_b", "out_w", "out_b"):
        w[k] = np.repeat(w[k], n, axis=0)
    w["heads"] = n
    return w


# --------------------------------------------------------------------------------------------------- data
class Loader:
    """Background threads: slices of the shuffled pack -> feature indices (C++) -> pinned tensors."""

    def __init__(self, lib, pack, lo, hi, threats, batch, threads, seed, device, producers=2):
        self.pack, self.lo, self.hi, self.batch, self.device = pack, lo, hi, batch, device
        self.q = queue.Queue(maxsize=8)
        self.rng = np.random.default_rng(seed)
        self.stop = False
        per = max(1, threads // producers)
        self.batchers = [C.Batcher(lib, threats, batch, per) for _ in range(producers)]
        self.lock = threading.Lock()
        self.chunk = 64          # batches per chunk; the chunks come in random order, and the positions inside a chunk
                                 # are shuffled
        self.next_chunks = []
        self.workers = [threading.Thread(target=self._run, args=(b,), daemon=True) for b in self.batchers]
        for t in self.workers:
            t.start()

    def _next_slice(self):
        with self.lock:
            if not self.next_chunks:
                span = self.batch * self.chunk
                starts = np.arange(self.lo, self.hi - self.batch + 1, span)
                self.rng.shuffle(starts)
                self.next_chunks = list(starts)
            s = int(self.next_chunks.pop())
            return s, min(self.hi, s + self.batch * self.chunk)

    def _run(self, batcher):
        while not self.stop:
            s, e = self._next_slice()
            recs = np.array(self.pack[s:e])
            np.random.default_rng(s).shuffle(recs)
            for i in range(0, len(recs) - self.batch + 1, self.batch):
                stm, opp, bk, tg = batcher.fill(recs[i:i + self.batch])
                item = tuple(torch.from_numpy(a.copy()).pin_memory() if torch.cuda.is_available()
                             else torch.from_numpy(a.copy()) for a in (stm, opp, bk, tg))
                while not self.stop:
                    try:
                        self.q.put(item, timeout=1); break
                    except queue.Full:
                        continue

    def get(self):
        stm, opp, bk, tg = self.q.get()
        d = self.device
        return (stm.to(d, non_blocking=True).long(), opp.to(d, non_blocking=True).long(),
                bk.to(d, non_blocking=True), tg.to(d, non_blocking=True))

    def close(self):
        self.stop = True


@torch.no_grad()
def evaluate(model, lib, pack, lo, hi, threats, wdl_scale, device, threads, batch=32768):
    b = C.Batcher(lib, threats, batch, threads)
    tot, n = 0.0, 0
    for s in range(lo, hi, batch):
        e = min(hi, s + batch)
        stm, opp, bk, tg = (torch.from_numpy(a.copy()).to(device) for a in b.fill(np.array(pack[s:e])))
        cp = model(stm.long(), opp.long(), bk)
        tot += float(((torch.sigmoid(cp / wdl_scale) - tg) ** 2).sum()); n += e - s
    return tot / max(1, n)


# --------------------------------------------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", required=True, help=".rspack file (from `rsengine ingest ... pack_out`)")
    ap.add_argument("--init", required=True, help="start weights .rsf (from `rsengine gpu export`)")
    ap.add_argument("--out-dir", default="gpu_run")
    ap.add_argument("--lib", default=None, help="path to librsfeatures.so (default: next to rsengine)")
    ap.add_argument("--rsengine", default=None, help="rsengine binary: the best net is also written as .rsnnue")
    ap.add_argument("--device", default="cuda:0")
    ap.add_argument("--epochs", type=int, default=0,
                    help="0 = run until --hours is used up; the lr then follows the elapsed time")
    ap.add_argument("--epoch-size", type=int, default=0, help="positions per epoch (0 = the whole training part)")
    ap.add_argument("--batch", type=int, default=16384)
    ap.add_argument("--lr", type=float, default=0.004, help="Adam step in the engine's weight units (start)")
    ap.add_argument("--lr-end", type=float, default=0.0004, help="cosine decay down to this at the last epoch")
    ap.add_argument("--wd", type=float, default=1e-4)
    ap.add_argument("--psqt-lr-scale", type=float, default=16.0)
    ap.add_argument("--wdl-scale", type=float, default=400.0)
    ap.add_argument("--val", type=float, default=0.005, help="fraction kept for validation (the end of the pack)")
    ap.add_argument("--threads", type=int, default=4, help="CPU threads for the feature library")
    ap.add_argument("--buckets", action="store_true", help="8 output heads (copies of the current head at the start)")
    ap.add_argument("--heads-only", action="store_true", help="train only L1/L2/output")
    ap.add_argument("--hours", type=float, default=11.0, help="this session: stop cleanly after this (Kaggle stops at 12 h)")
    ap.add_argument("--total-hours", type=float, default=0.0,
                    help="whole training over several sessions (with --resume), for the lr curve (0 = --hours)")
    ap.add_argument("--resume", action="store_true", help="continue from out-dir/state.pt")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--selfcheck", action="store_true", help="compare with `rsengine gpu reference` and exit")
    ap.add_argument("--reference", default=None, help="the .f32 file `rsengine gpu reference` wrote")
    args = ap.parse_args()

    t_start = time.time()
    torch.manual_seed(args.seed)
    device = torch.device(args.device if torch.cuda.is_available() else "cpu")
    lib = C.load_library(args.lib)
    pack = C.open_pack(args.data)
    N = pack.shape[0]
    w = C.read_rsf(args.init)
    if args.buckets:
        w = expand_heads(w, lib.rs_buckets())
    model = RsNet(w, lib.rs_piece_inputs(), lib.rs_threat_weight_max()).to(device)
    threats = w["threats"]

    if args.selfcheck:
        ref = np.fromfile(args.reference, dtype=np.float32)
        n = len(ref)
        b = C.Batcher(lib, threats, n, args.threads)
        stm, opp, bk, _ = (torch.from_numpy(a.copy()).to(device) for a in b.fill(np.array(pack[:n])))
        with torch.no_grad():
            cp = model(stm.long(), opp.long(), bk).cpu().numpy()
        d = np.abs(cp - ref)
        ok = d.max() < 0.05
        print(f"selfcheck on {device}: {n} positions, max |gpu - c++| = {d.max():.5f} cp, mean {d.mean():.6f} -> "
              f"{'OK' if ok else 'MISMATCH: do not train, open an issue with this output'}")
        sys.exit(0 if ok else 1)

    os.makedirs(args.out_dir, exist_ok=True)
    n_val = max(1, int(N * args.val))
    train_hi = N - n_val
    epoch_size = args.epoch_size or train_hi
    steps_per_epoch = max(1, epoch_size // args.batch)

    dense_w = [model.l1_w, model.l2_w, model.out_w]
    biases = [model.l1_b, model.l2_b, model.out_b]
    groups = [{"params": dense_w, "weight_decay": args.wd, "lr_mul": 1.0},
              {"params": biases, "weight_decay": 0.0, "lr_mul": 1.0}]
    if not args.heads_only:
        groups += [{"params": [model.ft_w], "weight_decay": args.wd, "lr_mul": 1.0},
                   {"params": [model.ft_b], "weight_decay": 0.0, "lr_mul": 1.0},
                   # the C++ trainer decays the PSQT with the base learning rate, so wd / scale keeps lr * wd the same
                   {"params": [model.psqt], "weight_decay": args.wd / args.psqt_lr_scale, "lr_mul": args.psqt_lr_scale}]
    else:
        for p in (model.ft_w, model.ft_b, model.psqt):
            p.requires_grad_(False)
    opt = torch.optim.AdamW(groups, lr=args.lr, betas=(0.9, 0.999), eps=1e-8)

    state_path = os.path.join(args.out_dir, "state.pt")
    log_path = os.path.join(args.out_dir, "log.jsonl")
    epoch0, best, st_elapsed = 0, float("inf"), 0.0
    if args.resume and os.path.exists(state_path):
        st = torch.load(state_path, map_location=device, weights_only=False)
        model.load_state_dict(st["model"]); opt.load_state_dict(st["opt"])
        epoch0, best, st_elapsed = st["epoch"], st["best"], st.get("elapsed", 0.0)
        print(f"resumed after epoch {epoch0} (best val {best:.6f}, {st_elapsed / 3600:.1f} h trained)")

    v0 = evaluate(model, lib, pack, train_hi, N, threats, args.wdl_scale, device, args.threads)
    print(f"{N:,} positions ({train_hi:,} train, {n_val:,} val), {steps_per_epoch} steps of {args.batch} per epoch, "
          f"heads {model.heads}, threats {bool(threats)}, device {device}; val loss at start {v0:.6f}", flush=True)
    if epoch0 == 0:
        best = v0

    loader = Loader(lib, pack, 0, train_hi, threats, args.batch, args.threads, args.seed + epoch0, device)
    stopped_early = False
    session = args.hours * 3600.0
    total = (args.total_hours or args.hours) * 3600.0   # the learning rate curve covers this much training time
    last_epoch = args.epochs if args.epochs > 0 else 10 ** 9
    for epoch in range(epoch0, last_epoch):
        if args.epochs > 0:
            frac = epoch / max(1, args.epochs - 1)
        else:   # by time: where this epoch lies in the time budget, so a resumed run continues the curve
            frac = min(1.0, (st_elapsed + time.time() - t_start) / total)
        lr = args.lr_end + 0.5 * (args.lr - args.lr_end) * (1 + math.cos(math.pi * frac))
        for g in opt.param_groups:
            g["lr"] = lr * g["lr_mul"]
        model.train()
        t0, run_loss = time.time(), 0.0
        for step in range(steps_per_epoch):
            stm, opp, bk, tg = loader.get()
            cp = model(stm, opp, bk)
            loss = ((torch.sigmoid(cp / args.wdl_scale) - tg) ** 2).mean()
            opt.zero_grad(set_to_none=True)
            loss.backward()
            opt.step()
            model.clamp_()
            run_loss += float(loss) if step % 50 == 0 else 0.0
            if step and step % 2000 == 0:
                rate = step * args.batch / (time.time() - t0)
                print(f"  epoch {epoch + 1} step {step}/{steps_per_epoch}  {rate / 1e3:.0f}k pos/s", flush=True)
        val = evaluate(model, lib, pack, train_hi, N, threats, args.wdl_scale, device, args.threads)
        secs = time.time() - t0
        is_best = val < best
        C.write_rsf(os.path.join(args.out_dir, "last.rsf"), model.to_dict())
        if is_best:
            best = val
            C.write_rsf(os.path.join(args.out_dir, "best.rsf"), model.to_dict())
        torch.save({"model": model.state_dict(), "opt": opt.state_dict(), "epoch": epoch + 1, "best": best,
                    "elapsed": st_elapsed + (time.time() - t_start)}, state_path + ".tmp")
        os.replace(state_path + ".tmp", state_path)
        rec = {"epoch": epoch + 1, "lr": lr, "train_loss": run_loss / max(1, (steps_per_epoch + 49) // 50),
               "val_loss": val, "best": is_best, "seconds": round(secs), "pos_per_s": round(steps_per_epoch * args.batch / secs)}
        with open(log_path, "a") as f:
            f.write(json.dumps(rec) + "\n")
        print(f"epoch {epoch + 1}{'/' + str(args.epochs) if args.epochs > 0 else ''} lr {lr:.5f} train {rec['train_loss']:.6f} val {val:.6f}"
              f"{' *best' if is_best else ''}  {secs / 60:.1f} min", flush=True)
        if args.epochs <= 0 and frac >= 1.0:
            break
        if (time.time() - t_start) + secs * 1.1 > session:
            print(f"time limit ({args.hours} h): stopping after epoch {epoch + 1}; continue with --resume")
            stopped_early = True
            break
    loader.close()

    best_rsf = os.path.join(args.out_dir, "best.rsf")
    if args.rsengine and os.path.exists(best_rsf):
        out_net = os.path.join(args.out_dir, "best.rsnnue")
        cmd = f"gpu import {best_rsf} {out_net}\nquit\n"
        r = subprocess.run([args.rsengine], input=cmd, capture_output=True, text=True)
        print(r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr)
    print("done" + (" (stopped by the time limit)" if stopped_early else ""))


if __name__ == "__main__":
    main()

# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Helpers for the GPU trainer (tools/gpu_train.py): the C++ feature library, .rspack and .rsf files.

Everything that involves chess (feature indices, packing, quantization) is done by rsengine's C++ code; this file only
moves arrays around. See docs/KAGGLE_GPU_TRAINING.md.
"""
import ctypes
import os
import struct
import sys

import numpy as np

L1 = 32
L2 = 32
PSQT_BUCKETS = 8
RECORD = 32          # bytes per packed position (Data::PackedSample)
PACK_HEADER = 16     # "RSPK", uint32 version, uint64 count


def load_library(path=None):
    """Loads librsfeatures.so / rsfeatures.dll / librsfeatures.dylib (built with `make -f rsfeatures.mk`)."""
    if path is None:
        here = os.path.dirname(os.path.abspath(__file__))
        names = {"win32": "rsfeatures.dll", "darwin": "librsfeatures.dylib"}
        name = names.get(sys.platform, "librsfeatures.so")
        path = os.path.join(here, "..", name)
    lib = ctypes.CDLL(os.path.abspath(path))
    lib.rs_fill_batch.restype = ctypes.c_int
    lib.rs_fill_batch.argtypes = [ctypes.c_void_p, ctypes.c_int64, ctypes.c_int, ctypes.c_int,
                                  ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int]
    for f in ("rs_api_version", "rs_input_dim", "rs_piece_inputs", "rs_max_feats", "rs_buckets", "rs_threat_weight_max"):
        getattr(lib, f).restype = ctypes.c_int
    lib.rs_input_dim.argtypes = [ctypes.c_int]
    lib.rs_max_feats.argtypes = [ctypes.c_int]
    if lib.rs_api_version() != 1:
        raise RuntimeError("librsfeatures has an unknown API version; rebuild it from the same rsengine source")
    return lib


def open_pack(path):
    """Memory-maps an .rspack file and returns a (count, 32) uint8 array view."""
    with open(path, "rb") as f:
        magic, ver, n = struct.unpack("<4sIQ", f.read(PACK_HEADER))
    if magic != b"RSPK" or ver != 1:
        raise ValueError(f"{path} is not an rsengine .rspack file (version 1)")
    mm = np.memmap(path, dtype=np.uint8, mode="r", offset=PACK_HEADER, shape=(n, RECORD))
    return mm


class Batcher:
    """Turns packed positions into arrays of feature indices with the C++ library. The buffers are reused."""

    def __init__(self, lib, threats, batch, threads):
        self.lib, self.threats, self.threads = lib, int(bool(threats)), max(1, threads)
        self.max_feats = lib.rs_max_feats(self.threats)
        self.pad = lib.rs_input_dim(self.threats)
        self.resize(batch)

    def resize(self, batch):
        self.cap = batch
        self.stm = np.empty((batch, self.max_feats), dtype=np.int32)
        self.opp = np.empty((batch, self.max_feats), dtype=np.int32)
        self.bucket = np.empty(batch, dtype=np.uint8)
        self.target = np.empty(batch, dtype=np.float32)

    def fill(self, records):
        """records: a contiguous (n, 32) uint8 array. Returns views (stm, opp, bucket, target) of length n."""
        n = records.shape[0]
        if n > self.cap:
            self.resize(n)
        records = np.ascontiguousarray(records)
        rc = self.lib.rs_fill_batch(records.ctypes.data, n, self.threats, self.max_feats,
                                    self.stm.ctypes.data, self.opp.ctypes.data,
                                    self.bucket.ctypes.data, self.target.ctypes.data, self.threads)
        if rc != 0:
            raise RuntimeError("rs_fill_batch failed")
        return self.stm[:n], self.opp[:n], self.bucket[:n], self.target[:n]


def read_rsf(path):
    """Reads the float weights written by `rsengine gpu export` (Data::NNUETrainer::save_float)."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"RSF1":
        raise ValueError(f"{path} is not an .rsf file")
    ft, threats, threat_cols, heads, n_inputs = struct.unpack("<5i", data[4:24])
    off = 24
    out = {"ft": ft, "threats": threats, "threat_cols": threat_cols, "heads": heads, "n_inputs": n_inputs}
    shapes = [("ft_w", (n_inputs, ft)), ("ft_b", (ft,)), ("psqt", (n_inputs, PSQT_BUCKETS)),
              ("l1_w", (heads, L1, 2 * ft)), ("l1_b", (heads, L1)), ("l2_w", (heads, L2, L1)), ("l2_b", (heads, L2)),
              ("out_w", (heads, L2)), ("out_b", (heads,))]
    for name, shape in shapes:
        cnt = int(np.prod(shape))
        out[name] = np.frombuffer(data, dtype="<f4", count=cnt, offset=off).reshape(shape).copy()
        off += cnt * 4
    if off != len(data):
        raise ValueError(f"{path}: unexpected size")
    return out


def write_rsf(path, w):
    """Writes float weights for `rsengine gpu import`, to a temporary file that is then renamed."""
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(b"RSF1")
        f.write(struct.pack("<5i", w["ft"], w["threats"], w["threat_cols"], w["heads"], w["n_inputs"]))
        for name in ("ft_w", "ft_b", "psqt", "l1_w", "l1_b", "l2_w", "l2_b", "out_w", "out_b"):
            f.write(np.ascontiguousarray(w[name], dtype="<f4").tobytes())
    os.replace(tmp, path)


def forward_numpy(w, stm, opp, bucket):
    """Float forward pass with the same maths as NNUETrainer::forward_sample, for checks without a GPU"""
    ft_w = np.vstack([w["ft_w"], np.zeros((1, w["ft"]), np.float32)])       # padding row
    ps = np.vstack([w["psqt"], np.zeros((1, PSQT_BUCKETS), np.float32)])
    a_s = np.clip(w["ft_b"] + ft_w[stm].sum(1), 0, 127)
    a_o = np.clip(w["ft_b"] + ft_w[opp].sum(1), 0, 127)
    x = np.concatenate([a_s, a_o], 1)
    h = bucket.astype(np.int64) if w["heads"] > 1 else np.zeros(len(bucket), np.int64)
    l1 = np.clip((np.einsum("boc,bc->bo", w["l1_w"][h], x) + w["l1_b"][h]) / 64.0, 0, 127)
    l2 = np.clip((np.einsum("boc,bc->bo", w["l2_w"][h], l1) + w["l2_b"][h]) / 64.0, 0, 127)
    pos = ((w["out_w"][h] * l2).sum(1) + w["out_b"][h]) / 16.0
    b = bucket.astype(np.int64)
    psqt = (ps[stm, b[:, None]].sum(1) - ps[opp, b[:, None]].sum(1)) / 32.0
    return psqt + pos + 12.0

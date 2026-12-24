# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Trains rsengine's net on its own self-play data on 2 x T4 (GPU T4 x2).
# Inputs: the rsengine-src dataset and the outputs of rsengine-selfplay-101 / -202 / -303.
# GPU 0: only the heads, starting from rsengine.rsnnue.
# GPU 1: the whole net, starting from rsengine.rsnnue, at a low learning rate.
# Neither has threat inputs, so both keep the speed of rsengine.rsnnue.
HEADS_HOURS = 4.0
FULL_HOURS = 10.0
import glob, os, shutil, subprocess, sys, time

src = [os.path.dirname(p) for p in glob.glob('/kaggle/input/**/Makefile', recursive=True)
       if os.path.isdir(os.path.join(os.path.dirname(p), 'src', 'eval'))]
assert src, 'rsengine-src not attached'
ENGINE = '/kaggle/temp/engine'
shutil.rmtree(ENGINE, ignore_errors=True)
shutil.copytree(src[0], ENGINE)
# The source in the dataset may be older than this fix: keep the start net's limit on the threat columns.
p = os.path.join(ENGINE, 'src/data/nnue_trainer.cpp')
s = open(p).read()
key = 'psqt_weights_[po + i] = static_cast<float>(net.threat_psqt_[i]);\n    }\n'
if 'limit_threat_cols(threats_ ? net.threat_cols() : 0);' not in s and key in s:
    s = s.replace(key, key + '    limit_threat_cols(threats_ ? net.threat_cols() : 0);\n', 1)
    open(p, 'w').write(s)
flags = open('/proc/cpuinfo').read()
ARCH = 'x86-64-avx512' if 'avx512bw' in flags else 'x86-64-avx2'
os.environ['LD_LIBRARY_PATH'] = '/opt/conda/lib:' + os.environ.get('LD_LIBRARY_PATH', '')
jobs = str(os.cpu_count() or 4)
for tgt in ([f'ARCH={ARCH}'], ['-f', 'rsfeatures.mk', f'ARCH={ARCH}']):
    r = subprocess.run(['make', '-j', jobs] + tgt, cwd=ENGINE, capture_output=True, text=True)
    print(r.stdout[-200:], r.stderr[-500:] if r.returncode else '', flush=True)
RSENGINE = [f for f in glob.glob(f'{ENGINE}/rsengine-*') if os.access(f, os.X_OK) and not f.endswith(('.o', '.d'))][0]

pgns = sorted(glob.glob('/kaggle/input/**/selfplay_*.pgn', recursive=True))
assert pgns, 'self-play outputs not attached'
DATA_PGN, DATA = '/kaggle/temp/selfplay.pgn', '/kaggle/temp/selfplay.rspack'
with open(DATA_PGN, 'wb') as out:
    for f in pgns:
        print('data', f, os.path.getsize(f) // 2**20, 'MB', flush=True)
        with open(f, 'rb') as inp:
            shutil.copyfileobj(inp, out, 1 << 24)
W = '/kaggle/working'
def eng(cmds, keep=('gpu', 'pack_out', 'Ingestion', 'error', 'Error')):
    r = subprocess.run([RSENGINE], input=cmds + '\nquit\n', capture_output=True, text=True, cwd=ENGINE)
    print('\n'.join(l for l in r.stdout.splitlines() if any(k in l for k in keep)), flush=True)
    return r
t0 = time.time()
eng(f'ingest file {DATA_PGN} max_positions 0 stride 1 nnue /kaggle/temp/unused.rsnnue pack_out {DATA} threads {jobs}')
os.remove(DATA_PGN)
print('packed in', round(time.time() - t0), 's', flush=True)
eng(f'gpu export {ENGINE}/rsengine.rsnnue {W}/start.rsf\ngpu reference {W}/start.rsf {DATA} 20000 {W}/ref.f32')
r = subprocess.run([sys.executable, f'{ENGINE}/tools/gpu_train.py', '--selfcheck', '--data', DATA, '--init', f'{W}/start.rsf',
                    '--reference', f'{W}/ref.f32', '--lib', f'{ENGINE}/librsfeatures.so', '--device', 'cuda:0'],
                   capture_output=True, text=True)
print(r.stdout, r.stderr[-2000:], flush=True)
assert r.returncode == 0, 'self-check failed'
os.remove(f'{W}/ref.f32')

RUNS = {
    'sp_heads': ('cuda:0', f'--heads-only --lr 0.002 --lr-end 0.0002 --hours {HEADS_HOURS} --total-hours {HEADS_HOURS}'),
    'sp_full':  ('cuda:1', f'--lr 0.001 --lr-end 0.0001 --hours {FULL_HOURS} --total-hours {FULL_HOURS}'),
}
procs = {}
for name, (gpu, extra) in RUNS.items():
    out = os.path.join(W, name); os.makedirs(out, exist_ok=True)
    cmd = (f'{sys.executable} -u {ENGINE}/tools/gpu_train.py --data {DATA} --init {W}/start.rsf --out-dir {out} '
           f'--lib {ENGINE}/librsfeatures.so --rsengine {RSENGINE} --device {gpu} --threads 2 {extra}')
    procs[name] = subprocess.Popen(cmd, shell=True, stdout=open(os.path.join(out, 'train.log'), 'a'), stderr=subprocess.STDOUT)
    print('started', name, ':', cmd, flush=True)
while any(p.poll() is None for p in procs.values()):
    time.sleep(600)
    for name in procs:
        lines = open(os.path.join(W, name, 'train.log')).read().splitlines()
        print(name, '|', lines[-1] if lines else '', flush=True)
print({n: p.returncode for n, p in procs.items()})
for name in RUNS:
    print(name, open(os.path.join(W, name, 'train.log')).read()[-1500:])

# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Self-play data for rsengine (CPU only, needs no GPU quota). Input: the rsengine-src dataset.
# datagen lets rsengine play itself (5000 nodes per move, rsengine.rsnnue) and writes PGN with an evaluation on every
# move and the real result. It stops cleanly before Kaggle's 12-hour limit.
SEED = 101          # use a different one in every notebook, so that the games differ
HOURS = 11.2
import glob, os, shutil, subprocess, time

mk = [p for p in glob.glob('/kaggle/input/**/Makefile', recursive=True) if os.path.isdir(os.path.join(os.path.dirname(p), 'src'))]
assert mk, 'rsengine-src not attached'
src = os.path.dirname(mk[0])
work = '/kaggle/temp/engine'
shutil.copytree(src, work, dirs_exist_ok=True)
t0 = time.time()
r = subprocess.run('make -j4 datagen ARCH=native', shell=True, cwd=work, capture_output=True, text=True)
print(r.stdout[-1500:], r.stderr[-1500:])
exe = [os.path.join(work, f) for f in os.listdir(work)
       if f.startswith('datagen') and os.access(os.path.join(work, f), os.X_OK) and not os.path.isdir(os.path.join(work, f))]
assert exe, 'datagen build failed'
net = os.path.join(work, 'rsengine.rsnnue')
assert os.path.isfile(net), 'rsengine.rsnnue missing'
out = f'/kaggle/working/selfplay_{SEED}.pgn'
log = open(f'/kaggle/working/datagen_{SEED}.log', 'w')
threads = os.cpu_count() or 4
print('build', round(time.time() - t0), 's;', exe[0], 'threads', threads, flush=True)
p = subprocess.Popen([exe[0], out, 'positions', '200000000', 'threads', str(threads), 'seed', str(SEED), 'net', net],
                     cwd=work, stdout=log, stderr=subprocess.STDOUT)
deadline = t0 + HOURS * 3600
while p.poll() is None and time.time() < deadline:
    time.sleep(max(1, min(600, deadline - time.time())))
    size = os.path.getsize(out) if os.path.exists(out) else 0
    print(f'{(time.time() - t0) / 3600:5.2f} h  {size / 1e6:8.1f} MB', flush=True)
if p.poll() is None:
    open(out + '.stop', 'w').close()      # finish the games in progress, then stop
    try:
        p.wait(timeout=900)
    except subprocess.TimeoutExpired:
        p.kill()
log.close()
if os.path.exists(out + '.stop'):
    os.remove(out + '.stop')
print(open(f'/kaggle/working/datagen_{SEED}.log').read()[-800:])
n = sum(chunk.count(b'[%eval') for chunk in iter(lambda f=open(out, 'rb'): f.read(1 << 24), b''))
print(f'done: {n} evaluated positions, {os.path.getsize(out) / 1e9:.2f} GB, {(time.time() - t0) / 3600:.2f} h')

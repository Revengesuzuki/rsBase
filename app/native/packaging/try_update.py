#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
"""Tries the update of rsBase with a real package, on the system it is for:

    python3 try_update.py dist/rsBase-linux-x64-small.tar.gz 2.9.0 [older package]

The package is unpacked, gets files and changes of a user, is told that it is version 0.1.0, and updates itself from a
server on this computer. With an older package that one is installed, under its own version number, and becomes the new
one. The rounds: no server, a server that refuses, a download that breaks off, a damaged file, an
update that was interrupted, and a good one. Before the last one the old version has to be as it was; afterwards the new
files are there, those of the user are untouched, and rsBase runs again.

RSBASE_TRY_GITHUB=1 plays only the good round, with the newest release on GitHub, which has to be the version given.
The exit code is 3 when GitHub refuses, which it does to a machine whose address has asked too often.
RSBASE_TRY_BESIDE names a folder whose files go beside the program (a graphics driver for a machine without one).
"""
import glob, hashlib, http.server, json, os, pathlib, shutil, signal, subprocess, sys, tempfile, threading, time

package, version = pathlib.Path(sys.argv[1]).resolve(), sys.argv[2]
older = pathlib.Path(sys.argv[3]).resolve() if len(sys.argv) > 3 else package
WINDOWS, MAC = os.name == "nt", sys.platform == "darwin"
top = pathlib.Path(tempfile.mkdtemp(prefix="rsbase update ş ")).resolve()   # a space and a letter that is not ASCII
apps, home = top / "apps", top / "home"
apps.mkdir(); home.mkdir()

if MAC:
    mnt = top / "mnt"; mnt.mkdir()
    for n in range(6):
        if subprocess.run(["hdiutil", "attach", "-nobrowse", "-readonly", "-mountpoint", mnt, older]).returncode == 0: break
        time.sleep(15)
    subprocess.run(["ditto", mnt / "rsBase.app", apps / "rsBase.app"], check=True)
    subprocess.run(["hdiutil", "detach", "-force", mnt])
    root, res = apps / "rsBase.app", apps / "rsBase.app/Contents/Resources"
    program = root / "Contents/MacOS/rsbase"
    data = home / "Library/Application Support/dev.rsengine.rsbase"
else:
    tar = pathlib.Path(os.environ["SystemRoot"], "System32", "tar.exe") if WINDOWS else "tar"
    shutil.copy(older, apps / "old")
    subprocess.run([tar, "-xf", "old"], cwd=apps, check=True)
    root = res = apps / "rsBase"
    program = root / ("rsbase.exe" if WINDOWS else "rsbase")
    data = home / "dev.rsengine.rsbase"

for f in glob.glob(os.environ.get("RSBASE_TRY_BESIDE", "") + "/*") if os.environ.get("RSBASE_TRY_BESIDE") else []: shutil.copy(f, program.parent)
GITHUB = bool(os.environ.get("RSBASE_TRY_GITHUB"))

# what a user may have done in the folder, and a file of the old version that the update has to replace
(res / "databases" / "Mine.pgn").write_text('[White "Me"]\n[Black "You"]\n\n1. e4 e5 *\n')
shipped = sorted((res / "databases").glob("*.pgn"))[0]
if shipped.name == "Mine.pgn": shipped = sorted((res / "databases").glob("*.pgn"))[1]
with open(shipped, "a") as f: f.write('\n[White "Added by the user"]\n\n1. d4 *\n')
(res / "README.md").write_text("old")
if not MAC: (root / "my notes.txt").write_text("mine")
data.mkdir(parents=True)
GAME = '[White "Unsaved Player"]\n[Black "Other"]\n[Result "*"]\n\n1. e4 e5 2. Nf3 *\n'
(data / "store.json").write_text(json.dumps({"rs.current": GAME, "rs.test": "kept"}))
(data / "settings.json").write_text(json.dumps({"lang": "en", "hash": 33}))


def files():
    return {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(root.rglob("*")) if p.is_file() and "update.tmp" not in p.parts}


mode, asked = "", []


class Site(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def do_GET(self):
        asked.append(self.path)
        body = package.read_bytes()
        name = f"rsBase-{package.name.split('-', 1)[1]}"
        if self.path == "/latest" and mode == "refused": return self.send_error(403)
        if self.path == "/latest":
            a = {"name": name, "state": "uploaded", "size": len(body), "digest": "sha256:" + hashlib.sha256(body).hexdigest()}
            return self.answer(json.dumps({"tag_name": "v" + version, "draft": False, "prerelease": False, "body": "New\n\n- a test", "assets": [a]}).encode())
        if self.path == f"/v{version}/SHA256SUMS-app.txt": return self.answer(f"{hashlib.sha256(body).hexdigest()}  {name}\n".encode())
        if self.path != f"/v{version}/{name}": return self.send_error(404)
        if mode == "damaged": body = body[:-20] + bytes(20)
        first = int(self.headers.get("Range", "bytes=0-")[6:].split("-")[0])
        self.send_response(206 if first else 200)
        if first: self.send_header("Content-Range", f"bytes {first}-{len(body) - 1}/{len(body)}")
        self.send_header("Content-Length", str(len(body) - first))
        self.end_headers()
        self.wfile.write(body[first:first + len(body) // 3] if mode == "cut" else body[first:])
        self.wfile.flush()
        self.close_connection = True

    def answer(self, b):
        self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
threading.Thread(target=server.serve_forever, daemon=True).start()


def start(port):
    env = dict(os.environ, HOME=str(home), RSBASE_UPDATE_FROM="github" if GITHUB else f"http://127.0.0.1:{port}", RSBASE_UPDATE_YES="1")
    if older == package: env["RSBASE_UPDATE_OWN"] = "0.1.0"
    env["APPDATA" if WINDOWS else "XDG_DATA_HOME"] = str(home)
    log = open(top / "log.txt", "w+b")
    return subprocess.Popen([program], env=env, stdout=log, stderr=log, stdin=subprocess.DEVNULL)


def said(): return (top / "log.txt").read_text(errors="replace")


def refused(): return "limited number of requests" in said() or "The site refused the request" in said()   # the second text is that of 2.9.0


def wait(what, seconds, test):
    end = time.time() + seconds
    while time.time() < end:
        if test(): return
        time.sleep(0.5)
    print(f"ERROR: waited {seconds} s for: {what}\n{said()}\n{asked}")
    for f in sorted(apps.rglob("*")):
        if len(f.relative_to(apps).parts) < 5: print(f.relative_to(apps))
    if (data / "store.json").exists(): print([l for l in (data / "store.json").read_text(encoding="utf-8").split(",") if "update" in l])
    if not WINDOWS: print("\n".join(l for l in processes().splitlines() if "rsbase" in l.lower()))
    sys.exit(1)


def processes(): return subprocess.run(["ps", "-ax", "-o", "pid=,stat=,comm=" if MAC else "pid=,stat=,args="], capture_output=True, text=True).stdout


# ps of the Mac writes letters outside ASCII in its own way, so the folder "rsbase update ş" is left out
ending = str(program.relative_to(top))


def running():
    """The processes of the installed program"""
    if WINDOWS:
        out = subprocess.run(["powershell", "-NoProfile", "-Command", "Get-Process rsbase -ErrorAction SilentlyContinue | ForEach-Object { \"$($_.Id)\" }"], capture_output=True, text=True).stdout
        return [int(x) for x in out.split()]
    return [int(l.split()[0]) for l in processes().splitlines() if ending in l and "Z" not in l.split()[1]]


def check(ok, what):
    print(("ok     " if ok else "ERROR  ") + what, flush=True)
    if not ok: sys.exit(said())


def bad_rounds():
    global mode
    before = files()
    p = start(1)   # nothing listens there
    wait("the answer without a server", 60, lambda: "update: answer Err" in said())
    time.sleep(3)
    check(p.poll() is None and files() == before, "no connection: rsBase goes on, no file changed")
    p.kill(); p.wait()

    mode = "refused"
    p = start(server.server_port)
    wait("the answer of a site that refuses", 60, lambda: "update: answer Err" in said())
    check(refused() and files() == before, "a refused request: the reason is named, no file changed")
    p.kill(); p.wait()

    for mode, expected in [("cut", "stopped before the end"), ("damaged", "The downloaded file is damaged")]:
        p = start(server.server_port)
        wait(f"the end of the download ({mode})", 180, lambda: "update: Failed" in said())
        check(expected in said(), f"{mode}: {said().strip().splitlines()[-1]}")
        time.sleep(2)
        check(p.poll() is None and files() == before, f"{mode}: rsBase goes on, no file changed")
        p.kill(); p.wait()

    if not MAC:   # there the whole app is one step, and without it nothing starts
        work = root / "update.tmp"
        (work / "old").mkdir(parents=True)
        shutil.move(root / "README.md", work / "old" / "README.md")
        (root / "README.md").write_text("half an update")
        (root / "brand new.txt").write_text("half an update")
        (work / "journal").write_text("rsbase-update 1\n1\tREADME.md\n0\tbrand%20new.txt\n1\t" + program.name + "\ngo\n", newline="\n")
        p = start(1)
        wait("the work folder to go", 60, lambda: not work.exists())
        check(files() == before, "an update that was interrupted is taken back at the next start")
        p.kill(); p.wait()
    else:
        mnt = apps / ".rsBase-update" / "mnt"
        mnt.mkdir(parents=True)
        subprocess.run(["hdiutil", "attach", "-nobrowse", "-readonly", "-mountpoint", mnt, package], check=True)
        p = start(1)
        wait("the work folder to go", 90, lambda: not mnt.parent.exists())
        check(files() == before, "a disk image that was left open is closed at the next start")
        p.kill(); p.wait()


if not GITHUB: bad_rounds()
mode = "good"
p = start(server.server_port)
wait("the new version to be ready", 600, lambda: any(x in said() for x in ["update: Ready", "update: Failed", "update: answer Err"]))
if "update: answer Err" in said():
    print(said())
    p.kill(); p.wait()
    sys.exit(3 if GITHUB and refused() else 1)
wait("the old program to end", 120, lambda: p.poll() is not None)
wait("the new program", 60, lambda: [x for x in running() if x != p.pid])
time.sleep(12)
new = [x for x in running() if x != p.pid]
check(len(new) == 1, "rsBase runs again")
check((res / "README.md").read_text(encoding="utf-8") != "old", "the new files are there")
check((res / "databases" / "Mine.pgn").is_file() and "Added by the user" in shipped.read_text(encoding="utf-8"), "the databases of the user are untouched")
if not MAC: check((root / "my notes.txt").read_text() == "mine", "a file of the user in the folder is still there")
if MAC: check(subprocess.run(["codesign", "--verify", "--deep", "--strict", root]).returncode == 0, "the new app is whole")
store = json.loads((data / "store.json").read_text(encoding="utf-8"))
check("Unsaved Player" in store["rs.current"] and store["rs.test"] == "kept", "the game on the board and the store are still there")
check(json.loads((data / "settings.json").read_text())["hash"] == 33, "the settings are still there")
check(subprocess.run([program, "--version"], capture_output=True, text=True).stdout.strip() == f"rsBase {version}", "the program is the new one")
check(not (apps / ".rsBase-update").exists() and not (root / "update.tmp").exists(), "the work folder is gone")
for x in new: os.kill(x, signal.SIGTERM)
time.sleep(2)
server.shutdown()
shutil.rmtree(top, ignore_errors=True)
print("The update works.")

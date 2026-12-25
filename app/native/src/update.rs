// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Updates rsBase from its releases on GitHub. This file asks, downloads, unpacks and starts programs; what decides
//! (which version is newer, whether a file is whole) and what replaces files is in the engine's "update" command
//! (engine/src/update).
//!
//! The order: check() finds a newer release. After the user has agreed, a Fetch downloads the small package into the
//! data folder, compares it with the sums of the release, unpacks it beside the program and starts the new program and
//! the new engine once. Until then no file of the old version has been touched. install() replaces them when the window
//! has closed, and recover() takes back an update that was interrupted, at the next start.

use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use crate::rsdb::{dec, enc};

const LATEST: &str = "https://api.github.com/repos/Revengesuzuki/rsBase/releases/latest";
const FILES: &str = "https://github.com/Revengesuzuki/rsBase/releases/download/";
const SUMS: &str = "SHA256SUMS-app.txt";
/// api.github.com answers 60 requests an hour from one address without an account, and then refuses like a firewall.
const LIMIT: &str = "GitHub refused the request. It answers only a limited number of requests an hour from one network, so try again later. A firewall can also be the reason.";
const NO_CURL: &str = "curl was not found. It normally ships with Windows 10/11, macOS and Linux.";
/// The work folder: beside the files on Windows and Linux, beside the app on the Mac
const WORK: &str = "update.tmp";
const MAC_WORK: &str = ".rsBase-update";

/// The name of this system in the names of the packages
pub const SYSTEM: &str = if cfg!(windows) { "windows-x64" } else if cfg!(target_os = "macos") { if cfg!(target_arch = "aarch64") { "macos-arm64" } else { "macos-x64" } } else { "linux-x64" };

#[derive(Clone, Debug, PartialEq, Default)]
pub struct Release {
    pub version: String,
    /// the package for this system, or empty
    pub package: String,
    pub size: u64,
    pub sum: String,
    pub notes: String,
}

// ------------------------------------------------------------------ the site

/// RSBASE_UPDATE_FROM=http://127.0.0.1:<port> takes the releases from this computer, for the tests. No other address is
/// accepted there.
fn test_site() -> Option<String> {
    let v = std::env::var("RSBASE_UPDATE_FROM").ok()?;
    let port = v.strip_prefix("http://127.0.0.1:")?;
    (!port.is_empty() && port.bytes().all(|b| b.is_ascii_digit())).then_some(v)
}
/// The tests can also set it to "github" for the real releases.
fn testing() -> bool { test_site().is_some() || std::env::var("RSBASE_UPDATE_FROM").is_ok_and(|v| v == "github") }
/// The version of this program. The tests can make it an older one, so that a package can be tried as its own update.
fn own_version() -> String { testing().then_some(()).and_then(|_| std::env::var("RSBASE_UPDATE_OWN").ok()).unwrap_or_else(|| env!("CARGO_PKG_VERSION").into()) }
/// For the tests: says yes to every question, as nobody sits there
pub fn unattended() -> bool { testing() && std::env::var_os("RSBASE_UPDATE_YES").is_some() }

fn latest_url() -> String { test_site().map_or(LATEST.into(), |s| s + "/latest") }
fn file_url(version: &str, name: &str) -> String { format!("{}v{version}/{name}", test_site().map_or(FILES.into(), |s| s + "/")) }

/// curl for one of the two addresses above, https only
fn curl(url: &str, out: &Path, max: u64) -> Command {
    let proto = if test_site().is_some() { "=http" } else { "=https" };
    let mut c = crate::pzfetch::curl_cmd();
    c.args(["-sS", "-L", "--fail", "--proto", proto, "--proto-redir", proto, "--retry", "2", "--connect-timeout", "20", "--speed-limit", "1000", "--speed-time", "60",
        "--max-filesize", &max.to_string(), "-A", crate::online::USER_AGENT, "-o"]).arg(out).arg(url);
    c.stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::piped());
    c
}

/// A small file from the site
fn get(url: &str, out: &Path) -> Result<(), String> {
    let _ = std::fs::remove_file(out);
    let r = curl(url, out, 8 << 20).args(["--max-time", "60"]).output().map_err(|_| NO_CURL.to_string())?;
    if r.status.success() { Ok(()) } else { Err(why(&String::from_utf8_lossy(&r.stderr))) }
}

/// What curl's message means here
fn why(err: &str) -> String {
    if crate::online::answered(err, 404) { return format!("Download failed: {}", err.trim()); }
    if err.contains("curl: (18)") || err.contains("curl: (56)") { return "The download stopped before the end; try again".into(); }
    crate::online::curl_error(err)
}

fn folder() -> PathBuf { crate::settings::data_dir().join("update") }

/// Asks for the newest release. None: this version is the newest.
pub fn check() -> Result<Option<Release>, String> {
    let dir = folder();
    std::fs::create_dir_all(&dir).map_err(|e| crate::i18n::io_err(&e))?;
    let file = dir.join("latest.json");
    get(&latest_url(), &file).map_err(|e| if e == crate::online::REFUSED { LIMIT.into() } else { e })?;
    let a = core(&installed_engine()?, &["newest", &own_version(), SYSTEM, text(&file)?]);
    let _ = std::fs::remove_file(&file);
    read_release(&a?)
}

fn read_release(answer: &str) -> Result<Option<Release>, String> {
    let f: Vec<&str> = answer.split(' ').collect();
    let plain = |s: &str| if s == "-" { String::new() } else { dec(s) };
    match f[..] {
        ["newest", "none"] => Ok(None),
        ["newest", version, package, size, sum, notes] => Ok(Some(Release { version: version.into(), package: plain(package), size: size.parse().unwrap_or(0), sum: plain(sum), notes: dec(notes) })),
        _ => Err("The answer could not be read".into()),
    }
}

// ------------------------------------------------------------------ the core

fn text(p: &Path) -> Result<&str, String> { p.to_str().ok_or_else(|| "This folder has a name that cannot be used here".into()) }

/// A program without a console window on Windows
fn quiet(program: impl AsRef<std::ffi::OsStr>) -> Command {
    #[allow(unused_mut)]
    let mut c = Command::new(program);
    #[cfg(windows)]
    std::os::windows::process::CommandExt::creation_flags(&mut c, 0x0800_0000);
    c
}

/// Runs a program to its end with `input` and gives what it wrote. One that does not end is stopped after `time`.
fn run(mut c: Command, input: &str, time: Duration) -> Result<String, String> {
    let mut child = c.stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().map_err(|e| crate::i18n::io_err(&e))?;
    if let Some(mut i) = child.stdin.take() { let _ = i.write_all(input.as_bytes()); }
    let read = |r: Option<Box<dyn Read + Send>>| std::thread::spawn(move || { let mut v = vec![]; if let Some(mut r) = r { let _ = r.read_to_end(&mut v); } String::from_utf8_lossy(&v).into_owned() });
    let (out, err) = (read(child.stdout.take().map(|x| Box::new(x) as _)), read(child.stderr.take().map(|x| Box::new(x) as _)));
    let start = std::time::Instant::now();
    let ok = loop {
        match child.try_wait() {
            Ok(Some(s)) => break s.success(),
            Ok(None) if start.elapsed() < time => std::thread::sleep(Duration::from_millis(20)),
            _ => { let _ = child.kill(); let _ = child.wait(); break false; }
        }
    };
    let (out, err) = (out.join().unwrap_or_default(), err.join().unwrap_or_default());
    if ok { Ok(out) } else { Err(err.lines().next_back().unwrap_or("stopped").trim().to_string()) }
}

/// One "update" command of the engine
fn core(engine: &Path, args: &[&str]) -> Result<String, String> {
    let mut line = "update".to_string();
    for a in args { line.push(' '); line.push_str(&enc(a)); }
    let mut c = quiet(engine);
    c.current_dir(std::env::temp_dir());   // not in a folder that is about to be replaced
    let out = run(c, &format!("{line}\nquit\n"), Duration::from_secs(600))?;
    for l in out.lines() {
        if let Some(e) = l.strip_prefix("error ") { return Err(e.to_string()); }
        if ["newest ", "verified", "installed", "undone"].iter().any(|x| l.starts_with(x)) { return Ok(l.to_string()); }
    }
    Err("The engine does not know this command".into())
}

fn installed_engine() -> Result<PathBuf, String> { crate::engine::default_engine_path().map(PathBuf::from).ok_or_else(|| "rsengine was not found".into()) }
fn engine_in(dir: &Path) -> Option<PathBuf> { crate::engine::engine_file_names().iter().map(|n| dir.join(n)).find(|p| p.is_file()) }

// ------------------------------------------------------------------ where rsBase is

/// What is replaced: `last` in `root`, together with everything the package brings. On the Mac that is the app.
#[derive(Clone, Debug, PartialEq)]
pub struct Place { root: PathBuf, last: String, mac: bool }

impl Place {
    /// Where this rsBase is, if it came from a package and its files can be replaced. Otherwise the user gets the
    /// download page: rsBase was built from source or put in place by a package manager, the folder is read-only, or the
    /// Mac runs it from the disk image or from a hidden copy.
    pub fn here() -> Option<Place> { Self::of(&std::env::current_exe().ok()?, cfg!(target_os = "macos")).filter(|p| p.writable()) }

    fn of(exe: &Path, mac: bool) -> Option<Place> {
        let dir = exe.parent()?;
        let name = |p: &Path| p.file_name().and_then(|n| n.to_str()).map(str::to_string);
        let files = if mac { dir.parent()?.join("Resources") } else { dir.to_path_buf() };
        if !files.join("LICENSE").is_file() || engine_in(&files.join("engine")).is_none() { return None; }
        if !mac { return Some(Place { root: files, last: name(exe)?, mac }); }
        let app = dir.parent()?.parent()?;
        let outside = app.starts_with("/Volumes") || app.components().any(|c| c.as_os_str() == "AppTranslocation");
        // data beside the program would be inside the app, and the new app does not have it
        if outside || app.extension()? != "app" || dir.join(crate::datafolder::NAME).exists() { return None; }
        Some(Place { root: app.parent()?.to_path_buf(), last: name(app)?, mac })
    }

    fn work(&self) -> PathBuf { self.root.join(if self.mac { MAC_WORK } else { WORK }) }
    /// The program and the folder of the engine in the version that is in `at`
    fn program(&self, at: &Path) -> PathBuf { if self.mac { at.join(&self.last).join("Contents/MacOS/rsbase") } else { at.join(&self.last) } }
    fn resources(&self, at: &Path) -> PathBuf { if self.mac { at.join(&self.last).join("Contents/Resources") } else { at.to_path_buf() } }

    /// Removes the work folder. When rsBase ended while it was unpacking, the Mac still has the disk image open in there.
    fn clear(&self) -> std::io::Result<()> {
        let work = self.work();
        if !work.exists() { return Ok(()); }
        let mnt = work.join("mnt");
        if self.mac && mnt.join("rsBase.app").exists() { let mut c = quiet("/usr/bin/hdiutil"); c.args(["detach", "-force"]).arg(mnt); let _ = run(c, "", Duration::from_secs(60)); }
        std::fs::remove_dir_all(&work)
    }

    fn writable(&self) -> bool {
        let work = self.work();
        let there = work.exists();
        let probe = work.join("probe");
        let ok = std::fs::create_dir_all(&work).and_then(|_| std::fs::write(&probe, b"x")).is_ok();
        let _ = std::fs::remove_file(probe);
        if !there { let _ = std::fs::remove_dir(&work); }
        ok
    }
}

// ------------------------------------------------------------------ the download

#[derive(Clone, Debug, PartialEq)]
pub enum Stage { Download(u64), Unpack, Ready, Failed(String), Cancelled }

/// The new version on its way to the work folder, on a thread of its own
pub struct Fetch { stage: Arc<Mutex<Stage>>, cancel: Arc<AtomicBool> }

impl Fetch {
    pub fn start(place: Place, release: Release, wake: impl Fn() + Send + 'static) -> Fetch {
        let stage = Arc::new(Mutex::new(Stage::Download(0)));
        let cancel = Arc::new(AtomicBool::new(false));
        let (st, c) = (stage.clone(), cancel.clone());
        std::thread::spawn(move || {
            let set = |s: Stage| { *st.lock().unwrap_or_else(|e| e.into_inner()) = s; wake(); };
            // the files of an update that could not be taken back at the start are still in the work folder
            if let Some(t) = CLEANING.lock().unwrap_or_else(|e| e.into_inner()).take() { let _ = t.join(); }
            if let Err(e) = take_back(&place, &place.work()) { set(Stage::Failed(e)); return; }
            let end = download(&release, &c, &set).and_then(|file| {
                set(Stage::Unpack);
                prepare(&place, &file, &release.version)
            });
            // a stop during the last step comes too late for it and still counts
            if c.load(Ordering::Relaxed) || end.is_err() { let _ = place.clear(); }
            set(match end { _ if c.load(Ordering::Relaxed) => Stage::Cancelled, Ok(()) => Stage::Ready, Err(e) => Stage::Failed(e) });
        });
        Fetch { stage, cancel }
    }
    pub fn stage(&self) -> Stage { self.stage.lock().unwrap_or_else(|e| e.into_inner()).clone() }
    pub fn cancel(&self) { self.cancel.store(true, Ordering::Relaxed); }
}

/// A download that is under way ends with the window.
impl Drop for Fetch { fn drop(&mut self) { self.cancel(); } }

/// Gets the package and checks it. What is there of an earlier try is used: the rest is added to a part, and a whole
/// file is only checked again.
fn download(r: &Release, cancel: &AtomicBool, set: &dyn Fn(Stage)) -> Result<PathBuf, String> {
    let io = |e: std::io::Error| crate::i18n::io_err(&e);
    let dir = folder().join(&r.version);
    // parts of other versions are of no use any more
    for e in std::fs::read_dir(folder()).into_iter().flatten().flatten() { if e.path() != dir && e.path().is_dir() { let _ = std::fs::remove_dir_all(e.path()); } }
    std::fs::create_dir_all(&dir).map_err(io)?;
    let (file, sums) = (dir.join(&r.package), dir.join(SUMS));
    let have = || std::fs::metadata(&file).map_or(0, |m| m.len());
    if have() > r.size { std::fs::remove_file(&file).map_err(io)?; }
    if have() < r.size {
        let mut child = curl(&file_url(&r.version, &r.package), &file, r.size).args(["-C", "-"]).spawn().map_err(|_| NO_CURL.to_string())?;
        let ok = loop {
            if cancel.load(Ordering::Relaxed) { let _ = child.kill(); let _ = child.wait(); return Err("cancelled".into()); }
            set(Stage::Download(have()));
            match child.try_wait().map_err(io)? { Some(s) => break s.success(), None => std::thread::sleep(Duration::from_millis(200)) }
        };
        if !ok {
            let mut err = String::new();
            if let Some(mut e) = child.stderr.take() { let _ = e.read_to_string(&mut err); }
            return Err(why(&err));
        }
    }
    get(&file_url(&r.version, SUMS), &sums)?;
    let sum = if r.sum.is_empty() { "-" } else { &r.sum };
    core(&installed_engine()?, &["verify", text(&file)?, &r.size.to_string(), sum, text(&sums)?]).inspect_err(|_| { let _ = std::fs::remove_file(&file); })?;
    Ok(file)
}

/// Unpacks the package into the work folder and starts what it brings, once.
fn prepare(place: &Place, file: &Path, version: &str) -> Result<(), String> {
    let io = |e: std::io::Error| crate::i18n::io_err(&e);
    let work = place.work();
    let new = work.join("new");
    place.clear().map_err(io)?;
    std::fs::create_dir_all(&work).map_err(io)?;
    let unpacked = |e: String| format!("The new version could not be unpacked: {e}");
    if place.mac { mac_unpack(place, file, &work).map_err(unpacked)?; }
    else {
        // tar of Windows 10 reads .zip too. It gets the file from its own folder, because it does not find every name.
        let here = work.join("package");
        if std::fs::hard_link(file, &here).is_err() { std::fs::copy(file, &here).map_err(io)?; }
        let mut c = quiet(system_tar());
        c.args(["-xf", "package"]).current_dir(&work);
        run(c, "", Duration::from_secs(900)).map_err(unpacked)?;
        std::fs::rename(work.join("rsBase"), &new).map_err(io)?;
        let _ = std::fs::remove_file(here);
    }
    let fails = |e: String| format!("The new version does not run on this computer: {e}");
    let mut c = quiet(place.program(&new));
    c.arg("--version");
    let said = run(c, "", Duration::from_secs(60)).map_err(fails)?;
    if said.trim() != format!("rsBase {version}") { return Err(fails(said.trim().chars().take(100).collect())); }
    let engine = engine_in(&place.resources(&new).join("engine")).ok_or_else(|| fails("rsengine".into()))?;
    let said = run(quiet(engine), "uci\nquit\n", Duration::from_secs(120)).map_err(fails)?;
    if said.contains("uciok") { Ok(()) } else { Err(fails("rsengine".into())) }
}

fn system_tar() -> PathBuf {
    let sys = std::env::var_os("SystemRoot").map(|r| PathBuf::from(r).join("System32").join("tar.exe"));
    sys.filter(|p| cfg!(windows) && p.is_file()).unwrap_or_else(|| "tar".into())
}

/// The new app from the disk image, with the databases, tables and books of the old one: Apple advises against changing
/// an app in place, so a complete new one takes its place.
fn mac_unpack(place: &Place, file: &Path, work: &Path) -> Result<(), String> {
    let time = Duration::from_secs(900);
    let sh = |program: &str, args: &[&std::ffi::OsStr]| { let mut c = quiet(program); c.args(args); run(c, "", time) };
    let (mnt, new) = (work.join("mnt"), work.join("new"));
    for d in [&mnt, &new] { std::fs::create_dir_all(d).map_err(|e| e.to_string())?; }
    let mut tries = 0;
    // now and then it fails with "Resource temporarily unavailable"
    while let Err(e) = sh("/usr/bin/hdiutil", &["attach".as_ref(), "-nobrowse".as_ref(), "-readonly".as_ref(), "-noautoopen".as_ref(), "-mountpoint".as_ref(), mnt.as_ref(), file.as_ref()]) {
        tries += 1;
        if tries == 4 { return Err(e); }
        std::thread::sleep(Duration::from_secs(3));
    }
    let app = new.join(&place.last);
    let copied = sh("/usr/bin/ditto", &[mnt.join("rsBase.app").as_ref(), app.as_ref()]);
    if sh("/usr/bin/hdiutil", &["detach".as_ref(), mnt.as_ref()]).is_err() { let _ = sh("/usr/bin/hdiutil", &["detach".as_ref(), "-force".as_ref(), mnt.as_ref()]); }
    copied?;
    let (from, to) = (place.resources(&place.root), place.resources(&new));
    for d in ["databases", "tablebases", "engine/books"] {
        if !from.join(d).is_dir() { continue; }
        std::fs::create_dir_all(to.join(d)).map_err(|e| e.to_string())?;
        // the old files win, as on the other systems; -c shares their space on the disk where it can
        let (a, b) = (from.join(d).join("."), to.join(d));
        if sh("/bin/cp", &["-Rc".as_ref(), a.as_ref(), b.as_ref()]).is_err() { sh("/bin/cp", &["-R".as_ref(), a.as_ref(), b.as_ref()])?; }
    }
    if sh("/usr/bin/codesign", &["--verify".as_ref(), "--deep".as_ref(), "--strict".as_ref(), app.as_ref()]).is_err() { sh("/usr/bin/codesign", &["--force".as_ref(), "--sign".as_ref(), "-".as_ref(), app.as_ref()])?; }
    Ok(())
}

// ------------------------------------------------------------------ after the window has closed, and at the next start

/// A version that waits in the work folder, and whether rsBase starts again after it is in place
static WAITING: Mutex<Option<(Place, String, bool)>> = Mutex::new(None);

pub fn wait_for_close(place: Place, version: String, restart: bool) { *WAITING.lock().unwrap_or_else(|e| e.into_inner()) = Some((place, version, restart)); }

/// Notes for the next start: the version that was put in place, or why it was not. (They are not part of a backup.)
pub const DONE_KEY: &str = "update.done";
pub const FAILED_KEY: &str = "update.failed";

/// Puts the waiting version in the place of this one. The result is the program to start, if the user asked for that.
pub fn install() -> Option<Place> {
    let (place, version, restart) = WAITING.lock().unwrap_or_else(|e| e.into_inner()).take()?;
    let work = place.work();
    let r = installed_engine().and_then(|e| core(&e, &["install", text(&work)?, text(&place.root)?, &place.last]));
    let mut store = crate::settings::Store::load();
    match r {
        Ok(_) => { store.set(DONE_KEY, &version); let _ = std::fs::remove_dir_all(folder()); }
        Err(e) => store.set(FAILED_KEY, &e),
    }
    crate::settings::Store::flush();
    restart.then_some(place)
}

/// Starts the program that is there now. The lock on the data folder has to be free by then.
pub fn start(place: &Place) {
    let mut c = if place.mac { let mut c = Command::new("/usr/bin/open"); c.arg("-n").arg(place.root.join(&place.last)); c } else { Command::new(place.program(&place.root)) };
    let _ = c.current_dir(&place.root).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).spawn();
}

/// The thread that clears the work folder after a start
static CLEANING: Mutex<Option<std::thread::JoinHandle<()>>> = Mutex::new(None);

/// Before the window opens: puts the old files back if an update was interrupted, then clears the work folder.
pub fn recover() {
    let Some(place) = std::env::current_exe().ok().and_then(|e| Place::of(&e, cfg!(target_os = "macos"))) else { return };
    let work = place.work();
    if !work.is_dir() { return; }
    if let Err(e) = take_back(&place, &work) {
        // the files stay for the next start
        let mut store = crate::settings::Store::load();
        store.set(FAILED_KEY, &e);
        return;
    }
    let t = std::thread::spawn(move || for _ in 0..20 {
        // the program that has just been replaced may still be ending, and Windows keeps its file until then
        if place.clear().is_ok() { return; }
        std::thread::sleep(Duration::from_millis(500));
    });
    *CLEANING.lock().unwrap_or_else(|e| e.into_inner()) = Some(t);
}

fn take_back(place: &Place, work: &Path) -> Result<(), String> {
    let Ok(journal) = std::fs::read_to_string(work.join("journal")) else { return Ok(()) };
    if journal.ends_with("done\n") { return Ok(()); }
    // the engine itself may be among the files that were moved
    let engine = [&place.root, &work.join("old"), &work.join("new")].iter().find_map(|d| engine_in(&place.resources(d).join("engine"))).ok_or("rsengine was not found")?;
    core(&engine, &["undo", text(work)?, text(&place.root)?]).map(|_| ())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_answer_of_the_engine() {
        assert_eq!(read_release("newest none"), Ok(None));
        let r = read_release("newest 2.9.1 rsBase-linux-x64-small.tar.gz 5 abc New%0A%E2%80%A2%20x").unwrap().unwrap();
        assert_eq!((r.version.as_str(), r.package.as_str(), r.size, r.sum.as_str(), r.notes.as_str()), ("2.9.1", "rsBase-linux-x64-small.tar.gz", 5, "abc", "New\n• x"));
        assert!(read_release("newest 2.9.1 - 0 - x").unwrap().unwrap().package.is_empty());
        assert!(read_release("newest").is_err());
    }

    #[test]
    fn only_a_copy_from_a_package_replaces_itself() {
        let dir = std::env::temp_dir().join(format!("rsbase-place-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let engine = crate::engine::engine_file_names().pop().unwrap();
        let put = |p: &str| { let f = dir.join(p); std::fs::create_dir_all(f.parent().unwrap()).unwrap(); std::fs::write(f, "x").unwrap(); };
        put("a/rsbase");
        assert_eq!(Place::of(&dir.join("a/rsbase"), false), None);
        put("a/LICENSE");
        put(&format!("a/engine/{engine}"));
        let p = Place::of(&dir.join("a/rsbase"), false).unwrap();
        assert!(p.root == dir.join("a") && p.last == "rsbase" && p.writable() && !p.work().exists());
        // the Mac: a bundle with a name of its own, then one that holds the data
        for f in ["LICENSE".to_string(), format!("engine/{engine}")] { put(&format!("My rsBase.app/Contents/Resources/{f}")); }
        let exe = dir.join("My rsBase.app/Contents/MacOS/rsbase");
        let p = Place::of(&exe, true).unwrap();
        assert!(p.root == dir && p.last == "My rsBase.app" && p.program(&dir) == exe);
        put("My rsBase.app/Contents/MacOS/rsBase data/store.json");
        assert_eq!(Place::of(&exe, true), None);
        for bad in ["/Volumes/rsBase/rsBase.app/Contents/MacOS/rsbase", "/private/var/folders/x/AppTranslocation/y/d/rsBase.app/Contents/MacOS/rsbase"] { assert_eq!(Place::of(Path::new(bad), true), None); }
        std::fs::remove_dir_all(&dir).unwrap();
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Where rsBase keeps its data. The standard folder is the one the system has for programs. The user can move the data
//! to another folder, for example on a USB drive; the standard folder then holds only a note with the new place. A
//! folder named "rsBase data" next to the program comes before both, so that program and data can travel together.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering::Relaxed};
use std::sync::{Arc, Mutex};
use std::time::SystemTime;

/// The name of a new data folder, inside the folder that the user picked or next to the program
pub const NAME: &str = "rsBase data";
/// The note in the standard folder: the path of the folder in use
const PLACE: &str = "data-folder.txt";
/// The path a data folder had when rsBase last used it. Settings and the list of downloaded games name files inside the
/// folder with their full path, which changes with the drive letter.
const HERE: &str = "this-folder.txt";
/// Files that stay behind: they belong to the running program, to this place, or are made again
const LEFT_OUT: [&str; 5] = ["rsbase.lock", "open.request", PLACE, HERE, "cache"];

#[derive(Clone, Debug, PartialEq)]
pub struct Place {
    pub dir: PathBuf,
    /// the folder in the note, if it is not there or cannot be written to
    pub missing: Option<PathBuf>,
}

/// The folder for this start, decided once for each standard folder
static CHOSEN: Mutex<Option<(PathBuf, Place)>> = Mutex::new(None);
/// Where the data goes when the program ends, and when the copy began (None: the folder keeps its own data)
static NEXT: Mutex<Option<(PathBuf, Option<SystemTime>)>> = Mutex::new(None);

pub fn place(standard: &Path) -> Place {
    let mut c = CHOSEN.lock().unwrap_or_else(|e| e.into_inner());
    if let Some((s, p)) = &*c { if s == standard { return p.clone(); } }
    let beside = std::env::current_exe().ok().and_then(|p| Some(p.parent()?.join(NAME)));
    let p = choose(standard, beside.as_deref());
    *c = Some((standard.to_path_buf(), p.clone()));
    p
}

fn choose(standard: &Path, beside: Option<&Path>) -> Place {
    if let Some(b) = beside { if b.is_dir() && writable(b) { return Place { dir: b.to_path_buf(), missing: None }; } }
    match std::fs::read_to_string(standard.join(PLACE)).ok().map(|t| PathBuf::from(t.trim())).filter(|p| p.is_absolute()) {
        Some(p) if p.is_dir() && writable(&p) => Place { dir: p, missing: None },
        Some(p) => Place { dir: standard.to_path_buf(), missing: Some(p) },
        None => Place { dir: standard.to_path_buf(), missing: None },
    }
}

fn writable(dir: &Path) -> bool {
    let p = dir.join(format!("write-test-{}.tmp", std::process::id()));
    let ok = std::fs::write(&p, b"rsBase").is_ok();
    let _ = std::fs::remove_file(&p);
    ok
}

/// The data lies next to the program. The note in the standard folder has no effect then.
pub fn beside_program(dir: &Path) -> bool { std::env::current_exe().is_ok_and(|p| p.parent().is_some_and(|d| d.join(NAME) == dir)) }

pub fn has_data(dir: &Path) -> bool { dir.join("store.json").is_file() || dir.join("settings.json").is_file() }

/// The data folder for the folder that the user picked: the folder itself if it is empty or holds data of rsBase,
/// otherwise a new one inside it. None if rsBase cannot keep its data there.
pub fn target(now: &Path, picked: &Path) -> Option<PathBuf> {
    let empty = std::fs::read_dir(picked).ok()?.next().is_none();
    let to = if has_data(picked) || empty { picked.to_path_buf() } else { picked.join(NAME) };
    let real = |p: &Path| std::fs::canonicalize(p).unwrap_or_else(|_| p.to_path_buf());
    let (a, b) = (real(now), real(picked));
    // neither may lie in the other, or the copy would copy itself
    if b.starts_with(&a) || a.starts_with(real(&to)) || !writable(picked) { return None; }
    Some(to)
}

/// All files to copy, as paths inside the folder, with their sizes
fn files(dir: &Path) -> std::io::Result<Vec<(PathBuf, u64)>> {
    fn walk(root: &Path, sub: &Path, out: &mut Vec<(PathBuf, u64)>) -> std::io::Result<()> {
        for e in std::fs::read_dir(root.join(sub))? {
            let e = e?;
            let name = e.file_name();
            let text = name.to_string_lossy();
            if sub.as_os_str().is_empty() && LEFT_OUT.contains(&&*text) || text.ends_with(".tmp") { continue; }
            let (rel, kind) = (sub.join(&name), e.file_type()?);
            if kind.is_dir() { walk(root, &rel, out)?; } else if let Ok(m) = std::fs::metadata(e.path()) { if m.is_file() { out.push((rel, m.len())); } }
        }
        Ok(())
    }
    let mut out = vec![];
    walk(dir, Path::new(""), &mut out)?;
    Ok(out)
}

pub fn size(dir: &Path) -> u64 { files(dir).map_or(0, |f| f.iter().map(|x| x.1).sum()) }

/// The copy that runs beside the window
#[derive(Default)]
pub struct Copying { pub done: AtomicU64, pub total: AtomicU64, cancel: AtomicBool, result: Mutex<Option<Result<(), String>>> }

impl Copying {
    pub fn start(from: PathBuf, to: PathBuf, wake: impl Fn() + Send + 'static) -> Arc<Copying> {
        let c = Arc::new(Copying::default());
        let own = c.clone();
        std::thread::spawn(move || {
            let begun = SystemTime::now();
            let r = own.run(&from, &to);
            if r.is_ok() { *NEXT.lock().unwrap_or_else(|e| e.into_inner()) = Some((to, Some(begun))); }
            *own.result.lock().unwrap_or_else(|e| e.into_inner()) = Some(r);
            wake();
        });
        c
    }
    pub fn cancel(&self) { self.cancel.store(true, Relaxed); }
    pub fn cancelled(&self) -> bool { self.cancel.load(Relaxed) }
    pub fn result(&self) -> Option<Result<(), String>> { self.result.lock().unwrap_or_else(|e| e.into_inner()).clone() }

    fn run(&self, from: &Path, to: &Path) -> Result<(), String> {
        let list = files(from).map_err(|e| e.to_string())?;
        self.total.store(list.iter().map(|x| x.1).sum(), Relaxed);
        let mut made = vec![];
        for (rel, n) in &list {
            let there = to.join(rel).exists();
            let r = if self.cancel.load(Relaxed) { Err(std::io::Error::other("cancelled")) } else { copy(from, to, rel, &self.cancel, &self.done) };
            if !there { made.push(to.join(rel)); }
            if let Err(e) = r {
                // an unfinished copy must not look like a data folder later
                for f in &made { let _ = std::fs::remove_file(f); }
                return Err(format!("{} ({}, {n} B)", e, rel.display()));
            }
        }
        Ok(())
    }
}

/// Copies one file. A file that has gone since the list was made is no error.
fn copy(from: &Path, to: &Path, rel: &Path, cancel: &AtomicBool, done: &AtomicU64) -> std::io::Result<()> {
    use std::io::{Read, Write};
    let mut f = match std::fs::File::open(from.join(rel)) { Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(()), f => f? };
    let dst = to.join(rel);
    if let Some(d) = dst.parent() { std::fs::create_dir_all(d)?; }
    let mut out = std::fs::File::create(&dst)?;
    let mut buf = vec![0u8; 1 << 20];
    loop {
        if cancel.load(Relaxed) { return Err(std::io::Error::other("cancelled")); }
        let n = f.read(&mut buf)?;
        if n == 0 { break; }
        out.write_all(&buf[..n])?;
        done.fetch_add(n as u64, Relaxed);
    }
    out.sync_all()
}

/// From the next start on, rsBase uses this folder, which holds data already.
pub fn use_next(to: PathBuf) { *NEXT.lock().unwrap_or_else(|e| e.into_inner()) = Some((to, None)); }

/// The last step, after the program has saved everything: copies what has changed since the copy began, and writes the
/// note. After an error the old folder stays in use.
pub fn finish(standard: &Path, now: &Path) -> std::io::Result<()> {
    let next = NEXT.lock().unwrap_or_else(|e| e.into_inner()).take();
    next.map_or(Ok(()), |(to, begun)| finish_to(standard, now, &to, begun))
}

fn finish_to(standard: &Path, now: &Path, to: &Path, begun: Option<SystemTime>) -> std::io::Result<()> {
    let Some(begun) = begun else { return point(standard, to) };
    for (rel, _) in files(now)? {
        let changed = std::fs::metadata(now.join(&rel)).and_then(|m| m.modified()).map_or(true, |t| t >= begun);
        if changed || !to.join(&rel).exists() { copy(now, to, &rel, &AtomicBool::new(false), &AtomicU64::new(0))?; }
    }
    // the paths in the copy still name the old folder
    std::fs::write(to.join(HERE), now.to_string_lossy().as_bytes())?;
    point(standard, to)
}

fn point(standard: &Path, to: &Path) -> std::io::Result<()> {
    let note = standard.join(PLACE);
    if to == standard { return match std::fs::remove_file(note) { Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(e), _ => Ok(()) }; }
    std::fs::create_dir_all(to)?;
    crate::settings::write_atomic(&note, to.to_string_lossy().as_bytes())
}

/// Before the data is read: if the folder has another path than last time, corrects the paths inside its files.
pub fn arrive(dir: &Path) {
    let (note, here) = (dir.join(HERE), dir.to_string_lossy().to_string());
    let old = std::fs::read_to_string(&note).ok();
    if old.as_deref() == Some(&here) { return; }
    if let Some(old) = old.filter(|o| !o.trim().is_empty()) {
        for name in ["settings.json", "store.json"] {
            let p = dir.join(name);
            let Ok(text) = std::fs::read_to_string(&p) else { continue };
            let new = new_paths(&text, &old, &here);
            if new != text && serde_json::from_str::<serde_json::Value>(&new).is_ok() && crate::settings::write_atomic(&p, &new).is_err() { return; }
        }
    }
    let _ = std::fs::write(&note, here);
}

/// Replaces the folder `old` by `new` in a JSON text. Values of store.json are JSON texts themselves, so a path can be
/// escaped once or twice.
fn new_paths(text: &str, old: &str, new: &str) -> String {
    let esc = |s: &str| { let q = serde_json::to_string(s).unwrap_or_default(); q[1..q.len() - 1].to_string() };
    let (mut out, mut a, mut b, mut last) = (text.to_string(), old.to_string(), new.to_string(), String::new());
    for _ in 0..3 {
        (a, b) = (esc(&a), esc(&b));
        if a == last { break; }
        out = replace_dir(&out, &a, &b);
        last = a.clone();
    }
    out
}

fn replace_dir(text: &str, a: &str, b: &str) -> String {
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(i) = rest.find(a) {
        let after = &rest[i + a.len()..];
        out.push_str(&rest[..i]);
        // "/data" is not the start of "/data2/x"
        out.push_str(if after.starts_with(['/', '\\', '"']) { b } else { a });
        rest = after;
    }
    out.push_str(rest);
    out
}

/// "1.2 GB"
pub fn size_text(n: u64) -> String {
    let mb = n as f64 / 1e6;
    if mb >= 1000.0 { format!("{} GB", crate::i18n::num(mb / 1000.0, 1)) } else { format!("{} MB", mb.ceil().max(1.0)) }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("rsbase-folder-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }
    fn put(dir: &Path, name: &str, text: &str) { let p = dir.join(name); std::fs::create_dir_all(p.parent().unwrap()).unwrap(); std::fs::write(p, text).unwrap(); }
    fn get(dir: &Path, name: &str) -> String { std::fs::read_to_string(dir.join(name)).unwrap() }

    #[test]
    fn the_data_moves_with_its_paths() {
        let d = temp("move");
        let (standard, stick) = (d.join("standard"), d.join("stick"));
        std::fs::create_dir_all(&stick).unwrap();
        put(&stick, "holiday.txt", "x");
        let own = standard.join("online").join("a.pgn").to_string_lossy().to_string();
        let accounts = serde_json::json!([{ "path": own }]).to_string();
        put(&standard, "store.json", &serde_json::json!({ "rs.accounts": accounts, "rs.other": "/elsewhere/b.pgn" }).to_string());
        put(&standard, "settings.json", &serde_json::json!({ "syzygyPath": standard.join("tables") }).to_string());
        put(&standard, "online/a.pgn", "1. e4 *");
        put(&standard, "cache/big.bin", "x");
        put(&standard, "rsbase.lock", "");
        arrive(&standard);

        let to = target(&standard, &stick).unwrap();
        assert_eq!(to, stick.join(NAME), "a folder with other files gets a folder of its own inside");
        let c = Copying::default();
        c.run(&standard, &to).unwrap();
        assert_eq!(c.done.load(Relaxed), c.total.load(Relaxed));
        // a change after the copy, as the program saves at its end
        let begun = SystemTime::now() - std::time::Duration::from_secs(5);
        put(&standard, "online/a.pgn", "1. d4 *");
        put(&standard, "late.txt", "late");
        finish_to(&standard, &standard, &to, Some(begun)).unwrap();
        assert_eq!(choose(&standard, None), Place { dir: to.clone(), missing: None });
        arrive(&to);
        assert_eq!((get(&to, "online/a.pgn"), get(&to, "late.txt")), ("1. d4 *".into(), "late".into()));
        assert!(!to.join("cache").exists() && !to.join("rsbase.lock").exists());
        let read = |dir: &Path| {
            let s: serde_json::Value = serde_json::from_str(&get(dir, "store.json")).unwrap();
            assert_eq!(s["rs.other"], "/elsewhere/b.pgn");
            let a: serde_json::Value = serde_json::from_str(s["rs.accounts"].as_str().unwrap()).unwrap();
            let t: serde_json::Value = serde_json::from_str(&get(dir, "settings.json")).unwrap();
            (PathBuf::from(a[0]["path"].as_str().unwrap()), PathBuf::from(t["syzygyPath"].as_str().unwrap()))
        };
        assert_eq!(read(&to), (to.join("online").join("a.pgn"), to.join("tables")));

        // the drive gets another name, then it is not there at all
        let other = d.join("stick2").join(NAME);
        std::fs::create_dir_all(other.parent().unwrap()).unwrap();
        std::fs::rename(&to, &other).unwrap();
        arrive(&other);
        assert_eq!(read(&other), (other.join("online").join("a.pgn"), other.join("tables")));
        assert_eq!(choose(&standard, None), Place { dir: standard.clone(), missing: Some(to.clone()) });
        // a folder next to the program comes first
        assert_eq!(choose(&standard, Some(&other)).dir, other);
        // back to the standard folder
        point(&standard, &standard).unwrap();
        assert_eq!(choose(&standard, None), Place { dir: standard.clone(), missing: None });
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_stopped_copy_leaves_nothing() {
        let d = temp("stop");
        let (from, to) = (d.join("from"), d.join("to"));
        put(&from, "store.json", "{}");
        put(&from, "b.pgn", "*");
        let c = Copying::default();
        c.cancel();
        assert!(c.run(&from, &to).is_err());
        assert!(!has_data(&to));
        // a folder inside the data folder, and the data folder itself, are refused
        std::fs::create_dir_all(from.join("inside")).unwrap();
        assert_eq!((target(&from, &from.join("inside")), target(&from, &from)), (None, None));
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn windows_paths_are_found_at_each_level() {
        let (old, new) = (r"C:\Users\Ä b\data", r"E:\rsBase data");
        let inner = serde_json::json!({ "p": format!(r"{old}\x.pgn"), "q": r"C:\Users\Ä b\data2\x" }).to_string();
        let text = serde_json::json!({ "own": old, "list": inner }).to_string();
        let v: serde_json::Value = serde_json::from_str(&new_paths(&text, old, new)).unwrap();
        assert_eq!(v["own"], new);
        let i: serde_json::Value = serde_json::from_str(v["list"].as_str().unwrap()).unwrap();
        assert_eq!((i["p"].as_str(), i["q"].as_str()), (Some(r"E:\rsBase data\x.pgn"), Some(r"C:\Users\Ä b\data2\x")));
    }
}

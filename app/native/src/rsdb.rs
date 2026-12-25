// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Client of rsdb, the C++ database core. rsengine is started a second time and told "rsdb". Requests are lines "<id>
//! <command> <args…>" with percent-encoded arguments. Replies are tab-separated lines "<id>\t<type>\t…" that end with
//! "<id>\tend\tok|err\t…". Id 0 is used for events (progress, tree ready). Everything is polled from the interface
//! thread: request() returns an id, and take() hands over the reply.

use std::collections::HashMap;
use std::time::{Duration, Instant};

use crate::engine::{Proc, ProcEvent};

#[derive(Clone, Debug, Default)]
pub struct Reply { pub rows: Vec<Vec<String>>, pub info: Vec<String> }

#[derive(Clone, Debug, PartialEq)]
pub enum DbEvent {
    /// what (index, tree, find), done, total
    Progress(String, u64, u64),
    /// the opening tree is ready: positions, milliseconds
    TreeReady(u64, u64),
    /// games changed in the core's memory that are not in the file yet (0 after open and save)
    Changes(u64),
    /// another list of games is open: the numbers from before belong to no game any more
    List,
    /// the process has ended
    Exit,
}

#[derive(PartialEq, Clone, Copy, Debug)]
pub enum State { Off, Starting, Ready, Failed }

pub struct Rsdb {
    proc: Option<Proc>,
    pub state: State,
    started: Option<Instant>,
    next: u64,
    /// the number of the open list. It goes along with every command that names games by their numbers, and the core
    /// refuses the command when another list has been opened by the time it is read.
    list: u64,
    pending: HashMap<u64, Vec<Vec<String>>>,
    done: HashMap<u64, Result<Reply, String>>,
    pub events: Vec<DbEvent>,
    /// an engine that did not answer "rsdb ready" is not tried again
    failed_path: Option<String>,
}

impl Default for Rsdb { fn default() -> Self { Rsdb::new() } }

/// Percent-encodes everything but A-Z a-z 0-9 - _ . ! ~ * ' ( ), byte by byte in UTF-8
pub fn enc(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for b in s.bytes() {
        if b.is_ascii_alphanumeric() || b"-_.!~*'()".contains(&b) { out.push(b as char); } else { out.push_str(&format!("%{b:02X}")); }
    }
    out
}

/// The reverse; invalid sequences are kept as they are
pub fn dec(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 2 < b.len() && s.is_char_boundary(i + 3) {
            if let Ok(v) = u8::from_str_radix(&s[i + 1..i + 3], 16) { out.push(v); i += 3; continue; }
        }
        out.push(b[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).to_string()
}

/// Text in an old code page as UTF-8, by a core of its own ("utf8" in rsdb.cpp). None without a core that can do it.
pub fn to_utf8(text: &[u8]) -> Option<String> {
    static N: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
    let engine = crate::engine::default_engine_path()?;
    let file = std::env::temp_dir().join(format!("rsbase-text-{}-{}", std::process::id(), N.fetch_add(1, std::sync::atomic::Ordering::Relaxed)));
    let new = file.with_extension("utf8");
    std::fs::write(&file, text).ok()?;
    let mut core = Rsdb::new();
    core.start(&engine, || {});
    let (began, mut asked) = (Instant::now(), None);
    while matches!(core.state, State::Starting | State::Ready) && began.elapsed() < Duration::from_secs(20) {
        core.poll();
        if core.ready() && asked.is_none() { asked = core.request("utf8", &[&file.to_string_lossy(), &new.to_string_lossy()]); }
        if asked.is_some_and(|id| core.done.contains_key(&id)) { break; }
        std::thread::sleep(Duration::from_millis(5));
    }
    let ok = asked.and_then(|id| core.take(id)).is_some_and(|r| r.is_ok());
    core.stop();
    let out = ok.then(|| std::fs::read_to_string(&new).ok()).flatten();
    let _ = (std::fs::remove_file(&file), std::fs::remove_file(&new));
    out
}

impl Rsdb {
    pub fn new() -> Rsdb { Rsdb { proc: None, state: State::Off, started: None, next: 0, list: 0, pending: HashMap::new(), done: HashMap::new(), events: vec![], failed_path: None } }

    pub fn ready(&self) -> bool { self.state == State::Ready }

    /// Starts the core from rsengine at `path`. An engine without rsdb counts as failed after 5 s without an answer.
    pub fn start(&mut self, path: &str, wake: impl Fn() + Send + 'static) -> bool {
        if self.state == State::Ready || self.state == State::Starting { return true; }
        if self.failed_path.as_deref() == Some(path) { self.state = State::Failed; return false; }
        match Proc::start(path, wake) {
            Ok(mut p) => {
                if p.send("rsdb").is_err() { self.state = State::Failed; return false; }
                self.proc = Some(p);
                self.state = State::Starting;
                self.started = Some(Instant::now());
                self.failed_path = Some(path.to_string());   // cleared once it answers
                true
            }
            Err(_) => { self.state = State::Failed; false }
        }
    }

    /// Reads what the core has written. Call it every frame.
    pub fn poll(&mut self) {
        let mut lines = vec![];
        let mut exited = false;
        if let Some(p) = &self.proc {
            while let Some(ev) = p.try_recv() {
                match ev { ProcEvent::Line(l) => lines.push(l), ProcEvent::Exit(_) => { exited = true; break; } }
            }
        }
        for l in lines { self.on_line(&l); }
        if self.state == State::Starting && self.started.is_some_and(|t| t.elapsed() > Duration::from_secs(5)) { self.stop(); self.state = State::Failed; }
        if exited { self.on_exit(); }
    }

    fn on_line(&mut self, line: &str) {
        if self.state == State::Starting {
            if line.starts_with("rsdb ready") {
                self.state = State::Ready;
                self.failed_path = None;
                // Tell the core where to keep its index cache, from which big databases open faster. An older core
                // answers "unknown command", which is ignored.
                let dir = crate::settings::data_dir().join("cache");
                if let Some(id) = self.request("cachedir", &[&dir.to_string_lossy()]) { self.forget(id); }
            }
            return;
        }
        let f: Vec<&str> = line.split('\t').collect();
        let Ok(id) = f[0].parse::<u64>() else { return };
        if id == 0 {
            match f.get(1).copied() {
                Some("progress") => self.events.push(DbEvent::Progress(f.get(2).unwrap_or(&"").to_string(), num(f.get(3)), num(f.get(4)))),
                Some("tree") if f.get(2) == Some(&"ready") => self.events.push(DbEvent::TreeReady(num(f.get(3)), num(f.get(4)))),
                Some("list") => { self.list = num(f.get(2)); self.events.push(DbEvent::List); }
                Some("changes") => self.events.push(DbEvent::Changes(num(f.get(2)))),
                _ => {}
            }
            return;
        }
        if !self.pending.contains_key(&id) { return; }
        if f.get(1) == Some(&"end") {
            let rows = self.pending.remove(&id).unwrap_or_default();
            let r = if f.get(2) == Some(&"ok") { Ok(Reply { rows, info: f[3.min(f.len())..].iter().map(|s| s.to_string()).collect() }) }
                else { Err(f.get(3).map(|s| s.to_string()).unwrap_or_else(|| "rsdb error".into())) };
            self.done.insert(id, r);
        } else if let Some(rows) = self.pending.get_mut(&id) {
            rows.push(f[1..].iter().map(|s| s.to_string()).collect());
        }
    }

    fn on_exit(&mut self) {
        let was = self.state;
        self.proc = None;
        self.state = if was == State::Starting { State::Failed } else { State::Off };
        for (id, _) in self.pending.drain() { self.done.insert(id, Err("The database core closed".into())); }
        self.events.push(DbEvent::Exit);
    }

    /// Sends a request. None when the core is not running or the line would be longer than 4000 bytes.
    pub fn request(&mut self, cmd: &str, args: &[&str]) -> Option<u64> {
        if self.state != State::Ready { return None; }
        self.next += 1;
        let id = self.next;
        let mut line = format!("{id} {cmd}");
        if self.list > 0 && ["game", "putend", "delete", "undelete", "medals", "dups", "rename", "renameall", "ecofill", "settag"].contains(&cmd) { line.push_str(&format!(" @{}", self.list)); }
        for a in args { line.push(' '); line.push_str(&enc(a)); }
        if line.len() > 4000 { return None; }
        let ok = self.proc.as_mut().map(|p| p.send(&line).is_ok()).unwrap_or(false);
        if !ok { return None; }
        self.pending.insert(id, vec![]);
        Some(id)
    }

    /// An answer as if the core had sent it
    #[cfg(test)]
    pub fn answer(&mut self, id: u64, r: Result<Reply, String>) { self.done.insert(id, r); }

    /// A question that has no answer yet
    #[cfg(test)]
    pub fn ask(&mut self, id: u64) { self.pending.insert(id, vec![]); }

    /// The reply to a request, once it is complete
    pub fn take(&mut self, id: u64) -> Option<Result<Reply, String>> { self.done.remove(&id) }

    /// Forgets a request; its reply is dropped when it comes.
    pub fn forget(&mut self, id: u64) { self.pending.remove(&id); self.done.remove(&id); }

    /// Gives up a request that is waiting or running: the core drops it, and the ones behind it get their turn. An older
    /// core answers "unknown command" and finishes the request.
    pub fn cancel(&mut self, id: u64) {
        if !self.pending.contains_key(&id) { self.forget(id); return; }
        self.forget(id);
        if let Some(c) = self.request("cancel", &[&id.to_string()]) { self.forget(c); }
    }

    /// Asks the core to end a request early and still waits for its answer: "cancelled", or the result when it was done first.
    pub fn stop_request(&mut self, id: u64) { if let Some(c) = self.request("cancel", &[&id.to_string()]) { self.forget(c); } }

    /// Ends the core without "quit": its input just ends, as after a crash, so the journal with the changes that are
    /// not in the file yet stays and is applied when the database is opened again.
    pub fn abandon(&mut self) { self.proc = None; self.state = State::Off; self.pending.clear(); self.done.clear(); }

    pub fn stop(&mut self) {
        if let Some(p) = self.proc.take() { std::thread::spawn(move || p.kill()); }
        self.state = State::Off;
        // whoever still waits for an answer gets one
        self.done = self.pending.drain().map(|(id, _)| (id, Err("The database core closed".into()))).collect();
    }
}

impl Drop for Rsdb { fn drop(&mut self) { self.stop(); } }

fn num(s: Option<&&str>) -> u64 { s.and_then(|x| x.parse().ok()).unwrap_or(0) }

#[cfg(test)]
mod tests {
    use super::*;
    /// Needs a built engine; without one the text is read as Latin-1, which mygames.rs tests.
    #[test]
    fn old_code_pages_become_utf8() {
        if crate::engine::default_engine_path().is_none() { return; }
        assert_eq!(to_utf8(b"[White \"Y\xFDlmaz, Bar\xFD\xFE\"]\n").as_deref(), Some("[White \"Yılmaz, Barış\"]\n"));
        assert_eq!(to_utf8(b"[White \"\xCA\xE0\xF0\xEF\xEE\xE2\"]\n").as_deref(), Some("[White \"Карпов\"]\n"));
    }

    #[test]
    fn encoding_matches_encode_uri_component() {
        assert_eq!(enc("a b/c"), "a%20b%2Fc");
        assert_eq!(enc("Çağrı"), "%C3%87a%C4%9Fr%C4%B1");
        assert_eq!(enc("-_.!~*'()"), "-_.!~*'()");
        assert_eq!(dec("a%20b%2Fc"), "a b/c");
        assert_eq!(dec(&enc("Çağrı 1/2")), "Çağrı 1/2");
        assert_eq!(dec("100%"), "100%");
    }
}

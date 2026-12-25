// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! DGT electronic board. A small rsengine process in "dgt" mode (engine/src/board/dgt.cpp) talks to the board. It is
//! polled every frame, and requests (ports, open) wait for their answers without blocking the window.

use std::time::{Duration, Instant};

use crate::engine::{Proc, ProcEvent};
use crate::i18n::{t, tv};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Status { Off, Connecting, InSync, Differs }

#[derive(Clone, Debug)]
pub struct Port { pub name: String, pub usb: bool }

/// What the app has to react to
#[derive(Debug)]
#[allow(dead_code)] // the contents are for the log; the screen needs only the kind
pub enum DgtEvent { Move(String), Takeback, NewGame, Ports(Vec<Port>), Connected(String), Failed(String), Closed(String) }

enum Want { Ports, Open }

pub struct Dgt {
    proc: Option<Proc>,
    ready: bool,
    started: Option<Instant>,
    want: Option<(Want, Instant, Duration)>,
    /// requests that wait for the process to start or for the answer to an earlier request
    waiting: Vec<String>,
    ports_seen: Vec<Port>,
    /// started only to list the ports, so stop again after the answer
    list_only: bool,
    pub status: Status,
    pub port: String,
    pub version: String,
    pub error: String,
    pub ports: Vec<Port>,
    last_sent: String,
}

/// Why no board was connected. The core says it in English: "no USB serial port found: ...", "no DGT board answered on
/// COM3", or "COM3: access denied".
fn open_error(why: &str) -> String {
    if why.starts_with("no USB") { return t("No USB serial port was found. Is the board plugged in?"); }
    if let Some(port) = why.strip_prefix("no DGT board answered on ") { return tv("No DGT board answered on {port}", &[("port", port)]); }
    match why.split_once(": ") { Some((port, _)) => tv("The port {port} could not be opened", &[("port", port)]), None => why.to_string() }
}

impl Default for Dgt {
    fn default() -> Self { Dgt { proc: None, ready: false, started: None, want: None, waiting: vec![], ports_seen: vec![], list_only: false, status: Status::Off, port: String::new(), version: String::new(), error: String::new(), ports: vec![], last_sent: String::new() } }
}

impl Dgt {
    fn start(&mut self, paths: &[String], wake: impl Fn() + Send + Clone + 'static) -> bool {
        if self.proc.is_some() { return true; }
        for p in paths {
            if let Ok(mut pr) = Proc::start(p, wake.clone()) {
                if pr.send("dgt").is_ok() { self.proc = Some(pr); self.ready = false; self.started = Some(Instant::now()); return true; }
            }
        }
        false
    }

    fn send(&mut self, line: &str) { if let Some(p) = self.proc.as_mut() { let _ = p.send(line); } }

    /// Starts the process and opens the port. `paths` are tried in order, with the engine that ships with rsBase
    /// first, because another engine may not have the DGT mode.
    pub fn connect(&mut self, paths: &[String], port: &str, wake: impl Fn() + Send + Clone + 'static) {
        if self.status == Status::Connecting { return; }
        self.status = Status::Connecting;
        self.error.clear();
        self.list_only = false;
        if !self.start(paths, wake) { self.status = Status::Off; self.error = t("This needs a newer rsengine. Build the engine again (make in the engine folder)."); return; }
        let line = format!("open {}", if port.is_empty() { "auto" } else { port });
        self.waiting.push(line);
        self.next_request();
    }

    pub fn list_ports(&mut self, paths: &[String], wake: impl Fn() + Send + Clone + 'static) {
        let was = self.proc.is_some();
        if !self.start(paths, wake) { return; }
        if !was { self.list_only = true; }
        if !self.waiting.iter().any(|w| w == "ports") { self.waiting.push("ports".into()); }
        self.next_request();
    }

    /// Sends the next request once the process is there and has answered the one before.
    fn next_request(&mut self) {
        if !self.ready || self.want.is_some() || self.waiting.is_empty() { return; }
        let line = self.waiting.remove(0);
        let (w, secs) = if line == "ports" { (Want::Ports, 5) } else { (Want::Open, 60) };
        self.ports_seen.clear();
        self.want = Some((w, Instant::now(), Duration::from_secs(secs)));
        self.send(&line);
    }

    pub fn disconnect(&mut self) {
        if let Some(mut p) = self.proc.take() { let _ = p.send("close"); std::thread::spawn(move || p.kill()); }
        self.ready = false;
        self.want = None;
        self.waiting.clear();
        self.status = Status::Off;
        self.error.clear();
        self.last_sent.clear();
    }

    /// Sends the position that the app shows (start FEN and moves), but only when it changed.
    pub fn position(&mut self, fen: &str, moves: &[String]) {
        if !self.ready || matches!(self.status, Status::Off | Status::Connecting) { return; }
        let line = format!("position fen {fen}{}", if moves.is_empty() { String::new() } else { format!(" moves {}", moves.join(" ")) });
        if line == self.last_sent { return; }
        self.last_sent = line.clone();
        self.send(&line);
    }

    pub fn resync(&mut self) { self.last_sent.clear(); }

    pub fn poll(&mut self) -> Vec<DgtEvent> {
        let mut out = vec![];
        let mut lines = vec![];
        let mut exited = false;
        if let Some(p) = self.proc.as_ref() {
            while let Some(ev) = p.try_recv() { match ev { ProcEvent::Line(l) => lines.push(l), ProcEvent::Exit(_) => { exited = true; break; } } }
        }
        for l in lines {
            if !self.ready {
                if l == "dgt ready" {
                    self.ready = true;
                    self.next_request();
                }
                continue;
            }
            match &self.want {
                Some((Want::Ports, ..)) if l.starts_with("port ") => {
                    let w: Vec<&str> = l.split(' ').collect();
                    if w.len() >= 3 { self.ports_seen.push(Port { name: w[1].into(), usb: w[2] == "usb" }); }
                    continue;
                }
                Some((Want::Ports, ..)) if l == "ports end" => {
                    self.want = None;
                    self.ports = std::mem::take(&mut self.ports_seen);
                    out.push(DgtEvent::Ports(self.ports.clone()));
                    if self.list_only && self.status == Status::Off { self.list_only = false; self.disconnect(); return out; }
                    self.next_request();
                    continue;
                }
                Some((Want::Open, ..)) if l.starts_with("opened ") || l.starts_with("error ") => {
                    self.want = None;
                    if let Some(r) = l.strip_prefix("opened ") {
                        let w: Vec<&str> = r.split(' ').collect();
                        self.port = w.first().unwrap_or(&"").to_string();
                        self.version = w.get(1).filter(|v| **v != "-").unwrap_or(&"").to_string();
                        self.status = Status::Differs;
                        self.last_sent.clear();
                        out.push(DgtEvent::Connected(self.port.clone()));
                        self.next_request();
                    } else {
                        let e = open_error(&l[6..]);
                        self.disconnect();
                        self.error = e.clone();
                        out.push(DgtEvent::Failed(e));
                        return out;
                    }
                    continue;
                }
                _ => {}
            }
            let w: Vec<&str> = l.split(' ').collect();
            match w[0] {
                "move" if w.len() > 1 => out.push(DgtEvent::Move(w[1].to_string())),
                "takeback" => out.push(DgtEvent::Takeback),
                "newgame" => out.push(DgtEvent::NewGame),
                "state" if w.len() > 1 => self.status = if w[1] == "in-sync" { Status::InSync } else { Status::Differs },
                "closed" => {
                    let why = w[1..].join(" ");
                    self.disconnect();
                    if !why.is_empty() { self.error = t("The DGT board was unplugged or no longer answers"); }
                    out.push(DgtEvent::Closed(why));
                    return out;
                }
                _ => {}
            }
        }
        if let Some((w, at, d)) = &self.want {
            if at.elapsed() > *d {
                let ports = matches!(w, Want::Ports);
                self.want = None;
                if ports { out.push(DgtEvent::Ports(vec![])); if self.list_only && self.status == Status::Off { self.disconnect(); } self.next_request(); }
                else { self.disconnect(); self.error = t("No answer"); out.push(DgtEvent::Failed(self.error.clone())); }
            }
        }
        if !self.ready && self.started.is_some_and(|s| s.elapsed() > Duration::from_secs(5)) && self.proc.is_some() {
            let connecting = self.status == Status::Connecting;
            self.disconnect();
            if connecting { self.error = t("This needs a newer rsengine. Build the engine again (make in the engine folder)."); out.push(DgtEvent::Failed(self.error.clone())); }
        }
        if exited {
            let was = self.status != Status::Off;
            self.proc = None;
            self.ready = false;
            self.want = None;
            self.waiting.clear();
            self.status = Status::Off;
            if was { self.error = t("The board process closed"); out.push(DgtEvent::Closed(String::new())); }
        }
        out
    }

    pub fn active(&self) -> bool { self.proc.is_some() }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// "Connect" pressed while the list of ports is still on its way
    #[cfg(unix)]
    #[test]
    fn a_connection_asked_for_during_the_port_list_is_made() {
        use std::os::unix::fs::PermissionsExt;
        let dir = std::env::temp_dir().join(format!("rsbase-dgt-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let exe = dir.join("rsengine");
        std::fs::write(&exe, "#!/bin/sh\nwhile read l; do case \"$l\" in dgt) echo dgt ready;; ports) sleep 0.4; echo port COM3 usb; echo ports end;; open*) echo opened COM3 1.7;; close) exit;; esac; done\n").unwrap();
        std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
        let paths = [exe.to_string_lossy().to_string()];
        let mut d = Dgt::default();
        let wait = |d: &mut Dgt, done: &dyn Fn(&Dgt) -> bool| for _ in 0..150 { d.poll(); if done(d) { return; } std::thread::sleep(Duration::from_millis(20)); };
        d.list_ports(&paths, || {});
        wait(&mut d, &|d| d.want.is_some());
        d.connect(&paths, "", || {});
        wait(&mut d, &|d| d.status == Status::Differs);
        assert_eq!((d.status, d.ports.len(), d.port.as_str()), (Status::Differs, 1, "COM3"));
        d.disconnect();
        let _ = std::fs::remove_dir_all(dir);
    }

    /// The texts of the core (engine/src/board/dgt.cpp), which the screen shows in the language of the app
    #[test]
    fn the_errors_of_the_core_get_a_text_of_the_app() {
        let core = include_str!("../../../engine/src/board/dgt.cpp");
        for x in ["error no USB serial port found: ", "\"no DGT board answered on \" + n", "n + \": \" + err"] { assert!(core.contains(x), "{x}"); }
        assert_eq!(open_error("no USB serial port found: is the board plugged in?"), "No USB serial port was found. Is the board plugged in?");
        assert_eq!(open_error("no DGT board answered on COM3"), "No DGT board answered on COM3");
        assert_eq!(open_error("COM3: port not found"), "The port COM3 could not be opened");
    }
}

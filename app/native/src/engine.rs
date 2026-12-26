// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! UCI engines: the process, and the controller that keeps track of the search. Lines from the engine arrive on a
//! reader thread and are handled in `poll` once per frame, so the interface never waits for an engine.

use std::collections::HashMap;
use std::io::{BufRead, BufReader, Read, Write};
use std::path::PathBuf;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc::{channel, Receiver};
use std::time::{Duration, Instant};

const MAX_LINE: usize = 64 * 1024;
/// A game has up to 5,949 moves, and "position" lists them all.
const MAX_CMD: usize = 64 * 1024;
/// More lines than any engine shows. A larger number in the output is an error of the engine.
const MAX_LINES: u32 = 500;
/// How long an engine may take from uciok to readyok. Large nets are read in this time.
const READY_TIME: Duration = Duration::from_secs(60);
/// How long an engine may take to answer "stop", or to answer after the end of a search with a fixed time. After this
/// it counts as hung.
const ANSWER_TIME: Duration = Duration::from_secs(10);

pub fn engine_file_names() -> Vec<String> {
    let ext = if cfg!(windows) { ".exe" } else { "" };
    #[allow(unused_mut)]
    let mut names = vec![format!("rsengine{ext}")];
    #[cfg(target_arch = "x86_64")]
    {
        let avx2 = is_x86_feature_detected!("avx2") && is_x86_feature_detected!("fma") && is_x86_feature_detected!("bmi2");
        if avx2 && is_x86_feature_detected!("avx512f") && is_x86_feature_detected!("avx512bw") { names.push(format!("rsengine-x86-64-avx512{ext}")); }
        if avx2 { names.push(format!("rsengine-x86-64-avx2{ext}")); }
    }
    #[cfg(target_arch = "aarch64")]
    names.push(format!("rsengine-armv8{ext}"));
    names
}

pub fn cpu_supported() -> bool {
    #[cfg(target_arch = "x86_64")]
    { return is_x86_feature_detected!("avx2") && is_x86_feature_detected!("fma") && is_x86_feature_detected!("bmi2"); }
    #[cfg(target_arch = "aarch64")]
    { return true; }
    #[allow(unreachable_code)]
    false
}

/// The rsengine that ships with the app. Its folder is searched upwards from the exe, and in the installed layouts.
pub fn default_engine_path() -> Option<String> {
    let exe = std::env::current_exe().ok()?;
    let names = engine_file_names();
    let mut dir = exe.parent()?.to_path_buf();
    for _ in 0..6 {
        for base in [dir.join("engine"), dir.join("Resources").join("engine"), dir.join("lib").join("rsBase").join("engine"), dir.join("lib").join("rsbase").join("engine"), dir.clone()] {
            for name in &names { let c = base.join(name); if c.is_file() { return Some(c.to_string_lossy().to_string()); } }
        }
        if !dir.pop() { break; }
    }
    None
}

fn plain_pgn_name(name: &str) -> bool {
    let low = name.to_ascii_lowercase();
    !name.is_empty() && name.len() <= 120 && !name.starts_with('.') && (low.ends_with(".pgn") || low.ends_with(".rspz"))
        && name.chars().all(|c| c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.' | ' '))
}

/// A database that ships with rsBase (databases\<name>.pgn next to the app)
pub fn included_database_path(name: &str) -> Option<String> {
    if !plain_pgn_name(name) { return None; }
    let mut dir = std::env::current_exe().ok()?.parent()?.to_path_buf();
    for _ in 0..6 {
        // portable folder, macOS bundle (Contents/Resources), Linux install (lib/rsbase)
        for base in [dir.clone(), dir.join("Resources"), dir.join("lib").join("rsbase")] {
            let p = base.join("databases").join(name);
            if p.is_file() { return Some(p.to_string_lossy().to_string()); }
        }
        if !dir.pop() { break; }
    }
    None
}

/// The Syzygy tables that ship with rsBase (tablebases/syzygy next to the app), if the folder contains any
pub fn bundled_syzygy_dir() -> Option<String> {
    let mut dir = std::env::current_exe().ok()?.parent()?.to_path_buf();
    for _ in 0..6 {
        for base in [dir.clone(), dir.join("Resources"), dir.join("lib").join("rsbase")] {
            let p = base.join("tablebases").join("syzygy");
            let has_tables = std::fs::read_dir(&p).map(|it| it.flatten().any(|e| e.file_name().to_string_lossy().ends_with(".rtbw"))).unwrap_or(false);
            if has_tables { return Some(p.to_string_lossy().to_string()); }
        }
        if !dir.pop() { break; }
    }
    // the ones downloaded in the settings
    let p = crate::tbfetch::dir(&crate::settings::data_dir());
    p.is_dir().then(|| p.to_string_lossy().to_string())
}

fn validate_engine_path(path: &str) -> Result<PathBuf, String> {
    let p = PathBuf::from(path).canonicalize().map_err(|_| "Engine file not found".to_string())?;
    let meta = std::fs::metadata(&p).map_err(|_| "Could not read the engine file".to_string())?;
    if !meta.is_file() { return Err("The selected path is not a file".into()); }
    #[cfg(windows)]
    {
        let ext = p.extension().and_then(|e| e.to_str()).map(|e| e.to_ascii_lowercase());
        if ext.as_deref() != Some("exe") { return Err("The engine must be an .exe file".into()); }
    }
    Ok(p)
}

/// How the answer to rsengine's "complexity" command starts. The command is optional, see poll().
pub const SOFT_PREFIX: &str = "complexity ";

#[allow(dead_code)] // the exit code is kept for debugging
pub enum ProcEvent { Line(String), Exit(Option<i32>) }

/// One running engine
pub struct Proc {
    child: Child,
    stdin: ChildStdin,
    rx: Receiver<ProcEvent>,
}

impl Proc {
    pub fn start(path: &str, wake: impl Fn() + Send + 'static) -> Result<Proc, String> {
        let exe = validate_engine_path(path)?;
        let mut cmd = Command::new(&exe);
        if let Some(dir) = exe.parent() { cmd.current_dir(dir); }
        cmd.stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::null());
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            const CREATE_NO_WINDOW: u32 = 0x0800_0000;
            cmd.creation_flags(CREATE_NO_WINDOW);
        }
        let mut child = cmd.spawn().map_err(|e| crate::i18n::io_err(&e))?;
        let stdin = child.stdin.take().ok_or("no pipe to the engine")?;
        let stdout = child.stdout.take().ok_or("no pipe from the engine")?;
        let (tx, rx) = channel();
        std::thread::Builder::new().name("engine-out".into()).spawn(move || {
            let mut r = BufReader::new(stdout);
            let mut buf = Vec::new();
            loop {
                buf.clear();
                match r.by_ref().take(MAX_LINE as u64).read_until(b'\n', &mut buf) {
                    Ok(0) | Err(_) => break,
                    Ok(_) => {
                        let s = String::from_utf8_lossy(&buf).trim_end_matches(['\r', '\n']).to_string();
                        if tx.send(ProcEvent::Line(s)).is_err() { return; }
                        wake();
                    }
                }
            }
            let _ = tx.send(ProcEvent::Exit(None));
            wake();
        }).map_err(|e| e.to_string())?;
        Ok(Proc { child, stdin, rx })
    }
    pub fn send(&mut self, line: &str) -> Result<(), String> {
        if line.len() > MAX_CMD || line.contains(['\n', '\r']) { return Err("Invalid engine command".into()); }
        self.stdin.write_all(format!("{line}\n").as_bytes()).map_err(|e| e.to_string())?;
        self.stdin.flush().map_err(|e| e.to_string())
    }
    pub fn try_recv(&self) -> Option<ProcEvent> { self.rx.try_recv().ok() }
    pub fn kill(mut self) {
        let _ = self.stdin.write_all(b"quit\n");
        let _ = self.stdin.flush();
        // give the engine a moment to quit by itself, then end it
        let t = Instant::now();
        while t.elapsed() < Duration::from_millis(300) {
            if let Ok(Some(_)) = self.child.try_wait() { return; }
            std::thread::sleep(Duration::from_millis(10));
        }
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

// ---------------------------------------------------------------- UCI

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Info {
    pub depth: Option<u32>,
    pub seldepth: Option<u32>,
    pub multipv: Option<u32>,
    pub nodes: Option<u64>,
    pub nps: Option<u64>,
    pub time: Option<u64>,
    pub hashfull: Option<u32>,
    pub tbhits: Option<u64>,
    pub cp: Option<i32>,
    pub mate: Option<i32>,
    pub bound: Option<String>,
    pub wdl: Option<[u32; 3]>,
    pub pv: Vec<String>,
    pub string: Option<String>,
}

fn is_uci_move(m: &str) -> bool {
    let b = m.as_bytes();
    (b.len() == 4 || b.len() == 5) && (b'a'..=b'h').contains(&b[0]) && (b'1'..=b'8').contains(&b[1]) && (b'a'..=b'h').contains(&b[2]) && (b'1'..=b'8').contains(&b[3]) && (b.len() == 4 || b"qrbn".contains(&b[4]))
}

pub fn parse_info(line: &str) -> Option<Info> {
    if !line.starts_with("info ") { return None; }
    let t: Vec<&str> = line.split_whitespace().collect();
    let mut info = Info::default();
    let mut i = 1;
    let num = |s: Option<&&str>| s.and_then(|x| x.parse::<f64>().ok());
    while i < t.len() {
        match t[i] {
            "depth" => { i += 1; info.depth = num(t.get(i)).map(|x| x as u32); }
            "seldepth" => { i += 1; info.seldepth = num(t.get(i)).map(|x| x as u32); }
            "multipv" => { i += 1; info.multipv = num(t.get(i)).map(|x| (x as u32).min(MAX_LINES)); }
            "nodes" => { i += 1; info.nodes = num(t.get(i)).map(|x| x as u64); }
            "nps" => { i += 1; info.nps = num(t.get(i)).map(|x| x as u64); }
            "time" => { i += 1; info.time = num(t.get(i)).map(|x| x as u64); }
            "hashfull" => { i += 1; info.hashfull = num(t.get(i)).map(|x| x as u32); }
            "tbhits" => { i += 1; info.tbhits = num(t.get(i)).map(|x| x as u64); }
            "score" => {
                let kind = t.get(i + 1).copied().unwrap_or("");
                let v = num(t.get(i + 2)).map(|x| x as i32);
                i += 2;
                // limits, so that a broken engine cannot make later sums overflow
                if kind == "cp" { info.cp = v.map(|x| x.clamp(-100_000, 100_000)); } else if kind == "mate" { info.mate = v.map(|x| x.clamp(-1000, 1000)); }
                if let Some(&b) = t.get(i + 1) { if b == "lowerbound" || b == "upperbound" { info.bound = Some(b.to_string()); i += 1; } }
            }
            "wdl" => {
                let g = |k: usize| num(t.get(i + k)).map(|x| x as u32).unwrap_or(0);
                info.wdl = Some([g(1), g(2), g(3)]);
                i += 3;
            }
            "pv" => { info.pv = t[i + 1..].iter().filter(|m| is_uci_move(m)).map(|m| m.to_string()).collect(); i = t.len(); }
            "string" => { info.string = Some(t[i + 1..].join(" ")); i = t.len(); }
            "currmove" | "currmovenumber" => { i += 1; }
            _ => {}
        }
        i += 1;
    }
    Some(info)
}

#[derive(Clone, Debug)]
pub struct UciOption { pub name: String, pub kind: String, pub default: Option<String>, pub min: Option<i64>, pub max: Option<i64>, pub vars: Vec<String> }

pub fn parse_option(line: &str) -> Option<UciOption> {
    let rest = line.strip_prefix("option name ")?;
    let ti = rest.find(" type ")?;
    let name = rest[..ti].to_string();
    let after = &rest[ti + 6..];
    let kind: String = after.chars().take_while(|c| c.is_alphanumeric() || *c == '_').collect();
    let rest = &after[kind.len()..];
    let mut o = UciOption { name, kind, default: None, min: None, max: None, vars: vec![] };
    let keys = [" default ", " min ", " max ", " var "];
    let mut pos: Vec<(usize, &str)> = vec![];
    for k in keys { let mut s = 0; while let Some(p) = rest[s..].find(k) { pos.push((s + p, k)); s += p + k.len(); } }
    pos.sort();
    for (n, (p, k)) in pos.iter().enumerate() {
        let start = p + k.len();
        let end = pos.get(n + 1).map(|x| x.0).unwrap_or(rest.len());
        let v = rest[start.min(end)..end].to_string();
        match *k { " default " => o.default = Some(v), " min " => o.min = v.trim().parse().ok(), " max " => o.max = v.trim().parse().ok(), _ => o.vars.push(v) }
    }
    Some(o)
}

/// Converts a score to White's point of view
pub fn white_pov(info: &Info, white_to_move: bool) -> Info {
    let mut o = info.clone();
    if !white_to_move {
        o.cp = info.cp.map(|x| -x);
        o.mate = info.mate.map(|x| -x);
        o.wdl = info.wdl.map(|w| [w[2], w[1], w[0]]);
    }
    o
}

/// From here on, a score that is not a mate is a result from the endgame tables (rsengine: 31000 minus the distance)
pub const TB_SCORE: i32 = 30744;

pub fn format_score(cp: Option<i32>, mate: Option<i32>) -> String {
    if let Some(m) = mate { return if m > 0 { format!("#{m}") } else { format!("#-{}", -m) }; }
    let Some(c) = cp else { return String::new() };
    if c.abs() >= TB_SCORE { return if c > 0 { "+TB".into() } else { "−TB".into() }; }
    let v = c as f64 / 100.0;
    format!("{}{:.2}", if v > 0.0 { "+" } else if v < 0.0 { "−" } else { "" }, v.abs())
}

/// The score as the language of the app writes it, for the screen. Comments in the game keep format_score.
pub fn shown_score(cp: Option<i32>, mate: Option<i32>) -> String { crate::i18n::decimal(&format_score(cp, mate)) }

/// The engine's lines as text, one per row: "+0.31  12... Nf6 13. O-O Be7  (depth 22)"
pub fn lines_text(pos: &crate::chess::position::Position, lines: &[Info]) -> String {
    let start_ply = (pos.fullmove as usize - 1) * 2 + if pos.turn == crate::chess::position::Color::B { 1 } else { 0 };
    let mut out = String::new();
    for l in lines {
        let mut row = format_score(l.cp, l.mate).replace('−', "-");
        let mut p = *pos;
        for (i, u) in l.pv.iter().enumerate() {
            let Some(m) = p.move_from_uci(u) else { break };
            let ply = start_ply + i;
            row += if i == 0 { "  " } else { " " };
            if ply % 2 == 0 { row += &format!("{}. ", ply / 2 + 1); } else if i == 0 { row += &format!("{}... ", ply / 2 + 1); }
            row += &p.to_san(&m);
            p = p.apply(&m);
        }
        if let Some(d) = l.depth { row += &format!("  ({})", crate::i18n::tv("depth {n}", &[("n", &d.to_string())])); }
        out += &row;
        out.push('\n');
    }
    out
}

/// Win probability (0..1), used for the evaluation bar and for judging moves
pub fn win_chance(cp: Option<i32>, mate: Option<i32>) -> f64 {
    if let Some(m) = mate { return if m > 0 { 1.0 } else { 0.0 }; }
    match cp { Some(c) => 1.0 / (1.0 + (-0.00368208 * c as f64).exp()), None => 0.5 }
}

/// How hard the best move is to find, judged from the engine's lines: Some(0) = only one move keeps the result,
/// Some(n) = n moves are within a small margin of the best one. It needs two lines or more at a fair depth, otherwise
/// None. `lines` are from White's point of view.
pub fn move_difficulty(lines: &[Info], white_to_move: bool) -> Option<usize> {
    const MIN_DEPTH: u32 = 12;
    const ONLY_GAP: f64 = 0.20;
    const CLOSE: f64 = 0.03;
    let v: Vec<f64> = lines.iter().filter(|l| l.cp.is_some() || l.mate.is_some()).map(|l| {
        let w = win_chance(l.cp, l.mate);
        if white_to_move { w } else { 1.0 - w }
    }).collect();
    if v.len() < 2 || lines.first().and_then(|l| l.depth).unwrap_or(0) < MIN_DEPTH { return None; }
    let best = v[0];
    // in a lost position every move loses, so "only move" would say nothing useful
    if best < 0.1 { return None; }
    if best - v[1] >= ONLY_GAP { return Some(0); }
    let close = v.iter().take_while(|&&x| best - x <= CLOSE).count();
    if close >= 2 { Some(close) } else { None }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum State { Off, Starting, Idle, Searching, Stopping }

#[derive(Clone, Debug)]
pub enum Go { Infinite, Limits(Vec<(&'static str, u64)>), Deep { movetime: u64, lines: u32 }, Practical { movetime: u64, elo: u32 } }

/// Not every engine takes a null move ("0000") in the move list. The line is played up to the last null move here,
/// and the engine gets the position after it with the moves that follow. Without a null move nothing changes.
pub fn after_last_null(fen: &str, moves: &[String]) -> (String, Vec<String>) {
    let Some(last) = moves.iter().rposition(|m| m == crate::chess::game::NULL_UCI) else { return (fen.to_string(), moves.to_vec()) };
    let c960 = fen.split(' ').nth(2).is_some_and(|c| c.chars().any(|x| ('A'..='H').contains(&x) || ('a'..='h').contains(&x)));
    let Ok(mut pos) = crate::chess::position::Position::from_fen(fen, c960) else { return (fen.to_string(), moves.to_vec()) };
    for m in &moves[..=last] {
        let next = if m == crate::chess::game::NULL_UCI { pos.after_null() } else { pos.move_from_uci(m).map(|mv| pos.apply(&mv)) };
        match next { Some(p) => pos = p, None => return (fen.to_string(), moves.to_vec()) }
    }
    (pos.to_fen(), moves[last + 1..].to_vec())
}

#[derive(Clone, Debug)]
pub struct Job { pub tag: u64, pub fen: String, pub moves: Vec<String>, pub go: Go, pub multipv: Option<u32>, pub searchmoves: Vec<String> }

/// What happened, for the app to react to
#[derive(Clone, Debug)]
pub enum Event {
    Ready,
    Info { tag: u64, lines: Vec<Option<Info>> },
    #[allow(dead_code)] // ponder is read for completeness; rsBase never ponders
    Best { tag: u64, best: String, ponder: Option<String>, lines: Vec<Option<Info>> },
    Cancelled { tag: u64 },
    Str(String),
    /// `id`: the number that `command` gave for the question. The one who asked may be gone, and then it is for nobody.
    Answer { id: u64, prefix: String, text: Option<String> },
    /// The engine was ended or restarted before these searches had ended and before it had answered every question.
    /// Whoever waits has to ask again.
    Unanswered { tags: Vec<u64> },
    /// These searches were stopped for new threads or hash and have no result. Whoever waits has to start them again.
    Again { tags: Vec<u64> },
    Error(String),
    Closed(Option<String>),
}

pub struct Engine {
    proc: Option<Proc>,
    pub name: String,
    pub path: String,
    pub options: HashMap<String, UciOption>,
    pub state: State,
    pending: Option<Job>,
    current: Option<(u64, Vec<Option<Info>>)>,
    pub multipv: Option<u32>,
    c960: bool,
    start_step: u8,             // 0 = waiting for uciok, 1 = waiting for readyok
    start_opts: Vec<(String, String)>,
    deadline: Option<Instant>,
    waiting_answer: Vec<(u64, String, Instant)>,
    asked: u64,
    /// an engine was ended while it had searches to end or questions to answer: the next poll says so
    left: Option<Vec<u64>>,
    /// when the running search must have ended at the latest, for one with a fixed time or one that was stopped
    overdue: Option<Instant>,
    pub no_commentary: bool,
    pub log: Vec<String>,
    /// names of the options in the order in which the engine sent them
    pub option_order: Vec<String>,
}

impl Default for Engine { fn default() -> Self { Engine::new() } }

impl Engine {
    pub fn new() -> Engine {
        Engine { asked: 0, left: None, proc: None, name: String::new(), path: String::new(), options: HashMap::new(), state: State::Off, pending: None, current: None, multipv: None, c960: false, start_step: 0, start_opts: vec![], deadline: None, waiting_answer: vec![], overdue: None, no_commentary: false, log: vec![], option_order: vec![] }
    }
    pub fn running(&self) -> bool { self.proc.is_some() }
    pub fn has(&self, opt: &str) -> bool { self.options.contains_key(opt) }

    /// Starts the engine. After uciok those of `opts` (name, value) that the engine knows are sent, followed by
    /// isready.
    pub fn start(&mut self, path: &str, opts: Vec<(String, String)>, wake: impl Fn() + Send + 'static) -> Result<(), String> {
        self.quit();
        self.options.clear();
        self.option_order.clear();
        self.name.clear();
        self.no_commentary = false;
        self.c960 = false;
        self.multipv = None;
        let mut p = Proc::start(path, wake)?;
        if p.send("uci").is_err() { p.kill(); return Err("The engine closed".into()); }
        self.proc = Some(p);
        self.path = path.to_string();
        self.state = State::Starting;
        self.start_step = 0;
        self.start_opts = opts;
        self.deadline = Some(Instant::now() + Duration::from_secs(10));
        Ok(())
    }

    pub fn quit(&mut self) {
        let tags = [self.current.take().map(|c| c.0), self.pending.take().map(|p| p.tag)];
        if tags != [None, None] || !self.waiting_answer.is_empty() { self.left.get_or_insert_default().extend(tags.into_iter().flatten()); }
        self.waiting_answer.clear();
        self.overdue = None;
        if let Some(p) = self.proc.take() { std::thread::spawn(move || p.kill()); }
        self.state = State::Off;
    }

    pub fn send(&mut self, line: &str) {
        if line.chars().any(char::is_control) { return; }
        self.log.push(format!("> {line}"));
        if self.log.len() > 400 { self.log.drain(0..100); }
        // It reads no more. Its output ends with the process, and then `poll` gives up its searches.
        if let Some(p) = &mut self.proc { if p.send(line).is_err() { let _ = p.child.kill(); } }
    }

    pub fn set_option(&mut self, name: &str, value: &str) {
        if (name.to_string() + value).contains(['\r', '\n']) { return; }
        self.send(&format!("setoption name {name} value {value}"));
    }

    /// Starts a search. A running search is stopped first, and its result is dropped.
    pub fn search(&mut self, job: Job, out: &mut Vec<Event>) {
        match self.state {
            State::Searching | State::Stopping => {
                if let Some(p) = self.pending.take() { out.push(Event::Cancelled { tag: p.tag }); }
                self.pending = Some(job);
                if self.state == State::Searching { self.send_stop(); }
            }
            State::Idle => self.begin(job),
            _ => out.push(Event::Cancelled { tag: job.tag }),
        }
    }

    fn begin(&mut self, job: Job) {
        if self.proc.is_none() { return; }
        if let Some(m) = job.multipv { if Some(m) != self.multipv && self.has("MultiPV") { self.send(&format!("setoption name MultiPV value {m}")); self.multipv = Some(m); } }
        let castle = job.fen.split(' ').nth(2).unwrap_or("");
        let want960 = castle.chars().any(|c| ('A'..='H').contains(&c) || ('a'..='h').contains(&c));
        if want960 != self.c960 && self.has("UCI_Chess960") { self.send(&format!("setoption name UCI_Chess960 value {want960}")); self.c960 = want960; }
        let (fen, rest) = after_last_null(&job.fen, &job.moves);
        let moves = if rest.is_empty() { String::new() } else { format!(" moves {}", rest.join(" ")) };
        self.send(&format!("position fen {fen}{moves}"));
        let mut go = match &job.go {
            Go::Infinite => "go infinite".to_string(),
            Go::Deep { movetime, lines } => format!("go deep {} lines {}", if *movetime > 0 { format!("movetime {movetime}") } else { "infinite".into() }, (*lines).clamp(1, 5)),
            Go::Practical { movetime, elo } => format!("go practical elo {elo} movetime {movetime}"),
            Go::Limits(l) => { let mut s = "go".to_string(); for (k, v) in l { s += &format!(" {k} {v}"); } s }
        };
        let sm: Vec<&String> = job.searchmoves.iter().filter(|u| is_uci_move(u)).collect();
        if !sm.is_empty() { go += &format!(" searchmoves {}", sm.iter().map(|s| s.as_str()).collect::<Vec<_>>().join(" ")); }
        self.current = Some((job.tag, vec![]));
        self.state = State::Searching;
        self.overdue = match &job.go {
            Go::Limits(l) => l.iter().find(|x| x.0 == "movetime").map(|x| Instant::now() + Duration::from_millis(x.1) + ANSWER_TIME),
            _ => None,
        };
        self.send(&go);
    }

    pub fn stop(&mut self, out: &mut Vec<Event>) {
        if let Some(p) = self.pending.take() { out.push(Event::Cancelled { tag: p.tag }); }
        if self.state == State::Searching { self.send_stop(); }
    }

    /// Sets an option that a running search cannot take over. The search is stopped, and its half result does not count.
    pub fn set_between(&mut self, name: &str, value: &str, out: &mut Vec<Event>) {
        let tags: Vec<u64> = [self.current.take().map(|c| c.0), self.pending.take().map(|p| p.tag)].into_iter().flatten().collect();
        if !tags.is_empty() { out.push(Event::Again { tags }); }
        self.stop(&mut vec![]);
        self.set_option(name, value);
    }

    fn send_stop(&mut self) {
        self.state = State::Stopping;
        self.overdue = Some(Instant::now() + ANSWER_TIME);
        self.send("stop");
    }

    /// Sends a command of rsengine that gives one line of text, such as explain or describe. The answer starts with
    /// `prefix`; after a timeout it is None. Returns the number that the answer will carry, 0 when nothing was sent.
    pub fn command(&mut self, line: &str, prefix: &str, ms: u64) -> u64 {
        if self.proc.is_none() || self.no_commentary { return 0; }
        self.asked += 1;
        self.waiting_answer.push((self.asked, prefix.to_string(), Instant::now() + Duration::from_millis(ms)));
        self.send(line);
        self.asked
    }

    /// Handles everything the engine has sent since the last frame.
    pub fn poll(&mut self) -> Vec<Event> {
        let mut out = vec![];
        if let Some(tags) = self.left.take() { out.push(Event::Unanswered { tags }); }
        let mut lines = vec![];
        let mut exited = false;
        if let Some(p) = &self.proc {
            while let Some(ev) = p.try_recv() {
                match ev { ProcEvent::Line(l) => lines.push(l), ProcEvent::Exit(_) => { exited = true; break; } }
            }
        }
        for l in lines { self.on_line(&l, &mut out); }
        if exited && self.proc.is_some() {
            let starting = self.state == State::Starting;
            self.lost(&mut out);
            // an engine that ends before it was ready has not started
            out.push(if starting { Event::Error("The engine closed".into()) } else { Event::Closed(Some(crate::i18n::t("The engine closed"))) });
        }
        if self.overdue.is_some_and(|d| Instant::now() > d) {
            if self.state == State::Searching { self.send_stop(); }
            else {
                self.lost(&mut out);
                out.push(Event::Closed(Some(crate::i18n::t("The engine did not answer any more and was closed"))));
            }
        }
        if self.state == State::Starting {
            if let Some(d) = self.deadline { if Instant::now() > d {
                let msg = if self.start_step == 0 { "The engine did not answer UCI" } else { "The engine did not become ready" };
                self.quit();
                out.push(Event::Error(msg.into()));
            } }
        }
        let now = Instant::now();
        let mut timed_out = vec![];
        self.waiting_answer.retain(|(id, p, d)| if *d < now { timed_out.push((*id, p.clone())); false } else { true });
        for (id, p) in timed_out {
            // If no comment arrives in time, the engine does not have these commands. The complexity and verdict
            // commands do not exist in older versions of rsengine, so a timeout there leaves the comments switched
            // on.
            if p != SOFT_PREFIX && p != crate::commentary::VERDICT_PREFIX && p != crate::commentary::WALK_PREFIX { self.no_commentary = self.proc.is_some(); }
            out.push(Event::Answer { id, prefix: p, text: None });
        }
        out
    }

    /// The process has ended or is given up: ends it and reports its searches as cancelled.
    fn lost(&mut self, out: &mut Vec<Event>) {
        let tags = [self.current.take().map(|c| c.0), self.pending.take().map(|p| p.tag)];
        out.extend(tags.into_iter().flatten().map(|tag| Event::Cancelled { tag }));
        self.quit();
    }

    fn on_line(&mut self, raw: &str, out: &mut Vec<Event>) {
        let line = raw.trim();
        if line.is_empty() { return; }
        self.log.push(line.to_string());
        if self.log.len() > 400 { self.log.drain(0..100); }
        // an older rsengine without the "complexity", "verdict" or "walk" command says so at once
        let soft = if line == "info string Unknown command: complexity" { Some(SOFT_PREFIX) }
                   else if line == "info string Unknown command: verdict" { Some(crate::commentary::VERDICT_PREFIX) }
                   else if line == "info string Unknown command: walk" { Some(crate::commentary::WALK_PREFIX) } else { None };
        if let Some(sp) = soft {
            if let Some(i) = self.waiting_answer.iter().position(|(_, p, _)| p == sp) {
                let (id, p, _) = self.waiting_answer.remove(i);
                out.push(Event::Answer { id, prefix: p, text: None });
                return;
            }
        }
        if let Some(i) = self.waiting_answer.iter().position(|(_, p, _)| answer_text(line, p).is_some()) {
            let (id, p, _) = self.waiting_answer.remove(i);
            let text = answer_text(line, &p).unwrap_or_default().to_string();
            out.push(Event::Answer { id, text: Some(text), prefix: p });
            return;
        }
        if self.state == State::Starting {
            if self.start_step == 0 && line == "uciok" {
                let opts = std::mem::take(&mut self.start_opts);
                for (k, v) in opts { if self.has(&k) { self.set_option(&k, &v); } }
                self.send("isready");
                self.start_step = 1;
                self.deadline = Some(Instant::now() + READY_TIME);
            } else if self.start_step == 1 && line == "readyok" {
                self.state = State::Idle;
                self.deadline = None;
                out.push(Event::Ready);
            }
        }
        if let Some(n) = line.strip_prefix("id name ") { self.name = n.to_string(); }
        else if line.starts_with("option ") { if let Some(o) = parse_option(line) { if !self.options.contains_key(&o.name) { self.option_order.push(o.name.clone()); } self.options.insert(o.name.clone(), o); } }
        else if line.starts_with("info ") {
            let Some(info) = parse_info(line) else { return };
            if let Some(s) = info.string { out.push(Event::Str(s)); return; }
            if self.state != State::Searching || info.pv.is_empty() || info.bound.is_some() { return; }
            let Some((tag, lines)) = &mut self.current else { return };
            let k = (info.multipv.unwrap_or(1).max(1) - 1) as usize;
            if lines.len() <= k { lines.resize(k + 1, None); }
            lines[k] = Some(info);
            out.push(Event::Info { tag: *tag, lines: lines.clone() });
        } else if line.starts_with("bestmove") {
            let parts: Vec<&str> = line.split_whitespace().collect();
            let done = self.current.take();
            self.overdue = None;
            self.state = State::Idle;
            if let Some((tag, lines)) = done {
                out.push(Event::Best { tag, best: parts.get(1).unwrap_or(&"").to_string(), ponder: parts.get(3).map(|s| s.to_string()), lines });
            }
            if let Some(p) = self.pending.take() { self.begin(p); }
        }
    }
}

impl Drop for Engine { fn drop(&mut self) { if let Some(p) = self.proc.take() { p.kill(); } } }

/// The text of an answer that starts with `prefix` ("description "), or None when the line is not that answer. The
/// line has been trimmed before. An empty answer, sent when there is nothing to say about a position, therefore
/// arrives as the bare word and still counts as an answer.
fn answer_text<'a>(line: &'a str, prefix: &str) -> Option<&'a str> {
    if let Some(rest) = line.strip_prefix(prefix) { return Some(rest.trim()); }
    (line == prefix.trim_end()).then_some("")
}

#[cfg(test)]
mod tests {
    /// Windows shows the four numbers as the file version, apart from the text.
    #[test]
    fn the_engine_has_the_version_of_the_app() {
        let h = include_str!("../../../engine/src/version.h");
        let of = |name: &str| h.lines().find_map(|l| l.strip_prefix("#define ")?.strip_prefix(name)?.strip_prefix(' ')).unwrap().trim();
        let version = env!("CARGO_PKG_VERSION");
        assert_eq!(of("RS_VERSION"), format!("\"{version}\""));
        assert_eq!(of("RS_VERSION_NUMBERS"), format!("{},0", version.replace('.', ",")));
    }

    #[test]
    fn lines_as_text() {
        let line = |cp, mate, pv: &str| Info { cp, mate, depth: Some(9), pv: pv.split(' ').map(String::from).collect(), ..Default::default() };
        let pos = crate::chess::position::Position::start();
        assert_eq!(lines_text(&pos, &[line(Some(31), None, "e2e4 e7e5 g1f3"), line(Some(-20), None, "f2f3 e7e5 g2g4 d8h4")]),
            "+0.31  1. e4 e5 2. Nf3  (depth 9)\n-0.20  1. f3 e5 2. g4 Qh4#  (depth 9)\n");
        let black = pos.apply(&pos.move_from_uci("e2e4").unwrap());
        assert_eq!(lines_text(&black, &[line(None, Some(-3), "c7c5 g1f3 b8c6")]), "#-3  1... c5 2. Nf3 Nc6  (depth 9)\n");
    }

    #[test]
    fn move_difficulty_from_lines() {
        let l = |cp: i32, depth: u32| Info { cp: Some(cp), depth: Some(depth), ..Default::default() };
        assert_eq!(move_difficulty(&[l(150, 20), l(-200, 20)], true), Some(0));
        assert_eq!(move_difficulty(&[l(-150, 20), l(200, 20)], false), Some(0));
        assert_eq!(move_difficulty(&[l(30, 20), l(25, 20), l(20, 20), l(-80, 20)], true), Some(3));
        assert_eq!(move_difficulty(&[l(30, 20), l(-10, 20)], true), None);
        assert_eq!(move_difficulty(&[l(150, 8), l(-200, 8)], true), None);
        assert_eq!(move_difficulty(&[l(-900, 20), l(-2000, 20)], true), None);
        assert_eq!(move_difficulty(&[l(150, 20)], true), None);
    }

    use super::*;
    #[test]
    fn output_out_of_range() {
        let i = parse_info("info depth 5 multipv 4000000000 score cp -2147483648 pv e2e4").unwrap();
        assert_eq!((i.multipv, white_pov(&i, false).cp), (Some(MAX_LINES), Some(100_000)));
        assert_eq!(white_pov(&parse_info("info depth 5 score mate -2147483648 pv e2e4").unwrap(), false).mate, Some(1000));
    }

    /// A shell script as an engine: it answers uci and isready, and then does what `rest` says for every other line.
    #[cfg(unix)]
    fn script(name: &str, rest: &str) -> PathBuf {
        use std::os::unix::fs::PermissionsExt;
        let p = std::env::temp_dir().join(format!("rsbase-engine-{name}-{}", std::process::id()));
        std::fs::write(&p, format!("#!/bin/sh\nwhile read -r l; do case \"$l\" in uci) echo uciok;; isready) echo readyok;; quit) exit;; {rest} esac; done\n")).unwrap();
        std::fs::set_permissions(&p, std::fs::Permissions::from_mode(0o755)).unwrap();
        p
    }

    /// Polls until `end` is true for an event, at most 30 seconds
    #[cfg(unix)]
    fn until(e: &mut Engine, end: impl Fn(&Event) -> bool) -> Vec<Event> {
        let mut all = vec![];
        let t = Instant::now();
        while t.elapsed() < Duration::from_secs(30) {
            let evs = e.poll();
            let done = evs.iter().any(&end);
            all.extend(evs);
            if done { return all; }
            std::thread::sleep(Duration::from_millis(20));
        }
        panic!("no such event: {all:?}");
    }

    #[test]
    #[cfg(unix)]
    fn a_game_of_a_thousand_moves_reaches_the_engine() {
        let p = script("long", "position*) echo \"info string ${#l}\";;");
        let mut e = Engine::new();
        e.start(p.to_str().unwrap(), vec![], || ()).unwrap();
        until(&mut e, |x| matches!(x, Event::Ready));
        let moves: Vec<String> = ["g1f3", "g8f6", "f3g1", "f6g8"].iter().cycle().take(2000).map(|m| m.to_string()).collect();
        e.search(Job { tag: 1, fen: crate::chess::position::START_FEN.into(), moves, go: Go::Infinite, multipv: None, searchmoves: vec![] }, &mut vec![]);
        until(&mut e, |x| matches!(x, Event::Str(s) if s.parse::<usize>().is_ok_and(|n| n > 10_000)));
        assert!(e.running());
        let _ = std::fs::remove_file(p);
    }

    #[test]
    #[cfg(unix)]
    fn engines_that_crash_or_hang() {
        let job = |tag| Job { tag, fen: crate::chess::position::START_FEN.into(), moves: vec![], go: Go::Infinite, multipv: None, searchmoves: vec![] };
        // the engine ends in the middle of a search
        let p = script("crash", "go*) exit 3;;");
        let mut e = Engine::new();
        e.start(p.to_str().unwrap(), vec![], || ()).unwrap();
        until(&mut e, |x| matches!(x, Event::Ready));
        let mut ev = vec![];
        e.search(job(7), &mut ev);
        let evs = until(&mut e, |x| matches!(x, Event::Closed(_)));
        assert!(evs.iter().any(|x| matches!(x, Event::Cancelled { tag: 7 })) && !e.running());
        let _ = std::fs::remove_file(p);
        // the engine does not answer "stop": both searches are given up and the process is closed
        let p = script("hang", "go*) ;;");
        e.start(p.to_str().unwrap(), vec![], || ()).unwrap();
        until(&mut e, |x| matches!(x, Event::Ready));
        e.search(job(8), &mut ev);
        e.search(job(9), &mut ev);
        assert!(ev.is_empty() && e.state == State::Stopping);
        let evs = until(&mut e, |x| matches!(x, Event::Closed(_)));
        for t in [8, 9] { assert!(evs.iter().any(|x| matches!(x, Event::Cancelled { tag } if *tag == t))); }
        assert!(!e.running() && e.state == State::Off);
        let _ = std::fs::remove_file(p);
        // the engine answers "stop" and ends, and the next search is waiting already
        let p = script("stop", "go*) ;; stop) echo bestmove e2e4; exit;;");
        e.start(p.to_str().unwrap(), vec![], || ()).unwrap();
        until(&mut e, |x| matches!(x, Event::Ready));
        e.search(job(10), &mut ev);
        e.search(job(11), &mut ev);
        std::thread::sleep(Duration::from_millis(500));
        let evs = until(&mut e, |x| matches!(x, Event::Closed(_)));
        assert!(evs.iter().any(|x| matches!(x, Event::Cancelled { tag: 11 })) && e.state == State::Off);
        let _ = std::fs::remove_file(p);
        // the engine ends before it is ready
        let p = script("end", "");
        std::fs::write(&p, "#!/bin/sh\nexit 1\n").unwrap();
        if e.start(p.to_str().unwrap(), vec![], || ()).is_ok() { until(&mut e, |x| matches!(x, Event::Error(_))); }
        let _ = std::fs::remove_file(p);
    }

    #[test]
    fn info_and_options() {
        let i = parse_info("info depth 12 seldepth 18 multipv 2 score cp -35 wdl 100 800 100 nodes 12345 nps 1000000 pv e2e4 e7e5 g1f3").unwrap();
        assert_eq!(i.depth, Some(12));
        assert_eq!(i.multipv, Some(2));
        assert_eq!(i.cp, Some(-35));
        assert_eq!(i.wdl, Some([100, 800, 100]));
        assert_eq!(i.pv, vec!["e2e4", "e7e5", "g1f3"]);
        let o = parse_option("option name Hash type spin default 16 min 1 max 33554432").unwrap();
        assert_eq!((o.name.as_str(), o.kind.as_str(), o.default.as_deref(), o.min, o.max), ("Hash", "spin", Some("16"), Some(1), Some(33554432)));
        let o = parse_option("option name EvalMode type combo default Hybrid var NNUE var Classic var Hybrid").unwrap();
        assert_eq!(o.vars, vec!["NNUE", "Classic", "Hybrid"]);
        assert_eq!(format_score(Some(35), None), "+0.35");
        assert_eq!(format_score(Some(-120), None), "−1.20");
        assert_eq!(format_score(None, Some(-3)), "#-3");
        assert_eq!(format_score(Some(30947), None) + &format_score(Some(-30996), None), "+TB−TB");
    }

    #[test]
    fn empty_commentary_answer_is_an_answer() {
        assert_eq!(super::answer_text("description", "description "), Some(""));
        assert_eq!(super::answer_text("explanation", "explanation "), Some(""));
        assert_eq!(super::answer_text("description The c7 pawn is backward.\tstructure:c7", "description "), Some("The c7 pawn is backward.\tstructure:c7"));
        assert_eq!(super::answer_text("descriptions", "description "), None);
        assert_eq!(super::answer_text("info depth 3", "description "), None);
    }
}

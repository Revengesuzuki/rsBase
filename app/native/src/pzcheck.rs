// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Checks puzzles made from the user's own mistakes that older versions saved without a win chance.
//!
//! The filter for such puzzles (`trainlogic::worth_a_puzzle`) needs the mover's win chance before the mistake.
//! Without it, puzzles from equal positions stay in the list although nothing can be won there. This module runs its
//! own engine process on a background thread, with one thread and a 16 MB hash, gives each of these positions a fixed
//! number of nodes and sends back the win chance. The app then keeps or removes the puzzle.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{channel, Receiver};
use std::sync::Arc;
use std::time::{Duration, Instant};

use crate::engine::{self, Proc, ProcEvent};

/// Enough for a stable score in a middlegame, and a fraction of a second on any computer that meets the minimum
/// requirements
pub const NODES: u64 = 150_000;
const PER_POSITION: Duration = Duration::from_secs(20);

pub enum Msg {
    /// (puzzle id, win chance of the side to move)
    Done(String, f64),
    /// the engine could not be started or stopped answering; the remaining puzzles are checked after the next start
    Failed,
    Finished,
}

pub struct PzCheck { pub rx: Receiver<Msg>, stop: Arc<AtomicBool> }

impl PzCheck {
    pub fn start(engine_path: String, todo: Vec<(String, String)>, wake: impl Fn() + Send + Clone + 'static) -> PzCheck {
        let (tx, rx) = channel();
        let stop = Arc::new(AtomicBool::new(false));
        let flag = stop.clone();
        let w = wake.clone();
        let _ = std::thread::Builder::new().name("puzzle-check".into()).spawn(move || {
            let msg = match run(&engine_path, &todo, &flag, |id, win| { let _ = tx.send(Msg::Done(id, win)); w(); }) { Ok(()) => Msg::Finished, Err(()) => Msg::Failed };
            let _ = tx.send(msg);
            wake();
        });
        PzCheck { rx, stop }
    }
}

impl Drop for PzCheck {
    fn drop(&mut self) { self.stop.store(true, Ordering::Relaxed); }
}

/// Waits for a line that starts with `prefix`. The info lines before it go to `seen`.
fn wait_for(p: &Proc, prefix: &str, stop: &AtomicBool, limit: Duration, mut seen: impl FnMut(&str)) -> Option<String> {
    let t = Instant::now();
    while t.elapsed() < limit {
        if stop.load(Ordering::Relaxed) { return None; }
        match p.try_recv() {
            Some(ProcEvent::Line(l)) => { if l.starts_with(prefix) { return Some(l); } seen(&l); }
            Some(ProcEvent::Exit(_)) => return None,
            None => std::thread::sleep(Duration::from_millis(5)),
        }
    }
    None
}

fn run(path: &str, todo: &[(String, String)], stop: &AtomicBool, mut done: impl FnMut(String, f64)) -> Result<(), ()> {
    let mut p = Proc::start(path, || {}).map_err(|_| ())?;
    let res = (|| {
        p.send("uci").map_err(|_| ())?;
        wait_for(&p, "uciok", stop, Duration::from_secs(10), |_| {}).ok_or(())?;
        for o in ["setoption name Threads value 1", "setoption name Hash value 16", "setoption name MultiPV value 1", "isready"] { p.send(o).map_err(|_| ())?; }
        wait_for(&p, "readyok", stop, Duration::from_secs(30), |_| {}).ok_or(())?;
        for (id, fen) in todo {
            if stop.load(Ordering::Relaxed) { return Err(()); }
            p.send(&format!("position fen {fen}")).map_err(|_| ())?;
            p.send(&format!("go nodes {NODES}")).map_err(|_| ())?;
            let mut score: Option<(Option<i32>, Option<i32>)> = None;
            wait_for(&p, "bestmove", stop, PER_POSITION, |l| {
                if let Some(i) = engine::parse_info(l) { if i.cp.is_some() || i.mate.is_some() { if i.multipv.unwrap_or(1) == 1 && i.bound.is_none() { score = Some((i.cp, i.mate)); } } }
            }).ok_or(())?;
            if let Some((cp, mate)) = score { done(id.clone(), engine::win_chance(cp, mate)); }
        }
        Ok(())
    })();
    p.kill();
    res
}

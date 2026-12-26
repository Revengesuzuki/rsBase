// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The modes of the analysis board: analysis, a game against the engine, a match or tournament between engines,
//! training (puzzles, puzzle set, endgames, repertoire practice), replay training, and training questions. A mode
//! replaces the engine panel with a panel of its own, shows the names of the players next to the board and decides
//! which moves the board accepts. Also here: engine processes that belong to a mode (`Eng`), searches that wait for
//! the main engine (`mq_*`), a small dialog for messages, and the player rows.

use std::collections::HashMap;
use std::time::{Duration, Instant};

use egui::{Color32, Context, Pos2, Rect, Vec2};

use super::form::{self, BtnKind};
use super::{RsApp, View};
use crate::board::AutoShape;
use crate::chess::game::Game;
use crate::chess::position::{Color as Side, Move};
use crate::engine::{self, Engine, Event, Go, Info, Job};
use crate::gfx;
use crate::i18n::t;
use crate::theme;
use crate::widgets::Kit;

/// The mode of the analysis board
#[derive(Default)]
pub enum Mode {
    #[default]
    Analysis,
    Play(Box<super::play::PlayState>),
    Match(Box<super::matches::MatchState>),
    Train(Box<super::training::TrainState>),
    Replay(Box<super::replay::ReplayState>),
    Quiz(Box<super::quiz::QuizState>),
}

impl Mode {
    pub fn is_analysis(&self) -> bool { matches!(self, Mode::Analysis) }
}

/// The board as it was before a mode started. Training restores it at the end.
pub struct Saved { pub game: Game, pub db_cur: Option<(usize, u32)>, pub flipped: bool }

/// A search by the main engine for a mode (coach, checks in training, comparison in replay training)
struct Mq { job: Option<Job>, /** the search that was sent */ sent: Option<Job>, done: Option<Option<Vec<Option<Info>>>> }

/// A dialog with a message: title, paragraphs (text, muted), buttons (label, key of the action; the last one is the
/// main button)
#[derive(Clone)]
pub struct Msg { pub key: &'static str, pub title: String, pub paras: Vec<(String, bool)>, pub buttons: Vec<(String, String)>, pub width: f32, pub close_act: String }

#[derive(Default)]
pub struct ModeState {
    pub mode: Mode,
    mq: HashMap<u64, Mq>,
    /// arrows and marks that the mode adds (a hint, the square of the solution)
    pub shapes: Vec<AutoShape>,
    /// the open drop-down of the panel (id, its rectangle)
    pub open_sel: Option<(&'static str, Rect)>,
    /// how far the panel is scrolled
    pub scroll: f32,
    pub saved: Option<Saved>,
    pub msg: Option<Msg>,
    pub play_ask: Option<super::play::PlayAsk>,
    pub match_ask: Option<super::matches::MatchAsk>,
    pub tour_ask: Option<super::matches::TourAsk>,
    pub replay_ask: Option<super::replay::ReplayAsk>,
    pub quiz_edit: Option<super::quiz::QuizEdit>,
    pub playout_ask: Option<super::playout::PlayoutAsk>,
    pub playout: Option<super::playout::PlayoutRun>,
    pub table: Option<super::matches::TourTable>,
    pub tr: super::training::TrainGlobal,
    /// the action that follows after "Resign and go on"
    pub after_leave: Option<String>,
    /// the user has agreed to close the window during a game against the engine
    pub play_quit: bool,
    /// the games of the last match, or of a position that was played out, for "Open games in database": (title, PGN)
    pub results_pgn: Option<(String, String)>,
    pub po_results: Option<super::playout::PlayoutResults>,
    pub rep: super::repertoire::RepUi,
    pub live: super::live::Live,
    pub broadcasts: super::broadcasts::List,
    pub tb: super::tbnote::TbNote,
    /// for tests: press the main button of the next dialog
    pub press: bool,
}

impl ModeState {
    /// The user's game while an exercise has the board: it is what the next start of the app brings back.
    pub fn own_game(&self) -> Option<&Game> {
        match &self.mode { Mode::Train(_) | Mode::Replay(_) => self.saved.as_ref().map(|s| &s.game), Mode::Quiz(q) => Some(&q.src), _ => None }
    }
    /// are searches for a mode waiting or running in the main engine?
    pub fn mq_busy(&self) -> bool { self.mq.values().any(|m| m.done.is_none()) }
    pub fn any_dialog(&self) -> bool {
        self.msg.is_some() || self.play_ask.is_some() || self.match_ask.is_some() || self.tour_ask.is_some() || self.replay_ask.is_some() || self.quiz_edit.is_some()
            || self.playout_ask.is_some() || self.table.is_some() || self.tr.any_dialog() || self.po_results.is_some() || self.rep.any_dialog()
    }
}

// ====================================================================== engines owned by a mode

pub enum EngOut { Best { tag: u64, best: String, lines: Vec<Option<Info>> }, Failed { tag: u64 }, Dead(Death) }

/// Why an engine is gone, and whether it had started before
pub struct Death { pub why: String, pub started: bool }

impl Death {
    /// The message for the user
    pub fn text(&self, name: &str) -> String {
        let why = crate::i18n::t_err(&self.why);
        if self.started { format!("{name}: {why}") } else { crate::i18n::tv("Could not start {name}: {message}", &[("name", name), ("message", &why)]) }
    }
}

/// An engine process that belongs to a mode: the opponent in a game, or the engines that play a match or play out a
/// position
pub struct Eng { pub e: Engine, pub label: String, queued: Option<Job>, pub tag: u64, pub started: Option<Instant> }

impl Eng {
    pub fn start(path: &str, opts: Vec<(String, String)>, ctx: &Context) -> Result<Eng, String> {
        let mut e = Engine::new();
        let c = ctx.clone();
        e.start(path, opts, move || c.request_repaint())?;
        Ok(Eng { e, label: String::new(), queued: None, tag: 0, started: None })
    }
    pub fn ready(&self) -> bool { matches!(self.e.state, engine::State::Idle | engine::State::Searching | engine::State::Stopping) }
    /// Starts a search at once, or as soon as the engine is ready.
    pub fn search(&mut self, tag: u64, fen: &str, moves: Vec<String>, go: Go, multipv: u32) {
        let job = Job { tag, fen: fen.to_string(), moves, go, multipv: Some(multipv), searchmoves: vec![] };
        self.tag = tag;
        self.started = Some(Instant::now());
        if self.e.state == engine::State::Starting { self.queued = Some(job); return; }
        let mut ev = vec![];
        self.e.search(job, &mut ev);
    }
    pub fn stop(&mut self) { self.queued = None; let mut ev = vec![]; self.e.stop(&mut ev); self.tag = 0; }
    pub fn quit(&mut self) { self.queued = None; self.tag = 0; self.e.quit(); }
    /// Everything that was finished since the last frame
    pub fn poll(&mut self) -> Vec<EngOut> {
        let mut out = vec![];
        for ev in self.e.poll() {
            match ev {
                Event::Ready => { if let Some(j) = self.queued.take() { let mut ev = vec![]; self.e.search(j, &mut ev); } }
                Event::Best { tag, best, lines, .. } => { if tag == self.tag { self.tag = 0; } out.push(EngOut::Best { tag, best, lines }); }
                Event::Cancelled { tag } => out.push(EngOut::Failed { tag }),
                Event::Error(why) => out.push(EngOut::Dead(Death { why, started: false })),
                Event::Closed(m) => out.push(EngOut::Dead(Death { why: m.unwrap_or_else(|| t("The engine closed")), started: true })),
                _ => {}
            }
        }
        out
    }
    /// The name without details of the build ("rsengine 1.0 (AVX2)" -> "rsengine 1.0")
    pub fn short_name(&self) -> String { short(&self.e.name) }
}

pub fn short(n: &str) -> String { match n.rfind(" (") { Some(i) if n.ends_with(')') => n[..i].trim_end().to_string(), _ => n.trim().to_string() } }

/// mm:ss, or s.d below ten seconds
pub fn fmt_clock(ms: f64) -> String {
    let ms = ms.max(0.0);
    if ms < 10000.0 { return crate::i18n::decimal(&format!("{}.{}", (ms / 1000.0).floor() as i64, ((ms % 1000.0) / 100.0).floor() as i64)); }
    let t = (ms / 1000.0).ceil() as i64;
    format!("{}:{:02}", t / 60, t % 60)
}

/// Points written as "2½"
pub fn fmt_points(v: f64) -> String { let i = v.floor(); if v - i >= 0.5 { if i > 0.0 { format!("{}½", i as i64) } else { "½".into() } } else { format!("{}", i as i64) } }

/// Today's date in local time as PGN writes it (2026.12.12)
pub fn today() -> String {
    if let Some((y, m, d)) = local_date() { return format!("{y}.{m:02}.{d:02}"); }
    let secs = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0);
    let (y, m, d) = civil(secs.div_euclid(86400));
    format!("{y}.{m:02}.{d:02}")
}

#[cfg(windows)]
fn local_date() -> Option<(i64, u32, u32)> {
    #[repr(C)]
    #[derive(Default)]
    struct SysTime { year: u16, month: u16, dow: u16, day: u16, hour: u16, minute: u16, second: u16, ms: u16 }
    unsafe extern "system" { fn GetLocalTime(st: *mut SysTime); }
    let mut st = SysTime::default();
    // SAFETY: GetLocalTime only writes the SYSTEMTIME it is given
    unsafe { GetLocalTime(&mut st) };
    (st.year > 0).then_some((st.year as i64, st.month as u32, st.day as u32))
}

#[cfg(unix)]
fn local_date() -> Option<(i64, u32, u32)> {
    #[repr(C)]
    struct Tm { sec: i32, min: i32, hour: i32, mday: i32, mon: i32, year: i32, wday: i32, yday: i32, isdst: i32, gmtoff: i64, zone: *const i8 }
    unsafe extern "C" { fn localtime_r(t: *const i64, out: *mut Tm) -> *mut Tm; }
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).ok()?.as_secs() as i64;
    let mut tm = Tm { sec: 0, min: 0, hour: 0, mday: 0, mon: 0, year: 0, wday: 0, yday: 0, isdst: 0, gmtoff: 0, zone: std::ptr::null() };
    // SAFETY: localtime_r fills the struct tm it is given (thread-safe variant)
    let r = unsafe { localtime_r(&now, &mut tm) };
    (!r.is_null()).then_some((tm.year as i64 + 1900, tm.mon as u32 + 1, tm.mday as u32))
}

#[cfg(not(any(windows, unix)))]
fn local_date() -> Option<(i64, u32, u32)> { None }
pub fn civil(z: i64) -> (i64, u32, u32) {
    let z = z + 719468;
    let era = z.div_euclid(146097);
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    (if m <= 2 { y + 1 } else { y }, m, d)
}

/// A random number in 0..n, mixed from the clock and a counter, so no further crate is needed
pub fn rand_below(n: usize) -> usize {
    use std::sync::atomic::{AtomicU64, Ordering};
    static SEED: AtomicU64 = AtomicU64::new(0);
    let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_nanos() as u64).unwrap_or(1);
    let mut x = SEED.fetch_add(0x9E37_79B9_7F4A_7C15, Ordering::Relaxed) ^ t;
    x ^= x >> 33; x = x.wrapping_mul(0xff51afd7ed558ccd); x ^= x >> 33; x = x.wrapping_mul(0xc4ceb9fe1a85ec53); x ^= x >> 33;
    if n == 0 { 0 } else { (x % n as u64) as usize }
}

// ====================================================================== the panel of a mode

#[derive(Clone, Copy, PartialEq)]
pub enum Tone { Normal, Good, Bad }

#[derive(Clone)]
pub struct PBtn { pub act: String, pub label: String, pub kind: BtnKind, pub enabled: bool, pub icon: Option<&'static str>, pub tip: String }
pub fn pbtn(act: &str, label: String, kind: BtnKind) -> PBtn { PBtn { act: act.into(), label, kind, enabled: true, icon: None, tip: String::new() } }

#[derive(Clone)]
pub enum PItem {
    Status(String, Tone),
    /// a small paragraph, muted, or in the normal colour when the bool is true
    Para(String, bool),
    Stats(Vec<String>),
    /// the head of a training question: text on the left, and on the right a clock (true = little time left)
    Head(String, Option<(String, bool)>),
    Buttons(Vec<PBtn>),
    Minor(Vec<PBtn>),
    Section(String),
    /// drop-downs in a row: (id, label, value)
    Selects(Vec<(&'static str, String, String)>),
    #[allow(dead_code)] // the panel can draw a bar, but no screen uses one at the moment
    Progress(f32),
}

impl PBtn {
    pub fn off(mut self, disabled: bool) -> Self { self.enabled = !disabled; self }
    pub fn icon(mut self, ic: &'static str) -> Self { self.icon = Some(ic); self }
    pub fn tip(mut self, tip: String) -> Self { self.tip = tip; self }
}

/// Where the texts of a line of numbers stand: side by side, 14 apart, in as many lines as they need
fn stats_at(p: &egui::Painter, v: &[String], w: f32) -> Vec<(f32, f32)> {
    let (mut x, mut y) = (0.0, 0.0);
    v.iter().map(|s| {
        let tw = gfx::text_width(p, s, gfx::font(12.0, 400));
        if x > 0.0 && x + tw > w { x = 0.0; y += 19.0; }
        let at = (x, y);
        x += tw + 14.0;
        at
    }).collect()
}

fn item_h(p: &egui::Painter, it: &PItem, w: f32) -> f32 {
    match it {
        PItem::Status(s, _) => gfx::galley_lines(p, s, gfx::font(15.0, 600), Color32::WHITE, w, 19.5).rows.len() as f32 * 19.5,
        PItem::Para(s, _) => gfx::galley_lines(p, s, gfx::font(12.0, 400), Color32::WHITE, w, 18.0).rows.len() as f32 * 18.0,
        PItem::Stats(v) => stats_at(p, v, w).last().map_or(0.0, |x| x.1) + 17.4,
        PItem::Head(..) => 19.5,
        PItem::Buttons(b) | PItem::Minor(b) => {
            let link = matches!(it, PItem::Minor(_));
            let (h, gy, gx) = if link { (19.0, 2.0, 14.0) } else { (32.0, 8.0, 8.0) };
            let mut x = 0.0; let mut rows = 1;
            for bb in b { let bw = form::btn_width(p, &bb.label, if link { BtnKind::Link } else { bb.kind }, bb.icon); if x > 0.0 && x + bw > w { rows += 1; x = 0.0; } x += bw + gx; }
            if b.is_empty() { 0.0 } else { rows as f32 * h + (rows - 1) as f32 * gy }
        }
        PItem::Section(_) => 1.0 + 12.0 + 21.6,
        PItem::Selects(_) => form::FIELD_H,
        PItem::Progress(_) => 4.0,
    }
}

impl RsApp {
    // ------------------------------------------------------------------ searches on the main engine

    /// Queues a search in the main engine for a mode. `mq_take` fetches the result.
    pub(super) fn mq_search(&mut self, ctx: &Context, fen: &str, moves: Vec<String>, go: Go, multipv: u32, searchmoves: Vec<String>) -> u64 {
        self.search_tag += 1;
        let tag = self.search_tag;
        let ok = self.engine.running() || self.ensure_engine(ctx);
        let job = Job { tag, fen: fen.to_string(), moves, go, multipv: Some(multipv), searchmoves };
        self.md.mq.insert(tag, Mq { job: if ok { Some(job) } else { None }, sent: None, done: if ok { None } else { Some(None) } });
        self.mq_tick();
        tag
    }

    /// None while the search is running, Some(None) when it failed
    pub(super) fn mq_take(&mut self, tag: u64) -> Option<Option<Vec<Option<Info>>>> {
        if self.md.mq.get(&tag).is_some_and(|m| m.done.is_some()) { return self.md.mq.remove(&tag).and_then(|m| m.done); }
        if !self.md.mq.contains_key(&tag) { return Some(None); }
        None
    }

    pub(super) fn mq_done(&self, tag: u64) -> bool { self.md.mq.get(&tag).is_none_or(|m| m.done.is_some()) }

    pub(super) fn mq_forget(&mut self, tag: u64) { if let Some(m) = self.md.mq.remove(&tag) { if m.job.is_none() && m.done.is_none() { let mut ev = vec![]; self.engine.stop(&mut ev); } } }

    pub(super) fn mq_tick(&mut self) {
        if self.md.mq.is_empty() { return; }
        if !self.engine.running() { for m in self.md.mq.values_mut() { if m.done.is_none() { m.done = Some(None); m.job = None; } } return; }
        if matches!(self.engine.state, engine::State::Starting | engine::State::Off) { return; }
        // a job over many games gets the answer for its position first
        if self.engine.state == engine::State::Searching && self.jobs.run.as_ref().is_some_and(|r| r.searches()) { return; }
        // one after another, in their order
        if self.md.mq.values().any(|m| m.job.is_none() && m.done.is_none()) { return; }
        let next = self.md.mq.iter().filter(|(_, m)| m.job.is_some()).map(|(k, _)| *k).min();
        if let Some(tag) = next {
            let m = self.md.mq.get_mut(&tag).unwrap();
            m.sent = m.job.take();
            let job = m.sent.clone().unwrap();
            self.search_node = None;
            let mut ev = vec![];
            self.engine.search(job, &mut ev);
            for e in ev { if let Event::Cancelled { tag } = e { self.mq_cancelled(tag); } }
        }
    }

    pub(super) fn mq_best(&mut self, tag: u64, lines: &[Option<Info>]) -> bool {
        let Some(m) = self.md.mq.get_mut(&tag) else { return false };
        m.done = Some(Some(lines.to_vec()));
        self.mq_tick();
        true
    }

    pub(super) fn mq_cancelled(&mut self, tag: u64) {
        if let Some(m) = self.md.mq.get_mut(&tag) { m.done = Some(None); m.job = None; }
    }

    /// The engine was restarted during the search: the new one gets it.
    pub(super) fn mq_again(&mut self, tag: u64) {
        if let Some(m) = self.md.mq.get_mut(&tag).filter(|m| m.done.is_none()) { m.job = m.sent.take(); }
    }

    pub(super) fn mq_closed(&mut self) { for m in self.md.mq.values_mut() { if m.done.is_none() { m.done = Some(None); m.job = None; } } }

    // ------------------------------------------------------------------ mode switching

    pub(super) fn in_analysis(&self) -> bool { self.md.mode.is_analysis() }

    /// Puts a game on the board for a mode, without an undo step and without asking about unsaved work.
    pub(super) fn set_mode_game(&mut self, g: Game) {
        self.abort_run();
        self.rev = Default::default();
        self.blunders.clear();
        self.bc = None;
        self.report = None;
        self.game = g;
        self.cm.reset();
        self.board.cancel_anim();
        self.board.clear_selection();
        self.last_sound_node = None;
        self.forget_searches();
        self.ed.undo.clear();
        self.db.cur = None;
        self.changed(true);
    }

    /// Stops live analysis and the second engine to make room for a mode.
    pub(super) fn engines_off(&mut self, ctx: &Context) {
        self.toggle_engine(ctx, Some(false));
        self.engine2_off();
        self.abort_run();
        if self.jobs.run.is_some() { self.show_toast(&t("An analysis is already running"), false); }
    }

    /// Remembers the board before Training. It is restored at the end.
    pub(super) fn save_board(&mut self) {
        if self.md.saved.is_none() { self.md.saved = Some(Saved { game: self.game.clone(), db_cur: self.db.cur, flipped: self.flipped }); }
    }

    /// Restores the board that was saved (Training, replay training, training questions).
    pub(super) fn restore_board(&mut self) {
        if let Some(s) = self.md.saved.take() {
            let at = s.game.current;
            self.set_mode_game(s.game);
            self.game.go_to(at);
            self.db.cur = s.db_cur;
            self.flipped = s.flipped;
            self.changed(false);
        }
    }

    /// Ends the mode without asking, because another mode or game follows. The caller has to resign a running game
    /// first.
    pub(super) fn leave_modes(&mut self) {
        match std::mem::take(&mut self.md.mode) {
            Mode::Play(p) => self.play_end(p),
            Mode::Train(_) => { self.md.tr.puzset = None; self.md.tr.drill = None; self.eg_drop(); self.close_set(); }
            Mode::Replay(r) => { let res = r.result.clone(); self.game.set_header("Result", &res); }
            Mode::Quiz(_) => {}
            m @ Mode::Match(_) => { self.md.mode = m; }
            Mode::Analysis => {}
        }
        self.md.shapes.clear();
        self.md.open_sel = None;
    }

    /// "Analysis" in the top bar. Training, replay training and questions end, and the board comes back. A finished
    /// game stays on the board for analysis. For a running game the user is asked. A match between engines goes on.
    pub(super) fn open_analysis(&mut self) {
        self.view = View::Analysis;
        match &self.md.mode {
            Mode::Train(_) => self.end_training(),
            Mode::Replay(_) => self.end_replay(),
            Mode::Quiz(_) => self.end_quiz(),
            Mode::Play(p) if !p.over => self.confirm_leave_game("analysis"),
            Mode::Play(_) => { self.leave_modes(); self.changed(false); }
            _ => {}
        }
    }

    /// Asks before a running game against the engine is given up. `then` is the key of the action that follows.
    pub(super) fn confirm_leave_game(&mut self, then: &str) {
        let running = matches!(&self.md.mode, Mode::Play(p) if !p.over);
        if !running { self.mode_act_str(then); return; }
        let name = if let Mode::Play(p) = &self.md.mode { p.eng_name.clone() } else { String::new() };
        self.md.after_leave = Some(then.to_string());
        self.md.msg = Some(Msg { key: "leave", title: t("Leave the game?"), paras: vec![(crate::i18n::tv("Your game against {engName} is still running. Resign it to go on, or keep playing.", &[("engName", &name)]), false)],
            buttons: vec![(t("Keep playing"), String::new()), (t("Resign and go on"), "resign-go".into())], width: 460.0, close_act: String::new() });
    }

    /// Does the board accept a move by the side to move?
    pub(super) fn board_can_move(&self) -> bool {
        let turn = self.game.pos().turn;
        let at_end = self.game.node(self.game.current).children.is_empty() && self.game.is_mainline(self.game.current);
        match &self.md.mode {
            Mode::Analysis => self.run.is_none(),
            Mode::Play(p) => !p.over && turn == p.human && at_end && p.thinking == 0 && !p.coaching(),
            Mode::Match(_) => false,
            Mode::Replay(r) => !r.busy && !r.done && r.sides.contains(turn.ch()) && at_end,
            Mode::Quiz(q) => q.phase == super::quiz::Phase::Ask && at_end,
            Mode::Train(tr) => !tr.idle && !tr.busy && !tr.done && turn == tr.p.side() && at_end,
        }
    }

    /// Adds a move made on the board at the end of the game and hands it to the mode.
    pub(super) fn mode_user_move(&mut self, ctx: &Context, m: Move, dragged: bool) {
        if !self.board_can_move() { return; }
        let at = self.game.current;
        let before = self.game.node(at).pos;
        self.game.play(&m, at);
        if !dragged && self.s.animate { self.board.animate(&before, &m, false, 160.0); } else { self.board.cancel_anim(); }
        self.changed(true);
        match &self.md.mode {
            Mode::Play(_) => self.after_play_move(ctx),
            Mode::Train(_) => self.after_train_move(ctx),
            Mode::Replay(_) => self.after_replay_move(ctx),
            Mode::Quiz(_) => self.after_quiz_move(),
            _ => {}
        }
    }

    /// Runs an item of the game menu (⋯) or of the menu Repertoire….
    pub(super) fn game_menu_action(&mut self, k: &str, at: Pos2) {
        match k {
            "gm-src-gm" => self.tree_source(super::database::Src::Gm),
            "gm-src-db" => self.tree_source(super::database::Src::Db),
            "gm-src-am" => self.tree_source(super::database::Src::Am),
            "gm-src-new" => self.am_dialog(),
            "gm-tab" => { self.new_tab(); }
            "gm-scratch" => self.open_scratch(),
            "gm-why" => { if let Some(c) = self.ctx.clone() { self.why_start(&c); } }
            "gm-why-line" => { if let Some(a) = self.why_line.take() { self.why_ask(a.at, a.line); } }
            "gm-walk" => self.walk_open(&[]),
            "gm-walk-line" => { if let Some(a) = self.why_line.take() { self.walk_open(&a.line); } }
            "gm-practical" => self.practical_open(),
            "gm-save" => self.save_to_db(),
            "gm-playout" => { if self.md.playout.is_some() { self.mode_act_str("playout-stop"); } else { self.start_playout_dialog(); } }
            "gm-rep" => self.open_rep_menu(at),
            "gm-replay" => self.start_replay_dialog(),
            "gm-book" => self.open_book_view(),
            "gm-quizedit" => { let n = self.game.current; self.edit_quiz(n); }
            "gm-quiz" => self.mode_act_str("quiz"),
            "gm-rep-addw" => self.add_to_repertoire(Side::W),
            "gm-rep-addb" => self.add_to_repertoire(Side::B),
            "gm-rep-drillw" => { if let Some(c) = self.ctx.clone() { self.start_repertoire_drill(&c, Side::W); } }
            "gm-rep-drillb" => { if let Some(c) = self.ctx.clone() { self.start_repertoire_drill(&c, Side::B); } }
            "gm-rep-hardw" => { if let Some(c) = self.ctx.clone() { self.start_rep_review(&c, Side::W, true); } }
            "gm-rep-hardb" => { if let Some(c) = self.ctx.clone() { self.start_rep_review(&c, Side::B, true); } }
            "gm-rep-remove" => self.rep_remove_current(),
            "gm-rep-linesw" => { if let Some(c) = self.ctx.clone() { self.start_rep_lines(&c, Side::W, None); } }
            "gm-rep-linesb" => { if let Some(c) = self.ctx.clone() { self.start_rep_lines(&c, Side::B, None); } }
            "gm-rep-scan" => { if let Some(c) = self.ctx.clone() { let s = if self.md.rep.color_black { Side::B } else { Side::W }; self.start_repscan(&c, s); } }
            "gm-rep-mine" => { if let Some(c) = self.ctx.clone() { let s = if self.md.rep.color_black { Side::B } else { Side::W }; self.run_repscan(&c, s, super::repscan::From::Mine); } }
            "gm-rep-prep" => { let w = !self.md.rep.color_black; self.open_prep_dialog(None, Some(w)); }
            "gm-rep-list" => self.open_rep_list(at),
            k if k.starts_with("gm-rep-") => self.rep_list_action(k),
            _ => {}
        }
    }

    /// For test screenshots: -press (main button of the open dialog), -act_KEY (an action of the panel), -gm_KEY (an
    /// item of the game menu), -view_live / -view_rep, -errask, -mistakesask, -engine2
    pub(super) fn mode_shot_step(&mut self, name: &str) {
        let name = name.trim_end_matches(".png");
        let Some(ctx) = self.ctx.clone() else { return };
        for part in name.split('-') {
            if part == "press" { self.md.press = true; }
            if let Some(a) = part.strip_prefix("act_") { let a = a.replace('+', "-"); self.mode_act(&ctx, &a); }
            if let Some(n) = part.strip_prefix("ply_").and_then(|x| x.parse::<usize>().ok()) { let ml = self.game.mainline(); let to = if n == 0 { self.game.root } else { ml[(n - 1).min(ml.len().saturating_sub(1))] }; self.game.go_to(to); self.changed(false); }
            if let Some(a) = part.strip_prefix("gm_") { let k = format!("gm-{}", a.replace('+', "-")); self.game_menu_action(&k, Pos2::new(1100.0, 80.0)); }
            match part {
                "errask" => self.open_mistakes_ask(true),
                "mistakesask" => self.open_mistakes_ask(false),
                "engine2" => self.toggle_engine2(&ctx),
                "playmenu" => self.start_play_dialog(),
                "tourask" => self.start_tournament_dialog(),
                "engon" => self.toggle_engine(&ctx, Some(true)),
                "closeall" => { self.md.msg = None; self.md.play_ask = None; self.md.match_ask = None; self.md.tour_ask = None; self.md.replay_ask = None; self.md.quiz_edit = None; self.md.playout_ask = None; self.menu = None; }
                _ => {}
            }
        }
    }

    /// When the app closes: ends the engines that play a game or a match or play out a position.
    pub(super) fn quit_mode_engines(&mut self) {
        match &mut self.md.mode {
            Mode::Play(p) => p.eng.quit(),
            Mode::Match(m) => { for e in m.eng.iter_mut().flatten() { e.quit(); } }
            _ => {}
        }
        if let Some(r) = self.md.playout.as_mut() { r.a.quit(); if let Some(b) = r.b.as_mut() { b.quit(); } }
    }

    /// Every frame: clocks, answers of the engines, and delayed steps of the modes
    pub(super) fn mode_tick(&mut self, ctx: &Context) {
        // back in analysis, so the searches that a mode asked for are no longer needed
        if self.md.mode.is_analysis() && !self.md.mq.is_empty() {
            let tags: Vec<u64> = self.md.mq.keys().copied().collect();
            for t in tags { self.mq_forget(t); }
            if self.engine_on { self.start_analysis(); }
        }
        self.mq_tick();
        match &self.md.mode {
            Mode::Play(_) => self.play_tick(ctx),
            Mode::Match(_) => self.match_tick(ctx),
            Mode::Train(_) => self.train_tick(ctx),
            Mode::Replay(_) => self.replay_tick(ctx),
            Mode::Quiz(_) => self.quiz_tick(ctx),
            Mode::Analysis => {}
        }
        self.playout_tick(ctx);
        self.train_global_tick(ctx);
        if !self.md.mode.is_analysis() || self.md.playout.is_some() { ctx.request_repaint_after(Duration::from_millis(100)); }
    }

    /// Runs the action of a button in a panel or a dialog, given by its key.
    pub(super) fn mode_act_str(&mut self, act: &str) {
        let ctx = self.ctx.clone();
        let Some(ctx) = ctx else { return };
        self.mode_act(&ctx, act);
    }

    pub(super) fn mode_act(&mut self, ctx: &Context, act: &str) {
        if act.is_empty() { return; }
        match act {
            "analysis" => self.open_analysis(),
            "quit" => { self.md.play_quit = true; ctx.send_viewport_cmd(egui::ViewportCommand::Close); }
            "play-dialog" => self.start_play_dialog(),
            "training" => self.open_training_menu(ctx),
            "replay-dialog" => self.start_replay_dialog(),
            "quiz" => self.start_quiz(ctx),
            "match-dialog" => self.start_match_dialog(ctx),
            "resign-go" => {
                self.play_resign();
                if let Some(next) = self.md.after_leave.take() { self.mode_act(ctx, &next); }
            }
            "playout-dialog" => self.start_playout_dialog(),
            _ => {
                if let Some(a) = act.strip_prefix("play-") { self.play_act(ctx, a); }
                else if let Some(a) = act.strip_prefix("match-") { self.match_act(ctx, a); }
                else if let Some(a) = act.strip_prefix("train-") { self.train_act(ctx, a); }
                else if let Some(a) = act.strip_prefix("replay-") { self.replay_act(ctx, a); }
                else if let Some(a) = act.strip_prefix("quiz-") { self.quiz_act(ctx, a); }
                else if let Some(a) = act.strip_prefix("playout-") { self.playout_act(ctx, a); }
            }
        }
    }

    /// The contents of the panel of the mode
    fn mode_items(&mut self) -> Vec<PItem> {
        match &self.md.mode {
            Mode::Play(_) => self.play_items(),
            Mode::Match(_) => self.match_items(),
            Mode::Train(_) => self.train_items(),
            Mode::Replay(_) => self.replay_items(),
            Mode::Quiz(_) => self.quiz_items(),
            Mode::Analysis => vec![],
        }
    }

    /// Paints the panel under the opening name, in place of the comments and the engine panel. Returns the top of
    /// what follows. A panel that is too long for the window, such as the training menu in a low one, scrolls with the
    /// mouse wheel and leaves only the tabs and the navigation buttons below it.
    pub(super) fn mode_panel(&mut self, kit: &mut Kit, inner: Rect, top: f32, tall: bool) -> f32 {
        let items = self.mode_items();
        if items.is_empty() { return top; }
        let pal = *kit.pal;
        let whole = kit.ui.clip_rect();
        let p = kit.painter();
        let x = inner.left() + 14.0;
        let w = inner.width() - 28.0;
        // A Section starts with a line and a heading. The items after it, up to the next Section, are 8 apart.
        let in_sec: Vec<bool> = { let mut on = false; items.iter().map(|it| { if matches!(it, PItem::Section(_)) { on = true; false } else { on } }).collect() };
        let ih = |it: &PItem, ww: f32| item_h(&p, it, ww);
        let mut h = 10.0 + 14.0;
        for (i, it) in items.iter().enumerate() {
            if i > 0 { h += if in_sec[i] { 8.0 } else { 10.0 }; }
            h += if in_sec[i] { ih(it, w - 2.0) } else { ih(it, w) };
            if matches!(it, PItem::Section(_)) && items.get(i + 1).is_none_or(|n| matches!(n, PItem::Section(_))) { h += 1.0; }
            if in_sec[i] && items.get(i + 1).is_none_or(|n| matches!(n, PItem::Section(_))) { h += 1.0; }
        }
        // the heights of the tabs and of the buttons, as in side_panel
        let below = if tall { 38.0 + 41.0 } else { 34.0 + 39.0 };
        let shown_h = (h + 2.0).min((inner.bottom() - below - top).max(60.0));
        let r = Rect::from_min_size(Pos2::new(inner.left(), top), Vec2::new(inner.width(), shown_h));
        gfx::hline(&p, r.left(), r.right(), r.top(), pal.line_soft);
        gfx::hline(&p, r.left(), r.right(), r.bottom() - 1.0, pal.line_soft);
        let hidden = h + 2.0 - shown_h;
        if hidden > 0.0 {
            if self.md.open_sel.is_none() && kit.ui.rect_contains_pointer(r) { self.md.scroll -= kit.ui.ctx().input(|i| i.smooth_scroll_delta.y); }
            self.md.scroll = self.md.scroll.clamp(0.0, hidden);
            let len = (r.height() * r.height() / (h + 2.0)).max(24.0);
            let at = r.top() + (r.height() - len) * self.md.scroll / hidden;
            gfx::fill_rect(&p, Rect::from_min_size(Pos2::new(r.right() - 5.0, at), Vec2::new(3.0, len)), 1.5, pal.line);
        } else { self.md.scroll = 0.0; }
        kit.ui.set_clip_rect(whole.intersect(r.shrink2(Vec2::new(0.0, 1.0))));
        let p = kit.painter();
        let mut y = top + 1.0 + 10.0 - self.md.scroll;
        let mut act: Option<String> = None;
        for (i, it) in items.iter().enumerate() {
            if i > 0 { y += if in_sec[i] { 8.0 } else { 10.0 }; }
            let (x, w) = if in_sec[i] { (x + 1.0, w - 2.0) } else { (x, w) };
            let ih = item_h(&p, it, w);
            match it {
                PItem::Status(s, tone) => {
                    let c = match tone { Tone::Good => pal.good, Tone::Bad => pal.blunder, Tone::Normal => pal.text };
                    let g = gfx::galley_lines(&p, s, gfx::font(15.0, 600), c, w, 19.5);
                    gfx::paint_lines(&p, x, y, 19.5, 15.0, g, c);
                }
                PItem::Para(s, strong) => {
                    let c = if *strong { pal.text } else { pal.muted };
                    let g = gfx::galley_lines(&p, s, gfx::font(12.0, 400), c, w, 18.0);
                    gfx::paint_lines(&p, x, y, 18.0, 12.0, g, c);
                }
                PItem::Stats(v) => {
                    for (s, at) in v.iter().zip(stats_at(&p, v, w)) { gfx::text_in_line(&p, x + at.0, y + at.1, 17.4, s, gfx::font(12.0, 400), pal.muted); }
                }
                PItem::Head(l, clock) => {
                    gfx::text_in_line(&p, x, y + 1.0, 17.4, l, gfx::font(12.0, 400), pal.muted);
                    if let Some((c, low)) = clock {
                        let f = gfx::font(15.0, 600);
                        let cw = gfx::text_width(&p, c, f.clone());
                        gfx::text_in_line(&p, x + w - cw, y, 19.5, c, f, if *low { pal.blunder } else { pal.text });
                    }
                }
                PItem::Buttons(b) | PItem::Minor(b) => {
                    let link = matches!(it, PItem::Minor(_));
                    let list: Vec<(String, BtnKind, bool, Option<&str>)> = b.iter().map(|bb| (bb.label.clone(), if link { BtnKind::Link } else { bb.kind }, bb.enabled, bb.icon)).collect();
                    let (c, _) = form::btn_row(kit, &p, x, y, w, &format!("mode-btns-{i}"), &list);
                    if let Some(k) = c { act = Some(b[k].act.clone()); }
                }
                PItem::Section(title) => {
                    // a thin line as wide as the texts; a frame would touch them
                    gfx::hline(&p, x, x + w, y, pal.line);
                    gfx::text_in_line(&p, x + 1.0, y + 1.0 + 12.0, 21.6, title, gfx::font(16.0, 600), pal.text);
                }
                PItem::Selects(list) => {
                    let n = list.len().max(1) as f32;
                    let cw = ((w - 16.0 * (n - 1.0)) / n).floor();
                    for (k, (id, label, value)) in list.iter().enumerate() {
                        let open = self.md.open_sel.map(|s| s.0) == Some(*id);
                        let (clicked, rr) = form::select_field(kit, &p, x + k as f32 * (cw + 16.0), y, cw, id, label, value, open);
                        if clicked { self.md.open_sel = if open { None } else { Some((id, rr)) }; }
                        else if open { self.md.open_sel = Some((id, rr)); }
                    }
                }
                PItem::Progress(f) => form::progress(&p, &pal, x, y, w, *f),
            }
            y += ih;
            if matches!(it, PItem::Section(_)) && items.get(i + 1).is_none_or(|n| matches!(n, PItem::Section(_))) { y += 1.0; }
            if in_sec[i] && items.get(i + 1).is_none_or(|n| matches!(n, PItem::Section(_))) { y += 1.0; }
        }
        kit.ui.set_clip_rect(whole);
        if let Some(a) = act { let ctx = kit.ui.ctx().clone(); self.mode_act(&ctx, &a); }
        // the tabs follow directly and share the line at the bottom of the panel
        r.bottom() - 1.0
    }

    /// The list of the open drop-down, above everything else
    pub(super) fn mode_popups(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some((id, anchor)) = self.md.open_sel else { return };
        let (opts, cur) = self.select_opts(id);
        if opts.is_empty() { self.md.open_sel = None; return; }
        let mut close = false;
        if let Some(v) = form::select_popup(ui, full, &self.pal, anchor, &opts, &cur, &format!("mode-pop-{id}"), &mut close) { self.select_pick(id, &v); }
        if close { self.md.open_sel = None; }
    }

    fn select_opts(&mut self, id: &str) -> (Vec<(String, String)>, String) {
        match id {
            "ps-level" | "ps-theme" | "ps-theme2" | "ps-opening" | "ps-variation" | "eg-pick" => self.train_select_opts(id),
            "live-pick" => self.live_select_opts(),
            _ => (vec![], String::new()),
        }
    }

    fn select_pick(&mut self, id: &str, v: &str) {
        match id {
            "live-pick" => self.live_pick(v),
            _ => self.train_select_pick(id, v),
        }
    }

    // ------------------------------------------------------------------ the player rows next to the board

    /// The player rows are shown in every mode except analysis, where it depends on the setting for names next to the
    /// board.
    pub(super) fn show_players(&self) -> bool { (!self.md.mode.is_analysis() && !self.train_idle()) || self.s.board_names }

    /// Is Training open without a puzzle, that is on its start page? The board then stays as in analysis, with the
    /// comment box above the panel.
    pub(super) fn train_idle(&self) -> bool { matches!(&self.md.mode, Mode::Train(tr) if tr.idle) }

    /// The name in the "White" or "Black" tag, as the screen shows it. A game against the engine and endgame practice
    /// store the user as "You", also in the PGN, and that word is shown in the interface language; a player who is
    /// really called You, in any other game, keeps the name.
    pub(super) fn player_label(&self, k: &str) -> String {
        let own_game = matches!(self.md.mode, Mode::Play(_) | Mode::Train(_)) || matches!(self.game.header("Event"), Some("rsBase game" | "Endgame practice"));
        match self.game.header(k) { Some("You") if own_game => t("You"), Some(v) if !v.is_empty() && v != "?" => v.to_string(), _ => t(k) }
    }

    /// A player row: dot, name, Elo, and the clock at the right. `left` is where the board starts; the width of the
    /// evaluation bar is empty.
    pub(super) fn paint_player(&mut self, ui: &mut egui::Ui, r: Rect, left: f32, side: Side) {
        let pal = self.pal;
        let p = ui.painter().clone();
        let k = if side == Side::W { "White" } else { "Black" };
        let nm = self.player_label(k);
        let elo = self.game.header(&format!("{k}Elo")).filter(|v| !v.is_empty() && *v != "?").map(String::from);
        let cy = r.center().y;
        let mut x = left;
        let dot = Pos2::new(x + 5.0, cy);
        p.circle_filled(dot, 5.0, if side == Side::W { theme::rgb(0xf2, 0xf2, 0xef) } else { theme::rgb(0x26, 0x2b, 0x30) });
        p.circle_stroke(dot, 5.0, egui::Stroke::new(1.0, pal.faint));
        x += 10.0 + 8.0;
        // the clock of a game or a match, or the [%clk] of a game in analysis
        // in a game the clock belongs to its last position, also when an earlier one is on the board
        let to_move = if matches!(self.md.mode, Mode::Play(_)) { self.game.node(self.last_mainline()).pos.turn == side } else { self.game.pos().turn == side };
        let clock: Option<(String, bool, bool, String)> = match &self.md.mode {
            Mode::Play(pl) => { let ms = pl.clock_now(side); Some((fmt_clock(ms), to_move && !pl.over, ms < 20000.0, String::new())) }
            Mode::Match(m) => { let (ms, run) = m.clock_now(side); Some((fmt_clock(ms), run, ms < 10000.0, String::new())) }
            Mode::Analysis if self.s.show_clocks => {
                let mut n = self.game.current;
                let mut out = None;
                while let Some(pp) = self.game.node(n).parent {
                    if self.game.node(pp).pos.turn == side && !self.game.node(n).clock.is_empty() {
                        out = Some((clock_text(&self.game.node(n).clock), false, false, t("Clock after this side\u{2019}s last move")));
                        break;
                    }
                    n = pp;
                }
                out.filter(|c| !c.0.is_empty())
            }
            _ => None,
        };
        let cf = gfx::font(17.0, 600);
        let cw = clock.as_ref().map(|c| (gfx::text_width(&p, &c.0, cf.clone()) + 22.0).max(84.0)).unwrap_or(0.0);
        let right = r.right() - 4.0 - if cw > 0.0 { cw + 8.0 } else { 0.0 };
        let ef = gfx::font(12.5, 400);
        let ew = elo.as_ref().map(|e| gfx::text_width(&p, e, ef.clone()) + 8.0).unwrap_or(0.0);
        let nf = gfx::font(13.5, 600);
        let name = gfx::ellipsize(&p, &nm, &nf, (right - x - ew).max(40.0));
        let nr = gfx::text_vcenter(&p, x, r.top(), r.height(), &name, nf, pal.text);
        if let Some(e) = elo { gfx::text_vcenter(&p, nr.right() + 8.0, r.top(), r.height(), &e, ef, pal.muted); }
        if let Some((txt, running, low, tip)) = clock {
            let cr = Rect::from_min_size(Pos2::new(r.right() - 4.0 - cw, cy - 13.2), Vec2::new(cw, 26.4));
            let (bg, border, fg) = if running && low { (pal.blunder, pal.blunder, Color32::WHITE) } else if running { (pal.text, pal.text, pal.bg) } else { (pal.panel, pal.line_soft, pal.muted) };
            gfx::box_rect(&p, cr, 4.0, bg, border);
            let tw = gfx::text_width(&p, &txt, cf.clone());
            gfx::text_vcenter(&p, cr.right() - 11.0 - tw, cr.top(), cr.height(), &txt, cf, fg);
            if !tip.is_empty() { ui.interact(cr, ui.id().with(("clk", side.ch())), egui::Sense::hover()).on_hover_text(tip); }
        }
    }

    // ------------------------------------------------------------------ the dialog for messages

    pub(super) fn msg_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(m) = self.md.msg.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let bw = m.width.min(full.width() - 40.0) - 42.0;
        let mut h = 0.0;
        for (i, (s, _)) in m.paras.iter().enumerate() { if i > 0 { h += 10.0; } h += gfx::galley_lines(&p0, s, gfx::font(13.5, 400), pal.text, bw, 19.575).rows.len() as f32 * 19.575; }
        let labels: Vec<String> = m.buttons.iter().map(|b| b.0.clone()).collect();
        let (body, layer, clicked, close) = self.modal_frame(ui, full, &format!("msg-{}", m.key), &m.title, m.width, h, &labels);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut y = body.top();
        for (i, (s, muted)) in m.paras.iter().enumerate() {
            if i > 0 { y += 10.0; }
            let c = if *muted { pal.muted } else { pal.text };
            let g = gfx::galley_lines(&p, s, gfx::font(13.5, 400), c, bw, 19.575);
            let gh = g.rows.len() as f32 * 19.575;
            gfx::paint_lines(&p, body.left(), y, 19.575, 13.5, g, c);
            y += gh;
        }
        if let Some(i) = clicked { self.md.msg = None; let a = m.buttons[i].1.clone(); let ctx = ui.ctx().clone(); self.mode_act(&ctx, &a); }
        else if close { self.md.msg = None; let ctx = ui.ctx().clone(); self.mode_act(&ctx, &m.close_act); }
    }
}

/// [%clk 0:05:12] -> 5:12
pub fn clock_text(s: &str) -> String {
    let parts: Vec<&str> = s.trim().split(':').collect();
    let nums: Vec<f64> = parts.iter().filter_map(|x| x.parse::<f64>().ok()).collect();
    if nums.len() != parts.len() || nums.is_empty() { return s.to_string(); }
    let secs = nums.iter().fold(0.0, |a, x| a * 60.0 + x);
    let total = secs.floor() as i64;
    let (h, m, sec) = (total / 3600, (total % 3600) / 60, total % 60);
    if h > 0 { format!("{h}:{m:02}:{sec:02}") } else { format!("{m}:{sec:02}") }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn clocks_and_points() {
        assert_eq!(fmt_clock(65000.0), "1:05");
        assert_eq!(fmt_clock(9_450.0), "9.4");
        assert_eq!(fmt_clock(-5.0), "0.0");
        assert_eq!(fmt_points(2.5), "2½");
        assert_eq!(fmt_points(0.5), "½");
        assert_eq!(fmt_points(3.0), "3");
        assert_eq!(clock_text("0:05:12"), "5:12");
        assert_eq!(clock_text("1:02:03"), "1:02:03");
        let (y, m, d) = civil(20434);
        assert_eq!((y, m, d), (2025, 12, 12));
        for _ in 0..100 { assert!(rand_below(7) < 7); }
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Engine against engine: a match between two engines of the list, or a round-robin tournament of three or more. The
//! games are played with clocks on the analysis board, and each opening is played twice with colours reversed.
//! Afterwards the games can be opened as a database.

use std::time::{Duration, Instant};

use egui::{Context, Rect};

use super::form::{self, cell, lcell, BtnKind, Cell};
use super::modes::{fmt_points, pbtn, Eng, EngOut, Mode, Msg, PItem, Tone};
use super::{RsApp, View};
use crate::chess::game::{Eval, Game};
use crate::chess::pgn;
use crate::chess::position::{Color as Side, START_FEN};
use crate::engine::{self, Go};
use crate::engines::{self as el, Entry};
use crate::i18n::{reason_text, t, tn, tv};
use crate::widgets::Kit;

/// (label, base in ms, increment in ms)
const MATCH_TC: [(&str, u64, u64); 5] = [("10s + 0.1", 10000, 100), ("30s + 0.3", 30000, 300), ("1 + 1", 60000, 1000), ("3 + 2", 180000, 2000), ("5 + 3", 300000, 3000)];
const MATCH_GAMES: [usize; 6] = [1, 2, 4, 10, 20, 50];
/// How long after the end of its time an engine may still answer before the game ends without the answer
const LATE_MS: f64 = 500.0;
const TOUR_GAMES: [usize; 4] = [2, 4, 6, 10];

/// The rounds of a round robin for n players (circle method). With an odd n one player has a bye in each round.
pub fn round_robin(n: usize) -> Vec<Vec<(usize, usize)>> {
    if n < 2 { return vec![]; }
    let mut ids: Vec<i64> = (0..n as i64).collect();
    if n % 2 == 1 { ids.push(-1); }
    let m = ids.len();
    let mut rounds = vec![];
    for r in 0..m - 1 {
        let mut round = vec![];
        for k in 0..m / 2 {
            let (a, b) = (ids[k], ids[m - 1 - k]);
            if a >= 0 && b >= 0 { round.push(if r % 2 == 1 { (b as usize, a as usize) } else { (a as usize, b as usize) }); }
        }
        rounds.push(round);
        let last = ids.pop().unwrap();
        ids.insert(1, last);
    }
    rounds
}

/// The pairings of a round robin in the order they are played, each with the number of its round
fn pairings(n: usize) -> Vec<(usize, (usize, usize))> { round_robin(n).into_iter().enumerate().flat_map(|(r, v)| v.into_iter().map(move |p| (r + 1, p))).collect() }

#[derive(Clone, Debug)]
pub struct Table { pub n: usize, pub cross: Vec<Vec<f64>>, pub games: Vec<Vec<u32>>, pub w: Vec<u32>, pub d: Vec<u32>, pub l: Vec<u32> }

impl Table {
    pub fn new(n: usize) -> Table { Table { n, cross: vec![vec![0.0; n]; n], games: vec![vec![0; n]; n], w: vec![0; n], d: vec![0; n], l: vec![0; n] } }
    pub fn add(&mut self, white: usize, black: usize, result: &str) {
        let (pw, pb) = match result { "1-0" => (1.0, 0.0), "0-1" => (0.0, 1.0), "1/2-1/2" => (0.5, 0.5), _ => return };
        self.cross[white][black] += pw; self.cross[black][white] += pb;
        self.games[white][black] += 1; self.games[black][white] += 1;
        if pw == 1.0 { self.w[white] += 1; self.l[black] += 1; } else if pb == 1.0 { self.w[black] += 1; self.l[white] += 1; } else { self.d[white] += 1; self.d[black] += 1; }
    }
    /// (index, points, games, w, d, l, Sonneborn-Berger), best first
    pub fn standings(&self) -> Vec<(usize, f64, u32, u32, u32, u32, f64)> {
        let pts: Vec<f64> = self.cross.iter().map(|r| r.iter().sum()).collect();
        let mut rows: Vec<(usize, f64, u32, u32, u32, u32, f64)> = (0..self.n).map(|i| (i, pts[i], self.games[i].iter().sum(), self.w[i], self.d[i], self.l[i], self.cross[i].iter().enumerate().map(|(j, c)| c * pts[j]).sum())).collect();
        rows.sort_by(|a, b| b.1.partial_cmp(&a.1).unwrap().then(b.6.partial_cmp(&a.6).unwrap()).then(b.3.cmp(&a.3)).then(a.0.cmp(&b.0)));
        rows
    }
}

fn elo_diff(score: f64, games: usize) -> String {
    if games == 0 { return String::new(); }
    let p = (score / games as f64).clamp(0.001, 0.999);
    let d = -400.0 * (1.0 / p - 1.0).log10();
    format!("{}{:.0}", if d >= 0.0 { "+" } else { "−" }, d.abs())
}

#[derive(Clone)]
pub struct MatchAsk { a: usize, b: usize, tc: usize, n: usize, op: usize, opts: Vec<(String, String)> }
#[derive(Clone)]
pub struct TourAsk { on: Vec<bool>, tc: usize, n: usize, op: usize, opts: Vec<(String, String)> }

/// `stopped`: by the user. Games can also be missing because an engine crashed.
#[derive(Clone)]
pub struct TourTable { names: Vec<String>, table: Table, played: usize, total: usize, stopped: bool, pgns: Vec<String> }

/// The message after a match: the score, the Elo difference and the last ten results
fn match_done_msg(la: &str, lb: &str, score: f64, played: usize, wdl: (u32, u32, u32), results: &[String]) -> Msg {
    let mut paras = vec![(format!("{la}  {} – {}  {lb}", fmt_points(score), fmt_points(played as f64 - score)), false),
        (tv("{count}: {wins}, {draws}, {losses} (for {label}). Elo difference about {eloDiff}. With few games this figure is very uncertain.", &[("count", &tn("{n} game", "{n} games", played as i64, &[])), ("wins", &tn("{n} win", "{n} wins", wdl.0 as i64, &[])), ("draws", &tn("{n} draw", "{n} draws", wdl.1 as i64, &[])), ("losses", &tn("{n} loss", "{n} losses", wdl.2 as i64, &[])), ("label", la), ("eloDiff", &elo_diff(score, played))]), true)];
    for r in results.iter().rev().take(10).rev() { paras.push((r.clone(), true)); }
    Msg { key: "match-done", title: t("Match finished"), paras, buttons: vec![(t("Close"), String::new()), (t("Open games in database"), "match-opendb".into())], width: 560.0, close_act: String::new() }
}

impl TourTable {
    /// For the walk through the screens: a finished double round robin of four engines with long names
    pub(super) fn sample() -> TourTable {
        let names: Vec<String> = ["rsengine 1.0.0-rc.1 (2400)", "Stockfish 17.1 (UCI_Elo 2800)", "A second engine with a long name 3.2", "rsengine"].iter().map(|s| s.to_string()).collect();
        let mut table = Table::new(names.len());
        let results = ["1-0", "1/2-1/2", "0-1", "1/2-1/2", "1-0"];
        let mut k = 0;
        for w in 0..names.len() { for b in 0..names.len() { if w != b { table.add(w, b, results[k % results.len()]); k += 1; } } }
        TourTable { names, table, played: k, total: k, stopped: false, pgns: vec![] }
    }
}

#[derive(Clone, Copy, PartialEq, Debug)]
enum Phase { Starting, Think, Pause }

pub struct MatchState {
    tour: bool,
    entries: Vec<Entry>,
    base: f64,
    inc: f64,
    per: usize,
    openings: String,
    fen: String,
    names: Vec<String>,
    table: Table,
    total: usize,
    played: usize,
    pgns: Vec<String>,
    results: Vec<String>,
    stop: bool,
    clock: [f64; 2],
    opening: Option<(String, String, Vec<String>)>,
    status: String,
    pub eng: [Option<Eng>; 2],
    /// the engines of the current pairing, as indexes into `entries`
    pair: (usize, usize),
    /// (round, the two engines) for every pairing
    rounds: Vec<(usize, (usize, usize))>,
    ri: usize,
    gi: usize,
    phase: Phase,
    until: Option<Instant>,
    think: Option<Instant>,
    tag: u64,
    retried: bool,
    first_bad: String,
    running: bool,
    score: f64,
    w: u32,
    d: u32,
    l: u32,
    cur_turn: Option<Side>,
}

fn sx(s: Side) -> usize { if s == Side::W { 0 } else { 1 } }

impl MatchState {
    /// The clock of a side at this moment, and whether it is running
    pub fn clock_now(&self, s: Side) -> (f64, bool) {
        let run = self.running && self.think.is_some() && self.turn_side() == Some(s);
        let think = if run { self.think.map(|t| t.elapsed().as_secs_f64() * 1000.0).unwrap_or(0.0) } else { 0.0 };
        (self.clock[sx(s)] - think, run)
    }
    fn turn_side(&self) -> Option<Side> { self.cur_turn }
}

impl RsApp {
    fn engine_opts_named(&self) -> Vec<(String, String)> {
        let name = { let n = super::modes::short(&self.engine.name); if n.is_empty() { "rsengine".to_string() } else { n } };
        el::choices(&self.engine_list(), false).into_iter().map(|(id, label)| if id == el::BUILTIN { (id, tv("{engineLabel} (built in)", &[("engineLabel", &name)])) } else { (id, label) }).collect()
    }

    pub(super) fn start_match_dialog(&mut self, _ctx: &Context) {
        self.view = View::Analysis;
        if matches!(&self.md.mode, Mode::Play(p) if !p.over) { self.confirm_leave_game("match-dialog"); return; }
        if matches!(self.md.mode, Mode::Match(_)) { self.show_toast(&t("An engine match is running; stop it with the button in the panel"), false); return; }
        let opts = self.engine_opts_named();
        let jobs = self.engine_jobs();
        let ia = opts.iter().position(|o| Some(&o.0) == jobs.get("matchA")).unwrap_or(0);
        let ib = jobs.get("matchB").and_then(|v| opts.iter().position(|o| &o.0 == v)).or_else(|| opts.iter().position(|o| o.0 != opts[ia].0)).unwrap_or(ia);
        let g = |k: &str, d: usize, n: usize| self.store.get(k).and_then(|v| v.parse::<usize>().ok()).unwrap_or(d).min(n - 1);
        let op = match self.store.get("rs.match.op") { Some("start") => 1, Some("board") => 2, _ => 0 };
        self.md.match_ask = Some(MatchAsk { a: ia, b: ib, tc: g("rs.match.tc", 1, MATCH_TC.len()), n: g("rs.match.n", 2, MATCH_GAMES.len()), op, opts });
    }

    pub(super) fn match_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.md.match_ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 600.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let labels: Vec<String> = a.opts.iter().map(|o| o.1.clone()).collect();
        let tcs: Vec<String> = MATCH_TC.iter().map(|x| x.0.to_string()).collect();
        let ns: Vec<String> = MATCH_GAMES.iter().map(|x| x.to_string()).collect();
        let ops = vec![t("Random opening"), t("Start position"), t("Board position")];
        let hint = if a.opts.len() < 2 { t("rsengine plays itself. Add another engine under Settings → Engines.") } else { t("Each opening is played twice with colors reversed. The engines share the cores half and half, unless an engine has its own Threads or Hash in the engine list.") };
        let fh = |o: &[String], wrap: bool| form::seg_field_h(&form::seg_rows(&p0, o, bw, wrap)) + 16.0;
        let mut h = fh(&labels, true) * 2.0 + fh(&tcs, true) + fh(&ns, true) + fh(&ops, false) + form::small_para_height(&p0, &pal, bw, &hint);
        // a low window has no room for the hint
        let hinted = h + 150.0 < full.height();
        if !hinted { h -= form::small_para_height(&p0, &pal, bw, &hint) + 16.0; }
        let mut buttons = vec![];
        if a.opts.len() >= 3 { buttons.push(t("Tournament…")); }
        buttons.push(t("Cancel"));
        buttons.push(t("Start match"));
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "match-ask", &t("Engine match"), w, h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let (sy, clip) = form::scroll_body(ui, &p, &pal, "match-ask", body, h);
        let p = p.with_clip_rect(clip);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            cui.set_clip_rect(clip);
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top() - sy);
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "m-a", &t("Engine A"), &labels, a.a, true); if let Some(i) = c { a.a = i; } y += hh + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "m-b", &t("Engine B"), &labels, a.b, true); if let Some(i) = c { a.b = i; } y += hh + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "m-tc", &t("Time (each side)"), &tcs, a.tc, true); if let Some(i) = c { a.tc = i; } y += hh + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "m-n", &t("Number of games"), &ns, a.n, true); if let Some(i) = c { a.n = i; } y += hh + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "m-op", &t("Openings"), &ops, a.op, false); if let Some(i) = c { a.op = i; } y += hh + 16.0;
            if hinted { form::small_para(&p, &pal, x, y, bw, &hint, Some(pal.faint)); }
        }
        self.svg = svg;
        let nb = buttons.len();
        if close || clicked == Some(nb - 2) { self.md.match_ask = None; return; }
        if nb == 3 && clicked == Some(0) { self.md.match_ask = None; self.start_tournament_dialog(); return; }
        if clicked == Some(nb - 1) {
            let op = ["eco", "start", "board"][a.op];
            self.store.set("rs.match.tc", &a.tc.to_string());
            self.store.set("rs.match.n", &a.n.to_string());
            self.store.set("rs.match.op", op);
            self.set_job("matchA", &a.opts[a.a].0.clone());
            self.set_job("matchB", &a.opts[a.b].0.clone());
            self.md.match_ask = None;
            let list = self.engine_list();
            let main = self.main_engine_path();
            let ea = el::resolve_id(&list, &a.opts[a.a].0, &main);
            let eb = el::resolve_id(&list, &a.opts[a.b].0, &main);
            let (Some(ea), Some(eb)) = (ea, eb) else { self.show_toast(&tv("Could not start the engine: {message}", &[("message", &t("engine file not found"))]), true); return };
            let ctx = ui.ctx().clone();
            if op == "board" && self.game.outcome(self.game.current).is_some() { self.show_toast(&t("The game is over in this position"), false); self.md.match_ask = Some(a); return; }
            let fen = self.game.pos().to_fen();
            self.run_match(&ctx, false, vec![ea, eb], MATCH_TC[a.tc].1 as f64, MATCH_TC[a.tc].2 as f64, MATCH_GAMES[a.n], op, &fen);
            return;
        }
        self.md.match_ask = Some(a);
    }

    pub(super) fn start_tournament_dialog(&mut self) {
        let opts = self.engine_opts_named();
        let saved: Vec<String> = serde_json::from_str(self.store.get("rs.tour.engines").unwrap_or("[]")).unwrap_or_default();
        let on = opts.iter().map(|o| saved.is_empty() || saved.contains(&o.0)).collect();
        let g = |k: &str, n: usize| self.store.get(k).and_then(|v| v.parse::<usize>().ok()).unwrap_or(0).min(n - 1);
        self.md.tour_ask = Some(TourAsk { on, tc: g("rs.tour.tc", MATCH_TC.len()), n: g("rs.tour.n", TOUR_GAMES.len()), op: if self.store.get("rs.tour.op") == Some("start") { 1 } else { 0 }, opts });
    }

    pub(super) fn tour_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.md.tour_ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 600.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let tcs: Vec<String> = MATCH_TC.iter().map(|x| x.0.to_string()).collect();
        let ns: Vec<String> = TOUR_GAMES.iter().map(|x| x.to_string()).collect();
        let ops = vec![t("Random opening"), t("Start position")];
        let k = a.on.iter().filter(|x| **x).count();
        let per = TOUR_GAMES[a.n];
        let count = if k < 3 { t("Pick at least 3 engines (for 2, use a match).") } else { tv("{k} engines, {count}. Every engine meets every other; each opening is played twice with colours reversed. Two engines play at a time, sharing the cores.", &[("k", &k.to_string()), ("count", &tn("{n} game", "{n} games", (k * (k - 1) / 2 * per) as i64, &[]))]) };
        // the check boxes for the engines next to each other, wrapped into rows of 20px
        let check_w = |l: &str| (15.0 + 8.0 + 18.0 + crate::gfx::text_width(&p0, l, crate::gfx::font(13.5, 400))).ceil();
        let check_rows = { let (mut x, mut rows) = (0.0f32, 1); for o in &a.opts { let cw = check_w(&o.1); if x > 0.0 && x + cw > bw { rows += 1; x = 0.0; } x += cw; } rows };
        let checks_h = check_rows as f32 * 20.0;
        let fh = |o: &[String], wrap: bool| form::seg_field_h(&form::seg_rows(&p0, o, bw, wrap)) + 16.0;
        let h = 18.125 + 5.0 + checks_h + 16.0 + fh(&tcs, true) + fh(&ns, true) + fh(&ops, false) + form::small_para_height(&p0, &pal, bw, &count);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "tour-ask", &t("Engine tournament"), w, h, &[t("Cancel"), t("Start tournament")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let (sy, clip) = form::scroll_body(ui, &p, &pal, "tour-ask", body, h);
        let p = p.with_clip_rect(clip);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            cui.set_clip_rect(clip);
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top() - sy);
            y = form::label(&p, &pal, x, y, &t("Engines"));
            let mut cx = x;
            for (i, o) in a.opts.iter().enumerate() {
                let cw = check_w(&o.1);
                if cx > x && cx + cw > x + bw { cx = x; y += 20.0; }
                let (tg, _) = form::check(&mut kit, &p, cx, y, cw - 17.0, &format!("tour-e{i}"), &o.1, a.on[i]);
                if tg { a.on[i] = !a.on[i]; }
                cx += cw;
            }
            y += 20.0 + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "t-tc", &t("Time (each side)"), &tcs, a.tc, true); if let Some(i) = c { a.tc = i; } y += hh + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "t-n", &t("Games per pairing"), &ns, a.n, true); if let Some(i) = c { a.n = i; } y += hh + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "t-op", &t("Openings"), &ops, a.op, false); if let Some(i) = c { a.op = i; } y += hh + 16.0;
            form::small_para(&p, &pal, x, y, bw, &count, Some(pal.faint));
        }
        self.svg = svg;
        if close || clicked == Some(0) { self.md.tour_ask = None; return; }
        if clicked == Some(1) {
            let ids: Vec<String> = a.opts.iter().zip(&a.on).filter(|(_, on)| **on).map(|(o, _)| o.0.clone()).collect();
            if ids.len() < 3 { self.show_toast(&t("Pick at least 3 engines"), true); self.md.tour_ask = Some(a); return; }
            self.store.set("rs.tour.engines", &serde_json::to_string(&ids).unwrap_or_default());
            self.store.set("rs.tour.tc", &a.tc.to_string());
            self.store.set("rs.tour.n", &a.n.to_string());
            self.store.set("rs.tour.op", if a.op == 1 { "start" } else { "eco" });
            self.md.tour_ask = None;
            let list = self.engine_list();
            let main = self.main_engine_path();
            let entries: Vec<Entry> = ids.iter().filter_map(|id| el::resolve_id(&list, id, &main)).collect();
            let ctx = ui.ctx().clone();
            self.run_match(&ctx, true, entries, MATCH_TC[a.tc].1 as f64, MATCH_TC[a.tc].2 as f64, TOUR_GAMES[a.n], if a.op == 1 { "start" } else { "eco" }, START_FEN);
            return;
        }
        self.md.tour_ask = Some(a);
    }

    /// Starts one engine of the pairing with half of the cores and the hash, because two engines play at once.
    fn start_match_engine(&mut self, ctx: &Context, e: &Entry) -> Result<Eng, String> {
        let threads = (self.s.threads / 2).max(1);
        let hash = (self.s.hash / 2).clamp(16, 256);
        let mut opts: Vec<(String, String)> = if e.builtin { self.engine_opts().into_iter().filter(|(k, _)| k != "Threads" && k != "Hash" && k != "OwnBook").collect() } else { e.options.iter().map(|(k, v)| (k.clone(), v.clone())).collect() };
        if !e.options.contains_key("Threads") { opts.push(("Threads".into(), threads.to_string())); }
        if !e.options.contains_key("Hash") { opts.push(("Hash".into(), hash.to_string())); }
        opts.push(("OwnBook".into(), "false".into()));
        opts.push(("UCI_LimitStrength".into(), "false".into()));
        let mut eng = Eng::start(&e.path, opts, ctx)?;
        eng.label = if e.builtin { String::new() } else { e.name.clone() };
        Ok(eng)
    }

    fn run_match(&mut self, ctx: &Context, tour: bool, entries: Vec<Entry>, base: f64, inc: f64, per: usize, openings: &str, fen: &str) {
        // a game with unsaved work keeps its tab
        if !self.tab_for_open() { return; }
        self.leave_modes();
        self.engines_off(ctx);
        let k = entries.len();
        let rounds = if tour { pairings(k) } else { vec![(1, (0, 1))] };
        let total = if tour { rounds.len() * per } else { per };
        let names = entries.iter().map(|e| if e.builtin { String::new() } else { e.name.clone() }).collect();
        let st = MatchState { tour, entries, base, inc, per, openings: openings.to_string(), fen: fen.to_string(), names, table: Table::new(k), total, played: 0, pgns: vec![], results: vec![], stop: false,
            clock: [base, base], opening: None, status: String::new(), eng: [None, None], pair: rounds[0].1, rounds, ri: 0, gi: 0, phase: Phase::Starting, until: None, think: None, tag: 0,
            retried: false, first_bad: String::new(), running: false, score: 0.0, w: 0, d: 0, l: 0, cur_turn: None };
        self.md.mode = Mode::Match(Box::new(st));
        self.view = View::Analysis;
        self.start_pair(ctx);
    }

    /// Starts the engines of the current pairing. In a tournament the next pair starts when the games of the last one
    /// are over.
    fn start_pair(&mut self, ctx: &Context) {
        let Mode::Match(m) = &self.md.mode else { return };
        let (i, j) = m.pair;
        let (ei, ej) = (m.entries[i].clone(), m.entries[j].clone());
        let tour = m.tour;
        let a = self.start_match_engine(ctx, &ei);
        let b = if a.is_ok() { self.start_match_engine(ctx, &ej) } else { Err(String::new()) };
        match (a, b) {
            (Ok(a), Ok(b)) => { if let Mode::Match(m) = &mut self.md.mode { m.eng = [Some(a), Some(b)]; m.phase = Phase::Starting; m.gi = 0; } }
            (a, b) => {
                let (bad, msg) = match (&a, &b) { (Err(e), _) => (ei.name.clone(), e.clone()), (_, Err(e)) => (ej.name.clone(), e.clone()), _ => unreachable!() };
                if let Ok(mut x) = a { x.quit(); }
                if tour {
                    self.show_toast(&tv("Could not start {name}: {message}. Its games are skipped.", &[("name", &bad), ("message", &crate::i18n::t_err(&msg))]), true);
                    self.next_pair(ctx);
                } else {
                    self.show_toast(&tv("Could not start the engine: {message}", &[("message", &crate::i18n::t_err(&msg))]), true);
                    self.md.mode = Mode::Analysis;
                }
            }
        }
    }

    fn next_pair(&mut self, ctx: &Context) {
        let Mode::Match(m) = &mut self.md.mode else { return };
        for e in m.eng.iter_mut().flatten() { e.quit(); }
        m.eng = [None, None];
        m.ri += 1;
        if m.stop || m.ri >= m.rounds.len() { self.match_done(); return; }
        m.pair = m.rounds[m.ri].1;
        self.start_pair(ctx);
    }

    fn begin_game(&mut self) {
        let Mode::Match(m) = &mut self.md.mode else { return };
        let (i, j) = m.pair;
        // the names of the engines, once they have sent them
        for (k, idx) in [(0usize, i), (1usize, j)] {
            if m.names[idx].is_empty() { let n = m.eng[k].as_ref().map(|e| e.short_name()).unwrap_or_default(); m.names[idx] = if n.is_empty() { t("Engine") } else { n }; }
            // a tournament of engines with the same name (two versions, or one engine with other options)
            if m.tour { let n = m.names[idx].clone(); m.names[idx] = el::free_name(&n, |x| m.names.iter().enumerate().any(|(o, y)| o != idx && y == x)); }
        }
        let (mut la, mut lb) = (m.names[i].clone(), m.names[j].clone());
        if la == lb { la = format!("{la} (A)"); lb = format!("{lb} (B)"); }
        if let Some(e) = m.eng[0].as_mut() { e.label = la; }
        if let Some(e) = m.eng[1].as_mut() { e.label = lb; }
        if m.gi % 2 == 0 {
            m.opening = if m.openings == "eco" { let pool = crate::eco::lines_min(6); if pool.is_empty() { None } else { Some(pool[super::modes::rand_below(pool.len())].clone()) } } else { None };
        }
        let a_white = m.gi % 2 == 0;
        let (white, black) = if a_white { (m.eng[0].as_ref().unwrap().label.clone(), m.eng[1].as_ref().unwrap().label.clone()) } else { (m.eng[1].as_ref().unwrap().label.clone(), m.eng[0].as_ref().unwrap().label.clone()) };
        let fen = if m.openings == "board" { m.fen.clone() } else { START_FEN.to_string() };
        let Ok(mut g) = Game::new(&fen, false) else { return };
        let mut at = g.root;
        if let Some((_, _, moves)) = &m.opening { for san in moves { match g.play_san(san, at) { Some(n) => at = n, None => break } } }
        g.go_to(at);
        g.set_header("Event", if m.tour { "rsBase engine tournament" } else { "rsBase engine match" });
        let round = if m.tour { m.rounds[m.ri].0.to_string() } else { (m.gi + 1).to_string() };
        g.set_header("Round", &round);
        g.set_header("White", &white);
        g.set_header("Black", &black);
        g.set_header("Date", &super::modes::today());
        g.set_header("TimeControl", &super::play::tc_tag(m.base, m.inc));
        if let Some((eco, name, _)) = &m.opening { g.set_header("ECO", eco); g.set_header("Opening", name); }
        m.clock = [m.base, m.base];
        m.running = true;
        m.phase = Phase::Think;
        m.retried = false;
        m.first_bad.clear();
        self.set_mode_game(g);
        self.game.go_to(at);
        self.changed(false);
        self.match_move();
    }

    fn match_move(&mut self) {
        let last = self.last_mainline();
        if let Some(o) = self.game.outcome(last) { self.end_match_game(o.result, o.reason); return; }
        if self.game.ply(last) > 400 { self.end_match_game("1/2-1/2", "400-ply limit"); return; }
        let turn = self.game.node(last).pos.turn;
        let fen = self.game.start_fen.clone();
        let moves: Vec<String> = self.game.path(last).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        self.search_tag += 1;
        let tag = self.search_tag;
        let Mode::Match(m) = &mut self.md.mode else { return };
        if m.stop { return; }
        let a_white = m.gi % 2 == 0;
        let k = if (turn == Side::W) == a_white { 0 } else { 1 };
        m.cur_turn = Some(turn);
        m.tag = tag;
        m.think = Some(Instant::now());
        let go = Go::Limits(vec![("wtime", m.clock[0].max(1.0).round() as u64), ("btime", m.clock[1].max(1.0).round() as u64), ("winc", m.inc as u64), ("binc", m.inc as u64)]);
        if let Some(e) = m.eng[k].as_mut() { e.search(tag, &fen, moves, go, 1); }
    }

    fn end_match_game(&mut self, result: &str, reason: &str) {
        self.game.set_header("Result", result);
        self.game.set_header("Termination", reason);
        let text = pgn::write_pgn(&self.game, true, true);
        let (wn, bn) = (self.game.header("White").unwrap_or("?").to_string(), self.game.header("Black").unwrap_or("?").to_string());
        let Mode::Match(m) = &mut self.md.mode else { return };
        m.running = false;
        m.think = None;
        m.cur_turn = None;
        let a_white = m.gi % 2 == 0;
        let (i, j) = m.pair;
        let shown = if result == "1/2-1/2" { "½-½".to_string() } else { result.to_string() };
        m.played += 1;
        m.pgns.push(text);
        if m.tour {
            m.table.add(if a_white { i } else { j }, if a_white { j } else { i }, result);
            m.status = tv("Game {played}: {label} – {label2} {x} ({reason})", &[("played", &m.played.to_string()), ("label", &wn), ("label2", &bn), ("x", &shown), ("reason", &reason_text(reason))]);
            m.results.push(m.status.clone());
        } else {
            let a = if result == "1/2-1/2" { 0.5 } else if (result == "1-0") == a_white { 1.0 } else { 0.0 };
            m.score += a;
            if a == 1.0 { m.w += 1; } else if a == 0.0 { m.l += 1; } else { m.d += 1; }
            m.status = tv("Game {n}: {result} ({reason})", &[("n", &(m.gi + 1).to_string()), ("result", result), ("reason", &reason_text(reason))]);
            m.results.push(format!("{}. {wn} – {bn}: {shown} ({})", m.gi + 1, reason_text(reason)));
        }
        m.gi += 1;
        m.phase = Phase::Pause;
        m.until = Some(Instant::now() + Duration::from_millis(1200));
        self.changed(true);
    }

    fn match_done(&mut self) {
        let Mode::Match(mut m) = std::mem::take(&mut self.md.mode) else { return };
        for e in m.eng.iter_mut().flatten() { e.quit(); }
        self.view = View::Analysis;
        if m.played == 0 { return; }
        // the last game is among the games of the result, so the next match may take its tab
        if self.game.header("Result").is_some_and(|r| r != "*") { self.mark_clean(); }
        let pgn_text = m.pgns.join("\n\n") + "\n";
        if m.tour {
            self.md.table = Some(TourTable { names: m.names.clone(), table: m.table.clone(), played: m.played, total: m.total, stopped: m.stop, pgns: m.pgns.clone() });
            return;
        }
        let (la, lb) = (m.eng[0].as_ref().map(|e| e.label.clone()).unwrap_or_else(|| m.names[0].clone()), m.eng[1].as_ref().map(|e| e.label.clone()).unwrap_or_else(|| m.names[1].clone()));
        self.md.results_pgn = Some((t("Engine match.pgn"), pgn_text));
        self.md.msg = Some(match_done_msg(&la, &lb, m.score, m.played, (m.w, m.d, m.l), &m.results));
    }

    /// For the walk through the screens: the message after a match of ten games between two engines with long names
    pub(super) fn tour_match_done(&mut self) {
        let results: Vec<String> = (1..=10).map(|i| format!("{i}. {}  {}", if i % 2 == 1 { "rsengine 1.0.0-rc.1 – Stockfish 17.1 (UCI_Elo 2800)" } else { "Stockfish 17.1 (UCI_Elo 2800) – rsengine 1.0.0-rc.1" }, ["1-0", "½-½", "0-1"][i % 3])).collect();
        self.md.msg = Some(match_done_msg("rsengine 1.0.0-rc.1", "Stockfish 17.1 (UCI_Elo 2800)", 4.5, 10, (3, 3, 4), &results));
    }

    pub(super) fn match_tick(&mut self, ctx: &Context) {
        let Mode::Match(m) = &mut self.md.mode else { return };
        let mut outs = vec![];
        for (k, e) in m.eng.iter_mut().enumerate() { if let Some(e) = e { for o in e.poll() { outs.push((k, o)); } } }
        match m.phase {
            Phase::Starting => {
                if m.stop { self.next_pair(ctx); return; }
                if m.eng.iter().all(|e| e.as_ref().is_some_and(|x| x.ready())) { self.begin_game(); return; }
            }
            Phase::Pause => {
                if m.until.is_some_and(|u| Instant::now() >= u) {
                    m.until = None;
                    if m.stop { if m.tour { self.next_pair(ctx); } else { self.match_done(); } return; }
                    if m.gi >= m.per { if m.tour { self.next_pair(ctx); } else { self.match_done(); } return; }
                    self.begin_game();
                    return;
                }
            }
            Phase::Think => {}
        }
        for (k, o) in outs {
            match o {
                EngOut::Best { tag, best, lines } => {
                    let Mode::Match(m) = &mut self.md.mode else { return };
                    if tag != m.tag || m.phase != Phase::Think { continue; }
                    let spent = m.think.map(|t| t.elapsed().as_secs_f64() * 1000.0).unwrap_or(0.0);
                    if m.stop { m.think = None; m.running = false; if m.tour { self.next_pair(ctx); } else { self.match_done(); } return; }
                    let last = self.last_mainline();
                    let turn = self.game.node(last).pos.turn;
                    let legal = !best.is_empty() && best != "(none)" && self.game.node(last).pos.move_from_uci(&best).is_some();
                    let Mode::Match(m) = &mut self.md.mode else { return };
                    if !legal && !m.retried {
                        // after an illegal or missing move the engine is asked once more, without loss of time,
                        // before the game is decided
                        m.retried = true;
                        m.first_bad = if best.is_empty() { "no move".into() } else { best.clone() };
                        self.match_move();
                        return;
                    }
                    m.think = None;
                    m.clock[sx(turn)] -= spent;
                    if m.clock[sx(turn)] < 0.0 {
                        if super::play::only_king(&self.game.node(last).pos, turn.other()) { self.end_match_game("1/2-1/2", "time forfeit, the opponent has only a king"); }
                        else { self.end_match_game(if turn == Side::W { "0-1" } else { "1-0" }, "time forfeit"); }
                        return;
                    }
                    m.clock[sx(turn)] += m.inc;
                    if !legal {
                        let reason = if !best.is_empty() && best != "(none)" { format!("illegal move {best}") } else { "engine returned no move".to_string() };
                        let fen = self.game.node(last).pos.to_fen();
                        let note = format!("answered {}, then {}, in {fen}", m.first_bad, if best.is_empty() { "no move" } else { &best });
                        let c = &mut self.game.node_mut(last).comment;
                        if !c.is_empty() { c.push(' '); }
                        c.push_str(&note);
                        self.end_match_game(if turn == Side::W { "0-1" } else { "1-0" }, &reason);
                        return;
                    }
                    m.retried = false;
                    let follow = self.game.current == last;
                    let before = self.game.node(last).pos;
                    if let Some(n) = self.game.play_uci(&best, last) {
                        if let Mode::Match(m) = &self.md.mode { self.game.node_mut(n).clock = super::play::clk_tag(m.clock[sx(turn)]); }
                        if let Some(top) = lines.first().cloned().flatten() {
                            let w = engine::white_pov(&top, turn == Side::W);
                            let ev = match w.mate { Some(x) => Eval::Mate(x), None => Eval::Cp(w.cp.unwrap_or(0)) };
                            self.game.node_mut(n).eval = Some((ev, top.depth.unwrap_or(0)));
                        }
                        if follow { if let Some(mv) = self.game.node(n).mv { if self.s.animate { self.board.animate(&before, &mv, false, 160.0); } } self.game.go_to(n); } else { self.game.go_to(self.game.current); }
                        self.changed(true);
                    }
                    self.match_move();
                }
                EngOut::Failed { .. } => {}
                EngOut::Dead(d) => {
                    let Mode::Match(m) = &self.md.mode else { return };
                    let idx = if k == 0 { m.pair.0 } else { m.pair.1 };
                    let name = m.eng[k].as_ref().map(|e| e.label.clone()).filter(|l| !l.is_empty()).unwrap_or_else(|| if m.names[idx].is_empty() { "rsengine".into() } else { m.names[idx].clone() });
                    let (phase, tour, a_white, left) = (m.phase, m.tour, m.gi % 2 == 0, m.gi < m.per);
                    if phase == Phase::Pause && !left { return; }
                    self.show_toast(&if tour && !d.started { tv("Could not start {name}: {message}. Its games are skipped.", &[("name", &name), ("message", &crate::i18n::t_err(&d.why))]) } else { d.text(&name) }, true);
                    // The game on the board is lost for this engine. The other games of the pairing cannot be played;
                    // a tournament goes on with the next pairing.
                    if phase == Phase::Think && !matches!(&self.md.mode, Mode::Match(m) if m.stop) { self.end_match_game(if (k == 0) == a_white { "0-1" } else { "1-0" }, "The engine closed"); }
                    let Mode::Match(m) = &mut self.md.mode else { return };
                    m.gi = m.per;
                    m.running = false;
                    if phase == Phase::Starting { if tour { self.next_pair(ctx); } else { self.match_done(); } }
                    return;
                }
            }
        }
        // an engine that does not answer at all loses on time as well
        let Mode::Match(m) = &mut self.md.mode else { return };
        let (Some(turn), Some(think), Phase::Think, false) = (m.cur_turn, m.think, m.phase, m.stop) else { return };
        if m.clock[sx(turn)] - (think.elapsed().as_secs_f64() * 1000.0) < -LATE_MS {
            for e in m.eng.iter_mut().flatten() { e.stop(); }
            let last = self.last_mainline();
            if super::play::only_king(&self.game.node(last).pos, turn.other()) { self.end_match_game("1/2-1/2", "time forfeit, the opponent has only a king"); }
            else { self.end_match_game(if turn == Side::W { "0-1" } else { "1-0" }, "time forfeit"); }
        }
    }

    pub(super) fn match_act(&mut self, ctx: &Context, a: &str) {
        match a {
            "stop" => {
                let Mode::Match(m) = &mut self.md.mode else { return };
                m.stop = true;
                let tour = m.tour;
                for e in m.eng.iter_mut().flatten() { e.stop(); }
                if m.phase == Phase::Think { m.phase = Phase::Pause; m.until = Some(Instant::now()); m.running = false; m.think = None; }
                self.show_toast(&if tour { t("Stopping the tournament…") } else { t("Stopping the match…") }, false);
            }
            "opendb" => {
                if let Some((title, text)) = self.md.results_pgn.take() {
                    self.view = View::Database;
                    self.db.want_back = Some(super::database::WantBack::Match((title.clone(), text.clone())));
                    self.db_open_text(ctx, title, text);
                }
            }
            _ => {}
        }
    }

    pub(super) fn match_items(&mut self) -> Vec<PItem> {
        let Mode::Match(m) = &self.md.mode else { return vec![] };
        let thinking = match m.cur_turn { Some(Side::W) => self.game.header("White").unwrap_or("").to_string(), Some(Side::B) => self.game.header("Black").unwrap_or("").to_string(), None => String::new() };
        let op = m.opening.as_ref().map(|o| format!("  ·  {} {}", o.0, o.1)).unwrap_or_default();
        let line = if m.running { tv("{side} is thinking…{x}", &[("side", &thinking), ("x", &op)]) } else if m.phase == Phase::Starting { t("Starting…") } else { m.status.clone() };
        if m.tour {
            let top = m.table.standings().iter().take(5).map(|r| format!("{} {}", if m.names[r.0].is_empty() { tv("Engine {n}", &[("n", &(r.0 + 1).to_string())]) } else { m.names[r.0].clone() }, fmt_points(r.1))).collect::<Vec<_>>().join(" · ");
            return vec![
                PItem::Status(tv("Engine tournament · game {min}/{total}", &[("min", &(m.played + usize::from(m.running)).min(m.total).to_string()), ("total", &m.total.to_string())]), Tone::Normal),
                PItem::Para(if m.played > 0 { top } else { t("No game finished yet") }, true),
                PItem::Para(line, false),
                PItem::Buttons(vec![pbtn("match-stop", t("Stop tournament"), BtnKind::Normal).icon("stop").off(m.stop)]),
            ];
        }
        let la = m.eng[0].as_ref().map(|e| e.label.clone()).unwrap_or_default();
        let lb = m.eng[1].as_ref().map(|e| e.label.clone()).unwrap_or_default();
        vec![
            PItem::Status(tv("Engine match · game {n}/{games}", &[("n", &(m.played + usize::from(m.running)).to_string()), ("games", &m.per.to_string())]), Tone::Normal),
            PItem::Para(format!("{la} {} – {} {lb}", fmt_points(m.score), fmt_points(m.played as f64 - m.score)), true),
            PItem::Para(line, false),
            PItem::Buttons(vec![pbtn("match-stop", t("Stop match"), BtnKind::Normal).icon("stop").off(m.stop)]),
        ]
    }

    /// The final table of a tournament: place, engine, points, games, + = −, Sonneborn-Berger, and the crosstable
    pub(super) fn tour_table_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(tt) = self.md.table.clone() else { return };
        let pal = self.pal;
        let rows = tt.table.standings();
        let mut head = vec![cell("#"), lcell(t("Engine")), cell(t("Points")), cell(t("Games")), cell("+ = −"), cell(t("SB"))];
        for c in 0..rows.len() { head.push(cell((c + 1).to_string())); }
        let body_rows: Vec<Vec<Cell>> = rows.iter().enumerate().map(|(place, r)| {
            let mut v = vec![cell((place + 1).to_string()), lcell(if tt.names[r.0].is_empty() { tv("Engine {n}", &[("n", &(r.0 + 1).to_string())]) } else { tt.names[r.0].clone() }),
                Cell { text: fmt_points(r.1), left: false, bold: true }, cell(r.2.to_string()), cell(format!("{} {} {}", r.3, r.4, r.5)), cell(crate::i18n::num(r.6, 2))];
            for o in &rows { v.push(cell(if o.0 == r.0 { "×".to_string() } else if tt.table.games[r.0][o.0] > 0 { fmt_points(tt.table.cross[r.0][o.0]) } else { String::new() })); }
            v
        }).collect();
        let note = tv("{count} of {total}. Ties are split by Sonneborn-Berger. With few games per pairing the order is very uncertain.", &[("count", &tn("{n} game", "{n} games", tt.played as i64, &[])), ("total", &tt.total.to_string())]);
        let w = 860.0f32.min(full.width() - 40.0);
        let p0 = ui.painter().clone();
        let h = form::XT_HEAD_H + body_rows.len() as f32 * form::XT_ROW_H + 14.0 + form::small_para_height(&p0, &pal, w - 42.0, &note);
        let title = if tt.stopped { t("Tournament stopped") } else { t("Tournament finished") };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "tour-table", &title, w, h, &[t("Close"), t("Open games in database")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let widths = form::xt_widths(&p, &head, &body_rows);
        let th = form::paint_xt(&p, &pal, body.left(), body.top(), &widths, &head, &body_rows);
        form::small_para(&p, &pal, body.left(), body.top() + th + 14.0, body.width(), &note, None);
        if close || clicked == Some(0) { self.md.table = None; }
        if clicked == Some(1) { self.md.table = None; self.view = View::Database; let c = ui.ctx().clone(); let text = tt.pgns.join("\n\n") + "\n"; self.db.want_back = Some(super::database::WantBack::Table(tt)); self.db_open_text(&c, t("Engine tournament.pgn"), text); }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn round_robin_and_table() {
        for n in 3..8 {
            let r = round_robin(n);
            let pairs: Vec<(usize, usize)> = r.iter().flatten().copied().collect();
            assert_eq!(pairs.len(), n * (n - 1) / 2);
            for a in 0..n { for b in a + 1..n { assert!(pairs.iter().any(|&(x, y)| (x, y) == (a, b) || (x, y) == (b, a))); } }
            for round in &r { let mut seen = std::collections::HashSet::new(); for &(x, y) in round { assert!(seen.insert(x) && seen.insert(y)); } }
        }
        // four engines: three rounds of two pairings
        assert_eq!(pairings(4).iter().map(|x| x.0).collect::<Vec<_>>(), [1, 1, 2, 2, 3, 3]);
        let mut t = Table::new(3);
        t.add(0, 1, "1-0");
        t.add(1, 2, "1/2-1/2");
        t.add(2, 0, "0-1");
        let s = t.standings();
        assert_eq!(s[0].0, 0);
        assert_eq!(s[0].1, 2.0);
        assert_eq!((s[0].3, s[0].4, s[0].5), (2, 0, 0));
        assert_eq!(elo_diff(1.0, 2), "+0");
        assert!(elo_diff(1.5, 2).starts_with('+'));
    }
}

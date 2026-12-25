// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Jobs of the Tools menu that run the engine over the games of the list:
//! - Analyze games: writes evaluations ([%eval]), ?! ? ?? with the engine's line and, if wanted, rsengine's comments
//!   into the open database. The file is written when the user leaves the database.
//! - Engine conformity of a player: how often the player's moves were among the engine's first choices, compared with
//!   the opponents in the same games. The games do not change.
//! The rules for counting and annotating are in src/batch.rs. One job runs at a time, and a dialog shows its
//! progress.

use crate::anacache::Cache;
use crate::patterns::{self, Facts};
use std::collections::HashMap;
use std::time::Instant;

use egui::{Key, Pos2, Rect, Vec2};

use super::enginetest::{TestReport, TestRow};
use super::form::{self, cell, lcell, Cell};
use super::RsApp;
use crate::batch::{self, Choices, ConfRow, Found, Tally};
use crate::chess::game::{Game, NodeId};
use crate::chess::pgn;
use crate::chess::position::Color as Side;
use crate::commentary::{self as cmt, Ev};
use crate::engine::{self, Engine, Go, Info, Job};
use crate::engines as el;
use crate::gfx;
use crate::i18n::{t, tn, tv};
use crate::widgets::Kit;

const BATCH_COUNTS: [usize; 7] = [10, 25, 50, 100, 250, 500, 1000];
const CONF_COUNTS: [usize; 7] = [25, 50, 100, 250, 500, 1000, 2000];
const TIMES: [u64; 4] = [200, 500, 1000, 2000];
const TEST_TIMES: [u64; 7] = [200, 500, 1000, 2000, 5000, 10_000, 30_000];

#[derive(Default)]
pub struct Jobs {
    pub online: Option<super::online::OnlineDlg>,
    pub sync: Option<super::online::Sync>,
    pub batch_ask: Option<BatchAsk>,
    /// A finished broadcast round on its way to "Analyze games": 1 = its games are being opened, 2 = they are open
    /// and the list is still to come. Then the dialog opens.
    pub round_ask: u8,
    pub conf_ask: Option<ConfAsk>,
    pub run: Option<JobRun>,
    pub conf_report: Option<ConfReport>,
    pub test_report: Option<TestReport>,
    pub tag_ask: Option<super::tagedit::TagAsk>,
    pub book_ask: Option<super::mkbook::BookAsk>,
    pub report_scroll: f32,
}

impl Jobs {
    /// is a dialog of these jobs open? The keys of the board are then off.
    pub fn any(&self) -> bool { self.online.is_some() || self.batch_ask.is_some() || self.conf_ask.is_some() || self.run.is_some() || self.conf_report.is_some() || self.test_report.is_some() || self.book_ask.is_some() || self.tag_ask.is_some() }
}

#[derive(Clone, Debug)]
pub struct BatchAsk { test: bool, count: usize, ms: u64, marks: bool, skip: bool, words: bool, engine: String, steps: Vec<usize>, open: Option<&'static str> }

#[derive(Clone, Debug)]
pub struct ConfAsk { name: String, count: usize, ms: u64, quick: Vec<String>, steps: Vec<usize>, open: Option<&'static str>, focus: bool }

#[derive(Clone, Debug)]
pub struct ConfReport { name: String, rows: Vec<ConfRow>, total: Tally, opp: Tally, eng_name: String, ms: u64, not_in: u32, failed: u32, partial: bool }

enum Kind {
    Batch { marks: bool, skip: bool, words: bool, done: u32, skipped: u32, failed: u32, marked: u32, commented: u32, no_words: bool },
    /// Engine test: only the start position of each game
    Test { moves: (Vec<NodeId>, Vec<NodeId>), rows: Vec<TestRow>, skipped: u32 },
    Conf { name: String, total: Tally, opp: Tally, rows: Vec<ConfRow>, not_in: u32, failed: u32 },
    /// Find mistakes for training / Error report: only positions around the player's moves
    Mistakes { report: bool, names: Vec<String>, sides: Vec<Side>, puzzles: bool, rep: crate::trainlogic::ErrorReport, added: usize, analysed: u32, failed: u32,
        /// games of other players, and games that end before the first move that is looked at
        others: u32, short: u32 },
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum Phase { Rows, Start, Fetch, Search, Words, Put }

pub struct JobRun {
    kind: Kind,
    ms: u64,
    gids: Vec<Option<u32>>,
    pages: usize,
    gi: usize,
    phase: Phase,
    game: Option<Game>,
    nodes: Vec<NodeId>,
    /// the positions (indices into nodes) that are still to be searched, in this order; `k` counts through it
    order: Vec<usize>,
    /// Find mistakes / Error report: this is the first, quick pass over the game. The second one searches again only
    /// the positions around moves that looked bad.
    quick: bool,
    k: usize,
    wi: usize,
    /// the number of the question to rsengine that is not answered yet
    pub waiting: Option<u64>,
    found: HashMap<NodeId, Found>,
    choices: HashMap<NodeId, Choices>,
    side: Side,
    tag: u64,
    own: Option<Engine>,
    eng_name: String,
    t0: Instant,
    was_on: bool,
    status: String,
    detail: String,
    progress: f32,
    /// Find mistakes / Error report: the games that were looked at before, the key of this game, and whether it was there
    cache: Option<Cache>,
    cache_key: u64,
    cached: bool,
}

/// The message at the end of "Analyze games"
fn batch_summary(done: u32, min: i64, marked: u32, commented: u32, skipped: u32, failed: u32, no_words: bool) -> String {
    let mut parts = vec![if min > 0 { tn("{n} game analysed in {min} min", "{n} games analysed in {min} min", done as i64, &[("min", &min.to_string())]) } else { tn("{n} game analysed", "{n} games analysed", done as i64, &[]) }];
    if marked > 0 { parts.push(tn("{n} mistake marked", "{n} mistakes marked", marked as i64, &[])); }
    if commented > 0 { parts.push(tn("{n} comment", "{n} comments", commented as i64, &[])); }
    if skipped > 0 { parts.push(tn("{n} game skipped", "{n} games skipped", skipped as i64, &[])); }
    if failed > 0 { parts.push(tv("{failed} could not be read", &[("failed", &failed.to_string())])); }
    let mut s = format!("{}.", parts.join(", "));
    if no_words { s += &t(" This engine writes no commentary."); }
    s
}

/// Find mistakes skips the positions before this ply, which is the first four moves of each side.
const MISTAKES_FROM_PLY: usize = 8;
/// A move that lost this much win chance in the quick pass is searched again with the full time.
const REFINE_LOSS: f64 = 0.03;

/// The time per position in the quick pass: a quarter of the chosen time, but at least 40 ms
fn quick_ms(ms: u64) -> u64 { (ms / 4).max(40).min(ms) }

/// The positions for the second pass: those before and after every move by the player that lost some win chance,
/// again from the end of the game. All others keep their quick evaluation, which is enough to say that the move was
/// fine.
fn refine_order(g: &Game, nodes: &[NodeId], found: &HashMap<NodeId, Found>, kind: &Kind) -> Vec<usize> {
    let Kind::Mistakes { sides, .. } = kind else { return vec![] };
    let mut want = vec![false; nodes.len()];
    for i in 1..nodes.len() {
        let mover = g.node(nodes[i - 1]).pos.turn;
        if !sides.contains(&mover) { continue; }
        let (Some(a), Some(b)) = (found.get(&nodes[i - 1]), found.get(&nodes[i])) else { continue };
        let (wb, wa) = (a.ev.win(), b.ev.win());
        let loss = if mover == Side::W { wb - wa } else { wa - wb };
        if loss >= REFINE_LOSS { want[i - 1] = true; want[i] = true; }
    }
    // a position with a fixed result (mate on the board, or the last one of the game) needs no second search
    (0..nodes.len()).rev().filter(|&i| want[i] && batch::outcome_ev(g, nodes[i]).is_none()).collect()
}

fn steps_for(counts: &[usize], n: usize) -> Vec<usize> {
    let mut s: Vec<usize> = counts.iter().copied().filter(|&c| c < n).collect();
    s.push(n.min(*counts.last().unwrap()));
    s
}
fn count_opts(steps: &[usize], n: usize) -> Vec<(String, String)> {
    steps.iter().map(|&c| (c.to_string(), if c == n { tv("All {count} of the list", &[("count", &tn("{n} game", "{n} games", n as i64, &[]))]) } else { tv("First {n} games of the list", &[("n", &c.to_string())]) })).collect()
}
fn time_opts(times: &[u64]) -> Vec<(String, String)> { times.iter().map(|&v| (v.to_string(), tv("{t} per position", &[("t", &crate::i18n::seconds(v))]))).collect() }
fn label_of(opts: &[(String, String)], v: &str) -> String { opts.iter().find(|o| o.0 == v).map(|o| o.1.clone()).unwrap_or_default() }
/// Why no game of a report could be used: `others` have another player, `short` are over too early, `failed` cannot be read
fn nothing_analysed(all: u32, name: &str, others: u32, short: u32, failed: u32) -> String {
    if others == all { return tv("No games of “{name}” among the first {count} of the list", &[("name", name), ("count", &tn("{n} game", "{n} games", all as i64, &[]))]); }
    let mut why = vec![];
    if others > 0 { why.push(tn("{n} game without “{name}”", "{n} games without “{name}”", others as i64, &[("name", name)])); }
    if short > 0 { why.push(tn("{n} game ends before move 5", "{n} games end before move 5", short as i64, &[])); }
    if failed > 0 { why.push(tn("{n} game cannot be read", "{n} games cannot be read", failed as i64, &[])); }
    if why.is_empty() { t("No games could be analysed") } else { tv("No games could be analysed: {reasons}", &[("reasons", &why.join(", "))]) }
}

fn duration(min: u64) -> String { if min < 60 { tn("{n} minute", "{n} minutes", min as i64, &[]) } else { tv("{n} hours", &[("n", &crate::i18n::num(min as f64 / 60.0, 1))]) } }
fn short_name(n: &str) -> String { match n.rfind(" (") { Some(i) if n.ends_with(')') => n[..i].trim_end().to_string(), _ => n.trim().to_string() } }

impl JobRun {
    /// Is the main engine working on a position for this job?
    pub fn searches(&self) -> bool { self.own.is_none() && self.tag != 0 }
}

impl RsApp {
    // ------------------------------------------------------------------ dialogs that start a job

    pub(super) fn open_batch_ask(&mut self) {
        if self.db.view == 0 { self.show_toast(&t("Open a database first"), false); return; }
        if self.long_job() { self.show_toast(&t("An analysis is already running"), false); return; }
        let saved: serde_json::Value = serde_json::from_str(self.store.get("rs.batch.v1").unwrap_or("{}")).unwrap_or_default();
        let n = self.db.view;
        let steps = steps_for(&BATCH_COUNTS, n);
        let sc = saved["count"].as_u64().map(|x| x as usize);
        let count = match sc { Some(c) if steps.contains(&c) => c, _ => steps.iter().copied().find(|&c| c >= 25).unwrap_or(*steps.last().unwrap()) };
        let ms = saved["ms"].as_u64().filter(|m| TIMES.contains(m)).unwrap_or(500);
        let engine = self.engine_jobs().get("batch").cloned().unwrap_or_else(|| el::BUILTIN.to_string());
        self.jobs.batch_ask = Some(BatchAsk { test: false, count, ms, marks: saved["marks"].as_bool().unwrap_or(true), skip: saved["skip"].as_bool().unwrap_or(true),
            words: saved["words"].as_bool().unwrap_or(false), engine, steps, open: None });
    }

    /// The dialog "Engine test" is the one of "Analyze games" without its options.
    pub(super) fn open_test_ask(&mut self) {
        self.open_batch_ask();
        let Some(a) = self.jobs.batch_ask.as_mut() else { return };
        let saved: serde_json::Value = serde_json::from_str(self.store.get("rs.enginetest.v1").unwrap_or("{}")).unwrap_or_default();
        a.test = true;
        a.words = false;
        a.ms = saved["ms"].as_u64().filter(|m| TEST_TIMES.contains(m)).unwrap_or(1000);
        a.count = saved["count"].as_u64().map(|c| c as usize).filter(|c| a.steps.contains(c)).unwrap_or(*a.steps.last().unwrap());
        if let Some(e) = saved["engine"].as_str() { a.engine = e.to_string(); }
    }

    pub(super) fn open_conf_ask(&mut self) {
        if self.db.view == 0 { self.show_toast(&t("Open a database first"), false); return; }
        if self.long_job() { self.show_toast(&t("An analysis is already running"), false); return; }
        let saved: serde_json::Value = serde_json::from_str(self.store.get("rs.conformity.v1").unwrap_or("{}")).unwrap_or_default();
        let n = self.db.view;
        let steps = steps_for(&CONF_COUNTS, n);
        let sc = saved["count"].as_u64().map(|x| x as usize);
        let count = match sc { Some(c) if steps.contains(&c) => c, _ => steps.iter().copied().find(|&c| c >= 50).unwrap_or(*steps.last().unwrap()) };
        let ms = saved["ms"].as_u64().filter(|m| TIMES.contains(m)).unwrap_or(500);
        let sel = self.db.selected.and_then(|i| self.db.rows.get(&i));
        let quick: Vec<String> = sel.map(|r| vec![r.white().to_string(), r.black().to_string()]).unwrap_or_default().into_iter().filter(|x| !x.is_empty() && x != "?").collect();
        let mask_name = self.mask_player();
        let name = if !mask_name.is_empty() { mask_name } else { saved["name"].as_str().unwrap_or("").to_string() };
        self.jobs.conf_ask = Some(ConfAsk { name, count, ms, quick, steps, open: None, focus: true });
    }

    /// The dialog "Analyze games": which games, engine time, engine, three options, and the estimated duration
    pub(super) fn batch_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.jobs.batch_ask.take() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 460.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let col = ((iw - 16.0) / 2.0).floor();
        let list = self.engine_list();
        let n = a.count.min(self.db.view) as u64;
        let min = (n * 80 * a.ms).div_ceil(60000);
        let est = format!("{} {} {}", t("Uses the current filter and sort."),
            tn("Roughly {time} for {n} game of 40 moves.", "Roughly {time} for {n} games of 40 moves.", n as i64, &[("time", &duration(min))]),
            t("Your own comments and symbols are kept."));
        // a list in memory has no file that could change
        let est = if a.test { format!("{} {} {}", t("The engine gets the start position of each game and has to find the first move, or the moves marked with ! when there are any. A move marked with ? is wrong."), t("Uses the current filter and sort."), tv("At most {time}.", &[("time", &duration((n * a.ms).div_ceil(60000)))])) }
            else if self.db_can_save() { format!("{est} {}", t("The changes are written to the file when you leave the database.")) } else { est };
        let checks = if a.test { vec![] } else { vec![t("Mark mistakes (?! ? ??) and add the engine’s line"), t("Skip games that were already analysed"), t("Write rsengine’s commentary for every move (slower)")] };
        let times = time_opts(if a.test { &TEST_TIMES } else { &TIMES });
        let grid_rows = if list.is_empty() { 1.0 } else { 2.0 };
        let checks_h: f32 = checks.iter().map(|c| form::check_height(&p0, &pal, c, iw)).sum::<f32>();
        let body_h = grid_rows * form::FIELD_H + (grid_rows - 1.0) * 14.0 + 12.0 + checks_h + checks.len() as f32 * 8.0 + form::small_para_height(&p0, &pal, iw, &est);
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "batch-ask", &(if a.test { t("Engine test") } else { t("Analyze games") }), w, body_h, &[t("Cancel"), t("Start")]);
        if close && a.open.is_some() { close = false; a.open = None; }
        let p = ui.painter().clone().with_layer_id(layer);
        let counts = count_opts(&a.steps, self.db.view);
        let engines: Vec<(String, String)> = el::choices(&list, false);
        let mut svg = std::mem::take(&mut self.svg);
        let mut anchors: HashMap<&'static str, Rect> = HashMap::new();
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            if a.open.is_some() { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            let (c1, r1) = form::select_field(&mut kit, &p, x, y, col, "batch-count", &t("Games"), &label_of(&counts, &a.count.to_string()), a.open == Some("count"));
            let (c2, r2) = form::select_field(&mut kit, &p, x + col + 16.0, y, col, "batch-time", &t("Engine time"), &label_of(&times, &a.ms.to_string()), a.open == Some("time"));
            anchors.insert("count", r1); anchors.insert("time", r2);
            if c1 { a.open = Some("count"); }
            if c2 { a.open = Some("time"); }
            y += form::FIELD_H;
            if !list.is_empty() {
                y += 14.0;
                let (c3, r3) = form::select_field(&mut kit, &p, x, y, col, "batch-engine", &t("Engine"), &label_of(&engines, &a.engine), a.open == Some("engine"));
                anchors.insert("engine", r3);
                if c3 { a.open = Some("engine"); }
                y += form::FIELD_H;
            }
            y += 12.0;
            let vals = [a.marks, a.skip, a.words];
            let mut flip = [false; 3];
            for (i, c) in checks.iter().enumerate() {
                let (cl, h) = form::check(&mut kit, &p, x, y, iw, &format!("batch-c{i}"), c, vals[i]);
                flip[i] = cl;
                y += h + 8.0;
            }
            if flip[0] { a.marks = !a.marks; }
            if flip[1] { a.skip = !a.skip; }
            if flip[2] { a.words = !a.words; }
            form::small_para(&p, &pal, x, y, iw, &est, None);
        }
        self.svg = svg;
        if let Some(which) = a.open {
            let (opts, cur) = match which { "count" => (counts.clone(), a.count.to_string()), "time" => (times.clone(), a.ms.to_string()), _ => (engines.clone(), a.engine.clone()) };
            let mut shut = false;
            if let Some(v) = form::select_popup(ui, full, &pal, anchors[which], &opts, &cur, "batch-pop", &mut shut) {
                match which { "count" => a.count = v.parse().unwrap_or(a.count), "time" => a.ms = v.parse().unwrap_or(a.ms), _ => a.engine = v }
            }
            if shut { a.open = None; }
        }
        let enter = a.open.is_none() && ui.ctx().input(|i| i.key_pressed(Key::Enter));
        if clicked == Some(1) || enter {
            if a.test { let v = serde_json::json!({ "count": a.count, "ms": a.ms, "engine": a.engine }); self.store.set("rs.enginetest.v1", &v.to_string()); let c = ui.ctx().clone(); self.start_batch(&c, &a); return; }
            let v = serde_json::json!({ "count": a.count, "ms": a.ms, "marks": a.marks, "skip": a.skip, "words": a.words });
            self.store.set("rs.batch.v1", &v.to_string());
            if !list.is_empty() { self.set_job("batch", &a.engine.clone()); }
            let c = ui.ctx().clone();
            self.start_batch(&c, &a);
            return;
        }
        self.jobs.batch_ask = if close || clicked == Some(0) { None } else { Some(a) };
    }

    /// The dialog "Engine conformity": the player (with buttons for the two names of the selected game), which games,
    /// engine time, the rules for counting, and the estimated duration
    pub(super) fn conf_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.jobs.conf_ask.take() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 460.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let col = ((iw - 16.0) / 2.0).floor();
        let n = a.count.min(self.db.view) as u64;
        let min = (n * 64 * a.ms).div_ceil(60000);
        let est = format!("{} {} {}", t("Uses the current filter and sort; games without this player are skipped."), tv("At most {time}.", &[("time", &duration(min))]), t("The games are not changed."));
        let rules = tv("Counted: moves from move {FROM_MOVE} on, except forced moves (only one legal move) and positions already decided (±{n} or more). The engine looks at its first {LINES} choices in every position.",
            &[("FROM_MOVE", &batch::FROM_MOVE.to_string()), ("n", &(batch::DECIDED_CP / 100).to_string()), ("LINES", &batch::LINES.to_string())]);
        let quick_h = if a.quick.is_empty() { 0.0 } else { 8.0 + 28.0 };
        let body_h = form::FIELD_H + quick_h + 14.0 + form::FIELD_H + 12.0 + form::small_para_height(&p0, &pal, iw, &rules) + 10.0 + form::small_para_height(&p0, &pal, iw, &est);
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "conf-ask", &t("Engine conformity"), w, body_h, &[t("Cancel"), t("Start")]);
        if close && a.open.is_some() { close = false; a.open = None; }
        let p = ui.painter().clone().with_layer_id(layer);
        let counts = count_opts(&a.steps, self.db.view);
        let mut svg = std::mem::take(&mut self.svg);
        let mut anchors: HashMap<&'static str, Rect> = HashMap::new();
        let enter;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            if a.open.is_some() { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            let top = form::label(&p, &pal, x, y, &t("Player"));
            let r = Rect::from_min_size(Pos2::new(x, top), Vec2::new(iw, 32.0));
            enter = form::text_field(&mut kit, &p, r, "conf-name", &mut a.name, &t("Player name, e.g. Carlsen"), 80, std::mem::take(&mut a.focus));
            y += form::FIELD_H;
            if !a.quick.is_empty() {
                // a button for each name of the selected game
                y += 8.0;
                let mut bx = x;
                for (i, nm) in a.quick.clone().iter().enumerate() {
                    let f = gfx::font(12.5, 500);
                    let lab = gfx::ellipsize(&p, nm, &f, col - 22.0);
                    let bw = gfx::text_width(&p, &lab, f.clone()) + 22.0;
                    let br = Rect::from_min_size(Pos2::new(bx, y), Vec2::new(bw, 28.0));
                    let resp = kit.hit(br, ("conf-quick", i), true);
                    let hov = resp.hovered();
                    gfx::box_rect(&p, br, 6.0, if hov { pal.panel3 } else { pal.panel2 }, if hov { pal.faint } else { pal.line });
                    gfx::text_center(&p, br.center(), &lab, f, pal.text);
                    if resp.clicked() { a.name = nm.clone(); }
                    bx += bw + 8.0;
                }
                y += 28.0;
            }
            y += 14.0;
            let (c1, r1) = form::select_field(&mut kit, &p, x, y, col, "conf-count", &t("Games"), &label_of(&counts, &a.count.to_string()), a.open == Some("count"));
            let (c2, r2) = form::select_field(&mut kit, &p, x + col + 16.0, y, col, "conf-time", &t("Engine time"), &label_of(&time_opts(&TIMES), &a.ms.to_string()), a.open == Some("time"));
            anchors.insert("count", r1); anchors.insert("time", r2);
            if c1 { a.open = Some("count"); }
            if c2 { a.open = Some("time"); }
            y += form::FIELD_H + 12.0;
            y += form::small_para(&p, &pal, x, y, iw, &rules, None) + 10.0;
            form::small_para(&p, &pal, x, y, iw, &est, None);
        }
        self.svg = svg;
        if let Some(which) = a.open {
            let (opts, cur) = if which == "count" { (counts.clone(), a.count.to_string()) } else { (time_opts(&TIMES), a.ms.to_string()) };
            let mut shut = false;
            if let Some(v) = form::select_popup(ui, full, &pal, anchors[which], &opts, &cur, "conf-pop", &mut shut) {
                if which == "count" { a.count = v.parse().unwrap_or(a.count); } else { a.ms = v.parse().unwrap_or(a.ms); }
            }
            if shut { a.open = None; }
        }
        if (clicked == Some(1) || (enter && a.open.is_none())) && !a.name.trim().is_empty() {
            let v = serde_json::json!({ "name": a.name.trim(), "count": a.count, "ms": a.ms });
            self.store.set("rs.conformity.v1", &v.to_string());
            let c = ui.ctx().clone();
            self.start_conf(&c, &a);
            return;
        }
        if clicked == Some(1) { a.focus = true; }
        self.jobs.conf_ask = if close || clicked == Some(0) { None } else { Some(a) };
    }

    /// For tests: starts a short batch analysis of the list, or the conformity of the first game's White player.
    pub(super) fn shot_job(&mut self, ctx: &egui::Context, batch: bool) {
        let ms = std::env::var("RSBASE_JOB_MS").ok().and_then(|v| v.parse().ok()).unwrap_or(100);
        let count = std::env::var("RSBASE_JOB_N").ok().and_then(|v| v.parse().ok()).unwrap_or(3);
        let words = std::env::var("RSBASE_JOB_WORDS").is_ok();
        if batch { self.start_batch(ctx, &BatchAsk { test: false, count, ms, marks: true, skip: false, words, engine: el::BUILTIN.into(), steps: vec![], open: None }); }
        else {
            let name = self.db.rows.get(&0).map(|r| r.white().to_string()).unwrap_or_default();
            self.start_conf(ctx, &ConfAsk { name, count, ms, quick: vec![], steps: vec![], open: None, focus: false });
        }
    }

    // ------------------------------------------------------------------ starting

    fn job_common(&mut self, ctx: &egui::Context, need_main: bool) -> Option<bool> {
        if need_main && !self.ensure_engine(ctx) { if let Some(e) = self.engine_error.clone() { self.show_toast(&e, true); } return None; }
        let was_on = self.engine_on;
        let mut ev = vec![];
        self.engine.stop(&mut ev);
        self.engine_on = false;
        self.search_node = None;
        self.lines.clear();
        Some(was_on)
    }

    fn new_run(&mut self, kind: Kind, count: usize, ms: u64, own: Option<Engine>, eng_name: String, was_on: bool) {
        let n = count.min(self.db.view);
        self.jobs.run = Some(JobRun { kind, ms, gids: vec![None; n], pages: 0, gi: 0, phase: Phase::Rows, game: None, nodes: vec![], order: vec![], quick: false, k: 0, wi: 1, waiting: None,
            found: HashMap::new(), choices: HashMap::new(), side: Side::W, tag: 0, own, eng_name, t0: Instant::now(),
            was_on, status: String::new(), detail: String::new(), progress: 0.0, cache: None, cache_key: 0, cached: false });
        // fix the list of games before the job changes them, because a filter on comments could otherwise reorder it
        let mut i = 0;
        let mut pages = 0;
        while i < n {
            let c = 2000.min(n - i);
            if self.db_job_request("rows", &[i.to_string(), c.to_string()], super::database::JobReq::Rows) { pages += 1; }
            i += c;
        }
        if pages == 0 { self.jobs.run = None; self.show_toast(&t("The database core closed; reopen the database"), true); return; }
        self.jobs.run.as_mut().unwrap().pages = pages;
    }

    fn start_batch(&mut self, ctx: &egui::Context, a: &BatchAsk) {
        let entry = if a.test { el::resolve_id(&self.engine_list(), &a.engine, &self.main_engine_path()) } else { self.job_engine("batch") }.unwrap_or_else(|| el::resolve_id(&[], el::BUILTIN, &self.main_engine_path()).unwrap());
        let use_main = entry.builtin || !self.engine_list().iter().any(|e| e.id == a.engine);
        let Some(was_on) = self.job_common(ctx, use_main || a.words) else { return };
        let mut own = None;
        let eng_name = if use_main { let n = short_name(&el::engine_label(&self.engine.name, &self.main_engine_path())); if n.is_empty() { "rsengine".into() } else { n } } else {
            let mut e = Engine::new();
            let c = ctx.clone();
            let mut opts: Vec<(String, String)> = entry.options.iter().map(|(k, v)| (k.clone(), v.clone())).collect();
            if !entry.options.contains_key("Threads") { opts.push(("Threads".into(), self.s.threads.to_string())); }
            if !entry.options.contains_key("Hash") { opts.push(("Hash".into(), self.s.hash.to_string())); }
            if let Err(m) = e.start(&entry.path, opts, move || c.request_repaint()) {
                self.show_toast(&tv("Could not start {name}: {message}", &[("name", &entry.name), ("message", &crate::i18n::t_err(&m))]), true);
                if was_on { self.engine_on = true; self.start_analysis(); }
                return;
            }
            own = Some(e);
            entry.name.clone()
        };
        let kind = if a.test { Kind::Test { moves: Default::default(), rows: vec![], skipped: 0 } } else { Kind::Batch { marks: a.marks, skip: a.skip, words: a.words, done: 0, skipped: 0, failed: 0, marked: 0, commented: 0, no_words: false } };
        self.new_run(kind, a.count, a.ms, own, eng_name, was_on);
    }

    fn start_conf(&mut self, ctx: &egui::Context, a: &ConfAsk) {
        let Some(was_on) = self.job_common(ctx, true) else { return };
        let n = short_name(&el::engine_label(&self.engine.name, &self.main_engine_path()));
        let eng_name = if n.is_empty() { "rsengine".to_string() } else { n };
        let kind = Kind::Conf { name: a.name.trim().to_string(), total: Tally::default(), opp: Tally::default(), rows: vec![], not_in: 0, failed: 0 };
        self.new_run(kind, a.count, a.ms, None, eng_name, was_on);
    }

    /// Find mistakes for training / Error report: a quick analysis of the first games of the list
    pub(super) fn start_mistakes(&mut self, ctx: &egui::Context, report: bool, count: usize, ms: u64, puzzles: bool) {
        let Some(was_on) = self.job_common(ctx, true) else { return };
        let n = short_name(&el::engine_label(&self.engine.name, &self.main_engine_path()));
        let eng_name = if n.is_empty() { "rsengine".to_string() } else { n };
        let names = self.my_names();
        let kind = Kind::Mistakes { report, names, sides: vec![], puzzles, rep: Default::default(), added: 0, analysed: 0, failed: 0, others: 0, short: 0 };
        self.new_run(kind, count, ms, None, eng_name, was_on);
        if let Some(r) = self.jobs.run.as_mut() { r.cache = Some(Cache::open(crate::settings::data_dir().join("analysis-cache.txt"))); }
    }

    // ------------------------------------------------------------------ replies of the database core

    pub(super) fn job_db_reply(&mut self, req: super::database::JobReq, rep: Result<crate::rsdb::Reply, String>) {
        use super::database::JobReq;
        let Some(r) = self.jobs.run.as_mut() else { return };
        match (req, rep) {
            (JobReq::Rows, Ok(rep)) => {
                for f in rep.rows {
                    if f.first().map(String::as_str) != Some("row") || f.len() < 3 { continue; }
                    let (Ok(vi), Ok(gid)) = (f[1].parse::<usize>(), f[2].parse::<u32>()) else { continue };
                    if let Some(s) = r.gids.get_mut(vi) { *s = Some(gid); }
                }
                r.pages -= 1;
                if r.pages == 0 {
                    r.gids.retain(|g| g.is_some());
                    if r.gids.is_empty() { self.job_finish(); self.show_toast(&t("No games to analyse"), true); return; }
                    r.phase = Phase::Start;
                }
            }
            (JobReq::Game, Ok(rep)) => {
                let text = rep.rows.iter().map(|f| f.get(1).cloned().unwrap_or_default()).collect::<Vec<_>>().join("\n");
                self.job_game_text(&text);
            }
            (JobReq::Game, Err(_)) => { self.job_game_text(""); }
            (JobReq::Put, res) => {
                if let Kind::Batch { done, failed, .. } = &mut r.kind { if res.is_ok() { *done += 1; } else { *failed += 1; } }
                r.gi += 1;
                r.phase = Phase::Start;
            }
            (JobReq::Rows, Err(e)) => { self.job_finish(); self.show_toast(&e, true); return; }
        }
        self.job_tick();
    }

    fn job_game_text(&mut self, text: &str) {
        let engine = crate::anacache::engine_id(&self.main_engine_path());
        let r = self.jobs.run.as_mut().unwrap();
        let g = pgn::parse_game(text).ok().filter(|_| !text.trim().is_empty());
        let Some(g) = g else {
            match &mut r.kind { Kind::Batch { failed, .. } | Kind::Conf { failed, .. } | Kind::Mistakes { failed, .. } => *failed += 1, Kind::Test { skipped, .. } => *skipped += 1 }
            r.gi += 1; r.phase = Phase::Start; return;
        };
        // a game that was not read to its end must not be written over the whole one
        if let (true, Kind::Batch { failed, .. }) = (g.warnings > 0, &mut r.kind) { *failed += 1; r.gi += 1; r.phase = Phase::Start; return; }
        let ml = g.mainline();
        let ok = match &mut r.kind {
            Kind::Batch { skip, skipped, .. } => { if ml.is_empty() || (*skip && batch::already_analysed(&g)) { *skipped += 1; false } else { true } }
            Kind::Test { moves, skipped, .. } => match batch::test_moves(&g) { Some(m) => { *moves = m; true } None => { *skipped += 1; false } },
            Kind::Conf { name, not_in, .. } => match batch::player_side(g.header("White").unwrap_or(""), g.header("Black").unwrap_or(""), name) {
                Some(s) if !ml.is_empty() => { r.side = s; true }
                _ => { *not_in += 1; false }
            },
            Kind::Mistakes { report, names, sides, others, short, .. } => {
                // A report about a player leaves out the games of others. The first two names are the "You" of the app.
                let anyone = !*report || names.len() <= 2;
                *sides = crate::trainlogic::sides_for(g.header("White").unwrap_or(""), g.header("Black").unwrap_or(""), names, anyone);
                if sides.is_empty() { *others += 1; } else if ml.len() <= MISTAKES_FROM_PLY { *short += 1; }
                ml.len() > MISTAKES_FROM_PLY && !sides.is_empty()
            }
        };
        if !ok { r.gi += 1; r.phase = Phase::Start; return; }
        let mut nodes = vec![g.root];
        nodes.extend(ml);
        r.detail = format!("{} – {}", g.header("White").unwrap_or("?"), g.header("Black").unwrap_or("?"));
        // Find mistakes starts with the last position, as the other jobs do, because the engine's hash table then
        // helps with the earlier ones. It searches only the positions before and after the player's moves, from move
        // 5 on, since the first moves are opening theory and almost never the mistake.
        r.order = match &r.kind {
            Kind::Mistakes { sides, .. } => (0..nodes.len()).rev().filter(|&i| {
                if i < MISTAKES_FROM_PLY { return false; }
                let before = g.node(nodes[i]).pos.turn;
                let prev = if i > 0 { Some(g.node(nodes[i - 1]).pos.turn) } else { None };
                sides.contains(&before) || prev.is_some_and(|p| sides.contains(&p))
            }).collect(),
            Kind::Test { .. } => vec![0],
            _ => (0..nodes.len()).rev().collect(),
        };
        r.quick = matches!(r.kind, Kind::Mistakes { .. });
        r.nodes = nodes;
        r.game = Some(g);
        r.k = 0;
        r.wi = 1;
        r.found.clear();
        r.choices.clear();
        r.phase = Phase::Search;
        // a game that was looked at before with this engine and this time is not searched again
        r.cached = false;
        if let (Some(c), Kind::Mistakes { sides, .. }) = (&r.cache, &r.kind) {
            let g = r.game.as_ref().unwrap();
            let moves: Vec<&str> = r.nodes.iter().map(|&n| g.node(n).uci.as_str()).collect();
            let who: String = sides.iter().map(|s| s.ch()).collect();
            r.cache_key = crate::anacache::hash(&["1", &engine, &r.ms.to_string(), &who, &g.start_fen, &moves.join(" ")]);
            if let Some(e) = c.get(r.cache_key, r.nodes.len()) {
                for (i, ev) in e.evals.iter().enumerate() { if let Some(ev) = ev { r.found.insert(r.nodes[i], Found { ev: *ev, pv: e.lines.get(&i).cloned().unwrap_or_default(), wdl: None }); } }
                (r.cached, r.quick) = (true, false);
                r.order.clear();
            }
        }
    }

    // ------------------------------------------------------------------ the job's steps

    /// Moves the job forward. Called every frame and after every answer.
    pub(super) fn job_tick(&mut self) {
        // an engine from the engine list that this job started: its events are handled here
        if let Some(e) = self.jobs.run.as_mut().and_then(|r| r.own.as_mut()) {
            let evs = e.poll();
            for ev in evs {
                match ev {
                    engine::Event::Best { tag, lines, .. } => { self.job_best(tag, &lines); }
                    engine::Event::Cancelled { tag } => self.job_cancelled(tag),
                    engine::Event::Closed(Some(m)) => { self.job_lost(m); return; }
                    engine::Event::Error(m) => { let n = self.jobs.run.as_ref().map(|r| r.eng_name.clone()).unwrap_or_default(); self.job_finish(); self.show_toast(&tv("Could not start {name}: {message}", &[("name", &n), ("message", &crate::i18n::t_err(&m))]), true); return; }
                    engine::Event::Closed(None) => { self.job_finish(); return; }
                    _ => {}
                }
            }
        }
        // the coach of a game asks the same engine between two positions of the job
        if self.md.mq_busy() && self.jobs.run.as_ref().is_some_and(|r| r.own.is_none()) { return; }
        loop {
            let Some(r) = self.jobs.run.as_mut() else { return };
            if r.tag != 0 || r.waiting.is_some() { return; }
            match r.phase {
                Phase::Rows | Phase::Fetch | Phase::Put => return,
                Phase::Start => {
                    if r.gi >= r.gids.len() { self.job_finish(); return; }
                    let gid = r.gids[r.gi].unwrap();
                    r.status = tv("Game {n} / {length}", &[("n", &(r.gi + 1).to_string()), ("length", &r.gids.len().to_string())]);
                    r.progress = r.gi as f32 / r.gids.len() as f32;
                    r.phase = Phase::Fetch;
                    if !self.db_job_request("game", &[gid.to_string()], super::database::JobReq::Game) { self.job_finish(); self.show_toast(&t("The database core closed; reopen the database"), true); }
                    return;
                }
                Phase::Search => {
                    let len = r.order.len();
                    let conf = matches!(r.kind, Kind::Conf { .. });
                    let done_game = r.k >= len || (conf && r.game.as_ref().unwrap().node(r.nodes[r.order[r.k]]).pos.fullmove < batch::FROM_MOVE);
                    if done_game {
                        if r.quick { r.quick = false; r.order = refine_order(r.game.as_ref().unwrap(), &r.nodes, &r.found, &r.kind); r.k = 0; continue; }
                        self.job_game_done();
                        continue;
                    }
                    let i = r.order[r.k];
                    let n = r.nodes[i];
                    let g = r.game.as_ref().unwrap();
                    let test = matches!(r.kind, Kind::Test { .. });
                    let step = if matches!(r.kind, Kind::Mistakes { .. }) && !r.quick { format!(" · {}", t("second look")) } else { String::new() };
                    r.detail = if test { super::enginetest::name_of(g) } else { format!("{} – {}: {}{step}", g.header("White").unwrap_or("?"), g.header("Black").unwrap_or("?"), tv("position {n} / {length}", &[("n", &(r.k + 1).to_string()), ("length", &len.to_string())])) };
                    // the bar moves with every position; the quick look at a game counts as half of it
                    let part = r.k as f32 / len as f32 * if r.quick { 0.5 } else { 1.0 };
                    r.progress = r.progress.max((r.gi as f32 + part) / r.gids.len() as f32);
                    if let Some(ev) = batch::outcome_ev(g, n) {
                        r.found.insert(n, Found { ev, pv: vec![], wdl: None });
                        r.choices.insert(n, Choices { lines: vec![], legal: 0, ev: Some(ev) });
                        r.k += 1;
                        continue;
                    }
                    // wait until the engine is ready
                    let eng_state = match &r.own { Some(e) => e.state, None => self.engine.state };
                    let running = match &r.own { Some(e) => e.running(), None => self.engine.running() };
                    if !running { self.job_lost(t("The engine closed")); return; }
                    if eng_state == engine::State::Starting { return; }
                    let legal = g.node(n).pos.legal_moves().len();
                    let multipv = if conf { batch::LINES.min(legal).max(1) as u32 } else { 1 };
                    let moves: Vec<String> = g.path(n).iter().map(|&x| g.node(x).uci.clone()).collect();
                    let fen = g.start_fen.clone();
                    if conf { r.choices.insert(n, Choices { lines: vec![], legal, ev: None }); }
                    self.search_tag += 1;
                    let tag = self.search_tag;
                    let r = self.jobs.run.as_mut().unwrap();
                    r.tag = tag;
                    let ms = if r.quick { quick_ms(r.ms) } else { r.ms };
                    let job = Job { tag, fen, moves, go: Go::Limits(vec![("movetime", ms)]), multipv: Some(multipv), searchmoves: vec![] };
                    let mut ev = vec![];
                    // each position of a test starts from an empty memory: a second run finds no more than the first
                    if test && eng_state == engine::State::Idle { match r.own.as_mut() { Some(e) => e.send("ucinewgame"), None => self.engine.send("ucinewgame") } }
                    match r.own.as_mut() { Some(e) => e.search(job, &mut ev), None => self.engine.search(job, &mut ev) }
                    for e in ev { if let engine::Event::Cancelled { tag } = e { self.job_cancelled(tag); } }
                    return;
                }
                Phase::Words => {
                    if self.cm.busy() || self.explain.is_some() || self.comments.is_some() || self.engine.state == engine::State::Starting { return; }
                    let g = r.game.as_ref().unwrap();
                    if r.wi >= r.nodes.len() || !self.engine.running() || self.engine.no_commentary {
                        if self.engine.no_commentary { if let Kind::Batch { no_words, .. } = &mut r.kind { *no_words = true; } }
                        r.phase = Phase::Put; self.job_put(); return;
                    }
                    let (p, n) = (r.nodes[r.wi - 1], r.nodes[r.wi]);
                    if !g.node(n).comment.is_empty() { r.wi += 1; continue; }
                    let gp = if r.wi >= 2 { Some(r.nodes[r.wi - 2]) } else { None };
                    let eng: HashMap<NodeId, cmt::NodeEngine> = [p, n].iter().chain(gp.iter()).filter_map(|x| r.found.get(x).map(|f| (*x, cmt::NodeEngine { ev: f.ev, pv: f.pv.clone(), depth: 0, wdl: None, more: vec![] }))).collect();
                    let pe = r.found.get(&p).map(|f| f.pv.clone());
                    let ne = r.found.get(&n).map(|f| f.pv.clone());
                    let cmd = cmt::explain_cmd(g, p, n, pe.as_deref(), ne.as_deref(), cmt::eval_of(g, &eng, p), cmt::eval_of(g, &eng, n),
                        gp.and_then(|x| cmt::eval_of(g, &eng, x)));
                    r.waiting = Some(self.engine.command(&cmd, cmt::EXPLAIN_PREFIX, cmt::ANSWER_MS));
                    return;
                }
            }
        }
    }

    /// The engine is gone in the middle of a job. A job can take hours, so the message stays until it is closed.
    fn job_lost(&mut self, why: String) {
        let name = self.jobs.run.as_ref().map(|r| r.eng_name.clone()).unwrap_or_default();
        self.job_finish();
        self.md.msg = Some(super::modes::Msg { key: "job-lost", title: t("Analyze games"), paras: vec![(format!("{name}: {why}"), false)], buttons: vec![(t("Close"), String::new())], width: 460.0, close_act: String::new() });
    }

    fn job_game_done(&mut self) {
        let r = self.jobs.run.as_mut().unwrap();
        let g = r.game.as_mut().unwrap();
        match &mut r.kind {
            Kind::Batch { marks, marked, words, no_words, .. } => {
                batch::make_consistent(g, &r.nodes, &mut r.found);
                *marked += batch::annotate(g, &r.nodes, &r.found, &r.eng_name, *marks).0;
                if *words && !*no_words { r.phase = Phase::Words; r.wi = 1; } else { r.phase = Phase::Put; self.job_put(); }
            }
            Kind::Mistakes { report, sides, puzzles, rep, added, analysed, short, .. } => {
                use crate::trainlogic as tl;
                let nodes = r.nodes.clone();
                let clocks: Vec<Option<f64>> = nodes[1..].iter().map(|&n| tl::clock_seconds(&g.node(n).clock)).collect();
                let tc = tl::time_control_of(g.header("TimeControl").unwrap_or(""), &clocks);
                let spent = tl::move_times(&clocks, tc.map(|x| x.0), tc.map(|x| x.1).unwrap_or(0.0));
                let mut entry = crate::anacache::Entry { evals: nodes.iter().map(|x| r.found.get(x).map(|f| f.ev)).collect(), ..Default::default() };
                let mut recs = vec![];
                for i in 1..nodes.len() {
                    let (p, nd) = (nodes[i - 1], nodes[i]);
                    let mover = g.node(p).pos.turn;
                    if !sides.contains(&mover) { continue; }
                    let (Some(fp), Some(fnd)) = (r.found.get(&p), r.found.get(&nd)) else { continue };
                    let (wb, wa) = (fp.ev.win(), fnd.ev.win());
                    let loss = if mover == Side::W { wb - wa } else { wa - wb };
                    let pp = g.node(p).pos;
                    let phase = tl::phase_of(&pp);
                    let error = loss >= crate::review::LOSS_MISTAKE;
                    if error { for (k, f) in [(i - 1, fp), (i, fnd)] { entry.lines.insert(k, f.pv.clone()); } }
                    let facts = Facts {
                        kind: if error { patterns::kind_of(&pp, &g.node(nd).uci, &fp.pv, &fnd.pv, fp.ev, fnd.ev) } else { "" },
                        ending: if phase == "endgame" { patterns::ending_of(&pp) } else { "" },
                        fast: patterns::too_fast(spent[i - 1], clocks[i - 1], tc),
                    };
                    recs.push(tl::MoveRec { fen: pp.to_fen(), mover, uci: g.node(nd).uci.clone(), san: g.node(nd).san.clone(), loss, best: fp.pv.clone(), move_no: pp.fullmove, ply: i,
                        win_before: if mover == Side::W { wb } else { 1.0 - wb }, phase, clock: g.node(nd).clock.clone(), facts });
                }
                if let (false, Some(c)) = (r.cached, r.cache.as_mut()) { c.put(r.cache_key, &entry); }
                *analysed += 1;
                if recs.is_empty() { *short += 1; }
                let gid = r.gids[r.gi].unwrap_or(0);
                if *report && !recs.is_empty() {
                    let evals: Vec<Option<Ev>> = nodes.iter().map(|x| r.found.get(x).map(|f| f.ev)).collect();
                    let (aw, ab) = crate::review::game_accuracy(&evals, g.node(g.root).pos.turn);
                    let own = if sides.len() == 1 { if sides[0] == Side::W { aw } else { ab } } else { match (aw, ab) { (Some(a), Some(b)) => Some((a + b) / 2.0), (a, b) => a.or(b) } };
                    let last = nodes[(nodes.len() - 1).min(30)];
                    let op = crate::eco::classify_node(g, last).map(|o| (o.eco, o.name));
                    rep.add_game(g.header("White").unwrap_or("?"), g.header("Black").unwrap_or("?"), op, own, gid, &recs);
                    if let [side] = sides[..] {
                        let h = |k: &str| g.header(k).unwrap_or("");
                        let date = if crate::progress::full_date(h("Date")).is_empty() { h("UTCDate") } else { h("Date") };
                        rep.add_played(side == Side::W, date, h("UTCTime"), h("Result"));
                    }
                }
                let pz: Vec<tl::MoveRec> = recs.into_iter().filter(|x| x.ply > 10).collect();
                let list = if *puzzles { tl::extract_puzzles(&pz, &g.headers, sides, tl::now_ms()) } else { vec![] };
                let _ = added;
                r.gi += 1;
                r.phase = Phase::Start;
                if !list.is_empty() {
                    let n = self.add_puzzles(list);
                    if let Some(JobRun { kind: Kind::Mistakes { added, .. }, .. }) = self.jobs.run.as_mut() { *added += n; }
                }
            }
            Kind::Test { moves, rows, skipped } => {
                let found = r.found.get(&g.root).cloned();
                let pos = &g.node(g.root).pos;
                let played = found.as_ref().and_then(|f| f.pv.first()).cloned().unwrap_or_default();
                let san = |uci: &str| pos.legal_moves().iter().find(|m| pos.to_uci(m) == uci).map(|m| pos.to_san(m)).unwrap_or_else(|| uci.to_string());
                let list = |v: &[NodeId], sign: &str| v.iter().map(|&n| format!("{}{sign}", g.node(n).san)).collect::<Vec<_>>().join(", ");
                let want = if moves.0.is_empty() { list(&moves.1, "?") } else { list(&moves.0, "") };
                let name = super::enginetest::name_of(g);
                match found.filter(|_| !played.is_empty()) {
                    Some(f) => rows.push(TestRow { gid: r.gids[r.gi].unwrap_or(0), name, want, got: san(&played), ev: f.ev, ok: batch::test_solved(g, moves, &played) }),
                    None => *skipped += 1,   // the game is over in this position
                }
                r.gi += 1;
                r.phase = Phase::Start;
            }
            Kind::Conf { total, opp, rows, .. } => {
                let (me, them) = batch::tally_game(g, &r.nodes, r.side, &r.choices);
                total.merge(&me);
                opp.merge(&them);
                let h = |k: &str, d: &str| g.header(k).unwrap_or(d).to_string();
                rows.push(ConfRow { date: h("Date", "?"), white: h("White", "?"), black: h("Black", "?"), result: h("Result", "*"), side: r.side, s: me });
                r.gi += 1;
                r.phase = Phase::Start;
            }
        }
    }

    /// Writes the annotated game over its old version in the open database.
    fn job_put(&mut self) {
        let r = self.jobs.run.as_mut().unwrap();
        let mut g = r.game.take().unwrap();
        batch::write_evals(&mut g, &r.found);
        batch::sign_game(&mut g, &r.eng_name);
        let gid = r.gids[r.gi].unwrap();
        let text = pgn::write_pgn(&g, true, true);
        if !self.db_put_job(&text, gid) { self.job_finish(); self.show_toast(&t("The database core closed; reopen the database"), true); }
    }

    /// A search of the job has ended, in the main engine or in the job's own one.
    pub(super) fn job_best(&mut self, tag: u64, lines: &[Option<Info>]) -> bool {
        let Some(r) = self.jobs.run.as_mut() else { return false };
        if r.tag != tag || tag == 0 { return false; }
        r.tag = 0;
        let n = r.nodes[r.order[r.k]];
        let g = r.game.as_ref().unwrap();
        let white = g.node(n).pos.turn == Side::W;
        let ok: Vec<&Info> = lines.iter().flatten().filter(|l| !l.pv.is_empty()).collect();
        if let Some(top) = lines.first().cloned().flatten() {
            let w = engine::white_pov(&top, white);
            r.found.insert(n, Found { ev: Ev { cp: w.cp, mate: w.mate }, pv: top.pv.clone(), wdl: w.wdl });
        }
        if let Some(c) = r.choices.get_mut(&n) {
            c.lines = ok.iter().map(|l| { let w = engine::white_pov(l, white); (l.pv[0].clone(), Ev { cp: w.cp, mate: w.mate }) }).collect();
            c.ev = c.lines.first().map(|x| x.1);
        }
        r.k += 1;
        self.job_tick();
        true
    }

    /// The engine was restarted during this search
    pub(super) fn job_again(&mut self, tag: u64) { if let Some(r) = self.jobs.run.as_mut().filter(|r| r.tag == tag && r.own.is_none()) { r.tag = 0; } }

    pub(super) fn job_cancelled(&mut self, tag: u64) {
        let Some(r) = self.jobs.run.as_ref().filter(|r| r.tag == tag && tag != 0) else { return };
        match &r.own {
            // job_tick gets the reason next, and ends the job
            Some(e) if !e.running() => {}
            None if !self.engine.running() => self.job_lost(t("The engine closed")),
            _ => self.job_finish(),
        }
    }

    /// rsengine's comment on a move of the batch job
    pub(super) fn job_answer(&mut self, id: u64, prefix: &str, text: Option<String>) -> bool {
        let Some(r) = self.jobs.run.as_mut() else { return false };
        if r.waiting != Some(id) || prefix != cmt::EXPLAIN_PREFIX || r.phase != Phase::Words { return false; }
        r.waiting = None;
        match text {
            None => { if let Kind::Batch { no_words, .. } = &mut r.kind { *no_words = true; } r.phase = Phase::Put; self.job_put(); }
            Some(s) => {
                let n = r.nodes[r.wi];
                r.wi += 1;
                if !s.is_empty() { r.game.as_mut().unwrap().node_mut(n).comment = crate::i18n::stops(s); if let Kind::Batch { commented, .. } = &mut r.kind { *commented += 1; } }
                self.job_tick();
            }
        }
        true
    }

    fn job_stop(&mut self) {
        let Some(r) = self.jobs.run.as_mut() else { return };
        if let Kind::Conf { .. } = r.kind { r.game = None; }
        self.job_finish();
    }

    /// Another list is open, in which the numbers of the job's games belong to other games.
    pub(super) fn job_other_list(&mut self) {
        let Some(r) = &self.jobs.run else { return };
        let batch = matches!(r.kind, Kind::Batch { .. });
        self.job_finish();
        self.show_toast(&t(if batch { "Another database was opened; the analysis stopped" } else { "Another database was opened; the count stopped" }), true);
    }

    /// Ends the job: stops the engine's search, reads the list again and shows the summary or the report.
    pub(super) fn job_finish(&mut self) {
        let Some(mut r) = self.jobs.run.take() else { return };
        // an answer that is still on its way must not reach the next job
        self.db_job_forget();
        let mut ev = vec![];
        if let Some(mut e) = r.own.take() { e.quit(); } else if r.tag != 0 { self.engine.stop(&mut ev); }
        let secs = r.t0.elapsed().as_secs();
        let partial = r.gi < r.gids.len();
        match r.kind {
            Kind::Batch { done, skipped, failed, marked, commented, no_words, .. } => {
                if done > 0 { self.db.tree_ready = false; self.db_apply_filter(); }
                // for tests: write the analysed games to a file
                if done > 0 { if let Ok(p) = std::env::var("RSBASE_JOB_EXPORT") { self.db_export_request(p); } }
                let min = ((secs as f64) / 60.0).round() as i64;
                let s = batch_summary(done, min, marked, commented, skipped, failed, no_words);
                if !r.gids.is_empty() { self.show_toast(&s, false); }
            }
            Kind::Mistakes { report, rep, added, analysed, names, failed, others, short, .. } => {
                if analysed == 0 || (report && rep.games == 0) {
                    if partial { self.show_toast(&t("Stopped before the first game was done"), false); }
                    else if !r.gids.is_empty() { self.show_toast(&nothing_analysed(r.gids.len() as u32, &names[2..].join(", "), others, short, failed), true); }
                } else if report {
                    self.md.tr.er = Some(super::training::ErDlg::new(rep, added));
                } else {
                    self.show_toast(&tn("{n} game analyzed, {puzzles}", "{n} games analyzed, {puzzles}", analysed as i64, &[("puzzles", &tn("{n} new puzzle", "{n} new puzzles", added as i64, &[]))]), false);
                    if added > 0 { if r.was_on { self.engine_on = false; } let c = self.ctx.clone(); if let Some(c) = c { self.start_training(&c, None); } return; }
                }
            }
            Kind::Test { rows, skipped, .. } => {
                if !rows.is_empty() { self.jobs.report_scroll = 0.0; self.jobs.test_report = Some(TestReport { rows, eng_name: r.eng_name.clone(), ms: r.ms, skipped, partial }); }
                else if !r.gids.is_empty() { self.show_toast(&t(if partial { "Stopped before the first game was done" } else { "No game of the list has a first move to find" }), !partial); }
            }
            Kind::Conf { name, total, opp, rows, not_in, failed } => {
                if rows.is_empty() {
                    if !r.gids.is_empty() {
                        if partial { self.show_toast(&t("Stopped before the first game was done"), false); }
                        else { self.show_toast(&tv("No games of “{name}” among the first {count} of the list", &[("name", &name), ("count", &tn("{n} game", "{n} games", r.gids.len() as i64, &[]))]), true); }
                    }
                } else {
                    self.jobs.report_scroll = 0.0;
                    self.jobs.conf_report = Some(ConfReport { name, rows, total, opp, eng_name: r.eng_name.clone(), ms: r.ms, not_in, failed, partial });
                }
            }
        }
        if r.was_on { self.engine_on = true; self.start_analysis(); }
    }

    // ------------------------------------------------------------------ the progress and report dialogs

    /// The dialog with the status, the progress bar and the details. Stop ends the job.
    pub(super) fn job_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(r) = &self.jobs.run else { return };
        let pal = self.pal;
        let title = match &r.kind { Kind::Batch { .. } => t("Analyzing games"), Kind::Conf { .. } => t("Engine conformity"), Kind::Test { .. } => t("Engine test"), Kind::Mistakes { report: true, .. } => t("Building the error report"), Kind::Mistakes { .. } => t("Finding mistakes") };
        let (status, detail, prog) = (if r.status.is_empty() { t("Reading the games…") } else { r.status.clone() }, r.detail.clone(), r.progress);
        let body_h = form::LH + 10.0 + 4.0 + 10.0 + 12.0 * 1.45;
        let (body, layer, clicked, _close) = self.modal_frame(ui, full, "db-job", &title, 460.0, body_h, &[t("Stop")]);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::text_in_line(&p, body.left(), body.top(), form::LH, &status, gfx::font(13.5, 400), pal.muted);
        form::progress(&p, &pal, body.left(), body.top() + form::LH + 10.0, body.width(), prog);
        let df = gfx::font(12.0, 400);
        let d = gfx::ellipsize(&p, &detail, &df, body.width());
        gfx::text_in_line(&p, body.left(), body.top() + form::LH + 24.0, 12.0 * 1.45, &d, df, pal.muted);
        // Escape and a click outside do not stop a long job; only the button does
        if clicked == Some(0) { self.job_stop(); }
        ui.ctx().request_repaint_after(std::time::Duration::from_millis(100));
    }

    /// The dialog "Engine conformity: {name}": the summary, the games, the notes and the warning
    /// For the walk through the screens: the message at the end of "Analyze games" with every part it can have
    pub(super) fn tour_batch_summary(&mut self) { let s = batch_summary(112, 47, 310, 1240, 12, 3, true); self.show_toast(&s, false); }

    /// For the walk through the screens: a running job is ended before the next stop
    pub(super) fn tour_stop_job(&mut self) { if self.jobs.run.is_some() { self.job_stop(); } self.jobs.conf_report = None; self.md.tr.er = None; }

    /// For the walk through the screens: the error report job on the first three games of the list
    pub(super) fn tour_mistakes_job(&mut self, ctx: &egui::Context) { self.start_mistakes(ctx, true, 3, 100, false); }

    /// For the walk through the screens: the conformity report of one player over four games. Names and numbers are made up.
    pub(super) fn tour_conf_report(&mut self) {
        use crate::chess::position::Color as Side;
        let tally = |moves: u32, t1: u32, t3: u32, loss: i64| crate::batch::Tally { moves, t1, t3, loss, book: 9, forced: 3, decided: 4, noeval: 0 };
        let row = |date: &str, white: &str, black: &str, result: &str, side: Side, s: crate::batch::Tally| crate::batch::ConfRow { date: date.into(), white: white.into(), black: black.into(), result: result.into(), side, s };
        let name = "Longfamilyname, Alexander".to_string();
        let rows = vec![
            row("2026.11.02", &name, "Double-Barrelled, Maxime", "1-0", Side::W, tally(31, 22, 28, 420)),
            row("2026.11.03", "Averyverylongname, Rameshbabu", &name, "1/2-1/2", Side::B, tally(44, 27, 39, 910)),
            row("2026.11.05", &name, "Samplesurname, Nodirbek", "0-1", Side::W, tally(52, 25, 41, 2380)),
            row("2026.11.06", "Placeholderov, Shakhriyar", &name, "0-1", Side::B, tally(38, 29, 35, 350)),
        ];
        let mut total = crate::batch::Tally::default();
        for r in &rows { let s = &r.s; total.moves += s.moves; total.t1 += s.t1; total.t3 += s.t3; total.loss += s.loss; total.book += s.book; total.forced += s.forced; total.decided += s.decided; }
        self.jobs.conf_report = Some(ConfReport { name, rows, total, opp: tally(160, 88, 131, 5200), eng_name: "rsengine 1.0.0-rc.1".into(), ms: 500, not_in: 2, failed: 1, partial: true });
    }

    pub(super) fn conf_report_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(rep) = self.jobs.conf_report.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 860.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let me = rep.total.summary();
        let them = rep.opp.summary();
        let settings_line = tv("{engName}, {n} s per position, {count}{x}", &[("engName", &rep.eng_name), ("n", &crate::i18n::decimal(&format!("{}", rep.ms as f64 / 1000.0))),
            ("count", &tn("{n} game", "{n} games", rep.rows.len() as i64, &[])), ("x", &if rep.partial { t(" (stopped early)") } else { String::new() })]);
        let srow = |label: &str, s: Option<(u32, f64, f64, f64)>| -> Vec<Cell> {
            vec![lcell(label), cell(s.map(|x| x.0).unwrap_or(0).to_string()), cell(batch::pct(s.map(|x| x.1))), cell(batch::pct(s.map(|x| x.2))), cell(batch::cp0(s.map(|x| x.3)))]
        };
        let shead = vec![lcell(""), cell(t("Moves")), cell(t("Engine’s 1st choice")), cell(tv("Top {LINES}", &[("LINES", &batch::LINES.to_string())])), cell(t("Avg. loss (cp)"))];
        let srows = vec![srow(&rep.name, me), srow(&t("Opponents in the same games"), them)];
        let ghead = vec![cell(t("Date")), lcell(t("White")), lcell(t("Black")), cell(t("Result")), cell(t("Moves")), cell(t("1st choice")), cell(t("Avg. loss"))];
        let grows: Vec<Vec<Cell>> = rep.rows.iter().map(|r| { let s = r.s.summary(); vec![cell(&r.date),
            Cell { text: r.white.clone(), left: true, bold: r.side == Side::W }, Cell { text: r.black.clone(), left: true, bold: r.side == Side::B },
            cell(&r.result), cell(s.map(|x| x.0).unwrap_or(0).to_string()), cell(batch::pct(s.map(|x| x.1))), cell(batch::cp0(s.map(|x| x.3)))] }).collect();
        let mut notes = vec![format!("{settings_line}{}", crate::i18n::stop()),
            tn("Not counted for {name}: {n} move before move {FROM_MOVE}, {forced} forced, {decided} in decided positions.", "Not counted for {name}: {n} moves before move {FROM_MOVE}, {forced} forced, {decided} in decided positions.", rep.total.book as i64, &[("name", &rep.name), ("FROM_MOVE", &batch::FROM_MOVE.to_string()), ("forced", &rep.total.forced.to_string()), ("decided", &rep.total.decided.to_string())])];
        if rep.not_in > 0 { notes.push(tn("{n} game of the list without this player was skipped.", "{n} games of the list without this player were skipped.", rep.not_in as i64, &[])); }
        if rep.failed > 0 { notes.push(tv("{failed} could not be read.", &[("failed", &rep.failed.to_string())])); }
        let warn = t("This is a statistic about these games, not a judgement of the player. Strong players often match the engine in simple positions, a few short or one-sided games move the numbers a lot, and a different engine or time gives different numbers.");
        let notes_h: f32 = notes.iter().chain(std::iter::once(&warn)).map(|n| form::small_para_height(&p0, &pal, iw, n) + 8.0).sum();
        let sum_h = form::XT_HEAD_H + 2.0 * form::XT_ROW_H;
        let games_h = form::XT_HEAD_H + grows.len() as f32 * form::XT_ROW_H;
        let games_max = (full.height() - 220.0).max(120.0);
        let shown_games = games_h.min(games_max);
        let body_h = sum_h + 18.0 + shown_games + 10.0 + notes_h;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "conf-report", &tv("Engine conformity: {name}", &[("name", &rep.name)]), w, body_h, &[t("Copy as text"), t("Close")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let sw = form::xt_widths(&p, &shead, &srows);
        form::paint_xt(&p, &pal, body.left(), body.top(), &sw, &shead, &srows);
        // the games scroll in an area of their own
        let gy = body.top() + sum_h + 18.0;
        let gw = form::xt_widths(&p, &ghead, &grows);
        let wrap = Rect::from_min_size(Pos2::new(body.left(), gy), Vec2::new(body.width(), shown_games.min((body.bottom() - gy - 10.0 - notes_h).max(60.0))));
        let over = (games_h - wrap.height()).max(0.0);
        if ui.rect_contains_pointer(wrap) && over > 0.0 { let d = ui.ctx().input(|i| i.smooth_scroll_delta.y); self.jobs.report_scroll = (self.jobs.report_scroll - d).clamp(0.0, over); }
        let pc = p.with_clip_rect(wrap);
        form::paint_xt(&pc, &pal, body.left(), gy - self.jobs.report_scroll, &gw, &ghead, &grows);
        let mut y = wrap.bottom() + 10.0;
        for n in &notes { y += form::small_para(&p, &pal, body.left(), y, iw, n, None) + 8.0; }
        form::small_para(&p, &pal, body.left(), y, iw, &warn, None);
        if clicked == Some(0) {
            let text = batch::report_text(&rep.name, &rep.rows, &rep.total, &rep.opp, &settings_line);
            ui.ctx().copy_text(text);
            self.show_toast(&tv("{what} copied", &[("what", &t("Report"))]), false);
        }
        if close || clicked == Some(1) { self.jobs.conf_report = None; }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::database::JobReq;

    /// A job is stopped while the core is busy, and the next one is started: the list of games that then comes for the
    /// first one is not the list of the second.
    #[test]
    fn answers_for_a_stopped_job_do_not_reach_the_next() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let run = || JobRun { kind: Kind::Conf { name: "A".into(), total: Default::default(), opp: Default::default(), rows: vec![], not_in: 0, failed: 0 }, ms: 100,
            gids: vec![None; 2], pages: 1, gi: 0, phase: Phase::Rows, game: None, nodes: vec![], order: vec![], quick: false, k: 0, wi: 1, waiting: None, found: Default::default(),
            choices: Default::default(), side: Side::W, tag: 0, own: None, eng_name: String::new(), t0: Instant::now(), was_on: false, status: String::new(),
            detail: String::new(), progress: 0.0, cache: None, cache_key: 0, cached: false };
        a.jobs.run = Some(run());
        a.db_job_pending(7, JobReq::Rows);
        a.job_stop();
        a.jobs.run = Some(run());
        let row = ["row", "0", "5"].map(String::from).to_vec();
        a.db.be.answer(7, Ok(crate::rsdb::Reply { rows: vec![row], info: vec![] }));
        a.db_pump(&egui::Context::default());
        let r = a.jobs.run.as_ref().unwrap();
        assert_eq!((r.pages, r.gids.clone()), (1, vec![None; 2]));
        // another list is open: its games have the same numbers, and the job would write into them
        a.db.last_deleted = vec![1];
        a.db.be.events.push(crate::rsdb::DbEvent::List);
        a.db_pump(&egui::Context::default());
        assert!(a.jobs.run.is_none() && a.db.last_deleted.is_empty() && a.toast.as_ref().is_some_and(|x| x.0.starts_with("Another database")), "{:?}", a.toast);
        drop(a);
    }
}

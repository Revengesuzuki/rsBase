// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! "Analyze game" and the game report. The analysis runs from the last move back to the first, checks mistakes a
//! second time, makes the evaluations consistent, finds positions with only one good move and writes the annotations.
//! Also here: the progress bar, the evaluation graph and the accuracy table in the side panel, the report, the
//! annotated PGN, the sentence about theory ("N", where the game leaves the titled players' games), and the puzzles
//! for Training made from the mistakes of the user's side.

use std::collections::{HashMap, HashSet};
use std::time::Instant;

use egui::{Color32, Context, Key, Pos2, Rect, Vec2};

use super::RsApp;
use crate::chess::game::{Eval, Game, NodeId, MOVE_NAGS};
use crate::chess::position::Color as Side;
use crate::commentary::{self as cmt, Ev, NodeEngine};
use crate::engine::{self, Go, Info, Job};
use crate::gfx;
use crate::i18n::{local_san, t, tn, tv};
use crate::review::{self, Part, Ply, LOSS_INACCURACY};
use crate::theme::{self, Palette};
use crate::trainlogic::{short_of_time, time_use, Timed};
use crate::widgets::Kit;

mod report_page;

/// The choices for the time per move (ms, label)
pub const ANALYSIS_TIMES: [(u32, &str); 3] = [(500, "Quick · 0.5 s"), (1500, "Standard · 1.5 s"), (4000, "Deep · 4 s")];
const VERIFY_FACTOR: u64 = 3;
const VERIFY_MAX: usize = 40;

/// What "Analyze game" found besides the evaluations
#[derive(Default)]
pub struct Review {
    pub great: HashSet<NodeId>,
    pub critical: HashSet<NodeId>,
    pub alt: HashMap<NodeId, (String, Ev)>,
    pub info: Option<RunInfo>,
    /// the move where the game leaves the titled players' games, and the sentence about it ("N" in the comment box)
    pub theory: HashMap<NodeId, String>,
    pub novelty: Option<NodeId>,
}

impl Review {
    /// Undo took back the nodes from `len` on; the next moves get their numbers.
    pub fn forget_from(&mut self, len: usize) {
        self.great.retain(|&n| n < len);
        self.critical.retain(|&n| n < len);
        self.alt.retain(|&n, _| n < len);
        self.theory.retain(|&n, _| n < len);
        self.novelty = self.novelty.filter(|&n| n < len);
    }
}

/// How the engine's answer to "complexity" starts (engine/src/explain/complexity.cpp)
pub const CX_PREFIX: &str = engine::SOFT_PREFIX;
/// A position with this complexity or more counts as hard. The report says how often each side kept the balance in
/// such positions.
pub const CX_HARD: u8 = 60;

/// How hard each position of the main line is: the moves for which this was asked and, for each position from the
/// start, (score 0..100, good moves, legal moves). It is not part of Review, so that a reset of the analysis does not
/// lose an answer that is still on its way.
#[derive(Default)]
/// `tension`: for each position the tension in thousandths and the attacked square through which most paths lead (see
/// complexity.cpp)
pub struct Cx { pub moves: Vec<String>, pub vals: Vec<(u8, u16, u16)>, pub tension: Vec<(u32, Option<u8>)>, pub waiting: Option<Vec<String>> }

#[derive(Clone, Debug)]
pub struct RunInfo { pub engine: String, pub ms: u64, pub verified: u32, pub seconds: u64 }

#[derive(Debug, Clone, Copy, PartialEq)]
enum Step { Back, Verify, Only, Theory, Comment, Done }

/// The analysis that is running
pub struct Run {
    nodes: Vec<NodeId>,
    ms: u64,
    verify: bool,
    step: Step,
    /// the search for which the job waits (0 = none)
    tag: u64,
    /// Back: how many plies are done; Verify / Only: index into `list`
    k: usize,
    half: u8,
    list: Vec<usize>,
    t0: Instant,
    verified: u32,
    was_on: bool,
    /// the question "theory" to the core with the titled players' games: the request, when it was sent, and the
    /// answer: the ply of the novelty (or -1), the state, the moves played there instead, the number of known plies
    th_req: Option<u64>,
    th_t0: Option<Instant>,
    th: Option<(i64, String, Vec<(String, u32)>, usize)>,
    new_puzzles: usize,
    /// an engine from the list other than rsengine, started only for this analysis
    alt: Option<Box<engine::Engine>>,
    pub eng_name: String,
    pub label: String,
    pub progress: f32,
}

/// Writes the comment on every move into the notation, either during the analysis or before an annotated PGN is
/// saved.
pub struct CommentJob { nodes: Vec<NodeId>, i: usize, /** the number of the question that is not answered yet */ pub waiting: Option<u64>, added: u32, save_after: bool }
impl CommentJob { pub fn beyond(&self, len: usize) -> bool { self.nodes.iter().any(|&n| n >= len) } }

/// What was chosen in the dialog "Analyze game"
#[derive(Clone)]
pub struct AskDialog { pub ms: u32, pub verify: bool, pub eng: String }

/// The open report and how far it is scrolled
#[derive(Clone, Default)]
pub struct ReportUi { pub scroll: f32, pub new_puzzles: usize }

/// The contents of the report: how often each label occurs per side (and for which moves), the key moments, the
/// accuracy, and the plies for the story
pub struct ReportData {
    pub kinds: [HashMap<&'static str, Vec<NodeId>>; 2],
    pub moves: [u32; 2],
    pub moments: Vec<Moment>,
    pub acc: [Option<f64>; 2],
    pub plies: Vec<(Ply, NodeId)>,
}

#[derive(Clone)]
pub struct Moment { pub p: NodeId, pub n: NodeId, pub loss: f64, pub lab: Option<(&'static str, &'static str)>, pub be: Ev, pub ae: Ev }

/// The rows of the table of move quality, which has White on one side and Black on the other
const QUALITY: [&str; 9] = ["Brilliant", "Great move", "Best move", "Excellent", "Good", "Book move", "Inaccuracy", "Mistake", "Blunder"];
/// The move numbers under the graph as (index in `nodes`, number): the first move, and then every `step` moves. A game
/// from a set-up position keeps its own numbers.
fn axis_moves(g: &Game, nodes: &[NodeId], step: u32) -> Vec<(usize, u32)> {
    let mut out: Vec<(usize, u32)> = vec![];
    for (i, &n) in nodes.iter().enumerate().skip(1) {
        let Some(p) = g.node(n).parent.map(|p| &g.node(p).pos) else { continue };
        let m = p.fullmove;
        let far = out.last().is_none_or(|&(_, last)| m - last.min(m) >= step.div_ceil(2));
        if out.is_empty() || (m % step == 0 && far) { out.push((i, m)); }
    }
    out
}

fn quality_sign(k: &str) -> &'static str { match k { "Brilliant" => "!!", "Great move" => "!", "Inaccuracy" => "?!", "Mistake" => "?", "Blunder" => "??", _ => "" } }
/// The columns of the accuracy table in the side panel
const ACC_COLS: [(&str, &str, &str); 6] = [("Brilliant", "!!", "Brilliant moves"), ("Great move", "!", "Great moves (the only good move)"), ("Best move", "★", "Best moves"),
    ("Inaccuracy", "?!", "Inaccuracies"), ("Mistake", "?", "Mistakes"), ("Blunder", "??", "Blunders")];

fn short_name(n: &str) -> String { match n.rfind(" (") { Some(i) if n.ends_with(')') => n[..i].trim_end().to_string(), _ => n.trim().to_string() } }
fn side_ix(s: Side) -> usize { if s == Side::W { 0 } else { 1 } }
const TIME_BOX_H: f32 = 64.0;
/// Seconds as "1:05" or "1:02:05"
fn hms(x: f64) -> String { let x = x.round() as u64; if x >= 3600 { format!("{}:{:02}:{:02}", x / 3600, x / 60 % 60, x % 60) } else { format!("{}:{:02}", x / 60, x % 60) } }
fn to_eval(e: Ev) -> Eval { match e.mate { Some(m) => Eval::Mate(m), None => Eval::Cp(e.cp.unwrap_or(0)) } }
fn from_eval(e: &Eval) -> Ev { match *e { Eval::Cp(c) => Ev::cp(c), Eval::Mate(m) => Ev { cp: None, mate: Some(m) } } }
fn fmt(e: Ev) -> String { engine::shown_score(e.cp, e.mate) }

/// Colours of the dots for the labels
fn dot_color(class: &str, pal: &Palette) -> Color32 {
    match class {
        "best" | "mate" => theme::rgb(0x6f, 0x9a, 0x7c), "interesting" => theme::rgb(0x8e, 0x7b, 0xab), "great" => theme::rgb(0x6f, 0x93, 0xb8), "brilliant" => theme::rgb(0x5a, 0xa3, 0xad), "book" => theme::rgb(0xa5, 0x9d, 0x91),
        "excellent" => theme::rgb(0x86, 0xa8, 0x8b), "good" => theme::rgb(0x9a, 0xa5, 0x8f),
        "inaccuracy" => theme::rgb(0xcf, 0xa2, 0x4b), "mistake" => theme::rgb(0xd0, 0x8a, 0x4f), "blunder" => theme::rgb(0xc9, 0x60, 0x4f), _ => pal.faint,
    }
}
fn label_color(class: &str, pal: &Palette) -> Option<Color32> {
    match class { "brilliant" => Some(pal.brilliant), "great" => Some(pal.great), "best" | "mate" => Some(pal.good), "interesting" => Some(pal.interesting), "inaccuracy" => Some(pal.dubious), "mistake" => Some(pal.mistake), "blunder" => Some(pal.blunder), _ => None }
}
/// Height of the strip with the time per move under the evaluation graph
const TIME_STRIP_H: f32 = 14.0;

fn graph_colors(pal: &Palette) -> (Color32, Color32) {
    if pal.dark { (theme::rgb(0xdf, 0xd9, 0xce), theme::rgb(0x2b, 0x29, 0x25)) } else { (theme::rgb(0xe9, 0xe4, 0xdb), theme::rgb(0xc3, 0xc9, 0xd0)) }
}
/// Colours of the evaluation curve: area, line, and the dot at its end
pub(super) fn course_colors(pal: &Palette) -> (Color32, Color32, Color32) {
    if pal.dark { (theme::rgba(223, 217, 206, 0.16), theme::rgb(0xcf, 0xc6, 0xb6), theme::rgb(0x35, 0x32, 0x2e)) }
    else { (theme::rgba(196, 170, 120, 0.20), theme::rgb(0xc9, 0xb8, 0x96), theme::rgb(0xff, 0xff, 0xff)) }
}

/// Fills the area between a line of points and a horizontal base with triangles. The line may cross the base.
pub(super) fn fill_to_base(p: &egui::Painter, pts: &[Pos2], base: f32, color: Color32) {
    if pts.len() < 2 { return; }
    let mut mesh = egui::Mesh::default();
    let mut quad = |a: Pos2, b: Pos2| {
        let i = mesh.vertices.len() as u32;
        for v in [a, b, Pos2::new(b.x, base), Pos2::new(a.x, base)] { mesh.colored_vertex(v, color); }
        mesh.add_triangle(i, i + 1, i + 2);
        mesh.add_triangle(i, i + 2, i + 3);
    };
    for w in pts.windows(2) {
        let (a, b) = (w[0], w[1]);
        if (a.y - base) * (b.y - base) < 0.0 {
            let f = (base - a.y) / (b.y - a.y);
            let m = Pos2::new(a.x + (b.x - a.x) * f, base);
            quad(a, m);
            quad(m, b);
        } else { quad(a, b); }
    }
    p.add(egui::Shape::mesh(mesh));
}

/// Splits "8:14/20 35:3/29 tension 0@- 12@e4" into the part about complexity and the tension of each position (empty
/// with an older engine).
fn split_tension(text: &str) -> (&str, Vec<(u32, Option<u8>)>) {
    let Some((a, b)) = text.split_once("tension") else { return (text, vec![]) };
    let v = b.split_whitespace().map_while(|x| {
        let (t, s) = x.split_once('@')?;
        Some((t.parse().ok()?, crate::chess::position::sq_from_name(s)))
    }).collect();
    (a, v)
}

pub(super) fn smooth(pts: &[Pos2]) -> Vec<Pos2> {
    let mut out = vec![];
    if pts.is_empty() { return out; }
    out.push(pts[0]);
    for w in pts.windows(2) {
        let (p0, p3) = (w[0], w[1]);
        let cx = (p0.x + p3.x) / 2.0;
        let (p1, p2) = (Pos2::new(cx, p0.y), Pos2::new(cx, p3.y));
        let steps = (((p3.x - p0.x).abs() / 2.0).ceil() as usize).clamp(2, 16);
        for s in 1..=steps {
            let t = s as f32 / steps as f32;
            let u = 1.0 - t;
            let x = u * u * u * p0.x + 3.0 * u * u * t * p1.x + 3.0 * u * t * t * p2.x + t * t * t * p3.x;
            let y = u * u * u * p0.y + 3.0 * u * u * t * p1.y + 3.0 * u * t * t * p2.y + t * t * t * p3.y;
            out.push(Pos2::new(x, y));
        }
    }
    out
}

/// The moves the titled players' games played at the novelty, most played first, from the rows "alt uci san games ..."
fn theory_alts(rows: &[Vec<String>]) -> Vec<(String, u32)> {
    rows.iter().filter(|f| f.first().map(String::as_str) == Some("alt") && f.len() > 3).map(|f| (f[2].clone(), f[3].parse().unwrap_or(0))).collect()
}

/// "9...h6 is a new move. The titled players' games went on with 9...Bb7 (5), 9...Nc6 (3)." in the interface language.
/// `lead` is the move number with its dots. The core sends a sentence of its own, but only in English.
fn novelty_text(lead: &str, san: &str, alts: &[(String, u32)]) -> String {
    let mv = |san: &str| format!("{lead}{}", local_san(san));
    if alts.is_empty() { return tv("{move} is a new move. No other of the titled players' games went on from this position.", &[("move", &mv(san))]); }
    let list = alts.iter().take(3).map(|(a, n)| format!("{} ({})", mv(a), crate::i18n::format_int(*n as i64))).collect::<Vec<_>>().join(", ");
    tv("{move} is a new move. The titled players' games went on with {list}.", &[("move", &mv(san)), ("list", &list)])
}

impl RsApp {
    /// The evaluation of a node that came from an analysis or from the PGN
    fn node_ev(&self, n: NodeId) -> Option<Ev> { self.game.node(n).eval.as_ref().map(|(e, _)| from_eval(e)) }

    fn loss_at(&self, nodes: &[NodeId], i: usize) -> f64 {
        let (p, n) = (nodes[i - 1], nodes[i]);
        let w = |x: NodeId| self.cm.engine.get(&x).and_then(|e| e.wdl);
        match (self.node_ev(p), self.node_ev(n)) { (Some(a), Some(b)) => cmt::loss_between(a, b, w(p), w(n), self.game.node(p).pos.turn), _ => 0.0 }
    }

    fn set_node_eval(&mut self, n: NodeId, ev: Ev, pv: Vec<String>, depth: u32, wdl: Option<[u32; 3]>) {
        self.game.node_mut(n).eval = Some((to_eval(ev), depth));
        self.cm.engine.insert(n, NodeEngine { ev, pv, depth, wdl, more: vec![] });
    }

    /// The analyse button stops an analysis that is running. Otherwise it opens the dialog.
    pub(super) fn analyze_game_click(&mut self) {
        if let Some(r) = &mut self.run { r.step = Step::Done; let mut ev = vec![]; self.engine.stop(&mut ev); self.finish_run(true); return; }
        if self.deep.is_some() { self.deep_click(); return; }
        if self.long_job() { self.show_toast(&t("An analysis is already running"), false); return; }
        if self.game.mainline().is_empty() { self.show_toast(&t("Enter some moves or open a game first"), false); return; }
        let ms = ANALYSIS_TIMES.iter().min_by_key(|(m, _)| (*m as i64 - self.s.analysis_ms as i64).abs()).map(|x| x.0).unwrap_or(1500);
        let eng = self.engine_jobs().get("analysis").cloned().unwrap_or_else(|| crate::engines::BUILTIN.to_string());
        self.ask = Some(AskDialog { ms, verify: self.s.analysis_verify, eng });
    }

    pub(super) fn start_run(&mut self, ctx: &Context, ms: u64, verify: bool, eng_id: &str) {
        if self.long_job() { return; }
        if !self.ensure_engine(ctx) { if let Some(e) = self.engine_error.clone() { self.show_toast(&e, true); } return; }
        // rsengine runs as the main engine. Any other engine of the list is started for this analysis only, and the
        // second engine is closed, so that nothing else uses the cores.
        let entry = crate::engines::resolve_id(&self.engine_list(), eng_id, &self.main_engine_path()).filter(|e| !e.builtin && !e.path.is_empty());
        let mut alt = None;
        let mut alt_name = String::new();
        if let Some(e) = entry {
            self.engine2_quit();
            let mut x = engine::Engine::default();
            let mut opts: Vec<(String, String)> = e.options.iter().map(|(k, v)| (k.clone(), v.clone())).collect();
            if !e.options.contains_key("Threads") { opts.push(("Threads".into(), self.s.threads.to_string())); }
            if !e.options.contains_key("Hash") { opts.push(("Hash".into(), self.s.hash.to_string())); }
            let c = ctx.clone();
            if let Err(m) = x.start(&e.path, opts, move || c.request_repaint()) { self.show_toast(&tv("Could not start {name}: {message}", &[("name", &e.name), ("message", &crate::i18n::t_err(&m))]), true); return; }
            alt_name = e.name.clone();
            alt = Some(Box::new(x));
        }
        let was_on = self.engine_on;
        let mut ev = vec![];
        self.engine.stop(&mut ev);
        self.search_node = None;
        self.lines.clear();
        self.board.cancel_anim();
        let mut nodes = vec![self.game.root];
        nodes.extend(self.game.mainline());
        let name = if alt_name.is_empty() { short_name(&self.engine.name) } else { alt_name };
        self.run = Some(Run { nodes, ms, verify, step: Step::Back, tag: 0, k: 0, half: 0, list: vec![], t0: Instant::now(), verified: 0, was_on, th_req: None, th_t0: None, th: None, new_puzzles: 0, alt,
            eng_name: if name.is_empty() { "rsengine".into() } else { name }, label: String::new(), progress: 0.0 });
        self.run_tick();
    }

    fn move_name(&self, n: NodeId) -> String {
        match self.game.node(n).parent {
            Some(p) => { let pp = &self.game.node(p).pos; format!("{}{}{}", pp.fullmove, if pp.turn == Side::W { "." } else { "..." }, local_san(&self.game.node(n).san)) }
            None => "start".into(),
        }
    }

    /// The engine of the running analysis: its own, or the main engine
    fn run_eng(&mut self) -> &mut engine::Engine {
        if self.run.as_ref().is_some_and(|r| r.alt.is_some()) { self.run.as_mut().unwrap().alt.as_deref_mut().unwrap() } else { &mut self.engine }
    }

    /// Handles the answers of the analysis's own engine. Those of the main engine come through poll_engine.
    pub(super) fn run_alt_poll(&mut self) {
        let Some(e) = self.run.as_mut().and_then(|r| r.alt.as_mut()) else { return };
        for ev in e.poll() {
            match ev {
                engine::Event::Best { tag, lines, .. } => { self.run_best(tag, &lines); }
                engine::Event::Ready => self.run_tick(),
                engine::Event::Error(m) | engine::Event::Closed(Some(m)) => { self.show_toast(&crate::i18n::t_err(&m), true); self.finish_run(true); return; }
                engine::Event::Closed(None) => { self.finish_run(true); return; }
                _ => {}
            }
            if self.run.as_ref().is_none_or(|r| r.alt.is_none()) { return; }
        }
    }

    fn run_search(&mut self, node: NodeId, ms: u64, multipv: u32) {
        self.search_tag += 1;
        let tag = self.search_tag;
        let moves: Vec<String> = self.game.path(node).iter().map(|&x| self.game.node(x).uci.clone()).collect();
        let job = Job { tag, fen: self.game.start_fen.clone(), moves, go: Go::Limits(vec![("movetime", ms)]), multipv: Some(multipv), searchmoves: vec![] };
        if let Some(r) = &mut self.run { r.tag = tag; }
        let mut ev = vec![];
        self.run_eng().search(job, &mut ev);
    }

    /// Sets the evaluation of a finished position, which needs no search. Returns false for all others.
    fn outcome_eval(&mut self, n: NodeId) -> bool {
        let Some(out) = self.game.outcome(n) else { return false };
        let cp = match out.result { "1-0" => 10000, "0-1" => -10000, _ => 0 };
        self.set_node_eval(n, Ev::cp(cp), vec![], 99, None);
        true
    }

    /// Moves the job forward: starts the next search, or does the steps that need none.
    pub(super) fn run_tick(&mut self) {
        loop {
            if self.run.as_ref().is_none_or(|r| r.tag != 0) { return; }
            if !self.run_eng().running() { self.finish_run(true); return; }
            if self.run_eng().state == engine::State::Starting { return; }
            let Some(r) = &self.run else { return };
            let (nodes, ms, verify) = (r.nodes.clone(), r.ms, r.verify);
            let len = nodes.len();
            match r.step {
                Step::Back => {
                    let k = r.k + 1;
                    if k > len { self.run.as_mut().unwrap().step = Step::Verify; self.prepare_verify(); continue; }
                    let i = len - k;
                    let label = format!("{}: {} ({} / {})", r.eng_name, self.move_name(nodes[i]), k, len);
                    let r = self.run.as_mut().unwrap();
                    r.label = label;
                    r.progress = k as f32 / len as f32 * if verify { 0.7 } else { 1.0 };
                    r.k = k;
                    if self.outcome_eval(nodes[i]) { continue; }
                    self.run_search(nodes[i], ms, 1);
                    return;
                }
                Step::Verify => {
                    let (j, half) = (r.k, r.half);
                    if j >= r.list.len() { self.consistency(); self.prepare_only(); continue; }
                    let i = r.list[j];
                    let total = r.list.len();
                    let label = tv("Double-checking {name} ({n} / {length})", &[("name", &self.move_name(nodes[i])), ("n", &(j + 1).to_string()), ("length", &total.to_string())]);
                    let r = self.run.as_mut().unwrap();
                    r.label = label;
                    r.progress = 0.7 + (j + 1) as f32 / total as f32 * 0.3;
                    // the position after the move first, because its result is then in the hash table for the
                    // position before it
                    let target = if half == 0 { nodes[i] } else { nodes[i - 1] };
                    if self.outcome_eval(target) { self.verify_done_half(); continue; }
                    self.run_search(target, ms * VERIFY_FACTOR, 1);
                    return;
                }
                Step::Only => {
                    let j = r.k;
                    if j >= r.list.len() {
                        let r = self.run.as_mut().unwrap();
                        r.step = Step::Theory;
                        r.label = t("Comparing with the titled players' games…");
                        continue;
                    }
                    let i = r.list[j];
                    let label = tv("Looking for only moves ({n} / {length})", &[("n", &(j + 1).to_string()), ("length", &r.list.len().to_string())]);
                    self.run.as_mut().unwrap().label = label;
                    self.run_search(nodes[i - 1], (ms / 2).max(150), 2);
                    return;
                }
                Step::Theory => {
                    if !self.theory_tick() { return; }
                    self.annotate();
                    continue;
                }
                Step::Comment => {
                    if self.comments.is_some() { return; }
                    self.finish_run(false);
                    return;
                }
                Step::Done => { self.finish_run(true); return; }
            }
        }
    }

    fn verify_done_half(&mut self) {
        let r = self.run.as_mut().unwrap();
        if r.half == 0 { r.half = 1; } else { r.half = 0; r.k += 1; r.verified += 1; }
    }

    /// Lists the moves to check again: mistakes, and moves that came out better than the engine's own choice.
    fn prepare_verify(&mut self) {
        let r = self.run.as_ref().unwrap();
        let nodes = r.nodes.clone();
        if !r.verify { self.consistency(); self.prepare_only(); return; }
        let mut todo: Vec<(usize, f64)> = vec![];
        for i in 1..nodes.len() {
            let loss = self.loss_at(&nodes, i);
            let top = self.cm.engine.get(&nodes[i - 1]).and_then(|e| e.pv.first()).is_some_and(|u| *u == self.game.node(nodes[i]).uci);
            if (loss >= LOSS_INACCURACY && !top) || loss <= -LOSS_INACCURACY { todo.push((i, loss.abs())); }
        }
        todo.sort_by(|a, b| b.1.partial_cmp(&a.1).unwrap_or(std::cmp::Ordering::Equal));
        let mut list: Vec<usize> = todo.into_iter().take(VERIFY_MAX).map(|x| x.0).collect();
        list.sort_by(|a, b| b.cmp(a));
        let r = self.run.as_mut().unwrap();
        r.list = list;
        r.k = 0;
        r.half = 0;
    }

    /// Works from the end of the game. The mover could have played the move, so the position before it is at least as
    /// good as the one after it.
    fn consistency(&mut self) {
        let nodes = self.run.as_ref().unwrap().nodes.clone();
        for i in (1..nodes.len()).rev() {
            let (p, n) = (nodes[i - 1], nodes[i]);
            let (Some(_), Some(ne)) = (self.node_ev(p), self.node_ev(n)) else { continue };
            if self.loss_at(&nodes, i) >= -0.01 { continue; }
            let (npv, depth, nwdl) = self.cm.engine.get(&n).map(|e| (e.pv.clone(), e.depth, e.wdl)).unwrap_or_default();
            let mut pv = vec![self.game.node(n).uci.clone()];
            pv.extend(npv);
            pv.truncate(24);
            let ne = crate::batch::one_move_earlier(ne, self.game.node(p).pos.turn);
            self.set_node_eval(p, ne, pv, depth, nwdl);
        }
    }

    /// A MultiPV 2 search for the positions where the engine's choice was played and those where the move lost
    /// ground. If there was only one good move, the move gets "!" or the position counts as critical.
    fn prepare_only(&mut self) {
        let r = self.run.as_ref().unwrap();
        let (nodes, verify) = (r.nodes.clone(), r.verify);
        let mut cands = vec![];
        for i in 1..nodes.len() {
            let (p, n) = (nodes[i - 1], nodes[i]);
            self.rev.great.remove(&n);
            self.rev.alt.remove(&p);
            self.rev.critical.remove(&p);
            if !verify { continue; }
            let pp = &self.game.node(p);
            if self.game.outcome(p).is_some() || pp.pos.legal_moves().len() < 2 { continue; }
            let top = self.cm.engine.get(&p).and_then(|e| e.pv.first()).is_some_and(|u| *u == self.game.node(n).uci);
            if !top && self.loss_at(&nodes, i) < LOSS_INACCURACY { continue; }
            // an obvious recapture is not a great move
            if top { if let (Some(pm), Some(nm)) = (pp.mv, self.game.node(n).mv) { if pm.to == nm.to && pp.pos.board[nm.to as usize] != 0 { continue; } } }
            cands.push(i);
        }
        let r = self.run.as_mut().unwrap();
        r.step = Step::Only;
        r.list = cands;
        r.k = 0;
    }

    /// Takes the result of one of the job's searches.
    pub(super) fn run_best(&mut self, tag: u64, lines: &[Option<Info>]) -> bool {
        let Some(r) = &self.run else { return false };
        if r.tag != tag || tag == 0 { return false; }
        let (step, nodes) = (r.step, r.nodes.clone());
        self.run.as_mut().unwrap().tag = 0;
        match step {
            Step::Back | Step::Verify => {
                let r = self.run.as_ref().unwrap();
                let target = if step == Step::Back { nodes[nodes.len() - r.k] } else { let i = r.list[r.k]; if r.half == 0 { nodes[i] } else { nodes[i - 1] } };
                let white = self.game.node(target).pos.turn == Side::W;
                if let Some(top) = lines.first().cloned().flatten() {
                    let w = engine::white_pov(&top, white);
                    self.set_node_eval(target, Ev { cp: w.cp, mate: w.mate }, top.pv.clone(), top.depth.unwrap_or(0), w.wdl);
                }
                if step == Step::Verify { self.verify_done_half(); }
            }
            Step::Only => {
                let i = self.run.as_ref().unwrap().list[self.run.as_ref().unwrap().k];
                let (p, n) = (nodes[i - 1], nodes[i]);
                let turn = self.game.node(p).pos.turn;
                if let (Some(Some(a)), Some(Some(b))) = (lines.first(), lines.get(1)) {
                    if !a.pv.is_empty() && !b.pv.is_empty() {
                        let wa = engine::white_pov(a, turn == Side::W);
                        let wb = engine::white_pov(b, turn == Side::W);
                        let (ea, eb) = (Ev { cp: wa.cp, mate: wa.mate }, Ev { cp: wb.cp, mate: wb.mate });
                        self.rev.alt.insert(p, (b.pv[0].clone(), eb));
                        // the second line counts only when this search has the same first choice as the main search
                        let main_first = self.cm.engine.get(&p).and_then(|e| e.pv.first().cloned());
                        if main_first.as_deref() == Some(a.pv[0].as_str()) && review::is_only_move(ea, eb, turn) {
                            self.rev.critical.insert(p);
                            if a.pv[0] == self.game.node(n).uci { self.rev.great.insert(n); }
                        }
                    }
                }
                self.run.as_mut().unwrap().k += 1;
            }
            _ => {}
        }
        self.run_tick();
        true
    }

    /// Finds out where the game leaves the titled players' games, with the core's command "theory". Returns true when
    /// this is done: there is an answer, there is no such database, or 30 s passed without an answer.
    fn theory_tick(&mut self) -> bool {
        if self.tree.gm_failed() || self.game.start_fen != crate::chess::position::START_FEN { return true; }
        if let Some(c) = self.ctx.clone() { self.gm_start_pub(&c); }
        let r = self.run.as_mut().unwrap();
        let t0 = *r.th_t0.get_or_insert_with(Instant::now);
        if t0.elapsed().as_secs() >= 30 { return true; }
        if let Some(id) = r.th_req {
            let Some(res) = self.tree.gm.take(id) else { return false };
            if let Ok(rep) = res {
                let book = rep.rows.iter().filter(|f| f.first().map(String::as_str) == Some("th")).count();
                let ply = rep.info.first().and_then(|x| x.parse::<i64>().ok()).unwrap_or(-1);
                self.run.as_mut().unwrap().th = Some((ply, rep.info.get(1).cloned().unwrap_or_default(), theory_alts(&rep.rows), book));
            }
            return true;
        }
        if !self.tree.gm_is_open() || !self.tree.gm_is_ready() { return false; }
        let nodes = self.run.as_ref().unwrap().nodes.clone();
        let moves: Vec<String> = nodes.iter().skip(1).take(80).map(|&n| self.game.node(n).uci.clone()).collect();
        if moves.is_empty() { return true; }
        let name = |k: &str| { let v = self.game.header(k).unwrap_or("").trim().to_string(); if v.is_empty() || v == "?" { "-".to_string() } else { v } };
        let (w, b) = (name("White"), name("Black"));
        let mut args: Vec<&str> = vec!["titled players' games", &w, &b, &self.game.start_fen];
        for m in &moves { args.push(m); }
        match self.tree.gm.request("theory", &args) { Some(id) => { self.run.as_mut().unwrap().th_req = Some(id); false } None => true }
    }

    /// Writes ! ?! ? ?? and the engine's line next to each mistake, makes the puzzles for Training, and then starts
    /// the comments.
    fn annotate(&mut self) {
        let r = self.run.as_ref().unwrap();
        let (nodes, eng_name, th) = (r.nodes.clone(), r.eng_name.clone(), r.th.clone());
        // theory is whichever is longer: the moves found in the titled players' games, or those in the opening book
        let book_plies = crate::eco::book_plies(&self.game, &nodes).max(th.as_ref().map(|x| x.3).unwrap_or(0)).min(nodes.len().saturating_sub(1));
        // a line of the book may end in a trap; theory stops before such a move, which gets its symbol
        let book_plies = nodes.iter().skip(1).take(book_plies).position(|&n| self.spoils(n)).unwrap_or(book_plies);
        self.rev.theory.clear();
        self.rev.novelty = None;
        // theory moves count as book moves, so they get no symbol and no puzzle
        for &n in nodes.iter().skip(1).take(book_plies) { self.gm_book.insert(n); self.gm_not.remove(&n); }
        if let Some((ply, state, alts, _)) = &th {
            if *ply > 0 && (*ply as usize) < nodes.len() {
                let nv = nodes[*ply as usize];
                if !self.game.node(nv).nags.contains(&146) { self.game.node_mut(nv).nags.push(146); }
                if state == "novelty" {
                    let pp = self.game.node(nodes[*ply as usize - 1]).pos;
                    let lead = format!("{}{}", pp.fullmove, if pp.turn == Side::W { "." } else { "..." });
                    self.rev.theory.insert(nv, novelty_text(&lead, &self.game.node(nv).san, alts));
                    self.rev.novelty = Some(nv);
                }
            }
        }
        let keep = self.game.current;
        let mut recs = vec![];
        for i in 1..nodes.len() {
            let (p, n) = (nodes[i - 1], nodes[i]);
            let Some(pe) = self.node_ev(p) else { continue };
            if self.node_ev(n).is_none() { continue; }
            if i <= book_plies { continue; } // theory: no symbol, no line and no puzzle
            let loss = self.loss_at(&nodes, i);
            let pv = self.cm.engine.get(&p).map(|e| e.pv.clone()).unwrap_or_default();
            let pp = self.game.node(p).pos;
            recs.push(crate::trainlogic::MoveRec { fen: pp.to_fen(), mover: pp.turn, uci: self.game.node(n).uci.clone(), san: self.game.node(n).san.clone(), loss, best: pv.clone(), move_no: pp.fullmove,
                ply: i, win_before: if pp.turn == crate::chess::position::Color::W { pe.win() } else { 1.0 - pe.win() }, phase: crate::trainlogic::phase_of(&pp), clock: self.game.node(n).clock.clone(), facts: Default::default() });
            let has_move_nag = self.game.node(n).nags.iter().any(|x| MOVE_NAGS.contains(x));
            if pv.first() == Some(&self.game.node(n).uci) {
                if self.rev.great.contains(&n) && !has_move_nag { self.game.node_mut(n).nags.push(1); }
                continue;
            }
            let nag = review::nag_for(loss);
            if nag == 0 { continue; }
            if !has_move_nag { self.game.node_mut(n).nags.push(nag); }
            if !pv.is_empty() && !self.game.node(p).children.iter().any(|&c| self.game.node(c).uci == pv[0]) {
                let mut at = p;
                for u in pv.iter().take(8) { match self.game.play_uci(u, at) { Some(c) => at = c, None => break } }
                if let Some(&alt) = self.game.node(p).children.last() {
                    if alt != n && self.game.node(alt).comment.is_empty() { self.game.node_mut(alt).comment = format!("{eng_name}: {}", engine::format_score(pe.cp, pe.mate)); }
                }
            }
        }
        self.game.go_to(keep);
        self.game.set_header("Annotator", &eng_name);
        let added = self.puzzles_from_analysis(&recs);
        self.run.as_mut().unwrap().new_puzzles = added;
        let r = self.run.as_mut().unwrap();
        r.step = Step::Comment;
        r.label = t("Writing commentary…");
        if self.s.commentary && self.s.commentary_in_notation && self.engine.running() && !self.engine.no_commentary {
            self.comments = Some(CommentJob { nodes: nodes[1..].to_vec(), i: 0, waiting: None, added: 0, save_after: false });
            self.comment_tick();
        }
    }

    /// Ends the job. There is no report when it was cancelled.
    fn finish_run(&mut self, cancelled: bool) {
        let Some(mut r) = self.run.take() else { return };
        if let Some(mut a) = r.alt.take() { a.quit(); }
        else if r.tag != 0 { let mut ev = vec![]; self.engine.stop(&mut ev); }
        if !cancelled {
            self.rev.info = Some(RunInfo { engine: r.eng_name.clone(), ms: r.ms, verified: r.verified, seconds: r.t0.elapsed().as_secs_f64().round() as u64 });
            self.report = Some(ReportUi { scroll: 0.0, new_puzzles: r.new_puzzles });
            self.cx_request();
            self.save_to_my_games();
        }
        self.cm.cache.clear();
        self.changed(true);
        if r.was_on && self.engine_on { self.start_analysis(); }
    }

    /// Stops the job because the engine is gone or the game was changed.
    pub(super) fn abort_run(&mut self) {
        self.comments = None;
        if self.deep.take().is_some() { let mut ev = vec![]; self.engine.stop(&mut ev); }
        if self.run.is_some() { self.finish_run(true); }
    }

    /// The engine was restarted during this search
    pub(super) fn run_again(&mut self, tag: u64) {
        let Some(r) = self.run.as_mut().filter(|r| r.tag == tag && r.alt.is_none()) else { return };
        r.tag = 0;
        if r.step == Step::Back { r.k -= 1; }   // the next step of this pass adds one
    }

    pub(super) fn run_cancelled(&mut self, tag: u64) {
        if self.run.as_ref().is_some_and(|r| r.tag == tag && tag != 0) { self.abort_run(); }
    }

    // ------------------------------------------------------------------ comments on every move

    pub(super) fn comment_tick(&mut self) {
        let Some(j) = &self.comments else { return };
        // a restarted engine gets the language first, and then the question
        if j.waiting.is_some() || self.engine.state == engine::State::Starting { return; }
        if self.cm.busy() || self.explain.is_some() { return; }
        loop {
            let j = self.comments.as_mut().unwrap();
            if j.i >= j.nodes.len() { self.comments_done(); return; }
            let n = j.nodes[j.i];
            let save_after = j.save_after;
            if !self.game.node(n).comment.is_empty() { self.comments.as_mut().unwrap().i += 1; continue; }
            if save_after {
                if self.cm.cache.contains_key(&n) {
                    let txt = cmt::shown_move_text(&self.game, &self.cm.cache, n);
                    let j = self.comments.as_mut().unwrap();
                    if !txt.is_empty() { self.game.node_mut(n).comment = txt; j.added += 1; }
                    j.i += 1;
                    continue;
                }
            }
            if !self.engine.running() || self.engine.no_commentary { self.comments_done(); return; }
            let Some(p) = self.game.node(n).parent else { self.comments.as_mut().unwrap().i += 1; continue };
            let pe = self.cm.engine.get(&p).map(|e| e.pv.clone());
            let ne = self.cm.engine.get(&n).map(|e| e.pv.clone());
            let mut cmd = cmt::explain_cmd(&self.game, p, n, pe.as_deref(), ne.as_deref(), cmt::eval_of(&self.game, &self.cm.engine, p), cmt::eval_of(&self.game, &self.cm.engine, n),
                self.game.node(p).parent.and_then(|g| cmt::eval_of(&self.game, &self.cm.engine, g)));
            if let Some(e) = self.cm.engine.get(&p) { cmd.push_str(&cmt::more_lines_arg(&e.more, self.game.node(p).pos.turn)); }
            cmd.push_str(&cmt::was_arg(&self.game, &self.cm.engine, p));
            let id = self.engine.command(&cmd, cmt::EXPLAIN_PREFIX, cmt::ANSWER_MS);
            self.comments.as_mut().unwrap().waiting = Some(id);
            return;
        }
    }

    pub(super) fn comment_answer(&mut self, id: u64, prefix: &str, text: Option<String>) -> bool {
        let Some(j) = &mut self.comments else { return false };
        if j.waiting != Some(id) || prefix != cmt::EXPLAIN_PREFIX { return false; }
        j.waiting = None;
        match text {
            None => { self.comments_done(); }
            Some(s) => {
                let n = j.nodes[j.i];
                j.i += 1;
                if !s.is_empty() { j.added += 1; self.game.node_mut(n).comment = crate::i18n::stops(s); }
                self.comment_tick();
            }
        }
        true
    }

    fn comments_done(&mut self) {
        let Some(j) = self.comments.take() else { return };
        if j.save_after { self.save_annotated_file(j.added); }
        if self.run.is_some() { self.run_tick(); }
    }

    /// Annotated PGN: adds a comment to every move and the evaluations as [%eval], then opens the dialog for saving.
    fn save_annotated(&mut self) {
        if self.comments.is_some() { return; }
        let mut nodes = vec![self.game.root];
        nodes.extend(self.game.mainline());
        self.comments = Some(CommentJob { nodes: nodes[1..].to_vec(), i: 0, waiting: None, added: 0, save_after: true });
        self.comment_tick();
    }

    fn save_annotated_file(&mut self, added: u32) {
        if self.game.header("Annotator").is_none_or(|a| a.is_empty() || a == "?") { self.game.set_header("Annotator", "rsengine"); }
        self.changed(true);
        let who: Vec<&str> = ["White", "Black"].iter().filter_map(|k| self.game.header(k)).filter(|x| !x.is_empty() && *x != "?").collect();
        let base = if who.is_empty() { "game".to_string() } else { who.join(" - ") };
        let name: String = format!("{base} (annotated).pgn").chars().map(|c| if c.is_alphanumeric() || " .-_,()".contains(c) { c } else { '_' }).collect();
        if let Some(p) = rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(&name).save_file() {
            match crate::settings::write_atomic(&p, crate::chess::pgn::write_pgn(&self.game, true, true)) {
                Ok(_) => self.show_toast(&tv("Saved with {count}", &[("count", &tn("{n} comment", "{n} comments", added as i64, &[]))]), false),
                Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &crate::i18n::io_err(&e))]), true),
            }
        }
    }

    // ------------------------------------------------------------------ the contents of the report

    pub(super) fn report_data(&self) -> ReportData {
        let mut nodes = vec![self.game.root];
        nodes.extend(self.game.mainline());
        let mut d = ReportData { kinds: [HashMap::new(), HashMap::new()], moves: [0, 0], moments: vec![], acc: [None, None], plies: vec![] };
        for i in 1..nodes.len() {
            let (p, n) = (nodes[i - 1], nodes[i]);
            let (Some(be), Some(ae)) = (cmt::eval_of(&self.game, &self.cm.engine, p), cmt::eval_of(&self.game, &self.cm.engine, n)) else { continue };
            let pp = &self.game.node(p).pos;
            let mover = pp.turn;
            let no = format!("{}{}", pp.fullmove, if mover == Side::W { "." } else { "..." });
            d.plies.push((Ply { no, san: local_san(&self.game.node(n).san), mover, be, ae }, n));
            let loss = cmt::loss_between(be, ae, cmt::wdl_of(&self.game, &self.cm.engine, p), cmt::wdl_of(&self.game, &self.cm.engine, n), mover);
            let s = side_ix(mover);
            d.moves[s] += 1;
            let mt = self.cm.cache.get(&n).is_some_and(|c| c.sac);
            let lab = cmt::label_of(&self.game, &self.cm.engine, n, self.is_book(n), mt);
            if let Some((_, k)) = lab { let k = if k == "Checkmate" { "Best move" } else { k }; d.kinds[s].entry(k).or_default().push(n); }
            let top = self.cm.engine.get(&p).and_then(|e| e.pv.first()).is_some_and(|u| *u == self.game.node(n).uci);
            if loss >= LOSS_INACCURACY && !top { d.moments.push(Moment { p, n, loss, lab, be, ae }); }
        }
        // Key moments: the loss is weighted by how sharp the position was, using the gap between the two lines of the
        // MultiPV 2 search that the analysis made for every move that lost ground.
        let weight = |m: &Moment| {
            let mover = self.game.node(m.p).pos.turn;
            let gap = self.rev.alt.get(&m.p).map(|(_, second)| {
                let (b, s) = (m.be.win(), second.win());
                if mover == Side::W { b - s } else { s - b }
            });
            review::moment_weight(m.loss, gap)
        };
        d.moments.sort_by(|a, b| weight(b).partial_cmp(&weight(a)).unwrap_or(std::cmp::Ordering::Equal));
        d.moments.truncate(review::KEY_MOMENTS);
        // Only the evaluations that are stored in the game count, and not those of the live analysis, so that the accuracy is
        // the same when the game is opened again.
        let none = HashMap::new();
        let evs: Vec<Option<Ev>> = nodes.iter().map(|&x| cmt::eval_of(&self.game, &none, x)).collect();
        let (w, b) = review::game_accuracy(&evs, self.game.node(self.game.root).pos.turn);
        let round = |v: Option<f64>| v.map(|x| (x * 10.0).round() / 10.0);
        d.acc = [round(w), round(b)];
        d
    }

    fn player_name(&self, s: usize) -> String {
        let k = if s == 0 { "White" } else { "Black" };
        match self.game.header(k) { Some(v) if !v.is_empty() && v != "?" => v.to_string(), _ => t(k) }
    }

    /// Goes to the player's next move with this label after the current one, or to the first when there is none.
    fn jump_to_next(&mut self, list: &[NodeId]) {
        if list.is_empty() { return; }
        let line = self.game.mainline();
        let at = line.iter().position(|&x| x == self.game.current);
        let idx = |n: NodeId| line.iter().position(|&x| x == n);
        let next = list.iter().copied().find(|&n| match (idx(n), at) { (Some(a), Some(b)) => a > b, (Some(_), None) => true, _ => false }).unwrap_or(list[0]);
        self.board.cancel_anim();
        self.game.go_to(next);
        self.changed(false);
    }

    // ------------------------------------------------------------------ side panel: progress, accuracy, graph

    /// The progress bar under the head of the engine panel: 22px high, margins 0 14 8
    pub(super) fn paint_progress(&self, p: &egui::Painter, inner: Rect, y: f32) -> f32 {
        let (label, progress) = match (&self.run, self.deep_progress().or_else(|| self.playout_progress())) { (Some(r), _) => (r.label.clone(), r.progress), (None, Some(d)) => d, _ => return y };
        let pal = &self.pal;
        let box_ = Rect::from_min_size(Pos2::new(inner.left() + 14.0, y), Vec2::new(inner.width() - 28.0, 22.0));
        gfx::fill_rect(p, box_, 4.0, pal.well);
        let pc = p.with_clip_rect(box_);
        let w = (box_.width() * progress.clamp(0.0, 1.0)).round();
        if w > 0.0 {
            pc.rect_filled(Rect::from_min_size(box_.min, Vec2::new(w, 22.0)), gfx::radius(4.0), pal.accent_soft);
            pc.rect_filled(Rect::from_min_max(Pos2::new(box_.left() + w - 2.0, box_.top()), Pos2::new(box_.left() + w, box_.bottom())), 0.0, pal.accent);
        }
        let label = gfx::ellipsize(p, &label, &gfx::font(12.0, 400), box_.width() - 16.0);
        gfx::text_in_line(&pc, box_.left() + 8.0, box_.top() + 1.0, 20.0, &label, gfx::font(12.0, 400), pal.text);
        y + 22.0 + 8.0
    }

    /// The heights of the accuracy table and the graph above the buttons for navigation
    pub(super) fn review_heights(&self, tall: bool) -> (f32, f32) {
        let ml = self.game.mainline();
        let times = if self.move_times_of(&ml).is_some() { TIME_STRIP_H + 3.0 } else { 0.0 };
        // without evaluations only the time of the moves can be shown
        if !ml.iter().any(|&n| self.game.node(n).eval.is_some()) { return (0.0, if times > 0.0 { times + 10.0 } else { 0.0 }); }
        let d = self.report_data();
        let strip = if d.moves[0] == 0 && d.moves[1] == 0 { 0.0 } else if tall { 4.0 + 1.0 + 6.0 + 18.0 + 2.0 + 24.0 + 2.0 + 24.0 + 6.0 + 1.0 + 6.0 } else { 5.0 + 1.0 + 4.0 + 24.0 + 4.0 + 1.0 + 6.0 };
        (strip, if tall { 58.0 } else { 46.0 } + times)
    }

    /// The seconds spent on each move of the main line, if at least half of the moves have a clock ([%clk]), together
    /// with the time control (base and increment) when it is known
    fn move_times_of(&self, ml: &[NodeId]) -> Option<(Vec<Option<f64>>, Option<(f64, f64)>, Vec<Option<f64>>)> {
        if ml.len() < 4 { return None; }
        let clocks: Vec<Option<f64>> = ml.iter().map(|&n| crate::trainlogic::clock_seconds(&self.game.node(n).clock)).collect();
        if clocks.iter().filter(|c| c.is_some()).count() * 2 < clocks.len() { return None; }
        let tc = crate::trainlogic::time_control_of(self.game.header("TimeControl").unwrap_or(""), &clocks);
        let times = crate::trainlogic::move_times(&clocks, tc.map(|x| x.0), tc.map(|x| x.1).unwrap_or(0.0));
        Some((times, tc, clocks))
    }

    /// The sentences of the game report about the time: how much each side used, the longest thinks, and the mistakes
    /// in moves played too fast or with little time left
    fn time_text(&self, nodes: &[NodeId]) -> Option<String> {
        let ml = &nodes[1..];
        let (times, tc, clocks) = self.move_times_of(ml)?;
        let rows: Vec<Timed> = (0..ml.len()).map(|i| Timed { white: self.game.node(nodes[i]).pos.turn == Side::W, spent: times[i], left: clocks[i], error: self.loss_at(nodes, i + 1) >= review::LOSS_MISTAKE }).collect();
        let u = time_use(&rows, tc);
        let mut v = vec![tv("Time used: White {w}, Black {b}.", &[("w", &hms(u.used[0])), ("b", &hms(u.used[1]))])];
        if let [Some(w), Some(b)] = u.longest {
            v.push(tv("Longest think: White {w} on {wm}, Black {b} on {bm}.", &[("w", &hms(w.1)), ("wm", &self.move_name(ml[w.0])), ("b", &hms(b.1)), ("bm", &self.move_name(ml[b.0]))]));
        }
        let counts = |c: [(u32, u32); 2], text: &str, left: &str| tv(text, &[("low", left), ("wn", &c[0].0.to_string()), ("w", &c[0].1.to_string()), ("bn", &c[1].0.to_string()), ("b", &c[1].1.to_string())]);
        if u.fast[0].1 + u.fast[1].1 > 0 { v.push(counts(u.fast, "Moves played too fast: White {wn}, {w} of them mistakes or blunders; Black {bn}, {b} of them.", "")); }
        if u.short[0].0 + u.short[1].0 > 0 { v.push(counts(u.short, "Moves with less than {low} left: White {wn}, {w} of them mistakes or blunders; Black {bn}, {b} of them.", &hms(short_of_time(tc.map(|x| x.0))))); }
        Some(v.join(" "))
    }

    /// Below the graph: the time that each move took, White above the line and Black below. Moves played with little
    /// time left have the colour of mistakes. The tooltip shows the move, the time spent and the clock.
    fn paint_time_strip(&self, kit: &mut Kit, id: &str, r: Rect, ml: &[NodeId]) -> Option<usize> {
        let (times, tc, clocks) = self.move_times_of(ml)?;
        let pal = *kit.pal;
        let p = kit.painter();
        let mid = r.center().y.round();
        gfx::hline(&p, r.left(), r.right(), mid, pal.line_soft);
        let maxt = times.iter().flatten().cloned().fold(1.0f64, f64::max).sqrt();
        let n = ml.len();
        let xs = |i: usize| r.left() + if n > 1 { i as f32 / (n - 1) as f32 * r.width() } else { r.width() / 2.0 };
        let bw = (r.width() / n.max(1) as f32 * 0.7).clamp(2.0, 4.0);
        let limit = short_of_time(tc.map(|x| x.0));
        let half = r.height() / 2.0 - 1.0;
        // the position before a move tells whose move it is, also in a game from a set-up position
        let before = |i: usize| self.game.node(ml[i]).parent.map(|q| &self.game.node(q).pos);
        for (i, t) in times.iter().enumerate() {
            let Some(t) = t else { continue };
            let h = ((t.sqrt() / maxt) as f32 * half).max(1.0);
            let white = before(i).is_none_or(|q| q.turn == Side::W);
            let col = if clocks[i].is_some_and(|l| l < limit) { pal.mistake } else if white { pal.muted } else { pal.faint };
            let x = xs(i) - bw / 2.0;
            let bar = if white { Rect::from_min_max(Pos2::new(x, mid - h), Pos2::new(x + bw, mid)) } else { Rect::from_min_max(Pos2::new(x, mid + 1.0), Pos2::new(x + bw, mid + 1.0 + h)) };
            p.rect_filled(bar, 0.0, col);
        }
        let resp = kit.hit(r, id, true);
        let mut hovered = None;
        if let Some(pos) = resp.hover_pos() {
            let i = (((pos.x - r.left()) / r.width()) * (n as f32 - 1.0)).round().clamp(0.0, n as f32 - 1.0) as usize;
            if let (Some(t), Some(c)) = (times[i], clocks[i]) {
                let node = self.game.node(ml[i]);
                let mv = before(i).map(|q| format!("{}{} {}", q.fullmove, if q.turn == Side::W { "." } else { "…" }, local_san(&node.san))).unwrap_or_default();
                resp.clone().on_hover_text(tv("{move}: {spent} spent, {left} left", &[("move", &mv), ("spent", &hms(t)), ("left", &hms(c))]));
            }
            hovered = Some(i);
        }
        if resp.clicked() { return hovered; }
        None
    }

    /// The accuracy as a table (tall window) or in one line, and the graph. `bottom` is the top of the buttons for
    /// navigation.
    pub(super) fn review_panel(&mut self, kit: &mut Kit, inner: Rect, bottom: f32, tall: bool) {
        let (strip_h, graph_h) = self.review_heights(tall);
        if graph_h == 0.0 { return; }
        let pal = *kit.pal;
        let p = kit.painter();
        let x0 = inner.left() + 14.0;
        let w = inner.width() - 28.0;
        let ml = self.game.mainline();
        if !ml.iter().any(|&n| self.game.node(n).eval.is_some()) {
            let tr = Rect::from_min_size(Pos2::new(x0, bottom - TIME_STRIP_H - 6.0), Vec2::new(w, TIME_STRIP_H));
            if let Some(i) = self.paint_time_strip(kit, "time-strip", tr, &ml) { self.board.cancel_anim(); self.game.go_to(ml[i]); self.changed(false); }
            return;
        }
        // ---- the graph
        let gtop = bottom - graph_h + if tall { 6.0 } else { 4.0 };
        let gr = Rect::from_min_size(Pos2::new(x0, gtop), Vec2::new(w, if tall { 46.0 } else { 38.0 }));
        let resp = kit.hit(gr, "eval-graph", true);
        self.paint_side_graph(&p, gr, &ml);
        let tr = Rect::from_min_size(Pos2::new(x0, gr.bottom() + 3.0), Vec2::new(w, TIME_STRIP_H));
        if let Some(i) = self.paint_time_strip(kit, "time-strip", tr, &ml) { self.board.cancel_anim(); self.game.go_to(ml[i]); self.changed(false); }
        if resp.clicked() && !ml.is_empty() {
            if let Some(pos) = resp.interact_pointer_pos() {
                let i = (((pos.x - gr.left()) / gr.width()) * (ml.len() as f32 - 1.0)).round().clamp(0.0, ml.len() as f32 - 1.0) as usize;
                self.board.cancel_anim();
                self.game.go_to(ml[i]);
                self.changed(false);
            }
        }
        if strip_h == 0.0 { return; }
        // ---- the accuracy table
        let d = self.report_data();
        let top = bottom - graph_h - strip_h;
        let names = [self.player_name(0), self.player_name(1)];
        let best = match (d.acc[0], d.acc[1]) { (Some(a), Some(b)) => Some(if a >= b { 0 } else { 1 }), _ => None };
        let val = |s: usize| d.acc[s].map(|v| crate::i18n::num(v, 1)).unwrap_or("–".into());
        let dot = |p: &egui::Painter, c: Pos2, s: usize| {
            let (fill, border) = if s == 0 { (theme::rgb(0xf2, 0xf2, 0xef), pal.faint) } else if pal.dark { (theme::rgb(0x0f, 0x0e, 0x0d), theme::rgba(236, 226, 206, 0.38)) } else { (theme::rgb(0x26, 0x2b, 0x30), pal.faint) };
            p.circle_filled(c, 4.5, fill);
            p.circle_stroke(c, 4.0, egui::Stroke::new(1.0, border));
        };
        let outer = if tall { Rect::from_min_size(Pos2::new(x0, top + 4.0), Vec2::new(w, strip_h - 10.0)) } else { Rect::from_min_size(Pos2::new(x0, top + 5.0), Vec2::new(w, strip_h - 11.0)) };
        let sresp = kit.hit(outer, "acc-strip", true).on_hover_text(t("Game report"));
        let border = if sresp.hovered() { pal.line } else { pal.line_soft };
        gfx::hline(&p, outer.left(), outer.right(), outer.top(), border);
        gfx::hline(&p, outer.left(), outer.right(), outer.bottom() - 1.0, border);
        let mut open_report = sresp.clicked();
        let mut jump: Option<Vec<NodeId>> = None;
        if tall {
            // columns: the name gets the rest, then 56px and 6 × 22px with gaps of 4
            let cols_w = 56.0 + 6.0 * 22.0 + 7.0 * 4.0;
            let name_w = outer.width() - cols_w;
            let col_x = |c: usize| outer.left() + name_w + 4.0 + 56.0 + 4.0 + c as f32 * 26.0;
            let mut y = outer.top() + 1.0 + 6.0;
            // head
            let vx = outer.left() + name_w + 4.0;
            gfx::text_center(&p, Pos2::new(vx + 28.0, y + 9.0), &t("Accuracy"), gfx::font(11.0, 400), pal.muted);
            for (c, (k, sym, tip)) in ACC_COLS.iter().enumerate() {
                let r = Rect::from_min_size(Pos2::new(col_x(c), y), Vec2::new(22.0, 18.0));
                let class = cmt::label_class(k);
                gfx::text_center(&p, r.center(), sym, gfx::font(11.0, 700), label_color(class, &pal).unwrap_or(pal.muted));
                kit.ui.interact(r, kit.ui.id().with(("acc-h", c)), egui::Sense::hover()).on_hover_text(t(tip));
            }
            y += 18.0 + 2.0;
            for s in 0..2 {
                dot(&p, Pos2::new(outer.left() + 4.5, y + 12.0), s);
                let nm = gfx::ellipsize(&p, &names[s], &gfx::font(13.0, 600), name_w - 16.0);
                gfx::text_in_line(&p, outer.left() + 16.0, y, 24.0, &nm, gfx::font(13.0, 600), pal.text);
                let top_ = best == Some(s);
                gfx::text_center(&p, Pos2::new(vx + 28.0, y + 12.0), &val(s), gfx::font(14.0, if top_ { 700 } else { 500 }), if top_ { pal.text } else { pal.muted });
                for (c, (k, _, tip)) in ACC_COLS.iter().enumerate() {
                    let list = d.kinds[s].get(k).cloned().unwrap_or_default();
                    let r = Rect::from_min_size(Pos2::new(col_x(c), y), Vec2::new(22.0, 24.0));
                    if list.is_empty() { gfx::text_center(&p, r.center(), "0", gfx::font(12.5, 400), pal.faint); continue; }
                    let resp = kit.hit(r, ("acc-n", s, c), true);
                    if resp.hovered() { gfx::fill_rect(&p, r, 4.0, pal.panel); }
                    let col = label_color(cmt::label_class(k), &pal).unwrap_or(pal.text);
                    let tr = gfx::text_center(&p, r.center(), &list.len().to_string(), gfx::font(12.5, 600), col);
                    if resp.hovered() { gfx::hline(&p, tr.left(), tr.right(), (tr.bottom() + 1.0).round(), col); }
                    let resp = resp.on_hover_text(tv("{title} by {name}: click for the next one", &[("title", &t(tip)), ("name", &names[s])]));
                    if resp.clicked() { jump = Some(list); open_report = false; }
                }
                y += 24.0 + 2.0;
            }
        } else {
            // in one line: "Accuracy", then the dot and the value of each side
            let mut x = outer.left() + 10.0;
            let cy = outer.top() + 1.0 + 4.0 + 12.0;
            let r = gfx::text_vcenter(&p, x, cy - 12.0, 24.0, &t("Accuracy"), gfx::font(12.0, 400), pal.muted);
            x = r.right() + 2.0 + 16.0;
            for s in 0..2 {
                dot(&p, Pos2::new(x + 4.5, cy), s);
                let top_ = best == Some(s);
                gfx::text_center(&p, Pos2::new(x + 9.0 + 6.0 + 25.0, cy), &val(s), gfx::font(14.0, if top_ { 700 } else { 500 }), if top_ { pal.text } else { pal.muted });
                x += 9.0 + 6.0 + 50.0 + 16.0;
            }
        }
        if let Some(list) = jump { self.jump_to_next(&list); }
        else if open_report { self.open_report(); }
    }

    pub(super) fn open_report(&mut self) {
        let d = self.report_data();
        if d.moves[0] == 0 && d.moves[1] == 0 { self.show_toast(&t("Analyze the game first (Analyze game)"), false); return; }
        self.report = Some(ReportUi::default());
        self.cx_request();
    }

    /// The moves of the main line (UCI)
    fn mainline_uci(&self) -> Vec<String> { self.game.mainline().iter().map(|&n| self.game.node(n).uci.clone()).collect() }

    /// Asks rsengine how hard each position of the main line is. One command covers the whole game, and no search is
    /// needed.
    pub(super) fn cx_request(&mut self) {
        if self.cx.waiting.is_some() { return; }
        let moves = self.mainline_uci();
        if moves.is_empty() || (self.cx.moves == moves && !self.cx.vals.is_empty()) { return; }
        if !self.engine.running() || self.engine.no_commentary { return; }
        let mut cmd = format!("complexity fen {}", self.game.start_fen);
        if !moves.is_empty() { cmd += " moves "; cmd += &moves.join(" "); }
        self.engine.command(&cmd, CX_PREFIX, 15_000);
        self.cx.waiting = Some(moves);
    }

    /// The answer, "score:good/moves" for each position. Returns true when it was the answer about complexity.
    pub(super) fn cx_answer(&mut self, prefix: &str, text: &Option<String>) -> bool {
        if prefix != CX_PREFIX { return false; }
        let Some(moves) = self.cx.waiting.take() else { return true };
        let mut vals = vec![];
        let (text, tension) = split_tension(text.as_deref().unwrap_or(""));
        for x in text.split_whitespace() {
            let (s, rest) = x.split_once(':').unwrap_or(("", ""));
            let (g, m) = rest.split_once('/').unwrap_or(("", ""));
            match (s.parse::<u8>(), g.parse::<u16>(), m.parse::<u16>()) { (Ok(s), Ok(g), Ok(m)) => vals.push((s.min(100), g, m)), _ => break }
        }
        self.cx = Cx { moves, vals, tension, waiting: None };
        // the game may have changed while the engine was working, so ask again for the new main line
        if self.report.is_some() { self.cx_request(); }
        true
    }

    /// The complexity of each position from the start, if it belongs to the current main line
    fn cx_vals(&self) -> Option<&[(u8, u16, u16)]> {
        if self.cx.vals.is_empty() || self.cx.moves != self.mainline_uci() { return None; }
        Some(&self.cx.vals)
    }

    /// The graph in the side panel: White's share on the scale of win probability, a strip for the book moves, ticks
    /// for critical positions, the mistakes, and the current move
    fn paint_side_graph(&self, p: &egui::Painter, r: Rect, ml: &[NodeId]) {
        let pal = &self.pal;
        let (white, black) = graph_colors(pal);
        let inner = r.shrink(1.0);
        let pc = p.with_clip_rect(inner);
        gfx::fill_rect(p, r, 4.0, black);
        let (w, h) = (inner.width(), inner.height());
        let xs = |i: usize| inner.left() + if ml.len() > 1 { i as f32 / (ml.len() - 1) as f32 * w } else { w / 2.0 };
        let wc: Vec<Option<f32>> = ml.iter().map(|&n| self.node_ev(n).map(|e| e.win() as f32)).collect();
        if wc.iter().any(|x| x.is_some()) {
            let mut last = inner.top() + h / 2.0;
            let pts: Vec<Pos2> = wc.iter().enumerate().map(|(i, v)| { let y = match v { Some(v) => inner.bottom() - v * h, None => last }; last = y; Pos2::new(xs(i), y) }).collect();
            let mut all = vec![Pos2::new(inner.left(), pts[0].y)];
            all.extend(pts.iter().copied());
            all.push(Pos2::new(inner.right(), pts.last().unwrap().y));
            fill_to_base(&pc, &pts, inner.bottom(), white);
            pc.add(egui::Shape::line(pts.clone(), egui::Stroke::new(0.6, white)));
        }
        let last_book = ml.iter().rposition(|n| self.is_book(*n));
        if let Some(lb) = last_book.filter(|&i| i > 0) {
            pc.rect_filled(Rect::from_min_max(Pos2::new(inner.left(), inner.bottom() - 3.0), Pos2::new(xs(lb), inner.bottom())), 0.0, theme::with_alpha(pal.accent, 0.85));
        }
        pc.rect_filled(Rect::from_min_size(Pos2::new(inner.left(), (inner.top() + h / 2.0).floor()), Vec2::new(w, 1.0)), 0.0, pal.line);
        for (i, &n) in ml.iter().enumerate() {
            if self.game.node(n).parent.is_some_and(|p| self.rev.critical.contains(&p)) {
                let col = if self.rev.great.contains(&n) { pal.great } else { pal.muted };
                pc.rect_filled(Rect::from_min_size(Pos2::new(xs(i).round() - 1.0, inner.top()), Vec2::new(2.0, 5.0)), 0.0, col);
            }
        }
        for (i, &n) in ml.iter().enumerate() {
            let nags = &self.game.node(n).nags;
            let col = if nags.contains(&4) { pal.blunder } else if nags.contains(&2) { pal.mistake } else { continue };
            let Some(v) = wc[i] else { continue };
            pc.circle_filled(Pos2::new(xs(i), inner.bottom() - v * h), 3.0, col);
        }
        if let Some(ci) = ml.iter().position(|&n| n == self.game.current) {
            pc.rect_filled(Rect::from_min_max(Pos2::new(xs(ci) - 1.0, inner.top()), Pos2::new(xs(ci) + 1.0, inner.bottom())), 0.0, pal.accent);
        }
        gfx::box_rect(p, r, 4.0, Color32::TRANSPARENT, pal.line_soft);
    }

    // ------------------------------------------------------------------ dialogs

    /// The frame of a dialog: backdrop, box, head with title and close button, foot with the buttons, of which the
    /// last is the main one. Returns the rectangle for the content, the clicked button and whether to close.
    pub(super) fn modal_frame(&mut self, ui: &mut egui::Ui, full: Rect, key: &str, title: &str, w: f32, body_h: f32, buttons: &[String]) -> (Rect, egui::LayerId, Option<usize>, bool) {
        let was_open = crate::wheel::dialog_open(ui.ctx());
        crate::wheel::dialog(ui.ctx());
        let pal = self.pal;
        // a question can come up while another dialog is open, as when the window is closed, and lies on top of it
        let order = if key == "confirm" { egui::Order::Tooltip } else { egui::Order::Foreground };
        let layer = crate::overflow::layer(egui::LayerId::new(order, egui::Id::new(("modal", key))));
        let p = ui.painter().clone().with_layer_id(layer);
        p.rect_filled(full, 0.0, if pal.dark { theme::rgba(8, 7, 5, 0.45) } else { theme::rgba(48, 40, 26, 0.20) });
        let modal_bg = if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg };
        let w = w.min(full.width() - 40.0);
        let head_h = 13.0 + 32.0 + 12.0;
        let foot_h = 1.0 + 12.0 + 32.0 + 12.0;
        let need = 2.0 + head_h + 16.0 + body_h + 16.0 + foot_h;
        // 30px of the window stay free above and below, or 8 in a window that is too low for the dialog
        let h = need.min(if need > full.height() - 60.0 { full.height() - 16.0 } else { need });
        // and then the space above and below the contents gives way first
        let pad = (16.0 - (need - h) / 2.0).clamp(5.0, 16.0);
        let r = Rect::from_center_size(full.center(), Vec2::new(w, h));
        let r = Rect::from_min_size(Pos2::new(r.left().round(), r.top().round()), r.size());
        let bresp = ui.interact(full, egui::Id::new(("modal-back", key)), egui::Sense::click());
        let mut close = bresp.clicked() && !r.contains(bresp.interact_pointer_pos().unwrap_or(r.center()));
        gfx::shadow(&p, r, 8.0, pal.shadow_a);
        gfx::box_rect(&p, r, 8.0, modal_bg, pal.line);
        let hx = r.left() + 1.0 + 20.0;
        let tw = r.right() - 1.0 - 12.0 - 32.0 - 8.0 - hx;
        let tf = gfx::fit_font(&p, title, &[16.0, 15.0, 14.0], 600, tw);
        gfx::text_in_line(&p, hx, r.top() + 1.0 + 13.0 + (32.0 - 20.8) / 2.0, 20.8, &gfx::ellipsize(&p, title, &tf, tw), tf, pal.text);
        let mut svg = std::mem::take(&mut self.svg);
        let mut clicked = None;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let xr = Rect::from_min_size(Pos2::new(r.right() - 1.0 - 12.0 - 32.0, r.top() + 1.0 + 13.0), Vec2::splat(32.0));
            let xb = kit.icon_button(xr, (key, "x"), "close", 18.0, pal.muted, 6.0, &t("Close"), true);
            if xb.clicked() { close = true; }
            let mut foot = vec![xb.id];
            let fy = r.bottom() - 1.0 - 12.0 - 32.0;
            gfx::hline(&p, r.left() + 1.0, r.right() - 1.0, fy - 12.0 - 1.0, pal.line_soft);
            let mut x = r.right() - 1.0 - 20.0;
            for (i, label) in buttons.iter().enumerate().rev() {
                let primary = i + 1 == buttons.len();
                let f = gfx::font(13.0, if primary { 600 } else { 500 });
                let bw = gfx::text_width(&p, label, f.clone()) + 24.0 + 2.0;
                x -= bw;
                let br = Rect::from_min_size(Pos2::new(x, fy), Vec2::new(bw, 32.0));
                let resp = kit.hit(br, (key, "btn", i), true);
                foot.push(resp.id);
                let hov = resp.hovered();
                let (bg, border, fg) = if primary {
                    (if hov { pal.panel2 } else if pal.dark { pal.panel3 } else { pal.bg }, if pal.dark { Color32::TRANSPARENT } else { pal.line }, pal.text)
                } else { (if hov { pal.panel2 } else { Color32::TRANSPARENT }, Color32::TRANSPARENT, if hov { pal.text } else { pal.muted }) };
                gfx::box_rect(&p, br, 6.0, bg, border);
                gfx::text_in_line(&p, x + 13.0, fy, 32.0, label, f, fg);
                if resp.clicked() { clicked = Some(i); }
                x -= 8.0;
            }
            for &id in foot.iter().rev() { crate::keyfocus::tail(id); }
        }
        self.svg = svg;
        // for test screenshots (-press in the name): the main button of the open dialog
        if self.md.press && !buttons.is_empty() { self.md.press = false; clicked = Some(buttons.len() - 1); }
        // Enter presses the main button of the dialogs that only ask how to do something
        let asks = matches!(key, "playout-ask" | "match-ask" | "tour-ask" | "replay-ask" | "mistakes-ask" | "copyto" | "medals" | "engine2-choose" | "print" | "rep-print");
        if asks && was_open && clicked.is_none() && ui.ctx().input(|i| i.key_pressed(Key::Enter)) && !ui.ctx().egui_wants_keyboard_input() { clicked = Some(buttons.len() - 1); }
        if ui.ctx().input(|i| i.key_pressed(Key::Escape)) { close = true; }
        let body = Rect::from_min_max(Pos2::new(hx, r.top() + 1.0 + head_h + pad), Pos2::new(r.right() - 1.0 - 20.0, r.bottom() - 1.0 - foot_h - pad));
        (body, layer, clicked, close)
    }

    /// Esc, the close button or a click beside a dialog with a text that was changed: the first time the dialog stays and
    /// says that the text is not saved, the second time it closes. "Cancel" closes it at once. `field` is the text field, which
    /// gets the keyboard back. Returns whether to close.
    pub(super) fn close_with_text(&mut self, field: egui::Id, asked: &mut bool, changed: bool, close: bool) -> bool {
        if !close || !changed || *asked { return close; }
        *asked = true;
        if let Some(c) = &self.ctx { c.memory_mut(|m| m.request_focus(field)); }
        self.show_toast(&t("The changes are not saved yet."), true);
        false
    }

    /// The dialog "Analyze game": engine, time per move, whether to check mistakes again, and a hint
    pub(super) fn ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let bw = 600.0f32.min(full.width() - 40.0) - 2.0 - 40.0;
        let name = { let n = short_name(&self.engine.name); if n.is_empty() { "rsengine".to_string() } else { n } };
        let eng_ids: Vec<(String, String)> = crate::engines::choices(&self.engine_list(), false);
        let engines: Vec<String> = eng_ids.iter().map(|(id, l)| if id == crate::engines::BUILTIN { tv("{shortName} (main engine)", &[("shortName", &name)]) } else { l.clone() }).collect();
        let times: Vec<String> = ANALYSIS_TIMES.iter().map(|x| t(x.1)).collect();
        let check = t("Double-check every mistake with a three times longer search");
        let hint = t("The game is analyzed from the last move back to the first, so what the engine finds late in the game also informs the earlier moves.")
            + &if engines.len() > 1 { t(" Stockfish or another strong engine gives a report closer to the online sites.") } else { t(" For a second opinion, add Stockfish under Settings → Engines and choose it here.") };
        let cg = gfx::galley_lines(&p0, &check, gfx::font(13.5, 400), pal.text, bw - 15.0 - 8.0, 13.5 * 1.45);
        let hg = gfx::galley_lines(&p0, &hint, gfx::font(12.0, 400), pal.faint, bw, 12.0 * 1.45);
        let er = super::form::seg_rows(&p0, &engines, bw, true);
        let tr = super::form::seg_rows(&p0, &times, bw, true);
        let check_h = (cg.rows.len() as f32 * 13.5 * 1.45).max(17.0);
        // 16px between the parts
        let body_h = super::form::seg_field_h(&er) + 16.0 + super::form::seg_field_h(&tr) + 16.0 + check_h + 16.0 + hg.rows.len() as f32 * 12.0 * 1.45;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "ask", &t("Analyze game"), 600.0, body_h, &[t("Cancel"), t("Analyze")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
        let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
        let mut y = body.top();
        let esel = eng_ids.iter().position(|x| x.0 == d.eng).unwrap_or(0);
        let (c, hh) = super::form::seg(&mut kit, &p, body.left(), y, body.width(), "ask-eng", &t("Engine"), &engines, esel, true);
        if let Some(i) = c { d.eng = eng_ids[i].0.clone(); }
        y += hh + 16.0;
        let sel = ANALYSIS_TIMES.iter().position(|x| x.0 == d.ms).unwrap_or(1);
        let (c, hh) = super::form::seg(&mut kit, &p, body.left(), y, body.width(), "ask-time", &t("Time per move"), &times, sel, true);
        if let Some(i) = c { d.ms = ANALYSIS_TIMES[i].0; }
        y += hh + 16.0;
        // a check box of 15px with a gap of 8
        let cr = Rect::from_min_size(Pos2::new(body.left(), y), Vec2::new(body.width(), check_h));
        let resp = kit.hit(cr, "ask-verify", true);
        let bx = Rect::from_min_size(Pos2::new(body.left(), y + 2.0), Vec2::splat(15.0));
        if d.verify {
            gfx::fill_rect(&p, bx, 3.0, pal.accent);
            kit.icon("check", bx.center(), 13.0, pal.accent_ink);
        } else { gfx::box_rect(&p, bx, 3.0, pal.panel, if resp.hovered() { pal.muted } else { pal.faint }); }
        gfx::paint_lines(&p, body.left() + 15.0 + 8.0, y, 13.5 * 1.45, 13.5, cg, pal.text);
        if resp.clicked() { d.verify = !d.verify; }
        y += check_h + 16.0;
        gfx::paint_lines(&p, body.left(), y, 12.0 * 1.45, 12.0, hg, pal.faint);
        drop(kit);
        self.svg = svg;
        let go = clicked == Some(1) || (ui.ctx().input(|i| i.key_pressed(Key::Enter)) && clicked.is_none());
        if go {
            self.ask = None;
            self.s.analysis_ms = d.ms;
            self.s.analysis_verify = d.verify;
            self.s.save();
            let ctx = ui.ctx().clone();
            self.set_job("analysis", &d.eng);
            self.start_run(&ctx, d.ms as u64, d.verify, &d.eng);
            return;
        }
        if close || clicked == Some(0) { self.ask = None; return; }
        self.ask = Some(d);
    }

    /// The result of the game and how it ended: from its tags, otherwise from the last position
    fn game_end(&self) -> (String, String) {
        let tag = |k: &str| self.game.header(k).filter(|v| !["", "?", "*", "normal", "unterminated"].contains(&v.to_lowercase().as_str())).map(String::from);
        let end = self.game.mainline().last().and_then(|&l| self.game.outcome(l));
        (tag("Result").or(end.as_ref().map(|o| o.result.into())).unwrap_or("*".into()), tag("Termination").map(|v| v.to_lowercase()).or(end.map(|o| o.reason.into())).unwrap_or_default())
    }

    /// The game report: the players with their accuracy and the result between them, the course of the evaluation,
    /// the quality of the moves, and the summary with the key moments
    pub(super) fn report_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut st) = self.report.clone() else { return };
        let d = self.report_data();
        if d.moves[0] == 0 && d.moves[1] == 0 { self.report = None; return; }
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let mw = 860.0f32.min(full.width() - 40.0);
        let bw = mw - 2.0 - 40.0;
        let one_col = full.width() <= 820.0;
        let hd = |k: &str| self.game.header(k).filter(|v| !v.is_empty() && *v != "?").unwrap_or("").to_string();
        let ml = self.game.mainline();
        let last = ml.last().copied();
        let (result, termination) = self.game_end();
        let opening = { let o = hd("Opening"); if !o.is_empty() { o } else { last.and_then(|l| crate::eco::classify_node(&self.game, l)).map(|o| o.name).unwrap_or_default() } };
        let moves = ml.len().div_ceil(2);
        let sub: Vec<String> = [opening.split(':').next().unwrap_or("").trim().to_string(), if moves > 0 { tn("{n} move", "{n} moves", moves as i64, &[]) } else { String::new() }]
            .into_iter().filter(|x| !x.is_empty()).collect();
        let sub = sub.join(" · ");
        let plies: Vec<Ply> = d.plies.iter().map(|x| x.0.clone()).collect();
        let mut story = review::game_story(&plies, &result, &termination, &opening);
        // the phases (theory, queens off, ending) after the sentence about the opening
        let ph = {
            let start = d.plies.first().and_then(|x| self.game.node(x.1).parent).map(|p| self.game.node(p).pos.board.to_vec()).unwrap_or_default();
            let boards: Vec<&[u8]> = d.plies.iter().map(|x| &self.game.node(x.1).pos.board[..]).collect();
            let book: Vec<bool> = d.plies.iter().map(|x| self.is_book(x.1)).collect();
            review::phases(&start, &boards, &book)
        };
        if let Some(s) = review::phases_sentence(&plies, &ph) { story.insert(if opening.is_empty() { 0 } else { 1.min(story.len()) }, s); }
        let names = [self.player_name(0), self.player_name(1)];
        let count = |s: usize, k: &str| d.kinds[s].get(k).map(|v| v.len()).unwrap_or(0);
        // ---- measure
        let col_w = if one_col { bw } else { (bw - 40.0) / 2.0 };
        let label_w = QUALITY.iter().map(|k| { let s = quality_sign(k); gfx::text_width(&p0, &cmt::label_text(k), gfx::font(14.5, 400)) + if s.is_empty() { 0.0 } else { 6.0 + gfx::text_width(&p0, s, gfx::font(14.0, 700)) } }).fold(128.0f32, f32::max);
        let mut crit = [[0u32; 2]; 2];
        for &n in &ml { if let Some(pp) = self.game.node(n).parent { if self.rev.critical.contains(&pp) { let c = side_ix(self.game.node(pp).pos.turn); crit[c][1] += 1; if self.rev.great.contains(&n) { crit[c][0] += 1; } } } }
        let crit_text = if crit[0][1] + crit[1][1] > 0 { Some(tv("One good move only: White found {w} of {wn}, Black {b} of {bn}.", &[("w", &crit[0][0].to_string()), ("wn", &crit[0][1].to_string()), ("b", &crit[1][0].to_string()), ("bn", &crit[1][1].to_string())])) } else { None };
        let crit_g = crit_text.as_ref().map(|s| gfx::galley_lines(&p0, s, gfx::font(13.0, 400), pal.muted, col_w, 13.0 * 1.45));
        let quality_h = 16.0 * 1.3 + 12.0 + QUALITY.len() as f32 * 34.0 + crit_g.as_ref().map(|g| 10.0 + g.rows.len() as f32 * 13.0 * 1.45).unwrap_or(0.0);
        // one text layout per paragraph of the story, with the moves in bold
        let story_jobs: Vec<(std::sync::Arc<egui::Galley>, Vec<(usize, usize, usize)>)> = story.iter().map(|sent| self.story_galley(&p0, sent, col_w, None)).collect();
        let story_h: f32 = story_jobs.iter().map(|(g, _)| g.rows.len() as f32 * 21.7 + 2.0).sum();
        // the novelty, where the game leaves the titled players' games, is the first of the key moments
        let novelty = self.rev.novelty.filter(|&n| self.game.contains(n) && self.game.node(n).parent.is_some());
        let retry_w = gfx::text_width(&p0, &t("Retry"), gfx::font(12.0, 500)) + 16.0;
        // a key moment: label, move, change of the evaluation, the better move, and Retry on the right
        let moment_h = |m: &Moment| -> f32 {
            let pill = m.lab.map(|l| gfx::text_width(&p0, &cmt::label_text(l.1), gfx::font(12.5, 500)) + 18.0).unwrap_or(18.0);
            let mv = gfx::text_width(&p0, &self.move_name(m.n), gfx::font(14.5, 600));
            let sw = gfx::text_width(&p0, &format!("{} → {}", fmt(m.be), fmt(m.ae)), gfx::font(13.0, 400));
            let better = if self.cm.engine.get(&m.p).is_some_and(|e| !e.pv.is_empty()) { gfx::text_width(&p0, &tv("Better: {move}", &[("move", &self.pv_san(m.p, 1))]), gfx::font(13.0, 400)) } else { 0.0 };
            let one = pill + 12.0 + mv + 12.0 + sw + 12.0 + better + 6.0 + retry_w;
            if one <= col_w { 40.0 + 1.0 } else { 12.0 + 2.0 * 26.0 + 2.0 + 1.0 }
        };
        let mh: Vec<f32> = d.moments.iter().map(moment_h).collect();
        let nov_h = if novelty.is_some() { 41.0 } else { 0.0 };
        let moments_h: f32 = if d.moments.is_empty() && novelty.is_none() { 10.0 + 21.0 } else { 12.0 + nov_h + mh.iter().sum::<f32>() };
        let note = if st.new_puzzles > 0 { Some(tv("{count} added to Training as {x}.", &[("count", &tn("{n} mistake", "{n} mistakes", st.new_puzzles as i64, &[])), ("x", &if st.new_puzzles == 1 { t("a puzzle") } else { t("puzzles") })])) } else { None };
        let note_g = note.as_ref().map(|s| gfx::galley_lines(&p0, s, gfx::font(13.5, 400), pal.text, bw, 13.5 * 1.45));
        let note_h = note_g.as_ref().map(|g| g.rows.len() as f32 * 13.5 * 1.45 + 24.0).unwrap_or(0.0);
        let summary_h = 15.0 * 1.3 + 10.0 + story_h + moments_h;
        let source = match &self.rev.info {
            Some(i) => tv("{engine}, {n} s per move, analyzed from the last move back{x} ({seconds} s).", &[("engine", &i.engine), ("n", &crate::i18n::decimal(&format!("{}", i.ms as f64 / 1000.0))),
                ("x", &if i.verified > 0 { tv(", {moves} searched twice", &[("moves", &tn("{n} move", "{n} moves", i.verified as i64, &[]))]) } else { String::new() }), ("seconds", &i.seconds.to_string())]),
            None => tv("Evaluations by {x}.", &[("x", &{ let a = hd("Annotator"); if a.is_empty() { t("the engine") } else { a } })]),
        };
        let foot = tv("{source} Labels: inaccuracy from 5%, mistake from 10%, blunder from 20% lost winning chance. The engine’s line was added as a variation next to each of them.", &[("source", &source)]);
        let foot_g = gfx::galley_lines(&p0, &foot, gfx::font(12.0, 400), pal.faint, bw, 18.0);
        let head_h = 53.0f32;
        let course_h = 14.0 * 1.3 + 10.0 + 152.0;
        // the strip of the complexity under the evaluation, and a sentence about the hard positions
        let cx_nodes: Vec<NodeId> = std::iter::once(self.game.root).chain(ml.iter().copied()).collect();
        let cx_v = self.cx_vals().map(|v| v.to_vec());
        let cx_text = cx_v.as_ref().map(|v| {
            let mut hard = [[0u32; 2]; 2];
            for i in 0..cx_nodes.len().saturating_sub(1).min(v.len()) {
                if v[i].0 < CX_HARD { continue; }
                let s = side_ix(self.game.node(cx_nodes[i]).pos.turn);
                hard[s][0] += 1;
                if self.loss_at(&cx_nodes, i + 1) < review::LOSS_INACCURACY { hard[s][1] += 1; }
            }
            if hard[0][0] + hard[1][0] == 0 { t("No hard positions in this game: there was always more than one good move, or an obvious one.") }
            else { tv("Hard positions (complexity {h} or more): White had {w} and kept the balance in {wk}, Black had {b} and kept it in {bk}.", &[("h", &CX_HARD.to_string()),
                ("w", &hard[0][0].to_string()), ("wk", &hard[0][1].to_string()), ("b", &hard[1][0].to_string()), ("bk", &hard[1][1].to_string())]) }
        });
        // where the game was most tense; mentioned only for a clear peak (in 600 grandmaster games half of them reach
        // 685)
        let peak = if cx_v.is_some() { self.cx.tension.iter().enumerate().take(cx_nodes.len()).max_by_key(|(i, t)| (t.0, std::cmp::Reverse(*i))).filter(|(i, t)| *i > 0 && t.0 >= 300).and_then(|(i, t)| t.1.map(|s| (i, s))) } else { None };
        let cx_text = match (cx_text, peak) {
            (Some(s), Some((i, sq))) => Some(format!("{s} {}", tv("The position was tensest after {move}, with most lines of attack and defence running through {square}.",
                &[("move", &self.move_name(cx_nodes[i])), ("square", &crate::chess::position::sq_name(sq))]))),
            (s, _) => s,
        };
        let cx_g = cx_text.as_ref().map(|s| gfx::galley_lines(&p0, s, gfx::font(13.0, 400), pal.muted, bw, 13.0 * 1.45));
        let cx_h = match &cx_g { Some(g) => 14.0 * 1.3 + 10.0 + 72.0 + 10.0 + g.rows.len() as f32 * 13.0 * 1.45 + 24.0, None => 0.0 };
        // the time of each move, for games with clocks
        let time_s = self.time_text(&cx_nodes);
        let time_g = time_s.as_ref().map(|s| gfx::galley_lines(&p0, s, gfx::font(13.0, 400), pal.muted, bw, 13.0 * 1.45));
        let time_h = time_g.as_ref().map(|g| 14.0 * 1.3 + 10.0 + TIME_BOX_H + 10.0 + g.rows.len() as f32 * 13.0 * 1.45 + 24.0).unwrap_or(0.0);
        let cols_h = if one_col { quality_h + 24.0 + summary_h } else { quality_h.max(summary_h) };
        let content_h = head_h + 24.0 + course_h + 24.0 + cx_h + time_h + cols_h + 24.0 + note_h + foot_g.rows.len() as f32 * 18.0;
        let mut buttons = vec![];
        if !story.is_empty() { buttons.push(t("Add the summary to the game")); }
        buttons.push(t("Print or PDF…"));
        buttons.push(t("Save annotated PGN"));
        buttons.push(t("Close"));
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "report", &t("Game report"), 860.0, content_h, &buttons);
        let max_scroll = (content_h - body.height()).max(0.0);
        let clip = body.expand2(Vec2::new(20.0, 16.0));
        if ui.rect_contains_pointer(clip) { st.scroll -= ui.ctx().input(|i| i.smooth_scroll_delta.y); }
        st.scroll = st.scroll.clamp(0.0, max_scroll);
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(clip.intersect(full));
        let mut svg = std::mem::take(&mut self.svg);
        let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(clip));
        cui.set_clip_rect(clip);
        let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
        let mut goto: Option<NodeId> = None;
        let x0 = body.left();
        let mut y = body.top() - st.scroll;
        // ---- the players with the result between them
        let mid_w = gfx::text_width(&p, &result, gfx::font(28.0, 500)).max(gfx::text_width(&p, &sub, gfx::font(13.0, 400)));
        let side_w = (bw - mid_w - 48.0) / 2.0;
        let res_txt = if result == "1/2-1/2" { "½ – ½".to_string() } else { result.replacen('-', " – ", 1) };
        let cx = x0 + side_w + 24.0 + mid_w / 2.0;
        gfx::text_center(&p, Pos2::new(cx, y + 14.0), &res_txt, gfx::font(28.0, 500), pal.text);
        gfx::text_in_line(&p, cx - gfx::text_width(&p, &sub, gfx::font(13.0, 400)) / 2.0, y + 28.0 + 8.0, 17.0, &sub, gfx::font(13.0, 400), pal.muted);
        for s in 0..2 {
            let right = s == 1;
            let nx = if right { x0 + bw } else { x0 };
            let dot_c = Pos2::new(if right { nx - 7.0 } else { nx + 7.0 }, y + 10.0);
            let (fill, border) = if s == 0 { (theme::rgb(0xf1, 0xec, 0xe2), theme::rgb(0xc9, 0xbf, 0xae)) } else if pal.dark { (theme::rgb(0x0f, 0x0e, 0x0d), theme::rgba(236, 226, 206, 0.38)) } else { (theme::rgb(0x26, 0x29, 0x2d), theme::rgb(0x4a, 0x4f, 0x56)) };
            p.circle_filled(dot_c, 7.0, fill);
            p.circle_stroke(dot_c, 6.5, egui::Stroke::new(1.0, border));
            let nm = gfx::ellipsize(&p, &names[s], &gfx::font(15.0, 500), side_w - 23.0);
            let nw = gfx::text_width(&p, &nm, gfx::font(15.0, 500));
            gfx::text_in_line(&p, if right { nx - 23.0 - nw } else { nx + 23.0 }, y, 20.0, &nm, gfx::font(15.0, 500), pal.text);
            let acc = d.acc[s].map(crate::i18n::pct1).unwrap_or("–".into());
            let al = t("accuracy");
            let aw = gfx::text_width(&p, &acc, gfx::font(26.0, 500));
            let lw = gfx::text_width(&p, &al, gfx::font(13.5, 400));
            let ax = if right { nx - aw - 6.0 - lw } else { nx };
            let base = y + 20.0 + 6.0 + 21.0;
            let ar = gfx::text_in_line(&p, ax, y + 26.0, 26.0, &acc, gfx::font(26.0, 500), pal.text);
            let _ = ar;
            gfx::text_in_line(&p, ax + aw + 6.0, base - 15.0, 19.0, &al, gfx::font(13.5, 400), pal.faint);
        }
        y += head_h + 24.0;
        // ---- the course of the evaluation
        gfx::text_in_line(&p, x0, y, 14.0 * 1.3, &t("Evaluation"), gfx::font(14.0, 500), pal.muted);
        y += 14.0 * 1.3 + 10.0;
        let gb = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(bw, 152.0));
        gfx::box_rect(&p, gb, 8.0, pal.well, pal.line_soft);
        let canvas = gb.shrink(1.0);
        let resp = kit.hit(canvas, "gr-graph", true).on_hover_text(t("Click to go to that move"));
        let mut nodes = vec![self.game.root];
        nodes.extend(ml.iter().copied());
        if resp.clicked() {
            if let Some(pos) = resp.interact_pointer_pos() {
                let i = (((pos.x - canvas.left() - 14.0) / (canvas.width() - 28.0)) * (nodes.len() as f32 - 1.0)).round();
                goto = Some(nodes[(i.max(1.0) as usize).min(nodes.len() - 1)]);
            }
        }
        let worst = d.moments.first().cloned();
        self.paint_course(&p, canvas, &nodes, worst.as_ref());
        y += 152.0 + 24.0;
        // ---- complexity: how hard each position was for the side to move
        if let (Some(v), Some(g)) = (&cx_v, cx_g) {
            let title_r = gfx::text_in_line(&p, x0, y, 14.0 * 1.3, &t("Complexity"), gfx::font(14.0, 500), pal.muted);
            let sub = if self.cx.tension.is_empty() { t("how few moves keep the balance") } else { format!("{} · {}", t("how few moves keep the balance"), t("line: tension between the pieces")) };
            gfx::text_in_line(&p, title_r.right() + 10.0, y + 1.0, 14.0 * 1.3, &sub, gfx::font(12.5, 400), pal.faint);
            y += 14.0 * 1.3 + 10.0;
            let cb = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(bw, 72.0));
            gfx::box_rect(&p, cb, 8.0, pal.well, pal.line_soft);
            let cc = cb.shrink(1.0);
            let resp = kit.hit(cc, "gr-cx", true);
            let last = nodes.len().saturating_sub(1);
            let idx = |x: f32| -> usize { if last == 0 { 0 } else { (((x - cc.left() - 14.0) / (cc.width() - 28.0)) * last as f32).round().clamp(0.0, (last.max(1) - 1) as f32) as usize } };
            let hover = resp.hover_pos().map(|q| idx(q.x)).filter(|&i| i < v.len() && i < last);
            let resp = match hover {
                Some(i) => { let (sc, gd, mv) = v[i]; resp.on_hover_text(tn("{move}: {n} of {moves} moves keeps the balance (complexity {score}). Click to go there.", "{move}: {n} of {moves} moves keep the balance (complexity {score}). Click to go there.", gd as i64, &[("move", &self.move_name(nodes[i + 1])), ("moves", &mv.to_string()), ("score", &sc.to_string())])) }
                None => resp,
            };
            if resp.clicked() { if let Some(i) = hover { goto = Some(nodes[i]); } }
            self.paint_cx(&p, cc, &nodes, v, hover);
            y += 72.0 + 10.0;
            let gh = g.rows.len() as f32 * 13.0 * 1.45;
            gfx::paint_lines(&p, x0, y, 13.0 * 1.45, 13.0, g, pal.muted);
            y += gh + 24.0;
        }
        // ---- the time of each move, in line with the graphs above
        if let Some(g) = time_g {
            let title_r = gfx::text_in_line(&p, x0, y, 14.0 * 1.3, &t("Time"), gfx::font(14.0, 500), pal.muted);
            gfx::text_in_line(&p, title_r.right() + 10.0, y + 1.0, 14.0 * 1.3, &t("White above the line, Black below; in colour: little time left"), gfx::font(12.5, 400), pal.faint);
            y += 14.0 * 1.3 + 10.0;
            let tb = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(bw, TIME_BOX_H));
            gfx::box_rect(&p, tb, 8.0, pal.well, pal.line_soft);
            let step = (canvas.width() - 28.0) / ml.len().max(1) as f32;
            let strip = Rect::from_min_max(Pos2::new(canvas.left() + 14.0 + step, tb.top() + 5.0), Pos2::new(canvas.right() - 14.0, tb.bottom() - 5.0));
            if let Some(i) = self.paint_time_strip(&mut kit, "gr-time", strip, &ml) { goto = Some(ml[i]); }
            y += TIME_BOX_H + 10.0;
            let gh = g.rows.len() as f32 * 13.0 * 1.45;
            gfx::paint_lines(&p, x0, y, 13.0 * 1.45, 13.0, g, pal.muted);
            y += gh + 24.0;
        }
        // ---- columns
        let qx = x0;
        let sx = if one_col { x0 } else { x0 + col_w + 40.0 };
        let qy = y;
        let sy = if one_col { y + quality_h + 24.0 } else { y };
        // quality: number for White, dot, label (and symbol), dot, number for Black
        gfx::text_in_line(&p, qx, qy, 16.0 * 1.3, &t("Move quality"), gfx::font(16.0, 500), pal.text);
        let mut ry = qy + 16.0 * 1.3 + 12.0;
        let side = (col_w - label_w - 22.0 - 4.0 * 16.0) / 2.0;
        for k in QUALITY {
            let class = cmt::label_class(k);
            let (cw, cb) = (count(0, k), count(1, k));
            let cy = ry + 17.0;
            let nf = gfx::font(15.5, 400);
            gfx::text_in_line(&p, qx, ry + (34.0 - 22.0) / 2.0, 22.0, &cw.to_string(), nf.clone(), if cw > 0 { pal.text } else { pal.faint });
            let bwid = gfx::text_width(&p, &cb.to_string(), nf.clone());
            gfx::text_in_line(&p, qx + col_w - bwid, ry + (34.0 - 22.0) / 2.0, 22.0, &cb.to_string(), nf, if cb > 0 { pal.text } else { pal.faint });
            for (i, c) in [cw, cb].iter().enumerate() {
                let dx = if i == 0 { qx + side + 16.0 + 5.5 } else { qx + col_w - side - 16.0 - 5.5 };
                if *c > 0 { p.circle_filled(Pos2::new(dx, cy), 5.5, dot_color(class, &pal)); }
                else { p.circle_filled(Pos2::new(dx, cy), 2.0, theme::with_alpha(pal.faint, 0.6)); }
            }
            let lt = cmt::label_text(k);
            let sign = quality_sign(k);
            let lw_ = gfx::text_width(&p, &lt, gfx::font(14.5, 400)) + if sign.is_empty() { 0.0 } else { 6.0 + gfx::text_width(&p, sign, gfx::font(14.0, 700)) };
            let lx = qx + side + 16.0 + 11.0 + 16.0 + (label_w - lw_) / 2.0;
            let r = gfx::text_in_line(&p, lx, ry + (34.0 - 21.0) / 2.0, 21.0, &lt, gfx::font(14.5, 400), pal.text);
            if !sign.is_empty() { gfx::text_in_line(&p, r.right() + 6.0, ry + (34.0 - 21.0) / 2.0, 21.0, sign, gfx::font(14.0, 700), label_color(class, &pal).unwrap_or(pal.muted)); }
            ry += 34.0;
        }
        if let Some(g) = crit_g { gfx::paint_lines(&p, qx, ry + 10.0, 13.0 * 1.45, 13.0, g, pal.muted); }
        gfx::text_in_line(&p, sx, sy, 15.0 * 1.3, &t("Summary and key moments"), gfx::font(15.0, 500), pal.text);
        let mut yy = sy + 15.0 * 1.3 + 10.0;
        for (si, sent) in story.iter().enumerate() {
            let (g0, _) = &story_jobs[si];
            let hover_ply = {
                let r = Rect::from_min_size(Pos2::new(sx, yy), Vec2::new(col_w, g0.rows.len() as f32 * 21.7));
                let resp = kit.hit(r, ("story", si), true);
                let mut hp = None;
                if let Some(pos) = resp.hover_pos() { hp = self.story_hit(&p, sent, col_w, pos - Pos2::new(sx, yy)); }
                if hp.is_none() { kit.ui.ctx().set_cursor_icon(egui::CursorIcon::Default); }
                if resp.clicked() { if let Some(i) = hp { goto = Some(d.plies[i].1); } }
                hp
            };
            let (g, _) = self.story_galley(&p, sent, col_w, hover_ply);
            let n = g.rows.len() as f32;
            gfx::paint_lines(&p, sx, yy, 21.7, 14.0, g, pal.text);
            yy += n * 21.7 + 2.0;
        }
        let mut retry: Option<(NodeId, NodeId, f64)> = None;
        if d.moments.is_empty() && novelty.is_none() {
            gfx::text_in_line(&p, sx, yy + 10.0, 21.0, &t("No inaccuracies, mistakes or blunders."), gfx::font(14.0, 400), pal.muted);
        } else {
            yy += 12.0;
            if let Some(nv) = novelty {
                gfx::hline(&p, sx, sx + col_w, yy, pal.line_soft);
                let cy = yy + 1.0 + 20.0;
                let txt = t("Novelty");
                let pw = gfx::text_width(&p, &txt, gfx::font(12.5, 500)) + 18.0;
                let pr = Rect::from_min_size(Pos2::new(sx, cy - 10.0), Vec2::new(pw, 20.0));
                gfx::fill_rect(&p, pr, 6.0, if pal.dark { pal.panel3 } else { pal.panel });
                gfx::text_center(&p, pr.center(), &txt, gfx::font(12.5, 500), pal.muted);
                let mvt = self.move_name(nv);
                let mw_ = gfx::text_width(&p, &mvt, gfx::font(14.5, 600));
                let mr = Rect::from_min_size(Pos2::new(pr.right() + 12.0, cy - 10.0), Vec2::new(mw_, 20.0));
                let mresp = kit.hit(mr, "moment-nov", true).on_hover_text(t("Go to this move"));
                gfx::text_vcenter(&p, mr.left(), cy - 10.0, 20.0, &mvt, gfx::font(14.5, 600), if mresp.hovered() { pal.accent } else { pal.text });
                if mresp.clicked() { goto = Some(nv); }
                let lt = gfx::ellipsize(&p, &t("Leaves the titled players' games"), &gfx::font(13.0, 400), (sx + col_w - mr.right() - 12.0).max(20.0));
                gfx::text_vcenter(&p, mr.right() + 12.0, cy - 10.0, 20.0, &lt, gfx::font(13.0, 400), pal.faint);
                yy += 41.0;
            }
            for (mi, m) in d.moments.iter().enumerate() {
                let h = mh[mi];
                gfx::hline(&p, sx, sx + col_w, yy, pal.line_soft);
                let two = h > 41.0;
                let cy = if two { yy + 1.0 + 6.0 + 13.0 } else { yy + 1.0 + 20.0 };
                let mut x = sx;
                if let Some((class, k)) = m.lab {
                    let txt = cmt::label_text(k);
                    let pw = gfx::text_width(&p, &txt, gfx::font(12.5, 500)) + 18.0;
                    let pr = Rect::from_min_size(Pos2::new(x, cy - 10.0), Vec2::new(pw, 20.0));
                    let (bg, fg) = match label_color(class, &pal) { Some(c) if ["inaccuracy", "mistake", "blunder"].contains(&class) => (theme::with_alpha(c, 0.18), c), _ => (if pal.dark { pal.panel3 } else { pal.panel }, pal.muted) };
                    gfx::fill_rect(&p, pr, 6.0, bg);
                    gfx::text_center(&p, pr.center(), &txt, gfx::font(12.5, 500), fg);
                    x = pr.right() + 12.0;
                }
                let mvt = self.move_name(m.n);
                let mw_ = gfx::text_width(&p, &mvt, gfx::font(14.5, 600));
                let mr = Rect::from_min_size(Pos2::new(x, cy - 10.0), Vec2::new(mw_, 20.0));
                let mresp = kit.hit(mr, ("moment", mi), true).on_hover_text(t("Go to this move"));
                gfx::text_vcenter(&p, x, cy - 10.0, 20.0, &mvt, gfx::font(14.5, 600), if mresp.hovered() { pal.accent } else { pal.text });
                if mresp.clicked() { goto = Some(m.n); }
                x = mr.right() + 12.0;
                gfx::text_vcenter(&p, x, cy - 10.0, 20.0, &format!("{} → {}", fmt(m.be), fmt(m.ae)), gfx::font(13.0, 400), pal.faint);
                let by = if two { cy + 26.0 } else { cy };
                // Retry, shown while the mouse is over the row, turns the position before the move into a puzzle
                let row = Rect::from_min_size(Pos2::new(sx, yy), Vec2::new(col_w, h));
                let rr = Rect::from_min_size(Pos2::new(sx + col_w - retry_w, by - 12.0), Vec2::new(retry_w, 24.0));
                let rresp = kit.hit(rr, ("retry", mi), true).on_hover_text(t("Find the better move yourself (Training)"));
                if kit.ui.rect_contains_pointer(row) || rresp.hovered() {
                    if rresp.hovered() { gfx::fill_rect(&p, rr, 6.0, pal.panel2); }
                    gfx::text_center(&p, rr.center(), &t("Retry"), gfx::font(12.0, 500), if rresp.hovered() { pal.text } else { pal.muted });
                }
                if rresp.clicked() { retry = Some((m.p, m.n, m.loss)); }
                if self.cm.engine.get(&m.p).is_some_and(|e| !e.pv.is_empty()) {
                    let bt = tv("Better: {move}", &[("move", &self.pv_san(m.p, 1))]);
                    let btw = gfx::text_width(&p, &bt, gfx::font(13.0, 400));
                    let br = gfx::text_vcenter(&p, sx + col_w - retry_w - 6.0 - btw, by - 10.0, 20.0, &bt, gfx::font(13.0, 400), pal.muted);
                    kit.ui.interact(br, kit.ui.id().with(("better", mi)), egui::Sense::hover()).on_hover_text(tv("better: {line}", &[("line", &self.pv_san(m.p, 3))]));
                }
                yy += h;
            }
        }
        // ---- the note about new puzzles, and the text at the bottom
        let mut fy = y + cols_h + 24.0;
        if let Some(g) = note_g { let gh = g.rows.len() as f32 * 13.5 * 1.45; gfx::paint_lines(&p, x0, fy, 13.5 * 1.45, 13.5, g, pal.text); fy += gh + 24.0; }
        gfx::paint_lines(&p, x0, fy, 18.0, 12.0, foot_g, pal.faint);
        drop(kit);
        self.svg = svg;
        // ---- buttons
        let n_btn = buttons.len();
        match clicked {
            Some(i) if i + 1 == n_btn => close = true,
            Some(i) if i + 2 == n_btn => { self.save_annotated(); }
            Some(i) if i + 3 == n_btn => {
                let doc = self.report_page(&d, &report_page::PageTexts { story: &story, novelty, critical: crit_text.as_deref(), hard: cx_text.as_deref(), time: time_s.as_deref(), foot: &foot });
                self.doc_out(&format!("{}: {} – {}", t("Game report"), names[0], names[1]), &doc, true);
            }
            Some(0) => {
                let text = review::story_text(&story);
                let r = self.game.root;
                self.add_comment(r, &text);
                self.show_toast(&t("Added as the comment before the first move"), false);
            }
            _ => {}
        }
        if let Some(n) = goto { close = true; self.board.cancel_anim(); self.game.go_to(n); self.changed(false); }
        if ui.ctx().input(|i| i.key_pressed(Key::Enter)) && clicked.is_none() { close = true; }
        self.report = if close || retry.is_some() { None } else { Some(st) };
        if let Some((pn, nn, loss)) = retry {
            let pv = self.cm.engine.get(&pn).map(|e| e.pv.clone()).unwrap_or_default();
            let c = ui.ctx().clone();
            self.retry_moment(&c, pn, nn, loss, pv);
        }
    }

    /// The first moves of the engine's line in a position, in SAN
    fn pv_san(&self, p: NodeId, max: usize) -> String {
        let Some(e) = self.cm.engine.get(&p) else { return String::new() };
        let mut pos = self.game.node(p).pos;
        let mut out = vec![];
        for u in e.pv.iter().take(max) {
            let Some(m) = pos.move_from_uci(u) else { break };
            out.push(local_san(&pos.to_san(&m)));
            pos = pos.apply(&m);
        }
        out.join(" ")
    }

    /// A sentence of the story as wrapped text with its moves in semibold (the one under the mouse in the accent
    /// colour). Also returns the ranges of characters of the moves.
    fn story_galley(&self, p: &egui::Painter, sent: &[Part], width: f32, hover: Option<usize>) -> (std::sync::Arc<egui::Galley>, Vec<(usize, usize, usize)>) {
        let mut job = egui::text::LayoutJob::default();
        let mut ranges = vec![];
        let mut at = 0usize;
        for part in sent {
            let (f, c) = match part.ply { Some(i) => (gfx::font(14.0, 600), if hover == Some(i) { self.pal.accent } else { self.pal.text }), None => (gfx::font(14.0, 400), self.pal.text) };
            let n = part.text.chars().count();
            if let Some(i) = part.ply { ranges.push((at, at + n, i)); }
            at += n;
            job.append(&part.text, 0.0, egui::TextFormat { font_id: f, color: c, line_height: Some(21.7), ..Default::default() });
        }
        job.wrap.max_width = width;
        (p.layout_job(job), ranges)
    }

    fn story_hit(&self, p: &egui::Painter, sent: &[Part], width: f32, at: Vec2) -> Option<usize> {
        let (g, ranges) = self.story_galley(p, sent, width, None);
        if at.y < 0.0 || at.y > g.rows.len() as f32 * 21.7 { return None; }
        let c = g.cursor_from_pos(at).index.0;
        // a text cursor lies between two characters, but here the character under the mouse is needed
        let row = g.rows.iter().find(|r| at.y >= r.min_y() && at.y < r.max_y())?;
        if at.x > row.rect().right() { return None; }
        ranges.iter().find(|(a, b, _)| c >= *a && c < *b || (c == *b && c > *a && at.x <= row.rect().right())).map(|x| x.2)
    }

    /// The strip of the complexity: one bar per position, as high as its complexity, at the same x as the evaluation
    /// curve above. The bars have the colour of the curve. A hard position (CX_HARD or more) is grey, and it has the
    /// colour of the label when the move played there was a mistake or a blunder. A thin line marks CX_HARD.
    fn paint_cx(&self, p: &egui::Painter, c: Rect, nodes: &[NodeId], v: &[(u8, u16, u16)], hover: Option<usize>) {
        let pal = &self.pal;
        let (_, line, _) = course_colors(pal);
        let (l, r, top, bottom) = (c.left() + 14.0, c.right() - 14.0, c.top() + 8.0, c.bottom() - 8.0);
        let n = nodes.len();
        if n < 2 { return; }
        let step = (r - l) / (n - 1) as f32;
        let xs = |i: usize| l + i as f32 * step;
        let bar_w = (step * 0.62).clamp(1.5, 7.0);
        let hy = (bottom - (bottom - top) * CX_HARD as f32 / 100.0).round() + 0.5;
        p.add(egui::Shape::dashed_line(&[Pos2::new(l, hy), Pos2::new(r, hy)], egui::Stroke::new(1.0, theme::with_alpha(pal.faint, 0.45)), 3.0, 3.0));
        for i in 0..(n - 1).min(v.len()) {
            let sc = v[i].0;
            let h = ((bottom - top) * sc as f32 / 100.0).max(1.0);
            let x = xs(i);
            let mut col = if sc >= CX_HARD { theme::with_alpha(pal.muted, 0.6) } else { theme::with_alpha(line, 0.7) };
            if sc >= CX_HARD {
                let loss = self.loss_at(nodes, i + 1);
                if loss >= review::LOSS_BLUNDER { col = pal.blunder; } else if loss >= review::LOSS_MISTAKE { col = pal.mistake; }
            }
            if hover == Some(i) { col = pal.text; }
            p.rect_filled(Rect::from_min_max(Pos2::new(x - bar_w / 2.0, bottom - h), Pos2::new(x + bar_w / 2.0, bottom)), 1.0, col);
        }
        // The tension of the same positions as a thin line. The scale starts at 500, so that a quiet game stays low
        // instead of filling the strip.
        let top_t = self.cx.tension.iter().take(n).map(|t| t.0).max().unwrap_or(0).max(500) as f32;
        let pts: Vec<Pos2> = self.cx.tension.iter().take(n).enumerate().map(|(i, t)| Pos2::new(xs(i), bottom - (bottom - top) * t.0 as f32 / top_t)).collect();
        if pts.len() > 1 { p.add(egui::Shape::line(pts, egui::Stroke::new(1.2, theme::with_alpha(pal.text, 0.5)))); }
    }

    fn paint_course(&self, p: &egui::Painter, c: Rect, nodes: &[NodeId], worst: Option<&Moment>) {
        let pal = &self.pal;
        let (fill, line, tip) = course_colors(pal);
        let (w, hgt) = (c.width(), c.height());
        let (l, r, top, bottom) = (c.left() + 14.0, c.left() + w - 14.0, c.top() + 16.0, c.top() + hgt - 26.0);
        let mid = (top + bottom) / 2.0;
        let xs = |i: usize| l + if nodes.len() > 1 { i as f32 / (nodes.len() - 1) as f32 * (r - l) } else { (r - l) / 2.0 };
        let mut wc = 0.5f32;
        let pts: Vec<Pos2> = nodes.iter().enumerate().map(|(i, &n)| { if let Some(e) = cmt::eval_of(&self.game, &self.cm.engine, n) { wc = e.win() as f32; } Pos2::new(xs(i), mid - (wc - 0.5) * (bottom - top)) }).collect();
        let curve = smooth(&pts);
        fill_to_base(p, &curve, mid, fill);
        let my = mid.round() + 0.5;
        p.add(egui::Shape::dashed_line(&[Pos2::new(l, my), Pos2::new(r, my)], egui::Stroke::new(1.0, theme::with_alpha(pal.faint, 0.6)), 3.0, 3.0));
        p.add(egui::Shape::line(curve, egui::Stroke::new(1.6, line)));
        // move numbers
        let plies = nodes.len() - 1;
        let full = plies.div_ceil(2);
        let step = if full > 60 { 20 } else if full > 30 { 10 } else { 5 };
        for (i, m) in axis_moves(&self.game, nodes, step) {
            let s = m.to_string();
            let tw = gfx::text_width(p, &s, gfx::font(12.0, 400));
            gfx::text_in_line(p, xs(i) - tw / 2.0, c.top() + hgt - 8.0 - 12.0, 14.0, &s, gfx::font(12.0, 400), pal.faint);
        }
        for (k, &n) in nodes.iter().enumerate() {
            if !self.game.node(n).parent.is_some_and(|pp| self.rev.critical.contains(&pp)) { continue; }
            let x = xs(k).round();
            p.rect_filled(Rect::from_min_size(Pos2::new(x - 1.0, c.top() + 3.0), Vec2::new(2.0, 7.0)), 0.0, if self.rev.great.contains(&n) { pal.great } else { pal.muted });
        }
        let Some(mk) = worst else { return };
        let Some(i) = nodes.iter().position(|&x| x == mk.n).filter(|&i| i > 0) else { return };
        let pt = pts[i];
        let class = mk.lab.map(|l| l.0).unwrap_or("mistake");
        let col = match class { "blunder" => pal.blunder, "inaccuracy" => pal.dubious, _ => pal.mistake };
        p.circle_filled(pt, 4.5, col);
        p.circle_stroke(pt, 4.5, egui::Stroke::new(2.0, pal.panel2));
        let text = format!("{}  {}", self.move_name(mk.n), fmt(mk.ae));
        let tw = gfx::text_width(p, &text, gfx::font(12.5, 600)) + 16.0;
        let th = 24.0;
        let bx = (pt.x - tw / 2.0).clamp(c.left() + 4.0, c.left() + w - tw - 4.0);
        let by = if pt.y - th - 10.0 < c.top() + 2.0 { pt.y + 10.0 } else { pt.y - th - 10.0 };
        let br = Rect::from_min_size(Pos2::new(bx, by), Vec2::new(tw, th));
        gfx::box_rect(p, br, 6.0, tip, pal.line);
        gfx::text_vcenter(p, bx + 8.0, by, th, &text, gfx::font(12.5, 600), pal.text);
    }
}

#[cfg(test)]
mod tests {
    impl crate::app::RsApp {
        /// Writes the comment on every move, without the dialog for saving at the end
        pub fn comment_moves_for_test(&mut self) {
            self.comments = Some(super::CommentJob { nodes: self.game.mainline(), i: 0, waiting: None, added: 0, save_after: false });
            self.comment_tick();
        }
        pub fn comments_running(&self) -> bool { self.comments.is_some() }
    }

    use super::*;

    #[test]
    fn a_mate_on_the_board_is_a_result() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let mut end = |pgn: &str| { a.game = crate::chess::pgn::parse_game(pgn).unwrap(); a.game_end() };
        assert_eq!(end("1. f3 e5 2. g4 Qh4# *"), ("0-1".into(), "checkmate".into()));
        assert_eq!(end("1. f3 e5 *"), ("*".into(), "".into()));
        assert_eq!(end("[Termination \"Time forfeit\"]\n\n1. f3 e5 1-0"), ("1-0".into(), "time forfeit".into()));
    }

    #[test]
    fn move_numbers_under_the_graph() {
        let axis = |pgn: &str| { let g = crate::chess::pgn::parse_game(pgn).unwrap(); let n: Vec<NodeId> = std::iter::once(g.root).chain(g.mainline()).collect(); axis_moves(&g, &n, 5) };
        assert_eq!(axis("1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O Be7 6. Re1 b5"), [(1, 1), (9, 5)]);
        assert_eq!(axis("[SetUp \"1\"]\n[FEN \"8/5pk1/6p1/8/3R4/6P1/r4PK1/8 b - - 0 41\"]\n\n41... Ra5 42. Rd7 Ra2 43. Rb7 Kf6 44. Rb6+ Kf5 45. Rb5+ Ke4"), [(1, 41), (8, 45)]);
    }

    #[test]
    fn novelty_sentence() {
        let row = |s: &str| s.split(' ').map(String::from).collect::<Vec<_>>();
        let alts = theory_alts(&[row("th 1 900"), row("alt b7c6 Bb7 1205 3 1 1"), row("alt b8c6 Nc6 3 1 1 1"), row("alt h7h5 h5 2 1 1 0"), row("alt a7a5 a5 1 0 1 0")]);
        assert_eq!(alts.len(), 4);
        assert_eq!(novelty_text("9...", "h6", &alts[..2]), "9...h6 is a new move. The titled players' games went on with 9...Bb7 (1,205), 9...Nc6 (3).");
        assert!(novelty_text("9...", "h6", &alts).ends_with("9...Nc6 (3), 9...h5 (2)."), "only the three most played moves");
        assert_eq!(novelty_text("3.", "Bb5", &[]), "3.Bb5 is a new move. No other of the titled players' games went on from this position.");
    }
}

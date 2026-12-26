// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Deep Analysis: rsengine grows a tree of lines from the position on the board ("go deep",
//! engine/src/search/deep.cpp), and after every round the tree is written into the notation as variations. The game
//! menu (⋯) is here too.

use std::collections::{HashMap, HashSet};
use std::time::Instant;

use egui::{Color32, Key, Pos2, Rect, Vec2};

use super::RsApp;
use crate::chess::game::NodeId;
use crate::chess::position::{Color as Side, Position, START_FEN};
use crate::engine::{self, Go, Info, Job};
use crate::gfx;
use crate::i18n::{keys, t, tn, tv};
use crate::theme;
use crate::widgets::Kit;

/// The choices for the time (in ms, 0 = until stopped) and for the number of lines at the start
pub const DEEP_TIMES: [(u32, &str); 5] = [(60000, "1 min"), (300000, "5 min"), (900000, "15 min"), (3600000, "1 hour"), (0, "Until stopped")];
pub const DEEP_LINES: [(u32, &str); 3] = [(2, "2 lines"), (3, "3 lines"), (4, "4 lines")];
/// how many moves of the engine's line are shown after the last move of the tree
const TAIL_PLIES: usize = 8;

#[derive(Clone, Debug)]
pub struct DeepNode { pub id: i64, pub parent: i64, pub uci: String, pub depth: u32, pub cp: Option<i32>, pub mate: Option<i32>, pub pv: Vec<String> }

#[derive(Clone, Debug, Default)]
pub struct Report { pub depth: u32, pub size: u64, pub nodes: Vec<DeepNode> }

/// Collects "info string deep ..." lines into reports about the tree. feed() returns a report at "deep end".
#[derive(Default)]
pub struct DeepReader { cur: Option<Report> }

fn is_uci(m: &str) -> bool {
    let b = m.as_bytes();
    (b.len() == 4 || b.len() == 5) && (b'a'..=b'h').contains(&b[0]) && (b'1'..=b'8').contains(&b[1]) && (b'a'..=b'h').contains(&b[2]) && (b'1'..=b'8').contains(&b[3])
        && (b.len() == 4 || b"qrbn".contains(&b[4]))
}

impl DeepReader {
    pub fn feed(&mut self, text: &str) -> Option<Report> {
        let t: Vec<&str> = text.split_whitespace().collect();
        if t.first() != Some(&"deep") { return None; }
        match t.get(1).copied() {
            Some("begin") => {
                let mut r = Report::default();
                let mut i = 2;
                while i + 1 < t.len() {
                    match t[i] { "depth" => r.depth = t[i + 1].parse().unwrap_or(0), "size" => r.size = t[i + 1].parse().unwrap_or(0), _ => {} }
                    i += 2;
                }
                self.cur = Some(r);
                None
            }
            Some("end") => { let done = self.cur.take()?; if done.nodes.is_empty() { None } else { Some(done) } }
            Some("node") => {
                let cur = self.cur.as_mut()?;
                // node <id> <parent> <move|-> <depth> score cp|mate <n> pv <moves...>
                if t.len() < 9 || t[6] != "score" { return None; }
                let (Ok(id), Ok(parent)) = (t[2].parse::<i64>(), t[3].parse::<i64>()) else { return None };
                let v: i32 = t[8].parse().ok()?;
                let uci = t[4].to_string();
                if id != 0 && !is_uci(&uci) { return None; }
                let pv = if t.get(9) == Some(&"pv") { t[10..].iter().filter(|m| is_uci(m)).map(|m| m.to_string()).collect() } else { vec![] };
                let (cp, mate) = if t[7] == "mate" { (None, Some(v)) } else { (Some(v), None) };
                cur.nodes.push(DeepNode { id, parent, uci, depth: t[5].parse().unwrap_or(0), cp, mate, pv });
                None
            }
            _ => None,
        }
    }
}

/// The evaluation at the end of a line, from White's point of view: "+0.31/18", "#3"
fn line_label(dn: &DeepNode, pos: &Position, depth: u32) -> String {
    if dn.mate == Some(0) { return String::new(); }
    let s = if pos.turn == Side::W { 1 } else { -1 };
    let (cp, mate) = (dn.cp.map(|c| c * s), dn.mate.map(|m| m * s));
    let f = engine::format_score(cp, mate);
    if depth > 0 && mate.is_none() { format!("{f}/{depth}") } else { f }
}

/// What the previous report added; it is removed before the next one is written.
#[derive(Default)]
pub struct Track { created: HashSet<NodeId>, comments: HashMap<NodeId, String> }

pub struct DeepRun {
    pub root: NodeId,
    ms: u64,
    tag: u64,
    t0: Instant,
    was_on: bool,
    stopped: bool,
    reader: DeepReader,
    track: Track,
    pub last: Option<Report>,
    /// the first lines of the tree for the engine panel (White's point of view), and the line with the statistics
    pub lines: Vec<Option<Info>>,
    pub stats: String,
    /// the search waits until the engine has started
    pending: Option<Job>,
}

#[derive(Clone)]
pub struct DeepAsk { ms: u32, lines: u32 }

/// An open menu: its items (label, shortcut, key of the action) and its place
#[derive(Clone)]
pub struct Menu { pub at: Pos2, pub items: Vec<Option<(String, String, &'static str)>> }

fn clock(ms: u64) -> String {
    let s = ms / 1000;
    if s >= 3600 { format!("{}:{:02}:{:02}", s / 3600, (s / 60) % 60, s % 60) } else { format!("{}:{:02}", s / 60, s % 60) }
}

impl RsApp {
    /// Writes a report under the root. Lines that the user changed are kept. Returns the node to show.
    fn apply_deep_tree(&mut self, root: NodeId, rep: &Report, track: &mut Track) -> NodeId {
        let g = &mut self.game;
        // 1. keep what the user changed
        let list: Vec<NodeId> = track.created.iter().copied().collect();
        for n in list {
            if !track.created.contains(&n) { continue; }
            let nd = g.node(n);
            let touched = nd.comment != track.comments.get(&n).cloned().unwrap_or_default() || !nd.pre_comment.is_empty() || !nd.nags.is_empty() || !nd.shapes.is_empty()
                || nd.children.iter().any(|c| !track.created.contains(c));
            if touched { let mut x = Some(n); while let Some(y) = x { if !track.created.remove(&y) { break; } x = g.node(y).parent; } }
        }
        // 2. remember the place of the board as moves from the root
        let mut path: Option<Vec<String>> = None;
        let mut up = vec![];
        let mut x = Some(g.current);
        while let Some(y) = x { if y == root { up.reverse(); path = Some(up); break; } up.push(g.node(y).uci.clone()); x = g.node(y).parent; }
        // 3. remove the previous report
        for &n in &track.created {
            if let Some(p) = g.node(n).parent { if !track.created.contains(&p) { g.node_mut(p).children.retain(|&c| c != n); } }
        }
        track.created.clear();
        track.comments.clear();
        // 4. add the new tree, and after each of its leaves the engine's line
        fn add(g: &mut crate::chess::game::Game, created: &mut HashSet<NodeId>, root: NodeId, at: NodeId, uci: &str) -> Option<NodeId> {
            if let Some(&old) = g.node(at).children.iter().find(|&&c| g.node(c).uci == uci) { return Some(old); }
            // the game, or a line by the user, is never extended beyond its last move, except at the root
            if at != root && !created.contains(&at) && g.node(at).children.is_empty() { return None; }
            let m = g.node(at).pos.move_from_uci(uci)?;
            let n = g.play(&m, at);
            created.insert(n);
            Some(n)
        }
        let mut by_id: HashMap<i64, NodeId> = HashMap::from([(0, root)]);
        let mut kids: HashMap<i64, u32> = HashMap::new();
        for dn in &rep.nodes { if dn.id != 0 { *kids.entry(dn.parent).or_default() += 1; } }
        let depth_of: HashMap<i64, u32> = rep.nodes.iter().map(|d| (d.id, d.depth)).collect();
        for dn in &rep.nodes {
            let at = if dn.id == 0 { root } else {
                let Some(&p) = by_id.get(&dn.parent) else { continue };
                let Some(a) = add(g, &mut track.created, root, p, &dn.uci) else { continue };
                by_id.insert(dn.id, a);
                a
            };
            if kids.get(&dn.id).copied().unwrap_or(0) > 0 || dn.id == 0 { continue; }
            let mut end = at;
            for u in dn.pv.iter().take(TAIL_PLIES) { match add(g, &mut track.created, root, end, u) { Some(c) => end = c, None => break } }
            if track.created.contains(&end) && g.node(end).comment.is_empty() {
                let depth = if dn.depth > 0 { dn.depth } else { depth_of.get(&dn.parent).copied().unwrap_or(0).saturating_sub(1) };
                let pos = g.node(at).pos;
                let c = line_label(dn, &pos, depth);
                if !c.is_empty() { g.node_mut(end).comment = c.clone(); track.comments.insert(end, c); }
            }
        }
        // 5. go back to the same line, as far as it still exists
        match path {
            Some(p) => { let mut n = root; for u in p { match g.node(n).children.iter().find(|&&c| g.node(c).uci == u) { Some(&c) => n = c, None => break } } n }
            None => g.current,
        }
    }

    /// The menu item: asks for the time and the number of lines, or stops a Deep Analysis that is running.
    pub(super) fn deep_click(&mut self) {
        if let Some(d) = &mut self.deep { d.stopped = true; if d.pending.is_some() { self.deep_finish(false); return; } let mut ev = vec![]; self.engine.stop(&mut ev); return; }
        if self.run.is_some() { self.show_toast(&t("A game analysis is running; stop it first"), false); return; }
        if self.long_job() { self.show_toast(&t("An analysis is already running"), false); return; }
        if self.game.outcome(self.game.current).is_some() { self.show_toast(&t("The game is over in this position"), false); return; }
        let ms = if DEEP_TIMES.iter().any(|x| x.0 == self.s.deep_ms) { self.s.deep_ms } else { 300000 };
        let lines = if (2..=4).contains(&self.s.deep_lines) { self.s.deep_lines } else { 3 };
        self.deep_ask = Some(DeepAsk { ms, lines });
    }

    pub(super) fn deep_start(&mut self, ctx: &egui::Context, ms: u64, lines: u32) {
        if self.long_job() { return; }
        if !self.ensure_engine(ctx) { if let Some(e) = self.engine_error.clone() { self.show_toast(&e, true); } return; }
        if !self.engine.name.is_empty() && !self.engine.name.to_lowercase().starts_with("rsengine") {
            self.show_toast(&t("Deep Analysis needs rsengine as the main engine (Settings → Engine file)"), true);
            return;
        }
        self.snapshot();
        let root = self.game.current;
        let was_on = self.engine_on;
        let mut ev = vec![];
        self.engine.stop(&mut ev);
        self.search_tag += 1;
        let tag = self.search_tag;
        self.search_node = None;
        let moves: Vec<String> = self.game.path(root).iter().map(|&x| self.game.node(x).uci.clone()).collect();
        let job = Job { tag, fen: self.game.start_fen.clone(), moves, go: Go::Deep { movetime: ms, lines }, multipv: None, searchmoves: vec![] };
        self.deep = Some(DeepRun { root, ms, tag, t0: Instant::now(), was_on, stopped: false, reader: DeepReader::default(), track: Track::default(), last: None, lines: vec![], stats: t("Deep Analysis"), pending: Some(job) });
        self.deep_tick();
    }

    /// A move of the tree was played in the game: the next report must not take it away.
    pub(super) fn deep_release(&mut self, n: NodeId) {
        let Some(d) = &mut self.deep else { return };
        if d.track.created.remove(&n) && d.track.comments.remove(&n).as_ref() == Some(&self.game.node(n).comment) { self.game.node_mut(n).comment.clear(); }
    }

    #[cfg(test)]
    pub(super) fn deep_for_test(&mut self) {
        self.deep = Some(DeepRun { root: self.game.current, ms: 0, tag: 0, t0: Instant::now(), was_on: false, stopped: false, reader: DeepReader::default(), track: Track::default(), last: None, lines: vec![], stats: String::new(), pending: None });
    }

    /// Starts the search when the engine is ready.
    pub(super) fn deep_tick(&mut self) {
        let Some(d) = &mut self.deep else { return };
        if d.pending.is_none() { return; }
        if !self.engine.running() { self.deep_finish(true); return; }
        if self.engine.state == engine::State::Starting { return; }
        let job = d.pending.take().unwrap();
        d.t0 = Instant::now();
        let mut ev = vec![];
        self.engine.search(job, &mut ev);
    }

    /// Handles "info string deep ..." while a Deep Analysis is running.
    pub(super) fn deep_line(&mut self, text: &str) {
        let Some(d) = &mut self.deep else { return };
        let Some(rep) = d.reader.feed(text) else { return };
        let root = d.root;
        let mut track = std::mem::take(&mut d.track);
        let before = self.game.current;
        let now = self.apply_deep_tree(root, &rep, &mut track);
        self.game.go_to(now);
        // the first lines for the panel: first move, evaluation (White's point of view), depth
        let rp = self.game.node(root).pos;
        let mut lines = vec![];
        for dn in rep.nodes.iter().filter(|x| x.id != 0 && x.parent == 0) {
            let Some(m) = rp.move_from_uci(&dn.uci) else { continue };
            let after_white = rp.apply(&m).turn == Side::W;
            let s = if after_white { 1 } else { -1 };
            let kid_pv = rep.nodes.iter().find(|x| x.parent == 0 && x.uci == dn.uci).map(|x| x.pv.clone()).unwrap_or_default();
            let mut pv = vec![dn.uci.clone()];
            pv.extend(kid_pv);
            lines.push(Some(Info { depth: Some(dn.depth), seldepth: None, multipv: None, nodes: None, nps: None, time: None, hashfull: None, tbhits: None,
                cp: dn.cp.map(|c| c * s), mate: dn.mate.map(|m| m * s), bound: None, wdl: None, pv, string: None }));
        }
        let d = self.deep.as_mut().unwrap();
        d.track = track;
        d.stats = format!("{} · {}", tv("depth {n}", &[("n", &rep.depth.to_string())]), tn("{n} position", "{n} positions", rep.size as i64, &[]));
        d.lines = lines;
        d.last = Some(rep);
        self.changed(true);
        if self.game.current == before { self.scroll_to_current = false; }
    }

    pub(super) fn deep_best(&mut self, tag: u64) -> bool {
        if !self.deep.as_ref().is_some_and(|d| d.tag == tag) { return false; }
        self.deep_finish(false);
        true
    }

    pub(super) fn deep_cancelled(&mut self, tag: u64) { if self.deep.as_ref().is_some_and(|d| d.tag == tag) { self.deep_finish(true); } }

    pub(super) fn deep_finish(&mut self, lost: bool) {
        let Some(d) = self.deep.take() else { return };
        match &d.last {
            None => self.show_toast(&if lost && !d.stopped { t("Deep Analysis did not start (engine closed?)") } else { t("Deep Analysis stopped before the first round") }, true),
            Some(rep) => {
                let kept = d.track.created.iter().filter(|&&n| self.game.node(n).parent.is_some_and(|p| !d.track.created.contains(&p))).count();
                self.show_toast(&tv("Deep Analysis {x}: depth {depth}, {count}, {count2} in the notation", &[("x", &if d.stopped { t("stopped") } else { t("finished") }),
                    ("depth", &rep.depth.to_string()), ("count", &tn("{n} position", "{n} positions", rep.size as i64, &[])), ("count2", &tn("{n} new line", "{n} new lines", kept as i64, &[]))]), false);
            }
        }
        self.changed(true);
        if d.was_on && self.engine_on { self.start_analysis(); }
    }

    /// The text and the share of the progress bar while a Deep Analysis is running
    pub(super) fn deep_progress(&self) -> Option<(String, f32)> {
        let d = self.deep.as_ref()?;
        let el = d.t0.elapsed().as_millis() as u64;
        let dd = d.last.as_ref().map(|r| format!(" · {}", tv("depth {n}", &[("n", &r.depth.to_string())]))).unwrap_or_default();
        let x = if d.ms > 0 { format!(" / {}", clock(d.ms)) } else { String::new() };
        let label = if d.last.is_none() && el < 800 { t("Deep Analysis: starting…") } else { tv("Deep Analysis{d} · {time}{x}", &[("d", &dd), ("time", &clock(el)), ("x", &x)]) };
        Some((label, if d.ms > 0 { (el as f32 / d.ms as f32).min(1.0) } else { 0.0 }))
    }

    /// The dialog: the time and the number of lines at the start
    pub(super) fn deep_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.deep_ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let bw = 600.0f32.min(full.width() - 40.0) - 2.0 - 40.0;
        let times: Vec<String> = DEEP_TIMES.iter().map(|x| t(x.1)).collect();
        let lines: Vec<String> = DEEP_LINES.iter().map(|x| t(x.1)).collect();
        let hint = t("rsengine builds a tree of the best lines from this position: deep along the main line, with a branch wherever more than one move is good. Each round goes deeper. The lines appear in the notation as variations and update while it runs; the game’s own moves stay as they are. Ctrl+Z removes them all.");
        let hg = gfx::galley_lines(&p0, &hint, gfx::font(12.0, 400), pal.faint, bw, 12.0 * 1.45);
        let rows_of = |opts: &[String], wrap: bool| super::form::seg_rows(&p0, opts, bw, wrap);
        let tr = rows_of(&times, true);
        let lr = rows_of(&lines, false);
        let seg_h = |rows: &Vec<Vec<(usize, f32)>>| super::form::seg_height(rows.len());
        let body_h = 23.0 + seg_h(&tr) + 16.0 + 23.0 + seg_h(&lr) + 16.0 + hg.rows.len() as f32 * 12.0 * 1.45;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "deep", &t("Deep Analysis"), 600.0, body_h, &[t("Cancel"), t("Start")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
        let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
        let mut y = body.top();
        let ti = DEEP_TIMES.iter().position(|x| x.0 == d.ms).unwrap_or(1);
        if let Some(i) = seg_control(&mut kit, &p, body, &mut y, &t("Time"), &times, &tr, ti, "deep-time") { d.ms = DEEP_TIMES[i].0; }
        let li = DEEP_LINES.iter().position(|x| x.0 == d.lines).unwrap_or(1);
        if let Some(i) = seg_control(&mut kit, &p, body, &mut y, &t("Lines at the start"), &lines, &lr, li, "deep-lines") { d.lines = DEEP_LINES[i].0; }
        gfx::paint_lines(&p, body.left(), y, 12.0 * 1.45, 12.0, hg, pal.faint);
        drop(kit);
        self.svg = svg;
        if clicked == Some(1) || (ui.ctx().input(|i| i.key_pressed(Key::Enter)) && clicked.is_none()) {
            self.deep_ask = None;
            self.s.deep_ms = d.ms;
            self.s.deep_lines = d.lines;
            self.s.save();
            let ctx = ui.ctx().clone();
            self.deep_start(&ctx, d.ms as u64, d.lines);
            return;
        }
        self.deep_ask = if close || clicked == Some(0) { None } else { Some(d) };
    }

    // ------------------------------------------------------------------ the game menu (⋯)

    pub(super) fn open_game_menu(&mut self, anchor: Rect) {
        let mut items = vec![
            Some((t("New game"), "Ctrl+N".to_string(), "new")),
            Some((t("New game tab"), "Ctrl+T".to_string(), "gm-tab")),
            Some((t("Scratch board from this position"), String::new(), "gm-scratch")),
            Some((t("Chess960: random start position"), String::new(), "960r")), Some((t("Chess960: start position number…"), String::new(), "960n")), None,
            Some((t("Save to database"), "Ctrl+S".to_string(), "gm-save")),
            Some((t("Copy FEN"), String::new(), "fen")), Some((t("Copy PGN"), String::new(), "pgn")), Some((t("Copy PGN (no comments or variations)"), String::new(), "pgn-plain")),
            Some((t("Copy the engine lines"), String::new(), if self.live_lines().is_empty() { "" } else { "gm-lines" })),
        ];
        items.push(Some((t("Print, PDF or HTML…"), "Ctrl+P".to_string(), "print")));
        items.push(None);
        items.push(Some((if self.deep.is_some() { t("Stop Deep Analysis") } else { t("Deep Analysis…") }, String::new(), "deep")));
        items.push(Some((t("Why not this move?"), "Shift+E".to_string(), "gm-why")));
        items.push(Some((t("Explain the engine’s line"), String::new(), if self.live_lines().is_empty() { "" } else { "gm-walk" })));
        items.push(Some((t("Practical chances…"), String::new(), "gm-practical")));
        items.push(Some((if self.md.playout.is_some() { t("Stop playing out") } else { t("Play out the position…") }, String::new(), "gm-playout")));
        items.push(Some((t("Repertoire…"), String::new(), "gm-rep")));
        items.push(Some((t("Replay training (guess the moves)…"), String::new(), "gm-replay")));
        items.push(Some((t("Opening book…"), String::new(), "gm-book")));
        let cur = self.game.cur();
        items.push(Some((if cur.quiz.is_some() { t("Edit the training question here…") } else { t("Training question at this position…") }, String::new(), if cur.children.is_empty() { "" } else { "gm-quizedit" })));
        let n = self.quiz_count();
        items.push(Some((if n > 0 { tv("Solve the training questions ({n})", &[("n", &n.to_string())]) } else { t("Solve the training questions (none in this game)") }, String::new(), if n > 0 { "gm-quiz" } else { "" })));
        self.menu = Some(Menu { at: Pos2::new(anchor.right() - 260.0, anchor.bottom() + 4.0), items });
    }

    /// Paints an open menu. It is at least 236px wide; the items have 7/10 padding, and the separators have margins
    /// of 5px.
    pub(super) fn paint_menu(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut m) = self.menu.clone() else { return };
        for (_, k, _) in m.items.iter_mut().flatten() { *k = keys(std::mem::take(k)); }
        let pal = self.pal;
        let layer = crate::overflow::layer(egui::LayerId::new(egui::Order::Foreground, egui::Id::new("game-menu")));
        let p = ui.painter().clone().with_layer_id(layer);
        let f = gfx::font(13.0, 400);
        let kf = gfx::mono(11.5);
        // the padding of the items shrinks when the menu would not fit into the window
        let (count, gaps) = m.items.iter().fold((0.0f32, 0.0f32), |(a, b), x| if x.is_some() { (a + 1.0, b) } else { (a, b + 11.0) });
        let item_h = (7.0 + 13.0f32 * 1.45 + 7.0).min((full.height() - 8.0 - 12.0 - gaps) / count.max(1.0)).max(19.0);
        let w = m.items.iter().flatten().map(|(l, k, _)| 10.0 + gfx::text_width(&p, l, f.clone()) + if k.is_empty() { 0.0 } else { 16.0 + gfx::text_width(&p, k, kf.clone()) } + 10.0)
            .fold(236.0f32 - 12.0, f32::max) + 12.0;
        let h: f32 = 12.0 + m.items.iter().map(|x| if x.is_some() { item_h } else { 11.0 }).sum::<f32>();
        let x = m.at.x.clamp(full.left() + 4.0, full.right() - w - 4.0);
        let y = m.at.y.min(full.bottom() - h - 4.0).max(full.top() + 4.0);
        let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(w, h));
        let back = ui.interact(full, egui::Id::new("menu-back"), egui::Sense::click());
        let mut close = back.clicked() && !r.contains(back.interact_pointer_pos().unwrap_or(r.center())) || ui.ctx().input(|i| i.key_pressed(Key::Escape));
        gfx::shadow(&p, r, 8.0, pal.shadow_a);
        gfx::box_rect(&p, r, 8.0, if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg }, pal.line);
        let mut act = None;
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut y = r.top() + 6.0;
            for (i, it) in m.items.iter().enumerate() {
                match it {
                    None => { gfx::hline(&p, r.left() + 1.0 + 5.0 + 4.0, r.right() - 1.0 - 5.0 - 4.0, y + 5.0, pal.line_soft); y += 11.0; }
                    Some((label, kbd, key)) => {
                        let ir = Rect::from_min_size(Pos2::new(r.left() + 6.0, y), Vec2::new(w - 12.0, item_h));
                        // an item with an empty key is disabled: faint, and without a reaction to the mouse
                        let on = !key.is_empty();
                        let resp = kit.hit(ir, ("menu", i), on);
                        if on && resp.hovered() { gfx::fill_rect(&p, ir, 4.0, pal.panel2); }
                        gfx::text_vcenter(&p, ir.left() + 10.0, ir.top(), item_h, label, f.clone(), if on { pal.text } else { pal.faint });
                        if !kbd.is_empty() { let kw = gfx::text_width(&p, kbd, kf.clone()); gfx::text_vcenter(&p, ir.right() - 10.0 - kw, ir.top(), item_h, kbd, kf.clone(), pal.faint); }
                        if on && resp.clicked() { act = Some(*key); }
                        y += item_h;
                    }
                }
            }
        }
        self.svg = svg;
        let at = m.at;
        if let Some(a) = act {
            // close first, because the action can open the next menu (Repertoire…)
            close = false;
            self.menu = None;
            match a {
                "new" => { self.open_new_game(START_FEN); }
                "fen" => { let s = self.game.pos().to_fen(); ui.ctx().copy_text(s); self.show_toast(&t("FEN copied"), false); }
                "pgn" => { ui.ctx().copy_text(crate::chess::pgn::write_pgn(&self.game, true, true)); self.show_toast(&t("PGN copied"), false); }
                "pgn-plain" => { ui.ctx().copy_text(crate::chess::pgn::write_pgn(&self.game, false, false)); self.show_toast(&t("PGN copied"), false); }
                "gm-lines" => { let s = engine::lines_text(self.game.pos(), &self.live_lines()); ui.ctx().copy_text(s); self.show_toast(&t("Engine lines copied"), false); }
                "deep" => self.deep_click(),
                "print" => self.print_game(),
                "960r" => { let n = (std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.subsec_nanos() as u64 ^ d.as_secs()).unwrap_or(518) % 960) as u32; self.new_chess960(n); }
                "960n" => self.ask_chess960(),
                "dsvg" => self.diagram_save(),
                "dgif" => { let c = ui.ctx().clone(); self.gif_save(&c); }
                "dcopy" => { let c = ui.ctx().clone(); self.diagram_copy(&c); }
                k if k.starts_with("db-") => self.db_menu_action(k),
                k if k.starts_with("tool-") => self.db_tool_action(k),
                k if k.starts_with("gm-") => self.game_menu_action(k, at),
                _ => {}
            }
        }
        if close { self.menu = None; if act.is_none() { self.db.menu_row = None; } }
        let _ = Color32::TRANSPARENT;
    }
}

/// A labelled row of choices. Returns the one that was clicked.
#[allow(clippy::too_many_arguments)]
pub(super) fn seg_control(kit: &mut Kit, p: &egui::Painter, body: Rect, y: &mut f32, label: &str, opts: &[String], rows: &[Vec<(usize, f32)>], sel: usize, id: &str) -> Option<usize> {
    let pal = *kit.pal;
    gfx::text_in_line(p, body.left(), *y, 18.0, label, gfx::font(12.5, 500), pal.muted);
    *y += 18.0 + 5.0;
    let seg_h = super::form::seg_height(rows.len());
    let sr = Rect::from_min_size(Pos2::new(body.left(), *y), Vec2::new(body.width(), seg_h));
    gfx::fill_rect(p, sr, 6.0, pal.well);
    let mut out = None;
    let mut by = sr.top() + super::form::SEG_PAD;
    for row in rows {
        let content: f32 = row.iter().map(|x| x.1).sum::<f32>() + super::form::SEG_GAP * (row.len() as f32 - 1.0);
        let extra = ((sr.width() - 2.0 * super::form::SEG_PAD - content) / row.len() as f32).max(0.0);
        let mut bx = sr.left() + super::form::SEG_PAD;
        for &(i, w) in row {
            let br = Rect::from_min_size(Pos2::new(bx, by), Vec2::new(w + extra, 30.0));
            let resp = kit.hit(br, (id, i), true);
            let on = i == sel;
            super::form::seg_btn_bg(p, &pal, br, on, resp.hovered());
            gfx::text_center(p, br.center(), &opts[i], gfx::font(13.0, if on { 600 } else { 400 }), if on || resp.hovered() { pal.text } else { pal.muted });
            if resp.clicked() { out = Some(i); }
            bx += w + extra + super::form::SEG_GAP;
        }
        by += 30.0 + super::form::SEG_GAP;
    }
    *y += seg_h + 16.0;
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn reader() {
        let mut r = DeepReader::default();
        assert!(r.feed("deep begin round 1 depth 12 time 500 nodes 100 size 3").is_none());
        assert!(r.feed("deep node 0 -1 - 12 score cp 30 pv e2e4 e7e5").is_none());
        assert!(r.feed("deep node 1 0 e2e4 11 score cp -30 pv e7e5 g1f3").is_none());
        assert!(r.feed("deep node 2 0 d2d4 11 score mate -3 pv d7d5").is_none());
        let rep = r.feed("deep end").unwrap();
        assert_eq!((rep.depth, rep.size, rep.nodes.len()), (12, 3, 3));
        assert_eq!(rep.nodes[2].mate, Some(-3));
        assert_eq!(rep.nodes[1].pv, vec!["e7e5", "g1f3"]);
        let pos = Position::start().apply(&Position::start().move_from_uci("e2e4").unwrap());
        assert_eq!(line_label(&rep.nodes[1], &pos, 11), "+0.30/11");
    }
}

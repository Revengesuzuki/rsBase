// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Repertoire → "Build…": the C++ core (rsdb "repbuild", engine/src/db/repbuild.cpp) makes a repertoire from the games
//! of a database and checks every move with the engine. Here are the question, the wait and the list of what it found.
//! Nothing is stored before the user says so, and Ctrl+Z on the Repertoire screen takes it back.

use std::collections::HashSet;

use egui::{Pos2, Rect, Vec2};

use super::repertoire::{left_out_text, MAX_POSITIONS};
use super::repscan::{how_often, rep_text, san_after, san_line, send_chunks, From, GOALS};
use super::{form, RsApp};
use crate::board::{Board, BoardView};
use crate::chess::position::{Color as Side, Position, START_FEN};
use crate::gfx;
use crate::i18n::{format_int, num, pct, t, tn, tv};
use crate::wheel::DialogScroll as _;
use crate::widgets::Kit;

/// The number of the last move of a line, and the ways to choose among the moves that hold (repbuild.hpp)
const MOVES: [u32; 5] = [6, 8, 10, 12, 15];
const STYLES: [&str; 3] = ["played", "score", "short"];
const NODES: &str = "200000";
const POSITIONS: &str = "2000";
/// A line on the board that is longer is not offered as the beginning (half-moves)
const LONGEST: usize = 20;
/// A prepared move that gives away more than this many centipawns is shown
const WEAK: i32 = 60;

#[derive(Clone, Debug, PartialEq)]
pub struct Ask { pub side: Side, pub board: bool, pub from: From, pub goal: usize, pub moves: usize, pub style: usize }

impl Default for Ask { fn default() -> Self { Ask { side: Side::W, board: false, from: From::Gm, goal: 2, moves: 2, style: 0 } } }

pub struct Job { ask: Ask, name: String, line: Vec<String>, sent: Option<u64> }

#[derive(Clone, Debug, PartialEq)]
pub enum How { Games, Engine, Kept }

#[derive(Clone, Debug)]
pub struct Row { pub line: Vec<String>, pub mv: String, pub how: How, pub games: u64, pub score2: u64, pub known: u64, pub cp: i32, pub best: String, pub best_cp: i32, pub reach: u64 }

pub struct Built { ask: Ask, name: String, rows: Vec<Row>, cut: bool, sel: usize, board: Board }

pub fn parse(r: &crate::rsdb::Reply) -> (Vec<Row>, bool) {
    let rows = r.rows.iter().filter(|f| f.len() >= 12 && f[0] == "rb").map(|f| {
        let n = |i: usize| f[i].parse::<i64>().unwrap_or(0);
        Row {
            line: f[2].split(' ').filter(|x| !x.is_empty()).map(String::from).collect(), mv: f[3].clone(),
            how: match f[4].as_str() { "kept" => How::Kept, "engine" => How::Engine, _ => How::Games },
            games: n(5) as u64, score2: n(6) as u64, known: n(7) as u64, cp: n(8) as i32, best: f[9].clone(), best_cp: n(10) as i32, reach: n(11) as u64,
        }
    }).collect();
    (rows, r.info.get(2).is_some_and(|x| x == "1"))
}

/// The moves of a row with the positions before them, as the repertoire takes them
fn steps(r: &Row) -> Vec<(String, String, String)> {
    let mut pos = Position::start();
    let mut out = vec![];
    for u in r.line.iter().chain([&r.mv]) {
        let Some(m) = pos.move_from_uci(u) else { break };
        out.push((pos.to_fen(), u.clone(), pos.to_san(&m)));
        pos = pos.apply(&m);
    }
    out
}

/// "+0.35", seen from White
fn cp_text(cp: i32, side: Side) -> String {
    let v = if side == Side::W { cp } else { -cp };
    if v.abs() > 9000 { return if v > 0 { "+M" } else { "−M" }.into(); }
    let s = num(v.abs() as f64 / 100.0, 2);
    if v == 0 { s } else { format!("{}{s}", if v > 0 { '+' } else { '−' }) }
}

impl Built {
    fn new_rows(&self) -> impl Iterator<Item = &Row> { self.rows.iter().filter(|r| r.how != How::Kept) }
    /// New answers in the order of the lines, and before them the prepared moves that the engine does not like
    fn shown(&self) -> Vec<&Row> {
        let mut v: Vec<&Row> = self.rows.iter().filter(|r| r.how == How::Kept && r.best_cp - r.cp > WEAK).collect();
        v.extend(self.new_rows());
        v
    }
}

/// The second line of a row
fn info(r: &Row, side: Side) -> String {
    let mut v = vec![how_often(r.reach)];
    if r.how == How::Kept { v.insert(0, t("Your prepared move")); }
    if r.how == How::Engine { v.push(t("the engine's move")); }
    if r.games > 0 { v.push(tn("{n} game", "{n} games", r.games as i64, &[])); }
    if r.known > 0 { v.push(tv("score {pct}", &[("pct", &pct((r.score2 as f64 * 50.0 / r.known as f64).round() as i64))])); }
    v.push(cp_text(r.cp, side));
    if r.how == How::Kept { v.push(tv("better: {move}", &[("move", &format!("{} ({})", san_after(&r.line, &r.best), cp_text(r.best_cp, side)))])); }
    v.join(" · ")
}

impl RsApp {
    /// The moves on the board from the start position, when they can begin a repertoire
    fn build_line(&self) -> Vec<String> {
        if self.game.start_fen != START_FEN { return vec![]; }
        let path: Vec<String> = self.game.path(self.game.current).iter().filter(|&&n| self.game.node(n).parent.is_some()).map(|&n| self.game.node(n).uci.clone()).collect();
        if path.len() > LONGEST || path.iter().any(|u| u == crate::chess::game::NULL_UCI) { vec![] } else { path }
    }

    fn build_sources(&mut self) -> Vec<(From, String)> {
        let mut v = vec![(From::Gm, t("Titled players' games"))];
        if self.am_have().is_some() { v.push((From::Am, self.am_title())); }
        if self.db.total > 0 && self.db.be.ready() { let n = self.db.title_text().to_string(); v.push((From::Open, if n.is_empty() { t("Open database") } else { n })); }
        v
    }

    pub(super) fn open_build(&mut self, side: Side) {
        let mut a = self.db.build_last.clone();
        a.side = side;
        a.board = false;
        if !self.build_sources().iter().any(|s| s.0 == a.from) { a.from = From::Gm; }
        self.db.build_ask = Some(a);
    }

    fn build_core(&mut self, from: From) -> &mut crate::rsdb::Rsdb { match from { From::Am => &mut self.tree.am.be, From::Gm => &mut self.tree.gm, _ => &mut self.db.be } }

    fn build_start(&mut self, ctx: &egui::Context, ask: Ask) {
        if self.db.wait.is_some() || self.db.build_job.is_some() { return; }
        let line = if ask.board { self.build_line() } else { vec![] };
        let name = self.build_sources().into_iter().find(|s| s.0 == ask.from).map(|s| s.1).unwrap_or_default();
        self.db.build_last = ask.clone();
        self.db.wait = Some((t("Build a repertoire"), tv("Reading the games of “{name}”…", &[("name", &name)])));
        self.db.build_job = Some(Job { ask, name, line, sent: None });
        ctx.request_repaint();
    }

    /// For the walk through the screens: a small repertoire with what the core finds
    pub(super) fn shot_built(&mut self, ctx: &egui::Context, side: Side) { self.build_start(ctx, Ask { side, goal: 0, moves: 0, ..Default::default() }); }

    pub(super) fn build_cancel(&mut self) { if let Some(j) = self.db.build_job.take() { if let Some(id) = j.sent { self.build_core(j.ask.from).cancel(id); } } }

    /// How far the core is: `done` of the `known` positions have an answer
    pub(super) fn build_progress(&mut self, done: u64, known: u64) {
        if self.db.build_job.is_none() { return; }
        if let Some(w) = &mut self.db.wait { w.1 = tv("Checking the moves: {done} of {known} positions so far", &[("done", &format_int(done as i64)), ("known", &format_int(known as i64))]); }
    }

    pub(super) fn build_pump(&mut self, ctx: &egui::Context) {
        let Some(mut job) = self.db.build_job.take() else { return };
        ctx.request_repaint_after(std::time::Duration::from_millis(60));
        let from = job.ask.from;
        let Some(id) = job.sent else {
            if from != From::Open { self.source_start(ctx, from == From::Am); }
            let failed = match from {
                From::Am => Some(self.tree.am.error.clone()).filter(|e| !e.is_empty()),
                From::Gm => self.tree.gm_failed().then(|| t("Open a database first (the titled players' games could not be loaded).")),
                _ => (!self.db.be.ready() || self.db.total == 0).then(|| t("The database core closed; reopen the database")),
            };
            if let Some(e) = failed { self.db.wait = None; self.show_toast(&e, true); return; }
            let ready = match from { From::Am => self.tree.am.ready, From::Gm => self.tree.gm_is_open() && self.tree.gm_is_ready(), _ => self.db.tree_ready };
            if ready {
                let a = &job.ask;
                let text = rep_text(self.rep(), a.side);
                let (goal, moves) = (GOALS[a.goal].to_string(), MOVES[a.moves].to_string());
                let mut args = vec![if a.side == Side::W { "w" } else { "b" }, &goal, &moves, STYLES[a.style], NODES, POSITIONS];
                args.extend(job.line.iter().map(|s| s.as_str()));
                let core = self.build_core(from);
                job.sent = if send_chunks(core, &text) { core.request("repbuild", &args) } else { None };
                if job.sent.is_none() { self.db.wait = None; self.show_toast(&t("The database core closed; reopen the database"), true); return; }
            }
            self.db.build_job = Some(job);
            return;
        };
        match self.build_core(from).take(id) {
            None => self.db.build_job = Some(job),
            Some(Ok(r)) => {
                self.db.wait = None;
                let (rows, cut) = parse(&r);
                self.db.built = Some(Built { ask: job.ask, name: job.name, rows, cut, sel: 0, board: Board::default() });
            }
            Some(Err(e)) => { self.db.wait = None; self.show_toast(&t(&e), true); self.db.build_ask = Some(job.ask); }
        }
    }

    fn build_add(&mut self, b: &Built) {
        let c = b.ask.side;
        let before = (self.rep_list().active, self.rep().clone());
        let mut left = HashSet::new();
        let n: usize = b.new_rows().map(|r| self.rep().add_line_up_to(c, &steps(r), MAX_POSITIONS, &mut left)).sum();
        self.md.rep.color_black = c == Side::B;
        if n > 0 { self.rep_save_undo(before); }
        self.cm.cache.clear();
        self.cm.schedule();
        if !left.is_empty() { self.show_toast(&left_out_text(left.len()), true); return; }
        let count = tn("{n} move", "{n} moves", n as i64, &[]);
        self.show_toast(&format!("{} {}", tv("{count} added to your {x} repertoire", &[("count", &count), ("x", &if c == Side::W { t("White") } else { t("Black") })]), t("Ctrl+Z on the Repertoire screen takes them back.")), false);
    }

    pub(super) fn build_modals(&mut self, ui: &mut egui::Ui, full: Rect) { self.build_ask_modal(ui, full); self.built_modal(ui, full); }

    fn build_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.db.build_ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 560.0f32.min(full.width() - 40.0);
        let inner = w - 42.0;
        let line = self.build_line();
        let sources = self.build_sources();
        let filled = self.rep().drill_count(a.side) > 0;
        let lh = 12.5 * 1.45;
        let intro = t("rsBase puts a repertoire together from the moves of strong games and lets the engine check each of them. Every reply of the opponent that comes up often enough gets one answer.");
        let ig = gfx::galley_lines(&p0, &intro, gfx::font(12.5, 400), pal.muted, inner, lh);
        let style = [t("The move that was played most often. A move that gives something away is not taken."), t("The move with the best results in the games, if the engine finds nothing wrong with it."), t("The move after which there is least to learn, if the engine finds nothing wrong with it.")][a.style].clone();
        let note = if filled { format!("{style} {}", t("The moves that you have prepared already stay as they are; only what is missing is added.")) } else { style };
        let ng = gfx::galley_lines(&p0, &note, gfx::font(12.5, 400), pal.muted, inner, lh);
        // the start from the board is offered only when there are moves on it
        let begin = (!line.is_empty()).then(|| vec![t("Starting position"), gfx::ellipsize(&p0, &san_line(&line).join(" "), &gfx::font(13.0, 600), inner - 180.0)]);
        let names: Vec<String> = sources.iter().map(|s| gfx::ellipsize(&p0, &s.1, &gfx::font(13.0, 600), 240.0)).collect();
        let mut fields: Vec<(&str, String, Vec<String>, usize)> = vec![("side", t("You play"), vec![format!("\u{1}w{}", t("White")), format!("\u{1}b{}", t("Black"))], usize::from(a.side == Side::B))];
        if let Some(b) = begin { fields.push(("begin", t("Begin with"), b, usize::from(a.board))); }
        fields.push(("games", t("Games"), names, sources.iter().position(|s| s.0 == a.from).unwrap_or(0)));
        fields.push(("style", t("Choose"), vec![t("What is played most"), t("What scores best"), t("What is quickest to learn")], a.style));
        fields.push(("goal", t("Goal: ready for every move that comes up once in this many games"), GOALS.iter().map(|g| format_int(*g as i64)).collect(), a.goal));
        fields.push(("moves", t("Up to move"), MOVES.iter().map(|m| m.to_string()).collect(), a.moves));
        let hs: Vec<f32> = fields.iter().map(|f| form::seg_field_h(&form::seg_rows(&p0, &f.2, inner, true))).collect();
        let gap = 12.0;
        let need = (ig.rows.len() + ng.rows.len()) as f32 * lh + 14.0 + 12.0 + hs.iter().sum::<f32>() + gap * (hs.len() as f32 - 1.0);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-build", &t("Build a repertoire"), w, need, &[t("Cancel"), t("Build")]);
        let mut svg = std::mem::take(&mut self.svg);
        {
            // a low window gets a dialog that scrolls
            let clip = body.expand2(Vec2::new(20.0, 4.0));
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(clip));
            cui.set_clip_rect(clip);
            egui::ScrollArea::vertical().id_salt("rep-build-scroll").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
                let top = ui.cursor().min.y + 4.0;
                let p = ui.painter().clone();
                let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
                gfx::paint_lines(&p, body.left(), top, lh, 12.5, ig.clone(), pal.muted);
                let mut y = top + ig.rows.len() as f32 * lh + 14.0;
                for ((id, label, opts, sel), h) in fields.iter().zip(&hs) {
                    if let Some(i) = form::seg(&mut kit, &p, body.left(), y, inner, &format!("rep-build-{id}"), label, opts, *sel, true).0 {
                        match *id { "side" => a.side = if i == 1 { Side::B } else { Side::W }, "begin" => a.board = i == 1, "games" => a.from = sources[i].0, "style" => a.style = i, "goal" => a.goal = i, _ => a.moves = i }
                    }
                    y += h + gap;
                }
                gfx::paint_lines(&p, body.left(), y - gap + 12.0, lh, 12.5, ng.clone(), pal.muted);
                kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(body.left(), top - 4.0), Vec2::new(inner, need + 4.0)), egui::Sense::hover());
            });
        }
        self.svg = svg;
        if clicked == Some(1) { self.db.build_ask = None; let ctx = ui.ctx().clone(); self.build_start(&ctx, a); return; }
        self.db.build_ask = if close || clicked == Some(0) { None } else { Some(a) };
    }

    fn built_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut b) = self.db.built.take() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 800.0f32.min(full.width() - 40.0);
        let inner = w - 42.0;
        let rows: Vec<Row> = b.shown().into_iter().cloned().collect();
        let fresh = b.new_rows().map(|r| r.line.join(" ")).collect::<HashSet<_>>().len();
        let kept = b.rows.iter().filter(|r| r.how == How::Kept).count();
        let mut text = if fresh == 0 { t("Nothing is missing: your repertoire has an answer to every move that comes up this often.") } else { tn("{n} position with an answer that you do not have yet, the most frequent of each move first.", "{n} positions with an answer that you do not have yet, the most frequent of each move first.", fresh as i64, &[]) };
        if kept > 0 { text.push(' '); text.push_str(&tn("{n} answer of yours stays.", "{n} answers of yours stay.", kept as i64, &[])); }
        if b.cut { text.push(' '); text.push_str(&tv("The limit of {n} positions was reached. The rarest are left out.", &[("n", POSITIONS)])); }
        let slh = 13.5 * 1.45;
        let sg = gfx::galley_lines(&p0, &text, gfx::font(13.5, 400), pal.text, inner, slh);
        let nlh = 12.5 * 1.45;
        let src = gfx::ellipsize(&p0, &tv("Source: {name}", &[("name", &b.name)]), &gfx::font(12.5, 400), inner);
        let ng = gfx::galley_lines(&p0, &t("The numbers: how often the position comes up, the games with this move and their score for you, and the engine's evaluation."), gfx::font(12.5, 400), pal.muted, inner, nlh);
        let row_h = 52.0;
        let content = rows.len() as f32 * row_h;
        let head = sg.rows.len() as f32 * slh + 4.0 + nlh;
        let foot = if rows.is_empty() { 0.0 } else { 12.0 + ng.rows.len() as f32 * nlh };
        // the board with the position of the row under the mouse, where the window has room for it
        let room = (full.height() - 160.0 - head - foot - 14.0).clamp(row_h, 420.0);
        let bs = if inner < 600.0 || room < 180.0 || rows.is_empty() { 0.0 } else { 236.0f32.min(room) };
        let list_h = if rows.is_empty() { 0.0 } else { content.min(room).max(bs) };
        let mut buttons = vec![t("Close"), t("Change…")];
        if fresh > 0 { buttons.push(t("Add to the repertoire")); }
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-built", &t("Your new repertoire"), w, head + if rows.is_empty() { 0.0 } else { 14.0 + list_h } + foot, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::paint_lines(&p, body.left(), body.top(), slh, 13.5, sg.clone(), pal.text);
        gfx::text_in_line(&p, body.left(), body.top() + sg.rows.len() as f32 * slh + 4.0, nlh, &src, gfx::font(12.5, 400), pal.muted);
        if !rows.is_empty() {
            let list = Rect::from_min_size(Pos2::new(body.left(), body.top() + head + 14.0), Vec2::new(body.width() - if bs > 0.0 { bs + 16.0 } else { 0.0 }, list_h));
            gfx::hline(&p, list.left(), body.right(), list.top() - 6.0, pal.line_soft);
            gfx::hline(&p, list.left(), body.right(), list.bottom() + 6.0, pal.line_soft);
            let mut svg = std::mem::take(&mut self.svg);
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(list));
            cui.set_clip_rect(list);
            egui::ScrollArea::vertical().id_salt("rep-built-list").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
                let top = ui.cursor().min.y;
                let p = ui.painter().clone();
                let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
                let (lf, mf, sf) = (gfx::font(14.0, 400), gfx::font(14.0, 600), gfx::font(12.5, 400));
                // only the rows in view, because there can be two thousand
                let first = ((list.top() - top) / row_h).floor().max(0.0) as usize;
                for (i, r) in rows.iter().enumerate().skip(first).take((list_h / row_h) as usize + 2) {
                    let rr = Rect::from_min_size(Pos2::new(list.left(), top + i as f32 * row_h), Vec2::new(list.width() - 12.0, row_h - 2.0));
                    let resp = kit.hit(rr, ("rep-built-row", i), true);
                    if resp.hovered() || resp.has_focus() { b.sel = i; }
                    if b.sel == i { gfx::fill_rect(&p, rr, 6.0, pal.panel2); }
                    let s = san_after(&r.line, &r.mv);
                    let tail = match s.find("...") { Some(k) if !r.line.is_empty() => s[k + 3..].to_string(), _ => s };
                    let avail = rr.width() - 20.0 - gfx::text_width(&p, &tail, mf.clone()) - 5.0;
                    let mut words = san_line(&r.line);
                    let mut line = words.join(" ");
                    while gfx::text_width(&p, &line, lf.clone()) > avail && words.len() > 1 { words.remove(0); line = format!("\u{2026} {}", words.join(" ")); }
                    let x = rr.left() + 10.0;
                    let hr = gfx::text_in_line(&p, x, rr.top() + 6.0, 20.0, &line, lf.clone(), pal.text);
                    gfx::text_in_line(&p, if line.is_empty() { x } else { hr.right() + 5.0 }, rr.top() + 6.0, 20.0, &tail, mf.clone(), pal.text);
                    let text = info(r, b.ask.side);
                    let short = gfx::ellipsize(&p, &text, &sf, rr.width() - 20.0);
                    gfx::text_in_line(&p, x, rr.top() + 28.0, 18.0, &short, sf.clone(), if r.how == How::Kept { pal.mistake } else { pal.muted });
                    if short != text { resp.on_hover_text(text.as_str()); }
                }
                kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(list.left(), top), Vec2::new(list.width(), content)), egui::Sense::hover());
            });
            if let Some(r) = rows.get(b.sel).filter(|_| bs > 0.0) {
                let mut pos = Position::start();
                let mut last = None;
                for u in r.line.iter().chain([&r.mv]) { if let Some(m) = pos.move_from_uci(u) { last = Some((m.from, m.to)); pos = pos.apply(&m); } }
                let (theme, pieces) = (self.s.board_theme.clone(), self.s.piece_style.clone());
                let v = BoardView { pos: &pos, flipped: b.ask.side == Side::B, last_move: last, can_move: false, can_premove: false, premove: None, coords: false, marks: self.s.marks(), board_theme: &theme, piece_style: &pieces, user_shapes: &[], auto_shapes: &[], hints: &[], hint_shapes: false };
                let br = Rect::from_min_size(Pos2::new(body.right() - bs, list.top()), Vec2::splat(bs));
                let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(br));
                let _ = b.board.show(&mut cui, br, &v, &mut svg, pal.panel, pal.panel2, pal.line);
            }
            self.svg = svg;
            gfx::paint_lines(&p, body.left(), list.bottom() + 12.0, nlh, 12.5, ng, pal.muted);
        }
        match clicked {
            Some(2) => self.build_add(&b),
            Some(1) => self.db.build_ask = Some(b.ask.clone()),
            _ => if !close && clicked.is_none() { self.db.built = Some(b); },
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn reply() -> crate::rsdb::Reply {
        let row = |v: &[&str]| v.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        crate::rsdb::Reply {
            rows: vec![
                row(&["rb", "fen", "e2e4", "c7c6", "kept", "100", "90", "100", "-150", "e7e5", "-30", "500000"]),
                row(&["rb", "fen", "e2e4 c7c6 d2d4", "d7d5", "games", "40", "44", "40", "-38", "d7d5", "-38", "250000"]),
                row(&["rb", "fen", "e2e4 c7c6 h2h4", "d7d5", "engine", "0", "0", "0", "12", "d7d5", "12", "10000"]),
            ],
            info: row(&["3", "1", "0"]),
        }
    }

    #[test]
    fn rows_are_read_and_become_lines() {
        let (rows, cut) = parse(&reply());
        assert!(!cut);
        assert_eq!((rows.len(), rows[0].how.clone(), rows[2].how.clone()), (3, How::Kept, How::Engine));
        let s = steps(&rows[1]);
        assert_eq!(s.iter().map(|x| x.2.as_str()).collect::<Vec<_>>(), ["e4", "c6", "d4", "d5"]);
        assert_eq!(s[0].0, START_FEN);
        let b = Built { ask: Ask { side: Side::B, ..Default::default() }, name: String::new(), rows, cut, sel: 0, board: Board::default() };
        // the weak prepared move comes first, and it is not added
        assert_eq!(b.shown().iter().map(|r| r.how.clone()).collect::<Vec<_>>(), [How::Kept, How::Games, How::Engine]);
        assert_eq!(b.new_rows().count(), 2);
        assert_eq!(cp_text(-38, Side::B), "+0.38");
        assert_eq!(cp_text(38, Side::B), "−0.38");
        assert!(info(&b.rows[0], Side::B).contains("1...e5"));
        assert!(info(&b.rows[1], Side::B).contains("55%"));
    }

    #[test]
    fn what_is_added_can_be_taken_back() {
        let mut r = super::super::repertoire::Repertoire::default();
        let (rows, _) = parse(&reply());
        let mut left = HashSet::new();
        for x in rows.iter().filter(|r| r.how != How::Kept) { r.add_line_up_to(Side::B, &steps(x), MAX_POSITIONS, &mut left); }
        // White's moves and Black's answers: 1.e4, 1...c6, 2.d4 and 2.h4, 2...d5 twice
        assert_eq!((r.size(Side::B), r.drill_count(Side::B), r.size(Side::W)), (5, 3, 0));
    }
}

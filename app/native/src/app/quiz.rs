// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Training questions in a game: the user can write them ("Training question…" at a move or at the start) and solve
//! them. While solving, the game is played up to each question, the clock runs, and the user plays the answer on the
//! board. The right move at the first try gets all points, at the second try half. After three wrong tries, or when
//! the time is up, the answer is shown and there are no points. The game itself does not change.

use std::time::{Duration, Instant};

use egui::{Context, Key, Pos2, Rect, Vec2};

use super::form::{self, BtnKind};
use super::modes::{pbtn, Mode, PItem, Tone};
use super::{RsApp, View};
use crate::chess::game::{Game, NodeId, Quiz};
use crate::chess::position::Color as Side;
use crate::gfx;
use crate::i18n::{local_san, t, tn, tv};
use crate::widgets::Kit;

pub const QUIZ_POINTS: [u32; 5] = [1, 2, 3, 5, 10];
pub const QUIZ_TIMES: [u32; 5] = [0, 30, 60, 120, 300];
const MAX_TRIES: u32 = 3;

pub fn clean_text(s: &str) -> String {
    let c: String = s.chars().map(|c| if "[]{}".contains(c) || c.is_control() { ' ' } else { c }).collect();
    c.split_whitespace().collect::<Vec<_>>().join(" ").chars().take(200).collect()
}
pub fn time_text(sec: u32) -> String { if sec == 0 { String::new() } else { format!("{}:{:02}", sec / 60, sec % 60) } }
/// The text of a question in the notation: its own text or the standard one, with points and time
pub fn quiz_label(q: &crate::chess::game::Quiz, turn: Side) -> String {
    let ask = if q.text.trim().is_empty() { default_question(Some(turn)) } else { q.text.clone() };
    let pts = tn("{n} point", "{n} points", q.points as i64, &[]);
    let parts: Vec<String> = [pts, time_text(q.seconds)].into_iter().filter(|x| !x.is_empty()).collect();
    format!("{ask} ({})", parts.join(", "))
}
pub fn default_question(turn: Option<Side>) -> String {
    match turn { Some(Side::B) => t("Find the best move for Black."), Some(Side::W) => t("Find the best move for White."), None => t("Find the best move.") }
}
pub fn quiz_score(points: u32, tries: u32, late: bool) -> u32 { if late || tries > 2 { 0 } else if tries == 1 { points } else { points.div_ceil(2) } }

/// The answers at a node. Right: the next move of the game and variations marked ! or !!. Wrong: the other
/// variations.
pub fn answers_at(g: &Game, n: NodeId) -> (Vec<NodeId>, Vec<NodeId>) {
    let (mut r, mut w) = (vec![], vec![]);
    for (i, &c) in g.node(n).children.iter().enumerate() { if i == 0 || g.node(c).nags.contains(&1) || g.node(c).nags.contains(&3) { r.push(c) } else { w.push(c) } }
    (r, w)
}
/// The questions of a game: positions of the main line, including the start, that have a question and an answer
pub fn quiz_nodes(g: &Game) -> Vec<NodeId> {
    let mut out = vec![];
    let mut n = Some(g.root);
    while let Some(x) = n { if g.node(x).quiz.is_some() && !g.node(x).children.is_empty() { out.push(x); } n = g.node(x).children.first().copied(); }
    out
}

fn move_name(g: &Game, n: NodeId) -> String {
    let p = &g.node(g.node(n).parent.unwrap()).pos;
    format!("{}{}{}", p.fullmove, if p.turn == Side::W { "." } else { "..." }, local_san(&g.node(n).san))
}

#[derive(Clone)]
pub struct QuizEdit { node: NodeId, text: String, points: u32, seconds: u32, had: bool, focus: bool, leave: bool }

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Phase { Ask, Answered, Done }

pub struct QuizState {
    pub(super) src: Game,
    pub(super) db_cur: Option<(usize, u32)>,
    flipped: bool,
    list: Vec<NodeId>,
    i: usize,
    at: NodeId,
    results: Vec<(u32, u32)>,
    tries: u32,
    pub phase: Phase,
    title: String,
    msg: String,
    kind: Tone,
    deadline: Option<Instant>,
}

impl RsApp {
    // ------------------------------------------------------------------ writing a question

    pub(super) fn edit_quiz(&mut self, n: NodeId) {
        if !self.in_analysis() || self.run.is_some() { self.show_toast(&t("Training questions are written on the analysis board"), false); return; }
        if self.game.node(n).children.is_empty() { self.show_toast(&t("Play the answer first: the question asks for the move after this position"), false); return; }
        let q = self.game.node(n).quiz.clone();
        self.md.quiz_edit = Some(QuizEdit { node: n, text: q.as_ref().map(|q| q.text.clone()).unwrap_or_default(), points: q.as_ref().map(|q| q.points).filter(|p| QUIZ_POINTS.contains(p)).unwrap_or(3),
            seconds: q.as_ref().map(|q| q.seconds).filter(|s| QUIZ_TIMES.contains(s)).unwrap_or(60), had: q.is_some(), focus: true, leave: false });
    }

    pub(super) fn quiz_edit_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.md.quiz_edit.clone() else { return };
        if d.node >= self.game.nodes.len() { self.md.quiz_edit = None; return; }
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 600.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let turn = self.game.node(d.node).pos.turn;
        let pts: Vec<String> = QUIZ_POINTS.iter().map(|v| v.to_string()).collect();
        let tms: Vec<String> = QUIZ_TIMES.iter().map(|&v| if v == 0 { t("No limit") } else { time_text(v) }).collect();
        let (right, wrong) = answers_at(&self.game, d.node);
        let list = |v: &[NodeId]| v.iter().map(|&n| move_name(&self.game, n)).collect::<Vec<_>>().join(", ");
        let l1 = tn("Right answer: {list}.", "Right answers: {list}.", right.len() as i64, &[("list", &list(&right))]);
        let l2 = if wrong.is_empty() { String::new() } else { tv("Wrong answers with their own comment: {list}.", &[("list", &list(&wrong))]) };
        let hint = t("The next move of the game is always right. A variation marked ! or !! is right too; any other variation is a wrong answer, and its comment is shown to whoever plays it.");
        let lh = 12.0 * 1.45;
        let tl = |s: &str| if s.is_empty() { 0.0 } else { gfx::galley_lines(&p0, s, gfx::font(12.0, 400), pal.text, bw, lh).rows.len() as f32 * lh };
        let h = form::FIELD_H + 14.0 + form::seg_field_h(&form::seg_rows(&p0, &pts, bw, false)) + 14.0 + form::seg_field_h(&form::seg_rows(&p0, &tms, bw, false)) + 14.0
            + tl(&l1) + tl(&l2) + 14.0 + form::small_para_height(&p0, &pal, bw, &hint);
        let title = match self.game.node(d.node).parent { Some(_) => tv("Training question after {moveName}", &[("moveName", &move_name(&self.game, d.node))]), None => t("Training question at the start") };
        let mut buttons = vec![];
        if d.had { buttons.push(t("Remove")); }
        buttons.push(if d.leave { t("Close without saving") } else { t("Cancel") });
        buttons.push(t("Save"));
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "quiz-edit", &title, w, h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        let enter;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            let top = form::label(&p, &pal, x, y, &t("Question"));
            enter = form::text_field(&mut kit, &p, Rect::from_min_size(Pos2::new(x, top), Vec2::new(bw, 32.0)), "quiz-text", &mut d.text, &default_question(Some(turn)), 200, std::mem::take(&mut d.focus));
            y += form::FIELD_H + 14.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "quiz-pts", &t("Points"), &pts, QUIZ_POINTS.iter().position(|&v| v == d.points).unwrap_or(2), false);
            if let Some(i) = c { d.points = QUIZ_POINTS[i]; }
            y += hh + 14.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "quiz-time", &t("Time"), &tms, QUIZ_TIMES.iter().position(|&v| v == d.seconds).unwrap_or(2), false);
            if let Some(i) = c { d.seconds = QUIZ_TIMES[i]; }
            y += hh + 14.0;
            for s in [&l1, &l2] {
                if s.is_empty() { continue; }
                let g = gfx::galley_lines(&p, s, gfx::font(12.0, 400), pal.text, bw, lh);
                let gh = g.rows.len() as f32 * lh;
                gfx::paint_lines(&p, x, y, lh, 12.0, g, pal.text);
                y += gh;
            }
            y += 14.0;
            form::small_para(&p, &pal, x, y, bw, &hint, Some(pal.faint));
        }
        self.svg = svg;
        let n = buttons.len();
        let changed = d.text != self.game.node(d.node).quiz.as_ref().map(|q| q.text.as_str()).unwrap_or("");
        let close = self.close_with_text(egui::Id::new(("form-in", "quiz-text".to_string())), &mut d.leave, changed, close);
        if close || clicked == Some(n - 2) { self.md.quiz_edit = None; return; }
        if clicked == Some(n - 1) || enter {
            self.snapshot();
            self.game.node_mut(d.node).quiz = Some(Quiz { points: d.points, seconds: d.seconds, text: clean_text(&d.text) });
            self.md.quiz_edit = None;
            self.changed(true);
            return;
        }
        if d.had && clicked == Some(0) {
            self.snapshot();
            self.game.node_mut(d.node).quiz = None;
            self.md.quiz_edit = None;
            self.changed(true);
            return;
        }
        let _ = ui.ctx().input(|i| i.key_pressed(Key::Escape));
        self.md.quiz_edit = Some(d);
    }

    // ------------------------------------------------------------------ solving

    pub(super) fn quiz_count(&self) -> usize { quiz_nodes(&self.game).len() }

    pub(super) fn start_quiz(&mut self, ctx: &Context) {
        if matches!(self.md.mode, Mode::Match(_)) { self.show_toast(&t("An engine match is running; stop it first"), false); return; }
        if matches!(&self.md.mode, Mode::Play(p) if !p.over) { self.confirm_leave_game("quiz"); return; }
        let (src, db_cur, flipped) = match &self.md.mode { Mode::Quiz(q) => (q.src.clone(), q.db_cur, q.flipped), _ => (self.game.clone(), self.db.cur, self.flipped) };
        let list = quiz_nodes(&src);
        if list.is_empty() { self.show_toast(&t("This game has no training questions. Right-click a move → Training question… to write one."), false); return; }
        self.leave_modes();
        self.md.mode = Mode::Analysis;
        self.engines_off(ctx);
        let Ok(mut g) = Game::new(&src.start_fen, src.chess960) else { return };
        g.headers = src.headers.clone();
        g.set_header("Result", "*");
        g.node_mut(g.root).comment = src.node(src.root).comment.clone();
        self.set_mode_game(g);
        let root = src.root;
        self.md.mode = Mode::Quiz(Box::new(QuizState { src, db_cur, flipped, list, i: 0, at: root, results: vec![], tries: 0, phase: Phase::Ask, title: String::new(), msg: String::new(), kind: Tone::Normal, deadline: None }));
        self.changed(true);
        self.view = View::Analysis;
        self.tab = super::SideTab::Notation;
        self.next_question();
    }

    /// Goes back to the game itself, at the last question that was reached.
    pub(super) fn end_quiz(&mut self) {
        let Mode::Quiz(q) = std::mem::take(&mut self.md.mode) else { return };
        self.md.shapes.clear();
        let at = q.at;
        let db_cur = q.db_cur;
        self.flipped = q.flipped;
        self.set_mode_game(q.src);
        self.db.cur = db_cur;
        self.game.go_to(at);
        self.view = View::Analysis;
        self.changed(false);
    }

    /// Copies the main line of the source game from the current place up to `target` (a node of the source).
    fn catch_up(&mut self, target: NodeId) {
        let Mode::Quiz(q) = &mut self.md.mode else { return };
        let mut path = vec![];
        let mut n = Some(target);
        while let Some(x) = n { if x == q.at { break; } path.push(x); n = q.src.node(x).parent; }
        path.reverse();
        let mut last = { let mut n = self.game.root; while let Some(&c) = self.game.node(n).children.first() { n = c; } n };
        for &sn in &path {
            let s = q.src.node(sn).clone();
            let Some(n) = self.game.play_uci(&s.uci, last) else { break };
            let d = self.game.node_mut(n);
            d.comment = s.comment; d.nags = s.nags; d.shapes = s.shapes; d.clock = s.clock;
            last = n;
        }
        q.at = target;
        self.game.go_to(last);
    }

    fn next_question(&mut self) {
        let Mode::Quiz(q) = &mut self.md.mode else { return };
        if q.i >= q.list.len() { self.quiz_finish(); return; }
        let qn = q.list[q.i];
        let turn = q.src.node(qn).pos.turn;
        let secs = q.src.node(qn).quiz.as_ref().map(|z| z.seconds).unwrap_or(0);
        q.tries = 0; q.phase = Phase::Ask; q.title.clear(); q.msg.clear(); q.kind = Tone::Normal;
        q.deadline = if secs > 0 { Some(Instant::now() + Duration::from_secs(secs as u64)) } else { None };
        self.catch_up(qn);
        self.flipped = turn == Side::B;
        self.changed(true);
    }

    pub(super) fn quiz_tick(&mut self, _ctx: &Context) {
        let Mode::Quiz(q) = &self.md.mode else { return };
        if q.phase == Phase::Ask && q.deadline.is_some_and(|d| Instant::now() >= d) { self.quiz_reveal(&t("Time is up.")); }
    }

    pub(super) fn after_quiz_move(&mut self) {
        let mine = self.game.current;
        let mine_uci = self.game.node(mine).uci.clone();
        let mine_san = local_san(&self.game.node(mine).san);
        let Mode::Quiz(q) = &mut self.md.mode else { return };
        if q.phase != Phase::Ask { return; }
        let qn = q.list[q.i];
        let (right, wrong) = answers_at(&q.src, qn);
        let hit = right.iter().copied().find(|&c| q.src.node(c).uci == mine_uci);
        // the board then shows the move of the game, or the position again
        self.game.delete_from(mine);
        let Mode::Quiz(q) = &mut self.md.mode else { return };
        q.tries += 1;
        if let Some(h) = hit {
            let late = q.deadline.is_some_and(|d| Instant::now() > d);
            let pts = quiz_score(q.src.node(qn).quiz.as_ref().map(|z| z.points).unwrap_or(1), q.tries, late);
            let main = q.src.node(qn).children[0];
            let also = if h != main { tv("Also right. The game went {moveName}.", &[("moveName", &move_name(&q.src, main))]) } else { String::new() };
            let extra = if h != main { q.src.node(h).comment.clone() } else { String::new() };
            let title = format!("{} · {}", move_name(&q.src, h), tn("{n} point", "{n} points", pts as i64, &[]));
            let msg = [also, extra].into_iter().filter(|s| !s.is_empty()).collect::<Vec<_>>().join(" ");
            self.quiz_settle(pts, Tone::Good, title, msg);
            return;
        }
        let known = wrong.iter().copied().find(|&c| q.src.node(c).uci == mine_uci);
        let why = known.map(|k| q.src.node(k).comment.clone()).filter(|c| !c.is_empty()).map(|c| format!(" {c}")).unwrap_or_default();
        if q.tries >= MAX_TRIES { self.quiz_reveal(&tv("{san} is not it either.{why}", &[("san", &mine_san), ("why", &why)])); return; }
        let x = if q.tries == 1 { t("Two more tries; a right answer now gives half the points.") } else { t("Last try; it gives no points.") };
        q.msg = tv("{san} is not the answer.{why} {x}", &[("san", &mine_san), ("why", &why), ("x", &x)]);
        q.kind = Tone::Bad;
        self.changed(true);
    }

    fn quiz_reveal(&mut self, prefix: &str) {
        let Mode::Quiz(q) = &self.md.mode else { return };
        if q.phase != Phase::Ask { return; }
        let main = q.src.node(q.list[q.i]).children[0];
        let title = tv("The answer: {moveName}", &[("moveName", &move_name(&q.src, main))]);
        self.quiz_settle(0, Tone::Bad, title, prefix.to_string());
    }

    fn quiz_settle(&mut self, points: u32, kind: Tone, title: String, msg: String) {
        let Mode::Quiz(q) = &mut self.md.mode else { return };
        let qn = q.list[q.i];
        let max = q.src.node(qn).quiz.as_ref().map(|z| z.points).unwrap_or(1);
        q.results.push((points, max));
        q.phase = Phase::Answered;
        q.kind = kind;
        q.title = title;
        q.msg = msg;
        q.deadline = None;
        let main = q.src.node(qn).children[0];
        self.catch_up(main);
        self.changed(true);
    }

    fn quiz_finish(&mut self) {
        let Mode::Quiz(q) = &mut self.md.mode else { return };
        let mut last = q.src.root;
        while let Some(&c) = q.src.node(last).children.first() { last = c; }
        let res = q.src.header("Result").unwrap_or("*").to_string();
        self.catch_up(last);
        self.game.set_header("Result", &res);
        if let Mode::Quiz(q) = &mut self.md.mode { q.phase = Phase::Done; }
        self.changed(true);
    }

    pub(super) fn quiz_act(&mut self, ctx: &Context, a: &str) {
        match a {
            "reveal" => self.quiz_reveal(""),
            "next" => { if let Mode::Quiz(q) = &mut self.md.mode { if q.phase == Phase::Answered { q.i += 1; } } self.next_question(); }
            "again" => self.start_quiz(ctx),
            "back" | "exit" => self.end_quiz(),
            _ => {}
        }
    }

    pub(super) fn quiz_items(&mut self) -> Vec<PItem> {
        let Mode::Quiz(q) = &self.md.mode else { return vec![] };
        let points: u32 = q.results.iter().map(|r| r.0).sum();
        let max: u32 = q.results.iter().map(|r| r.1).sum();
        let solved = q.results.iter().filter(|r| r.0 > 0).count();
        let pct = if max > 0 { ((100.0 * points as f64) / max as f64).round() as u32 } else { 0 };
        if q.phase == Phase::Done {
            return vec![
                PItem::Status(tn("Done: {points} of {n} point ({pct}%)", "Done: {points} of {n} points ({pct}%)", max as i64, &[("points", &points.to_string()), ("pct", &pct.to_string())]), Tone::Normal),
                PItem::Para(tv("{solved} of {count} solved. The comments of the game are in the notation.", &[("solved", &solved.to_string()), ("count", &tn("{n} question", "{n} questions", q.results.len() as i64, &[]))]), false),
                PItem::Buttons(vec![pbtn("quiz-again", t("Try again"), BtnKind::Normal), pbtn("quiz-back", t("Back to the game"), BtnKind::Primary)]),
            ];
        }
        let qn = q.list[q.i];
        let z = q.src.node(qn).quiz.clone().unwrap_or(Quiz { points: 1, seconds: 0, text: String::new() });
        let asking = q.phase == Phase::Ask;
        let clock = if asking { q.deadline.map(|d| { let left = d.saturating_duration_since(Instant::now()).as_secs_f64().ceil() as u32; let s = time_text(left); (if s.is_empty() { "0:00".into() } else { s }, left <= 10) }) } else { None };
        let head = tv("Question {n} of {length} · {count}", &[("n", &(q.i + 1).to_string()), ("length", &q.list.len().to_string()), ("count", &tn("{n} point", "{n} points", z.points as i64, &[]))]);
        let mut out = vec![PItem::Head(head, clock)];
        let status = if asking { if z.text.is_empty() { default_question(Some(q.src.node(qn).pos.turn)) } else { z.text.clone() } } else { q.title.clone() };
        out.push(PItem::Status(status, if asking { Tone::Normal } else { q.kind }));
        if !q.msg.is_empty() { out.push(PItem::Para(q.msg.clone(), true)); }
        if !q.results.is_empty() { out.push(PItem::Stats(vec![tn("{points} of {n} point so far", "{points} of {n} points so far", max as i64, &[("points", &points.to_string())])])); }
        let main = if asking { pbtn("quiz-reveal", t("Show the answer"), BtnKind::Normal) } else { pbtn("quiz-next", if q.i + 1 < q.list.len() { t("Next question") } else { t("See the result") }, BtnKind::Primary) };
        out.push(PItem::Buttons(vec![main, pbtn("quiz-exit", t("Exit"), BtnKind::Ghost)]));
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn scoring_and_text() {
        assert_eq!(quiz_score(3, 1, false), 3);
        assert_eq!(quiz_score(3, 2, false), 2);
        assert_eq!(quiz_score(5, 3, false), 0);
        assert_eq!(quiz_score(5, 1, true), 0);
        assert_eq!(clean_text("  Find [the] {move}\n now "), "Find the move now");
        assert_eq!(time_text(60), "1:00");
        assert_eq!(time_text(0), "");
        let g = crate::chess::pgn::parse_game("1. e4 {[%quiz 3 60 Best?]} e5 (1... c5 $1) (1... a6 {weak}) 2. Nf3 *").unwrap();
        let q = quiz_nodes(&g);
        assert_eq!(q.len(), 1);
        let (r, w) = answers_at(&g, q[0]);
        assert_eq!((r.len(), w.len()), (2, 1));
    }
}

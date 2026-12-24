// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Replay training: the game on the board is played again, and the user guesses the moves of one side or of both. The
//! move of the game gets 3 points. When the engine checks the guesses, another move gets 2 points if it is as good
//! and 1 point if it is close. A hint costs a point. The guesses stay in the notation as variations, so that the game
//! can be analysed afterwards.

use std::time::{Duration, Instant};

use egui::{Context, Rect};

use super::form::{self, BtnKind};
use super::modes::{pbtn, Mode, PItem, Tone};
use super::{RsApp, View};
use crate::board::{ArrowColor, AutoShape};
use crate::chess::game::{Game, NodeId};
use crate::chess::position::Color as Side;
use crate::engine::{self, Go, Info};
use crate::i18n::{t, tn, tv};
use crate::widgets::Kit;

const CHECK_MS: u64 = 500;
pub const POINTS_GAME: u32 = 3;
pub const POINTS_GOOD: u32 = 2;
pub const POINTS_OK: u32 = 1;

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum GuessKind { Game, Good, Ok, Miss, Shown }

#[derive(Clone, Copy, Debug)]
pub struct Grade { pub kind: GuessKind, pub points: u32 }

/// How much win chance the guess gives up compared with the move of the game, from the mover's point of view. None
/// when the lines do not contain both.
pub fn guess_loss(lines: &[Option<Info>], guess: &str, game: &str, turn: Side) -> Option<f64> {
    let find = |u: &str| lines.iter().flatten().find(|l| l.pv.first().map(String::as_str) == Some(u));
    let (a, b) = (find(guess)?, find(game)?);
    let wa = engine::white_pov(a, turn == Side::W);
    let wb = engine::white_pov(b, turn == Side::W);
    let (ca, cb) = (engine::win_chance(wa.cp, wa.mate), engine::win_chance(wb.cp, wb.mate));
    Some(if turn == Side::W { cb - ca } else { ca - cb })
}

pub fn grade_guess(same: bool, loss: Option<f64>, hint: bool) -> Grade {
    let kind = if same { GuessKind::Game } else if loss.is_some_and(|l| l <= 0.02) { GuessKind::Good } else if loss.is_some_and(|l| l <= 0.06) { GuessKind::Ok } else { GuessKind::Miss };
    let base = match kind { GuessKind::Game => POINTS_GAME, GuessKind::Good => POINTS_GOOD, GuessKind::Ok => POINTS_OK, _ => 0 };
    Grade { kind, points: base.saturating_sub(if hint { 1 } else { 0 }) }
}

/// (guesses, moves of the game that were found, points, maximum, percent)
pub fn summary(g: &[Grade]) -> (usize, usize, u32, u32, u32) {
    let count = g.len();
    let same = g.iter().filter(|x| x.kind == GuessKind::Game).count();
    let points: u32 = g.iter().map(|x| x.points).sum();
    let max = count as u32 * POINTS_GAME;
    (count, same, points, max, if max > 0 { ((100.0 * points as f64) / max as f64).round() as u32 } else { 0 })
}

/// The plies that the user guesses. sides: "w", "b" or "wb"; from: the first ply
pub fn guess_plies(start: Side, n: usize, sides: &str, from: usize) -> Vec<usize> {
    (from..n).filter(|i| { let turn = if (i % 2 == 0) == (start == Side::W) { 'w' } else { 'b' }; sides.contains(turn) }).collect()
}

#[derive(Clone)]
pub struct ReplayAsk { sides: usize, from_cur: bool, check: bool, cur_ply: usize, cur_move: u32, names: [String; 2] }

pub struct Last { grade: Grade, guess: String, game: String, no: String }

pub struct ReplayState {
    moves: Vec<String>,
    pub result: String,
    ply: usize,
    pub sides: String,
    check: bool,
    guesses: Vec<Grade>,
    to_guess: usize,
    hint: bool,
    pub busy: bool,
    pub done: bool,
    last: Option<Last>,
    status: String,
    /// when the next move of the game is played
    step_at: Option<Instant>,
    /// the engine compares a guess: (tag, node of the guess)
    cmp: Option<(u64, NodeId)>,
}

impl RsApp {
    pub(super) fn start_replay_dialog(&mut self) {
        if matches!(self.md.mode, Mode::Match(_)) { self.show_toast(&t("An engine match is running; stop it first"), false); return; }
        if matches!(&self.md.mode, Mode::Play(p) if !p.over) { self.confirm_leave_game("replay-dialog"); return; }
        let src = if let Some(s) = self.md.saved.as_ref().filter(|_| matches!(self.md.mode, Mode::Train(_))) { &s.game } else { &self.game };
        if src.mainline().len() < 2 { self.show_toast(&t("Open a game first: replay training goes through the moves of the game on the board"), false); return; }
        let cur = src.current;
        let cur_ply = if src.is_mainline(cur) { src.ply(cur) } else { 0 };
        let nm = |k: &str| match src.header(k) { Some(v) if !v.is_empty() && v != "?" => v.to_string(), _ => t(k) };
        let sides = match self.store.get("rs.replay.sides") { Some("b") => 1, Some("wb") => 2, _ => 0 };
        self.md.replay_ask = Some(ReplayAsk { sides, from_cur: cur_ply > 0, check: self.store.get("rs.replay.check") != Some("0"), cur_ply, cur_move: src.node(cur).pos.fullmove, names: [nm("White"), nm("Black")] });
    }

    pub(super) fn replay_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.md.replay_ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 460.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let sides = vec![a.names[0].clone(), a.names[1].clone(), t("Both sides")];
        let from = vec![t("From the first move"), if a.cur_ply > 0 { tv("From move {n}", &[("n", &a.cur_move.to_string())]) } else { t("From the current move") }];
        let ck = t("Compare other moves with the game move (the engine looks for half a second)");
        let hint = tv("The game move: {game} points. As good as the game move: {good}. Close to it: {ok}. A hint costs 1 point.", &[("game", "3"), ("good", "2"), ("ok", "1")]);
        let h = form::seg_field_h(&form::seg_rows(&p0, &sides, bw, true)) + 14.0 + form::seg_field_h(&form::seg_rows(&p0, &from, bw, false)) + 14.0
            + form::check_height(&p0, &pal, &ck, bw) + 14.0 + form::small_para_height(&p0, &pal, bw, &hint);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "replay-ask", &t("Replay training"), w, h, &[t("Cancel"), t("Start")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "rp-sides", &t("Guess the moves of"), &sides, a.sides, true);
            if let Some(i) = c { a.sides = i; }
            y += hh + 14.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "rp-from", &t("Start"), &from, if a.from_cur { 1 } else { 0 }, false);
            if let Some(i) = c { a.from_cur = i == 1; }
            y += hh + 14.0;
            let (tg, hh) = form::check(&mut kit, &p, x, y, bw, "rp-check", &ck, a.check);
            if tg { a.check = !a.check; }
            y += hh + 14.0;
            form::small_para(&p, &pal, x, y, bw, &hint, Some(pal.faint));
        }
        self.svg = svg;
        if close || clicked == Some(0) { self.md.replay_ask = None; return; }
        if clicked == Some(1) {
            let s = ["w", "b", "wb"][a.sides];
            self.store.set("rs.replay.sides", s);
            self.store.set("rs.replay.check", if a.check { "1" } else { "0" });
            self.md.replay_ask = None;
            let ctx = ui.ctx().clone();
            self.start_replay(&ctx, s, if a.from_cur { a.cur_ply } else { 0 }, a.check);
            return;
        }
        self.md.replay_ask = Some(a);
    }

    pub(super) fn start_replay(&mut self, ctx: &Context, sides: &str, from_ply: usize, check: bool) {
        // started from Training: use the game that was on the board before
        let src = if matches!(self.md.mode, Mode::Train(_)) { self.md.saved.as_ref().map(|s| s.game.clone()).unwrap_or_else(|| self.game.clone()) } else { self.game.clone() };
        let moves: Vec<String> = src.mainline().iter().map(|&n| src.node(n).uci.clone()).collect();
        let Ok(mut g) = Game::new(&src.start_fen, src.chess960) else { return };
        g.headers = src.headers.clone();
        let result = g.header("Result").unwrap_or("*").to_string();
        g.set_header("Result", "*");
        let start = g.node(g.root).pos.turn;
        let to_guess = guess_plies(start, moves.len(), sides, from_ply);
        if to_guess.is_empty() { self.show_toast(&t("No moves of that side are left in this game"), false); return; }
        let mut at = g.root;
        for u in moves.iter().take(from_ply) { match g.play_uci(u, at) { Some(n) => at = n, None => break } }
        g.go_to(at);
        let was_train = matches!(self.md.mode, Mode::Train(_));
        if !was_train { self.md.saved = None; }
        self.leave_modes();
        self.engines_off(ctx);
        // the game itself comes back when the replay ends
        if self.md.saved.is_none() { self.md.saved = Some(super::modes::Saved { game: src, db_cur: self.db.cur, flipped: self.flipped }); }
        self.set_mode_game(g);
        self.game.go_to(at);
        self.md.mode = Mode::Replay(Box::new(ReplayState { moves, result, ply: from_ply, sides: sides.to_string(), check, guesses: vec![], to_guess: to_guess.len(), hint: false, busy: false, done: false, last: None, status: String::new(), step_at: None, cmp: None }));
        self.flipped = sides == "b";
        self.view = View::Analysis;
        self.tab = super::SideTab::Notation;
        self.changed(true);
        self.replay_advance();
    }

    pub(super) fn end_replay(&mut self) {
        if let Mode::Replay(r) = &self.md.mode { let res = r.result.clone(); self.game.set_header("Result", &res); }
        let none = matches!(&self.md.mode, Mode::Replay(r) if r.guesses.is_empty());
        self.md.mode = Mode::Analysis;
        self.md.shapes.clear();
        self.view = View::Analysis;
        // nothing guessed: the game comes back as it was
        if none { self.restore_board(); return; }
        // the replayed game with the guesses stays on the board, and an original with unsaved work gets its own tab
        if let Some(s) = self.md.saved.take() {
            let replayed = std::mem::replace(&mut self.game, s.game);
            self.db.cur = s.db_cur;
            if !self.tab_for_open() { self.snapshot_as(true); }
            self.game = replayed;
            self.db.cur = None;
        }
        self.changed(true);
    }

    /// Plays moves of the game, one at a time, until it is the turn of the guessed side.
    fn replay_advance(&mut self) {
        let last = self.last_mainline();
        let turn = self.game.node(last).pos.turn;
        let Mode::Replay(r) = &mut self.md.mode else { return };
        if r.ply >= r.moves.len() {
            r.done = true;
            let res = r.result.clone();
            self.game.set_header("Result", &res);
            self.changed(true);
            return;
        }
        if r.sides.contains(turn.ch()) { r.hint = false; r.busy = false; return; }
        r.busy = true;
        r.step_at = Some(Instant::now() + Duration::from_millis(450));
    }

    pub(super) fn replay_tick(&mut self, _ctx: &Context) {
        let Mode::Replay(r) = &mut self.md.mode else { return };
        if let Some(at) = r.step_at {
            if Instant::now() >= at {
                r.step_at = None;
                let u = r.moves[r.ply].clone();
                r.ply += 1;
                r.busy = false;
                let last = self.last_mainline();
                let before = self.game.node(last).pos;
                if let Some(n) = self.game.play_uci(&u, last) {
                    if let Some(m) = self.game.node(n).mv { if self.s.animate { self.board.animate(&before, &m, false, 160.0); } }
                    self.game.go_to(n);
                    self.changed(true);
                }
                self.replay_advance();
            }
            return;
        }
        if let Some((tag, guess)) = r.cmp {
            if !self.mq_done(tag) { return; }
            let lines = self.mq_take(tag).flatten();
            if let Mode::Replay(r) = &mut self.md.mode { r.cmp = None; }
            self.replay_grade(guess, lines);
        }
    }

    pub(super) fn after_replay_move(&mut self, ctx: &Context) {
        let guess = self.game.current;
        let Some(before) = self.game.node(guess).parent else { return };
        let Mode::Replay(r) = &mut self.md.mode else { return };
        if r.done { return; }
        let game_uci = r.moves[r.ply].clone();
        let same = self.game.node(guess).uci == game_uci;
        if !same && r.check {
            r.busy = true;
            r.status = t("Comparing your move with the game move…");
            let fen = self.game.start_fen.clone();
            let path: Vec<String> = self.game.path(before).iter().map(|&n| self.game.node(n).uci.clone()).collect();
            let gu = self.game.node(guess).uci.clone();
            let tag = self.mq_search(ctx, &fen, path, Go::Limits(vec![("movetime", CHECK_MS)]), 2, vec![gu, game_uci]);
            if let Mode::Replay(r) = &mut self.md.mode { r.cmp = Some((tag, guess)); }
            return;
        }
        self.replay_grade(guess, None);
    }

    fn replay_grade(&mut self, guess: NodeId, lines: Option<Vec<Option<Info>>>) {
        let Some(before) = self.game.node(guess).parent else { return };
        let turn = self.game.node(before).pos.turn;
        let Mode::Replay(r) = &mut self.md.mode else { return };
        let game_uci = r.moves[r.ply].clone();
        let guess_uci = self.game.node(guess).uci.clone();
        let same = guess_uci == game_uci;
        let loss = lines.as_ref().and_then(|l| guess_loss(l, &guess_uci, &game_uci, turn));
        let grade = grade_guess(same, loss, r.hint);
        r.guesses.push(grade);
        let mut game_node = guess;
        if !same {
            self.game.node_mut(guess).comment = tv("My guess ({count})", &[("count", &tn("{n} point", "{n} points", grade.points as i64, &[]))]);
            if let Some(n) = self.game.play_uci(&game_uci, before) { self.game.promote(n); game_node = n; }
        }
        let bp = self.game.node(before).pos;
        let no = if turn == Side::W { format!("{}.", bp.fullmove) } else { format!("{}...", bp.fullmove) };
        let Mode::Replay(r) = &mut self.md.mode else { return };
        r.last = Some(Last { grade, guess: self.game.node(guess).san.clone(), game: self.game.node(game_node).san.clone(), no });
        r.ply += 1;
        r.busy = false;
        r.status.clear();
        self.md.shapes.clear();
        if !same {
            let before_pos = self.game.node(before).pos;
            if let Some(m) = self.game.node(game_node).mv { if self.s.animate { self.board.animate(&before_pos, &m, false, 160.0); } }
        }
        self.game.go_to(game_node);
        self.changed(true);
        self.replay_advance();
    }

    pub(super) fn replay_act(&mut self, _ctx: &Context, a: &str) {
        match a {
            "hint" => {
                let last = self.last_mainline();
                let pos = self.game.node(last).pos;
                let Mode::Replay(r) = &mut self.md.mode else { return };
                if r.busy || r.done { return; }
                if let Some(m) = pos.move_from_uci(&r.moves[r.ply]) {
                    r.hint = true;
                    self.md.shapes = vec![AutoShape { from: m.from, to: m.from, color: ArrowColor::Green, width: 0.0, opacity: 1.0 }];
                }
            }
            "show" => {
                let last = self.last_mainline();
                let Mode::Replay(r) = &mut self.md.mode else { return };
                if r.busy || r.done { return; }
                let u = r.moves[r.ply].clone();
                let bp = self.game.node(last).pos;
                if let Some(n) = self.game.play_uci(&u, last) {
                    let no = if bp.turn == Side::W { format!("{}.", bp.fullmove) } else { format!("{}...", bp.fullmove) };
                    let Mode::Replay(r) = &mut self.md.mode else { return };
                    let g = Grade { kind: GuessKind::Shown, points: 0 };
                    r.guesses.push(g);
                    r.last = Some(Last { grade: g, guess: String::new(), game: self.game.node(n).san.clone(), no });
                    r.ply += 1;
                    self.md.shapes.clear();
                    if let Some(m) = self.game.node(n).mv { if self.s.animate { self.board.animate(&bp, &m, false, 160.0); } }
                    self.game.go_to(n);
                    self.changed(true);
                    self.replay_advance();
                }
            }
            "exit" => self.end_replay(),
            "analyze" => { self.end_replay(); self.analyze_game_click(); }
            _ => {}
        }
    }

    pub(super) fn replay_items(&mut self) -> Vec<PItem> {
        let last = self.last_mainline();
        let turn = self.game.node(last).pos.turn;
        let Mode::Replay(r) = &self.md.mode else { return vec![] };
        let (count, same, points, max, pct) = summary(&r.guesses);
        if r.done {
            let x = if r.guesses.iter().any(|g| g.kind != GuessKind::Game && g.kind != GuessKind::Shown) { t(" Your other moves are in the notation as variations.") } else { String::new() };
            return vec![
                PItem::Status(tn("Done: {points} of {n} point ({pct}%)", "Done: {points} of {n} points ({pct}%)", max as i64, &[("points", &points.to_string()), ("pct", &pct.to_string())]), Tone::Normal),
                PItem::Para(tn("You found {same} of {n} game move.{x}", "You found {same} of {n} game moves.{x}", count as i64, &[("same", &same.to_string()), ("x", &x)]), false),
                PItem::Buttons(vec![pbtn("replay-analyze", t("Analyze game"), BtnKind::Primary), pbtn("replay-exit", t("Exit"), BtnKind::Normal)]),
            ];
        }
        let who = if turn == Side::W { t("White") } else { t("Black") };
        let guessing = r.sides.contains(turn.ch()) && !r.busy;
        let status = if !r.status.is_empty() { r.status.clone() } else if guessing { tv("{who} to move: what was played here?", &[("who", &who)]) } else { t("The game goes on…") };
        let mut out = vec![PItem::Status(status, Tone::Normal)];
        if let Some(l) = &r.last {
            let game = format!("{}{}", l.no, crate::i18n::local_san(&l.game));
            let pts = tn("{n} point", "{n} points", l.grade.points as i64, &[]);
            let gs = crate::i18n::local_san(&l.guess);
            let txt = match l.grade.kind {
                GuessKind::Game => tv("{game} is the game move: {pts}.", &[("game", &game), ("pts", &pts)]),
                GuessKind::Good => tv("The game went {game}. Your {guessSan} is as good: {pts}.", &[("game", &game), ("guessSan", &gs), ("pts", &pts)]),
                GuessKind::Ok => tv("The game went {game}. Your {guessSan} is close: {pts}.", &[("game", &game), ("guessSan", &gs), ("pts", &pts)]),
                GuessKind::Shown => tv("The game went {game}.", &[("game", &game)]),
                GuessKind::Miss => tv("The game went {game}. Your {guessSan}: no points.", &[("game", &game), ("guessSan", &gs)]),
            };
            out.push(PItem::Para(txt, matches!(l.grade.kind, GuessKind::Game | GuessKind::Good)));
        }
        out.push(PItem::Stats(vec![tn("{points} of {n} point", "{points} of {n} points", max as i64, &[("points", &points.to_string())]), tn("{same} of {n} game move found", "{same} of {n} game moves found", count as i64, &[("same", &same.to_string())]), tv("{n} to go", &[("n", &(r.to_guess.saturating_sub(count)).to_string())])]));
        out.push(PItem::Buttons(vec![
            pbtn("replay-hint", t("Hint"), BtnKind::Normal).off(!guessing || r.hint).tip(t("Mark the piece that moved in the game (costs 1 point)")),
            pbtn("replay-show", t("Show move"), BtnKind::Normal).off(!guessing).tip(t("Play the game move (no points)")),
            pbtn("replay-exit", t("Exit"), BtnKind::Ghost),
        ]));
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::engine::Info;
    fn line(u: &str, cp: i32) -> Option<Info> { let mut i = Info::default(); i.pv = vec![u.into()]; i.cp = Some(cp); Some(i) }
    #[test]
    fn grading() {
        assert_eq!(grade_guess(true, None, false).points, 3);
        assert_eq!(grade_guess(true, None, true).points, 2);
        assert_eq!(grade_guess(false, Some(0.01), false).kind, GuessKind::Good);
        assert_eq!(grade_guess(false, Some(0.05), false).points, 1);
        assert_eq!(grade_guess(false, Some(0.2), false).points, 0);
        assert_eq!(grade_guess(false, None, false).kind, GuessKind::Miss);
        assert_eq!(guess_plies(Side::W, 6, "w", 0), vec![0, 2, 4]);
        assert_eq!(guess_plies(Side::B, 4, "w", 1), vec![1, 3]);
        assert_eq!(guess_plies(Side::W, 4, "wb", 2), vec![2, 3]);
        let l = vec![line("e2e4", 30), line("d2d4", 25)];
        let loss = guess_loss(&l, "d2d4", "e2e4", Side::W).unwrap();
        assert!(loss > 0.0 && loss < 0.02);
        assert_eq!(guess_loss(&l, "c2c4", "e2e4", Side::W), None);
        let s = summary(&[grade_guess(true, None, false), grade_guess(false, None, false)]);
        assert_eq!((s.0, s.1, s.2, s.3, s.4), (2, 1, 3, 6, 50));
    }
}

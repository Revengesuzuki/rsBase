// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Help while entering and studying moves: the blunder check after a move that was entered with the engine panel off,
//! the coloured target squares of assisted analysis, and the symbol of the move on the board.

use std::collections::HashMap;

use egui::{Color32, Context, Pos2, Rect, Vec2};

use super::RsApp;
use crate::board::Board;
use crate::chess::game::NodeId;
use crate::chess::position::Color as Side;
use crate::commentary::{self as cmt, Ev};
use crate::engine::{self, Go, Info, Job};
use crate::gfx;
use crate::i18n::{local_san, t, tv};

const CHECK_MS: u64 = 300;
const BLUNDER_LOSS: f64 = 0.2;

/// None = checked and nothing found; Some(best move in SAN) = the move is a blunder
pub type BlunderMap = HashMap<NodeId, Option<String>>;

pub struct BlunderJob { node: NodeId, step: u8, tag: u64, best: Option<Info> }

pub struct HintJob { tag: u64, from: u8, node: NodeId, by_to: Vec<(u8, String)>, was_on: bool }

/// The hints on the board, and for which piece in which position they were made
#[derive(Default)]
pub struct Hints { pub from: u8, pub node: NodeId, pub list: Vec<(u8, u8)> }

impl RsApp {
    fn job_search(&mut self, node: NodeId, extra: Option<&str>, ms: u64, multipv: u32, searchmoves: Vec<String>) -> u64 {
        self.search_tag += 1;
        let tag = self.search_tag;
        // the info lines of this job must not appear as the live analysis of the board
        self.search_node = None;
        let mut moves: Vec<String> = self.game.path(node).iter().map(|&x| self.game.node(x).uci.clone()).collect();
        if let Some(u) = extra { moves.push(u.to_string()); }
        let job = Job { tag, fen: self.game.start_fen.clone(), moves, go: Go::Limits(vec![("movetime", ms)]), multipv: Some(multipv), searchmoves };
        let mut ev = vec![];
        self.engine.search(job, &mut ev);
        tag
    }

    // ------------------------------------------------------------------ blunder check

    /// After a move was entered on the board with the engine panel off: two short searches, one before the move and
    /// one after it.
    pub(super) fn blunder_check(&mut self, ctx: &Context) {
        if !self.md.mode.is_analysis() || !self.s.blunder_check || self.engine_on || self.engine_taken() || self.explain.is_some() { return; }
        let n = self.game.current;
        if self.game.node(n).parent.is_none() || self.game.node(n).mv.is_none() || self.blunders.contains_key(&n) { return; }
        if !self.engine.running() {
            if !self.ensure_engine(ctx) { self.engine_error = None; return; }
        }
        if self.engine.state == engine::State::Searching || self.engine.state == engine::State::Stopping {
            if self.bc.is_none() { return; }
        }
        self.bc = Some(BlunderJob { node: n, step: 0, tag: 0, best: None });
        self.bc_tick();
    }

    pub(super) fn bc_tick(&mut self) {
        let Some(j) = &self.bc else { return };
        if j.tag != 0 { return; }
        if self.engine_on || self.run.is_some() || !self.engine.running() { self.bc = None; return; }
        if self.engine.state == engine::State::Starting { return; }
        let (node, step) = (j.node, j.step);
        let Some(p) = self.game.node(node).parent else { self.bc = None; return };
        let uci = self.game.node(node).uci.clone();
        let tag = if step == 0 { self.job_search(p, None, CHECK_MS, 1, vec![]) } else { self.job_search(p, Some(&uci), CHECK_MS, 1, vec![]) };
        self.bc.as_mut().unwrap().tag = tag;
    }

    pub(super) fn bc_best(&mut self, tag: u64, lines: &[Option<Info>]) -> bool {
        let Some(j) = &mut self.bc else { return false };
        if j.tag != tag || tag == 0 { return false; }
        let top = lines.first().cloned().flatten();
        if j.step == 0 {
            j.best = top;
            j.step = 1;
            j.tag = 0;
            self.bc_tick();
            return true;
        }
        let j = self.bc.take().unwrap();
        let (Some(b), Some(a)) = (j.best, top) else { return true };
        if b.pv.is_empty() || self.engine_on { return true; }
        let n = j.node;
        let Some(p) = self.game.node(n).parent else { return true };
        let before = self.game.node(p).pos;
        let mover = before.turn;
        let wb = engine::white_pov(&b, mover == Side::W);
        let wa = engine::white_pov(&a, mover != Side::W);
        let (eb, ea) = (Ev { cp: wb.cp, mate: wb.mate }, Ev { cp: wa.cp, mate: wa.mate });
        let loss = cmt::loss_between(eb, ea, wb.wdl, wa.wdl, mover);
        let uci = self.game.node(n).uci.clone();
        if loss < BLUNDER_LOSS || b.pv[0] == uci { self.blunders.insert(n, None); return true; }
        let best_san = before.move_from_uci(&b.pv[0]).map(|m| before.to_san(&m)).unwrap_or_else(|| b.pv[0].clone());
        self.blunders.insert(n, Some(best_san.clone()));
        let mate_in = match ea.mate { Some(m) if (m > 0) != (mover == Side::W) => m.abs(), _ => 0 };
        let no = format!("{}{}", before.fullmove, if mover == Side::W { "." } else { "..." });
        let what = if mate_in != 0 { tv("allows mate in {mateIn}", &[("mateIn", &mate_in.to_string())]) }
            else { tv("is a blunder ({score})", &[("score", &engine::shown_score(ea.cp, ea.mate))]) };
        let msg = tv("{no}{san} {what}. {no}{bestSan} was better ({score}). Press E for why.", &[("no", &no), ("san", &local_san(&self.game.node(n).san)), ("what", &what),
            ("bestSan", &local_san(&best_san)), ("score", &engine::shown_score(eb.cp, eb.mate))]);
        self.show_toast(&msg, true);
        true
    }

    // ------------------------------------------------------------------ assisted analysis

    /// A piece was picked up: one short search limited to its moves (searchmoves), with one line per move.
    pub(super) fn assisted_hints(&mut self, from: u8) {
        // never in a puzzle, a game or a quiz, because the coloured squares would give the answer away
        if !self.md.mode.is_analysis() || !self.s.assisted || !self.s.legal_moves || self.engine_taken() || self.explain.is_some() || !self.engine.running() || !self.engine.has("MultiPV") { return; }
        if self.engine.state == engine::State::Starting { return; }
        let node = self.game.current;
        let pos = self.game.node(node).pos;
        let moves = pos.moves_from(from);
        if moves.is_empty() { return; }
        // one move per target square; of the promotions only the one to a queen
        let mut by_to: Vec<(u8, String)> = vec![];
        for m in &moves {
            let u = pos.to_uci(m);
            match by_to.iter_mut().find(|x| x.0 == m.to) { Some(x) => if u.ends_with('q') { x.1 = u; }, None => by_to.push((m.to, u)) }
        }
        let list: Vec<String> = by_to.iter().map(|x| x.1.clone()).collect();
        let was_on = self.engine_on;
        let ms = 250 + 40 * list.len().min(10) as u64;
        let tag = self.job_search(node, None, ms, list.len() as u32, list);
        self.hint_job = Some(HintJob { tag, from, node, by_to, was_on });
    }

    pub(super) fn hint_best(&mut self, tag: u64, lines: &[Option<Info>]) -> bool {
        let Some(j) = &self.hint_job else { return false };
        if j.tag != tag { return false; }
        let j = self.hint_job.take().unwrap();
        // live analysis was interrupted for this search and now continues
        if j.was_on && self.engine_on { self.start_analysis(); }
        if self.game.current != j.node || self.board.selected != Some(j.from) { return true; }
        let turn = self.game.node(j.node).pos.turn;
        let mut value: HashMap<String, f64> = HashMap::new();
        for l in lines.iter().flatten() {
            if l.pv.is_empty() || l.bound.is_some() { continue; }
            let w = engine::white_pov(l, turn == Side::W);
            let v = engine::win_chance(w.cp, w.mate);
            value.insert(l.pv[0].clone(), if turn == Side::W { v } else { 1.0 - v });
        }
        if value.is_empty() { return true; }
        let best = value.values().cloned().fold(f64::MIN, f64::max);
        let list = j.by_to.iter().filter_map(|(to, u)| value.get(u).map(|v| { let d = best - v; (*to, if d <= 0.04 { 0 } else if d <= 0.12 { 1 } else { 2 }) })).collect();
        self.hints = Hints { from: j.from, node: j.node, list };
        true
    }

    pub(super) fn hint_cancelled(&mut self, tag: u64) {
        if self.hint_job.as_ref().is_some_and(|j| j.tag == tag) {
            let j = self.hint_job.take().unwrap();
            if j.was_on && self.engine_on && self.run.is_none() { self.start_analysis(); }
        }
        if self.bc.as_ref().is_some_and(|j| j.tag == tag) { self.bc = None; }
    }

    /// The hints for the board, but only while the same piece is picked up in the same position
    pub(super) fn current_hints(&self) -> Vec<(u8, u8)> {
        if self.hints.node == self.game.current && self.board.selected == Some(self.hints.from) { self.hints.list.clone() } else { vec![] }
    }

    // ------------------------------------------------------------------ the move symbol on the board

    /// The symbol to show: first one from the notation, then the result of the blunder check, then the engine's label
    fn move_badge(&self) -> Option<(String, &'static str, String, bool)> {
        let n = self.game.current;
        let nd = self.game.node(n);
        if !self.s.move_badges || nd.parent.is_none() || nd.mv.is_none() { return None; }
        // no hints while the user plays, solves a puzzle or guesses moves
        match &self.md.mode {
            super::modes::Mode::Play(p) if !p.over => return None,
            super::modes::Mode::Train(_) | super::modes::Mode::Replay(_) => return None,
            super::modes::Mode::Quiz(q) if q.phase == super::quiz::Phase::Ask => return None,
            _ => {}
        }
        for &g in &nd.nags {
            let b = match g { 3 => Some(("!!", "brilliant", "Brilliant move")), 1 => Some(("!", "great", "Good move")), 5 => Some(("!?", "interesting", "Interesting move")),
                6 => Some(("?!", "inaccuracy", "Dubious move")), 2 => Some(("?", "mistake", "Mistake")), 4 => Some(("??", "blunder", "Blunder")), _ => None };
            if let Some((s, c, tip)) = b { return Some((s.to_string(), c, t(tip), false)); }
        }
        if !self.engine_on { if let Some(Some(best)) = self.blunders.get(&n) {
            return Some(("??".into(), "blunder", tv("Blunder check: {bestSan} was better", &[("bestSan", &local_san(best))]), false));
        } }
        let mt = self.cm.cache.get(&n).map(|c| c.move_text.as_str()).unwrap_or("");
        let (_, k) = cmt::label_of(&self.game, &self.cm.engine, n, self.is_book(n), mt)?;
        let (sym, class, icon) = match k {
            "Book move" => ("", "book", true), "Brilliant" => ("!!", "brilliant", false), "Great move" => ("!", "great", false), "Best move" => ("★", "best", false),
            "Checkmate" => ("#", "mate", false), "Excellent" => ("✓", "excellent", false), "Inaccuracy" => ("?!", "inaccuracy", false), "Mistake" => ("?", "mistake", false),
            "Blunder" => ("??", "blunder", false), _ => return None,
        };
        Some((sym.to_string(), class, cmt::label_text(k), icon))
    }

    /// A disc of 5.2% of the board at the top right corner of the target square, kept inside the board at its edge
    pub(super) fn paint_move_badge(&mut self, ui: &mut egui::Ui, board: Rect) {
        let Some((sym, class, tip, icon)) = self.move_badge() else { return };
        let Some(m) = self.game.cur().mv else { return };
        if self.board.animating() { return; }
        let sq = Board::sq_rect(board, m.to, self.flipped);
        let size = board.width();
        let (x, y) = ((sq.left() - board.left()) / size * 100.0, (sq.top() - board.top()) / size * 100.0);
        let left = (x + 12.5 - 2.6).min(100.0 - 5.4);
        let top = (y - 2.4).max(0.2);
        let d = size * 0.052;
        let r = Rect::from_min_size(Pos2::new(board.left() + left / 100.0 * size, board.top() + top / 100.0 * size), Vec2::splat(d));
        self.draw_marker(ui, r, class, &sym);
        let _ = icon;
        ui.interact(r, ui.id().with("move-badge"), egui::Sense::hover()).on_hover_text(tip);
    }

    /// Draws one marker in `r`: the colour of the class with its text sign or vector glyph.
    pub(super) fn draw_marker(&mut self, ui: &mut egui::Ui, r: Rect, class: &str, sym: &str) {
        let d = r.width();
        let p = ui.painter().clone();
        // the disc with rim and inner ring is one SVG at the real pixel size, and the text sign is set on top
        let mut svg = std::mem::take(&mut self.svg);
        let ctx = ui.ctx().clone();
        if let Some(tex) = svg.get(&ctx, &format!("badge-{class}"), || crate::badges::disc_svg(class), Vec2::splat(d)) {
            gfx::paint_texture(&p, &tex, r, Color32::WHITE);
        }
        self.svg = svg;
        if let Some(sign) = crate::badges::sign(class, sym) {
            // two characters (!!, ?!) are a little smaller, so that a margin is left inside the disc
            let n = sign.chars().count();
            let fs = (d * if n > 1 { 0.50 } else { 0.58 }).max(8.0);
            gfx::text_center(&p, r.center() + Vec2::new(0.0, d * 0.02), &sign, gfx::font(fs, 700), Color32::WHITE);
        }
    }

    /// For developers (RSBASE_BADGES=1): shows every marker on light and dark squares.
    pub(super) fn paint_badge_sheet(&mut self, ui: &mut egui::Ui, board: Rect) {
        let all = [("brilliant", "!!"), ("great", "!"), ("best", ""), ("excellent", ""), ("interesting", "!?"), ("inaccuracy", "?!"), ("mistake", "?"), ("blunder", "??"), ("only", "1"), ("mate", "#"), ("book", "")];
        let size = board.width();
        for (i, (c, s)) in all.iter().enumerate() {
            for row in [0u8, 1u8] {
                let sq = (i as u8 % 8) + 8 * (2 + row * 3 + (i as u8 / 8));
                let rr = Board::sq_rect(board, sq, self.flipped);
                let d = size * 0.052;
                let r = Rect::from_min_size(Pos2::new((rr.right() - d * 0.5).min(board.right() - d), (rr.top() - d * 0.46).max(board.top())), Vec2::splat(d));
                self.draw_marker(ui, r, c, s);
            }
        }
    }
}

#[cfg(all(test, unix))]
mod tests {
    use super::*;
    use crate::app::modes::Mode;

    /// Picking up a piece asked the engine for hints, which ended the Deep Analysis or the job over many games.
    #[test]
    fn a_piece_in_the_hand_leaves_the_engine_to_a_longer_job() {
        use std::os::unix::fs::PermissionsExt;
        let (mut a, dir, _one) = crate::app::tabs::tests::app();
        let exe = dir.join("rsengine");
        std::fs::write(&exe, "#!/bin/sh\nwhile read l; do case \"$l\" in uci) echo id name rsengine 1; echo option name MultiPV type spin default 1 min 1 max 9; echo uciok;; isready) echo readyok;; stop) echo bestmove e2e4;; quit) exit;; esac; done\n").unwrap();
        std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
        a.engine.start(&exe.to_string_lossy(), vec![], || {}).unwrap();
        let ctx = Context::default();
        for _ in 0..200 { a.engine.poll(); if a.engine.state == engine::State::Idle { break; } std::thread::sleep(std::time::Duration::from_millis(20)); }
        assert!(a.engine.state == engine::State::Idle && matches!(a.md.mode, Mode::Analysis) && a.s.assisted);
        a.deep_start(&ctx, 60_000, 3);
        assert!(a.engine.state == engine::State::Searching);
        a.assisted_hints(12);
        a.show_threat(&ctx);
        a.explain_current(&ctx);
        assert!(a.hint_job.is_none() && a.explain.is_none() && a.engine.state == engine::State::Searching, "the Deep Analysis goes on");
        a.deep = None;
        a.assisted_hints(12);
        assert!(a.hint_job.is_some() && a.engine.state == engine::State::Stopping);
        a.engine.quit();
        drop(a);
        let _ = std::fs::remove_dir_all(dir);
    }
}

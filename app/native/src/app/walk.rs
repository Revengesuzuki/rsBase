// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The engine's line in words (⋯ menu, or right-click on a move of the line): a sentence for each move and one about
//! the end. rsengine writes it ("walk", engine/src/explain/explain.cpp). The dialog lies beside the board, which shows
//! the position after the chosen move.

use egui::{Key, Modifiers, Pos2, Rect, Vec2};

use super::{RsApp, View};
use crate::board::AutoShape;
use crate::chess::game::{Game, NodeId};
use crate::chess::position::Position;
use crate::commentary::{ANSWER_MS, WALK_PREFIX};
use crate::gfx;
use crate::i18n::{stops, t};
use crate::wheel::DialogScroll as _;
use crate::widgets::Kit;

const LH: f32 = 21.0;
const SIZE: f32 = 14.0;

struct Row { uci: String, name: String, text: String, pos: Position, last: (u8, u8) }

pub(super) struct Walk { at: NodeId, root: Position, id: u64, rows: Vec<Row>, end: String, sel: usize, follow: bool }

/// Takes the answer apart: "uci U+001F text", separated by U+001E, then a tab and the text about the end
fn read(root: &Position, answer: &str) -> (Vec<Row>, String) {
    let (moves, end) = answer.split_once('\t').unwrap_or((answer, ""));
    let mut p = *root;
    let mut rows = vec![];
    for x in moves.split('\u{1e}') {
        let (u, text) = x.split_once('\u{1f}').unwrap_or((x, ""));
        let Some(m) = p.move_from_uci(u) else { break };
        let name = super::whynot::line_text(&p, &[u.to_string()]);
        p = p.apply(&m);
        rows.push(Row { uci: u.into(), name, text: stops(text.into()), pos: p, last: (m.from, m.to) });
    }
    (rows, stops(end.trim().into()))
}

/// Puts the line into the game as a variation, with the texts as comments where a move has none yet
fn insert(g: &mut Game, at: NodeId, rows: &[Row], end: &str) -> Option<NodeId> {
    let (mut n, mut first) = (at, None);
    for (i, r) in rows.iter().enumerate() {
        n = g.play_uci(&r.uci, n)?;
        first = first.or(Some(n));
        let mut s = r.text.clone();
        if i + 1 == rows.len() && !end.is_empty() { s = format!("{s} {end}").trim().to_string(); }
        if g.node(n).comment.is_empty() { g.node_mut(n).comment = s; }
    }
    first
}

impl RsApp {
    /// `line`: the moves up to the one that was clicked, to find the engine line they belong to. Empty: the first line.
    pub(super) fn walk_open(&mut self, line: &[String]) {
        if self.view != View::Analysis || self.explain.is_some() || self.dialog.is_some() || !self.why_possible() { return; }
        let Some(l) = self.live_lines().into_iter().find(|l| !l.pv.is_empty() && l.pv.starts_with(line)) else {
            self.show_toast(&t("There is no engine line here yet. Switch the engine on first."), false);
            return;
        };
        let root = *self.game.pos();
        let score = match (l.mate, l.cp) { (Some(m), _) => format!(" score mate {m}"), (_, Some(c)) => format!(" score cp {c}"), _ => String::new() };
        let prev = self.game.cur().uci.clone();
        let prev = if prev.is_empty() { prev } else { format!(" prev {prev}") };
        let id = self.engine.command(&format!("walk fen {}{score}{prev} line {}", root.to_fen(), l.pv.join(" ")), WALK_PREFIX, ANSWER_MS);
        self.walk = Some(Walk { at: self.game.current, root, id, rows: vec![], end: String::new(), sel: 0, follow: false });
        if id == 0 { self.walk_answer(0, None); }
    }

    /// Returns whether the answer belonged to the walk
    pub(super) fn walk_answer(&mut self, id: u64, text: Option<String>) -> bool {
        let Some(w) = self.walk.as_mut().filter(|w| w.id == id && w.rows.is_empty()) else { return false };
        (w.rows, w.end) = read(&w.root, text.as_deref().unwrap_or(""));
        if w.rows.is_empty() {
            self.walk = None;
            self.show_toast(&t("This engine cannot write commentary; it is an rsengine feature"), true);
        }
        true
    }

    /// Closes the dialog when another position is on the board
    pub(super) fn walk_tick(&mut self) {
        let here = self.view == View::Analysis && self.in_analysis();
        if self.walk.as_ref().is_some_and(|w| !here || w.at != self.game.current || w.root.to_fen() != self.game.pos().to_fen()) { self.walk = None; }
    }

    pub(super) fn walk_board(&self) -> Option<(Position, Option<(u8, u8)>, Vec<AutoShape>)> {
        let r = self.walk.as_ref().and_then(|w| w.rows.get(w.sel))?;
        Some((r.pos, Some(r.last), vec![]))
    }

    pub(super) fn walk_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let side = if self.why_side.is_positive() { self.why_side } else { full };
        let Some(w) = self.walk.as_ref().filter(|w| !w.rows.is_empty()) else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let bw = side.width() - 40.0 - 42.0;
        let format = |size: f32, weight: u16, color| egui::TextFormat { font_id: gfx::font(size, weight), color, line_height: Some(LH), ..Default::default() };
        // the text mostly begins with the move itself, which is then only made bold
        let lay = |r: &Row| {
            let rest = r.text.strip_prefix(r.name.as_str());
            let mut job = egui::text::LayoutJob::default();
            job.wrap.max_width = bw - 20.0;
            job.append(&r.name, 0.0, format(SIZE, 600, pal.text));
            let body = match rest { Some(x) => x.to_string(), None if r.text.is_empty() => String::new(), None => format!("  {}", r.text) };
            job.append(&body, 0.0, format(SIZE, 400, pal.text));
            p0.layout_job(job)
        };
        let rows: Vec<_> = w.rows.iter().map(lay).collect();
        let end = (!w.end.is_empty()).then(|| gfx::galley_lines(&p0, &w.end, gfx::font(SIZE, 400), pal.muted, bw - 20.0, LH));
        let row_h = |g: &egui::Galley| g.rows.len() as f32 * LH + 8.0;
        let list_h = rows.iter().map(|g| row_h(g)).sum::<f32>() + end.as_ref().map_or(0.0, |g| 12.0 + 22.0 + row_h(g));
        let shown = list_h.min((side.height() - 16.0 - 130.0).max(90.0));
        let (n, mut sel, follow) = (rows.len(), w.sel, w.follow);
        let buttons = [t("Close"), t("Add this line")];
        let (body, layer, clicked, close) = self.modal_frame(ui, side, "walk", &t("Explain the engine’s line"), side.width(), shown, &buttons);
        let mut svg = std::mem::take(&mut self.svg);
        let mut lui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
        lui.set_clip_rect(body);
        egui::ScrollArea::vertical().id_salt("walk-list").auto_shrink([false, false]).show_in_dialog(&mut lui, |ui| {
            let (_, whole) = ui.allocate_space(Vec2::new(bw, list_h));
            let p = ui.painter().clone();
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            let mut y = whole.top();
            for (i, g) in rows.into_iter().enumerate() {
                let r = Rect::from_min_size(Pos2::new(whole.left(), y), Vec2::new(bw, row_h(&g)));
                let resp = kit.hit(r, ("walk-row", i), true);
                if i == sel { gfx::box_rect(&p, r, 5.0, pal.panel2, pal.accent_line); } else if resp.hovered() { gfx::fill_rect(&p, r, 5.0, pal.panel2); }
                if i == sel && follow { kit.ui.scroll_to_rect(r, None); }
                gfx::paint_lines(&p, r.left() + 10.0, y + 4.0, LH, SIZE, g, pal.text);
                if resp.clicked() { sel = i; }
                y += r.height();
            }
            if let Some(g) = end {
                gfx::hline(&p, whole.left(), whole.right(), y + 6.0, pal.line_soft);
                gfx::text_in_line(&p, whole.left() + 10.0, y + 12.0, 22.0, &t("At the end of the line"), gfx::font(12.5, 600), pal.muted);
                gfx::paint_lines(&p, whole.left() + 10.0, y + 12.0 + 22.0, LH, SIZE, g, pal.muted);
            }
        });
        self.svg = svg;
        let key = |k| ui.ctx().input_mut(|i| i.consume_key(Modifiers::NONE, k));
        let to = if key(Key::ArrowRight) | key(Key::ArrowDown) { Some(sel + 1) } else if key(Key::ArrowLeft) | key(Key::ArrowUp) { Some(sel.saturating_sub(1)) }
            else if key(Key::Home) { Some(0) } else if key(Key::End) { Some(n) } else { None };
        let add = clicked == Some(1) || ui.ctx().input(|i| i.key_pressed(Key::Enter));
        if let Some(w) = &mut self.walk {
            w.follow = to.is_some();
            if to.is_some() || sel != w.sel { ui.ctx().request_repaint(); }
            w.sel = to.unwrap_or(sel).min(n - 1);
        }
        if add && self.can_edit() {
            let Some(w) = self.walk.take() else { return };
            self.snapshot();
            if let Some(first) = insert(&mut self.game, w.at, &w.rows, &w.end) { self.board.cancel_anim(); self.game.go_to(first); }
            self.changed(true);
        } else if close || clicked == Some(0) { self.walk = None; }
    }

    /// For the walk through the screens: an answer without an engine
    pub(super) fn tour_walk(&mut self) {
        self.game = crate::chess::pgn::parse_game("1. e4 e5 2. Nf3 Nc6 3. Bc4 Nf6 4. Ng5 *").unwrap_or_default();
        self.game.to_end();
        self.walk = Some(Walk { at: self.game.current, root: *self.game.pos(), id: 1, rows: vec![], end: String::new(), sel: 2, follow: false });
        self.walk_answer(1, Some(SAMPLE.into()));
    }
}

const SAMPLE: &str = "d7d5\u{1f}4...d5 attacks the bishop on c4 and piles up on the pawn on e4.\u{1e}e4d5\u{1f}5.exd5 takes the pawn on d5 and goes after the knight on c6.\u{1e}\
    c6a5\u{1f}5...Na5 puts pressure on the bishop on c4 and moves the knight out of danger.\u{1e}c4b5\u{1f}6.Bb5+ checks the king and moves the bishop out of danger.\u{1e}\
    c7c6\u{1f}\u{1e}d5c6\u{1f}After 7...bxc6, White is a pawn up.\u{1e}b7c6\u{1f}7...bxc6 recaptures the pawn on c6.\tWhite is up a pawn. Black has the easier development.";

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_answer_becomes_rows_and_then_a_variation() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.tour_walk();
        let w = a.walk.as_ref().unwrap();
        assert_eq!((w.rows.len(), w.rows[0].name.as_str(), w.rows[3].name.as_str(), w.rows[4].text.as_str()), (7, "4...d5", "6.Bb5+", ""));
        assert_eq!(w.end, "White is up a pawn. Black has the easier development.");
        assert_eq!(a.walk_board().unwrap().0.to_fen(), w.rows[2].pos.to_fen());
        let (at, mut g) = (w.at, a.game.clone());
        // a move that has a comment keeps it
        let own = g.play_uci("d7d5", at).unwrap();
        g.node_mut(own).comment = "Mine.".into();
        let first = insert(&mut g, at, &w.rows, &w.end).unwrap();
        assert_eq!((first, g.node(first).comment.as_str()), (own, "Mine."));
        let last = std::iter::successors(Some(first), |&n| g.node(n).children.first().copied()).last().unwrap();
        assert_eq!(g.node(last).comment, "7...bxc6 recaptures the pawn on c6. White is up a pawn. Black has the easier development.");
        // the dialog goes with its position, and an answer for another question is left alone
        assert!(!a.walk_answer(1, None));
        a.game.go_to(0);
        a.walk_tick();
        assert!(a.walk.is_none() && !a.walk_answer(1, Some(SAMPLE.into())));
    }

    #[test]
    fn a_broken_answer_opens_nothing() {
        let p = Position::start();
        for x in ["", "zz", "e2e5\u{1f}x", "\t\t", "\u{1e}\u{1f}"] { assert!(read(&p, x).0.is_empty(), "{x:?}"); }
        // the rows end where a move is not legal
        let (r, end) = read(&p, "e2e4\u{1f}a\u{1e}e2e4\u{1f}b");
        assert_eq!((r.len(), r[0].text.as_str(), end.as_str()), (1, "a", ""));
    }
}

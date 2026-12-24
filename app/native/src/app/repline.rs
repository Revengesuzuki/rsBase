// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Practising lines of the repertoire from start to end: the user plays the prepared moves and the opponent answers
//! with the moves of the line. Each position is also a card of the repertoire review and is graded there.
//! The notes on positions of the repertoire are edited here too.

use std::collections::HashSet;

use egui::{Rect, Vec2};

use super::repertoire::{pos_key, Repertoire};
use super::repforest::LineId;
use super::replist::card_key;
use super::RsApp;
use crate::chess::game::{Game, NodeId};
use crate::chess::position::Color as Side;
use crate::gfx;
use crate::i18n::{local_san, t, tn, tv};
use crate::trainlogic::{LineStep, Prompt, Puzzle, RepReview, REP_REVIEW_KEY};

/// Lines in one session
const SESSION: usize = 10;
const NOTE_LEN: usize = 4000;

/// The dialog for the note on a position
pub struct NoteDlg { key: String, title: String, text: String, focus: bool, before: String, leave: bool }

/// A line as an exercise, from the first move of the user to the last one. None if the user has no move in it.
fn line_puzzle(rep: &Repertoire, id: u32, c: Side, g: &Game, path: &[NodeId]) -> Option<Puzzle> {
    let before = |i: usize| &g.node(g.node(path[i]).parent.unwrap_or(g.root)).pos;
    let first = (0..path.len()).find(|&i| before(i).turn == c)?;
    let last = (first..path.len()).rev().find(|&i| before(i).turn == c)?;
    let steps: Vec<LineStep> = (first..=last).filter(|&i| before(i).turn == c).map(|i| {
        let fen = before(i).to_fen();
        let others = rep.moves_at(c, &fen).into_iter().map(|m| m.uci).filter(|u| *u != g.node(path[i]).uci).collect();
        LineStep { card: card_key(id, c, &fen), others, note: rep.note(&g.node(path[i]).pos.to_fen()).to_string() }
    }).collect();
    Some(Puzzle {
        id: "repline".into(), fen: before(first).to_fen(), line: path[first..=last].iter().map(|&n| g.node(n).uci.clone()).collect(),
        side: c.ch().to_string(), plies: steps.len() as u32, strict: true, steps, ..Default::default()
    })
}

/// Picks up to `n` lines that together ask as many of the wanted moves as possible. The order of `lines` decides
/// between equal ones.
fn pick_lines<K: std::hash::Hash + Eq>(lines: &[Vec<K>], mut wanted: HashSet<K>, n: usize) -> Vec<usize> {
    let mut left: Vec<usize> = (0..lines.len()).collect();
    let mut out = vec![];
    while out.len() < n && !left.is_empty() {
        let score = |i: usize| lines[i].iter().filter(|k| wanted.contains(*k)).count();
        let (mut at, mut best) = (0, score(left[0]));
        for (j, &i) in left.iter().enumerate().skip(1) { let s = score(i); if s > best { at = j; best = s; } }
        // when nothing is due any more, the session ends with the lines it has
        if best == 0 && !out.is_empty() { break; }
        let i = left.remove(at);
        for k in &lines[i] { wanted.remove(k); }
        out.push(i);
    }
    out
}

impl RsApp {
    /// Practises one line, or without `only` a session of lines: those with the most positions that are due or new
    pub(super) fn start_rep_lines(&mut self, ctx: &egui::Context, c: Side, only: Option<LineId>) {
        let id = self.rep_list().active;
        let view = self.rep_view(c);
        let games = &view.games;
        let mut at: Vec<usize> = match &only { Some(l) => view.lines.iter().position(|x| x.is(games, l)).into_iter().collect(), None => (0..view.lines.len()).collect() };
        for i in (1..at.len()).rev() { at.swap(i, super::modes::rand_below(i + 1)); }
        if only.is_none() {
            let review = RepReview::load(self.store.get(REP_REVIEW_KEY));
            let now = crate::trainlogic::now_ms();
            // a move of the user is known by its tree and node; a position with two prepared moves is wanted once for
            // each of them
            let moves: Vec<Vec<(usize, NodeId)>> = at.iter().map(|&i| view.through(&view.lines[i]).1.into_iter().filter(|&(t, n)| games[t].node(n).pos.turn != c).collect()).collect();
            let all: HashSet<(usize, NodeId)> = moves.iter().flatten().copied().collect();
            let due = |&(t, n): &(usize, NodeId)| { let g = &games[t]; review.cards.get(&card_key(id, c, &g.node(g.node(n).parent.unwrap_or(g.root)).pos.to_fen())).is_none_or(|x| x.due <= now) };
            let wanted = all.into_iter().filter(due).collect();
            // a line without a move of the user asks nothing
            let some: Vec<usize> = (0..at.len()).filter(|&i| !moves[i].is_empty()).collect();
            let picked = pick_lines(&some.iter().map(|&i| moves[i].clone()).collect::<Vec<_>>(), wanted, SESSION);
            at = picked.into_iter().map(|i| at[some[i]]).collect();
        }
        let rep = self.rep();
        let queue: Vec<Puzzle> = at.iter().filter_map(|&i| {
            let l = &view.lines[i];
            // after a transposition the line goes on with the moves prepared there
            let g = view.through(l).0;
            let mut z = line_puzzle(rep, id, c, &g, &g.mainline())?;
            let name = view.openings[i].map(|o| format!("{} · ", o.name)).unwrap_or_default();
            z.prompt = Some(Prompt {
                title: tv("{x} to move: play your prepared move", &[("x", &if c == Side::W { t("White") } else { t("Black") })]),
                sub: format!("{name}{}", tn("{n} move from start to end", "{n} moves from start to end", z.steps.len() as i64, &[])),
            });
            Some(z)
        }).collect();
        if queue.is_empty() { return; }
        self.start_drill(ctx, queue);
    }

    /// Grades a position of a line. A right answer counts only when the position is due or new, because playing the
    /// same line again right away shows nothing about how long it is remembered.
    pub(super) fn rep_line_grade(&mut self, card: &str, ok: bool) {
        let mut review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        let now = crate::trainlogic::now_ms();
        if ok && review.cards.get(card).is_some_and(|x| x.due > now) { return; }
        review.grade(card, ok, now);
        self.store.set(REP_REVIEW_KEY, &review.to_json());
    }

    /// Opens the dialog for the note on the position after a move of the repertoire tree
    pub(super) fn edit_rep_note(&mut self, tree: &Game, n: NodeId) {
        let fen = tree.node(n).pos.to_fen();
        let title = if tree.node(n).parent.is_none() { t("Note on the starting position") } else { tv("Note after {san}", &[("san", &local_san(&tree.node(n).san))]) };
        let text = self.rep().note(&fen).to_string();
        self.md.rep.note = Some(NoteDlg { key: pos_key(&fen), title, before: text.clone(), text, focus: true, leave: false });
    }

    pub(super) fn rep_note_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.md.rep.note.take() else { return };
        let pal = self.pal;
        // a text field with 5 rows of 13.5px at a line height of 1.45, with padding and border
        let h = 2.0 + 16.0 + 5.0 * 13.5 * 1.45;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-note", &d.title, 520.0, h, &[if d.leave { t("Close without saving") } else { t("Cancel") }, t("Save")]);
        let r = Rect::from_min_size(body.min, Vec2::new(body.width(), h));
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::box_rect(&p, r, 6.0, pal.well, pal.line);
        let mut save = clicked == Some(1);
        {
            let resp = super::edit::text_area(ui, layer, r, "rep-note-text", &mut d.text, &pal);
            if resp.changed() { d.leave = false; }
            if d.focus { resp.request_focus(); d.focus = false; }
            if resp.has_focus() && super::edit::ctrl_enter(ui.ctx()) { save = true; }
        }
        if save {
            self.rep().set_note(&d.key, &d.text);
            self.rep_save_notes();
            self.cm.schedule();
            return;
        }
        let changed = d.text != d.before;
        let close = self.close_with_text(egui::Id::new("rep-note-text"), &mut d.leave, changed, close);
        if !close && clicked != Some(0) { self.md.rep.note = Some(d); }
    }
}

/// A text as a note: without the characters that end a comment in PGN
pub fn clean_note(s: &str) -> String { s.chars().filter(|c| !"{}".contains(*c)).take(NOTE_LEN).collect::<String>().trim().to_string() }

#[cfg(test)]
mod tests {
    use super::*;
    fn lines_of(g: &Game) -> Vec<Vec<NodeId>> { crate::app::repforest::lines_of(std::slice::from_ref(g)).into_iter().map(|l| l.path).collect() }

    fn rep(lines: &[&str], c: Side) -> Repertoire {
        let mut r = Repertoire::default();
        for l in lines {
            let mut g = Game::default();
            let mut at = g.root;
            for u in l.split(' ') { at = g.play_uci(u, at).unwrap(); }
            r.add_game(c, &g);
        }
        r
    }

    #[test]
    fn a_line_as_an_exercise() {
        let r = rep(&["e2e4 e7e5 g1f3 b8c6", "e2e4 e7e5 f2f4"], Side::W);
        let g = r.tree(Side::W);
        let lines = lines_of(&g);
        let z = line_puzzle(&r, 2, Side::W, &g, &lines[0]).unwrap();
        // the opponent's last move has no answer and is left out
        assert_eq!((z.line.join(" ").as_str(), z.user_plies(), z.steps.len()), ("e2e4 e7e5 g1f3", 2, 2));
        assert_eq!(z.steps[1].others, ["f2f4"]);
        assert!(z.steps[0].card.starts_with("2:w|") && z.steps[0].others.is_empty());
        // for Black the exercise starts after White's first move
        let r = rep(&["e2e4 c7c5 g1f3 d7d6"], Side::B);
        let g = r.tree(Side::B);
        let z = line_puzzle(&r, 0, Side::B, &g, &lines_of(&g)[0]).unwrap();
        assert_eq!((z.line.join(" ").as_str(), z.user_plies()), ("c7c5 g1f3 d7d6", 2));
        assert!(z.fen.contains(" b "));
        let r = rep(&["e2e4"], Side::B);
        let g = r.tree(Side::B);
        assert!(line_puzzle(&r, 0, Side::B, &g, &lines_of(&g)[0]).is_none());
    }

    #[test]
    fn a_line_goes_on_through_a_transposition() {
        let games = ["1. d4 Nf6 2. c4 e6 3. Nc3 Bb4 4. e3 *", "1. c4 e6 2. d4 Nf6 *"].map(|x| crate::chess::pgn::parse_game(x).unwrap());
        let mut r = Repertoire::default();
        for g in &games { r.add_game(Side::W, g); }
        let v = super::super::repforest::RepView::new(&r, Side::W);
        assert_eq!(v.lines.iter().map(|l| v.next_of(l).map(|x| super::super::repforest::goes_on_text(&v.games, x))).collect::<Vec<_>>(), [None, Some("goes on as after 1.d4 Nf6 2.c4 e6".to_string())]);
        let (g, places) = v.through(&v.lines[1]);
        let z = line_puzzle(&r, 0, Side::W, &g, &g.mainline()).unwrap();
        assert_eq!((z.line.join(" ").as_str(), z.steps.len(), places.len()), ("c2c4 e7e6 d2d4 g8f6 b1c3 f8b4 e2e3", 4, 7));
        assert_eq!(v.through(&v.lines[0]).0.mainline().len(), 7);
        // a line that comes back to a position it had before ends there
        let r = rep(&["g1f3 g8f6 f3g1 f6g8"], Side::W);
        let v = super::super::repforest::RepView::new(&r, Side::W);
        assert_eq!(v.through(&v.lines[0]).0.mainline().len(), 4);
        assert_eq!(v.next_of(&v.lines[0]).map(|x| super::super::repforest::goes_on_text(&v.games, x)).as_deref(), Some("goes on as from the starting position"));
    }

    #[test]
    fn a_session_asks_every_due_position() {
        let l = |s: &str| s.split(' ').map(String::from).collect::<Vec<_>>();
        let lines = [l("a b"), l("a c d"), l("a c e"), l("a f")];
        let all = |s: &str| l(s).into_iter().collect::<HashSet<_>>();
        assert_eq!(pick_lines(&lines, all("a b c d e f"), 10), [1, 0, 2, 3]);
        assert_eq!(pick_lines(&lines, all("e"), 10), [2]);
        assert_eq!(pick_lines(&lines, all("a b c d e f"), 2), [1, 0]);
        // nothing is due: one line all the same
        assert_eq!(pick_lines(&lines, HashSet::new(), 10), [0]);
    }

    #[test]
    fn notes_go_through_json_and_pgn() {
        let mut r = rep(&["e2e4 e7e5 g1f3"], Side::W);
        assert!(!r.to_json().contains("\"n\""));
        let g = r.tree(Side::W);
        let end = g.node(lines_of(&g)[0][2]).pos.to_fen();
        r.set_note(&pos_key(&end), " Attacks {e5}. ");
        r.set_note(&pos_key(&g.node(g.root).pos.to_fen()), "Best by test");
        assert_eq!(r.note(&end), "Attacks e5.");
        assert_eq!(Repertoire::load(Some(&r.to_json())), r);
        let text = crate::chess::pgn::write_pgn(&r.games(Side::W)[0], true, true);
        let mut back = Repertoire::default();
        for g in &crate::chess::pgn::parse_pgn(&text).0 { back.add_game(Side::W, g); }
        assert_eq!(back.n, r.n);
        r.set_note(&pos_key(&end), "");
        assert_eq!(r.n.len(), 1);
    }
}

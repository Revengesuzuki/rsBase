// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The opening repertoire. For White and for Black it stores the moves the user has prepared, and the replies for
//! which they were prepared. The key is the position, so transpositions are recognised. The Repertoire view shows the
//! lines by opening with a board, imports lines from a PGN file, and exports and prints them. On the analysis board
//! lines can be added (⋯ → Repertoire…), they are practised in Training, and the comment box points out where a game
//! leaves the repertoire.

use std::collections::{BTreeMap, HashSet};
use std::rc::Rc;

use egui::{Pos2, Rect, Vec2};
use serde::{Deserialize, Serialize};

use super::form::{self, BtnKind};
use super::repforest::{layout, line_game, goes_on_text, move_text, num_text, own_moves, path_texts, Line, LineId, RepRows, RepView, RowKind, Tok, Widths, GROUP_H, NOTE_H, TOK_H};
use super::replist::{card_key, data_key, file_part, NameAsk, RepList};
use super::{RsApp, View};
use crate::board::{Board, BoardView};
use crate::chess::game::{Game, NodeId, NULL_UCI};
use crate::chess::pgn;
use crate::chess::position::{Color as Side, START_FEN};
use crate::gfx;
use crate::i18n::{local_san, t, tn, tv};
use crate::theme;
use crate::trainlogic::{Prompt, Puzzle, RepReview, REP_REVIEW_KEY};
use crate::widgets::Kit;

/// The greatest number of positions of one side. A larger file is read up to here, and the user is told what is missing.
pub const MAX_POSITIONS: usize = 100_000;

pub fn pos_key(fen: &str) -> String { fen.split(' ').take(4).collect::<Vec<_>>().join(" ") }

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct RMove { pub uci: String, pub san: String }
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct REntry { pub fen: String, pub moves: Vec<RMove> }

#[derive(Clone, Debug, Default, Serialize, Deserialize, PartialEq)]
pub struct Repertoire {
    pub w: BTreeMap<String, REntry>, pub b: BTreeMap<String, REntry>,
    /// notes on positions, by the key of the position
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub n: BTreeMap<String, String>,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Kind { Prepared, Deviation, Covered, New }

impl Repertoire {
    pub fn load(s: Option<&str>) -> Repertoire {
        let mut r: Repertoire = s.and_then(|x| serde_json::from_str(x).ok()).unwrap_or_default();
        // versions before 2.5.0 took null moves from imported games
        for book in [&mut r.w, &mut r.b] { for e in book.values_mut() { e.moves.retain(|m| m.uci != NULL_UCI); } book.retain(|_, e| !e.moves.is_empty()); }
        r
    }
    pub fn to_json(&self) -> String { serde_json::to_string(self).unwrap_or_else(|_| "{\"w\":{},\"b\":{}}".into()) }
    fn book(&self, c: Side) -> &BTreeMap<String, REntry> { if c == Side::W { &self.w } else { &self.b } }
    fn book_mut(&mut self, c: Side) -> &mut BTreeMap<String, REntry> { if c == Side::W { &mut self.w } else { &mut self.b } }
    pub fn size(&self, c: Side) -> usize { self.book(c).len() }
    /// Stores every move of a line and returns how many were new. steps: (FEN before the move, UCI, SAN)
    #[cfg(test)]
    pub fn add_line(&mut self, c: Side, steps: &[(String, String, String)]) -> usize { self.add_line_up_to(c, steps, MAX_POSITIONS, &mut HashSet::new()) }
    /// The same for a side that holds at most `max` positions. The moves that found no place go into `left`.
    pub fn add_line_up_to(&mut self, c: Side, steps: &[(String, String, String)], max: usize, left: &mut HashSet<u64>) -> usize {
        use std::hash::{Hash, Hasher};
        let book = self.book_mut(c);
        let mut added = 0;
        for (fen, uci, san) in steps {
            if fen.is_empty() || uci.is_empty() { continue; }
            let k = pos_key(fen);
            if book.len() >= max && !book.contains_key(&k) {
                let mut h = std::collections::hash_map::DefaultHasher::new();
                (&k, uci).hash(&mut h);
                left.insert(h.finish());
                continue;
            }
            let e = book.entry(k).or_insert_with(|| REntry { fen: fen.clone(), moves: vec![] });
            if !e.moves.iter().any(|m| m.uci == *uci) { e.moves.push(RMove { uci: uci.clone(), san: if san.is_empty() { uci.clone() } else { san.clone() } }); added += 1; }
        }
        added
    }
    pub fn moves_at(&self, c: Side, fen: &str) -> Vec<RMove> { self.book(c).get(&pos_key(fen)).map(|e| e.moves.clone()).unwrap_or_default() }
    pub fn classify(&self, c: Side, fen: &str, uci: &str) -> Option<Kind> {
        let moves = self.moves_at(c, fen);
        if moves.is_empty() { return None; }
        let mine = fen.split(' ').nth(1) == Some(&c.ch().to_string()[..]);
        let known = moves.iter().any(|m| m.uci == uci);
        Some(match (mine, known) { (true, true) => Kind::Prepared, (true, false) => Kind::Deviation, (false, true) => Kind::Covered, (false, false) => Kind::New })
    }
    pub fn remove_move(&mut self, c: Side, fen: &str, uci: &str) -> bool {
        let k = pos_key(fen);
        let book = self.book_mut(c);
        let Some(e) = book.get_mut(&k) else { return false };
        e.moves.retain(|m| m.uci != uci);
        if e.moves.is_empty() { book.remove(&k); }
        true
    }
    /// Empties one side. The notes belong to both, so they go with the last one.
    pub fn clear(&mut self, c: Side) { self.book_mut(c).clear(); if self.w.is_empty() && self.b.is_empty() { self.n.clear(); } }
    /// The note on a position, or an empty text
    pub fn note(&self, fen: &str) -> &str { self.n.get(&pos_key(fen)).map_or("", |s| s.as_str()) }
    /// Sets the note on a position; an empty text removes it
    pub fn set_note(&mut self, key: &str, text: &str) {
        let s = super::repline::clean_note(text);
        if s.is_empty() { self.n.remove(key); } else { self.n.insert(key.to_string(), s); }
    }
    /// Positions where the user is to move, which the practice asks about
    pub fn drill_positions(&self, c: Side) -> Vec<REntry> { self.book(c).values().filter(|e| e.fen.split(' ').nth(1) == Some(&c.ch().to_string()[..]) && !e.moves.is_empty()).cloned().collect() }

    pub fn drill_count(&self, c: Side) -> usize { self.book(c).values().filter(|e| e.fen.split(' ').nth(1) == Some(&c.ch().to_string()[..]) && !e.moves.is_empty()).count() }

    /// Adds every variation of a game and returns how many moves were new. Its comments become notes where a position
    /// has none yet.
    #[cfg(test)]
    pub fn add_game(&mut self, c: Side, g: &Game) -> usize { self.add_game_up_to(c, g, MAX_POSITIONS, &mut HashSet::new()) }
    /// The same for a side that holds at most `max` positions. The moves that found no place go into `left`.
    pub fn add_game_up_to(&mut self, c: Side, g: &Game, max: usize, left: &mut HashSet<u64>) -> usize {
        if g.node(g.root).children.is_empty() { return 0; }
        let mut added = 0;
        // the main line first, so that its moves stay in front of the variations
        let mut todo = vec![g.root];
        while let Some(n) = todo.pop() {
            let nd = g.node(n);
            if let Some(p) = nd.parent {
                // a null move ("--", an annotator's threat) cannot be prepared or practised, so the line ends before it
                if nd.uci == NULL_UCI { continue; }
                added += self.add_line_up_to(c, &[(g.node(p).pos.to_fen(), nd.uci.clone(), nd.san.clone())], max, left);
            }
            if !nd.comment.is_empty() {
                let k = pos_key(&nd.pos.to_fen());
                if !self.n.contains_key(&k) { self.set_note(&k, &nd.comment); }
            }
            todo.extend(nd.children.iter().rev());
        }
        added
    }

    /// Adds the prepared moves from the root of a tree on. After a transposition the moves are not repeated.
    fn grow(&self, c: Side, g: &mut Game, seen: &mut HashSet<String>) {
        let mut todo: Vec<(NodeId, &RMove)> = vec![];
        let mut at = Some(g.root);
        loop {
            if let Some(n) = at {
                let k = pos_key(&g.node(n).pos.to_fen());
                if let Some(e) = self.book(c).get(&k) { if seen.insert(k) { todo.extend(e.moves.iter().rev().map(|m| (n, m))); } }
            }
            let Some((n, m)) = todo.pop() else { return };
            at = g.node(n).pos.move_from_uci(&m.uci).map(|mv| g.play_as(&mv, n, Some(&m.san).filter(|s| **s != m.uci).map(|s| s.as_str())));
        }
    }

    /// The repertoire of one side as trees: first the one from the start position, which can be empty, then one for each
    /// position that no line from there reaches (lines from a set-up position, or behind a removed move)
    pub fn forest(&self, c: Side) -> Vec<Game> {
        let mut seen = HashSet::new();
        let mut g = Game::default();
        self.grow(c, &mut g, &mut seen);
        let mut out = vec![g];
        // the early positions first, because later ones often follow from them
        let mut rest: Vec<(u32, bool, &String, &REntry)> = self.book(c).iter().filter(|(k, _)| !seen.contains(*k)).map(|(k, e)| {
            let mut f = e.fen.split(' ');
            let black = f.nth(1) == Some("b");
            (f.nth(3).and_then(|n| n.parse().ok()).unwrap_or(1), black, k, e)
        }).collect();
        rest.sort_by_key(|x| (x.0, x.1));
        for (_, _, k, e) in rest {
            if seen.contains(k) { continue; }
            let Ok(mut g) = Game::new(&e.fen, false) else { continue };
            self.grow(c, &mut g, &mut seen);
            if !g.node(g.root).children.is_empty() { out.push(g); }
        }
        for g in &mut out { g.go_to(g.root); }
        out
    }

    /// The tree from the start position alone
    #[cfg(test)]
    pub fn tree(&self, c: Side) -> Game { self.forest(c).swap_remove(0) }

    /// Writes the notes into a tree as comments
    pub fn put_notes(&self, g: &mut Game) { for nd in &mut g.nodes { nd.comment = self.note(&nd.pos.to_fen()).to_string(); } }

    /// Everything one side has, with its notes, for a PGN file and for the print
    pub fn games(&self, c: Side) -> Vec<Game> {
        let mut out: Vec<Game> = self.forest(c).into_iter().filter(|g| !g.node(g.root).children.is_empty()).collect();
        for g in &mut out { self.put_notes(g); }
        out
    }
}

/// The Repertoire view's state
#[derive(Default)]
pub struct RepUi {
    /// the moves of the active repertoire, and the names of all of them (replist.rs)
    data: Option<Repertoire>,
    pub(super) list: Option<RepList>,
    pub(super) name_ask: Option<NameAsk>,
    pub(super) confirm_delete: bool,
    pub(super) note: Option<super::repline::NoteDlg>,
    pub color_black: bool,
    /// the selected line (its moves), and the selected move in it
    sel_line: Option<LineId>,
    sel: Option<usize>,
    /// the line under the mouse, by its place in the view
    hover_line: Option<usize>,
    /// what the screen shows of White and Black. Built once after each change of the repertoire
    views: [Option<Rc<RepView>>; 2],
    rows: Option<Rc<RepRows>>,
    widths: Widths,
    import: Option<Import>,
    q: String,
    scroll: f32,
    board: Board,
    confirm_clear: bool,
    /// the moves before the last line or move was removed or a side was cleared, for Ctrl+Z on the Repertoire screen. Any other
    /// change of the repertoire ends it.
    undo: Option<(u32, Repertoire)>,
    pub print_ask: bool,
    /// "Add a line": lines played on the analysis board go into this repertoire while the bar in the side panel is
    /// shown
    adding: Option<Side>,
}

/// A PGN file that is being read into a copy of the repertoire, for the repertoire `id` as it was
struct Import { id: u32, before: Repertoire, rx: std::sync::mpsc::Receiver<Result<ImportDone, String>> }
struct ImportDone { rep: Repertoire, games: usize, added: usize, left: usize }

fn import_pgn(mut rep: Repertoire, c: Side, text: &str, max: usize) -> ImportDone {
    let (games, _) = pgn::parse_pgn(text);
    let mut left = HashSet::new();
    let added = games.iter().map(|g| rep.add_game_up_to(c, g, max, &mut left)).sum();
    ImportDone { rep, games: games.len(), added, left: left.len() }
}

/// What the user is told when a side is full
pub(super) fn left_out_text(left: usize) -> String {
    tn("{n} move was left out, because one side of a repertoire holds at most {max} positions.", "{n} moves were left out, because one side of a repertoire holds at most {max} positions.", left as i64, &[("max", &crate::i18n::format_int(MAX_POSITIONS as i64))])
}

impl RepUi {
    pub fn any_dialog(&self) -> bool { self.confirm_clear || self.print_ask || self.confirm_delete || self.name_ask.is_some() || self.note.is_some() }
    /// for the walk through the screens (tour.rs)
    pub(super) fn ask_clear(&mut self) { self.confirm_clear = true; }
    pub(super) fn close_dialogs(&mut self) { self.confirm_clear = false; self.print_ask = false; self.confirm_delete = false; self.name_ask = None; self.note = None; }
    /// Forgets what belongs to the repertoire on the screen, because another one is shown from now on
    pub(super) fn forget(&mut self) { self.data = None; self.sel_line = None; self.sel = None; self.q.clear(); self.scroll = 0.0; self.changed(); }
    /// The moves are other ones, so the screen is built again
    fn changed(&mut self) { self.views = [None, None]; self.rows = None; self.hover_line = None; }
}

impl RsApp {
    pub(super) fn rep(&mut self) -> &mut Repertoire {
        if self.md.rep.data.is_none() { let k = data_key(self.rep_list().active); self.md.rep.data = Some(Repertoire::load(self.store.get(&k))); }
        self.md.rep.data.as_mut().unwrap()
    }
    pub(super) fn rep_save(&mut self) { let k = data_key(self.rep_list().active); let j = self.rep().to_json(); self.store.set(&k, &j); self.md.rep.undo = None; self.md.rep.changed(); }
    /// The same, and Ctrl+Z on the Repertoire screen brings back what was there before
    pub(super) fn rep_save_undo(&mut self, before: (u32, Repertoire)) { self.rep_save(); self.md.rep.undo = Some(before); }
    /// The same after a change of one side, so that the other one is not built again
    fn rep_save_side(&mut self, c: Side) {
        let i = (c == Side::W) as usize;
        let other = self.md.rep.views[i].take();
        self.rep_save();
        self.md.rep.views[i] = other;
    }
    /// The same after a change of the notes. The rows of the list depend only on the moves
    pub(super) fn rep_save_notes(&mut self) {
        let views = std::mem::take(&mut self.md.rep.views);
        self.rep_save();
        self.md.rep.views = views;
    }
    pub(super) fn rep_view(&mut self, c: Side) -> Rc<RepView> {
        let i = (c == Side::B) as usize;
        if self.md.rep.views[i].is_none() { let v = RepView::new(self.rep(), c); self.md.rep.views[i] = Some(Rc::new(v)); }
        self.md.rep.views[i].clone().unwrap()
    }
    pub(super) fn rep_reload(&mut self) { self.md.rep.undo = None; self.md.rep.list = None; self.md.rep.forget(); }

    /// Opens the menu Repertoire… of the analysis board.
    pub(super) fn open_rep_menu(&mut self, at: Pos2) {
        let n = self.game.current;
        let has_line = self.game.node(n).parent.is_some();
        let (dw, db) = (self.rep().drill_positions(Side::W).len(), self.rep().drill_positions(Side::B).len());
        let (cw, cb) = (self.rep().size(Side::W), self.rep().size(Side::B));
        let (rw, rb) = (self.rep_review_counts(Side::W), self.rep_review_counts(Side::B));
        // only a move that stands there; another move in a prepared position has nothing to remove
        let can_remove = self.game.node(n).parent.is_some_and(|p| {
            let (fen, u) = (self.game.node(p).pos.to_fen(), self.game.node(n).uci.clone());
            [Side::W, Side::B].into_iter().any(|c| self.rep().moves_at(c, &fen).iter().any(|m| m.uci == u))
        });
        let item = |label: String, key: &'static str, on: bool| Some((label, String::new(), if on { key } else { "" }));
        let mut items = match self.rep_name_if_several() { Some(n) => vec![item(tv("Repertoire: {name}…", &[("name", &n)]), "gm-rep-list", true), None], None => vec![] };
        items.extend([
            item(t("Add this line to my White repertoire"), "gm-rep-addw", has_line),
            item(t("Add this line to my Black repertoire"), "gm-rep-addb", has_line),
            item(tv("Review my White repertoire ({count})", &[("count", &tn("{n} position", "{n} positions", rw.0 as i64, &[]))]), "gm-rep-drillw", cw > 0 && dw > 0),
            item(tv("Review my Black repertoire ({count})", &[("count", &tn("{n} position", "{n} positions", rb.0 as i64, &[]))]), "gm-rep-drillb", cb > 0 && db > 0),
            item(tv("Hard positions, White ({count})", &[("count", &rw.1.to_string())]), "gm-rep-hardw", rw.1 > 0),
            item(tv("Hard positions, Black ({count})", &[("count", &rb.1.to_string())]), "gm-rep-hardb", rb.1 > 0),
            item(t("Remove this move from the repertoire"), "gm-rep-remove", can_remove),
        ]);
        self.menu = Some(super::deep::Menu { at, items });
    }

    /// The menu of the button Review: the positions one by one, or whole lines
    pub(super) fn open_rep_review(&mut self, at: Pos2, c: Side) {
        let (due, hard) = self.rep_review_counts(c);
        let w = c == Side::W;
        let item = |label: String, key: &'static str, on: bool| Some((label, String::new(), if on { key } else { "" }));
        self.menu = Some(super::deep::Menu { at, items: vec![
            item(tv("Positions to review ({count})", &[("count", &due.to_string())]), if w { "gm-rep-drillw" } else { "gm-rep-drillb" }, true),
            item(tv("Hard positions ({count})", &[("count", &hard.to_string())]), if w { "gm-rep-hardw" } else { "gm-rep-hardb" }, hard > 0),
            item(t("Lines from start to end"), if w { "gm-rep-linesw" } else { "gm-rep-linesb" }, true),
        ] });
    }

    pub(super) fn add_to_repertoire(&mut self, c: Side) {
        // like an imported line, it ends before a null move
        let steps: Vec<(String, String, String)> = self.game.path(self.game.current).iter().take_while(|&&n| self.game.node(n).uci != NULL_UCI).map(|&n| (self.game.node(self.game.node(n).parent.unwrap()).pos.to_fen(), self.game.node(n).uci.clone(), self.game.node(n).san.clone())).collect();
        let mut left = HashSet::new();
        let n = self.rep().add_line_up_to(c, &steps, MAX_POSITIONS, &mut left);
        if n > 0 { self.rep_save_side(c); }
        if !left.is_empty() { self.show_toast(&left_out_text(left.len()), true); self.cm.cache.clear(); self.cm.schedule(); return; }
        self.show_toast(&if n > 0 { tv("{count} added to your {x} repertoire", &[("count", &tn("{n} move", "{n} moves", n as i64, &[])), ("x", &if c == Side::W { t("White") } else { t("Black") })]) } else { t("This line is already in the repertoire") }, false);
        self.cm.cache.clear();
        self.cm.schedule();
    }

    pub(super) fn rep_remove_current(&mut self) {
        let n = self.game.current;
        let Some(p) = self.game.node(n).parent else { return };
        let fen = self.game.node(p).pos.to_fen();
        let u = self.game.node(n).uci.clone();
        let before = (self.rep_list().active, self.rep().clone());
        for c in [Side::W, Side::B] { self.rep().remove_move(c, &fen, &u); }
        self.rep_save();
        self.md.rep.undo = Some(before);
        self.cm.cache.clear();
        self.show_toast(&t("Move removed. Ctrl+Z on the Repertoire screen brings it back."), false);
        self.cm.schedule();
    }

    /// Notes for the comment box: (text, is it a warning)
    pub(super) fn repertoire_notes(&mut self, n: NodeId) -> Vec<(String, bool)> {
        let Some(p) = self.game.node(n).parent else { return vec![] };
        let fen = self.game.node(p).pos.to_fen();
        let uci = self.game.node(n).uci.clone();
        let san = local_san(&self.game.node(n).san);
        let mut out = vec![];
        for c in [Side::W, Side::B] {
            let Some(k) = self.rep().classify(c, &fen, &uci) else { continue };
            let name = if c == Side::W { t("White") } else { t("Black") };
            let moves = self.rep().moves_at(c, &fen).iter().map(|m| local_san(&m.san)).collect::<Vec<_>>().join(", ");
            match k {
                Kind::Prepared => out.push((tv("Repertoire ({name}): your prepared move.", &[("name", &name)]), false)),
                Kind::Deviation => out.push((tv("Repertoire ({name}): you prepared {moves} here.", &[("name", &name), ("moves", &moves)]), true)),
                Kind::New => out.push((tv("Repertoire ({name}): {san} is new; you prepared only for {moves}.", &[("name", &name), ("san", &san), ("moves", &moves)]), true)),
                Kind::Covered => {}
            }
        }
        let after = self.game.node(n).pos.to_fen();
        let note = self.rep().note(&after).to_string();
        if !note.is_empty() { out.push((note, false)); }
        out
    }

    /// Repertoire review: the positions where the user is to move are cards with spaced repetition (1, 3, 7, 16, 35,
    /// 80 days). A session takes the due cards first, then up to ten positions that were never asked. Every prepared
    /// move is accepted. The moves that lead to the position are shown with it. `hard`: only the positions that were
    /// answered wrong most often.
    pub(super) fn start_repertoire_drill(&mut self, ctx: &egui::Context, c: Side) { self.start_rep_review(ctx, c, false); }

    pub(super) fn start_rep_review(&mut self, ctx: &egui::Context, c: Side, hard: bool) {
        let items = self.rep().drill_positions(c);
        if items.is_empty() { return; }
        let id = self.rep_list().active;
        let review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        let by_key: BTreeMap<String, REntry> = items.into_iter().map(|e| (card_key(id, c, &e.fen), e)).collect();
        let keys: Vec<String> = by_key.keys().cloned().collect();
        let now = crate::trainlogic::now_ms();
        let mut chosen = if hard { review.hard(&keys) } else { review.session(&keys, now) };
        if chosen.is_empty() {
            let msg = if hard { t("No position is on the hard list yet") } else {
                match review.next_due(&keys) {
                    Some(d) => tv("Nothing to review now. The next position is due on {date}.", &[("date", &crate::trainlogic::date_of_days((d / 86_400_000.0).floor() as i64))]),
                    None => t("Nothing to review now"),
                }
            };
            self.show_toast(&msg, false);
            return;
        }
        // due cards keep their order, and new ones come in random order
        let first_new = chosen.iter().position(|k| !review.cards.contains_key(k)).unwrap_or(chosen.len());
        for i in (first_new + 1..chosen.len()).rev() { let j = first_new + super::modes::rand_below(i + 1 - first_new); chosen.swap(i, j); }
        self.rep_drill(ctx, c, &chosen.iter().filter_map(|k| Some((format!("rep|{k}"), k.clone(), by_key.get(k)?.clone()))).collect::<Vec<_>>());
    }

    /// Practises the given positions (their keys), whether they are due or not. A right answer moves a card on only
    /// when it is due or new, as in the practice of whole lines.
    pub(super) fn start_rep_positions(&mut self, ctx: &egui::Context, c: Side, keys: &[String]) {
        let id = self.rep_list().active;
        let items = self.rep().drill_positions(c);
        let queue: Vec<(String, String, REntry)> = keys.iter().filter_map(|k| {
            let e = items.iter().find(|e| pos_key(&e.fen) == *k)?;
            let card = card_key(id, c, &e.fen);
            Some((format!("repmine|{card}"), card, e.clone()))
        }).collect();
        if !queue.is_empty() { self.rep_drill(ctx, c, &queue); }
    }

    /// Starts a practice of positions: (id of the puzzle, key of the card, position)
    fn rep_drill(&mut self, ctx: &egui::Context, c: Side, items: &[(String, String, REntry)]) {
        let review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        let paths = path_texts(&self.rep_view(c).games);
        let x = if c == Side::W { t("White") } else { t("Black") };
        let queue: Vec<Puzzle> = items.iter().map(|(pid, k, e)| {
            let card = review.cards.get(k);
            let what = match card { None => t("New position"), Some(c) if c.wrong >= crate::trainlogic::REP_HARD => tn("Missed {n} time before", "Missed {n} times before", c.wrong as i64, &[]), Some(_) => t("Review") };
            let path = paths.get(&pos_key(&e.fen)).cloned().unwrap_or_default();
            let sub = if path.is_empty() { what } else { format!("{what} · {path}") };
            Puzzle {
                id: pid.clone(), fen: e.fen.clone(), line: vec![e.moves[0].uci.clone()], accept: e.moves.iter().map(|m| m.uci.clone()).collect(), side: c.ch().to_string(),
                prompt: Some(Prompt { title: tv("{x} to move: play your prepared move", &[("x", &x)]), sub }),
                ..Default::default()
            }
        }).collect();
        self.start_drill(ctx, queue);
    }

    /// Grades a card after the first answer. Called by Training.
    pub(super) fn rep_review_grade(&mut self, puzzle_id: &str, ok: bool) {
        if let Some(key) = puzzle_id.strip_prefix("repmine|") { self.rep_line_grade(key, ok); return; }
        let Some(key) = puzzle_id.strip_prefix("rep|") else { return };
        let mut review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        review.grade(key, ok, crate::trainlogic::now_ms());
        self.store.set(REP_REVIEW_KEY, &review.to_json());
    }

    /// For the menu: (due now, on the hard list) for one side
    fn rep_review_counts(&mut self, c: Side) -> (usize, usize) {
        let id = self.rep_list().active;
        let keys: Vec<String> = self.rep().drill_positions(c).iter().map(|e| card_key(id, c, &e.fen)).collect();
        let review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        let now = crate::trainlogic::now_ms();
        (review.session(&keys, now).len(), review.hard(&keys).len())
    }

    // ------------------------------------------------------------------ the Repertoire view

    pub(super) fn repertoire_view(&mut self, ui: &mut egui::Ui, body: Rect) {
        let pal = self.pal;
        let ctx = ui.ctx().clone();
        let color = if self.md.rep.color_black { Side::B } else { Side::W };
        let view = self.rep_view(color);
        let (games, lines) = (&view.games, &view.lines);
        let (drill, positions) = (view.drill, view.positions);
        let counts = [self.rep_view(Side::W).lines.len(), self.rep_view(Side::B).lines.len()];
        let page = Rect::from_min_max(Pos2::new(body.left() + ((body.width() - 1240.0) / 2.0).max(0.0) + 24.0, body.top() + 18.0), Pos2::new(body.right() - ((body.width() - 1240.0) / 2.0).max(0.0) - 24.0, body.bottom()));
        let p = ui.painter().clone();
        let mut svg = std::mem::take(&mut self.svg);
        let mut act: Option<&str> = None;
        let mut head_h = 36.0;
        let picked = self.rep_list().active_label();
        let mut list_at = None;
        let mut review_at = None;
        if std::mem::take(&mut self.db.shot_repscan) && positions > 0 { act = Some("scan"); }
        match std::mem::take(&mut self.db.shot_build) { 0 => {} 1 => self.open_build(color), _ => self.shot_built(&ctx, color) }
        {
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            gfx::text_in_line(&p, page.left(), page.top(), head_h, &t("Repertoire"), gfx::font(20.0, 700), pal.text);
            let mut x = page.left() + gfx::text_width(&p, &t("Repertoire"), gfx::font(20.0, 700)) + 10.0;
            // the name of the active repertoire opens the list of them
            let label = gfx::ellipsize(&p, &picked, &gfx::font(13.0, 600), 190.0);
            let (r, rr) = form::btn(&mut kit, &p, Pos2::new(x, page.top() + (head_h - 28.0) / 2.0), 28.0, "rep-list", &format!("{label}  ▾"), BtnKind::Normal, true, None);
            if r.on_hover_text(t("Choose, add, rename or delete a repertoire")).clicked() { list_at = Some(Pos2::new(rr.left(), rr.bottom() + 4.0)); }
            x = rr.right() + 12.0;
            // the tabs for White and Black
            let tabs: Vec<(Side, String, usize)> = vec![(Side::W, t("White"), counts[0]), (Side::B, t("Black"), counts[1])];
            let tw: Vec<f32> = tabs.iter().map(|(_, l, n)| 11.0 + 10.0 + 7.0 + gfx::text_width(&p, l, gfx::font(13.0, 600)) + if *n > 0 { 7.0 + gfx::text_width(&p, &n.to_string(), gfx::font(11.5, 400)) } else { 0.0 } + 11.0).collect();
            let tr = Rect::from_min_size(Pos2::new(x, page.top() + (head_h - 36.0) / 2.0), Vec2::new(tw.iter().sum::<f32>() + 3.0 * 3.0 + 2.0, 36.0));
            gfx::box_rect(&p, tr, 6.0, pal.panel, pal.line_soft);
            let mut tx = tr.left() + 4.0;
            for (i, (c, l, n)) in tabs.iter().enumerate() {
                let r = Rect::from_min_size(Pos2::new(tx, tr.top() + 4.0), Vec2::new(tw[i], 28.0));
                let resp = kit.hit(r, ("rep-tab", i), true);
                let on = *c == color;
                if on { gfx::box_rect(&p, r, 4.0, pal.panel2, pal.line); } else if resp.hovered() { gfx::fill_rect(&p, r, 4.0, pal.panel2); }
                let dc = Pos2::new(r.left() + 11.0 + 5.0, r.center().y);
                p.circle_filled(dc, 5.0, if *c == Side::W { theme::rgb(0xf2, 0xf2, 0xee) } else { theme::rgb(0x2a, 0x2c, 0x2b) });
                p.circle_stroke(dc, 5.0, egui::Stroke::new(1.0, pal.faint));
                let lr = gfx::text_vcenter(&p, r.left() + 11.0 + 10.0 + 7.0, r.top(), 28.0, l, gfx::font(13.0, if on { 600 } else { 500 }), if on || resp.hovered() { pal.text } else { pal.muted });
                if *n > 0 { gfx::text_vcenter(&p, lr.right() + 7.0, r.top(), 28.0, &n.to_string(), gfx::font(11.5, 400), pal.faint); }
                if resp.clicked() && !on { act = Some(if *c == Side::W { "tab-w" } else { "tab-b" }); }
                tx += tw[i] + 3.0;
            }
            x = tr.right();
            // small buttons at the right
            let acts: [(&str, String, &str, bool); 8] = [("build", t("Build…"), "book", true), ("add", t("Add a line"), "plus", true), ("scan", t("Scan a database"), "search", positions > 0), ("drill", t("Review"), "target", drill > 0), ("import", t("Import PGN"), "open", true), ("export", t("Export PGN"), "save", !lines.is_empty()), ("print", t("Print"), "print", !lines.is_empty()), ("clear", t("Clear"), "trash", !lines.is_empty())];
            // with long labels the gaps become smaller first, then the icons are left out
            let mut avail = page.right() - x - 16.0 - 12.0;
            let sum = |icons: bool| acts.iter().map(|a| form::btn_width(&p, &a.1, BtnKind::Ghost, icons.then_some(a.2)) - 4.0).sum::<f32>();
            // and when that is not enough, the buttons get a line of their own
            let mut top = page.top() + (head_h - 28.0) / 2.0;
            let below = sum(false) > avail;
            if below { avail = page.width() - 16.0; top = page.top() + head_h + 8.0; }
            let icons = sum(true) + 2.0 * acts.len() as f32 <= avail;
            let gap = ((avail - sum(icons)) / (acts.len() as f32 - 1.0)).clamp(0.0, 16.0).floor();
            let mut rx = page.right();
            if below { rx = (page.left() + sum(icons) + gap * (acts.len() as f32 - 1.0) + 16.0).min(page.right()); head_h += 36.0; }
            for (key, label, ic, on) in acts.iter().rev() {
                let ic = icons.then_some(*ic);
                let w = form::btn_width(&p, label, BtnKind::Ghost, ic) - 4.0;
                rx -= w;
                let (r, _) = form::btn(&mut kit, &p, Pos2::new(rx, top), 28.0, &format!("rep-{key}"), label, BtnKind::Ghost, *on, ic);
                if r.clicked() { act = Some(key); review_at = Some(Pos2::new(rx, top + 32.0)); }
                rx -= gap;
                // "Clear" empties the repertoire, so it stands apart from the harmless buttons
                if *key == "clear" { rx -= 8.0; p.vline(rx + 12.0, (top + 5.0)..=(top + 23.0), egui::Stroke::new(1.0, pal.line)); rx -= 8.0; }
            }
        }
        gfx::hline(&p, page.left(), page.right(), page.top() + head_h + 14.0, pal.line);
        let bt = page.top() + head_h + 15.0 + 18.0;
        // The left column is 46% of the window height wide, between 260 and 440px, and at most 45% of the page.
        let left_w = ((body.height() + 44.0) * 0.46).min(440.0).max(260.0).min(page.width() * 0.45).floor();
        let left = Rect::from_min_size(Pos2::new(page.left(), bt), Vec2::new(left_w, 0.0));
        let right = Rect::from_min_max(Pos2::new(left.right() + 24.0, bt), Pos2::new(page.right(), page.bottom() - 16.0));
        let q = self.md.rep.q.trim().to_lowercase();
        // the lines by opening, with the width that the list has below
        let mw = (right.width() - 2.0) - 14.0 - 10.0 - 8.0 - 104.0;
        let black = color == Side::B;
        let scale = ctx.pixels_per_point();
        let rows = match self.md.rep.rows.take() {
            Some(r) if r.fits(black, &q, mw, scale) => r,
            _ => Rc::new(RepRows::new(&p, &mut self.md.rep.widths, &view, black, &q, mw, scale)),
        };
        self.md.rep.rows = Some(rows.clone());
        let shown = rows.shown;
        let sel_at = self.md.rep.sel_line.as_ref().and_then(|id| lines.iter().position(|l| l.is(games, id)));
        let sel_path = sel_at.map(|i| &lines[i]);
        if sel_path.is_none() { self.md.rep.sel_line = None; self.md.rep.sel = None; }
        let sel_node = sel_path.and_then(|l| self.md.rep.sel.and_then(|i| l.path.get(i).map(|&n| (l.tree, n))));
        let hover_node = self.md.rep.hover_line.and_then(|i| lines.get(i)).map(|l| (l.tree, l.end()));
        let show_node = sel_node.or(hover_node);
        // without a move: the start of the selected line
        let (tree, show_at) = match show_node { Some((t, n)) => (&games[t], n), None => { let g = &games[sel_path.map_or(0, |l| l.tree)]; (g, g.root) } };
        // ---- left: board, buttons for navigation, caption
        let lp = 12.0;
        let bs = (left.width() - 2.0 * lp - 2.0).floor();
        let nav_h = if sel_path.is_some() { 34.0 + 12.0 } else { 0.0 };
        let op = show_node.and_then(|(_, n)| crate::eco::classify_node(tree, n));
        let path_text = move_text(tree, &tree.path(show_at));
        let pg = gfx::galley_lines(&p, &path_text, gfx::font(12.5, 400), pal.muted, bs, 18.75);
        // the caption: the opening (24), and the moves below it if there are any
        let mut cap_h = 2.0 + 24.0 + if path_text.is_empty() { 0.0 } else { 4.0 + pg.rows.len() as f32 * 18.75 };
        // the note on the position, as much of it as the window has room for, and the button to write it
        let note_top = cap_h;
        let note = self.rep().note(&tree.node(show_at).pos.to_fen()).to_string();
        let note_btn = !lines.is_empty();
        let ng = gfx::galley_lines(&p, &note, gfx::font(13.0, 400), pal.text, bs - 2.0, 19.5);
        let room = page.bottom() - 16.0 - left.top() - (1.0 + lp + bs + 12.0 + nav_h + cap_h + 8.0 + 34.0 + lp + 1.0);
        let note_h = if note.is_empty() { 0.0 } else { (ng.rows.len() as f32).min((room / 19.5).floor().max(1.0)) * 19.5 + 8.0 };
        if note_btn { cap_h += note_h + 34.0; }
        let mut practise: Option<LineId> = None;
        let mut play_on: Option<usize> = None;
        let lbox = Rect::from_min_size(left.min, Vec2::new(bs + 2.0 * lp + 2.0, 1.0 + lp + bs + 12.0 + nav_h + cap_h + lp + 1.0));
        gfx::shadow(&p, lbox, 8.0, pal.shadow_a * 0.5);
        gfx::box_rect(&p, lbox, 8.0, pal.panel, pal.line_soft);
        let br = Rect::from_min_size(Pos2::new(lbox.left() + 1.0 + lp, lbox.top() + 1.0 + lp), Vec2::splat(bs));
        let pos = tree.node(show_at).pos;
        let last = tree.node(show_at).mv.map(|m| (m.from, m.to));
        let bt_ = self.s.board_theme.clone();
        let ps = self.s.piece_style.clone();
        {
            let v = BoardView { pos: &pos, flipped: color == Side::B, last_move: last, can_move: false, can_premove: false, premove: None, coords: self.s.coords, marks: self.s.marks(), board_theme: &bt_, piece_style: &ps, user_shapes: &[], auto_shapes: &[], hints: &[], hint_shapes: false };
            let _ = self.md.rep.board.show(ui, br, &v, &mut svg, pal.panel, pal.panel2, pal.line);
        }
        let mut y = br.bottom() + 12.0;
        let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
        if let Some(line) = sel_path {
            let mut x = br.left();
            for (key, ic, tip) in [("first", "first", t("Start of the line")), ("prev", "prev", t("Back")), ("next", "next", t("Forward")), ("last", "last", t("End of the line"))] {
                if kit.icon_button(Rect::from_min_size(Pos2::new(x, y), Vec2::new(34.0, 34.0)), ("rep-nav", key), ic, 16.0, pal.faint, 4.0, &tip, true).clicked() {
                    let i = self.md.rep.sel.map(|i| i as i64).unwrap_or(-1);
                    let len = line.path.len() as i64;
                    let j = match key { "first" => 0, "last" => len - 1, "next" => (i + 1).min(len - 1), _ => (i - 1).max(-1) };
                    self.md.rep.sel = if j < 0 { None } else { Some(j as usize) };
                }
                x += 36.0;
            }
            let label = t("Open on the board");
            let bw = form::btn_width(&p, &label, BtnKind::Ghost, Some("analysis"));
            if form::btn(&mut kit, &p, Pos2::new(br.right() - bw, y + 3.0), 28.0, "rep-open", &label, BtnKind::Ghost, true, Some("analysis")).0.clicked() { act = Some("open-sel"); }
            y += nav_h;
        }
        y += 2.0;
        let mut cx = br.left() + 2.0;
        if let Some(o) = &op {
            let f = gfx::mono(11.0);
            let ew = gfx::text_width(&p, &o.eco, f.clone()) + 12.0;
            let er = Rect::from_min_size(Pos2::new(cx, y + 3.0), Vec2::new(ew, 16.0));
            { let g = super::dossier::gold(&pal); gfx::box_rect(&p, er, 4.0, theme::with_alpha(g, 0.10), theme::with_alpha(g, 0.35)); gfx::text_center(&p, er.center(), &o.eco, f, g); }
            cx += ew + 8.0;
        }
        let name = op.as_ref().map(|o| o.name.clone()).unwrap_or_else(|| if tree.start_fen != START_FEN { t("Lines from another position") } else if show_node.is_some() { t("Other lines") } else { t("Starting position") });
        let name = gfx::ellipsize(&p, &name, &gfx::font(14.0, 600), br.right() - cx);
        gfx::text_in_line(&p, cx, y + 1.0, 22.0, &name, gfx::font(14.0, 600), pal.text);
        y += 24.0 + 4.0;
        gfx::paint_lines(&p, br.left() + 2.0, y, 18.75, 12.5, pg, pal.muted);
        if note_btn {
            let mut ny = y - 28.0 + note_top - 2.0;
            if !note.is_empty() {
                let nr = Rect::from_min_size(Pos2::new(br.left(), ny + 8.0), Vec2::new(bs, note_h - 4.0));
                gfx::paint_lines(&p.with_clip_rect(nr.intersect(p.clip_rect())), nr.left() + 2.0, nr.top(), 19.5, 13.0, ng.clone(), pal.text);
                if ng.rows.len() as f32 * 19.5 > nr.height() { kit.ui.interact(nr, egui::Id::new("rep-note-all"), egui::Sense::hover()).on_hover_text(note.as_str()); }
                ny += note_h;
            }
            let label = if note.is_empty() { t("Add a note") } else { t("Edit the note") };
            if form::btn(&mut kit, &p, Pos2::new(br.left() - 6.0, ny + 6.0), 28.0, "rep-note", &label, BtnKind::Ghost, true, Some("edit")).0.clicked() { act = Some("note"); }
        }
        // ---- right: search and summary, then the list
        let summary = if lines.is_empty() { String::new() } else { format!("{}{} · {} · {}", if q.is_empty() { String::new() } else { format!("{shown} / ") }, tn("{n} line", "{n} lines", lines.len() as i64, &[]), tn("{n} opening", "{n} openings", rows.openings as i64, &[]), tn("{n} position", "{n} positions", positions as i64, &[])) };
        let mut ly = right.top();
        // an empty summary still takes its gap of 10px
        if lines.is_empty() { ly += 10.0; }
        if !lines.is_empty() {
            // in a narrow window the field gives way to the numbers beside it
            let sf = gfx::font(12.5, 400);
            let room = right.width() - 14.0 - gfx::text_width(&p, &summary, sf.clone()).ceil();
            let sr = Rect::from_min_size(Pos2::new(right.left(), ly), Vec2::new(room.clamp(right.width() * 0.35, 340.0f32.min(right.width() * 0.6)), 32.0));
            let mut qq = self.md.rep.q.clone();
            form::text_field(&mut kit, &p, sr, "rep-search", &mut qq, &t("Filter by opening or move (e.g. Najdorf, Bb5)"), 80, false);
            if qq != self.md.rep.q { self.md.rep.q = qq; self.md.rep.scroll = 0.0; }
            gfx::text_vcenter(&p, sr.right() + 14.0, ly, 32.0, &gfx::ellipsize(&p, &summary, &sf, right.right() - sr.right() - 14.0), sf, pal.faint);
            ly += 32.0 + 10.0;
        }
        let list = Rect::from_min_max(Pos2::new(right.left(), ly), right.max);
        gfx::shadow(&p, list, 8.0, pal.shadow_a * 0.5);
        gfx::box_rect(&p, list, 8.0, pal.panel, pal.line_soft);
        let clip = list.shrink(1.0);
        let pc = p.with_clip_rect(clip);
        if lines.is_empty() {
            let mut yy = list.top() + 24.0;
            // a whole sentence for each colour, because a name inserted into "{name}" cannot have the right case in
            // every language
            gfx::text_in_line(&p, list.left() + 22.0, yy, 21.7, &t(if color == Side::W { "No lines for White yet." } else { "No lines for Black yet." }), gfx::font(14.0, 400), pal.text);
            yy += 21.7 + 10.0;
            let g = gfx::galley_lines(&p, &t("“Build…” makes a repertoire for you from games and checks it with the engine. “Add a line” opens the board: play the moves and add them. Or import a PGN file: every variation in it becomes a line."), gfx::font(14.0, 400), pal.muted, (list.width() - 44.0).min(520.0), 21.7);
            let gh = g.rows.len() as f32 * 21.7;
            gfx::paint_lines(&p, list.left() + 22.0, yy, 21.7, 14.0, g, pal.muted);
            yy += gh + 10.0;
            let (br, brect) = form::btn(&mut kit, &p, Pos2::new(list.left() + 22.0, yy), 28.0, "rep-empty-build", &t("Build…"), BtnKind::Primary, true, Some("book"));
            if br.clicked() { act = Some("build"); }
            let (ar, arect) = form::btn(&mut kit, &p, Pos2::new(brect.right() + 8.0, yy), 28.0, "rep-empty-add", &t("Add a line"), BtnKind::Normal, true, Some("plus"));
            if ar.clicked() { act = Some("add"); }
            if form::btn(&mut kit, &p, Pos2::new(arect.right() + 8.0, yy), 28.0, "rep-empty-import", &t("Import PGN"), BtnKind::Normal, true, Some("open")).0.clicked() { act = Some("import"); }
        } else {
            let total = rows.height + if shown == 0 { 72.0 } else { 32.0 };
            let over = (total - clip.height()).max(0.0);
            if kit.ui.rect_contains_pointer(clip) { let d = kit.ui.ctx().input(|i| i.smooth_scroll_delta.y); self.md.rep.scroll = (self.md.rep.scroll - d).clamp(0.0, over); }
            self.md.rep.scroll = self.md.rep.scroll.min(over);
            let mut yy = clip.top() - self.md.rep.scroll;
            let mut hover = None;
            let mut sticky = None;
            for (ri, r) in rows.rows.iter().enumerate() {
                if yy > clip.bottom() { break; }
                if let RowKind::Group { eco, name, lines } = &r.kind { if yy <= clip.top() { sticky = Some((*eco, name, *lines)); } }
                if yy + r.h < clip.top() { yy += r.h; continue; }
                let rr = Rect::from_min_size(Pos2::new(clip.left(), yy), Vec2::new(clip.width(), r.h));
                match &r.kind { RowKind::Group { eco, name, lines } => paint_group(&pc, &pal, rr, *eco, name, *lines), RowKind::Line(li) => {
                    let li = *li;
                    let line = &lines[li];
                    let (tree, path) = (&games[line.tree], &line.path);
                    let on = sel_at == Some(li);
                    let resp = kit.ui.interact(rr.intersect(clip), egui::Id::new(("rep-line", ri)), egui::Sense::click()); crate::a11y::named(&resp);
                    // the moves and buttons lie on top of the row, which itself does not count as hovered under them
                    let over = kit.ui.rect_contains_pointer(rr.intersect(clip));
                    if over { hover = Some(li); }
                    if on { pc.rect_filled(rr, 0.0, pal.accent_soft); pc.rect_filled(Rect::from_min_size(rr.min, Vec2::new(2.0, rr.height())), 0.0, pal.accent); } else if over { pc.rect_filled(rr, 0.0, pal.panel2); }
                    let mx = rr.left() + 14.0;
                    let mut clicked_move = None;
                    let mut toks = vec![];
                    layout(&p, &mut self.md.rep.widths, tree, path, mw, |t| toks.push(t));
                    for Tok { x: tx, y: ty, mv: i, num } in toks {
                        let top = rr.top() + 8.0 + ty;
                        if num { gfx::text_in_line(&pc, mx + tx, top, TOK_H, &num_text(tree, path[i]), gfx::font(12.5, 400), pal.faint); }
                        else {
                                let txt = &local_san(&tree.node(path[i]).san);
                                let w = gfx::text_width(&p, txt, gfx::font(13.5, 500)) + 8.0;
                                let mr = Rect::from_min_size(Pos2::new(mx + tx, top), Vec2::new(w, TOK_H));
                                let selm = on && self.md.rep.sel == Some(i);
                                let mresp = kit.ui.interact(mr.intersect(clip), egui::Id::new(("rep-mv", ri, i)), egui::Sense::click()); crate::a11y::named(&mresp);
                                if selm { gfx::fill_rect(&pc, mr, 4.0, pal.accent); } else if mresp.hovered() { gfx::fill_rect(&pc, mr, 4.0, pal.panel3); }
                                gfx::text_in_line(&pc, mr.left() + 4.0, top, 21.6, txt, gfx::font(13.5, 500), if selm { pal.accent_ink } else { pal.text });
                                // a dot marks a move with a note
                                if self.rep().n.contains_key(&pos_key(&tree.node(path[i]).pos.to_fen())) { pc.circle_filled(Pos2::new(mr.right() - 2.0, mr.top() + 5.0), 2.0, super::dossier::gold(&pal)); }
                                if mresp.clicked() { clicked_move = Some(i); }
                        }
                    }
                    if let Some(x) = view.next_of(line) {
                        let f = gfx::font(12.5, 400);
                        let text = gfx::ellipsize(&p, &goes_on_text(games, x), &f, mw);
                        gfx::text_in_line(&pc, mx + 4.0, rr.bottom() - 9.0 - NOTE_H, NOTE_H, &text, f, pal.muted);
                    }
                    // the buttons of a line, shown when the mouse is over it or it is selected
                    let mut btn_clicked = None;
                    if on || over {
                        let bx = rr.right() - 10.0 - 24.0 * 4.0 - 6.0;
                        for (k, (ic, tip)) in [("target", t("Practise this line from start to end")), ("play", t("Play on from the end of the line")), ("next", t("Open this line on the analysis board")), ("close", t("Remove this line from the repertoire"))].iter().enumerate() {
                            if kit.icon_button(Rect::from_min_size(Pos2::new(bx + k as f32 * 26.0, rr.top() + 7.0), Vec2::splat(24.0)), ("rep-act", ri, k), ic, 14.0, pal.faint, 4.0, tip, true).clicked() { btn_clicked = Some(k); }
                        }
                    }
                    if btn_clicked == Some(0) { practise = Some(line.id(games)); act = Some("line"); }
                    else if btn_clicked == Some(1) { play_on = Some(li); }
                    else if let Some(k) = btn_clicked { self.md.rep.sel_line = None; self.md.rep.sel = None; if k == 2 { self.rep_open_line(tree, path); } else { self.rep_remove_line(color, games, line); } }
                    else if let Some(i) = clicked_move { self.md.rep.sel_line = Some(line.id(games)); self.md.rep.sel = Some(i); }
                    else if resp.double_clicked() { self.rep_open_line(tree, path); }
                    else if resp.clicked() { self.md.rep.sel_line = Some(line.id(games)); self.md.rep.sel = Some(path.len() - 1); }
                } }
                yy += r.h;
            }
            if let Some(g) = sticky { paint_group(&pc, &pal, Rect::from_min_size(clip.min, Vec2::new(clip.width(), GROUP_H)), g.0, g.1, g.2); }
            if shown == 0 { gfx::text_in_line(&pc, clip.left() + 14.0, yy + 10.0, 20.0, &t("No line matches the filter."), gfx::font(13.5, 400), pal.muted); }
            self.md.rep.hover_line = hover;
        }
        drop(kit);
        self.svg = svg;
        if let Some(at) = list_at { self.open_rep_list(at); }
        if let Some(l) = play_on.map(|i| &lines[i]) { self.play_from_line(color, line_game(&games[l.tree], &l.path)); return; }
        match act {
            Some("tab-w") => { self.md.rep.color_black = false; self.md.rep.sel_line = None; self.md.rep.sel = None; self.md.rep.q.clear(); self.md.rep.scroll = 0.0; }
            Some("tab-b") => { self.md.rep.color_black = true; self.md.rep.sel_line = None; self.md.rep.sel = None; self.md.rep.q.clear(); self.md.rep.scroll = 0.0; }
            Some("drill") => self.open_rep_review(review_at.unwrap_or(page.min), color),
            Some("note") => self.edit_rep_note(tree, show_at),
            Some("line") => { if let Some(l) = practise { self.start_rep_lines(&ctx, color, Some(l)); } }
            Some("scan") => match review_at {
                // the button opens a menu; the walk through the screens scans at once
                Some(at) => {
                    let item = |label: String, key: &'static str| Some((label, String::new(), key));
                    self.menu = Some(super::deep::Menu { at, items: vec![item(t("Scan a database for gaps"), "gm-rep-scan"), item(t("My games against my repertoire"), "gm-rep-mine"), item(t("Prepare for an opponent…"), "gm-rep-prep")] });
                }
                None => self.start_repscan(&ctx, color),
            },
            Some("build") => self.open_build(color),
            Some("import") => self.rep_import(&ctx, color),
            Some("add") => {
                // from the selected position, or else from the start
                let k = self.md.rep.sel;
                let path = sel_path.map(|l| match k { Some(i) => l.path[..(i + 1).min(l.path.len())].to_vec(), None => vec![] }).unwrap_or_default();
                self.rep_open_line(tree, &path);
                if self.view == View::Analysis { self.md.rep.adding = Some(color); }
            }
            Some("export") => self.rep_export(color),
            Some("print") => self.md.rep.print_ask = true,
            Some("clear") => self.md.rep.confirm_clear = true,
            Some("open-sel") => { if let Some(l) = sel_path { self.rep_open_line(tree, &l.path); } }
            _ => {}
        }
    }

    /// For tests: "Add a line" for White, with two moves on the board
    pub(super) fn shot_rep_add(&mut self) {
        let mut g = Game::default();
        let mut at = g.root;
        for m in ["e2e4", "c7c5"] { if let Some(c) = g.play_uci(m, at) { at = c; } }
        self.rep_open_line(&g, &g.mainline());
        self.md.rep.adding = Some(Side::W);
    }

    /// The bar above the notation while lines are added. Returns the y below it.
    pub(super) fn rep_bar(&mut self, kit: &mut Kit, inner: Rect, top: f32) -> f32 {
        let Some(c) = self.md.rep.adding else { return top };
        if !self.in_analysis() { return top; }
        let pal = *kit.pal;
        let p = kit.painter();
        let r = Rect::from_min_size(Pos2::new(inner.left() + 14.0, top), Vec2::new(inner.width() - 28.0, 36.0));
        gfx::box_rect(&p, r, 4.0, pal.well, pal.line_soft);
        let label = t("Add this line");
        let bw = form::btn_width(&p, &label, BtnKind::Normal, None);
        let xr = Rect::from_min_size(Pos2::new(r.right() - 30.0, r.center().y - 12.0), Vec2::splat(24.0));
        let can = self.game.current != self.game.root;
        if form::btn(kit, &p, Pos2::new(xr.left() - 6.0 - bw, r.center().y - 13.0), 26.0, "rep-add-line", &label, BtnKind::Normal, can, None).0.clicked() { self.add_to_repertoire(c); }
        let tw = r.width() - bw - 53.0;
        let mut text = t(if c == Side::W { "White repertoire" } else { "Black repertoire" });
        if let Some(n) = self.rep_name_if_several() { text = format!("{n}: {text}"); }
        let f = gfx::fit_font(&p, &text, &[12.5, 12.0, 11.5, 11.0], 500, tw);
        gfx::text_vcenter(&p, r.left() + 11.0, r.top(), r.height(), &gfx::ellipsize(&p, &text, &f, tw), f, pal.text);
        if kit.icon_button(xr, "rep-add-x", "close", 14.0, pal.faint, 4.0, &t("Back to the repertoire"), true).clicked() {
            self.md.rep.adding = None;
            self.view = View::Repertoire;
        }
        r.bottom() + 8.0
    }

    fn rep_open_line(&mut self, tree: &Game, path: &[NodeId]) {
        let g = line_game(tree, path);
        let at = g.current;
        if !self.tab_for_open() { return; }
        self.leave_modes();
        self.set_mode_game(g);
        self.game.go_to(at);
        self.changed(false);
        self.flipped = self.md.rep.color_black;
        self.view = View::Analysis;
    }

    /// Removes only the moves that no other line uses.
    fn rep_remove_line(&mut self, color: Side, games: &[Game], line: &Line) {
        let before = (self.rep_list().active, self.rep().clone());
        let (tree, path) = (&games[line.tree], &line.path);
        for i in own_moves(games, line).rev() {
            let n = path[i];
            let fen = tree.node(tree.node(n).parent.unwrap()).pos.to_fen();
            let u = tree.node(n).uci.clone();
            self.rep().remove_move(color, &fen, &u);
        }
        self.rep_save_side(color);
        self.md.rep.undo = Some(before);
        self.cm.schedule();
        self.show_toast(&t("Line removed. Ctrl+Z brings it back."), false);
    }

    /// Ctrl+Z on the Repertoire screen: the moves as they were before the last line or move was removed or a side was cleared
    pub(super) fn rep_undo(&mut self) {
        let id = self.rep_list().active;
        let Some((_, r)) = self.md.rep.undo.take_if(|u| u.0 == id) else { self.show_toast(&t("Nothing to undo"), false); return };
        *self.rep() = r;
        self.rep_save();
        self.cm.schedule();
        self.show_toast(&t("Undone"), false);
    }

    fn rep_import(&mut self, ctx: &egui::Context, color: Side) {
        if self.md.rep.import.is_some() || self.db.wait.is_some() { return; }
        let Some(f) = rfd::FileDialog::new().add_filter("PGN", &["pgn", "PGN"]).pick_file() else { return };
        self.rep_import_file(ctx, color, f);
    }

    /// Reads the file on a thread of its own, so that the window stays alive with a large one
    pub(super) fn rep_import_file(&mut self, ctx: &egui::Context, color: Side, f: std::path::PathBuf) {
        let (tx, rx) = std::sync::mpsc::channel();
        let before = self.rep().clone();
        let (rep, ctx) = (before.clone(), ctx.clone());
        std::thread::spawn(move || {
            let done = std::fs::read(&f).map_err(|e| e.to_string()).map(|b| import_pgn(rep, color, &super::mygames::decode(b), MAX_POSITIONS));
            let _ = tx.send(done);
            ctx.request_repaint();
        });
        self.md.rep.import = Some(Import { id: self.rep_list().active, before, rx });
        self.db.wait = Some((t("Import PGN"), t("Reading the games…")));
    }

    pub(super) fn rep_import_pump(&mut self) {
        let Some(job) = &self.md.rep.import else { return };
        let done = match job.rx.try_recv() { Ok(d) => d, Err(std::sync::mpsc::TryRecvError::Empty) => return, Err(e) => Err(e.to_string()) };
        let Some(job) = self.md.rep.import.take() else { return };
        self.db.wait = None;
        let Ok(d) = done else { self.show_toast(&t("Could not read the PGN"), true); return };
        // the dialog covers the window meanwhile, so the repertoire is still the same one
        if self.rep_list().active != job.id || *self.rep() != job.before { return; }
        if d.rep != job.before { *self.rep() = d.rep; self.rep_save(); self.cm.cache.clear(); self.cm.schedule(); }
        if d.games == 0 { self.show_toast(&t("No games in this file"), true); return; }
        let text = tv("{count} added from {count2}", &[("count", &tn("{n} move", "{n} moves", d.added as i64, &[])), ("count2", &tn("{n} game", "{n} games", d.games as i64, &[]))]);
        if d.left == 0 { self.show_toast(&text, false); return; }
        self.md.msg = Some(super::modes::Msg { key: "rep-import", title: t("The repertoire is full"), paras: vec![(text, false), (left_out_text(d.left), false)], buttons: vec![(t("Close"), String::new())], width: 460.0, close_act: String::new() });
    }

    fn rep_export(&mut self, color: Side) {
        let several = self.rep_name_if_several();
        let mut games = self.rep().games(color);
        for g in &mut games {
            let mine = if color == Side::W { "My White repertoire" } else { "My Black repertoire" };
            g.set_header("Event", &match &several { Some(n) => format!("{n}: {mine}"), None => mine.to_string() });
            g.set_header("White", &if color == Side::W { t("Me") } else { "?".into() });
            g.set_header("Black", &if color == Side::B { t("Me") } else { "?".into() });
        }
        let side = if color == Side::W { t("White") } else { t("Black") };
        let name = match several { Some(n) => format!("{} {side}", file_part(&n)), None => side };
        let Some(path) = rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(tv("Repertoire {name}.pgn", &[("name", &name)])).save_file() else { return };
        if self.over_open_db(&path) { return; }
        let text = games.iter().map(|g| pgn::write_pgn(g, true, true)).collect::<Vec<_>>().join("\n");
        match crate::settings::write_atomic(&path, text) {
            Ok(()) => self.show_toast(&tv("Saved: {path}", &[("path", &path.to_string_lossy())]), false),
            Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &crate::i18n::io_err(&e))]), true),
        }
    }

    /// The question before Clear, and the dialog for printing
    pub(super) fn rep_modals(&mut self, ui: &mut egui::Ui, full: Rect) {
        self.rep_list_modals(ui, full);
        let color = if self.md.rep.color_black { Side::B } else { Side::W };
        let name = if color == Side::W { t("White") } else { t("Black") };
        if self.md.rep.confirm_clear {
            let text = tv("All {count} of your {name} repertoire are deleted. Export it first if you may want it back.", &[("count", &tn("{n} position", "{n} positions", self.rep().size(color) as i64, &[])), ("name", &name)]);
            let p0 = ui.painter().clone();
            let h = gfx::galley_lines(&p0, &text, gfx::font(13.5, 400), self.pal.text, 418.0, 19.575).rows.len() as f32 * 19.575;
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-clear", &tv("Clear the {name} repertoire?", &[("name", &name)]), 460.0, h, &[t("Cancel"), t("Clear")]);
            let p = ui.painter().clone().with_layer_id(layer);
            let g = gfx::galley_lines(&p, &text, gfx::font(13.5, 400), self.pal.text, body.width(), 19.575);
            gfx::paint_lines(&p, body.left(), body.top(), 19.575, 13.5, g, self.pal.text);
            if clicked == Some(1) { let before = (self.rep_list().active, self.rep().clone()); self.rep().clear(color); self.rep_save(); self.md.rep.undo = Some(before); self.md.rep.sel_line = None; }
            if close || clicked.is_some() { self.md.rep.confirm_clear = false; }
        }
        if self.md.rep.print_ask {
            let a = t("Every line grouped by opening, with a diagram of the position the lines of each opening share.");
            let b = t("For a PDF choose “Save as PDF” (or “Microsoft Print to PDF”) as the printer.");
            let p0 = ui.painter().clone();
            let h = gfx::galley_lines(&p0, &a, gfx::font(13.5, 400), self.pal.text, 558.0, 19.575).rows.len() as f32 * 19.575 + 14.0 + form::small_para_height(&p0, &self.pal, 558.0, &b);
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-print", &tv("Print the {side} repertoire", &[("side", &name)]), 600.0, h, &[t("Cancel"), t("Save as HTML…"), t("Print or PDF…")]);
            let p = ui.painter().clone().with_layer_id(layer);
            let g = gfx::galley_lines(&p, &a, gfx::font(13.5, 400), self.pal.text, body.width(), 19.575);
            let gh = g.rows.len() as f32 * 19.575;
            gfx::paint_lines(&p, body.left(), body.top(), 19.575, 13.5, g, self.pal.text);
            form::small_para(&p, &self.pal, body.left(), body.top() + gh + 14.0, body.width(), &b, Some(self.pal.faint));
            if let Some(i) = clicked.filter(|&i| i > 0) {
                let games = self.rep().games(color);
                let doc = crate::printdoc::repertoire_doc(&games, color == Side::W, &super::modes::today().replace('.', "-"), &self.s.piece_style);
                let title = tv("Repertoire {side}", &[("side", &name)]);
                self.doc_out(&title, &doc, i == 2);
            }
            if close || clicked.is_some() { self.md.rep.print_ask = false; }
        }
    }
}

impl RsApp {
    /// Prints a page (it opens in the browser, which shows its print dialog), or asks for a file name and saves it
    pub(super) fn doc_out(&mut self, title: &str, doc: &str, print: bool) {
        if !print {
            let name: String = title.chars().map(|c| if "<>:\"/\\|?*".contains(c) { '-' } else { c }).collect();
            if let Some(path) = rfd::FileDialog::new().add_filter("HTML", &["html", "htm"]).set_file_name(format!("{name}.html")).save_file() {
                match crate::settings::write_atomic(&path, crate::printdoc::html_file(title, doc, crate::i18n::lang(), false)) { Ok(()) => self.show_toast(&tv("Saved: {path}", &[("path", &path.to_string_lossy())]), false), Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &crate::i18n::io_err(&e))]), true) }
            }
            return;
        }
        let dir = super::print::page_dir(&std::env::temp_dir());
        let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|x| x.as_millis()).unwrap_or(0);
        let path = dir.join(format!("print-{stamp}.html"));
        let res = std::fs::write(&path, crate::printdoc::html_file(title, doc, crate::i18n::lang(), true)).and_then(|_| super::print::open_with_system(&path));
        if res.is_err() { self.show_toast(&t("Printing is not available here; use Save as HTML and print the file from a browser"), true); }
    }
}

/// A heading in the list: the opening, its ECO code and the number of lines
fn paint_group(p: &egui::Painter, pal: &theme::Palette, r: Rect, eco: Option<&str>, name: &str, count: usize) {
    p.rect_filled(r, 0.0, theme::mix(pal.panel, pal.panel2, 0.5));
    gfx::hline(p, r.left(), r.right(), r.bottom() - 1.0, pal.line_soft);
    let mut x = r.left() + 14.0;
    let y = r.top() + 10.0;
    if let Some(e) = eco {
        let f = gfx::mono(11.0);
        let ew = gfx::text_width(p, e, f.clone()) + 12.0;
        let er = Rect::from_min_size(Pos2::new(x, y), Vec2::new(ew, 16.0));
        let g = super::dossier::gold(pal); gfx::box_rect(p, er, 4.0, theme::with_alpha(g, 0.10), theme::with_alpha(g, 0.35)); gfx::text_center(p, er.center(), e, f, g);
        x += ew + 8.0;
    }
    let n = tn("{n} line", "{n} lines", count as i64, &[]);
    let nw = gfx::text_width(p, &n, gfx::font(12.0, 500));
    let name = gfx::ellipsize(p, name, &gfx::font(12.5, 600), r.right() - 14.0 - nw - 12.0 - x);
    gfx::text_in_line(p, x, y, 16.25, &name, gfx::font(12.5, 600), pal.muted);
    gfx::text_in_line(p, r.right() - 14.0 - nw, y, 16.25, &n, gfx::font(12.0, 500), pal.faint);
}

#[cfg(test)]
mod tests {
    use super::*;
    use super::super::repforest::lines_of;

    #[test]
    fn a_removed_move_comes_back_with_undo() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let g = crate::chess::pgn::parse_game("1. e4 e5 2. Nf3 *").unwrap();
        for c in [Side::W, Side::B] { a.rep().add_game(c, &g); }
        a.rep_save();
        let before = a.rep().clone();
        assert!(a.load_pgn_text("1. e4 e5 *"));
        a.game.go_to(a.game.mainline()[1]);
        a.rep_remove_current();
        assert_eq!((a.rep().size(Side::W), a.rep().size(Side::B)), (2, 2));
        a.rep_undo();
        assert_eq!(*a.rep(), before);
        assert_eq!(Repertoire::load(a.store.get(&data_key(0))), before);
    }

    #[test]
    fn removing_a_line_keeps_what_a_transposition_needs() {
        let mut r = Repertoire::default();
        for l in ["1. d4 Nf6 2. c4 e6 3. Nc3 Bb4 *", "1. c4 Nf6 2. d4 e6 *"] { r.add_game(Side::W, &pgn::parse_game(l).unwrap()); }
        let texts = |r: &Repertoire| { let g = r.forest(Side::W); lines_of(&g).iter().map(|l| move_text(&g[l.tree], &l.path)).collect::<Vec<_>>() };
        assert_eq!(texts(&r), ["1.d4 Nf6 2.c4 e6 3.Nc3 Bb4", "1.c4 Nf6 2.d4"]);
        let f = r.forest(Side::W);
        let line = lines_of(&f)[0].clone();
        assert_eq!(own_moves(&f, &line), 0..3);
        let g = &f[0];
        for &n in &line.path[own_moves(&f, &line)] { r.remove_move(Side::W, &g.node(g.node(n).parent.unwrap()).pos.to_fen(), &g.node(n).uci); }
        assert_eq!(texts(&r), ["1.c4 Nf6 2.d4 e6 3.Nc3 Bb4"]);
        // a line that shares nothing goes from the last branch on
        r.add_game(Side::W, &pgn::parse_game("1. c4 e5 2. Nc3 *").unwrap());
        let g = r.forest(Side::W);
        assert_eq!(own_moves(&g, &lines_of(&g)[1]), 1..3);
    }

    #[test]
    fn the_main_line_stays_first() {
        let mut r = Repertoire::default();
        r.add_game(Side::W, &pgn::parse_game("1. e4 (1. Nf3 d5) (1. d4 d5 2. c4) 1... e5 (1... c5 2. Nf3) 2. Nf3 *").unwrap());
        let text = pgn::write_pgn(&r.games(Side::W)[0], true, true);
        assert!(text.contains("1. e4 (1. Nf3 d5) (1. d4 d5 2. c4) 1... e5 (1... c5 2. Nf3) 2. Nf3"), "{text}");
        let mut back = Repertoire::default();
        back.add_game(Side::W, &pgn::parse_game(&text).unwrap());
        assert_eq!(back, r);
    }

    #[test]
    fn null_moves_are_no_lines() {
        let mut r = Repertoire::default();
        assert_eq!(r.add_game(Side::B, &pgn::parse_game("1. d4 d5 2. c4 -- {threat} 3. cxd5 *").unwrap()), 3);
        assert_eq!((r.size(Side::B), r.drill_positions(Side::B).len(), r.n.len()), (3, 1, 0));
        let old = r#"{"w":{},"b":{"k":{"fen":"k","moves":[{"uci":"0000","san":"--"}]}}}"#;
        assert_eq!(Repertoire::load(Some(old)).size(Side::B), 0);
    }

    #[test]
    fn repertoire_store() {
        let mut r = Repertoire::default();
        let s = crate::chess::position::Position::start();
        let e4 = s.move_from_uci("e2e4").unwrap();
        let after = s.apply(&e4);
        let steps = vec![(START_FEN.to_string(), "e2e4".to_string(), "e4".to_string()), (after.to_fen(), "e7e5".to_string(), "e5".to_string())];
        assert_eq!(r.add_line(Side::W, &steps), 2);
        assert_eq!(r.add_line(Side::W, &steps), 0);
        assert_eq!(r.classify(Side::W, START_FEN, "e2e4"), Some(Kind::Prepared));
        assert_eq!(r.classify(Side::W, START_FEN, "d2d4"), Some(Kind::Deviation));
        assert_eq!(r.classify(Side::W, &after.to_fen(), "c7c5"), Some(Kind::New));
        assert_eq!(r.classify(Side::B, START_FEN, "e2e4"), None);
        assert_eq!(r.drill_positions(Side::W).len(), 1);
        assert_eq!(lines_of(&r.forest(Side::W)).len(), 1);
        let back = Repertoire::load(Some(&r.to_json()));
        assert_eq!(back, r);
        assert!(r.to_json().contains("\"w\":{") && r.to_json().contains("\"moves\":[{\"uci\":\"e2e4\""));
        r.remove_move(Side::W, START_FEN, "e2e4");
        assert_eq!(r.size(Side::W), 1);
        let doc = crate::printdoc::repertoire_doc(&back.games(Side::W), true, "2026-12-12", "classic");
        assert!(doc.contains("White repertoire") && doc.contains("1.e4 e5"));
        // the notes are printed once each, and a black move after a note gets its number
        r.add_line(Side::W, &[steps[0].clone(), (after.to_fen(), "c7c5".into(), "c5".into()), steps[1].clone()]);
        r.set_note(&pos_key(START_FEN), "start & go");
        r.set_note(&pos_key(&after.to_fen()), "best <by> test");
        let doc = crate::printdoc::repertoire_doc(&r.games(Side::W), true, "2026-12-12", "classic");
        assert_eq!((doc.matches("start &amp; go").count(), doc.matches("best &lt;by&gt; test").count()), (1, 1));
        assert!(doc.contains("1.e4 <span class=\"pd-c\">best &lt;by&gt; test</span> 1...c5") && doc.contains("1.e4 e5"));
    }

    /// Random lines with transpositions, more than the screen shows, come back from PGN without a loss.
    #[test]
    fn pgn_keeps_every_move() {
        let mut r = Repertoire::default();
        let mut x = 7u64;
        let mut line = |r: &mut Repertoire, fen: &str, len: usize| {
            let mut g = Game::new(fen, false).unwrap();
            let mut at = g.root;
            for _ in 0..len {
                let moves = g.node(at).pos.legal_moves();
                if moves.is_empty() { break; }
                x = x.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
                let m = moves[(x >> 33) as usize % moves.len().min(6)].clone();
                at = g.play(&m, at);
            }
            r.add_game(Side::B, &g)
        };
        for _ in 0..500 { line(&mut r, START_FEN, 16); }
        line(&mut r, "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1", 12);
        let count = |r: &Repertoire| r.b.values().map(|e| e.moves.len()).sum::<usize>();
        assert!(count(&r) > 5000, "{}", count(&r));
        let games = r.games(Side::B);
        assert_eq!(games.len(), 2);
        let text = games.iter().map(|g| pgn::write_pgn(g, true, true)).collect::<Vec<_>>().join("\n");
        let mut back = Repertoire::default();
        for g in &pgn::parse_pgn(&text).0 { back.add_game(Side::B, g); }
        assert_eq!((back.size(Side::B), count(&back)), (r.size(Side::B), count(&r)));
        for (k, e) in &r.b { for m in &e.moves { assert!(back.b[k].moves.contains(m), "{k} {m:?}"); } }
    }

    /// Lines from a set-up position are listed, found again, counted in the practice, removed and printed.
    #[test]
    fn lines_from_a_set_up_position() {
        let fen = "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1";
        let mut r = Repertoire::default();
        for l in ["1. e4 e5 2. Nf3 *".to_string(), format!("[SetUp \"1\"]\n[FEN \"{fen}\"]\n\n1. e4 {{space}} Kd7 (1... Ke7 2. e5) 2. Kd2 *")] { r.add_game(Side::W, &pgn::parse_game(&l).unwrap()); }
        r.set_note(&pos_key(fen), "an easy win");
        let v = RepView::new(&r, Side::W);
        let texts = |v: &RepView| v.lines.iter().map(|l| move_text(&v.games[l.tree], &l.path)).collect::<Vec<_>>();
        assert_eq!(texts(&v), ["1.e4 e5 2.Nf3", "1.e4 Kd7 2.Kd2", "1.e4 Ke7 2.e5"]);
        assert_eq!((v.positions, v.drill), (r.size(Side::W), r.drill_positions(Side::W).len()));
        let l = &v.lines[2];
        assert!(l.is(&v.games, &l.id(&v.games)) && !v.lines[0].is(&v.games, &l.id(&v.games)));
        let g = line_game(&v.games[l.tree], &l.path);
        assert!(g.start_fen == fen && g.pos().to_fen().starts_with("8/4k3/8/4P3"));
        assert_eq!(own_moves(&v.games, l), 1..3);
        // the print shows the position the moves start from and its note once
        let doc = crate::printdoc::repertoire_doc(&r.games(Side::W), true, "2026-12-12", "classic");
        assert!(doc.contains("Lines from another position") && doc.contains("1...Kd7 2.Kd2") && doc.contains("1...Ke7 2.e5"), "{doc}");
        assert_eq!((doc.matches("an easy win").count(), doc.matches("pd-fig").count(), doc.matches("3 lines · 1 opening ").count()), (1, 2, 1));
        // without a line from the start position the set-up one is still there
        for (k, u) in [(START_FEN, "e2e4")] { r.remove_move(Side::W, k, u); }
        assert_eq!(texts(&RepView::new(&r, Side::W)), ["1.e4 Kd7 2.Kd2", "1.e4 Ke7 2.e5", "1...e5 2.Nf3"]);
    }

    /// Of a file that is too large, what fits is kept, and the rest is counted once for each move.
    #[test]
    fn a_full_side_says_what_was_left_out() {
        let text = "[Round \"1\"]\n\n1. e4 e5 2. Nf3 Nc6 *\n\n[Round \"2\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 *\n\n[Round \"3\"]\n\n1. d4 *\n";
        let d = import_pgn(Repertoire::default(), Side::W, text, 3);
        // 1.d4 has a place, because its position is there already
        assert_eq!((d.games, d.added, d.left, d.rep.size(Side::W)), (3, 4, 2, 3));
        let d = import_pgn(d.rep, Side::W, text, MAX_POSITIONS);
        assert_eq!((d.added, d.left), (2, 0));
    }

    #[test]
    fn the_menu_takes_and_removes_only_what_can_be_prepared() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        // a line with a null move ends before it, as in an imported file
        assert!(a.load_pgn_text("1. e4 -- 2. d4 d5 *"));
        a.game.go_to(*a.game.mainline().last().unwrap());
        a.add_to_repertoire(Side::W);
        assert!(a.rep().w.values().all(|e| e.moves.iter().all(|m| m.uci != NULL_UCI)));
        assert_eq!(a.rep().size(Side::W), 1);
        // e4 is prepared; d4 is not, so there is nothing to remove
        let offers = |a: &mut RsApp| { a.open_rep_menu(Pos2::ZERO); a.menu.take().unwrap().items.iter().flatten().any(|i| i.2 == "gm-rep-remove") };
        for (m, there) in [("1. d4 *", false), ("1. e4 *", true)] {
            assert!(a.load_pgn_text(m));
            a.game.go_to(a.game.mainline()[0]);
            assert_eq!(offers(&mut a), there, "{m}");
        }
    }

    /// cargo test --release large_repertoire -- --ignored --nocapture, with RSBASE_PGN=<a large file>
    #[test]
    #[ignore]
    fn large_repertoire() {
        let text = std::fs::read_to_string(std::env::var("RSBASE_PGN").unwrap()).unwrap();
        let mut at = std::time::Instant::now();
        let mut lap = |what: &str| { eprintln!("{what}: {} ms", at.elapsed().as_millis()); at = std::time::Instant::now(); };
        let d = import_pgn(Repertoire::default(), Side::W, &text, MAX_POSITIONS);
        lap("import");
        eprintln!("{} games, {} moves, {} left out, {} positions", d.games, d.added, d.left, d.rep.size(Side::W));
        let json = d.rep.to_json();
        lap("to_json");
        assert_eq!(Repertoire::load(Some(&json)), d.rep);
        lap("load");
        eprintln!("{} MB", json.len() / 1_000_000);
        let v = RepView::new(&d.rep, Side::W);
        lap("view");
        eprintln!("{} trees, {} lines", v.games.len(), v.lines.len());
        own_moves(&v.games, &v.lines[v.lines.len() / 2]);
        lap("own_moves");
        path_texts(&v.games);
        lap("path_texts");
        let doc = crate::printdoc::repertoire_doc(&d.rep.games(Side::W), true, "2026-12-12", "classic");
        lap("print");
        eprintln!("{} MB of HTML", doc.len() / 1_000_000);
    }
}

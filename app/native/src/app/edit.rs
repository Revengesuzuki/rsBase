// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Editing the game: undo (Ctrl+Z) and redo (Ctrl+Shift+Z), the menu of a move (right-click in the notation), the dialog for comments (Ctrl+A
//! / Ctrl+Shift+A), the question "New move" when a move is entered where the game already continues, and the keys for
//! editing (Del, Ctrl+Y, [ ] and the annotation keys).

use egui::{Color32, Key, Modifiers, Pos2, Rect, Vec2};

use super::RsApp;
use crate::wheel::DialogScroll as _;
use crate::chess::game::{AddHow, Game, NodeId, CRITICAL, MOVE_NAGS, POS_NAGS};
use crate::chess::position::Move;
use crate::gfx;
use crate::i18n::{keys, t, tv, local_san};
use crate::theme;
use crate::widgets::Kit;

/// NAG $220 marks a diagram after the move, for printing.
pub const DIAGRAM_NAG: u8 = 220;
const UNDO_MAX: usize = 60;

/// One undo step: the whole game as it was. Node ids stay valid, so the caches of the engine and the comments still
/// fit, unless `whole` says that the game on the board was replaced.
pub struct UndoStep { pub(super) game: Game, pub(super) whole: bool, pub(super) db_cur: Option<(usize, u32)> }

#[derive(Clone)]
enum Item { Sep, Critical, Row(Vec<u8>, &'static [u8]), Act(String, &'static str, bool, &'static str) }

#[derive(Clone)]
pub struct MoveMenu { node: NodeId, at: Pos2, items: Vec<Item> }

#[derive(Clone)]
pub struct CommentDlg { node: NodeId, before: bool, text: String, focus: bool, leave: bool }

#[derive(Clone)]
pub struct NewMoveAsk { at: NodeId, mv: Move }

/// A small dialog that asks for a number: a Chess960 start position (0–959), or the move to go to (Ctrl+G)
#[derive(Clone)]
pub struct NumAsk { kind: &'static str, text: String, black: bool, focus: bool }

/// A move typed on the keyboard (Ctrl+K or /)
#[derive(Clone, Default)]
pub struct TypedAsk { text: String, focus: bool }
impl TypedAsk { pub fn set_text(&mut self, s: &str) { self.text = s.into(); } }

#[derive(Default)]
pub struct EditState {
    pub num: Option<NumAsk>,
    pub typed: Option<TypedAsk>,
    /// autoplay (*): when the last step was made
    pub autoplay: Option<std::time::Instant>,
    pub(super) undo: Vec<UndoStep>,
    /// what Ctrl+Z took back, for Ctrl+Shift+Z. The next change of the game ends it.
    pub(super) redo: Vec<UndoStep>,
    pub menu: Option<MoveMenu>,
    pub comment: Option<CommentDlg>,
    pub new_move: Option<NewMoveAsk>,
    /// the modifier keys at the last input on the board (Ctrl = variation, Shift = overwrite)
    pub mods: Modifiers,
    /// T was pressed here: the next move becomes a variation without a question
    pub vary_at: Option<usize>,
    /// the question has entered a move, so run the blunder check in the next frame
    pub bc_pending: bool,
}

impl EditState {
    pub fn busy(&self) -> bool { self.menu.is_some() || self.comment.is_some() || self.new_move.is_some() || self.num.is_some() || self.typed.is_some() }
}

/// The text field of the dialogs for comments and notes. A long text scrolls in it.
pub(super) fn text_area(ui: &mut egui::Ui, layer: egui::LayerId, r: Rect, id: &'static str, text: &mut String, pal: &crate::theme::Palette) -> egui::Response {
    let inner = Rect::from_min_max(r.min + Vec2::new(10.0, 8.0), r.max - Vec2::new(4.0, 8.0));
    let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(inner));
    egui::ScrollArea::vertical().id_salt(id).auto_shrink([false, false]).max_height(inner.height()).show_in_dialog(&mut cui, |ui| {
        let te = egui::TextEdit::multiline(text).id(egui::Id::new(id)).frame(egui::Frame::NONE).margin(egui::Margin::ZERO)
            .font(gfx::font(13.5, 400)).text_color(pal.text).desired_width(inner.width() - 12.0).desired_rows(5).char_limit(4000).lock_focus(true);
        ui.add_sized(Vec2::new(inner.width() - 12.0, inner.height()), te)
    }).inner
}

/// Was Ctrl+Enter pressed? The keys that were held count as they were at the press: after a quick tap Ctrl is up again
/// when the frame is drawn.
pub(super) fn ctrl_enter(ctx: &egui::Context) -> bool {
    ctx.input(|i| i.events.iter().any(|e| matches!(e, egui::Event::Key { key: Key::Enter, pressed: true, modifiers, .. } if modifiers.ctrl || modifiers.command)))
}

/// Selects the text of a field that opens with a suggestion, so that typing replaces it.
fn select_all(ctx: &egui::Context, id: egui::Id, text: &str) {
    use egui::text::{CCursor, CCursorRange};
    let mut st = egui::text_edit::TextEditState::load(ctx, id).unwrap_or_default();
    st.cursor.set_char_range(Some(CCursorRange::two(CCursor::new(0), CCursor::new(text.chars().count()))));
    st.store(ctx, id);
}

impl RsApp {
    pub(super) fn can_edit(&self) -> bool { self.run.is_none() && self.deep.is_none() }

    // ------------------------------------------------------------------ undo

    pub(super) fn snapshot(&mut self) { self.snapshot_as(false); }

    pub(super) fn snapshot_as(&mut self, whole: bool) {
        self.ed.undo.push(UndoStep { game: self.game.clone(), whole, db_cur: self.db.cur });
        if self.ed.undo.len() > UNDO_MAX { self.ed.undo.remove(0); }
    }

    /// Another game comes onto the board. The steps of the old one go, unless it was kept as a step of its own.
    pub(super) fn undo_for_new_game(&mut self) { if self.ed.undo.last().is_some_and(|u| !u.whole) { self.ed.undo.clear(); } }

    pub(super) fn undo(&mut self) {
        let Some(u) = self.ed.undo.pop() else { self.show_toast(&t("Nothing to undo"), false); return };
        let mut redo = std::mem::take(&mut self.ed.redo);
        redo.push(self.take_step(u));
        self.ed.redo = redo; // the change of the board has just emptied it
    }

    /// Ctrl+Shift+Z: brings back what Ctrl+Z took away
    pub(super) fn redo(&mut self) {
        let mut redo = std::mem::take(&mut self.ed.redo);
        let Some(u) = redo.pop() else { self.show_toast(&t("Nothing to redo"), false); return };
        let back = self.take_step(u);
        self.ed.undo.push(back);
        self.ed.redo = redo;
    }

    /// Puts the game of a step on the board and returns the step that leads back
    fn take_step(&mut self, u: UndoStep) -> UndoStep {
        let replace = u.whole;
        let back = UndoStep { game: std::mem::replace(&mut self.game, u.game), whole: replace, db_cur: self.db.cur };
        self.board.cancel_anim();
        if replace { self.db.cur = u.db_cur; self.abort_run(); self.rev = Default::default(); self.blunders.clear(); self.bc = None; self.report = None; self.cm.reset(); self.forget_searches(); self.last_sound_node = None; }
        else {
            // moves entered since then are gone, and the next move gets the number of the first of them
            let len = self.game.nodes.len();
            self.cm.forget_from(len);
            self.blunders.retain(|&n, _| n < len);
            self.threat_forget();
            self.hint_job = None;
            self.hints = Default::default();
            self.rev.forget_from(len);
            self.gm_book.retain(|&n| n < len);
            self.gm_not.retain(|&n| n < len);
            // the comments on every move are being written, and some of the moves are gone
            if self.comments.as_ref().is_some_and(|j| j.beyond(len)) { self.comments = None; }
            self.bc = None;
            self.search_node = self.search_node.filter(|&n| n < len);
            self.last_sound_node = self.last_sound_node.filter(|&n| n < len);
        }
        self.changed(true);
        back
    }

    /// Adds a text of the app to the comment of a move. What the user wrote there stays in front of it.
    pub(super) fn add_comment(&mut self, n: NodeId, text: &str) {
        let c = self.game.node(n).comment.clone();
        if text.is_empty() || c.contains(text) { return; }
        self.snapshot();
        self.game.node_mut(n).comment = if c.is_empty() { text.to_string() } else { format!("{c} {text}") };
        self.changed(true);
    }

    /// Makes a change that can be undone. `f` returns false when nothing changed.
    pub(super) fn edit(&mut self, f: impl FnOnce(&mut Game) -> bool, msg: Option<&str>) {
        self.snapshot();
        if !f(&mut self.game) { self.ed.undo.pop(); return; }
        self.board.cancel_anim();
        self.changed(true);
        if let Some(m) = msg { self.show_toast(&t(m), false); }
    }

    /// The reset button starts a new game. Ctrl+Z brings the old one back.
    pub(super) fn reset_board(&mut self) {
        if matches!(&self.md.mode, super::modes::Mode::Match(_)) || matches!(&self.md.mode, super::modes::Mode::Play(p) if !p.over) { if let Some(w) = self.busy_reason() { self.show_toast(&w, false); } return; }
        // after an exercise the user's own game is on the board again, and it is the one to bring back
        self.end_exercise();
        let had = self.game.node(self.game.root).children.len() > 0 || self.game.start_fen != crate::chess::position::START_FEN;
        if had { self.snapshot_as(true); }
        self.new_game(crate::chess::position::START_FEN);
        if had { self.show_toast(&t("Board reset to the starting position. Ctrl+Z brings the game back."), false); }
    }

    /// Sets one symbol of a group (for a move or a position). The same symbol again removes it.
    pub(super) fn set_nag(&mut self, n: NodeId, v: u8, group: &[u8]) {
        if self.game.node(n).parent.is_none() { return; }
        self.edit(|g| {
            let nd = g.node_mut(n);
            let before = nd.nags.clone();
            nd.nags.retain(|k| !group.contains(k));
            if !before.contains(&v) && v != 0 { nd.nags.push(v); }
            nd.nags != before
        }, None);
    }

    /// Marks the move as a critical position of one kind. The same kind again removes the mark.
    pub(super) fn set_critical(&mut self, n: NodeId, kind: u8) {
        if self.game.node(n).parent.is_none() { return; }
        self.edit(|g| { let nd = g.node_mut(n); nd.critical = if nd.critical == kind { 0 } else { kind }; true }, None);
    }

    pub(super) fn toggle_diagram(&mut self, n: NodeId) {
        if self.game.node(n).parent.is_none() { self.show_toast(&t("Go to a move first; the diagram shows the position after it"), false); return; }
        self.edit(|g| { let nd = g.node_mut(n); if let Some(i) = nd.nags.iter().position(|&k| k == DIAGRAM_NAG) { nd.nags.remove(i); } else { nd.nags.push(DIAGRAM_NAG); } true }, None);
    }

    fn clear_annotations(&mut self) {
        self.snapshot();
        for nd in &mut self.game.nodes { nd.comment.clear(); nd.pre_comment.clear(); nd.nags.clear(); nd.critical = 0; nd.shapes.clear(); nd.eval = None; }
        self.changed(true);
    }

    // ------------------------------------------------------------------ a move entered where the game goes on

    /// A move where the game already continues: with Ctrl it becomes a variation, with Shift it overwrites, otherwise
    /// the question appears if it is switched on.
    pub(super) fn user_move(&mut self, m: Move, dragged: bool) -> bool {
        let at = self.game.current;
        let vary = self.ed.vary_at.take() == Some(at);
        let pos = self.game.node(at).pos;
        let uci = pos.to_uci(&m);
        let kids = self.game.node(at).children.clone();
        if kids.is_empty() || kids.iter().any(|&c| self.game.node(c).uci == uci) || !self.can_edit() { return false; }
        let mods = self.ed.mods;
        let how = if mods.ctrl || mods.command { Some(AddHow::Variation) } else if mods.shift { Some(AddHow::Overwrite) } else if self.s.new_move_dialog && !vary { None } else { Some(AddHow::Variation) };
        match how {
            Some(h) => self.add_move_how(m, h, dragged),
            None => { self.ed.new_move = Some(NewMoveAsk { at, mv: m }); self.board.cancel_anim(); }
        }
        true
    }

    fn add_move_how(&mut self, m: Move, how: AddHow, dragged: bool) {
        let at = self.game.current;
        let before = self.game.node(at).pos;
        self.snapshot();
        self.game.add_move(&m, how, at);
        if !dragged && self.s.animate { self.board.animate(&before, &m, false, 160.0); } else { self.board.cancel_anim(); }
        self.changed(true);
        self.ed.bc_pending = true;
    }

    /// The question "New move": Cancel / Overwrite / Insert / New main line / New variation
    pub(super) fn new_move_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(d) = self.ed.new_move.clone() else { return };
        if d.at != self.game.current { self.ed.new_move = None; return; }
        let pal = self.pal;
        let pos = self.game.node(d.at).pos;
        let san = local_san(&pos.to_san(&d.mv));
        let next = self.game.node(d.at).children.first().map(|&c| local_san(&self.game.node(c).san)).unwrap_or_default();
        let w = 600.0f32.min(full.width() - 40.0);
        let bw = w - 2.0 - 40.0;
        let p0 = ui.painter().clone();
        let a = tv("{san} was played; the game already has {next} here. What should the new move be?", &[("san", &san), ("next", &next)]);
        let b = t("Without asking: move with Ctrl = variation, with Shift = overwrite. This question can be turned off in Settings.");
        let ga = gfx::galley_lines(&p0, &a, gfx::font(13.5, 400), pal.text, bw, 13.5 * 1.5);
        let gb = gfx::galley_lines(&p0, &b, gfx::font(12.5, 400), pal.muted, bw, 12.5 * 1.45);
        let ha = ga.rows.len() as f32 * 13.5 * 1.5;
        let hb = gb.rows.len() as f32 * 12.5 * 1.45;
        let buttons = [t("Cancel"), t("Overwrite"), t("Insert"), t("New main line"), t("New variation")];
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "newmove", &t("New move"), w, ha + 10.0 + hb, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        p.galley(body.min, ga, pal.text);
        p.galley(Pos2::new(body.left(), body.top() + ha + 10.0), gb, pal.muted);
        let enter = ui.ctx().input(|i| i.key_pressed(Key::Enter));
        let pick = if enter { Some(4) } else { clicked };
        match pick {
            Some(1) => { self.ed.new_move = None; self.add_move_how(d.mv, AddHow::Overwrite, false); }
            Some(2) => { self.ed.new_move = None; self.add_move_how(d.mv, AddHow::Insert, false); }
            Some(3) => { self.ed.new_move = None; self.add_move_how(d.mv, AddHow::Main, false); }
            Some(4) => { self.ed.new_move = None; self.add_move_how(d.mv, AddHow::Variation, false); }
            Some(_) => self.ed.new_move = None,
            None if close => self.ed.new_move = None,
            None => {}
        }
    }

    // ------------------------------------------------------------------ comments

    pub(super) fn edit_comment(&mut self, n: NodeId, before: bool) {
        let before = before && self.game.node(n).parent.is_some();
        let nd = self.game.node(n);
        let text = if before { nd.pre_comment.clone() } else { nd.comment.clone() };
        self.ed.comment = Some(CommentDlg { node: n, before, text, focus: true, leave: false });
    }

    pub(super) fn comment_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.ed.comment.clone() else { return };
        let pal = self.pal;
        let nd = self.game.node(d.node);
        let san = local_san(&nd.san);
        let title = if nd.parent.is_none() { t("Comment at the start of the game") }
            else if d.before { tv("Comment (before {san})", &[("san", &san)]) } else { tv("Comment (after {san})", &[("san", &san)]) };
        // a text field with 5 rows of 13.5px at a line height of 1.45, with padding and border
        let ta_h = 2.0 + 16.0 + 5.0 * 13.5 * 1.45;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "comment", &title, 520.0, ta_h, &[if d.leave { t("Close without saving") } else { t("Cancel") }, t("Save")]);
        let r = Rect::from_min_size(body.min, Vec2::new(body.width(), ta_h));
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::box_rect(&p, r, 6.0, pal.well, pal.line);
        let mut save = clicked == Some(1);
        {
            let resp = text_area(ui, layer, r, "comment-text", &mut d.text, &pal);
            if resp.changed() { d.leave = false; }
            if d.focus { resp.request_focus(); d.focus = false; }
            if resp.has_focus() && ctrl_enter(ui.ctx()) { save = true; }
        }
        if save {
            let txt = crate::chess::pgn::clean_comment(&d.text.replace(['{', '}'], ""));
            let n = d.node;
            let before = d.before;
            self.ed.comment = None;
            self.snapshot();
            let nd = self.game.node_mut(n);
            if before { nd.pre_comment = txt; } else { nd.comment = txt; }
            self.changed(true);
            return;
        }
        let nd = self.game.node(d.node);
        let changed = d.text != if d.before { nd.pre_comment.as_str() } else { nd.comment.as_str() };
        let close = self.close_with_text(egui::Id::new("comment-text"), &mut d.leave, changed, close);
        if close || clicked == Some(0) { self.ed.comment = None; } else { self.ed.comment = Some(d); }
    }

    // ------------------------------------------------------------------ the move menu (right-click)

    pub(super) fn open_move_menu(&mut self, n: NodeId, at: Pos2) {
        // the moves of a running game or exercise are not edited; a finished game is
        if !self.can_edit() || !self.in_analysis() && !matches!(&self.md.mode, super::modes::Mode::Play(p) if p.over) { return; }
        let g = &self.game;
        let nd = g.node(n);
        let main = g.is_mainline(n);
        let head = g.variation_start(n);
        let heads = g.foldable();
        let any_folded = heads.iter().any(|&h| g.node(h).folded);
        let mut items = vec![Item::Row(MOVE_NAGS.to_vec(), &MOVE_NAGS), Item::Row(POS_NAGS.to_vec(), &POS_NAGS), Item::Critical, Item::Sep,
            Item::Act(t("Add comment"), "", false, "comment"),
            Item::Act(t("Add comment before move"), "Ctrl+Shift+A", false, "precomment"),
            Item::Act(if nd.nags.contains(&DIAGRAM_NAG) { t("Remove diagram") } else { t("Diagram after this move") }, "", false, "diagram"),
            Item::Act(if nd.quiz.is_some() { t("Edit the training question…") } else { t("Training question after this move…") }, "", false, "quiz"),
            Item::Act(t("Promote variation"), "", main, "promote"),
            Item::Act(t("Make main line"), "", main, "mainline"),
            Item::Act(if head.is_some_and(|h| g.node(h).folded) { t("Unfold variation") } else { t("Fold variation") }, "", !head.is_some_and(|h| !g.node(h).children.is_empty()), "fold"),
            Item::Act(if any_folded { t("Unfold all variations") } else { t("Fold all variations") }, "", heads.is_empty(), "foldall"),
            Item::Act(t("Delete variation"), "Ctrl+Y", main, "delvar"),
            Item::Act(t("Delete this move and the rest"), "Del", false, "delete"),
            Item::Act(t("Cut following moves"), "]", nd.children.is_empty(), "cutafter"),
            Item::Act(t("Cut previous moves"), "[", false, "cutbefore"),
            Item::Sep,
            Item::Act(t("Clear all comments and annotations"), "", false, "clear"),
            Item::Act(t("Remove all variations and comments"), "Ctrl+Shift+Y", false, "strip"),
            Item::Act(t("Undo"), "Ctrl+Z", self.ed.undo.is_empty(), "undo"),
            Item::Act(t("Redo"), "Ctrl+Shift+Z", self.ed.redo.is_empty(), "redo"),
        ];
        if nd.parent.is_none() { items.drain(0..4); }
        self.ed.menu = Some(MoveMenu { node: n, at, items });
    }

    /// Paints the menu: rows of buttons for the symbols (28 high, gaps of 3px), and ordinary items below them.
    pub(super) fn paint_move_menu(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(m) = self.ed.menu.clone() else { return };
        if m.node >= self.game.nodes.len() { self.ed.menu = None; return; }
        let pal = self.pal;
        let layer = crate::overflow::layer(egui::LayerId::new(egui::Order::Foreground, egui::Id::new("move-menu")));
        let p = ui.painter().clone().with_layer_id(layer);
        let f = gfx::font(13.0, 400);
        let kf = gfx::mono(11.5);
        let row_h = 3.0 + 28.0 + 3.0;
        // the items get lower when the menu would not fit into the window
        let count = m.items.iter().filter(|x| matches!(x, Item::Act(..))).count() as f32;
        let others: f32 = m.items.iter().map(|x| match x { Item::Act(..) => 0.0, Item::Row(..) => row_h, Item::Critical => 20.0 + row_h, Item::Sep => 11.0 }).sum();
        let item_h = (7.0 + 13.0f32 * 1.45 + 7.0).min((full.height() - 12.0 - 12.0 - others) / count.max(1.0)).max(19.0);
        let phases = CRITICAL.map(|c| t(c.1));
        let w = m.items.iter().map(|it| match it {
            Item::Act(l, k, _, _) => 10.0 + gfx::text_width(&p, l, f.clone()) + if k.is_empty() { 0.0 } else { 16.0 + gfx::text_width(&p, &keys(k.to_string()), kf.clone()) } + 10.0,
            Item::Row(v, _) => 8.0 + v.len() as f32 * 26.0 + (v.len() as f32 - 1.0) * 3.0,
            Item::Critical => 8.0 + phases.iter().map(|l| gfx::text_width(&p, l, gfx::font(12.5, 600)) + 16.0).sum::<f32>() + 6.0,
            Item::Sep => 0.0,
        }).fold(236.0f32 - 12.0, f32::max) + 12.0;
        let h: f32 = 12.0 + m.items.iter().map(|x| match x { Item::Act(..) => item_h, Item::Row(..) => row_h, Item::Critical => 20.0 + row_h, Item::Sep => 11.0 }).sum::<f32>();
        let x = m.at.x.min(full.right() - w - 8.0).max(full.left() + 4.0);
        let y0 = m.at.y.min(full.bottom() - h - 8.0).max(full.top() + 4.0);
        let r = Rect::from_min_size(Pos2::new(x, y0), Vec2::new(w, h));
        let back = ui.interact(full, egui::Id::new("move-menu-back"), egui::Sense::click());
        let mut close = (back.clicked() || back.secondary_clicked()) && !r.contains(back.interact_pointer_pos().unwrap_or(r.center())) || ui.ctx().input(|i| i.key_pressed(Key::Escape));
        gfx::shadow(&p, r, 8.0, pal.shadow_a);
        gfx::box_rect(&p, r, 8.0, if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg }, pal.line);
        let (nags, critical) = (self.game.node(m.node).nags.clone(), self.game.node(m.node).critical);
        let mut mark: Option<u8> = None;
        let mut act: Option<&'static str> = None;
        let mut nag: Option<(u8, &'static [u8])> = None;
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut y = r.top() + 6.0;
            for (i, it) in m.items.iter().enumerate() {
                match it {
                    Item::Sep => { gfx::hline(&p, r.left() + 1.0 + 5.0 + 4.0, r.right() - 1.0 - 5.0 - 4.0, y + 5.0, pal.line_soft); y += 11.0; }
                    Item::Row(v, group) => {
                        let inner_w = w - 12.0 - 8.0;
                        let cw = (inner_w - (v.len() as f32 - 1.0) * 3.0) / v.len() as f32;
                        let mut cx = r.left() + 6.0 + 4.0;
                        for &g in v {
                            let cr = Rect::from_min_size(Pos2::new(cx, y + 3.0), Vec2::new(cw, 28.0));
                            let resp = kit.hit(cr, ("chip", i, g), true);
                            let on = nags.contains(&g);
                            // a symbol that is set has the accent colour
                            let (bg, border) = if on { (pal.accent_soft, pal.accent_line) } else if resp.hovered() { (pal.panel2, pal.line) } else { (pal.panel2, Color32::TRANSPARENT) };
                            gfx::box_rect(&p, cr, 6.0, bg, border);
                            let sym = crate::chess::game::nag_symbol(g).unwrap_or("");
                            gfx::text_center(&p, cr.center(), sym, gfx::font(12.5, 700), pal.text);
                            if resp.clicked() { nag = Some((g, group)); }
                            cx += cw + 3.0;
                        }
                        y += row_h;
                    }
                    Item::Critical => {
                        gfx::text_vcenter(&p, r.left() + 6.0 + 4.0, y, 20.0, &t("Critical position"), gfx::font(12.0, 400), pal.muted);
                        y += 20.0;
                        let widths = phases.each_ref().map(|l| gfx::text_width(&p, l, gfx::font(12.5, 600)) + 16.0);
                        let more = (w - 12.0 - 8.0 - 6.0 - widths.iter().sum::<f32>()) / 3.0;
                        let mut cx = r.left() + 6.0 + 4.0;
                        for (k, label) in phases.iter().enumerate() {
                            let cr = Rect::from_min_size(Pos2::new(cx, y + 3.0), Vec2::new(widths[k] + more, 28.0));
                            let resp = kit.hit(cr, ("critical", k), true);
                            let c = super::critical_color(&pal, k as u8 + 1);
                            let border = if critical == k as u8 + 1 { c } else if resp.hovered() { pal.line } else { Color32::TRANSPARENT };
                            gfx::box_rect(&p, cr, 6.0, if critical == k as u8 + 1 { theme::with_alpha(c, 0.18) } else { pal.panel2 }, border);
                            gfx::text_center(&p, cr.center(), label, gfx::font(12.5, 600), c);
                            if resp.clicked() { mark = Some(k as u8 + 1); }
                            cx += widths[k] + more + 3.0;
                        }
                        y += row_h;
                    }
                    Item::Act(label, kbd, disabled, key) => {
                        let ir = Rect::from_min_size(Pos2::new(r.left() + 6.0, y), Vec2::new(w - 12.0, item_h));
                        let resp = kit.hit(ir, ("mitem", i), !*disabled);
                        let a = if *disabled { 0.4 } else { 1.0 };
                        if resp.hovered() && !*disabled { gfx::fill_rect(&p, ir, 4.0, pal.panel2); }
                        gfx::text_vcenter(&p, ir.left() + 10.0, ir.top(), item_h, label, f.clone(), theme::with_alpha(pal.text, a));
                        if !kbd.is_empty() { let kbd = &keys(kbd.to_string()); let kw = gfx::text_width(&p, kbd, kf.clone()); gfx::text_vcenter(&p, ir.right() - 10.0 - kw, ir.top(), item_h, kbd, kf.clone(), theme::with_alpha(pal.faint, a)); }
                        if resp.clicked() && !*disabled { act = Some(key); }
                        y += item_h;
                    }
                }
            }
        }
        self.svg = svg;
        let n = m.node;
        if let Some((v, group)) = nag { close = true; self.ed.menu = None; self.set_nag(n, v, group); }
        if let Some(k) = mark { close = true; self.ed.menu = None; self.set_critical(n, k); }
        if let Some(a) = act {
            close = true;
            self.ed.menu = None;
            match a {
                "comment" => self.edit_comment(n, false),
                "precomment" => self.edit_comment(n, true),
                "diagram" => self.toggle_diagram(n),
                "promote" => self.edit(|g| { g.promote(n); true }, None),
                "mainline" => self.edit(|g| { let mut guard = 0; while !g.is_mainline(n) && guard < 512 { g.promote(n); guard += 1; } true }, None),
                "delvar" => self.edit(|g| g.delete_variation(n), None),
                "delete" => self.edit(|g| { g.delete_from(n); true }, None),
                "cutafter" => self.edit(|g| g.cut_after(n), Some("Following moves cut")),
                "cutbefore" => self.edit(|g| g.cut_before(n), Some("Previous moves cut; the game now starts from this position")),
                "clear" => self.clear_annotations(),
                "strip" => self.edit(|g| { g.strip_all(); true }, Some("All variations and comments removed")),
                "undo" => self.undo(),
                "redo" => self.redo(),
                "quiz" => self.edit_quiz(n),
                "fold" => if let Some(h) = self.game.variation_start(n) { self.toggle_fold(h); },
                "foldall" => self.toggle_fold_all(),
                _ => {}
            }
        }
        if close { self.ed.menu = None; }
        let _ = Color32::TRANSPARENT;
    }

    // ------------------------------------------------------------------ keys for editing

    /// Returns true when the key was one of these.
    pub(super) fn edit_key(&mut self, k: Key, m: Modifiers) -> bool {
        if !self.can_edit() { return false; }
        let ctrl = m.ctrl || m.command;
        let n = self.game.current;
        let digit = |k: Key| -> Option<u8> { match k { Key::Num0 => Some(0), Key::Num1 => Some(1), Key::Num2 => Some(2), Key::Num3 => Some(3), Key::Num4 => Some(4),
            Key::Num5 => Some(5), Key::Num6 => Some(6), Key::Num7 => Some(7), Key::Num8 => Some(8), _ => None } };
        match (k, ctrl, m.shift, m.alt) {
            (Key::Z, true, false, false) => self.undo(),
            (Key::Z, true, true, false) => self.redo(),
            (Key::Y, true, true, false) => self.edit(|g| { g.strip_all(); true }, Some("All variations and comments removed")),
            (Key::Y, true, false, true) => self.edit(|g| { let had = g.nodes.iter().any(|x| !x.shapes.is_empty()); g.clear_shapes(); had }, Some("Arrows and colored squares deleted")),
            (Key::Y, true, false, false) => {
                if self.game.variation_start(n).is_none() { self.show_toast(&t("You are on the main line; there is no variation to delete"), false); }
                else { self.edit(|g| g.delete_variation(n), None); }
            }
            (Key::A, true, sh, false) => self.edit_comment(n, sh),
            (Key::Delete, false, false, false) if self.game.node(n).parent.is_some() => self.edit(|g| { g.delete_from(n); true }, None),
            (k, false, true, false) if digit(k).is_some_and(|d| d <= 6) => { let d = digit(k).unwrap(); self.set_nag(n, if d == 0 { 0 } else { MOVE_NAGS[d as usize - 1] }, &MOVE_NAGS); }
            (k, false, false, true) if digit(k).is_some() => { let d = digit(k).unwrap(); self.set_nag(n, if d == 0 { 0 } else { POS_NAGS[d as usize - 1] }, &POS_NAGS); }
            _ => return false,
        }
        true
    }

    /// Characters that arrive as text, because some keyboards need AltGr for them: [ ] ! ?
    pub(super) fn edit_text(&mut self, s: &str) {
        if !self.can_edit() { return; }
        let n = self.game.current;
        match s {
            "[" => self.edit(|g| g.cut_before(n), Some("Previous moves cut; the game now starts from this position")),
            "]" => self.edit(|g| g.cut_after(n), Some("Following moves cut")),
            "!" => self.set_nag(n, 1, &MOVE_NAGS),
            "?" => self.set_nag(n, 2, &MOVE_NAGS),
            _ => {}
        }
    }

    /// for test screenshots
    pub(super) fn board_center_hint(&self) -> Pos2 { Pos2::new(1080.0, 420.0) }
    pub(super) fn shot_new_move(&mut self) {
        self.game.back();
        let at = self.game.current;
        let kids: Vec<String> = self.game.node(at).children.iter().map(|&c| self.game.node(c).uci.clone()).collect();
        let pos = self.game.node(at).pos;
        if let Some(m) = pos.legal_moves().into_iter().find(|m| !kids.contains(&pos.to_uci(m))) { self.ed.new_move = Some(NewMoveAsk { at, mv: m }); }
    }

    // ------------------------------------------------------------------ other keys of the analysis screen

    /// Handles Backspace, T, F, M, Tab, Page Up/Down, Enter, Ctrl+Space, Ctrl+G and *. Returns true when the key was used.
    pub(super) fn more_key(&mut self, k: Key, m: Modifiers) -> bool {
        let ctrl = m.ctrl || m.command;
        match (k, ctrl, m.shift, m.alt) {
            (Key::Backspace, false, false, false) => self.step(false),
            (Key::T, false, false, false) => { let from = self.game.current; self.step(false); if self.game.current != from { self.ed.vary_at = Some(self.game.current); } }
            (Key::F, false, false, false) => self.flip(),
            (Key::M, false, false, false) => {
                // leave the variation and go back to where it started
                if let Some(v) = self.game.variation_start(self.game.current) { if let Some(p) = self.game.node(v).parent { self.board.cancel_anim(); self.game.go_to(p); self.changed(false); } }
            }
            (Key::Tab, false, sh, false) => {
                use super::SideTab::*;
                self.tab = match (self.tab, sh) { (Notation, false) => Tree, (Tree, false) => Info, (Info, false) => Notation, (Notation, true) => Info, (Tree, true) => Notation, (Info, true) => Tree };
            }
            (Key::Enter, false, false, false) if self.can_edit() => self.insert_best(false),
            (Key::Space, true, false, false) if self.can_edit() => self.insert_best(true),
            (Key::P, true, false, false) => self.print_game(),
            (Key::PageDown, false, false, false) => self.note_page = 1.0,
            (Key::PageUp, false, false, false) => self.note_page = -1.0,
            (Key::G, true, false, false) => { let n = self.game.pos().fullmove.to_string(); self.ed.num = Some(NumAsk { kind: "goto", text: n, black: false, focus: true }); }
            (Key::K, true, false, false) | (Key::Slash, false, false, false) => self.open_typed_move(),
            _ => return false,
        }
        true
    }

    /// Enter plays the engine's best move. Ctrl+Space adds its line (12 moves) as a variation with "score/depth".
    pub(super) fn insert_best(&mut self, whole: bool) {
        let top = self.lines.iter().flatten().next().cloned();
        let Some(top) = top.filter(|t| self.engine_on && !t.pv.is_empty()) else { self.show_toast(&t("Turn the engine on first (Alt+F2)"), false); return };
        let at = self.game.current;
        if !whole {
            if let Some(m) = self.game.pos().move_from_uci(&top.pv[0]) { let _ = self.play_move(m, false); }
            return;
        }
        self.snapshot();
        let mut n = at;
        for u in top.pv.iter().take(12) { match self.game.play_uci(u, n) { Some(c) => n = c, None => break } }
        // the line can run along the game for a while, and a comment there stays
        let nd = self.game.node_mut(n);
        if n != at && nd.comment.is_empty() { nd.comment = format!("{}/{}", crate::engine::format_score(top.cp, top.mate), top.depth.unwrap_or(0)); }
        self.game.go_to(at);
        self.changed(true);
        self.show_toast(&t("Engine line added"), false);
    }

    /// '*' plays through the game from here, or from the start when the last move is shown, with one move every 1.3
    /// s. Any key stops it.
    pub(super) fn toggle_autoplay(&mut self) {
        if self.ed.autoplay.take().is_some() { return; }
        if self.game.cur().children.is_empty() { let r = self.game.root; self.go_to(r); }
        self.ed.autoplay = Some(std::time::Instant::now());
        self.show_toast(&t("Autoplay: press any key to stop"), false);
    }

    pub(super) fn autoplay_tick(&mut self, ctx: &egui::Context) {
        let Some(at) = self.ed.autoplay else { return };
        if self.game.cur().children.is_empty() { self.ed.autoplay = None; return; }
        if at.elapsed().as_millis() >= 1300 { self.ed.autoplay = Some(std::time::Instant::now()); self.step(true); }
        ctx.request_repaint_after(std::time::Duration::from_millis(100));
    }

    /// Starts a Chess960 game from the number of its start position (Scharnagl numbering, 518 = the normal one).
    pub(super) fn new_chess960(&mut self, n: u32) {
        let fen = chess960_fen(n);
        if let Ok(mut g) = Game::new(&fen, true) {
            g.set_header("Event", &format!("Chess960 #{n}"));
            if !self.tab_for_open() { return; }
            self.db.cur = None;
            self.undo_for_new_game();
            self.abort_run(); self.rev = Default::default(); self.blunders.clear(); self.bc = None; self.report = None;
            self.game = g; self.cm.reset(); self.forget_searches(); self.last_sound_node = None; self.board.cancel_anim(); self.changed(true);
            self.view = super::View::Analysis;
            self.show_toast(&tv("Chess960 start position {n}", &[("n", &n.to_string())]), false);
        }
    }

    pub(super) fn ask_chess960(&mut self) { self.ed.num = Some(NumAsk { kind: "960", text: "518".into(), black: false, focus: true }); }

    pub(super) fn open_typed_move(&mut self) { if self.board_can_move() { self.ed.typed = Some(TypedAsk { text: String::new(), focus: true }); } }

    /// The dialog for typing a move: SAN with English piece letters or those of the interface language, or UCI. Enter
    /// plays it.
    pub(super) fn typed_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.ed.typed.clone() else { return };
        // the game can end on time while the box is open
        if !self.board_can_move() { self.ed.typed = None; return; }
        let pal = self.pal;
        let pos = *self.game.pos();
        let letters = crate::i18n::piece_letters();
        let parsed = crate::chess::typed::parse_typed(&pos, &d.text, &letters);
        let note = match (&parsed, d.text.trim().is_empty()) {
            (_, true) => t("For example e4, Nf3, O-O or e2e4"),
            (Ok(m), _) => local_san(&pos.to_san(m)),
            (Err(c), _) if c.is_empty() => t("No legal move matches"),
            (Err(c), _) => tv("Which one: {moves}", &[("moves", &c.iter().map(|x| local_san(x)).collect::<Vec<_>>().join(", "))]),
        };
        let field_h = 18.0 + 5.0 + 36.0;
        let body_h = field_h + 8.0 + 18.0;
        let buttons = [t("Cancel"), t("Play")];
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "typed", &t("Type a move"), 380.0, body_h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let side = if pos.turn == crate::chess::position::Color::W { t("White to move") } else { t("Black to move") };
        gfx::text_in_line(&p, body.left(), body.top(), 18.0, &side, gfx::font(12.5, 500), pal.muted);
        let ir = Rect::from_min_size(Pos2::new(body.left(), body.top() + 23.0), Vec2::new(body.width(), 36.0));
        gfx::box_rect(&p, ir, 6.0, pal.well, pal.line);
        let mut enter = false;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(ir.shrink2(Vec2::new(11.0, 8.0))));
            let te = egui::TextEdit::singleline(&mut d.text).id(egui::Id::new("typed-field")).frame(egui::Frame::NONE).margin(egui::Margin::ZERO)
                .font(gfx::font(15.0, 500)).text_color(pal.text).char_limit(12).desired_width(ir.width() - 22.0);
            let resp = cui.add_sized(ir.shrink2(Vec2::new(11.0, 8.0)).size(), te);
            if d.focus { resp.request_focus(); d.focus = false; }
            if resp.lost_focus() && ui.ctx().input(|i| i.key_pressed(Key::Enter)) { enter = true; }
        }
        let ok = parsed.is_ok();
        gfx::text_in_line(&p, body.left(), ir.bottom() + 8.0, 18.0, &note, gfx::font(13.0, if ok { 600 } else { 400 }), if ok || d.text.trim().is_empty() { pal.muted } else { pal.mistake });
        if close || clicked == Some(0) { self.ed.typed = None; return; }
        if clicked == Some(1) || enter {
            // the last letter and Enter can come in one frame, and then `parsed` is about the text without that letter
            let Ok(m) = crate::chess::typed::parse_typed(&pos, &d.text, &letters) else { d.focus = true; self.ed.typed = Some(d); return };
            self.ed.typed = None;
            let c = ui.ctx().clone();
            if !self.in_analysis() { self.mode_user_move(&c, m, false); } else if self.play_move(m, false) { self.blunder_check(&c); }
            return;
        }
        self.ed.typed = Some(d);
    }

    /// The dialog that asks for a number
    pub(super) fn num_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.ed.num.clone() else { return };
        let pal = self.pal;
        let goto = d.kind == "goto";
        let title = if goto { t("Go to move") } else { t("Chess960 start position") };
        let field_h = 18.0 + 5.0 + 36.0;
        let body_h = if goto { field_h * 2.0 + 14.0 } else { field_h };
        let buttons = [t("Cancel"), if goto { t("Go") } else { t("Start") }];
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "num", &title, 420.0, body_h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let label = if goto { t("Move number") } else { t("Number (0–959, 518 is the standard position)") };
        gfx::text_in_line(&p, body.left(), body.top(), 18.0, &label, gfx::font(12.5, 500), pal.muted);
        let ir = Rect::from_min_size(Pos2::new(body.left(), body.top() + 23.0), Vec2::new(body.width(), 36.0));
        gfx::box_rect(&p, ir, 6.0, pal.well, pal.line);
        let mut enter = false;
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(ir.shrink2(Vec2::new(11.0, 8.0))));
            let te = egui::TextEdit::singleline(&mut d.text).id(egui::Id::new("num-field")).frame(egui::Frame::NONE).margin(egui::Margin::ZERO)
                .font(gfx::font(14.0, 400)).text_color(pal.text).char_limit(4).desired_width(ir.width() - 22.0);
            let resp = cui.add_sized(ir.shrink2(Vec2::new(11.0, 8.0)).size(), te);
            if d.focus { resp.request_focus(); d.focus = false; select_all(ui.ctx(), resp.id, &d.text); }
            if resp.lost_focus() && ui.ctx().input(|i| i.key_pressed(Key::Enter)) { enter = true; }
            d.text.retain(|c| c.is_ascii_digit());
            if goto {
                let y = body.top() + field_h + 14.0;
                gfx::text_in_line(&p, body.left(), y, 18.0, &t("Color"), gfx::font(12.5, 500), pal.muted);
                let opts = [t("White’s move"), t("Black’s move")];
                let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
                let w = (body.width() - 4.0 - 2.0) / 2.0;
                let sr = Rect::from_min_size(Pos2::new(body.left(), y + 23.0), Vec2::new(body.width(), 34.0));
                gfx::fill_rect(&p, sr, 6.0, pal.well);
                for (i, o) in opts.iter().enumerate() {
                    let br = Rect::from_min_size(Pos2::new(sr.left() + 2.0 + i as f32 * (w + 2.0), sr.top() + 2.0), Vec2::new(w, 30.0));
                    let r = kit.hit(br, ("num-col", i), true);
                    let on = d.black == (i == 1);
                    super::form::seg_btn_bg(&p, &pal, br, on, r.hovered());
                    gfx::text_center(&p, br.center(), o, gfx::font(13.0, if on { 600 } else { 400 }), if on { pal.text } else { pal.muted });
                    if r.clicked() { d.black = i == 1; }
                }
            }
        }
        self.svg = svg;
        if clicked == Some(1) || enter {
            let n: Option<u32> = d.text.parse().ok();
            if goto {
                match n.and_then(|n| self.game.find_move(n.max(1), !d.black)) {
                    Some(id) => { self.ed.num = None; self.board.cancel_anim(); self.game.go_to(id); self.changed(false); }
                    None => { self.show_toast(&t("The main line has no such move"), true); self.ed.num = Some(d); }
                }
            } else if let Some(n) = n.filter(|&n| n <= 959) { self.ed.num = None; self.new_chess960(n); } else { self.ed.num = Some(d); }
            return;
        }
        if close || clicked == Some(0) { self.ed.num = None; } else { self.ed.num = Some(d); }
    }
}

/// The FEN of Chess960 start position n (0–959), with the files of the rooks as castling letters (Shredder-FEN)
pub fn chess960_fen(n: u32) -> String {
    let mut k = (n % 960) as usize;
    let mut r: [Option<char>; 8] = [None; 8];
    let free = |r: &[Option<char>; 8]| (0..8).filter(|&i| r[i].is_none()).collect::<Vec<usize>>();
    r[(k % 4) * 2 + 1] = Some('B'); k /= 4;
    r[(k % 4) * 2] = Some('B'); k /= 4;
    let f = free(&r); r[f[k % 6]] = Some('Q'); k /= 6;
    const KN: [(usize, usize); 10] = [(0, 1), (0, 2), (0, 3), (0, 4), (1, 2), (1, 3), (1, 4), (2, 3), (2, 4), (3, 4)];
    let f1 = free(&r); r[f1[KN[k].0]] = Some('N'); r[f1[KN[k].1]] = Some('N');
    let f2 = free(&r); r[f2[0]] = Some('R'); r[f2[1]] = Some('K'); r[f2[2]] = Some('R');
    let back: String = r.iter().map(|c| c.unwrap()).collect();
    let files: String = [f2[2], f2[0]].iter().map(|&i| (b'A' + i as u8) as char).collect();
    format!("{}/pppppppp/8/8/8/8/PPPPPPPP/{back} w {files}{} - 0 1", back.to_lowercase(), files.to_lowercase())
}

#[cfg(test)]
mod tests {
    /// Every new move is an undo step of its own, so undoing does not take the moves after an edit with it.
    #[test]
    fn undo_takes_back_one_thing_at_a_time() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.reset_board();
        let mv = |a: &mut crate::app::RsApp, san: &str| { let m = a.game.pos().move_from_san(san).unwrap(); a.play_move(m, false); };
        mv(&mut a, "e4");
        let e4 = a.game.current;
        a.game.node_mut(e4).comment = "mine".into();
        a.add_comment(e4, "Best by test.");
        a.add_comment(e4, "Best by test.");
        assert_eq!(a.game.node(e4).comment, "mine Best by test.");
        mv(&mut a, "e5");
        a.step(false);
        mv(&mut a, "e5"); // the move is there already, so this is no step
        a.step(false);
        let m = a.game.pos().move_from_san("c5").unwrap();
        a.add_move_how(m, super::AddHow::Variation, false);
        assert_eq!(a.game.node(e4).children.len(), 2);
        a.undo();
        assert_eq!(a.game.node(e4).children.len(), 1);
        a.undo();
        assert_eq!((a.game.node(e4).children.len(), a.game.node(e4).comment.as_str()), (0, "mine Best by test."));
        a.undo();
        assert_eq!(a.game.node(e4).comment, "mine");
        a.quit_mode_engines();
    }

    #[test]
    fn chess960_numbers() {
        assert_eq!(super::chess960_fen(518), "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w HAha - 0 1");
        assert_eq!(super::chess960_fen(0), "bbqnnrkr/pppppppp/8/8/8/8/PPPPPPPP/BBQNNRKR w HFhf - 0 1");
    }

    /// The evaluation of an engine line was written over a comment of the user where the line left the game.
    #[test]
    fn an_engine_line_keeps_the_comments_of_the_game() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.load_pgn_text("1. e4 e5 {mine} 2. Nf3 Nc6 *");
        let r = a.game.root;
        a.game.go_to(r);
        a.engine_on = true;
        let mut l = crate::engine::Info { cp: Some(30), depth: Some(20), ..Default::default() };
        l.pv = ["e2e4", "e7e5", "f1c4", "g8f6"].map(String::from).to_vec();
        a.lines = vec![Some(l)];
        a.insert_best(true);
        let pgn = crate::chess::pgn::write_pgn(&a.game, true, true).replace('\n', " ");
        assert!(pgn.contains("{mine}") && pgn.contains("Nf6 {+0.30/20}"), "{pgn}");
        a.engine_on = false;
        drop(a);
    }

    /// Every annotation is a step of its own, comes back with redo, and is still there after the game was written and read.
    #[test]
    fn annotations_are_undone_one_by_one_and_survive_the_file() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        use crate::chess::game::{MOVE_NAGS, POS_NAGS};
        a.reset_board();
        a.ed.undo.clear();
        assert!(a.load_pgn_text("1. e4 e5 (1... c5 2. Nf3 (2. Nc3 {closed}) 2... d6) 2. Nf3 *"));
        let e4 = a.game.mainline()[0];
        let text = |a: &crate::app::RsApp| crate::chess::pgn::write_pgn(&a.game, true, true);
        let plain = text(&a);
        a.add_comment(e4, "king's pawn");
        let commented = text(&a);
        a.set_nag(e4, 1, &MOVE_NAGS);
        a.set_nag(e4, 14, &POS_NAGS);
        assert_eq!(a.game.node(e4).nags, [1, 14]);
        let steps = a.ed.undo.len();
        a.set_nag(e4, 0, &[2]); // nothing to clear: no step
        assert_eq!(a.ed.undo.len(), steps);
        let full = text(&a);
        a.undo();
        a.undo();
        assert_eq!(text(&a), commented, "the symbols go, the comment stays");
        a.undo();
        assert_eq!(text(&a), plain);
        for _ in 0..3 { a.redo(); }
        assert_eq!(text(&a), full);
        assert_eq!(text(&a), crate::chess::pgn::write_pgn(&crate::chess::pgn::parse_game(&full).unwrap(), true, true));
        // a critical position: one kind at a time, the same again takes it off, and it stays with its variation
        let nc3 = a.game.nodes.iter().position(|n| n.san == "Nc3").unwrap();
        a.set_critical(nc3, 1);
        a.set_critical(nc3, 3);
        assert!(text(&a).replace('\n', " ").contains("2. Nc3 {closed [%crit endgame]}"), "{}", text(&a));
        assert_eq!(crate::chess::pgn::parse_game(&text(&a)).unwrap().nodes.iter().find(|n| n.san == "Nc3").unwrap().critical, 3);
        a.set_critical(nc3, 3);
        assert_eq!(text(&a), full);
        for _ in 0..3 { a.undo(); }
        assert_eq!(text(&a), full);
        // a change after an undo ends the redo
        a.undo();
        a.set_nag(e4, 3, &MOVE_NAGS);
        assert!(a.ed.redo.is_empty());
        // a reset is a step too, in both directions
        a.reset_board();
        a.undo();
        assert_eq!(a.game.node(e4).nags, [3]);
        a.redo();
        assert!(a.game.mainline().is_empty());
    }
}

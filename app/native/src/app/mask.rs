// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The search mask of the game list (Ctrl+F): game data, material, pawn structure, placement of pieces, annotations
//! and moves. The filter itself runs in the C++ core (rsdb "filter"), and crate::pattern makes its arguments.

use std::collections::BTreeSet;

use egui::{Color32, Key, Pos2, Rect, Vec2};

use super::RsApp;
use crate::chess::game::CRITICAL;
use crate::gfx;
use crate::i18n::{t, tn, tv};
use crate::pattern::{self as pat, Mask, MoveQuery, Pattern, SavedSearch};
use crate::theme::{self, Palette};
use crate::widgets::Kit;

const TABS: [&str; 6] = ["Game data", "Material", "Pawn structure", "Pieces", "Annotations and moves", "Position query"];
const QUERY_HELP: &str = "https://github.com/Revengesuzuki/rsBase/blob/main/engine/docs/QUERY.md";
/// The list has to fit into its drop-down.
pub const MAX_SAVED: usize = 20;
const LINE: f32 = 13.5 * 1.45;
const HINT: f32 = 12.0 * 1.45;

/// The fields of the dialog, as they were typed. They are checked when Search is pressed.
#[derive(Clone)]
pub struct MaskForm {
    tab: usize,
    white: String, black: String, any: bool, event: String, elo: String, elo2: String, elo_both: bool, mv1: String, mv2: String,
    y1: String, y2: String, e1: String, e2: String, medal: String, speeds: [bool; 6], use_pos: bool,
    mat: [[String; 5]; 2],
    pawns: [char; 64], pexact: bool, preset: Option<usize>,
    pcs: [char; 64], brush: char,
    rev: bool, hold: String,
    text: String, nags: BTreeSet<u8>, critical: [bool; 3], man_color: char, man_piece: char, man_sq: String, sac: u32, theme: String, tside: String, beauty: u32,
    /// the position query, the text that the core was asked about last, and what is wrong with it
    query: String, query_sent: String, query_err: String,
    /// the names of the saved searches, the one that was picked last, and the name typed for a new one
    saved: Vec<String>, picked: String, naming: Option<String>, naming_shown: bool,
    /// the name that is typed is a new one for the picked search
    renaming: bool,
    /// the search goes through all databases, not through the open one
    all: bool,
    /// the open drop-down (key of the field, its box)
    open: Option<(&'static str, Rect)>,
    scroll: f32,
    content_h: f32,
    focus: bool,
    /// the fields when the dialog opened, and when it was asked to close, see close_with_text
    before: String, leave: String,
}

impl MaskForm {
    fn new(m: Option<&Mask>, pt: Option<&Pattern>, mq: Option<&MoveQuery>, pos: bool) -> Self {
        let d = Mask::default();
        let m = m.unwrap_or(&d);
        let num = |v: u32| if v > 0 { v.to_string() } else { String::new() };
        let dp = Pattern::default();
        let p = pt.unwrap_or(&dp);
        let dq = MoveQuery::default();
        let q = mq.unwrap_or(&dq);
        let mut mat: [[String; 5]; 2] = Default::default();
        if !p.mat.is_empty() { for (i, f) in p.mat.split(',').enumerate().take(10) { mat[i / 5][i % 5] = f.to_string(); } }
        let man_piece = q.man.chars().next().map(|c| c.to_ascii_uppercase()).unwrap_or('N');
        let man_color = if q.man.chars().next().is_some_and(|c| c.is_ascii_lowercase()) { 'b' } else { 'w' };
        let tab = if !p.pcs.is_empty() { 3 } else if !p.pawns.is_empty() && p.mat.is_empty() { 2 } else if !p.mat.is_empty() { 1 } else if !q.query.is_empty() && *q == (MoveQuery { query: q.query.clone(), ..Default::default() }) { 5 } else if mq.is_some() { 4 } else { 0 };
        MaskForm {
            tab,
            white: m.white.clone(), black: m.black.clone(), any: m.any_color, event: m.event.clone(), elo: num(m.elo_min), elo2: num(m.elo_max), elo_both: m.elo_both, mv1: num(m.moves_from), mv2: num(m.moves_to),
            y1: num(m.year_from), y2: num(m.year_to), e1: m.eco_from.clone(), e2: m.eco_to.clone(), medal: m.medal.clone(),
            speeds: std::array::from_fn(|i| m.speeds.iter().any(|s| s == pat::SPEEDS[i].0)), use_pos: pos,
            mat,
            pawns: if p.pawns.is_empty() { [' '; 64] } else { pat::parse_pawns(&p.pawns).unwrap_or([' '; 64]) }, pexact: p.pexact, preset: None,
            pcs: if p.pcs.is_empty() { [' '; 64] } else { pat::parse_pieces(&p.pcs).unwrap_or([' '; 64]) }, brush: 'N',
            rev: p.rev, hold: if p.hold > 1 { p.hold.to_string() } else { String::new() },
            text: q.text.clone(), nags: q.nags.iter().copied().collect(), critical: std::array::from_fn(|i| q.critical.iter().any(|x| x == CRITICAL[i].0)), man_color, man_piece,
            man_sq: q.man.chars().skip(1).collect::<String>().replace('-', " "), sac: q.sac, theme: q.theme.clone(), tside: q.tside.clone(), beauty: q.beauty,
            query: q.query.clone(), query_sent: String::new(), query_err: String::new(),
            saved: vec![], picked: String::new(), naming: None, naming_shown: false, renaming: false, all: false,
            open: None, scroll: 0.0, content_h: 640.0, focus: true, before: String::new(), leave: String::new(),
        }
    }

    /// The fields as one text, to see whether they were changed
    fn typed(&self) -> String {
        let board = |b: &[char; 64]| b.iter().collect::<String>();
        format!("{:?}", ((&self.white, &self.black, self.any, &self.event, &self.elo, &self.elo2, self.elo_both, &self.mv1, &self.mv2), (&self.y1, &self.y2, &self.e1, &self.e2, &self.medal, self.speeds, self.use_pos),
            (&self.mat, board(&self.pawns), self.pexact, board(&self.pcs), self.rev, &self.hold), (&self.text, (&self.nags, self.critical), self.man_color, self.man_piece, &self.man_sq, self.sac, &self.theme, &self.tside, self.beauty, &self.query)))
    }

    fn reset(&mut self) {
        let tab = self.tab;
        self.fill(&SavedSearch::default());
        self.tab = tab;
        self.picked.clear();
    }

    /// Puts a saved search into the fields
    fn fill(&mut self, s: &SavedSearch) {
        let (saved, before) = (std::mem::take(&mut self.saved), std::mem::take(&mut self.before));
        *self = MaskForm { saved, before, all: self.all, picked: s.name.clone(), focus: false, content_h: self.content_h,
            ..MaskForm::new(s.mask.as_ref(), s.pattern.as_ref(), s.moves.as_ref(), s.position) };
    }

    /// The options of a drop-down: (value, label)
    fn options(&self, key: &str) -> Vec<(String, String)> {
        match key {
            "saved" => self.saved.iter().map(|n| (n.clone(), n.clone())).collect(),
            "medal" => [("".to_string(), t("Any game")), ("any".into(), t("Games with a medal"))].into_iter()
                .chain(pat::MEDALS.iter().map(|m| (m.0.to_string(), t(m.1)))).collect(),
            "preset" => pat::PAWN_PRESETS.iter().enumerate().map(|(i, x)| (i.to_string(), t(x.0))).collect(),
            "mancolor" => vec![("w".into(), t("White")), ("b".into(), t("Black"))],
            "manpiece" => [('N', "Knight"), ('B', "Bishop"), ('R', "Rook"), ('Q', "Queen"), ('K', "King"), ('P', "Pawn")].iter().map(|(v, l)| (v.to_string(), t(l))).collect(),
            "sac" => [("".to_string(), t("Any game"))].into_iter().chain(pat::SACRIFICES.iter().map(|x| (x.0.to_string(), t(x.1)))).collect(),
            "theme" => [("".to_string(), t("Any game"))].into_iter().chain(pat::THEMES.iter().map(|x| (x.0.to_string(), t(x.1)))).collect(),
            "tside" => vec![("".into(), t("Either side")), ("w".into(), t("White")), ("b".into(), t("Black"))],
            "beauty" => [("".to_string(), t("Any game"))].into_iter().chain(pat::BEAUTY.iter().map(|x| (x.0.to_string(), t(x.1)))).collect(),
            _ => vec![],
        }
    }

    fn value(&self, key: &str) -> String {
        match key {
            "saved" => self.picked.clone(),
            "medal" => self.medal.clone(),
            "preset" => self.preset.map(|i| i.to_string()).unwrap_or_default(),
            "mancolor" => self.man_color.to_string(),
            "manpiece" => self.man_piece.to_string(),
            "sac" => if self.sac > 0 { self.sac.to_string() } else { String::new() },
            "theme" => self.theme.clone(),
            "tside" => self.tside.clone(),
            "beauty" => if self.beauty > 0 { self.beauty.to_string() } else { String::new() },
            _ => String::new(),
        }
    }

    fn set(&mut self, key: &str, v: &str) {
        match key {
            "medal" => self.medal = v.to_string(),
            "preset" => if let Some(i) = v.parse::<usize>().ok().filter(|&i| i < pat::PAWN_PRESETS.len()) {
                self.preset = Some(i);
                if let Some(m) = pat::parse_pawns(pat::PAWN_PRESETS[i].1) { self.pawns = m; }
                self.pexact = false;
            },
            "mancolor" => self.man_color = v.chars().next().unwrap_or('w'),
            "manpiece" => self.man_piece = v.chars().next().unwrap_or('N'),
            "sac" => self.sac = v.parse().unwrap_or(0),
            "theme" => self.theme = v.to_string(),
            "tside" => self.tside = v.to_string(),
            "beauty" => self.beauty = v.parse().unwrap_or(0),
            _ => {}
        }
    }

    fn label_of(&self, key: &str) -> String {
        let v = self.value(key);
        if key == "saved" && v.is_empty() { return t("Saved searches…"); }
        if key == "preset" && v.is_empty() { return t("Typical structures…"); }
        self.options(key).into_iter().find(|o| o.0 == v).map(|o| o.1).unwrap_or_default()
    }
}

/// What the database view should do after the dialog was drawn
enum Out { None, Close, Apply }

// ---------------------------------------------------------------- small controls

pub(super) struct Ctx<'a, 'b> { pub(super) kit: &'a mut Kit<'b>, pub(super) p: egui::Painter, pub(super) pal: Palette, pub(super) enter: bool, pub(super) wants_kb: bool }

impl Ctx<'_, '_> {
    /// a label
    pub(super) fn label(&self, x: f32, y: f32, text: &str) { gfx::text_in_line(&self.p, x, y, 18.0, text, gfx::font(12.5, 500), self.pal.muted); }

    /// A text field: 32 high, with a thin border that changes when the mouse is over it and when it has the focus
    pub(super) fn input(&mut self, r: Rect, id: &str, v: &mut String, hint: &str, limit: usize, center: bool, focus: bool) {
        let pal = self.pal;
        let eid = egui::Id::new(("mask-in", id));
        let has_focus = self.kit.ui.ctx().memory(|m| m.has_focus(eid));
        let hovered = self.kit.ui.rect_contains_pointer(r);
        if has_focus { gfx::box_rect(&self.p, r.expand(3.0), 9.0, Color32::TRANSPARENT, Color32::TRANSPARENT); self.p.rect_stroke(r.expand(1.5), 7.5, egui::Stroke::new(3.0, theme::with_alpha(pal.accent, 0.22)), egui::StrokeKind::Middle); }
        gfx::box_rect(&self.p, r, 6.0, pal.well, if has_focus { pal.accent } else if hovered { pal.line } else { pal.line_soft });
        let pad = if center { 5.0 } else { 11.0 };
        let er = Rect::from_min_max(Pos2::new(r.left() + pad, r.top() + 6.0), Pos2::new(r.right() - pad, r.bottom() - 6.0));
        let mut cui = self.kit.ui.new_child(egui::UiBuilder::new().max_rect(er));
        let mut te = egui::TextEdit::singleline(v).id(eid).frame(egui::Frame::NONE).margin(egui::Margin::ZERO).font(gfx::font(14.0, 400))
            .text_color(pal.text).hint_text(egui::RichText::new(hint).color(pal.faint)).desired_width(er.width()).char_limit(limit);
        if center { te = te.horizontal_align(egui::Align::Center); }
        let resp = cui.add_sized(er.size(), te);
        if focus { resp.request_focus(); }
        if resp.lost_focus() && cui.ctx().input(|i| i.key_pressed(Key::Enter)) { self.enter = true; }
        if has_focus { self.wants_kb = true; }
    }

    /// a label with a text field below it, 55 high in all
    pub(super) fn field_input(&mut self, x: f32, y: f32, w: f32, label: &str, id: &str, v: &mut String, hint: &str, limit: usize, focus: bool) -> f32 {
        self.label(x, y, label);
        self.input(Rect::from_min_size(Pos2::new(x, y + 23.0), Vec2::new(w, 32.0)), id, v, hint, limit, false, focus);
        55.0
    }

    /// A check box of 15px with a gap of 8 and a label that wraps within w. Returns the height.
    pub(super) fn check(&mut self, x: f32, y: f32, w: f32, id: &str, on: &mut bool, text: &str) -> f32 {
        let pal = self.pal;
        let g = gfx::galley_lines(&self.p, text, gfx::font(13.5, 400), pal.text, (w - 23.0).max(20.0), LINE);
        let tw = g.rows.iter().map(|r| r.rect().width()).fold(0.0, f32::max);
        let h = (g.rows.len() as f32 * LINE).max(17.0);
        let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(23.0 + tw, h));
        let resp = self.kit.hit(r, ("mask-chk", id), true);
        let bx = Rect::from_min_size(Pos2::new(x, y + 2.0), Vec2::splat(15.0));
        if *on { gfx::fill_rect(&self.p, bx, 3.0, pal.accent); self.kit.icon("check", bx.center(), 13.0, pal.accent_ink); }
        else { gfx::box_rect(&self.p, bx, 3.0, pal.panel, if resp.hovered() { pal.muted } else { pal.faint }); }
        gfx::paint_lines(&self.p, x + 23.0, y, LINE, 13.5, g, pal.text);
        if resp.clicked() { *on = !*on; }
        h
    }

    /// width of a check box whose label has one line
    pub(super) fn check_w(&self, text: &str) -> f32 { 23.0 + gfx::text_width(&self.p, text, gfx::font(13.5, 400)) }

    /// A drop-down with the chosen option and an arrow at the right. Returns true when it was clicked.
    pub(super) fn select(&mut self, r: Rect, id: &str, label: &str, open: bool) -> bool {
        let pal = self.pal;
        let resp = self.kit.hit(r, ("mask-sel", self.p.layer_id(), id), true);
        gfx::box_rect(&self.p, r, 6.0, pal.well, if open { pal.accent } else if resp.hovered() { pal.line } else { pal.line_soft });
        let s = gfx::ellipsize(&self.p, label, &gfx::font(14.0, 400), r.width() - 11.0 - 30.0);
        gfx::text_in_line(&self.p, r.left() + 11.0, r.top(), 32.0, &s, gfx::font(14.0, 400), pal.text);
        self.kit.icon("caret", Pos2::new(r.right() - 10.0 - 6.0, r.center().y), 14.0, pal.muted);
        resp.clicked()
    }

    /// the natural width of a drop-down: the widest option, the padding and the border
    pub(super) fn select_w(&self, opts: &[(String, String)]) -> f32 {
        opts.iter().map(|o| gfx::text_width(&self.p, &o.1, gfx::font(14.0, 400))).fold(0.0, f32::max).ceil() + 10.0 + 30.0 + 2.0
    }

    /// the width of a small button without a border
    pub(super) fn ghost_w(&self, label: &str) -> f32 { (gfx::text_width(&self.p, label, gfx::font(12.5, 500)) + 22.0).ceil() }
    pub(super) fn ghost(&mut self, x: f32, y: f32, id: &str, label: &str) -> bool {
        let pal = self.pal;
        let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(self.ghost_w(label), 28.0));
        let resp = self.kit.hit(r, ("mask-ghost", id), true);
        if resp.hovered() { gfx::fill_rect(&self.p, r, 6.0, pal.panel2); }
        gfx::text_in_line(&self.p, x + 11.0, y, 28.0, label, gfx::font(12.5, 500), if resp.hovered() { pal.text } else { pal.muted });
        resp.clicked()
    }

    /// A row of such buttons that wraps, with gaps of 6. Returns (index of the clicked one, height).
    pub(super) fn ghost_row(&mut self, x: f32, y: f32, w: f32, id: &str, labels: &[String]) -> (Option<usize>, f32) {
        let mut cx = x;
        let mut cy = y;
        let mut out = None;
        for (i, l) in labels.iter().enumerate() {
            let bw = self.ghost_w(l);
            if cx > x && cx + bw > x + w { cx = x; cy += 28.0 + 6.0; }
            if self.ghost(cx, cy, &format!("{id}{i}"), l) { out = Some(i); }
            cx += bw + 6.0;
        }
        (out, cy + 28.0 - y)
    }

    /// A paragraph of muted text with 12px and margins of 12px above and below. Returns the height.
    pub(super) fn para(&self, x: f32, y: f32, w: f32, text: &str) -> f32 {
        let g = gfx::galley_lines(&self.p, text, gfx::font(12.0, 400), self.pal.muted, w, HINT);
        let h = g.rows.len() as f32 * HINT;
        gfx::paint_lines(&self.p, x, y + 12.0, HINT, 12.0, g, self.pal.muted);
        12.0 + h + 12.0
    }

    /// A hint of 12px in a faint colour, without margins
    pub(super) fn hint(&self, x: f32, y: f32, w: f32, text: &str) -> f32 {
        let g = gfx::galley_lines(&self.p, text, gfx::font(12.0, 400), self.pal.faint, w, HINT);
        let h = g.rows.len() as f32 * HINT;
        gfx::paint_lines(&self.p, x, y, HINT, 12.0, g, self.pal.faint);
        h
    }

    /// A button that stays pressed: at least 38 wide, in the accent colour while it is on
    pub(super) fn toggle(&mut self, r: Rect, id: &str, text: &str, on: bool, tip: &str) -> bool {
        let pal = self.pal;
        let resp = self.kit.hit(r, ("mask-tg", id), true);
        if on { gfx::fill_rect(&self.p, r, 4.0, pal.accent_soft); } else if resp.hovered() { gfx::fill_rect(&self.p, r, 4.0, pal.panel2); }
        gfx::text_center(&self.p, r.center(), text, gfx::font(14.0, if on { 600 } else { 400 }), if on || resp.hovered() { pal.text } else { pal.muted });
        let c = resp.clicked();
        if !tip.is_empty() { resp.on_hover_text(tip); }
        c
    }
}

/// A picture of a piece at r, from the piece set in use
pub(super) fn piece(kit: &mut Kit, style: &str, pc: char, r: Rect) {
    let ctx = kit.ui.ctx().clone();
    let st = style.to_string();
    if let Some(tex) = kit.svg.get(&ctx, &format!("pc-{style}-{pc}"), move || crate::pieces::markup(pc as u8, &st), r.size()) {
        gfx::paint_texture(&kit.ui.painter().clone(), &tex, r, Color32::WHITE);
    }
}

/// The mark on a square: a disc with × (no white or no black pawn) or a ring (no pawn, or an empty square)
fn pb_mark(p: &egui::Painter, c: Pos2, m: char, small: bool) {
    match m {
        'X' | 'x' => {
            let (fill, ink, ring) = if m == 'X' { (theme::rgb(0xf4, 0xf4, 0xf0), theme::rgb(0x22, 0x22, 0x22), theme::rgba(0, 0, 0, 0.45)) } else { (theme::rgb(0x1d, 0x1e, 0x1d), theme::rgb(0xee, 0xee, 0xee), theme::rgba(255, 255, 255, 0.35)) };
            p.circle_filled(c, 9.0, fill);
            p.circle_stroke(c, 9.5, egui::Stroke::new(1.0, ring));
            gfx::text_center(p, c, "×", gfx::font(13.0, 700), ink);
        }
        _ => { let r = if small { 6.0 } else { 7.0 }; p.circle_stroke(c, r - 1.0, egui::Stroke::new(2.0, theme::rgb(0x2a, 0x2b, 0x2a))); }
    }
}

impl RsApp {
    pub(super) fn open_mask(&mut self) {
        if self.db.total == 0 { return; }
        let mut f = MaskForm::new(self.mask_in_use().0.as_ref(), self.db.pattern.as_ref(), self.db.mq.as_ref(), self.db.pos_filter.is_some());
        f.before = f.typed();
        self.db.form = Some(f);
        self.mask_names();
    }

    /// The dialog for a search in all databases, filled in with the last one
    pub(super) fn open_mask_all(&mut self) {
        let q = self.db.all.as_ref().map(|a| a.q.clone()).unwrap_or_default();
        let mut f = MaskForm::new(q.mask.as_ref(), q.pattern.as_ref(), q.moves.as_ref(), q.position);
        f.all = true;
        f.before = f.typed();
        self.db.form = Some(f);
        self.mask_names();
    }

    fn mask_names(&mut self) {
        let names = self.s.searches.iter().map(|s| s.name.clone()).collect();
        if let Some(f) = self.db.form.as_mut() { f.saved = names; }
    }

    /// Saves what the dialog searches for under the name that was typed. A search that has the name already is replaced
    /// only after a question (`replace`: the answer was yes).
    fn mask_save(&mut self, f: &mut MaskForm, replace: bool) {
        let name: String = f.naming.as_deref().unwrap_or("").split_whitespace().collect::<Vec<_>>().join(" ");
        if name.is_empty() { return; }
        if f.renaming { self.mask_rename(f, name); return; }
        let Some(mut s) = self.mask_read(f) else { return };
        if s.is_empty() { self.show_toast(&t("There is nothing to save yet; fill in a field first"), true); return; }
        s.name = name.clone();
        let list = &mut self.s.searches;
        let old = list.iter().position(|x| x.name.to_lowercase() == name.to_lowercase());
        if old.is_none() && list.len() >= MAX_SAVED { self.show_toast(&tv("Up to {n} searches can be saved; delete one first", &[("n", &MAX_SAVED.to_string())]), true); return; }
        if let (Some(i), false) = (old, replace) {
            self.db.confirm = Some(super::tools::Confirm {
                key: "search-replace", title: t("Replace the saved search?"), ok: t("Replace"), alt: None,
                text: tv("There is already a search with the name {name}. It would then search for what the dialog holds now.", &[("name", &list[i].name)]),
            });
            return;
        }
        match old { Some(i) => list[i] = s, None => list.push(s) }
        list.sort_by_key(|x| x.name.to_lowercase());
        f.saved = list.iter().map(|x| x.name.clone()).collect();
        self.s.save();
        f.naming = None;
        self.show_toast(&tv("Search saved: {name}", &[("name", &name)]), false);
        f.picked = name;
    }

    /// The answer to "Replace the saved search?". After Cancel the name can be changed.
    pub(super) fn mask_replace_answer(&mut self, yes: bool) {
        let Some(mut f) = self.db.form.take() else { return };
        if yes { self.mask_save(&mut f, true); } else { f.naming_shown = false; }
        self.db.form = Some(f);
    }

    /// Gives the picked search another name. What it searches for stays, whatever the fields hold now.
    fn mask_rename(&mut self, f: &mut MaskForm, name: String) {
        let list = &mut self.s.searches;
        let Some(i) = list.iter().position(|x| x.name == f.picked) else { f.naming = None; return };
        if list.iter().enumerate().any(|(k, x)| k != i && x.name.to_lowercase() == name.to_lowercase()) { self.show_toast(&tv("There is already a search with the name {name}", &[("name", &name)]), true); return; }
        list[i].name = name.clone();
        list.sort_by_key(|x| x.name.to_lowercase());
        f.saved = list.iter().map(|x| x.name.clone()).collect();
        self.s.save();
        f.naming = None;
        f.picked = name;
    }

    #[cfg(test)]
    pub(super) fn rename_search(&mut self, old: &str, new: &str) {
        let mut f = MaskForm { picked: old.into(), naming: Some(new.into()), renaming: true, ..MaskForm::new(None, None, None, false) };
        self.mask_save(&mut f, false);
    }

    /// Saves a search for a player in the open dialog, as the user does with the name field
    #[cfg(test)]
    pub(super) fn save_search(&mut self, name: &str, white: &str) {
        let mut f = MaskForm { white: white.into(), naming: Some(name.into()), ..MaskForm::new(None, None, None, false) };
        self.mask_save(&mut f, false);
        self.db.form = Some(f);
    }

    fn mask_forget(&mut self, f: &mut MaskForm) {
        self.s.searches.retain(|x| x.name != f.picked);
        self.s.save();
        f.saved.retain(|x| *x != f.picked);
        f.picked.clear();
    }

    /// for test screenshots (-masktabN, -maskfill): opens the mask on a tab, with sample marks if wanted
    pub(super) fn shot_mask(&mut self, tab: usize, fill: bool) {
        self.open_mask();
        if let Some(f) = self.db.form.as_mut() {
            f.tab = tab.min(5);
            if fill {
                f.white = "Carlsen".into(); f.elo = "2700".into(); f.speeds[2] = true; f.medal = "tactics".into();
                f.mat[0][0] = "0".into(); f.mat[1][0] = "0".into(); f.mat[0][4] = "4-6".into();
                f.set("preset", "0");
                f.pcs[5] = 'N'; f.pcs[62] = 'k'; f.pcs[27] = 'o'; f.brush = 'B';
                f.nags.insert(3); f.nags.insert(16); f.critical[1] = true; f.man_sq = "d2 f1 g3".into(); f.theme = "kingside".into(); f.tside = "w".into();
                if tab == 5 { f.query = pat::QUERIES[2].1.into(); }
            }
        }
    }

    pub(super) fn shot_mask_apply(&mut self, f: &mut MaskForm) { f.pawns = [' '; 64]; f.pcs = [' '; 64]; f.man_sq.clear(); f.theme.clear(); f.nags.clear(); f.critical = [false; 3]; f.medal.clear(); f.speeds = [false; 6]; f.white.clear(); f.mat[0][4].clear(); self.mask_apply(f); }

    /// Reads the dialog. Returns None and shows a message when a field is not valid.
    fn mask_read(&mut self, f: &mut MaskForm) -> Option<SavedSearch> {
        let num = |s: &str| s.trim().parse::<u32>().unwrap_or(0);
        let eco = |s: &str| { let v = s.trim().to_uppercase(); let b = v.as_bytes(); if b.len() == 3 && (b'A'..=b'E').contains(&b[0]) && b[1].is_ascii_digit() && b[2].is_ascii_digit() { v } else { String::new() } };
        if [&f.e1, &f.e2].iter().any(|x| !x.trim().is_empty() && eco(x).is_empty()) {
            f.tab = 0; self.show_toast(&t("ECO: a letter from A to E and two digits, e.g. B20"), true); return None;
        }
        let mk = Mask {
            white: f.white.trim().into(), black: f.black.trim().into(), any_color: f.any, exact: false, event: f.event.trim().into(), event_exact: false,
            elo_min: num(&f.elo), elo_max: num(&f.elo2), elo_both: f.elo_both, moves_from: num(&f.mv1), moves_to: num(&f.mv2), year_from: num(&f.y1), year_to: num(&f.y2), eco_from: eco(&f.e1), eco_to: eco(&f.e2),
            medal: f.medal.clone(), speeds: pat::SPEEDS.iter().enumerate().filter(|(i, _)| f.speeds[*i]).map(|(_, s)| s.0.to_string()).collect(),
        };
        if [(mk.elo_min, mk.elo_max), (mk.year_from, mk.year_to), (mk.moves_from, mk.moves_to)].iter().any(|r| r.1 > 0 && r.0 > r.1) || !mk.eco_to.is_empty() && mk.eco_from > mk.eco_to {
            f.tab = 0; self.show_toast(&t("The range ends before it begins."), true); return None;
        }
        let mut ranges = [[None; 5]; 2];
        for c in 0..2 { for k in 0..5 {
            match pat::parse_range(&f.mat[c][k]) {
                Some(r) => ranges[c][k] = r,
                None => { f.tab = 1; self.show_toast(&t("Material: use a number (2) or a range (1-3), up to 15"), true); return None; }
            }
        } }
        let (mat, pawns, pcs) = (pat::material_spec(&ranges), pat::board_spec(&f.pawns), pat::board_spec(&f.pcs));
        let pattern = if !mat.is_empty() || !pawns.is_empty() || !pcs.is_empty() || f.pexact {
            // "exact" with an empty board means positions without any pawns
            Some(Pattern { mat, pawns: if pawns.is_empty() && f.pexact { "8/8/8/8/8/8/8/8".into() } else { pawns }, pexact: f.pexact, pcs, rev: f.rev, hold: num(&f.hold).clamp(1, 60) })
        } else { None };
        let mut man = String::new();
        if !f.man_sq.trim().is_empty() {
            match pat::manoeuvre_spec(f.man_piece, f.man_color, &f.man_sq) {
                Some(m) => man = m,
                None => { f.tab = 4; self.show_toast(&t("Manoeuvre: two to twelve squares, e.g. d2 f1 g3"), true); return None; }
            }
        }
        let query = f.query.trim().to_string();
        if !query.is_empty() && f.query_sent == f.query && !f.query_err.is_empty() { f.tab = 5; self.show_toast(&f.query_err, true); return None; }
        let q = MoveQuery { text: f.text.trim().into(), nags: f.nags.iter().copied().collect(), critical: CRITICAL.iter().zip(f.critical).filter(|x| x.1).map(|x| x.0.0.to_string()).collect(), man, sac: f.sac, theme: f.theme.clone(), tside: f.tside.clone(), beauty: f.beauty, query };
        Some(SavedSearch { name: String::new(), mask: if mk.is_empty() { None } else { Some(mk) }, pattern, moves: if q.is_empty() { None } else { Some(q) }, position: f.use_pos })
    }

    /// Searches with the fields of the dialog. Returns false when a field is not valid.
    fn mask_apply(&mut self, f: &mut MaskForm) -> bool {
        let Some(s) = self.mask_read(f) else { return false };
        if f.all { self.all_start(s); return true; }
        self.terms_to_mask();
        self.db.mask = s.mask;
        self.db.pattern = s.pattern;
        self.db.mq = s.moves;
        self.db.pos_filter = if s.position { Some(self.game.pos().to_fen()) } else { None };
        self.db.index = None;
        self.db.toast_found = true;
        self.db_apply_filter();
        true
    }

    /// The dialog "Search games" with Reset, Cancel and Search
    pub(super) fn mask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut f) = self.db.form.take() else { return };
        let pal = self.pal;
        let buttons = [t("Reset"), t("Cancel"), t("Search")];
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "mask", &t(if f.all { "Search all databases" } else { "Search games" }), 690.0, f.content_h, &buttons);
        // a click beside the question about a taken name is not meant for this dialog
        if self.db.confirm.is_some() { close = false; }
        let popup_open = f.open.is_some();
        if close && popup_open { close = false; if ui.ctx().input(|i| i.key_pressed(Key::Escape)) { f.open = None; } }
        if close && f.naming.is_some() && ui.ctx().input(|i| i.key_pressed(Key::Escape)) { close = false; f.naming = None; }
        let max_scroll = (f.content_h - body.height()).max(0.0);
        let clip = body.expand2(Vec2::new(20.0, 16.0)).intersect(full);
        if !popup_open && ui.rect_contains_pointer(clip) { f.scroll -= ui.ctx().input(|i| i.smooth_scroll_delta.y); }
        f.scroll = f.scroll.clamp(0.0, max_scroll);
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(clip);
        let mut svg = std::mem::take(&mut self.svg);
        let style = self.s.piece_style.clone();
        let (sq_light, sq_dark) = theme::board_colors(&self.s.board_theme);
        let analysis_fen = self.game.pos().to_fen();
        let mut toast: Option<String> = None;
        // Enter searches also when no field has the keyboard, as after a click on a choice
        let free_enter = ui.ctx().input(|i| i.key_pressed(Key::Enter)) && !super::typing(ui.ctx());
        let enter;
        let mut open_req: Option<&'static str> = None;
        let (mut save, mut drop_name, mut forget) = (false, false, false);
        let mut name_focus = f.naming_shown;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(clip));
            cui.set_clip_rect(clip);
            if popup_open { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut c = Ctx { kit: &mut kit, p: p.clone(), pal, enter: false, wants_kb: false };
            let x0 = body.left();
            let w = body.width();
            let top = body.top() - f.scroll;
            let mut y = top;
            // ---- the saved searches: the list, and a field for the name of a new one
            {
                let save_w = c.ghost_w(&t("Save this search…"));
                let del_w = if f.picked.is_empty() { 0.0 } else { c.ghost_w(&t("Delete")) + c.ghost_w(&t("Rename")) + 12.0 };
                if let Some(name) = f.naming.as_mut() {
                    let (ok, no) = (t("Save"), t("Cancel"));
                    let (ow, nw) = (c.ghost_w(&ok), c.ghost_w(&no));
                    let r = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w - ow - nw - 12.0, 32.0));
                    let first = !std::mem::replace(&mut name_focus, true);
                    c.input(r, "search-name", name, &t("Name of the search"), 60, false, first);
                    if std::mem::take(&mut c.enter) || c.ghost(r.right() + 6.0, y + 2.0, "srch-ok", &ok) { save = true; }
                    if c.ghost(r.right() + 6.0 + ow + 6.0, y + 2.0, "srch-no", &no) { drop_name = true; }
                    y += 32.0 + 12.0;
                } else {
                    let mut gx = x0 - 11.0;   // alone, its text starts where the fields do
                    if !f.saved.is_empty() {
                        let r = Rect::from_min_size(Pos2::new(x0, y), Vec2::new((w - save_w - del_w - 6.0).max(120.0), 32.0));
                        if c.select(r, "saved", &f.label_of("saved"), f.open.is_some_and(|o| o.0 == "saved")) { open_req = Some("saved"); f.open = Some(("saved", r)); }
                        gx = r.right() + 6.0;
                        if !f.picked.is_empty() { if c.ghost(gx, y + 2.0, "srch-ren", &t("Rename")) { (f.naming, f.renaming) = (Some(f.picked.clone()), true); }
                            if c.ghost(gx + c.ghost_w(&t("Rename")) + 6.0, y + 2.0, "srch-del", &t("Delete")) { forget = true; }
                            gx += del_w; }
                    }
                    if c.ghost(gx, y + 2.0, "srch-save", &t("Save this search…")) { (f.naming, f.renaming) = (Some(f.picked.clone()), false); }
                    y += 32.0 + 12.0;
                }
            }
            // ---- the tabs, which wrap instead of cutting a label
            let labels: Vec<String> = TABS.iter().map(|x| t(x)).collect();
            let rows = super::form::seg_rows(&p, &labels, w, true);
            let seg_h = super::form::seg_height(rows.len());
            let sr = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, seg_h));
            gfx::fill_rect(&p, sr, 6.0, pal.well);
            let mut by = sr.top() + super::form::SEG_PAD;
            for row in &rows {
                let content: f32 = row.iter().map(|x| x.1).sum::<f32>() + super::form::SEG_GAP * (row.len() as f32 - 1.0);
                let extra = ((sr.width() - 2.0 * super::form::SEG_PAD - content) / row.len() as f32).max(0.0);
                let mut bx = sr.left() + super::form::SEG_PAD;
                for &(i, bw) in row {
                    let br = Rect::from_min_size(Pos2::new(bx, by), Vec2::new(bw + extra, 30.0));
                    let resp = c.kit.hit(br, ("mask-tab", i), true);
                    let on = i == f.tab;
                    super::form::seg_btn_bg(&p, &pal, br, on, resp.hovered());
                    gfx::text_center(&p, br.center(), &labels[i], gfx::font(13.0, if on { 600 } else { 400 }), if on || resp.hovered() { pal.text } else { pal.muted });
                    if resp.clicked() { f.tab = i; f.scroll = 0.0; f.focus = i == 5; }
                    bx += bw + extra + super::form::SEG_GAP;
                }
                by += 30.0 + super::form::SEG_GAP;
            }
            y += seg_h + 4.0 + 12.0;
            let half = (w - 12.0) / 2.0;
            let focus = std::mem::take(&mut f.focus);
            match f.tab {
                0 => {
                    c.field_input(x0, y, half, &t("White"), "white", &mut f.white, &t("e.g. Carlsen"), 60, focus);
                    c.field_input(x0 + half + 12.0, y, half, &t("Black"), "black", &mut f.black, "", 60, false);
                    y += 55.0 + 10.0;
                    y += c.check(x0, y, w, "any", &mut f.any, &t("Either color (both names are searched with both colors)")) + 10.0;
                    y += c.field_input(x0, y, w, &t("Event or site"), "event", &mut f.event, "", 60, false) + 10.0;
                    c.field_input(x0, y, half, &t("Minimum Elo"), "elo", &mut f.elo, "", 4, false);
                    c.field_input(x0 + half + 12.0, y, half, &t("Maximum Elo"), "elo2", &mut f.elo2, "", 4, false);
                    f.elo.retain(|ch| ch.is_ascii_digit()); f.elo2.retain(|ch| ch.is_ascii_digit());
                    y += 55.0 + 10.0;
                    y += c.check(x0, y, w, "elo-both", &mut f.elo_both, &t("Both players within these Elo limits")) + 10.0;
                    c.field_input(x0, y, half, &t("Year (from)"), "y1", &mut f.y1, &t("from"), 4, false);
                    c.field_input(x0 + half + 12.0, y, half, &t("Year (to)"), "y2", &mut f.y2, &t("to"), 4, false);
                    f.y1.retain(|ch| ch.is_ascii_digit()); f.y2.retain(|ch| ch.is_ascii_digit());
                    y += 55.0 + 10.0;
                    c.field_input(x0, y, half, &t("Moves (from)"), "mv1", &mut f.mv1, &t("from"), 3, false);
                    c.field_input(x0 + half + 12.0, y, half, &t("Moves (to)"), "mv2", &mut f.mv2, &t("to"), 3, false);
                    f.mv1.retain(|ch| ch.is_ascii_digit()); f.mv2.retain(|ch| ch.is_ascii_digit());
                    y += 55.0 + 10.0;
                    c.field_input(x0, y, half, &t("ECO (from)"), "e1", &mut f.e1, "A00", 3, false);
                    c.field_input(x0 + half + 12.0, y, half, &t("ECO (to)"), "e2", &mut f.e2, "E99", 3, false);
                    y += 55.0 + 10.0;
                    c.label(x0, y, &t("Medal"));
                    let r = Rect::from_min_size(Pos2::new(x0, y + 23.0), Vec2::new(w, 32.0));
                    if c.select(r, "medal", &f.label_of("medal"), f.open.is_some_and(|o| o.0 == "medal")) { open_req = Some("medal"); f.open = Some(("medal", r)); }
                    y += 55.0 + 10.0;
                    // time control: check boxes that wrap, then a hint
                    c.label(x0, y, &t("Time control"));
                    y += 23.0;
                    let mut cx = x0;
                    for (i, (k, name)) in pat::SPEEDS.iter().enumerate() {
                        let name = t(name);
                        let cw = c.check_w(&name);
                        if cx > x0 && cx + cw > x0 + w { cx = x0; y += LINE + 8.0; }
                        c.check(cx, y, cw + 1.0, k, &mut f.speeds[i], &name);
                        cx += cw + 8.0;
                    }
                    y += LINE + 5.0;
                    y += c.hint(x0, y, w, &t("None ticked: all games. Read from the TimeControl tag, or the event name when the tag is missing.")) + 10.0;
                    y += c.check(x0, y, w, "pos", &mut f.use_pos, &t("Games that reach the position on the analysis board"));
                }
                1 => {
                    y += c.para(x0, y, w, &t("Pieces each side has at some point of the game: a number (2) or a range (1-3); empty means any number.")) + 10.0;
                    // 64px for the name of the side, then 5 columns with gaps of 8
                    let cw = (w - 64.0 - 5.0 * 8.0) / 5.0;
                    let col_x = |k: usize| x0 + 64.0 + 8.0 + k as f32 * (cw + 8.0);
                    for (k, pc) in pat::PIECES.iter().enumerate() { piece(c.kit, &style, *pc, Rect::from_center_size(Pos2::new(col_x(k) + cw / 2.0, y + 15.0), Vec2::splat(30.0))); }
                    y += 30.0 + 6.0;
                    for side in 0..2 {
                        let name = if side == 0 { t("White") } else { t("Black") };
                        gfx::text_in_line(&p, x0, y, 32.0, &name, gfx::font(13.0, 400), pal.muted);
                        for k in 0..5 {
                            let r = Rect::from_min_size(Pos2::new(col_x(k), y), Vec2::new(cw, 32.0));
                            c.input(r, &format!("mat{side}{k}"), &mut f.mat[side][k], &t("any"), 5, true, focus && side == 0 && k == 0);
                        }
                        y += 32.0 + 6.0;
                    }
                    y += 10.0 - 6.0;
                    let quick = [t("Queens off"), t("Rook endgame"), t("Bishop vs knight"), t("Pawn endgame"), t("Clear")];
                    let (pick, h) = c.ghost_row(x0, y, w, "matq", &quick);
                    y += h;
                    if let Some(i) = pick {
                        let set = |a: &[&str]| -> [String; 5] { std::array::from_fn(|k| a.get(k).map(|s| s.to_string()).unwrap_or_default()) };
                        let (wv, bv): ([String; 5], [String; 5]) = match i {
                            0 => (set(&["0"]), set(&["0"])), 1 => (set(&["0", "1", "0", "0"]), set(&["0", "1", "0", "0"])),
                            2 => (set(&["0", "0", "1", "0"]), set(&["0", "0", "0", "1"])), 3 => (set(&["0", "0", "0", "0"]), set(&["0", "0", "0", "0"])), _ => (set(&[]), set(&[])),
                        };
                        f.mat = [wv, bv];
                    }
                }
                2 | 3 => {
                    // the pawn board: 8×32 squares with a thin border
                    let br = Rect::from_min_size(Pos2::new(x0, y), Vec2::splat(258.0));
                    gfx::shadow(&p, br, 6.0, pal.shadow_a * 0.5);
                    let inner = br.shrink(1.0);
                    let pawn_tab = f.tab == 2;
                    let mut clicked_sq: Option<(usize, bool, bool)> = None;
                    for r in 0..8 { for fl in 0..8 {
                        let sq = r * 8 + fl;
                        let cell = Rect::from_min_size(Pos2::new(inner.left() + fl as f32 * 32.0, inner.top() + (7 - r) as f32 * 32.0), Vec2::splat(32.0));
                        let resp = c.kit.ui.interact(cell, c.kit.ui.id().with(("pb", f.tab, sq)), egui::Sense::click()); crate::a11y::named(&resp);
                        let base = if (r + fl) % 2 == 1 { sq_light } else { sq_dark };
                        let col = if resp.hovered() { theme::mix(base, Color32::WHITE, 0.08) } else { base };
                        let rad = egui::CornerRadius { nw: if r == 7 && fl == 0 { 5 } else { 0 }, ne: if r == 7 && fl == 7 { 5 } else { 0 }, sw: if r == 0 && fl == 0 { 5 } else { 0 }, se: if r == 0 && fl == 7 { 5 } else { 0 } };
                        p.rect_filled(cell, rad, col);
                        let m = if pawn_tab { f.pawns[sq] } else { f.pcs[sq] };
                        match m {
                            ' ' => {}
                            'X' | 'x' | 'o' => pb_mark(&p, cell.center(), m, false),
                            pc => piece(c.kit, &style, pc, Rect::from_center_size(cell.center(), Vec2::splat(28.0))),
                        }
                        if resp.clicked() { clicked_sq = Some((sq, c.kit.ui.ctx().input(|i| i.modifiers.shift), false)); }
                        if resp.secondary_clicked() { clicked_sq = Some((sq, false, true)); }
                    } }
                    gfx::box_rect(&p, br, 6.0, Color32::TRANSPARENT, pal.line);
                    if let Some((sq, shift, clear)) = clicked_sq {
                        let rank = sq >> 3;
                        if clear { if pawn_tab { f.pawns[sq] = ' '; } else { f.pcs[sq] = ' '; } }
                        else if pawn_tab {
                            let marks = pat::PAWN_MARKS;
                            let mut i = marks.iter().position(|&m| m == f.pawns[sq]).unwrap_or(0) as isize;
                            for _ in 0..marks.len() {
                                i = (i + if shift { -1 } else { 1 } + marks.len() as isize) % marks.len() as isize;
                                let m = marks[i as usize];
                                if (m == 'P' || m == 'p') && (rank == 0 || rank == 7) { continue; }
                                break;
                            }
                            f.pawns[sq] = marks[i as usize];
                        } else if f.pcs[sq] == f.brush { f.pcs[sq] = ' '; }
                        else if (f.brush == 'P' || f.brush == 'p') && (rank == 0 || rank == 7) { toast = Some(t("A pawn cannot stand on the first or last rank")); }
                        else {
                            if f.brush == 'K' || f.brush == 'k' { for m in f.pcs.iter_mut() { if *m == f.brush { *m = ' '; } } }
                            f.pcs[sq] = f.brush;
                        }
                    }
                    let rx = br.right() + 18.0;
                    let rw = x0 + w - rx;
                    let mut ry = y;
                    if pawn_tab {
                        let r = Rect::from_min_size(Pos2::new(rx, ry), Vec2::new(rw, 32.0));
                        if c.select(r, "preset", &f.label_of("preset"), f.open.is_some_and(|o| o.0 == "preset")) { open_req = Some("preset"); f.open = Some(("preset", r)); }
                        ry += 32.0 + 10.0;
                        ry += c.para(rx, ry, rw, &t("Click a square to cycle: white pawn, black pawn, light × (no white pawn), dark × (no black pawn), ring (no pawn at all). Shift-click goes back, right-click clears.")) + 10.0;
                        ry += c.check(rx, ry, rw, "pexact", &mut f.pexact, &t("Exact structure (no other pawns)")) + 10.0;
                        if c.ghost(rx, ry, "pclear", &t("Clear the board")) { f.pawns = [' '; 64]; f.pexact = false; f.preset = None; }
                        ry += 28.0;
                    } else {
                        // the pieces to place, in two rows of 34px with gaps of 4
                        let word = |k: char| -> String {
                            let w = match k.to_ascii_uppercase() { 'K' => t("king"), 'Q' => t("queen"), 'R' => t("rook"), 'B' => t("bishop"), 'N' => t("knight"), _ => t("pawn") };
                            if k == 'o' { t("empty square") } else if k.is_ascii_uppercase() { tv("white {piece}", &[("piece", &w)]) } else { tv("black {piece}", &[("piece", &w)]) }
                        };
                        let rows: [&[char]; 2] = [&pat::PIECE_KINDS[..6], &['k', 'q', 'r', 'b', 'n', 'p', 'o']];
                        for row in rows {
                            let mut bx = rx;
                            for &k in row {
                                let r = Rect::from_min_size(Pos2::new(bx, ry), Vec2::splat(34.0));
                                let resp = c.kit.hit(r, ("brush", k), true);
                                let base = sq_light;
                                gfx::fill_rect(&p, r, 4.0, if resp.hovered() { theme::mix(base, Color32::WHITE, 0.06) } else { base });
                                if f.brush == k { p.rect_stroke(r.expand(1.0), 5.0, egui::Stroke::new(2.0, pal.accent), egui::StrokeKind::Middle); }
                                if k == 'o' { pb_mark(&p, r.center(), 'o', true); } else { piece(c.kit, &style, k, Rect::from_center_size(r.center(), Vec2::splat(26.0))); }
                                if resp.clicked() { f.brush = k; }
                                resp.on_hover_text(word(k));
                                bx += 34.0 + 4.0;
                            }
                            ry += 34.0 + 2.0;
                        }
                        ry += 10.0 - 2.0;
                        ry += c.para(rx, ry, rw, &t("Pick a piece, then click squares. Clicking the same piece again takes it off; right-click clears a square. The ring marks a square that must be empty. Squares left free can hold anything, and pieces not on the board can be anywhere.")) + 10.0;
                        let (pick, h) = c.ghost_row(rx, ry, rw, "pcq", &[t("Copy the analysis board"), t("Clear the board")]);
                        ry += h;
                        match pick {
                            Some(0) => match pat::marks_from_fen(&analysis_fen) { Some(m) => f.pcs = m, None => toast = Some(t("The analysis board position could not be read")) },
                            Some(_) => f.pcs = [' '; 64],
                            None => {}
                        }
                    }
                    y += 258.0f32.max(ry - y);
                }
                5 => {
                    y += c.para(x0, y, w, &t("Finds the games with a position in which everything written here holds. K Q R B N P are White’s pieces, k q r b n p Black’s, A and a any piece of a side and _ an empty square; squares follow, as in Pd4 or Ra-c7. The language is a part of CQL, the Chess Query Language.")) + 6.0;
                    let r = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, 170.0));
                    let on = c.kit.ui.ctx().memory(|m| m.has_focus(egui::Id::new("mask-query")));
                    gfx::box_rect(&p, r, 6.0, pal.well, if on { pal.accent } else { pal.line_soft });
                    let resp = super::edit::text_area(c.kit.ui, layer, r, "mask-query", &mut f.query, &pal);
                    if focus { resp.request_focus(); }
                    if resp.has_focus() && super::edit::ctrl_enter(c.kit.ui.ctx()) { c.enter = true; }
                    y += 170.0 + 8.0;
                    if !f.query_err.is_empty() && f.query_sent == f.query {
                        let g = gfx::galley_lines(&p, &f.query_err, gfx::font(13.0, 400), pal.blunder, w, 19.0);
                        let h = g.rows.len() as f32 * 19.0;
                        gfx::paint_lines(&p, x0, y, 19.0, 13.0, g, pal.blunder);
                        y += h + 6.0;
                    } else { y += c.hint(x0, y, w, &t("Ctrl+Enter searches")) + 6.0; }
                    c.label(x0, y, &t("Examples"));
                    y += 23.0;
                    let (pick, h) = c.ghost_row(x0 - 11.0, y, w + 11.0, "qex", &pat::QUERIES.map(|q| t(q.0)));
                    if let Some(i) = pick { (f.query, f.focus) = (pat::QUERIES[i].1.into(), true); }
                    y += h + 10.0;
                    let help = t("All words of the language");
                    if c.ghost(x0 - 11.0, y, "qhelp", &help) { c.kit.ui.ctx().open_url(egui::OpenUrl::new_tab(QUERY_HELP)); }
                    y += 28.0;
                }
                _ => {
                    y += c.field_input(x0, y, w, &t("Words in the comments"), "text", &mut f.text, &t("e.g. Berlin wall"), 80, focus) + 10.0;
                    c.label(x0, y, &t("Annotation symbols (any of them)"));
                    y += 23.0;
                    let move_nags: [(u8, &str); 6] = [(3, "Brilliant move"), (1, "Good move"), (5, "Interesting move"), (6, "Dubious move"), (2, "Mistake"), (4, "Blunder")];
                    let eval_nags: [(u8, &str); 8] = [(18, "White is winning"), (16, "White is better"), (14, "White is slightly better"), (10, "Equal"), (13, "Unclear"),
                        (15, "Black is slightly better"), (17, "Black is better"), (19, "Black is winning")];
                    for list in [&move_nags[..], &eval_nags[..]] {
                        y += 4.0;
                        let mut bx = x0;
                        for &(n, tip) in list {
                            let sym = crate::chess::game::nag_symbol(n).unwrap_or("");
                            let bw = (gfx::text_width(&p, sym, gfx::font(14.0, 600)) + 22.0).max(38.0);
                            if bx > x0 && bx + bw > x0 + w { bx = x0; y += 34.0; }
                            let on = f.nags.contains(&n);
                            if c.toggle(Rect::from_min_size(Pos2::new(bx, y), Vec2::new(bw, 30.0)), &format!("nag{n}"), sym, on, &t(tip)) { if on { f.nags.remove(&n); } else { f.nags.insert(n); } }
                            bx += bw + 4.0;
                        }
                        y += 30.0;
                    }
                    y += 10.0;
                    c.label(x0, y, &t("Critical position"));
                    y += 23.0 + 4.0;
                    let mut bx = x0;
                    for (i, (key, name)) in CRITICAL.iter().enumerate() {
                        let name = t(name);
                        let bw = gfx::text_width(&p, &name, gfx::font(14.0, 600)) + 22.0;
                        if bx > x0 && bx + bw > x0 + w { bx = x0; y += 34.0; }
                        if c.toggle(Rect::from_min_size(Pos2::new(bx, y), Vec2::new(bw, 30.0)), &format!("crit-{key}"), &name, f.critical[i], &t("Games with a move marked as a critical position")) { f.critical[i] = !f.critical[i]; }
                        bx += bw + 4.0;
                    }
                    y += 30.0 + 10.0;
                    c.label(x0, y, &t("Manoeuvre: one piece along these squares"));
                    y += 23.0 + 4.0;
                    let w1 = c.select_w(&f.options("mancolor"));
                    let w2 = c.select_w(&f.options("manpiece"));
                    let r1 = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w1, 32.0));
                    let r2 = Rect::from_min_size(Pos2::new(x0 + w1 + 6.0, y), Vec2::new(w2, 32.0));
                    if c.select(r1, "mancolor", &f.label_of("mancolor"), f.open.is_some_and(|o| o.0 == "mancolor")) { open_req = Some("mancolor"); f.open = Some(("mancolor", r1)); }
                    if c.select(r2, "manpiece", &f.label_of("manpiece"), f.open.is_some_and(|o| o.0 == "manpiece")) { open_req = Some("manpiece"); f.open = Some(("manpiece", r2)); }
                    let r3 = Rect::from_min_max(Pos2::new(r2.right() + 6.0, y), Pos2::new(x0 + w, y + 32.0));
                    c.input(r3, "mansq", &mut f.man_sq, &t("squares, e.g. d2 f1 g3"), 60, false, false);
                    y += 32.0 + 10.0;
                    c.label(x0, y, &t("Sacrifice"));
                    let r = Rect::from_min_size(Pos2::new(x0, y + 23.0), Vec2::new(w, 32.0));
                    if c.select(r, "sac", &f.label_of("sac"), f.open.is_some_and(|o| o.0 == "sac")) { open_req = Some("sac"); f.open = Some(("sac", r)); }
                    y += 55.0 + 10.0;
                    y += c.para(x0, y, w, &t("A sacrifice is material given up and still missing a few moves later by a side that did not lose the game. It is found without an engine, so a lost exchange that was only an oversight can show up too.")) + 10.0;
                    c.label(x0, y, &t("Strategic theme"));
                    y += 23.0 + 4.0;
                    let tw1 = c.select_w(&f.options("theme"));
                    let tw2 = c.select_w(&f.options("tside"));
                    let r1 = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(tw1.min(w - tw2 - 6.0), 32.0));
                    if c.select(r1, "theme", &f.label_of("theme"), f.open.is_some_and(|o| o.0 == "theme")) { open_req = Some("theme"); f.open = Some(("theme", r1)); }
                    let side_off = f.theme.is_empty() || f.theme == "oppcastle";
                    let r2 = Rect::from_min_size(Pos2::new(r1.right() + 6.0, y), Vec2::new(tw2, 32.0));
                    if side_off {
                        gfx::box_rect(&p, r2, 6.0, theme::with_alpha(pal.well, 0.5), theme::with_alpha(pal.line_soft, 0.5));
                        gfx::text_in_line(&p, r2.left() + 11.0, r2.top(), 32.0, &f.label_of("tside"), gfx::font(14.0, 400), theme::with_alpha(pal.text, 0.45));
                        c.kit.icon("caret", Pos2::new(r2.right() - 16.0, r2.center().y), 14.0, theme::with_alpha(pal.muted, 0.45));
                    } else if c.select(r2, "tside", &f.label_of("tside"), f.open.is_some_and(|o| o.0 == "tside")) { open_req = Some("tside"); f.open = Some(("tside", r2)); }
                    y += 32.0 + 10.0;
                    y += c.para(x0, y, w, &t("Themes are read from the positions of the main line in the middlegame, without an engine: a kingside attack (with the queen on the board, three pieces aimed at a king on the f–h files, or two pieces and two advanced pawns), the minority attack (two pawns against three on the queenside, the b-pawn on its 5th rank), a space advantage (pawns on the 5th or 6th rank on two of the c–f files, none for the other side) and kings on opposite wings. A game opens where the theme starts.")) + 10.0;
                    c.label(x0, y, &t("Beauty mark"));
                    let r = Rect::from_min_size(Pos2::new(x0, y + 23.0), Vec2::new(w, 32.0));
                    if c.select(r, "beauty", &f.label_of("beauty"), f.open.is_some_and(|o| o.0 == "beauty")) { open_req = Some("beauty"); f.open = Some(("beauty", r)); }
                    y += 55.0 + 10.0;
                    y += c.para(x0, y, w, &t("Only won games where the winner sacrificed. The winner’s sacrifices score 2 for the exchange, 3 for a piece, 4 for a rook and 6 for the queen. A mate on the board adds 3, a win in 25 moves 2 (in 30 moves 1), a win against a player rated 100 or more higher 2. ★ from 6 points, ★★ from 9, ★★★ from 12. The game opens at the first sacrifice."));
                }
            }
            // ---- options that material, pawn structure and pieces have in common
            if (1..=3).contains(&f.tab) {
                y += 12.0;
                gfx::hline(&p, x0, x0 + w, y, pal.line_soft);
                y += 1.0 + 8.0;
                let rev_t = t("Either color (also with White and Black reversed)");
                let a = t("Holds for");
                let b = t("plies in a row");
                let rev_w = c.check_w(&rev_t).min(w);
                let hold_w = gfx::text_width(&p, &a, gfx::font(13.5, 400)) + 8.0 + 64.0 + 8.0 + gfx::text_width(&p, &b, gfx::font(13.5, 400));
                let rh = c.check(x0, y, rev_w + 1.0, "rev", &mut f.rev, &rev_t);
                let (hx, hy) = if x0 + rev_w + 22.0 + hold_w <= x0 + w { (x0 + rev_w + 22.0, y) } else { (x0, y + rh + 8.0) };
                gfx::text_in_line(&p, hx, hy, LINE, &a, gfx::font(13.5, 400), pal.text);
                let ix = hx + gfx::text_width(&p, &a, gfx::font(13.5, 400)) + 8.0;
                c.input(Rect::from_min_size(Pos2::new(ix, hy), Vec2::new(64.0, 30.0)), "hold", &mut f.hold, "1", 2, true, false);
                f.hold.retain(|ch| ch.is_ascii_digit());
                gfx::text_in_line(&p, ix + 64.0 + 8.0, hy, LINE, &b, gfx::font(13.5, 400), pal.text);
                y = (y + rh).max(hy + 30.0);
            }
            f.content_h = (y - top).ceil();
            enter = c.enter || free_enter;
            let _ = c.wants_kb;
            c.kit.ui.allocate_rect(Rect::from_min_max(body.min, Pos2::new(body.right(), body.top() + 1.0)), egui::Sense::hover());
        }
        self.svg = svg;
        let _ = open_req;
        // ---- the open drop-down, above the dialog
        if let Some((key, anchor)) = f.open {
            let opts = f.options(key);
            let cur = f.value(key);
            let layer2 = crate::overflow::layer(egui::LayerId::new(egui::Order::Tooltip, egui::Id::new("mask-pop")));
            let p2 = ui.painter().clone().with_layer_id(layer2);
            let item_h = 30.0f32.min((full.height() - 28.0) / opts.len().max(1) as f32);
            let pw = opts.iter().map(|o| gfx::text_width(&p2, &o.1, gfx::font(13.0, 400))).fold(0.0, f32::max) + 32.0;
            let h = 12.0 + opts.len() as f32 * item_h;
            let below = anchor.bottom() + 4.0 + h <= full.bottom() - 8.0;
            let r = Rect::from_min_size(Pos2::new(anchor.left(), if below { anchor.bottom() + 4.0 } else { (anchor.top() - 4.0 - h).max(full.top() + 8.0) }), Vec2::new(anchor.width().max(pw).max(160.0), h));
            let pui = ui.new_child(egui::UiBuilder::new().layer_id(layer2).max_rect(full));
            let back = pui.interact(full, egui::Id::new("mask-pop-back"), egui::Sense::click());
            gfx::shadow(&p2, r, 8.0, pal.shadow_a);
            gfx::box_rect(&p2, r, 8.0, if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg }, pal.line);
            let mut pick = None;
            for (i, (v, l)) in opts.iter().enumerate() {
                let ir = Rect::from_min_size(Pos2::new(r.left() + 6.0, r.top() + 6.0 + i as f32 * item_h), Vec2::new(r.width() - 12.0, item_h));
                let resp = pui.interact(ir, egui::Id::new(("mask-pop-o", i)), egui::Sense::click()); crate::a11y::named(&resp);
                let sel = *v == cur;
                if resp.hovered() || sel { gfx::fill_rect(&p2, ir, 4.0, if sel { pal.accent_soft } else { pal.panel2 }); }
                gfx::text_in_line(&p2, ir.left() + 10.0, ir.top(), item_h, l, gfx::font(13.0, 400), pal.text);
                if resp.clicked() { pick = Some(v.clone()); }
            }
            if let Some(v) = pick {
                if key == "saved" { if let Some(s) = self.s.searches.iter().find(|s| s.name == v).cloned() { f.fill(&s); } } else { f.set(key, &v); }
                f.open = None;
            }
            else if back.clicked() && !r.contains(back.interact_pointer_pos().unwrap_or(r.center())) { f.open = None; }
        }
        if let Some(m) = toast { self.show_toast(&m, true); }
        if f.query != f.query_sent {
            f.query_sent = f.query.clone();
            f.query_err.clear();
            if !f.query.trim().is_empty() { self.db_check_query(&f.query); }
        }
        f.naming_shown = name_focus && f.naming.is_some();
        if save { self.mask_save(&mut f, false); }
        if drop_name { f.naming = None; }
        if forget { self.mask_forget(&mut f); }
        if close {
            let now = f.typed();
            let mut asked = f.leave == now;
            close = self.close_with_text(egui::Id::new(("mask-in", "white")), &mut asked, now != f.before, close);
            f.leave = now;
        }
        let out = match clicked {
            Some(0) => { f.reset(); Out::None }
            Some(1) => Out::Close,
            Some(_) => Out::Apply,
            None if close => Out::Close,
            None if enter && f.open.is_none() => Out::Apply,
            None => Out::None,
        };
        match out {
            Out::Close => {}
            Out::Apply => { if !self.mask_apply(&mut f) { self.db.form = Some(f); } }
            Out::None => self.db.form = Some(f),
        }
    }

    /// Shows "n games found" after a search with the mask, once the core has answered.
    pub(super) fn mask_found_toast(&mut self) {
        if std::mem::take(&mut self.db.toast_found) { self.show_toast(&tn("{n} game found", "{n} games found", self.db.view as i64, &[]), false); }
    }

    /// The core's answer about a query: empty when it can search with it
    pub(super) fn mask_query_answer(&mut self, query: &str, err: &str) {
        if let Some(f) = self.db.form.as_mut().filter(|f| f.query_sent == query) { f.query_err = err.to_string(); }
    }

    /// The short texts of the filters in use
    pub(super) fn mask_chips(&self) -> Vec<String> {
        pat::chips(self.mask_in_use().0.as_ref(), self.db.pos_filter.is_some(), self.db.pattern.as_ref(), self.db.mq.as_ref())
    }

    pub(super) fn mask_args(&self) -> Vec<String> {
        pat::filter_args(self.mask_in_use().0.as_ref(), self.db.pos_filter.as_deref(), self.db.pattern.as_ref(), self.db.mq.as_ref())
    }

    pub(super) fn mask_clear(&mut self) {
        self.terms_drop();
        self.db.mask = None; self.db.pattern = None; self.db.mq = None; self.db.pos_filter = None; self.db.result = 0;
        self.db_apply_filter();
    }

    /// A player was picked from the list: filters the games of this player with either colour, by the exact name. The
    /// rest of the mask stays.
    pub(super) fn mask_pick_player(&mut self, name: String) {
        self.terms_to_mask();
        let m = self.db.mask.get_or_insert_with(Mask::default);
        m.white = name; m.black.clear(); m.any_color = true; m.exact = true;
    }

    pub(super) fn mask_pick_event(&mut self, name: String) {
        self.terms_to_mask();
        let m = self.db.mask.get_or_insert_with(Mask::default);
        m.event = name; m.event_exact = true;
    }

    pub(super) fn mask_pick_eco(&mut self, code: String) {
        self.terms_to_mask();
        let m = self.db.mask.get_or_insert_with(Mask::default);
        m.eco_from = code.clone(); m.eco_to = code;
    }

    /// The games with this material for 8 plies, which is what the endgame index counts
    pub(super) fn mask_pick_ending(&mut self, mat: String) { self.db.pattern = Some(Pattern { mat, hold: 8, ..Default::default() }); }

    pub(super) fn mask_any(&self) -> bool { self.db.typed.has_terms() || self.db.term_err.is_some() || self.db.mask.is_some() || self.db.pattern.is_some() || self.db.mq.is_some() || self.db.pos_filter.is_some() }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reset_to_the_fields_of_the_start_is_no_change() {
        let mut f = MaskForm::new(None, None, None, false);
        f.before = f.typed();
        f.white = "Carlsen".into();
        f.reset();
        assert_eq!(f.typed(), f.before);
    }
}

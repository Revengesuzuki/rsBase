// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Database → Tools → "Player name spellings…": the C++ core (rsdb "names") finds different spellings of the same
//! player (the same words, initials, or a typing error in the surname). In the dialog the user picks the spelling to
//! keep in each group and switches groups off. Then rsdb "rename" rewrites the White and Black tags. Nothing is
//! written to disk before Save.

use egui::{Pos2, Rect, Vec2};

use super::RsApp;
use crate::wheel::DialogScroll as _;
use crate::gfx;
use crate::i18n::{format_int, t, tn, tv};
use crate::widgets::Kit;

/// A spelling: the name, the number of games, and the first and last year
#[derive(Clone, Debug)]
pub struct Spelling { pub name: String, pub games: u64, pub first: u64, pub last: u64 }

#[derive(Clone, Debug)]
pub struct NameGroup { pub spellings: Vec<Spelling>, pub keep: usize, pub on: bool, pub kind: u8 }

/// The dialog: the groups, how many the core found in all, and how many renames still wait for an answer
#[derive(Clone, Debug, Default)]
pub struct NamesDlg { pub groups: Vec<NameGroup>, pub total: usize, pub busy: bool }

const KIND_SHORT: u8 = 2;
const KIND_TYPO: u8 = 4;

/// Reads the rows of "names": nm, group, kind, name, games, first, last
pub fn parse_groups(rows: &[Vec<String>]) -> Vec<NameGroup> {
    let mut out: Vec<NameGroup> = vec![];
    let mut last_group = usize::MAX;
    for f in rows.iter().filter(|f| f.len() >= 7 && f[0] == "nm") {
        let num = |k: usize| f[k].parse::<u64>().unwrap_or(0);
        let g = num(1) as usize;
        let s = Spelling { name: f[3].clone(), games: num(4), first: num(5), last: num(6) };
        if g != last_group || out.is_empty() {
            let kind = num(2) as u8;
            // a possible typing error is only a guess, so such groups are switched off at first
            out.push(NameGroup { spellings: vec![], keep: 0, on: kind & KIND_TYPO == 0, kind });
            last_group = g;
        }
        out.last_mut().unwrap().spellings.push(s);
    }
    out.retain(|g| g.spellings.len() >= 2);
    out
}

fn years(s: &Spelling) -> String {
    match (s.first, s.last) {
        (0, _) => String::new(),
        (a, b) if a == b => a.to_string(),
        (a, b) => format!("{a}\u{2013}{b}"),
    }
}

impl RsApp {
    pub(super) fn names_answer(&mut self, r: Result<crate::rsdb::Reply, String>) {
        match r {
            Err(e) => self.show_toast(&e, true),
            Ok(r) => {
                let groups = parse_groups(&r.rows);
                if groups.is_empty() { self.show_toast(&t("Every player is written one way"), false); return; }
                let total = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(groups.len());
                self.db.names = Some(NamesDlg { groups, total, ..Default::default() });
            }
        }
    }

    /// The names are rewritten: the list is filtered again and the result is shown.
    pub(super) fn rename_answer(&mut self, r: Result<crate::rsdb::Reply, String>) {
        self.db.names = None;
        match r {
            Ok(r) => {
                let changed = r.info.first().and_then(|x| x.parse::<i64>().ok()).unwrap_or(0);
                self.db.tree_ready = false;
                self.db_apply_filter();
                self.show_toast(&tn("{n} game changed.", "{n} games changed.", changed, &[]), false);
            }
            Err(e) => self.show_toast(&e, true),
        }
    }

    fn names_apply(&mut self, d: &mut NamesDlg) {
        let mut lines = String::new();
        for g in d.groups.iter().filter(|g| g.on) {
            let keep = &g.spellings[g.keep].name;
            lines.push_str(keep);
            for s in g.spellings.iter().filter(|s| s.name != *keep) { lines.push('\t'); lines.push_str(&s.name); }
            lines.push('\n');
        }
        d.busy = self.db_rename_request(&lines);
        if !d.busy { self.show_toast(&t("The database core closed; reopen the database"), true); }
    }

    /// The list of the groups: a head with the reason and a switch, then a row for each spelling, with a mark on the
    /// one to keep
    pub(super) fn names_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.names.clone() else { return };
        let pal = self.pal;
        let w = 580.0f32.min(full.width() - 40.0);
        let inner = w - 42.0;
        let p0 = ui.painter().clone();
        let ilh = 13.0 * 1.45;
        let intro = gfx::galley_lines(&p0, &t("Each group is one player written in different ways. Click the spelling to keep; switch a group off to leave it as it is."), gfx::font(13.0, 400), pal.text, inner, ilh);
        let nlh = 12.5 * 1.45;
        let mut note = if self.db_can_save() { t("The changes are written to the file when you leave the database.") } else { String::new() };
        if d.total > d.groups.len() { note = format!("{} {}", tv("The first {shown} of {total} groups are shown.", &[("shown", &format_int(d.groups.len() as i64)), ("total", &format_int(d.total as i64))]), note); }
        let ng = gfx::galley_lines(&p0, &note, gfx::font(12.5, 400), pal.muted, inner, nlh);
        let head_h = 26.0;
        let row_h = 30.0;
        let gap = 12.0;
        let content_h: f32 = d.groups.iter().map(|g| head_h + g.spellings.len() as f32 * row_h).sum::<f32>() + gap * (d.groups.len() as f32 - 1.0).max(0.0);
        let list_h = content_h.min((full.height() - 300.0).clamp(180.0, 400.0));
        let intro_h = intro.rows.len() as f32 * ilh;
        let body_h = intro_h + 12.0 + list_h + 12.0 + ng.rows.len() as f32 * nlh;
        let on = d.groups.iter().filter(|g| g.on).count();
        let busy = d.busy;
        let ok = if busy { t("Renaming…") } else { tv("Unify {count}", &[("count", &tn("{n} group", "{n} groups", on as i64, &[]))]) };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "names", &t("Player name spellings"), w, body_h, &[t("Cancel"), ok]);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::paint_lines(&p, body.left(), body.top(), ilh, 13.0, intro, pal.text);
        let list = Rect::from_min_size(Pos2::new(body.left(), body.top() + intro_h + 12.0), Vec2::new(body.width(), list_h));
        gfx::hline(&p, list.left(), list.right(), list.top() - 6.0, pal.line_soft);
        gfx::hline(&p, list.left(), list.right(), list.bottom() + 6.0, pal.line_soft);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(list));
            cui.set_clip_rect(list);
            egui::ScrollArea::vertical().id_salt("names-list").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
                let top = ui.cursor().min.y;
                let p = ui.painter().clone();
                let right = list.right() - 12.0;   // room for the scroll bar
                let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
                let mut y = top;
                let lf = gfx::font(12.0, 500);
                let nf = gfx::font(14.0, 400);
                let kf = gfx::font(14.0, 600);
                let sf = gfx::font(12.5, 400);
                for (gi, g) in d.groups.iter_mut().enumerate() {
                    if gi > 0 { gfx::hline(&p, list.left(), right, y + gap / 2.0, pal.line_soft); y += gap; }
                    let why = if g.kind & KIND_TYPO != 0 { t("Possible typing error") } else if g.kind & KIND_SHORT != 0 { t("Initials or a shorter form") } else { t("Same name, written differently") };
                    let sw = Rect::from_min_size(Pos2::new(right - 30.0, y + (head_h - 18.0) / 2.0), Vec2::new(30.0, 18.0));
                    gfx::text_in_line(&p, list.left() + 2.0, y + 4.0, 18.0, &gfx::ellipsize(&p, &why, &lf, sw.left() - list.left() - 12.0), lf.clone(), pal.muted);
                    if kit.switch(sw, ("names-on", gi), g.on, "").clicked() && !busy { g.on = !g.on; }
                    y += head_h;
                    let a = if g.on { 1.0 } else { 0.45 };
                    for (si, s) in g.spellings.iter().enumerate() {
                        let r = Rect::from_min_size(Pos2::new(list.left(), y), Vec2::new(right - list.left(), row_h - 2.0));
                        let resp = kit.hit(r, ("names-row", gi, si), g.on && !busy);
                        let kept = g.keep == si;
                        if kept && g.on { gfx::fill_rect(&p, r, 6.0, pal.accent_soft); } else if g.on && resp.hovered() { gfx::fill_rect(&p, r, 6.0, pal.panel2); }
                        // the mark is a ring, filled for the spelling to keep
                        let c = Pos2::new(r.left() + 16.0, r.center().y);
                        p.circle_stroke(c, 6.0, egui::Stroke::new(1.2, crate::theme::with_alpha(if kept { pal.accent } else { pal.muted }, a)));
                        if kept { p.circle_filled(c, 3.2, crate::theme::with_alpha(pal.accent, a)); }
                        let mut stats = tn("{n} game", "{n} games", s.games as i64, &[]);
                        let yr = years(s);
                        if !yr.is_empty() { stats = format!("{stats} \u{b7} {yr}"); }
                        let stw = gfx::text_width(&p, &stats, sf.clone());
                        let nx = r.left() + 32.0;
                        let f = if kept { kf.clone() } else { nf.clone() };
                        let name_w = (r.right() - 10.0 - stw - 16.0 - nx).max(40.0);
                        let shown = gfx::ellipsize(&p, &s.name, &f, name_w);
                        let cut = shown != s.name;
                        gfx::text_vcenter(&p, nx, r.top(), r.height(), &shown, f, crate::theme::with_alpha(pal.text, a));
                        gfx::text_vcenter(&p, r.right() - 10.0 - stw, r.top(), r.height(), &stats, sf.clone(), crate::theme::with_alpha(pal.muted, a));
                        if g.on && !busy && resp.clicked() { g.keep = si; }
                        if cut { resp.on_hover_text(s.name.clone()); }
                        y += row_h;
                    }
                }
                kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(list.left(), top), Vec2::new(list.width(), content_h)), egui::Sense::hover());
            });
        }
        self.svg = svg;
        gfx::paint_lines(&p, body.left(), list.bottom() + 12.0, nlh, 12.5, ng, pal.muted);
        if busy { self.db.names = Some(d); return; }
        let clicked = if std::mem::take(&mut self.db.shot_names_apply) { Some(1) } else { clicked };
        if clicked == Some(1) {
            if on == 0 { self.show_toast(&t("Switch on at least one group"), false); self.db.names = Some(d); return; }
            self.names_apply(&mut d);
            if d.busy { self.db.names = Some(d); } else { self.db.names = None; }
            return;
        }
        self.db.names = if close || clicked == Some(0) { None } else { Some(d) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn row(g: &str, kind: &str, name: &str, n: &str) -> Vec<String> {
        ["nm", g, kind, name, n, "2001", "2005"].iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn groups_from_rows() {
        let rows = vec![
            row("0", "3", "Carlsen, Magnus", "900"), row("0", "3", "Carlsen, M", "20"),
            row("1", "4", "Kramnik, Vladimir", "50"), row("1", "4", "Kranmik, Vladimir", "1"),
            row("2", "1", "Lonely", "3"),
        ];
        let g = parse_groups(&rows);
        assert_eq!(g.len(), 2);
        assert_eq!(g[0].spellings[0].name, "Carlsen, Magnus");
        assert_eq!(g[0].keep, 0);
        assert!(g[0].on, "same words and initials start switched on");
        assert!(!g[1].on, "a possible typing error starts switched off");
        assert_eq!(years(&g[0].spellings[0]), "2001\u{2013}2005");
    }
}

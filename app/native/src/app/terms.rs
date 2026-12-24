// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The typed terms of the search field over the game list (crate::query reads them): what the list is filtered by when
//! terms and the search mask are both in use, the message about a term that cannot be read, and the help list with
//! examples.

use egui::{Key, Modifiers, Pos2, Rect, Vec2};

use super::RsApp;
use crate::gfx;
use crate::i18n::t;
use crate::pattern::Mask;
use crate::query;
use crate::theme;

const LINE: f32 = 13.0 * 1.45;

/// The examples of the help list
fn examples() -> Vec<(&'static str, String)> {
    vec![
        ("white:carlsen", t("White is this player")),
        ("black:\"van foreest\"", t("Black is this player; words with a space stand in quotation marks")),
        ("player:carlsen", t("One of the players, with either color")),
        ("event:olympiad", t("Event or site")),
        ("result:1-0", t("The result: 1-0, 0-1 or 1/2-1/2")),
        ("eco:B90-B99", t("Opening codes; eco:B9 means the same")),
        ("year:2015-2020", t("Years; also year:2020 or year:>2015")),
        ("elo:>2600", t("At least one player with this Elo; also elo:<2400 or elo:2400-2600")),
        ("bothelo:>2600", t("Both players with this Elo; also bothelo:2400-2600")),
        ("moves:40-60", t("Length of the game in moves; also moves:<25 or moves:>60")),
        ("speed:blitz,rapid", t("Time control: bullet, blitz, rapid, classical, correspondence, unknown")),
        ("medal:any", t("Games with a medal")),
    ]
}

impl RsApp {
    /// Reads the search field. A term that cannot be read, or that does not go together with the mask, sets the message.
    pub(super) fn terms_read(&mut self) {
        (self.db.typed, self.db.term_err) = query::read(&self.db.search, self.db.mask.as_ref(), self.db.result);
    }

    /// The mask and the result that the list is filtered by: the search mask and the typed terms together
    pub(super) fn mask_in_use(&self) -> (Option<Mask>, usize) {
        query::merge(self.db.mask.as_ref(), self.db.result, &self.db.typed).unwrap_or_else(|_| (self.db.mask.clone(), self.db.result))
    }

    /// The name of the player that the list is filtered by, or ""
    pub(super) fn mask_player(&self) -> String {
        self.mask_in_use().0.map(|m| if !m.white.is_empty() { m.white } else { m.black }).unwrap_or_default()
    }

    /// Moves the typed terms into the mask before the mask is changed by mouse; the plain words stay in the field
    pub(super) fn terms_to_mask(&mut self) {
        if !self.db.typed.has_terms() && self.db.term_err.is_none() { return; }
        (self.db.mask, self.db.result) = self.mask_in_use();
        self.db.search = self.db.typed.plain.clone();
        self.terms_read();
    }

    /// Takes the terms out of the search field, also one that cannot be read; the plain words stay
    pub(super) fn terms_drop(&mut self) {
        if !self.db.typed.has_terms() && self.db.term_err.is_none() { return; }
        self.db.search = std::mem::take(&mut self.db.typed.plain);
        self.terms_read();
    }

    /// The message about a wrong term, under the toolbar. Returns where the next line starts.
    pub(super) fn terms_message(&self, p: &egui::Painter, area: Rect, y: f32) -> f32 {
        let Some(e) = &self.db.term_err else { return y };
        let text = format!("{e} {}", t("The rest of the search is in use."));
        let g = gfx::galley_lines(p, &text, gfx::font(13.0, 500), self.pal.blunder, area.width(), LINE);
        let h = g.rows.len() as f32 * LINE;
        gfx::paint_lines(p, area.left(), y, LINE, 13.0, g, self.pal.blunder);
        y + h + 10.0
    }

    /// The help list under the search field. A click, or arrow keys and Enter, puts an example into the field.
    pub(super) fn terms_help(&mut self, ui: &mut egui::Ui, anchor: Rect) {
        let Some(mut cur) = self.db.term_help else { return };
        let pal = self.pal;
        let layer = crate::overflow::layer(egui::LayerId::new(egui::Order::Foreground, egui::Id::new("db-terms-help")));
        let p = ui.painter().clone().with_layer_id(layer);
        let full = ui.max_rect();
        let list = examples();
        let (mono, f) = (gfx::font(13.0, 600), gfx::font(13.0, 400));
        let c1 = list.iter().map(|e| gfx::text_width(&p, e.0, mono.clone())).fold(0.0, f32::max) + 18.0;
        let c2 = list.iter().map(|e| gfx::text_width(&p, &e.1, f.clone())).fold(0.0, f32::max);
        let w = (c1 + c2 + 32.0).clamp(420.0, 640.0).min(full.width() - 16.0);
        let intro = t("Terms with a colon narrow the list, and all of them have to be true. Words without a colon search player, event and ECO. Click an example to put it into the field.");
        let g = gfx::galley_lines(&p, &intro, f.clone(), pal.muted, w - 32.0, LINE);
        let head = g.rows.len() as f32 * LINE + 10.0;
        let rows: Vec<_> = list.iter().map(|e| gfx::galley_lines(&p, &e.1, f.clone(), pal.text, w - 32.0 - c1, LINE)).collect();
        let h = 12.0 + head + rows.iter().map(|r| r.rows.len() as f32 * LINE + 8.0).sum::<f32>() + 6.0;
        let r = Rect::from_min_size(Pos2::new(anchor.left().min(full.right() - 8.0 - w).max(full.left() + 8.0), anchor.bottom() + 4.0), Vec2::new(w, h));
        let (mut pick, mut close) = (None, false);
        ui.ctx().input_mut(|i| {
            if i.consume_key(Modifiers::NONE, Key::Escape) { close = true; }
            if i.consume_key(Modifiers::NONE, Key::ArrowDown) { cur = Some(cur.map_or(0, |c| (c + 1).min(list.len() - 1))); }
            if i.consume_key(Modifiers::NONE, Key::ArrowUp) { cur = cur.and_then(|c| c.checked_sub(1)); }
            if let Some(c) = cur { if i.consume_key(Modifiers::NONE, Key::Enter) { pick = Some(c); } }
        });
        let back = ui.interact(full, egui::Id::new("db-terms-back"), egui::Sense::click());
        if back.clicked() && back.interact_pointer_pos().is_some_and(|q| !r.contains(q) && !anchor.contains(q)) { close = true; }
        gfx::shadow(&p, r, 8.0, pal.shadow_a);
        gfx::box_rect(&p, r, 8.0, if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg }, pal.line);
        gfx::paint_lines(&p, r.left() + 16.0, r.top() + 12.0, LINE, 13.0, g, pal.muted);
        let cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
        cui.interact(r, egui::Id::new("db-terms-box"), egui::Sense::click());
        let mut y = r.top() + 12.0 + head;
        for (i, (e, g)) in list.iter().zip(rows).enumerate() {
            let ih = g.rows.len() as f32 * LINE + 8.0;
            let ir = Rect::from_min_size(Pos2::new(r.left() + 6.0, y), Vec2::new(w - 12.0, ih));
            let resp = cui.interact(ir, egui::Id::new(("db-terms-o", i)), egui::Sense::click());
            crate::a11y::label(&resp, &format!("{}: {}", e.0, e.1));
            if resp.hovered() || cur == Some(i) { gfx::fill_rect(&p, ir, 4.0, if cur == Some(i) { pal.accent_soft } else { pal.panel2 }); }
            gfx::text_in_line(&p, ir.left() + 10.0, y + 4.0, LINE, e.0, mono.clone(), pal.accent);
            gfx::paint_lines(&p, ir.left() + 10.0 + c1, y + 4.0, LINE, 13.0, g, pal.text);
            if resp.clicked() { pick = Some(i); }
            y += ih;
        }
        self.db.term_help = if close { None } else { Some(cur) };
        if let Some(i) = pick {
            // the list stays open, so that examples can be put together
            self.db.search = query::add(&self.db.search, list[i].0);
            self.db_apply_filter();
            let id = egui::Id::new("db-search");
            ui.ctx().memory_mut(|m| m.request_focus(id));
            if let Some(mut st) = egui::TextEdit::load_state(ui.ctx(), id) {
                st.cursor.set_char_range(Some(egui::text::CCursorRange::one(egui::text::CCursor::new(self.db.search.chars().count()))));
                st.store(ui.ctx(), id);
            }
        }
    }
}

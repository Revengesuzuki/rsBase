// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Right click in the game list → Change the game data: one field of all picked games gets the same text (rsdb
//! "settag"), such as the tournament of a file without one.

use egui::{Rect, Vec2};

use super::form;
use super::RsApp;
use crate::i18n::{t, tn};
use crate::widgets::Kit;

/// The PGN tag and its label
const FIELDS: [(&str, &str); 11] = [("Event", "Event"), ("Site", "Site"), ("Date", "Date"), ("Round", "Round"), ("White", "White"), ("Black", "Black"),
    ("WhiteElo", "White Elo"), ("BlackElo", "Black Elo"), ("ECO", "ECO"), ("TimeControl", "Time control"), ("Annotator", "Annotator")];

pub struct TagAsk { key: String, value: String, games: usize, open: bool, fresh: bool }

impl RsApp {
    /// What the picked games on the screen show in this column, if it is the same in all of them
    fn tag_now(&self, key: &str) -> String {
        let mut have = self.picked().into_iter().filter_map(|i| self.db.rows.get(&i)).map(|r| r.cell(key));
        let first = have.next().unwrap_or_default();
        if have.all(|v| v == first) && !first.starts_with('?') { first } else { String::new() }
    }

    pub(super) fn open_tag_ask(&mut self) {
        let games = self.picked().len();
        if games > 0 { self.jobs.tag_ask = Some(TagAsk { key: "Event".into(), value: self.tag_now("Event"), games, open: false, fresh: true }); }
    }

    pub(super) fn tag_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.jobs.tag_ask.take() else { return };
        let pal = self.pal;
        let w = 460.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let note = format!("{} {}", tn("{n} game gets this text.", "{n} games get this text.", a.games as i64, &[]), t("Leave the field empty to remove what is there."));
        let note_h = form::small_para_height(ui.painter(), &pal, iw, &note);
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "tag-ask", &t("Change the game data"), w, form::FIELD_H + 14.0 + note_h, &[t("Cancel"), t("Change")]);
        if close && a.open { close = false; a.open = false; }
        let p = ui.painter().clone().with_layer_id(layer);
        let opts: Vec<(String, String)> = FIELDS.iter().map(|f| (f.0.to_string(), t(f.1))).collect();
        let shown = opts.iter().find(|o| o.0 == a.key).map(|o| o.1.clone()).unwrap_or_default();
        let mut svg = std::mem::take(&mut self.svg);
        let (anchor, mut enter);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            if a.open { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (hit, r) = form::select_field(&mut kit, &p, body.left(), body.top(), 150.0, "tag-key", &t("Field"), &shown, a.open);
            anchor = r;
            let r = Rect::from_min_size(egui::Pos2::new(r.right() + 16.0, r.top()), Vec2::new(body.right() - r.right() - 16.0, r.height()));
            form::label(&p, &pal, r.left(), body.top(), &t("New text"));
            enter = form::text_field(&mut kit, &p, r, "tag-value", &mut a.value, "", 200, a.fresh);
            a.fresh = false;
            if hit { a.open = true; enter = false; }
            form::small_para(&p, &pal, body.left(), body.top() + form::FIELD_H + 14.0, iw, &note, None);
        }
        self.svg = svg;
        if a.open {
            let mut shut = false;
            if let Some(v) = form::select_popup(ui, full, &pal, anchor, &opts, &a.key, "tag-pop", &mut shut) { a.value = self.tag_now(&v); a.key = v; a.fresh = true; }
            if shut { a.open = false; }
        }
        if clicked == Some(1) || enter { self.pick_start_with("settag", a.key, a.value.trim().to_string()); return; }
        if !close && clicked != Some(0) { self.jobs.tag_ask = Some(a); }
    }
}

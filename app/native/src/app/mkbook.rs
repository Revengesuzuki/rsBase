// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Database → Tools → Opening book from these games: a Polyglot book of the first moves of the games in the list. The
//! core counts the moves and writes the file (rsdb "mkbook"); the result opens in the dialog of bookview.rs.

use std::collections::HashMap;

use egui::{Key, Rect};

use super::form;
use super::RsApp;
use crate::i18n::{t, tn};
use crate::widgets::Kit;

const MOVES: [u32; 7] = [6, 8, 10, 12, 15, 20, 30];
const TIMES: [u32; 7] = [1, 2, 3, 5, 10, 20, 50];

pub struct BookAsk { moves: u32, times: u32, side: &'static str, open: Option<&'static str> }

impl RsApp {
    pub(super) fn open_book_ask(&mut self) {
        // a single game is worth a book only when there are few of them
        let times = match self.db.view { 0..=500 => 1, 501..=20_000 => 2, _ => 5 };
        self.jobs.book_ask = Some(BookAsk { moves: 12, times, side: "both", open: None });
    }

    pub(super) fn book_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.jobs.book_ask.take() else { return };
        let pal = self.pal;
        let w = 460.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let col = ((iw - 32.0) / 3.0).floor();
        let note = format!("{} {}", t("The first moves of the games in the list become an opening book in the Polyglot format, which rsengine and most other engines read. A win counts two points for a move, a draw one."), t("Uses the current filter and sort."));
        let note_h = form::small_para_height(ui.painter(), &pal, iw, &note);
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "book-ask", &t("Opening book"), w, form::FIELD_H + 14.0 + note_h, &[t("Cancel"), t("Save as…")]);
        if close && a.open.is_some() { close = false; a.open = None; }
        let p = ui.painter().clone().with_layer_id(layer);
        let count = |v: &[u32], one: &str, many: &str| v.iter().map(|&n| (n.to_string(), tn(one, many, n as i64, &[]))).collect::<Vec<_>>();
        let sides = [("both", "Both sides"), ("white", "White"), ("black", "Black")];
        let fields = [("moves", t("Moves"), a.moves.to_string(), count(&MOVES, "{n} move", "{n} moves")), ("times", t("Played at least"), a.times.to_string(), count(&TIMES, "{n} time", "{n} times")),
            ("side", t("Side"), a.side.to_string(), sides.iter().map(|s| (s.0.to_string(), t(s.1))).collect())];
        let mut svg = std::mem::take(&mut self.svg);
        let mut anchors: HashMap<&'static str, Rect> = HashMap::new();
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            if a.open.is_some() { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            for (i, (key, label, cur, opts)) in fields.iter().enumerate() {
                let shown = opts.iter().find(|o| o.0 == *cur).map(|o| o.1.as_str()).unwrap_or_default();
                let (hit, r) = form::select_field(&mut kit, &p, body.left() + i as f32 * (col + 16.0), body.top(), col, &format!("book-{key}"), label, shown, a.open == Some(*key));
                anchors.insert(key, r);
                if hit { a.open = Some(key); }
            }
            form::small_para(&p, &pal, body.left(), body.top() + form::FIELD_H + 14.0, iw, &note, None);
        }
        self.svg = svg;
        if let Some((key, _, cur, opts)) = fields.iter().find(|f| Some(f.0) == a.open) {
            let mut shut = false;
            if let Some(v) = form::select_popup(ui, full, &pal, anchors[key], opts, cur, "book-pop", &mut shut) {
                match *key { "moves" => a.moves = v.parse().unwrap_or(a.moves), "times" => a.times = v.parse().unwrap_or(a.times), _ => a.side = sides.iter().find(|s| s.0 == v).map_or("both", |s| s.0) }
            }
            if shut { a.open = None; }
        }
        let enter = a.open.is_none() && ui.ctx().input(|i| i.key_pressed(Key::Enter));
        if clicked == Some(1) || enter {
            let name = std::path::Path::new(&self.db_file_name()).with_extension("bin");
            // for tests: the file to write, as the system's dialog would give it
            let to = std::env::var_os("RSBASE_MKBOOK").map(Into::into).or_else(|| rfd::FileDialog::new().add_filter("Polyglot", &["bin"]).set_file_name(name.to_string_lossy()).save_file());
            if let Some(f) = to { self.db_mkbook(&f.to_string_lossy(), a.moves * 2, a.times, a.side); return; }
        }
        if !close && clicked != Some(0) { self.jobs.book_ask = Some(a); }
    }
}

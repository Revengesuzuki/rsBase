// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The page for the first start: what the app can do, the theme, and a button to skip it. Nothing has to be filled
//! in. It appears only when there are no settings and no stored game yet.

use egui::{Pos2, Rect, Vec2};

use super::{RsApp, View};
use crate::gfx;
use crate::i18n::t;
use crate::theme::Palette;
use crate::widgets::Kit;

const KEY: &str = "rs.welcomed";

impl RsApp {
    /// Called once at the start.
    pub(super) fn welcome_check(&mut self, first_run: bool) {
        self.welcome = first_run && self.store.get(KEY).is_none();
        self.puzzles_here = self.welcome && super::training::puzzle_file().is_some();
    }

    pub(super) fn welcome_done(&mut self) {
        if !std::mem::take(&mut self.welcome) { return; }
        self.store.set(KEY, "1");
        self.s.save();
    }

    pub(super) fn welcome_view(&mut self, ui: &mut egui::Ui, body: Rect) {
        let pal = self.pal;
        let p = ui.painter().clone();
        let w = 640.0f32.min(body.width() - 48.0);
        let x0 = (body.center().x - w / 2.0).round();
        let mut y = body.top() + ((body.height() - 586.0) * 0.4).clamp(20.0, 120.0);
        let mut svg = std::mem::take(&mut self.svg);
        let mut act: Option<&'static str> = None;
        {
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            gfx::text_in_line(&p, x0, y, 30.0, &t("Where would you like to start?"), gfx::font(22.0, 600), pal.text);
            y += 30.0 + 18.0;
            let rows = [
                ("online", "download", t("Import my games"), t("Your finished games from Lichess or Chess.com, by user name")),
                ("chessbase", "open", t("Bring my ChessBase or Scid databases"), t("Open a .cbh, .2cbh, .cbv, .si4 or .si5 file; your files are only read")),
                ("gm", "trophy", t("Look through the titled players' games"), t("Over-the-board games from 2020 on, with the opening tree")),
                ("train", "target", t("Solve puzzles"), if self.puzzles_here { t("The puzzle set is already on your computer") } else { t("Rated puzzles from Lichess, after one download") }),
                ("live", "live", t("Follow a tournament"), t("Broadcasts on Lichess, with analysis as the moves come in")),
            ];
            for (key, icon, title, sub) in &rows {
                let r = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, 66.0));
                gfx::hline(&p, r.left(), r.right(), r.top(), pal.line_soft);
                let resp = kit.hit(r, ("welcome", *key), true);
                if resp.hovered() { gfx::fill_rect(&p, Rect::from_min_max(Pos2::new(r.left() - 12.0, r.top() + 3.0), Pos2::new(r.right() + 12.0, r.bottom() - 2.0)), 8.0, pal.panel2); }
                kit.icon(icon, Pos2::new(r.left() + 12.0, r.center().y), 20.0, pal.muted);
                let tf = gfx::font(14.5, 600);
                gfx::text_in_line(&p, r.left() + 42.0, r.top() + 13.0, 20.0, &gfx::ellipsize(&p, title, &tf, w - 80.0), tf, pal.text);
                let sf = gfx::font(13.0, 400);
                gfx::text_in_line(&p, r.left() + 42.0, r.top() + 34.0, 18.0, &gfx::ellipsize(&p, sub, &sf, w - 80.0), sf, pal.muted);
                kit.icon("next", Pos2::new(r.right() - 12.0, r.center().y), 14.0, pal.faint);
                if resp.clicked() { act = Some(key); }
                y += 66.0;
            }
            gfx::hline(&p, x0, x0 + w, y, pal.line_soft);
            y += 18.0;
            // theme and language on one line, then the button to skip the page
            let f = gfx::font(13.0, 400);
            let mut x = gfx::text_in_line(&p, x0, y, 24.0, &t("Theme"), f.clone(), pal.muted).right() + 14.0;
            for (key, label, on) in [("light", t("Light"), !pal.dark), ("dark", t("Dark"), pal.dark)] {
                let lf = gfx::font(13.0, if on { 600 } else { 400 });
                let tw = gfx::text_width(&p, &label, lf.clone());
                let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(tw + 20.0, 24.0));
                let resp = kit.hit(r, ("welcome", key), true);
                if on { gfx::box_rect(&p, r, 4.0, pal.panel2, pal.line); } else if resp.hovered() { gfx::fill_rect(&p, r, 4.0, pal.panel2); }
                gfx::text_in_line(&p, x + 10.0, y, 24.0, &label, lf, pal.text);
                if resp.clicked() { act = Some(key); }
                x = r.right() + 4.0;
            }
            link(&mut kit, &p, &pal, x + 20.0, y, "settings", &t("Language and engine settings"), &mut act);
            y += 24.0 + 22.0;
            link(&mut kit, &p, &pal, x0, y, "board", &t("Start with an empty board"), &mut act);
        }
        self.svg = svg;
        let ctx = ui.ctx().clone();
        match act {
            Some(k @ ("light" | "dark")) => { self.s.theme = k.into(); self.s.save(); self.pal = Palette::for_theme(k); self.apply_style(&ctx); }
            Some(k) => {
                self.welcome_done();
                match k {
                    "online" => { self.view = View::Database; self.open_online(); }
                    "chessbase" => { self.view = View::Database; self.db_pick_database(&ctx); }
                    "gm" => { self.view = View::Database; self.db_open_gm(&ctx); }
                    "train" => self.open_training_menu(&ctx),
                    "live" => self.view = View::Live,
                    "settings" => self.settings_at(3),
                    _ => self.view = View::Analysis,
                }
            }
            None => {}
        }
    }
}

/// A link: plain text, underlined when the mouse is over it
fn link(kit: &mut Kit, p: &egui::Painter, pal: &Palette, x: f32, y: f32, key: &'static str, label: &str, act: &mut Option<&'static str>) {
    let f = gfx::font(13.0, 500);
    let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(gfx::text_width(p, label, f.clone()), 24.0));
    let resp = kit.hit(r, ("welcome", key), true);
    gfx::text_in_line(p, x, y, 24.0, label, f, if resp.hovered() { pal.text } else { pal.accent });
    if resp.hovered() { gfx::hline(p, r.left(), r.right(), r.bottom() - 3.0, pal.text); }
    if resp.clicked() { *act = Some(key); }
}

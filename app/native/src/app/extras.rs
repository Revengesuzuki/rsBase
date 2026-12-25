// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Smaller features: the diagram of the board (save as SVG, copy as an image), the game as an animated picture, and PGN
//! and FEN files dropped on the window

use egui::Pos2;

use super::RsApp;
use crate::chess::game::ShapeColor;
use crate::chess::pgn;
use crate::i18n::{t, tn, tv};

pub(super) fn hex(c: egui::Color32) -> String { format!("#{:02x}{:02x}{:02x}", c.r(), c.g(), c.b()) }

impl RsApp {
    /// The board as it is on the screen (orientation, last move, arrows and squares), with a caption below it if
    /// wanted
    pub(super) fn diagram_svg(&self, size: f32, caption: bool) -> String {
        let n = self.game.cur();
        let (light, dark) = crate::theme::board_colors(&self.s.board_theme);
        let q = size / 8.0;
        let flip = self.flipped;
        let xy = |s: u8| { let (f, r) = ((s % 8) as f32, (s / 8) as f32); if flip { ((7.0 - f) * q, r * q) } else { (f * q, (7.0 - r) * q) } };
        let h = if caption { size + 28.0 } else { size };
        let mut out = vec![format!("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 {size} {h}\" width=\"{size}\" height=\"{h}\">"),
            format!("<rect width=\"{size}\" height=\"{h}\" fill=\"#ffffff\"/>")];
        for s in 0..64u8 {
            let (x, y) = xy(s);
            let is_light = ((s % 8) + s / 8) % 2 == 1;
            out.push(format!("<rect x=\"{x}\" y=\"{y}\" width=\"{q}\" height=\"{q}\" fill=\"{}\"/>", hex(if is_light { light } else { dark })));
        }
        if let Some(m) = n.mv.filter(|_| self.s.last_move) { for s in [m.from, m.to] { let (x, y) = xy(s); out.push(format!("<rect x=\"{x}\" y=\"{y}\" width=\"{q}\" height=\"{q}\" fill=\"rgba(222,210,80,0.45)\"/>")); } }
        for s in 0..64u8 {
            let p = n.pos.board[s as usize];
            if p == 0 { continue; }
            let (x, y) = xy(s);
            let m = crate::pieces::markup(p, &self.s.piece_style);
            let inner = m.replacen("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">", "", 1).replace("</svg>", "");
            out.push(format!("<g transform=\"translate({x} {y}) scale({})\">{inner}</g>", q / 100.0));
        }
        for sh in &n.shapes {
            let c = match sh.color { ShapeColor::Green => "#15781b", ShapeColor::Red => "#c0392b", ShapeColor::Blue => "#2868c6", ShapeColor::Yellow => "#d4a010" };
            let (x1, y1) = xy(sh.from);
            let (x2, y2) = xy(sh.to);
            if sh.from == sh.to { out.push(format!("<circle cx=\"{}\" cy=\"{}\" r=\"{}\" fill=\"none\" stroke=\"{c}\" stroke-width=\"{}\" opacity=\"0.8\"/>", x1 + q / 2.0, y1 + q / 2.0, q * 0.45, q * 0.07)); }
            else { out.push(format!("<line x1=\"{}\" y1=\"{}\" x2=\"{}\" y2=\"{}\" stroke=\"{c}\" stroke-width=\"{}\" stroke-linecap=\"round\" opacity=\"0.75\"/>", x1 + q / 2.0, y1 + q / 2.0, x2 + q / 2.0, y2 + q / 2.0, q * 0.16)); }
        }
        if caption {
            let to_move = if n.pos.turn == crate::chess::position::Color::W { t("White to move") } else { t("Black to move") };
            let who: Vec<&str> = ["White", "Black"].iter().filter_map(|k| self.game.header(k)).filter(|v| !v.is_empty() && *v != "?").collect();
            let text = if who.is_empty() { to_move } else { format!("{} · {to_move}", who.join(" – ")) };
            let esc = text.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;");
            out.push(format!("<text x=\"4\" y=\"{}\" font-family=\"Segoe UI, Arial, sans-serif\" font-size=\"15\" fill=\"#222\">{esc}</text>", size + 19.0));
        }
        out.push("</svg>".into());
        out.join("")
    }

    /// The menu of the image button under the board, with the two actions for diagrams. It opens above the button.
    pub(super) fn open_diagram_menu(&mut self, at: Pos2) {
        self.menu = Some(super::deep::Menu { at: Pos2::new(at.x - 20.0, at.y - 150.0), items: vec![
            Some((t("Save diagram as SVG…"), String::new(), "dsvg")), Some((t("Copy diagram as image"), String::new(), "dcopy")),
            Some((t("Save the game as an animated GIF…"), String::new(), if self.game.node(self.game.root).children.is_empty() { "" } else { "dgif" })),
        ] });
    }

    pub(super) fn diagram_save(&mut self) {
        let svg = self.diagram_svg(640.0, true);
        if let Some(p) = rfd::FileDialog::new().add_filter("SVG", &["svg"]).set_file_name("diagram.svg").save_file() {
            match crate::settings::write_atomic(&p, svg) { Ok(_) => self.show_toast(&t("Diagram saved"), false), Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &crate::i18n::io_err(&e))]), true) }
        }
    }

    /// Copies the picture without the caption, because the SVG renderer used here draws no text.
    pub(super) fn diagram_copy(&mut self, ctx: &egui::Context) {
        let svg = self.diagram_svg(640.0, false);
        match crate::gfx::rasterize(&svg, 640, 640) {
            Some(img) => { ctx.copy_image(img); self.show_toast(&t("Diagram copied; paste it into a document or chat"), false); }
            None => self.show_toast(&t("Could not copy the image here; use “Save diagram as SVG” instead"), true),
        }
    }

    /// The moves up to the one on the board and on to the end of their line, one second each, seen as the board stands
    pub(super) fn gif_save(&mut self, ctx: &egui::Context) {
        const PX: u32 = 480;
        let name = format!("{}.gif", crate::printdoc::game_file_name(&self.game));
        // for tests: the file to write, as the system's dialog would give it
        let to = std::env::var_os("RSBASE_GIF").map(Into::into).or_else(|| rfd::FileDialog::new().add_filter("GIF", &["gif"]).set_file_name(name).save_file());
        let Some(path) = to else { return };
        let g = &self.game;
        let mut line = g.path(g.current);
        while let Some(&c) = g.node(line.last().copied().unwrap_or(g.root)).children.first() { line.push(c); }
        let boards: Vec<_> = std::iter::once(g.root).chain(line).map(|n| { let n = g.node(n); (n.pos, n.mv.map(|m| (m.from, m.to))) }).collect();
        let (light, dark) = crate::theme::board_colors(&self.s.board_theme);
        let (light, dark, flip, style) = (hex(light), hex(dark), self.flipped, self.s.piece_style.clone());
        let (tx, rx) = std::sync::mpsc::channel();
        self.gif = Some(rx);
        let ctx = ctx.clone();
        std::thread::spawn(move || {
            let last = boards.len() - 1;
            let frames: Option<Vec<_>> = boards.iter().enumerate().map(|(i, (pos, mv))| {
                let img = crate::gfx::rasterize(&crate::printdoc::board_svg(pos, *mv, flip, &style, (&light, &dark), "#ded250"), PX, PX)?;
                Some(crate::gif::Frame { rgb: img.pixels().iter().map(|c| [c.r(), c.g(), c.b()]).collect(), ms: if i == last { 4000 } else { 1000 } })
            }).collect();
            let bytes = frames.and_then(|f| crate::gif::encode(PX as usize, PX as usize, &f));
            let _ = tx.send(bytes.ok_or_else(|| std::io::ErrorKind::InvalidData.into()).and_then(|b| crate::settings::write_atomic(&path, b)));
            ctx.request_repaint();
        });
    }

    pub(super) fn gif_pump(&mut self) {
        let Some(r) = self.gif.as_ref().and_then(|rx| rx.try_recv().ok()) else { return };
        self.gif = None;
        match r { Ok(_) => self.show_toast(&t("Animation saved"), false), Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &crate::i18n::io_err(&e))]), true) }
    }

    /// Files dropped on the window: a FEN or a single game goes to the board, several games open as a database, and a
    /// ChessBase database is imported.
    pub(super) fn dropped_files(&mut self, ctx: &egui::Context) {
        let files = ctx.input(|i| i.raw.dropped_files.clone());
        let Some(f) = files.into_iter().next() else { return };
        let path = f.path().to_path_buf();
        if !path.as_os_str().is_empty() { self.open_path(ctx, &path); }
    }

    /// Opens a file that was dropped on the window or named when rsBase was started.
    pub(super) fn open_path(&mut self, ctx: &egui::Context, path: &std::path::Path) {
        self.welcome = false;
        let name = path.file_name().map(|n| n.to_string_lossy().to_lowercase()).unwrap_or_default();
        if super::cbimport::is_foreign(&name) { let p = path.to_string_lossy().to_string(); self.cb_import(ctx, &p); return; }
        if let Some(why) = crate::i18n::why_unreadable(path) { self.show_toast(&tv("Could not open: {message}", &[("message", &why)]), true); return; }
        if !(name.ends_with(".pgn") || name.ends_with(".txt") || name.ends_with(".fen")) { self.show_toast(&t("Drop a PGN file, a ChessBase or Scid database, or a text file with a FEN"), true); return; }
        let size = std::fs::metadata(path).map(|m| m.len()).unwrap_or(0);
        let p = path.to_string_lossy().to_string();
        if size > 64 * 1024 * 1024 { self.view = super::View::Database; self.db_open(ctx, &p, "user"); return; }
        let bytes = match std::fs::read(path) { Ok(b) => b, Err(e) => { self.show_toast(&tv("Could not open: {message}", &[("message", &crate::i18n::io_err(&e))]), true); return; } };
        let text = super::mygames::decode(bytes);
        let one = text.trim();
        if !one.contains('\n') && crate::chess::position::Position::from_fen(one, false).is_ok() { if self.open_new_game(one) { self.view = super::View::Analysis; self.show_toast(&t("FEN loaded"), false); } return; }
        match pgn::count_games(&text) {
            0 if name.ends_with(".fen") => self.cb_import(ctx, &p),
            0 => self.show_toast(&t("No games found in this file"), true),
            1 => { if self.open_pgn_text(&text, "") { self.mark_clean(); self.view = super::View::Analysis; } }
            n => {
                self.view = super::View::Database;
                self.db_open(ctx, &p, "user");
                self.show_toast(&tv("{count} opened as a database", &[("count", &tn("{n} game", "{n} games", n as i64, &[]))]), false);
            }
        }
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Print, PDF and HTML for the game on the board (Ctrl+P, ⋯ menu) and for games of the database (Tools menu). The
//! document is made in printdoc.rs. The app has no print dialog of its own. "Print or PDF…" therefore opens the
//! document in the system's browser, whose print dialog appears at once and can also save a PDF ("Save as PDF" /
//! "Microsoft Print to PDF"). "Save as HTML…" and "Save as EPUB…" (epub.rs) write a file to a
//! place that the user chooses.

use egui::{Pos2, Rect, Vec2};

use super::RsApp;
use crate::chess::game::Game;
use crate::gfx;
use crate::i18n::{t, tn, tv};
use crate::printdoc::{self, Opts, DIAGRAM_NAG};
use crate::widgets::Kit;

pub const MAX_PRINT_GAMES: usize = 200;
const OPT_KEY: &str = "rs.print.v1";

/// The dialog with the options: the games, the name of the document, and which options apply
#[derive(Clone)]
pub struct PrintDlg { pub title: String, pub name: String, pub games: Vec<Game>, pub show: [bool; 4], pub on: [bool; 4], pub flip: bool }

fn any_node(games: &[Game], test: impl Fn(&Game, usize) -> bool) -> bool { games.iter().any(|g| (0..g.nodes.len()).any(|i| i != g.root && test(g, i))) }

/// Opens a file with the program that the system uses for it (the browser for .html).
pub fn open_with_system(path: &std::path::Path) -> std::io::Result<()> {
    #[cfg(windows)]
    { std::process::Command::new(crate::pzfetch::windows_file("explorer.exe").unwrap_or_else(|| "explorer".into())).arg(path).spawn().map(|_| ()) }
    #[cfg(target_os = "macos")]
    { std::process::Command::new("/usr/bin/open").arg(path).spawn().map(|_| ()) }
    #[cfg(all(unix, not(target_os = "macos")))]
    { std::process::Command::new("xdg-open").arg(path).spawn().map(|_| ()) }
}

/// The folder for pages to print. On a computer with several users the first one owns "rsBase print", and the others
/// get a folder with a number.
pub(super) fn page_dir(temp: &std::path::Path) -> std::path::PathBuf {
    let ours = |d: &std::path::Path| {
        let probe = d.join(format!("probe-{}", std::process::id()));
        std::fs::create_dir_all(d).and_then(|_| std::fs::write(&probe, b"")).and_then(|_| std::fs::remove_file(&probe)).is_ok()
    };
    let first = temp.join("rsBase print");
    if ours(&first) { return first; }
    (2..50).map(|k| temp.join(format!("rsBase print {k}"))).find(|d| ours(d)).unwrap_or(first)
}

const LH: f32 = 13.5 * 1.45;

impl RsApp {
    fn print_dialog(&mut self, title: String, games: Vec<Game>, name: String) {
        let saved = self.store.get(OPT_KEY).unwrap_or("").to_string();
        let get = |k: &str, def: bool| if saved.contains(&format!("\"{k}\":true")) { true } else if saved.contains(&format!("\"{k}\":false")) { false } else { def };
        let has_vars = any_node(&games, |g, i| g.node(i).parent.is_some_and(|p| g.node(p).children.len() > 1));
        // the training questions are printed with the comments
        let has_cmt = games.iter().any(|g| !g.node(g.root).comment.is_empty() || g.node(g.root).quiz.is_some()) || any_node(&games, |g, i| !g.node(i).comment.is_empty() || !g.node(i).pre_comment.is_empty() || g.node(i).quiz.is_some());
        let has_diag = any_node(&games, |g, i| g.node(i).nags.contains(&DIAGRAM_NAG));
        let has_clk = any_node(&games, |g, i| !g.node(i).time_text().is_empty());
        let flip = games.len() == 1 && self.flipped;
        self.print = Some(PrintDlg { title, name, show: [has_vars, has_cmt, has_diag, has_clk],
            on: [get("variations", true), get("comments", true), get("diagrams", true), get("clocks", false)], games, flip });
    }

    /// Ctrl+P and the ⋯ menu: the game on the board
    pub(super) fn print_game(&mut self) {
        let g = self.game.clone();
        if g.node(g.root).children.is_empty() && g.node(g.root).comment.is_empty() && g.start_fen == crate::chess::position::START_FEN { self.show_toast(&t("There are no moves to print yet"), false); return; }
        let name = printdoc::game_file_name(&g);
        self.print_dialog(t("Print or save the game"), vec![g], name);
    }

    /// Tools menu: the first games of the list, with its filter and order. The job for selected games reads them.
    pub(super) fn print_db_start(&mut self) {
        if self.db.view == 0 { self.show_toast(&t("No games to print"), false); return; }
        if self.db.job.is_some() { return; }
        let n = self.db.view.min(MAX_PRINT_GAMES);
        self.db.job = Some(super::rowmenu::PickJob { kind: "print", idx: (0..n).collect(), gids: vec![], texts: vec![], done: 0, chunks: 0, busy: false, target: String::new(), label: String::new() });
        self.pick_step();
    }

    pub(super) fn print_db_texts(&mut self, texts: &[String]) {
        let games: Vec<Game> = texts.iter().filter_map(|x| crate::chess::pgn::parse_game(x).ok()).collect();
        if games.is_empty() { self.show_toast(&t("No games to print"), false); return; }
        let base = self.db.title_text().trim_end_matches(".pgn").trim_end_matches(".PGN").to_string();
        let base = if base.is_empty() { t("Games") } else { base };
        let name = format!("{base} ({})", tn("{n} game", "{n} games", games.len() as i64, &[]));
        self.print_dialog(t("Print or save games"), games, name);
    }

    fn print_opts(&mut self, d: &PrintDlg) -> Opts {
        let keys = ["variations", "comments", "diagrams", "clocks"];
        let json = keys.iter().zip(d.on).map(|(k, v)| format!("\"{k}\":{v}")).collect::<Vec<_>>().join(",");
        self.store.set(OPT_KEY, &format!("{{{json}}}"));
        Opts { variations: d.on[0], comments: d.on[1], diagrams: d.on[2], clocks: d.on[3], flip: d.flip }
    }

    /// Asks for the place and writes the games there as one page (HTML) or as an e-book (EPUB)
    fn print_save(&mut self, d: &PrintDlg, epub: bool) {
        let o = self.print_opts(d);
        let (kind, ext): (&str, &[&str]) = if epub { ("EPUB", &["epub"]) } else { ("HTML", &["html", "htm"]) };
        let Some(p) = rfd::FileDialog::new().add_filter(kind, ext).set_file_name(format!("{}.{}", d.name, ext[0])).save_file() else { return };
        let (style, lang) = (&self.s.piece_style, crate::i18n::lang());
        let data = if epub { crate::epub::book(&d.name, &d.games, o, style, lang, crate::crashlog::now_ms()) }
            else { Ok(printdoc::html_file(&d.name, &printdoc::games_doc(&d.games, o, style), lang, false).into_bytes()) };
        match data.and_then(|x| crate::settings::write_atomic(&p, x)) {
            Ok(()) => self.show_toast(&tv("Saved: {path}", &[("path", &p.to_string_lossy())]), false),
            Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &crate::i18n::io_err(&e))]), true),
        }
    }

    fn print_in_browser(&mut self, d: &PrintDlg) {
        let o = self.print_opts(d);
        let doc = printdoc::games_doc(&d.games, o, &self.s.piece_style);
        let dir = page_dir(&std::env::temp_dir());
        // a new file for every print, so that a browser tab that is still open keeps its document
        let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|x| x.as_millis()).unwrap_or(0);
        let path = dir.join(format!("print-{stamp}.html"));
        let res = std::fs::write(&path, printdoc::html_file(&d.name, &doc, crate::i18n::lang(), true)).and_then(|_| open_with_system(&path));
        if res.is_err() { self.show_toast(&t("Printing is not available here; use Save as HTML and print the file from a browser"), true); }
    }

    /// The dialog: a line when there are several games, the options that apply, "Diagrams from Black’s side", and a
    /// hint
    pub(super) fn print_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.print.clone() else { return };
        let pal = self.pal;
        let w = 600.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let p0 = ui.painter().clone();
        let labels = [t("Variations"), t("Comments"), t("Diagrams after the marked moves (right-click a move → Diagram after this move)"), t("Clock times")];
        let flip_label = t("Diagrams from Black’s side");
        let hint = t("For a PDF choose “Save as PDF” (or “Microsoft Print to PDF”) as the printer. The HTML file opens in any browser and needs nothing else.") + " " + &t("An EPUB is for e-book readers; its text has the size that is set there.");
        let lead = if d.games.len() > 1 { tv("{count}, each on a new page.", &[("count", &tn("{n} game", "{n} games", d.games.len() as i64, &[]))]) } else { String::new() };
        let gap = 12.0;
        let line_h = |s: &str, size: f32, lh: f32, width: f32| gfx::galley_lines(&p0, s, gfx::font(size, 400), pal.text, width, lh).rows.len() as f32 * lh;
        let mut rows: Vec<(usize, f32)> = vec![];   // (item: 0..3 options, 4 flip, 5 first line, 6 hint; height)
        if !lead.is_empty() { rows.push((5, line_h(&lead, 14.0, 14.0 * 1.45, bw))); }
        for (i, l) in labels.iter().enumerate() { if d.show[i] { rows.push((i, line_h(l, 13.5, LH, bw - 23.0).max(17.0))); } }
        rows.push((4, line_h(&flip_label, 13.5, LH, bw - 23.0).max(17.0)));
        rows.push((6, line_h(&hint, 12.0, 17.4, bw)));
        let body_h: f32 = rows.iter().map(|r| r.1).sum::<f32>() + gap * (rows.len() as f32 - 1.0);
        let buttons = [t("Cancel"), t("Save as EPUB…"), t("Save as HTML…"), t("Print or PDF…")];
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "print", &d.title.clone(), w, body_h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut y = body.top();
            for (item, h) in &rows {
                match *item {
                    5 => { let g = gfx::galley_lines(&p, &lead, gfx::font(14.0, 400), pal.text, bw, 14.0 * 1.45); gfx::paint_lines(&p, body.left(), y, 14.0 * 1.45, 14.0, g, pal.text); }
                    6 => { let g = gfx::galley_lines(&p, &hint, gfx::font(12.0, 400), pal.muted, bw, 17.4); gfx::paint_lines(&p, body.left(), y, 17.4, 12.0, g, pal.muted); }
                    k => {
                        let (text, on) = if k == 4 { (flip_label.clone(), d.flip) } else { (labels[k].clone(), d.on[k]) };
                        let g = gfx::galley_lines(&p, &text, gfx::font(13.5, 400), pal.text, bw - 23.0, LH);
                        let tw = g.rows.iter().map(|r| r.rect().width()).fold(0.0, f32::max);
                        let r = Rect::from_min_size(Pos2::new(body.left(), y), Vec2::new(23.0 + tw, *h));
                        let resp = kit.hit(r, ("print-chk", k), true);
                        let bx = Rect::from_min_size(Pos2::new(body.left(), y + 2.0), Vec2::splat(15.0));
                        if on { gfx::fill_rect(&p, bx, 3.0, pal.accent); kit.icon("check", bx.center(), 13.0, pal.accent_ink); }
                        else { gfx::box_rect(&p, bx, 3.0, pal.panel, if resp.hovered() { pal.muted } else { pal.faint }); }
                        gfx::paint_lines(&p, body.left() + 23.0, y, LH, 13.5, g, pal.text);
                        if resp.clicked() { if k == 4 { d.flip = !d.flip; } else { d.on[k] = !d.on[k]; } }
                    }
                }
                y += h + gap;
            }
        }
        self.svg = svg;
        match clicked {
            Some(k @ 1..=2) => { self.print = None; self.print_save(&d, k == 1); }
            Some(3) => { self.print = None; self.print_in_browser(&d); }
            Some(_) => self.print = None,
            None => self.print = if close { None } else { Some(d) },
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_folder_of_another_user_does_not_stop_the_printing() {
        let temp = std::env::temp_dir().join(format!("rsbase-print-test-{}", std::process::id()));
        std::fs::create_dir_all(&temp).unwrap();
        assert_eq!(page_dir(&temp), temp.join("rsBase print"));
        // a file in its place cannot be written to either, and that holds for an administrator too
        std::fs::remove_dir(temp.join("rsBase print")).unwrap();
        std::fs::write(temp.join("rsBase print"), "").unwrap();
        assert_eq!(page_dir(&temp), temp.join("rsBase print 2"));
        std::fs::remove_dir_all(&temp).unwrap();
    }
}

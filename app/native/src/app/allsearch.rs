// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! One search in every database of the start page. A second database core opens the files one after another only to
//! read them ("open <path> look" in engine/src/db/rsdb.cpp) and counts the games that match, so the open database
//! stays as it is. A click on a database opens it with the search in place.

use egui::{Pos2, Rect, Vec2};

use super::RsApp;
use crate::gfx;
use crate::i18n::{t, t_err, tn};
use crate::pattern::{self as pat, SavedSearch};
use crate::rsdb::{DbEvent, Rsdb, State};
use crate::wheel::DialogScroll as _;

const ROW: f32 = 34.0;

#[derive(Clone, Debug, PartialEq)]
enum Found { Not, Games(u64), Error(String) }

struct Row { path: String, kind: &'static str, title: String, found: Found }

enum Asked { Open(u64), Filter(u64) }

pub struct AllSearch {
    pub q: SavedSearch,
    /// the position on the analysis board, when the search asks for it
    fen: Option<String>,
    rows: Vec<Row>,
    /// the row that is searched; rows.len() at the end
    at: usize,
    be: Rsdb,
    asked: Option<Asked>,
    percent: Option<u64>,
    /// a database was opened from the list; the button on the start page brings the list back
    hidden: bool,
    /// the row whose database is being opened
    opening: Option<usize>,
}

impl AllSearch {
    fn new(q: SavedSearch, fen: Option<String>, rows: Vec<Row>) -> Self {
        AllSearch { q, fen, rows, at: 0, be: Rsdb::new(), asked: None, percent: None, hidden: false, opening: None }
    }

    fn running(&self) -> bool { self.at < self.rows.len() }

    /// Ends the core. A database that was being searched is searched again from its start if the search goes on.
    fn release(&mut self) { self.be.stop(); self.asked = None; self.percent = None; }

    fn stop(&mut self) { self.at = self.rows.len(); self.release(); }

    fn total(&self) -> (u64, usize) {
        let n: Vec<u64> = self.rows.iter().filter_map(|r| if let Found::Games(n @ 1..) = r.found { Some(n) } else { None }).collect();
        (n.iter().sum(), n.len())
    }

    fn done(&mut self, f: Found) {
        if let Some(r) = self.rows.get_mut(self.at) { r.found = f; }
        self.at += 1;
        self.asked = None;
        self.percent = None;
        if !self.running() { self.release(); }
    }

    /// Takes the answers of the core and asks the next question
    fn step(&mut self) {
        self.be.poll();
        for e in std::mem::take(&mut self.be.events) {
            if let DbEvent::Progress(what, done, all) = e { if what != "tree" { self.percent = Some(done * 100 / all.max(1)); } }
        }
        if !self.be.ready() && self.be.state != State::Starting {
            // the core could not be started, or it ended in the middle of a database
            self.done(Found::Error("The database core closed".into()));
            return;
        }
        match self.asked {
            Some(Asked::Open(id)) => match self.be.take(id) {
                Some(Ok(_)) => {
                    self.percent = None;
                    let args = pat::filter_args(self.q.mask.as_ref(), self.fen.as_deref(), self.q.pattern.as_ref(), self.q.moves.as_ref());
                    match self.be.request("filter", &args.iter().map(|a| a.as_str()).collect::<Vec<_>>()) {
                        Some(id) => self.asked = Some(Asked::Filter(id)),
                        None => self.done(Found::Error("The database core closed".into())),
                    }
                }
                Some(Err(e)) => self.done(Found::Error(e)),
                None => {}
            },
            Some(Asked::Filter(id)) => match self.be.take(id) {
                Some(Ok(r)) => self.done(Found::Games(r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0))),
                Some(Err(e)) => self.done(Found::Error(e)),
                None => {}
            },
            None => {}
        }
        if self.running() && self.asked.is_none() && self.be.ready() {
            match crate::i18n::why_unreadable(std::path::Path::new(&self.rows[self.at].path)) {
                Some(why) => self.done(Found::Error(why)),
                None => self.asked = self.be.request("open", &[&self.rows[self.at].path, "look"]).map(Asked::Open),
            }
        }
    }
}

impl RsApp {
    /// The button on the start page: the list of an earlier search, or the fields for a new one
    pub(super) fn all_open(&mut self, ctx: &egui::Context) {
        if let Some(a) = self.db.all.as_mut() { a.hidden = false; return; }
        self.all_ask(ctx);
    }

    fn all_ask(&mut self, ctx: &egui::Context) {
        // the open core checks a position query while it is typed
        if !self.db_backend(ctx) { self.show_toast(&t("Database files need the rsengine database core"), true); return; }
        self.open_mask_all();
    }

    pub(super) fn all_start(&mut self, q: SavedSearch) {
        let fen = q.position.then(|| self.game.pos().to_fen());
        let rows = self.all_files().into_iter().map(|(path, kind, title)| Row { path, kind, title, found: Found::Not }).collect();
        self.db.all = Some(AllSearch::new(q, fen, rows));
    }

    /// The core of the search must let go of a file before another one replaces it, see db_save_here.
    pub(super) fn all_release(&mut self, path: &str) {
        if let Some(a) = self.db.all.as_mut() { if a.rows.get(a.at).is_some_and(|r| r.path == path) { a.release(); } }
    }

    /// Goes on with the search, also while its list is hidden
    pub(super) fn all_pump(&mut self, ctx: &egui::Context) {
        let saving = self.db_saving();
        let engine = self.engine_path_for_db();
        let Some(a) = self.db.all.as_mut().filter(|a| a.running()) else { return };
        if a.be.state == State::Off {
            if saving { return; }
            let c = ctx.clone();
            if let Some(p) = engine { a.be.start(&p, move || c.request_repaint()); }
        }
        a.step();
        ctx.request_repaint_after(std::time::Duration::from_millis(60));
    }

    /// A database has been opened: from the list of the search, it shows the games that were found.
    pub(super) fn all_opened(&mut self, kind: &str) {
        let Some(a) = self.db.all.as_mut() else { return };
        if let Some(i) = a.opening.take() { if a.rows[i].kind == kind { self.all_filter(); } }
    }

    fn all_filter(&mut self) {
        let Some(a) = self.db.all.as_ref() else { return };
        (self.db.mask, self.db.pattern, self.db.mq, self.db.pos_filter) = (a.q.mask.clone(), a.q.pattern.clone(), a.q.moves.clone(), a.fen.clone());
    }

    fn all_show(&mut self, i: usize, ctx: &egui::Context) {
        let Some(a) = self.db.all.as_mut() else { return };
        let (path, kind) = (a.rows[i].path.clone(), a.rows[i].kind);
        a.hidden = true;
        if self.db.total > 0 && self.db.kind == kind && self.db.path == path {
            self.terms_drop();
            self.db.result = 0;
            self.db.index = None;
            self.db.at_home = false;
            self.all_filter();
            self.db_apply_filter();
            return;
        }
        a.opening = Some(i);
        if kind == "gm" { self.db_open_gm(ctx); } else { self.db_open(ctx, &path, kind); }
    }

    /// The list of the databases with the number of games found in each
    pub(super) fn all_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let ctx = ui.ctx().clone();
        self.all_pump(&ctx);
        // the fields for a new search take its place while they are open
        let Some(a) = self.db.all.as_ref().filter(|a| !a.hidden && self.db.form.is_none()) else { return };
        let pal = self.pal;
        let running = a.running();
        let what = pat::chips(a.q.mask.as_ref(), a.fen.is_some(), a.q.pattern.as_ref(), a.q.moves.as_ref()).join(" · ");
        let (games, dbs) = a.total();
        let foot = format!("{} · {}", tn("{n} game found", "{n} games found", games as i64, &[]), tn("{n} database", "{n} databases", dbs as i64, &[]));
        // (title, path, text on the right, can be opened)
        let rows: Vec<(String, String, String, bool)> = a.rows.iter().enumerate().map(|(i, r)| {
            let right = match &r.found {
                Found::Games(n) => tn("{n} game", "{n} games", *n as i64, &[]),
                Found::Error(e) => t_err(e),
                Found::Not if running && i == a.at => a.percent.map_or(t("Reading the games…"), |p| crate::i18n::pct(p as i64)),
                Found::Not if running => String::new(),
                Found::Not => t("not searched"),
            };
            (r.title.clone(), r.path.clone(), right, matches!(r.found, Found::Games(1..)))
        }).collect();
        let w: f32 = 620.0;
        let bw = w.min(full.width() - 40.0) - 42.0;
        let p0 = ui.painter().clone();
        let head = gfx::galley_lines(&p0, &what, gfx::font(12.5, 400), pal.muted, bw, 18.0);
        let head_h = if what.is_empty() { 0.0 } else { head.rows.len() as f32 * 18.0 + 10.0 };
        let list_h = (rows.len() as f32 * ROW).min((full.height() - 240.0 - head_h).max(3.0 * ROW));
        let buttons = if running { vec![t("Stop")] } else { vec![t("New search"), t("Close")] };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "allsearch", &t("Search all databases"), w, head_h + list_h + 10.0 + 18.0, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        if !what.is_empty() { gfx::paint_lines(&p, body.left(), body.top(), 18.0, 12.5, head, pal.muted); }
        let wrap = Rect::from_min_max(Pos2::new(body.left(), body.top() + head_h), Pos2::new(body.right(), body.bottom() - 28.0));
        let mut open = None;
        let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(wrap));
        egui::ScrollArea::vertical().id_salt("all-wrap").max_height(wrap.height()).auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
            let (r, _) = ui.allocate_exact_size(Vec2::new(ui.available_width(), rows.len() as f32 * ROW), egui::Sense::hover());
            let tp = ui.painter().clone();
            let (f, rf) = (gfx::font(13.5, 500), gfx::font(13.0, 400));
            for (i, (title, path, right, can)) in rows.iter().enumerate() {
                let rr = Rect::from_min_size(Pos2::new(r.left(), r.top() + i as f32 * ROW), Vec2::new(r.width(), ROW - 1.0));
                let resp = ui.interact(rr, egui::Id::new(("all-row", i)), if *can { egui::Sense::click() } else { egui::Sense::hover() }).on_hover_text(path);
                if *can {
                    crate::a11y::named(&resp);
                    if resp.hovered() { gfx::fill_rect(&tp, rr, 4.0, pal.panel2); ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
                    if resp.clicked() { open = Some(i); }
                }
                let right = gfx::ellipsize(&tp, right, &rf, rr.width() * 0.6);
                let tw = gfx::text_width(&tp, &right, rf.clone());
                gfx::text_in_line(&tp, rr.right() - 8.0 - tw, rr.top(), rr.height(), &right, rf.clone(), if *can { pal.text } else { pal.muted });
                let title = gfx::ellipsize(&tp, title, &f, rr.width() - tw - 32.0);
                gfx::text_in_line(&tp, rr.left() + 8.0, rr.top(), rr.height(), &title, f.clone(), if *can { pal.text } else { pal.muted });
                gfx::hline(&tp, r.left(), r.right(), rr.bottom(), pal.line_soft);
            }
        });
        gfx::text_in_line(&p, body.left(), body.bottom() - 18.0, 18.0, &foot, gfx::font(12.5, 500), pal.text);
        if let Some(i) = open { self.all_show(i, &ctx); return; }
        match clicked {
            Some(0) if running => if let Some(a) = self.db.all.as_mut() { a.stop(); },
            Some(0) => self.all_ask(&ctx),
            _ if close || clicked.is_some() => self.db.all = None,
            _ => {}
        }
    }

    /// For the walk through the dialogs
    pub(super) fn all_sample(&mut self) {
        let row = |title: String, found| Row { path: String::new(), kind: "", title, found };
        let q = SavedSearch { mask: Some(pat::Mask { white: "Carlsen".into(), any_color: true, year_from: 2024, ..Default::default() }), ..Default::default() };
        let mut a = AllSearch::new(q, None, vec![row(t("My analysed games"), Found::Games(0)), row(t("Titled players, since 2020"), Found::Games(1234)), row("Tata Steel.pgn".into(), Found::Error("The database core closed".into())), row("Hastings.pgn".into(), Found::Not)]);
        a.stop();
        self.db.all = Some(a);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn search(n: usize) -> AllSearch {
        AllSearch::new(SavedSearch::default(), None, (0..n).map(|i| Row { path: format!("/nowhere/{i}.pgn"), kind: "user", title: i.to_string(), found: Found::Not }).collect())
    }

    #[test]
    fn goes_through_the_databases_and_adds_up() {
        let mut a = search(4);
        a.done(Found::Games(3));
        a.done(Found::Games(0));
        a.done(Found::Error("x".into()));
        assert!(a.running());
        a.done(Found::Games(4));
        assert!(!a.running());
        assert_eq!(a.total(), (7, 2));
    }

    #[test]
    fn a_missing_core_and_a_stop_end_the_search() {
        let mut a = search(3);
        a.step();   // no core runs
        assert_eq!((a.at, &a.rows[0].found), (1, &Found::Error("The database core closed".into())));
        a.stop();
        assert!(!a.running() && a.rows[1].found == Found::Not);
    }

    #[test]
    fn a_file_that_is_replaced_is_searched_again() {
        let mut a = search(2);
        a.done(Found::Games(1));
        a.asked = Some(Asked::Open(7));
        a.release();
        assert!(a.running() && a.at == 1 && a.asked.is_none());
    }
}

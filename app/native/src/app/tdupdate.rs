// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Database → Titled players' games → "Update": brings the shipped database up to date with the tournament games
//! Lichess has published since. The files are downloaded on a background thread (tdfetch.rs). A database core of
//! its own (rsdb command tdupdate) then filters them and appends the games that are new, so the open database and
//! the opening tree stay usable until the file changes.
//!
//! Nothing is downloaded before the user presses "Update now" in the dialog, which names the two addresses.

use std::collections::HashMap;

use egui::Rect;

use super::RsApp;
use crate::gfx;
use crate::i18n::{format_int, t, t_err, tn, tv};
use crate::rsdb::{DbEvent, Rsdb, State};
use crate::tdfetch::{Fetched, Known, Stage, TdFetch};

#[derive(Default, Clone, Copy, PartialEq, Debug)]
enum Step { #[default] Closed, Asking, Ready, Fetching, Adding, Done, Failed }

impl TdState {
    /// Games are being added to the file at this moment.
    pub(super) fn adding(&self) -> bool { self.step == Step::Adding }
}

#[derive(Default)]
pub struct TdState {
    step: Step,
    core: Rsdb,
    req: Option<u64>,
    known: Known,
    fetch: Option<TdFetch>,
    fetched: Fetched,
    pct: u32,
    count: HashMap<String, u64>,
    error: String,
    /// the download goes on without the dialog; the button on the start page shows how far it is
    hidden: bool,
    /// the changes to the open database are being written before games are added
    flushing: bool,
    /// for tests: a stage to show without a download
    sample: Option<Stage>,
    /// the number of games on the start page: read from the state file once, and again after an update
    games: Option<i64>,
    /// for tests: open the dialog as the button on the start page does
    pub shot_open: bool,
}

/// "2026-11" as "11/2026"
fn month_text(m: &str) -> String { match m.split_once('-') { Some((y, mo)) => format!("{mo}/{y}"), None => m.to_string() } }

/// What tdstate answered
fn parse_state(rows: &[Vec<String>]) -> Known {
    let mut k = Known::default();
    for f in rows {
        match (f.first().map(|s| s.as_str()), f.get(1), f.get(2)) {
            (Some("td"), Some(key), Some(v)) => match key.as_str() { "month" => k.month = v.clone(), "updated" => k.updated = v.clone(), "games" => k.games = v.parse().unwrap_or(0), _ => {} },
            (Some("tour"), Some(id), _) => { k.tours.insert(id.clone()); }
            _ => {}
        }
    }
    k
}

/// The line under the progress of a download
fn stage_text(s: &Stage) -> String {
    match s {
        Stage::Month(m, got, total) if *total > 0 => tv("Downloading the games of {month}: {n}%", &[("month", &month_text(m)), ("n", &((*got as f64 / *total as f64 * 100.0).round().clamp(0.0, 100.0) as u32).to_string())]),
        Stage::Month(m, got, _) => tv("Downloading the games of {month}: {size} MB", &[("month", &month_text(m)), ("size", &crate::i18n::num(*got as f64 / 1_048_576.0, 1))]),
        Stage::Unpack(m) => tv("Unpacking the games of {month}…", &[("month", &month_text(m))]),
        Stage::Tours(p) => {
            let first = tv("Downloading tournament {n} of {total}…", &[("n", &p.tour.to_string()), ("total", &p.tours.to_string())]);
            if p.all_games == 0 { return first; }
            let min = p.secs.div_ceil(60).max(1) as i64;
            format!("{first}\n{}", tn("{done} of about {all} games, about {n} minute left", "{done} of about {all} games, about {n} minutes left", min, &[("done", &format_int(p.games as i64)), ("all", &format_int(p.all_games as i64))]))
        }
        _ => t("Looking for the tournaments that ended since the last update…"),
    }
}

/// The rows of the report: label and count. A line whose count is zero is left out, except the first and the last.
fn report_rows(count: &HashMap<String, u64>) -> Vec<(String, u64)> {
    let n = |k: &str| count.get(k).copied().unwrap_or(0);
    let mut rows = vec![(t("Games read"), n("read"))];
    rows.extend([
        (t("Already in the database"), n("known")), (t("Without two titled players"), n("untitled")), (t("Played online"), n("online")),
        (t("Not finished or without a result"), n("noresult")), (t("Shorter than 10 moves"), n("short")),
        (t("Chess960 or from a set-up position"), n("variant")), (t("Engine events"), n("engine")), (t("Unreadable"), n("unreadable")),
    ].into_iter().filter(|x| x.1 > 0));
    rows.push((t("Games in the database now"), n("total")));
    rows
}

fn now_ms() -> i64 { std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as i64).unwrap_or(0) }

fn update_dir() -> std::path::PathBuf { crate::settings::data_dir().join("cache").join("update") }

/// "games 286123" in the state file beside the database
fn games_in_state(db: &str) -> Option<i64> {
    let text = std::fs::read_to_string(format!("{db}.rsupdate")).ok()?;
    text.lines().find_map(|l| l.strip_prefix("games ")).and_then(|v| v.trim().parse().ok()).filter(|n| *n > 0)
}

impl RsApp {
    /// The number of games in the titled players' database, for the start page. None: its file is not there.
    pub(super) fn td_games(&mut self) -> Option<i64> {
        if self.db.kind == "gm" && self.db.total > 0 { return Some(self.db.total as i64); }
        if self.gm_missing().is_some() { return None; }
        let path = self.gm_db_path()?;
        if self.db.td.games.is_none() { self.db.td.games = Some(games_in_state(&path).unwrap_or(super::database::GM_GAMES)); }
        self.db.td.games
    }

    /// Where the file with the titled players' games should be, when it is not there
    pub(super) fn gm_missing(&self) -> Option<String> { self.gm_db_path().filter(|p| !std::path::Path::new(p).is_file()) }

    /// After games were deleted: the number for the start page, when that file is the titled players' database
    pub(super) fn td_count(&mut self, path: &str, n: usize) { if self.gm_db_path().as_deref() == Some(path) { self.db.td.games = Some(n as i64); } }

    /// Games are being added to the file, so nothing else may read or write it
    pub(super) fn td_adding(&self) -> bool { self.db.td.step == Step::Adding }

    /// The text of the button on the start page while a download goes on without the dialog
    pub(super) fn td_button(&self) -> String {
        match self.db.td.fetch.as_ref().map(|f| f.stage()) {
            Some(Stage::Tours(p)) => tv("Downloading tournament {n} of {total}…", &[("n", &p.tour.to_string()), ("total", &p.tours.to_string())]),
            Some(s) => stage_text(&s),
            None => t("Update from Lichess"),
        }
    }

    /// Opens the dialog and asks the core up to where the database goes. Shows it again when a download is under way.
    pub(super) fn td_open(&mut self, ctx: &egui::Context) {
        self.db.td.hidden = false;
        if self.db.td.step != Step::Closed { return; }
        let Some(engine) = self.engine_path_for_db() else { self.show_toast(&t("Database files need the rsengine database core"), true); return };
        if let Some(p) = self.gm_missing() { self.show_toast(&tv("The file with the titled players' games is missing: {path}. Unpack or install rsBase again to get it back.", &[("path", &p)]), true); return; }
        self.gm_make_writable();
        let c = ctx.clone();
        let mut td = TdState { step: Step::Asking, games: self.db.td.games, ..Default::default() };
        if !td.core.start(&engine, move || c.request_repaint()) { self.show_toast(&t("Database files need the rsengine database core"), true); return; }
        self.db.td = td;
    }

    fn td_close(&mut self) {
        if let Some(f) = self.db.td.fetch.take() { f.cancel(); }
        self.db.td = TdState { games: self.db.td.games, ..Default::default() };
    }

    fn td_fail(&mut self, msg: &str) {
        let td = &mut self.db.td;
        td.core.stop();
        td.req = None;
        td.fetch = None;
        // the app was built again and the engine was not: the core does not know the command yet
        td.error = if msg.starts_with("Unknown command") { t("This needs a newer rsengine. Build the engine again (make in the engine folder).") } else { t_err(msg) };
        td.step = Step::Failed;
    }

    fn td_tick(&mut self, ctx: &egui::Context) {
        let Some(db) = self.gm_db_path() else { self.td_fail("Database files need the rsengine database core"); return };
        self.db.td.core.poll();
        let mut gone = false;
        for ev in std::mem::take(&mut self.db.td.core.events) {
            match ev {
                DbEvent::Progress(what, done, total) if what == "tdupdate" && total > 0 => self.db.td.pct = (done as f64 / total as f64 * 100.0).round().clamp(0.0, 100.0) as u32,
                DbEvent::Exit => gone = true,
                _ => {}
            }
        }
        let step = self.db.td.step;
        if matches!(step, Step::Asking | Step::Adding) && (gone || self.db.td.core.state == State::Failed) && self.db.td.req.and_then(|id| self.db.td.core.take(id)).is_none() {
            self.td_fail("The database core closed");
            return;
        }
        match step {
            Step::Asking => {
                let td = &mut self.db.td;
                if td.core.ready() && td.req.is_none() { td.req = td.core.request("tdstate", &[&db]); }
                if let Some(r) = td.req.and_then(|id| td.core.take(id)) {
                    td.req = None;
                    match r { Ok(r) => { td.known = parse_state(&r.rows); td.step = Step::Ready; } Err(e) => self.td_fail(&e) }
                }
            }
            Step::Fetching => {
                let stage = self.db.td.fetch.as_ref().map(|f| f.stage());
                match stage {
                    Some(Stage::Ready(f)) => {
                        // games deleted from this database go into the file before new ones are added to it
                        if f.list.is_some() && self.db.kind == "gm" && (self.db_unsaved() > 0 || self.db_saving()) {
                            if self.db.td.flushing && !self.db_saving() { self.td_fail("Save the changes to this database first"); return; }
                            if !self.db_saving() { self.db_save_here(); }
                            self.db.td.flushing = true;
                            ctx.request_repaint_after(std::time::Duration::from_millis(50));
                            return;
                        }
                        self.db.td.fetch = None;
                        let list = f.list.clone();
                        self.db.td.fetched = f;
                        match list {
                            // nothing was published since the last update
                            None => { self.db.td.core.stop(); self.db.td.step = Step::Done; }
                            Some(list) => {
                                // The opening tree reads the same file from a process of its own. It is stopped
                                // while games are appended and starts again when the tree is next asked for.
                                self.gm_release();
                                let today = crate::tdfetch::day_of(now_ms());
                                let td = &mut self.db.td;
                                td.req = td.core.request("tdupdate", &[&db, &list.to_string_lossy(), &today]);
                                if td.req.is_some() { td.step = Step::Adding; } else { self.td_fail("The database core closed"); }
                            }
                        }
                    }
                    Some(Stage::Failed(e)) => self.td_fail(&e),
                    Some(Stage::Cancelled) | None => self.td_close(),
                    _ => {}
                }
            }
            Step::Adding => {
                let td = &mut self.db.td;
                if let Some(r) = td.req.and_then(|id| td.core.take(id)) {
                    td.req = None;
                    match r {
                        Ok(r) => {
                            for f in &r.rows { if let (Some("td"), Some(k), Some(v)) = (f.first().map(|s| s.as_str()), f.get(1), f.get(2)) { if let Ok(n) = v.parse::<u64>() { td.count.insert(k.clone(), n); } } }
                            td.core.stop();
                            td.step = Step::Done;
                            td.games = td.count.get("total").map(|n| *n as i64).filter(|n| *n > 0).or(td.games);
                            let _ = std::fs::remove_dir_all(update_dir());
                            // the list on screen shows the file as it was: read it again
                            if self.db.kind == "gm" && self.db.total > 0 { let home = self.db.at_home; self.db_open(ctx, &db, "gm"); self.db.at_home = home; }
                        }
                        Err(e) => self.td_fail(&e),
                    }
                }
            }
            _ => {}
        }
        if matches!(self.db.td.step, Step::Asking | Step::Fetching | Step::Adding) { ctx.request_repaint_after(std::time::Duration::from_millis(if self.db.td.hidden { 1000 } else { 150 })); }
    }

    /// For the walk through the dialogs: the question, a download under way and a finished update.
    pub(super) fn td_sample(&mut self, which: &str) {
        let known = Known { month: "2026-11".into(), updated: if which == "ask" { String::new() } else { "2026-12-10".into() }, ..Default::default() };
        let mut td = TdState { known, games: self.db.td.games, ..Default::default() };
        match which {
            "ask" => td.step = Step::Ready,
            "run" => { td.step = Step::Adding; td.pct = 42; }
            "load" => { td.step = Step::Fetching; td.sample = Some(Stage::Tours(crate::tdfetch::Progress { tour: 4, tours: 35, games: 412, all_games: 4634, secs: 495 })); }
            "fail" => { td.step = Step::Failed; td.error = t_err("No internet connection, or Lichess cannot be reached"); }
            _ => {
                td.step = Step::Done;
                td.fetched = Fetched { list: None, months: vec![], tours: 38, waiting: 12, left_out: 32 };
                for (k, v) in [("read", 9412u64), ("kept", 1873), ("known", 211), ("untitled", 6890), ("online", 148), ("noresult", 233), ("short", 41), ("variant", 16), ("total", 287_933)] { td.count.insert(k.into(), v); }
            }
        }
        self.db.td = td;
    }

    pub(super) fn td_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        if self.db.td.step == Step::Closed { return; }
        let ctx = ui.ctx().clone();
        if self.db.td.sample.is_none() { self.td_tick(&ctx); }
        let step = self.db.td.step;
        if step == Step::Closed { return; }
        if self.db.td.hidden {
            match step {
                Step::Fetching => return,
                // the result as a short message, so that no dialog opens over what the user is doing
                Step::Done => {
                    let kept = self.db.td.count.get("kept").copied().unwrap_or(0) as i64;
                    let what = if kept == 0 { t("No new games") } else { tn("{n} new game", "{n} new games", kept, &[]) };
                    self.show_toast(&format!("{}: {what}", t("Titled players' games")), false);
                    self.td_close();
                    return;
                }
                Step::Failed => { let e = self.db.td.error.clone(); self.show_toast(&format!("{}: {e}", t("Titled players' games")), true); self.td_close(); return; }
                _ => {}
            }
        }
        let pal = self.pal;
        let w = 540.0f32.min(full.width() - 40.0);
        let inner = w - 42.0;
        let (lh, note_lh) = (13.5 * 1.45, 12.5 * 1.45);
        let painter = ui.painter().clone();
        let para = |text: &str, small: bool| gfx::galley_lines(&painter, text, gfx::font(if small { 12.5 } else { 13.5 }, 400), if small { pal.muted } else { pal.text }, inner, if small { note_lh } else { lh });
        let title = t("Update the titled players' games");

        // one line of text while something runs
        let running = match step {
            Step::Asking => Some(t("Opening…")),
            Step::Fetching => Some(self.db.td.sample.clone().or_else(|| self.db.td.fetch.as_ref().map(|f| f.stage())).map(|s| stage_text(&s)).unwrap_or_default()),
            Step::Adding => Some(tv("Adding the new games: {n}%", &[("n", &self.db.td.pct.to_string())])),
            _ => None,
        };
        if let Some(line) = running {
            let g = para(&line, false);
            // while the games are appended there is nothing to stop: the file is being written
            let loading = step == Step::Fetching;
            let note = if loading { Some(para(&t("Lichess sends about ten games a second. You can go on working meanwhile. After “Stop”, the tournaments that are complete are still added."), true)) } else { None };
            let buttons: Vec<String> = if loading { vec![t("Stop"), t("Continue in the background")] } else { vec![] };
            let rows = g.rows.len().max(2) as f32 * lh;
            let body_h = rows + note.as_ref().map_or(0.0, |n| 12.0 + n.rows.len() as f32 * note_lh);
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "tdupdate", &title, w, body_h, &buttons);
            let p = ui.painter().clone().with_layer_id(layer);
            gfx::paint_lines(&p, body.left(), body.top(), lh, 13.5, g, pal.text);
            if let Some(n) = note { gfx::paint_lines(&p, body.left(), body.top() + rows + 12.0, note_lh, 12.5, n, pal.muted); }
            if loading && clicked == Some(0) { if let Some(f) = &self.db.td.fetch { f.cancel(); } }
            else if loading && (close || clicked == Some(1)) { self.db.td.hidden = true; }
            else if step == Step::Asking && close { self.td_close(); }
            return;
        }

        if step == Step::Failed {
            let g = para(&self.db.td.error.clone(), false);
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "tdupdate", &title, w, g.rows.len() as f32 * lh, &[t("Close")]);
            let p = ui.painter().clone().with_layer_id(layer);
            gfx::paint_lines(&p, body.left(), body.top(), lh, 13.5, g, pal.text);
            if close || clicked == Some(0) { self.td_close(); }
            return;
        }

        if step == Step::Ready {
            let k = self.db.td.known.clone();
            let mut first = tv("The database has the tournament games up to {month}.", &[("month", &month_text(&k.month))]);
            if !k.updated.is_empty() { first = format!("{first} {}", tv("Last update: {date}.", &[("date", &k.updated)])); }
            let what = t("rsBase downloads the games of the official tournament broadcasts that Lichess has published since, keeps the over-the-board games between two titled players and adds those that are not in the database yet.");
            let net = t("This connects to database.lichess.org and lichess.org, now and only because you asked. Lichess releases these games under the CC BY-SA 4.0 license.");
            let (g1, g2, g3) = (para(&first, false), para(&what, false), para(&net, true));
            let body_h = (g1.rows.len() + g2.rows.len()) as f32 * lh + 10.0 + 12.0 + g3.rows.len() as f32 * note_lh;
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "tdupdate", &title, w, body_h, &[t("Cancel"), t("Update now")]);
            let p = ui.painter().clone().with_layer_id(layer);
            let mut y = body.top();
            let n1 = g1.rows.len();
            gfx::paint_lines(&p, body.left(), y, lh, 13.5, g1, pal.text);
            y += n1 as f32 * lh + 10.0;
            let n2 = g2.rows.len();
            gfx::paint_lines(&p, body.left(), y, lh, 13.5, g2, pal.text);
            y += n2 as f32 * lh + 12.0;
            gfx::paint_lines(&p, body.left(), y, note_lh, 12.5, g3, pal.muted);
            if clicked == Some(1) {
                let c = ctx.clone();
                self.db.td.fetch = Some(TdFetch::start(update_dir(), k, now_ms(), move || c.request_repaint()));
                self.db.td.step = Step::Fetching;
            } else if close || clicked == Some(0) { self.td_close(); }
            return;
        }

        // Done: the report
        let count = self.db.td.count.clone();
        let fetched = self.db.td.fetched.clone();
        let kept = count.get("kept").copied().unwrap_or(0) as i64;
        // nothing was downloaded: either there is nothing yet, or Lichess asked to wait before the first tournament
        let nothing = fetched.months.is_empty() && fetched.tours == 0 && count.is_empty();
        let head = if kept == 0 { t("No new games") } else { tn("{n} new game", "{n} new games", kept, &[]) };
        let rows = if nothing { vec![] } else { report_rows(&count) };
        let mut notes = vec![];
        if nothing && fetched.waiting == 0 && fetched.left_out == 0 { notes.push(t("Lichess has published no finished tournament since the last update.")); }
        if fetched.waiting > 0 { notes.push(tn("{n} more tournament is waiting. Run the update again in a few minutes.", "{n} more tournaments are waiting. Run the update again in a few minutes.", fetched.waiting as i64, &[])); }
        if fetched.left_out > 0 { notes.push(tn("{n} tournament with few titled players was left out. Its games come with the file of the month.", "{n} tournaments with few titled players were left out. Their games come with the file of the month.", fetched.left_out as i64, &[])); }
        let note_g: Vec<_> = notes.iter().map(|n| para(n, true)).collect();
        let num_w = 90.0;
        let row_g: Vec<_> = rows.iter().map(|(l, _)| gfx::galley_lines(&painter, l, gfx::font(13.5, 400), pal.text, inner - num_w, lh)).collect();
        let rows_h: f32 = row_g.iter().map(|g| g.rows.len() as f32 * lh + 4.0).sum();
        let notes_h: f32 = note_g.iter().map(|g| 10.0 + g.rows.len() as f32 * note_lh).sum();
        let body_h = 22.0 + 10.0 + rows_h + notes_h;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "tdupdate", &title, w, body_h, &[t("Close")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut y = body.top();
        gfx::text_in_line(&p, body.left(), y, 22.0, &head, gfx::font(15.0, 600), pal.text);
        y += 22.0 + 10.0;
        for ((_, n), g) in rows.iter().zip(row_g) {
            let h = g.rows.len() as f32 * lh;
            gfx::paint_lines(&p, body.left(), y, lh, 13.5, g, pal.text);
            let num = format_int(*n as i64);
            let nf = gfx::font(13.5, 500);
            let nw = gfx::text_width(&p, &num, nf.clone());
            gfx::text_in_line(&p, body.right() - nw, y, lh, &num, nf, pal.muted);
            y += h + 4.0;
        }
        for g in note_g {
            y += 10.0;
            let n = g.rows.len();
            gfx::paint_lines(&p, body.left(), y, note_lh, 12.5, g, pal.muted);
            y += n as f32 * note_lh;
        }
        if close || clicked == Some(0) { self.td_close(); }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_state_of_the_core_is_read() {
        let row = |s: &str| s.split('\t').map(String::from).collect::<Vec<_>>();
        let k = parse_state(&[row("td\tmonth\t2026-11"), row("td\tupdated\t2026-12-10"), row("td\tgames\t287001"), row("tour\tqfkdt8mn\t2026-12-09"), row("tour\tF1ykJlgW\t2026-12-11")]);
        assert_eq!((k.month.as_str(), k.updated.as_str(), k.games, k.tours.len()), ("2026-11", "2026-12-10", 287_001, 2));
        assert!(k.tours.contains("qfkdt8mn"));
        assert_eq!(month_text("2026-11"), "11/2026");
    }

    #[test]
    fn the_report_leaves_out_empty_lines() {
        let count: HashMap<String, u64> = [("read", 100u64), ("kept", 7), ("untitled", 90), ("known", 3), ("total", 286_067)].into_iter().map(|(k, v)| (k.to_string(), v)).collect();
        let rows = report_rows(&count);
        let labels: Vec<&str> = rows.iter().map(|r| r.0.as_str()).collect();
        assert_eq!(labels, ["Games read", "Already in the database", "Without two titled players", "Games in the database now"]);
        assert_eq!(rows.last().unwrap().1, 286_067);
    }

    #[test]
    fn the_start_page_takes_the_number_of_games_from_the_state_file() {
        let dir = std::env::temp_dir().join(format!("rsbase_tdstate_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let db = dir.join("Titled_2020-02_2026-11.pgn").to_string_lossy().to_string();
        assert_eq!(games_in_state(&db), None);
        std::fs::write(format!("{db}.rsupdate"), "rsBase update 1\nmonth 2026-11\ntour qfkdt8mn 2026-12-09\nupdated 2026-12-17\ngames 287933\n").unwrap();
        assert_eq!(games_in_state(&db), Some(287_933));
        let _ = std::fs::remove_dir_all(&dir);
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Bringing a database of ChessBase (.cbh, .2cbh, or the .cbv archive of either) or Scid (.si4, .si5, .si3) or a packed PGN file
//! (.zip, .gz, .bz2, .zst) into rsBase.
//! The database core turns it into a PGN file in rsBase's own data folder (rsdb command cbimport) and the app opens that
//! file like any other database. The original is only read. When the import is done a dialog lists what came across and what PGN
//! has no place for, so nobody finds out weeks later that their arrows or training questions stayed behind.
//!
//! Importing the same database again adds only the games that are new since the last time: the core keeps a list of
//! what it wrote beside the PGN (`<name>.pgn.cbsync`), and this file finds the earlier import by it. Every run also
//! adds its report to `<name>.import.txt` in the same folder.

use std::collections::HashMap;

use egui::Rect;

use super::tools::base_name;
use super::{RsApp, View};
use crate::gfx;
use crate::i18n::{format_int, t, tn, tv};

/// The import that is running, or the report of the one that has finished.
#[derive(Clone, Debug, Default)]
pub struct CbState {
    /// file name of the database, and its full path
    pub name: String,
    pub source: String,
    pub done: bool,
    /// the games were added to the PGN of an earlier import; `known` is how many of them that import already had
    pub update: bool,
    pub known: u64,
    /// "CBH", "2CBH" or "CBV ..." and the code page used for old text, as the core named them
    pub format: String,
    pub encoding: String,
    /// numbers in the original of the first games behind a count, by the core's name for it
    pub examples: HashMap<String, String>,
    /// file name of the text report, once it is written
    pub report: String,
    /// while running: per cent, and whether an archive is still being unpacked
    pub pct: u32,
    pub unpacking: bool,
    /// the counters the core reported (games, variations, comments, ...)
    pub count: HashMap<String, u64>,
    /// what was not carried over, in the core's words, with how often
    pub lost: Vec<(String, u64)>,
    /// how far the report is scrolled, when it is longer than the window
    pub scroll: f32,
}

/// The extensions of what the core turns into a PGN file of its own: packed PGN, ChessBase, Scid
pub const FOREIGN: [&str; 12] = ["zip", "gz", "bz2", "zst", "cbh", "2cbh", "cbv", "cbz", "si4", "si5", "si3", "epd"];

pub fn is_foreign(name: &str) -> bool { name.rsplit_once('.').is_some_and(|(_, x)| FOREIGN.contains(&x.to_lowercase().as_str())) }

/// A password-protected archive
fn is_protected(name: &str) -> bool { name.to_lowercase().ends_with(".cbz") }

/// What the core answers when the password of a .cbz is wrong
const WRONG_PASSWORD: &str = "The password is not the one this archive was protected with";

/// The question for the password of a .cbz archive
#[derive(Clone, Debug, Default)]
pub struct CbzAsk { src: String, text: String, wrong: bool, focus: bool }

/// The database a PGN in the import folder was read from, when the core left its list beside it.
fn imported_from(pgn: &std::path::Path) -> Option<String> {
    use std::io::BufRead;
    let f = std::fs::File::open(format!("{}.cbsync", pgn.to_string_lossy())).ok()?;
    let mut lines = std::io::BufReader::new(f).split(b'\n');
    if !lines.next()?.ok()?.starts_with(b"rsbase-cbsync ") { return None; }
    String::from_utf8(lines.next()?.ok()?).ok()
}

/// Two spellings of one file: the same once the system has resolved them, or else the same text.
fn same_file(a: &str, b: &str) -> bool {
    match (std::fs::canonicalize(a), std::fs::canonicalize(b)) { (Ok(x), Ok(y)) => x == y, _ => a == b }
}

/// The PGN an earlier import of `src` wrote into `dir`, if it is still there.
fn earlier_import(dir: &std::path::Path, src: &str) -> Option<String> {
    let mut found: Vec<std::path::PathBuf> = std::fs::read_dir(dir).ok()?.flatten().map(|e| e.path())
        .filter(|p| p.extension().is_some_and(|x| x.eq_ignore_ascii_case("pgn")) && imported_from(p).is_some_and(|from| same_file(&from, src))).collect();
    found.sort();
    found.first().map(|p| p.to_string_lossy().to_string())
}

/// Where the PGN of an imported database goes, and whether that is the PGN of an earlier import of the same
/// database, to which only the new games are added. Otherwise it is "<data folder>/imported/<name>.pgn", with a
/// number added when a file of that name is already there. A file from another database is never overwritten.
pub fn target_file(src: &str) -> Option<(String, bool)> {
    let dir = crate::settings::data_dir().join("imported");
    std::fs::create_dir_all(&dir).ok()?;
    if let Some(p) = earlier_import(&dir, src) { return Some((p, true)); }
    new_target(&dir, src).map(|p| (p, false))
}

fn new_target(dir: &std::path::Path, src: &str) -> Option<String> {
    let base = base_name(src);
    let stem = base.rsplit_once('.').map(|(a, _)| a).unwrap_or(&base).trim_end_matches(".pgn").trim();   // games.pgn.gz
    let stem: String = stem.chars().map(|c| if matches!(c, '<' | '>' | ':' | '"' | '/' | '\\' | '|' | '?' | '*') || c.is_control() { '_' } else { c }).collect();
    let stem = if stem.is_empty() { "games".to_string() } else { stem };
    for n in 1..1000 {
        let name = if n == 1 { format!("{stem}.pgn") } else { format!("{stem} ({n}).pgn") };
        let p = dir.join(name);
        if !p.exists() && !std::path::Path::new(&format!("{}.unpack", p.to_string_lossy())).exists() { return Some(p.to_string_lossy().to_string()); }
    }
    None
}

/// The core names what it could not carry over in English. These are all the names it uses.
fn lost_text(key: &str) -> String {
    match key {
        "critical position marks" => t("Critical position marks"),
        "moves of games quoted inside a comment" => t("Moves of games quoted inside a comment"),
        "pawn structure and piece path marks" => t("Pawn structure and piece path marks"),
        "sound, pictures and video" => t("Sound, pictures and video"),
        "variation colours" => t("Variation colours"),
        "text of training questions (classic format)" => t("Text of training questions (older format)"),
        "help texts and feedback of training questions" => t("Help texts and feedback of training questions"),
        "notes on moves that could not be read" => t("Notes on moves that could not be read"),
        "correspondence move data" => t("Correspondence move data"),
        "annotations of an unknown kind" => t("Annotations of an unknown kind"),
        "other files in the archive" => t("Other files in the archive"),
        "lines that hold no position" => t("Lines that hold no position"),
        "analysis records" => t("Analysis records"),
        "games whose notes stop at one this reader cannot measure (video and newer kinds)" => t("Games whose notes stop at a video or a newer kind of note"),
        "training questions on the first move of a variation" => t("Training questions on the first move of a variation"),
        other => other.to_string(),
    }
}

impl RsApp {
    /// Starts the import of a database of ChessBase or Scid. The core is started if it is not running yet. A protected
    /// archive asks for its password first.
    pub(super) fn cb_import(&mut self, ctx: &egui::Context, src: &str) {
        if self.db.cb.as_ref().is_some_and(|c| !c.done) { return; }
        if is_protected(src) {
            self.view = View::Database;
            // RSBASE_PASSWORD fills the field in, for tests that cannot type
            self.db.cbz = Some(CbzAsk { src: src.to_string(), text: std::env::var("RSBASE_PASSWORD").unwrap_or_default(), focus: true, ..Default::default() });
            return;
        }
        self.cb_import_with(ctx, src, String::new());
    }

    fn cb_import_with(&mut self, ctx: &egui::Context, src: &str, password: String) {
        if !self.db_cb_queue(ctx, src) { self.show_toast(&t("Database files need the rsengine database core"), true); return; }
        self.view = View::Database;
        self.db.want_cb_pw = password;
        self.db.cb = Some(CbState { name: base_name(src), source: src.to_string(), ..Default::default() });
    }

    /// The dialog that asks for the password of a .cbz archive
    pub(super) fn cbz_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.cbz.clone() else { return };
        let pal = self.pal;
        let title = tv("Password for {name}", &[("name", &base_name(&d.src))]);
        let note = if d.wrong { t(WRONG_PASSWORD) } else { t("The archive is only read. rsBase does not keep the password.") };
        let painter = ui.painter().clone();
        let w = 440.0f32.min(full.width() - 40.0);
        let note_lh = 12.5 * 1.45;
        let note_g = gfx::galley_lines(&painter, &note, gfx::font(12.5, 400), if d.wrong { pal.blunder } else { pal.muted }, w - 42.0, note_lh);
        let body_h = 18.0 + 5.0 + 36.0 + 10.0 + note_g.rows.len() as f32 * note_lh;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "cbz", &title, w, body_h, &[t("Cancel"), t("Open")]);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::text_in_line(&p, body.left(), body.top(), 18.0, &t("Password"), gfx::font(12.5, 500), pal.muted);
        let ir = Rect::from_min_size(egui::pos2(body.left(), body.top() + 23.0), egui::vec2(body.width(), 36.0));
        gfx::box_rect(&p, ir, 6.0, pal.well, pal.line);
        let mut enter = false;
        {
            let inner = ir.shrink2(egui::vec2(11.0, 8.0));
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(inner));
            let te = egui::TextEdit::singleline(&mut d.text).id(egui::Id::new("cbz-field")).password(true).frame(egui::Frame::NONE).margin(egui::Margin::ZERO)
                .font(gfx::font(14.0, 400)).text_color(pal.text).char_limit(200).desired_width(inner.width());
            let resp = cui.add_sized(inner.size(), te);
            crate::a11y::named(&resp);
            if d.focus { resp.request_focus(); d.focus = false; }
            if resp.lost_focus() && ui.ctx().input(|i| i.key_pressed(egui::Key::Enter)) { enter = true; }
        }
        gfx::paint_lines(&p, body.left(), ir.bottom() + 10.0, note_lh, 12.5, note_g, if d.wrong { pal.blunder } else { pal.muted });
        if (clicked == Some(1) || enter) && !d.text.is_empty() {
            let ctx = ui.ctx().clone();
            self.db.cbz = None;
            self.cb_import_with(&ctx, &d.src, d.text);
        } else if close || clicked == Some(0) {
            self.db.cbz = None;
        } else {
            self.db.cbz = Some(d);
        }
    }

    pub(super) fn cb_progress(&mut self, unpacking: bool, done: u64, total: u64) {
        if let Some(c) = self.db.cb.as_mut().filter(|c| !c.done) {
            c.unpacking = unpacking;
            c.pct = if total > 0 { (done as f64 / total as f64 * 100.0).round().clamp(0.0, 100.0) as u32 } else { 0 };
        }
    }

    /// The core has written the PGN file: keep its report for the dialog and open the file.
    pub(super) fn cb_import_done(&mut self, ctx: &egui::Context, dst: &str, rows: &[Vec<String>]) {
        let mut st = self.db.cb.take().unwrap_or_default();
        st.done = true;
        for f in rows {
            match (f.first().map(|s| s.as_str()), f.get(1), f.get(2)) {
                (Some("cb"), Some(k), Some(v)) if k == "format" => st.format = v.clone(),
                (Some("cb"), Some(k), Some(v)) if k == "encoding" => st.encoding = v.clone(),
                (Some("cb"), Some(k), Some(v)) => { if let Ok(n) = v.parse::<u64>() { st.count.insert(k.clone(), n); } }
                (Some("lost"), Some(k), Some(v)) => st.lost.push((k.clone(), v.parse().unwrap_or(0))),
                (Some("example"), Some(k), Some(v)) => { st.examples.insert(k.clone(), v.replace(' ', ", ")); }
                _ => {}
            }
        }
        st.update = st.count.get("update").copied().unwrap_or(0) == 1;
        st.known = st.count.get("known").copied().unwrap_or(0);
        let games = st.count.get("games").copied().unwrap_or(0);
        st.report = write_report(&st, dst).unwrap_or_default();
        // An update with nothing new still has the earlier games; only a first import can come out empty.
        let keep = games > 0 || st.update;
        self.db.cb = Some(st);
        if keep { self.db_open(ctx, dst, "user"); } else { for ext in ["", ".cbsync"] { let _ = std::fs::remove_file(format!("{dst}{ext}")); } }
    }

    pub(super) fn cb_import_failed(&mut self, msg: &str) {
        // a wrong password asks again instead of ending the import
        if let Some(src) = self.db.cb.as_ref().filter(|_| msg == WRONG_PASSWORD).map(|c| c.source.clone()) {
            self.db.cb = None;
            self.db.cbz = Some(CbzAsk { src, wrong: true, focus: true, ..Default::default() });
            return;
        }
        self.db.cb = None;
        if msg == "cancelled" { self.show_toast(&t("The import was stopped. No games were added."), false); return; }
        self.show_toast(&tv("Could not import: {message}", &[("message", msg)]), true);
    }

    /// For the walk through the dialogs: a finished import with every line the report can have.
    pub(super) fn cb_report_sample(&mut self) {
        let mut st = CbState { name: "Meine Partien 2012-2026.cbh".into(), done: true, ..Default::default() };
        for (k, v) in [("games", 12840u64), ("variations", 31255), ("comments", 9412), ("symbols", 22310), ("shapes", 1764), ("medals", 318), ("evals", 5120), ("times", 20411),
                       ("training", 96), ("critical", 1420), ("setups", 212), ("chess960", 14), ("deleted", 37), ("texts", 9), ("damaged", 2), ("unreadable", 1)] { st.count.insert(k.into(), v); }
        for k in ["help texts and feedback of training questions", "moves of games quoted inside a comment", "pawn structure and piece path marks", "sound, pictures and video",
                  "variation colours", "text of training questions (classic format)", "games whose notes stop at one this reader cannot measure (video and newer kinds)",
                  "training questions on the first move of a variation"] { st.lost.push((k.into(), 128)); }
        (st.update, st.known, st.report) = (true, 1_204_318, "Meine Partien 2012-2026.import.txt".into());
        self.db.cb = Some(st);
    }

    /// While the import runs: its progress and a button that ends it. Afterwards: what came across and what did not.
    pub(super) fn cb_report_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(st) = self.db.cb.clone() else { return };
        let pal = self.pal;
        let w = 520.0f32.min(full.width() - 40.0);
        let lh = 13.5 * 1.45;
        let inner = w - 42.0;
        if !st.done {
            let line = if st.unpacking { tv("Unpacking the archive: {n}%", &[("n", &st.pct.to_string())]) } else { tv("Reading the games: {n}%", &[("n", &st.pct.to_string())]) };
            let title = tv("Importing {name}", &[("name", &st.name)]);
            let (body, layer, clicked, _) = self.modal_frame(ui, full, "cbimport", &title, w, lh + 14.0, &[t("Stop")]);
            let p = ui.painter().clone().with_layer_id(layer);
            gfx::text_in_line(&p, body.left(), body.top(), lh, &line, gfx::font(13.5, 400), pal.text);
            super::form::progress(&p, &pal, body.left(), body.top() + lh + 10.0, inner, st.pct as f32 / 100.0);
            if clicked.is_some() && !self.db_cb_stop() { self.cb_import_failed("cancelled"); }
            ui.ctx().request_repaint_after(std::time::Duration::from_millis(200));
            return;
        }
        let kept = kept_rows(&st);
        let lost: Vec<(String, u64)> = lost_rows(&st).into_iter().map(|(l, v, _)| (l, v)).collect();

        let painter = ui.painter().clone();
        let num_w = 90.0;
        let label_f = gfx::font(13.5, 400);
        let wrap = |text: &str, color| gfx::galley_lines(&painter, text, label_f.clone(), color, inner - num_w, lh);
        let kept_g: Vec<_> = kept.iter().map(|(l, _)| wrap(l, pal.text)).collect();
        let lost_g: Vec<_> = lost.iter().map(|(l, _)| wrap(l, pal.text)).collect();
        let mut note = t("Your files were only read. The games are now a PGN file in rsBase's own folder.");
        if !st.report.is_empty() { note = format!("{note} {}", tv("The report was saved as {file}.", &[("file", &st.report)])); }
        let known_g = if st.known > 0 { Some(gfx::galley_lines(&painter, &known_text(&st), label_f.clone(), pal.muted, inner, lh)) } else { None };
        let known_h = known_g.as_ref().map(|g| g.rows.len() as f32 * lh + 8.0).unwrap_or(0.0);
        let note_lh = 12.5 * 1.45;
        let note_g = gfx::galley_lines(&painter, &note, gfx::font(12.5, 400), pal.muted, inner, note_lh);
        let rows_h = |g: &Vec<std::sync::Arc<egui::Galley>>| g.iter().map(|x| x.rows.len() as f32 * lh + 4.0).sum::<f32>();
        let head_h = 22.0 + 10.0;
        let lost_h = if lost.is_empty() { 0.0 } else { 14.0 + lh + 6.0 + rows_h(&lost_g) };
        let body_h = head_h + known_h + rows_h(&kept_g) + lost_h + 12.0 + note_g.rows.len() as f32 * note_lh;
        let max_h = (full.height() - 170.0).max(160.0);
        let title = tv("Imported from {name}", &[("name", &st.name)]);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "cbreport", &title, w, body_h.min(max_h), &[t("Close")]);
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(body.expand2(egui::vec2(2.0, 0.0)));
        // a long report in a low window scrolls with the wheel
        let over = (body_h - body.height()).max(0.0);
        let scroll = (st.scroll - ui.input(|i| i.smooth_scroll_delta.y)).clamp(0.0, over);
        if let Some(c) = self.db.cb.as_mut() { c.scroll = scroll; }
        let mut y = body.top() - scroll;
        gfx::text_in_line(&p, body.left(), y, 22.0, &head_text(&st), gfx::font(15.0, 600), pal.text);
        y += head_h;
        if let Some(g) = known_g { gfx::paint_lines(&p, body.left(), y - 4.0, lh, 13.5, g, pal.muted); y += known_h; }
        let table = |rows: &[(String, u64)], galleys: Vec<std::sync::Arc<egui::Galley>>, y: &mut f32| {
            for ((_, count), g) in rows.iter().zip(galleys) {
                let h = g.rows.len() as f32 * lh;
                gfx::paint_lines(&p, body.left(), *y, lh, 13.5, g, pal.text);
                let num = format_int(*count as i64);
                let nf = gfx::font(13.5, 500);
                let nw = gfx::text_width(&p, &num, nf.clone());
                gfx::text_in_line(&p, body.right() - nw, *y, lh, &num, nf, pal.muted);
                *y += h + 4.0;
            }
        };
        table(&kept, kept_g, &mut y);
        if !lost.is_empty() {
            y += 14.0;
            gfx::text_in_line(&p, body.left(), y, lh, &t("Not carried over"), gfx::font(13.5, 600), pal.text);
            y += lh + 6.0;
            table(&lost, lost_g, &mut y);
        }
        y += 12.0;
        gfx::paint_lines(&p, body.left(), y, note_lh, 12.5, note_g, pal.muted);
        if close || clicked == Some(0) { self.db.cb = None; }
    }
}

/// "12 840 games", or for an update "3 new games" and "No new games".
fn head_text(st: &CbState) -> String {
    let games = st.count.get("games").copied().unwrap_or(0) as i64;
    if !st.update { tn("{n} game", "{n} games", games, &[]) } else if games == 0 { t("No new games") } else { tn("{n} new game", "{n} new games", games, &[]) }
}

fn known_text(st: &CbState) -> String {
    tn("{n} game was already here from an earlier import", "{n} games were already here from an earlier import", st.known as i64, &[])
}

/// What came across, as label and count. A line whose count is zero is left out.
fn kept_rows(st: &CbState) -> Vec<(String, u64)> {
    let n = |k: &str| st.count.get(k).copied().unwrap_or(0);
    [
        (t("Variations"), n("variations")), (t("Comments"), n("comments")), (t("Moves with symbols"), n("symbols")),
        (t("Moves with arrows or coloured squares"), n("shapes")), (t("Games with medals"), n("medals")), (t("Engine evaluations"), n("evals")),
        (t("Move times"), n("times")), (t("Training questions"), n("training")), (t("Critical position marks"), n("critical")), (t("Games from a set-up position"), n("setups")), (t("Chess960 games"), n("chess960")),
    ].into_iter().filter(|x| x.1 > 0).collect()
}

/// What did not come across: label, count, and the numbers in the original of the first games it happened in ("" when
/// the core named none).
fn lost_rows(st: &CbState) -> Vec<(String, u64, String)> {
    let n = |k: &str| st.count.get(k).copied().unwrap_or(0);
    let ex = |k: &str| st.examples.get(k).cloned().unwrap_or_default();
    let mut lost: Vec<(String, u64, String)> = [
        (t("Games marked as deleted"), n("deleted"), String::new()), (t("Database texts"), n("texts"), String::new()),
        (t("Games cut short by a damaged record"), n("damaged"), ex("damaged")),
        (t("Games in an unknown move encoding (kept without moves)"), n("unreadable"), ex("unreadable")),
    ].into_iter().filter(|x| x.1 > 0).collect();
    lost.extend(st.lost.iter().map(|(k, v)| (lost_text(k), *v, ex(k))));
    lost
}

/// The text of the report: what the dialog shows, and for everything that was lost the numbers in the original of the
/// first games it was lost in, so that they can be looked up there.
fn report_text(st: &CbState, date: &str) -> String {
    let mut out = vec![format!("{date}  {}", tv("Imported from {name}", &[("name", &st.source)]))];
    if !st.format.is_empty() { out.push(if st.encoding.is_empty() { st.format.clone() } else { format!("{}, {}", st.format, st.encoding) }); }
    out.push(head_text(st));
    if st.known > 0 { out.push(known_text(st)); }
    for (label, count) in kept_rows(st) { out.push(format!("{label}: {}", format_int(count as i64))); }
    let lost = lost_rows(st);
    if !lost.is_empty() { out.push(String::new()); out.push(t("Not carried over")); }
    for (label, count, games) in lost {
        let which = if games.is_empty() { String::new() } else { format!(" ({})", tv("Game numbers in the original: {list}", &[("list", &games)])) };
        out.push(format!("{label}: {}{which}", format_int(count as i64)));
    }
    out.join("\n") + "\n"
}

/// Adds the report of this run to "<name>.import.txt" beside the PGN. Returns the file's name.
fn write_report(st: &CbState, dst: &str) -> Option<String> {
    use std::io::Write;
    let path = format!("{}.import.txt", dst.strip_suffix(".pgn").unwrap_or(dst));
    let earlier = std::fs::metadata(&path).map(|m| m.len() > 0).unwrap_or(false);
    let mut f = std::fs::OpenOptions::new().create(true).append(true).open(&path).ok()?;
    if earlier { f.write_all(b"\n").ok()?; }
    f.write_all(report_text(st, &crate::trainlogic::today_utc()).as_bytes()).ok()?;
    Some(base_name(&path))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_second_import_of_a_database_finds_the_first() {
        let dir = std::env::temp_dir().join(format!("rsbase_cbimport_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let src = dir.join("My games.cbh");
        std::fs::write(&src, b"x").unwrap();
        let src = src.to_string_lossy().to_string();
        assert_eq!(earlier_import(&dir, &src), None);
        let first = new_target(&dir, &src).unwrap();
        assert!(first.ends_with("My games.pgn"));
        std::fs::write(&first, b"[Event \"?\"]\n\n*\n").unwrap();
        // a PGN without the core's list is not an import that can be added to
        assert_eq!(earlier_import(&dir, &src), None);
        assert!(new_target(&dir, &src).unwrap().ends_with("My games (2).pgn"));
        for version in [1, 2] {   // 2 is what the core writes, 1 what it wrote before 1.0
            let mut list = format!("rsbase-cbsync {version}\n{src}\n").into_bytes();
            list.extend_from_slice(&[0xff, 0x0a, 0x00, 0x80, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12]);   // the hashes are not text
            std::fs::write(format!("{first}.cbsync"), list).unwrap();
            assert_eq!(earlier_import(&dir, &src), Some(first.clone()));
        }
        assert!(new_target(&dir, "/x/twic1675g.pgn.gz").unwrap().ends_with("twic1675g.pgn"));
        // another database of the same name in another folder is a different database
        let other = dir.join("elsewhere");
        std::fs::create_dir_all(&other).unwrap();
        std::fs::write(other.join("My games.cbh"), b"y").unwrap();
        assert_eq!(earlier_import(&dir, &other.join("My games.cbh").to_string_lossy()), None);
        // once the PGN is gone its list does not count
        std::fs::remove_file(&first).unwrap();
        assert_eq!(earlier_import(&dir, &src), None);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_report_names_the_games_that_lost_something() {
        let mut st = CbState { name: "My games.cbh".into(), source: "C:\\Bases\\My games.cbh".into(), done: true, update: true, known: 5, format: "CBH".into(), encoding: "windows-1252".into(), ..Default::default() };
        for (k, v) in [("games", 2u64), ("variations", 7), ("unreadable", 1)] { st.count.insert(k.into(), v); }
        st.lost.push(("critical position marks".into(), 3));
        st.examples.insert("critical position marks".into(), "4, 9".into());
        st.examples.insert("unreadable".into(), "12".into());
        let text = report_text(&st, "2026-12-16");
        assert_eq!(text, "2026-12-16  Imported from C:\\Bases\\My games.cbh\nCBH, windows-1252\n2 new games\n5 games were already here from an earlier import\nVariations: 7\n\nNot carried over\n\
            Games in an unknown move encoding (kept without moves): 1 (Game numbers in the original: 12)\nCritical position marks: 3 (Game numbers in the original: 4, 9)\n");
    }

    #[test]
    fn foreign_databases_are_told_by_their_extension() {
        for name in ["Mega Database 2026.CBH", "my.2cbh", "twic1675.cbv", "Club.SI4", "new.si5", "old.si3", "twic1675g.zip", "mine.pgn.gz", "WAC.epd"] { assert!(is_foreign(name), "{name}"); }
        for name in ["games.pgn", "book.ctg", "club.sg4", "cbh"] { assert!(!is_foreign(name), "{name}"); }
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The Tools menu of the database view and its dialogs: duplicates, the crosstable of the selected game's tournament,
//! saving the filtered games, recent files, the player dossier, and "Copy to another database…". The C++ core does
//! the work (rsdb commands dups, export, append, filecount).

use egui::{Pos2, Rect, Vec2};

use super::deep::Menu;
use super::RsApp;
use crate::wheel::DialogScroll as _;
use crate::gfx;
use crate::i18n::{t, tn, tv};
use crate::widgets::Kit;

/// A question with one paragraph of text. `key` says what the main button does.
#[derive(Clone, Debug)]
pub struct Confirm { pub key: &'static str, pub title: String, pub text: String, pub ok: String, /// a third button between Cancel and `ok`
    pub alt: Option<String> }

/// The Backups dialog: (stamp "2026-12-17 03.45.12", bytes, file name) newest first, the folder they are in, and
/// the chosen row
#[derive(Clone, Debug)]
pub struct Backups { pub rows: Vec<(String, u64, String)>, pub folder: String, pub choice: Option<usize> }

/// "2026-12-17 03.45.12-2" as it is shown: "2026-12-17 03:45:12"
pub fn backup_time(stamp: &str) -> String {
    let s: String = stamp.chars().take(19).collect();
    match s.split_once(' ') { Some((d, h)) => format!("{d} {}", h.replace('.', ":")), None => s }
}

/// A file size in the unit that reads best: KB below 10 MB, then MB
pub fn file_size_text(bytes: u64) -> String {
    if bytes < 10 << 20 { format!("{} KB", crate::i18n::format_int(bytes.div_ceil(1024) as i64)) } else { format!("{} MB", crate::i18n::format_int((bytes >> 20) as i64)) }
}

/// "Copy {count} to…": the possible targets (kind, name, detail, enabled) and the chosen one
#[derive(Clone, Debug)]
pub struct CopyTo { pub targets: Vec<(String, String, String, bool)>, pub choice: Option<usize>, pub n: usize }

pub fn base_name(p: &str) -> String { p.rsplit(['\\', '/']).next().unwrap_or(p).to_string() }

/// Do both paths lead to one file? False if one of them is not there.
fn same_file(a: &std::path::Path, b: &std::path::Path) -> bool { matches!((a.canonicalize(), b.canonicalize()), (Ok(x), Ok(y)) if x == y) }

impl RsApp {
    // ------------------------------------------------------------------ the Tools menu

    pub(super) fn open_tools_menu(&mut self, anchor: Rect) {
        let ev = self.db.selected.and_then(|i| self.db.rows.get(&i)).map(|r| r.event().to_string()).filter(|e| !e.is_empty() && e != "?");
        let mut items: Vec<Option<(String, String, &'static str)>> = vec![
            Some((t("Find and delete duplicate games"), String::new(), "tool-dups")),
            Some((t("Player name spellings…"), String::new(), if self.db.total > 0 { "tool-names" } else { "" })),
            Some((t("Endgame index"), "Ctrl+Shift+E".into(), if self.db.total > 0 { "tool-endings" } else { "" })),
            Some((t("Add missing ECO codes"), String::new(), if self.db.total > 0 { "tool-ecofill" } else { "" })),
            Some((match &ev { Some(e) => tv("Crosstable: {ev}", &[("ev", e)]), None => t("Crosstable (select a game in the list first)") }, String::new(), if ev.is_some() { "tool-xt" } else { "" })),
            Some((t("Save filtered games as a separate PGN"), String::new(), if self.db.view < self.db.total { "tool-filtered" } else { "" })),
            Some((t("Backups of this database…"), String::new(), if self.db_can_save() { "tool-backups" } else { "" })),
        ];
        const RECENT: [&str; 5] = ["tool-recent0", "tool-recent1", "tool-recent2", "tool-recent3", "tool-recent4"];
        for (k, p) in self.recent_files().into_iter().filter(|p| *p != self.db_path()).take(5).enumerate() {
            items.push(Some((tv("Open recent: {baseName}", &[("baseName", &base_name(&p))]), String::new(), RECENT[k])));
        }
        items.push(None);
        let has = self.db.view > 0;
        let pl = if self.db.view > super::print::MAX_PRINT_GAMES { tv("Print or save as HTML: the first {PRINT_MAX} games…", &[("PRINT_MAX", &super::print::MAX_PRINT_GAMES.to_string())]) } else { t("Print or save as HTML…") };
        items.push(Some((pl, String::new(), if has { "tool-print" } else { "" })));
        items.push(Some((t("Similar positions to the board…"), String::new(), if has { "tool-similar" } else { "" })));
        items.push(Some((t("Opening report for the board position…"), String::new(), if has { "tool-openrep" } else { "" })));
        items.push(Some((t("Opening book from these games…"), String::new(), if has { "tool-mkbook" } else { "" })));
        items.push(Some((t("Most interesting games first"), String::new(), if has { "tool-interest" } else { "" })));
        items.push(Some((t("Player dossier…"), String::new(), if self.db.total > 0 { "tool-dossier" } else { "" })));
        items.push(Some((t("Prepare for an opponent…"), String::new(), if self.db.total > 0 { "tool-prep" } else { "" })));
        items.push(Some((t("Analyze games (evaluations and annotations)…"), String::new(), if has { "tool-batch" } else { "" })));
        items.push(Some((t("Engine test: find the best moves…"), String::new(), if has { "tool-test" } else { "" })));
        items.push(Some((t("Engine conformity of a player…"), String::new(), if has { "tool-conf" } else { "" })));
        items.push(Some((t("Error report…"), String::new(), if self.db.view > 0 { "tool-errors" } else { "" })));
        items.push(Some((t("Find my mistakes for training…"), String::new(), if self.db.view > 0 { "tool-mistakes" } else { "" })));
        items.push(Some((t("Find puzzles in these games…"), String::new(), if self.db.view > 0 { "tool-mine" } else { "" })));
        self.menu = Some(Menu { at: Pos2::new(anchor.left(), anchor.bottom() + 4.0), items });
    }

    pub(super) fn db_tool_action(&mut self, key: &str) {
        match key {
            "tool-names" => { if !self.db_names_request() { self.show_toast(&t("The database core closed; reopen the database"), true); } }
            "tool-endings" => self.db_toggle_index("endings"),
            "tool-ecofill" => { if !self.db_ecofill_request() { self.show_toast(&t("The database core closed; reopen the database"), true); } }
            "tool-dups" => { if !self.db_dups_request(false) { self.show_toast(&t("The database core closed; reopen the database"), true); } }
            "tool-xt" => {
                if let Some(ev) = self.db.selected.and_then(|i| self.db.rows.get(&i)).map(|r| (r.event().to_string(), r.date().to_string())) { self.db_event_request(ev.0, ev.1); }
            }
            "tool-interest" => { self.db.sort = ("", 1); self.db_sort_by("Interest"); self.show_toast(&t("Sacrifices, mates, changes of fortune, strong players and upsets come first; the engine is not used"), false); }
            "tool-filtered" => self.save_filtered(),
            "tool-backups" => self.db_backups_request(),
            "tool-prep" => self.open_prep_dialog(None, None),
            "tool-dossier" => self.open_dossier_dialog(),
            "tool-similar" => self.open_similar(),
            "tool-print" => self.print_db_start(),
            "tool-openrep" => self.open_opening_report(None, super::database::Src::Db),
            "tool-mkbook" => self.open_book_ask(),
            "tool-batch" => self.open_batch_ask(),
            "tool-test" => self.open_test_ask(),
            "tool-conf" => self.open_conf_ask(),
            "tool-errors" => self.open_mistakes_ask(true),
            "tool-mistakes" => self.open_mistakes_ask(false),
            "tool-mine" => self.open_mine_ask(),
            k if k.starts_with("tool-recent") => {
                let i: usize = k["tool-recent".len()..].parse().unwrap_or(0);
                let cur = self.db_path();
                if let Some(p) = self.recent_files().into_iter().filter(|p| *p != cur).nth(i) { self.db_open_pending(&p, "user"); }
            }
            _ => {}
        }
    }

    // ------------------------------------------------------------------ duplicates

    /// The core counted the duplicates (remove = false) or removed them (remove = true).
    pub(super) fn dups_answer(&mut self, remove: bool, n: usize) {
        if remove {
            self.db.total = self.db.total.saturating_sub(n);
            self.db.tree_ready = false;
            self.db_apply_filter();
            self.show_toast(&tn("{n} duplicate game deleted", "{n} duplicate games deleted", n as i64, &[]), false);
            return;
        }
        if n == 0 { self.show_toast(&t("No duplicate games"), false); return; }
        self.db.confirm = Some(Confirm {
            key: "dups",
            title: t("Duplicate games"),
            text: tn("{n} game (same players, date, result and moves) already exists in the database. Delete the extra copy?", "{n} games (same players, date, result and moves) already exist in the database. Delete the extra copies?", n as i64, &[]),
            ok: tv("Delete {count}", &[("count", &tn("{n} game", "{n} games", n as i64, &[]))]),
            alt: None,
        });
    }

    // ------------------------------------------------------------------ save filtered

    /// One game or a repertoire in the place of the open database would delete its games. Says so.
    pub(super) fn over_open_db(&mut self, p: &std::path::Path) -> bool {
        let same = same_file(p, std::path::Path::new(&self.db_path()));
        if same { self.show_toast(&t("Cannot export over the open database; choose another file"), true); }
        same
    }

    fn save_filtered(&mut self) {
        let base = self.db.title_text().trim_end_matches(".pgn").trim_end_matches(".PGN").to_string();
        let base = if base.is_empty() { t("Database") } else { base };
        let Some(p) = rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(format!("{base} (filtered).pgn")).save_file() else { return };
        self.db_export_request(p.to_string_lossy().to_string());
    }

    // ------------------------------------------------------------------ copy to another database

    pub(super) fn open_copy_to(&mut self) {
        let n = self.db.marked.len().max(1);
        let cur = self.db_path();
        let mut targets = vec![];
        if self.db.kind != "clip" { targets.push(("clip".to_string(), t("Clip database"), t("Games put aside from any database"), true)); }
        for p in self.library_files().into_iter().filter(|p| *p != cur) { targets.push((p.clone(), base_name(&p), p, true)); }
        targets.push(("pick".into(), t("Another PGN file…"), t("Choose a file; the games are added at its end"), true));
        targets.push(("new".into(), t("A new PGN file…"), t("Choose a name and a folder"), true));
        self.db.copy_to = Some(CopyTo { targets, choice: None, n });
    }

    fn copy_to_go(&mut self, kind: &str) {
        let (path, label) = match kind {
            "clip" => (super::rowmenu::clip_path(), t("the clip database")),
            "pick" => {
                let Some(p) = rfd::FileDialog::new().add_filter("PGN", &["pgn", "PGN"]).pick_file() else { return };
                let s = p.to_string_lossy().to_string();
                self.db_add_library(&s);
                let b = base_name(&s);
                (s, b)
            }
            "new" => {
                let Some(p) = rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(t("Games.pgn")).save_file() else { return };
                // for a new file: create it empty, then the core adds the games at its end
                // the file is emptied, so it must not be the one the games come from
                if same_file(&p, std::path::Path::new(&self.db_path())) { self.show_toast(&t("These games are already in this database"), true); return; }
                if let Err(e) = std::fs::write(&p, b"") { self.show_toast(&tv("Could not copy: {message}", &[("message", &crate::i18n::io_err(&e))]), true); return; }
                let s = p.to_string_lossy().to_string();
                self.db_add_library(&s);
                let b = base_name(&s);
                (s, b)
            }
            p => (p.to_string(), base_name(p)),
        };
        self.pick_start_to(path, label);
    }

    // ------------------------------------------------------------------ dialogs

    /// A dialog with one paragraph of text
    pub(super) fn confirm_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(c) = self.db.confirm.clone() else { return };
        let pal = self.pal;
        let w = 460.0f32.min(full.width() - 40.0);
        let lh = 13.5 * 1.45;
        let g = gfx::galley_lines(&ui.painter().clone(), &c.text, gfx::font(13.5, 400), pal.text, w - 2.0 - 40.0, lh);
        let body_h = g.rows.len() as f32 * lh;
        let mut buttons = vec![t("Cancel")];
        buttons.extend(c.alt.clone());
        buttons.push(c.ok.clone());
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "confirm", &c.title, w, body_h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::paint_lines(&p, body.left(), body.top(), lh, 13.5, g, pal.text);
        // the keys are for this question, and a dialog under it does not get them
        ui.ctx().input_mut(|i| i.events.retain(|e| !matches!(e, egui::Event::Key { key: egui::Key::Escape | egui::Key::Enter, pressed: true, .. })));
        if ui.ctx().text_edit_focused() { ui.ctx().memory_mut(|m| if let Some(id) = m.focused() { m.surrender_focus(id); }); }
        // 1 = the main button, 2 = the one between it and Cancel, 0 = Cancel or the dialog closed
        let answer = match clicked { Some(i) if i + 1 == buttons.len() => 1, Some(0) => 0, Some(_) => 2, None if close => 0, None => return };
        self.db.confirm = None;
        let ctx = ui.ctx().clone();
        match (c.key, answer) {
            ("dups", 1) => { self.db_dups_request(true); }
            ("unsaved", a) => self.db_unsaved_answer(a, &ctx),
            ("search-replace", a) => self.mask_replace_answer(a == 1),
            ("listfile", a) => self.db_list_answer(a, &ctx),
            _ => {}
        }
    }

    /// The backups of the open database, newest first. "Restore" puts the chosen one back; the core keeps the
    /// present file as a backup before it does.
    pub(super) fn backups_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.backups.clone() else { return };
        let pal = self.pal;
        let w = 520.0f32.min(full.width() - 40.0);
        let nl = 14.0 * 1.45;
        let dl = 12.5 * 1.45;
        let row_h = 8.0 + nl + 2.0 + dl + 8.0;
        let n = d.rows.len().max(1) as f32;
        let list_h = if d.rows.is_empty() { 0.0 } else { (n * row_h + (n - 1.0) * 2.0).min(320.0) };
        let note = if d.rows.is_empty() { t("No backups yet. With the setting on, rsBase keeps a copy of the file from before the first change of each session.") }
            else { tv("Folder: {folder}. Restoring keeps the present file as one more backup; changes that are not saved are dropped.", &[("folder", &d.folder)]) };
        let nlh = 12.5 * 1.45;
        let ng = gfx::galley_lines(&ui.painter().clone(), &note, gfx::font(12.5, 400), pal.muted, w - 42.0, nlh);
        let body_h = list_h + if d.rows.is_empty() { 0.0 } else { 10.0 } + ng.rows.len() as f32 * nlh;
        let title = tv("Backups: {name}", &[("name", self.db.title_text())]);
        let buttons = if d.rows.is_empty() { vec![t("Close")] } else { vec![t("Close"), t("Restore")] };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "backups", &title, w, body_h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let list = Rect::from_min_size(body.min, Vec2::new(body.width(), list_h));
        let mut go = false;
        if !d.rows.is_empty() {
            let mut svg = std::mem::take(&mut self.svg);
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(list));
            cui.set_clip_rect(list);
            egui::ScrollArea::vertical().id_salt("backups-list").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
                let top = ui.cursor().min.y;
                let p = ui.painter().clone();
                let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
                for (i, (stamp, bytes, file)) in d.rows.iter().enumerate() {
                    let r = Rect::from_min_size(Pos2::new(list.left(), top + i as f32 * (row_h + 2.0)), Vec2::new(list.width(), row_h));
                    let resp = kit.hit(r, ("backup", i), true);
                    if d.choice == Some(i) { gfx::fill_rect(&p, r, 6.0, pal.accent_soft); } else if resp.hovered() { gfx::fill_rect(&p, r, 6.0, pal.panel2); }
                    let nf = gfx::font(14.0, 500);
                    let df = gfx::font(12.5, 400);
                    let detail = format!("{} · {file}", file_size_text(*bytes));
                    gfx::text_in_line(&p, r.left() + 10.0, r.top() + 8.0, nl, &backup_time(stamp), nf, pal.text);
                    gfx::text_in_line(&p, r.left() + 10.0, r.top() + 8.0 + nl + 2.0, dl, &gfx::ellipsize(&p, &detail, &df, r.width() - 20.0), df, pal.muted);
                    if resp.clicked() { d.choice = Some(i); }
                    if resp.double_clicked() { d.choice = Some(i); go = true; }
                }
                kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(list.left(), top), Vec2::new(list.width(), n * row_h + (n - 1.0) * 2.0)), egui::Sense::hover());
            });
            self.svg = svg;
        }
        gfx::paint_lines(&p, body.left(), list.bottom() + if d.rows.is_empty() { 0.0 } else { 10.0 }, nlh, 12.5, ng, pal.muted);
        if clicked == Some(1) || go {
            match d.choice {
                None => { self.show_toast(&t("Choose a backup first"), false); self.db.backups = Some(d); }
                Some(i) => { self.db.backups = None; self.db_restore_request(d.rows[i].0.clone()); }
            }
            return;
        }
        self.db.backups = if close || clicked == Some(0) { None } else { Some(d) };
    }

    /// A list of targets, with the name above the details and the chosen one in the accent colour, and a note under
    /// it
    pub(super) fn copy_to_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.copy_to.clone() else { return };
        let pal = self.pal;
        let w = 520.0f32.min(full.width() - 40.0);
        let nl = 14.0 * 1.45;
        let dl = 12.5 * 1.45;
        let row_h = 8.0 + nl + 2.0 + dl + 8.0;
        let list_h = (d.targets.len() as f32 * row_h + (d.targets.len() as f32 - 1.0) * 2.0).min(320.0);
        let note = t("The games are added at the end of the chosen file; nothing already in it changes.");
        let nlh = 12.5 * 1.45;
        let ng = gfx::galley_lines(&ui.painter().clone(), &note, gfx::font(12.5, 400), pal.muted, w - 42.0, nlh);
        let body_h = list_h + 10.0 + ng.rows.len() as f32 * nlh;
        let title = tv("Copy {count} to…", &[("count", &tn("{n} game", "{n} games", d.n as i64, &[]))]);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "copyto", &title, w, body_h, &[t("Cancel"), t("Copy")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let list = Rect::from_min_size(body.min, Vec2::new(body.width(), list_h));
        let mut go = false;
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(list));
            cui.set_clip_rect(list);
            egui::ScrollArea::vertical().id_salt("copyto-list").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
                let top = ui.cursor().min.y;
                let p = ui.painter().clone();
                let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
                for (i, (_, name, detail, en)) in d.targets.iter().enumerate() {
                    let r = Rect::from_min_size(Pos2::new(list.left(), top + i as f32 * (row_h + 2.0)), Vec2::new(list.width(), row_h));
                    let resp = kit.hit(r, ("copyto", i), *en);
                    if d.choice == Some(i) { gfx::fill_rect(&p, r, 6.0, pal.accent_soft); } else if *en && resp.hovered() { gfx::fill_rect(&p, r, 6.0, pal.panel2); }
                    let a = if *en { 1.0 } else { 0.45 };
                    let nf = gfx::font(14.0, 500);
                    let df = gfx::font(12.5, 400);
                    gfx::text_in_line(&p, r.left() + 10.0, r.top() + 8.0, nl, &gfx::ellipsize(&p, name, &nf, r.width() - 20.0), nf, crate::theme::with_alpha(pal.text, a));
                    gfx::text_in_line(&p, r.left() + 10.0, r.top() + 8.0 + nl + 2.0, dl, &gfx::ellipsize(&p, detail, &df, r.width() - 20.0), df, crate::theme::with_alpha(pal.muted, a));
                    if *en && resp.clicked() { d.choice = Some(i); }
                    if *en && resp.double_clicked() { d.choice = Some(i); go = true; }
                }
                let n = d.targets.len() as f32;
                kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(list.left(), top), Vec2::new(list.width(), n * row_h + (n - 1.0) * 2.0)), egui::Sense::hover());
            });
        }
        self.svg = svg;
        gfx::paint_lines(&p, body.left(), list.bottom() + 10.0, nlh, 12.5, ng, pal.muted);
        if clicked == Some(1) || go {
            match d.choice {
                None => { self.show_toast(&t("Choose where the games go"), false); self.db.copy_to = Some(d); }
                Some(i) => { self.db.copy_to = None; let k = d.targets[i].0.clone(); self.copy_to_go(&k); }
            }
            return;
        }
        self.db.copy_to = if close || clicked == Some(0) { None } else { Some(d) };
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The Settings view. A list of the sections is on the left, 196px wide, and becomes a wrapped row at the top when
//! the window is narrower than 960px. Each setting is a row with a label of 204px and its control, which move below
//! each other under 760px.

use std::collections::{BTreeMap, HashMap};

use egui::{Color32, Key, Pos2, Rect, Vec2};

use super::backmerge;
use super::mask::Ctx;
use super::{form, RsApp};
use crate::crashlog;
use crate::datafolder;
use crate::dgt::{DgtEvent, Status};
use crate::engine::{self, Engine, UciOption};
use crate::engines::{self as el, Entry};
use crate::gfx;
use crate::i18n::{t, tn, tv};
use crate::theme::{self, Palette};
use crate::widgets::Kit;

pub const APP_VERSION: &str = env!("CARGO_PKG_VERSION");
pub const RELEASES_URL: &str = "https://github.com/Revengesuzuki/rsBase/releases";
const PROJECT_URL: &str = "https://github.com/Revengesuzuki/rsBase";
const LINE: f32 = 13.5 * 1.45;
const HINT: f32 = 12.0 * 1.45;

/// What a control asked for. It is done after drawing, because drawing borrows the window.
enum Act {
    Set(&'static str, String),
    Toggle(&'static str, bool),
    Pick(&'static str),
    Clear(&'static str),
    Open(&'static str, Rect),
    Nav(usize),
    DeletePuzzles,
    SaveBackup,
    RestoreBackup,
    MergeBackup,
    MoveData,
    StandardFolder,
    CopyLink,
    CheckUpdate,
    ShowUpdate,
    GetTables,
    StopTables,
    ErrorLog,
    Record(String),
    RemoveKey(String),
    AddEngine,
    EngineOptions(String),
    RemoveEngine(String),
    RenameEngine(String, String),
    DgtConnect,
    DgtPorts,
}

/// An engine started for a moment to read its name (Add engine) or its options (Options…)
pub struct Probe { engine: Engine, path: String, id: Option<String> }

pub struct OptDlg { id: String, title: String, path: String, opts: Vec<UciOption>, all: Vec<UciOption>, values: HashMap<String, String>, scroll: f32, content_h: f32, open: Option<(String, Rect)> }

#[derive(Default)]
pub struct SetUi {
    scroll: f32,
    content_h: f32,
    open: Option<(&'static str, Rect)>,
    bufs: HashMap<String, String>,
    pub recording: Option<String>,
    active: usize,
    tops: Vec<f32>,
    jump: Option<usize>,
    log_scroll: f32,
    probe: Option<Probe>,
    pub opts: Option<OptDlg>,
    /// a question with Cancel and another button: (title, text, key of the action)
    pub confirm: Option<(String, Vec<String>, String)>,
    restore: Option<crashlog::Parsed>,
    /// the folder in the question about the data folder, then the copy to it
    move_to: Option<std::path::PathBuf>,
    moving: Option<std::sync::Arc<datafolder::Copying>>,
    /// the user knows that the data folder is missing
    missing_told: bool,
    pub errlog: bool,
    /// F1: the list of shortcuts in a dialog
    pub f1: bool,
    /// how many errors were recorded since the log was last opened, for the notice at the start
    pub notice: usize,
    f1_scroll: f32,
    content_h_f1: f32,
    tables: Option<crate::tbfetch::TbFetch>,
    tables_error: Option<String>,
    pub dgt: crate::dgt::Dgt,
    dgt_started: bool,
    /// the move that the DGT board has just added to the game
    dgt_new: Option<crate::chess::game::NodeId>,
}

impl SetUi {
    /// for the walk through the screens (tour.rs)
    pub(super) fn open_drop(&mut self, key: &'static str, at: Rect) { self.open = Some((key, at)); }
    pub(super) fn close_drop(&mut self) { self.open = None; }
}

fn sections() -> Vec<String> {
    ["Engine", "Engines", "Training", "Appearance", "Sound", "DGT board", "Your data", "Your shortcuts", "Shortcuts", "Engine log"].iter().map(|s| t(s)).collect()
}

/// for tests in the window, where the file dialog cannot be used: the backup file to write or read
fn test_backup() -> Option<std::path::PathBuf> { std::env::var_os("RSBASE_BACKUP").map(Into::into) }

/// The list of shortcuts
pub fn shortcut_groups() -> Vec<(String, Vec<(String, String)>)> {
    let g = |title: &str, rows: &[(&str, &str)]| (t(title), rows.iter().map(|(k, d)| (t(k), t(d))).collect::<Vec<_>>());
    vec![
        g("Navigation", &[("→  /  Space", "Next move"), ("←  /  Backspace", "Previous move"), ("Home / End", "Start / end of the game"), ("↑ ↓", "Switch between variations at this point"), ("M", "Leave the variation"), ("T", "One move back (the next move becomes a variation)"), ("Ctrl+G", "Go to move number"), ("Ctrl+K  /  /", "Type a move"), ("*", "Autoplay / stop"), ("Page Up / Down", "Scroll the notation"), ("Ctrl+F  /  F", "Flip board"), ("Ctrl+Tab  /  Ctrl+Shift+Tab", "Next / previous game tab"), ("Ctrl+T", "New game tab"), ("Ctrl+W", "Close the game tab"), ("Tab", "Notation / tree / info tab")]),
        g("Entering moves", &[("Ctrl + move", "Add as a variation without asking"), ("Shift + move", "Overwrite the next move without asking"), ("Enter", "Play the engine’s best move"), ("Ctrl+Space", "Add the engine’s best line as a variation")]),
        g("Editing", &[("Ctrl+A", "Comment after the move"), ("Ctrl+Shift+A", "Comment before the move"), ("Shift+1 … 6  /  ! ?", "Move annotation: !  ?  !!  ??  !?  ?!"), ("Alt+1 … 8", "Position: =  ∞  ⩲  ⩱  ±  ∓  +−  −+"), ("Shift+0 / Alt+0", "Clear move / position annotation"), ("Ctrl+Y", "Delete variation"), ("Del", "Delete this move and the rest"), ("]", "Cut following moves"), ("[", "Cut previous moves"), ("Ctrl+Shift+Y", "Remove all variations and comments"), ("Ctrl+Alt+Y", "Delete all arrows and colored squares"), ("Ctrl+Z", "Undo"), ("Ctrl+Shift+Z", "Redo"), ("Right-click + drag", "Draw an arrow (Shift red, Alt blue, Ctrl yellow)"), ("Right-click", "Color a square")]),
        g("Engine", &[("Alt+F2", "Engine on / off"), ("Alt+F3", "Second engine on / off (side-by-side analysis)"), ("+ / −", "More / fewer lines"), ("X", "Show the threat"), ("E", "Explain the last move and the position"), ("Shift+E", "Why not this move?"), ("Shift+F6", "Find the novelty (against the open database)"), ("Ctrl+Shift+F", "Search the database for the board position"), ("Ctrl+Alt+C", "Classify the opening (ECO and name)")]),
        g("Game and database", &[("Ctrl+N", "New game"), ("Ctrl+O", "Open PGN"), ("Ctrl+S", "Save to database"), ("Ctrl+R", "Update the game in the database"), ("Ctrl+Shift+S", "Save as PGN file"), ("Ctrl+P", "Print the game, PDF or HTML file"), ("F10 / Ctrl+F10", "Next / previous game in the list"), ("F11 / Ctrl+F11", "Next / previous game in the list"), ("Ctrl+C", "Copy PGN"), ("Ctrl+Shift+C", "Copy FEN"), ("Ctrl+V", "Paste FEN or PGN"), ("↑ ↓ (in the list)", "Next / previous game in the list"), ("Page Up / Down (in the list)", "One page up / down"), ("Home / End (in the list)", "First / last game"), ("Enter (in the list)", "Open the game"), ("Esc (in the list)", "Close the index, or the database"), ("Ctrl+F (in the list)", "Advanced game search"), ("Ctrl+P / Ctrl+T (in the list)", "Player / tournament index"), ("Ctrl+E (in the list)", "Opening index"), ("Ctrl+Shift+E (in the list)", "Endgame index"), ("Ctrl+L (in the list)", "Back to the game list"), ("Ctrl+click / Shift+click (in the list)", "Pick several games"), ("Ctrl+A (in the list)", "Pick all games"), ("Ctrl+C (in the list)", "Copy the picked games as PGN"), ("Del (in the list)", "Delete the picked games"), ("Ctrl+Z (in the list)", "Undo the last deletion"), ("Ctrl+Z / Ctrl+P (in Repertoire)", "Undo / print the repertoire"), ("F1", "This list")]),
    ]
}

/// The options of a drop-down: (value, label)
fn options(key: &str, list: &[Entry]) -> Vec<(String, String)> {
    let p = |v: &[(&str, &str)]| v.iter().map(|(a, b)| (a.to_string(), t(b))).collect::<Vec<_>>();
    match key {
        "evalMode" => p(&[("NNUE", "NNUE only"), ("Hybrid", "Hybrid (NNUE + classical)"), ("Positional", "Classical")]),
        "lang" => {
            let mut v = vec![(String::new(), t("System language"))];
            for l in crate::i18n::LANGUAGES { v.push((l.code.into(), if l.review { l.name.into() } else { tv("{name} (community review wanted)", &[("name", l.name)]) })); }
            v
        }
        "theme" => p(&[("dark", "Dark"), ("light", "Light"), ("system", "Same as the system")]),
        "pieceStyle" => crate::pieces::STYLES.iter().map(|s| (s.key.to_string(), t(s.label))).collect(),
        "boardTheme" => p(&[("stone", "Stone"), ("tournament", "Tournament (green)"), ("walnut", "Walnut"), ("slate", "Slate"), ("olive", "Olive"), ("marble", "Marble")]),
        "textScale" => vec![("90".into(), crate::i18n::pct(90)), ("100".into(), t("100% (default)")), ("110".into(), crate::i18n::pct(110)), ("120".into(), crate::i18n::pct(120)), ("130".into(), crate::i18n::pct(130))],
        "notationStyle" => p(&[("table", "Table (number, White, Black)"), ("text", "Text (ChessBase style)")]),
        "notationZoom" => super::NOTATION_ZOOMS.iter().map(|v| (v.to_string(), if *v == 100 { t("100% (default)") } else { crate::i18n::pct(*v as i64) })).collect(),
        "hintColors" => p(&[("standard", "Green, yellow, red"), ("colorblind", "For colour blindness: blue dot good, yellow ring so-so, orange square bad")]),
        "liveDepth" => std::iter::once(("0".to_string(), t("No limit"))).chain([16, 20, 24, 28, 32, 40].map(|n| (n.to_string(), tv("depth {n}", &[("n", &n.to_string())])))).collect(),
        "arrowCount" => vec![("0".into(), t("One per engine line (1–5, − / + in the engine panel)")), ("1".into(), t("Best move only")), ("2".into(), t("2 best moves")), ("3".into(), t("3 best moves")), ("4".into(), t("4 best moves")), ("5".into(), t("5 best moves"))],
        "soundSet" => p(&[("rsbase", "rsBase (default)"), ("files", "Your own files from rsBase/sounds")]),
        "soundVolume" => vec![("25".into(), t("Quiet")), ("50".into(), t("Normal")), ("80".into(), t("Loud"))],
        k if k.starts_with("job:") => { let job = &k[4..]; el::choices(list, job == "second" || job == "matchB") }
        _ => vec![],
    }
}

impl RsApp {
    fn set_value(&self, key: &str) -> String {
        let s = &self.s;
        match key {
            "evalMode" => s.eval_mode.clone(), "lang" => s.lang.clone(), "theme" => s.theme.clone(), "pieceStyle" => s.piece_style.clone(),
            "boardTheme" => s.board_theme.clone(), "textScale" => s.text_scale.to_string(), "notationStyle" => s.notation_style.clone(),
            "notationZoom" => s.notation_zoom.to_string(), "hintColors" => s.hint_colors.clone(), "arrowCount" => s.arrow_count.to_string(),
            "liveDepth" => s.live_depth.to_string(),
            "soundSet" => if s.sound_set == "files" { "files" } else { "rsbase" }.into(), "soundVolume" => s.sound_volume.to_string(),
            "dgtPort" => s.dgt_port.clone(),
            k if k.starts_with("job:") => self.engine_jobs().get(&k[4..]).cloned().unwrap_or_default(),
            _ => String::new(),
        }
    }

    fn set_flag(&mut self, key: &str) -> &mut bool {
        let s = &mut self.s;
        match key {
            "playBook" => &mut s.play_book, "premove" => &mut s.premove, "commentary" => &mut s.commentary, "commentaryInNotation" => &mut s.commentary_in_notation,
            "saveAnalysed" => &mut s.save_analysed, "dbBackups" => &mut s.db_backups, "autoUpdate" => &mut s.auto_update, "autoInstall" => &mut s.auto_install, "onlineTablebase" => &mut s.online_tablebase, "autoFlip" => &mut s.auto_flip,
            "showClocks" => &mut s.show_clocks, "boardNames" => &mut s.board_names, "coords" => &mut s.coords, "lastMove" => &mut s.last_move, "legalMoves" => &mut s.legal_moves, "checkGlow" => &mut s.check_glow, "animate" => &mut s.animate,
            "assisted" => &mut s.assisted, "blunderCheck" => &mut s.blunder_check, "moveBadges" => &mut s.move_badges, "arrows" => &mut s.arrows,
            "newMoveDialog" => &mut s.new_move_dialog, "sound" => &mut s.sound, _ => &mut s.dgt_connect,
        }
    }

    // ------------------------------------------------------------------ engine list

    pub(super) fn engine_list(&self) -> Vec<Entry> { el::normalize_list(&self.s.engines) }
    pub(super) fn engine_jobs(&self) -> BTreeMap<String, String> { el::normalize_jobs(&self.s.engine_jobs, &self.engine_list()) }
    pub(super) fn main_engine_path(&self) -> String {
        if !self.s.engine_path.is_empty() { self.s.engine_path.clone() } else { engine::default_engine_path().unwrap_or_default() }
    }
    /// The engine for a job, None when none is set
    pub(super) fn job_engine(&self, job: &str) -> Option<Entry> { el::resolve_id(&self.engine_list(), self.engine_jobs().get(job).map(String::as_str).unwrap_or(""), &self.main_engine_path()) }

    pub(super) fn save_list(&mut self, list: &[Entry], jobs: &BTreeMap<String, String>) {
        self.s.engines = el::list_to_json(list);
        let j = el::normalize_jobs(&el::jobs_to_json(jobs), list);
        self.s.engine2_path = el::resolve_id(list, j.get("second").map(String::as_str).unwrap_or(""), "").map(|e| e.path).unwrap_or_default();
        self.s.engine_jobs = el::jobs_to_json(&j);
        self.s.save();
    }

    pub(super) fn set_job(&mut self, job: &str, id: &str) {
        let mut j = self.engine_jobs();
        j.insert(job.to_string(), id.to_string());
        let l = self.engine_list();
        self.save_list(&l, &j);
    }

    /// Older settings have a single path for the second engine. This moves it into the list, once.
    pub(super) fn migrate_engines(&mut self) {
        let l = self.engine_list();
        let j = self.engine_jobs();
        let (l, mut j, mut changed) = el::migrate(&l, &j, &self.s.engine2_path.clone());
        if self.store.get("rs.engines.v1").is_none() {
            if self.s.analysis_engine == "second" && j.get("second").is_some_and(|x| !x.is_empty()) { let s2 = j["second"].clone(); j.insert("analysis".into(), s2); changed = true; }
            self.store.set("rs.engines.v1", "1");
        }
        if changed { self.save_list(&l, &j); }
    }


    fn start_probe(&mut self, ctx: &egui::Context, path: String, id: Option<String>) {
        let mut e = Engine::new();
        let c = ctx.clone();
        match e.start(&path, vec![], move || c.request_repaint()) {
            Ok(()) => self.set_ui.probe = Some(Probe { engine: e, path, id }),
            Err(m) => self.show_toast(&tv("Could not start the engine: {message}", &[("message", &crate::i18n::t_err(&m))]), true),
        }
    }

    fn probe_tick(&mut self) {
        let Some(pr) = self.set_ui.probe.as_mut() else { return };
        let evs = pr.engine.poll();
        let failed = evs.iter().find_map(|e| match e { engine::Event::Closed(m) => Some(m.clone().unwrap_or_else(|| t("The engine closed"))), engine::Event::Error(m) => Some(m.clone()), _ => None });
        let ready = pr.engine.state == engine::State::Idle;
        if !(ready || failed.is_some()) { return; }
        let mut pr = self.set_ui.probe.take().unwrap();
        let name = el::engine_label(&pr.engine.name, &pr.path);
        let opts: Vec<UciOption> = pr.engine.option_order.iter().filter_map(|n| pr.engine.options.get(n).cloned()).collect();
        pr.engine.quit();
        if !ready {
            let m = failed.unwrap_or_default();
            self.show_toast(&tv("Could not start the engine: {message}", &[("message", &crate::i18n::t_err(&m))]), true);
            return;
        }
        match pr.id {
            None => {
                let list = self.engine_list();
                match el::add_engine(&list, &pr.path, &name) {
                    Ok((l, _)) => { let j = self.engine_jobs(); self.save_list(&l, &j); }
                    Err(m) => self.show_toast(&m, true),
                }
            }
            Some(id) => {
                let Some(entry) = self.engine_list().into_iter().find(|e| e.id == id) else { return };
                let shown = el::editable(&opts);
                let values = shown.iter().map(|o| {
                    let v = entry.options.get(&o.name).cloned().unwrap_or_else(|| o.default.clone().unwrap_or_default());
                    (o.name.clone(), if v == "<empty>" { String::new() } else { v })
                }).collect();
                self.set_ui.opts = Some(OptDlg { id, title: tv("{name} options", &[("name", &entry.name)]), path: format!("{}: {}", if name.is_empty() { entry.name.clone() } else { name }, entry.path), opts: shown, all: opts, values, scroll: 0.0, content_h: 0.0, open: None });
            }
        }
    }

    // ------------------------------------------------------------------ applying a change

    /// The settings of the engine have changed: restarts it.
    fn restart_engine(&mut self, ctx: &egui::Context) {
        if self.engine.running() {
            self.engine.quit();
            if self.engine_on { self.engine_on = false; self.toggle_engine(ctx, Some(true)); }
            else { let _ = self.ensure_engine(ctx); }
        }
    }

    fn apply_select(&mut self, ctx: &egui::Context, key: &str, v: String) {
        let num = |x: &str, d: u32| x.parse::<u32>().unwrap_or(d);
        match key {
            "evalMode" => { self.s.eval_mode = v; self.s.save(); self.restart_engine(ctx); }
            "lang" => { self.s.lang = v; self.s.save(); self.show_toast(&t("The language changes when rsBase is restarted."), false); }
            "theme" => { self.s.theme = v; self.s.save(); self.apply_theme(ctx); }
            "pieceStyle" => { self.s.piece_style = v; self.s.save(); }
            "boardTheme" => { self.s.board_theme = v; self.s.save(); }
            "textScale" => { self.s.text_scale = num(&v, 100); self.s.save(); self.apply_style(ctx); }
            "notationStyle" => { self.s.notation_style = v; self.s.save(); }
            "notationZoom" => { self.s.notation_zoom = num(&v, 100); self.s.save(); }
            "hintColors" => { self.s.hint_colors = v; self.s.save(); }
            "liveDepth" => { self.s.live_depth = num(&v, 0); self.s.save(); self.start_analysis(); self.start_analysis2(); }
            "arrowCount" => { self.s.arrow_count = num(&v, 0); self.s.save(); }
            "soundSet" => { self.s.sound_set = v; self.s.save(); self.sound.play_later("capture", self.s.sound_volume as f32 / 100.0, &self.s.sound_set, 120); }
            "soundVolume" => { self.s.sound_volume = num(&v, 50); self.s.save(); self.sound.play("move", self.s.sound_volume as f32 / 100.0, &self.s.sound_set); }
            "dgtPort" => { self.s.dgt_port = v; self.s.save(); }
            k if k.starts_with("job:") => { self.set_job(&k[4..], &v); }
            _ => {}
        }
    }

    fn apply_toggle(&mut self, ctx: &egui::Context, key: &str, on: bool) {
        *self.set_flag(key) = on;
        self.s.save();
        match key {
            "playBook" => self.restart_engine(ctx),
            "sound" if on => self.sound.play("move", self.s.sound_volume as f32 / 100.0, &self.s.sound_set),
            "arrows" | "moveBadges" | "coords" | "animate" | "commentary" | "onlineTablebase" => {}
            _ => {}
        }
    }

    fn apply_text(&mut self, ctx: &egui::Context, key: &str, v: &str) {
        match key {
            "threads" | "hash" => {
                use crate::settings::{cores, HASH_MB};
                let (min, max, cur) = if key == "threads" { (1, cores(), self.s.threads) } else { (HASH_MB.0, HASH_MB.1, self.s.hash) };
                let n = v.trim().parse::<f64>().map(|x| x.round() as i64).unwrap_or(cur as i64).clamp(min as i64, max as i64) as u32;
                if key == "threads" { self.s.threads = n; } else { self.s.hash = n; }
                self.s.save();
                self.set_ui.bufs.insert(key.into(), n.to_string());
                self.set_engine_number(key, n);
                let _ = ctx;
            }
            "analysisMs" => {
                let n = v.trim().parse::<f64>().map(|x| x.round() as i64).unwrap_or(1500).clamp(100, 60000) as u32;
                self.s.analysis_ms = n; self.s.save();
                self.set_ui.bufs.insert(key.into(), n.to_string());
            }
            "myNames" => { self.s.my_names = v.trim().chars().take(200).collect(); self.s.save(); }
            _ => {}
        }
    }

    /// Threads or hash of the engine that is running
    pub(super) fn set_engine_number(&mut self, key: &str, n: u32) {
        if !self.engine.running() { return; }
        let mut ev = vec![];
        self.engine.set_between(if key == "threads" { "Threads" } else { "Hash" }, &n.to_string(), &mut ev);
        for e in ev { if let crate::engine::Event::Again { tags } = e { self.search_again(tags); } }
        if self.engine_on { self.start_analysis(); }
    }

    fn pick_path(&mut self, ctx: &egui::Context, key: &str) {
        let d = rfd::FileDialog::new();
        let picked = match key {
            "syzygyPath" => d.pick_folder(),
            "evalFile" => d.add_filter("NNUE", &["rsnnue", "nnue"]).pick_file(),
            "bookFile" => d.add_filter("Polyglot", &["bin"]).pick_file(),
            _ => if cfg!(windows) { d.add_filter("Engine", &["exe"]).pick_file() } else { d.pick_file() },
        };
        let Some(p) = picked else { return };
        let p = p.to_string_lossy().to_string();
        self.set_path(ctx, key, p);
    }

    fn set_path(&mut self, ctx: &egui::Context, key: &str, p: String) {
        match key { "enginePath" => self.s.engine_path = p, "evalFile" => self.s.eval_file = p, "syzygyPath" => self.s.syzygy_path = p, "bookFile" => self.s.book_file = p, _ => return }
        self.s.save();
        self.restart_engine(ctx);
    }

    fn puzzle_count(&self) -> usize {
        self.store.get("rsbase.puzzles").and_then(|s| serde_json::from_str::<serde_json::Value>(s).ok()).map(|v| match v { serde_json::Value::Array(a) => a.len(), serde_json::Value::Object(o) => o.get("items").and_then(|i| i.as_array()).map_or(o.len(), |a| a.len()), _ => 0 }).unwrap_or(0)
    }

    /// Everything a backup holds: the store, the settings and the files with training data
    fn backup_data(&self) -> serde_json::Value {
        let mut b = crashlog::collect_backup(&self.store, &self.s.to_backup());
        if let Some(keys) = b["keys"].as_object_mut() { for (k, v) in Self::read_data_files() { keys.insert(k, serde_json::Value::String(v)); } }
        b
    }

    pub(super) fn save_backup(&mut self) {
        let b = self.backup_data();
        let day = b["created"].as_str().unwrap_or("").chars().take(10).collect::<String>();
        let name = tv("rsBase backup {day}.json", &[("day", &day)]);
        let Some(p) = test_backup().or_else(|| rfd::FileDialog::new().add_filter("JSON", &["json"]).set_file_name(&name).save_file()) else { return };
        let keys: BTreeMap<String, String> = b["keys"].as_object().map(|o| o.iter().map(|(k, v)| (k.clone(), v.as_str().unwrap_or("").to_string())).collect()).unwrap_or_default();
        match crate::settings::write_atomic(&p, serde_json::to_string_pretty(&b).unwrap_or_default()) {
            Ok(_) => self.show_toast(&tv("Saved: {describeBackup}", &[("describeBackup", &crashlog::describe_backup(&keys))]), false),
            Err(e) => self.show_toast(&tv("Could not save the backup: {message}", &[("message", &crate::i18n::io_err(&e))]), true),
        }
    }

    /// The data of this computer as in a backup, for the merge
    fn own_keys(&self) -> BTreeMap<String, String> { self.backup_data()["keys"].as_object().map(|o| o.iter().map(|(k, v)| (k.clone(), v.as_str().unwrap_or("").to_string())).collect()).unwrap_or_default() }

    /// Chooses a backup file and asks before it replaces the data (`merge`: before it is added to the data)
    pub(super) fn pick_backup(&mut self, merge: bool) {
        let Some(p) = test_backup().or_else(|| rfd::FileDialog::new().add_filter("JSON", &["json"]).pick_file()) else { return };
        let txt = match std::fs::read(&p) { Ok(b) if b.len() <= 50 * 1024 * 1024 => String::from_utf8_lossy(&b).to_string(), Ok(_) => { self.show_toast(&t("The file is too large for an rsBase backup."), true); return; } Err(e) => { self.show_toast(&tv("Could not open: {message}", &[("message", &crate::i18n::io_err(&e))]), true); return; } };
        match crashlog::parse_backup(&txt) {
            Ok(parsed) => {
                let when = if parsed.created.len() >= 19 { format!("{} {} UTC", &parsed.created[..10], &parsed.created[11..16]) } else { t("an unknown date") };
                if merge {
                    let (_, gain) = backmerge::merge(&self.own_keys(), &parsed.keys);
                    if gain.is_empty() && gain.left_out.is_empty() && gain.searches_out.is_empty() { self.show_toast(&t("This backup has nothing that is not already here."), false); return; }
                    let text = backmerge::question(&when, &gain);
                    self.set_ui.restore = Some(parsed);
                    self.set_ui.confirm = Some((t("Merge a backup"), text, "merge".into()));
                    return;
                }
                let text = vec![tv("Backup from {when}: {describeBackup}.", &[("when", &when), ("describeBackup", &crashlog::describe_backup(&parsed.keys))]),
                    t("It replaces your current settings, repertoire, puzzles and the rest of this list. The app restarts its screens afterwards. Your PGN files are not touched.")];
                self.set_ui.restore = Some(parsed);
                self.set_ui.confirm = Some((t("Restore a backup"), text, "restore".into()));
            }
            Err(m) => self.show_toast(&m, true),
        }
    }

    pub(super) fn do_merge(&mut self) {
        let Some(p) = self.set_ui.restore.take() else { return };
        // counted again, because the data may have changed since the question
        let (changes, gain) = backmerge::merge(&self.own_keys(), &p.keys);
        for (k, v) in &changes {
            if k == backmerge::SETTINGS_KEY { self.s.searches = crate::settings::Settings::parse(v).0.searches; self.s.save(); }
            else if !super::DATA_FILES.iter().any(|f| f.0 == k) { self.store.set(k, v); }
        }
        let files = self.write_data_files(&changes);
        self.md.tr.puzzles = None;
        self.md.tr.set_state = None;
        self.rep_reload();
        if let Err(e) = files { self.show_toast(&crate::settings::save_failed(&e), true); return; }
        self.show_toast(&tv("Merged: {gain}", &[("gain", &gain.text())]), false);
    }

    pub(super) fn do_restore(&mut self, ctx: &egui::Context) {
        let Some(p) = self.set_ui.restore.take() else { return };
        if let Some(why) = self.busy_reason() { self.show_toast(&why, true); return; }
        if self.db_list_at_risk() { self.db_ask_list("stay"); return; }   // the restore closes the open list
        self.end_exercise();
        let settings_json = p.keys.get("rs.settings.v1").cloned();
        let rest: BTreeMap<String, String> = p.keys.into_iter().filter(|(k, _)| k != "rs.settings.v1").collect();
        // the files first: when they cannot be written, nothing else has changed
        if let Err(e) = self.write_data_files(&rest) { self.show_toast(&crate::settings::save_failed(&e), true); return; }
        let rest = rest.into_iter().filter(|(k, _)| !super::DATA_FILES.iter().any(|f| f.0 == k)).collect();
        self.store.replace_own(&rest);
        self.md.tr.puzzles = None;
        self.rep_reload();
        self.md.tr.set_state = None;
        if let Some(s) = settings_json.and_then(|sj| crate::settings::Settings::from_backup(&sj)) { self.s = s; self.s.save(); }
        // the fields of this screen still hold the old numbers and names
        self.set_ui.bufs.clear();
        // all screens start again with the restored data
        self.pal = Palette::for_theme(&self.s.theme);
        self.apply_style(ctx);
        self.db_leave();
        self.db = Default::default();
        self.reload_tabs();
        self.restart_engine(ctx);
        self.show_toast(&t("The backup was restored. The language changes when rsBase is restarted."), false);
    }

    // ------------------------------------------------------------------ DGT

    fn dgt_paths(&self) -> Vec<String> {
        let mut v = vec![];
        if let Some(p) = engine::default_engine_path() { v.push(p); }
        if !self.s.engine_path.is_empty() && !v.contains(&self.s.engine_path) { v.push(self.s.engine_path.clone()); }
        v
    }

    /// Every frame: handles the events of the DGT board and sends it the position that it should show.
    pub(super) fn dgt_tick(&mut self, ctx: &egui::Context) {
        if !self.set_ui.dgt_started {
            self.set_ui.dgt_started = true;
            if self.s.dgt_connect { let p = self.dgt_paths(); let c = ctx.clone(); self.set_ui.dgt.connect(&p, &self.s.dgt_port.clone(), move || c.request_repaint()); }
        }
        if !self.set_ui.dgt.active() { return; }
        let events = self.set_ui.dgt.poll();
        self.dgt_events(events);
        let moves: Vec<String> = self.game.path(self.game.current).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        let fen = self.game.start_fen.clone();
        self.set_ui.dgt.position(&fen, &moves);
        ctx.request_repaint_after(std::time::Duration::from_millis(200));
    }

    fn dgt_events(&mut self, events: Vec<DgtEvent>) {
        let mut events = events.into_iter().peekable();
        while let Some(ev) = events.next() {
            match ev {
                DgtEvent::Move(uci) => {
                    let had = self.game.nodes.len();
                    if let Some(m) = self.game.pos().move_from_uci(&uci) { self.play_move(m, false); }
                    self.set_ui.dgt_new = Some(self.game.current).filter(|_| self.game.nodes.len() > had);
                    self.set_ui.dgt.resync();
                }
                DgtEvent::Takeback => {
                    let n = self.game.current;
                    // The rook came first in castling, or a piece was put right: the first move was none, so it goes.
                    let wrong = matches!(events.peek(), Some(DgtEvent::Move(_))) && self.set_ui.dgt_new == Some(n) && self.in_analysis() && self.can_edit() && self.game.node(n).children.is_empty();
                    if self.game.node(n).parent.is_none() { self.set_ui.dgt.resync(); }
                    else if wrong { self.game.delete_from(n); self.changed(true); }
                    else { self.step(false); }
                }
                DgtEvent::NewGame => { self.set_ui.dgt_new = None; self.open_new_game(crate::chess::position::START_FEN); }
                DgtEvent::Connected(port) => self.show_toast(&tv("DGT board connected on {port}", &[("port", &port)]), false),
                DgtEvent::Failed(e) => self.show_toast(&tv("Not connected: {error}", &[("error", &e)]), true),
                DgtEvent::Closed(why) => if !why.is_empty() { self.show_toast(&t("The DGT board was unplugged or no longer answers"), true) },
                DgtEvent::Ports(_) => {}
            }
        }
    }

    /// The state of the DGT board for the top bar, None when no board is connected
    pub(super) fn dgt_chip(&self) -> Option<(bool, String)> {
        match self.set_ui.dgt.status {
            Status::Off => None,
            Status::InSync => Some((false, t("The DGT board matches the game"))),
            Status::Differs => Some((true, t("The DGT board differs from the game: set up the pieces as on the screen"))),
            Status::Connecting => Some((false, t("Connecting to the DGT board…"))),
        }
    }

    /// for test screenshots: -setsecN goes to section N, -f1 opens the list of shortcuts, -errlog the error log
    pub(super) fn settings_shot_step(&mut self, name: &str) {
        if let Some(i) = name.find("-setsec") { if let Some(n) = name[i + 7..].chars().next().and_then(|c| c.to_digit(10)) { self.set_ui.jump = Some(n as usize); } }
        if name.contains("-f1") { self.set_ui.f1 = true; }
        if name.contains("-errlog") { self.set_ui.errlog = true; }
        if name.contains("-recording") { self.set_ui.recording = Some("deep".into()); }
    }

    /// Opens the settings at a section: 0 = Engine, 3 = Appearance with the language
    pub(super) fn settings_at(&mut self, section: usize) {
        self.view = super::View::Settings;
        self.set_ui.jump = Some(section);
    }

    // ------------------------------------------------------------------ the view

    pub(super) fn settings_view(&mut self, ui: &mut egui::Ui, body: Rect) {
        let ctx = ui.ctx().clone();
        self.probe_tick();
        let pal = self.pal;
        let p = ui.painter().clone().with_clip_rect(body);
        let wide_nav = body.width() >= 960.0;
        let stack = body.width() < 760.0;
        let pad_x = if wide_nav { 28.0 } else { 20.0 };
        let inner_w = (body.width() - 2.0 * pad_x).min(1040.0 - 2.0 * pad_x);
        let left = body.left() + ((body.width() - inner_w) / 2.0).max(pad_x);
        let modal_open = self.set_ui.opts.is_some() || self.set_ui.confirm.is_some() || self.set_ui.moving.is_some() || self.set_ui.errlog;
        // the mouse wheel scrolls the view and closes an open drop-down
        let max_scroll = (self.set_ui.content_h - body.height()).max(0.0);
        if !modal_open && self.set_ui.open.is_none() && ui.rect_contains_pointer(body) {
            let d = ctx.input(|i| i.smooth_scroll_delta.y);
            if d != 0.0 { self.set_ui.scroll -= d; }
        }
        if let Some(&y) = self.set_ui.jump.and_then(|i| self.set_ui.tops.get(i)) { self.set_ui.jump = None; self.set_ui.scroll = y - 20.0; }
        self.set_ui.scroll = self.set_ui.scroll.clamp(0.0, max_scroll);
        let scroll = self.set_ui.scroll;
        let names = sections();
        let list = self.engine_list();
        let jobs = self.engine_jobs();
        let cores = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(4);
        let puzzles = self.puzzle_count();
        let user_keys = self.user_keys();
        let log_lines: Vec<String> = { let l = &self.engine.log; l[l.len().saturating_sub(60)..].to_vec() };
        let dgt_status = self.set_ui.dgt.status;
        let dgt_text = {
            let d = &self.set_ui.dgt;
            match d.status {
                Status::Off => if d.error.is_empty() { t("Not connected.") } else { tv("Not connected: {error}", &[("error", &d.error)]) },
                Status::Connecting => t("Connecting…"),
                s => tv("Connected on {port}{x}. {x2}", &[("port", &d.port), ("x", &if d.version.is_empty() { String::new() } else { tv(", board version {version}", &[("version", &d.version)]) }), ("x2", &if s == Status::InSync { t("The board matches the game.") } else { t("The board differs from the game.") })]),
            }
        };
        let dgt_ports = self.set_ui.dgt.ports.clone();
        let (checking, answer, found) = (self.upd.checking(), self.upd.answer.clone(), self.upd.state());
        let tables = self.set_ui.tables.as_ref().map(|f| f.stage());
        let tables_error = self.set_ui.tables_error.clone();
        let vals: HashMap<&'static str, String> = ["evalMode", "liveDepth", "lang", "theme", "pieceStyle", "boardTheme", "textScale", "notationStyle", "notationZoom", "hintColors", "arrowCount", "soundSet", "soundVolume"].iter().map(|k| (*k, self.set_value(k))).collect();
        let mut flags: HashMap<&'static str, bool> = HashMap::new();
        for k in ["playBook", "premove", "commentary", "commentaryInNotation", "saveAnalysed", "dbBackups", "autoUpdate", "autoInstall", "onlineTablebase", "autoFlip", "showClocks", "boardNames", "coords", "lastMove", "legalMoves", "checkGlow", "animate", "assisted", "blunderCheck", "moveBadges", "arrows", "newMoveDialog", "sound", "dgtConnect"] { flags.insert(k, *self.set_flag(k)); }
        let paths: HashMap<&'static str, String> = [("enginePath", self.s.engine_path.clone()), ("evalFile", self.s.eval_file.clone()), ("syzygyPath", self.syzygy_dir()), ("bookFile", self.s.book_file.clone())].into_iter().collect();
        for (k, v) in [("threads", self.s.threads.to_string()), ("hash", self.s.hash.to_string()), ("analysisMs", self.s.analysis_ms.to_string()), ("myNames", self.s.my_names.clone())] { self.set_ui.bufs.entry(k.into()).or_insert(v); }
        for e in &list { self.set_ui.bufs.entry(format!("name:{}", e.id)).or_insert_with(|| e.name.clone()); }
        let data_folder = crate::settings::data_dir().to_string_lossy().to_string();
        let recording = self.set_ui.recording.clone();
        let open_key = self.set_ui.open.map(|o| o.0);
        let active_nav = self.set_ui.active;
        let mut bufs = std::mem::take(&mut self.set_ui.bufs);
        let mut acts: Vec<Act> = vec![];
        let mut tops: Vec<f32> = vec![];
        let mut svg = std::mem::take(&mut self.svg);
        let content_h;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().max_rect(body));
            cui.set_clip_rect(body);
            if modal_open || self.set_ui.open.is_some() { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut c = Ctx { kit: &mut kit, p: p.clone(), pal, enter: false, wants_kb: false };
            let top0 = body.top() + 26.0 - scroll;
            // ---- the list of sections
            let (cx, cw, mut y);
            if wide_nav {
                cx = left + 196.0 + 28.0;
                cw = inner_w - 196.0 - 28.0;
                y = top0;
            } else {
                cx = left;
                cw = inner_w;
                y = body.top() + 20.0 - scroll;
            }
            let nav_top = if wide_nav { (top0).max(body.top() + 24.0) } else { y };
            let nav_x = left;
            gfx::text_in_line(&p, nav_x + if wide_nav { 10.0 } else { 0.0 }, nav_top, 26.4, &t("Settings"), gfx::font(22.0, 600), pal.text);
            let mut ny = nav_top + 26.4 + if wide_nav { 14.0 } else { 10.0 };
            let mut nx = nav_x;
            for (i, n) in names.iter().enumerate() {
                let on = i == active_nav;
                let f = gfx::font(13.0, if on { 600 } else { 500 });
                let tw = gfx::text_width(&p, n, f.clone());
                let r = if wide_nav { Rect::from_min_size(Pos2::new(nav_x, ny), Vec2::new(196.0, 32.0)) } else {
                    let w = tw + 22.0;
                    if nx > nav_x && nx + w > nav_x + inner_w { nx = nav_x; ny += 32.0 + 6.0; }
                    Rect::from_min_size(Pos2::new(nx, ny), Vec2::new(w, 30.0))
                };
                let resp = c.kit.hit(r, ("set-nav", i), true);
                if wide_nav { if on { gfx::fill_rect(&p, Rect::from_min_size(r.min, Vec2::new(2.0, r.height())), 0.0, pal.text); } }
                else { gfx::box_rect(&p, r, 6.0, Color32::TRANSPARENT, if on { pal.text } else { pal.line_soft }); }
                gfx::text_in_line(&p, r.left() + 11.0, r.top(), r.height(), n, f, if on || resp.hovered() { pal.text } else { pal.muted });
                if resp.clicked() { acts.push(Act::Nav(i)); }
                if wide_nav { ny += 34.0; } else { nx += r.width() + 6.0; }
            }
            if !wide_nav { y = ny + 30.0 + 16.0; }
            // ---- helpers for the rows
            let ctl_x = if stack { cx } else { cx + 224.0 };
            let ctl_w = if stack { cw } else { cw - 224.0 };
            let label_row = |c: &mut Ctx, y: f32, text: &str| -> f32 {
                // returns the y of the control
                if stack { gfx::text_in_line(&c.p, cx, y, 18.0, text, gfx::font(13.0, 500), pal.text); y + 22.0 }
                else {
                    let g = gfx::galley_lines(&c.p, text, gfx::font(13.0, 500), pal.text, 204.0, 13.0 * 1.3);
                    let h = g.rows.len() as f32 * 13.0 * 1.3;
                    gfx::paint_lines(&c.p, cx, y + ((32.0 - h) / 2.0).max(0.0), 13.0 * 1.3, 13.0, g, pal.text);
                    y
                }
            };
            let section = |c: &mut Ctx, y: &mut f32, tops: &mut Vec<f32>, title: &str| {
                tops.push(*y + scroll - body.top());
                *y += 18.0;
                gfx::text_in_line(&c.p, cx, *y, 21.6, title, gfx::font(16.0, 600), pal.text);
                *y += 21.6 + 2.0;
            };
            let hint_block = |c: &mut Ctx, x: f32, y: f32, w: f32, text: &str| -> f32 { c.hint(x, y, w, text) };
            macro_rules! gap { () => { y += 14.0; } }
            macro_rules! check { ($key:expr, $text:expr) => {{
                gap!();
                let mut on = flags[$key];
                let h = c.check(ctl_x, y, ctl_w, $key, &mut on, &$text);
                if on != flags[$key] { acts.push(Act::Toggle($key, on)); }
                y += h;
            }} }
            macro_rules! select { ($key:expr, $label:expr) => {{
                gap!();
                let cy = label_row(&mut c, y, &$label);
                let opts = options($key, &list);
                let cur = vals.get($key).cloned().unwrap_or_default();
                let shown = opts.iter().find(|o| o.0 == cur).map(|o| o.1.clone()).unwrap_or(cur.clone());
                let w = ctl_w; // a drop-down takes the whole width
                let r = Rect::from_min_size(Pos2::new(ctl_x, cy), Vec2::new(w, 32.0));
                if c.select(r, $key, &shown, open_key == Some($key)) { acts.push(Act::Open($key, r)); }
                y = cy + 32.0;
            }} }
            macro_rules! number { ($key:expr, $label:expr, $hint:expr) => {{
                gap!();
                let cy = label_row(&mut c, y, &$label);
                let r = Rect::from_min_size(Pos2::new(ctl_x, cy), Vec2::new(130.0f32.min(ctl_w), 32.0));
                let v = bufs.entry($key.to_string()).or_default();
                if text_input(&mut c, r, $key, v, "", 6, false) { acts.push(Act::Set($key, v.clone())); }
                v.retain(|ch| ch.is_ascii_digit());
                y = cy + 32.0;
                let h: String = $hint;
                if !h.is_empty() { y += 4.0; y += hint_block(&mut c, ctl_x, y, ctl_w, &h); }
            }} }
            macro_rules! path_field { ($key:expr, $label:expr, $hint:expr) => {{
                gap!();
                let cy = label_row(&mut c, y, &$label);
                let cur = paths[$key].clone();
                let bw1 = btn_w(&c.p, &t("Choose"));
                let bw2 = btn_w(&c.p, &t("Clear"));
                let iw = (ctl_w - bw1 - bw2 - 16.0).max(80.0);
                let r = Rect::from_min_size(Pos2::new(ctl_x, cy), Vec2::new(iw, 32.0));
                gfx::box_rect(&c.p, r, 6.0, pal.well, pal.line_soft);
                let s = if cur.is_empty() { t("Not set") } else { gfx::ellipsize(&c.p, &cur, &gfx::mono(12.5), iw - 22.0) };
                gfx::text_in_line(&c.p, r.left() + 11.0, cy, 32.0, &s, if cur.is_empty() { gfx::font(14.0, 400) } else { gfx::mono(12.5) }, if cur.is_empty() { pal.faint } else { pal.text });
                if !cur.is_empty() { c.kit.hit(r, ("path-tip", $key), false).on_hover_text(&cur); }
                if btn(&mut c, ctl_x + iw + 8.0, cy, &format!("choose-{}", $key), &t("Choose"), true, false) { acts.push(Act::Pick($key)); }
                if btn(&mut c, ctl_x + iw + 16.0 + bw1, cy, &format!("clear-{}", $key), &t("Clear"), !cur.is_empty(), true) { acts.push(Act::Clear($key)); }
                y = cy + 32.0;
                let h: String = $hint;
                if !h.is_empty() { y += 4.0; y += hint_block(&mut c, ctl_x, y, ctl_w, &h); }
            }} }

            section(&mut c, &mut y, &mut tops, &names[0]);
            path_field!("enginePath", t("rsengine file"), crate::i18n::file_names(t("rsengine.exe. Found next to the app by itself; other engines go in the Engines section below.")));
            number!("threads", t("Threads"), tn("This computer has {n} logical core.", "This computer has {n} logical cores.", cores as i64, &[]));
            number!("hash", t("Hash (MB)"), t("Transposition table memory."));
            select!("evalMode", t("Evaluation"));
            select!("liveDepth", t("Depth limit of the live analysis"));
            path_field!("evalFile", t("NNUE network (EvalFile)"), t("If empty, the engine uses rsengine.rsnnue from its own folder (or its built-in network)."));
            path_field!("syzygyPath", t("Syzygy tablebase folder"), String::new());
            if let Some(crate::tbfetch::Stage::Download(n, all)) = tables {
                y += 8.0;
                y += hint_block(&mut c, ctl_x, y, ctl_w, &tv("Downloading the tablebases: file {n} of {total}", &[("n", &n.to_string()), ("total", &all.to_string())]));
                y += 6.0;
                if btn(&mut c, ctl_x, y, "tb-stop", &t("Cancel"), true, true) { acts.push(Act::StopTables); }
                y += 32.0;
            } else if paths["syzygyPath"].is_empty() {
                y += 8.0;
                y += hint_block(&mut c, ctl_x, y, ctl_w, &t("The tables for 3 to 5 pieces make endings exact. They come from Lichess and need 1 GB."));
                y += 6.0;
                if btn(&mut c, ctl_x, y, "tb-get", &t("Download the tablebases"), true, false) { acts.push(Act::GetTables); }
                y += 32.0;
                if let Some(e) = &tables_error { y += 4.0; y += hint_block(&mut c, ctl_x, y, ctl_w, e); }
            }
            path_field!("bookFile", t("Polyglot opening book"), crate::i18n::file_names(t("If empty, the book that ships with rsBase is used (engine\\books\\rsbase_book.bin, built from recent master games).")));
            check!("playBook", t("Use the opening book in games against the engine (never in analysis)"));
            check!("premove", t("Pre-move: enter your next move while the engine is thinking"));
            number!("analysisMs", t("Time per move in game analysis (ms)"), String::new());
            check!("commentary", t("Show the commentary box: rsengine explains every move and position"));
            check!("commentaryInNotation", t("Also write the commentary into the game notation during game analysis"));
            check!("saveAnalysed", t("Save every analysed game to \"My analysed games\" (Database)"));
            check!("dbBackups", t("Before the first change to a database, keep a copy of its file (folder \"rsBase backups\" beside it; the last 5, or 2 for large files)"));
            check!("onlineTablebase", t("Look up endgames with up to 7 pieces in the Lichess tablebase (sends the position to lichess.org)"));
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[1]);
            gap!();
            y += hint_block(&mut c, cx, y, cw, &t("Add other UCI engines, such as Stockfish, give each its own options, and pick the engine for each job. rsengine stays the main engine of the analysis screen, because the commentary, Deep Analysis and the blunder check need it."));
            gap!();
            y += 4.0;
            let used_by = |id: &str| -> Vec<String> { el::JOBS.iter().filter(|(j, _)| jobs.get(*j).map(String::as_str) == Some(id)).map(|(_, l)| { let s = t(l); match s.find(" (") { Some(i) => s[..i].to_string(), None => s } }).collect() };
            {
                // the row of the engine that ships with rsBase
                let ry = y;
                gfx::text_in_line(&p, cx, ry + 9.0, 19.0, &t("rsengine (built in)"), gfx::font(13.5, 600), pal.text);
                let u = used_by(el::BUILTIN);
                let mut h = t("Its settings are in the Engine section above.");
                if !u.is_empty() { h += &tv(" Used for: {builtinUses}.", &[("builtinUses", &u.join(", "))]); }
                let hh = hint_block(&mut c, cx, ry + 9.0 + 19.0 + 3.0, cw, &h);
                y = ry + 9.0 + 19.0 + 3.0 + hh + 9.0;
                gfx::hline(&p, cx, cx + cw, y - 0.5, pal.line_soft);
            }
            for e in &list {
                let ry = y + 9.0;
                let bw1 = btn_w(&p, &t("Options…"));
                let bw2 = btn_w(&p, &t("Remove"));
                let main_w = cw - bw1 - bw2 - 8.0 - 12.0;
                let nr = Rect::from_min_size(Pos2::new(cx, ry), Vec2::new(main_w.min(280.0), 32.0));
                let key = format!("name:{}", e.id);
                let v = bufs.entry(key.clone()).or_insert_with(|| e.name.clone());
                if text_input(&mut c, nr, &key, v, "", 60, false) { acts.push(Act::RenameEngine(e.id.clone(), v.clone())); }
                let mut my = ry + 32.0 + 3.0;
                let ps = gfx::ellipsize(&p, &e.path, &gfx::mono(12.0), main_w);
                gfx::text_in_line(&p, cx, my, 18.0, &ps, gfx::mono(12.0), pal.muted);
                my += 18.0;
                let u = used_by(&e.id);
                if !u.is_empty() { my += 3.0; my += hint_block(&mut c, cx, my, main_w, &tv("Used for: {uses}.", &[("uses", &u.join(", "))])); }
                let by = ry + ((my - ry) - 32.0) / 2.0;
                if btn(&mut c, cx + cw - bw2 - 8.0 - bw1, by, &format!("eopt-{}", e.id), &t("Options…"), self.set_ui.probe.is_none(), false) { acts.push(Act::EngineOptions(e.id.clone())); }
                if btn(&mut c, cx + cw - bw2, by, &format!("erem-{}", e.id), &t("Remove"), true, true) { acts.push(Act::RemoveEngine(e.id.clone())); }
                y = my + 9.0;
                gfx::hline(&p, cx, cx + cw, y - 0.5, pal.line_soft);
            }
            y += 10.0;
            gap!();
            let adding = self.set_ui.probe.as_ref().is_some_and(|p| p.id.is_none());
            if btn(&mut c, cx, y, "eng-add", &if adding { t("Starting the engine…") } else { t("Add engine…") }, list.len() < el::MAX_ENGINES && self.set_ui.probe.is_none(), false) { acts.push(Act::AddEngine); }
            if list.is_empty() { let bw = btn_w(&p, &t("Add engine…")); c.hint(cx + bw + 8.0, y + 7.0, cw - bw - 8.0, &t("No other engines yet.")); }
            y += 32.0;
            gap!();
            gfx::text_in_line(&p, cx, y, 18.0, &t("Engine for each job"), gfx::font(13.0, 600), pal.text);
            y += 18.0 + 8.0 - 14.0;
            for (job, label) in el::JOBS {
                let key: &'static str = match job { "second" => "job:second", "analysis" => "job:analysis", "batch" => "job:batch", "play" => "job:play", "matchA" => "job:matchA", _ => "job:matchB" };
                gap!();
                let cy = label_row(&mut c, y, &t(label));
                let opts = options(key, &list);
                let cur = jobs.get(job).cloned().unwrap_or_default();
                let shown = opts.iter().find(|o| o.0 == cur).map(|o| o.1.clone()).unwrap_or_default();
                let w = ctl_w; // a drop-down takes the whole width
                let r = Rect::from_min_size(Pos2::new(ctl_x, cy), Vec2::new(w, 32.0));
                if c.select(r, key, &shown, open_key == Some(key)) { acts.push(Act::Open(key, r)); }
                y = cy + 32.0;
            }
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[2]);
            gap!();
            {
                let cy = label_row(&mut c, y, &t("Your player names"));
                let r = Rect::from_min_size(Pos2::new(ctl_x, cy), Vec2::new(ctl_w, 32.0));
                let v = bufs.entry("myNames".into()).or_default();
                if text_input(&mut c, r, "myNames", v, &t("e.g. DrNykterstein, Magnus Carlsen"), 200, false) { acts.push(Act::Set("myNames", v.clone())); }
                y = cy + 32.0 + 4.0;
                y += hint_block(&mut c, ctl_x, y, ctl_w, &t("Comma-separated, as they appear in your games. Mistakes on your side become training puzzles."));
            }
            check!("autoFlip", t("Show a loaded game from your side of the board (needs your player names)"));
            gap!();
            {
                let txt = tn("{n} puzzle saved.", "{n} puzzles saved.", puzzles as i64, &[]);
                let tw = gfx::text_width(&p, &txt, gfx::font(12.0, 400));
                gfx::text_in_line(&p, ctl_x, y, 32.0, &txt, gfx::font(12.0, 400), pal.faint);
                if btn(&mut c, ctl_x + tw + 8.0, y, "del-puzzles", &t("Delete all puzzles"), puzzles > 0, true) { acts.push(Act::DeletePuzzles); }
                y += 32.0;
            }
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[3]);
            select!("lang", t("Language"));
            select!("theme", t("Theme"));
            select!("pieceStyle", t("Pieces"));
            select!("boardTheme", t("Board colors"));
            select!("textScale", t("Text size"));
            select!("notationStyle", t("Notation"));
            select!("notationZoom", t("Notation text (also Ctrl+mouse wheel over the moves)"));
            check!("showClocks", t("Clock times in the notation (from [%clk] in the game, as Lichess and Chess.com write them)"));
            check!("boardNames", t("Player names above and below the board in analysis (off: a bigger board, the names are in the side panel)"));
            check!("coords", t("Show coordinates"));
            check!("lastMove", t("Highlight the last move"));
            check!("legalMoves", t("Show the squares a piece can go to when you pick it up (off: the colours of the assisted analysis are hidden too)"));
            check!("checkGlow", t("Mark a king in check with a red glow"));
            check!("animate", t("Animate moves"));
            check!("assisted", t("Assisted analysis: when you pick up a piece, colour its target squares by the engine (green good, yellow so-so, red bad)"));
            select!("hintColors", t("Colours of the assisted analysis"));
            check!("blunderCheck", t("Blunder check: when the engine panel is off, rsengine looks at each move you enter for half a second and warns when it is a blunder"));
            check!("moveBadges", t("Show move symbols on the board (!!, !, ★, ?!, ?, ??) from annotations and analysis"));
            check!("arrows", t("Show the engine’s best moves as arrows"));
            select!("arrowCount", t("Arrows"));
            check!("newMoveDialog", t("Ask what to do when a new move is entered where the game already continues (otherwise it becomes a variation)"));
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[4]);
            check!("sound", t("Board sounds (also the speaker button in the top bar)"));
            select!("soundSet", t("Sound set"));
            select!("soundVolume", t("Volume"));
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[5]);
            gap!();
            y += hint_block(&mut c, cx, y, cw, &(t("A DGT electronic board on USB. Moves made on the board are entered in the game. ")
                + &t("On the analysis screen, putting the last move back steps back one move and setting up the starting position starts a new game. ")
                + &t("In a game against the engine the board enters your moves; make the engine’s moves on the board yourself.")));
            gap!();
            {
                let cy = label_row(&mut c, y, &t("Port"));
                let on = dgt_status != Status::Off;
                let mut popts = vec![(String::new(), t("Find the board automatically"))];
                for pt in &dgt_ports { popts.push((pt.name.clone(), format!("{}{}", pt.name, if pt.usb { " (USB)" } else { "" }))); }
                let cur = self.s.dgt_port.clone();
                if !cur.is_empty() && !popts.iter().any(|o| o.0 == cur) { popts.push((cur.clone(), cur.clone())); }
                let shown = popts.iter().find(|o| o.0 == cur).map(|o| o.1.clone()).unwrap_or_default();
                let w = c.select_w(&popts).max(220.0).min(ctl_w);
                let r = Rect::from_min_size(Pos2::new(ctl_x, cy), Vec2::new(w, 32.0));
                if on { gfx::box_rect(&p, r, 6.0, pal.well, pal.line_soft); gfx::text_in_line(&p, r.left() + 11.0, cy, 32.0, &shown, gfx::font(14.0, 400), pal.faint); }
                else if c.select(r, "dgtPort", &shown, open_key == Some("dgtPort")) { acts.push(Act::Open("dgtPort", r)); }
                let mut bx = r.right() + 8.0;
                let l1 = t("Look for ports");
                let (l2, en2) = match dgt_status { Status::Connecting => (t("Connecting…"), false), Status::Off => (t("Connect"), true), _ => (t("Disconnect"), true) };
                if bx + btn_w(&p, &l1) + 8.0 + btn_w(&p, &l2) > ctl_x + ctl_w { bx = ctl_x; y = cy + 32.0 + 8.0; } else { y = cy; }
                let by = if bx == ctl_x { y } else { cy };
                if btn(&mut c, bx, by, "dgt-ports", &l1, !self.set_ui.dgt.active() || on, true) { acts.push(Act::DgtPorts); }
                bx += btn_w(&p, &l1) + 8.0;
                if btn(&mut c, bx, by, "dgt-connect", &l2, en2, false) { acts.push(Act::DgtConnect); }
                y = by + 32.0 + 4.0;
                y += hint_block(&mut c, ctl_x, y, ctl_w, &dgt_text);
            }
            check!("dgtConnect", t("Connect to the board when rsBase starts"));
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[6]);
            gap!();
            y += hint_block(&mut c, cx, y, cw, &t("Settings, repertoire, training puzzles and their schedule, endgame and puzzle set progress, your shortcuts, the engine list, open game tabs and the database list are kept inside the app. Save them to a file before you reinstall or move to another computer."));
            gap!();
            if btn(&mut c, ctl_x, y, "backup-save", &t("Save a backup…"), true, false) { acts.push(Act::SaveBackup); }
            let bw = btn_w(&p, &t("Save a backup…"));
            if btn(&mut c, ctl_x + bw + 8.0, y, "backup-restore", &t("Restore a backup…"), true, true) { acts.push(Act::RestoreBackup); }
            y += 32.0;
            gap!();
            y += hint_block(&mut c, cx, y, cw, &t("Two computers: save a backup on one and merge it on the other, and the other way round. Repertoires, review dates, puzzles and training results of both are then on both."));
            gap!();
            if btn(&mut c, ctl_x, y, "backup-merge", &t("Merge a backup…"), true, true) { acts.push(Act::MergeBackup); }
            y += 32.0;
            gap!();
            y += hint_block(&mut c, cx, y, cw, &tv("rsBase {version}. New versions are published on GitHub Releases: {url}", &[("version", APP_VERSION), ("url", RELEASES_URL)]));
            gap!();
            y += hint_block(&mut c, cx, y, cw, &tv("Copyright (C) 2026 Revengesuzuki, {url}. rsBase is free software under the GNU General Public License, version 3 or later, and comes without any warranty. You may pass it on under these terms; the files LICENSE and NOTICE contain them.", &[("url", PROJECT_URL)]));
            gap!();
            if btn(&mut c, ctl_x, y, "copy-rel", &t("Copy the Releases link"), true, true) { acts.push(Act::CopyLink); }
            let bw = btn_w(&p, &t("Copy the Releases link"));
            if btn(&mut c, ctl_x + bw + 8.0, y, "errlog", &t("Error log…"), true, true) { acts.push(Act::ErrorLog); }
            y += 32.0;
            gap!();
            check!("autoUpdate", t("Look for a new version once a day"));
            if flags["autoUpdate"] { check!("autoInstall", t("Download it in the background and install it when rsBase closes")); }
            if let Some(state) = &found {
                if btn(&mut c, ctl_x, y, "show-update", &t("Show the update…"), true, false) { acts.push(Act::ShowUpdate); }
                y += 32.0 + 6.0;
                y += hint_block(&mut c, ctl_x, y, ctl_w, state);
            } else {
                if btn(&mut c, ctl_x, y, "check-update", &if checking { t("Checking…") } else { t("Check for updates") }, !checking, true) { acts.push(Act::CheckUpdate); }
                y += 32.0 + 6.0;
                y += hint_block(&mut c, ctl_x, y, ctl_w, &match &answer {
                    Some(Ok(())) => t("This is the newest version."),
                    Some(Err(e)) => tv("Could not check for updates: {e}", &[("e", &crate::i18n::t_err(e))]),
                    None if flags["autoUpdate"] && flags["autoInstall"] => t("rsBase asks GitHub for the newest release and sends nothing about you."),
                    None => t("rsBase asks GitHub for the newest release and sends nothing about you. It downloads and installs only after you agree."),
                });
            }
            gap!();
            y += hint_block(&mut c, cx, y, cw, &t("Not in the backup: your PGN databases (they are your own files) and \"My analysed games\", \"Games against the engine\" and the puzzle set file, which are in the app’s data folder:"));
            gap!();
            let fs = gfx::ellipsize(&p, &data_folder, &gfx::mono(12.0), cw);
            gfx::text_in_line(&p, cx, y, HINT, &fs, gfx::mono(12.0), pal.faint);
            y += HINT;
            if !datafolder::beside_program(std::path::Path::new(&data_folder)) {
                gap!();
                if btn(&mut c, ctl_x, y, "data-move", &t("Move the data…"), true, true) { acts.push(Act::MoveData); }
                let bw = btn_w(&p, &t("Move the data…"));
                if crate::settings::standard_dir() != crate::settings::data_dir() && btn(&mut c, ctl_x + bw + 8.0, y, "data-standard", &t("Back to the standard folder…"), true, true) { acts.push(Act::StandardFolder); }
                y += 32.0;
            }
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[7]);
            gap!();
            y += hint_block(&mut c, cx, y, cw, &t("Put any of these on a key of your own. Your keys come before the built-in ones below: a key the app already uses then does your action. Letters and digits follow their place on the keyboard."));
            gap!();
            {
                let cols = ((cw + 24.0) / (310.0 + 24.0)).floor().max(1.0) as usize;
                let colw = (cw - 24.0 * (cols as f32 - 1.0)) / cols as f32;
                let acts_list = &super::shortcuts::ACTIONS;
                let rows = acts_list.len().div_ceil(cols);
                for (i, (id, label, _)) in acts_list.iter().enumerate() {
                    let (col, row) = (i % cols, i / cols);
                    let rx = cx + col as f32 * (colw + 24.0);
                    let ry = y + row as f32 * 37.0;
                    let combo = user_keys.iter().find(|k| k.1 == *id).map(|k| k.0.clone()).unwrap_or_default();
                    let rec = recording.as_deref() == Some(*id);
                    let bl = if rec { t("Press a key…") } else if combo.is_empty() { t("Set key") } else { crate::i18n::keys(combo.clone()) };
                    let bw = (gfx::text_width(&p, &bl, gfx::font(12.5, 500)) + 22.0).max(96.0).ceil();
                    let rw = if combo.is_empty() { 0.0 } else { gfx::text_width(&p, &t("Remove"), gfx::font(12.5, 500)) + 22.0 + 8.0 };
                    let lw = colw - bw - rw - 8.0;
                    // a long label takes two lines
                    let g = gfx::galley_lines(&p, &t(label), gfx::font(13.0, 400), pal.text, lw, 16.0);
                    if g.rows.len() > 1 { gfx::paint_lines(&p, rx, ry + 2.0, 16.0, 13.0, g, pal.text); }
                    else { gfx::text_in_line(&p, rx, ry, 36.0, &t(label), gfx::font(13.0, 400), pal.text); }
                    let br = Rect::from_min_size(Pos2::new(rx + lw + 8.0, ry + 4.0), Vec2::new(bw, 28.0));
                    let resp = c.kit.hit(br, ("keybtn", *id), true);
                    if rec { gfx::box_rect(&p, br, 6.0, pal.panel2, pal.accent); }
                    else if !combo.is_empty() { gfx::box_rect(&p, br, 6.0, if resp.hovered() { pal.panel3 } else { pal.panel2 }, if resp.hovered() { pal.faint } else { pal.line }); }
                    else if resp.hovered() { gfx::fill_rect(&p, br, 6.0, pal.panel2); }
                    gfx::text_center(&p, br.center(), &bl, gfx::font(12.5, 500), if rec { pal.accent } else if combo.is_empty() && !resp.hovered() { pal.muted } else { pal.text });
                    let resp = if combo.is_empty() { resp.on_hover_text(t("Choose a key for this action")) } else { resp.on_hover_text(t("Change the key")) };
                    if resp.clicked() { acts.push(Act::Record(id.to_string())); }
                    if !combo.is_empty() && c.ghost(br.right() + 8.0, ry + 4.0, &format!("keyrm-{id}"), &t("Remove")) { acts.push(Act::RemoveKey(id.to_string())); }
                    gfx::hline(&p, rx, rx + colw, ry + 36.5, pal.line_soft);
                }
                y += rows as f32 * 37.0;
            }
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[8]);
            gap!();
            y += hint_block(&mut c, cx, y, cw, &t("The same keys as ChessBase; the only difference is that Space moves forward. F1 opens this list on the analysis screen."));
            gap!();
            y += paint_shortcut_list(&mut c, cx, y, cw.min(760.0), &user_keys);
            y += 20.0 + 20.0;

            section(&mut c, &mut y, &mut tops, &names[9]);
            gap!();
            {
                let lh = 12.0 * 1.55;
                let text: Vec<String> = if log_lines.is_empty() { vec![t("No engine output yet.")] } else { log_lines.clone() };
                let mut rows: Vec<(String, f32)> = vec![];
                let mut h = 0.0;
                for l in &text {
                    let g = gfx::galley_lines(&p, l, gfx::mono(12.0), pal.muted, cw - 28.0, lh);
                    let n = g.rows.len().max(1) as f32;
                    rows.push((l.clone(), n * lh));
                    h += n * lh;
                }
                let bh = (h + 24.0 + 2.0).min(240.0);
                let r = Rect::from_min_size(Pos2::new(cx, y), Vec2::new(cw, bh));
                gfx::box_rect(&p, r, 6.0, pal.well, pal.line_soft);
                let inner = r.shrink2(Vec2::new(14.0, 12.0));
                let max_ls = (h - inner.height()).max(0.0);
                if c.kit.ui.rect_contains_pointer(r) { let d = c.kit.ui.ctx().input(|i| i.smooth_scroll_delta.y); if d != 0.0 { self.set_ui.log_scroll -= d; self.set_ui.scroll += d; } }
                self.set_ui.log_scroll = self.set_ui.log_scroll.clamp(0.0, max_ls);
                let lp = p.with_clip_rect(inner.intersect(body));
                let mut ly = inner.top() - self.set_ui.log_scroll;
                for (l, rh) in rows {
                    if ly + rh >= inner.top() && ly <= inner.bottom() {
                        let g = gfx::galley_lines(&lp, &l, gfx::mono(12.0), pal.muted, inner.width(), lh);
                        gfx::paint_lines(&lp, inner.left(), ly, lh, 12.0, g, pal.muted);
                    }
                    ly += rh;
                }
                y += bh;
            }
            y += 20.0;
            content_h = y + 64.0 + scroll - body.top();
            c.kit.ui.allocate_rect(Rect::from_min_max(body.min, Pos2::new(body.right(), body.top() + 1.0)), egui::Sense::hover());
        }
        self.svg = svg;
        self.set_ui.bufs = bufs;
        self.set_ui.content_h = content_h;
        // the current section is the last one whose top has passed the upper part of the view
        let mut active = 0;
        for (i, &tp) in tops.iter().enumerate() { if tp - self.set_ui.scroll <= 96.0 { active = i; } }
        if self.set_ui.scroll >= max_scroll - 8.0 && max_scroll > 0.0 { active = tops.len().saturating_sub(1); }
        self.set_ui.active = active;
        self.set_ui.tops = tops;
        // ---- the open drop-down
        if let Some((key, anchor)) = self.set_ui.open {
            let opts = if key == "dgtPort" {
                let mut v = vec![(String::new(), t("Find the board automatically"))];
                for pt in &self.set_ui.dgt.ports { v.push((pt.name.clone(), format!("{}{}", pt.name, if pt.usb { " (USB)" } else { "" }))); }
                v
            } else { options(key, &list) };
            let cur = self.set_value(key);
            match popup(ui, body, &pal, anchor, &opts, &cur, "set-pop") {
                PopOut::Pick(v) => { self.set_ui.open = None; self.apply_select(&ctx, key, v); }
                PopOut::Close => self.set_ui.open = None,
                PopOut::None => {}
            }
        }
        for a in acts { self.settings_act(&ctx, a); }
    }

    /// Takes the result of the tablebase download, whatever screen is shown.
    pub(super) fn poll_settings_jobs(&mut self, ctx: &egui::Context) {
        use crate::tbfetch::Stage;
        match self.set_ui.tables.as_ref().map(|f| f.stage()) {
            None | Some(Stage::Download(..)) => return,
            Some(Stage::Ready) => { self.restart_engine(ctx); self.show_toast(&t("The tablebases are ready."), false); }
            Some(Stage::Failed(e)) => { let m = tv("Could not download the tablebases: {e}", &[("e", &crate::i18n::t_err(&e))]); self.show_toast(&m, true); self.set_ui.tables_error = Some(m); }
            Some(Stage::Cancelled) => {}
        }
        self.set_ui.tables = None;
    }

    fn settings_act(&mut self, ctx: &egui::Context, a: Act) {
        match a {
            Act::Set(k, v) => self.apply_text(ctx, k, &v),
            Act::Toggle(k, on) => self.apply_toggle(ctx, k, on),
            Act::Pick(k) => self.pick_path(ctx, k),
            Act::Clear(k) => self.set_path(ctx, k, String::new()),
            Act::Open(k, r) => self.set_ui.open = Some((k, r)),
            Act::Nav(i) => { self.set_ui.jump = Some(i); self.set_ui.active = i; }
            Act::DeletePuzzles => self.set_ui.confirm = Some((t("Delete all puzzles"), vec![t("All training puzzles and their progress will be deleted. This cannot be undone.")], "puzzles".into())),
            Act::SaveBackup => self.save_backup(),
            Act::RestoreBackup => self.pick_backup(false),
            Act::MergeBackup => self.pick_backup(true),
            Act::MoveData => if let Some(d) = rfd::FileDialog::new().pick_folder() { self.ask_move(Some(d)); },
            Act::StandardFolder => self.ask_move(None),
            Act::CopyLink => { ctx.copy_text(RELEASES_URL.to_string()); self.show_toast(&tv("{what} copied", &[("what", &t("Link"))]), false); }
            Act::CheckUpdate => self.update_check(ctx, true),
            Act::ShowUpdate => self.update_dialog(),
            Act::GetTables => { let c = ctx.clone(); self.set_ui.tables_error = None; self.set_ui.tables = Some(crate::tbfetch::TbFetch::start(crate::settings::data_dir(), move || c.request_repaint())); }
            Act::StopTables => if let Some(f) = &self.set_ui.tables { f.cancel(); },
            Act::ErrorLog => { self.set_ui.errlog = true; crashlog::mark_seen(&mut self.store); }
            Act::Record(id) => self.set_ui.recording = Some(id),
            Act::RemoveKey(id) => { self.set_ui.recording = None; self.set_key(&id, ""); }
            Act::AddEngine => {
                let d = rfd::FileDialog::new();
                let f = if cfg!(windows) { d.add_filter("Engine", &["exe"]).pick_file() } else { d.pick_file() };
                if let Some(pth) = f {
                    let pth = pth.to_string_lossy().to_string();
                    if self.engine_list().iter().any(|e| e.path == pth) { return; }
                    if let Err(m) = el::add_engine(&self.engine_list(), &pth, "") { self.show_toast(&m, true); return; }
                    self.start_probe(ctx, pth, None);
                }
            }
            Act::EngineOptions(id) => { if let Some(e) = self.engine_list().into_iter().find(|e| e.id == id) { self.start_probe(ctx, e.path.clone(), Some(id)); } }
            Act::RemoveEngine(id) => { if let Some(e) = self.engine_list().into_iter().find(|e| e.id == id) { self.set_ui.confirm = Some((t("Remove engine"), vec![tv("{name} is taken off the list. The engine file stays where it is.", &[("name", &e.name)])], format!("rmeng:{id}"))); } }
            Act::RenameEngine(id, name) => {
                let l: Vec<Entry> = self.engine_list().into_iter().map(|mut e| { if e.id == id { let n = name.trim(); if !n.is_empty() { e.name = n.chars().take(60).collect(); } } e }).collect();
                let j = self.engine_jobs();
                self.save_list(&l, &j);
                self.set_ui.bufs.remove(&format!("name:{id}"));
            }
            Act::DgtConnect => {
                if self.set_ui.dgt.status == Status::Off {
                    let pth = self.dgt_paths();
                    let c = ctx.clone();
                    let port = self.s.dgt_port.clone();
                    self.set_ui.dgt.connect(&pth, &port, move || c.request_repaint());
                } else { self.set_ui.dgt.disconnect(); }
            }
            Act::DgtPorts => { let pth = self.dgt_paths(); let c = ctx.clone(); self.set_ui.dgt.list_ports(&pth, move || c.request_repaint()); }
        }
    }

    /// While "Press a key…" is shown, the next key becomes the shortcut. Esc cancels, Backspace and Del remove the
    /// shortcut.
    pub(super) fn settings_record_key(&mut self, ctx: &egui::Context) -> bool {
        let Some(id) = self.set_ui.recording.clone() else { return false };
        let keys: Vec<(Key, egui::Modifiers)> = ctx.input(|i| i.events.iter().filter_map(|e| if let egui::Event::Key { key, pressed: true, modifiers, .. } = e { Some((*key, *modifiers)) } else { None }).collect());
        for (k, m) in keys {
            if k == Key::Escape { self.set_ui.recording = None; return true; }
            if k == Key::Backspace || k == Key::Delete { self.set_ui.recording = None; self.set_key(&id, ""); return true; }
            let Some(c) = super::shortcuts::combo_of(k, m) else { continue };
            self.set_ui.recording = None;
            let had = self.s.keys.get(&c).cloned();
            self.set_key(&id, &c);
            if let Some(h) = had { if h != id { self.show_toast(&tv("{c} now does “{label}” (it was “{actionLabel}”)", &[("c", &crate::i18n::keys(c)), ("label", &super::shortcuts::action_label(&id)), ("actionLabel", &super::shortcuts::action_label(&h))]), false); } }
            return true;
        }
        // take the key events away, so that nothing else reacts to them
        ctx.input_mut(|i| i.events.retain(|e| !matches!(e, egui::Event::Key { .. } | egui::Event::Text(_))));
        true
    }

    // ------------------------------------------------------------------ dialogs of the view

    pub(super) fn settings_modals(&mut self, ui: &mut egui::Ui, full: Rect) {
        let ctx = ui.ctx().clone();
        if let Some((title, text, action)) = self.set_ui.confirm.clone() {
            let buttons = [t("Cancel"), if action == "restore" { t("Restore") } else if action == "merge" { t("Merge") } else if action == "folder" { t("Move") } else if action == "folder-use" { t("Use it") } else if action == "puzzles" { t("Delete") } else { t("Remove") }];
            let pal = self.pal;
            let tw = 460.0;
            let hh: f32 = text.iter().map(|x| { let g = gfx::galley_lines(&ui.painter().clone(), x, gfx::font(13.5, 400), pal.text, tw - 44.0, LINE); g.rows.len() as f32 * LINE + 12.0 }).sum();
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "set-confirm", &title, tw, hh, &buttons);
            let p = ui.painter().clone().with_layer_id(layer);
            let mut y = body.top();
            for x in &text { let g = gfx::galley_lines(&p, x, gfx::font(13.5, 400), pal.text, body.width(), LINE); let n = g.rows.len() as f32; gfx::paint_lines(&p, body.left(), y, LINE, 13.5, g, pal.text); y += n * LINE + 12.0; }
            if close || clicked == Some(0) { self.set_ui.confirm = None; self.set_ui.restore = None; self.set_ui.move_to = None; }
            else if clicked == Some(1) {
                self.set_ui.confirm = None;
                if action == "puzzles" { self.store.remove("rsbase.puzzles"); self.store.remove("rsbase.puzzles.sched"); self.md.tr.puzzles = None; }
                else if action == "restore" { self.do_restore(&ctx); }
                else if action == "merge" { self.do_merge(); }
                else if action == "folder" || action == "folder-use" { self.move_data(&ctx, action == "folder"); }
                else if let Some(id) = action.strip_prefix("rmeng:") {
                    let l: Vec<Entry> = self.engine_list().into_iter().filter(|e| e.id != id).collect();
                    let j = self.engine_jobs();
                    self.save_list(&l, &j);
                }
            }
        }
        self.data_folder_modals(ui, full);
        if self.set_ui.errlog { self.errlog_modal(ui, full); }
        if self.set_ui.f1 { self.f1_modal(ui, full); }
        if self.set_ui.notice > 0 && self.shots.is_empty() {
            let pal = self.pal;
            let text = tv("rsBase recorded {count} since you last looked. You can read the log or copy a ready text for a bug report on GitHub.", &[("count", &tn("{n} error", "{n} errors", self.set_ui.notice as i64, &[]))]);
            let g = gfx::galley_lines(&ui.painter().clone(), &text, gfx::font(13.5, 400), pal.text, 600.0 - 44.0, LINE);
            let h = g.rows.len() as f32 * LINE;
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "crash-notice", &t("Something went wrong last time"), 600.0, h, &[t("Not now"), t("Copy issue text"), t("Show the log")]);
            let p = ui.painter().clone().with_layer_id(layer);
            let g = gfx::galley_lines(&p, &text, gfx::font(13.5, 400), pal.text, body.width(), LINE);
            gfx::paint_lines(&p, body.left(), body.top(), LINE, 13.5, g, pal.text);
            match clicked {
                Some(0) => { crashlog::mark_seen(&mut self.store); self.set_ui.notice = 0; }
                Some(1) => { let log = crashlog::read_log(&self.store); ctx.copy_text(crashlog::issue_text(&log, APP_VERSION, &self.engine.name)); crashlog::mark_seen(&mut self.store); self.show_toast(&tv("{what} copied", &[("what", &t("Issue text"))]), false); }
                Some(_) => { crashlog::mark_seen(&mut self.store); self.set_ui.notice = 0; self.set_ui.errlog = true; }
                None => if close { crashlog::mark_seen(&mut self.store); self.set_ui.notice = 0; },
            }
        }
        if self.set_ui.opts.is_some() { self.engine_options_modal(ui, full); }
    }

    /// Asks before the data moves to another folder. `picked`: None for the standard folder
    fn ask_move(&mut self, picked: Option<std::path::PathBuf>) {
        let now = crate::settings::data_dir();
        let back = picked.is_none();
        let Some(to) = datafolder::target(&now, &picked.unwrap_or_else(crate::settings::standard_dir)) else {
            self.show_toast(&t("This folder cannot be used. Choose one outside the present data folder in which rsBase may write."), true);
            return;
        };
        let folder = to.to_string_lossy().to_string();
        let (text, action) = if datafolder::has_data(&to) && !back {
            (vec![tv("{folder} already holds data of rsBase. rsBase closes and uses that data from the next start on. The data you see now stays in the old folder and is not added; a backup can carry it over.", &[("folder", &folder)])], "folder-use")
        } else {
            let mut v = vec![tv("rsBase copies {size} to {folder} and closes. From the next start on it works there. The old folder stays as a copy that you can delete.", &[("size", &datafolder::size_text(datafolder::size(&now))), ("folder", &folder)])];
            if back { v.push(t("Older data of rsBase in that folder is replaced.")); } else { v.push(t("Do not use the folder on two computers at the same time.")); }
            (v, "folder")
        };
        self.set_ui.move_to = Some(to);
        self.set_ui.confirm = Some((t("Move the data"), text, action.into()));
    }

    fn move_data(&mut self, ctx: &egui::Context, copy: bool) {
        let Some(to) = self.set_ui.move_to.take() else { return };
        if copy {
            self.s.save();
            crate::settings::Store::flush();
            let c = ctx.clone();
            self.set_ui.moving = Some(datafolder::Copying::start(crate::settings::data_dir(), to, move || c.request_repaint()));
        } else {
            datafolder::use_next(to);
            ctx.send_viewport_cmd(egui::ViewportCommand::Close);
        }
    }

    /// The progress of the copy, and the message about a data folder that is not there
    fn data_folder_modals(&mut self, ui: &mut egui::Ui, full: Rect) {
        let ctx = ui.ctx().clone();
        let pal = self.pal;
        if let Some(m) = self.set_ui.moving.clone() {
            match m.result() {
                Some(Ok(())) => { self.set_ui.moving = None; ctx.send_viewport_cmd(egui::ViewportCommand::Close); return; }
                Some(Err(e)) => {
                    self.set_ui.moving = None;
                    if !m.cancelled() { self.show_toast(&tv("The data could not be copied: {message}", &[("message", &e)]), true); }
                    return;
                }
                None => {}
            }
            let (done, total) = (m.done.load(std::sync::atomic::Ordering::Relaxed), m.total.load(std::sync::atomic::Ordering::Relaxed));
            let (body, layer, clicked, _) = self.modal_frame(ui, full, "data-move", &t("Move the data"), 460.0, LINE + 20.0, &[t("Cancel")]);
            let p = ui.painter().clone().with_layer_id(layer);
            gfx::text_in_line(&p, body.left(), body.top(), LINE, &tv("{done} of {total} copied", &[("done", &datafolder::size_text(done)), ("total", &datafolder::size_text(total))]), gfx::font(13.5, 400), pal.text);
            form::progress(&p, &pal, body.left(), body.top() + LINE + 10.0, body.width(), done as f32 / total.max(1) as f32);
            if clicked == Some(0) { m.cancel(); }
            ctx.request_repaint_after(std::time::Duration::from_millis(100));
            return;
        }
        if self.set_ui.missing_told || !self.shots.is_empty() { return; }
        let Some(gone) = datafolder::place(&crate::settings::standard_dir()).missing else { self.set_ui.missing_told = true; return };
        let text = tv("rsBase cannot use {folder}, where your data is. Is the drive connected? Until then you see the data of the standard folder, which may be older.", &[("folder", &gone.to_string_lossy())]);
        let h = gfx::galley_lines(&ui.painter().clone(), &text, gfx::font(13.5, 400), pal.text, 460.0 - 44.0, LINE).rows.len() as f32 * LINE;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "data-missing", &t("Data folder not found"), 460.0, h, &[t("Close rsBase"), t("Go on")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let g = gfx::galley_lines(&p, &text, gfx::font(13.5, 400), pal.text, body.width(), LINE);
        gfx::paint_lines(&p, body.left(), body.top(), LINE, 13.5, g, pal.text);
        if clicked == Some(0) { ctx.send_viewport_cmd(egui::ViewportCommand::Close); }
        if close || clicked == Some(1) { self.set_ui.missing_told = true; }
    }

    fn f1_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let pal = self.pal;
        let mine = self.user_keys();
        let w = (full.width() - 48.0).min(880.0);
        let h_est = self.set_ui.content_h_f1.max(200.0);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "f1", &t("Keyboard shortcuts"), w, h_est.min(full.height() * 0.66), &[t("Close")]);
        let clip = body.expand2(Vec2::new(20.0, 4.0)).intersect(full);
        let max_scroll = (h_est - body.height()).max(0.0);
        if ui.rect_contains_pointer(clip) { self.set_ui.f1_scroll -= ui.ctx().input(|i| i.smooth_scroll_delta.y); }
        self.set_ui.f1_scroll = self.set_ui.f1_scroll.clamp(0.0, max_scroll);
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(clip);
        let mut svg = std::mem::take(&mut self.svg);
        let h;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(clip));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut c = Ctx { kit: &mut kit, p, pal, enter: false, wants_kb: false };
            h = paint_shortcut_list(&mut c, body.left(), body.top() - self.set_ui.f1_scroll, body.width(), &mine);
        }
        self.svg = svg;
        self.set_ui.content_h_f1 = h.ceil();
        if close || clicked.is_some() { self.set_ui.f1 = false; self.set_ui.f1_scroll = 0.0; }
    }

    fn errlog_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let ctx = ui.ctx().clone();
        let log = crashlog::read_log(&self.store);
        let pal = self.pal;
        let buttons: Vec<String> = if log.is_empty() { vec![t("Close")] } else { vec![t("Clear the log"), t("Copy issue text"), t("Close")] };
        let rows: Vec<(String, String, String)> = log.iter().rev().map(|e| (crashlog::iso_time(e.t), match e.kind.as_str() { "engine" => t("Engine"), "database" => t("Database"), _ => t("App") }, if e.n > 1 { format!("{} (×{})", e.msg, e.n) } else { e.msg.clone() })).collect();
        let h = if rows.is_empty() { LINE } else { HINT + 12.0 + rows.len() as f32 * 30.0 };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "errlog", &t("Error log"), 640.0, h.min(full.height() * 0.6), &buttons);
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(body.expand(2.0));
        if rows.is_empty() { gfx::text_in_line(&p, body.left(), body.top(), LINE, &t("No errors were recorded."), gfx::font(13.5, 400), pal.text); }
        else {
            let mut y = body.top();
            let g = gfx::galley_lines(&p, &t("Kept on this computer only. File paths are shortened to the file name; no game is stored."), gfx::font(12.0, 400), pal.faint, body.width(), HINT);
            let n = g.rows.len() as f32;
            gfx::paint_lines(&p, body.left(), y, HINT, 12.0, g, pal.faint);
            y += n * HINT + 12.0;
            for (tm, k, m) in &rows {
                gfx::text_in_line(&p, body.left(), y, 30.0, tm, gfx::font(12.5, 400), pal.muted);
                gfx::text_in_line(&p, body.left() + 150.0, y, 30.0, k, gfx::font(13.0, 400), pal.text);
                let s = gfx::ellipsize(&p, m, &gfx::font(13.0, 400), body.width() - 240.0);
                gfx::text_in_line(&p, body.left() + 240.0, y, 30.0, &s, gfx::font(13.0, 400), pal.text);
                gfx::hline(&p, body.left(), body.right(), y + 29.5, pal.line_soft);
                y += 30.0;
            }
        }
        let last = buttons.len() - 1;
        match clicked {
            Some(i) if i == last => self.set_ui.errlog = false,
            Some(0) => { crashlog::clear(&mut self.store); self.show_toast(&t("The error log is empty"), false); self.set_ui.errlog = false; }
            Some(1) => {
                let txt = crashlog::issue_text(&log, APP_VERSION, &self.engine.name);
                ctx.copy_text(txt);
                self.show_toast(&tv("{what} copied", &[("what", &t("Issue text"))]), false);
            }
            _ => if close { self.set_ui.errlog = false; },
        }
    }

    /// For the walk through the screens: the options dialog of an engine, with options of every kind
    pub(super) fn tour_engine_opts(&mut self) {
        let lines = ["option name Skill Level type spin default 20 min 0 max 20", "option name Move Overhead type spin default 10 min 0 max 5000",
            "option name UCI_LimitStrength type check default false", "option name UCI_ShowWDL type check default true",
            "option name Analysis Contempt type combo default Both var Off var White var Black var Both",
            "option name SyzygyProbeDepth type spin default 1 min 1 max 100", "option name Debug Log File type string default <empty>",
            "option name A much longer option name than most engines have type string default some text"];
        let opts: Vec<UciOption> = lines.iter().filter_map(|l| engine::parse_option(l)).collect();
        let shown = el::editable(&opts);
        let values = shown.iter().map(|o| (o.name.clone(), o.default.clone().filter(|v| v != "<empty>").unwrap_or_default())).collect();
        self.set_ui.opts = Some(OptDlg { id: String::new(), title: tv("{name} options", &[("name", "Stockfish 17.1")]), path: "Stockfish 17.1: C:\\Users\\name\\Desktop\\stockfish\\stockfish-windows-x86-64-avx2.exe".into(),
            opts: shown, all: opts, values, scroll: 0.0, content_h: 0.0, open: None });
    }

    fn engine_options_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.set_ui.opts.take() else { return };
        let pal = self.pal;
        let buttons = [t("Defaults"), t("Cancel"), t("Save")];
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "eng-opts", &d.title.clone(), 600.0, d.content_h.min(full.height() * 0.62), &buttons);
        if close && d.open.is_some() { close = false; d.open = None; }
        let max_scroll = (d.content_h - body.height()).max(0.0);
        let clip = body.expand2(Vec2::new(20.0, 4.0)).intersect(full);
        if d.open.is_none() && ui.rect_contains_pointer(clip) { d.scroll -= ui.ctx().input(|i| i.smooth_scroll_delta.y); }
        d.scroll = d.scroll.clamp(0.0, max_scroll);
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(clip);
        let mut svg = std::mem::take(&mut self.svg);
        let mut open_req = None;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(clip));
            cui.set_clip_rect(clip);
            if d.open.is_some() { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut c = Ctx { kit: &mut kit, p: p.clone(), pal, enter: false, wants_kb: false };
            let top = body.top() - d.scroll;
            let mut y = top;
            y += c.hint(body.left(), y, body.width(), &d.path) + 12.0;
            if d.opts.is_empty() { gfx::text_in_line(&p, body.left(), y, LINE, &t("This engine has no options to set."), gfx::font(13.5, 400), pal.muted); y += LINE; }
            else {
                let cols = ((body.width() + 16.0) / (220.0 + 16.0)).floor().max(1.0) as usize;
                let colw = (body.width() - 16.0 * (cols as f32 - 1.0)) / cols as f32;
                let mut row_h: f32 = 0.0;
                for (i, o) in d.opts.iter().enumerate() {
                    let col = i % cols;
                    if col == 0 && i > 0 { y += row_h + 10.0; row_h = 0.0; }
                    let x = body.left() + col as f32 * (colw + 16.0);
                    let v = d.values.entry(o.name.clone()).or_default();
                    let h = match o.kind.as_str() {
                        "check" => { let mut on = v == "true"; let h = c.check(x, y + 34.0 - 17.0 - 8.0 + 8.0, colw, &format!("eo-{}", o.name), &mut on, &o.name); *v = if on { "true".into() } else { "false".into() }; h.max(34.0) + 21.0 }
                        "combo" => {
                            c.label(x, y, &o.name);
                            let r = Rect::from_min_size(Pos2::new(x, y + 23.0), Vec2::new(colw, 32.0));
                            if c.select(r, &format!("eo-{}", o.name), v, d.open.as_ref().is_some_and(|op| op.0 == o.name)) { open_req = Some((o.name.clone(), r)); }
                            55.0
                        }
                        _ => {
                            c.label(x, y, &o.name);
                            let r = Rect::from_min_size(Pos2::new(x, y + 23.0), Vec2::new(colw, 32.0));
                            text_input(&mut c, r, &format!("eo-{}", o.name), v, "", 256, o.kind == "string");
                            let mut h = 55.0;
                            if o.kind == "spin" { if let (Some(a), Some(b)) = (o.min, o.max) { h += 5.0 + c.hint(x, y + 60.0, colw, &format!("{a} – {b}")); } }
                            h
                        }
                    };
                    row_h = row_h.max(h);
                }
                y += row_h;
            }
            y += 12.0;
            y += c.hint(body.left(), y, body.width(), &t("rsBase keeps only the values you change. It sets MultiPV, Chess960, strength and the book itself for each job. Threads and Hash left at the default follow the job: half the cores next to the main engine, all of them in game analysis."));
            d.content_h = (y - top).ceil();
            c.kit.ui.allocate_rect(Rect::from_min_max(body.min, Pos2::new(body.right(), body.top() + 1.0)), egui::Sense::hover());
        }
        self.svg = svg;
        if let Some(o) = open_req { d.open = Some(o); }
        if let Some((name, anchor)) = d.open.clone() {
            let opts: Vec<(String, String)> = d.opts.iter().find(|o| o.name == name).map(|o| o.vars.iter().map(|v| (v.clone(), v.clone())).collect()).unwrap_or_default();
            let cur = d.values.get(&name).cloned().unwrap_or_default();
            match popup(ui, full, &pal, anchor, &opts, &cur, "eo-pop") {
                PopOut::Pick(v) => { d.values.insert(name, v); d.open = None; }
                PopOut::Close => d.open = None,
                PopOut::None => {}
            }
        }
        match clicked {
            Some(0) => { for o in d.opts.clone() { let v = o.default.clone().unwrap_or_default(); d.values.insert(o.name.clone(), if v == "<empty>" { String::new() } else { v }); } self.set_ui.opts = Some(d); }
            Some(1) => {}
            Some(_) => {
                let mut values = d.values.clone();
                for o in &d.opts { if o.kind == "string" && values.get(&o.name).is_some_and(|v| v.is_empty()) && o.default.as_deref() == Some("<empty>") { values.insert(o.name.clone(), "<empty>".into()); } }
                let saved = el::diff_options(&d.all, &values);
                let l: Vec<Entry> = self.engine_list().into_iter().map(|mut e| { if e.id == d.id { e.options = saved.clone(); } e }).collect();
                let j = self.engine_jobs();
                self.save_list(&l, &j);
            }
            None => if !close { self.set_ui.opts = Some(d); },
        }
    }
}

// ---------------------------------------------------------------- small controls of the view

/// The width of a button (text of 13px, padding 12)
fn btn_w(p: &egui::Painter, label: &str) -> f32 { (gfx::text_width(p, label, gfx::font(13.0, 500)) + 26.0).ceil() }

/// A button, outlined or without a border, 32 high. Returns true when it was clicked.
fn btn(c: &mut Ctx, x: f32, y: f32, id: &str, label: &str, enabled: bool, ghost: bool) -> bool {
    let pal = c.pal;
    let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(btn_w(&c.p, label), 32.0));
    let resp = c.kit.hit(r, ("set-btn", id), enabled);
    let hov = enabled && resp.hovered();
    let a = if enabled { 1.0 } else { 0.42 };
    if ghost { if hov { gfx::fill_rect(&c.p, r, 6.0, pal.panel2); } }
    else { gfx::box_rect(&c.p, r, 6.0, theme::with_alpha(if hov { pal.panel3 } else { pal.panel2 }, a), theme::with_alpha(if hov { pal.faint } else { pal.line }, a)); }
    let col = if ghost && !hov { pal.muted } else { pal.text };
    gfx::text_center(&c.p, r.center(), label, gfx::font(13.0, 500), theme::with_alpha(col, a));
    enabled && resp.clicked()
}

/// A text field. Returns true when its value should be taken over, that is when Enter is pressed or the focus is
/// lost.
fn text_input(c: &mut Ctx, r: Rect, id: &str, v: &mut String, hint: &str, limit: usize, mono: bool) -> bool {
    let pal = c.pal;
    let eid = egui::Id::new(("set-in", id));
    let has_focus = c.kit.ui.ctx().memory(|m| m.has_focus(eid));
    let hovered = c.kit.ui.rect_contains_pointer(r);
    if has_focus { c.p.rect_stroke(r.expand(1.5), 7.5, egui::Stroke::new(3.0, theme::with_alpha(pal.accent, 0.22)), egui::StrokeKind::Middle); }
    gfx::box_rect(&c.p, r, 6.0, pal.well, if has_focus { pal.accent } else if hovered { pal.line } else { pal.line_soft });
    let er = Rect::from_min_max(Pos2::new(r.left() + 11.0, r.top() + 6.0), Pos2::new(r.right() - 11.0, r.bottom() - 6.0));
    let mut cui = c.kit.ui.new_child(egui::UiBuilder::new().max_rect(er));
    let te = egui::TextEdit::singleline(v).id(eid).frame(egui::Frame::NONE).margin(egui::Margin::ZERO).font(if mono { gfx::mono(13.0) } else { gfx::font(14.0, 400) })
        .text_color(pal.text).hint_text(egui::RichText::new(hint).color(pal.faint)).desired_width(er.width()).char_limit(limit);
    let resp = cui.add_sized(er.size(), te);
    if has_focus { c.wants_kb = true; }
    resp.lost_focus()
}

pub enum PopOut { None, Pick(String), Close }

/// The choices of a drop-down, below or above its box, painted over everything else
pub fn popup(ui: &mut egui::Ui, full: Rect, pal: &Palette, anchor: Rect, opts: &[(String, String)], cur: &str, id: &str) -> PopOut {
    let layer = crate::overflow::layer(egui::LayerId::new(egui::Order::Tooltip, egui::Id::new(id)));
    let p = ui.painter().clone().with_layer_id(layer);
    let item_h = 30.0;
    let pw = opts.iter().map(|o| gfx::text_width(&p, &o.1, gfx::font(13.0, 400))).fold(0.0, f32::max) + 32.0;
    let h = (12.0 + opts.len() as f32 * item_h).min(full.height() - 16.0);
    let below = anchor.bottom() + 4.0 + h <= full.bottom() - 8.0;
    let r = Rect::from_min_size(Pos2::new(anchor.left(), if below { anchor.bottom() + 4.0 } else { (anchor.top() - 4.0 - h).max(full.top() + 8.0) }), Vec2::new(anchor.width().max(pw).max(160.0).min(full.width() - 16.0), h));
    let r = r.translate(Vec2::new((full.right() - 8.0 - r.right()).min(0.0), 0.0));
    let pui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(full));
    let back = pui.interact(full, egui::Id::new((id, "back")), egui::Sense::click());
    gfx::shadow(&p, r, 8.0, pal.shadow_a);
    gfx::box_rect(&p, r, 8.0, if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg }, pal.line);
    let mut out = PopOut::None;
    for (i, (v, l)) in opts.iter().enumerate() {
        let ir = Rect::from_min_size(Pos2::new(r.left() + 6.0, r.top() + 6.0 + i as f32 * item_h), Vec2::new(r.width() - 12.0, item_h));
        if ir.bottom() > r.bottom() { break; }
        let resp = pui.interact(ir, egui::Id::new((id, "o", i)), egui::Sense::click()); crate::a11y::named(&resp);
        let sel = v == cur;
        if resp.hovered() || sel { gfx::fill_rect(&p, ir, 4.0, if sel { pal.accent_soft } else { pal.panel2 }); }
        let s = gfx::ellipsize(&p, l, &gfx::font(13.0, 400), ir.width() - 20.0);
        gfx::text_in_line(&p, ir.left() + 10.0, ir.top(), item_h, &s, gfx::font(13.0, 400), pal.text);
        if resp.clicked() { out = PopOut::Pick(v.clone()); }
    }
    if matches!(out, PopOut::None) && (back.clicked() && !r.contains(back.interact_pointer_pos().unwrap_or(r.center())) || ui.ctx().input(|i| i.key_pressed(Key::Escape))) { out = PopOut::Close; }
    out
}

/// The shortcuts in groups, in columns of at least 310px. Returns the height.
pub fn paint_shortcut_list(c: &mut Ctx, x: f32, y: f32, w: f32, mine: &[(String, String)]) -> f32 {
    let pal = c.pal;
    let mut groups = shortcut_groups();
    if !mine.is_empty() { groups.insert(0, (t("Your shortcuts"), mine.iter().map(|(k, id)| (crate::i18n::keys(k.clone()), super::shortcuts::action_label(id))).collect())); }
    let cols = ((w + 28.0) / (310.0 + 28.0)).floor().max(1.0) as usize;
    let colw = (w - 28.0 * (cols as f32 - 1.0)) / cols as f32;
    let kf = gfx::mono(11.0);
    let mut row_top = y;
    let mut row_h: f32 = 0.0;
    for (gi, (title, rows)) in groups.iter().enumerate() {
        let col = gi % cols;
        if col == 0 && gi > 0 { row_top += row_h + 22.0; row_h = 0.0; }
        let gx = x + col as f32 * (colw + 28.0);
        let mut gy = row_top;
        gfx::text_in_line(&c.p, gx, gy, 16.0, title, gfx::font(13.0, 600), pal.text);
        gy += 16.0 + 10.0;
        let kw = rows.iter().map(|(k, _)| gfx::text_width(&c.p, k, kf.clone()) + 14.0).fold(0.0, f32::max).min(colw * 0.55);
        for (k, d) in rows {
            // a key that is wider than its column gets a line of its own above the description
            let wide = gfx::text_width(&c.p, k, kf.clone()) > kw - 14.0;
            let ks = gfx::ellipsize(&c.p, k, &kf, if wide { colw } else { kw } - 14.0);
            let kr = Rect::from_min_size(Pos2::new(gx, gy), Vec2::new(gfx::text_width(&c.p, &ks, kf.clone()) + 14.0, 19.5));
            gfx::box_rect(&c.p, kr, 5.0, pal.well, pal.line);
            gfx::hline(&c.p, kr.left() + 3.0, kr.right() - 3.0, kr.bottom() - 0.5, pal.line);
            gfx::text_center(&c.p, kr.center(), &ks, kf.clone(), pal.muted);
            if wide { gy += 19.5 + 3.0; }
            let g = gfx::galley_lines(&c.p, d, gfx::font(13.0, 400), pal.muted, colw - kw - 14.0, 18.0);
            let n = g.rows.len().max(1) as f32;
            gfx::paint_lines(&c.p, gx + kw + 14.0, gy + 0.75, 18.0, 13.0, g, pal.muted);
            gy += (n * 18.0).max(19.5) + 6.0;
        }
        row_h = row_h.max(gy - row_top);
    }
    row_top + row_h - y
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn castling_on_the_dgt_board_with_the_rook_first_leaves_one_move() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.game = crate::chess::pgn::parse_game("1. e4 e5 2. Nf3 Nc6 3. Bc4 Nf6 *").unwrap();
        let end = *a.game.mainline().last().unwrap();
        a.game.go_to(end);
        let line = |a: &RsApp| (a.game.node(end).children.iter().map(|&n| a.game.node(n).uci.clone()).collect::<Vec<_>>(), a.game.node(a.game.current).uci.clone());
        let mv = |s: &str| DgtEvent::Move(s.into());
        a.dgt_events(vec![mv("h1f1")]);
        a.dgt_events(vec![DgtEvent::Takeback, mv("e1g1")]);
        assert_eq!(line(&a), (vec!["e1g1".to_string()], "e1g1".to_string()));
        // a move that is only taken back stays in the game, and so does one that was there before
        a.dgt_events(vec![DgtEvent::Takeback]);
        assert_eq!(line(&a).0, ["e1g1"]);
        a.dgt_events(vec![mv("e1g1")]);
        a.dgt_events(vec![DgtEvent::Takeback, mv("d2d3")]);
        assert_eq!(line(&a).0[0], "e1g1");
        drop(a);
    }
}

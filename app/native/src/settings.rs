// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Settings, stored as JSON in the app's data folder (Windows: %APPDATA%\dev.rsengine.rsbase).

use std::collections::BTreeMap;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, OnceLock, TryLockError};
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};

/// The folder with everything rsBase keeps: the standard one, or the one the user moved the data to (datafolder.rs)
pub fn data_dir() -> PathBuf { crate::datafolder::place(&standard_dir()).dir }

/// The folder the system has for the data of a program
pub fn standard_dir() -> PathBuf {
    let base = if cfg!(windows) {
        std::env::var_os("APPDATA").map(PathBuf::from)
    } else if cfg!(target_os = "macos") {
        std::env::var_os("HOME").map(|h| PathBuf::from(h).join("Library").join("Application Support"))
    } else {
        std::env::var_os("XDG_DATA_HOME").map(PathBuf::from).or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".local").join("share")))
    };
    let dir = base.unwrap_or_else(|| PathBuf::from(".")).join("dev.rsengine.rsbase");
    let _ = std::fs::create_dir_all(&dir);
    dir
}

/// The limits of the hash table in MB
pub const HASH_MB: (u32, u32) = (16, 4096);

pub fn cores() -> u32 { std::thread::available_parallelism().map(|n| n.get() as u32).unwrap_or(2) }

/// RAM in GB, at most 8. It is only used to choose defaults.
fn ram_gb() -> u32 {
    #[cfg(target_os = "linux")]
    if let Ok(s) = std::fs::read_to_string("/proc/meminfo") {
        if let Some(kb) = s.lines().next().and_then(|l| l.split_whitespace().nth(1)).and_then(|x| x.parse::<u64>().ok()) { return ((kb / 1024 / 1024) as u32).min(8); }
    }
    #[cfg(windows)]
    {
        #[repr(C)]
        struct MemStatus { len: u32, load: u32, total: u64, avail: u64, tp: u64, ap: u64, tv: u64, av: u64, ext: u64 }
        #[link(name = "kernel32")]
        extern "system" { fn GlobalMemoryStatusEx(m: *mut MemStatus) -> i32; }
        let mut m = MemStatus { len: std::mem::size_of::<MemStatus>() as u32, load: 0, total: 0, avail: 0, tp: 0, ap: 0, tv: 0, av: 0, ext: 0 };
        if unsafe { GlobalMemoryStatusEx(&mut m) } != 0 { return ((m.total / 1024 / 1024 / 1024) as u32).min(8); }
    }
    4
}

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(default, rename_all = "camelCase")]
pub struct Settings {
    pub engine_path: String,
    pub threads: u32,
    pub hash: u32,
    pub eval_file: String,
    pub syzygy_path: String,
    pub book_file: String,
    pub own_book: bool,
    pub play_book: bool,
    /// a move can be entered while the opponent is thinking
    pub premove: bool,
    pub search_mode: String,
    /// saved as "evaluation": the old name held "Hybrid", the default until 2.12, for everyone who never chose
    #[serde(rename = "evaluation")]
    pub eval_mode: String,
    #[serde(rename = "evalMode", skip_serializing)]
    pub(crate) old_eval_mode: String,
    pub multipv: u32,
    /// the analysis beside the board stops at this depth (0 = no limit)
    pub live_depth: u32,
    pub analysis_ms: u32,
    pub analysis_engine: String,
    pub analysis_verify: bool,
    pub deep_ms: u32,
    pub deep_lines: u32,
    pub practical_elo: u32,
    pub practical_ms: u32,
    pub notation_zoom: u32,
    pub show_clocks: bool,
    pub keys: BTreeMap<String, String>,
    /// searches of the game list with a name, in the order of the names
    pub searches: Vec<crate::pattern::SavedSearch>,
    pub move_badges: bool,
    pub assisted: bool,
    pub hint_colors: String,
    pub blunder_check: bool,
    pub sound: bool,
    pub sound_volume: u32,
    pub sound_set: String,
    pub text_scale: u32,
    pub notation_style: String,
    pub board_names: bool,
    pub lang: String,
    pub theme: String,
    pub board_theme: String,
    pub coords: bool,
    /// the marks on the board: the squares of the last move, the targets of the piece in hand, the king in check
    pub last_move: bool,
    pub legal_moves: bool,
    pub check_glow: bool,
    pub animate: bool,
    pub arrows: bool,
    pub arrow_count: u32,
    pub new_move_dialog: bool,
    pub engine2_path: String,
    pub engines: Vec<serde_json::Value>,
    pub engine_jobs: BTreeMap<String, serde_json::Value>,
    pub my_names: String,
    pub auto_flip: bool,
    pub commentary: bool,
    pub commentary_in_notation: bool,
    pub piece_style: String,
    pub recent: String,
    pub online_tablebase: bool,
    pub save_analysed: bool,
    /// keep the file a database had before each save (in "rsBase backups" beside it)
    pub db_backups: bool,
    /// look for a new version once a day
    pub auto_update: bool,
    /// and download and install it without a question
    pub auto_install: bool,
    pub live_interval: u32,
    pub dgt_port: String,
    pub dgt_connect: bool,
}

impl Default for Settings {
    fn default() -> Self {
        let ram = ram_gb();
        Settings {
            engine_path: String::new(),
            threads: (cores() / 2).clamp(1, 64),
            hash: if ram >= 8 { 512 } else if ram >= 4 { 256 } else { 128 },
            eval_file: String::new(),
            syzygy_path: String::new(),
            book_file: String::new(),
            own_book: false,
            play_book: true,
            premove: true,
            search_mode: "AlphaBeta".into(),
            eval_mode: "NNUE".into(),
            old_eval_mode: String::new(),
            multipv: 3,
            live_depth: 0,
            analysis_ms: 1500,
            analysis_engine: "main".into(),
            analysis_verify: true,
            deep_ms: 300000,
            deep_lines: 3,
            practical_elo: 1600,
            practical_ms: 10000,
            notation_zoom: 100,
            show_clocks: true,
            keys: BTreeMap::new(),
            searches: vec![],
            move_badges: true,
            assisted: true,
            hint_colors: "standard".into(),
            blunder_check: true,
            sound: true,
            sound_volume: 50,
            sound_set: "rsbase".into(),
            text_scale: 100,
            notation_style: "table".into(),
            board_names: false,
            lang: String::new(),
            theme: "dark".into(),
            board_theme: "stone".into(),
            coords: true,
            last_move: true,
            legal_moves: true,
            check_glow: true,
            animate: true,
            arrows: true,
            arrow_count: 0,
            new_move_dialog: true,
            engine2_path: String::new(),
            engines: vec![],
            engine_jobs: BTreeMap::new(),
            my_names: String::new(),
            auto_flip: true,
            commentary: true,
            commentary_in_notation: false,
            piece_style: "classic".into(),
            recent: String::new(),
            online_tablebase: false,
            save_analysed: true,
            db_backups: true,
            auto_update: true, auto_install: true,
            live_interval: 8,
            dgt_port: String::new(),
            dgt_connect: false,
        }
    }
}

impl Settings {
    fn path() -> PathBuf { data_dir().join("settings.json") }
    /// The search of the analysis beside the board
    pub fn live_go(&self) -> crate::engine::Go {
        use crate::engine::Go;
        if self.live_depth == 0 { Go::Infinite } else { Go::Limits(vec![("depth", self.live_depth as u64)]) }
    }
    pub fn marks(&self) -> crate::board::Marks { crate::board::Marks { last_move: self.last_move, legal_moves: self.legal_moves, check: self.check_glow } }
    /// A new installation has neither settings nor a stored game.
    pub fn first_run() -> bool { !Self::path().exists() && !Store::path().exists() }
    pub fn load() -> Settings {
        let mut s = match std::fs::read(Self::path()) {
            Err(_) => Settings::default(),
            Ok(b) => {
                let (s, whole) = Self::parse(&String::from_utf8_lossy(&b));
                // the next save writes over the file, so a damaged one is kept
                if !whole {
                    let _ = std::fs::copy(Self::path(), Self::path().with_extension("json.broken"));
                    UNREADABLE.store(true, Ordering::Relaxed);
                }
                s
            }
        };
        s.tidy();
        s
    }
    /// Puts values from a file into the form and the limits the app works with
    fn tidy(&mut self) {
        for p in self.paths_mut() { *p = path_from_stored(p); }
        // the app always analyses with alpha-beta search, whatever an old settings file says
        self.search_mode = "AlphaBeta".into();
        let old = std::mem::take(&mut self.old_eval_mode);
        if old == "Positional" { self.eval_mode = old; }
        self.multipv = self.multipv.clamp(1, 5);
        // the file may come from a computer with more cores
        self.threads = self.threads.clamp(1, cores());
        self.hash = self.hash.clamp(HASH_MB.0, HASH_MB.1);
    }
    /// The settings for a backup. Files inside the rsBase folder are named relative to it, as in settings.json, so they
    /// are found on another computer too.
    pub fn to_backup(&self) -> String {
        let mut s = self.clone();
        for p in s.paths_mut() { *p = path_to_stored(p); }
        serde_json::to_string(&s).unwrap_or_else(|_| "{}".into())
    }
    /// The settings of a backup, or None when the text holds none
    pub fn from_backup(text: &str) -> Option<Settings> {
        if !serde_json::from_str::<serde_json::Value>(text).is_ok_and(|v| v.is_object()) { return None; }
        let mut s = Self::parse(text).0;
        s.tidy();
        Some(s)
    }
    /// The settings in `text`, and whether all of them could be read. A value of the wrong kind costs only its own
    /// setting.
    pub fn parse(text: &str) -> (Settings, bool) {
        if let Ok(s) = serde_json::from_str(text) { return (s, true); }
        let Ok(serde_json::Value::Object(all)) = serde_json::from_str(text) else { return (Settings::default(), false) };
        let mut good = serde_json::Map::new();
        for (k, v) in all {
            let one = serde_json::Map::from_iter([(k.clone(), v.clone())]);
            if serde_json::from_value::<Settings>(serde_json::Value::Object(one)).is_ok() { good.insert(k, v); }
        }
        (serde_json::from_value(serde_json::Value::Object(good)).unwrap_or_default(), false)
    }
    fn paths_mut(&mut self) -> [&mut String; 5] { [&mut self.engine_path, &mut self.eval_file, &mut self.syzygy_path, &mut self.book_file, &mut self.engine2_path] }

    pub fn save(&self) {
        let mut stored = self.clone();
        for p in stored.paths_mut() { *p = path_to_stored(p); }
        if let Ok(t) = serde_json::to_string_pretty(&stored) {
            save_own(&Self::path(), &t);
        }
    }
}

/// Writes a file through a temporary one that is on the disk before it takes the place of the old file.
pub fn write_atomic(p: &std::path::Path, text: impl AsRef<[u8]>) -> std::io::Result<()> {
    use std::io::Write;
    let tmp = p.with_extension(format!("{}.tmp", std::process::id()));
    let done = std::fs::File::create(&tmp).and_then(|mut f| { f.write_all(text.as_ref())?; f.sync_all() }).and_then(|_| std::fs::rename(&tmp, p));
    if done.is_err() { let _ = std::fs::remove_file(&tmp); }
    done
}

static UNREADABLE: AtomicBool = AtomicBool::new(false);
static SAVE_ERROR: Mutex<Option<String>> = Mutex::new(None);
/// The user has been told about the save error. A save that works again takes this back.
static SAVE_ERROR_TOLD: AtomicBool = AtomicBool::new(false);

/// Writes a file of rsBase itself. An error reaches the user through `take_notice`.
fn save_own(p: &std::path::Path, text: &str) -> bool {
    let r = write_atomic(p, text);
    let ok = r.is_ok();
    if ok { SAVE_ERROR_TOLD.store(false, Ordering::Relaxed); }
    if let Ok(mut e) = SAVE_ERROR.lock() { *e = r.err().map(|x| x.to_string()); }
    ok
}

/// The message when the data folder cannot be written
pub fn save_failed(e: &std::io::Error) -> String { crate::i18n::tv("rsBase cannot save its data in {folder}: {message}", &[("folder", &data_dir().to_string_lossy()), ("message", &crate::i18n::io_err(e))]) }

/// Something the user has to know about the files of rsBase, once
pub fn take_notice() -> Option<String> {
    if UNREADABLE.swap(false, Ordering::Relaxed) { return Some(crate::i18n::t("Some settings could not be read and have their default value. The old file is kept as settings.json.broken.")); }
    let e = SAVE_ERROR.lock().ok()?.take()?;
    if SAVE_ERROR_TOLD.swap(true, Ordering::Relaxed) { return None; }
    Some(crate::i18n::tv("rsBase cannot save its data in {folder}: {message}", &[("folder", &data_dir().to_string_lossy()), ("message", &e)]))
}

type Map = BTreeMap<String, String>;

/// Small values that are stored besides the settings: last game, recent files and so on. `set` changes the value in
/// memory and returns at once; the file is written by a thread of its own (`Saver`).
#[derive(Default)]
pub struct Store { map: Map }
impl Store {
    fn path() -> PathBuf { data_dir().join("store.json") }
    pub fn load() -> Store {
        let saver = Saver::own();
        saver.flush();
        let map = read_store(&saver.path).unwrap_or_default();
        *lock(&saver.known) = map.clone();
        Store { map }
    }
    pub fn get(&self, k: &str) -> Option<&str> { self.map.get(k).map(|s| s.as_str()) }
    pub fn set(&mut self, k: &str, v: &str) {
        if self.map.get(k).is_some_and(|old| old == v) { return; }
        self.map.insert(k.to_string(), v.to_string());
        Saver::own().change(k, Some(v.to_string()));
    }
    pub fn remove(&mut self, k: &str) { if self.map.remove(k).is_some() { Saver::own().change(k, None); } }
    pub fn keys(&self) -> Vec<String> { self.map.keys().cloned().collect() }
    /// Replaces every key of rsBase with the keys from a backup.
    pub fn replace_own(&mut self, keys: &Map) {
        let own = |k: &str| k.starts_with("rs.") || k.starts_with("rsbase.");
        // all in one step, so that no write in between holds half of the backup
        let mut changes: BTreeMap<String, Option<String>> = self.map.keys().filter(|k| own(k)).map(|k| (k.clone(), None)).collect();
        changes.extend(keys.iter().map(|(k, v)| (k.clone(), Some(v.clone()))));
        self.map.retain(|k, _| !own(k));
        self.map.extend(keys.iter().map(|(k, v)| (k.clone(), v.clone())));
        Saver::own().change_all(changes);
        Self::flush();
    }
    /// Waits until every change is in the file. For the end of the program, and before the file is read again.
    pub fn flush() { Saver::own().flush(); }
    /// Called after a save on the other thread failed, so that the window draws the message.
    pub fn on_save_error(wake: impl Fn() + Send + Sync + 'static) { let _ = WAKE.set(Box::new(wake)); }
}

static WAKE: OnceLock<Box<dyn Fn() + Send + Sync>> = OnceLock::new();

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> { m.lock().unwrap_or_else(|e| e.into_inner()) }

/// None when there is no file. One that cannot be read is kept as store.json.broken, because the next change writes a
/// new file.
fn read_store(p: &std::path::Path) -> Option<Map> {
    let t = std::fs::read(p).ok()?;
    let m = serde_json::from_slice(&t).ok();
    if m.is_none() { let _ = std::fs::rename(p, p.with_extension("json.broken")); }
    m
}

/// How long changes are collected before the file is written. A crash of the computer can cost this much, plus the time
/// of one write.
const COLLECT: Duration = Duration::from_millis(300);

/// Writes store.json away from the window's thread. The file is a few megabytes with a large repertoire, and waiting
/// for the disk after every move would stop the window.
struct Saver {
    path: PathBuf,
    /// Changes that are not in the file yet: the new value, or None for a removed key
    pending: Mutex<BTreeMap<String, Option<String>>>,
    more: Condvar,
    /// What the file held after the last read or write. Used when the file has disappeared. Held during a write.
    known: Mutex<Map>,
}

impl Saver {
    fn new(path: PathBuf) -> Arc<Saver> {
        let s = Arc::new(Saver { path, pending: Mutex::default(), more: Condvar::new(), known: Mutex::default() });
        let own = s.clone();
        let started = std::thread::Builder::new().name("store".into()).spawn(move || own.run());
        if let Err(e) = started { eprintln!("rsBase: no thread for saving: {e}"); }
        s
    }
    fn own() -> &'static Arc<Saver> {
        static OWN: OnceLock<Arc<Saver>> = OnceLock::new();
        OWN.get_or_init(|| Saver::new(Store::path()))
    }
    fn change(&self, k: &str, v: Option<String>) { self.change_all(BTreeMap::from([(k.to_string(), v)])); }
    fn change_all(&self, all: BTreeMap<String, Option<String>>) {
        lock(&self.pending).extend(all);
        self.more.notify_one();
    }
    fn run(&self) {
        loop {
            {
                let mut p = lock(&self.pending);
                while p.is_empty() { p = self.more.wait(p).unwrap_or_else(|e| e.into_inner()); }
            }
            std::thread::sleep(COLLECT);
            if self.flush() { continue; }
            if let Some(w) = WAKE.get() { w(); }
            // the changes are still pending; try again a little later
            std::thread::sleep(Duration::from_secs(5));
        }
    }
    /// Writes what is pending. False when that failed; the changes then stay pending.
    fn flush(&self) -> bool {
        // The panic hook comes here too, perhaps while a write is under way, so this does not wait forever.
        let until = Instant::now() + Duration::from_secs(5);
        let mut known = loop {
            match self.known.try_lock() {
                Ok(g) => break g,
                Err(TryLockError::Poisoned(e)) => break e.into_inner(),
                Err(TryLockError::WouldBlock) if Instant::now() < until => std::thread::sleep(Duration::from_millis(2)),
                Err(TryLockError::WouldBlock) => return false,
            }
        };
        let changes = std::mem::take(&mut *lock(&self.pending));
        if changes.is_empty() { return true; }
        // A second window of rsBase may have written other keys, so the changes go into the file as it is now.
        let mut m = read_store(&self.path).unwrap_or_else(|| known.clone());
        for (k, v) in &changes { match v { Some(v) => { m.insert(k.clone(), v.clone()); } None => { m.remove(k); } } }
        let ok = serde_json::to_string(&m).is_ok_and(|t| save_own(&self.path, &t));
        if ok { *known = m; } else {
            let mut p = lock(&self.pending);
            for (k, v) in changes { p.entry(k).or_insert(v); }   // a newer change of the same key wins
        }
        ok
    }
}

// ---------------------------------------------------------------- paths inside the rsBase folder
//
// rsBase is a portable folder that can be unzipped anywhere and moved later. A file inside it (the engine, a net, the
// tables, the book) is saved as "@app/engine/rsengine.exe", relative to the folder of rsbase.exe, and is read back
// relative to wherever that folder is now. Paths outside the folder are saved as they are. Older versions saved
// absolute paths. If such a path no longer exists, its end ("engine/rsengine.exe") is looked for under the current
// folder, so a moved folder keeps working.

const APP_PREFIX: &str = "@app/";

/// The folder with the engine and the data: the one rsbase is in, or Contents/Resources inside the macOS app
fn app_dir() -> Option<PathBuf> {
    let dir = std::env::current_exe().ok()?.parent()?.to_path_buf();
    if cfg!(target_os = "macos") && dir.ends_with("Contents/MacOS") { return Some(dir.with_file_name("Resources")); }
    Some(dir)
}

fn path_to_stored(p: &str) -> String {
    if p.is_empty() { return String::new(); }
    let Some(dir) = app_dir() else { return p.to_string() };
    match std::path::Path::new(p).strip_prefix(&dir) {
        Ok(rel) if !rel.as_os_str().is_empty() => {
            let parts: Vec<String> = rel.components().map(|c| c.as_os_str().to_string_lossy().to_string()).collect();
            format!("{APP_PREFIX}{}", parts.join("/"))
        }
        _ => p.to_string(),
    }
}

fn path_from_stored(p: &str) -> String {
    if p.is_empty() { return String::new(); }
    let Some(dir) = app_dir() else { return p.to_string() };
    if let Some(rel) = p.strip_prefix(APP_PREFIX) {
        let mut out = dir.clone();
        for part in rel.split('/').filter(|x| !x.is_empty() && *x != "..") { out.push(part); }
        return out.to_string_lossy().to_string();
    }
    let path = std::path::Path::new(p);
    if path.exists() || !path.is_absolute() { return p.to_string(); }
    // the folder has moved: find the longest end of the old path that exists under the current folder
    let parts: Vec<_> = path.components().filter(|c| matches!(c, std::path::Component::Normal(_))).collect();
    for start in 0..parts.len() {
        let mut cand = dir.clone();
        for c in &parts[start..] { cand.push(c.as_os_str()); }
        if cand.exists() { return cand.to_string_lossy().to_string(); }
    }
    p.to_string()
}

#[cfg(test)]
mod path_tests {
    use super::*;

    /// A backup from a larger computer, with files of its rsBase folder
    #[test]
    fn settings_of_a_backup_fit_this_computer() {
        let engine = app_dir().unwrap().join("engine").join("rsengine").to_string_lossy().to_string();
        let s = Settings { engine_path: engine.clone(), threads: 9999, hash: 0, theme: "light".into(), ..Default::default() };
        let text = s.to_backup();
        assert!(text.contains("@app/engine/rsengine"));
        let b = Settings::from_backup(&text).unwrap();
        assert_eq!((b.engine_path, b.threads, b.hash, b.theme.as_str()), (engine, cores(), HASH_MB.0, "light"));
        assert!(Settings::from_backup("[]").is_none() && Settings::from_backup("x").is_none());
    }

    /// A setting that the user can change but nothing reads looks like it works and does nothing.
    #[test]
    fn every_setting_is_read_somewhere() {
        let src = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("src");
        let mut code = String::new();
        let mut dirs = vec![src.clone()];
        while let Some(d) = dirs.pop() {
            for e in std::fs::read_dir(d).unwrap().flatten() {
                let p = e.path();
                if p.is_dir() { dirs.push(p); }
                else if p.extension().is_some_and(|x| x == "rs") && p != src.join("settings.rs") && p != src.join("app").join("settings_view.rs") { code += &std::fs::read_to_string(p).unwrap(); }
            }
        }
        let own = std::fs::read_to_string(src.join("settings.rs")).unwrap();
        let fields = own.split("pub struct Settings {").nth(1).unwrap().split("\n}").next().unwrap();
        // from version 1 (also engine2_path): read once when an old file is taken over; the two of the DGT board: used in settings_view.rs
        // live_depth and check_glow: read by Settings::live_go() and Settings::marks()
        let elsewhere = ["live_depth", "check_glow", "engine2_path", "own_book", "analysis_engine", "dgt_port", "dgt_connect"];
        for f in fields.lines().filter_map(|l| l.trim().strip_prefix("pub ")?.split(':').next()) {
            let used = code.match_indices(&format!(".{f}")).any(|(i, m)| !code[i + m.len()..].starts_with(|c: char| c.is_alphanumeric() || c == '_'));
            assert!(used || elsewhere.contains(&f), "nothing reads the setting {f}");
        }
    }

    #[test]
    fn the_board_marks_stay_on_in_settings_from_an_older_version() {
        let old: Settings = serde_json::from_str(r#"{"coords": false, "theme": "light"}"#).unwrap();
        let m = old.marks();
        assert!(m.last_move && m.legal_moves && m.check && !old.coords && old.theme == "light");
        let off = Settings { last_move: false, legal_moves: false, check_glow: false, ..Default::default() };
        let m = serde_json::from_str::<Settings>(&serde_json::to_string(&off).unwrap()).unwrap().marks();
        assert!(!m.last_move && !m.legal_moves && !m.check);
    }

    #[test]
    fn the_old_default_evaluation_gives_way_to_the_net_alone() {
        let read = |text: &str| { let mut s = Settings::parse(text).0; s.tidy(); s };
        assert_eq!(read(r#"{"evalMode": "Hybrid"}"#).eval_mode, "NNUE");
        let own = read(r#"{"evalMode": "Positional"}"#);
        assert_eq!(own.eval_mode, "Positional");
        assert_eq!(read(&serde_json::to_string(&own).unwrap()).eval_mode, "Positional");
        assert_eq!(read(r#"{"evaluation": "Hybrid"}"#).eval_mode, "Hybrid");
    }

    #[test]
    fn a_wrong_value_costs_only_its_own_setting() {
        let (s, whole) = Settings::parse(r#"{"theme": "light", "threads": "many", "coords": false}"#);
        assert!(!whole && s.theme == "light" && !s.coords && s.threads == Settings::default().threads);
        assert!(Settings::parse(r#"{"theme": "light"}"#).1);
        let (s, whole) = Settings::parse("{\"theme\": \"li");
        assert!(!whole && s.theme == Settings::default().theme);
    }

    #[test]
    fn a_failed_save_leaves_the_old_file() {
        let dir = std::env::temp_dir().join(format!("rsbase-save-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let f = dir.join("game.pgn");
        write_atomic(&f, "one").unwrap();
        write_atomic(&f, "two").unwrap();
        assert_eq!(std::fs::read_to_string(&f).unwrap(), "two");
        assert!(write_atomic(&dir.join("missing").join("game.pgn"), "x").is_err());
        assert_eq!(std::fs::read_dir(&dir).unwrap().count(), 1);
        std::fs::remove_dir_all(&dir).unwrap();
    }

    fn saver(name: &str) -> (PathBuf, Arc<Saver>) {
        let dir = std::env::temp_dir().join(format!("rsbase-{name}-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        (dir.clone(), Saver::new(dir.join("store.json")))
    }

    #[test]
    fn changes_reach_the_file_without_a_flush() {
        let (dir, s) = saver("store-later");
        std::fs::write(&s.path, r#"{"other": "kept", "gone": "x"}"#).unwrap();
        for i in 0..500 { s.change("rs.current", Some(i.to_string())); }
        s.change("gone", None);
        let until = Instant::now() + Duration::from_secs(20);
        while read_store(&s.path).unwrap().get("rs.current").map(String::as_str) != Some("499") {
            assert!(Instant::now() < until, "the change was not written");
            std::thread::sleep(Duration::from_millis(20));
        }
        let m = read_store(&s.path).unwrap();
        assert!(m["other"] == "kept" && !m.contains_key("gone"));
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_failed_store_save_is_made_up_for() {
        let (dir, s) = saver("store-retry");
        std::fs::remove_dir_all(&dir).unwrap();
        s.change("a", Some("1".into()));
        s.change("b", Some("1".into()));
        assert!(!s.flush());
        s.change("a", Some("2".into()));
        std::fs::create_dir_all(&dir).unwrap();
        assert!(s.flush());
        let m = read_store(&s.path).unwrap();
        assert!(m["a"] == "2" && m["b"] == "1");
        std::fs::remove_dir_all(&dir).unwrap();
    }

    /// The other half of the next test: changes a large store until it is killed.
    #[test]
    #[ignore]
    fn store_writer_process() {
        let Some(p) = std::env::var_os("RSBASE_TEST_STORE") else { return };
        let s = Saver::new(p.into());
        let start = Instant::now();
        while start.elapsed() < Duration::from_secs(60) {
            s.change("time", Some(now_ms().to_string()));
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    fn now_ms() -> u128 { std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_millis() }

    /// RSBASE_TEST_KILLS sets the number of rounds; the default is short.
    #[test]
    fn a_killed_program_leaves_a_whole_store() {
        let dir = std::env::temp_dir().join(format!("rsbase-store-kill-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let p = dir.join("store.json");
        let big = Map::from([("rsbase.repertoire".to_string(), "e4 e5 ".repeat(300_000)), ("time".to_string(), "0".to_string())]);
        write_atomic(&p, &serde_json::to_string(&big).unwrap()).unwrap();
        let rounds: u64 = std::env::var("RSBASE_TEST_KILLS").ok().and_then(|v| v.parse().ok()).unwrap_or(5);
        let mut worst = 0;
        for i in 0..rounds {
            let mut c = std::process::Command::new(std::env::current_exe().unwrap())
                .args(["--ignored", "--exact", "settings::path_tests::store_writer_process"])
                .env("RSBASE_TEST_STORE", &p).stdout(std::process::Stdio::null()).spawn().unwrap();
            std::thread::sleep(Duration::from_millis(700 + i * 37 % 450));
            c.kill().unwrap();
            let killed = now_ms();
            c.wait().unwrap();
            let m: Map = serde_json::from_slice(&std::fs::read(&p).unwrap()).expect("store.json is damaged");
            assert_eq!(m["rsbase.repertoire"], big["rsbase.repertoire"]);
            worst = worst.max(killed.saturating_sub(m["time"].parse::<u128>().unwrap()));
        }
        println!("{rounds} kills, at most {worst} ms lost");
        if rounds >= 100 { assert!(worst < 1000, "{worst} ms lost"); }
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn paths_in_the_app_folder_are_saved_relative() {
        let dir = app_dir().unwrap();
        let eng = dir.join("engine").join("rsengine.exe").to_string_lossy().to_string();
        assert_eq!(path_to_stored(&eng), "@app/engine/rsengine.exe");
        assert_eq!(path_from_stored("@app/engine/rsengine.exe"), eng);
        assert_eq!(path_to_stored(""), "");
        let outside = if cfg!(windows) { "C:\\elsewhere\\sf.exe" } else { "/elsewhere/sf" };
        assert_eq!(path_to_stored(outside), outside);
        assert_eq!(path_from_stored(outside), outside);
        assert_eq!(path_from_stored("@app/../../etc/passwd"), dir.join("etc").join("passwd").to_string_lossy().to_string());
    }

    #[test]
    fn a_moved_folder_is_found_again() {
        let dir = app_dir().unwrap();
        let sub = dir.join("rsbase-path-test");
        std::fs::create_dir_all(&sub).unwrap();
        let f = sub.join("net.rsnnue");
        std::fs::write(&f, b"x").unwrap();
        let old = if cfg!(windows) { "C:\\Users\\someone\\Desktop\\rsBase\\rsbase-path-test\\net.rsnnue" } else { "/home/someone/rsBase/rsbase-path-test/net.rsnnue" };
        assert_eq!(path_from_stored(old), f.to_string_lossy().to_string());
        std::fs::remove_dir_all(&sub).unwrap();
    }
}

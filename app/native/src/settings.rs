//! Settings, stored as JSON in the app's data folder (Windows: %APPDATA%\dev.rsengine.rsbase).

use std::collections::BTreeMap;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Mutex;

use serde::{Deserialize, Serialize};

pub fn data_dir() -> PathBuf {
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

fn cores() -> u32 { std::thread::available_parallelism().map(|n| n.get() as u32).unwrap_or(2) }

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
    pub search_mode: String,
    pub eval_mode: String,
    pub multipv: u32,
    /// the analysis beside the board stops at this depth (0 = no limit)
    pub live_depth: u32,
    pub analysis_ms: u32,
    pub analysis_engine: String,
    pub analysis_verify: bool,
    pub deep_ms: u32,
    pub deep_lines: u32,
    pub notation_zoom: u32,
    pub show_clocks: bool,
    pub keys: BTreeMap<String, String>,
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
            search_mode: "AlphaBeta".into(),
            eval_mode: "Hybrid".into(),
            multipv: 3,
            live_depth: 0,
            analysis_ms: 1500,
            analysis_engine: "main".into(),
            analysis_verify: true,
            deep_ms: 300000,
            deep_lines: 3,
            notation_zoom: 100,
            show_clocks: true,
            keys: BTreeMap::new(),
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
        for p in s.paths_mut() { *p = path_from_stored(p); }
        // the app always analyses with alpha-beta search, whatever an old settings file says
        s.search_mode = "AlphaBeta".into();
        s.multipv = s.multipv.clamp(1, 5);
        s
    }
    /// The settings in `text`, and whether all of them could be read. A value of the wrong kind costs only its own
    /// setting.
    fn parse(text: &str) -> (Settings, bool) {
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
pub fn write_atomic(p: &std::path::Path, text: &str) -> std::io::Result<()> {
    use std::io::Write;
    let tmp = p.with_extension(format!("{}.tmp", std::process::id()));
    let done = std::fs::File::create(&tmp).and_then(|mut f| { f.write_all(text.as_bytes())?; f.sync_all() }).and_then(|_| std::fs::rename(&tmp, p));
    if done.is_err() { let _ = std::fs::remove_file(&tmp); }
    done
}

static UNREADABLE: AtomicBool = AtomicBool::new(false);
static SAVE_ERROR: Mutex<Option<String>> = Mutex::new(None);
/// The user has been told about the save error. A save that works again takes this back.
static SAVE_ERROR_TOLD: AtomicBool = AtomicBool::new(false);

/// Writes a file of rsBase itself. An error reaches the user through `take_notice`.
fn save_own(p: &std::path::Path, text: &str) {
    let r = write_atomic(p, text);
    if r.is_ok() { SAVE_ERROR_TOLD.store(false, Ordering::Relaxed); }
    if let Ok(mut e) = SAVE_ERROR.lock() { *e = r.err().map(|x| x.to_string()); }
}

/// Something the user has to know about the files of rsBase, once
pub fn take_notice() -> Option<String> {
    if UNREADABLE.swap(false, Ordering::Relaxed) { return Some(crate::i18n::t("Some settings could not be read and have their default value. The old file is kept as settings.json.broken.")); }
    let e = SAVE_ERROR.lock().ok()?.take()?;
    if SAVE_ERROR_TOLD.swap(true, Ordering::Relaxed) { return None; }
    Some(crate::i18n::tv("rsBase cannot save its data in {folder}: {message}", &[("folder", &data_dir().to_string_lossy()), ("message", &e)]))
}

type Map = BTreeMap<String, String>;

/// Small values that are stored besides the settings: last game, recent files and so on
#[derive(Default)]
pub struct Store { map: Map }
impl Store {
    fn path() -> PathBuf { data_dir().join("store.json") }
    /// None when there is no file. One that cannot be read is kept as store.json.broken, because the next change
    /// writes a new file.
    fn read() -> Option<Map> {
        let t = std::fs::read(Self::path()).ok()?;
        let m = serde_json::from_slice(&t).ok();
        if m.is_none() { let _ = std::fs::rename(Self::path(), Self::path().with_extension("json.broken")); }
        m
    }
    pub fn load() -> Store { Store { map: Self::read().unwrap_or_default() } }
    pub fn get(&self, k: &str) -> Option<&str> { self.map.get(k).map(|s| s.as_str()) }
    pub fn set(&mut self, k: &str, v: &str) {
        self.map.insert(k.to_string(), v.to_string());
        self.write(|m| { m.insert(k.to_string(), v.to_string()); });
    }
    pub fn remove(&mut self, k: &str) { if self.map.remove(k).is_some() { self.write(|m| { m.remove(k); }); } }
    pub fn keys(&self) -> Vec<String> { self.map.keys().cloned().collect() }
    /// Replaces every key of rsBase with the keys from a backup.
    pub fn replace_own(&mut self, keys: &Map) {
        self.map.retain(|k, _| !(k.starts_with("rs.") || k.starts_with("rsbase.")));
        for (k, v) in keys { self.map.insert(k.clone(), v.clone()); }
        let all = self.map.clone();
        self.write(|m| *m = all);
    }
    /// Makes one change in the file. A second window of rsBase may have written other keys since this one read the
    /// file, so the change goes into the file as it is now.
    fn write(&self, change: impl FnOnce(&mut Map)) {
        let mut m = Self::read().unwrap_or_else(|| self.map.clone());
        change(&mut m);
        if let Ok(t) = serde_json::to_string(&m) { save_own(&Self::path(), &t); }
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

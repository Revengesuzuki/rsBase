// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The Database view: the start page with its three groups (my analysed games, your databases, titled players'
//! games), opening a PGN file with the C++ core (rsdb), the list of games, selecting games (Ctrl/Shift+click) and
//! opening a game on the analysis board. The list can be sorted and filtered, only its visible rows are drawn, and
//! the rows are fetched page by page. The opening tree of the side panel, from the open database or the titled
//! players' games, is here too.

use std::collections::{BTreeSet, HashMap, HashSet};
use std::time::Instant;

use egui::{Color32, Key, Pos2, Rect, Vec2};

use super::{RsApp, View};
use crate::chess::pgn;
use crate::gfx;
use crate::i18n::{format_int, local_san, t, tn, tv};
use crate::rsdb::{DbEvent, Rsdb, State};
use crate::theme;
use crate::widgets::Kit;

/// The games of titled players that ship with rsBase (databases\…): over-the-board games from Lichess broadcasts in
/// which both players have a FIDE title (made with engine/tools/make_gmdb --titled; see databases/README.md)
pub const GM_FILE: &str = "rsBase_Titled_2020-02_2026-11.pgn";
pub const GM_GAMES: i64 = 286060;
const PAGE: usize = 200;
const ROW_H: f32 = 30.0;
const MARK_MAX: usize = 20000;
const LIB_KEY: &str = "rsbase.library";
const RECENT_KEY: &str = "rsbase.recent";

/// Columns: key, label, fixed width (0 = a share of the rest), share, right-aligned
type Col = (&'static str, &'static str, f32, f32, bool);
const COLS: [Col; 12] = [
    ("n", "#", 64.0, 0.0, true), ("White", "White", 0.0, 1.4, false), ("WhiteElo", "Elo", 60.0, 0.0, true),
    ("Black", "Black", 0.0, 1.4, false), ("BlackElo", "Elo", 60.0, 0.0, true), ("Result", "Result", 70.0, 0.0, false),
    ("ECO", "ECO", 56.0, 0.0, false), ("Event", "Event", 0.0, 1.6, false), ("Time", "Time control", 128.0, 0.0, false), ("Date", "Date", 110.0, 0.0, false), ("Medals", "Medals", 92.0, 0.0, false),
    ("Interest", "Interest", 84.0, 0.0, true),
];
const RESULTS: [&str; 4] = ["", "1-0", "0-1", "1/2-1/2"];

#[derive(Clone, Debug, Default)]
pub struct Row { gid: u32, n: u32, cells: [String; 12] }

impl DbState {
    /// for tests: filter for classical and rapid games, with the menu open
    /// The walk closes the drop-downs of the filter bar before the next stop
    pub fn shot_close_menus(&mut self) { self.speed_open = false; self.result_open = false; }
    pub fn shot_speed(&mut self) { self.mask.get_or_insert_with(Default::default).speeds = vec!["classical".into(), "rapid".into()]; self.speed_open = true; self.shot_filter = true; }
}

impl Row {
    pub(super) fn new(gid: u32, n: u32, cells: [String; 12]) -> Self { Row { gid, n, cells } }
    pub(super) fn gid(&self) -> u32 { self.gid }
    pub(super) fn n(&self) -> u32 { self.n }
    pub(super) fn white(&self) -> &str { &self.cells[0] }
    pub(super) fn black(&self) -> &str { &self.cells[2] }
    pub(super) fn medals(&self) -> &str { &self.cells[8] }
    pub(super) fn event(&self) -> &str { &self.cells[6] }
    pub(super) fn date(&self) -> &str { &self.cells[7] }
    pub(super) fn set_medals(&mut self, m: String) { self.cells[8] = m; }
    /// The text of a column
    pub(super) fn cell(&self, key: &str) -> String {
        match key {
            "n" => self.n.to_string(),
            "White" => self.cells[0].clone(), "WhiteElo" => self.cells[1].clone(),
            "Black" => self.cells[2].clone(), "BlackElo" => self.cells[3].clone(),
            "Result" => self.cells[4].clone(), "ECO" => self.cells[5].clone(), "Event" => self.cells[6].clone(), "Date" => self.cells[7].clone(),
            "Medals" => medal_short(&self.cells[8]),
            "Interest" => self.cells[11].clone(),
            "Time" => {
                let class = crate::pattern::SPEEDS.iter().find(|s| s.0 == self.cells[10]).map(|s| t(s.1)).unwrap_or_default();
                match (self.cells[9].is_empty(), class.is_empty()) { (false, false) => format!("{} {class}", self.cells[9]), (false, true) => self.cells[9].clone(), _ => class }
            }
            _ => String::new(),
        }
    }
}

/// A request that waits for its reply
#[derive(Clone, Debug)]
#[allow(dead_code)] // some fields are only there for the Debug output of a request that got stuck
enum Req { MkBook(String), Open(String, &'static str, Instant), Filter(u64), Sort, Rows(usize, u64), Game(usize, u32), SaveAs(String), SaveHere, Rescue(String, u64), Backups, Restore, Recover, Quiet, Tree(String), Players, Events, Openings, Event(String), Pick(u64), Undelete, Medals(usize), Dups(bool), Names, Rename, RepScan(crate::chess::position::Color, String), Export, MineExport, FileCount, Report(String), Style(String), TreeAsk, GameAt(i64, u32), Similar(i32, bool), OpenRep(String, String), Prep(String, bool, u32, bool), Put(PutGame), OpenText(String, bool, Instant), Job(JobReq), CbImport(String), Query(String) }

/// A game on its way into the database: whether it is a new one there, its text, and the game that was on the board
/// (DbState::board_no). Another one can be there when the answer comes.
#[derive(Clone, Debug)]
struct PutGame { new: bool, text: String, board: u64 }

/// The results of engine games that go back to their dialog when the user keeps the open list
pub enum WantBack { Match((String, String)), Table(super::matches::TourTable), Playout(super::playout::PlayoutResults) }

/// What the core answers when the open file no longer has the size and time it was read with
const CHANGED_OUTSIDE: &str = "Another program changed this file";

/// Requests made by the jobs of the Tools menu (batch analysis, engine conformity)
#[derive(Clone, Copy, Debug)]
pub enum JobReq { Rows, Game, Put }

#[derive(Default)]
pub struct DbState {
    pub be: Rsdb,
    pub at_home: bool,
    pub kind: &'static str,
    pub(super) path: String,
    title: String,
    pub total: usize,
    pub view: usize,
    pub rows: HashMap<usize, Row>,
    pages: HashSet<usize>,
    pub token: u64,
    pub(super) sort: (&'static str, i32),
    /// games changed in the core's memory that are not in the file yet; the core reports the number
    pub unsaved: u64,
    /// the changes could not be written and the "Unsaved changes" dialog asks what to do: "open" (another database
    /// waits in want_open, want_text or want_cb) or "quit"
    unsaved_ask: Option<&'static str>,
    /// what to go on with when the changes are in the file: "open", "quit" or "stay"
    after_save: Option<&'static str>,
    /// a list without a file: it can be had again as it was, as the games of a broadcast round can
    list_again: bool,
    /// a list without a file that was saved or given up: how many changes it had then
    list_kept: Option<u64>,
    /// the file that such a list is being written to
    list_file: Option<String>,
    /// where the games of a list that waits in want_text come from, for when it is not opened after all
    pub(super) want_back: Option<WantBack>,
    /// when the open file was last read again because another program had changed it, and until when to wait before that
    /// is done once more
    reread: Option<Instant>,
    reread_wait: Option<Instant>,
    /// the file that already has a backup from this session: one before the first change is enough
    backed_up: String,
    /// games to store in "My analysed games" or "Games against the engine" once the changes to that open list are in its
    /// file (list, text, id)
    pub(super) mine_after: Vec<(&'static str, String, String)>,
    /// the window may close: nothing is unsaved, or the user chose not to save
    pub allow_close: bool,
    /// the Backups dialog
    pub backups: Option<super::tools::Backups>,
    pub selected: Option<usize>,
    pub marked: BTreeSet<usize>,
    pub search: String,
    last_search: String,
    /// the typed terms in use, the message about a term that cannot be read, and the help list with the row that the
    /// arrow keys have reached (terms.rs)
    pub typed: crate::query::Typed,
    pub term_err: Option<String>,
    pub term_help: Option<Option<usize>>,
    pub result: usize,
    result_open: bool,
    /// the menu of time controls; the number of games with a medal (the Medals column appears only when there are
    /// some)
    speed_open: bool,
    shot_filter: bool,
    pub medal_games: usize,
    status: String,
    /// the status line shows how far a search or a report is, and goes when that has ended
    status_busy: bool,
    pub tree_ready: bool,
    /// positions and milliseconds of the last tree the core built, and when it was last asked for the tree
    tree_info: (u64, u64),
    tree_asked: Option<Instant>,
    reqs: HashMap<u64, Req>,
    /// the game on the board came from this list: (index in the view, game id)
    pub cur: Option<(usize, u32)>,
    /// counts the games that came to the board, see RsApp::forget_searches
    pub(super) board_no: u64,
    /// number of games in "My analysed games" and in "Games against the engine", read when the start page is drawn
    pub mine_count: Option<(usize, usize)>,
    /// "My analysed games" or "Games against the engine" is open and has changed, so it must be read again
    pub reopen_mine: bool,
    /// open this game of the view when its rows have arrived (F10 / F11 beyond the rows fetched so far)
    open_after_rows: Option<usize>,
    /// a database to open when the core has started
    want_open: Option<(String, &'static str)>,
    /// a ChessBase database to import when the core has started, and the import that is running or just finished
    want_cb: Option<String>,
    pub cb: Option<super::cbimport::CbState>,
    /// the question for the password of a .cbz archive, and the password for the import that is queued
    pub cbz: Option<super::cbimport::CbzAsk>,
    pub want_cb_pw: String,
    /// the update of the titled players' games (tdupdate.rs)
    pub td: super::tdupdate::TdState,
    scroll_to: Option<usize>,
    focus_list: bool,
    open_t0: Option<Instant>,
    /// for tests: open the titled players' games
    pub shot_gm: bool,
    /// the list of players or tournaments instead of the games
    pub index: Option<&'static str>,
    player_sort: &'static str,
    event_sort: &'static str,
    opening_sort: &'static str,
    players: Vec<PRow>,
    events: Vec<ERow>,
    openings: Vec<ORow>,
    index_total: usize,
    /// the core has answered for `index`; until then the list is not empty, it is not here yet
    index_ready: bool,
    /// the search mask (Ctrl+F): game data, material, pawns and pieces, annotations, and the position on the analysis
    /// board
    pub mask: Option<crate::pattern::Mask>,
    pub pattern: Option<crate::pattern::Pattern>,
    pub mq: Option<crate::pattern::MoveQuery>,
    pub pos_filter: Option<String>,
    pub form: Option<super::mask::MaskForm>,
    /// the search in all databases
    pub all: Option<super::allsearch::AllSearch>,
    /// report how many games the mask found when the core answers
    pub toast_found: bool,
    /// for tests
    pub shot_index: Option<&'static str>,
    pub shot_pick: bool,
    pub shot_mask: Option<(usize, bool)>,
    pub shot_mask_apply: bool,
    pub shot_xt: bool,
    /// the row of the context menu, the job over the selected games, the games deleted last (Ctrl+Z), the medals
    /// dialog
    pub menu_row: Option<usize>,
    pub job: Option<super::rowmenu::PickJob>,
    pub last_deleted: Vec<u32>,
    /// while Ctrl+Z runs: the requests without an answer, and the games that are back
    pub restoring: (usize, usize),
    pub medals: Option<super::rowmenu::MedalsDlg>,
    pub copy_text: Option<String>,
    /// games without a file that wait to be opened: (title, PGN text, they can be had again)
    pub want_text: Option<(String, String, bool)>,
    pub shot_row: Option<&'static str>,
    /// the dialogs of the Tools menu; the number of games in the clip database (None: not counted yet)
    pub confirm: Option<super::tools::Confirm>,
    pub copy_to: Option<super::tools::CopyTo>,
    /// Tools → Player name spellings
    pub names: Option<super::names::NamesDlg>,
    pub shot_names_apply: bool,
    pub shot_repscan: bool,
    /// 1: the question, 2: the result
    pub shot_build: u8,
    /// Repertoire → Build…: the question with the last choice, the work, and what came out
    pub build_ask: Option<super::repbuild::Ask>,
    pub build_last: super::repbuild::Ask,
    pub build_job: Option<super::repbuild::Job>,
    pub built: Option<super::repbuild::Built>,
    /// Repertoire → Scan a database: the scan that is running outside the open database, and the result
    pub rs_job: Option<super::repscan::RepScanJob>,
    pub repscan: Option<super::repscan::RepScan>,
    /// the games to scan, as chosen in the dialog the last time
    pub rs_from: super::repscan::From,
    /// "My games": show the opponents' moves instead of the user's own
    pub rs_mine_opp: bool,
    pub clip_count: Option<usize>,
    clip_asked: bool,
    /// the player dossier: first the question, then the report
    pub dossier_ask: Option<super::dossier::DossierAsk>,
    pub dossier: Option<super::dossier::Dossier>,
    /// the preparation for an opponent: the question, the report, and the last name and colour (white)
    pub prep_ask: Option<super::prep::PrepAsk>,
    pub prep: Option<super::prep::Prep>,
    pub prep_last: Option<(String, bool)>,
    pub shot_tool: Option<&'static str>,
    /// Tools: similar positions (the question and the result), the opening report with its job on the titled players'
    /// games, and the box "Reading the games…" while the core counts
    pub similar_ask: Option<super::similar::SimilarAsk>,
    pub similar: Option<super::similar::SimilarResult>,
    pub openrep: Option<super::openrep::OpenRep>,
    pub or_job: Option<super::openrep::OrJob>,
    pub wait: Option<(String, String)>,
    pub shot_orgm: bool,
}

impl DbState { pub fn title_text(&self) -> &str { &self.title } }

fn is_report(r: &Req) -> bool { matches!(r, Req::Similar(..) | Req::OpenRep(..) | Req::Prep(..) | Req::RepScan(..)) }

#[derive(Clone, Debug)]
struct PRow { name: String, n: u64, w: u64, b: u64, score: f64, known: u64, elo: u64, first: u64, last: u64 }
#[derive(Clone, Debug)]
struct ERow { name: String, site: String, first: u64, last: u64, n: u64, players: u64 }
/// An ECO code of the opening index; `res` counts the games won by White, drawn and won by Black
#[derive(Clone, Debug)]
struct ORow { eco: String, name: String, n: u64, res: [u64; 3], elo: u64, first: u64, last: u64 }
const INDEX_LIMIT: usize = 3000;


/// Where the opening tree gets its games: from the open database, or from a second rsdb process with the titled
/// players' games
#[derive(Default)]
pub struct TreeState {
    pub gm: Rsdb,
    gm_open: bool,
    gm_ready: bool,
    gm_failed: bool,
    gm_req: Option<u64>,
    /// the amateur games of Lichess that the user downloaded (amateur.rs)
    pub am: super::amateur::AmState,
    /// for each source and position (FEN): the moves and the number of games
    cache: HashMap<(Src, String), Option<(Vec<TreeMove>, u32)>>,
    /// Each source has a core of its own, and their request numbers can be the same.
    waiting: HashMap<(Src, u64), String>,
    /// The source the user chose; None until then. The titled players' games come first, also when a database is open.
    pub src: Option<Src>,
}

const SRC_KEY: &str = "rs.treeSource";

/// Where the opening tree gets its games from
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum Src {
    /// the open database
    Db,
    /// the titled players' games
    #[default]
    Gm,
    /// amateur games of Lichess
    Am,
}

impl TreeState {
    pub fn gm_failed(&self) -> bool { self.gm_failed }
    pub fn gm_is_open(&self) -> bool { self.gm_open }
    pub fn gm_is_ready(&self) -> bool { self.gm_ready }
    /// Drops what a source answered so far, because its games change.
    pub(super) fn forget(&mut self, src: Src) {
        self.cache.retain(|k, _| k.0 != src);
        self.waiting.retain(|k, _| k.0 != src);
    }
}

#[derive(Clone, Debug)]
pub struct TreeMove { pub(super) uci: String, san: String, pub(super) n: u64, w: u64, d: u64, b: u64, elo: u64 }

#[cfg(test)]
pub(super) fn tree_move(uci: &str, n: u64) -> TreeMove { TreeMove { uci: uci.into(), san: String::new(), n, w: 0, d: 0, b: 0, elo: 0 } }

fn base_name(p: &str) -> String { p.rsplit(['\\', '/']).next().unwrap_or(p).to_string() }

/// The Site tag for a narrow column. Lichess writes the address of the broadcast there; the host says enough.
fn place_text(site: &str) -> &str {
    match site.strip_prefix("https://").or_else(|| site.strip_prefix("http://")) { Some(rest) => rest.split('/').next().unwrap_or(rest), None => site }
}

impl RsApp {
    // ------------------------------------------------------------------ the C++ core

    pub(super) fn engine_path_for_db(&self) -> Option<String> {
        // the engine that ships with rsBase first: the one chosen in the settings may be another engine or be gone
        crate::engine::default_engine_path().or_else(|| (!self.s.engine_path.is_empty()).then(|| self.s.engine_path.clone()))
    }

    /// Opens the titled players' games that ship with rsBase.
    pub(super) fn db_open_gm(&mut self, ctx: &egui::Context) {
        self.gm_make_writable();
        match self.gm_db_path() {
            Some(p) if !std::path::Path::new(&p).is_file() => self.show_toast(&tv("The file with the titled players' games is missing: {path}. Unpack or install rsBase again to get it back.", &[("path", &p)]), true),
            Some(p) => self.db_open(ctx, &p, "gm"),
            None => self.show_toast(&t("The titled players' games need the rsengine database core"), true),
        }
    }

    /// rsBase can run from a place it must not write to: a .dmg, the read-only copy that macOS makes of a downloaded
    /// app, /usr, Program Files. The titled players' games then move to the data folder, so that they can be
    /// updated and edited. The same for every .app, where a changed file would break its signature.
    pub(super) fn gm_make_writable(&mut self) {
        let Some(p) = self.gm_db_path() else { return };
        let Some(dir) = std::path::Path::new(&p).parent() else { return };
        if !p.contains(".app/Contents/") {
            let probe = dir.join(format!(".rsbase-{}", std::process::id()));
            if std::fs::File::create(&probe).is_ok() { let _ = std::fs::remove_file(&probe); return; }
        }
        let own = crate::settings::data_dir().join("databases");
        if std::fs::create_dir_all(&own).is_err() { return; }
        let _ = std::fs::copy(format!("{p}.rsupdate"), own.join(format!("{GM_FILE}.rsupdate")));
        let part = own.join(format!("{GM_FILE}.part"));
        if std::fs::copy(&p, &part).is_err() || std::fs::rename(&part, own.join(GM_FILE)).is_err() { let _ = std::fs::remove_file(&part); return; }
        self.gm_release();
    }

    pub(super) fn gm_db_path(&self) -> Option<String> {
        // the user's own copy, see gm_make_writable
        let own = crate::settings::data_dir().join("databases").join(GM_FILE);
        if own.is_file() { return Some(own.to_string_lossy().to_string()); }
        if let Some(p) = crate::engine::included_database_path(GM_FILE) { return Some(p); }
        // portable layout: from rsBase\engine\rsengine.exe to rsBase\databases\…
        let eng = self.engine_path_for_db()?;
        let p = std::path::Path::new(&eng).parent()?.parent()?.join("databases").join(GM_FILE);
        Some(p.to_string_lossy().to_string())
    }

    /// Starts the database core if needed. Returns false if it cannot run.
    pub(super) fn db_backend(&mut self, ctx: &egui::Context) -> bool {
        match self.db.be.state {
            State::Ready | State::Starting => true,
            _ => {
                let Some(path) = self.engine_path_for_db() else { return false };
                let c = ctx.clone();
                self.db.be.start(&path, move || c.request_repaint())
            }
        }
    }

    fn library(&self) -> Vec<String> {
        let parse = |k: &str| -> Option<Vec<String>> { serde_json::from_str::<Vec<String>>(self.store.get(k)?).ok() };
        match parse(LIB_KEY) {
            Some(v) => v.into_iter().take(200).collect(),
            None => parse(RECENT_KEY).unwrap_or_default().into_iter().filter(|p| !p.contains("rsBase_Masters_") && !p.contains("rsBase_Grandmasters_") && !p.contains("rsBase_Titled_")).take(200).collect(),
        }
    }
    fn set_library(&mut self, v: &[String]) { self.store.set(LIB_KEY, &serde_json::to_string(v).unwrap_or_else(|_| "[]".into())); }
    fn add_library(&mut self, p: &str) {
        let mut l = self.library();
        if !l.iter().any(|x| x == p) { l.insert(0, p.to_string()); l.truncate(200); }
        self.set_library(&l);
        let mut r: Vec<String> = serde_json::from_str(self.store.get(RECENT_KEY).unwrap_or("[]")).unwrap_or_default();
        r.retain(|x| x != p);
        r.insert(0, p.to_string());
        r.truncate(8);
        self.store.set(RECENT_KEY, &serde_json::to_string(&r).unwrap_or_default());
    }
    fn remove_library(&mut self, p: &str) { let mut l = self.library(); l.retain(|x| x != p); self.set_library(&l); }
    pub(super) fn library_files(&self) -> Vec<String> { self.library() }
    pub(super) fn db_add_library(&mut self, p: &str) { self.add_library(p); }
    pub(super) fn recent_files(&self) -> Vec<String> { serde_json::from_str(self.store.get(RECENT_KEY).unwrap_or("[]")).unwrap_or_default() }
    pub(super) fn db_path(&self) -> String { self.db.path.clone() }
    /// Queues the import of a ChessBase database (cbimport.rs); it is sent when the core is running.
    pub(super) fn db_cb_queue(&mut self, ctx: &egui::Context, src: &str) -> bool {
        if !self.db_backend(ctx) { return false; }
        self.db.want_cb = Some(src.to_string());
        true
    }
    /// Ends the import that is running. False when it was not sent to the core yet; then it is simply dropped.
    pub(super) fn db_cb_stop(&mut self) -> bool {
        (self.db.want_cb, self.db.want_cb_pw) = (None, String::new());
        let id = self.db.reqs.iter().find(|(_, r)| matches!(r, Req::CbImport(_))).map(|(&id, _)| id);
        if let Some(id) = id { self.db.be.stop_request(id); }
        id.is_some()
    }
    /// Opens a database when the core is running. For menus, which have no context at hand.
    pub(super) fn db_open_pending(&mut self, path: &str, kind: &'static str) { self.db.want_open = Some((path.to_string(), kind)); self.db.status = t("Opening…"); }
    pub(super) fn db_dups_request(&mut self, remove: bool) -> bool { self.db_request("dups", &[if remove { "remove" } else { "count" }.to_string()], Req::Dups(remove)) }
    pub(super) fn db_names_request(&mut self) -> bool { self.db_request("names", &["2000".to_string()], Req::Names) }
    /// The spellings of many players, one line per player: the name to keep, then the names it replaces (tabs between).
    /// All of them go in one request, since the core reads the games once for each.
    pub(super) fn db_rename_request(&mut self, lines: &str) -> bool {
        super::repscan::send_chunks(&mut self.db.be, lines) && self.db_request("renameall", &[], Req::Rename)
    }
    /// Tags the games that have no ECO code. The table of openings goes along, without the names.
    pub(super) fn db_ecofill_request(&mut self) -> bool {
        let table: String = crate::eco::table_lines().map(|(code, moves)| format!("{code}\t{moves}\n")).collect();
        super::repscan::send_chunks(&mut self.db.be, &table) && self.db_request("ecofill", &[], Req::Rename)
    }
    pub(super) fn db_repscan_request(&mut self, c: crate::chess::position::Color, source: String) -> bool {
        self.db_request("repscan", &super::repscan::scan_args(c), Req::RepScan(c, source))
    }
    pub(super) fn db_event_request(&mut self, ev: String, date: String) { self.db_request("event", &[ev], Req::Event(date)); }
    /// Writes the first `n` games of the list to a file for the puzzle search (training.rs).
    pub(super) fn db_export_for_mine(&mut self, path: &str, n: usize) -> bool { self.db_request("export", &[path.to_string(), n.to_string()], Req::MineExport) }
    /// Writes an opening book of the games in the list. A long list takes seconds, and the line under the list counts.
    pub(super) fn db_mkbook(&mut self, path: &str, plies: u32, times: u32, side: &str) { self.db_request("mkbook", &[path.into(), plies.to_string(), times.to_string(), side.into()], Req::MkBook(path.into())); }

    pub(super) fn db_export_request(&mut self, path: String) { self.db_request("export", &[path], Req::Export); }
    pub(super) fn db_report_request(&mut self, name: String) { if !self.db_request("report", &[name.clone()], Req::Report(name)) { self.show_toast(&t("The database core closed; reopen the database"), true); } }
    pub(super) fn db_prep_request(&mut self, args: [String; 3], years: u32, empty_rep: bool) -> bool {
        let req = Req::Prep(args[1].clone(), args[0] == "w", years, empty_rep);
        self.db_request("prep", &args, req)
    }
    pub(super) fn db_style_request(&mut self, name: String) { self.db_request("style", &[name.clone()], Req::Style(name)); }
    /// Asks the core for positions similar to `fen`.
    pub(super) fn db_similar_request(&mut self, fen: String, min: i32, mat: bool) -> bool {
        self.db_request("similar", &[fen, min.to_string(), if mat { "1" } else { "0" }.to_string(), super::similar::MAX_ROWS.to_string()], Req::Similar(min, mat))
    }
    pub(super) fn db_openrep_request(&mut self, fen: String, sub: String) -> bool { self.db_request("openrep", &[fen.clone()], Req::OpenRep(fen, sub)) }
    pub(super) fn db_open_gid(&mut self, gid: u32, ply: i64) { self.db_request("game", &[gid.to_string()], Req::GameAt(ply, gid)); }

    /// Opens a database file (kind: user, gm, mine).
    pub(super) fn db_open(&mut self, ctx: &egui::Context, path: &str, kind: &'static str) {
        // the open database stays when the file cannot be read; the entry in the list too, as its drive may only be away
        if let Some(why) = crate::i18n::why_unreadable(std::path::Path::new(path)) { self.show_toast(&tv("Could not open: {message}", &[("message", &why)]), true); return; }
        if !self.db_backend(ctx) { self.show_toast(&t("Database files need the rsengine database core"), true); return; }
        self.db.want_open = Some((path.to_string(), kind));
        self.db.status = t("Opening…");
        self.db_pump(ctx);
    }

    /// The file dialog for a PGN file or a database of ChessBase or Scid
    pub(super) fn db_pick_database(&mut self, ctx: &egui::Context) { self.db_pick_file(ctx); }

    fn db_pick_file(&mut self, ctx: &egui::Context) {
        let all: Vec<String> = ["pgn"].iter().chain(&super::cbimport::FOREIGN).flat_map(|x| [x.to_string(), x.to_uppercase()]).collect();
        if let Some(p) = rfd::FileDialog::new().add_filter(t("Chess databases"), &all).add_filter("PGN", &all[..10]).add_filter("ChessBase", &all[10..18]).add_filter("Scid", &all[18..24]).add_filter("EPD", &all[24..]).pick_file() {
            let s = p.to_string_lossy().to_string();
            if super::cbimport::is_foreign(&s) { self.cb_import(ctx, &s); } else { self.db_open(ctx, &s, "user"); }
        }
    }

    fn filter_args(&self) -> Vec<String> {
        let mut a = vec![];
        let q = &self.db.typed.plain;
        let result = self.mask_in_use().1;
        if !q.is_empty() { a.push(format!("q={q}")); }
        if result > 0 { a.push(format!("res={}", RESULTS[result])); }
        a.extend(self.mask_args());
        a
    }

    pub(super) fn db_pick_request(&mut self, cmd: &str, args: &[String], tok: u64) -> bool { self.db_request(cmd, args, Req::Pick(tok)) }
    pub(super) fn db_undelete_request(&mut self, gids: String) -> bool { self.db_request("undelete", &[gids], Req::Undelete) }

    /// Changes are kept for every database that is a file, the titled players' games included. Lists that exist only in
    /// memory (downloads, pasted text) can be saved under a name.
    pub(super) fn db_can_save(&self) -> bool { !self.db.path.is_empty() }
    pub(super) fn db_unsaved(&self) -> u64 { if self.db_can_save() { self.db.unsaved } else { 0 } }

    /// The core is about to go while changes may not be in the file: keeps its journal, see Rsdb::abandon.
    pub(super) fn db_leave(&mut self) { if self.db_unsaved() > 0 || self.db_saving() { self.db.be.abandon(); } }

    /// Is a job, a report or a dialog there that knows games of the open list by their numbers?
    pub(super) fn db_numbers_in_use(&self) -> bool {
        let d = &self.db;
        self.jobs.run.is_some() || self.md.tr.er.is_some() || d.job.is_some() || d.wait.is_some() || d.similar.is_some() || d.dossier.is_some()
            || d.openrep.is_some() || d.medals.is_some() || d.copy_to.is_some() || d.confirm.is_some()
    }

    /// The core has another list open. What knew the games by their numbers ends.
    fn db_numbers_gone(&mut self) {
        self.job_other_list();
        self.unlink_games();
        self.md.tr.er = None;
        let d = &mut self.db;
        (d.similar, d.dossier, d.medals, d.copy_to) = (None, None, None, None);
        d.openrep.take_if(|r| r.src == Src::Db);
        d.last_deleted.clear();
    }

    /// Is the open list one that has no file and would be lost with games or changes that are nowhere else?
    pub(super) fn db_list_at_risk(&self) -> bool {
        self.db_in_memory() && match self.db.list_kept { Some(n) => self.db.unsaved != n, None => !self.db.list_again || self.db.unsaved > 0 }
    }

    pub(super) fn db_saving(&self) -> bool { self.db.reqs.values().any(|r| matches!(r, Req::SaveHere)) }

    /// There is no button for saving changes. The core notes each one in its journal at once, so a change survives a
    /// crash, and the file itself is written when the user leaves the database: on the way to the list of databases,
    /// before another one opens and when the window closes. Until then Ctrl+Z can bring deleted games back.
    pub(super) fn db_flush(&mut self, why: &'static str) {
        // a window that closes goes first, whatever else was waiting for the same save
        if self.db.after_save != Some("quit") { self.db.after_save = Some(why); }
        if !self.db_saving() { self.db_save_here(); }
    }

    /// Writes the open database back to its file. With the setting on, the core first keeps the present file as a
    /// dated backup, once per session and file: the last five, or two when the files are large.
    pub(super) fn db_save_here(&mut self) -> bool {
        let len = std::fs::metadata(&self.db.path).map(|m| m.len()).unwrap_or(0);
        let mut args = vec![self.db.path.clone()];
        if self.s.db_backups && self.db.backed_up != self.db.path { args.extend(["backup".to_string(), if len >= 1 << 30 || self.db.kind == "gm" { "2" } else { "5" }.to_string()]); }
        // the opening tree has a process of its own that reads this file; Windows replaces no file that is in use
        if self.db.kind == "gm" { self.gm_release(); }
        if self.db.kind == "am" { self.am_release(); }
        let path = self.db.path.clone();
        self.all_release(&path);
        let ok = self.db_request("save", &args, Req::SaveHere);
        if !ok { self.db.after_save = None; self.show_toast(&t("The database core closed; reopen the database"), true); }
        ok
    }

    /// The changes could not be written: asks whether to try again or to go on without them.
    fn db_ask_unsaved(&mut self, why: &'static str) {
        self.db.unsaved_ask = Some(why);
        self.db.confirm = Some(super::tools::Confirm {
            key: "unsaved",
            title: t("Unsaved changes"),
            text: tv("“{name}” has changes that are not in its file yet. Save them now?", &[("name", self.db.title_text())]),
            ok: t("Save"),
            alt: Some(t("Don’t save")),
        });
    }

    /// The open list has no file: asks whether to save it as one before it goes. `why` as in db_ask_unsaved.
    pub(super) fn db_ask_list(&mut self, why: &'static str) {
        self.db.unsaved_ask = Some(why);
        self.db.confirm = Some(super::tools::Confirm {
            key: "listfile",
            title: t("Games without a file"),
            text: tv("“{name}” ({count}) is not saved in a file and will be lost. Save it as a PGN file first?", &[("name", self.db.title_text()), ("count", &tn("{n} game", "{n} games", self.db.total as i64, &[]))]),
            ok: t("Save as…"),
            alt: Some(t("Don’t save")),
        });
    }

    /// The answer from that dialog: 1 = save as a file, 2 = give the list up, 0 = cancel.
    pub(super) fn db_list_answer(&mut self, answer: u8, ctx: &egui::Context) {
        let why = self.db.unsaved_ask.unwrap_or("stay");
        if answer == 1 {
            // without a file name everything stays as it is
            match rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(self.db_file_name()).save_file() {
                Some(p) => { self.db.unsaved_ask = None; self.db_save_list(p.to_string_lossy().to_string(), why); return; }
                None => { self.db_unsaved_answer(0, ctx); return; }
            }
        }
        self.db_unsaved_answer(answer, ctx);
        if answer == 2 { self.db.list_kept = Some(self.db.unsaved); }
    }

    /// Writes a list without a file to one. The list is that database from then on.
    pub(super) fn db_save_list(&mut self, path: String, why: &'static str) {
        if !self.db_request("save", &[path.clone()], Req::SaveHere) { self.show_toast(&t("The database core closed; reopen the database"), true); return; }
        self.db.list_file = Some(path);
        self.db.after_save = Some(why);
    }

    /// The name that "Save as…" offers
    pub(super) fn db_file_name(&self) -> String {
        if self.db.kind == "user" { base_name(&self.db.path) } else if self.db.title.to_lowercase().ends_with(".pgn") { self.db.title.clone() } else { format!("{}.pgn", self.db.title) }
    }

    /// The file of the open database is no longer the one that was read, so the core refuses to read or change games by
    /// their places in it. Games changed here go into a file of their own, and the database is read again.
    fn db_file_changed(&mut self) {
        if self.db.path.is_empty() { return; }
        self.job_finish();   // it goes by the numbers of the old games
        let name = self.db.title_text().to_string();
        self.show_toast(&tv("The file of “{name}” was changed by another program. rsBase has read it again.", &[("name", &name)]), true);
        let n = self.db_unsaved();
        if n > 0 {
            let p = std::path::Path::new(&self.db.path);
            let stem = p.file_stem().map(|x| x.to_string_lossy().to_string()).unwrap_or_default();
            let file = (1..1000).map(|k| p.with_file_name(if k == 1 { format!("{stem} (changed).pgn") } else { format!("{stem} (changed {k}).pgn") })).find(|f| !f.exists());
            let file = file.map(|f| f.to_string_lossy().to_string()).unwrap_or_default();
            self.db_request("rescue", &[file.clone()], Req::Rescue(file, n));
        }
        self.db.unsaved = 0;
        self.db.after_save = None;
        if self.db.want_open.is_some() || self.db.want_text.is_some() || self.db.want_cb.is_some() { return; }
        // a file that a program keeps writing to is read again every few seconds at most
        let now = Instant::now();
        self.db.reread_wait = self.db.reread.map(|x| x + std::time::Duration::from_secs(5)).filter(|x| *x > now);
        self.db.reread = Some(self.db.reread_wait.unwrap_or(now));
        self.db.want_open = Some((self.db.path.clone(), self.db.kind));
    }

    /// The answer from that dialog: 1 = save, 2 = do not save, 0 = cancel (stay with this database).
    pub(super) fn db_unsaved_answer(&mut self, answer: u8, ctx: &egui::Context) {
        let why = self.db.unsaved_ask.take();
        match answer {
            1 => self.db_flush(why.unwrap_or("stay")),
            2 => {
                // the core drops the changes itself when it opens the next file or is told to quit
                self.db.unsaved = 0;
                if why == Some("quit") { self.db.allow_close = true; ctx.send_viewport_cmd(egui::ViewportCommand::Close); }
            }
            _ => {
                self.db.want_open = None; self.db.want_text = None; self.db.want_cb = None; self.db.status.clear();
                self.jobs.round_ask = 0;
                match self.db.want_back.take() {
                    Some(WantBack::Match(x)) => self.md.results_pgn = Some(x),
                    Some(WantBack::Table(x)) => self.md.table = Some(x),
                    Some(WantBack::Playout(x)) => self.md.po_results = Some(x),
                    None => {}
                }
                if self.db.tree_ready { self.tree_status(); }
            }
        }
    }

    /// Called every frame: a window that is asked to close stays open until the changes are in the file.
    pub(super) fn db_guard_close(&mut self, ctx: &egui::Context) {
        if !ctx.input(|i| i.viewport().close_requested()) || self.db.allow_close || (self.db_unsaved() == 0 && !self.db_saving() && !self.db_list_at_risk()) { return; }
        // a screenshot run closes the window by itself and has nobody to answer the question
        if std::env::var_os("RSBASE_SHOTS").is_some() { return; }
        ctx.send_viewport_cmd(egui::ViewportCommand::CancelClose);
        if self.db_list_at_risk() { if self.db.unsaved_ask.is_none() && !self.db_saving() { self.db_ask_list("quit"); } return; }
        if self.db.unsaved_ask.is_none() && self.db.after_save != Some("quit") {
            self.db_flush("quit");
            self.show_toast(&t("Saving the changes…"), false);
        }
    }

    /// The window closes when the changes are saved, or a question about them is open.
    pub(super) fn db_closing(&self) -> bool { self.db.after_save == Some("quit") || self.db.unsaved_ask.is_some() || self.db.allow_close }

    pub(super) fn db_backups_request(&mut self) { if !self.db_request("backups", &[], Req::Backups) { self.show_toast(&t("The database core closed; reopen the database"), true); } }
    pub(super) fn db_restore_request(&mut self, stamp: String) { if !self.db_request("restore", &[stamp], Req::Restore) { self.show_toast(&t("The database core closed; reopen the database"), true); } }

    /// After the core wrote or replaced the file: the list is read again. `total` is the number of games now.
    fn db_file_replaced(&mut self, total: usize) {
        self.db.unsaved = 0;
        self.db.total = total;
        self.db.tree_ready = false;
        self.db.last_deleted.clear();
        self.db_apply_filter();
    }
    pub(super) fn db_medals_request(&mut self, row: usize, gid: u32, keys: String) { self.db_request("medals", &[gid.to_string(), keys], Req::Medals(row)); }
    pub(super) fn db_open_row(&mut self, i: usize) { self.db.selected = Some(i); self.db_open_at(i); }

    fn db_request(&mut self, cmd: &str, args: &[String], req: Req) -> bool {
        let refs: Vec<&str> = args.iter().map(|s| s.as_str()).collect();
        match self.db.be.request(cmd, &refs) { Some(id) => { self.db.reqs.insert(id, req); true } None => false }
    }

    /// Gives up the requests that a new one makes pointless, so that it does not wait behind them
    fn db_cancel(&mut self, old: impl Fn(&Req) -> bool) -> bool {
        let ids: Vec<u64> = self.db.reqs.iter().filter(|(_, r)| old(r)).map(|(&id, _)| id).collect();
        for id in &ids { self.db.reqs.remove(id); self.db.be.cancel(*id); }
        !ids.is_empty()
    }

    /// Whether a database is being opened, and giving that up. The core has none open afterwards.
    fn db_is_opening(&self) -> bool { self.db.want_open.is_some() || self.db.reqs.values().any(|r| matches!(r, Req::Open(..))) }
    fn db_cancel_open(&mut self) {
        self.db.want_open = None;
        if self.db_cancel(|r| matches!(r, Req::Open(..))) { self.db.total = 0; self.db.view = 0; self.db.path.clear(); self.db.kind = ""; self.db.tree_ready = false; }
        self.db.status.clear();
    }

    /// The file of the open list is gone: the start page takes the place of the list.
    pub(super) fn db_forget_open(&mut self) {
        self.unlink_games();
        self.tree.forget(Src::Db);
        self.db.total = 0; self.db.view = 0; self.db.path.clear(); self.db.kind = ""; self.db.tree_ready = false; self.db.at_home = true;
        self.db.status.clear();
    }

    /// The report that the box "Reading the games…" waits for: whether there is one, and giving it up
    pub(super) fn db_report_waits(&self) -> bool {
        self.db.build_job.is_some() || matches!(self.db.or_job, Some(super::openrep::OrJob::Wait(..) | super::openrep::OrJob::Report(..)))
            || matches!(self.db.rs_job, Some(super::repscan::RepScanJob::Wait(..) | super::repscan::RepScanJob::Sent(..))) || self.db.reqs.values().any(is_report)
    }
    pub(super) fn db_report_cancel(&mut self) {
        if let Some(super::openrep::OrJob::Report(src, id, _)) = self.db.or_job.take() { self.or_core(src).cancel(id); }
        self.repscan_cancel();
        self.build_cancel();
        self.db_cancel(is_report);
        self.db.wait = None;
    }
    pub(super) fn db_status_text(&self) -> Option<&str> { if self.db.status_busy { Some(&self.db.status) } else { None } }

    fn tree_is_ready(&mut self) {
        self.db.tree_ready = true;
        self.tree.forget(Src::Db);
        self.tree_status();
    }

    fn tree_status(&mut self) {
        let (pos, ms) = self.db.tree_info;
        self.db.status_busy = false;
        self.db.status = tv("{length} games. Opening tree ready ({positions} positions, {n} s).", &[("length", &format_int(self.db.total as i64)), ("positions", &format_int(pos as i64)), ("n", &crate::i18n::num(ms as f64 / 1000.0, 1))]);
    }

    /// The tree of a small database can be ready before the core's answer to "open" or to a change is read, and that
    /// answer sets tree_ready back. So the core is asked while the tree is missing and nothing else is under way.
    fn ask_for_tree(&mut self, ctx: &egui::Context) {
        if self.db.tree_ready || self.db.total == 0 || self.db.at_home || !self.db.be.ready() { return; }
        let wait = std::time::Duration::from_millis(500);
        if self.db.reqs.is_empty() && self.db.tree_asked.is_none_or(|t| t.elapsed() >= wait) {
            self.db.tree_asked = Some(Instant::now());
            self.db_request("tree", &[crate::chess::position::START_FEN.to_string()], Req::TreeAsk);
        }
        ctx.request_repaint_after(wait);
    }

    pub(super) fn db_apply_filter(&mut self) {
        self.terms_read();
        self.db.marked.clear();
        self.db.rows.clear();
        self.db.pages.clear();
        self.db.token += 1;
        let tok = self.db.token;
        let args = self.filter_args();
        self.db.last_search = self.db.search.clone();
        self.db_cancel(|r| matches!(r, Req::Filter(_) | Req::Rows(..) | Req::Players | Req::Events | Req::Openings));
        if !self.db_request("filter", &args, Req::Filter(tok)) { self.show_toast(&t("The database core closed; reopen the database"), true); }
        if self.db.index.is_some() { self.db_request_index(); }
    }

    /// The files of the start page as (path, kind, title), for the search in all of them
    pub(super) fn all_files(&mut self) -> Vec<(String, &'static str, String)> {
        let text = |p: std::path::PathBuf| p.to_string_lossy().to_string();
        let mut v = vec![(text(super::mygames::my_games_path()), "mine", t("My analysed games")), (text(super::mygames::played_path()), "played", t("Games against the engine")), (super::rowmenu::clip_path(), "clip", t("Clip database"))];
        v.retain(|x| std::fs::metadata(&x.0).is_ok_and(|m| m.len() > 0));
        v.extend(self.library().into_iter().map(|p| { let name = base_name(&p); (p, "user", name) }));
        if let Some(p) = self.gm_db_path() { v.push((p, "gm", t("Titled players, since 2020"))); }
        if let Some(h) = self.am_have() { v.push((text(h.path), "am", self.am_title())); }
        v
    }

    /// Asks the core whether a position query can be read. Only the last text counts.
    pub(super) fn db_check_query(&mut self, query: &str) {
        self.db_cancel(|r| matches!(r, Req::Query(_)));
        self.db_request("query", &[query.to_string()], Req::Query(query.to_string()));
    }

    /// Asks the core for the players or tournaments of the filtered list ("players" / "events").
    fn db_request_index(&mut self) {
        self.db_cancel(|r| matches!(r, Req::Players | Req::Events | Req::Openings));
        match self.db.index {
            Some(what @ ("openings" | "endings")) => { let k = self.db.opening_sort.to_string(); self.db_request(what, &[if k.is_empty() { "n".into() } else { k }], Req::Openings); }
            Some("players") => { let k = self.db.player_sort.to_string(); self.db_request("players", &[if k.is_empty() { "n".into() } else { k }, INDEX_LIMIT.to_string()], Req::Players); }
            Some(_) => { let k = self.db.event_sort.to_string(); self.db_request("events", &[if k.is_empty() { "last".into() } else { k }, INDEX_LIMIT.to_string()], Req::Events); }
            None => {}
        }
    }

    pub(super) fn db_toggle_index(&mut self, mode: &'static str) {
        if self.db.total == 0 { return; }
        self.db.index = if self.db.index == Some(mode) { None } else { Some(mode) };
        self.db.players.clear(); self.db.events.clear(); self.db.openings.clear();
        self.db.index_ready = false;
        self.db_request_index();
    }

    pub(super) fn db_sort_by(&mut self, key: &'static str) {
        // dates, ratings, time controls and interest start with the highest value
        let first = if matches!(key, "Date" | "WhiteElo" | "BlackElo" | "Time" | "Interest") { -1 } else { 1 };
        self.db.sort = (key, if self.db.sort.0 == key { -self.db.sort.1 } else { first });
        let d = self.db.sort.1.to_string();
        self.db_cancel(|r| matches!(r, Req::Sort | Req::Rows(..)));
        if self.db_request("sort", &[key.to_string(), d], Req::Sort) {
            self.db.rows.clear(); self.db.pages.clear(); self.db.token += 1;
        }
    }

    pub(super) fn db_open_row0(&mut self) { self.db.selected = Some(0); self.db_open_at(0); }

    fn db_open_at(&mut self, i: usize) {
        let Some(r) = self.db.rows.get(&i) else { return };
        let gid = r.gid;
        self.db_request("game", &[gid.to_string()], Req::Game(i, gid));
    }

    /// Opens the game at an index of the view. Its rows are fetched first if necessary.
    pub(super) fn db_open_index(&mut self, i: usize) {
        self.db.selected = Some(i);
        self.db.scroll_to = Some(i);
        if self.db.rows.contains_key(&i) { self.db_open_at(i); return; }
        let pg = i / PAGE;
        let tok = self.db.token;
        self.db.open_after_rows = Some(i);
        if !self.db.pages.contains(&pg) && self.db_request("rows", &[(pg * PAGE).to_string(), PAGE.to_string()], Req::Rows(pg, tok)) { self.db.pages.insert(pg); }
    }

    /// Writes a game into the open database, either as a new one (gid None) or over the game with that id.
    pub(super) fn db_put_game(&mut self, text: &str, gid: Option<u32>) -> bool {
        let chars: Vec<char> = text.chars().collect();
        let mut i = 0;
        while i < chars.len() {
            let n = 300.min(chars.len() - i);
            let chunk: String = chars[i..i + n].iter().collect();
            if self.db.be.request("putchunk", &[&chunk]).is_none() { return false; }
            i += n;
        }
        let g = gid.map(|x| x.to_string()).unwrap_or_else(|| "-1".into());
        self.db_request("putend", &[g], Req::Put(PutGame { new: gid.is_none(), text: text.to_string(), board: self.db.board_no }))
    }

    /// Opens a PGN text, such as downloaded games, as a database in memory. The core reads it like a file, so all
    /// searches and the tree work in the same way. Save asks for a file name. Waits while the core is still starting.
    pub(super) fn db_open_text(&mut self, ctx: &egui::Context, label: String, text: String) { self.db_open_list(ctx, label, text, false); }

    /// `again`: the same games can be had again at any time, so nobody has to be asked before the list goes.
    pub(super) fn db_open_list(&mut self, ctx: &egui::Context, label: String, text: String, again: bool) {
        // the open list or its changes would be gone: db_pump sees to them first
        let held = self.db_unsaved() > 0 || self.db_saving() || self.db_list_at_risk();
        if !self.db.be.ready() || held {
            if !self.db_backend(ctx) { self.show_toast(&t("Database files need the rsengine database core"), true); return; }
            self.db.want_text = Some((label, text, again));
            self.db.status = t("Opening…");
            return;
        }
        self.db.want_back = None;
        self.db.status = t("Opening…");
        // the text is sent in pieces one after another without waiting for replies, each at most about 3800 bytes
        // when encoded
        let chars: Vec<char> = text.chars().collect();
        let mut i = 0;
        while i < chars.len() {
            let mut n = 1200.min(chars.len() - i);
            loop {
                let chunk: String = chars[i..i + n].iter().collect();
                if n <= 1 || crate::rsdb::enc(&chunk).len() <= 3800 { break; }
                n /= 2;
            }
            let chunk: String = chars[i..i + n].iter().collect();
            match self.db.be.request("putchunk", &[&chunk]) {
                Some(id) => self.db.be.forget(id),
                None => { self.show_toast(&t("The database core closed; reopen the database"), true); return; }
            }
            i += n;
        }
        if !self.db_request("opentext", &[], Req::OpenText(label, again, Instant::now())) { self.show_toast(&t("The database core closed; reopen the database"), true); }
    }

    pub(super) fn db_job_request(&mut self, cmd: &str, args: &[String], r: JobReq) -> bool { self.db_request(cmd, args, Req::Job(r)) }

    #[cfg(test)]
    pub(super) fn db_shown_for_test(&mut self, path: &str) { self.db_opened(path.into(), "user", "a.pgn".into(), 1, Instant::now()); }
    /// A request of a job that the core has not answered yet
    #[cfg(test)]
    pub(super) fn db_job_pending(&mut self, id: u64, r: JobReq) { self.db.reqs.insert(id, Req::Job(r)); }

    /// Drops the answers that a Tools job still waits for
    pub(super) fn db_job_forget(&mut self) {
        let old: Vec<u64> = self.db.reqs.iter().filter(|(_, r)| matches!(r, Req::Job(_))).map(|(&id, _)| id).collect();
        for id in old { self.db.reqs.remove(&id); self.db.be.forget(id); }
    }

    /// Writes a game of a Tools job over the game with that id. No message is shown, because the job counts the
    /// answers.
    pub(super) fn db_put_job(&mut self, text: &str, gid: u32) -> bool {
        let chars: Vec<char> = text.chars().collect();
        let mut i = 0;
        while i < chars.len() {
            let n = 300.min(chars.len() - i);
            let chunk: String = chars[i..i + n].iter().collect();
            match self.db.be.request("putchunk", &[&chunk]) { Some(id) => self.db.be.forget(id), None => return false }
            i += n;
        }
        self.db_request("putend", &[gid.to_string()], Req::Job(JobReq::Put))
    }

    /// The Export button of the start page copies the database file to a place that the user chooses.
    pub(super) fn export_db_file(&mut self, src: &str, name: &str) {
        let text = match std::fs::read(src) { Ok(x) => x, Err(e) => { self.show_toast(&tv("Could not export: {message}", &[("message", &crate::i18n::io_err(&e))]), true); return; } };
        let n = text.split(|&b| b == b'\n').filter(|l| l.starts_with(b"[Event ")).count() as i64;
        let Some(dst) = rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(format!("{name}.pgn")).save_file() else { return };
        let dst = dst.to_string_lossy().to_string();
        if dst == src { return; }
        match crate::settings::write_atomic(std::path::Path::new(&dst), text) {
            Ok(()) => self.show_toast(&tv("Exported {count} to {path}", &[("count", &tn("{n} game", "{n} games", n, &[])), ("path", &dst)]), false),
            Err(e) => self.show_toast(&tv("Could not export: {message}", &[("message", &crate::i18n::io_err(&e))]), true),
        }
    }

    /// Reads the replies and events of the database core and of the process for the titled players' games. Call it
    /// every frame.
    pub(super) fn db_pump(&mut self, ctx: &egui::Context) {
        if std::mem::take(&mut self.db.reopen_mine) { let (path, kind, home) = (self.db.path.clone(), self.db.kind, self.db.at_home); self.db_open(ctx, &path, kind); self.db.at_home = home; }
        if std::mem::take(&mut self.db.shot_orgm) { self.open_opening_report(Some(ctx), Src::Gm); }
        if self.db.total > 0 && self.db.view > 0 {
            if let Some(m) = self.db.shot_index.take() { self.db_toggle_index(m); }
            if self.db.rows.contains_key(&2) { match self.db.shot_row.take() {
                Some("menu") => { self.db.marked = [1, 2].into_iter().collect(); self.open_row_menu(2, Pos2::new(400.0, 300.0)); }
                Some("medals") => { self.db.selected = Some(0); self.db_menu_action_at(0, "db-medals"); }
                Some("del") => { self.db.selected = Some(1); self.db.marked = [1, 2].into_iter().collect(); self.pick_start("delete"); }
                Some("undel") => self.undelete_last(),
                _ => {}
            } }
            if self.db.rows.contains_key(&2) { match self.db.shot_tool.take() {
                Some("tools") => { self.db.selected = Some(0); self.open_tools_menu(Rect::from_min_size(Pos2::new(700.0, 62.0), Vec2::new(60.0, 30.0))); }
                Some("dups") => { self.db_dups_request(false); }
                Some("backups") => self.db_backups_request(),
                Some("unsaved") => self.db_ask_unsaved("open"),
                Some("savehere") => self.db_flush("stay"),
                Some("names") => { self.db_names_request(); }
                Some("copyto") => { self.db.selected = Some(0); self.db.marked = [0, 1].into_iter().collect(); self.open_copy_to(); if let Some(c) = self.db.copy_to.as_mut() { c.choice = Some(0); } }
                Some("dossier") => { let n = self.db.rows[&0].white().to_string(); self.dossier_show(&n); }
                Some("prep") => { let n = self.db.rows[&0].white().to_string(); self.prep_start(&n, false, 0); }
                Some("prepask") => { self.db.selected = Some(0); self.open_prep_dialog(None, None); }
                Some("dosask") => { self.db.selected = Some(0); self.open_dossier_dialog(); }
                Some("merge") => { self.db.selected = Some(0); self.db.marked = [0, 1, 2, 3, 4].into_iter().collect(); self.pick_start("merge-new"); }
                Some("clip") => { self.db.selected = Some(0); self.db.marked = [0, 1, 2].into_iter().collect(); self.pick_start("clip"); }
                Some("simask") => self.open_similar(),
                Some("batchask") => self.open_batch_ask(),
                Some("bookask") => self.open_book_ask(),
                Some("testask") => self.open_test_ask(),
                Some("confask") => { self.db.selected = Some(0); self.open_conf_ask(); }
                Some("online") => self.open_online(),
                Some("batchrun") => self.shot_job(ctx, true),
                Some("confrun") => self.shot_job(ctx, false),
                Some("mistakesrun") => self.tour_mistakes_job(ctx),
                Some("printdb") => { self.menu = None; self.print_db_start(); }
                Some("similar") => { self.menu = None; self.db.similar_ask = None; let fen = self.game.pos().to_fen(); self.db_similar_request(fen, 70, false); }
                Some("openrep") => { self.menu = None; self.db.similar = None; self.db.similar_ask = None; self.open_opening_report(None, Src::Db) }
                _ => {}
            } }
            if self.db.shot_xt && !self.db.events.is_empty() { self.db.shot_xt = false; let n = self.db.events[0].name.clone(); self.db_event_request(n, String::new()); }
            if let Some((tab, fill)) = self.db.shot_mask.take() {
                self.shot_mask(tab, fill);
                if std::mem::take(&mut self.db.shot_mask_apply) { if let Some(mut f) = self.db.form.take() { self.shot_mask_apply(&mut f); } }
            }
            if self.db.shot_pick && !self.db.players.is_empty() { self.db.shot_pick = false; let n = self.db.players[0].name.clone(); self.mask_pick_player(n); self.db.index = None; self.db_apply_filter(); }
        }
        static OPENTEXT_DONE: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
        if std::env::var("RSBASE_OPENTEXT").is_ok() && !OPENTEXT_DONE.swap(true, std::sync::atomic::Ordering::Relaxed) {
            // for tests: open the text of a PGN file as a downloaded database
            if let Ok(txt) = std::fs::read_to_string(std::env::var("RSBASE_OPENTEXT").unwrap_or_default()) { self.db_open_text(ctx, "Lichess - test.pgn".into(), txt); }
        }
        if self.db.total > 0 && std::mem::take(&mut self.db.shot_filter) { self.db_apply_filter(); }
        if std::mem::take(&mut self.db.td.shot_open) { self.td_open(ctx); }
        if std::mem::take(&mut self.db.shot_gm) { if let Some(p) = self.gm_db_path() { self.db_open(ctx, &p, "gm"); } }
        self.db.be.poll();
        if self.db.want_open.is_some() && self.db.be.state == State::Off { self.db_backend(ctx); }
        // the start page lists the clip database once it has games (the core counts them without opening the file)
        if self.db.at_home || self.db.total == 0 {
            let cp = super::rowmenu::clip_path();
            // after a start no database has been opened yet, so the core that counts may still be off
            if self.db.clip_count.is_none() && self.view == View::Database && self.db.be.state == State::Off && std::path::Path::new(&cp).is_file() { self.db_backend(ctx); }
            if self.db.clip_count.is_none() && !self.db.clip_asked && self.db.be.ready() {
                self.db.clip_asked = self.db_request("filecount", &[cp], Req::FileCount);
            }
        }
        if self.db.be.state == State::Failed && self.db.want_cb.take().is_some() { self.cb_import_failed(&t("Database files need the rsengine database core")); }
        if self.db.be.state == State::Failed && (self.db.want_open.is_some() || self.db.want_text.is_some()) {
            self.db.want_open = None;
            self.db.want_text = None;
            self.show_toast(&t("Database files need the rsengine database core"), true);
        }
        // Another database waits to be opened, or an import may add games to this one's file: the changes to the open
        // one are written first.
        let risk = self.db_list_at_risk() && (self.db.want_open.is_some() || self.db.want_text.is_some());
        let held = risk || (self.db_unsaved() > 0 || self.db_saving()) && (self.db.want_open.is_some() || self.db.want_text.is_some() || self.db.want_cb.is_some());
        // Games that are being copied or deleted are sent to the core in parts, by their numbers. In another database the
        // same numbers are other games.
        let picking = self.db.job.is_some();
        if held && !picking && self.db.unsaved_ask.is_none() && self.db.after_save.is_none() { if risk { self.db_ask_list("open"); } else { self.db_flush("open"); } }
        if self.db.be.ready() && !held && !picking {
            if let Some((l, txt, again)) = self.db.want_text.take() { self.db_open_list(ctx, l, txt, again); }
            if let Some(src) = self.db.want_cb.take() {
                match super::cbimport::target_file(&src) {
                    Some((dst, update)) => {
                        // "update" adds the games that are new since the earlier import of this database
                        let mut args = vec![src, dst.clone()];
                        let password = std::mem::take(&mut self.db.want_cb_pw);
                        if update || !password.is_empty() { args.extend(["auto".to_string(), if update { "update" } else { "new" }.to_string()]); }
                        if !password.is_empty() { args.push(password); }
                        if !self.db_request("cbimport", &args, Req::CbImport(dst)) { self.cb_import_failed(&t("Database files need the rsengine database core")); }
                    }
                    None => self.cb_import_failed(&t("The folder for imported databases could not be created")),
                }
            }
            let wait = self.db.reread_wait.map(|x| x.saturating_duration_since(Instant::now())).filter(|x| !x.is_zero());
            if let (Some(x), true) = (wait, self.db.want_open.as_ref().is_some_and(|w| w.0 == self.db.path)) { ctx.request_repaint_after(x); }
            else if let Some((p, k)) = self.db.want_open.take() {
                self.db.reread_wait = None;
                self.db.open_t0 = Some(Instant::now());
                self.db_request("open", &[p.clone()], Req::Open(p, k, Instant::now()));
            }
        }
        let mut closed = false;
        for ev in std::mem::take(&mut self.db.be.events) {
            match ev {
                DbEvent::Progress(what, done, total) if what == "cbimport" || what == "cbunpack" => self.cb_progress(what == "cbunpack", done, total),
                DbEvent::Progress(what, done, known) if what == "build" => self.build_progress(done, known),
                DbEvent::Progress(what, done, total) => {
                    let w = match what.as_str() { "index" => t("Indexing"), "tree" => t("Building the opening tree"), "save" => t("Saving the changes…").trim_end_matches('…').to_string(), "export" => t("Export PGN"), "mkbook" => t("Opening book"), "ecofill" => t("Add missing ECO codes"), _ => t("Searching") };
                    let pct = if total > 0 { (done as f64 / total as f64 * 100.0).round() as i64 } else { 0 };
                    self.db.status = format!("{w}: {}", crate::i18n::pct(pct));
                    self.db.status_busy = !matches!(what.as_str(), "index" | "tree");
                }
                DbEvent::TreeReady(pos, ms) => { self.db.tree_info = (pos, ms); self.tree_is_ready(); }
                DbEvent::Changes(n) => self.db.unsaved = n,
                DbEvent::List => self.db_numbers_gone(),
                DbEvent::Exit => {
                    self.db.unsaved = 0; self.db.after_save = None;
                    if self.db.cb.as_ref().is_some_and(|c| !c.done) { self.cb_import_failed(&t("The database core closed; reopen the database")); }
                    if self.db.total > 0 { self.show_toast(&t("The database core closed; reopen the database"), true); }
                    self.db.total = 0; self.db.view = 0; self.db.tree_ready = false; self.db.job = None; self.db.at_home = true; self.db.restoring = (0, 0);
                    // every open request has an error for an answer below, so that those who asked stop waiting
                    closed = true;
                }
            }
        }
        // in the order they were sent: of two answers to the same question the later one stays
        let mut ids: Vec<u64> = self.db.reqs.keys().copied().collect();
        ids.sort_unstable();
        let mut changed = false;
        let toast = self.toast.clone();
        for id in ids {
            let Some(mut rep) = self.db.be.take(id) else { continue };
            if let Err(e) = &mut rep { if e.starts_with(CHANGED_OUTSIDE) { changed = true; *e = t("Another program changed this file. Open the database again."); } }
            let Some(req) = self.db.reqs.remove(&id) else { continue };
            match (req, rep) {
                (Req::Open(p, kind, t0), Ok(r)) => {
                    if kind == "user" { self.add_library(&p); }
                    let title = match kind { "mine" => t("My analysed games"), "played" => t("Games against the engine"), "gm" => t("Titled players' games"), "am" => self.am_title(), "clip" => t("Clip database"), _ => base_name(&p) };
                    let n = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0);
                    self.db_opened(p, kind, title, n, t0);
                    // the core found changes of a session that ended before they were in the file (a crash)
                    if r.info.get(1).and_then(|x| x.parse::<u64>().ok()).unwrap_or(0) > 0 { self.db_request("recover", &["apply".to_string()], Req::Recover); }
                }
                (Req::OpenText(label, again, t0), Ok(r)) => {
                    let n: usize = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0);
                    self.db_opened(String::new(), "online", label, n, t0);
                    self.db.list_again = again;
                    self.show_toast(&tn("{n} game opened", "{n} games opened", n as i64, &[]), false);
                    if self.jobs.round_ask == 1 { self.jobs.round_ask = 2; }
                }
                (Req::OpenText(..), Err(e)) => { self.jobs.round_ask = 0; self.show_toast(&tv("Could not open: {message}", &[("message", &e)]), true); self.db.status.clear(); }
                (Req::Open(..), Err(e)) => {
                    self.show_toast(&tv("Could not open: {message}", &[("message", &e)]), true);
                    self.db.status.clear();
                }
                (Req::Filter(tok), Ok(r)) if tok == self.db.token => { 
                    self.db.view = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0);
                    self.db.medal_games = r.info.get(1).and_then(|x| x.parse().ok()).unwrap_or(0);
                    self.mask_found_toast();
                    if self.jobs.round_ask == 2 { self.jobs.round_ask = 0; self.open_batch_ask(); }
                }
                (Req::Filter(_), Err(e)) => self.show_toast(&crate::pattern::query_error(&e).unwrap_or(e), true),
                (Req::Query(q), r) => self.mask_query_answer(&q, &r.err().and_then(|e| crate::pattern::query_error(&e)).unwrap_or_default()),
                (Req::CbImport(dst), Ok(r)) => self.cb_import_done(ctx, &dst, &r.rows),
                (Req::CbImport(_), Err(e)) => self.cb_import_failed(&e),
                (Req::Rows(page, tok), Ok(r)) => {
                    self.db.pages.remove(&page);
                    if tok != self.db.token { continue; }
                    for f in r.rows {
                        // row, index in the view, game, number, White, Elo, Black, Elo, Result, ECO, Event, Date,
                        // ply, medals
                        if f.first().map(|s| s.as_str()) != Some("row") || f.len() < 13 { continue; }
                        let vi: usize = f[1].parse().unwrap_or(0);
                        let g = |k: usize| f.get(k).cloned().unwrap_or_default();
                        self.db.rows.insert(vi, Row { gid: f[2].parse().unwrap_or(0), n: f[3].parse().unwrap_or(0),
                            cells: [g(4), g(5), g(6), g(7), g(8), g(9), g(10), g(11), g(13), g(14), g(15), g(16)] });
                    }
                    if let Some(i) = self.db.open_after_rows { if self.db.rows.contains_key(&i) { self.db.open_after_rows = None; self.db_open_at(i); } }
                }
                (Req::Rows(page, _), Err(_)) => { self.db.pages.remove(&page); }
                (Req::Put(p), Ok(r)) => {
                    let here = p.board == self.db.board_no;
                    self.db.tree_ready = false;
                    if here { self.mark_clean_as(p.text); }
                    if p.new {
                        let gid: u32 = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0);
                        self.db.total += 1;
                        if here { self.db.cur = Some((usize::MAX, gid)); }
                        let name = self.db.title.clone();
                        self.show_toast(&tv("Game saved to “{name}” (game {total}).", &[("name", &name), ("total", &self.db.total.to_string())]), false);
                    } else { self.show_toast(&t("Game updated in the database"), false); }
                    self.db_apply_filter();
                }
                (Req::Put(p), Err(e)) => self.show_toast(&tv(if p.new { "Could not save: {message}" } else { "Could not update: {message}" }, &[("message", &e)]), true),
                (Req::Job(j), r) => self.job_db_reply(j, r),
                (Req::Report(q), r) => self.report_answer(q, r),
                (Req::Similar(min, mat), r) => self.similar_answer(min, mat, r),
                (Req::OpenRep(fen, sub), r) => self.openrep_answer(fen, sub, Src::Db, r),
                (Req::Prep(q, white, years, empty), r) => self.prep_answer(q, white, years, empty, r),
                (Req::Style(q), r) => self.style_answer(q, r),
                (req @ (Req::Game(..) | Req::GameAt(..)), Ok(r)) => {
                    let text = r.rows.iter().map(|f| f.get(1).cloned().unwrap_or_default()).collect::<Vec<_>>().join("\n");
                    let found_at = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(-1);
                    let (ply, cur) = match req { Req::GameAt(k, gid) => (k, (usize::MAX, gid)), Req::Game(i, gid) => (found_at, (i, gid)), _ => unreachable!() };
                    match pgn::parse_game(&text) {
                        // the core reads games from the file, and gives no text when another program has taken the file away
                        Ok(_) if text.trim().is_empty() => {
                            let why = crate::i18n::why_unreadable(std::path::Path::new(&self.db.path)).unwrap_or_else(|| t("Another program changed this file. Open the database again."));
                            self.show_toast(&tv("Could not open the game: {message}", &[("message", &why)]), true);
                        }
                        Ok(_) => {
                            if self.tab_for_open() && self.load_pgn_text(&text) {
                                self.db.cur = Some(cur);
                                self.mark_clean();
                                if ply > 0 { let mut n = self.game.root; for _ in 0..ply { match self.game.node(n).children.first() { Some(&c) => n = c, None => break } } self.game.go_to(n); self.changed(false); }
                                self.view = View::Analysis;
                            }
                        }
                        Err(e) => self.show_toast(&tv("Could not open the game: {message}", &[("message", &e.to_string())]), true),
                    }
                }
                (Req::Game(..) | Req::GameAt(..), Err(e)) => self.show_toast(&tv("Could not open the game: {message}", &[("message", &e)]), true),
                (Req::Players, Ok(r)) => {
                    let n = |f: &Vec<String>, k: usize| f.get(k).and_then(|x| x.parse::<u64>().ok()).unwrap_or(0);
                    self.db.players = r.rows.iter().filter(|f| f.len() >= 10).map(|f| PRow { name: f[1].clone(), n: n(f, 2), w: n(f, 3), b: n(f, 4), score: n(f, 5) as f64 / 2.0, known: n(f, 6), elo: n(f, 7), first: n(f, 8), last: n(f, 9) }).collect();
                    self.db.index_total = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(self.db.players.len());
                    self.db.index_ready = true;
                }
                (Req::Events, Ok(r)) => {
                    let n = |f: &Vec<String>, k: usize| f.get(k).and_then(|x| x.parse::<u64>().ok()).unwrap_or(0);
                    self.db.events = r.rows.iter().filter(|f| f.len() >= 7).map(|f| ERow { name: f[1].clone(), site: f[2].clone(), first: n(f, 3), last: n(f, 4), n: n(f, 5), players: n(f, 6) }).collect();
                    self.db.index_total = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(self.db.events.len());
                    self.db.index_ready = true;
                }
                (Req::Openings, Ok(r)) => {
                    let n = |f: &Vec<String>, k: usize| f.get(k).and_then(|x| x.parse::<u64>().ok()).unwrap_or(0);
                    self.db.openings = r.rows.iter().filter(|f| f.len() >= 9).map(|f| ORow { eco: f[1].clone(), name: if f[1].contains(',') { crate::pattern::ending_name(&f[1]) } else { format!("{}  {}", f[1], crate::eco::name_of(&f[1]).unwrap_or_default()) }, n: n(f, 2), res: [n(f, 3), n(f, 4), n(f, 5)], elo: n(f, 6), first: n(f, 7), last: n(f, 8) }).collect();
                    self.db.index_ready = true;
                }
                (Req::Pick(tok), r) => { if tok == self.db.token || self.db.job.as_ref().is_some_and(|j| !j.gids.is_empty()) { self.pick_answer(r); } else { self.db.job = None; } }
                (Req::Undelete, Ok(r)) => { let n = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0); self.undelete_answer(n); }
                (Req::Undelete, Err(e)) => { self.undelete_answer(0); self.show_toast(&e, true); }
                (Req::Medals(row), Ok(r)) => { let m = r.info.first().cloned().unwrap_or_default(); self.medals_saved(row, m); }
                (Req::Medals(_), Err(e)) => self.show_toast(&e, true),
                (Req::Event(date), Ok(r)) => self.crosstable_open(r.info.first().cloned().unwrap_or_default(), &date, &r.rows),
                (Req::Event(_), Err(e)) => self.show_toast(&e, true),
                (Req::Dups(rm), Ok(r)) => { let n = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0); self.dups_answer(rm, n); }
                (Req::Dups(_), Err(e)) => self.show_toast(&e, true),
                (Req::Names, r) => self.names_answer(r),
                (Req::Rename, r) => self.rename_answer(r),
                (Req::RepScan(c, source), r) => self.repscan_answer(super::repscan::From::Open, c, source, r),
                (Req::MkBook(path), Ok(r)) => {
                    let n = r.info.get(1).and_then(|x| x.parse().ok()).unwrap_or(0);
                    self.show_book(path, crate::chess::position::Position::start(), tn("Book saved: {n} position", "Book saved: {n} positions", n, &[]));
                }
                (Req::MkBook(_), Err(e)) => self.show_toast(&crate::i18n::t_err(&e), true),
                (Req::Export, Ok(r)) => { let n: i64 = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0); self.show_toast(&tn("{n} game saved", "{n} games saved", n, &[]), false); }
                (Req::MineExport, r) => self.mine_games_ready(r.map(|_| ())),
                (Req::Export, Err(e)) => self.show_toast(&tv("Could not save: {message}", &[("message", &e)]), true),
                (Req::FileCount, r) => { self.db.clip_asked = false; self.db.clip_count = Some(r.ok().and_then(|r| r.info.first().and_then(|x| x.parse().ok())).unwrap_or(0)); }
                (Req::Rescue(file, n), r) => {
                    let k: i64 = r.ok().and_then(|r| r.info.first().and_then(|x| x.parse().ok())).unwrap_or(0);
                    let (name, n) = (self.db.title_text().to_string(), n.to_string());
                    if k > 0 {
                        self.add_library(&file);
                        self.show_toast(&tv("The file of “{name}” was changed by another program. rsBase has read it again. Games changed here: {n}, kept in “{file}”.", &[("name", &name), ("n", &k.to_string()), ("file", &base_name(&file))]), true);
                    } else { self.show_toast(&tv("The file of “{name}” was changed by another program. rsBase has read it again; the changes made here ({n}) are lost.", &[("name", &name), ("n", &n)]), true); }
                }
                (Req::SaveHere, Ok(r)) => {
                    if let Some(p) = self.db.list_file.take() {
                        self.add_library(&p);
                        self.db.kind = "user";
                        self.db.title = base_name(&p);
                        self.db.path = p;
                    }
                    let n = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0);
                    self.db_file_replaced(n);
                    if r.info.get(1).is_some_and(|x| !x.is_empty()) { self.db.backed_up = self.db.path.clone(); }
                    if self.db.kind == "gm" { let p = self.db.path.clone(); self.td_count(&p, n); self.db_request("tdcount", &[p, n.to_string()], Req::Quiet); }
                    self.mine_games_later();
                    if self.db.after_save.take() == Some("quit") { self.db.allow_close = true; ctx.send_viewport_cmd(egui::ViewportCommand::Close); }
                }
                (Req::SaveHere, Err(e)) => {
                    let why = self.db.after_save.take();
                    self.db.list_file = None;
                    self.mine_games_later();
                    // a file that was changed takes no save, see db_file_changed
                    if let (Some(w @ ("open" | "quit")), false) = (why, changed) { if self.db_in_memory() { self.db_ask_list(w); } else { self.db_ask_unsaved(w); } }
                    self.show_toast(&tv("Could not save: {message}", &[("message", &crate::i18n::t_err(&e))]), true); }
                (Req::Backups, Ok(r)) => {
                    let rows = r.rows.iter().filter(|f| f.len() >= 4 && f[0] == "bk").map(|f| (f[1].clone(), f[2].parse().unwrap_or(0), f[3].clone())).collect();
                    self.db.backups = Some(super::tools::Backups { rows, folder: r.info.get(1).cloned().unwrap_or_default(), choice: None });
                }
                (Req::Backups, Err(e)) | (Req::Restore, Err(e)) => self.show_toast(&crate::i18n::t_err(&e), true),
                (Req::Restore, Ok(r)) => {
                    let n = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0);
                    self.db_file_replaced(n);
                    self.show_toast(&t("Backup restored. The file from before the restore is a backup now."), false);
                }
                (Req::Recover, Ok(r)) => {
                    if let Some(n) = r.info.get(1).and_then(|x| x.parse().ok()) { self.db.total = n; }
                    self.db.tree_ready = false;
                    self.db_apply_filter();
                }
                // the new file is one of the user's databases from now on
                (Req::SaveAs(p), Ok(r)) => {
                    // nothing is lost with a list whose games are all in the new file
                    if r.info.first().and_then(|x| x.parse().ok()) == Some(self.db.total) { self.db.list_kept = Some(self.db.unsaved); }
                    self.add_library(&p); self.show_toast(&t("Database saved"), false); }
                (Req::SaveAs(_), Err(e)) => self.show_toast(&e, true),
                (Req::TreeAsk, Ok(_)) => if !self.db.tree_ready { self.tree_is_ready(); },
                (Req::Tree(fen), r) => {
                    let v = r.ok().map(|r| (parse_tree(&r.rows), r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0)));
                    self.tree.cache.insert((Src::Db, fen), v);
                    self.tree.waiting.remove(&(Src::Db, id));
                }
                _ => {}
            }
        }
        // the message about the closed core counts, not the last of the answers
        if closed { self.toast = toast.clone(); }
        if changed {
            // rsBase itself adds games to the titled players' file, and reads it again when that is done
            let own = self.db.reopen_mine || self.db.kind == "gm" && self.db.td.adding();
            if own || self.db_is_opening() { self.toast = toast; } else { self.db_file_changed(); }
        }
        if self.db.status_busy && self.db.reqs.is_empty() {
            self.db.status_busy = false;
            if self.db.tree_ready { self.tree_status(); } else { self.db.status = if self.db.total > 0 { t("Building the opening tree") } else { String::new() }; }
        }
        self.ask_for_tree(ctx);
        if self.db.be.state == State::Starting || !self.db.reqs.is_empty() { ctx.request_repaint_after(std::time::Duration::from_millis(30)); }
        self.gm_pump(ctx);
        self.gif_pump();
        self.am_pump(ctx);
        self.openrep_pump(ctx);
        self.repscan_pump(ctx);
        self.build_pump(ctx);
        if self.db.rs_job.is_some() { ctx.request_repaint_after(std::time::Duration::from_millis(60)); }
        if self.db.or_job.is_some() { ctx.request_repaint_after(std::time::Duration::from_millis(60)); }
    }

    // ------------------------------------------------------------------ the view

    pub(super) fn database_view(&mut self, ui: &mut egui::Ui, body: Rect) {
        let ctx = ui.ctx().clone();
        // a list whose games were all deleted stays open, so that Ctrl+Z can bring them back
        if self.db.at_home || (self.db.total == 0 && self.db.last_deleted.is_empty()) { self.db_home(ui, body, &ctx); } else { self.db_list(ui, body, &ctx); }
    }

    /// A database was opened, from a file or, when `path` is empty, from downloaded text. Resets the state of the
    /// list.
    fn db_opened(&mut self, p: String, kind: &'static str, title: String, total: usize, t0: Instant) {
        self.db.kind = kind;
        self.db.at_home = false;
        self.db.path = p.clone();
        self.db.title = title;
        self.db.total = total;
        self.db.tree_ready = false;
        self.db.list_again = false;
        self.db.list_kept = None;
        self.tree.forget(Src::Db);
        self.db.selected = None;
        self.db.marked.clear();
        // the newest games first in the database that ships with rsBase; the user's own files keep their order
        self.db.sort = if kind == "gm" { ("Date", -1) } else { ("n", 1) };
        if self.db.sort.0 != "n" { let d = self.db.sort.1.to_string(); self.db_request("sort", &[self.db.sort.0.to_string(), d], Req::Sort); }
        self.db.medal_games = 0;
        self.db.search.clear();
        self.db.result = 0;
        self.db.mask = None;
        self.db.pattern = None;
        self.db.mq = None;
        self.db.pos_filter = None;
        self.db.form = None;
        self.db.index = None;
        self.db.focus_list = true;
        self.all_opened(kind);
        self.db_apply_filter();
        self.db.status = tv("{beTotal} games indexed in {round} ms. Building the opening tree…", &[("beTotal", &format_int(self.db.total as i64)), ("round", &t0.elapsed().as_millis().to_string())]);
    }

    fn db_home(&mut self, ui: &mut egui::Ui, body: Rect, ctx: &egui::Context) {
        let pal = self.pal;
        let lib = self.library();
        let accounts: Vec<(String, String)> = self.accounts().iter().map(|a| (a.path.clone(), self.account_detail(a))).collect();
        let syncing = self.jobs.sync.is_some();
        let gm_games = self.td_games();
        let td_button = self.td_button();
        let am_button = self.am_button();
        let opening = if self.db_is_opening() { Some(self.db.status.clone()) } else { None };
        let am = self.am_have().map(|h| (self.am_title(), self.am_detail(&h), h.choice.games as i64));
        let w = 860.0f32.min(body.width() - 48.0);
        let x0 = (body.center().x - w / 2.0).round();
        let inner_l = x0 + 2.0;
        let inner_r = x0 + w - 2.0;
        let mut act: Option<(&'static str, String)> = None;
        let mut child = ui.new_child(egui::UiBuilder::new().max_rect(body));
        child.set_clip_rect(body);
        let mut svg = std::mem::take(&mut self.svg);
        egui::ScrollArea::vertical().id_salt("db-home").auto_shrink([false, false]).show(&mut child, |ui| {
            let p = ui.painter().clone();
            let top = ui.cursor().min.y;
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            let mut y = top + 18.0 + 14.0 + 14.0;
            // heading "Databases" with the count next to it on the same baseline
            let hr = gfx::text_in_line(&p, inner_l, y, 26.4, &t("Databases"), gfx::font(22.0, 600), pal.text);
            let clip_n = self.db.clip_count.unwrap_or(0);
            if self.db.mine_count.is_none() { self.db.mine_count = Some((super::mygames::count("mine"), super::mygames::count("played"))); }
            let (mine_n, played_n) = self.db.mine_count.unwrap_or((0, 0));
            // one for each row below that can be opened
            let rows = [gm_games.is_some(), am.is_some(), clip_n > 0, mine_n > 0, played_n > 0, self.db_in_memory()];
            let n_db = (lib.len() + rows.iter().filter(|&&x| x).count()) as i64;
            gfx::text_in_line(&p, hr.right() + 12.0, y + 7.0, 18.125, &tn("{n} database", "{n} databases", n_db, &[]), gfx::font(12.5, 400), pal.faint);
            if let Some(s) = &opening {
                let bl = t("Cancel");
                let bw = (10.0 + gfx::text_width(&p, &bl, gfx::font(12.5, 500)) + 10.0).round();
                if kit.button(Pos2::new(inner_r - bw, y + 1.0), 28.0, "db-open-cancel", None, &bl, None, true, "").0.clicked() { act = Some(("open-cancel", String::new())); }
                let sf = gfx::font(12.5, 400);
                gfx::text_in_line(&p, inner_r - bw - 12.0 - gfx::text_width(&p, s, sf.clone()), y + 6.0, 18.125, s, sf, pal.muted);
            } else {
                let bl = t("Search all databases");
                let bw = (10.0 + 14.0 + 6.0 + gfx::text_width(&p, &bl, gfx::font(12.5, 500)) + 10.0).round();
                if kit.button(Pos2::new(inner_r - bw, y + 1.0), 28.0, "db-all", Some("search"), &bl, None, true, &crate::i18n::keys("Ctrl+F".into())).0.clicked() { act = Some(("all", String::new())); }
            }
            y += 26.4 + 4.0 + 20.0;
            // a group: a line, the title with its buttons, and the content
            let group_head = |kit: &mut Kit, y: &mut f32, title: &str, actions: &[(&'static str, &str, &'static str)], act: &mut Option<(&'static str, String)>| {
                let p = kit.painter();
                gfx::hline(&p, inner_l, inner_r, *y, pal.line_soft);
                *y += 1.0 + 14.0;
                gfx::text_in_line(&p, inner_l, *y + 11.5, 16.9, title, gfx::font(13.0, 600), pal.text);
                let mut x = inner_r - 12.0;
                for (i, (ic, label, key)) in actions.iter().enumerate().rev() {
                    let f = gfx::font(12.5, 500);
                    let bw = 10.0 + 15.0 + 6.0 + gfx::text_width(&p, label, f.clone()) + 10.0 + 2.0;
                    x -= bw;
                    let br = Rect::from_min_size(Pos2::new(x, *y + 6.0), Vec2::new(bw, 28.0));
                    let resp = kit.hit(br, ("db-gh", title.to_string(), i), true);
                    let hov = resp.hovered();
                    if hov { gfx::fill_rect(&p, br, 6.0, pal.panel2); }
                    let c = if hov { pal.text } else { pal.muted };
                    kit.icon(ic, Pos2::new(br.left() + 11.0 + 7.5, br.center().y), 15.0, c);
                    gfx::text_in_line(&p, br.left() + 11.0 + 15.0 + 6.0, br.top(), 28.0, label, f, c);
                    if resp.clicked() { *act = Some((key, String::new())); }
                    x -= 6.0;
                }
                *y += 40.0;
            };
            // a row that opens a database: icon, name over detail, number of games, an arrow when the mouse is over
            // it, and up to a few buttons
            let item = |kit: &mut Kit, y: &mut f32, id: &str, ic: &str, name: &str, detail: &str, games: Option<i64>, open_tag: bool, acts: &[(&'static str, String, &'static str)], act: &mut Option<(&'static str, String)>, key: &'static str| {
                let p = kit.painter();
                let row = Rect::from_min_max(Pos2::new(inner_l, *y), Pos2::new(inner_r, *y + 68.4));
                // buttons of 24px with gaps of 2, after a gap of 4
                let acts_w = if acts.is_empty() { 0.0 } else { acts.len() as f32 * 26.0 - 2.0 + 4.0 + 4.0 };
                let open = Rect::from_min_max(Pos2::new(row.left(), row.top() + 4.0), Pos2::new(row.right() - 6.0 - acts_w, row.bottom() - 4.0));
                let resp = kit.hit(open, ("db-item", id.to_string()), true);
                let row_hover = kit.ui.rect_contains_pointer(row);
                if resp.hovered() { gfx::fill_rect(&p, open, 6.0, pal.panel2); }
                kit.icon(ic, Pos2::new(open.left() + 10.0 + 12.0, open.center().y), 18.0, pal.faint);
                let tx = open.left() + 10.0 + 24.0 + 14.0;
                let count_w = games.map(|g| { let num = format_int(g); let word = tn("{n} game", "{n} games", g, &[]); let word = word.strip_prefix(&num).unwrap_or(&word).trim_start().to_string();
                    8.0 + gfx::text_width(&p, &num, gfx::font(15.0, 700)) + 5.0 + gfx::text_width(&p, &word, gfx::font(12.0, 400)) }).unwrap_or(0.0);
                let text_r = open.right() - 12.0 - 14.0 - 14.0 - count_w - 14.0;
                let nf = gfx::font(14.0, 500);
                let nm = gfx::ellipsize(&p, name, &nf, text_r - tx);
                let nr = gfx::text_in_line(&p, tx, open.top() + 10.0, 20.3, &nm, nf, pal.text);
                if open_tag {
                    let tf = gfx::font(11.0, 600);
                    let tw = gfx::text_width(&p, &t("open"), tf.clone()) + 12.0;
                    let tr = Rect::from_min_size(Pos2::new(nr.right() + 8.0, open.top() + 10.0 + 2.0), Vec2::new(tw, 16.0));
                    gfx::fill_rect(&p, tr, 4.0, pal.panel3);
                    gfx::text_center(&p, tr.center(), &t("open"), tf, pal.muted);
                }
                let df = gfx::font(12.5, 400);
                gfx::text_in_line(&p, tx, open.top() + 10.0 + 20.3 + 2.0, 18.125, &gfx::ellipsize(&p, detail, &df, text_r - tx), df, pal.muted);
                if let Some(g) = games {
                    let num = format_int(g);
                    let word = tn("{n} game", "{n} games", g, &[]);
                    let word = word.strip_prefix(&num).unwrap_or(&word).trim_start().to_string();
                    let mut cx = open.right() - 12.0 - 14.0 - 14.0 - count_w + 8.0;
                    let cy = open.center().y - 8.7;
                    let r1 = gfx::text_in_line(&p, cx, cy, 17.4, &num, gfx::font(15.0, 700), pal.text);
                    cx = r1.right() + 5.0;
                    gfx::text_in_line(&p, cx, cy, 17.4, &word, gfx::font(12.0, 400), pal.faint);
                }
                if resp.hovered() {
                    // the arrow
                    kit.icon("next", Pos2::new(open.right() - 12.0 - 7.0, open.center().y), 14.0, pal.text);
                }
                // the buttons of the row appear when the mouse is over it
                if row_hover {
                    let mut bx = row.right() - 6.0 - 4.0 - acts.len() as f32 * 26.0 + 2.0;
                    for (ic, tip, k) in acts {
                        let xr = Rect::from_min_size(Pos2::new(bx, row.center().y - 12.0), Vec2::splat(24.0));
                        if kit.icon_button(xr, ("db-x", id.to_string(), *k), ic, 14.0, pal.muted, 6.0, tip, true).clicked() { *act = Some((*k, id.to_string())); }
                        bx += 26.0;
                    }
                }
                if resp.clicked() { *act = Some((key, id.to_string())); }
                *y += 68.4;
            };
            // the line for an empty group ("No … yet"), which can contain links
            let none_line = |kit: &mut Kit, y: &mut f32, ic: &str, parts: &[(String, Option<&'static str>)], act: &mut Option<(&'static str, String)>| {
                let p = kit.painter();
                let f = gfx::font(13.0, 400);
                let lf = gfx::font(13.0, 500);
                let left = inner_l + 16.0;
                let width = inner_r - 16.0 - left;
                kit.icon(ic, Pos2::new(left + 3.0 + 9.0, *y + 14.0 + 20.0), 18.0, pal.faint);
                let mut x = left + 24.0 + 9.0 + 5.0;
                let mut ly = *y + 14.0 + 10.6;
                let lh = 18.85;
                let start_x = x;
                let mut lines = 1;
                for (i, (txt, link)) in parts.iter().enumerate() {
                    let ff = if link.is_some() { lf.clone() } else { f.clone() };
                    let tw = gfx::text_width(&p, txt, ff.clone());
                    if x + tw > left + width && x > start_x {
                        // a long sentence is wrapped as a text of its own
                        x = start_x; ly += lh + 5.0; lines += 1;
                    }
                    if link.is_none() && tw > left + width - x {
                        let g = gfx::galley_lines(&p, txt, ff.clone(), pal.muted, left + width - x, lh);
                        let n = g.rows.len();
                        gfx::paint_lines(&p, x, ly, lh, 13.0, g, pal.muted);
                        ly += (n as f32 - 1.0) * lh; lines += n - 1;
                        x = left + width;
                        continue;
                    }
                    let r = gfx::text_in_line(&p, x, ly, lh, txt, ff, if link.is_some() { pal.text } else { pal.muted });
                    if let Some(k) = link {
                        let hr = Rect::from_min_max(Pos2::new(r.left(), ly), Pos2::new(r.right(), ly + lh));
                        let resp = kit.hit(hr, ("db-link", i, *k), true);
                        let uy = (ly + lh - 2.0).round() + 0.5;
                        p.line_segment([Pos2::new(r.left(), uy), Pos2::new(r.right(), uy)], egui::Stroke::new(1.0, if resp.hovered() { pal.text } else { theme::with_alpha(pal.text, 0.45) }));
                        if resp.clicked() { *act = Some((k, String::new())); }
                    }
                    x = r.right() + 5.0;
                }
                let h = (lines as f32 * lh + (lines as f32 - 1.0) * 5.0).max(40.0) + 28.0;
                *y += h;
            };

            // 1. my analysed games
            group_head(&mut kit, &mut y, &t("My analysed games"), &[], &mut act);
            if mine_n > 0 {
                let open_tag = self.db.total > 0 && self.db.kind == "mine";
                item(&mut kit, &mut y, "mine", "user", &t("My analysed games"), &t("Every game you run “Analyze game” on, with its annotations"), Some(mine_n as i64), open_tag, &[("save", t("Export as a PGN file"), "export-mine")], &mut act, "open-mine");
            } else {
                none_line(&mut kit, &mut y, "user", &[(t("Empty for now. Every game you analyse with “Analyze game” is saved here automatically."), None)], &mut act);
            }
            if played_n > 0 {
                let open_tag = self.db.total > 0 && self.db.kind == "played";
                item(&mut kit, &mut y, "played", "play", &t("Games against the engine"), &t("Finished games that are not in My analysed games yet"), Some(played_n as i64), open_tag, &[("save", t("Export as a PGN file"), "export-played")], &mut act, "open-played");
            }
            y += 20.0;
            // 2. your databases
            let (add, down, new) = (t("Import PGN, ChessBase or Scid"), t("Download games"), if syncing { t("Downloading…") } else { t("Get new games") });
            let mut heads: Vec<(&'static str, &str, &'static str)> = vec![("plus", &add, "import"), ("download", &down, "online")];
            if accounts.iter().any(|a| lib.contains(&a.0)) { heads.push(("refresh", &new, "sync")); }
            group_head(&mut kit, &mut y, &t("Your databases"), &heads, &mut act);
            if clip_n > 0 {
                let open_tag = self.db.total > 0 && self.db.kind == "clip";
                item(&mut kit, &mut y, "clip", "copy", &t("Clip database"), &t("Games put aside from any database (right-click → Add to the clip database)"), Some(clip_n as i64), open_tag, &[("save", t("Export as a PGN file"), "export-clip")], &mut act, "open-clip");
                if !lib.is_empty() { gfx::hline(&kit.painter(), inner_l, inner_r, y, pal.line_soft); }
            }
            // a list without a file (engine games, downloads, pasted games) has no other way back to it
            let memory = self.db_in_memory();
            if memory {
                if clip_n > 0 && lib.is_empty() { gfx::hline(&kit.painter(), inner_l, inner_r, y, pal.line_soft); }
                item(&mut kit, &mut y, "memory", "open", &self.db.title, &t("Not saved in a file yet. Open it and choose “Save as…” to keep the games."), Some(self.db.total as i64), true, &[], &mut act, "open-memory");
                if !lib.is_empty() { gfx::hline(&kit.painter(), inner_l, inner_r, y, pal.line_soft); }
            }
            if memory && lib.is_empty() {
            } else if lib.is_empty() && clip_n == 0 {
                none_line(&mut kit, &mut y, "open", &[(t("No databases yet."), None), (t("Add a PGN, ChessBase or Scid file"), Some("import")), (t("or"), None), (t("download games from Lichess or Chess.com"), Some("online"))], &mut act);
            } else {
                for (i, pth) in lib.iter().enumerate() {
                    if i > 0 { gfx::hline(&kit.painter(), inner_l, inner_r, y, pal.line_soft); }
                    let open_tag = self.db.total > 0 && self.db.kind == "user" && self.db.path == *pth;
                    let account = accounts.iter().find(|a| a.0 == *pth);
                    let mut acts = vec![("save", t("Export as a PGN file"), "export-user"), ("close", t("Remove from the list (the file is not deleted)"), "remove")];
                    if account.is_some() { acts.insert(0, ("refresh", t("Get new games"), "sync-one")); }
                    item(&mut kit, &mut y, pth, if account.is_some() { "user" } else { "open" }, &base_name(pth), account.map_or(pth, |a| &a.1), None, open_tag, &acts, &mut act, "open-user");
                }
            }
            y += 20.0;
            // 3. titled players' games
            group_head(&mut kit, &mut y, &t("Titled players' games"), &[("refresh", &td_button, "update-gm")], &mut act);
            let gm_open = self.db.total > 0 && self.db.kind == "gm";
            let gm_export = [("save", t("Export as a PGN file"), "export-gm")];
            let (gm_detail, gm_acts) = if gm_games.is_some() { (t("Over-the-board games, both players titled · feeds the opening tree"), &gm_export[..]) } else { (t("The file is missing. Unpack or install rsBase again to get it back."), &[][..]) };
            item(&mut kit, &mut y, "gm", "trophy", &t("Titled players, since 2020"), &gm_detail, gm_games, gm_open, gm_acts, &mut act, "open-gm");
            y += 20.0;
            // 4. amateur games
            group_head(&mut kit, &mut y, &t("Amateur games"), &[("download", &am_button, "am-dialog")], &mut act);
            match &am {
                Some((title, detail, n)) => {
                    let open_tag = self.db.total > 0 && self.db.kind == "am";
                    item(&mut kit, &mut y, "am", "user", title, detail, Some(*n), open_tag, &[("save", t("Export as a PGN file"), "export-am")], &mut act, "open-am");
                }
                None => none_line(&mut kit, &mut y, "user", &[(t("What do players of your strength play?"), None), (t("Download amateur games from Lichess"), Some("am-dialog"))], &mut act),
            }
            y += 44.0;
            kit.ui.allocate_rect(Rect::from_min_max(Pos2::new(body.left(), top), Pos2::new(body.right(), y)), egui::Sense::hover());
        });
        self.svg = svg;
        if act.is_none() && opening.is_none() && self.menu.is_none() && !super::typing(ctx) && !crate::wheel::dialog_open(ctx) && ctx.input_mut(|i| i.consume_key(egui::Modifiers::COMMAND, Key::F)) { act = Some(("all", String::new())); }
        match act {
            Some(("all", _)) => self.all_open(ctx),
            Some(("import", _)) => self.db_pick_file(ctx),
            Some(("open-cancel", _)) => self.db_cancel_open(),
            Some(("online", _)) => self.open_online(),
            Some(("sync", _)) => self.sync_start(None),
            Some(("sync-one", p)) => self.sync_start(Some(&p)),
            Some(("export-user", p)) => { let name = format!("{} (export)", base_name(&p).trim_end_matches(".pgn").trim_end_matches(".PGN")); self.export_db_file(&p, &name); }
            Some(("export-mine", _)) => { let mp = super::mygames::my_games_path().to_string_lossy().to_string(); self.export_db_file(&mp, &t("My analysed games")); }
            Some(("export-played", _)) => { let pp = super::mygames::played_path().to_string_lossy().to_string(); self.export_db_file(&pp, &t("Games against the engine")); }
            Some(("export-clip", _)) => { let cp = super::rowmenu::clip_path(); self.export_db_file(&cp, &t("Clip database")); }
            Some(("export-gm", _)) => { match self.gm_db_path() { Some(p) => self.export_db_file(&p, &t("Titled players since 2020")), None => self.show_toast(&t("The titled players' games need the rsengine database core"), true) } }
            Some(("open-user", p)) => {
                if self.db.total > 0 && self.db.kind == "user" && self.db.path == p { self.db.at_home = false; } else { self.db_open(ctx, &p, "user"); }
            }
            Some(("export-am", _)) => if let Some(h) = self.am_have() { let name = self.am_title(); self.export_db_file(&h.path.to_string_lossy(), &name); },
            Some(("open-am", _)) => {
                if self.db.total > 0 && self.db.kind == "am" { self.db.at_home = false; } else if let Some(h) = self.am_have() { self.db_open(ctx, &h.path.to_string_lossy(), "am"); }
            }
            Some(("am-dialog", _)) => self.am_dialog(),
            Some(("update-gm", _)) => self.td_open(ctx),
            Some(("open-gm", _)) => {
                if self.db.total > 0 && self.db.kind == "gm" { self.db.at_home = false; }
                else { self.db_open_gm(ctx); }
            }
            Some(("open-memory", _)) => self.db.at_home = false,
            Some(("remove", p)) => self.remove_library(&p),
            Some(("open-mine", _)) => {
                if self.db.total > 0 && self.db.kind == "mine" { self.db.at_home = false; } else { let mp = super::mygames::my_games_path().to_string_lossy().to_string(); self.db_open(ctx, &mp, "mine"); }
            }
            Some(("open-played", _)) => {
                if self.db.total > 0 && self.db.kind == "played" { self.db.at_home = false; } else { let pp = super::mygames::played_path().to_string_lossy().to_string(); self.db_open(ctx, &pp, "played"); }
            }
            Some(("open-clip", _)) => {
                if self.db.total > 0 && self.db.kind == "clip" { self.db.at_home = false; } else { let cp = super::rowmenu::clip_path(); self.db_open(ctx, &cp, "clip"); }
            }
            _ => {}
        }
    }

    /// The open database: toolbar, column heads, rows and status line
    fn db_list(&mut self, ui: &mut egui::Ui, body: Rect, ctx: &egui::Context) {
        let pal = self.pal;
        let area = Rect::from_min_max(Pos2::new(body.left() + 24.0, body.top() + 18.0), Pos2::new(body.right() - 24.0, body.bottom()));
        let p = ui.painter().clone();
        let mut svg = std::mem::take(&mut self.svg);
        let mut act: Option<&'static str> = None;
        let mut search_changed = false;
        let mut left_field = false;
        // ---- the toolbar wraps, with gaps of 8 between rows and 10 between items
        let bf = gfx::font(13.0, 500);
        let btn_w = |label: &str, icon: bool| 10.0 + if icon { 18.0 + 6.0 } else { 0.0 } + gfx::text_width(&p, label, bf.clone()) + 10.0 + 2.0;
        let title = self.db.title.clone();
        let tf = gfx::font(18.0, 600);
        let title_w = (gfx::text_width(&p, &title, tf.clone()) + 4.0).clamp(120.0, 360.0);
        // (key, basic width, share of the free width, maximum)
        let items: Vec<(&'static str, f32, f32, f32)> = vec![
            ("back", 10.0 + 16.0 + 6.0 + gfx::text_width(&p, &t("Databases"), bf.clone()) + 10.0 + 2.0 + 0.0, 0.0, 0.0),
            ("title", title_w + 10.0, 0.0, 0.0),
            ("filter", 200.0, 1.0, 300.0),
            ("result", 144.0, 0.0, 0.0),
            ("speed", 164.0, 0.0, 0.0),
            ("search", btn_w(&t("Search"), true), 0.0, 0.0),
            ("players", btn_w(&t("Players"), false), 0.0, 0.0),
            ("events", btn_w(&t("Tournaments"), false), 0.0, 0.0),
            ("openings", btn_w(&t("Openings"), false), 0.0, 0.0),
            ("tools", btn_w(&t("Tools"), false), 0.0, 0.0),
        ];
        let has_mask = self.mask_any();
        // saves the list as a new file; changes to this one need no button (see db_flush)
        let save_label = t("Save as…");
        let mut items = items;
        if has_mask { items.push(("clear", btn_w(&t("Clear filter"), false), 0.0, 0.0)); }
        items.extend([
            ("spacer", 0.0, 1.0, f32::INFINITY),
            ("openpgn", btn_w(&t("Open PGN"), true), 0.0, 0.0),
            ("online", btn_w(&t("Online"), true), 0.0, 0.0),
            ("save", btn_w(&save_label, true), 0.0, 0.0),
        ]);
        let rects = flex_wrap(&items, area.left(), area.right(), area.top(), 32.0, 10.0, 8.0);
        let tb_bottom = rects.iter().map(|r| r.1.bottom()).fold(area.top(), f32::max) + 14.0;
        {
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            for (key, r) in &rects {
                match *key {
                    "back" => {
                        let br = Rect::from_min_size(Pos2::new(r.left(), r.center().y - 15.0), Vec2::new(r.width(), 30.0));
                        let resp = kit.hit(br, "db-back", true);
                        gfx::box_rect(&p, br, 6.0, if resp.hovered() { pal.panel2 } else { Color32::TRANSPARENT }, pal.line);
                        kit.icon("prev", Pos2::new(br.left() + 11.0 + 8.0, br.center().y), 16.0, pal.muted);
                        gfx::text_in_line(&p, br.left() + 11.0 + 16.0 + 6.0, br.top(), 30.0, &t("Databases"), bf.clone(), pal.text);
                        if resp.clicked() { act = Some("home"); }
                    }
                    "title" => { let s = gfx::ellipsize(&p, &title, &tf, r.width() - 14.0); gfx::text_in_line(&p, r.left() + 4.0, r.top() + 5.2, 21.6, &s, tf.clone(), pal.text); }
                    "filter" => {
                        gfx::box_rect(&p, *r, 6.0, pal.well, pal.line_soft);
                        kit.icon("search", Pos2::new(r.left() + 9.0 + 8.0, r.center().y), 16.0, pal.muted);
                        let er = Rect::from_min_max(Pos2::new(r.left() + 32.0, r.top() + 6.0), Pos2::new(r.right() - 34.0, r.bottom() - 6.0));
                        let mut cui = kit.ui.new_child(egui::UiBuilder::new().max_rect(er));
                        let te = egui::TextEdit::singleline(&mut self.db.search).id(egui::Id::new("db-search")).frame(egui::Frame::NONE)
                            .font(gfx::font(14.0, 400)).text_color(pal.text).hint_text(egui::RichText::new(t("Search player, event, ECO")).color(pal.faint)).desired_width(er.width()).char_limit(200).margin(egui::Margin::ZERO);
                        let resp = cui.add_sized(er.size(), te);
                        if resp.changed() { search_changed = true; }
                        if resp.lost_focus() && ctx.input(|i| i.key_pressed(Key::Escape)) { left_field = true; }
                        if self.db.term_help.is_none() && resp.has_focus() && ctx.input(|i| i.key_pressed(Key::ArrowDown)) { self.db.term_help = Some(None); }
                        let hr = Rect::from_center_size(Pos2::new(r.right() - 17.0, r.center().y), Vec2::splat(24.0));
                        let resp = kit.hit(hr, "db-terms", true);
                        let c = if resp.hovered() || self.db.term_help.is_some() { pal.text } else { pal.muted };
                        p.circle_stroke(hr.center(), 8.0, egui::Stroke::new(1.3, c));
                        gfx::text_center(&p, hr.center(), "?", gfx::font(12.0, 600), c);
                        crate::a11y::label(&resp, &t("Search terms and examples (arrow down in the field)"));
                        if resp.clicked() { self.db.term_help = if self.db.term_help.is_some() { None } else { Some(None) }; self.db.result_open = false; self.db.speed_open = false; }
                        resp.on_hover_text(t("Search terms and examples (arrow down in the field)"));
                    }
                    "result" => {
                        let resp = kit.hit(*r, "db-res", true);
                        gfx::box_rect(&p, *r, 6.0, if resp.hovered() { pal.panel2 } else { pal.well }, pal.line_soft);
                        let result = self.mask_in_use().1;
                        let label = if result == 0 { t("All results") } else if result == 3 { "½-½".into() } else { RESULTS[result].to_string() };
                        gfx::text_in_line(&p, r.left() + 11.0, r.top(), 32.0, &label, gfx::fit_font(&p, &label, &[14.0, 13.0, 12.0], 400, r.width() - 40.0), pal.text);
                        kit.icon("caret", Pos2::new(r.right() - 10.0 - 7.0, r.center().y), 14.0, pal.muted);
                        if resp.clicked() { self.db.result_open = !self.db.result_open; self.db.speed_open = false; }
                    }
                    "speed" => {
                        let resp = kit.hit(*r, "db-speed", true);
                        gfx::box_rect(&p, *r, 6.0, if resp.hovered() { pal.panel2 } else { pal.well }, pal.line_soft);
                        let f = gfx::font(14.0, 400);
                        let on = self.mask_in_use().0.map(|m| m.speeds).unwrap_or_default();
                        let label = if on.is_empty() { t("All speeds") } else { crate::pattern::speed_names(&on) };
                        gfx::text_in_line(&p, r.left() + 11.0, r.top(), 32.0, &gfx::ellipsize(&p, &label, &f, r.width() - 40.0), f, pal.text);
                        kit.icon("caret", Pos2::new(r.right() - 10.0 - 7.0, r.center().y), 14.0, pal.muted);
                        if resp.clicked() { self.db.speed_open = !self.db.speed_open; self.db.result_open = false; }
                    }
                    "spacer" => {}
                    k => {
                        let (label, icon) = match k { "search" => (t("Search"), Some("search")), "players" => (t("Players"), None), "events" => (t("Tournaments"), None), "openings" => (t("Openings"), None), "tools" => (t("Tools"), None),
                            "clear" => (t("Clear filter"), None), "openpgn" => (t("Open PGN"), Some("open")), "online" => (t("Online"), Some("download")), _ => (save_label.clone(), Some("save")) };
                        let br = Rect::from_min_size(Pos2::new(r.left(), r.center().y - 15.0), Vec2::new(r.width(), 30.0));
                        let resp = kit.hit(br, ("db-tb", k), true);
                        // the button of the open list has the accent colour
                        let on = self.db.index == Some(k);
                        let (bg, border) = if on { (pal.accent_soft, pal.accent_line) } else { (if resp.hovered() { pal.panel2 } else { Color32::TRANSPARENT }, pal.line) };
                        gfx::box_rect(&p, br, 6.0, bg, border);
                        let mut x = br.left() + 11.0;
                        if let Some(ic) = icon { kit.icon(ic, Pos2::new(x + 9.0, br.center().y), 18.0, pal.muted); x += 18.0 + 6.0; }
                        let tip = match k { "players" => t("Player index (Ctrl+P)"), "events" => t("Tournament index (Ctrl+T)"), "openings" => t("Opening index (Ctrl+E)"), _ => String::new() };
                        if !tip.is_empty() && resp.hovered() { resp.clone().on_hover_text(tip); }
                        gfx::text_in_line(&p, x, br.top(), 30.0, &label, if on { gfx::font(13.0, 600) } else { bf.clone() }, pal.text);
                        if resp.clicked() { act = Some(k); }
                    }
                }
            }
        }
        // ---- the filters in use, as small labels
        let mut tb_bottom = self.terms_message(&p, area, tb_bottom);
        let chips: Vec<String> = self.mask_chips();
        if !chips.is_empty() {
            let cf = gfx::font(12.0, 400);
            let mut x = area.left();
            for c in &chips {
                // a label wider than the row is cut with "…"
                let c = &gfx::ellipsize(&p, c, &cf, area.width() - 20.0);
                let w = gfx::text_width(&p, c, cf.clone()) + 20.0;
                if x > area.left() && x + w > area.right() { x = area.left(); tb_bottom += 25.4 + 6.0; }
                let r = Rect::from_min_size(Pos2::new(x, tb_bottom), Vec2::new(w, 25.4));
                gfx::fill_rect(&p, r, 12.7, pal.panel2);
                gfx::text_in_line(&p, x + 10.0, tb_bottom + 4.0, 17.4, c, cf.clone(), pal.text);
                x += w + 6.0;
            }
            tb_bottom += 25.4 + 10.0;
        }
        if self.db.index.is_some() {
            self.svg = svg;
            self.db_index(ui, Rect::from_min_max(Pos2::new(area.left(), tb_bottom), Pos2::new(area.right(), body.bottom() - 10.0 - 32.0 - 10.0)));
            svg = std::mem::take(&mut self.svg);
        }
        // ---- the table: head of 33, the rows, status line of 32, and 10 below it
        let show = self.db.index.is_none();
        let frame = Rect::from_min_max(Pos2::new(area.left(), if show { tb_bottom } else { body.bottom() - 10.0 - 32.0 - 33.0 }), Pos2::new(area.right(), body.bottom() - 10.0));
        let head = Rect::from_min_size(frame.min, Vec2::new(frame.width(), 33.0));
        let status = Rect::from_min_max(Pos2::new(frame.left(), frame.bottom() - 32.0), frame.max);
        let list = Rect::from_min_max(Pos2::new(frame.left(), head.bottom()), Pos2::new(frame.right(), status.top()));
        if show {
            p.rect_filled(head, egui::CornerRadius { nw: 8, ne: 8, sw: 0, se: 0 }, pal.panel);
            p.rect_filled(list, 0.0, pal.panel);
            gfx::hline(&p, head.left(), head.right(), head.bottom() - 1.0, pal.line);
        }
        p.rect_filled(status, egui::CornerRadius { nw: 0, ne: 0, sw: 8, se: 8 }, pal.panel);
        gfx::hline(&p, status.left(), status.right(), status.top(), pal.line_soft);
        let mut cols: Vec<Col> = COLS.iter().filter(|c| match c.0 { "Medals" => self.db.medal_games > 0, "Interest" => self.db.sort.0 == "Interest", _ => true }).copied().collect();
        // a list too narrow for all columns and readable names goes without the time control
        let mut xs = col_xs(&cols, frame.left(), frame.width());
        if xs[2] - xs[1] < 100.0 && self.db.sort.0 != "Time" {
            cols.retain(|c| c.0 != "Time");
            xs = col_xs(&cols, frame.left(), frame.width());
        }
        {
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            for (i, (key, label, _, _, num)) in cols.iter().enumerate() {
                if !show { break; }
                let cr = Rect::from_min_max(Pos2::new(xs[i], head.top()), Pos2::new(xs[i + 1], head.top() + 32.0));
                let sortable = *key != "Medals";
                let resp = kit.hit(cr, ("db-th", i), sortable);
                let sorted = self.db.sort.0 == *key;
                let c = if sorted || (sortable && resp.hovered()) { pal.text } else { pal.faint };
                let lf = gfx::font(12.0, 500);
                let text = t(label);
                let arrow = if sorted { if self.db.sort.1 > 0 { " ▲" } else { " ▼" } } else { "" };
                let aw = if sorted { gfx::text_width(&p, arrow, gfx::font(9.0, 500)) } else { 0.0 };
                let tw = gfx::text_width(&p, &text, lf.clone());
                let x = if *num { cr.right() - 10.0 - tw - aw } else { cr.left() + 10.0 };
                let r = gfx::text_in_line(&p, x, cr.top(), 32.0, &gfx::ellipsize(&p, &text, &lf, cr.width() - 20.0), lf, c);
                if sorted { gfx::text_in_line(&p, r.right(), cr.top() + 1.0, 32.0, arrow, gfx::font(9.0, 500), pal.accent); }
                if resp.clicked() && sortable { act = Some(cols[i].0); }
            }
            // status line
            let sf = gfx::font(12.0, 400);
            let count = tv("{shown} / {total} games", &[("shown", &format_int(self.db.view as i64)), ("total", &format_int(self.db.total as i64))]);
            let cw = gfx::text_width(&p, &count, sf.clone());
            gfx::text_in_line(&p, status.right() - 12.0 - cw, status.top() + 1.0, 31.0, &count, sf.clone(), pal.muted);
            let st = gfx::ellipsize(&p, &self.db.status, &sf, status.width() - 24.0 - cw - 20.0);
            gfx::text_in_line(&p, status.left() + 12.0, status.top() + 1.0, 31.0, &st, sf, pal.muted);
        }
        self.svg = svg;
        // ---- rows (only the visible ones are drawn)
        let mut open_row: Option<usize> = None;
        let mut need_pages: Vec<usize> = vec![];
        let mut click: Option<(usize, egui::Modifiers)> = None;
        let mut menu_at: Option<(usize, Pos2)> = None;
        let list = if show { list } else { Rect::from_min_size(list.min, Vec2::ZERO) };
        let mut child = ui.new_child(egui::UiBuilder::new().max_rect(list));
        child.set_clip_rect(list);
        let view = if show { self.db.view } else { 0 };
        let mut sa = egui::ScrollArea::vertical().id_salt(("db-rows", self.db.path.clone())).auto_shrink([false, false]);
        if let Some(i) = self.db.scroll_to.take() {
            let off = child.ctx().data(|d| d.get_temp::<f32>(egui::Id::new("db-off"))).unwrap_or(0.0);
            let top = i as f32 * ROW_H;
            if top < off { sa = sa.vertical_scroll_offset(top); } else if top + ROW_H > off + list.height() { sa = sa.vertical_scroll_offset(top + ROW_H - list.height()); }
        }
        let out = sa.show_viewport(&mut child, |ui, vp| {
            ui.set_min_height(view as f32 * ROW_H);
            let first = (vp.top() / ROW_H).floor().max(0.0) as usize;
            let last = (((vp.bottom()) / ROW_H).ceil() as usize + 1).min(view);
            let p = ui.painter().clone();
            let origin = ui.min_rect().min;
            let f = gfx::font(13.0, 400);
            for i in first.saturating_sub(0)..last {
                let rr = Rect::from_min_size(Pos2::new(origin.x, origin.y + i as f32 * ROW_H), Vec2::new(list.width(), ROW_H));
                let Some(row) = self.db.rows.get(&i) else {
                    need_pages.push(i / PAGE);
                    gfx::hline(&p, rr.left(), rr.right(), rr.bottom() - 1.0, theme::with_alpha(pal.line_soft, 0.35));
                    continue;
                };
                let resp = ui.interact(rr, ui.id().with(("dbrow", i)), egui::Sense::click()); crate::a11y::named(&resp);
                let sel = self.db.selected == Some(i);
                let marked = self.db.marked.contains(&i);
                if sel { p.rect_filled(rr, 0.0, pal.accent_soft); }
                else if marked { p.rect_filled(rr, 0.0, pal.panel3); p.rect_filled(Rect::from_min_size(rr.min, Vec2::new(2.0, ROW_H)), 0.0, pal.muted); }
                else if resp.hovered() { p.rect_filled(rr, 0.0, pal.panel2); }
                gfx::hline(&p, rr.left(), rr.right(), rr.bottom() - 1.0, pal.line_soft);
                for (c, (key, _, _, _, num)) in cols.iter().enumerate() {
                    let mut v = row.cell(key);
                    if *key == "Result" && v == "1/2-1/2" { v = "½-½".into(); }
                    if v == "?" || v == "????.??.??" { v.clear(); }
                    if v.is_empty() { continue; }
                    let cx0 = xs[c] - frame.left() + rr.left();
                    let cx1 = xs[c + 1] - frame.left() + rr.left();
                    let w = cx1 - cx0 - 20.0;
                    let col = if *num || matches!(*key, "Medals" | "Time") { pal.muted } else { pal.text };
                    let s = gfx::ellipsize(&p, &v, &f, w);
                    let tw = gfx::text_width(&p, &s, f.clone());
                    let x = if *num { cx1 - 10.0 - tw } else { cx0 + 10.0 };
                    gfx::text_in_line(&p, x, rr.top(), ROW_H - 1.0, &s, f.clone(), col);
                }
                if resp.secondary_clicked() { menu_at = Some((i, resp.interact_pointer_pos().unwrap_or(rr.center()))); }
                if resp.double_clicked() { open_row = Some(i); }
                else if resp.clicked() { click = Some((i, ui.ctx().input(|i| i.modifiers))); }
            }
        });
        child.ctx().data_mut(|d| d.insert_temp(egui::Id::new("db-off"), out.state.offset().y));
        if show && view == 0 && !self.db.reqs.values().any(|r| matches!(r, Req::Filter(_) | Req::Open(..))) {
            let text = if self.db.total > 0 { t("No games match these criteria") } else { t("No games.") };
            let f = gfx::font(13.5, 400);
            let p = child.painter().clone();
            let w = gfx::text_width(&p, &text, f.clone());
            gfx::text_in_line(&p, list.center().x - w / 2.0, list.top() + 40.0, 20.0, &text, f, pal.muted);
        }
        // ---- actions
        if let Some((i, m)) = click {
            if m.ctrl || m.command { if !self.db.marked.remove(&i) { self.db.marked.insert(i); } self.db.selected = Some(i); }
            else if m.shift && self.db.selected.is_some() {
                let s = self.db.selected.unwrap();
                let (a, b) = if s < i { (s, i) } else { (i, s) };
                if b - a + 1 > MARK_MAX { self.show_toast(&tv("At most {MARK_MAX} games at once", &[("MARK_MAX", &format_int(MARK_MAX as i64))]), false); }
                else { self.db.marked = (a..=b).collect(); }
            } else { self.db.selected = Some(i); self.db.marked = [i].into_iter().collect(); }
            self.db.focus_list = true;
        }
        if let Some(i) = open_row { self.db.selected = Some(i); self.db_open_at(i); }
        if let Some((i, at)) = menu_at { self.db.focus_list = true; self.open_row_menu(i, at); }
        if let Some(txt) = self.db.copy_text.take() { ctx.copy_text(txt); }
        need_pages.sort(); need_pages.dedup();
        for pg in need_pages {
            if self.db.pages.contains(&pg) { continue; }
            let tok = self.db.token;
            if self.db_request("rows", &[(pg * PAGE).to_string(), PAGE.to_string()], Req::Rows(pg, tok)) { self.db.pages.insert(pg); }
        }
        if search_changed { self.db_apply_filter(); }
        match act {
            Some("home") => self.db_go_home(),
            Some("openpgn") => self.db_pick_file(ctx),
            Some("save") => {
                let name = self.db_file_name();
                if let Some(pth) = rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(&name).save_file() { let s = pth.to_string_lossy().to_string(); self.db_request("export", &[s.clone()], Req::SaveAs(s)); }
            }
            Some("players") => self.db_toggle_index("players"),
            Some("events") => self.db_toggle_index("events"),
            Some("openings") => self.db_toggle_index("openings"),
            Some("clear") => self.mask_clear(),
            Some("search") => self.open_mask(),
            Some("tools") => { if let Some((_, r)) = rects.iter().find(|x| x.0 == "tools") { self.open_tools_menu(*r); } }
            Some("online") => self.open_online(),
            Some(key) => { if let Some(c) = COLS.iter().find(|c| c.0 == key) { self.db_sort_by(c.0); } }
            None => {}
        }
        // the menu of results; the Escape that closes a menu does nothing else
        let menu_was_open = self.db.result_open || self.db.speed_open;
        if self.db.result_open {
            if let Some((_, r)) = rects.iter().find(|x| x.0 == "result") { self.db_result_menu(ui, *r); }
        }
        if let Some((_, r)) = rects.iter().find(|x| x.0 == "filter") { self.terms_help(ui, *r); }
        if self.db.speed_open {
            if let Some((_, r)) = rects.iter().find(|x| x.0 == "speed") { self.db_speed_menu(ui, *r); }
        }
        // keys: ↑/↓ move, Enter opens, Ctrl+A selects all
        if self.db.focus_list && !super::typing(ctx) && !crate::wheel::dialog_open(ctx) && !menu_was_open && !self.db.result_open && !self.db.speed_open && self.db.term_help.is_none() && self.db.form.is_none() && self.db.confirm.is_none() && self.db.copy_to.is_none() && self.db.names.is_none() && self.menu.is_none() && self.db.dossier.is_none() && self.db.dossier_ask.is_none() && !self.jobs.any() {
            super::free_keys(ctx);
            // Ctrl+C arrives as a copy event and never as a key
            // the games are not on the screen while the players or tournaments are listed
            let shown = self.db.index.is_none();
            if shown && ctx.input(|i| i.events.iter().any(|e| matches!(e, egui::Event::Copy))) { self.pick_start("copy"); }
            let keys: Vec<(Key, egui::Modifiers)> = ctx.input(|i| i.events.iter().filter_map(|e| if let egui::Event::Key { key, pressed: true, modifiers, .. } = e { Some((*key, *modifiers)) } else { None }).collect());
            for (k, m) in keys.into_iter().filter(|k| shown || !matches!(k.0, Key::Enter | Key::A | Key::Delete)) {
                let cur = self.db.selected;
                match k {
                    Key::ArrowDown | Key::ArrowUp | Key::PageDown | Key::PageUp | Key::Home | Key::End if view > 0 => {
                        let page = (list.height() / ROW_H).floor().max(1.0) as isize;
                        let c = cur.map(|x| x as isize).unwrap_or(-1);
                        let n = match k { Key::ArrowDown => c + 1, Key::ArrowUp => c - 1, Key::PageDown => c + page, Key::PageUp => c - page, Key::Home => 0, _ => view as isize - 1 }.clamp(0, view as isize - 1) as usize;
                        self.db.selected = Some(n); self.db.marked = [n].into_iter().collect(); self.db.scroll_to = Some(n);
                    }
                    Key::Enter => if let Some(i) = cur { self.db_open_at(i); },
                    Key::A if m.ctrl || m.command => {
                        let n = view.min(MARK_MAX);
                        self.db.marked = (0..n).collect();
                        if self.db.selected.is_none() && n > 0 { self.db.selected = Some(0); }
                        self.show_toast(&tn("{n} game picked", "{n} games picked", n as i64, &[]), false);
                    }
                    // Esc in the search field leaves only the field; the next one leaves the list
                    Key::Escape if left_field => {}
                    Key::Escape => { if self.db.index.is_some() { self.db.index = None; } else { self.db_go_home(); } }
                    Key::L if m.ctrl || m.command => self.db.index = None,
                    Key::P if m.ctrl || m.command => self.db_toggle_index("players"),
                    Key::F if (m.ctrl || m.command) && !m.shift => self.open_mask(),
                    Key::Z if m.ctrl || m.command => self.undelete_last(),
                    Key::Delete => self.pick_start("delete"),
                    Key::T if m.ctrl || m.command => self.db_toggle_index("events"),
                    Key::E if m.ctrl || m.command => self.db_toggle_index(if m.shift { "endings" } else { "openings" }),
                    _ => {}
                }
            }
        }
    }

    /// Is the open list one that has no file?
    fn db_in_memory(&self) -> bool { self.db.total > 0 && self.db.path.is_empty() }

    /// Back to the list of databases. The changes go into the file now.
    fn db_go_home(&mut self) {
        self.db.at_home = true;
        self.db.clip_count = None;
        if self.db_unsaved() > 0 && self.db.after_save.is_none() { self.db_flush("stay"); }
    }

    /// The list of players, tournaments, openings or endgames
    fn db_index(&mut self, ui: &mut egui::Ui, r: Rect) {
        let pal = self.pal;
        let p = ui.painter().clone();
        gfx::box_rect(&p, r, 6.0, pal.panel, pal.line_soft);
        let (players, endings) = (self.db.index == Some("players"), self.db.index == Some("endings"));
        let openings = endings || self.db.index == Some("openings");
        let inner = Rect::from_min_max(Pos2::new(r.left() + 1.0 + 8.0, r.top() + 1.0), Pos2::new(r.right() - 1.0 - 8.0, r.bottom() - 1.0 - 8.0));
        let cw = inner.width() - 16.0;
        // The column widths, with gaps of 12. Players: name (at least 150), then 80 110 70 110 110. Tournaments: name
        // (at least 158) and place (at least 98) share the rest 2:1, then 100 70 70 110.
        let cols: Vec<(f32, bool)> = if players {
            let fixed = 80.0 + 110.0 + 70.0 + 110.0 + 110.0 + 5.0 * 12.0;
            vec![((cw - fixed).max(150.0), false), (80.0, true), (110.0, true), (70.0, true), (110.0, true), (110.0, true)]
        } else if openings {
            let fixed = 80.0 + 3.0 * 70.0 + 80.0 + 110.0 + 6.0 * 12.0;
            vec![((cw - fixed).max(150.0), false), (80.0, true), (70.0, true), (70.0, true), (70.0, true), (80.0, true), (110.0, true)]
        } else {
            let fixed = 100.0 + 70.0 + 70.0 + 110.0 + 5.0 * 12.0;
            let fr = ((cw - fixed) / 3.0).max(60.0);
            vec![((fr * 2.0).max(158.0), false), ((fr).max(98.0), false), (100.0, true), (70.0, true), (70.0, true), (110.0, true)]
        };
        let mut xs = vec![inner.left() + 8.0];
        for (w, _) in &cols { let x = *xs.last().unwrap() + w + 12.0; xs.push(x); }
        let heads: Vec<(String, Option<&'static str>)> = if players {
            vec![(t("Player"), Some("name")), (t("Games"), Some("n")), (t("White / Black"), None), (t("Score"), Some("score")), (t("Peak Elo"), Some("elo")), (t("Years"), None)]
        } else if openings {
            vec![(if endings { t("Endgame") } else { t("Opening") }, Some("eco")), (t("Games"), Some("n")), ("1-0".into(), Some("w")), ("½-½".into(), Some("d")), ("0-1".into(), Some("b")), (t("Average Elo"), Some("elo")), (t("Years"), None)]
        } else {
            vec![(t("Tournament"), Some("name")), (t("Place"), None), (t("Year"), Some("last")), (t("Games"), Some("n")), (t("Players"), None), (t("Crosstable"), None)]
        };
        let cur_sort = if openings { if self.db.opening_sort.is_empty() { "n" } else { self.db.opening_sort } } else if players { if self.db.player_sort.is_empty() { "n" } else { self.db.player_sort } } else if self.db.event_sort.is_empty() { "last" } else { self.db.event_sort };
        let mut sort_click: Option<&'static str> = None;
        let mut pick: Option<String> = None;
        let mut table_click: Option<String> = None;
        let hf = gfx::font(12.0, 400);
        let f = gfx::font(13.0, 400);
        let years = |a: u64, b: u64| if a == 0 { String::new() } else if a == b { a.to_string() } else { format!("{a}–{b}") };
        let mut svg = std::mem::take(&mut self.svg);
        let mut child = ui.new_child(egui::UiBuilder::new().max_rect(inner));
        child.set_clip_rect(inner);
        let head_h = 9.0 + 15.6 + 9.0 + 1.0;
        egui::ScrollArea::vertical().id_salt(("db-index", self.db.index)).auto_shrink([false, false]).show(&mut child, |ui| {
            let p = ui.painter().clone();
            let top = ui.cursor().min.y;
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            let mut y = top + head_h;
            let lines = |p: &egui::Painter, s: &str, w: f32| gfx::galley_lines(p, s, gfx::font(13.0, 400), pal.text, w, 18.85).rows.len().max(1);
            // one line of text cells; the whole row can be clicked
            let row = |kit: &mut Kit, y: f32, i: usize, cells: &[String]| {
                let rr = Rect::from_min_size(Pos2::new(inner.left(), y), Vec2::new(inner.width(), 32.8));
                let resp = kit.hit(rr, ("prow", i), true);
                if resp.hovered() { gfx::fill_rect(&p, rr, 6.0, pal.panel2); }
                for (c, txt) in cells.iter().enumerate() {
                    let (w, num) = cols[c];
                    let s = gfx::ellipsize(&p, txt, &f, w);
                    let x = if num { xs[c] + w - gfx::text_width(&p, &s, f.clone()) } else { xs[c] };
                    gfx::text_in_line(&p, x, y + 7.0, 18.85, &s, f.clone(), pal.text);
                }
                resp
            };
            if openings {
                for (i, o) in self.db.openings.iter().enumerate() {
                    let known = o.res.iter().sum::<u64>();
                    let pct = |k: usize| if known > 0 { crate::i18n::pct((o.res[k] as f64 * 100.0 / known as f64).round() as i64) } else { String::new() };
                    let resp = row(&mut kit, y, i, &[o.name.clone(), format_int(o.n as i64), pct(0), pct(1), pct(2), if o.elo > 0 { o.elo.to_string() } else { String::new() }, years(o.first, o.last)]);
                    if resp.hovered() { resp.clone().on_hover_text(if endings { t("List the games with this endgame") } else { t("List the games with this opening") }); }
                    if resp.clicked() { pick = Some(o.eco.clone()); }
                    y += 32.8;
                }
                if self.db.openings.is_empty() && self.db.index_ready { gfx::text_in_line(&p, inner.left() + 8.0, y + 12.0, 20.0, &if endings { t("No game came to an endgame.") } else { t("The games have no ECO codes.") }, gfx::font(13.0, 400), pal.muted); y += 44.0; }
            } else if players {
                for (i, pl) in self.db.players.iter().take(INDEX_LIMIT).enumerate() {
                    let resp = row(&mut kit, y, i, &[pl.name.clone(), format_int(pl.n as i64), format!("{} / {}", pl.w, pl.b),
                        if pl.known > 0 { crate::i18n::pct((pl.score / pl.known as f64 * 100.0).round() as i64) } else { String::new() },
                        if pl.elo > 0 { pl.elo.to_string() } else { String::new() }, years(pl.first, pl.last)]);
                    if resp.hovered() { resp.clone().on_hover_text(tv("List {name}’s games (right-click: player dossier)", &[("name", &pl.name)])); }
                    if resp.clicked() { pick = Some(pl.name.clone()); }
                    y += 32.8;
                }
                if self.db.index_total > INDEX_LIMIT {
                    gfx::text_in_line(&p, inner.left() + 8.0, y + 10.0, 17.4, &tv("Showing the first {LIMIT} players (of {total}). Use search to narrow it down.", &[("LIMIT", &INDEX_LIMIT.to_string()), ("total", &format_int(self.db.index_total as i64))]), gfx::font(12.0, 400), pal.muted);
                    y += 40.0;
                }
            } else {
                for (i, ev) in self.db.events.iter().take(INDEX_LIMIT).enumerate() {
                    let site = place_text(&ev.site);
                    let nl = lines(&p, &ev.name, cols[0].0);
                    let sl = lines(&p, site, cols[1].0);
                    let h = (nl.max(sl) as f32 * 18.85).max(28.0) + 14.0;
                    let mid = y + h / 2.0;
                    // the name is a link, underlined and in the accent colour when the mouse is over it
                    let ng = gfx::galley_lines(&p, &ev.name, f.clone(), pal.text, cols[0].0, 18.85);
                    let nh = ng.rows.len() as f32 * 18.85;
                    let nr = Rect::from_min_size(Pos2::new(xs[0], mid - nh / 2.0), Vec2::new(ng.size().x.min(cols[0].0), nh));
                    let resp = kit.hit(nr, ("ev", i), true);
                    let nc = if resp.hovered() { pal.accent } else { pal.text };
                    let ng = gfx::galley_lines(&p, &ev.name, f.clone(), nc, cols[0].0, 18.85);
                    gfx::paint_lines(&p, xs[0], mid - nh / 2.0, 18.85, 13.0, ng, nc);
                    if resp.hovered() { let uy = (nr.bottom() - 2.0).round() + 0.5; p.line_segment([Pos2::new(nr.left(), uy), Pos2::new(nr.right(), uy)], egui::Stroke::new(1.0, pal.accent)); resp.clone().on_hover_text(t("List the games of this tournament")); }
                    if resp.clicked() { pick = Some(ev.name.clone()); }
                    let sg = gfx::galley_lines(&p, site, f.clone(), pal.muted, cols[1].0, 18.85);
                    let sh = sg.rows.len() as f32 * 18.85;
                    gfx::paint_lines(&p, xs[1], mid - sh / 2.0, 18.85, 13.0, sg, pal.muted);
                    for (c, txt) in [(2, years(ev.first, ev.last)), (3, format_int(ev.n as i64)), (4, ev.players.to_string())] {
                        let (w, _) = cols[c];
                        gfx::text_in_line(&p, xs[c] + w - gfx::text_width(&p, &txt, f.clone()), mid - 9.4, 18.85, &txt, f.clone(), pal.text);
                    }
                    // the button for the crosstable
                    let bf = gfx::font(12.5, 500);
                    let bw = gfx::text_width(&p, &t("Table"), bf.clone()) + 22.0 + 2.0;
                    let br = Rect::from_min_size(Pos2::new(xs[5] + cols[5].0 - bw, mid - 14.0), Vec2::new(bw, 28.0));
                    let bresp = kit.hit(br, ("ev-table", i), true);
                    gfx::box_rect(&p, br, 6.0, if bresp.hovered() { pal.panel2 } else { Color32::TRANSPARENT }, pal.line);
                    gfx::text_center(&p, br.center(), &t("Table"), bf, pal.text);
                    if bresp.clicked() { table_click = Some(ev.name.clone()); }
                    y += h;
                }
                if self.db.events.is_empty() && self.db.index_ready { gfx::text_in_line(&p, inner.left() + 8.0, y + 12.0, 20.0, &t("The games have no Event information."), gfx::font(13.0, 400), pal.muted); y += 44.0; }
                if self.db.index_total > INDEX_LIMIT {
                    gfx::text_in_line(&p, inner.left() + 8.0, y + 10.0, 17.4, &tv("Showing the first {LIMIT} tournaments.", &[("LIMIT", &INDEX_LIMIT.to_string())]), gfx::font(12.0, 400), pal.muted);
                    y += 40.0;
                }
            }
            // the head stays in place and is therefore drawn last, over the rows that scrolled under it
            let vis = kit.ui.clip_rect();
            let hr = Rect::from_min_size(Pos2::new(inner.left(), vis.top().max(top)), Vec2::new(inner.width(), head_h));
            p.rect_filled(hr, 0.0, pal.panel);
            gfx::hline(&p, hr.left(), hr.right(), hr.bottom() - 1.0, pal.line_soft);
            for (c, (label, key)) in heads.iter().enumerate() {
                let (w, num) = cols[c];
                let tw = gfx::text_width(&p, label, hf.clone());
                let x = if num { xs[c] + w - tw } else { xs[c] };
                let cr = Rect::from_min_size(Pos2::new(x, hr.top() + 9.0), Vec2::new(tw, 15.6));
                let sorted = key.is_some_and(|k| k == cur_sort);
                let resp = if key.is_some() { Some(kit.hit(cr.expand(4.0), ("pth", c), true)) } else { None };
                let col = if sorted || resp.as_ref().is_some_and(|r| r.hovered()) { pal.text } else { pal.muted };
                gfx::text_in_line(&p, x, hr.top() + 9.0, 15.6, label, hf.clone(), col);
                if resp.is_some_and(|r| r.clicked()) { sort_click = *key; }
            }
            kit.ui.allocate_rect(Rect::from_min_max(Pos2::new(inner.left(), top), Pos2::new(inner.right(), y)), egui::Sense::hover());
        });
        self.svg = svg;
        if let Some(k) = sort_click { if openings { self.db.opening_sort = k; } else if players { self.db.player_sort = k; } else { self.db.event_sort = k; } self.db_request_index(); }
        if let Some(name) = table_click { self.db_event_request(name, String::new()); }
        if let Some(name) = pick {
            if endings { self.mask_pick_ending(name); } else if openings { self.mask_pick_eco(name); } else if players { self.mask_pick_player(name); } else { self.mask_pick_event(name); }
            self.db.index = None;
            self.db_apply_filter();
        }
    }

    /// The choices of the result filter, under its box
    fn db_result_menu(&mut self, ui: &mut egui::Ui, anchor: Rect) {
        let pal = self.pal;
        let layer = crate::overflow::layer(egui::LayerId::new(egui::Order::Foreground, egui::Id::new("db-res-menu")));
        let p = ui.painter().clone().with_layer_id(layer);
        let opts = [t("All results"), "1-0".to_string(), "0-1".to_string(), "½-½".to_string()];
        let item_h = 30.0;
        let r = Rect::from_min_size(Pos2::new(anchor.left(), anchor.bottom() + 4.0), Vec2::new(anchor.width().max(160.0), 12.0 + opts.len() as f32 * item_h));
        let back = ui.interact(ui.max_rect(), egui::Id::new("db-res-back"), egui::Sense::click());
        let mut close = back.clicked() && !r.contains(back.interact_pointer_pos().unwrap_or(r.center())) || ui.ctx().input(|i| i.key_pressed(Key::Escape));
        gfx::shadow(&p, r, 8.0, pal.shadow_a);
        gfx::box_rect(&p, r, 8.0, if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg }, pal.line);
        let mut pick = None;
        let cur = self.mask_in_use().1;
        let cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
        for (i, o) in opts.iter().enumerate() {
            let ir = Rect::from_min_size(Pos2::new(r.left() + 6.0, r.top() + 6.0 + i as f32 * item_h), Vec2::new(r.width() - 12.0, item_h));
            let resp = cui.interact(ir, egui::Id::new(("db-res-o", i)), egui::Sense::click()); crate::a11y::named(&resp);
            if resp.hovered() || i == cur { gfx::fill_rect(&p, ir, 4.0, if i == cur { pal.accent_soft } else { pal.panel2 }); }
            gfx::text_in_line(&p, ir.left() + 10.0, ir.top(), item_h, o, gfx::font(13.0, 400), pal.text);
            if resp.clicked() { pick = Some(i); }
        }
        if let Some(i) = pick { close = true; if i != cur { self.terms_to_mask(); self.db.result = i; self.db_apply_filter(); } }
        if close { self.db.result_open = false; }
    }

    /// The menu of time controls. Several classes can be ticked, and the first line removes the filter. It changes
    /// the classes of the search mask, so the dialog, the labels above the list and "Clear filter" all show the same.
    fn db_speed_menu(&mut self, ui: &mut egui::Ui, anchor: Rect) {
        let pal = self.pal;
        let layer = crate::overflow::layer(egui::LayerId::new(egui::Order::Foreground, egui::Id::new("db-speed-menu")));
        let p = ui.painter().clone().with_layer_id(layer);
        // the slowest first, the unknown ones last
        let opts: Vec<(&str, String)> = std::iter::once(("", t("All speeds")))
            .chain(["classical", "rapid", "blitz", "bullet", "correspondence", "unknown"].iter().map(|k| (*k, crate::pattern::speed_names(&[k.to_string()])))).collect();
        let f = gfx::font(13.0, 400);
        let item_h = 30.0;
        let w = opts.iter().map(|o| gfx::text_width(&p, &o.1, f.clone()) + 12.0 + 20.0 + 24.0).fold(anchor.width(), f32::max);
        let r = Rect::from_min_size(Pos2::new(anchor.left(), anchor.bottom() + 4.0), Vec2::new(w, 12.0 + opts.len() as f32 * item_h));
        let back = ui.interact(ui.max_rect(), egui::Id::new("db-speed-back"), egui::Sense::click());
        let close = back.clicked() && !r.contains(back.interact_pointer_pos().unwrap_or(r.center())) || ui.ctx().input(|i| i.key_pressed(Key::Escape));
        gfx::shadow(&p, r, 8.0, pal.shadow_a);
        gfx::box_rect(&p, r, 8.0, if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg }, pal.line);
        let on: Vec<String> = self.mask_in_use().0.map(|m| m.speeds).unwrap_or_default();
        let mut pick: Option<&str> = None;
        let cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
        for (i, (k, o)) in opts.iter().enumerate() {
            let ir = Rect::from_min_size(Pos2::new(r.left() + 6.0, r.top() + 6.0 + i as f32 * item_h), Vec2::new(r.width() - 12.0, item_h));
            let resp = cui.interact(ir, egui::Id::new(("db-speed-o", i)), egui::Sense::click()); crate::a11y::named(&resp);
            let ticked = if k.is_empty() { on.is_empty() } else { on.iter().any(|x| x == k) };
            if resp.hovered() || ticked { gfx::fill_rect(&p, ir, 4.0, if ticked { pal.accent_soft } else { pal.panel2 }); }
            gfx::text_in_line(&p, ir.left() + 10.0, ir.top(), item_h, o, f.clone(), pal.text);
            if resp.clicked() { pick = Some(k); }
        }
        if let Some(k) = pick {
            self.terms_to_mask();
            let m = self.db.mask.get_or_insert_with(Default::default);
            if k.is_empty() { m.speeds.clear(); }
            else if let Some(i) = m.speeds.iter().position(|x| x == k) { m.speeds.remove(i); }
            else { m.speeds.push(k.to_string()); }
            if m.is_empty() { self.db.mask = None; }
            self.db_apply_filter();
            if k.is_empty() { self.db.speed_open = false; }
        }
        if close { self.db.speed_open = false; }
    }

    // ------------------------------------------------------------------ the opening tree (side panel)

    fn gm_pump(&mut self, ctx: &egui::Context) {
        self.tree.gm.poll();
        for ev in std::mem::take(&mut self.tree.gm.events) {
            match ev { DbEvent::Progress(what, done, known) if what == "build" => self.build_progress(done, known), DbEvent::TreeReady(..) => { self.tree.gm_ready = true; self.tree.cache.retain(|k, _| k.0 != Src::Gm); } DbEvent::Exit => { self.tree.gm_ready = false; self.tree.gm_open = false; } _ => {} }
        }
        if self.tree.gm.state == State::Failed { self.tree.gm_failed = true; }
        if self.tree.gm.ready() && !self.tree.gm_open && self.tree.gm_req.is_none() {
            match self.gm_db_path() {
                Some(p) => { self.tree.gm_req = self.tree.gm.request("open", &[&p, "tree"]); }
                None => self.tree.gm_failed = true,
            }
        }
        if let Some(id) = self.tree.gm_req {
            if let Some(r) = self.tree.gm.take(id) { self.tree.gm_req = None; match r { Ok(_) => self.tree.gm_open = true, Err(_) => { self.tree.gm_failed = true; self.tree.gm.stop(); } } }
        }
        let ids: Vec<(Src, u64)> = self.tree.waiting.keys().copied().collect();
        for (src, id) in ids {
            // the answers of the open database arrive in db_pump
            let r = match src { Src::Db => None, Src::Gm => self.tree.gm.take(id), Src::Am => self.tree.am.be.take(id) };
            if let Some(r) = r {
                let fen = self.tree.waiting.remove(&(src, id)).unwrap();
                self.tree.cache.insert((src, fen), r.ok().map(|r| (parse_tree(&r.rows), r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0))));
            }
        }
        if self.tree.gm.state == State::Starting || (self.tree.gm_open && !self.tree.gm_ready) || !self.tree.waiting.is_empty() { ctx.request_repaint_after(std::time::Duration::from_millis(60)); }
    }

    pub(super) fn gm_start_pub(&mut self, ctx: &egui::Context) { self.gm_start(ctx); }

    /// Stops the process that reads the titled players' games, because their file is about to change. What it
    /// answered so far is forgotten; the next question about the tree starts it again on the new file.
    pub(super) fn gm_release(&mut self) {
        self.tree.gm.stop();
        self.tree.gm_open = false;
        self.tree.gm_ready = false;
        self.tree.gm_req = None;
        self.tree.forget(Src::Gm);
    }

    fn gm_start(&mut self, ctx: &egui::Context) {
        if self.tree.gm_failed || self.tree.gm.state != State::Off { return; }
        // not while the file is being replaced or extended; the next question about the tree starts it
        if (self.db.kind == "gm" && self.db_saving()) || self.td_adding() { return; }
        let Some(path) = self.engine_path_for_db() else { self.tree.gm_failed = true; return };
        let c = ctx.clone();
        if !self.tree.gm.start(&path, move || c.request_repaint()) { self.tree.gm_failed = true; }
    }

    /// The user picked a source for the tree. The amateur games stay the choice after a restart.
    pub(super) fn tree_source(&mut self, src: Src) {
        self.tree.src = Some(src);
        self.store.set(SRC_KEY, if src == Src::Am { "am" } else { "" });
    }

    /// The moves of the tree for a position, from one of the sources. The first time, the core is asked.
    pub(super) fn tree_moves(&mut self, src: Src, fen: &str) -> Option<Option<(Vec<TreeMove>, u32)>> {
        let key = (src, fen.to_string());
        if let Some(v) = self.tree.cache.get(&key) { return Some(v.clone()); }
        if self.tree.waiting.iter().any(|(k, f)| k.0 == src && f == fen) { return None; }
        let id = match src {
            Src::Db => {
                let id = self.db.be.request("tree", &[fen]);
                if let Some(i) = id { self.db.reqs.insert(i, Req::Tree(fen.to_string())); }
                id
            }
            Src::Gm => self.tree.gm.request("tree", &[fen]),
            Src::Am => self.tree.am.be.request("tree", &[fen]),
        };
        match id { Some(i) => { self.tree.waiting.insert((src, i), fen.to_string()); None } None => Some(None) }
    }

    /// The tree: a line with the source, the table of moves, and the moves of the opening book
    pub(super) fn tree_pane(&mut self, ui: &mut egui::Ui, body: Rect) {
        let pal = self.pal;
        let ctx = ui.ctx().clone();
        let db_has = self.db.total > 0;
        let am = self.am_have().is_some();
        let wanted = self.tree.src.unwrap_or(if self.store.get(SRC_KEY).as_deref() == Some("am") { Src::Am } else { Src::Gm });
        let src = match wanted { Src::Am if am => Src::Am, Src::Db if db_has => Src::Db, _ if db_has && self.tree.gm_failed => Src::Db, _ => Src::Gm };
        match src { Src::Gm => self.gm_start(&ctx), Src::Am => self.am_start(&ctx), Src::Db => {} }
        let fen = self.game.pos().to_fen();
        let pos = *self.game.pos();
        let book = if self.game.start_fen == crate::chess::position::START_FEN { crate::eco::book_moves(&pos) } else { vec![] };
        let state: Result<Option<(Vec<TreeMove>, u32)>, String> = match src {
            Src::Gm if self.tree.gm_failed => Err("failed".into()),
            Src::Gm if !self.tree.gm_ready => Err(t("Building the tree from the titled players' games…")),
            Src::Am if !self.tree.am.error.is_empty() => Err(self.tree.am.error.clone()),
            Src::Am if !self.tree.am.ready => Err(t("Building the tree…")),
            Src::Db if !self.db.tree_ready => Err(t("Building the tree…")),
            _ => self.tree_moves(src, &fen).ok_or_else(String::new),
        };
        let name = match src { Src::Db => self.db.title.clone(), Src::Gm => t("Titled players' games"), Src::Am => self.am_title() };
        let mut menu_at = None;
        let mut play: Option<String> = None;
        let mut ask_at: Option<(String, Pos2)> = None;
        let mut act: Option<&'static str> = None;
        let mut child = ui.new_child(egui::UiBuilder::new().max_rect(body));
        child.set_clip_rect(body);
        let mut svg = std::mem::take(&mut self.svg);
        egui::ScrollArea::vertical().id_salt("tree-pane").auto_shrink([false, false]).show(&mut child, |ui| {
            let p = ui.painter().clone();
            let top = ui.cursor().min.y;
            let l = body.left();
            let w = body.width();
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            let mut y = top;
            if state.as_ref().err().map(|e| e == "failed").unwrap_or(false) {
                // no engine with a database core: an explanation and the button for opening a file
                let g = gfx::galley_lines(&p, &t("The opening tree is computed from the games in a database."), gfx::font(13.0, 400), pal.muted, w - 28.0, 19.0);
                let n = g.rows.len() as f32;
                gfx::paint_lines(&p, l + 14.0, y + 16.0, 19.0, 13.0, g, pal.muted);
                y += 16.0 + n * 19.0 + 10.0;
                let (resp, _) = kit.button(Pos2::new(l + 14.0, y), 30.0, "tree-open", None, &t("Open a PGN database"), None, true, "");
                if resp.clicked() { act = Some("open"); }
                y += 40.0;
            } else {
                // the line with the source
                let src_h = 28.0;
                let sy = y + 8.0;
                let r1 = gfx::text_in_line(&p, l + 14.0, sy, src_h, &t("Games from"), gfx::font(12.0, 400), pal.muted);
                let nf = gfx::font(12.5, 500);
                let rf = gfx::font(12.5, 500);
                let rw = gfx::text_width(&p, &t("Report"), rf.clone()) + 20.0 + 2.0;
                {
                    // the name gives way to the button on the right
                    let room = l + w - 14.0 - rw - 8.0 - (r1.right() + 8.0) - 34.0;
                    let nw = gfx::text_width(&p, &name, nf.clone()).min(220.0 - 30.0).min(room.max(40.0));
                    let sr = Rect::from_min_size(Pos2::new(r1.right() + 8.0, sy), Vec2::new(nw + 10.0 + 24.0, 28.0));
                    let resp = kit.hit(sr, "tree-src", true);
                    gfx::box_rect(&p, sr, 6.0, if resp.hovered() { pal.panel2 } else { pal.well }, pal.line_soft);
                    gfx::text_in_line(&p, sr.left() + 10.0, sy, 28.0, &gfx::ellipsize(&p, &name, &nf, nw), nf.clone(), pal.text);
                    kit.icon("caret", Pos2::new(sr.right() - 8.0 - 6.0, sr.center().y), 12.0, pal.muted);
                    if resp.clicked() { menu_at = Some(sr.left_bottom() + Vec2::new(0.0, 4.0)); }
                }
                let rr = Rect::from_min_size(Pos2::new(l + w - 14.0 - rw, sy), Vec2::new(rw, 28.0));
                let resp = kit.hit(rr, "tree-report", true);
                if resp.hovered() { gfx::fill_rect(&p, rr, 6.0, pal.panel2); }
                gfx::text_center(&p, rr.center(), &t("Report"), rf, if resp.hovered() { pal.text } else { pal.muted });
                if resp.hovered() { resp.clone().on_hover_text(t("Opening report for this position")); }
                if resp.clicked() { act = Some("report"); }
                y = sy + src_h + 4.0;
                let mut skip: HashSet<String> = HashSet::new();
                let empty = matches!(&state, Ok(None)) || matches!(&state, Ok(Some((m, _))) if m.is_empty());
                match &state {
                    Err(msg) if !msg.is_empty() => {
                        // "Building the tree from the titled players' games…" is wider than the panel of a small window
                        let g = gfx::galley_lines(&p, msg, gfx::font(13.0, 400), pal.muted, w - 28.0, 20.0);
                        let n = g.rows.len() as f32;
                        gfx::paint_lines(&p, l + 14.0, y + 10.0, 20.0, 13.0, g, pal.muted);
                        y += 20.0 + n * 20.0;
                    }
                    Err(_) => { y += 40.0; }
                    Ok(v) if empty => {
                        let plies = v.as_ref().map(|x| x.1).unwrap_or(0);
                        let ply = (pos.fullmove as u32 - 1) * 2 + if pos.turn == crate::chess::position::Color::B { 1 } else { 0 };
                        let text = if plies > 0 && ply >= plies { tv("The tree holds the first {floor} moves of each game; this position comes later.", &[("floor", &(plies / 2).to_string())]) }
                            else { match src { Src::Db => t("This position is not in the database."), Src::Gm => t("No game of the titled players reached this position."), Src::Am => t("No game of these amateurs reached this position.") } };
                        let g = gfx::galley_lines(&p, &text, gfx::font(13.0, 400), pal.muted, w - 28.0, 19.0);
                        let n = g.rows.len() as f32;
                        gfx::paint_lines(&p, l + 14.0, y + 10.0, 19.0, 13.0, g, pal.muted);
                        y += 10.0 + n * 19.0 + 4.0;
                    }
                    Ok(Some((moves, _))) => {
                        let total: u64 = moves.iter().map(|m| m.n).sum();
                        // The table has six columns with gaps of 10: the move is at least 48 wide, and the result bar
                        // gets the remaining width, at least 72.
                        let tl = l + 6.0;
                        let tw = w - 12.0;
                        let san_f = gfx::font(14.0, 500);
                        let hf = gfx::font(11.5, 500);
                        let pct = |v: f64| crate::i18n::pct(v.round() as i64);
                        let c1 = moves.iter().map(|m| gfx::text_width(&p, &local_san(&m.san), san_f.clone()) + if book.iter().any(|b| b.uci == m.uci) { 3.0 + 12.0 } else { 0.0 }).fold(gfx::text_width(&p, &t("Move"), hf.clone()), f32::max).max(40.0) + 8.0;
                        let games_w = |m: &TreeMove| gfx::text_width(&p, &format_int(m.n as i64), gfx::font(14.0, 400)) + 6.0 + gfx::text_width(&p, &pct(m.n as f64 / total.max(1) as f64 * 100.0), gfx::font(12.0, 400)).max(32.0);
                        let c2 = moves.iter().map(games_w).fold(gfx::text_width(&p, &t("Games"), hf.clone()), f32::max);
                        let score_txt = |m: &TreeMove| { let k = m.w + m.d + m.b; if k > 0 { pct((m.w as f64 + m.d as f64 / 2.0) / k as f64 * 100.0) } else { String::new() } };
                        let c4 = moves.iter().map(|m| gfx::text_width(&p, &score_txt(m), gfx::font(14.0, 400))).fold(gfx::text_width(&p, &t("Score"), hf.clone()), f32::max);
                        let c5 = moves.iter().map(|m| if m.elo > 0 { gfx::text_width(&p, &m.elo.to_string(), gfx::font(12.5, 400)) } else { 0.0 }).fold(gfx::text_width(&p, &t("Elo"), hf.clone()), f32::max) + 8.0;
                        let c3 = (tw - c1 - c2 - c4 - c5 - 40.0).max(72.0);
                        let x1 = tl; let x2 = x1 + c1 + 10.0; let x3 = x2 + c2 + 10.0; let x4 = x3 + c3 + 10.0; let x5 = x4 + c4 + 10.0;
                        y += 4.0;
                        // the head row: 28 high with a line under it, and 4 below
                        let hy = y;
                        gfx::text_in_line(&p, x1 + 8.0, hy, 27.0, &t("Move"), hf.clone(), pal.muted);
                        let rt = |p: &egui::Painter, x_right: f32, s: &str, f: egui::FontId, c: Color32, top: f32, h: f32| { let w = gfx::text_width(p, s, f.clone()); gfx::text_in_line(p, x_right - w, top, h, s, f, c); };
                        rt(&p, x2 + c2, &t("Games"), hf.clone(), pal.muted, hy, 27.0);
                        gfx::text_in_line(&p, x3, hy, 27.0, &t("Results"), hf.clone(), pal.muted);
                        rt(&p, x4 + c4, &t("Score"), hf.clone(), pal.muted, hy, 27.0);
                        rt(&p, x5 + c5 - 8.0, &t("Elo"), hf.clone(), pal.muted, hy, 27.0);
                        gfx::hline(&p, tl, tl + tw, hy + 27.0, pal.line_soft);
                        y += 28.0 + 4.0;
                        for (i, m) in moves.iter().enumerate() {
                            let rr = Rect::from_min_size(Pos2::new(tl, y), Vec2::new(tw, 32.0));
                            let resp = kit.hit(rr, ("tree-row", i), true);
                            if resp.secondary_clicked() { ask_at = Some((m.uci.clone(), resp.interact_pointer_pos().unwrap_or(rr.center()))); }
                            if resp.hovered() { gfx::fill_rect(&p, rr, 4.0, pal.panel2); }
                            let bk = book.iter().find(|b| b.uci == m.uci);
                            let sr = gfx::text_in_line(&p, x1 + 8.0, y + 5.85, 20.3, &local_san(&m.san), san_f.clone(), pal.text);
                            if bk.is_some() { kit.icon("book", Pos2::new(sr.right() + 3.0 + 6.0, y + 15.0), 12.0, theme::with_alpha(pal.faint, 0.7)); }
                            let pc = pct(m.n as f64 / total.max(1) as f64 * 100.0);
                            let pw = gfx::text_width(&p, &pc, gfx::font(12.0, 400)).max(32.0);
                            let pcw = gfx::text_width(&p, &pc, gfx::font(12.0, 400));
                            gfx::text_in_line(&p, x2 + c2 - pcw, y + 7.3, 17.4, &pc, gfx::font(12.0, 400), pal.faint);
                            rt(&p, x2 + c2 - pw - 6.0, &format_int(m.n as i64), gfx::font(14.0, 400), pal.text, y + 5.85, 20.3);
                            // the bar of results: 12 high, with parts for White, draw and Black
                            let known = m.w + m.d + m.b;
                            let br = Rect::from_min_size(Pos2::new(x3, y + 10.0), Vec2::new(c3, 12.0));
                            if known > 0 {
                                let inner = br.shrink(1.0);
                                let mut bx = inner.left();
                                let parts = [(m.w, theme::rgb(0xeb, 0xe7, 0xdf), theme::rgb(0x2e, 0x2c, 0x28)), (m.d, theme::rgb(0x9a, 0x95, 0x8c), theme::rgb(0x1d, 0x1c, 0x19)), (m.b, theme::rgb(0x2f, 0x2c, 0x28), theme::rgb(0xd8, 0xd3, 0xcb))];
                                let clip = p.with_clip_rect(inner);
                                for (k, (v, bg, fg)) in parts.iter().enumerate() {
                                    let sw = inner.width() * *v as f32 / known as f32;
                                    let part = Rect::from_min_size(Pos2::new(bx, inner.top()), Vec2::new(sw, inner.height()));
                                    let rad = egui::CornerRadius { nw: if k == 0 { 2 } else { 0 }, sw: if k == 0 { 2 } else { 0 }, ne: if k == 2 { 2 } else { 0 }, se: if k == 2 { 2 } else { 0 } };
                                    clip.rect_filled(part, rad, *bg);
                                    if *v as f32 / known as f32 >= 0.18 { gfx::text_center(&clip, part.center(), &((*v as f64 / known as f64 * 100.0).round() as i64).to_string(), gfx::font(10.0, 500), *fg); }
                                    bx += sw;
                                }
                                p.rect_stroke(br.shrink(0.5), egui::CornerRadius::same(3), egui::Stroke::new(1.0, pal.line_soft), egui::StrokeKind::Middle);
                                if kit.ui.rect_contains_pointer(br) { resp.clone().on_hover_text(tv("White {w} · Draw {d} · Black {b}", &[("w", &m.w.to_string()), ("d", &m.d.to_string()), ("b", &m.b.to_string())])); }
                            }
                            rt(&p, x4 + c4, &score_txt(m), gfx::font(14.0, 400), pal.text, y + 5.85, 20.3);
                            if m.elo > 0 { rt(&p, x5 + c5 - 8.0, &m.elo.to_string(), gfx::font(12.5, 400), pal.muted, y + 6.9, 18.1); }
                            if let Some(b) = bk { if resp.hovered() { resp.clone().on_hover_text(format!("{} {}", b.eco, b.name)); } }
                            if resp.clicked() { play = Some(m.uci.clone()); }
                            skip.insert(m.uci.clone());
                            y += 32.0;
                        }
                        // the number of games below the table
                        gfx::text_in_line(&p, tl + 10.0, y + 8.0, 17.4, &tn("{n} game", "{n} games", total as i64, &[]), gfx::font(12.0, 400), pal.muted);
                        y += 8.0 + 17.4 + 16.0;
                    }
                    _ => {}
                }
                // moves of the opening book that are not in the table
                let rest: Vec<&crate::eco::BookMove> = book.iter().filter(|b| !skip.contains(&b.uci)).collect();
                if !rest.is_empty() {
                    // the list of the book moves: a heading and rows of 30
                    let bl = l + 8.0;
                    let bw = w - 16.0;
                    y += 4.0;
                    let hy = y + 10.0;
                    kit.icon("book", Pos2::new(bl + 6.0 + 6.5, hy + 9.0), 13.0, pal.muted);
                    gfx::text_in_line(&p, bl + 6.0 + 13.0 + 6.0, hy, 18.125, &if skip.is_empty() { t("Theory from the opening book") } else { t("More theory from the opening book") }, gfx::font(12.5, 600), pal.muted);
                    y = hy + 18.125 + 6.0;
                    for (i, b) in rest.iter().enumerate() {
                        let rr = Rect::from_min_size(Pos2::new(bl, y), Vec2::new(bw, 30.0));
                        let resp = kit.hit(rr, ("tree-book", i), true);
                        if resp.secondary_clicked() { ask_at = Some((b.uci.clone(), resp.interact_pointer_pos().unwrap_or(rr.center()))); }
                        if resp.hovered() { gfx::fill_rect(&p, rr, 4.0, pal.panel2); }
                        gfx::text_in_line(&p, rr.left() + 6.0, y + 5.6, 18.85, &local_san(&b.san), gfx::font(13.0, 600), pal.text);
                        let ef = gfx::font(12.0, 400);
                        let ew = gfx::text_width(&p, &b.eco, ef.clone());
                        gfx::text_in_line(&p, rr.right() - 6.0 - ew, y + 6.3, 17.4, &b.eco, ef, pal.faint);
                        let nf = gfx::font(13.0, 400);
                        let nx = rr.left() + 6.0 + 64.0 + 10.0;
                        gfx::text_in_line(&p, nx, y + 5.6, 18.85, &gfx::ellipsize(&p, &b.name, &nf, rr.right() - 6.0 - ew - 10.0 - nx), nf, pal.muted);
                        if resp.hovered() { resp.clone().on_hover_text(format!("{} {}", b.eco, b.name)); }
                        if resp.clicked() { play = Some(b.uci.clone()); }
                        y += 30.0;
                    }
                    y += 10.0;
                }
            }
            kit.ui.allocate_rect(Rect::from_min_max(Pos2::new(l, top), Pos2::new(l + w, y)), egui::Sense::hover());
        });
        self.svg = svg;
        match act {
            Some("report") => self.open_opening_report(Some(&ctx), src),
            Some("open") => { self.view = View::Database; self.db_pick_file(&ctx); }
            _ => {}
        }
        if let Some(at) = menu_at {
            let item = |label: String, key: &'static str| Some((label, String::new(), key));
            let mut items = vec![];
            if !self.tree.gm_failed { items.push(item(t("Titled players' games"), "gm-src-gm")); }
            if db_has { items.push(item(self.db.title.clone(), "gm-src-db")); }
            if am { items.push(item(self.am_title(), "gm-src-am")); }
            items.extend([None, item(if am { t("Choose other amateur games…") } else { t("Amateur games from Lichess…") }, "gm-src-new")]);
            self.menu = Some(super::deep::Menu { at, items });
        }
        if let Some((u, at)) = ask_at { self.why_menu(vec![u], at, false); }
        if let Some(u) = play { if let Some(m) = self.game.pos().move_from_uci(&u) { if self.play_move(m, false) { self.ed.bc_pending = true; } } }
    }
}

fn parse_tree(rows: &[Vec<String>]) -> Vec<TreeMove> {
    rows.iter().filter(|f| f.first().map(|s| s.as_str()) == Some("tm") && f.len() >= 8).map(|f| {
        let n = |k: usize| f[k].parse::<u64>().unwrap_or(0);
        TreeMove { uci: f[1].clone(), san: f[2].clone(), n: n(3), w: n(4), d: n(5), b: n(6), elo: n(7) }
    }).collect()
}

/// The left edges of the columns, and the right edge last, for a list that is `width` wide and starts at `x0`. A
/// fixed column is at least wide enough for its translated label (number of characters × 7 + 32). The other columns
/// divide the rest by their shares but are at least 140 wide, or less when the last column would not fit otherwise.
fn col_xs(cols: &[Col], x0: f32, width: f32) -> Vec<f32> {
    let fixed_w = |c: &Col| if c.2 > 0.0 { c.2.max((t(c.1).chars().count() as f32 * 7.0 + 32.0).ceil()) } else { 0.0 };
    let fixed: f32 = cols.iter().map(fixed_w).sum();
    let flex = cols.iter().filter(|c| c.2 == 0.0).count().max(1) as f32;
    let least = ((width - fixed) / flex).clamp(72.0, 140.0);
    // a column whose share is below this gets it, and the rest is divided again
    let mut frozen = vec![false; cols.len()];
    let mut unit = 0.0;
    for _ in 0..cols.len() {
        let free = width - fixed - frozen.iter().filter(|&&f| f).count() as f32 * least;
        let shares: f32 = cols.iter().zip(frozen.iter()).filter(|(c, f)| c.3 > 0.0 && !**f).map(|(c, _)| c.3).sum();
        if shares <= 0.0 { break; }
        unit = free / shares;
        let mut again = false;
        for (i, c) in cols.iter().enumerate() { if c.3 > 0.0 && !frozen[i] && c.3 * unit < least { frozen[i] = true; again = true; } }
        if !again { break; }
    }
    let mut xs = vec![x0];
    let mut x = x0;
    for (i, c) in cols.iter().enumerate() { x += if c.2 > 0.0 { fixed_w(c) } else if frozen[i] { least } else { c.3 * unit }; xs.push(x); }
    xs
}

/// The short forms of medal keys (separated by commas or spaces)
fn medal_short(v: &str) -> String {
    v.split([',', ' ']).filter(|s| !s.is_empty()).map(|k| crate::pattern::MEDALS.iter().find(|m| m.0 == k).map_or_else(|| k.to_string(), |m| t(m.2))).collect::<Vec<_>>().join(" ")
}

/// Places items (key, basic width, share of free width, maximum) from `left` to `right` and starts a new row of
/// height `h` when they do not fit, like flex-wrap in CSS
fn flex_wrap(items: &[(&'static str, f32, f32, f32)], left: f32, right: f32, top: f32, h: f32, gap_x: f32, gap_y: f32) -> Vec<(&'static str, Rect)> {
    let width = right - left;
    let mut lines: Vec<Vec<usize>> = vec![vec![]];
    let mut used = 0.0;
    for (i, it) in items.iter().enumerate() {
        let need = if lines.last().unwrap().is_empty() { it.1 } else { used + gap_x + it.1 };
        if !lines.last().unwrap().is_empty() && need > width { lines.push(vec![i]); used = it.1; } else { lines.last_mut().unwrap().push(i); used = need; }
    }
    let mut out = vec![];
    let mut y = top;
    for line in lines {
        // a row with only buttons is 30 high, one with an input field 32
        let h = if line.iter().any(|&i| matches!(items[i].0, "filter" | "result" | "title")) { h } else { h - 2.0 };
        let basis: f32 = line.iter().map(|&i| items[i].1).sum::<f32>() + gap_x * (line.len() as f32 - 1.0);
        let mut free = (width - basis).max(0.0);
        let mut size: Vec<f32> = line.iter().map(|&i| items[i].1).collect();
        // divide the free width by the shares, up to each maximum, and repeat until nothing is left
        for _ in 0..4 {
            let growers: Vec<usize> = (0..line.len()).filter(|&k| items[line[k]].2 > 0.0 && size[k] < items[line[k]].3).collect();
            if growers.is_empty() || free < 0.5 { break; }
            let share = free / growers.len() as f32;
            let mut given = 0.0;
            for k in growers { let add = share.min(items[line[k]].3 - size[k]); size[k] += add; given += add; }
            free -= given;
        }
        let mut x = left;
        for (k, &i) in line.iter().enumerate() { out.push((items[i].0, Rect::from_min_size(Pos2::new(x, y), Vec2::new(size[k], h)))); x += size[k] + gap_x; }
        y += h + gap_y;
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::tabs::tests::draw;
    const SIZE: (f32, f32) = (1200.0, 900.0);

    #[test]
    fn keys_leave_the_games_behind_the_player_index_alone() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        (a.db.total, a.db.view, a.db.selected, a.db.focus_list) = (2, 2, Some(0), true);
        // how many games are picked after Ctrl+A; Enter and Delete pass the same place
        let mut all = |index| {
            (a.db.index, a.db.marked) = (index, [0].into_iter().collect());
            let key = egui::Event::Key { key: Key::A, physical_key: None, pressed: true, repeat: false, modifiers: egui::Modifiers::CTRL };
            draw(vec![key], SIZE, |ui| { let c = ui.ctx().clone(); a.db_list(ui, ui.max_rect(), &c) });
            a.db.marked.len()
        };
        assert_eq!((all(None), all(Some("players"))), (2, 1));
    }

    #[test]
    fn the_start_page_counts_every_database_it_lists() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let count = |a: &mut RsApp| {
            a.db.at_home = true;
            let texts = draw(vec![], SIZE, |ui| a.database_view(ui, ui.max_rect()));
            texts.iter().find_map(|t| t.strip_suffix(" databases").or(t.strip_suffix(" database")).and_then(|n| n.parse::<i32>().ok())).unwrap()
        };
        let before = count(&mut a);
        // a pasted list has a row of its own
        (a.db.total, a.db.kind, a.db.title) = (3, "online", "Pasted games".into());
        assert_eq!(count(&mut a), before + 1);
    }

    #[test]
    fn every_medal_has_a_short_form() { assert_eq!(medal_short("defence,user best"), "Def Mine Best"); }

    /// A list without a file asks before it goes, unless it was saved, was given up, or can be had again.
    #[test]
    fn another_database_waits_for_the_games_that_are_copied() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.db.be.state = crate::rsdb::State::Ready;
        a.db.job = Some(crate::app::rowmenu::PickJob { kind: "copyto", idx: vec![0], gids: (0..900).collect(), texts: vec![], done: 400, chunks: 1, busy: true, target: "x.pgn".into(), label: String::new() });
        a.db.want_open = Some(("other.pgn".into(), "user"));
        a.db_pump(&egui::Context::default());
        assert!(a.db.want_open.is_some(), "games 400 to 899 of the other database would be copied");
        a.db.job = None;
        a.db_pump(&egui::Context::default());
        assert!(a.db.want_open.is_none());
        drop(a);
    }

    #[test]
    fn a_scan_ends_with_the_core_that_reads_for_it() {
        use crate::app::repscan::{From, RepScanJob};
        use crate::chess::position::Color as Side;
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = egui::Context::default();
        let sent = |a: &mut crate::app::RsApp| {
            a.db.wait = Some(("Repertoire scan".into(), "Reading the games…".into()));
            a.tree.gm.ask(9);
            a.db.rs_job = Some(RepScanJob::Sent(From::Gm, 9, Side::W));
        };
        // the file of the titled players gets new games
        sent(&mut a);
        a.gm_release();
        a.repscan_pump(&ctx);
        assert!(a.db.wait.is_none() && a.db.rs_job.is_none());
        // and the box has a button
        sent(&mut a);
        assert!(a.db_report_waits());
        a.db_report_cancel();
        assert!(a.db.wait.is_none() && a.db.rs_job.is_none());
        drop(a);
    }

    #[test]
    fn nothing_waits_for_a_core_that_has_closed() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.db.wait = Some(("Similar positions".into(), "Reading the games…".into()));
        a.db.reqs.insert(5, super::Req::Similar(70, false));
        a.db.reqs.insert(6, super::Req::Tree("x".into()));
        a.tree.waiting.insert((super::Src::Db, 6), "x".into());
        for id in [5, 6] { a.db.be.answer(id, Err("The database core closed".into())); }
        a.db.total = 3;
        a.db.be.events.push(super::DbEvent::Exit);
        a.db_pump(&egui::Context::default());
        assert_eq!(a.toast.as_ref().unwrap().0, "The database core closed; reopen the database");
        assert!(a.db.wait.is_none(), "the box has no button to close it");
        assert!(a.db.reqs.is_empty() && a.tree.waiting.is_empty());
        drop(a);
    }

    #[test]
    fn a_saved_game_is_not_taken_for_the_one_that_came_after() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = egui::Context::default();
        let put = |a: &mut crate::app::RsApp, id: u64| {
            a.db.reqs.insert(id, super::Req::Put(super::PutGame { new: true, text: "1. e4 *".into(), board: a.db.board_no }));
        };
        let answer = |a: &mut crate::app::RsApp, id: u64| {
            a.db.be.answer(id, Ok(crate::rsdb::Reply { rows: vec![], info: vec!["7".into()] }));
            a.db_pump(&ctx);
        };
        put(&mut a, 1);
        answer(&mut a, 1);
        assert_eq!(a.db.cur, Some((usize::MAX, 7)), "the game on the board is the one that was saved");
        // another game is on the board when the answer comes: "Replace" would write it over the saved one
        put(&mut a, 2);
        a.set_mode_game(crate::chess::pgn::parse_game("1. d4 d5 *").unwrap());
        answer(&mut a, 2);
        assert_eq!(a.db.cur, None);
        drop(a);
    }

    #[test]
    fn a_list_without_a_file_is_not_lost() {
        let (mut a, dir) = crate::app::tabs::tests::app();
        let ctx = egui::Context::default();
        let fresh = |a: &mut crate::app::RsApp, again: bool| {
            a.db.unsaved = 0;
            a.db_opened(String::new(), "online", "Engine tournament.pgn".into(), 6, Instant::now());
            a.db.list_again = again;
        };
        assert!(!a.db_list_at_risk(), "no list is open");
        fresh(&mut a, false);
        assert!(a.db_list_at_risk());
        // another list does not take its place before the answer, and "Cancel" keeps this one and the results
        a.md.results_pgn = None;
        a.db.want_back = Some(WantBack::Match(("Engine match.pgn".into(), "1. e4 *".into())));
        a.db.want_text = Some(("Pasted games".into(), "1. d4 *".into(), false));
        a.db_pump(&ctx);
        assert_eq!((a.db.unsaved_ask, a.db.confirm.as_ref().map(|c| c.key)), (Some("open"), Some("listfile")));
        assert!(a.db.want_text.is_some());
        a.db.confirm = None;
        a.db_list_answer(0, &ctx);
        assert!(a.db.want_text.is_none() && a.db.want_back.is_none() && a.md.results_pgn.is_some() && a.db_list_at_risk());
        a.db_list_answer(2, &ctx);
        assert!(!a.db_list_at_risk(), "given up");
        fresh(&mut a, true);
        assert!(!a.db_list_at_risk(), "a broadcast round can be loaded again");
        a.db.unsaved = 1;
        assert!(a.db_list_at_risk(), "its annotations cannot");
        a.db.list_kept = Some(1);
        assert!(!a.db_list_at_risk(), "saved with its changes");
        a.db.unsaved = 2;
        assert!(a.db_list_at_risk(), "changed after it was saved");
        a.db.path = dir.join("list.pgn").to_string_lossy().to_string();
        assert!(!a.db_list_at_risk(), "a file has its own way");
    }

    /// The open file was changed by another program: it is opened again, at most every few seconds, and an open game is
    /// no longer tied to a number in it.
    #[test]
    fn a_changed_file_is_opened_again() {
        let (mut a, dir) = crate::app::tabs::tests::app();
        let path = dir.join("list.pgn").to_string_lossy().to_string();
        a.db_opened(path.clone(), "user", "list.pgn".into(), 6, Instant::now());
        a.db_file_changed();
        assert_eq!(a.db.want_open, Some((path.clone(), "user")));
        assert!(a.db.reread_wait.is_none() && a.toast.as_ref().is_some_and(|x| x.2 && x.0.contains("list.pgn")));
        a.db.want_open = None;
        a.db_file_changed();
        assert!(a.db.want_open.is_some() && a.db.reread_wait.is_some());
        // another database waits: it is opened, and not this one
        a.db.want_open = Some(("other.pgn".into(), "user"));
        a.db_file_changed();
        assert_eq!(a.db.want_open, Some(("other.pgn".into(), "user")));
    }
}

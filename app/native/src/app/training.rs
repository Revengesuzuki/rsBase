// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Training: puzzles from the user's own mistakes with spaced repetition, the Lichess puzzle set with a puzzle
//! rating, endgame practice against the Syzygy tablebases, repertoire practice, "Find mistakes for training" and the
//! error report for games of a database, and "Retry" in the game report. A small rsengine process in rsdb mode (the
//! training core) provides the puzzle set and the tablebases. It is independent of the analysis engine.

use crate::patterns::{self, Pattern, Study};
use crate::progress::{self, Answer, Behind, Verdict, What};
use std::collections::{BTreeMap, HashMap};
use std::time::{Duration, Instant};

use egui::{Context, Pos2, Rect, Vec2};

use super::form::{self, cell, lcell, BtnKind, Cell};
use super::modes::{pbtn, Mode, PBtn, PItem, Tone};
use super::{RsApp, View};
use crate::board::{ArrowColor, AutoShape};
use crate::chess::game::{Game, NodeId};
use crate::chess::position::{sq_from_name, Color as Side};
use crate::engine::{self, Go};
use crate::gfx;
use crate::i18n::{format_int, local_san, t, tn, tv};
use crate::rsdb::{DbEvent, Rsdb, State};
use crate::trainlogic::{self as tl, MoveRec, Probe, Puzzle, PuzzleStore, SetState};
use crate::widgets::Kit;

pub mod worksheet;

const PUZZLE_FILE: &str = "Puzzles.rspz";

/// The puzzle set: one that the user imported comes first, otherwise the one that ships in databases\. None if there
/// is neither, as in the small download.
pub(super) fn puzzle_file() -> Option<String> {
    let own = crate::settings::data_dir().join(PUZZLE_FILE);
    if own.is_file() { Some(own.to_string_lossy().to_string()) } else { engine::included_database_path(PUZZLE_FILE) }
}
/// The ids of the puzzles of the set that were already played, one per line, written by the core (pzseen / pzmark)
const SEEN_FILE: &str = "puzzles_seen.txt";
/// Training data in files of its own, with the keys it has in a backup: the attempts, and the puzzles that were shown
pub const DATA_FILES: [(&str, &str); 2] = [("rs.puzzleHistory.v1", tl::HISTORY_FILE), ("rs.puzzlesSeen.v1", SEEN_FILE)];
const SET_KEY: &str = "rs.puzzleSet.v1";
/// How long a solved puzzle stays on the board before the next one appears
const AUTO_NEXT_MS: u64 = 1100;
const EG_KEY: &str = "rs.endgames.v1";

#[derive(Clone, Copy, PartialEq, Debug)]
enum TStep { First, Undo(NodeId, NodeId), Reply, EgReply, Next }

#[derive(Clone, Debug)]
pub(super) enum EgWait { Start, AfterUser(NodeId, NodeId), AfterReply }

pub struct Eg { id: String, name: String, goal: String, mistakes: u32, hints: u32, user_moves: u32, probe: Option<Probe>, success: bool, result: String, after: Option<Probe>, /** in a drawn ending: the tables' moves, each with the answer for the position after it */ tries: Vec<(String, Option<Option<Probe>>)> }

pub struct TrainState {
    pub p: Puzzle,
    /// no puzzle is shown: the start page of Training
    pub idle: bool,
    pub step: usize,
    pub failed: bool,
    pub done: bool,
    pub busy: bool,
    pub msg: String,
    /// the note on the last position of a repertoire line
    note: String,
    /// the step of a repertoire line that is already graded as missed
    missed: Option<usize>,
    /// the message is only information, not a mistake
    mild: bool,
    shown: bool,
    delta: Option<i32>,
    timer: Option<(Instant, TStep)>,
    /// the engine checks a different move: (tag for the move, tag for the solution, the move, the position before it)
    alt: Option<(u64, u64, NodeId, NodeId)>,
    eg: Option<Eg>,
    /// when the opponent's first move was played; the time for the history counts from here
    started: Option<Instant>,
}

impl TrainState {
    fn idle() -> Self { TrainState { p: Puzzle::default(), idle: true, step: 0, failed: false, done: false, busy: false, msg: String::new(), note: String::new(), missed: None, mild: false, shown: false, delta: None, timer: None, alt: None, eg: None, started: None } }
}

/// A fixed list of puzzles: repertoire practice, or with `retry` the missed puzzles of the set once more, without a
/// rating
pub struct Drill { pub queue: Vec<Puzzle>, pub total: usize, pub solved: usize, pub retry: bool,
    /// the entry of the study list that the positions belong to
    pub study: String }
pub struct PuzSet { queue: Vec<Puzzle>, fetching: bool, empty: bool, mode: SetMode }

/// How the puzzle set is played. Rated: the normal way, with a Glicko-2 rating, themes and levels. Daily: one unrated
/// puzzle a day, the same for everyone. Streak: unrated and without a clock. It starts at 1000, each solved puzzle
/// raises the next one by STREAK_STEP, one wrong move ends it, and one puzzle can be skipped.
#[derive(Clone, Debug, PartialEq)]
pub enum SetMode { Rated, Daily, Streak { target: i32, solved: u32, skip_left: bool, seed: u64, cursor: u64, over: bool }, Timed(TimedRun), Cycle(CycleRun), Hidden(HiddenRun) }

/// Timed run: three minutes, unrated. The puzzles come in bands of rising rating. Five correct moves in a row add
/// TIMED_BONUS_MS. A wrong move costs TIMED_PENALTY_MS, ends the row and leads to the next puzzle. There are no
/// hints.
#[derive(Clone, Debug, PartialEq)]
pub struct TimedRun {
    /// when the time is up; None until the first puzzle is on the board
    ends: Option<Instant>,
    solved: u32,
    good: u32,
    bad: u32,
    /// correct moves in a row
    row: u32,
    /// the rating band to fetch next (TIMED_BAND_*)
    band: i32,
    seed: u64,
    cursor: u64,
    over: bool,
}

impl TimedRun {
    fn left(&self) -> Duration { self.ends.map(|e| e.saturating_duration_since(Instant::now())).unwrap_or(Duration::from_millis(TIMED_MS)) }
}

const TIMED_KEY: &str = "rs.timed.v1";
const TIMED_MS: u64 = 180_000;
const TIMED_BONUS_MS: u64 = 5_000;
const TIMED_PENALTY_MS: u64 = 10_000;
const TIMED_ROW: u32 = 5;
const TIMED_BAND_LO: i32 = 600;
const TIMED_BAND_STEP: i32 = 250;
const TIMED_BAND_WIDTH: i32 = 350;
const TIMED_BANDS: i32 = 10;
const TIMED_PER_BAND: &str = "10";

/// Hidden board: the board keeps the position before the user's first move, the moves are typed, and the answers come
/// as text, so everything after the first move has to be followed in the head. Unrated, with a level of its own that
/// rises and falls with the results. "Show the pieces" brings the real position back and counts as a miss.
#[derive(Clone, Debug, PartialEq)]
pub struct HiddenRun { seed: u64, cursor: u64, shown: bool }

/// The stored level and results of the hidden-board puzzles
#[derive(Clone, Debug, Default, serde::Serialize, serde::Deserialize)]
struct HiddenRec { level: i32, solved: u32, tried: u32, row: u32 }

const HIDDEN_KEY: &str = "rs.hidden.v1";
const HIDDEN_STEP: i32 = 25;
/// At first two moves have to be found. After this many solved puzzles in a row it is three.
const HIDDEN_LONG_ROW: u32 = 5;

impl HiddenRec {
    fn theme(&self) -> &'static str { if self.row >= HIDDEN_LONG_ROW { "long" } else { "short" } }
    fn count(&mut self, won: bool) {
        self.tried += 1;
        if won { self.solved += 1; self.row += 1; } else { self.row = 0; }
        self.level = (self.level + if won { HIDDEN_STEP } else { -HIDDEN_STEP }).clamp(600, 2800);
    }
}

/// Cycle training: one fixed set of easier puzzles is solved again and again. Each cycle has half the time of the
/// previous one as its goal, so that the patterns become automatic. Unrated. A wrong move counts as a miss and the
/// next puzzle comes. The rules are rsBase's own version of a common training method.
#[derive(Clone, Debug, PartialEq)]
pub struct CycleRun {
    /// 1 for the first time through the set
    cycle: u32,
    total: usize,
    done: usize,
    solved: u32,
    started: Option<Instant>,
    /// half of the previous cycle's time, None in the first cycle
    target_ms: Option<u64>,
    /// the time of this cycle when it is over
    ms: u64,
    over: bool,
}

impl CycleRun {
    fn elapsed_ms(&self) -> u64 { if self.over { self.ms } else { self.started.map(|s| s.elapsed().as_millis() as u64).unwrap_or(0) } }
}

/// A puzzle of the set as it is stored, because Puzzle does not store the opponent's first move
#[derive(Clone, Debug, Default, serde::Serialize, serde::Deserialize)]
struct CycleItem { id: String, fen: String, first: String, line: Vec<String>, rating: u32, #[serde(default)] themes: Vec<String> }

/// The stored set and the result of every cycle: (milliseconds, solved)
#[derive(Clone, Debug, Default, serde::Serialize, serde::Deserialize)]
struct CycleRec { set: Vec<CycleItem>, #[serde(default)] times: Vec<(u64, u32)> }

const CYCLE_KEY: &str = "rs.cycle.v1";
const CYCLE_SIZE: &str = "60";
/// After this many cycles the set is done and a new one starts.
const CYCLE_MAX: usize = 7;
/// The puzzles are a little below the user's rating. Most should be solvable, because the goal is speed and
/// recognition.
const CYCLE_BELOW: (i32, i32) = (450, 100);

/// m:ss
fn clock_text(ms: u64) -> String { format!("{}:{:02}", ms / 60_000, (ms / 1000) % 60) }

const DAILY_KEY: &str = "rs.daily.v1";
const STREAK_KEY: &str = "rs.streak.best.v1";
const STREAK_START: i32 = 1000;
const STREAK_STEP: i32 = 45;

#[derive(Clone, PartialEq, Debug)]
enum SetStatus { Unknown, Loading, Missing, Ready, Error(String), /** the file is there but cannot be used */ Broken(String) }

#[derive(Clone, Debug)]
/// PzPick says how far the rating window was opened (0..=2 = tl::WINDOWS, 3 = any rating). Glicko has the id of the
/// puzzle, the weight of the theme, and the attempt that goes into the history when the new rating is known.
pub(super) enum CoreReq { Book(super::bookview::BookReq, u64), PzOpen, PzInfo, PzPick(usize), PzSpecial(bool), Glicko(String, f64, tl::Attempt), TbInit, Probe(EgWait), EgTry(NodeId, usize), Import, Mine,
    /// a worksheet: number of puzzles, print or save, and how far the rating window was opened
    PzSheet(usize, bool, usize) }

/// Puzzles from the games of the list: the database core writes the games to `file`, and the training core reads them
pub struct MineRun { file: std::path::PathBuf, nodes: u64, count: usize, done: usize, sent: bool, written: bool }

#[derive(Clone)]
pub struct MistakesAsk { report: bool, mine: bool, names: String, count: usize, ms: u64, puzzles: bool, open: Option<&'static str>, focus: bool,
    /// asked to close with these names typed, see close_with_text
    leave: Option<String> }

#[derive(Clone)]
pub struct ErDlg { rep: tl::ErrorReport, added: usize, scroll: f32, pats: Vec<Pattern>, open: Option<usize>, periods: Answer, row_open: Option<usize> }
impl ErDlg {
    pub fn new(mut rep: tl::ErrorReport, added: usize) -> Self {
        let pats = patterns::find(&rep);
        let periods = progress::compare(&rep, &pats);
        rep.played.clear();
        ErDlg { pats, rep, added, scroll: 0.0, open: None, periods, row_open: None }
    }
}

/// What Training keeps between puzzles and after it is left
pub struct TrainGlobal {
    pub puzzles: Option<PuzzleStore>,
    pub set_state: Option<SetState>,
    pub puzset: Option<PuzSet>,
    pub drill: Option<Drill>,
    pub(super) core: Rsdb,
    pub(super) reqs: HashMap<u64, CoreReq>,
    set: SetStatus,
    set_count: u64,
    set_themes: Vec<(String, u64)>,
    /// the openings of the set: (name, puzzles, family; empty for a family). Empty for a set without openings.
    set_openings: Vec<(String, u64, String)>,
    tb_folder: Option<String>,
    tb_max: u32,
    chosen: String,
    pub ask: Option<MistakesAsk>,
    pub er: Option<ErDlg>,
    pub(super) import: Option<(f32, bool)>,
    /// "Find puzzles in games" (pzmine): the file with the games, nodes per position, how many games to read and how
    /// many were read. None = it is not running.
    pub mine: Option<MineRun>,
    /// an endgame to start when the tablebases have answered: (id, name, fen)
    eg_start: Option<(String, String, String)>,
    pending_import: Option<(String, String)>,
    /// the Lichess file is being downloaded or unpacked before the import
    fetch: Option<crate::pzfetch::PzFetch>,
    /// the .csv that the app unpacked itself, deleted after the import
    temp_csv: Option<std::path::PathBuf>,
    /// the dialog with the puzzle history
    pub dash: Option<Dash>,
    pub(super) sheet: Option<worksheet::SheetAsk>,
    /// the search for another position of the same kind: (id, name, tries, last position, generator)
    eg_hunt: Option<(String, String, u32, String, tl::Rng)>,
    /// the last finished puzzle with its moves, for "Analyze the previous puzzle", because the next puzzle comes by
    /// itself after a clean solution
    last_game: Option<Game>,
    /// the last practised line of the repertoire and the user's colour in it, for "Play on from the end of the line"
    last_line: Option<(Side, Game)>,
    /// the engine check of own puzzles that older versions saved without a win chance; tried once each time the app
    /// runs
    check: Option<crate::pzcheck::PzCheck>,
    check_tried: bool,
    /// Board sight: click the named square
    pub(super) sight: Option<Sight>,
}

/// Board sight: a square is named and has to be clicked on a board without coordinates, as often as possible in 30
/// seconds. A wrong click costs only time. The board keeps its orientation, and F flips it, so both sides can be
/// practised.
pub struct Sight { target: u8, ends: Instant, right: u32, wrong: u32, over: bool, rng: tl::Rng, flash: Option<(u8, bool, Instant)> }

const SIGHT_KEY: &str = "rs.sight.v1";
const SIGHT_MS: u64 = 30_000;

pub struct Dash { sum: tl::HistorySummary, retry: usize, scroll: f32 }

impl Default for TrainGlobal {
    fn default() -> Self {
        TrainGlobal { puzzles: None, set_state: None, puzset: None, drill: None, core: Rsdb::default(), reqs: HashMap::new(), set: SetStatus::Unknown, set_count: 0, set_themes: vec![], set_openings: vec![],
            tb_folder: None, tb_max: 0, chosen: tl::ENDGAMES[0].id.to_string(), ask: None, er: None, import: None, mine: None, eg_start: None, pending_import: None, fetch: None, temp_csv: None, dash: None, sheet: None, eg_hunt: None, last_game: None, last_line: None, check: None, check_tried: false, sight: None }
    }
}

impl TrainGlobal {
    pub fn any_dialog(&self) -> bool { self.ask.is_some() || self.mine.is_some() || self.er.is_some() || self.import.is_some() || self.dash.is_some() || self.sheet.is_some() }
}

/// An error in the tables of the error report: the mark, the move, the players and the win chance it cost
fn err_row(x: &tl::Worst) -> Vec<Cell> { vec![cell(if x.severity == "blunder" { "??" } else { "?" }), lcell(format!("{}{} {}", x.rec.move_no, if x.rec.mover == Side::W { "." } else { "…" }, local_san(&x.rec.san))), lcell(format!("{} – {}", x.white, x.black)), cell(format!("−{}", crate::i18n::pct((x.rec.loss * 100.0).round() as i64)))] }

/// The games behind a line of the comparison of two periods, and where each of them opens
fn behind_rows(b: &Behind) -> (Vec<Vec<Cell>>, Vec<(u32, i64)>) {
    match b {
        Behind::Errors(v) => v.iter().map(|(d, w)| { let mut c = err_row(w); c.insert(0, lcell(d)); (c, (w.gid, w.rec.ply as i64)) }).unzip(),
        Behind::Games(v) => v.iter().map(|g| (vec![lcell(&g.date), cell(crate::printdoc::result_text(&g.result)), lcell(format!("{} – {}", g.white, g.black)), cell(g.accuracy.map(crate::i18n::pct1).unwrap_or_default())], (g.gid, 0))).unzip(),
    }
}

/// The comparison of two periods as it stands in the report. A line without games behind it has None in `behind`;
/// `names` holds the opening in the first cell of a line, or nothing.
struct PeriodsText { say: String, note: String, head: Vec<Cell>, rows: Vec<Vec<Cell>>, behind: Vec<Option<[Behind; 2]>>, names: Vec<String> }

fn periods_text(a: &Answer, eco_name: &dyn Fn(&str) -> String) -> PeriodsText {
    let least = 2 * progress::MIN_GAMES;
    let only = |say: String| PeriodsText { say, note: String::new(), head: vec![], rows: vec![], behind: vec![], names: vec![] };
    let (pr, undated) = match a {
        Answer::NoPlayer => return only(t("Two periods can be compared only for one player. Give the player's name before the report starts.")),
        Answer::TooFew { dated } => return only(tv("Too few games for a statement: at least {n} analysed games with a full date are needed, and there are {k}.", &[("n", &least.to_string()), ("k", &dated.to_string())])),
        Answer::Compared(p, undated) => (p, *undated),
    };
    let name = |w: &What| match w { What::Score => t("Result"), What::Accuracy => t("Accuracy"), What::Errors => t("All errors"), What::Key(k) => patterns::title(k, &eco_name(k)) };
    let list = |v: Verdict| pr.rows.iter().filter(|r| r.verdict == v).map(|r| name(&r.what)).collect::<Vec<_>>().join(" · ");
    let mut say = vec![];
    let (better, worse) = (list(Verdict::Better), list(Verdict::Worse));
    if !better.is_empty() { say.push(tv("Clearly better: {list}", &[("list", &better)])); }
    if !worse.is_empty() { say.push(tv("Clearly worse: {list}", &[("list", &worse)])); }
    if say.is_empty() { say.push(t("No clear change between the older and the newer games.")); }
    let mut rows = vec![vec![lcell(t("Games")), cell(pr.periods[0].games.to_string()), cell(pr.periods[1].games.to_string()), cell("")]];
    let (mut behind, mut names) = (vec![None], vec![String::new()]);
    for r in &pr.rows {
        let errors = !matches!(r.what, What::Score | What::Accuracy);
        let val = |i: usize| {
            let m = r.means[i];
            if m.n == 0 { return "–".to_string(); }
            match r.what {
                What::Score => { let [w, d, l] = pr.periods[i].wdl; format!("{} (+{w} ={d} −{l})", crate::i18n::pct((m.mean * 100.0).round() as i64)) }
                What::Accuracy => crate::i18n::pct1(m.mean),
                _ => tv("{n} per game", &[("n", &crate::i18n::num(m.mean, 2))]),
            }
        };
        let (word, clear) = match (r.verdict, errors) {
            (Verdict::Better, true) => (t("rarer"), true), (Verdict::Worse, true) => (t("more frequent"), true),
            (Verdict::Better, false) => (t("better"), true), (Verdict::Worse, false) => (t("worse"), true),
            (Verdict::Unclear, _) => (t("no clear change"), false), (Verdict::TooFew, _) => (t("too few games"), false),
        };
        rows.push(vec![Cell { text: name(&r.what), left: true, bold: clear }, cell(val(0)), cell(val(1)), Cell { text: word, left: false, bold: clear }]);
        behind.push(Some(r.behind.clone()));
        names.push(match &r.what { What::Key(k) => eco_name(k), _ => String::new() });
    }
    let mut note = tv("Errors are mistakes and blunders per game, counted in the games where such a position came up. A change is called clear when the two averages are more than {x} standard errors apart, which depends on how much the single games differ, and when there are at least {n} games on each side. Opponents and time controls also change these figures. Click a line to see the games behind it.", &[("x", &crate::i18n::num(progress::CLEAR, 1)), ("n", &progress::MIN_GAMES.to_string())]);
    if undated > 0 { note += " "; note += &tn("{n} game without a full date is left out.", "{n} games without a full date are left out.", undated as i64, &[]); }
    let head = |i: usize| { let p = &pr.periods[i]; cell(if p.from == p.to { p.from.to_string() } else { format!("{} – {}", p.from, p.to) }) };
    PeriodsText { say: say.join("\n"), note, head: vec![lcell(""), head(0), head(1), cell(t("Change"))], rows, behind, names }
}

/// Where the errors open: the game and the move
fn places(v: &[tl::Worst]) -> Vec<(u32, i64)> { v.iter().map(|w| (w.gid, w.rec.ply as i64)).collect() }

/// Such a table without a head. A click on a row asks for the game at that move. Returns the height.
#[allow(clippy::too_many_arguments)]
fn err_table(ui: &mut egui::Ui, p: &egui::Painter, pal: &crate::theme::Palette, x: f32, y: f32, clip: Rect, id: &'static str, rows: &[Vec<Cell>], at: &[(u32, i64)], open: &mut Option<(u32, i64)>) -> f32 {
    let hd = vec![cell(""); rows.first().map_or(0, Vec::len)];
    let ww = form::xt_widths(p, &hd, rows);
    let h = form::paint_xt(p, pal, x, y - form::XT_HEAD_H, &ww, &hd, rows) - form::XT_HEAD_H;
    for (i, to) in at.iter().take(rows.len()).enumerate() {
        let rr = Rect::from_min_size(Pos2::new(x, y + i as f32 * form::XT_ROW_H), Vec2::new(ww.iter().sum(), form::XT_ROW_H));
        if !clip.intersects(rr) { continue; }
        let resp = ui.interact(rr.intersect(clip), egui::Id::new((id, i)), egui::Sense::click()).on_hover_text(if to.1 > 0 { t("Open the game at this move") } else { t("Open the game") });
        crate::a11y::named(&resp);
        if resp.hovered() { ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
        if resp.clicked() { *open = Some(*to); }
    }
    h
}

impl RsApp {
    // ------------------------------------------------------------------ stored data

    pub(super) fn puzzles(&mut self) -> &mut PuzzleStore {
        if self.md.tr.puzzles.is_none() { self.md.tr.puzzles = Some(PuzzleStore::from_json(self.store.get(tl::PUZZLES_KEY))); }
        self.md.tr.puzzles.as_mut().unwrap()
    }
    pub(super) fn save_puzzles(&mut self) { let j = self.puzzles().to_json(); self.store.set(tl::PUZZLES_KEY, &j); }
    pub(super) fn add_puzzles(&mut self, list: Vec<Puzzle>) -> usize { let n = self.puzzles().add(list); if n > 0 { self.save_puzzles(); } n }
    fn set_state(&mut self) -> &mut SetState {
        if self.md.tr.set_state.is_none() { self.md.tr.set_state = Some(SetState::load(self.store.get(SET_KEY))); }
        self.md.tr.set_state.as_mut().unwrap()
    }
    fn save_set_state(&mut self) { let j = serde_json::to_string(self.set_state()).unwrap_or_default(); self.store.set(SET_KEY, &j); }
    fn history_path() -> std::path::PathBuf { crate::settings::data_dir().join(tl::HISTORY_FILE) }
    /// Adds an attempt to the history file. If this fails only this line is lost, so it is not reported.
    fn append_history(a: &tl::Attempt) {
        use std::io::Write;
        let line = a.to_line();
        if line.is_empty() { return; }
        if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(Self::history_path()) { let _ = writeln!(f, "{line}"); }
    }
    /// The files of the puzzle set that belong into a backup, as keys of it. Lines of the history that are too old to be
    /// shown are left out.
    pub(super) fn read_data_files() -> BTreeMap<String, String> {
        DATA_FILES.iter().filter_map(|(key, file)| {
            let text = String::from_utf8_lossy(&std::fs::read(crate::settings::data_dir().join(file)).ok()?).to_string();
            let lines: Vec<&str> = text.lines().filter(|l| !l.trim().is_empty()).collect();
            let from = if *file == tl::HISTORY_FILE { lines.len().saturating_sub(tl::HISTORY_MAX) } else { 0 };
            if lines.is_empty() { None } else { Some((key.to_string(), lines[from..].join("\n") + "\n")) }
        }).collect()
    }
    /// Writes the files that `keys` has. The others stay as they are.
    pub(super) fn write_data_files(&mut self, keys: &BTreeMap<String, String>) -> std::io::Result<()> {
        for (key, file) in DATA_FILES { if let Some(text) = keys.get(key) { crate::settings::write_atomic(&crate::settings::data_dir().join(file), text)?; } }
        // the core holds the list of seen puzzles in memory
        if keys.contains_key(DATA_FILES[1].0) && matches!(self.md.tr.set, SetStatus::Ready) {
            let seen = crate::settings::data_dir().join(SEEN_FILE).to_string_lossy().to_string();
            if let Some(i) = self.md.tr.core.request("pzseen", &[&seen]) { self.md.tr.core.forget(i); }
        }
        Ok(())
    }
    fn read_history() -> Vec<tl::Attempt> { std::fs::read_to_string(Self::history_path()).map(|s| tl::parse_history(&s)).unwrap_or_default() }
    fn eg_progress(&self) -> BTreeMap<String, tl::EgEntry> { self.store.get(EG_KEY).and_then(|s| serde_json::from_str(s).ok()).unwrap_or_default() }

    /// The user's player names from the settings, and "You" for games against the engine in this app
    pub(super) fn my_names(&self) -> Vec<String> {
        let mut v = vec![t("You"), "You".to_string()];
        v.extend(tl::split_names(&self.s.my_names));
        v
    }

    // ------------------------------------------------------------------ entering and leaving

    pub(super) fn start_training(&mut self, ctx: &Context, prefer: Option<String>) { self.start_training_with(ctx, prefer, None); }

    /// The same with a list of positions or lines to practise. It takes the place of what was practised before.
    pub(super) fn start_drill(&mut self, ctx: &Context, queue: Vec<Puzzle>) {
        let total = queue.len();
        self.start_training_with(ctx, None, Some(Drill { queue, total, solved: 0, retry: false, study: String::new() }));
    }

    fn start_training_with(&mut self, ctx: &Context, prefer: Option<String>, drill: Option<Drill>) {
        if matches!(self.md.mode, Mode::Match(_)) { self.view = View::Analysis; self.show_toast(&t("An engine match is running; stop it first"), false); return; }
        if matches!(&self.md.mode, Mode::Play(p) if !p.over) { self.view = View::Analysis; self.confirm_leave_game("training"); return; }
        self.abort_run();
        // the game on the board comes back when Training is left
        if !matches!(self.md.mode, Mode::Train(_)) {
            if matches!(self.md.mode, Mode::Replay(_)) { /* replay training has already saved the game */ } else { self.md.saved = None; }
            self.save_board();
        }
        self.leave_modes();
        if drill.is_some() { self.md.tr.puzset = None; self.md.tr.drill = drill; }
        self.engines_off(ctx);
        self.md.mode = Mode::Train(Box::new(TrainState::idle()));
        self.view = View::Analysis;
        self.tab = super::SideTab::Notation;
        self.next_puzzle(None, prefer);
    }

    /// Training from the top bar, a shortcut or a menu. It opens the start page (puzzle set, own puzzles with the
    /// number of due ones, endgames) and not a puzzle.
    pub(super) fn open_training_menu(&mut self, ctx: &Context) {
        if matches!(self.md.mode, Mode::Train(_)) && self.train_idle() { self.view = View::Analysis; return; }
        self.start_training(ctx, None);
        if matches!(self.md.mode, Mode::Train(_)) && self.md.tr.puzset.is_none() && self.md.tr.drill.is_none() { self.set_idle(); }
    }

    /// Goes back to the game that was on the board before Training, at the same move.
    pub(super) fn end_training(&mut self) {
        self.md.tr.sight = None;
        self.md.tr.puzset = None;
        self.md.tr.drill = None;
        self.eg_drop();
        self.close_set();
        self.md.mode = Mode::Analysis;
        self.md.shapes.clear();
        self.restore_board();
        self.view = View::Analysis;
        self.changed(false);
    }

    /// Frees the memory of the puzzle set in the core (about 50 MB) when Training is left.
    pub(super) fn close_set(&mut self) {
        if self.md.tr.set == SetStatus::Ready { self.md.tr.core.request("pzclose", &[]); }
        if !matches!(self.md.tr.set, SetStatus::Missing) { self.md.tr.set = SetStatus::Unknown; }
        self.md.tr.puzset = None;
    }

    /// The line of the repertoire on the board, once it is finished
    fn practised_line(&self) -> Option<(Side, Game)> {
        let Mode::Train(tr) = &self.md.mode else { return None };
        if !tr.done || tr.p.id != "repline" { return None; }
        Some((if tr.p.side == "b" { Side::B } else { Side::W }, self.game.clone()))
    }

    fn next_puzzle(&mut self, skip: Option<String>, prefer: Option<String>) {
        self.md.shapes.clear();
        if let Mode::Train(tr) = &self.md.mode { if tr.done && tr.eg.is_none() { self.md.tr.last_game = Some(self.game.clone()); self.md.tr.last_line = self.practised_line(); } }
        if self.md.tr.puzset.is_some() { self.next_set_puzzle(); return; }
        let p = if let Some(d) = self.md.tr.drill.as_mut() {
            if d.queue.is_empty() {
                let (s, tot, retry, study) = (d.solved, d.total, d.retry, !d.study.is_empty());
                self.md.tr.drill = None;
                self.set_idle();
                let msg = if study { "Study list: {solved} of {total} right on the first try" } else if retry { "Missed puzzles done: {solved} of {total} right on the first try" } else { "Repertoire review done: {solved} of {total} right on the first try" };
                self.show_toast(&tv(msg, &[("solved", &s.to_string()), ("total", &tot.to_string())]), false);
                return;
            }
            Some(d.queue.remove(0))
        } else {
            let now = tl::now_ms();
            let pref = prefer.and_then(|id| self.puzzles().items.iter().find(|x| x.id == id).cloned());
            pref.or_else(|| self.puzzles().next(now, skip.as_deref()))
        };
        match p { Some(p) => self.show_puzzle(p), None => self.set_idle() }
    }

    /// The start page: the start position without a game, so that the last puzzle and its players disappear
    fn set_idle(&mut self) {
        if let Mode::Train(_) = self.md.mode {
            self.md.mode = Mode::Train(Box::new(TrainState::idle()));
            if let Ok(g) = Game::new(crate::chess::position::START_FEN, false) { self.set_mode_game(g); }
            self.flipped = false;
        }
        self.md.shapes.clear();
    }

    /// Starts a run through puzzles of the set. What the core still picks for the run before does not belong to this one.
    fn begin_set(&mut self, ps: PuzSet) {
        let old: Vec<u64> = self.md.tr.reqs.iter().filter(|(_, r)| matches!(r, CoreReq::PzPick(_) | CoreReq::PzSpecial(_))).map(|(&id, _)| id).collect();
        for id in old { self.md.tr.reqs.remove(&id); self.md.tr.core.forget(id); }
        self.eg_drop();
        self.md.tr.puzset = Some(ps);
    }

    fn next_set_puzzle(&mut self) {
        let Some(ps) = self.md.tr.puzset.as_mut() else { return };
        let rated = ps.mode == SetMode::Rated;
        let timed = matches!(ps.mode, SetMode::Timed(_));
        if let SetMode::Timed(r) = &mut ps.mode {
            if r.over { return; }
            if r.ends.is_none() && !ps.queue.is_empty() { r.ends = Some(Instant::now() + Duration::from_millis(TIMED_MS)); }
        }
        if let SetMode::Cycle(c) = &mut ps.mode {
            if c.over { return; }
            if c.started.is_none() && !ps.queue.is_empty() { c.started = Some(Instant::now()); }
            if ps.queue.is_empty() && c.total > 0 && c.done >= c.total { self.cycle_complete(); return; }
        }
        if !ps.queue.is_empty() {
            let p = ps.queue.remove(0);
            if (rated || timed) && ps.queue.len() < 3 && !ps.fetching && !ps.empty { self.fetch_set(); }
            self.show_puzzle(p);
            return;
        }
        if ps.empty { self.md.tr.puzset = None; self.set_idle(); self.show_toast(&t("No puzzles match this theme; choose another one"), true); return; }
        if !ps.fetching { self.fetch_set(); if self.md.tr.puzset.is_none() { return; } }
        // the panel says "Loading the next puzzle…" until the core answers
        if let Mode::Train(_) = self.md.mode { let mut s = TrainState::idle(); s.msg = t("Loading the next puzzle…"); s.busy = true; self.md.mode = Mode::Train(Box::new(s)); }
    }

    /// Puts a puzzle on the board. A puzzle of the set starts one move earlier, and the opponent's move is played
    /// first.
    fn show_puzzle(&mut self, p: Puzzle) {
        self.eg_drop();
        let Ok(mut g) = Game::new(&p.fen, false) else { self.set_idle(); return };
        g.set_header("Event", if p.kind == "set" { "Puzzle set" } else { "Training" });
        g.set_header("White", if p.white.is_empty() { "?" } else { &p.white });
        g.set_header("Black", if p.black.is_empty() { "?" } else { &p.black });
        if !p.date.is_empty() { g.set_header("Date", &p.date); }
        self.set_mode_game(g);
        let first = !p.first.is_empty();
        self.flipped = p.side() == Side::B;
        let mut s = TrainState::idle();
        s.idle = false;
        s.busy = first;
        s.p = p;
        if let Some(PuzSet { mode: SetMode::Hidden(h), .. }) = self.md.tr.puzset.as_mut() { h.shown = false; }
        let timed = matches!(self.md.tr.puzset.as_ref().map(|x| &x.mode), Some(SetMode::Timed(_))) && s.p.kind == "set";
        if first { s.timer = Some((Instant::now() + Duration::from_millis(if timed { 300 } else { 600 }), TStep::First)); }
        self.md.mode = Mode::Train(Box::new(s));
        self.md.shapes.clear();
    }

    // ------------------------------------------------------------------ moves

    pub(super) fn after_train_move(&mut self, ctx: &Context) {
        let node = self.game.current;
        let Some(before) = self.game.node(node).parent else { return };
        let Mode::Train(tr) = &mut self.md.mode else { return };
        if tr.done || tr.idle { return; }
        if tr.eg.is_some() { self.after_endgame_move(node, before); return; }
        let uci = self.game.node(node).uci.clone();
        let expected = tr.p.line.get(tr.step).cloned().unwrap_or_default();
        if !tr.p.steps.is_empty() { self.after_line_move(node, before, uci == expected); return; }
        let mut ok = if !tr.p.accept.is_empty() { tr.p.accept.contains(&uci) } else { uci == expected || self.game.node(node).pos.is_checkmate() };
        if !ok && tr.p.accept.is_empty() && !tr.p.strict {
            tr.busy = true;
            tr.msg = t("Checking your move…");
            // the engine accepts a different move when it keeps almost the same win chance as the solution
            let fen = self.game.start_fen.clone();
            let path: Vec<String> = self.game.path(before).iter().map(|&n| self.game.node(n).uci.clone()).collect();
            let mut a = path.clone(); a.push(uci);
            let mut b = path; b.push(expected);
            let ta = self.mq_search(ctx, &fen, a, Go::Limits(vec![("movetime", 400)]), 1, vec![]);
            let tb = self.mq_search(ctx, &fen, b, Go::Limits(vec![("movetime", 400)]), 1, vec![]);
            if let Mode::Train(tr) = &mut self.md.mode { tr.alt = Some((ta, tb, node, before)); }
            return;
        }
        if ok && !tr.p.accept.is_empty() { ok = true; }
        self.train_judged(node, before, ok, false);
    }

    /// A move in a line of the repertoire. Another prepared move is no mistake, but this line goes on differently.
    fn after_line_move(&mut self, node: NodeId, before: NodeId, ok: bool) {
        let uci = self.game.node(node).uci.clone();
        let san = local_san(&self.game.node(node).san);
        let Mode::Train(tr) = &mut self.md.mode else { return };
        let Some(st) = tr.p.steps.get(tr.step / 2).cloned() else { return };
        tr.mild = !ok && st.others.contains(&uci);
        if tr.mild {
            tr.msg = tv("{san} is prepared too. This line goes on with another move.", &[("san", &san)]);
            tr.busy = true;
            tr.timer = Some((Instant::now() + Duration::from_millis(700), TStep::Undo(node, before)));
            return;
        }
        if ok { tr.note = st.note.clone(); }
        self.line_grade(ok);
        self.train_judged(node, before, ok, false);
    }
    /// Grades the present step of a repertoire line. Only the first answer to it counts.
    fn line_grade(&mut self, ok: bool) {
        let Mode::Train(tr) = &mut self.md.mode else { return };
        let Some(st) = tr.p.steps.get(tr.step / 2) else { return };
        if tr.missed == Some(tr.step) { return; }
        if !ok { tr.missed = Some(tr.step); }
        let card = st.card.clone();
        self.rep_line_grade(&card, ok);
    }

    fn train_judged(&mut self, node: NodeId, before: NodeId, ok: bool, alternative: bool) {
        if self.timed_judged(node, ok) { return; }
        let Mode::Train(tr) = &mut self.md.mode else { return };
        tr.busy = false;
        if alternative && ok {
            // a different move that is equally good: the puzzle ends here, because the stored line no longer fits
            tr.msg.clear();
            self.show_toast(&t("That works too"), false);
            self.train_finish(true);
            return;
        }
        if !ok && matches!(self.md.tr.puzset.as_ref().map(|p| &p.mode), Some(SetMode::Streak { .. })) && tr.p.kind == "set" {
            // Streak: a wrong move ends it, and the move stays on the board
            tr.failed = true;
            tr.msg = tv("{san} is not it.", &[("san", &local_san(&self.game.node(node).san))]);
            self.train_finish(false);
            return;
        }
        let Mode::Train(tr) = &mut self.md.mode else { return };
        if !ok {
            tr.failed = true;
            tr.msg = tv("{san} is not it. Try again.", &[("san", &local_san(&self.game.node(node).san))]);
            tr.busy = true;
            tr.timer = Some((Instant::now() + Duration::from_millis(700), TStep::Undo(node, before)));
            return;
        }
        tr.msg.clear();
        self.md.shapes.clear();
        let Mode::Train(tr) = &mut self.md.mode else { return };
        let more = tr.step / 2 + 1 < tr.p.user_plies() && tr.p.line.len() > tr.step + 2;
        if !more { self.train_finish(true); return; }
        // the opponent answers with the stored move, then it is the user's turn again
        tr.busy = true;
        tr.timer = Some((Instant::now() + Duration::from_millis(450), TStep::Reply));
    }

    /// Timed run: counts the move and changes the clock. A wrong move ends the puzzle at once; true is then returned.
    fn timed_judged(&mut self, node: NodeId, ok: bool) -> bool {
        let is_set = matches!(&self.md.mode, Mode::Train(tr) if tr.p.kind == "set");
        if is_set && !ok && matches!(self.md.tr.puzset.as_ref().map(|p| &p.mode), Some(SetMode::Cycle(_))) {
            // Cycle training: a wrong move is a miss. The solution is not shown and the next puzzle comes.
            let san = local_san(&self.game.node(node).san);
            if let Mode::Train(tr) = &mut self.md.mode { tr.busy = false; tr.failed = true; tr.msg = tv("{san} is not it.", &[("san", &san)]); }
            self.train_finish(false);
            return true;
        }
        let Some(PuzSet { mode: SetMode::Timed(r), .. }) = self.md.tr.puzset.as_mut() else { return false };
        if !is_set { return false; }
        if r.over { return true; }
        if ok {
            r.good += 1;
            r.row += 1;
            if r.row % TIMED_ROW == 0 { if let Some(e) = r.ends.as_mut() { *e += Duration::from_millis(TIMED_BONUS_MS); } }
            return false;
        }
        r.bad += 1;
        r.row = 0;
        if let Some(e) = r.ends.as_mut() { *e = e.checked_sub(Duration::from_millis(TIMED_PENALTY_MS)).unwrap_or_else(Instant::now); }
        let san = local_san(&self.game.node(node).san);
        if let Mode::Train(tr) = &mut self.md.mode {
            tr.busy = false;
            tr.failed = true;
            tr.msg = tv("{san} is not it.", &[("san", &san)]);
        }
        self.train_finish(false);
        true
    }

    /// Timed run, every frame: the clock, and the end of the run when the time is up
    fn timed_tick(&mut self, ctx: &Context) {
        self.sight_tick(ctx);
        if let Some(PuzSet { mode: SetMode::Cycle(c), .. }) = self.md.tr.puzset.as_ref() { if !c.over && c.started.is_some() { ctx.request_repaint_after(Duration::from_millis(500)); } return; }
        let Some(PuzSet { mode: SetMode::Timed(r), .. }) = self.md.tr.puzset.as_mut() else { return };
        if r.over { return; }
        let Some(e) = r.ends else { return };
        let now = Instant::now();
        if now < e { ctx.request_repaint_after((e - now).min(Duration::from_millis(100))); return; }
        r.over = true;
        let solved = r.solved;
        if let Mode::Train(tr) = &mut self.md.mode { tr.timer = None; tr.done = true; tr.busy = false; tr.alt = None; }
        let (today, best) = self.timed_bests();
        let rec = (tl::today_utc(), today.max(solved), best.max(solved));
        self.store.set(TIMED_KEY, &serde_json::to_string(&rec).unwrap_or_default());
        self.show_toast(&tn("Time is up: {n} puzzle solved.", "Time is up: {n} puzzles solved.", solved as i64, &[]), false);
    }

    /// The results of the timed run: (best of today, best ever)
    fn timed_bests(&self) -> (u32, u32) {
        let rec: Option<(String, u32, u32)> = self.store.get(TIMED_KEY).and_then(|s| serde_json::from_str(s).ok());
        match rec { Some((d, today, best)) => (if d == tl::today_utc() { today } else { 0 }, best), None => (0, 0) }
    }

    fn start_timed(&mut self) {
        let seed = 1 + (tl::now_ms() as u64 % 2_147_483_646);
        let run = TimedRun { ends: None, solved: 0, good: 0, bad: 0, row: 0, band: 0, seed, cursor: 0, over: false };
        self.begin_set(PuzSet { queue: vec![], fetching: false, empty: false, mode: SetMode::Timed(run) });
        self.md.tr.drill = None;
        self.next_set_puzzle();
    }

    /// The next rating band of the timed run: TIMED_PER_BAND puzzles, the easiest first
    fn timed_pick(&mut self, band: i32, seed: u64, cursor: u64) {
        let lo = TIMED_BAND_LO + TIMED_BAND_STEP * band.min(TIMED_BANDS - 1);
        let (lo, hi, seed, cursor) = (lo.to_string(), (lo + TIMED_BAND_WIDTH).to_string(), seed.max(1).to_string(), cursor.to_string());
        match self.md.tr.core.request("pzpick", &[TIMED_PER_BAND, &lo, &hi, "-", &seed, &cursor]) {
            Some(id) => { self.md.tr.reqs.insert(id, CoreReq::PzSpecial(true)); }
            None => self.set_lost("The database core closed"),
        }
    }

    fn train_finish(&mut self, ok: bool) {
        let fen_after_first = self.game.node(self.game.root).children.first().map(|&c| self.game.node(c).pos.to_fen());
        let Mode::Train(tr) = &mut self.md.mode else { return };
        tr.done = true;
        tr.busy = false;
        tr.msg.clear();
        let won = ok && !tr.failed;
        // solved: the next puzzle comes by itself, after a moment to look at the final position. A note takes longer to read.
        if won && tr.eg.is_none() && (tr.p.steps.is_empty() || tr.note.is_empty()) { tr.timer = Some((Instant::now() + Duration::from_millis(AUTO_NEXT_MS), TStep::Next)); }
        let secs = tr.started.map(|s| (s.elapsed().as_secs_f32() * 10.0).round() / 10.0).unwrap_or(0.0);
        let p = tr.p.clone();
        if p.kind == "set" && self.special_mode().is_some() { self.special_finish(won); return; }
        if p.kind == "set" {
            // only this first attempt counts; the puzzle is marked as seen and does not come again
            let (args, weight, before) = {
                let st = self.set_state();
                st.count(won);
                (st.glicko_args(p.rating, won), tl::theme_weight(&[st.theme.as_str(), st.theme2.as_str()], won), st.rating)
            };
            self.save_set_state();
            let att = tl::Attempt { id: p.lc_id.clone(), t: tl::now_ms(), won, secs, before, after: before, pr: p.rating, themes: p.themes.clone(), mode: "rated".into() };
            let a: Vec<&str> = args.iter().map(String::as_str).collect();
            match self.md.tr.core.request("pzglicko", &a) {
                Some(id) => { self.md.tr.reqs.insert(id, CoreReq::Glicko(p.id.clone(), weight, att)); }
                None => Self::append_history(&att),
            }
            if let Some(id) = self.md.tr.core.request("pzmark", &[&p.lc_id]) { self.md.tr.core.forget(id); }
            // a missed puzzle returns later among the user's own puzzles, with spaced repetition
            if !won { if let Some(f) = fen_after_first { self.add_puzzles(vec![tl::to_own_puzzle(&p, &f, tl::now_ms())]); } }
        } else if !p.accept.is_empty() || !p.steps.is_empty() {
            if won { if let Some(d) = self.md.tr.drill.as_mut() { d.solved += 1; } }
            // the positions of a line are graded one by one, as they are played
            if p.steps.is_empty() { self.rep_review_grade(&p.id, won); }
        } else {
            let now = tl::now_ms();
            if p.kind == "study" { if won { self.study_solved(&p.id); } } else { self.puzzles().grade(&p.id, won, now); }
            self.save_puzzles();
            if won { if let Some(d) = self.md.tr.drill.as_mut() { d.solved += 1; } }
        }
    }

    // ------------------------------------------------------------------ endgame practice

    fn start_endgame(&mut self, id: &str, name: &str, fen: &str) {
        if self.syzygy_dir().is_empty() { self.show_toast(&t("No tablebase files were found in the Syzygy folder (Settings → Engine)"), true); return; }
        if !self.ensure_core() { self.show_toast(&t("Endgame practice needs rsengine (the engine that ships with rsBase)"), true); return; }
        self.eg_forget_probe(false);
        self.md.tr.eg_start = Some((id.to_string(), name.to_string(), fen.to_string()));
        self.tb_probe(fen, EgWait::Start);
    }

    /// An endgame that waits for the tablebases is not wanted any more: Training was left, or something else was chosen.
    pub(super) fn eg_drop(&mut self) {
        self.md.tr.eg_start = None;
        self.md.tr.eg_hunt = None;
        self.eg_forget_probe(true);
    }

    /// Drops the answer for the first position of an endgame, which would be taken for the one that is chosen next. `all`:
    /// also the answers about moves, when the endgame they belong to leaves the board.
    fn eg_forget_probe(&mut self, all: bool) {
        let old: Vec<u64> = self.md.tr.reqs.iter().filter(|(_, r)| matches!(r, CoreReq::Probe(EgWait::Start)) || all && matches!(r, CoreReq::Probe(_) | CoreReq::EgTry(..))).map(|(&id, _)| id).collect();
        for id in old { self.md.tr.reqs.remove(&id); self.md.tr.core.forget(id); }
    }

    fn tb_probe(&mut self, fen: &str, w: EgWait) {
        // the core was only just started: train_global_tick asks again when it answers
        if matches!(w, EgWait::Start) && self.md.tr.core.state == State::Starting { return; }
        let folder = self.syzygy_dir();
        if self.md.tr.tb_folder.as_deref() != Some(folder.as_str()) {
            if let Some(id) = self.md.tr.core.request("tbinit", &[&folder]) {
                self.md.tr.reqs.insert(id, CoreReq::TbInit);
                self.md.tr.tb_folder = Some(folder);
            }
        }
        match self.md.tr.core.request("tbprobe", &[fen]) {
            Some(id) => { self.md.tr.reqs.insert(id, CoreReq::Probe(w)); }
            None => { self.md.tr.eg_start = None; self.show_toast(&t("The tablebases could not answer this position."), true); }
        }
    }

    /// Tries another position of the kind `id` (see tl::eg_variant). When the tables have refused 30 positions, the
    /// standard one is used.
    fn eg_hunt_next(&mut self) {
        let Some((id, name, tries, last, mut rng)) = self.md.tr.eg_hunt.take() else { return };
        let Some(d) = tl::ENDGAMES.iter().find(|e| e.id == id) else { return };
        match (tries < 30).then(|| tl::eg_variant(d, &mut rng, &last)).flatten() {
            Some(fen) => { self.md.tr.eg_hunt = Some((id.clone(), name.clone(), tries + 1, last, rng)); self.start_endgame(&id, &name, &fen); }
            None => self.start_endgame(&id, &name, d.fen),
        }
    }

    fn eg_started(&mut self, probe: Option<Probe>) {
        let Some((id, name, fen)) = self.md.tr.eg_start.take() else { return };
        if self.md.tr.eg_hunt.as_ref().is_some_and(|h| h.0 == id) {
            let fits = probe.as_ref().is_some_and(|p| p.result == tl::eg_goal(&id) && p.dtz.abs() >= tl::eg_min_dtz(&id));
            if !fits { self.md.tr.eg_start = None; self.eg_hunt_next(); return; }
            self.md.tr.eg_hunt = None;
        }
        let max = self.md.tr.tb_max;
        if max == 0 { self.show_toast(&t("No tablebase files were found in the Syzygy folder (Settings → Engine)"), true); return; }
        let pieces = fen.split(' ').next().unwrap_or("").chars().filter(|c| c.is_ascii_alphabetic()).count() as u32;
        if pieces > max { self.show_toast(&tv("This position has {pieces} pieces; your tablebases go up to {max}", &[("pieces", &pieces.to_string()), ("max", &max.to_string())]), true); return; }
        let Some(start) = probe else { self.show_toast(&t("This position is not in your tablebases (castling rights, or a table file is missing)"), true); return };
        if start.result == "loss" { self.show_toast(&t("This position is lost for the side to move; choose another one"), true); return; }
        let Ok(mut g) = Game::new(&fen, false) else { return };
        self.eg_forget_probe(true);
        let side = if fen.split(' ').nth(1) == Some("b") { Side::B } else { Side::W };
        g.set_header("Event", "Endgame practice");
        g.set_header(if side == Side::W { "White" } else { "Black" }, "You");
        g.set_header(if side == Side::W { "Black" } else { "White" }, "Tablebase");
        self.md.tr.puzset = None;
        self.md.tr.drill = None;
        self.set_mode_game(g);
        let mut s = TrainState::idle();
        s.idle = false;
        s.p = Puzzle { kind: "endgame".into(), id: id.clone(), fen: fen.clone(), side: side.ch().to_string(), ..Default::default() };
        s.eg = Some(Eg { id, name, goal: start.result.clone(), mistakes: 0, hints: 0, user_moves: 0, probe: Some(start), success: false, result: String::new(), after: None, tries: vec![] });
        self.md.mode = Mode::Train(Box::new(s));
        self.flipped = side == Side::B;
        self.md.shapes.clear();
    }

    fn repeated(&self, node: NodeId) -> bool {
        let k = self.game.node(node).pos.key();
        let mut n = self.game.path(node).iter().filter(|&&x| self.game.node(x).pos.key() == k).count();
        if self.game.node(self.game.root).pos.key() == k { n += 1; }
        n >= 3
    }

    fn eg_finish(&mut self, success: bool, text: String) {
        let Mode::Train(tr) = &mut self.md.mode else { return };
        let Some(eg) = tr.eg.as_mut() else { return };
        tr.done = true; tr.busy = false; tr.msg.clear();
        eg.success = success;
        eg.result = text;
        let (id, m) = (eg.id.clone(), eg.mistakes + eg.hints);
        self.md.shapes.clear();
        let mut prog = self.eg_progress();
        tl::eg_record(&mut prog, &id, success, m);
        self.store.set(EG_KEY, &serde_json::to_string(&prog).unwrap_or_default());
    }

    fn after_endgame_move(&mut self, node: NodeId, before: NodeId) {
        self.md.shapes.clear();
        let rep = self.repeated(node);
        let pos = self.game.node(node).pos;
        let fen = pos.to_fen();
        let Mode::Train(tr) = &mut self.md.mode else { return };
        let side = tr.p.side();
        let Some(eg) = tr.eg.as_mut() else { return };
        if let Some((ok, text)) = tl::finished(&eg.goal, &pos, side, eg.user_moves + 1, rep) { eg.user_moves += 1; self.eg_finish(ok, text); return; }
        tr.busy = true;
        tr.msg = t("Checking…");
        self.tb_probe(&fen, EgWait::AfterUser(node, before));
    }

    fn eg_probe_answer(&mut self, w: EgWait, probe: Option<Probe>) {
        match w {
            EgWait::Start => self.eg_started(probe),
            EgWait::AfterUser(node, before) => {
                let Mode::Train(tr) = &mut self.md.mode else { return };
                let Some(eg) = tr.eg.as_mut() else { return };
                let Some(after) = probe else { tr.busy = false; self.eg_finish(false, t("The tablebases could not answer this position.")); return };
                if !tl::judge_move(&eg.goal, &after) {
                    eg.mistakes += 1;
                    tr.failed = true;
                    let san = local_san(&self.game.node(node).san);
                    let count50 = self.game.node(node).pos.halfmove >= 60 && after.result == "draw";
                    tr.msg = if eg.goal == "win" && count50 { tv("{san} lets the win slip: the 50-move rule would end the game first. Try another move.", &[("san", &san)]) }
                        else if eg.goal == "win" { tv("{san} lets the win slip. Try another move.", &[("san", &san)]) } else { tv("{san} loses. Try another move.", &[("san", &san)]) };
                    tr.timer = Some((Instant::now() + Duration::from_millis(900), TStep::Undo(node, before)));
                    return;
                }
                eg.user_moves += 1;
                tr.msg.clear();
                // a pawn ending is won when the pawn has promoted and the position is still won; the rest is a basic
                // mate
                if eg.goal == "win" && self.game.node(node).san.contains('=') && tr.p.fen.split(' ').next().unwrap_or("").contains(['p', 'P']) {
                    self.eg_finish(true, t("The pawn has queened; the rest is a basic mate."));
                    return;
                }
                let tries: Vec<String> = if eg.goal == "draw" && after.keep.len() > 1 { after.keep.clone() } else { vec![] };
                eg.after = Some(after);
                eg.tries = tries.iter().map(|u| (u.clone(), None)).collect();
                tr.timer = Some((Instant::now() + Duration::from_millis(350), TStep::EgReply));
                // every move of the tables draws, so the positions after them decide which one is the best try
                let pos = self.game.node(node).pos;
                for (i, u) in tries.iter().enumerate() {
                    let id = pos.move_from_uci(u).and_then(|m| self.md.tr.core.request("tbprobe", &[&pos.apply(&m).to_fen()]));
                    match id { Some(id) => { self.md.tr.reqs.insert(id, CoreReq::EgTry(node, i)); } None => self.eg_try_answer(node, i, None) }
                }
            }
            EgWait::AfterReply => {
                // the win can be lost without a wrong move now, when an earlier one let the 50-move limit be reached
                let lost = if let Mode::Train(tr) = &self.md.mode { tr.eg.as_ref().is_some_and(|eg| eg.goal == "win") && probe.as_ref().is_some_and(|p| p.result != "win") } else { false };
                if let Mode::Train(tr) = &mut self.md.mode { tr.busy = false; if let Some(eg) = tr.eg.as_mut() { eg.probe = probe; } }
                if lost { self.eg_finish(false, t("The win is gone: the 50-move rule ends the game before mate.")); }
            }
        }
    }

    /// The answer for the position after the tables' move `i`. With the last one the best try is known.
    fn eg_try_answer(&mut self, node: NodeId, i: usize, probe: Option<Probe>) {
        if self.game.current != node { return; }
        let from = self.game.node(node).pos;
        let path: Vec<NodeId> = std::iter::once(self.game.root).chain(self.game.path(node)).collect();
        let keys: Vec<_> = path.iter().map(|&n| self.game.node(n).pos.key()).collect();
        let Mode::Train(tr) = &mut self.md.mode else { return };
        let Some(eg) = tr.eg.as_mut() else { return };
        if let Some(x) = eg.tries.get_mut(i) { x.1 = Some(probe); }
        if eg.tries.iter().any(|x| x.1.is_none()) { return; }
        let ease = |u: &str, p: &Option<Option<Probe>>| {
            let (Some(m), Some(Some(p))) = (from.move_from_uci(u), p) else { return f64::MAX };
            let to = from.apply(&m);
            // the user's answer may bring an old position back too, and the third time is a draw
            let seen = |q: &crate::chess::position::Position| { let q = q.key(); keys.iter().filter(|k| **k == q).count() };
            let back = p.keep.iter().filter_map(|u| to.move_from_uci(u)).map(|m| seen(&to.apply(&m))).max().unwrap_or(0);
            tl::draw_try_ease(&from, &to, &p.keep, seen(&to) + back)
        };
        let best = eg.tries.iter().map(|(u, p)| (ease(u, p), u.clone())).min_by(|a, b| a.0.total_cmp(&b.0));
        if let (Some((e, u)), Some(a)) = (best, eg.after.as_mut()) { if e < f64::MAX { a.best = Some(u); } }
        eg.tries.clear();
    }

    // ------------------------------------------------------------------ every frame

    pub(super) fn train_tick(&mut self, ctx: &Context) {
        self.timed_tick(ctx);
        // the engine's answer about a different move
        let alt = if let Mode::Train(tr) = &self.md.mode { tr.alt } else { None };
        if let Some((a, b, node, before)) = alt {
            if self.mq_done(a) && self.mq_done(b) {
                let la = self.mq_take(a).flatten().and_then(|l| l.into_iter().next().flatten());
                let lb = self.mq_take(b).flatten().and_then(|l| l.into_iter().next().flatten());
                if let Mode::Train(tr) = &mut self.md.mode { tr.alt = None; }
                let mover = self.game.node(before).pos.turn;
                let ok = match (la, lb) {
                    (Some(x), Some(y)) => {
                        let wa = engine::white_pov(&x, mover != Side::W);
                        let wb = engine::white_pov(&y, mover != Side::W);
                        let (ca, cb) = (engine::win_chance(wa.cp, wa.mate), engine::win_chance(wb.cp, wb.mate));
                        let diff = if mover == Side::W { cb - ca } else { ca - cb };
                        diff <= 0.05
                    }
                    _ => false,
                };
                self.train_judged(node, before, ok, true);
            }
        }
        let timer = if let Mode::Train(tr) = &self.md.mode { tr.timer } else { None };
        let Some((at, step)) = timer else { return };
        let now = Instant::now();
        if now < at { ctx.request_repaint_after(at - now); return; }
        // the tables' moves in a drawn ending are still being compared (three seconds at most)
        if step == TStep::EgReply && now < at + Duration::from_secs(3) && matches!(&self.md.mode, Mode::Train(tr) if tr.eg.as_ref().is_some_and(|e| !e.tries.is_empty())) { ctx.request_repaint_after(Duration::from_millis(30)); return; }
        if let Mode::Train(tr) = &mut self.md.mode { tr.timer = None; }
        match step {
            TStep::Next => {
                let id = if let Mode::Train(tr) = &self.md.mode { tr.p.id.clone() } else { return };
                self.next_puzzle(Some(id), None);
            }
            TStep::First => {
                let Mode::Train(tr) = &mut self.md.mode else { return };
                let u = tr.p.first.clone();
                tr.busy = false;
                let root = self.game.root;
                let before = self.game.node(root).pos;
                tr.started = Some(Instant::now());
                if let Some(n) = self.game.play_uci(&u, root) {
                    if let Some(m) = self.game.node(n).mv { if self.s.animate { self.board.animate(&before, &m, false, 160.0); } }
                    self.game.go_to(n);
                }
                self.changed(true);
            }
            TStep::Undo(node, before) => {
                if node < self.game.nodes.len() { self.game.delete_from(node); }
                self.game.go_to(before);
                if let Mode::Train(tr) = &mut self.md.mode { tr.busy = false; }
                self.changed(true);
            }
            TStep::Reply => {
                let Mode::Train(tr) = &mut self.md.mode else { return };
                let u = tr.p.line.get(tr.step + 1).cloned().unwrap_or_default();
                let last = self.last_mainline();
                let before = self.game.node(last).pos;
                match self.game.play_uci(&u, last) {
                    Some(n) => {
                        if let Some(m) = self.game.node(n).mv { if self.s.animate { self.board.animate(&before, &m, false, 160.0); } }
                        self.game.go_to(n);
                        if let Mode::Train(tr) = &mut self.md.mode { tr.busy = false; tr.step += 2; }
                        self.changed(true);
                    }
                    None => self.train_finish(true),
                }
            }
            TStep::EgReply => {
                let Mode::Train(tr) = &mut self.md.mode else { return };
                let side = tr.p.side();
                let Some(eg) = tr.eg.as_mut() else { return };
                let Some(best) = eg.after.take().and_then(|a| a.best) else { self.eg_finish(false, t("The tablebase move could not be played.")); return };
                let last = self.last_mainline();
                let before = self.game.node(last).pos;
                let Some(reply) = self.game.play_uci(&best, last) else { self.eg_finish(false, t("The tablebase move could not be played.")); return };
                if let Some(m) = self.game.node(reply).mv { if self.s.animate { self.board.animate(&before, &m, false, 160.0); } }
                self.game.go_to(reply);
                self.changed(true);
                let rep = self.repeated(reply);
                let pos = self.game.node(reply).pos;
                let (goal, um) = if let Mode::Train(tr) = &self.md.mode { let e = tr.eg.as_ref().unwrap(); (e.goal.clone(), e.user_moves) } else { return };
                if let Some((ok, text)) = tl::finished(&goal, &pos, side, um, rep) { self.eg_finish(ok, text); return; }
                self.tb_probe(&pos.to_fen(), EgWait::AfterReply);
            }
        }
    }

    pub(super) fn sight_on(&self) -> bool { self.md.tr.sight.as_ref().is_some_and(|s| !s.over) && matches!(self.md.mode, Mode::Train(_)) }

    fn start_sight(&mut self) {
        self.set_idle();
        let seed = 1 + (tl::now_ms() as u64 % 2_147_483_646);
        let mut rng = tl::Rng::new(seed);
        let target = rng.below(64) as u8;
        self.md.tr.sight = Some(Sight { target, ends: Instant::now() + Duration::from_millis(SIGHT_MS), right: 0, wrong: 0, over: false, rng, flash: None });
    }

    /// A click on the board during Board sight
    pub(super) fn sight_click(&mut self, sq: u8) {
        if !self.sight_on() { return; }
        let Some(s) = self.md.tr.sight.as_mut() else { return };
        let ok = sq == s.target;
        s.flash = Some((sq, ok, Instant::now()));
        if ok {
            s.right += 1;
            let mut next = s.rng.below(64) as u8;
            if next == s.target { next = (next + 9) % 64; }
            s.target = next;
        } else { s.wrong += 1; }
    }

    /// (best of today, best ever)
    fn sight_bests(&self) -> (u32, u32) {
        let rec: Option<(String, u32, u32)> = self.store.get(SIGHT_KEY).and_then(|s| serde_json::from_str(s).ok());
        match rec { Some((d, today, best)) => (if d == tl::today_utc() { today } else { 0 }, best), None => (0, 0) }
    }

    fn sight_tick(&mut self, ctx: &Context) {
        let Some(s) = self.md.tr.sight.as_mut() else { return };
        if s.over { return; }
        let now = Instant::now();
        if now < s.ends { ctx.request_repaint_after(Duration::from_millis(250)); return; }
        s.over = true;
        let right = s.right;
        let (today, best) = self.sight_bests();
        self.store.set(SIGHT_KEY, &serde_json::to_string(&(tl::today_utc(), today.max(right), best.max(right))).unwrap_or_default());
        self.show_toast(&tn("Time is up: {n} square found.", "Time is up: {n} squares found.", right as i64, &[]), false);
    }

    fn sight_items(&self) -> Vec<PItem> {
        let Some(s) = self.md.tr.sight.as_ref() else { return vec![] };
        let (today, best) = self.sight_bests();
        let mut out = vec![PItem::Section(t("Board sight"))];
        if s.over {
            out.push(PItem::Status(tn("Time is up: {n} square found.", "Time is up: {n} squares found.", s.right as i64, &[]), Tone::Normal));
            out.push(PItem::Stats(vec![tv("Wrong {n}", &[("n", &s.wrong.to_string())]), tv("Best today {n}", &[("n", &today.to_string())]), tv("Best {n}", &[("n", &best.to_string())])]));
            out.push(PItem::Buttons(vec![pbtn("train-sight", t("Again"), BtnKind::Primary)]));
        } else {
            let name = format!("{}{}", (b'a' + s.target % 8) as char, s.target / 8 + 1);
            let tone = match s.flash { Some((_, false, at)) if at.elapsed() < Duration::from_millis(400) => Tone::Bad, _ => Tone::Normal };
            out.push(PItem::Status(tv("Click {square}", &[("square", &name)]), tone));
            let left = s.ends.saturating_duration_since(Instant::now()).as_millis() as u64;
            out.push(PItem::Stats(vec![clock_text(left + 999), tv("Found {n}", &[("n", &s.right.to_string())]), tv("Wrong {n}", &[("n", &s.wrong.to_string())])]));
            out.push(PItem::Para(t("The board has no coordinates. F turns it round, so you can practise from Black's side too."), false));
        }
        out.push(PItem::Minor(vec![pbtn("train-sight-stop", t("Back to the training menu"), BtnKind::Ghost)]));
        out
    }

    /// Starts the check of old own puzzles, if there are any, once each time the app runs.
    fn maybe_check_puzzles(&mut self, ctx: &Context) {
        if self.md.tr.check_tried { return; }
        self.md.tr.check_tried = true;
        let todo: Vec<(String, String)> = self.puzzles().items.iter().filter(|p| tl::needs_check(p)).map(|p| (p.id.clone(), p.fen.clone())).collect();
        if todo.is_empty() { return; }
        let Some(path) = (if self.s.engine_path.is_empty() { crate::engine::default_engine_path() } else { Some(self.s.engine_path.clone()) }) else { return };
        let c = ctx.clone();
        self.md.tr.check = Some(crate::pzcheck::PzCheck::start(path, todo, move || c.request_repaint()));
    }

    fn poll_puzzle_check(&mut self) {
        let mut changed = false;
        let mut end = false;
        loop {
            let Some(c) = self.md.tr.check.as_ref() else { return };
            match c.rx.try_recv() {
                Ok(crate::pzcheck::Msg::Done(id, win)) => { changed = true; self.puzzles().checked(&id, win); }
                Ok(_) => { end = true; break; }
                Err(std::sync::mpsc::TryRecvError::Empty) => break,
                Err(_) => { end = true; break; }
            }
        }
        if changed { self.save_puzzles(); }
        if end { self.md.tr.check = None; }
    }

    pub(super) fn train_global_tick(&mut self, ctx: &Context) {
        if matches!(self.md.mode, Mode::Train(_)) { self.maybe_check_puzzles(ctx); }
        if self.md.tr.check.is_some() { self.poll_puzzle_check(); }
        if self.md.tr.core.state == State::Off && self.md.tr.reqs.is_empty() { return; }
        self.md.tr.core.poll();
        for ev in std::mem::take(&mut self.md.tr.core.events) {
            match ev {
                DbEvent::Progress(what, done, total) if what == "puzzles" => { if let Some(im) = self.md.tr.import.as_mut() { im.0 = if total > 0 { (done as f32 / total as f32).min(1.0) } else { 0.0 }; } }
                DbEvent::Progress(what, done, _) if what == "ctg" => self.book_progress(done),
                DbEvent::Progress(what, done, _) if what == "mine" => { if let Some(m) = self.md.tr.mine.as_mut() { m.done = done as usize; } }
                DbEvent::Exit => {
                    self.md.tr.tb_folder = None;
                    if self.drop_mine() { self.show_toast(&t("The search for puzzles failed"), true); }
                    // a download goes on without the core, which starts again for the import
                    if self.md.tr.fetch.is_none() && self.md.tr.pending_import.is_none() {
                        let stopped = self.md.tr.import.as_ref().is_some_and(|i| i.1);
                        if self.md.tr.import.take().is_some() && !stopped { self.show_toast(&t("The import failed"), true); }
                        self.drop_temp_csv();
                    }
                    self.core_gone();
                    self.book_lost();
                }
                _ => {}
            }
        }
        if self.md.tr.core.state == State::Starting { ctx.request_repaint_after(Duration::from_millis(60)); }
        // a set that should be loaded when the core is running
        if self.md.tr.core.ready() && self.md.tr.set == SetStatus::Loading && !self.md.tr.reqs.values().any(|r| matches!(r, CoreReq::PzOpen | CoreReq::PzInfo)) {
            let path = puzzle_file().unwrap_or_else(|| crate::settings::data_dir().join(PUZZLE_FILE).to_string_lossy().to_string());
            if let Some(id) = self.md.tr.core.request("pzopen", &[&path]) { self.md.tr.reqs.insert(id, CoreReq::PzOpen); }
        }
        // puzzles that were asked for while the set was loading
        if self.md.tr.set != SetStatus::Loading && self.md.tr.puzset.as_ref().is_some_and(|p| p.fetching)
            && !self.md.tr.reqs.values().any(|r| matches!(r, CoreReq::PzPick(_) | CoreReq::PzSpecial(_))) {
            match self.md.tr.set.clone() {
                SetStatus::Broken(e) | SetStatus::Error(e) => self.set_lost(&e),
                SetStatus::Missing => self.set_lost(""),   // the start page offers the download
                _ => self.fetch_set(),
            }
        }
        // an endgame that was chosen while the core was starting
        if self.md.tr.core.ready() && !self.md.tr.reqs.values().any(|r| matches!(r, CoreReq::Probe(_))) {
            if let Some(fen) = self.md.tr.eg_start.as_ref().map(|e| e.2.clone()) { self.tb_probe(&fen, EgWait::Start); }
        }
        if self.md.tr.core.state == State::Failed {
            if self.md.tr.set == SetStatus::Loading { self.md.tr.set = SetStatus::Error(t("The puzzle set needs rsengine (the engine that ships with rsBase).")); }
            if self.md.tr.eg_start.take().is_some() { self.show_toast(&t("Endgame practice needs rsengine (the engine that ships with rsBase)"), true); }
        }
        // in the order they were sent: "tbinit" says how many pieces the tables have before "tbprobe" needs it
        let mut ids: Vec<u64> = self.md.tr.reqs.keys().copied().collect();
        ids.sort_unstable();
        for id in ids {
            let Some(rep) = self.md.tr.core.take(id) else { continue };
            let Some(req) = self.md.tr.reqs.remove(&id) else { continue };
            match req {
                CoreReq::PzOpen => match rep {
                    Ok(r) => { self.md.tr.set_count = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0); if let Some(i) = self.md.tr.core.request("pzinfo", &[]) { self.md.tr.reqs.insert(i, CoreReq::PzInfo); } }
                    Err(e) => self.md.tr.set = if e.contains("No puzzle file") || e.contains("cannot open") || e.contains("not found") { SetStatus::Missing } else { SetStatus::Broken(e) },
                },
                CoreReq::PzInfo => match rep {
                    Ok(r) => {
                        self.md.tr.set_themes = r.rows.iter().filter(|f| f.first().map(String::as_str) == Some("theme") && f.len() >= 3).map(|f| (f[1].clone(), f[2].parse().unwrap_or(0))).collect();
                        // a set or an rsengine from before the openings sends no such rows, and the menu then has no
                        // opening filter
                        self.md.tr.set_openings = r.rows.iter().filter(|f| f.first().map(String::as_str) == Some("opening") && f.len() >= 3 && tl::opening_ok(&f[1]))
                            .map(|f| (f[1].clone(), f[2].parse().unwrap_or(0), f.get(3).cloned().unwrap_or_default())).collect();
                        self.md.tr.set = SetStatus::Ready;
                        // requests are handled in order, so the list of seen puzzles is loaded before the first
                        // pzpick
                        let seen = crate::settings::data_dir().join(SEEN_FILE).to_string_lossy().to_string();
                        if let Some(i) = self.md.tr.core.request("pzseen", &[&seen]) { self.md.tr.core.forget(i); }
                    }
                    Err(e) => self.md.tr.set = SetStatus::Broken(e),
                },
                CoreReq::Glicko(pid, weight, mut att) => {
                    // with an engine without pzglicko the rating stays as it was, and the attempt is stored anyway
                    let Some(g) = rep.ok().and_then(|r| tl::parse_glicko(&r.info)) else { Self::append_history(&att); continue };
                    let d = self.set_state().apply_glicko(g, weight);
                    self.save_set_state();
                    att.after = self.set_state().rating;
                    Self::append_history(&att);
                    if let Mode::Train(tr) = &mut self.md.mode { if tr.p.id == pid { tr.delta = Some(d); } }
                }
                CoreReq::PzPick(widen) => {
                    let items: Vec<Puzzle> = match &rep { Ok(r) => r.rows.iter().filter_map(|f| tl::parse_pick_row(f)).map(|x| tl::to_train_puzzle(&x)).collect(), Err(_) => vec![] };
                    if let Ok(r) = &rep { let c = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0); self.set_state().cursor = c; self.save_set_state(); }
                    if let Err(e) = &rep { self.set_lost(e); continue; }
                    if items.is_empty() && widen < tl::WINDOWS.len() && rep.is_ok() {
                        // nothing in the window: open it (±100, ±200, ±400), then take any rating with this theme
                        let (r, lvl) = { let s = self.set_state(); (s.rating, s.level.clone()) };
                        let (lo, hi) = if widen + 1 < tl::WINDOWS.len() { tl::rating_window(r, &lvl, widen + 1) } else { (0, 4000) };
                        self.pick_request(lo, hi, widen + 1);
                        continue;
                    }
                    let Some(ps) = self.md.tr.puzset.as_mut() else { continue };
                    ps.fetching = false;
                    if items.is_empty() { ps.empty = true; }
                    ps.queue.extend(items);
                    let waiting = matches!(&self.md.mode, Mode::Train(tr) if tr.idle && tr.busy);
                    if waiting { self.next_set_puzzle(); }
                }
                CoreReq::PzSheet(n, print, widen) => self.sheet_answer(n, print, widen, &rep),
                CoreReq::PzSpecial(wide) => {
                    if let Err(e) = &rep { self.set_lost(e); continue; }
                    let items: Vec<Puzzle> = match &rep { Ok(r) => r.rows.iter().filter_map(|f| tl::parse_pick_row(f)).map(|x| tl::to_train_puzzle(&x)).collect(), Err(_) => vec![] };
                    let cursor: u64 = rep.as_ref().ok().and_then(|r| r.info.first()).and_then(|x| x.parse().ok()).unwrap_or(0);
                    let Some(ps) = self.md.tr.puzset.as_mut() else { continue };
                    if let SetMode::Streak { cursor: c, .. } = &mut ps.mode { *c = cursor; }
                    if let SetMode::Hidden(h) = &mut ps.mode { h.cursor = cursor; }
                    let mut items = items;
                    if let SetMode::Timed(r) = &mut ps.mode {
                        r.cursor = cursor;
                        items.sort_by_key(|p| p.rating);
                        // nothing in this band: try the next one, until there are no more
                        if items.is_empty() && rep.is_ok() && r.band < TIMED_BANDS {
                            let (b, sd, c) = (r.band, r.seed, r.cursor);
                            r.band += 1;
                            self.timed_pick(b, sd, c);
                            continue;
                        }
                    }
                    if items.is_empty() && !wide && rep.is_ok() {
                        // nothing near that rating: any rating for the daily puzzle, a wider window for Streak
                        let m = ps.mode.clone();
                        match m {
                            SetMode::Daily => self.special_pick(0, 4000, tl::daily_seed(&tl::today_utc()), 0, true),
                            SetMode::Streak { target, seed, cursor, .. } => self.special_pick(target - 300, target + 300, seed, cursor, true),
                            SetMode::Cycle(_) => self.cycle_pick(0, 4000, true),
                            SetMode::Hidden(h) => self.hidden_pick(h.seed, h.cursor, true),
                            SetMode::Rated | SetMode::Timed(_) => {}
                        }
                        continue;
                    }
                    ps.fetching = false;
                    if items.is_empty() { ps.empty = true; }
                    let fresh_cycle = matches!(&ps.mode, SetMode::Cycle(c) if c.total == 0);
                    if let SetMode::Cycle(c) = &mut ps.mode { if c.total == 0 { c.total = items.len(); } }
                    if fresh_cycle && !items.is_empty() {
                        let rec = CycleRec { set: items.iter().map(|p| CycleItem { id: p.id.clone(), fen: p.fen.clone(), first: p.first.clone(), line: p.line.clone(), rating: p.rating, themes: p.themes.clone() }).collect(), times: vec![] };
                        self.store.set(CYCLE_KEY, &serde_json::to_string(&rec).unwrap_or_default());
                    }
                    let Some(ps) = self.md.tr.puzset.as_mut() else { continue };
                    ps.queue.extend(items);
                    let waiting = matches!(&self.md.mode, Mode::Train(tr) if tr.idle && tr.busy);
                    if waiting { self.next_set_puzzle(); }
                }
                CoreReq::Book(r, serial) => self.book_answer(r, serial, rep),
                CoreReq::TbInit => { self.md.tr.tb_max = match &rep { Ok(r) => r.info.get(1).and_then(|x| x.parse().ok()).unwrap_or(0), Err(_) => 0 }; }
                CoreReq::Probe(w) => { let p = rep.ok().and_then(|r| tl::parse_probe(&r.info)); self.eg_probe_answer(w, p); }
                CoreReq::EgTry(node, i) => { let p = rep.ok().and_then(|r| tl::parse_probe(&r.info)); self.eg_try_answer(node, i, p); }
                CoreReq::Mine => {
                    self.drop_mine();
                    match rep {
                        Ok(r) => {
                            let now = tl::now_ms();
                            let list: Vec<Puzzle> = r.rows.iter().filter_map(|f| tl::parse_mined_row(f, now)).collect();
                            let games: i64 = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0);
                            let added = self.puzzles().add(list);
                            if added > 0 { self.save_puzzles(); }
                            let mut text = tn("{n} game searched, {puzzles}", "{n} games searched, {puzzles}", games, &[("puzzles", &tn("{n} new puzzle", "{n} new puzzles", added as i64, &[]))]);
                            // the first 6 moves are not searched, so games that end there are left out (FIRST_PLY in pzmine.cpp)
                            let short: i64 = r.info.get(2).and_then(|x| x.parse().ok()).unwrap_or(0);
                            if short > 0 { text = format!("{text}. {}", tn("{n} game was left out because it ends within the first 6 moves.", "{n} games were left out because they end within the first 6 moves.", short, &[])); }
                            self.show_toast(&text, false);
                            if added > 0 { if let Some(c) = self.ctx.clone() { self.start_training(&c, None); } }
                        }
                        Err(e) => self.show_toast(&crate::i18n::t_err(&e), true),
                    }
                }
                CoreReq::Import => {
                    let stopped = self.md.tr.import.as_ref().is_some_and(|i| i.1);
                    self.md.tr.import = None;
                    self.drop_temp_csv();
                    match rep {
                        Ok(r) => { let n: i64 = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0); self.show_toast(&tn("{n} puzzle imported", "{n} puzzles imported", n, &[]), false); }
                        Err(e) => if !stopped { self.show_toast(&e, true); },
                    }
                    self.md.tr.set = SetStatus::Unknown;
                }
            }
        }
    }

    /// Starts the training core: requests and their answers, also used outside the mode for the import. The rsengine
    /// that ships with rsBase is tried first, because the analysis engine may not have the rsdb mode.
    pub(super) fn ensure_core(&mut self) -> bool {
        match self.md.tr.core.state { State::Ready | State::Starting => return true, State::Failed => { self.md.tr.core = Rsdb::default(); } State::Off => {} }
        let mut paths = vec![];
        if let Some(d) = engine::default_engine_path() { paths.push(d); }
        if !self.s.engine_path.is_empty() && !paths.contains(&self.s.engine_path) { paths.push(self.s.engine_path.clone()); }
        let Some(ctx) = self.ctx.clone() else { return false };
        for p in paths { let c = ctx.clone(); if self.md.tr.core.start(&p, move || c.request_repaint()) { return true; } }
        false
    }

    fn load_set(&mut self) {
        if self.md.tr.set != SetStatus::Unknown { return; }
        if !self.ensure_core() { self.md.tr.set = SetStatus::Error(t("The puzzle set needs rsengine (the engine that ships with rsBase).")); return; }
        self.md.tr.set = SetStatus::Loading;
    }

    fn pick_request(&mut self, lo: i32, hi: i32, widen: usize) {
        let st = self.set_state().clone();
        let (themes, all) = st.pick_themes();
        let (lo, hi, seed, cursor) = (lo.to_string(), hi.to_string(), st.seed.to_string(), st.cursor.to_string());
        let mut args = vec!["8", &lo, &hi, &themes, &seed, &cursor];
        if all { args.push("all"); }
        let op = st.pick_opening(&self.md.tr.set_openings).map(|o| format!("op:{o}"));
        if let Some(o) = &op { args.push(o); }
        match self.md.tr.core.request("pzpick", &args) {
            Some(id) => { self.md.tr.reqs.insert(id, CoreReq::PzPick(widen)); }
            None => self.set_lost("The database core closed"),
        }
    }

    /// The core cannot send any more puzzles. Those that are here can still be solved.
    fn set_lost(&mut self, why: &str) {
        let Some(ps) = self.md.tr.puzset.as_mut() else { return };
        ps.fetching = false;
        if !ps.queue.is_empty() || matches!(&self.md.mode, Mode::Train(tr) if !tr.idle) { return; }
        self.md.tr.puzset = None;
        self.set_idle();
        if !why.is_empty() { self.show_toast(why, true); }
    }

    fn fetch_set(&mut self) {
        if let Some(ps) = self.md.tr.puzset.as_mut() { ps.fetching = true; }
        if self.md.tr.set != SetStatus::Ready { self.load_set(); }
        if self.md.tr.set == SetStatus::Loading { return; }   // asked again when the set is open
        let mode = self.md.tr.puzset.as_ref().map(|p| p.mode.clone()).unwrap_or(SetMode::Rated);
        match mode {
            SetMode::Rated => {}
            SetMode::Daily => { self.special_pick(1500, 2200, tl::daily_seed(&tl::today_utc()), 0, false); return; }
            SetMode::Streak { target, seed, cursor, .. } => { self.special_pick(target - 60, target + 60, seed, cursor, false); return; }
            SetMode::Hidden(h) => { self.hidden_pick(h.seed, h.cursor, false); return; }
            SetMode::Timed(r) => {
                if let Some(PuzSet { mode: SetMode::Timed(x), .. }) = self.md.tr.puzset.as_mut() { x.band += 1; }
                self.timed_pick(r.band, r.seed, r.cursor);
                return;
            }
            SetMode::Cycle(c) => {
                // the set is fixed, so puzzles are fetched only for a new one
                if c.total == 0 { let r = self.set_state().rating; self.cycle_pick(r - CYCLE_BELOW.0, r - CYCLE_BELOW.1, false); }
                else if let Some(ps) = self.md.tr.puzset.as_mut() { ps.fetching = false; }
                return;
            }
        }
        let (r, lvl) = { let s = self.set_state(); (s.rating, s.level.clone()) };
        let (lo, hi) = tl::rating_window(r, &lvl, 0);
        self.pick_request(lo, hi, 0);
    }

    /// Fetches one puzzle for the daily puzzle or Streak: any theme, within the given ratings. `wide`: the window has
    /// already been opened once. For the daily puzzle popular ones are preferred (popularity of 90 or more); an older
    /// rsengine ignores that argument.
    fn special_pick(&mut self, lo: i32, hi: i32, seed: u64, cursor: u64, wide: bool) {
        let daily = self.md.tr.puzset.as_ref().is_some_and(|p| p.mode == SetMode::Daily);
        let (lo, hi, seed, cursor) = (lo.max(0).to_string(), hi.to_string(), seed.max(1).to_string(), cursor.to_string());
        let mut args = vec!["1", &lo, &hi, "-", &seed, &cursor];
        if daily && !wide { args.push("pop:90"); }
        match self.md.tr.core.request("pzpick", &args) {
            Some(id) => { self.md.tr.reqs.insert(id, CoreReq::PzSpecial(wide)); }
            None => self.set_lost("The database core closed"),
        }
    }

    fn start_daily(&mut self) {
        let today = tl::today_utc();
        let rec: Option<(String, bool)> = self.store.get(DAILY_KEY).and_then(|s| serde_json::from_str(s).ok());
        if let Some((d, won)) = &rec { if *d == today { self.show_toast(&t(if *won { "You solved today's puzzle. A new one comes tomorrow." } else { "You tried today's puzzle. A new one comes tomorrow." }), false); return; } }
        self.begin_set(PuzSet { queue: vec![], fetching: false, empty: false, mode: SetMode::Daily });
        self.md.tr.drill = None;
        self.next_set_puzzle();
    }

    fn start_streak(&mut self) {
        let seed = 1 + (tl::now_ms() as u64 % 2_147_483_646);
        self.begin_set(PuzSet { queue: vec![], fetching: false, empty: false,
            mode: SetMode::Streak { target: STREAK_START, solved: 0, skip_left: true, seed, cursor: 0, over: false } });
        self.md.tr.drill = None;
        self.next_set_puzzle();
    }

    fn streak_best(&self) -> u32 { self.store.get(STREAK_KEY).and_then(|s| s.trim().parse().ok()).unwrap_or(0) }

    /// The mode of the puzzle on the board, when it is one of the special modes
    fn special_mode(&self) -> Option<SetMode> {
        match (&self.md.mode, &self.md.tr.puzset) {
            (Mode::Train(tr), Some(ps)) if tr.p.kind == "set" && ps.mode != SetMode::Rated => Some(ps.mode.clone()),
            _ => None,
        }
    }

    /// The end of such a puzzle. It has no rating, no history and is not marked as seen.
    fn special_finish(&mut self, won: bool) {
        let Some(ps) = self.md.tr.puzset.as_mut() else { return };
        match &mut ps.mode {
            SetMode::Daily => {
                let rec = (tl::today_utc(), won);
                self.store.set(DAILY_KEY, &serde_json::to_string(&rec).unwrap_or_default());
                // there is one puzzle a day, so no next one comes
                if let Mode::Train(tr) = &mut self.md.mode { tr.timer = None; }
            }
            SetMode::Streak { target, solved, over, .. } => {
                if won { *solved += 1; *target += STREAK_STEP; }
                else {
                    *over = true;
                    if let Mode::Train(tr) = &mut self.md.mode { tr.timer = None; }
                }
                // stored with every puzzle, because a streak can also be left
                let n = *solved;
                if n > self.streak_best() { self.store.set(STREAK_KEY, &n.to_string()); }
            }
            SetMode::Timed(r) => {
                if won { r.solved += 1; }
                let over = r.over;
                // the next puzzle comes quickly because the clock is running; a wrong move stays on the board a
                // little longer
                let wait = if won { 250 } else { 700 };
                if let Mode::Train(tr) = &mut self.md.mode { tr.timer = if over { None } else { Some((Instant::now() + Duration::from_millis(wait), TStep::Next)) }; }
            }
            SetMode::Cycle(c) => {
                c.done += 1;
                if won { c.solved += 1; }
                let wait = if won { 250 } else { 900 };
                if let Mode::Train(tr) = &mut self.md.mode { tr.timer = Some((Instant::now() + Duration::from_millis(wait), TStep::Next)); }
            }
            SetMode::Hidden(_) => {
                let mut rec = self.hidden_rec();
                rec.count(won);
                self.store.set(HIDDEN_KEY, &serde_json::to_string(&rec).unwrap_or_default());
                // here the final position is worth a look, so the next puzzle waits for the button
                if let Mode::Train(tr) = &mut self.md.mode { tr.timer = None; }
            }
            SetMode::Rated => {}
        }
    }

    fn hidden_rec(&mut self) -> HiddenRec {
        if let Some(r) = self.store.get(HIDDEN_KEY).and_then(|s| serde_json::from_str(s).ok()) { return r; }
        let r = self.set_state().rating;
        HiddenRec { level: (r - 300).clamp(600, 2800), ..Default::default() }
    }

    fn start_hidden(&mut self) {
        let seed = 1 + (tl::now_ms() as u64 % 2_147_483_646);
        self.begin_set(PuzSet { queue: vec![], fetching: false, empty: false, mode: SetMode::Hidden(HiddenRun { seed, cursor: 0, shown: false }) });
        self.md.tr.drill = None;
        self.next_set_puzzle();
    }

    fn hidden_pick(&mut self, seed: u64, cursor: u64, wide: bool) {
        let rec = self.hidden_rec();
        let w = if wide { 400 } else { 60 };
        let (lo, hi, seed, cursor) = ((rec.level - w).max(0).to_string(), (rec.level + w).to_string(), seed.max(1).to_string(), cursor.to_string());
        match self.md.tr.core.request("pzpick", &["1", &lo, &hi, rec.theme(), &seed, &cursor]) {
            Some(id) => { self.md.tr.reqs.insert(id, CoreReq::PzSpecial(wide)); }
            None => self.set_lost("The database core closed"),
        }
    }

    /// The node whose position stays on the board during a hidden-board puzzle: the one before the user's first move.
    /// None when the board shows the game as usual.
    pub(super) fn hidden_board(&self) -> Option<NodeId> {
        let (Mode::Train(tr), Some(SetMode::Hidden(h))) = (&self.md.mode, self.special_mode()) else { return None };
        if tr.done || h.shown { return None; }
        let root = self.game.root;
        if tr.p.first.is_empty() { Some(root) } else { self.game.node(root).children.first().copied().or(Some(root)) }
    }

    /// Starts a cycle: again through the stored set, or through a new set with `fresh` or when there is none.
    fn start_cycle(&mut self, fresh: bool) {
        let rec: CycleRec = self.store.get(CYCLE_KEY).and_then(|s| serde_json::from_str(s).ok()).unwrap_or_default();
        let resume = !fresh && !rec.set.is_empty() && rec.times.len() < CYCLE_MAX;
        let mut run = CycleRun { cycle: 1, total: 0, done: 0, solved: 0, started: None, target_ms: None, ms: 0, over: false };
        let mut queue = vec![];
        if resume {
            run.cycle = rec.times.len() as u32 + 1;
            run.total = rec.set.len();
            run.target_ms = rec.times.last().map(|x| x.0 / 2);
            queue = rec.set.iter().map(|c| {
                let side = if c.fen.split(' ').nth(1) == Some("w") { "b" } else { "w" };
                Puzzle { kind: "set".into(), id: c.id.clone(), lc_id: c.id.trim_start_matches("lc-").to_string(), fen: c.fen.clone(), first: c.first.clone(), plies: c.line.len().div_ceil(2) as u32,
                    line: c.line.clone(), side: side.into(), rating: c.rating, themes: c.themes.clone(), strict: true, ..Default::default() }
            }).collect();
        } else {
            self.store.remove(CYCLE_KEY);
        }
        self.begin_set(PuzSet { queue, fetching: false, empty: false, mode: SetMode::Cycle(run) });
        self.md.tr.drill = None;
        self.next_set_puzzle();
    }

    fn cycle_pick(&mut self, lo: i32, hi: i32, wide: bool) {
        let seed = (1 + (tl::now_ms() as u64 % 2_147_483_646)).to_string();
        let (lo, hi) = (lo.max(0).to_string(), hi.max(lo + 100).to_string());
        match self.md.tr.core.request("pzpick", &[CYCLE_SIZE, &lo, &hi, "-", &seed, "0", "pop:80"]) {
            Some(id) => { self.md.tr.reqs.insert(id, CoreReq::PzSpecial(wide)); }
            None => self.set_lost("The database core closed"),
        }
    }

    /// The last puzzle of a cycle is finished: stores its time and result.
    fn cycle_complete(&mut self) {
        let Some(PuzSet { mode: SetMode::Cycle(c), .. }) = self.md.tr.puzset.as_mut() else { return };
        if c.over { return; }
        c.ms = c.started.map(|s| s.elapsed().as_millis() as u64).unwrap_or(0);
        c.over = true;
        let (ms, solved, total, target) = (c.ms, c.solved, c.total, c.target_ms);
        let mut rec: CycleRec = self.store.get(CYCLE_KEY).and_then(|s| serde_json::from_str(s).ok()).unwrap_or_default();
        rec.times.push((ms, solved));
        self.store.set(CYCLE_KEY, &serde_json::to_string(&rec).unwrap_or_default());
        if let Mode::Train(tr) = &mut self.md.mode { tr.timer = None; tr.done = true; tr.busy = false; }
        let msg = tv("Cycle done: {solved} of {total} in {time}.", &[("solved", &solved.to_string()), ("total", &total.to_string()), ("time", &clock_text(ms))]);
        let msg = match target { Some(t0) if ms <= t0 => format!("{msg} {}", t("Inside the target time.")), _ => msg };
        self.show_toast(&msg, false);
    }

    fn start_puzzle_set(&mut self) {
        self.begin_set(PuzSet { queue: vec![], fetching: false, empty: false, mode: SetMode::Rated });
        self.md.tr.drill = None;
        self.next_set_puzzle();
    }

    /// Imports a puzzle file from the disk. The engine reads a .csv directly; a .zst is unpacked by the app first.
    fn import_puzzles(&mut self) {
        let Some(src) = rfd::FileDialog::new().add_filter(&t("Lichess puzzle file"), &["csv", "zst"]).pick_file() else { return };
        if !self.ensure_core() { self.show_toast(&t("The import needs rsengine (the engine that ships with rsBase)"), true); return; }
        self.md.tr.import = Some((0.0, false));
        self.md.tr.set = SetStatus::Loading;
        if src.extension().is_some_and(|e| e.eq_ignore_ascii_case("zst")) {
            let c = self.ctx.clone();
            self.md.tr.fetch = Some(crate::pzfetch::PzFetch::unpack_file(src, crate::settings::data_dir(), move || if let Some(c) = &c { c.request_repaint(); }));
            return;
        }
        let dst = crate::settings::data_dir().join(PUZZLE_FILE).to_string_lossy().to_string();
        self.md.tr.pending_import = Some((src.to_string_lossy().to_string(), dst));
    }

    /// Downloads the Lichess puzzle file, unpacks it and imports it, all with one button.
    fn download_puzzles(&mut self) {
        if self.md.tr.import.is_some() { return; }
        if !self.ensure_core() { self.show_toast(&t("The import needs rsengine (the engine that ships with rsBase)"), true); return; }
        self.md.tr.import = Some((0.0, false));
        self.md.tr.set = SetStatus::Loading;
        let c = self.ctx.clone();
        self.md.tr.fetch = Some(crate::pzfetch::PzFetch::download(crate::settings::data_dir(), move || if let Some(c) = &c { c.request_repaint(); }));
    }

    /// The core has ended. Each question that is open gets an error as its answer, except for those that are settled here.
    fn core_gone(&mut self) {
        if matches!(self.md.tr.set, SetStatus::Ready | SetStatus::Loading) { self.md.tr.set = SetStatus::Unknown; }
        self.md.tr.reqs.retain(|_, r| !matches!(r, CoreReq::PzOpen | CoreReq::PzInfo | CoreReq::Import | CoreReq::Mine));
    }

    fn drop_temp_csv(&mut self) { if let Some(p) = self.md.tr.temp_csv.take() { let _ = std::fs::remove_file(p); } }

    // ------------------------------------------------------------------ actions

    pub(super) fn train_act(&mut self, ctx: &Context, a: &str) {
        match a {
            "next" => { let id = if let Mode::Train(tr) = &self.md.mode { Some(tr.p.id.clone()) } else { None }; self.next_puzzle(id, None); }
            "skip" => {
                let Mode::Train(tr) = &self.md.mode else { return };
                if tr.p.kind == "set" && self.special_mode().is_some() {
                    if let Some(PuzSet { mode: SetMode::Streak { skip_left, .. }, .. }) = self.md.tr.puzset.as_mut() { if !*skip_left { return; } *skip_left = false; }
                    self.next_puzzle(None, None);
                    return;
                }
                let Mode::Train(tr) = &self.md.mode else { return };
                if tr.p.kind == "set" { if tr.failed { self.train_finish(false); } self.next_puzzle(None, None); }
                else {
                    // a wrong move counts, also when the puzzle is left without the solution
                    let id = tr.p.id.clone();
                    let own = tr.eg.is_none();
                    if tr.failed && !tr.done && own { self.train_finish(false); }
                    // the only puzzle that is due stays on the board
                    let now = tl::now_ms();
                    if own && self.md.tr.drill.is_none() && self.puzzles().next(now, Some(&id)).is_some_and(|p| p.id == id) { self.show_toast(&t("No other puzzle is due"), false); return; }
                    self.next_puzzle(Some(id), None);
                }
            }
            "hint" => {
                // no hints while the clock is running or the board is hidden
                if matches!(self.special_mode(), Some(SetMode::Timed(_) | SetMode::Cycle(_) | SetMode::Hidden(_))) { return; }
                let Mode::Train(tr) = &mut self.md.mode else { return };
                if tr.done || tr.busy { return; }
                if let Some(eg) = tr.eg.as_mut() {
                    let Some(u) = eg.probe.as_ref().and_then(|p| p.best.clone()) else { return };
                    eg.hints += 1;
                    let (f, to) = (sq_from_name(&u[0..2]), sq_from_name(&u[2..4]));
                    if let (Some(f), Some(to)) = (f, to) { self.md.shapes = vec![AutoShape { from: f, to, color: ArrowColor::Green, width: 12.0, opacity: 0.8 }]; }
                    if let Mode::Train(tr) = &mut self.md.mode { tr.msg = t("The tablebase move is marked"); }
                    return;
                }
                let Some(u) = tr.p.line.get(tr.step).cloned() else { return };
                tr.failed = true;
                tr.mild = true; tr.msg = t("The piece to move is marked");
                if let Some(f) = sq_from_name(&u[0..2]) { self.md.shapes = vec![AutoShape { from: f, to: f, color: ArrowColor::Green, width: 0.0, opacity: 1.0 }]; }
                self.line_grade(false);
            }
            "solution" => {
                let Mode::Train(tr) = &mut self.md.mode else { return };
                if tr.done || tr.busy { return; }
                tr.failed = true;
                tr.shown = true;
                self.line_grade(false);
                let Mode::Train(tr) = &self.md.mode else { return };
                let line: Vec<String> = tr.p.line.iter().skip(tr.step).take(2 * tr.p.user_plies()).cloned().collect();
                let mut at = self.last_mainline();
                for u in line { match self.game.play_uci(&u, at) { Some(c) => at = c, None => break } }
                self.game.go_to(at);
                self.md.shapes.clear();
                self.changed(true);
                self.train_finish(false);
            }
            "analyze" | "analyze-last" => {
                let g = if a == "analyze-last" { match self.md.tr.last_game.clone() { Some(g) => g, None => return } } else { self.game.clone() };
                self.md.tr.puzset = None; self.md.tr.drill = None; self.eg_drop(); self.close_set();
                self.md.mode = Mode::Analysis;
                self.md.shapes.clear();
                self.md.saved = None;
                self.set_mode_game(g);
                self.view = View::Analysis;
            }
            "line-play" => if let Some((c, g)) = self.practised_line().or_else(|| self.md.tr.last_line.clone()) {
                self.md.tr.puzset = None; self.md.tr.drill = None; self.close_set();
                self.play_from_line(c, g);
            }
            "delete" => { let id = if let Mode::Train(tr) = &self.md.mode { tr.p.id.clone() } else { return }; self.puzzles().remove(&id); self.save_puzzles(); self.next_puzzle(None, None); }
            "exit" | "back" => self.end_training(),
            "practice" => {
                let p = { let pz = self.puzzles(); let mut v = pz.items.clone(); v.sort_by(|a, b| a.bx.cmp(&b.bx).then(a.due.partial_cmp(&b.due).unwrap_or(std::cmp::Ordering::Equal))); v.first().cloned() };
                if let Some(p) = p { if let Some(x) = self.puzzles().items.iter_mut().find(|x| x.id == p.id) { x.due = tl::now_ms(); } self.next_puzzle(None, Some(p.id)); }
            }
            "find" => self.open_mistakes_ask(false),
            "replay" => {
                let g = self.md.saved.as_ref().map(|s| s.game.clone());
                if g.as_ref().is_none_or(|g| g.mainline().len() < 2) { self.show_toast(&t("Open a game on the analysis board first (from a database or a PGN file), then start Replay training from Training or from the ⋯ menu"), false); return; }
                self.start_replay_dialog();
            }
            "set-solve" => self.start_puzzle_set(),
            "daily" => self.start_daily(),
            "streak" => self.start_streak(),
            "timed" => self.start_timed(),
            "hidden" => self.start_hidden(),
            "type" => self.open_typed_move(),
            "unhide" => {
                let Mode::Train(tr) = &mut self.md.mode else { return };
                if tr.done || tr.busy { return; }
                tr.failed = true;
                if let Some(PuzSet { mode: SetMode::Hidden(h), .. }) = self.md.tr.puzset.as_mut() { h.shown = true; }
            }
            "cycle" => self.start_cycle(false),
            "sight" => self.start_sight(),
            "sight-stop" => { self.md.tr.sight = None; }
            "cycle-new" => self.start_cycle(true),
            "set-change" => { self.md.tr.puzset = None; self.md.tr.drill = None; self.set_idle(); }
            "set-import" => self.import_puzzles(),
            "set-download" => self.download_puzzles(),
            "set-history" => self.open_dash(),
            "sheet-set" => self.open_sheet(false),
            "sheet-own" => self.open_sheet(true),
            "game-link" => {
                let Mode::Train(tr) = &self.md.mode else { return };
                if let Some(url) = tl::game_link(&tr.p.game, &tr.p.fen) { ctx.copy_text(url); self.show_toast(&tv("{what} copied", &[("what", &t("Link"))]), false); }
            }
            "eg-play" => {
                let id = self.md.tr.chosen.clone();
                if let Some(d) = tl::ENDGAMES.iter().find(|e| e.id == id) { self.start_endgame(d.id, &t(d.name), d.fen); }
            }
            "eg-board" => { if let Some(s) = &self.md.saved { let fen = s.game.pos().to_fen(); self.start_endgame("board", &t("Position from the board"), &fen); } }
            "eg-again" => {
                let Mode::Train(tr) = &self.md.mode else { return };
                let Some(eg) = &tr.eg else { return };
                let (id, name, fen) = (eg.id.clone(), eg.name.clone(), tr.p.fen.clone());
                self.start_endgame(&id, &name, &fen);
            }
            "eg-next" => {
                let Mode::Train(tr) = &self.md.mode else { return };
                let Some(eg) = &tr.eg else { return };
                let (id, name, fen) = (eg.id.clone(), eg.name.clone(), tr.p.fen.clone());
                if tl::ENDGAMES.iter().any(|e| e.id == id) {
                    self.md.tr.eg_hunt = Some((id, name, 0, fen, tl::Rng::new(tl::now_ms() as u64)));
                    self.eg_hunt_next();
                } else { self.start_endgame(&id, &name, &fen); }
            }
            "eg-other" => self.set_idle(),
            "settings" => self.settings_at(0),
            _ => {
                if let Some(k) = a.strip_prefix("study-") { let k = k.to_string(); self.study_start(&k); }
                else if let Some(k) = a.strip_prefix("unstudy-") { let v: Vec<Study> = self.study_list().into_iter().filter(|s| s.key != k).collect(); self.study_save(&v); }
                let _ = ctx;
            }
        }
    }

    // ------------------------------------------------------------------ the study list of the week

    fn study_list(&self) -> Vec<Study> { patterns::load(self.store.get(patterns::STUDY_KEY), tl::now_ms()) }
    fn study_save(&mut self, v: &[Study]) { self.store.set(patterns::STUDY_KEY, &serde_json::to_string(v).unwrap_or_default()); }

    /// Puts a pattern of the error report on the list. One that is there gets the new positions.
    fn study_add(&mut self, p: &Pattern, eco_name: &str) {
        let s = Study::new(p, eco_name, tl::now_ms());
        if s.items.is_empty() { return; }
        let mut v = self.study_list();
        v.retain(|x| x.key != s.key);
        v.push(s);
        self.study_save(&v);
    }

    fn study_start(&mut self, key: &str) {
        let Some(s) = self.study_list().into_iter().find(|s| s.key == key) else { return };
        let queue = s.queue();
        self.md.tr.puzset = None;
        self.md.tr.drill = Some(Drill { total: queue.len(), queue, solved: 0, retry: false, study: s.key });
        self.next_puzzle(None, None);
    }

    fn study_solved(&mut self, id: &str) {
        let Some(key) = self.md.tr.drill.as_ref().map(|d| d.study.clone()) else { return };
        let mut v = self.study_list();
        if let Some(s) = v.iter_mut().find(|s| s.key == key) { if !s.solved.iter().any(|x| x == id) { s.solved.push(id.to_string()); } }
        self.study_save(&v);
    }

    fn study_section(&self) -> Vec<PItem> {
        let v = self.study_list();
        if v.is_empty() { return vec![]; }
        let mut out = vec![PItem::Section(t("Study list of this week"))];
        for s in &v {
            let (done, all) = (s.done(), s.items.len());
            out.push(PItem::Para(s.title(), true));
            out.push(PItem::Para(tv("{done} of {total} solved", &[("done", &done.to_string()), ("total", &all.to_string())]), false));
            out.push(PItem::Buttons(vec![pbtn(&format!("train-study-{}", s.key), if done == all { t("Practice anyway") } else { t("Practice") }, BtnKind::Normal), pbtn(&format!("train-unstudy-{}", s.key), t("Remove"), BtnKind::Ghost)]));
        }
        out
    }

    pub(super) fn train_select_opts(&mut self, id: &str) -> (Vec<(String, String)>, String) {
        match id {
            "ps-level" => (tl::LEVELS.iter().map(|l| (l.0.to_string(), t(l.1))).collect(), self.set_state().level.clone()),
            "ps-theme" => {
                let mut v = vec![(String::new(), t("All themes"))];
                for (k, n, label) in tl::theme_options(&self.md.tr.set_themes) { v.push((k, format!("{label} ({})", format_int(n as i64)))); }
                let cur = self.set_state().theme.clone();
                (v, cur)
            }
            "ps-theme2" => {
                let first = self.set_state().theme.clone();
                let mut v = vec![(String::new(), t("No second theme"))];
                for (k, n, label) in tl::theme_options(&self.md.tr.set_themes) { if k != first { v.push((k, format!("{label} ({})", format_int(n as i64)))); } }
                let cur = self.set_state().theme2.clone();
                (v, cur)
            }
            "ps-opening" => {
                let mut v = vec![(String::new(), t("All openings"))];
                for (k, n, label) in tl::opening_options(&self.md.tr.set_openings) { v.push((k, format!("{label} ({})", format_int(n as i64)))); }
                let cur = self.set_state().opening.clone();
                (v, cur)
            }
            "ps-variation" => {
                let family = self.set_state().opening.clone();
                let mut v = vec![(String::new(), t("All variations"))];
                for (k, n, label) in tl::variation_options(&self.md.tr.set_openings, &family) { v.push((k, format!("{label} ({})", format_int(n as i64)))); }
                let cur = self.set_state().variation.clone();
                (v, cur)
            }
            _ => {
                let prog = self.eg_progress();
                let v = tl::ENDGAMES.iter().map(|e| (e.id.to_string(), format!("{} · {}{}", t(e.group), t(e.name), if prog.get(e.id).is_some_and(|p| p.wins > 0) { "  ✓" } else { "" }))).collect();
                (v, self.md.tr.chosen.clone())
            }
        }
    }

    pub(super) fn train_select_pick(&mut self, id: &str, v: &str) {
        match id {
            "ps-level" => { self.set_state().level = v.to_string(); self.save_set_state(); if let Some(ps) = self.md.tr.puzset.as_mut() { ps.queue.clear(); } }
            "ps-theme" | "ps-theme2" => {
                let st = self.set_state();
                if id == "ps-theme" { st.theme = v.to_string(); } else { st.theme2 = v.to_string(); }
                if st.theme.is_empty() || st.theme2 == st.theme { st.theme2.clear(); }
                self.save_set_state();
                if let Some(ps) = self.md.tr.puzset.as_mut() { ps.queue.clear(); ps.empty = false; }
            }
            "ps-opening" | "ps-variation" => {
                let st = self.set_state();
                if id == "ps-opening" { if st.opening != v { st.variation.clear(); } st.opening = v.to_string(); } else { st.variation = v.to_string(); }
                self.save_set_state();
                if let Some(ps) = self.md.tr.puzset.as_mut() { ps.queue.clear(); ps.empty = false; }
            }
            "eg-pick" => self.md.tr.chosen = v.to_string(),
            _ => {}
        }
    }

    /// For the walk through the screens: chooses the opening family with the longest name among those that have
    /// variations, so that the widest labels are on the screen. Does nothing with a set without openings.
    pub(super) fn tour_pick_family(&mut self) {
        let ops = &self.md.tr.set_openings;
        let Some(k) = tl::opening_options(ops).into_iter().filter(|o| !tl::variation_options(ops, &o.0).is_empty()).max_by_key(|o| o.2.chars().count()).map(|o| o.0) else { return };
        self.train_select_pick("ps-opening", &k);
    }

    /// For the walk through the screens: the error report of a few games. Names and numbers are made up.
    pub(super) fn tour_error_report(&mut self) {
        let rec = |san: &str, loss: f64, move_no: u32, phase: &'static str, clock: &str| MoveRec { fen: "r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP2BPPP/R1BQ1RK1 w - - 0 9".into(), mover: Side::W, uci: "c4d5".into(), san: san.into(), loss, best: vec!["b2b3".into()], move_no, ply: (move_no * 2 - 1) as usize, win_before: 0.55, phase, clock: clock.into(), facts: Default::default() };
        let mut rep = tl::ErrorReport::default();
        rep.add_game("Longfamilyname, Alexander", "Double-Barrelled, Maxime", Some(("D37".into(), "Queen's Gambit Declined: Harrwitz Attack, Main Line".into())), Some(84.5), 1,
            &[rec("cxd5", 0.02, 9, "opening", "1:20:10"), rec("Qc2", 0.12, 14, "middlegame", "0:55:02"), rec("Rxd5", 0.31, 27, "middlegame", "0:04:40"), rec("Kf2", 0.08, 41, "endgame", "0:00:25")]);
        rep.add_game("Averyverylongname, Rameshbabu", "Longfamilyname, Alexander", Some(("B90".into(), "Sicilian Defense: Najdorf Variation, English Attack".into())), Some(71.0), 2,
            &[rec("Be3", 0.01, 6, "opening", "1:28:00"), rec("g4", 0.22, 17, "middlegame", "0:31:15"), rec("Nd5", 0.45, 24, "middlegame", "0:02:05")]);
        for g in 3..29 {
            let mut m = rec("Nd5", if g < 14 { 0.2 + g as f64 / 100.0 } else { 0.0 }, 14, "middlegame", "0:00:31");
            m.facts = patterns::Facts { kind: if g < 14 { "tactic" } else { "" }, ending: "", fast: true };
            let calm: Vec<MoveRec> = (0..12).map(|i| rec("Kf2", 0.0, 30 + i, "endgame", "0:10:00")).chain((0..4).map(|i| rec("Be3", 0.0, 10 + i, "middlegame", "0:10:00"))).collect();
            rep.add_game("Longfamilyname, Alexander", "Double-Barrelled, Maxime", Some(("D37".into(), "Queen's Gambit Declined: Harrwitz Attack, Main Line".into())), Some(80.0), g, &[vec![m], calm].concat());
            rep.add_played(true, &format!("2026.{:02}.10", 1 + g / 3), "", if g % 3 == 0 { "1-0" } else { "0-1" });
        }
        let mut d = ErDlg::new(rep, 3);
        d.open = Some(0);
        d.row_open = Some(3);
        self.md.tr.er = Some(d);
    }

    // ------------------------------------------------------------------ the panel

    fn train_prompt(p: &Puzzle) -> (String, String) {
        if let Some(pr) = &p.prompt { return (pr.title.clone(), pr.sub.clone()); }
        let who = if p.side() == Side::W { t("White") } else { t("Black") };
        let game = [p.white.as_str(), p.black.as_str()].iter().filter(|x| !x.is_empty() && **x != "?").copied().collect::<Vec<_>>().join(" – ");
        let year = if !p.date.is_empty() && p.date != "????.??.??" { format!(" ({})", p.date.chars().take(4).collect::<String>()) } else { String::new() };
        // a puzzle found by pzmine was not missed by anybody, so there is no move to name
        if p.played.is_empty() {
            return (tv("{who} to move: find the best move", &[("who", &who)]),
                tv("From {game}{x}, move {moveNo}.", &[("game", &if game.is_empty() { t("this game") } else { game }), ("x", &year), ("moveNo", &p.move_no.to_string())]));
        }
        (tv("{who} to move: find the best move", &[("who", &who)]),
         tv("In {game}{x}, {moveNo}{x2}{played} was played here.", &[("game", &if game.is_empty() { t("this game") } else { game }), ("x", &year), ("moveNo", &p.move_no.to_string()), ("x2", if p.side() == Side::W { "." } else { "..." }), ("played", &local_san(&p.played))]))
    }

    pub(super) fn train_items(&mut self) -> Vec<PItem> {
        let now = tl::now_ms();
        let st = self.puzzles().stats(now);
        let stats = PItem::Stats(vec![tv("{n} due", &[("n", &st.due.to_string())]), tn("{n} puzzle", "{n} puzzles", st.total as i64, &[]), tv("{n} learned", &[("n", &st.learned.to_string())])]);
        let (idle, busy_msg) = match &self.md.mode { Mode::Train(tr) => (tr.idle, if tr.idle && tr.busy { Some(tr.msg.clone()) } else { None }), _ => return vec![] };
        if let Some(m) = busy_msg { return vec![PItem::Status(m, Tone::Normal)]; }
        if idle && self.md.tr.sight.is_some() { return self.sight_items(); }
        if idle {
            // The start page: first the puzzle set, which works without any games of the user, then the puzzles from
            // own mistakes, then the endgames
            let mut first = vec![pbtn("train-back", t("Back to analysis"), BtnKind::Ghost)];
            if self.md.tr.last_line.is_some() { first.push(pbtn("train-line-play", t("Play on from the end of the line"), BtnKind::Ghost)); }
            let mut out = vec![PItem::Minor(first)];
            out.extend(self.study_section());
            out.extend(self.set_section());
            out.push(PItem::Section(t("From your games")));
            out.push(PItem::Para(if st.total > 0 { tv("{n} due", &[("n", &st.due.to_string())]) + " · " + &tn("{n} puzzle", "{n} puzzles", st.total as i64, &[]) } else { t("Made from the mistakes in the games you analyse.") }, false));
            let _ = stats;
            let mut b = vec![];
            if st.total > 0 { b.push(pbtn("train-practice", if st.due > 0 { t("Practice") } else { t("Practice anyway") }, BtnKind::Normal)); }
            if st.total > 0 { b.push(pbtn("train-sheet-own", t("Worksheet…"), BtnKind::Normal).tip(t("Puzzles to print, with the solutions on a page of their own"))); }
            b.push(pbtn("train-find", t("Find mistakes in database games…"), BtnKind::Normal));
            b.push(pbtn("train-replay", t("Replay training…"), BtnKind::Normal).tip(t("Guess the moves of a game, one by one")));
            out.push(PItem::Buttons(b));
            out.extend(self.endgame_section());
            let (_, best) = self.sight_bests();
            out.push(PItem::Section(t("Board sight")));
            out.push(PItem::Buttons(vec![pbtn("train-sight", t("Find the square"), BtnKind::Normal).tip(if best > 0 { format!("{} {}", t("30 seconds: a square is named, you click it on a board without coordinates."), tv("Your best: {n}", &[("n", &best.to_string())])) } else { t("30 seconds: a square is named, you click it on a board without coordinates.") })]));
            return out;
        }
        let Mode::Train(tr) = &self.md.mode else { return vec![] };
        if let Some(eg) = &tr.eg { return self.endgame_items(tr, eg); }
        let p = &tr.p;
        let done_text = if tr.shown { t("Solution shown") } else if tr.failed { t("Solved, but not on the first try") } else { t("Solved") };
        let tone = if tr.done && !tr.failed { Tone::Good } else if !tr.msg.is_empty() && !tr.done && !tr.mild { Tone::Bad } else { Tone::Normal };
        if p.kind == "set" { if let Some(m) = self.special_mode() { return self.special_items(tr, &m, tone); } }
        if p.kind == "set" {
            let ss = self.md.tr.set_state.clone().unwrap_or_default();
            let themes: Vec<String> = p.themes.iter().filter(|t| !tl::HIDDEN_THEMES.contains(&t.as_str())).take(3).map(|x| tl::theme_label(x)).collect();
            let status = if tr.done { done_text } else if tr.busy && tr.msg.is_empty() { t("Your opponent moves…") } else if !tr.msg.is_empty() { tr.msg.clone() } else { tv("{x} to move: find the best move", &[("x", &if p.side() == Side::W { t("White") } else { t("Black") })]) };
            // One line for the status, one for the numbers, and the buttons for this moment. The id and the themes of
            // the puzzle are shown only at the end, because the themes would give the idea away.
            let delta = tr.delta.map(|d| format!(" ({}{})", if d >= 0 { "+" } else { "−" }, d.abs())).unwrap_or_default();
            let mut sv = vec![tv("Your rating {rating}{delta}", &[("rating", &tl_rating(&ss)), ("delta", &delta)]), tv("Puzzle rated {rating}", &[("rating", &p.rating.to_string())])];
            if ss.streak > 1 { sv.push(tv("{streak} in a row", &[("streak", &ss.streak.to_string())])); }
            let mut out = vec![PItem::Status(status, tone), PItem::Stats(sv)];
            if tr.done {
                let mut tags = themes;
                if !p.opening.is_empty() { tags.push(tl::opening_title(&p.opening, &self.md.tr.set_openings)); }
                if !tags.is_empty() { out.push(PItem::Para(tags.join(" · "), false)); }
            }
            if tr.done {
                // after a clean solution the next puzzle comes by itself; after a miss the board stays, so that the
                // solution can be studied
                if tr.failed { out.push(PItem::Buttons(vec![pbtn("train-next", t("Next puzzle"), BtnKind::Primary), pbtn("train-analyze", t("Analyze position"), BtnKind::Normal)])); }
            } else {
                out.push(PItem::Buttons(vec![pbtn("train-hint", t("Hint"), BtnKind::Normal).off(tr.busy), pbtn("train-solution", t("Show solution"), BtnKind::Normal).off(tr.busy)]));
            }
            let mut minor = vec![];
            if !tr.done { minor.push(pbtn("train-skip", t("Skip"), BtnKind::Ghost).off(tr.busy)); }
            if self.md.tr.last_game.is_some() { minor.push(pbtn("train-analyze-last", t("Analyze the previous puzzle"), BtnKind::Ghost)); }
            // after a miss the board stays, and the whole game may be worth a look
            if tr.done && tr.failed && tl::game_link(&p.game, &p.fen).is_some() { minor.push(pbtn("train-game-link", t("Copy the game link"), BtnKind::Ghost).tip(t("The game on Lichess that this puzzle comes from"))); }
            minor.push(pbtn("train-set-change", t("Back to the puzzle menu"), BtnKind::Ghost));
            out.push(PItem::Minor(minor));
            return out;
        }
        let (title, sub) = Self::train_prompt(p);
        let status = if tr.done { done_text } else if !tr.msg.is_empty() { tr.msg.clone() } else { title };
        let mut main: Vec<PBtn> = vec![];
        let mut minor = vec![];
        if tr.done {
            if tr.failed {
                let label = match &self.md.tr.drill { Some(d) => tv("Next ({length} left)", &[("length", &d.queue.len().to_string())]), None => t("Next puzzle") };
                main.push(pbtn("train-next", label, BtnKind::Primary));
                main.push(pbtn("train-analyze", t("Analyze position"), BtnKind::Normal));
                if p.id == "repline" { minor.push(pbtn("train-line-play", t("Play on from the end of the line"), BtnKind::Ghost)); }
            }
        } else {
            main.push(pbtn("train-hint", t("Hint"), BtnKind::Normal).off(tr.busy));
            main.push(pbtn("train-solution", t("Show solution"), BtnKind::Normal).off(tr.busy));
            minor.push(pbtn("train-skip", t("Skip"), BtnKind::Ghost).off(tr.busy));
        }
        if self.md.tr.last_game.is_some() { minor.push(pbtn("train-analyze-last", t("Analyze the previous puzzle"), BtnKind::Ghost)); }
        if p.accept.is_empty() && p.steps.is_empty() && p.kind != "study" { minor.push(pbtn("train-delete", t("Delete puzzle"), BtnKind::Ghost)); }
        minor.push(pbtn("train-set-change", t("Back to the puzzle menu"), BtnKind::Ghost));
        let _ = stats;
        let mut out = vec![PItem::Status(status, tone), PItem::Para(sub, false)];
        if !tr.note.is_empty() { out.push(PItem::Para(tr.note.clone(), false)); }
        if !main.is_empty() { out.push(PItem::Buttons(main)); }
        out.push(PItem::Minor(minor));
        out
    }

    fn set_section(&mut self) -> Vec<PItem> {
        let head = PItem::Section(t("Puzzle set"));
        if self.md.tr.set == SetStatus::Unknown { self.load_set(); }
        let get = PItem::Buttons(vec![pbtn("train-set-download", t("Download puzzles"), BtnKind::Primary),
            pbtn("train-set-import", t("From a file…"), BtnKind::Ghost).tip(t("lichess_db_puzzle.csv or .csv.zst that you already have"))]);
        match self.md.tr.set.clone() {
            SetStatus::Unknown | SetStatus::Loading => vec![head, PItem::Para(if self.md.tr.import.is_some() { t("Reading the puzzle file…") } else { t("Opening the puzzle set…") }, false)],
            SetStatus::Error(e) => vec![head, PItem::Para(e, false)],
            SetStatus::Broken(e) => vec![head, PItem::Para(if e.contains("damaged") { t("The puzzle file is damaged. Download the puzzles again, or read them from a file.") } else { crate::i18n::t_err(&e) }, false), get],
            SetStatus::Missing => vec![head,
                PItem::Para(t("Rated tactics from the Lichess puzzle database (free to use, CC0). rsBase downloads it once and keeps 500,000 well-tested puzzles (about 50 MB)."), false),
                get],
            SetStatus::Ready => {
                let ss = self.set_state().clone();
                let (lo, hi) = tl::rating_window(ss.rating, &ss.level, 0);
                let opts = tl::theme_options(&self.md.tr.set_themes);
                let label_of = |k: &str, none: String| if k.is_empty() { none.clone() } else { opts.iter().find(|o| o.0 == k).map(|o| format!("{} ({})", o.2, format_int(o.1 as i64))).unwrap_or_else(|| tl::theme_label(k)) };
                let theme_label = label_of(&ss.theme, t("All themes"));
                let theme2_label = label_of(&ss.theme2, t("No second theme"));
                let level_label = tl::LEVELS.iter().find(|l| l.0 == ss.level).map(|l| t(l.1)).unwrap_or_default();
                let solved = tn("{n} puzzle solved", "{n} puzzles solved", ss.wins as i64, &[]) + &if ss.games > 0 { format!(" · {}", crate::i18n::pct(((ss.wins as f64 / ss.games as f64) * 100.0).round() as i64)) } else { String::new() };
                let mut out = vec![head,
                    PItem::Stats(vec![tv("Rating {rating}", &[("rating", &tl_rating(&ss))]), solved]),
                    PItem::Selects(vec![("ps-level", t("Difficulty"), level_label), ("ps-theme", t("Theme"), theme_label)])];
                // with a second theme only puzzles that have both are used
                if !ss.theme.is_empty() { out.push(PItem::Selects(vec![("ps-theme2", t("And also"), theme2_label)])); }
                // The opening filter needs a set that knows the openings. A stored choice that this set lacks reads
                // as "All openings", and pick_request then sends no filter.
                let families = tl::opening_options(&self.md.tr.set_openings);
                if !families.is_empty() {
                    // the closed field shows the name without the number of puzzles, which the list has: the names
                    // are long and the field is half the panel
                    let family = families.iter().find(|o| o.0 == ss.opening);
                    let mut row = vec![("ps-opening", t("Opening"), family.map(|o| o.2.clone()).unwrap_or_else(|| t("All openings")))];
                    let vars = family.map(|f| tl::variation_options(&self.md.tr.set_openings, &f.0)).unwrap_or_default();
                    if !vars.is_empty() { row.push(("ps-variation", t("Variation"), vars.iter().find(|o| o.0 == ss.variation).map(|o| o.2.clone()).unwrap_or_else(|| t("All variations")))); }
                    out.push(PItem::Selects(row));
                }
                out.push(PItem::Buttons(vec![pbtn("train-set-solve", t("Solve puzzles"), BtnKind::Primary).tip(tv("Puzzles rated about {lo}–{hi}", &[("lo", &lo.to_string()), ("hi", &hi.to_string())])),
                        pbtn("train-set-history", t("History…"), BtnKind::Normal).tip(t("Your rating over time and your results by theme")),
                        pbtn("train-sheet-set", t("Worksheet…"), BtnKind::Normal).tip(t("Puzzles to print, with the solutions on a page of their own"))]));
                let daily_done = self.store.get(DAILY_KEY).and_then(|x| serde_json::from_str::<(String, bool)>(x).ok()).is_some_and(|(d, _)| d == tl::today_utc());
                let best = self.streak_best();
                out.push(PItem::Buttons(vec![
                    pbtn("train-daily", t("Daily puzzle"), BtnKind::Ghost).off(daily_done).tip(t(if daily_done { "Done for today; a new one comes tomorrow" } else { "One puzzle a day, unrated" })),
                    pbtn("train-streak", t("Streak"), BtnKind::Ghost).tip(if best > 0 { tv("Unrated, no clock: one wrong move ends it. Your best: {n}", &[("n", &best.to_string())]) } else { t("Unrated, no clock: one wrong move ends it") }),
                    pbtn("train-timed", t("Timed run"), BtnKind::Ghost).tip({
                        let rule = t("Three minutes, unrated. Five correct moves in a row add 5 seconds; a wrong move costs 10 seconds.");
                        let (today, ever) = self.timed_bests();
                        if ever > 0 { format!("{rule} {}", tv("Best today {today}, best ever {best}.", &[("today", &today.to_string()), ("best", &ever.to_string())])) } else { rule }
                    }),
                    pbtn("train-cycle", t("Cycle training"), BtnKind::Ghost).tip({
                        let rule = t("The same 60 easier puzzles again and again; each pass aims at half the time of the one before. Unrated.");
                        let rec: Option<CycleRec> = self.store.get(CYCLE_KEY).and_then(|s| serde_json::from_str(s).ok());
                        match rec { Some(r) if !r.set.is_empty() && r.times.len() < CYCLE_MAX => format!("{rule} {}", tv("Next: cycle {n}.", &[("n", &(r.times.len() + 1).to_string())])), _ => rule }
                    }),
                    pbtn("train-hidden", t("Hidden board"), BtnKind::Ghost).tip(t("The board keeps the first position; you type the moves and follow the rest in your head. Unrated."))]));
                out
            }
        }
    }

    /// The moves after the first position of the puzzle, with numbers and the piece letters of the interface language
    fn hidden_line(&self) -> String {
        let Mode::Train(tr) = &self.md.mode else { return String::new() };
        let skip = usize::from(!tr.p.first.is_empty());
        let mut out: Vec<String> = vec![];
        for &n in self.game.path(self.game.current).iter().skip(skip) {
            let Some(parent) = self.game.node(n).parent else { continue };
            let pos = &self.game.node(parent).pos;
            let white = pos.turn == Side::W;
            let san = local_san(&self.game.node(n).san);
            out.push(if white { format!("{}.{san}", pos.fullmove) } else if out.is_empty() { format!("{}...{san}", pos.fullmove) } else { san });
        }
        out.join(" ")
    }

    /// The panel for the special modes: one line for the status, one for the numbers, and the buttons for this moment
    fn special_items(&self, tr: &TrainState, m: &SetMode, tone: Tone) -> Vec<PItem> {
        let side = if tr.p.side() == Side::W { t("White") } else { t("Black") };
        let solving = if tr.busy && tr.msg.is_empty() { t("Your opponent moves…") } else if !tr.msg.is_empty() { tr.msg.clone() } else { tv("{x} to move: find the best move", &[("x", &side)]) };
        let mut out = vec![];
        let mut minor = vec![];
        match m {
            SetMode::Daily => {
                let status = if !tr.done { solving } else if !tr.failed { t("Solved. A new daily puzzle comes tomorrow.") } else { t("Not this time. A new daily puzzle comes tomorrow.") };
                out.push(PItem::Status(status, tone));
                out.push(PItem::Stats(vec![t("Daily puzzle"), tv("Puzzle rated {rating}", &[("rating", &tr.p.rating.to_string())]), tl::today_utc()]));
                if tr.done { out.push(PItem::Buttons(vec![pbtn("train-analyze", t("Analyze position"), BtnKind::Normal)])); }
                else { out.push(PItem::Buttons(vec![pbtn("train-hint", t("Hint"), BtnKind::Normal).off(tr.busy), pbtn("train-solution", t("Show solution"), BtnKind::Normal).off(tr.busy)])); }
            }
            SetMode::Streak { solved, skip_left, over, .. } => {
                let best = self.streak_best();
                let status = if *over { tn("Streak over: {n} puzzle solved.", "Streak over: {n} puzzles solved.", *solved as i64, &[]) } else if tr.done { t("Solved") } else { solving };
                out.push(PItem::Status(status, if *over { Tone::Bad } else { tone }));
                out.push(PItem::Stats(vec![tv("Streak {n}", &[("n", &solved.to_string())]), tv("Best {n}", &[("n", &best.max(*solved).to_string())]), tv("Puzzle rated {rating}", &[("rating", &tr.p.rating.to_string())])]));
                if *over { out.push(PItem::Buttons(vec![pbtn("train-streak", t("New streak"), BtnKind::Primary), pbtn("train-analyze", t("Analyze position"), BtnKind::Normal)])); }
                else if !tr.done {
                    // no hints in a streak; skipping one puzzle is the only help
                    if *skip_left { minor.push(pbtn("train-skip", t("Skip this one (once per streak)"), BtnKind::Ghost).off(tr.busy)); }
                }
            }
            SetMode::Timed(r) => {
                let status = if r.over { tn("Time is up: {n} puzzle solved.", "Time is up: {n} puzzles solved.", r.solved as i64, &[]) } else if tr.done && !tr.failed { t("Solved") } else { solving };
                out.push(PItem::Status(status, if r.over { Tone::Normal } else { tone }));
                let left = r.left().as_millis() as u64;
                let clock = format!("{}:{:02}", left / 60_000, (left / 1000) % 60);
                if r.over {
                    let (today, ever) = self.timed_bests();
                    let mut stats = vec![tv("Solved {n}", &[("n", &r.solved.to_string())])];
                    if r.good + r.bad > 0 { stats.push(tv("Correct moves {pct}%", &[("pct", &(100 * r.good / (r.good + r.bad)).to_string())])); }
                    stats.push(tv("Best today {n}", &[("n", &today.to_string())]));
                    stats.push(tv("Best {n}", &[("n", &ever.to_string())]));
                    out.push(PItem::Stats(stats));
                    out.push(PItem::Buttons(vec![pbtn("train-timed", t("New run"), BtnKind::Primary), pbtn("train-analyze", t("Analyze position"), BtnKind::Normal)]));
                } else {
                    out.push(PItem::Stats(vec![clock, tv("Solved {n}", &[("n", &r.solved.to_string())]), tv("In a row {n}", &[("n", &r.row.to_string())]), tv("Puzzle rated {rating}", &[("rating", &tr.p.rating.to_string())])]));
                }
            }
            SetMode::Cycle(c) => {
                let status = if c.over { tv("Cycle {n} done", &[("n", &c.cycle.to_string())]) } else if tr.done && !tr.failed { t("Solved") } else { solving };
                out.push(PItem::Status(status, if c.over { Tone::Normal } else { tone }));
                let mut stats = vec![tv("Cycle {n}", &[("n", &c.cycle.to_string())]), format!("{} / {}", (c.done + usize::from(!c.over && !tr.done)).min(c.total.max(1)), c.total), clock_text(c.elapsed_ms())];
                if let Some(t0) = c.target_ms { stats.push(tv("Target {time}", &[("time", &clock_text(t0))])); }
                if c.over { stats[1] = tv("Solved {n}", &[("n", &format!("{}/{}", c.solved, c.total))]); }
                out.push(PItem::Stats(stats));
                if c.over {
                    let rec: CycleRec = self.store.get(CYCLE_KEY).and_then(|s| serde_json::from_str(s).ok()).unwrap_or_default();
                    let past: Vec<String> = rec.times.iter().enumerate().map(|(i, (ms, n))| format!("{}. {} · {}/{}", i + 1, clock_text(*ms), n, rec.set.len())).collect();
                    if past.len() > 1 { out.push(PItem::Para(past.join("   "), false)); }
                    let mut b = vec![];
                    if rec.times.len() < CYCLE_MAX { b.push(pbtn("train-cycle", t("Next cycle"), BtnKind::Primary)); }
                    b.push(pbtn("train-cycle-new", t("New set"), if rec.times.len() < CYCLE_MAX { BtnKind::Normal } else { BtnKind::Primary }));
                    out.push(PItem::Buttons(b));
                }
            }
            SetMode::Hidden(h) => {
                let status = if tr.done { if tr.failed { t("Not this time.") } else { t("Solved") } } else { solving };
                out.push(PItem::Status(status, tone));
                let rec: HiddenRec = self.store.get(HIDDEN_KEY).and_then(|s| serde_json::from_str(s).ok()).unwrap_or_default();
                let mut stats = vec![tv("Puzzle rated {rating}", &[("rating", &tr.p.rating.to_string())])];
                if rec.tried > 0 { stats.push(tv("Solved {n}", &[("n", &format!("{}/{}", rec.solved, rec.tried))])); }
                out.push(PItem::Stats(stats));
                // the moves since the position on the board, which alone tell where the pieces are now
                let line = self.hidden_line();
                if !line.is_empty() { out.push(PItem::Para(line, true)); }
                if tr.done {
                    out.push(PItem::Buttons(vec![pbtn("train-next", t("Next puzzle"), BtnKind::Primary), pbtn("train-analyze", t("Analyze position"), BtnKind::Normal)]));
                } else {
                    if !h.shown { out.push(PItem::Para(t("The board keeps the first position. Type your moves and follow the answers in your head."), false)); }
                    let mut b = vec![pbtn("train-type", t("Type a move"), BtnKind::Primary).off(tr.busy)];
                    if !h.shown { b.push(pbtn("train-unhide", t("Show the pieces"), BtnKind::Normal).off(tr.busy).tip(t("The real position comes back; the puzzle counts as missed"))); }
                    b.push(pbtn("train-solution", t("Show solution"), BtnKind::Normal).off(tr.busy));
                    out.push(PItem::Buttons(b));
                }
            }
            SetMode::Rated => {}
        }
        let running = matches!(m, SetMode::Timed(r) if !r.over) || matches!(m, SetMode::Cycle(c) if !c.over);
        if self.md.tr.last_game.is_some() && !running { minor.push(pbtn("train-analyze-last", t("Analyze the previous puzzle"), BtnKind::Ghost)); }
        minor.push(pbtn("train-set-change", t("Back to the puzzle menu"), BtnKind::Ghost));
        out.push(PItem::Minor(minor));
        out
    }

    fn endgame_section(&mut self) -> Vec<PItem> {
        let head = PItem::Section(t("Endgame practice"));
        if self.syzygy_dir().is_empty() {
            return vec![head, PItem::Para(t("Needs the Syzygy tablebase files. The small download of rsBase does not contain them; they can be downloaded in Settings → Engine, or a folder chosen there."), false),
                PItem::Buttons(vec![pbtn("train-settings", t("Open Settings"), BtnKind::Normal)])];
        }
        let (opts, cur) = self.train_select_opts("eg-pick");
        let label = opts.iter().find(|o| o.0 == cur).map(|o| o.1.clone()).unwrap_or_default();
        vec![head, PItem::Selects(vec![("eg-pick", t("Position"), label)]),
            PItem::Buttons(vec![pbtn("train-eg-play", t("Play it"), BtnKind::Primary), pbtn("train-eg-board", t("Position on the board"), BtnKind::Ghost).tip(t("Practise the position that was on the analysis board (7 pieces or fewer)"))])]
    }

    fn endgame_items(&self, tr: &TrainState, eg: &Eg) -> Vec<PItem> {
        let goal = if eg.goal == "win" { t("Win") } else { t("Hold the draw") };
        let side = if tr.p.side() == Side::W { t("White") } else { t("Black") };
        let status = if tr.done { if eg.success { tv("Done: {result}", &[("result", &eg.result)]) } else { eg.result.clone() } } else if !tr.msg.is_empty() { tr.msg.clone() } else { tv("{x} to move: {goal}", &[("x", &side), ("goal", &goal.to_lowercase())]) };
        let sub = if tr.done {
            format!("{}, {}{}{}", tn("{n} move", "{n} moves", eg.user_moves as i64, &[]), if eg.mistakes > 0 { tv("{mistakes} taken back", &[("mistakes", &eg.mistakes.to_string())]) } else { t("no move taken back") }, if eg.hints > 0 { tn(", {n} hint", ", {n} hints", eg.hints as i64, &[]) } else { String::new() }, crate::i18n::stop())
        } else if eg.goal == "draw" {
            tv("{name}. The tablebases play for the win without a mistake; hold the draw for {DRAW_MOVES} moves.", &[("name", &eg.name), ("DRAW_MOVES", &tl::DRAW_MOVES.to_string())])
        } else {
            let x = if tr.p.fen.split(' ').next().unwrap_or("").contains(['p', 'P']) { t("queen the pawn or mate.") } else { t("mate to finish.") };
            tv("{name}. The tablebases defend without a mistake; {x}", &[("name", &eg.name), ("x", &x)])
        };
        let tone = if tr.done && eg.success { Tone::Good } else if (tr.done && !eg.success) || (!tr.msg.is_empty() && tr.failed && tr.busy) { Tone::Bad } else { Tone::Normal };
        let mut b = vec![];
        if tr.done {
            b.push(pbtn("train-eg-next", t("Next position"), BtnKind::Primary));
            b.push(pbtn("train-eg-again", t("Same position again"), BtnKind::Ghost));
        }
        else {
            b.push(pbtn("train-hint", t("Hint"), BtnKind::Normal).off(tr.busy || eg.probe.as_ref().and_then(|p| p.best.as_ref()).is_none()));
            b.push(pbtn("train-eg-again", t("Start again"), BtnKind::Ghost).off(tr.busy));
        }
        b.push(pbtn("train-analyze", t("Analyze position"), BtnKind::Ghost).off(tr.busy));
        b.push(pbtn("train-eg-other", t("Other positions"), BtnKind::Ghost));
        b.push(pbtn("train-exit", t("Exit"), BtnKind::Ghost));
        vec![PItem::Status(status, tone), PItem::Para(sub, false), PItem::Buttons(b)]
    }

    // ------------------------------------------------------------------ Retry (game report) and puzzles from an
    // analysed game

    /// Retry in the game report: shows the moment as a puzzle at once.
    pub(super) fn retry_moment(&mut self, ctx: &Context, p: NodeId, n: NodeId, loss: f64, pv: Vec<String>) {
        if pv.is_empty() { self.show_toast(&t("No engine line for this position; analyze the game again"), true); return; }
        let pp = self.game.node(p).pos;
        let rec = MoveRec { fen: pp.to_fen(), mover: pp.turn, uci: self.game.node(n).uci.clone(), san: self.game.node(n).san.clone(), loss: loss.max(0.2), best: pv, move_no: pp.fullmove, ply: 0, win_before: 0.5, phase: tl::phase_of(&pp), clock: String::new(), facts: Default::default() };
        let list: Vec<Puzzle> = tl::moment_puzzle(&rec, &self.game.headers, tl::now_ms()).into_iter().collect();
        let Some(first) = list.first().cloned() else { self.show_toast(&t("The engine’s first choice here was the move played; nothing to retry"), false); return };
        self.add_puzzles(list);
        if let Some(x) = self.puzzles().items.iter_mut().find(|x| x.id == first.id) { x.due = 0.0; }
        self.save_puzzles();
        self.report = None;
        self.start_training(ctx, Some(first.id));
    }

    /// Puzzles from the moves of an analysed game: for the user's side, or for both when no name matches
    pub(super) fn puzzles_from_analysis(&mut self, recs: &[MoveRec]) -> usize {
        let names = self.my_names();
        let sides = tl::sides_for(self.game.header("White").unwrap_or(""), self.game.header("Black").unwrap_or(""), &names, true);
        let list = tl::extract_puzzles(recs, &self.game.headers, &sides, tl::now_ms());
        self.add_puzzles(list)
    }

    // ------------------------------------------------------------------ Find mistakes / Error report (Database → Tools)

    pub(super) fn open_mistakes_ask(&mut self, report: bool) {
        if self.db.view == 0 { self.show_toast(&t("Open a database first (for example your own games from Lichess or Chess.com)"), false); self.view = View::Database; return; }
        if self.long_job() { self.show_toast(&t("An analysis is already running"), false); return; }
        self.md.tr.ask = Some(MistakesAsk { report, mine: false, names: self.s.my_names.clone(), count: 25, ms: 150, puzzles: true, open: None, focus: true, leave: None });
    }

    /// "Find puzzles in these games…": positions with one winning move, whoever played them (pzmine)
    pub(super) fn open_mine_ask(&mut self) {
        self.open_mistakes_ask(false);
        if let Some(a) = self.md.tr.ask.as_mut() { a.mine = true; }
    }

    fn start_mine(&mut self, count: usize, nodes: u64) {
        if self.md.tr.mine.is_some() || !self.ensure_core() { self.show_toast(&t("The search needs rsengine (the engine that ships with rsBase)"), true); return; }
        let file = crate::settings::data_dir().join("find-puzzles.tmp.pgn");
        if !self.db_export_for_mine(&file.to_string_lossy(), count) { self.show_toast(&t("The database core closed; reopen the database"), true); return; }
        self.md.tr.mine = Some(MineRun { file, nodes, count, done: 0, sent: false, written: false });
    }

    /// The database core has written the games, or could not.
    pub(super) fn mine_games_ready(&mut self, rep: Result<(), String>) {
        match rep {
            Ok(()) => { if let Some(m) = self.md.tr.mine.as_mut() { m.written = true; } }
            Err(e) => { self.drop_mine(); self.show_toast(&crate::i18n::t_err(&e), true); }
        }
    }

    /// Ends the search and removes its file. Returns true when one was running.
    fn drop_mine(&mut self) -> bool {
        let Some(m) = self.md.tr.mine.take() else { return false };
        let _ = std::fs::remove_file(&m.file);
        true
    }

    /// The dialog with the progress of the search, and Stop
    pub(super) fn mine_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        if let Some(m) = &self.md.tr.mine {
            if m.written && !m.sent {
                if self.md.tr.core.ready() {
                    let (file, nodes, count) = (m.file.to_string_lossy().to_string(), m.nodes.to_string(), m.count.to_string());
                    match self.md.tr.core.request("pzmine", &[&file, &nodes, &count]) {
                        Some(id) => { self.md.tr.reqs.insert(id, CoreReq::Mine); if let Some(m) = self.md.tr.mine.as_mut() { m.sent = true; } }
                        None => { self.drop_mine(); self.show_toast(&t("The search for puzzles failed"), true); }
                    }
                } else if self.md.tr.core.state == State::Failed { self.drop_mine(); self.show_toast(&t("The search needs rsengine (the engine that ships with rsBase)"), true); }
            }
        }
        let Some(m) = &self.md.tr.mine else { return };
        let pal = self.pal;
        let frac = if m.count > 0 { (m.done as f32 / m.count as f32).min(1.0) } else { 0.0 };
        let status = tv("Game {n} of {total}", &[("n", &(m.done + 1).min(m.count).to_string()), ("total", &m.count.to_string())]);
        let note = t("rsengine looks for positions where one move wins and no other does, and checks each one again.");
        let body_h = form::LH + 10.0 + 4.0 + 10.0 + form::small_para_height(&ui.painter().clone(), &pal, 418.0, &note);
        let (body, layer, clicked, _) = self.modal_frame(ui, full, "pz-mine", &t("Find puzzles"), 460.0, body_h, &[t("Stop")]);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::text_in_line(&p, body.left(), body.top(), form::LH, &status, gfx::font(13.5, 400), pal.muted);
        form::progress(&p, &pal, body.left(), body.top() + form::LH + 10.0, body.width(), frac);
        form::small_para(&p, &pal, body.left(), body.top() + form::LH + 24.0, body.width(), &note, None);
        if clicked == Some(0) { self.drop_mine(); self.md.tr.core.stop(); self.core_gone(); }
        ui.ctx().request_repaint_after(Duration::from_millis(150));
    }

    pub(super) fn mistakes_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.md.tr.ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 460.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let col = ((iw - 16.0) / 2.0).floor();
        let n = self.db.view;
        let counts: Vec<(String, String)> = [10usize, 25, 50, 100, 200].iter().map(|c| (c.to_string(), if a.report { tv("First {k} games of the list", &[("k", &c.to_string())]) } else { tv("First {n} games of the list", &[("n", &c.to_string())]) })).collect();
        let speeds = if a.mine { vec![("150".to_string(), t("Quick")), ("400".to_string(), t("Thorough"))] } else { vec![("150".to_string(), t("Quick (0.15 s per move)")), ("400".to_string(), t("Thorough (0.4 s per move)"))] };
        let note = if a.report { tv("Uses the current filter ({count}). Finds where the player loses points: by phase, by opening, when winning or losing and in time trouble.", &[("count", &tn("{n} game", "{n} games", n as i64, &[]))]) + " " + &tv("With {n} or more dated games it also compares the newer half with the older half. To include the latest games, sort the list by date, newest first.", &[("n", &(2 * progress::MIN_GAMES).to_string())]) }
            else if a.mine { tv("Uses the current filter ({count}). Looks for positions where one move wins and no other does, whoever played them, and adds them to your puzzles.", &[("count", &tn("{n} game", "{n} games", n as i64, &[]))]) + " " + &t("The first 6 moves are skipped.") }
            else { tv("Uses the current filter ({count}). Only your moves become puzzles; if no name matches, both sides are used. The first 5 moves are skipped.", &[("count", &tn("{n} game", "{n} games", n as i64, &[]))]) };
        let ck = t("Also add the mistakes to training");
        let h = if a.mine { 0.0 } else { form::FIELD_H + 14.0 } + form::FIELD_H + 14.0 + if a.report { form::check_height(&p0, &pal, &ck, iw) + 12.0 } else { 0.0 } + form::small_para_height(&p0, &pal, iw, &note);
        let title = if a.report { t("Error report") } else if a.mine { t("Find puzzles") } else { t("Find mistakes for training") };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "mistakes-ask", &title, w, h, &[t("Cancel"), t("Start")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        let (r1, r2);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            if a.open.is_some() { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            if !a.mine {
                let top = form::label(&p, &pal, x, y, &if a.report { t("Player names (comma-separated)") } else { t("Your player names (comma-separated)") });
                form::text_field(&mut kit, &p, Rect::from_min_size(Pos2::new(x, top), Vec2::new(iw, 32.0)), "mk-names", &mut a.names, &t("e.g. DrNykterstein, Magnus Carlsen"), 200, std::mem::take(&mut a.focus));
                y += form::FIELD_H + 14.0;
            }
            let cl = counts.iter().find(|c| c.0 == a.count.to_string()).map(|c| c.1.clone()).unwrap_or_default();
            let sl = speeds.iter().find(|c| c.0 == a.ms.to_string()).map(|c| c.1.clone()).unwrap_or_default();
            let (c1, rr1) = form::select_field(&mut kit, &p, x, y, col, "mk-count", &t("Games"), &cl, a.open == Some("count"));
            let (c2, rr2) = form::select_field(&mut kit, &p, x + col + 16.0, y, col, "mk-speed", &t("Analysis"), &sl, a.open == Some("speed"));
            if c1 { a.open = Some("count"); }
            if c2 { a.open = Some("speed"); }
            (r1, r2) = (rr1, rr2);
            y += form::FIELD_H + 14.0;
            if a.report { let (tg, hh) = form::check(&mut kit, &p, x, y, iw, "mk-puz", &ck, a.puzzles); if tg { a.puzzles = !a.puzzles; } y += hh + 12.0; }
            form::small_para(&p, &pal, x, y, iw, &note, None);
        }
        self.svg = svg;
        if let Some(which) = a.open {
            let (anchor, opts, cur) = if which == "count" { (r1, counts.clone(), a.count.to_string()) } else { (r2, speeds.clone(), a.ms.to_string()) };
            let mut shut = false;
            if let Some(v) = form::select_popup(ui, full, &pal, anchor, &opts, &cur, "mk-pop", &mut shut) { if which == "count" { a.count = v.parse().unwrap_or(25); } else { a.ms = v.parse().unwrap_or(150); } }
            if shut { a.open = None; }
            self.md.tr.ask = Some(a);
            return;
        }
        let mut asked = a.leave.as_ref() == Some(&a.names);
        let changed = !a.mine && a.names.trim() != self.s.my_names.trim();
        let close = self.close_with_text(egui::Id::new(("form-in", "mk-names".to_string())), &mut asked, changed, close);
        a.leave = asked.then(|| a.names.clone());
        if close || clicked == Some(0) { self.md.tr.ask = None; return; }
        if clicked == Some(1) {
            self.md.tr.ask = None;
            if a.mine { self.start_mine(a.count.min(n), if a.ms > 150 { 200_000 } else { 60_000 }); return; }
            self.s.my_names = a.names.trim().to_string();
            self.s.save();
            let ctx = ui.ctx().clone();
            self.start_mistakes(&ctx, a.report, a.count.min(n), a.ms, !a.report || a.puzzles);
            return;
        }
        self.md.tr.ask = Some(a);
    }

    /// The error report: the main figures, the findings, the tables, the weakest openings and the worst moves
    pub(super) fn er_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.md.tr.er.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 760.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let rep = &d.rep;
        let fmt_rate = |c: &tl::Counts| if c.moves > 0 { crate::i18n::num(c.rate(), 1) } else { "–".into() };
        let acc = rep.avg_accuracy();
        let head: Vec<(String, String)> = vec![(rep.games.to_string(), t("games")), (rep.moves.to_string(), t("moves")), (acc.map(crate::i18n::pct1).unwrap_or_else(|| "–".into()), t("accuracy")), (fmt_rate(&rep.total), t("errors / 100 moves"))];
        let thead = |title: &str| vec![lcell(title), cell(t("Moves")), cell("?!"), cell("?"), cell("??"), cell(t("per 100"))];
        let trow = |label: String, c: tl::Counts| vec![lcell(label), cell(if c.moves > 0 { c.moves.to_string() } else { "–".into() }), cell(if c.inaccuracy > 0 { c.inaccuracy.to_string() } else { String::new() }), cell(if c.mistake > 0 { c.mistake.to_string() } else { String::new() }), cell(if c.blunder > 0 { c.blunder.to_string() } else { String::new() }), Cell { text: fmt_rate(&c), left: false, bold: c.moves >= 10 }];
        let phase_rows: Vec<Vec<Cell>> = [("opening", t("Opening")), ("middlegame", t("Middlegame")), ("endgame", t("Endgame"))].into_iter().filter(|(k, _)| rep.get("phase", k).moves > 0).map(|(k, l)| trow(l, rep.get("phase", k))).collect();
        let mut sit_rows: Vec<Vec<Cell>> = [("winning", t("Winning")), ("balanced", t("Balanced")), ("losing", t("Losing"))].into_iter().filter(|(k, _)| rep.get("situation", k).moves > 0).map(|(k, l)| trow(l, rep.get("situation", k))).collect();
        if rep.get("time", "short").moves > 0 { sit_rows.push(trow(t("Under 1 minute"), rep.get("time", "short"))); }
        let weak = rep.weak_openings(6);
        let weak_rows: Vec<Vec<Cell>> = weak.iter().map(|(o, per)| vec![lcell(&o.eco), lcell(&o.name), cell(tn("{n} game", "{n} games", o.games as i64, &[])), Cell { text: tv("{n} per game", &[("n", &crate::i18n::num(*per, 1))]), left: false, bold: true }]).collect();
        let worst_rows: Vec<Vec<Cell>> = rep.worst().iter().map(err_row).collect();
        let lh = 13.5 * 1.45;
        // the recurring mistakes, each with its games
        const PAT_H: f32 = 46.0;
        let n_pats = d.pats.len().min(8);
        let ex_rows: Vec<Vec<Cell>> = d.open.and_then(|i| d.pats.get(i)).map(|x| x.examples.iter().take(10).map(err_row).collect()).unwrap_or_default();
        let none = if rep.total.mistake + rep.total.blunder == 0 { t("No mistakes or blunders found in these games.") } else { tv("Nothing recurs yet. A mistake counts as recurring when it comes from at least {n} different games.", &[("n", &patterns::MIN_GAMES.to_string())]) };
        let none_g = gfx::galley_lines(&p0, &none, gfx::font(13.5, 400), pal.text, iw - 4.0, lh);
        let f_h = 18.0 + 8.0 + if n_pats == 0 { none_g.rows.len() as f32 * lh } else { n_pats as f32 * PAT_H + if ex_rows.is_empty() { 0.0 } else { ex_rows.len() as f32 * form::XT_ROW_H + 10.0 } };
        let eco_name = |key: &str| -> String { key.strip_prefix("eco:").and_then(|x| x.get(..3)).and_then(|e| rep.openings.iter().find(|o| o.eco == e)).map(|o| o.name.clone()).unwrap_or_default() };
        let tbl = |rows: usize| form::XT_HEAD_H + rows as f32 * form::XT_ROW_H;
        let sec_head = 18.0 + 8.0;
        let pg = periods_text(&d.periods, &eco_name);
        let pg_open = d.row_open.and_then(|i| pg.rows.get(i).and(pg.behind.get(i)?.as_ref())).map(|b| [behind_rows(&b[1]), behind_rows(&b[0])]);
        const CAP_H: f32 = 24.0;
        let pg_open_h = |v: &[(Vec<Vec<Cell>>, Vec<(u32, i64)>); 2]| v.iter().map(|x| CAP_H + x.0.len() as f32 * form::XT_ROW_H).sum::<f32>() + 14.0;
        let say_g = gfx::galley_lines(&p0, &pg.say, gfx::font(13.5, 400), pal.text, iw - 4.0, lh);
        let say_h = say_g.rows.len() as f32 * lh;
        let mut pg_h = sec_head + say_h;
        if !pg.rows.is_empty() { pg_h += 8.0 + tbl(pg.rows.len()) + 8.0 + form::small_para_height(&p0, &pal, iw - 4.0, &pg.note) + pg_open.as_ref().map(pg_open_h).unwrap_or(0.0); }
        let mut body_h = 52.0 + 14.0 + pg_h + 14.0 + f_h + 14.0 + sec_head + tbl(phase_rows.len()) + 14.0 + sec_head + tbl(sit_rows.len());
        if !weak_rows.is_empty() { body_h += 14.0 + sec_head + weak_rows.len() as f32 * form::XT_ROW_H; }
        if !worst_rows.is_empty() { body_h += 14.0 + sec_head + worst_rows.len() as f32 * form::XT_ROW_H; }
        let added_note = if d.added > 0 { tv("{count} added to training.", &[("count", &tn("{n} new puzzle", "{n} new puzzles", d.added as i64, &[]))]) } else { String::new() };
        if !added_note.is_empty() { body_h += 12.0 + 18.0; }
        let mut buttons = vec![];
        if d.added > 0 { buttons.push(t("Start training")); }
        buttons.push(t("Close"));
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "er-report", &t("Error report"), w, body_h.min(full.height() - 200.0), &buttons);
        let over = (body_h - body.height()).max(0.0);
        if ui.rect_contains_pointer(body) && over > 0.0 { let dy = ui.ctx().input(|i| i.smooth_scroll_delta.y); d.scroll = (d.scroll - dy).clamp(0.0, over); }
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(body);
        let mut y = body.top() - d.scroll;
        let x = body.left();
        // the four main figures
        let sw = iw / 4.0;
        for (i, (v, l)) in head.iter().enumerate() {
            let cx = x + i as f32 * sw;
            gfx::text_in_line(&p, cx, y, 28.0, v, gfx::font(22.0, 600), pal.text);
            gfx::text_in_line(&p, cx, y + 30.0, 18.0, l, gfx::font(12.0, 400), pal.muted);
        }
        y += 52.0 + 14.0;
        let mut open_game = None;
        let section = |y: &mut f32, title: &str| { gfx::text_in_line(&p, x, *y, 18.0, title, gfx::font(13.0, 600), pal.text); *y += sec_head; };
        section(&mut y, &t("Am I getting better?"));
        gfx::paint_lines(&p, x, y, lh, 13.5, say_g, pal.text);
        y += say_h;
        if !pg.rows.is_empty() {
            y += 8.0;
            let mut ww = form::xt_widths(&p, &pg.head, &pg.rows);
            // the names take what the figures leave
            let names = iw - 4.0 - ww[1..].iter().sum::<f32>();
            ww[0] = ww[0].min(names);
            let rows: Vec<Vec<Cell>> = pg.rows.iter().zip(&pg.names).map(|(r, name)| { let mut r = r.clone(); r[0].text = gfx::ellipsize_name(&p, &r[0].text, name, &gfx::font(13.0, if r[0].bold { 700 } else { 400 }), ww[0] - 16.0); r }).collect();
            // the table is cut below the line that is open
            let cut = d.row_open.filter(|_| pg_open.is_some()).map_or(rows.len(), |i| i + 1);
            let mut row_y = vec![];
            let h1 = form::paint_xt(&p, &pal, x, y, &ww, &pg.head, &rows[..cut]);
            row_y.extend((0..cut).map(|i| y + form::XT_HEAD_H + i as f32 * form::XT_ROW_H));
            y += h1;
            if let Some(v) = &pg_open {
                for (k, (cells, at)) in v.iter().enumerate() {
                    let cap = if k == 0 { t("Newer games") } else { t("Older games") };
                    let cap = if cells.is_empty() { format!("{cap}: {}", t("none")) } else { cap };
                    gfx::text_in_line(&p, x + 20.0, y + 4.0, 18.0, &cap, gfx::font(12.0, 600), pal.muted);
                    y += CAP_H;
                    if !cells.is_empty() { y += err_table(ui, &p, &pal, x + 20.0, y, body, if k == 0 { "er-newer" } else { "er-older" }, cells, at, &mut open_game); }
                }
                y += 14.0;
                if cut < rows.len() {
                    row_y.extend((0..rows.len() - cut).map(|i| y + i as f32 * form::XT_ROW_H));
                    y += form::paint_xt(&p, &pal, x, y - form::XT_HEAD_H, &ww, &vec![cell(""); ww.len()], &rows[cut..]) - form::XT_HEAD_H;
                }
            }
            for (i, ry) in row_y.into_iter().enumerate() {
                let rr = Rect::from_min_size(Pos2::new(x, ry), Vec2::new(ww.iter().sum(), form::XT_ROW_H));
                if pg.behind[i].is_none() || !body.intersects(rr) { continue; }
                let resp = ui.interact(rr.intersect(body), egui::Id::new(("er-period", i)), egui::Sense::click()).on_hover_text(t("Show the games behind it"));
                crate::a11y::named(&resp);
                if resp.hovered() { ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
                if resp.clicked() { d.row_open = if d.row_open == Some(i) { None } else { Some(i) }; }
            }
            y += 8.0;
            y += form::small_para(&p, &pal, x, y, iw - 4.0, &pg.note, None);
        }
        y += 14.0;
        section(&mut y, &t("Recurring mistakes"));
        if n_pats == 0 { let h = none_g.rows.len() as f32 * lh; gfx::paint_lines(&p, x, y, lh, 13.5, none_g, pal.text); y += h; }
        let on_list: Vec<String> = self.study_list().into_iter().map(|s| s.key).collect();
        let (mut toggle, mut add) = (None, None);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            cui.set_clip_rect(body);
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            for (i, pt) in d.pats.iter().take(n_pats).enumerate() {
                let listed = on_list.contains(&pt.key);
                let (ex, st) = (t("Examples"), if listed { t("On the study list") } else { t("Add to the study list") });
                let (we, ws) = (form::btn_width(&p, &ex, BtnKind::Ghost, None), form::btn_width(&p, &st, BtnKind::Normal, None));
                let bx = x + iw - 10.0 - ws;
                if form::btn(&mut kit, &p, Pos2::new(bx, y + 3.0), 32.0, &format!("er-study-{i}"), &st, BtnKind::Normal, !listed, None).0.clicked() { add = Some(i); }
                if form::btn(&mut kit, &p, Pos2::new(bx - 6.0 - we, y + 3.0), 32.0, &format!("er-ex-{i}"), &ex, BtnKind::Ghost, true, None).0.clicked() { toggle = Some(i); }
                let tw = bx - 6.0 - we - 12.0 - x;
                gfx::text_in_line(&p, x, y, 20.0, &gfx::ellipsize_name(&p, &patterns::title(&pt.key, &eco_name(&pt.key)), &eco_name(&pt.key), &gfx::font(13.5, 600), tw), gfx::font(13.5, 600), pal.text);
                gfx::text_in_line(&p, x, y + 20.0, 18.0, &gfx::ellipsize(&p, &pt.detail(), &gfx::font(12.0, 400), tw), gfx::font(12.0, 400), pal.muted);
                y += PAT_H;
                if d.open == Some(i) && !ex_rows.is_empty() {
                    y += err_table(kit.ui, &p, &pal, x, y, body, "er-ex", &ex_rows, &places(&pt.examples), &mut open_game) + 10.0;
                }
            }
        }
        self.svg = svg;
        if let Some(i) = toggle { d.open = if d.open == Some(i) { None } else { Some(i) }; }
        if let Some(i) = add { let name = eco_name(&d.pats[i].key); let pt = d.pats[i].clone(); self.study_add(&pt, &name); self.show_toast(&t("Added. The study list is at the top of Training."), false); }
        y += 14.0;
        section(&mut y, &t("By phase"));
        let hd = thead("");
        let wds = form::xt_widths(&p, &hd, &phase_rows.iter().chain(sit_rows.iter()).cloned().collect::<Vec<_>>());
        y += form::paint_xt(&p, &pal, x, y, &wds, &hd, &phase_rows) + 14.0;
        section(&mut y, &t("By situation"));
        y += form::paint_xt(&p, &pal, x, y, &wds, &hd, &sit_rows);
        if !weak_rows.is_empty() {
            y += 14.0;
            section(&mut y, &t("Openings with the most errors"));
            let ww = form::xt_widths(&p, &[cell(""), cell(""), cell(""), cell("")], &weak_rows);
            y += form::paint_xt(&p, &pal, x, y - form::XT_HEAD_H, &ww, &[cell(""), cell(""), cell(""), cell("")], &weak_rows) - form::XT_HEAD_H;
        }
        if !worst_rows.is_empty() {
            y += 14.0;
            section(&mut y, &t("Biggest errors"));
            y += err_table(ui, &p, &pal, x, y, body, "er-row", &worst_rows, &places(d.rep.worst()), &mut open_game);
        }
        if !added_note.is_empty() { y += 12.0; gfx::text_in_line(&p, x, y, 18.0, &added_note, gfx::font(12.0, 400), pal.muted); }
        if let Some((gid, ply)) = open_game { self.md.tr.er = None; self.db_open_gid(gid, ply); self.view = View::Analysis; return; }
        let nb = buttons.len();
        if close || clicked == Some(nb - 1) { self.md.tr.er = None; return; }
        if d.added > 0 && clicked == Some(0) { self.md.tr.er = None; let c = ui.ctx().clone(); self.start_training(&c, None); return; }
        self.md.tr.er = Some(d);
    }

    // ------------------------------------------------------------------ puzzle history

    fn missed_set_puzzles(&mut self) -> Vec<Puzzle> {
        let mut v: Vec<Puzzle> = self.puzzles().items.iter().filter(|p| p.kind == "set-missed").cloned().collect();
        v.sort_by(|a, b| b.added.total_cmp(&a.added));
        v.truncate(20);
        v
    }

    fn open_dash(&mut self) {
        let sum = tl::summarize(&Self::read_history());
        let retry = self.missed_set_puzzles().len();
        self.md.tr.dash = Some(Dash { sum, retry, scroll: 0.0 });
    }

    /// Shows the most recently missed puzzles of the set again, one after another. The rating does not change.
    fn retry_missed(&mut self) {
        let queue = self.missed_set_puzzles();
        if queue.is_empty() { return; }
        let total = queue.len();
        self.md.tr.puzset = None;
        self.md.tr.drill = Some(Drill { queue, total, solved: 0, retry: true, study: String::new() });
        self.next_puzzle(None, None);
    }

    fn work_on_theme(&mut self, key: &str) {
        let st = self.set_state();
        st.theme = key.to_string();
        st.theme2.clear();
        self.save_set_state();
        self.start_puzzle_set();
    }

    /// The puzzle history, with the same layout as the game report: four figures, the curve of the rating, the
    /// weakest themes, and a table of all themes
    pub(super) fn dash_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.md.tr.dash.take() else { return };
        let pal = self.pal;
        let w = 640.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let s = &d.sum;
        let rating = self.set_state().clone();
        let head: Vec<(String, String)> = vec![
            (tl_rating(&rating), t("rating")),
            (format_int(s.n as i64), t("rated puzzles")),
            (if s.n > 0 { crate::i18n::pct((s.wins as f64 * 100.0 / s.n as f64).round() as i64) } else { "–".into() }, t("solved")),
            (s.median_secs.map(|x| format!("{} s", x.round())).unwrap_or_else(|| "–".into()), t("typical time")),
        ];
        let rows: Vec<Vec<Cell>> = s.themes.iter().take(15).map(|x| vec![lcell(tl::theme_label(&x.key)), cell(format_int(x.n as i64)), cell(crate::i18n::pct(x.pct().round() as i64)), Cell { text: x.perf.to_string(), left: false, bold: x.n >= tl::WEAK_MIN }]).collect();
        let thead = vec![lcell(t("Theme")), cell(t("Tries")), cell(t("Solved")), cell(t("Performance"))];
        let weak_lines: Vec<String> = s.weakest.iter().map(|x| tn("{theme}: performance {perf}, {pct}% solved over {n} try", "{theme}: performance {perf}, {pct}% solved over {n} tries", x.n as i64, &[("theme", &tl::theme_label(&x.key)), ("perf", &x.perf.to_string()), ("pct", &format!("{}", x.pct().round()))])).collect();
        let empty = s.n == 0;
        let p0 = ui.painter().clone();
        let weak_h: Vec<f32> = weak_lines.iter().map(|l| gfx::galley_lines(&p0, l, gfx::font(13.5, 400), pal.text, iw, 13.5 * 1.45).rows.len() as f32 * 13.5 * 1.45).collect();
        // the sizes of the game report: titles of 14px with 10 below, 24 between the blocks, 152px for the curve
        let title_h = 14.0 * 1.3 + 10.0;
        let gap = 24.0;
        let well_h = 152.0;
        let line_h = 13.5 * 1.45;
        let head_h = 26.0 * 1.3 + 4.0 + 19.0;
        let mut body_h = head_h + gap;
        if empty { body_h += line_h * 2.0; } else {
            body_h += title_h + well_h + gap;
            if !weak_lines.is_empty() { body_h += title_h + weak_h.iter().sum::<f32>() + gap; }
            body_h += title_h + form::XT_HEAD_H + rows.len() as f32 * form::XT_ROW_H;
        }
        let mut buttons = vec![];
        let weakest = s.weakest.first().map(|x| x.key.clone());
        if let Some(k) = &weakest { buttons.push(tv("Work on {theme}", &[("theme", &tl::theme_label(k))])); }
        if d.retry > 0 { buttons.push(tv("Retry missed puzzles ({n})", &[("n", &d.retry.to_string())])); }
        buttons.push(t("Close"));
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "pz-history", &t("Puzzle history"), w, body_h.min(full.height() - 200.0), &buttons);
        let over = (body_h - body.height()).max(0.0);
        if ui.rect_contains_pointer(body) && over > 0.0 { let dy = ui.ctx().input(|i| i.smooth_scroll_delta.y); d.scroll = (d.scroll - dy).clamp(0.0, over); }
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(body);
        let x = body.left();
        let mut y = body.top() - d.scroll;
        let sw = iw / 4.0;
        for (i, (v, l)) in head.iter().enumerate() {
            let cx = x + i as f32 * sw;
            gfx::text_in_line(&p, cx, y, 26.0 * 1.3, v, gfx::font(26.0, 500), pal.text);
            gfx::text_in_line(&p, cx, y + 26.0 * 1.3 + 4.0, 19.0, l, gfx::font(13.5, 400), pal.faint);
        }
        y += head_h + gap;
        let section = |y: &mut f32, title: &str| { gfx::text_in_line(&p, x, *y, 14.0 * 1.3, title, gfx::font(14.0, 500), pal.muted); *y += title_h; };
        if empty {
            gfx::text_in_line(&p, x, y, line_h, &t("No rated puzzles yet."), gfx::font(13.5, 400), pal.text);
            gfx::text_in_line(&p, x, y + line_h, line_h, &t("Every puzzle you play in the set is recorded here."), gfx::font(13.5, 400), pal.faint);
        } else {
            section(&mut y, &t("Rating"));
            let gb = Rect::from_min_size(Pos2::new(x, y), Vec2::new(iw, well_h));
            gfx::box_rect(&p, gb, 8.0, pal.well, pal.line_soft);
            Self::paint_curve(&p, &pal, gb.shrink(1.0), &tl::thin_curve(&s.curve, (iw / 3.0) as usize));
            y += well_h + gap;
            if !weak_lines.is_empty() {
                section(&mut y, &t("Weakest themes"));
                for (l, h) in weak_lines.iter().zip(&weak_h) {
                    let g = gfx::galley_lines(&p, l, gfx::font(13.5, 400), pal.text, iw, line_h);
                    gfx::paint_lines(&p, x, y, line_h, 13.5, g, pal.text);
                    y += h;
                }
                y += gap;
            }
            section(&mut y, &t("By theme"));
            let wd = form::xt_widths(&p, &thead, &rows);
            form::paint_xt(&p, &pal, x, y, &wd, &thead, &rows);
        }
        let nb = buttons.len();
        if close || clicked == Some(nb - 1) { return; }
        let mut i = 0;
        if let Some(k) = weakest { if clicked == Some(i) { self.work_on_theme(&k); return; } i += 1; }
        if d.retry > 0 && clicked == Some(i) { self.retry_missed(); return; }
        self.md.tr.dash = Some(d);
    }

    /// The curve of the rating, drawn like the evaluation in the game report: a smooth line with a soft area below
    /// it, faint dashed lines with numbers at the highest and lowest rating, and a dot for the latest one
    fn paint_curve(p: &egui::Painter, pal: &crate::theme::Palette, c: Rect, v: &[i32]) {
        if v.len() < 2 {
            gfx::text_vcenter(p, c.left() + 14.0, c.top(), c.height(), &t("The line appears after two rated puzzles."), gfx::font(13.5, 400), pal.faint);
            return;
        }
        let (fill, line, _) = super::game_analysis::course_colors(pal);
        let (lo, hi) = (*v.iter().min().unwrap(), *v.iter().max().unwrap());
        // the numbers are at the left edge, and the curve starts to the right of the wider one
        let lab = gfx::text_width(p, &hi.to_string(), gfx::font(12.0, 400)).max(gfx::text_width(p, &lo.to_string(), gfx::font(12.0, 400)));
        let (l, r, top, bottom) = (c.left() + 14.0 + lab + 10.0, c.right() - 14.0, c.top() + 16.0, c.bottom() - 16.0);
        // at least 40 points from top to bottom, so that small changes do not look large
        let span = ((hi - lo) as f32).max(40.0);
        let mid = (hi + lo) as f32 / 2.0;
        let (vtop, vbot) = (mid + span / 2.0, mid - span / 2.0);
        let yof = |val: f32| bottom - (val - vbot) / (vtop - vbot) * (bottom - top);
        for val in if hi == lo { vec![hi] } else { vec![hi, lo] } {
            let yy = yof(val as f32).round() + 0.5;
            p.add(egui::Shape::dashed_line(&[Pos2::new(l, yy), Pos2::new(r, yy)], egui::Stroke::new(1.0, crate::theme::with_alpha(pal.faint, 0.6)), 3.0, 3.0));
            let s = val.to_string();
            let tw = gfx::text_width(p, &s, gfx::font(12.0, 400));
            gfx::text_vcenter(p, l - 10.0 - tw, yy - 7.0, 14.0, &s, gfx::font(12.0, 400), pal.faint);
        }
        let n = v.len() as f32 - 1.0;
        let pts: Vec<Pos2> = v.iter().enumerate().map(|(i, &val)| Pos2::new(l + i as f32 / n * (r - l), yof(val as f32))).collect();
        let curve = super::game_analysis::smooth(&pts);
        super::game_analysis::fill_to_base(p, &curve, yof(lo as f32), fill);
        p.add(egui::Shape::line(curve, egui::Stroke::new(1.6, line)));
        if let Some(last) = pts.last() {
            p.circle_filled(*last, 4.5, line);
            p.circle_stroke(*last, 4.5, egui::Stroke::new(2.0, pal.panel2));
        }
    }

    /// Sends the request for the import when the core is running.
    fn send_import(&mut self) {
        let Some((src, dst)) = self.md.tr.pending_import.clone() else { return };
        if self.md.tr.core.state == State::Off { self.ensure_core(); }
        let error = if self.md.tr.core.ready() {
            match self.md.tr.core.request("pzimport", &[&src, &dst, "500000"]) { Some(id) => { self.md.tr.reqs.insert(id, CoreReq::Import); None } None => Some("The import failed") }
        } else if self.md.tr.core.state == State::Failed { Some("The import needs rsengine (the engine that ships with rsBase)") } else { return };
        self.md.tr.pending_import = None;
        if let Some(e) = error { self.md.tr.import = None; self.drop_temp_csv(); self.show_toast(&t(e), true); }
    }

    /// The dialog for the import of the Lichess puzzle file: progress and Stop
    pub(super) fn import_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        // first the download and the unpacking, when the file is not already a .csv
        let mut fetch_status = None;
        if let Some(f) = &self.md.tr.fetch {
            use crate::pzfetch::Stage;
            let pct = |a: u64, b: u64| if b > 0 { (a as f32 / b as f32).min(1.0) } else { 0.0 };
            match f.stage() {
                Stage::Download(got, total) => fetch_status = Some(if total > 0 {
                    (tv("Downloading the puzzle file: {pct}%", &[("pct", &((pct(got, total) * 100.0).round() as i64).to_string())]), pct(got, total))
                } else { (tv("Downloading the puzzle file: {mb} MB", &[("mb", &(got / 1_000_000).to_string())]), 0.0) }),
                Stage::Unpack(read, total) => fetch_status = Some((tv("Unpacking the puzzle file: {pct}%", &[("pct", &((pct(read, total) * 100.0).round() as i64).to_string())]), pct(read, total))),
                Stage::Ready(csv) => {
                    self.md.tr.fetch = None;
                    let dst = crate::settings::data_dir().join(PUZZLE_FILE).to_string_lossy().to_string();
                    self.md.tr.pending_import = Some((csv.to_string_lossy().to_string(), dst));
                    self.md.tr.temp_csv = Some(csv);
                }
                Stage::Failed(e) => { self.md.tr.fetch = None; self.md.tr.import = None; self.md.tr.set = SetStatus::Unknown; self.show_toast(&crate::i18n::t_err(&e), true); return; }
                Stage::Cancelled => { self.md.tr.fetch = None; self.md.tr.import = None; self.md.tr.set = SetStatus::Unknown; return; }
            }
        }
        self.send_import();
        let Some((frac, _)) = self.md.tr.import else { return };
        let pal = self.pal;
        let (status, frac, note) = match fetch_status {
            Some((s, f)) => (s, f, t("The downloaded and unpacked files are deleted after the import. Only the 500,000 puzzles rsBase keeps stay on this computer (about 50 MB).")),
            None => (tv("Checking the puzzles: {pct}%", &[("pct", &((frac * 100.0).round() as i64).to_string())]), frac, t("Every puzzle is checked move by move. This takes a minute or two.")),
        };
        let body_h = form::LH + 10.0 + 4.0 + 10.0 + form::small_para_height(&ui.painter().clone(), &pal, 418.0, &note);
        let (body, layer, clicked, _) = self.modal_frame(ui, full, "pz-import", &t("Importing puzzles"), 460.0, body_h, &[t("Stop")]);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::text_in_line(&p, body.left(), body.top(), form::LH, &status, gfx::font(13.5, 400), pal.muted);
        form::progress(&p, &pal, body.left(), body.top() + form::LH + 10.0, body.width(), frac);
        form::small_para(&p, &pal, body.left(), body.top() + form::LH + 24.0, body.width(), &note, None);
        if clicked == Some(0) && self.md.tr.fetch.is_some() {
            // the worker thread removes its incomplete files and reports Cancelled
            if let Some(f) = &self.md.tr.fetch { f.cancel(); }
            return;
        }
        if clicked == Some(0) { self.md.tr.pending_import = None; self.drop_temp_csv(); if let Some(im) = self.md.tr.import.as_mut() { im.1 = true; } self.md.tr.core.stop(); self.md.tr.import = None; self.core_gone(); }
        ui.ctx().request_repaint_after(Duration::from_millis(150));
    }
}
/// The puzzle rating as it is shown: "1500?" while it is provisional (deviation above 110)
fn tl_rating(ss: &SetState) -> String { format!("{}{}", ss.rating, if ss.provisional() { "?" } else { "" }) }

#[cfg(test)]
mod prompt_tests {
    use super::*;
    /// The tablebases answer after Training was left (a slow disk, many files): the endgame must not take the place of the
    /// game on the board.
    #[test]
    fn an_endgame_that_comes_too_late_leaves_the_board_alone() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        a.set_mode_game(crate::chess::pgn::parse_game("1. d4 d5 2. c4 *").unwrap());
        a.open_training_menu(&ctx);
        a.md.tr.eg_start = Some(("kqk".into(), "Q".into(), "8/8/8/4k3/8/8/8/3QK3 w - - 0 1".into()));
        a.md.tr.reqs.insert(9002, CoreReq::Probe(EgWait::Start));
        a.end_training();
        a.md.tr.tb_max = 5;
        a.md.tr.core.answer(9002, Ok(crate::rsdb::Reply { rows: vec![], info: ["win", "d1d4", "11", "d1d4"].map(String::from).to_vec() }));
        a.train_global_tick(&ctx);
        assert!(matches!(a.md.mode, Mode::Analysis));
        assert_eq!(a.game.mainline().len(), 3);
        drop(a);
    }

    /// Another puzzle set may have too few puzzles of the chosen theme for the menu, but only they are asked for.
    #[test]
    fn the_theme_in_use_is_named() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.md.tr.set = SetStatus::Ready;
        a.md.tr.set_themes = vec![("fork".into(), 5)];
        a.set_state().theme = "fork".into();
        let shown = a.set_section().iter().any(|i| matches!(i, PItem::Selects(v) if v.iter().any(|x| x.0 == "ps-theme" && x.2 == t("Fork"))));
        assert!(shown);
        drop(a);
    }

    /// The core can end while the puzzle file is still coming. The download stays in its dialog and is imported afterwards.
    #[test]
    fn a_puzzle_download_outlives_the_core() {
        let (mut a, dir) = crate::app::tabs::tests::app();
        for fetching in [true, false] {
            a.md.tr.import = Some((0.0, false));
            a.md.tr.fetch = fetching.then(|| crate::pzfetch::PzFetch::unpack_file(dir.join("none.zst"), dir.clone(), || {}));
            a.md.tr.reqs.insert(9300, CoreReq::PzInfo);
            a.md.tr.core.events.push(DbEvent::Exit);
            a.train_global_tick(&Context::default());
            assert_eq!(a.md.tr.import.is_some(), fetching);
        }
        drop(a);
    }

    /// The unpacked puzzle file has about 1 GB. It goes when the core cannot read it.
    #[test]
    fn a_failed_import_leaves_no_file() {
        let (mut a, dir) = crate::app::tabs::tests::app();
        let csv = dir.join("puzzles.csv");
        std::fs::write(&csv, "x").unwrap();
        a.md.tr.import = Some((0.0, false));
        a.md.tr.temp_csv = Some(csv.clone());
        a.md.tr.pending_import = Some((csv.to_string_lossy().to_string(), "x".into()));
        a.md.tr.core.state = State::Failed;
        a.send_import();
        assert!(a.md.tr.import.is_none() && a.md.tr.pending_import.is_none() && !csv.exists());
        drop(a);
    }

    /// The first endgame asks for the tables and for the position at once, and both answers can come in one frame.
    #[test]
    fn answers_are_read_in_the_order_of_the_questions() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        for k in 0..12 {
            a.md.tr.tb_max = 0;
            a.md.tr.eg_start = Some(("kqk".into(), "Q".into(), "8/8/8/4k3/8/8/8/3QK3 w - - 0 1".into()));
            let id = 9100 + 2 * k;
            a.md.tr.reqs = [(id, CoreReq::TbInit), (id + 1, CoreReq::Probe(EgWait::Start))].into_iter().collect();
            a.md.tr.core.answer(id, Ok(crate::rsdb::Reply { rows: vec![], info: ["10", "5"].map(String::from).to_vec() }));
            a.md.tr.core.answer(id + 1, Ok(crate::rsdb::Reply { rows: vec![], info: ["win", "d1d4", "11", "d1d4"].map(String::from).to_vec() }));
            a.train_global_tick(&Context::default());
            assert!(matches!(&a.md.mode, Mode::Train(tr) if tr.eg.is_some()), "round {k}: no tables found");
            a.end_training();
        }
        drop(a);
    }

    /// "Start again" while a move is still being checked: the answer is about the old run and must not count in the new one.
    #[test]
    fn an_answer_about_a_move_of_the_last_run_does_not_count_in_the_next() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        let reply = |r: &str| Ok(crate::rsdb::Reply { rows: vec![], info: [r, "d1d4", "11", "d1d4"].map(String::from).to_vec() });
        a.md.tr.tb_max = 5;
        let start = |a: &mut RsApp, id: u64| {
            a.md.tr.eg_start = Some(("kqk".into(), "Q".into(), "8/8/8/4k3/8/8/8/3QK3 w - - 0 1".into()));
            a.md.tr.reqs.insert(id, CoreReq::Probe(EgWait::Start));
            a.md.tr.core.answer(id, reply("win"));
            a.train_global_tick(&ctx);
        };
        start(&mut a, 9003);
        let root = a.game.root;
        let n = a.game.play_uci("d1d5", root).unwrap();
        a.md.tr.reqs.insert(9004, CoreReq::Probe(EgWait::AfterUser(n, root)));
        start(&mut a, 9005);
        a.md.tr.core.answer(9004, reply("draw"));
        a.train_global_tick(&ctx);
        let Mode::Train(tr) = &a.md.mode else { panic!("no endgame") };
        assert_eq!(tr.eg.as_ref().unwrap().mistakes, 0);
        assert!(tr.timer.is_none());
        drop(a);
    }

    /// "Daily puzzle" is chosen while the set is still loading, then a new cycle: the one puzzle that comes for the first
    /// must not become the set of the second.
    #[test]
    fn an_answer_for_the_run_before_is_dropped() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.md.tr.reqs.insert(9001, CoreReq::PzSpecial(true));
        a.start_cycle(true);
        let row = "item\tXUEDS\tr1b1kb1r/1p1p2pp/p3pqn1/7Q/7P/2NB4/PP3PP1/R1B2RK1 b kq - 0 15\tf6h4 d3g6\t1477\tfork\t82\t";
        a.md.tr.core.answer(9001, Ok(crate::rsdb::Reply { rows: vec![row.split('\t').map(String::from).collect()], info: vec!["1".into()] }));
        a.train_global_tick(&Context::default());
        assert!(a.store.get(CYCLE_KEY).is_none(), "a set of one puzzle was stored");
        assert!(a.md.tr.puzset.as_ref().is_none_or(|p| p.queue.is_empty()));
        drop(a);
    }

    /// The panel calls the running streak the best one, so leaving it must not lose that.
    #[test]
    fn a_streak_that_is_left_counts() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.md.tr.puzset = Some(PuzSet { queue: vec![], fetching: false, empty: false,
            mode: SetMode::Streak { target: STREAK_START, solved: 0, skip_left: true, seed: 1, cursor: 0, over: false } });
        for _ in 0..3 { a.special_finish(true); }
        a.end_training();
        assert_eq!(a.streak_best(), 3);
        drop(a);
    }

    /// The core ends while it is asked: the attempt is still written down, and the wait for the next puzzle ends.
    #[cfg(unix)]
    #[test]
    fn a_core_that_ends_leaves_nobody_waiting() {
        use std::os::unix::fs::PermissionsExt;
        let (mut a, dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        let file = dir.join("core.sh");
        std::fs::write(&file, "#!/bin/sh\nread x\necho rsdb ready 1\nwhile read x; do case \"$x\" in *pzpick*) exit;; esac; done\n").unwrap();
        std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o755)).unwrap();
        a.open_training_menu(&ctx);
        a.md.tr.core = Rsdb::default();
        assert!(a.md.tr.core.start(&file.to_string_lossy(), || {}));
        a.md.tr.set = SetStatus::Ready;
        let wait = |a: &mut RsApp, done: &dyn Fn(&RsApp) -> bool| {
            let since = Instant::now();
            while !done(a) && since.elapsed().as_secs() < 5 { a.train_global_tick(&ctx); std::thread::sleep(Duration::from_millis(5)); }
        };
        wait(&mut a, &|a| a.md.tr.core.ready());
        let before = std::fs::read_to_string(RsApp::history_path()).unwrap_or_default();
        let att = tl::Attempt { id: "abcde".into(), t: 1e12, won: true, secs: 3.0, before: 1500, after: 1500, pr: 1500, ..Default::default() };
        let id = a.md.tr.core.request("pzglicko", &["1"]).unwrap();
        a.md.tr.reqs.insert(id, CoreReq::Glicko("x".into(), 1.0, att));
        a.start_puzzle_set();
        assert!(matches!(&a.md.mode, Mode::Train(tr) if tr.busy), "{:?}", a.toast);
        a.toast = None;
        wait(&mut a, &|a| a.toast.is_some());
        assert!(matches!(&a.md.mode, Mode::Train(tr) if !tr.busy), "still waiting");
        assert!(a.md.tr.puzset.is_none() && a.md.tr.reqs.is_empty());
        assert_eq!(a.toast.as_ref().map(|x| x.0.as_str()), Some("The database core closed"));
        assert!(std::fs::read_to_string(RsApp::history_path()).unwrap_or_default().len() > before.len(), "the attempt is lost");
        // chosen while the core is still starting: the question waits for it
        a.md.tr.core = Rsdb::default();
        assert!(a.md.tr.core.start(&file.to_string_lossy(), || {}));
        a.md.tr.set = SetStatus::Loading;
        a.toast = None;
        a.start_puzzle_set();
        assert!(matches!(&a.md.mode, Mode::Train(tr) if tr.busy) && a.md.tr.reqs.is_empty());
        wait(&mut a, &|a| a.md.tr.core.ready());
        a.md.tr.set = SetStatus::Ready;
        a.train_global_tick(&ctx);
        assert!(a.md.tr.reqs.values().any(|r| matches!(r, CoreReq::PzPick(_))), "never asked");
        drop(a);
    }

    #[test]
    fn a_date_with_other_letters_is_shown() {
        let g = crate::chess::pgn::parse_game("[White \"A\"]\n[Black \"B\"]\n[Date \"22 \u{15e}ubat 2024\"]\n\n1. e4 *").unwrap();
        let rec = MoveRec { fen: crate::chess::position::START_FEN.into(), mover: Side::W, uci: "f2f3".into(), san: "f3".into(), loss: 0.3, best: vec!["e2e4".into()], move_no: 1, ply: 0, win_before: 0.8, phase: "opening", clock: String::new(), facts: Default::default() };
        let p = tl::moment_puzzle(&rec, &g.headers, 0.0).unwrap();
        assert!(!RsApp::train_prompt(&p).0.is_empty());
    }

    /// A puzzle that is left after a wrong move counts as missed; one that is left untouched does not.
    #[test]
    fn a_skip_after_a_wrong_move_counts_as_a_miss() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        let p = |id: &str| Puzzle { id: id.into(), fen: crate::chess::position::START_FEN.into(), line: vec!["e2e4".into()], side: "w".into(), bx: 2, ..Default::default() };
        a.md.tr.puzzles = Some(PuzzleStore { items: vec![p("one"), p("two")] });
        a.start_training(&ctx, Some("one".into()));
        a.train_act(&ctx, "skip");
        assert_eq!(a.puzzles().items.iter().map(|x| x.bx).collect::<Vec<_>>(), [2, 2]);
        let Mode::Train(tr) = &mut a.md.mode else { panic!() };
        tr.failed = true;
        let id = tr.p.id.clone();
        a.train_act(&ctx, "skip");
        assert!(a.puzzles().items.iter().find(|x| x.id == id).unwrap().bx < 2);
        a.end_training();
    }

    #[test]
    fn a_skip_says_when_no_other_puzzle_is_due() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        let p = |id: &str, due: f64| Puzzle { id: id.into(), fen: crate::chess::position::START_FEN.into(), line: vec!["e2e4".into()], side: "w".into(), bx: 2, due, ..Default::default() };
        a.md.tr.puzzles = Some(PuzzleStore { items: vec![p("one", 0.0), p("later", f64::MAX)] });
        a.start_training(&ctx, Some("one".into()));
        a.toast = None;
        a.train_act(&ctx, "skip");
        assert_eq!(a.toast.as_ref().map(|x| x.0.as_str()), Some("No other puzzle is due"));
        assert!(matches!(&a.md.mode, Mode::Train(tr) if tr.p.id == "one" && !tr.done));
        a.puzzles().items[1].due = 0.0;
        a.train_act(&ctx, "skip");
        assert!(matches!(&a.md.mode, Mode::Train(tr) if tr.p.id == "later"));
        a.end_training();
    }

    /// Practising the repertoire while another puzzle is on the board starts the repertoire, and the user's game comes
    /// back at the end.
    #[test]
    fn a_repertoire_practice_replaces_a_puzzle() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        assert!(a.load_pgn_text("[White \"Mine\"]\n\n1. d4 d5 *"));
        a.md.tr.puzzles = Some(PuzzleStore { items: vec![Puzzle { id: "own".into(), fen: crate::chess::position::START_FEN.into(), line: vec!["e2e4".into()], side: "w".into(), ..Default::default() }] });
        a.start_training(&ctx, None);
        assert!(matches!(&a.md.mode, Mode::Train(tr) if tr.p.id == "own"));
        a.rep().add_game(Side::W, &crate::chess::pgn::parse_game("1. c4 e5 2. Nc3 *").unwrap());
        a.rep_save();
        a.start_rep_lines(&ctx, Side::W, None);
        assert!(matches!(&a.md.mode, Mode::Train(tr) if tr.p.id == "repline" && tr.p.line[0] == "c2c4"));
        a.start_repertoire_drill(&ctx, Side::W);
        assert!(matches!(&a.md.mode, Mode::Train(tr) if tr.p.id.starts_with("rep|")));
        a.end_training();
        assert_eq!((a.game.header("White"), a.game.mainline().len()), (Some("Mine"), 2));
    }
}

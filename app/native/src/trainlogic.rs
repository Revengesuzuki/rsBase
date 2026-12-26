// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The logic of the training page, without any drawing: puzzles from the user's own mistakes with spaced repetition,
//! the error report, the Lichess puzzle set (rating, levels, themes) and endgame practice against the tablebases.

use std::collections::BTreeMap;

use serde::{Deserialize, Serialize};
use serde_json::Value;

use crate::chess::game::{Game, NodeId};
use crate::chess::position::{file_of, rank_of, Color as Side, Position};
use crate::i18n::{t, tv};
use crate::review::{LOSS_BLUNDER, LOSS_INACCURACY, LOSS_MISTAKE};

pub const PUZZLES_KEY: &str = "rsbase.puzzles";
pub const MAX_PUZZLES: usize = 2000;
pub const BOX_DAYS: [u64; 7] = [0, 1, 3, 7, 16, 35, 80];
const DAY: f64 = 86_400_000.0;
pub const MIN_LOSS: f64 = 0.2;

/// Today's date in UTC as YYYY-MM-DD. The daily puzzle changes at midnight UTC, the same moment for everyone.
pub fn today_utc() -> String { date_of_days((now_ms() / 86_400_000.0).floor() as i64) }
/// Converts days since 1970-01-01 to a date (Howard Hinnant's algorithm)
pub fn date_of_days(z: i64) -> String {
    let z = z + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + if m <= 2 { 1 } else { 0 };
    format!("{y:04}-{m:02}-{d:02}")
}
/// The seed of the daily puzzle is the date as a number (20261213), so everyone gets the same puzzle all day.
pub fn daily_seed(date: &str) -> u64 { date.bytes().filter(u8::is_ascii_digit).fold(0u64, |a, b| a * 10 + (b - b'0') as u64).max(1) }

pub fn now_ms() -> f64 { std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as f64).unwrap_or(0.0) }

#[derive(Clone, Debug, Default, Serialize, Deserialize, PartialEq)]
pub struct Prompt { pub title: String, pub sub: String }

/// A puzzle: an own mistake, a missed puzzle of the set, a position of the repertoire practice or, with `kind`, a
/// puzzle of the set
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(default, rename_all = "camelCase")]
pub struct Puzzle {
    pub id: String,
    pub fen: String,
    pub line: Vec<String>,
    pub played: String,
    pub loss: f64,
    pub white: String,
    pub black: String,
    pub event: String,
    pub date: String,
    pub move_no: u32,
    pub side: String,
    #[serde(rename = "box")]
    pub bx: usize,
    pub due: f64,
    pub seen: u32,
    pub solved: u32,
    pub added: f64,
    #[serde(skip_serializing_if = "is_zero")]
    pub plies: u32,
    #[serde(skip_serializing_if = "is_false")]
    pub strict: bool,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub kind: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub lc_id: String,
    #[serde(skip_serializing_if = "is_zero")]
    pub rating: u32,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub themes: Vec<String>,
    /// for a puzzle of the set: the opening as Lichess names it ("Sicilian_Defense_Najdorf_Variation") and the id of
    /// the Lichess game it comes from; either may be empty
    #[serde(skip_serializing_if = "String::is_empty")]
    pub opening: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub game: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub prompt: Option<Prompt>,
    /// For an own mistake: the mover's win chance before the move. Puzzles saved by older versions do not have it;
    /// `needs_check` sends them to a short engine search once.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub win: Option<f64>,
    /// for a puzzle of the set: the opponent's first move, which is played on the board before the user answers
    #[serde(skip)]
    pub first: String,
    /// for the repertoire practice: every prepared move is accepted
    #[serde(skip)]
    pub accept: Vec<String>,
    /// for a line of the repertoire from start to end: what belongs to each move of the user
    #[serde(skip)]
    pub steps: Vec<LineStep>,
}
/// A move of the user in a line of the repertoire: its review card, the other moves prepared in the same position, and
/// the note on the position after it
#[derive(Clone, Debug, Default)]
pub struct LineStep { pub card: String, pub others: Vec<String>, pub note: String }
fn is_zero(v: &u32) -> bool { *v == 0 }
fn is_false(v: &bool) -> bool { !*v }

impl Puzzle {
    pub fn side(&self) -> Side { if self.side == "b" { Side::B } else { Side::W } }
    /// How many moves the user has to find
    pub fn user_plies(&self) -> usize { if self.plies > 0 { self.plies as usize } else if self.line.len() >= 3 && self.loss >= 0.3 { 2 } else { 1 } }
}

/// A puzzle's id: FNV-1a over the position (without move counters) and the solution, in base 36
pub fn puzzle_id(fen: &str, uci: &str) -> String {
    let s = format!("{}|{uci}", fen.split(' ').take(4).collect::<Vec<_>>().join(" "));
    let mut h: u32 = 0x811c9dc5;
    for c in s.encode_utf16() { h ^= c as u32; h = h.wrapping_mul(0x01000193); }
    let mut n = h as u64;
    if n == 0 { return "0".into(); }
    let digits = b"0123456789abcdefghijklmnopqrstuvwxyz";
    let mut out = vec![];
    while n > 0 { out.push(digits[(n % 36) as usize]); n /= 36; }
    out.reverse();
    String::from_utf8(out).unwrap()
}

/// Prepares a name for a comparison that ignores case and accents.
pub fn norm_name(s: &str) -> String {
    let mut out = String::new();
    for c in s.chars() {
        let base = fold_accent(c);
        for lc in base.to_lowercase() { if lc.is_alphanumeric() { out.push(lc); } else { out.push(' '); } }
    }
    out.split_whitespace().collect::<Vec<_>>().join(" ")
}
fn fold_accent(c: char) -> char {
    match c {
        'à'..='å' => 'a', 'À'..='Å' => 'A', 'ç' => 'c', 'Ç' => 'C', 'è'..='ë' => 'e', 'È'..='Ë' => 'E', 'ì'..='ï' => 'i', 'Ì'..='Ï' => 'I', 'ı' => 'i', 'İ' => 'I',
        'ñ' => 'n', 'Ñ' => 'N', 'ò'..='ö' | 'ø' => 'o', 'Ò'..='Ö' | 'Ø' => 'O', 'ù'..='ü' => 'u', 'Ù'..='Ü' => 'U', 'ý' | 'ÿ' => 'y', 'Ý' => 'Y',
        'ğ' => 'g', 'Ğ' => 'G', 'ş' => 's', 'Ş' => 'S', 'ć' | 'č' => 'c', 'Ć' | 'Č' => 'C', 'ž' | 'ź' | 'ż' => 'z', 'Ž' | 'Ź' | 'Ż' => 'Z', 'š' | 'ś' => 's', 'Š' | 'Ś' => 'S',
        'ł' => 'l', 'Ł' => 'L', 'ń' => 'n', 'ř' => 'r', 'Ř' => 'R', 'ě' => 'e', 'ę' => 'e', 'ą' => 'a', 'ő' => 'o', 'ű' => 'u',
        _ => c,
    }
}

/// The names in a comma-separated list. PGN files write "Carlsen, Magnus", so two parts that look like a last and a
/// first name are one player. Handles ("DrNykterstein, penguin1") and full names ("Magnus Carlsen, Ali Veli") are not.
pub fn split_names(text: &str) -> Vec<String> {
    let capital = |w: &str| { let mut c = w.chars(); c.next().is_some_and(char::is_uppercase) && c.all(|c| c.is_alphabetic() && !c.is_uppercase() || c == '.' || c == '\'' || c == '’') };
    // "McShane" and "O'Neill" have a second capital after their prefix
    let bare = |w: &str| -> String { ["Mc", "Mac", "O'", "O’", "D'", "D’"].iter().filter_map(|p| w.strip_prefix(p)).find(|r| r.starts_with(char::is_uppercase)).unwrap_or(w).to_string() };
    let word = |w: &str| w.split('-').all(|x| capital(&bare(x)));
    // "Carlsen", "van Foreest", "Öztürk-Güneş"
    let last = |s: &str| { let w: Vec<&str> = s.split_whitespace().collect(); w.split_last().is_some_and(|(l, rest)| word(l) && l.chars().count() > 2 && rest.iter().all(|x| x.chars().all(char::is_lowercase))) };
    let first = |s: &str| !s.is_empty() && s.split_whitespace().all(word);
    let parts: Vec<&str> = text.split(',').map(str::trim).filter(|x| !x.is_empty()).collect();
    let mut out = vec![];
    let mut i = 0;
    while i < parts.len() {
        if i + 1 < parts.len() && last(parts[i]) && first(parts[i + 1]) { out.push(format!("{}, {}", parts[i], parts[i + 1])); i += 2; }
        else { out.push(parts[i].to_string()); i += 1; }
    }
    out
}

/// Is the player in a header one of `names`? "Carlsen, Magnus" also matches "Magnus Carlsen" and "Carlsen, M.", a name
/// without a comma every header that contains it as whole words.
pub fn name_matches(header: &str, names: &[String]) -> bool {
    let h = norm_name(header);
    if h.is_empty() { return false; }
    let words: Vec<&str> = h.split(' ').collect();
    names.iter().any(|n| {
        let m = norm_name(n);
        if m.is_empty() { return false; }
        if h == m { return true; }
        if let Some((l, f)) = n.split_once(',') {
            let (l, f) = (norm_name(l), norm_name(f));
            let (lw, fw): (Vec<&str>, Vec<&str>) = (l.split(' ').collect(), f.split(' ').collect());
            // the last name in front or at the end, and the first name or its initial beside it
            let given = if words.starts_with(&lw) { &words[lw.len()..] } else if words.ends_with(&lw) { &words[..words.len() - lw.len()] } else { return false };
            let short = |a: &str, b: &str| a == b || (a.chars().count() == 1 && b.starts_with(a)) || (b.chars().count() == 1 && a.starts_with(b));
            return given.iter().zip(&fw).all(|(a, b)| short(a, b));
        }
        words.contains(&m.as_str()) || (m.contains(' ') && format!(" {h} ").contains(&format!(" {m} ")))
    })
}

/// The sides whose player is in `names`. If neither is, both sides with `fallback_both`.
pub fn sides_for(white: &str, black: &str, names: &[String], fallback_both: bool) -> Vec<Side> {
    let mut s = vec![];
    if !names.is_empty() && name_matches(white, names) { s.push(Side::W); }
    if !names.is_empty() && name_matches(black, names) { s.push(Side::B); }
    if s.is_empty() && fallback_both { s = vec![Side::W, Side::B]; }
    s
}

/// One move by the user in an analysed game
#[derive(Clone, Debug)]
pub struct MoveRec { pub fen: String, pub mover: Side, pub uci: String, pub san: String, pub loss: f64, pub best: Vec<String>, pub move_no: u32, pub ply: usize, pub win_before: f64, pub phase: &'static str, pub left: Option<f64>, pub facts: crate::patterns::Facts }

/// After the best move the mover keeps at least this win chance (about +2.3), so there is something to win...
pub const PUZZLE_WIN: f64 = 0.7;
/// ...or the played move left at most this much, which is lost, while the best move still held.
pub const PUZZLE_LOST: f64 = 0.2;
pub const PUZZLE_HELD: f64 = 0.4;

/// Is the mistake worth a puzzle? Only when the best move clearly mattered, because it keeps a winning position or
/// saves one that the played move lost. From equal to slightly worse does not count, since many moves are equally
/// good there.
pub fn worth_a_puzzle(m: &MoveRec) -> bool {
    let after_played = m.win_before - m.loss;
    m.win_before >= PUZZLE_WIN || (after_played <= PUZZLE_LOST && m.win_before >= PUZZLE_HELD)
}

/// Puzzles from an analysed main line: moves of `sides` that lost 20% or more and where the best move clearly
/// mattered
pub fn extract_puzzles(recs: &[MoveRec], headers: &[(String, String)], sides: &[Side], now: f64) -> Vec<Puzzle> {
    recs.iter().filter(|m| sides.contains(&m.mover) && m.loss >= MIN_LOSS && worth_a_puzzle(m)).filter_map(|m| moment_puzzle(m, headers, now)).collect()
}

/// Turns one moment into a puzzle whatever the evaluation, for the Retry button of the game report.
pub fn moment_puzzle(m: &MoveRec, headers: &[(String, String)], now: f64) -> Option<Puzzle> {
    let get = |k: &str| headers.iter().find(|(a, _)| a == k).map(|(_, b)| b.clone()).unwrap_or_default();
    if m.best.is_empty() || m.best[0] == m.uci { return None; }
    {
        Some(Puzzle {
            id: puzzle_id(&m.fen, &m.best[0]), fen: m.fen.clone(), line: m.best.iter().take(5).cloned().collect(), played: m.san.clone(), loss: (m.loss * 100.0).round() / 100.0,
            white: get("White"), black: get("Black"), event: get("Event"), date: get("Date"), move_no: m.move_no, side: m.mover.ch().to_string(),
            bx: 0, due: now, seen: 0, solved: 0, added: now, win: Some((m.win_before * 1000.0).round() / 1000.0), ..Default::default()
        })
    }
}

/// Turns a row of the database core's pzmine into a puzzle: "puzzle id fen moves rating themes white black event date
/// moveNo". `moves` starts with the opponent's move that led to `fen`. The user has to find every move of the line.
pub fn parse_mined_row(f: &[String], now: f64) -> Option<Puzzle> {
    if f.first().map(String::as_str) != Some("puzzle") || f.len() < 11 { return None; }
    let line: Vec<String> = f[3].split(' ').skip(1).map(str::to_string).collect();
    if f[2].is_empty() || line.is_empty() { return None; }
    let side = if f[2].split(' ').nth(1) == Some("b") { "b" } else { "w" };
    Some(Puzzle {
        id: puzzle_id(&f[2], &line[0]), fen: f[2].clone(), plies: line.len().div_ceil(2) as u32, line, loss: 0.3,
        white: f[6].clone(), black: f[7].clone(), event: f[8].clone(), date: f[9].clone(), move_no: f[10].parse().unwrap_or(0), side: side.to_string(),
        due: now, added: now, win: Some(0.9), themes: f[5].split(' ').filter(|x| !x.is_empty()).map(str::to_string).collect(), ..Default::default()
    })
}

/// Is this an own mistake that was saved without a win chance?
pub fn needs_check(p: &Puzzle) -> bool { p.kind.is_empty() && p.prompt.is_none() && p.win.is_none() && !p.line.is_empty() }

/// The rule of `worth_a_puzzle`, from the stored loss and the win chance that an engine now gives for the position
pub fn still_worth(win_before: f64, loss: f64) -> bool {
    worth_a_puzzle(&MoveRec { fen: String::new(), mover: Side::W, uci: String::new(), san: String::new(), loss, best: vec![], move_no: 0, ply: 0, win_before, phase: "", left: None, facts: Default::default() })
}

/// The stored puzzles
#[derive(Default, Clone)]
pub struct PuzzleStore { pub items: Vec<Puzzle> }

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Stats { pub total: usize, pub due: usize, pub learned: usize, pub seen: u32, pub solved: u32 }

impl PuzzleStore {
    pub fn from_json(s: Option<&str>) -> PuzzleStore {
        let v: Value = s.and_then(|s| serde_json::from_str(s).ok()).unwrap_or(Value::Null);
        let arr = match v { Value::Array(a) => a, _ => vec![] };
        PuzzleStore { items: arr.into_iter().filter_map(|x| serde_json::from_value::<Puzzle>(x).ok()).filter(|p| !p.fen.is_empty() && !p.line.is_empty()).collect() }
    }
    pub fn to_json(&self) -> String { serde_json::to_string(&self.items).unwrap_or_else(|_| "[]".into()) }

    /// Adds new puzzles and skips duplicates. Returns how many were added.
    pub fn add(&mut self, list: Vec<Puzzle>) -> usize {
        let mut n = 0;
        for p in list {
            if self.items.iter().any(|x| x.id == p.id) { continue; }
            self.items.push(p);
            n += 1;
        }
        if self.items.len() > MAX_PUZZLES {
            self.items.sort_by(|a, b| a.bx.cmp(&b.bx).then(b.added.partial_cmp(&a.added).unwrap_or(std::cmp::Ordering::Equal)));
            self.items.truncate(MAX_PUZZLES);
        }
        n
    }
    /// Applies the result of the check to an old puzzle, which is kept with its win chance or removed. Returns true
    /// when it was removed.
    pub fn checked(&mut self, id: &str, win_before: f64) -> bool {
        let Some(i) = self.items.iter().position(|x| x.id == id) else { return false };
        if still_worth(win_before, self.items[i].loss) { self.items[i].win = Some((win_before * 1000.0).round() / 1000.0); false } else { self.items.remove(i); true }
    }
    pub fn remove(&mut self, id: &str) -> bool { let n = self.items.len(); self.items.retain(|p| p.id != id); n != self.items.len() }
    pub fn due(&self, now: f64) -> Vec<&Puzzle> {
        let mut d: Vec<&Puzzle> = self.items.iter().filter(|p| p.due <= now).collect();
        d.sort_by(|a, b| a.bx.cmp(&b.bx).then(b.loss.partial_cmp(&a.loss).unwrap_or(std::cmp::Ordering::Equal)).then(a.due.partial_cmp(&b.due).unwrap_or(std::cmp::Ordering::Equal)));
        d
    }
    pub fn next(&self, now: f64, skip: Option<&str>) -> Option<Puzzle> {
        let d = self.due(now);
        d.iter().find(|p| Some(p.id.as_str()) != skip).or(d.first()).map(|p| (*p).clone())
    }
    pub fn grade(&mut self, id: &str, ok: bool, now: f64) {
        let Some(p) = self.items.iter_mut().find(|x| x.id == id) else { return };
        p.seen += 1;
        if ok { p.solved += 1; p.bx = (p.bx + 1).min(BOX_DAYS.len() - 1); } else { p.bx = 0; }
        p.due = now + BOX_DAYS[p.bx] as f64 * DAY + if ok { 0.0 } else { 60000.0 };
    }
    pub fn stats(&self, now: f64) -> Stats {
        let mut s = Stats { total: self.items.len(), ..Default::default() };
        for p in &self.items { if p.due <= now { s.due += 1; } if p.bx >= 3 { s.learned += 1; } s.seen += p.seen; s.solved += p.solved; }
        s
    }
}

// ====================================================================== repertoire review

/// A position of the repertoire as a review card: the box (0..6, see BOX_DAYS), when it is due, how often it was
/// asked and how often the first answer was wrong
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
pub struct RepCard { pub bx: usize, pub due: f64, pub seen: u32, pub wrong: u32 }

pub const REP_REVIEW_KEY: &str = "rs.repreview.v1";
/// How many new positions a session takes, so that a large repertoire is learnt a few at a time
pub const REP_NEW_PER_SESSION: usize = 10;
pub const REP_SESSION: usize = 30;
/// With this many wrong first answers a position is on the "hard" list.
pub const REP_HARD: u32 = 2;

#[derive(Clone, Debug, Default)]
pub struct RepReview { pub cards: BTreeMap<String, RepCard> }

impl RepReview {
    pub fn load(s: Option<&str>) -> RepReview { RepReview { cards: s.and_then(|x| serde_json::from_str(x).ok()).unwrap_or_default() } }
    pub fn to_json(&self) -> String { serde_json::to_string(&self.cards).unwrap_or_else(|_| "{}".into()) }
    /// The key of a card: the side and the position (pieces, side to move, castling, en passant)
    pub fn key(side: Side, fen: &str) -> String { format!("{}|{}", side.ch(), fen.split(' ').take(4).collect::<Vec<_>>().join(" ")) }
    pub fn grade(&mut self, key: &str, ok: bool, now: f64) {
        let c = self.cards.entry(key.to_string()).or_default();
        c.seen += 1;
        if ok { c.bx = (c.bx + 1).min(BOX_DAYS.len() - 1); } else { c.bx = 0; c.wrong += 1; }
        // after a wrong answer it returns in ten minutes, in the same session if that is still running
        c.due = now + if ok { BOX_DAYS[c.bx] as f64 * DAY } else { 600_000.0 };
    }
    /// The cards of a session, from the keys of one side's positions: first the due ones (lowest box, then oldest),
    /// then up to REP_NEW_PER_SESSION that were never asked, and at most REP_SESSION in all
    pub fn session(&self, keys: &[String], now: f64) -> Vec<String> {
        let mut due: Vec<(&String, &RepCard)> = keys.iter().filter_map(|k| self.cards.get(k).map(|c| (k, c))).filter(|(_, c)| c.due <= now).collect();
        due.sort_by(|a, b| a.1.bx.cmp(&b.1.bx).then(a.1.due.partial_cmp(&b.1.due).unwrap_or(std::cmp::Ordering::Equal)));
        let mut out: Vec<String> = due.into_iter().map(|(k, _)| k.clone()).take(REP_SESSION).collect();
        let room = REP_SESSION.saturating_sub(out.len()).min(REP_NEW_PER_SESSION);
        out.extend(keys.iter().filter(|k| !self.cards.contains_key(*k)).take(room).cloned());
        out
    }
    /// The positions most often answered wrong, worst first
    pub fn hard(&self, keys: &[String]) -> Vec<String> {
        let mut v: Vec<(&String, &RepCard)> = keys.iter().filter_map(|k| self.cards.get(k).map(|c| (k, c))).filter(|(_, c)| c.wrong >= REP_HARD).collect();
        v.sort_by(|a, b| b.1.wrong.cmp(&a.1.wrong).then(a.1.bx.cmp(&b.1.bx)));
        v.into_iter().map(|(k, _)| k.clone()).take(REP_SESSION).collect()
    }
    /// When the next of these cards is due. None when none has been asked yet.
    pub fn next_due(&self, keys: &[String]) -> Option<f64> { keys.iter().filter_map(|k| self.cards.get(k)).map(|c| c.due).reduce(f64::min) }
}

// ====================================================================== error report

pub fn material(pos: &Position) -> u32 {
    pos.board.iter().map(|&p| match p.to_ascii_lowercase() { b'n' | b'b' => 3, b'r' => 5, b'q' => 9, _ => 0 }).sum()
}
pub fn phase_of(pos: &Position) -> &'static str { if material(pos) <= 26 { "endgame" } else if pos.fullmove <= 12 { "opening" } else { "middlegame" } }
pub fn clock_seconds(s: &str) -> Option<f64> {
    if s.trim().is_empty() { return None; }
    let mut total = 0.0;
    for x in s.trim().split(':') { total = total * 60.0 + x.parse::<f64>().ok()?; }
    Some(total)
}
/// "300+3" in the TimeControl tag means (300 s, 3 s). Of "40/7200:3600" the first period is the base, without an
/// increment.
pub fn time_control(tc: &str) -> Option<(f64, f64)> {
    let first = tc.trim().split(':').next()?;
    let first = first.rsplit('/').next()?;
    let (b, i) = first.split_once('+').unwrap_or((first, "0"));
    let (b, i) = (b.trim().parse::<f64>().ok()?, i.trim().parse::<f64>().ok()?);
    if b <= 0.0 { return None; }
    Some((b, i))
}

/// The time control of a game in seconds. Some tournament files give minutes ("90+30"), which the clocks reveal.
pub fn time_control_of(tc: &str, clocks: &[Option<f64>]) -> Option<(f64, f64)> {
    let top = clocks.iter().flatten().cloned().fold(0.0f64, f64::max);
    time_control(tc).map(|(b, i)| if b <= 180.0 && top > 2.0 * (b + 40.0 * i) { (b * 60.0, i) } else { (b, i) })
}

/// The time spent on each move of the main line, from the clocks after the moves ([%clk]): the side's clock two plies
/// earlier (or `base` for its first move) plus the increment, minus its clock now. None where a clock is missing, and where the clock went up by
/// more than a minute (time added after move 40, or a corrected clock).
pub fn move_times(clocks: &[Option<f64>], base: Option<f64>, inc: f64) -> Vec<Option<f64>> {
    (0..clocks.len()).map(|i| {
        let now = clocks[i]?;
        let before = if i >= 2 { clocks[i - 2]? } else { base? };
        let spent = before + inc - now;
        (spent > -60.0).then_some(spent.max(0.0))
    }).collect()
}

/// The times of a game's main line: the seconds spent on each move, the clock after it, and the time control in seconds
pub struct Times { pub spent: Vec<Option<f64>>, pub left: Vec<Option<f64>>, pub tc: Option<(f64, f64)> }

/// The times of the moves `line`, from their clocks, or from the time spent on each when most moves have that instead
/// of a clock (games of ChessBase). The clock then follows from the time control, up to the end of its first period.
pub fn times_of(g: &Game, line: &[NodeId]) -> Times {
    let tag = g.header("TimeControl").unwrap_or("");
    let clocks: Vec<Option<f64>> = line.iter().map(|&n| clock_seconds(&g.node(n).clock)).collect();
    let spent: Vec<Option<f64>> = line.iter().map(|&n| clock_seconds(g.node(n).spent()?)).collect();
    let known = |v: &[Option<f64>]| v.iter().flatten().count();
    if known(&clocks) >= known(&spent) {
        let tc = time_control_of(tag, &clocks);
        return Times { spent: move_times(&clocks, tc.map(|x| x.0), tc.map_or(0.0, |x| x.1)), left: clocks, tc };
    }
    // nobody uses more time than there is, so "90+30" with twenty minutes spent means minutes
    let used = |k: usize| spent.iter().skip(k).step_by(2).flatten().sum::<f64>();
    let tc = time_control(tag).map(|(b, i)| if b <= 180.0 && used(0).max(used(1)) > b + i * line.len().div_ceil(2) as f64 { (b * 60.0, i) } else { (b, i) });
    let period = tag.split_once(':').map_or(usize::MAX, |(first, _)| first.split_once('/').and_then(|(m, _)| m.trim().parse().ok()).unwrap_or(0));
    let mut clock = tc.map(|x| [Some(x.0); 2]).unwrap_or_default();
    let left = spent.iter().enumerate().map(|(i, s)| {
        let c = &mut clock[i % 2];
        *c = c.zip(*s).map(|(c, s)| c - s).filter(|&c| c >= 0.0 && i / 2 < period).map(|c| c + tc.map_or(0.0, |x| x.1));
        *c
    }).collect();
    Times { spent, left, tc }
}

/// With less than this many seconds on the clock a player is short of time.
pub fn short_of_time(base: Option<f64>) -> f64 { base.map(|b| (b * 0.1).max(60.0).min(300.0)).unwrap_or(60.0).min(base.unwrap_or(f64::MAX) / 3.0) }

/// One move of a game with clocks: White's or not, the seconds spent, the clock after it, and whether it was a mistake
#[derive(Clone, Copy, Debug)]
pub struct Timed { pub white: bool, pub spent: Option<f64>, pub left: Option<f64>, pub error: bool }

/// How the two players (White, Black) used their time. `fast` and `short` count the moves played too fast and those
/// played with little time left, each with the mistakes among them.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct TimeUse { pub used: [f64; 2], pub longest: [Option<(usize, f64)>; 2], pub fast: [(u32, u32); 2], pub short: [(u32, u32); 2] }

pub fn time_use(moves: &[Timed], tc: Option<(f64, f64)>) -> TimeUse {
    let mut u = TimeUse::default();
    let limit = short_of_time(tc.map(|x| x.0));
    let add = |c: &mut (u32, u32), error: bool| { c.0 += 1; c.1 += error as u32; };
    for (i, m) in moves.iter().enumerate() {
        let k = !m.white as usize;
        if let Some(s) = m.spent {
            u.used[k] += s;
            if u.longest[k].is_none_or(|l| s > l.1) { u.longest[k] = Some((i, s)); }
        }
        if crate::patterns::too_fast(m.spent, m.left, tc) { add(&mut u.fast[k], m.error); }
        if m.left.is_some_and(|l| l < limit) { add(&mut u.short[k], m.error); }
    }
    u
}

pub fn situation_of(win: f64) -> &'static str { if win >= 0.75 { "winning" } else if win <= 0.25 { "losing" } else { "balanced" } }
pub fn severity_of(loss: f64) -> Option<&'static str> { if loss >= LOSS_BLUNDER { Some("blunder") } else if loss >= LOSS_MISTAKE { Some("mistake") } else if loss >= LOSS_INACCURACY { Some("inaccuracy") } else { None } }

#[derive(Clone, Copy, Debug, Default)]
pub struct Counts { pub moves: u32, pub inaccuracy: u32, pub mistake: u32, pub blunder: u32, pub loss: f64 }
impl Counts {
    pub fn rate(&self) -> f64 { if self.moves > 0 { (self.mistake + self.blunder) as f64 / self.moves as f64 * 100.0 } else { 0.0 } }
    pub fn add(&mut self, m: &MoveRec, sev: Option<&str>) {
        self.moves += 1; self.loss += m.loss.max(0.0);
        match sev { Some("inaccuracy") => self.inaccuracy += 1, Some("mistake") => self.mistake += 1, Some("blunder") => self.blunder += 1, _ => {} }
    }
}

#[derive(Clone, Debug)]
pub struct OpeningCounts { pub eco: String, pub name: String, pub games: u32, pub c: Counts }

#[derive(Clone, Debug)]
pub struct Worst { pub rec: MoveRec, pub severity: &'static str, pub white: String, pub black: String, pub gid: u32, pub groups: Vec<String> }

#[derive(Clone, Debug, Default)]
pub struct ErrorReport {
    pub games: u32,
    pub moves: u32,
    pub accuracy: Vec<f64>,
    pub total: Counts,
    pub phase: BTreeMap<&'static str, Counts>,
    pub situation: BTreeMap<&'static str, Counts>,
    pub time: BTreeMap<&'static str, Counts>,
    pub color: [Counts; 2],
    pub openings: Vec<OpeningCounts>,
    /// the counts of the groups that patterns.rs knows
    pub groups: BTreeMap<String, Counts>,
    /// all mistakes and blunders, the worst first
    pub errors: Vec<Worst>,
    /// the games of the named player, for the comparison of two periods (progress.rs)
    pub played: Vec<crate::progress::Played>,
    /// the last game that was added
    last: crate::progress::Played,
}

impl ErrorReport {
    pub fn add_game(&mut self, white: &str, black: &str, opening: Option<(String, String)>, accuracy: Option<f64>, gid: u32, moves: &[MoveRec]) {
        self.games += 1;
        if let Some(a) = accuracy { if a.is_finite() { self.accuracy.push(a); } }
        let (eco, name) = opening.unwrap_or_else(|| ("?".into(), t("Unknown opening")));
        let oi = match self.openings.iter().position(|o| o.eco == eco) { Some(i) => i, None => { self.openings.push(OpeningCounts { eco: eco.clone(), name, games: 0, c: Counts::default() }); self.openings.len() - 1 } };
        self.openings[oi].games += 1;
        let mut one = crate::progress::Played { gid, white: white.into(), black: black.into(), accuracy: accuracy.filter(|a| a.is_finite()), ..Default::default() };
        for m in moves {
            let sev = severity_of(m.loss);
            let short = m.left.is_some_and(|s| s < 60.0);
            self.total.add(m, sev);
            self.phase.entry(m.phase).or_default().add(m, sev);
            self.situation.entry(situation_of(m.win_before)).or_default().add(m, sev);
            self.time.entry(if short { "short" } else { "normal" }).or_default().add(m, sev);
            self.color[if m.mover == Side::W { 0 } else { 1 }].add(m, sev);
            self.openings[oi].c.add(m, sev);
            let groups = crate::patterns::groups(m, &eco, short);
            crate::patterns::count(&mut self.groups, &groups, m, sev);
            self.moves += 1;
            let error = matches!(sev, Some("mistake") | Some("blunder"));
            for k in &groups { *one.groups.entry(k.clone()).or_default() += u32::from(error); }
            if error {
                one.errors += 1;
                if !m.facts.kind.is_empty() { *one.kinds.entry(m.facts.kind.into()).or_default() += 1; }
                self.errors.push(Worst { rec: m.clone(), severity: sev.unwrap(), white: if white.is_empty() { "?".into() } else { white.into() }, black: if black.is_empty() { "?".into() } else { black.into() }, gid, groups });
            }
        }
        self.errors.sort_by(|a, b| b.rec.loss.total_cmp(&a.rec.loss).then(a.gid.cmp(&b.gid)).then(a.rec.ply.cmp(&b.rec.ply)));
        self.last = one;
    }
    /// After add_game, when only the player's own moves were counted: the game takes part in the comparison of two
    /// periods. `date`, `time` and `result` are the tags of the game.
    pub fn add_played(&mut self, white: bool, date: &str, time: &str, result: &str) {
        let one = std::mem::take(&mut self.last);
        self.played.push(crate::progress::Played { date: crate::progress::full_date(date), time: time.into(), result: result.into(), score: crate::progress::score_of(result, white), ..one });
    }
    pub fn worst(&self) -> &[Worst] { &self.errors[..self.errors.len().min(12)] }
    pub fn get(&self, map: &str, k: &str) -> Counts {
        let m = match map { "phase" => &self.phase, "situation" => &self.situation, _ => &self.time };
        m.get(k).copied().unwrap_or_default()
    }
    pub fn avg_accuracy(&self) -> Option<f64> { if self.accuracy.is_empty() { None } else { Some(self.accuracy.iter().sum::<f64>() / self.accuracy.len() as f64) } }
    /// openings with at least 2 games, most errors per game first: (opening, errors per game)
    pub fn weak_openings(&self, limit: usize) -> Vec<(OpeningCounts, f64)> {
        let mut v: Vec<(OpeningCounts, f64)> = self.openings.iter().filter(|o| o.games >= 2 && o.c.mistake + o.c.blunder > 0).map(|o| (o.clone(), (o.c.mistake + o.c.blunder) as f64 / o.games as f64)).collect();
        v.sort_by(|a, b| b.1.partial_cmp(&a.1).unwrap_or(std::cmp::Ordering::Equal).then(b.0.games.cmp(&a.0.games)));
        v.truncate(limit);
        v
    }
}

// ====================================================================== puzzle set (Lichess puzzles)

#[derive(Clone, Debug, PartialEq)]
pub struct PickRow { pub id: String, pub fen: String, pub moves: Vec<String>, pub rating: u32, pub themes: Vec<String>, pub opening: String, pub game: String }

fn uci_ok(u: &str) -> bool { let b = u.as_bytes(); (b.len() == 4 || b.len() == 5) && (b'a'..=b'h').contains(&b[0]) && (b'1'..=b'8').contains(&b[1]) && (b'a'..=b'h').contains(&b[2]) && (b'1'..=b'8').contains(&b[3]) && (b.len() == 4 || b"nbrq".contains(&b[4])) }

/// Reads a row of "pzpick": ['item', id, fen, moves, rating, themes, popularity, plays, opening, game]. The last two
/// are missing with an rsengine from before the openings, and empty for a puzzle without them.
pub fn parse_pick_row(f: &[String]) -> Option<PickRow> {
    if f.first().map(String::as_str) != Some("item") || f.len() < 6 { return None; }
    let moves: Vec<String> = f[3].split(' ').filter(|u| uci_ok(u)).map(String::from).collect();
    if moves.len() < 2 || f[1].is_empty() || f[1].len() > 6 || !f[1].bytes().all(|b| b.is_ascii_alphanumeric()) { return None; }
    let opening = f.get(8).filter(|o| opening_ok(o)).cloned().unwrap_or_default();
    let game = f.get(9).filter(|g| g.len() == 8 && g.bytes().all(|b| b.is_ascii_alphanumeric())).cloned().unwrap_or_default();
    Some(PickRow { id: f[1].clone(), fen: f[2].clone(), moves, rating: f[4].parse().unwrap_or(0), themes: f[5].split(',').filter(|s| !s.is_empty()).map(String::from).collect(), opening, game })
}

/// An opening key as the core accepts it: words joined by "_", with "-", "'" and "." inside some
pub fn opening_ok(o: &str) -> bool { !o.is_empty() && o.len() <= 100 && o.bytes().all(|b| b.is_ascii_alphanumeric() || b"_-'.".contains(&b)) }

/// "Sicilian_Defense" -> "Sicilian Defense". The names stay English, like the opening names in the rest of the app.
pub fn opening_label(key: &str) -> String { key.replace('_', " ") }

/// A variation without the name of its family: "Sicilian_Defense_Najdorf_Variation" -> "Najdorf Variation"
pub fn variation_label(key: &str, family: &str) -> String {
    match key.strip_prefix(family).and_then(|r| r.strip_prefix('_')) { Some(r) if !r.is_empty() => opening_label(r), _ => opening_label(key) }
}

/// The opening of a puzzle for the line under a finished puzzle: "Sicilian Defense: Najdorf Variation". `openings` are
/// the rows of pzinfo, which say to which family a variation belongs.
pub fn opening_title(key: &str, openings: &[(String, u64, String)]) -> String {
    match openings.iter().find(|o| o.0 == key) { Some(o) if !o.2.is_empty() => format!("{}: {}", opening_label(&o.2), variation_label(key, &o.2)), _ => opening_label(key) }
}

/// The families for the menu, by name: (key, count, label). `openings`: (name, count, family) as pzinfo sends them.
/// As with the themes, a family needs 20 puzzles to be listed.
pub fn opening_options(openings: &[(String, u64, String)]) -> Vec<(String, u64, String)> {
    let mut v: Vec<(String, u64, String)> = openings.iter().filter(|o| o.2.is_empty() && o.1 >= 20).map(|o| (o.0.clone(), o.1, opening_label(&o.0))).collect();
    v.sort_by(|a, b| a.2.to_lowercase().cmp(&b.2.to_lowercase()));
    v
}

/// The variations of a family for the menu, by name
pub fn variation_options(openings: &[(String, u64, String)], family: &str) -> Vec<(String, u64, String)> {
    let mut v: Vec<(String, u64, String)> = openings.iter().filter(|o| !family.is_empty() && o.2 == family && o.1 > 0).map(|o| (o.0.clone(), o.1, variation_label(&o.0, family))).collect();
    v.sort_by(|a, b| a.2.to_lowercase().cmp(&b.2.to_lowercase()));
    v
}

/// The link to the game of a puzzle, at the move where the puzzle starts and seen from the solver's side. `fen` is
/// the position before the opponent's first move, as in the set.
pub fn game_link(game: &str, fen: &str) -> Option<String> {
    if game.len() != 8 || !game.bytes().all(|b| b.is_ascii_alphanumeric()) { return None; }
    let mut f = fen.split(' ');
    let black_moves = f.nth(1)? == "b";
    let full: u32 = f.nth(3)?.parse().ok()?;
    // plies played before this position, plus the opponent's move
    let ply = full.saturating_sub(1) * 2 + u32::from(black_moves) + 1;
    Some(format!("https://lichess.org/{game}{}#{ply}", if black_moves { "" } else { "/black" }))
}

/// Turns such a row into a training puzzle. The first move is the opponent's, the rest is the solution.
pub fn to_train_puzzle(item: &PickRow) -> Puzzle {
    let line: Vec<String> = item.moves[1..].to_vec();
    let side = if item.fen.split(' ').nth(1) == Some("w") { "b" } else { "w" };
    Puzzle { kind: "set".into(), id: format!("lc-{}", item.id), lc_id: item.id.clone(), fen: item.fen.clone(), first: item.moves[0].clone(), plies: line.len().div_ceil(2) as u32, line,
        side: side.into(), rating: item.rating, themes: item.themes.clone(), opening: item.opening.clone(), game: item.game.clone(), strict: true, ..Default::default() }
}

/// Stores a missed puzzle of the set among the user's own ones. It starts after the opponent's move.
pub fn to_own_puzzle(p: &Puzzle, fen_after_first: &str, now: f64) -> Puzzle {
    Puzzle { id: p.id.clone(), fen: fen_after_first.into(), line: p.line.clone(), plies: p.plies, strict: true, kind: "set-missed".into(), lc_id: p.lc_id.clone(), rating: p.rating,
        themes: p.themes.iter().take(6).cloned().collect(),
        prompt: Some(Prompt { title: if p.side == "w" { t("White to move: find the best move") } else { t("Black to move: find the best move") }, sub: tv("A puzzle from the puzzle set (rated {rating}) that you missed.", &[("rating", &p.rating.to_string())]) }),
        side: p.side.clone(), loss: 0.5, event: "Puzzle set".into(), bx: 0, due: now, added: now, ..Default::default() }
}

pub const START_RATING: i32 = 1500;

/// Starting values for Glicko-2: for a new player, and for a player who still has an old Elo rating
pub const START_RD: f64 = 350.0;
pub const MIGRATED_RD: f64 = 150.0;
pub const START_VOL: f64 = 0.06;
/// The deviation of a puzzle's own rating. The .rspz file does not contain it; the import drops puzzles above 110.
pub const PUZZLE_RD: f64 = 80.0;

/// Five levels as on Lichess (PuzzleDifficulty.scala): the distance from the user's rating
pub const LEVELS: [(&str, &str, i32); 5] = [("easiest", "Easiest", -600), ("easier", "Easier", -300), ("normal", "My level", 0), ("harder", "Harder", 300), ("hardest", "Hardest", 600)];
/// Half the width of the rating window. It opens from ±100 to ±200 and ±400 when no puzzle is found.
pub const WINDOWS: [i32; 3] = [100, 200, 400];
pub fn rating_window(rating: i32, level: &str, widen: usize) -> (i32, i32) {
    let l = LEVELS.iter().find(|x| x.0 == level).unwrap_or(&LEVELS[2]);
    let half = WINDOWS[widen.min(WINDOWS.len() - 1)];
    // the easiest Lichess puzzles are near 400, so the centre of the window never goes below that
    let c = (rating + l.2).max(400);
    ((c - half).max(0), (c + half).max(0))
}

// Weights of the themes, from lila (PuzzleFinisher.scala, `ponder`): when the theme gives the idea away, the rating
// moves less.
const NON_HINTING: [&str; 12] = ["opening", "middlegame", "endgame", "rookEndgame", "bishopEndgame", "pawnEndgame", "knightEndgame", "queenEndgame", "queenRookEndgame", "master", "masterVsMaster", "superGM"];
const OBVIOUS: [&str; 5] = ["enPassant", "attackingF2F7", "doubleCheck", "mateIn1", "castling"];
fn is_mate_theme(t: &str) -> bool { t == "mate" || t.starts_with("mateIn") || t.ends_with("Mate") }
/// The weight of a result with the chosen themes: 1 without a theme, the smaller weight with two. An opening filter
/// does not change it: lila gives every choice that is not a theme the full weight.
pub fn theme_weight(themes: &[&str], won: bool) -> f64 {
    themes.iter().filter(|t| !t.is_empty()).map(|t| {
        if OBVIOUS.contains(t) || is_mate_theme(t) { if won { 0.1 } else { 0.4 } }
        else if NON_HINTING.contains(t) { if won { 0.7 } else { 0.8 } }
        else if won { 0.2 } else { 0.7 }
    }).fold(1.0, f64::min)
}

/// Reads the answer of "pzglicko": end ok <rating> <rd> <vol>
pub fn parse_glicko(info: &[String]) -> Option<(f64, f64, f64)> {
    let v: Vec<f64> = info.iter().take(3).filter_map(|x| x.parse().ok()).filter(|x: &f64| x.is_finite()).collect();
    if v.len() == 3 { Some((v[0], v[1], v[2])) } else { None }
}

/// The stored rating and the position in the walk through the set (rs.puzzleSet.v1)
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
#[serde(default)]
pub struct SetState {
    pub rating: i32, pub games: u32, pub wins: u32, pub streak: u32, pub level: String, pub theme: String, pub seed: u64, pub cursor: u64, pub count: u32,
    /// Glicko-2: the exact rating (`rating` is the rounded one), deviation and volatility. 0 = not set yet; states
    /// saved by older versions lack these fields, and `load` fills them from the Elo rating.
    pub glicko: f64, pub rd: f64, pub vol: f64,
    /// a second theme; the puzzle must then have both
    pub theme2: String,
    /// only puzzles from this opening family, and from this variation of it; empty = all
    pub opening: String,
    pub variation: String,
}
impl Default for SetState { fn default() -> Self { SetState { rating: START_RATING, games: 0, wins: 0, streak: 0, level: "normal".into(), theme: String::new(), seed: 0, cursor: 0, count: 0, glicko: 0.0, rd: 0.0, vol: 0.0, theme2: String::new(), opening: String::new(), variation: String::new() } } }
impl SetState {
    pub fn load(s: Option<&str>) -> SetState {
        let mut st: SetState = s.and_then(|x| serde_json::from_str(x).ok()).unwrap_or_default();
        if st.seed == 0 { st.seed = 1 + (now_ms() as u64 % 2_147_483_646); }
        if !LEVELS.iter().any(|l| l.0 == st.level) { st.level = "normal".into(); }
        // an old Elo rating becomes the starting value, with a deviation of 150
        if !(st.rd > 0.0 && st.glicko > 0.0) { st.glicko = st.rating as f64; st.rd = if st.games > 0 { MIGRATED_RD } else { START_RD }; st.vol = START_VOL; }
        if !(0.01..=0.2).contains(&st.vol) { st.vol = START_VOL; }
        if st.theme.is_empty() || st.theme2 == st.theme { st.theme2.clear(); }
        if !opening_ok(&st.opening) { st.opening.clear(); }
        if st.opening.is_empty() || !opening_ok(&st.variation) { st.variation.clear(); }
        st
    }
    /// The opening to ask pzpick for: the variation if one is chosen, otherwise the family. None when nothing is
    /// chosen or the menu of the open set does not list it (a set made before the openings, or another file).
    pub fn pick_opening(&self, openings: &[(String, u64, String)]) -> Option<String> {
        // the same rule as the menu, so that the filter in use is always the one on the screen
        if !opening_options(openings).iter().any(|o| o.0 == self.opening) { return None; }
        if variation_options(openings, &self.opening).iter().any(|o| o.0 == self.variation) { Some(self.variation.clone()) } else { Some(self.opening.clone()) }
    }
    /// The chosen themes as arguments for pzpick: (list, "all" when there are two)
    pub fn pick_themes(&self) -> (String, bool) {
        if self.theme.is_empty() { ("-".into(), false) }
        else if self.theme2.is_empty() { (self.theme.clone(), false) }
        else { (format!("{},{}", self.theme, self.theme2), true) }
    }
    /// The arguments of pzglicko for a result against a puzzle
    pub fn glicko_args(&self, puzzle: u32, won: bool) -> Vec<String> {
        vec![format!("{:.2}", self.glicko), format!("{:.2}", self.rd), format!("{:.6}", self.vol), puzzle.to_string(), format!("{PUZZLE_RD}"), if won { "1" } else { "0" }.into()]
    }
    /// Counts a result (games, wins, streak). The rating changes when the answer of pzglicko arrives.
    pub fn count(&mut self, won: bool) {
        self.games += 1;
        if won { self.wins += 1; self.streak += 1; } else { self.streak = 0; }
    }
    /// Moves the rating towards the Glicko-2 result by the weight of the theme (as in lila: `before.average(after,
    /// weight)`) and returns the change.
    pub fn apply_glicko(&mut self, after: (f64, f64, f64), weight: f64) -> i32 {
        let w = weight.clamp(0.1, 1.0);
        let old = self.rating;
        self.glicko = (self.glicko + w * (after.0 - self.glicko)).clamp(400.0, 3200.0);
        self.rd = (self.rd + w * (after.1 - self.rd)).clamp(45.0, 500.0);
        self.vol = (self.vol + w * (after.2 - self.vol)).clamp(0.01, 0.2);
        self.rating = self.glicko.round() as i32;
        self.rating - old
    }
    /// A rating is shown as provisional ("1500?") while its deviation is above 110, as on Lichess.
    pub fn provisional(&self) -> bool { self.rd > 110.0 }
}

// ====================================================================== puzzle history

/// The history file has one JSON object per line and is only ever appended to.
pub const HISTORY_FILE: &str = "puzzle_history.jsonl";
/// At most this many lines are read, from the end. Older ones stay in the file but are not shown.
pub const HISTORY_MAX: usize = 20_000;

/// One attempt at a puzzle of the set. `before` and `after` are the rounded ratings. They are equal when the rating
/// did not change (an unrated retry, or an engine too old for pzglicko).
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq, Default)]
#[serde(default)]
pub struct Attempt {
    /// Lichess puzzle id
    pub id: String,
    /// unix time in ms
    pub t: f64,
    pub won: bool,
    /// seconds from the opponent's first move to the end
    pub secs: f32,
    pub before: i32,
    pub after: i32,
    /// rating of the puzzle
    pub pr: u32,
    pub themes: Vec<String>,
    /// "rated" for the puzzle set; other modes have their own names
    pub mode: String,
}

impl Attempt {
    pub fn to_line(&self) -> String { serde_json::to_string(self).unwrap_or_default() }
}

/// Reads the history. A broken line, left by a crash while writing, is skipped.
pub fn parse_history(text: &str) -> Vec<Attempt> {
    let lines: Vec<&str> = text.lines().filter(|l| !l.trim().is_empty()).collect();
    let from = lines.len().saturating_sub(HISTORY_MAX);
    lines[from..].iter().filter_map(|l| serde_json::from_str::<Attempt>(l).ok()).filter(|a| !a.id.is_empty() && a.t > 0.0).collect()
}

#[derive(Clone, Debug, PartialEq)]
pub struct ThemeStat { pub key: String, pub n: u32, pub wins: u32, pub perf: i32 }
impl ThemeStat { pub fn pct(&self) -> f64 { if self.n > 0 { self.wins as f64 * 100.0 / self.n as f64 } else { 0.0 } } }

#[derive(Clone, Debug, Default, PartialEq)]
pub struct HistorySummary {
    pub n: u32,
    pub wins: u32,
    /// median time of the solved puzzles, in seconds
    pub median_secs: Option<f32>,
    /// the rating after each rated attempt, oldest first
    pub curve: Vec<i32>,
    /// all themes with at least one attempt, the most frequent first
    pub themes: Vec<ThemeStat>,
    /// up to three themes with at least WEAK_MIN attempts, the lowest performance first
    pub weakest: Vec<ThemeStat>,
}

/// How many attempts a theme needs before it can be called weak
pub const WEAK_MIN: u32 = 20;

/// The performance over several attempts: the average rating of the puzzles plus 400 * (wins - losses) / attempts,
/// the linear approximation that FIDE uses for small events. It stays within ±800 of that average.
pub fn performance(ratings_sum: f64, n: u32, wins: u32) -> i32 {
    if n == 0 { return 0; }
    let avg = ratings_sum / n as f64;
    let net = (2.0 * wins as f64 - n as f64) / n as f64;
    (avg + 400.0 * net.clamp(-2.0, 2.0)).round() as i32
}

pub fn summarize(hist: &[Attempt]) -> HistorySummary {
    let rated: Vec<&Attempt> = hist.iter().filter(|a| a.mode == "rated").collect();
    let mut s = HistorySummary { n: rated.len() as u32, wins: rated.iter().filter(|a| a.won).count() as u32, ..Default::default() };
    s.curve = rated.iter().map(|a| a.after).collect();
    let mut secs: Vec<f32> = rated.iter().filter(|a| a.won && a.secs > 0.0).map(|a| a.secs).collect();
    secs.sort_by(|a, b| a.total_cmp(b));
    if !secs.is_empty() { s.median_secs = Some(secs[secs.len() / 2]); }
    // per theme: (attempts, wins, sum of the puzzle ratings)
    let mut by: BTreeMap<&str, (u32, u32, f64)> = BTreeMap::new();
    for a in &rated {
        for th in a.themes.iter().filter(|x| !HIDDEN_THEMES.contains(&x.as_str())) {
            let e = by.entry(th.as_str()).or_default();
            e.0 += 1;
            if a.won { e.1 += 1; }
            e.2 += a.pr as f64;
        }
    }
    s.themes = by.into_iter().map(|(k, (n, w, sum))| ThemeStat { key: k.to_string(), n, wins: w, perf: performance(sum, n, w) }).collect();
    s.themes.sort_by(|a, b| b.n.cmp(&a.n).then(a.key.cmp(&b.key)));
    let mut weak: Vec<ThemeStat> = s.themes.iter().filter(|x| x.n >= WEAK_MIN).cloned().collect();
    weak.sort_by(|a, b| a.perf.cmp(&b.perf).then(b.n.cmp(&a.n)));
    weak.truncate(3);
    s.weakest = weak;
    s
}

/// Reduces the curve to at most `max` points: every k-th rating, and always the last one
pub fn thin_curve(v: &[i32], max: usize) -> Vec<i32> {
    if v.len() <= max || max < 2 { return v.to_vec(); }
    let step = (v.len() - 1) as f64 / (max - 1) as f64;
    (0..max).map(|i| v[((i as f64 * step).round() as usize).min(v.len() - 1)]).collect()
}

pub(crate) const THEME_WORDS: [(&str, &str); 74] = [
    ("mateIn1", "Mate in 1"), ("mateIn2", "Mate in 2"), ("mateIn3", "Mate in 3"), ("mateIn4", "Mate in 4"), ("mateIn5", "Mate in 5 or more"), ("oneMove", "One move"),
    ("short", "Short (2 moves)"), ("long", "Long (3 moves)"), ("veryLong", "Very long (4+ moves)"), ("attackingF2F7", "Attack on f2/f7"), ("xRayAttack", "X-ray"), ("enPassant", "En passant"),
    ("superGM", "Super GM games"), ("masterVsMaster", "Master vs master"), ("master", "Master games"), ("crushing", "Crushing"), ("advantage", "Winning an advantage"), ("equality", "Saving the draw"),
    ("fork", "Fork"), ("pin", "Pin"), ("skewer", "Skewer"), ("discoveredAttack", "Discovered attack"), ("doubleCheck", "Double check"), ("deflection", "Deflection"), ("attraction", "Attraction"),
    ("decoy", "Decoy"), ("clearance", "Clearance"), ("interference", "Interference"), ("intermezzo", "Intermezzo"), ("quietMove", "Quiet move"), ("zugzwang", "Zugzwang"), ("sacrifice", "Sacrifice"),
    ("trappedPiece", "Trapped piece"), ("hangingPiece", "Hanging piece"), ("capturingDefender", "Capturing defender"), ("defensiveMove", "Defensive move"), ("promotion", "Promotion"),
    ("underPromotion", "Under promotion"), ("advancedPawn", "Advanced pawn"), ("exposedKing", "Exposed king"), ("kingsideAttack", "Kingside attack"), ("queensideAttack", "Queenside attack"),
    ("mate", "Mate"), ("backRankMate", "Back rank mate"), ("smotheredMate", "Smothered mate"), ("opening", "Opening"), ("middlegame", "Middlegame"), ("endgame", "Endgame"),
    ("pawnEndgame", "Pawn endgame"), ("rookEndgame", "Rook endgame"), ("bishopEndgame", "Bishop endgame"), ("knightEndgame", "Knight endgame"), ("queenEndgame", "Queen endgame"),
    ("queenRookEndgame", "Queen rook endgame"), ("hookMate", "Hook mate"),
    ("operaMate", "Opera mate"), ("morphysMate", "Morphy's mate"), ("pillsburysMate", "Pillsbury's mate"), ("anastasiaMate", "Anastasia's mate"), ("arabianMate", "Arabian mate"), ("bodenMate", "Boden's mate"), ("doubleBishopMate", "Two-bishop mate"), ("dovetailMate", "Dovetail mate"), ("swallowstailMate", "Guéridon mate"), ("epauletteMate", "Epaulette mate"), ("killBoxMate", "Box mate"), ("vukovicMate", "Vuković mate"), ("triangleMate", "Triangle mate"), ("balestraMate", "Balestra mate"), ("blindSwineMate", "Blind swine mate"), ("cornerMate", "Corner mate"), ("discoveredCheck", "Discovered check"), ("collinearMove", "Move along the same line"), ("castling", "Castling"),
];
pub fn theme_label(key: &str) -> String {
    if let Some((_, w)) = THEME_WORDS.iter().find(|(k, _)| *k == key) { return t(w); }
    let mut s = String::new();
    let cs: Vec<char> = key.chars().collect();
    for (i, &c) in cs.iter().enumerate() {
        if i > 0 && cs[i - 1].is_ascii_lowercase() && (c.is_ascii_uppercase() || c.is_ascii_digit()) { s.push(' '); }
        s.push(c.to_ascii_lowercase());
    }
    let mut it = s.chars();
    match it.next() { Some(f) => f.to_uppercase().collect::<String>() + it.as_str(), None => s }
}
const ORDER: [&str; 66] = ["fork", "pin", "skewer", "discoveredAttack", "discoveredCheck", "doubleCheck", "deflection", "attraction", "decoy", "clearance", "interference", "intermezzo", "quietMove", "collinearMove", "zugzwang", "sacrifice",
    "trappedPiece", "hangingPiece", "capturingDefender", "xRayAttack", "defensiveMove", "promotion", "underPromotion", "castling", "advancedPawn", "exposedKing", "kingsideAttack", "queensideAttack", "attackingF2F7",
    "mate", "mateIn1", "mateIn2", "mateIn3", "mateIn4", "mateIn5", "backRankMate", "smotheredMate", "hookMate", "anastasiaMate", "arabianMate", "bodenMate", "doubleBishopMate", "dovetailMate", "swallowstailMate", "epauletteMate", "killBoxMate", "vukovicMate", "triangleMate", "balestraMate", "blindSwineMate", "cornerMate", "operaMate", "morphysMate", "pillsburysMate", "opening", "middlegame", "endgame", "pawnEndgame", "rookEndgame", "bishopEndgame", "knightEndgame",
    "queenEndgame", "queenRookEndgame", "equality", "advantage", "crushing"];
pub const HIDDEN_THEMES: [&str; 7] = ["oneMove", "short", "long", "veryLong", "master", "masterVsMaster", "superGM"];
/// The themes offered in the menu: (key, count, label)
pub fn theme_options(counts: &[(String, u64)]) -> Vec<(String, u64, String)> {
    let rank = |k: &str| ORDER.iter().position(|x| *x == k).unwrap_or(999);
    let mut v: Vec<(String, u64, String)> = counts.iter().filter(|(k, n)| *n >= 20 && !HIDDEN_THEMES.contains(&k.as_str())).map(|(k, n)| (k.clone(), *n, theme_label(k))).collect();
    v.sort_by(|a, b| rank(&a.0).cmp(&rank(&b.0)).then(b.1.cmp(&a.1)));
    v
}

// ====================================================================== endgame practice

pub struct EndgameDef { pub id: &'static str, pub group: &'static str, pub name: &'static str, pub fen: &'static str }
pub const ENDGAMES: [EndgameDef; 10] = [
    EndgameDef { id: "kqk", group: "Basic mates", name: "Queen against king", fen: "8/8/8/4k3/8/8/8/4K2Q w - - 0 1" },
    EndgameDef { id: "krk", group: "Basic mates", name: "Rook against king", fen: "8/8/8/4k3/8/8/8/R3K3 w - - 0 1" },
    EndgameDef { id: "kbbk", group: "Basic mates", name: "Two bishops", fen: "8/8/8/4k3/8/8/8/2B1KB2 w - - 0 1" },
    EndgameDef { id: "kbnk", group: "Basic mates", name: "Bishop and knight", fen: "8/8/8/4k3/8/8/8/1N2KB2 w - - 0 1" },
    EndgameDef { id: "kpk1", group: "Pawn endings", name: "King on the sixth rank", fen: "4k3/8/4K3/4P3/8/8/8/8 w - - 0 1" },
    EndgameDef { id: "kpk2", group: "Pawn endings", name: "King in front of the pawn", fen: "8/8/8/4k3/8/4K3/4P3/8 w - - 0 1" },
    EndgameDef { id: "kpk3", group: "Pawn endings", name: "Defending against the pawn", fen: "4k3/8/8/4K3/4P3/8/8/8 b - - 0 1" },
    EndgameDef { id: "lucena", group: "Rook endings", name: "Lucena position: build the bridge", fen: "1K6/1P1k4/8/8/8/8/r7/2R5 w - - 0 1" },
    EndgameDef { id: "philidor", group: "Rook endings", name: "Philidor position: hold the draw", fen: "4k3/8/r7/4K3/4P3/8/8/7R b - - 0 1" },
    EndgameDef { id: "kqkr", group: "Other endings", name: "Queen against rook", fen: "3k4/3r4/8/2K5/8/8/8/7Q w - - 0 1" },
];
pub const DRAW_MOVES: u32 = 20;

/// What a practice position of this kind should be for the side to move: "win" or "draw"
pub fn eg_goal(id: &str) -> &'static str { if matches!(id, "philidor" | "kpk2" | "kpk3") { "draw" } else { "win" } }
/// How many plies to the next capture or pawn move a new position of this kind must need at least, because a mate in
/// three is no practice
pub fn eg_min_dtz(id: &str) -> i32 { match id { "kqk" => 8, "krk" => 12, "kbbk" | "kbnk" | "kqkr" => 20, _ => 0 } }

/// A small xorshift generator. The positions only have to differ; they need not be unpredictable.
pub struct Rng(u64);
impl Rng {
    pub fn new(seed: u64) -> Rng { Rng(seed | 1) }
    pub fn next(&mut self) -> u64 { let mut x = self.0; x ^= x << 13; x ^= x >> 7; x ^= x << 17; self.0 = x; x }
    pub fn below(&mut self, n: u64) -> u64 { self.next() % n.max(1) }
}

fn board_of(fen: &str) -> Vec<(u8, u8)> {
    let mut out = vec![];
    for (r, row) in fen.split(' ').next().unwrap_or("").split('/').enumerate() {
        let mut f = 0u8;
        for c in row.bytes() {
            if c.is_ascii_digit() { f += c - b'0'; } else { out.push((c, (7 - r as u8) * 8 + f)); f += 1; }
        }
    }
    out
}
fn fen_of(pieces: &[(u8, u8)], rest: &str) -> String {
    let mut b = [0u8; 64];
    for &(p, s) in pieces { b[s as usize] = p; }
    let mut out = String::new();
    for r in (0..8).rev() {
        let mut empty = 0;
        for f in 0..8 {
            let p = b[r * 8 + f];
            if p == 0 { empty += 1; continue; }
            if empty > 0 { out.push((b'0' + empty) as char); empty = 0; }
            out.push(p as char);
        }
        if empty > 0 { out.push((b'0' + empty) as char); }
        if r > 0 { out.push('/'); }
    }
    format!("{out} {rest}")
}

/// Another position of the same kind as `def`, different from `last`. For mates without pawns every piece goes to a
/// random square. Positions that depend on where the pawn stands (pawn endings, Lucena, Philidor) are shifted along
/// the files and mirrored, so the idea stays the same. The tables still have to confirm the result (see eg_goal).
pub fn eg_variant(def: &EndgameDef, rng: &mut Rng, last: &str) -> Option<String> {
    let base = board_of(def.fen);
    let rest = def.fen.splitn(2, ' ').nth(1).unwrap_or("w - - 0 1");
    let turn = if rest.starts_with('b') { Side::B } else { Side::W };
    let pawns = base.iter().any(|&(p, _)| p == b'P' || p == b'p');
    let ok = |fen: &str| -> bool {
        if fen.split(' ').next() == last.split(' ').next() { return false; }
        let Ok(pos) = Position::from_fen(fen, false) else { return false };
        let (wk, bk) = (pos.king_square(Side::W), pos.king_square(Side::B));
        if wk < 0 || bk < 0 { return false; }
        let (wk, bk) = (wk as u8, bk as u8);
        if (file_of(wk) as i8 - file_of(bk) as i8).abs() <= 1 && (rank_of(wk) as i8 - rank_of(bk) as i8).abs() <= 1 { return false; }
        !pos.in_check(turn.other()) && !pos.legal_moves().is_empty()
    };
    for _ in 0..400 {
        let pieces: Vec<(u8, u8)> = if pawns || def.id == "lucena" || def.id == "philidor" {
            let shift = rng.below(8) as i8 - 4;
            let mirror = rng.below(2) == 1;
            let mut v = vec![];
            let mut fits = true;
            for &(p, s) in &base {
                let mut f = file_of(s) as i8;
                if mirror { f = 7 - f; }
                // A rook stays on its file when the shift would push it off the board. In Philidor's and Lucena's
                // positions it works from anywhere on the rank.
                if (0..8).contains(&(f + shift)) || !(p == b'R' || p == b'r') { f += shift; }
                if !(0..8).contains(&f) { fits = false; break; }
                if v.iter().any(|&(_, q)| q == rank_of(s) * 8 + f as u8) { fits = false; break; }
                // a rook pawn makes a different ending, often a draw, so keep the pawn off the a- and h-files
                if (p == b'P' || p == b'p') && (f == 0 || f == 7) { fits = false; break; }
                v.push((p, rank_of(s) * 8 + f as u8));
            }
            if !fits { continue; }
            v
        } else {
            let mut used = [false; 64];
            let mut v = vec![];
            for &(p, _) in &base {
                let mut s = rng.below(64) as u8;
                while used[s as usize] { s = rng.below(64) as u8; }
                used[s as usize] = true;
                v.push((p, s));
            }
            // two bishops of one colour cannot mate
            let bishops: Vec<u8> = v.iter().filter(|x| x.0 == b'B').map(|x| (file_of(x.1) + rank_of(x.1)) % 2).collect();
            if bishops.len() == 2 && bishops[0] == bishops[1] { continue; }
            v
        };
        let fen = fen_of(&pieces, rest);
        if ok(&fen) { return Some(fen); }
    }
    None
}

#[derive(Clone, Debug, PartialEq)]
pub struct Probe { pub result: String, pub best: Option<String>, pub dtz: i32, /** the moves that keep the result */ pub keep: Vec<String> }

/// Reads the answer of "tbprobe": ['none'] or [result, best, dtz, keep]
pub fn parse_probe(info: &[String]) -> Option<Probe> {
    let r = info.first()?;
    if !["win", "draw", "loss"].contains(&r.as_str()) { return None; }
    Some(Probe { result: r.clone(), best: info.get(1).filter(|u| uci_ok(u)).cloned(), dtz: info.get(2).and_then(|x| x.parse().ok()).unwrap_or(0),
        keep: info.get(3).map(|k| k.split(',').filter(|u| uci_ok(u)).map(String::from).collect()).unwrap_or_default() })
}
/// How little a move of the tables asks of a user who has to hold a draw; the lowest value is the best try. `to` is the
/// position after the move, `answers` the user's moves that still draw there, `seen` how often it, or a position after an answer, was on the board.
pub fn draw_try_ease(from: &Position, to: &Position, answers: &[String], seen: usize) -> f64 {
    let men = |p: &Position| p.to_fen().split(' ').next().unwrap_or("").chars().filter(char::is_ascii_alphabetic).count();
    let pawns = |p: &Position| p.to_fen().split(' ').next().unwrap_or("").replace(|c: char| !c.is_ascii_alphabetic(), "").to_lowercase().matches('p').count();
    let place = |p: &Position| p.to_fen().split(' ').next().unwrap_or("").split('/').map(|r| r.chars().flat_map(|c| if let Some(n) = c.to_digit(10) { vec!['1'; n as usize] } else { vec![c] }).collect::<String>()).collect::<Vec<_>>().concat();
    let legal = to.legal_moves().len().max(1);
    let mut e = answers.len() as f64 / legal as f64 + seen as f64;
    // a man that can be taken with a draw is given away, and the exercise with it
    if answers.iter().filter_map(|u| to.move_from_uci(u)).any(|m| men(&to.apply(&m)) < men(to)) { e += 4.0; }
    // a pawn move cannot be taken back, so it waits until the king has tried
    let pawn_moved = pawns(from) != pawns(to) || place(from).chars().zip(place(to).chars()).any(|(a, b)| a != b && (a.eq_ignore_ascii_case(&'p') || b.eq_ignore_ascii_case(&'p')));
    if pawn_moved { e += 0.3; }
    e
}
fn value(r: &str) -> i32 { match r { "win" => 1, "loss" => -1, _ => 0 } }
pub fn flip(r: &str) -> &'static str { match r { "win" => "loss", "loss" => "win", _ => "draw" } }
/// After the user's move the tables answer for the opponent. Can the goal still be reached?
pub fn judge_move(goal: &str, after: &Probe) -> bool { value(flip(&after.result)) >= value(goal) }

/// The end of a practice game as (success, text), or None while it goes on
pub fn finished(goal: &str, pos: &Position, user: Side, user_moves: u32, repetition: bool) -> Option<(bool, String)> {
    let user_to_move = pos.turn == user;
    if pos.is_checkmate() { let won = !user_to_move; return Some((won && goal == "win", if won { t("Checkmate.") } else { t("You were mated.") })); }
    let draw = if pos.is_stalemate() { Some(t("Stalemate.")) } else if pos.insufficient_material() { Some(t("Only the kings are left: a draw.")) }
        else if pos.halfmove >= 100 { Some(t("Fifty moves without a capture or a pawn move: a draw.")) } else if repetition { Some(t("The position came back three times: a draw.")) } else { None };
    if let Some(d) = draw { return Some((goal == "draw", d)); }
    if goal == "draw" && user_moves >= DRAW_MOVES { return Some((true, tv("You held the draw for {n} moves.", &[("n", &DRAW_MOVES.to_string())]))); }
    None
}

/// Progress for each position (rs.endgames.v1): id -> {tries, wins, best}
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
pub struct EgEntry { pub tries: u32, pub wins: u32, pub best: Option<u32> }
pub fn eg_record(map: &mut BTreeMap<String, EgEntry>, id: &str, success: bool, mistakes: u32) {
    let e = map.entry(id.to_string()).or_default();
    e.tries += 1;
    if success { e.wins += 1; e.best = Some(e.best.map_or(mistakes, |b| b.min(mistakes))); }
}

#[cfg(test)]
mod tests {
    #[test]
    fn repertoire_review_schedule() {
        let mut r = RepReview::default();
        let keys: Vec<String> = (0..15).map(|i| format!("w|k{i:02}")).collect();
        let now = 1_000_000.0;
        // nothing has been asked yet, so ten new positions
        let s = r.session(&keys, now);
        assert_eq!(s.len(), REP_NEW_PER_SESSION);
        r.grade(&keys[0], true, now);
        r.grade(&keys[1], false, now);
        assert_eq!(r.cards[&keys[0]].bx, 1);
        assert_eq!(r.cards[&keys[1]].wrong, 1);
        // the wrong answer is due again after ten minutes, the right one after a day
        let later = now + 700_000.0;
        let s = r.session(&keys, later);
        assert_eq!(s[0], keys[1]);
        assert!(!s.contains(&keys[0]));
        assert!(r.session(&keys, now + DAY + 1.0).contains(&keys[0]));
        r.grade(&keys[1], false, later);
        assert_eq!(r.hard(&keys), vec![keys[1].clone()]);
        assert_eq!(RepReview::key(Side::B, "8/8/8/8/8/8/8/K6k b - - 0 1"), "b|8/8/8/8/8/8/8/K6k b - -");
        let back = RepReview::load(Some(&r.to_json()));
        assert_eq!(back.cards, r.cards);
        assert!(r.next_due(&keys).is_some());
    }

    #[test]
    fn times_from_the_time_spent() {
        // ChessBase writes the time spent on a move, not the clock
        let game = |tc: &str| crate::chess::pgn::parse_game(&format!("[TimeControl \"{tc}\"]\n\n1. e4 {{[%emt 0:00:10]}} e5 {{[%emt 0:20:00]}} 2. Nf3 {{[%emt 0:01:00]}} Nc6 3. Bc4 {{[%emt 0:05:00]}} *")).unwrap();
        let of = |tc: &str| { let g = game(tc); times_of(&g, &g.mainline()) };
        let a = of("90+30");
        assert_eq!(a.tc, Some((5400.0, 30.0)), "20 minutes on one move: the 90 are minutes");
        assert_eq!(a.spent, [Some(10.0), Some(1200.0), Some(60.0), None, Some(300.0)]);
        assert_eq!(a.left, [Some(5420.0), Some(4230.0), Some(5390.0), None, Some(5120.0)]);
        assert_eq!(of("2/5400:1800").left, [Some(5390.0), Some(4200.0), Some(5330.0), None, None], "nothing is known after the first period");
        assert_eq!(of("60").left[..3], [Some(3590.0), Some(2400.0), Some(3530.0)]);
        let none = of("?");
        assert!(none.tc.is_none() && none.left.iter().all(|c| c.is_none()) && none.spent == a.spent);
        let g = game("90+30");
        let text = |i: usize| g.node(g.mainline()[i]).time_text();
        assert_eq!([text(0), text(1), text(3)], ["+0:10", "+20:00", ""]);
        let clk = crate::chess::pgn::parse_game("1. e4 {[%clk 1:30:20][%emt 0:00:10]} e5 {[%clk 1:29:00]} *").unwrap();
        assert_eq!(times_of(&clk, &clk.mainline()).left, [Some(5420.0), Some(5340.0)], "the clock goes first");
        assert_eq!(clk.node(clk.mainline()[0]).time_text(), "1:30:20");
    }

    #[test]
    fn clocks_to_move_times() {
        assert_eq!(time_control("300+3"), Some((300.0, 3.0)));
        assert_eq!(time_control("5400+30"), Some((5400.0, 30.0)));
        assert_eq!(time_control("40/7200:3600"), Some((7200.0, 0.0)));
        assert_eq!(time_control("-"), None);
        let c = [Some(298.0), Some(299.0), Some(290.0), None, Some(250.0), Some(280.0)];
        let t = move_times(&c, Some(300.0), 3.0);
        assert_eq!(t, vec![Some(5.0), Some(4.0), Some(11.0), None, Some(43.0), None]);
        assert_eq!(move_times(&c, None, 0.0)[0], None);
        assert_eq!(move_times(&[Some(100.0), Some(90.0), Some(980.0), Some(80.0)], Some(5400.0), 0.0)[2], None, "15 minutes added at move 40");
        assert_eq!(time_control_of("90+30", &[Some(5390.0)]), Some((5400.0, 30.0)));
        assert_eq!(time_control_of("180+2", &[Some(179.0)]), Some((180.0, 2.0)));
    }

    use super::*;
    #[test]
    fn ids_names_and_store() {
        // the id has a fixed format, because stored puzzles are found by it
        assert_eq!(puzzle_id("8/8/8/8/8/8/8/8 w - - 0 1", "e2e4").len() > 3, true);
        assert_eq!(puzzle_id("a b c d e f", "x"), puzzle_id("a b c d 9 9", "x"));
        assert!(name_matches("Carlsen, Magnus", &["carlsen".into()]));
        assert!(name_matches("Çağrı Öztürk", &["cagri ozturk".into()]));
        assert!(!name_matches("Nakamura, Hikaru", &["carlsen".into()]));
        assert!(name_matches("Иванов, Пётр", &["иванов".into()]), "letters other than Latin ones count");
        // the way PGN files write a name: the first name alone is somebody else
        let me = split_names("Keymer, Vincent, DrNykterstein, magnus carlsen");
        assert_eq!(me, ["Keymer, Vincent", "DrNykterstein", "magnus carlsen"]);
        for h in ["Keymer, Vincent", "Vincent Keymer", "Keymer, V.", "Keymer,V", "Keymer", "Carlsen, magnus carlsen", "drnykterstein"] { assert!(name_matches(h, &me), "{h}"); }
        for h in ["Vincent, Paul", "Tsay, Vincent", "Keymer, Anna", "Carlsen, Magnus Karl"] { assert!(!name_matches(h, &me), "{h}"); }
        assert_eq!(split_names("McShane, Luke, O'Neill, Seán"), ["McShane, Luke", "O'Neill, Seán"]);
        assert_eq!(split_names("van Foreest, Jorden"), ["van Foreest, Jorden"]);
        assert_eq!(split_names("DrNykterstein, Magnus Carlsen"), ["DrNykterstein", "Magnus Carlsen"]);
        assert_eq!(split_names("Magnus Carlsen, Ali Veli"), ["Magnus Carlsen", "Ali Veli"]);
        assert_eq!(split_names(" ali , ,ali-b"), ["ali", "ali-b"]);
        assert_eq!(sides_for("You", "rsengine", &["You".into()], true), vec![Side::W]);
        assert_eq!(sides_for("A", "B", &["You".into()], true), vec![Side::W, Side::B]);
        let rec = MoveRec { fen: "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1".into(), mover: Side::W, uci: "g2g4".into(), san: "g4".into(), loss: 0.3, best: vec!["e2e4".into(), "e7e5".into()],
            move_no: 1, ply: 1, win_before: 0.5, phase: "opening", left: None, facts: Default::default() };
        let ps = extract_puzzles(&[rec.clone()], &[("White".into(), "You".into())], &[Side::W], 1000.0);
        assert_eq!(ps.len(), 1);
        let mut st = PuzzleStore::default();
        assert_eq!(st.add(ps.clone()), 1);
        assert_eq!(st.add(ps), 0);
        let json = st.to_json();
        let back = PuzzleStore::from_json(Some(&json));
        assert_eq!(back.items.len(), 1);
        assert!(json.contains("\"box\":0") && json.contains("\"moveNo\":1"));
        let id = back.items[0].id.clone();
        st.grade(&id, true, 2000.0);
        assert_eq!(st.items[0].bx, 1);
        assert_eq!(st.stats(2000.0).due, 0);
        assert_eq!(st.next(2000.0 + 2.0 * DAY, None).map(|p| p.id), Some(id));
    }
    #[test]
    fn report_set_and_endgames() {
        let mut r = ErrorReport::default();
        let rec = MoveRec { fen: String::new(), mover: Side::W, uci: "a".into(), san: "a3".into(), loss: 0.25, best: vec![], move_no: 20, ply: 39, win_before: 0.5, phase: "middlegame", left: Some(30.0), facts: Default::default() };
        r.add_game("Me", "You", Some(("B90".into(), "Sicilian".into())), Some(80.0), 1, &[rec]);
        assert_eq!(r.total.blunder, 1);
        assert_eq!(r.get("time", "short").moves, 1);
        assert_eq!(r.worst().len(), 1);
        let row: Vec<String> = ["item", "00sHx", "q3k1nr/1pp1nQpp/3p4/1P2p3/4P3/B1PP1b2/B5PP/5K2 b k - 0 17", "e8d7 a2e6 d7d8 f7f8", "1760", "mate,mateIn2,middlegame,short", "90", "500"].iter().map(|s| s.to_string()).collect();
        let pr = parse_pick_row(&row).unwrap();
        let p = to_train_puzzle(&pr);
        assert_eq!((p.side.as_str(), p.first.as_str(), p.line.len(), p.plies), ("w", "e8d7", 3, 2));
        assert_eq!(rating_window(1500, "harder", 0), (1700, 1900));
        assert_eq!(rating_window(1500, "easiest", 2), (500, 1300));
        assert_eq!(rating_window(800, "easiest", 2), (0, 800));
        assert_eq!(rating_window(300, "easiest", 0), (300, 500));
        assert_eq!(rating_window(1500, "nonsense", 1), (1300, 1700));
        assert_eq!(theme_label("queensideAttack"), "Queenside attack");
        assert_eq!(theme_label("someNewTheme"), "Some new theme");
        let pb = parse_probe(&["win".into(), "e2e4".into(), "5".into(), "".into()]).unwrap();
        assert!(judge_move("draw", &Probe { result: "draw".into(), best: None, dtz: 0, keep: vec![] }));
        assert!(!judge_move("win", &Probe { result: "draw".into(), best: None, dtz: 0, keep: vec![] }));
        assert_eq!(pb.best.as_deref(), Some("e2e4"));
        assert!(parse_probe(&["none".into()]).is_none());
        let pos = Position::from_fen("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", false).unwrap();
        assert_eq!(finished("win", &pos, Side::W, 3, false).map(|x| x.0), Some(false)); // stalemate
        let mut m = BTreeMap::new();
        eg_record(&mut m, "kqk", true, 2);
        eg_record(&mut m, "kqk", true, 1);
        assert_eq!((m["kqk"].tries, m["kqk"].wins, m["kqk"].best), (2, 2, Some(1)));
    }
    #[test]
    fn puzzle_worth() {
        let rec = |wb: f64, loss: f64| MoveRec { fen: String::new(), mover: Side::W, uci: "e2e4".into(), san: "e4".into(), loss, best: vec!["d2d4".into()], move_no: 20, ply: 39, win_before: wb, phase: "middlegame", left: None, facts: Default::default() };
        assert!(!worth_a_puzzle(&rec(0.5, 0.25)));  // from equal to slightly worse: left out
        assert!(worth_a_puzzle(&rec(0.8, 0.25)));   // a win thrown away
        assert!(worth_a_puzzle(&rec(0.5, 0.35)));   // equal, then lost: there was a saving move
        assert!(!worth_a_puzzle(&rec(0.3, 0.2)));   // already worse, then lost
        let hs = vec![];
        assert_eq!(extract_puzzles(&[rec(0.5, 0.25), rec(0.8, 0.25)], &hs, &[Side::W], 0.0).len(), 1);
        assert!(moment_puzzle(&rec(0.5, 0.25), &hs, 0.0).is_some()); // the user asked for it with Retry, so there is no
                                                                     // filter
    }
    #[test]
    fn mined_row_to_puzzle() {
        let f: Vec<String> = ["puzzle", "AbCdE", "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 1 30", "g7g6 d1d8 g8g7 d8d7", "1020", "short endgame", "A, B", "C, D", "Cup", "2024.05.01", "30"].iter().map(|x| x.to_string()).collect();
        let p = parse_mined_row(&f, 5.0).unwrap();
        assert_eq!((p.line.len(), p.user_plies(), p.move_no), (3, 2, 30));
        assert_eq!(p.side(), Side::W);
        assert!(!needs_check(&p), "found by a search: no second check");
        assert_eq!(p.id, puzzle_id(&p.fen, "d1d8"));
        assert!(parse_mined_row(&f[..9], 0.0).is_none());
    }
    #[test]
    fn glicko_set_state() {
        // an old Elo rating is taken over with a deviation of 150; a new player starts at 1500 / 350
        let old = SetState::load(Some(r#"{"rating":1720,"games":40,"wins":25,"level":"harder","seed":7}"#));
        assert_eq!((old.glicko, old.rd, old.vol, old.rating), (1720.0, MIGRATED_RD, START_VOL, 1720));
        let new = SetState::load(None);
        assert_eq!((new.glicko, new.rd), (1500.0, START_RD));
        assert!(new.provisional() && !SetState { rd: 90.0, ..old.clone() }.provisional());
        let back: SetState = serde_json::from_str(&serde_json::to_string(&old).unwrap()).unwrap();
        assert_eq!(SetState::load(Some(&serde_json::to_string(&back).unwrap())), back);
        // a name of a level that no longer exists becomes "normal"
        assert_eq!(SetState::load(Some(r#"{"level":"impossible"}"#)).level, "normal");
        assert_eq!(old.glicko_args(1800, true), vec!["1720.00", "150.00", "0.060000", "1800", "80", "1"]);
        assert_eq!(parse_glicko(&["1734.51".into(), "142.10".into(), "0.059990".into()]), Some((1734.51, 142.10, 0.05999)));
        assert_eq!(parse_glicko(&["x".into()]), None);
        // weight 1 takes the result of Glicko-2 as it is; 0.2 moves a fifth of the way
        let mut s = old.clone();
        assert_eq!(s.apply_glicko((1740.0, 140.0, 0.06), 1.0), 20);
        let mut s2 = old.clone();
        assert_eq!(s2.apply_glicko((1740.0, 140.0, 0.06), 0.2), 4);
        assert!((s2.rd - 148.0).abs() < 1e-9);
        s.count(true); s.count(false);
        assert_eq!((s.games, s.wins, s.streak), (42, 26, 0));
        // weights as in lila: no theme, an obvious one, mate, hinting, not hinting, and the smaller one of two
        assert_eq!(theme_weight(&[], true), 1.0);
        assert_eq!(theme_weight(&["mateIn1"], true), 0.1);
        assert_eq!(theme_weight(&["backRankMate"], false), 0.4);
        assert_eq!(theme_weight(&["fork"], true), 0.2);
        assert_eq!(theme_weight(&["fork"], false), 0.7);
        assert_eq!(theme_weight(&["rookEndgame"], true), 0.7);
        assert_eq!(theme_weight(&["rookEndgame", "fork"], false), 0.7);
        assert_eq!(theme_weight(&["rookEndgame", ""], false), 0.8);
        // themes for pzpick: none, one ("any"), two ("all")
        let mut t = SetState::default();
        assert_eq!(t.pick_themes(), ("-".to_string(), false));
        t.theme = "fork".into();
        assert_eq!(t.pick_themes(), ("fork".to_string(), false));
        t.theme2 = "endgame".into();
        assert_eq!(t.pick_themes(), ("fork,endgame".to_string(), true));
    }

    #[test]
    fn openings() {
        let row = |s: &str| s.split('\t').map(String::from).collect::<Vec<_>>();
        // a row of today's rsengine, one of an older rsengine, and one whose last fields are not what they should be
        let new = parse_pick_row(&row("item\tXUEDS\tr1b1kb1r/1p1p2pp/p3pqn1/7Q/7P/2NB4/PP3PP1/R1B2RK1 b kq - 0 15\tf6h4 d3g6\t1477\tfork\t82\t287\tSicilian_Defense_Old_Sicilian\t1Y0zDy7A")).unwrap();
        assert_eq!((new.opening.as_str(), new.game.as_str()), ("Sicilian_Defense_Old_Sicilian", "1Y0zDy7A"));
        let old = parse_pick_row(&row("item\tXUEDS\tr1b1kb1r/1p1p2pp/p3pqn1/7Q/7P/2NB4/PP3PP1/R1B2RK1 b kq - 0 15\tf6h4 d3g6\t1477\tfork\t82\t287")).unwrap();
        assert!(old.opening.is_empty() && old.game.is_empty());
        let odd = parse_pick_row(&row("item\tXUEDS\tr1b1kb1r/1p1p2pp/p3pqn1/7Q/7P/2NB4/PP3PP1/R1B2RK1 b kq - 0 15\tf6h4 d3g6\t1477\tfork\t82\t287\tBad Name\thttps://x")).unwrap();
        assert!(odd.opening.is_empty() && odd.game.is_empty());
        let p = to_train_puzzle(&new);
        assert_eq!((p.opening.as_str(), p.game.as_str()), ("Sicilian_Defense_Old_Sicilian", "1Y0zDy7A"));

        // The Lichess file gives its first puzzle the link https://lichess.org/game/787zsVup/black#48 for this
        // position: Black is to move at move 24, so 47 plies were played and the opponent's move is the 48th. That
        // link is turned to the side of the opponent; rsBase turns it to the solver, here White.
        assert_eq!(game_link("787zsVup", "r6k/pp2r2p/4Rp1Q/3p4/8/1N1P2R1/PqP2bPP/7K b - - 0 24").as_deref(), Some("https://lichess.org/787zsVup#48"));
        assert_eq!(game_link("F8M8OS71", "5rk1/1p3ppp/pq3b2/8/8/1P1Q1N2/P4PPP/3R2K1 w - - 2 27").as_deref(), Some("https://lichess.org/F8M8OS71/black#53"));
        assert_eq!(game_link("", "5rk1/1p3ppp/pq3b2/8/8/1P1Q1N2/P4PPP/3R2K1 w - - 2 27"), None);
        assert_eq!(game_link("abc/..%2f", "5rk1/1p3ppp/pq3b2/8/8/1P1Q1N2/P4PPP/3R2K1 w - - 2 27"), None);
        assert_eq!(game_link("F8M8OS71", "not a fen"), None);

        let ops: Vec<(String, u64, String)> = [("Sicilian_Defense", 30, ""), ("Sicilian_Defense_Najdorf_Variation", 10, "Sicilian_Defense"), ("Sicilian_Defense_Alapin_Variation", 5, "Sicilian_Defense"),
            ("Caro-Kann_Defense", 27, ""), ("Italian_Game", 29, ""), ("Italian_Game_Classical_Variation", 0, "Italian_Game"), ("Amsterdam_Attack", 19, "")].iter().map(|o| (o.0.to_string(), o.1, o.2.to_string())).collect();
        let fam: Vec<String> = opening_options(&ops).into_iter().map(|o| o.2).collect();
        assert_eq!(fam, ["Caro-Kann Defense", "Italian Game", "Sicilian Defense"]);
        let var: Vec<String> = variation_options(&ops, "Sicilian_Defense").into_iter().map(|o| o.2).collect();
        assert_eq!(var, ["Alapin Variation", "Najdorf Variation"]);
        assert!(variation_options(&ops, "Italian_Game").is_empty() && variation_options(&ops, "").is_empty());
        assert_eq!(opening_title("Sicilian_Defense_Najdorf_Variation", &ops), "Sicilian Defense: Najdorf Variation");
        assert_eq!(opening_title("Caro-Kann_Defense", &ops), "Caro-Kann Defense");
        assert_eq!(opening_title("Kings_Gambit", &ops), "Kings Gambit");

        // what goes to pzpick: the variation, else the family, and nothing for a name that the open set lacks
        let mut st = SetState::default();
        assert_eq!(st.pick_opening(&ops), None);
        st.opening = "Sicilian_Defense".into();
        assert_eq!(st.pick_opening(&ops).as_deref(), Some("Sicilian_Defense"));
        st.variation = "Sicilian_Defense_Najdorf_Variation".into();
        assert_eq!(st.pick_opening(&ops).as_deref(), Some("Sicilian_Defense_Najdorf_Variation"));
        st.variation = "Italian_Game_Classical_Variation".into();
        assert_eq!(st.pick_opening(&ops).as_deref(), Some("Sicilian_Defense"));
        st.opening = "Kings_Gambit".into();
        assert_eq!(st.pick_opening(&ops), None);
        st.opening = "Amsterdam_Attack".into();
        assert_eq!(st.pick_opening(&ops), None, "a family under 20 puzzles is not in the menu");
        assert_eq!(st.pick_opening(&[]), None);
        // a stored state with a broken name loses it, and a variation without a family goes too
        let bad = SetState::load(Some(r#"{"opening":"a b","variation":"Sicilian_Defense_Najdorf_Variation"}"#));
        assert!(bad.opening.is_empty() && bad.variation.is_empty());
        let kept = SetState::load(Some(r#"{"opening":"Sicilian_Defense","variation":"Sicilian_Defense_Najdorf_Variation"}"#));
        assert_eq!((kept.opening.as_str(), kept.variation.as_str()), ("Sicilian_Defense", "Sicilian_Defense_Najdorf_Variation"));
    }

    #[test]
    #[ignore]
    fn print_endgame_variants() {
        let mut rng = Rng::new(777);
        for d in ENDGAMES.iter() { for _ in 0..20 { if let Some(f) = eg_variant(d, &mut rng, d.fen) { println!("VAR\t{}\t{}", d.id, f); } } }
    }

    #[test]
    fn the_tables_try_to_win_a_drawn_ending() {
        // King and pawn against king. Few answers that hold are harder, and a pawn that is given away ends the exercise.
        let ease = |fen: &str, u: &str, answers: &[&str], seen| { let p = Position::from_fen(fen, false).unwrap(); let q = p.apply(&p.move_from_uci(u).unwrap()); let a: Vec<String> = answers.iter().map(|x| x.to_string()).collect(); draw_try_ease(&p, &q, &a, seen) };
        let fen = "8/4k3/8/3KP3/8/8/8/8 w - - 0 1";
        let king = ease(fen, "d5c5", &["e7e6", "e7d7", "e7e8"], 0);
        assert!(ease(fen, "e5e6", &["e7e8"], 0) < ease(fen, "e5e6", &["e7e8", "e7f6"], 0));
        assert!(ease("8/3k4/8/4P3/8/8/1K6/8 w - - 0 1", "e5e6", &["d7e6"], 0) > 4.0, "the pawn is given away");
        assert!(ease(fen, "d5c5", &["e7e6", "e7d7", "e7e8"], 1) > king, "a new position is preferred");
        let p = parse_probe(&["draw".to_string(), "d5c5".into(), "0".into(), "d5c5,e5e6".into()]).unwrap();
        assert_eq!(p.keep, ["d5c5", "e5e6"]);
    }

    #[test]
    fn dates() {
        assert_eq!(date_of_days(0), "1970-01-01");
        assert_eq!(date_of_days(20_435), "2025-12-13");
        assert_eq!(date_of_days(20_800), "2026-12-13");
        assert_eq!(date_of_days(11_016), "2000-02-29");
        assert_eq!(daily_seed("2026-12-13"), 20_261_213);
    }

    #[test]
    fn endgame_variants() {
        let mut rng = Rng::new(12345);
        for d in ENDGAMES.iter() {
            let mut seen = std::collections::HashSet::new();
            for _ in 0..12 {
                let f = eg_variant(d, &mut rng, d.fen).expect(d.id);
                assert!(Position::from_fen(&f, false).is_ok(), "{f}");
                assert_ne!(f.split(' ').next(), d.fen.split(' ').next());
                assert_eq!(f.split(' ').nth(1), d.fen.split(' ').nth(1), "side to move kept: {f}");
                let n = |x: &str| x.split(' ').next().unwrap().chars().filter(|c| c.is_ascii_alphabetic()).count();
                assert_eq!(n(&f), n(d.fen));
                seen.insert(f);
            }
            assert!(seen.len() >= 3, "{}: only {} different positions", d.id, seen.len());
        }
    }

    #[test]
    fn time_of_both_sides() {
        let m = |white, spent, left, error| Timed { white, spent: Some(spent), left: Some(left), error };
        let u = time_use(&[m(true, 10.0, 290.0, false), m(false, 1.0, 299.0, true), m(true, 200.0, 90.0, false), m(false, 1.5, 297.5, false), m(true, 40.0, 50.0, true)], Some((300.0, 0.0)));
        assert_eq!((u.used, u.longest), ([250.0, 2.5], [Some((2, 200.0)), Some((3, 1.5))]));
        assert_eq!((u.fast, u.short), ([(0, 0), (2, 1)], [(1, 1), (0, 0)]));
        assert_eq!([short_of_time(None), short_of_time(Some(60.0)), short_of_time(Some(180.0)), short_of_time(Some(5400.0))], [60.0, 20.0, 60.0, 300.0]);
        assert_eq!(time_use(&[], None), TimeUse::default());
    }

    #[test]
    fn puzzle_history() {
        let a = |id: &str, won: bool, pr: u32, after: i32, themes: &[&str]| Attempt { id: id.into(), t: 1.0, won, secs: if won { 10.0 } else { 30.0 }, before: after, after, pr, themes: themes.iter().map(|x| x.to_string()).collect(), mode: "rated".into() };
        // a line written and read back, a broken line, an empty one, and one from a later version with more fields
        let one = a("abc12", true, 1500, 1510, &["fork", "short"]);
        let text = format!("{}\n{{\"id\":\"x\",\"t\":\n\n{}\n", one.to_line(), r#"{"id":"zz9","t":5,"won":false,"pr":1400,"mode":"rated","new_field":1}"#);
        let h = parse_history(&text);
        assert_eq!(h.len(), 2);
        assert_eq!(h[0], one);
        assert_eq!(h[1].id, "zz9");
        assert!(h[1].themes.is_empty());
        // 20 forks at 1600 with 5 solved and 15 missed: 1600 + 400 * (5 - 15) / 20 = 1400; 20 pins at 1500, all
        // solved: 1900
        let mut v = vec![];
        for i in 0..20 { v.push(a(&format!("f{i}"), i < 5, 1600, 1500 + i, &["fork", "middlegame"])); }
        for i in 0..20 { v.push(a(&format!("p{i}"), true, 1500, 1520 + i, &["pin", "middlegame"])); }
        v.push(a("u1", false, 1500, 1540, &["skewer"]));
        // a retry does not count
        let mut r = a("r1", false, 900, 1540, &["pin"]); r.mode = "retry".into(); v.push(r);
        let s = summarize(&v);
        assert_eq!((s.n, s.wins), (41, 25));
        assert_eq!(s.curve.len(), 41);
        assert_eq!(s.median_secs, Some(10.0));
        let fork = s.themes.iter().find(|x| x.key == "fork").unwrap();
        assert_eq!((fork.n, fork.wins, fork.perf), (20, 5, 1400));
        assert_eq!(s.themes.iter().find(|x| x.key == "pin").unwrap().perf, 1900);
        // the themes about length are not listed; middlegame (40) comes first
        assert!(s.themes.iter().all(|x| x.key != "short"));
        assert_eq!(s.themes[0].key, "middlegame");
        // weakest first: fork, then middlegame (1550 + 400 * 10 / 40 = 1650), then pin; skewer has too few attempts
        let w: Vec<&str> = s.weakest.iter().map(|x| x.key.as_str()).collect();
        assert_eq!(w, ["fork", "middlegame", "pin"]);
        assert_eq!(performance(1500.0 * 3.0, 3, 0), 1100);
        assert_eq!(performance(0.0, 0, 0), 0);
        assert_eq!(thin_curve(&[1, 2, 3], 5), vec![1, 2, 3]);
        let c = thin_curve(&(0..1000).collect::<Vec<i32>>(), 10);
        assert_eq!((c.len(), c[0], c[9]), (10, 0, 999));
    }
}

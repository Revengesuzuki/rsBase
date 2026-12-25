// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Amateur games for the opening tree: reads the beginning of a monthly file of rated games from Lichess and keeps
//! the games in which both players are in the rating range the user chose. A whole monthly file has about 30 GB, so
//! curl writes to a pipe, the data are unpacked and filtered while they arrive, and the download ends as soon as
//! there are enough games. Runs on a background thread and only when the user asked for it.
//!
//! One address is used, and nothing is sent but the request itself:
//!   https://database.lichess.org/standard/lichess_db_standard_rated_<year>-<month>.pgn.zst
//! Lichess releases these files under CC0.

use std::fs::File;
use std::io::{BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};

use crate::pzfetch::{curl_cmd, unzstd, Unzstd};

/// The most that is read of a file. A narrow range far from the middle has few games and would go on for hours.
pub const MAX_READ: u64 = 2 << 30;
/// When the download ends early (the limit, a lost connection, `enough`), this many games are still worth keeping.
pub const WORTH_KEEPING: u32 = 1000;
/// Shorter games say nothing about an opening.
const MIN_PLIES: usize = 10;
/// A game that changes a rating by more than this comes from a player who is new to the speed. New players start at
/// 1500 whatever they play like, so their games would blur every range around the middle.
const UNSETTLED: u32 = 30;
/// The moves of one game with clock times and evaluations stay far below this.
const MAX_LINE: usize = 1 << 20;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Choice { pub from: u32, pub to: u32, pub blitz: bool, pub slow: bool, pub games: u32 }

/// The games on disk: what was asked for, the month they are from and how many there are
#[derive(Clone, Debug, PartialEq)]
pub struct Have { pub path: PathBuf, pub choice: Choice, pub month: String }

#[derive(Clone, Debug, PartialEq)]
pub enum Stage {
    /// month, compressed bytes read, games kept
    Reading(String, u64, u32),
    Ready(Have),
    Failed(String),
    Cancelled,
}

pub struct AmFetch { stage: Arc<Mutex<Stage>>, cancel: Arc<AtomicBool>, child: Arc<Mutex<Option<Child>>> }

impl AmFetch {
    pub fn stage(&self) -> Stage { self.stage.lock().map(|s| s.clone()).unwrap_or(Stage::Failed("internal error".into())) }

    /// Stops curl as well, so that a stalled connection does not hold the thread.
    pub fn cancel(&self) {
        self.cancel.store(true, Ordering::Relaxed);
        self.enough();
    }

    /// Ends the download with the games found so far. There must be WORTH_KEEPING of them.
    pub fn enough(&self) { if let Ok(mut c) = self.child.lock() { if let Some(c) = c.as_mut() { let _ = c.kill(); } } }

    /// Writes the games into a new file in `dir`. `now_ms`: the time in milliseconds since 1970.
    pub fn start(dir: PathBuf, choice: Choice, now_ms: i64, wake: impl Fn() + Send + 'static) -> AmFetch {
        let f = AmFetch { stage: Arc::new(Mutex::new(Stage::Reading(String::new(), 0, 0))), cancel: Arc::default(), child: Arc::default() };
        let (st, cancel, child) = (f.stage.clone(), f.cancel.clone(), f.child.clone());
        std::thread::spawn(move || {
            let end = match run(&dir, choice, now_ms, &st, &cancel, &child) {
                _ if cancel.load(Ordering::Relaxed) => Stage::Cancelled,
                Ok(h) => Stage::Ready(h),
                Err(e) => Stage::Failed(e),
            };
            if let Ok(mut s) = st.lock() { *s = end; }
            wake();
        });
        f
    }
}

/// The last two months that are over. The file of a month appears in the first days of the next one.
pub fn months(now_ms: i64) -> [String; 2] {
    let (mut y, mut m, _) = crate::tdfetch::ymd(now_ms);
    [0; 2].map(|_| { if m == 1 { y -= 1; m = 12; } else { m -= 1; } format!("{y:04}-{m:02}") })
}

pub fn url(month: &str) -> String { format!("https://database.lichess.org/standard/lichess_db_standard_rated_{month}.pgn.zst") }

fn run(dir: &Path, choice: Choice, now_ms: i64, st: &Arc<Mutex<Stage>>, cancel: &AtomicBool, slot: &Mutex<Option<Child>>) -> Result<Have, String> {
    let io = |e: std::io::Error| format!("Could not write the games: {e}");
    std::fs::create_dir_all(dir).map_err(io)?;
    let part = dir.join("download.part");
    for month in months(now_ms) {
        let show = |bytes: u64, games: u32| if let Ok(mut s) = st.lock() { *s = Stage::Reading(month.clone(), bytes, games); };
        show(0, 0);
        let mut child = curl_cmd()
            .args(["-sS", "-L", "--fail", "--proto", "=https", "--proto-redir", "=https", "--connect-timeout", "30", "--speed-limit", "1", "--speed-time", "60", "-A", crate::online::USER_AGENT])
            .arg(url(&month)).stdout(Stdio::piped()).stderr(Stdio::piped())
            .spawn().map_err(|_| "curl was not found. It normally ships with Windows 10/11, macOS and Linux.".to_string())?;
        let (out, err) = (child.stdout.take(), child.stderr.take());
        if let Ok(mut s) = slot.lock() { *s = Some(child); }
        // pressed between the start of curl and the line above
        if cancel.load(Ordering::Relaxed) { if let Ok(mut s) = slot.lock() { if let Some(c) = s.as_mut() { let _ = c.kill(); } } }
        let mut picker = Picker::new(choice, BufWriter::with_capacity(1 << 20, File::create(&part).map_err(io)?));
        let read = std::cell::Cell::new(0u64);
        picker.on_game = Some(Box::new(|n| if n % 50 == 0 { show(read.get(), n) }));
        let mut input = BufReader::with_capacity(1 << 18, Counting { inner: out.unwrap(), read: &read, cancel });
        let r = unzstd(&mut input, &mut picker);
        if r.is_ok() { picker.end(); }
        let (kept, full, written) = (picker.kept, picker.full(), picker.finish());
        drop(input);
        let child = slot.lock().ok().and_then(|mut s| s.take());
        if let Some(mut c) = child { if r.is_err() { let _ = c.kill(); } let _ = c.wait(); }
        let mut text = String::new();
        if let Some(mut e) = err { let _ = e.read_to_string(&mut text); }
        if cancel.load(Ordering::Relaxed) { let _ = std::fs::remove_file(&part); return Err("cancelled".into()); }
        if let Err(e) = written { let _ = std::fs::remove_file(&part); return Err(io(e)); }
        if full || kept >= WORTH_KEEPING {
            let path = free_name(dir, &choice, &month);
            std::fs::rename(&part, &path).map_err(io)?;
            return Ok(Have { path, choice: Choice { games: kept, ..choice }, month });
        }
        let _ = std::fs::remove_file(&part);
        if crate::online::answered(&text, 404) { continue; }
        return Err(if crate::online::refused(&text) { crate::online::REFUSED.into() }
            else if crate::online::no_connection(&text) { "No internet connection, or Lichess cannot be reached".into() }
            else if !text.trim().is_empty() { format!("Download failed: {}", text.trim()) }
            else if r.is_ok() || read.get() >= MAX_READ { "There are too few games in this rating range. Choose a wider one.".into() }
            else { match r { Err(Unzstd::NotZstd(e) | Unzstd::Damaged(e)) => format!("The downloaded file is damaged: {e}"), Ok(_) => unreachable!() } });
    }
    Err("Lichess has not published the games of the last two months yet".into())
}

/// A name that is not taken: the file of an earlier download can still be open in the database view.
fn free_name(dir: &Path, c: &Choice, month: &str) -> PathBuf {
    let base = format!("Lichess {}-{} {month}", c.from, c.to);
    (1..).map(|i| dir.join(if i == 1 { format!("{base}.pgn") } else { format!("{base} ({i}).pgn") })).find(|p| !p.exists()).unwrap()
}

// ---- what is on disk ----

const NOTE: &str = "current.json";

/// Notes which file the opening tree reads, and removes those of earlier downloads except `busy`.
pub fn remember(h: &Have, busy: &str) -> std::io::Result<()> {
    let Some(dir) = h.path.parent() else { return Ok(()) };
    let c = &h.choice;
    let name = h.path.file_name().unwrap_or_default().to_string_lossy().to_string();
    let v = serde_json::json!({ "file": name, "month": h.month, "from": c.from, "to": c.to, "blitz": c.blitz, "slow": c.slow, "games": c.games });
    let tmp = dir.join("current.json.tmp");
    std::fs::write(&tmp, v.to_string())?;
    std::fs::rename(&tmp, dir.join(NOTE))?;
    for e in std::fs::read_dir(dir)?.flatten() {
        let p = e.path();
        let s = p.to_string_lossy().to_string();
        let keep = s.starts_with(&*h.path.to_string_lossy()) || (!busy.is_empty() && s.starts_with(busy)) || p.ends_with(NOTE);
        if !keep && e.file_name().to_string_lossy().starts_with("Lichess ") { let _ = std::fs::remove_file(p); }
    }
    Ok(())
}

pub fn on_disk(dir: &Path) -> Option<Have> {
    let v: serde_json::Value = serde_json::from_str(&std::fs::read_to_string(dir.join(NOTE)).ok()?).ok()?;
    let n = |k: &str| v[k].as_u64().and_then(|x| u32::try_from(x).ok());
    let file = v["file"].as_str().filter(|f| !f.contains(['/', '\\']))?;
    let path = dir.join(file);
    if !path.is_file() { return None; }
    Some(Have { path, month: v["month"].as_str()?.to_string(), choice: Choice { from: n("from")?, to: n("to")?, blitz: v["blitz"].as_bool()?, slow: v["slow"].as_bool()?, games: n("games")? } })
}

// ---- the filter ----

struct Counting<'a, R: Read> { inner: R, read: &'a std::cell::Cell<u64>, cancel: &'a AtomicBool }

impl<R: Read> Read for Counting<'_, R> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        if self.cancel.load(Ordering::Relaxed) { return Err(std::io::Error::other("cancelled")); }
        if self.read.get() >= MAX_READ { return Err(std::io::Error::other("the limit is reached")); }
        let n = self.inner.read(buf)?;
        self.read.set(self.read.get() + n as u64);
        Ok(n)
    }
}

/// The tags that are kept. The addresses of the games stay, so that a game can be looked up.
const TAGS: [&str; 11] = ["Event", "Site", "Date", "Round", "White", "Black", "Result", "WhiteElo", "BlackElo", "ECO", "TimeControl"];

/// Takes the unpacked file piece by piece and writes the games that fit. Ends with an error once there are enough.
pub struct Picker<'a, W: Write> {
    choice: Choice,
    out: W,
    line: Vec<u8>,
    tags: Vec<(String, String)>,
    moves: String,
    pub kept: u32,
    failed: Option<std::io::Error>,
    on_game: Option<Box<dyn FnMut(u32) + 'a>>,
}

impl<'a, W: Write> Picker<'a, W> {
    pub fn new(choice: Choice, out: W) -> Self { Picker { choice, out, line: vec![], tags: vec![], moves: String::new(), kept: 0, failed: None, on_game: None } }
    pub fn full(&self) -> bool { self.kept >= self.choice.games }

    fn tag(&self, k: &str) -> &str { self.tags.iter().find(|t| t.0 == k).map_or("", |t| &t.1) }

    fn fits(&self) -> bool {
        let c = &self.choice;
        let elo = |k: &str| self.tag(k).parse::<u32>().is_ok_and(|e| (c.from..=c.to).contains(&e));
        let settled = |k: &str| self.tag(k).trim_start_matches(['+', '-']).parse::<u32>().map_or(true, |d| d <= UNSETTLED);
        // "Rated Blitz game", "Rated Blitz tournament https://…"
        let speed = self.tag("Event").split(' ').nth(1).unwrap_or("").to_ascii_lowercase();
        let speed_ok = match speed.as_str() { "blitz" => c.blitz, "rapid" | "classical" => c.slow, _ => false };
        speed_ok && elo("WhiteElo") && elo("BlackElo")
            && settled("WhiteRatingDiff") && settled("BlackRatingDiff")
            && matches!(self.tag("Result"), "1-0" | "0-1" | "1/2-1/2")
            && self.tag("WhiteTitle") != "BOT" && self.tag("BlackTitle") != "BOT"
            && !matches!(self.tag("Termination"), "Abandoned" | "Rules infraction")
    }

    /// A game is complete: writes it if it fits.
    fn game(&mut self) {
        let done = !self.moves.is_empty();
        if done && !self.full() && self.fits() {
            let (text, plies) = plain_moves(&self.moves);
            if plies >= MIN_PLIES {
                let mut s = String::with_capacity(text.len() + 400);
                for k in TAGS {
                    let mut v = self.tag(k);
                    if k == "Event" { v = v.split(" http").next().unwrap_or(v); }
                    // older files have the date only here
                    if k == "Date" && v.is_empty() { v = self.tag("UTCDate"); }
                    if !v.is_empty() { s.push_str(&format!("[{k} \"{v}\"]\n")); }
                }
                s.push_str(&format!("\n{text}\n\n"));
                match self.out.write_all(s.as_bytes()) {
                    Ok(()) => { self.kept += 1; let n = self.kept; if let Some(f) = &mut self.on_game { f(n); } }
                    Err(e) => self.failed = Some(e),
                }
            }
        }
        if done { self.tags.clear(); self.moves.clear(); }
    }

    fn take_line(&mut self, raw: &[u8]) {
        let l = String::from_utf8_lossy(raw);
        let l = l.trim_end();
        if l.is_empty() { self.game(); return; }
        if self.moves.is_empty() && l.starts_with('[') {
            if let Some((k, v)) = l[1..].split_once(" \"") { self.tags.push((k.to_string(), v.strip_suffix("\"]").unwrap_or(v).to_string())); }
            return;
        }
        if !self.moves.is_empty() { self.moves.push(' '); }
        self.moves.push_str(l);
    }

    /// The end of the file, where the last game has no empty line after it
    fn end(&mut self) {
        let l = std::mem::take(&mut self.line);
        if !l.is_empty() { self.take_line(&l); }
        self.game();
    }

    /// What went wrong with the output, if anything did
    fn finish(mut self) -> std::io::Result<()> { match self.failed.take() { Some(e) => Err(e), None => self.out.flush() } }
}

impl<W: Write> Write for Picker<'_, W> {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        let mut rest = buf;
        while let Some(i) = rest.iter().position(|b| *b == b'\n') {
            if self.line.is_empty() { self.take_line(&rest[..i]); } else {
                let mut l = std::mem::take(&mut self.line);
                l.extend_from_slice(&rest[..i]);
                self.take_line(&l);
            }
            rest = &rest[i + 1..];
            if self.full() || self.failed.is_some() { return Err(std::io::Error::other("enough")); }
        }
        if self.line.len() + rest.len() > MAX_LINE { return Err(std::io::Error::other("a line is too long")); }
        self.line.extend_from_slice(rest);
        Ok(buf.len())
    }
    fn flush(&mut self) -> std::io::Result<()> { Ok(()) }
}

/// The moves without comments, marks and the move numbers of Black, in lines of up to 80 characters, and the number
/// of half-moves
fn plain_moves(s: &str) -> (String, usize) {
    let mut out = String::with_capacity(s.len() / 3);
    let (mut col, mut plies) = (0, 0);
    let mut rest = s;
    loop {
        rest = rest.trim_start();
        if rest.starts_with('{') { match rest.find('}') { Some(i) => { rest = &rest[i + 1..]; continue; } None => break } }
        let end = rest.find([' ', '{']).unwrap_or(rest.len());
        let word = &rest[..end];
        if word.is_empty() { break; }
        rest = &rest[end..];
        if word.starts_with('$') || word.ends_with("...") { continue; }
        let word = word.trim_end_matches(['!', '?']);
        if !word.starts_with(|c: char| c.is_ascii_digit()) { plies += 1; }
        if col + word.len() + 1 > 80 { out.push('\n'); col = 0; } else if col > 0 { out.push(' '); col += 1; }
        out.push_str(word);
        col += word.len();
    }
    (out, plies)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn game(event: &str, we: &str, be: &str, more: &str, moves: &str) -> String {
        format!("[Event \"{event}\"]\n[Site \"https://lichess.org/abcdefgh\"]\n[Date \"2026.11.01\"]\n[Round \"-\"]\n[White \"a\"]\n[Black \"b\"]\n[Result \"1-0\"]\n[UTCDate \"2026.11.01\"]\n[WhiteElo \"{we}\"]\n[BlackElo \"{be}\"]\n{more}[ECO \"C50\"]\n[TimeControl \"180+0\"]\n[Termination \"Normal\"]\n\n{moves}\n\n")
    }
    const LONG: &str = "1. e4 { [%eval 0.17] [%clk 0:03:00] } 1... e5 { [%clk 0:03:00] } 2. Nf3?! { [%clk 0:02:59] } 2... Nc6 3. Bc4 $1 Bc5 4. O-O Nf6 5. d3 d6 1-0";
    const C: Choice = Choice { from: 1400, to: 1800, blitz: true, slow: false, games: 100 };

    fn pick(c: Choice, text: &str, piece: usize) -> (String, u32, bool) {
        let mut out = vec![];
        let mut p = Picker::new(c, &mut out);
        let mut cut = false;
        for b in text.as_bytes().chunks(piece) { if p.write_all(b).is_err() { cut = true; break; } }
        if !cut { p.end(); }
        let kept = p.kept;
        p.finish().unwrap();
        (String::from_utf8(out).unwrap(), kept, cut)
    }

    #[test]
    fn only_games_that_fit() {
        let text = [
            game("Rated Blitz tournament https://lichess.org/tournament/x", "1400", "1800", "", LONG),
            game("Rated Blitz game", "1399", "1500", "", LONG),
            game("Rated Blitz game", "1500", "?", "", LONG),
            game("Rated Bullet game", "1500", "1500", "", LONG),
            game("Rated Rapid game", "1500", "1500", "", LONG),
            game("Rated Blitz game", "1500", "1500", "[WhiteTitle \"BOT\"]\n", LONG),
            game("Rated Blitz game", "1500", "1500", "", "1. e4 e5 1-0"),
            game("Rated Blitz game", "1500", "1600", "[WhiteRatingDiff \"+172\"]\n[BlackRatingDiff \"-3\"]\n", LONG),
            game("Rated Blitz game", "1600", "1500", "[WhiteRatingDiff \"+2\"]\n[BlackRatingDiff \"-88\"]\n", LONG),
            game("Rated Blitz game", "1500", "1500", "[WhiteRatingDiff \"+6\"]\n[BlackRatingDiff \"-30\"]\n", LONG).trim_end().to_string(),
        ].concat();
        let (all, kept, cut) = pick(C, &text, 1 << 20);
        assert_eq!((kept, cut), (2, false));
        assert!(all.starts_with("[Event \"Rated Blitz tournament\"]\n[Site \"https://lichess.org/abcdefgh\"]\n[Date \"2026.11.01\"]\n"));
        assert!(all.contains("\n\n1. e4 e5 2. Nf3 Nc6 3. Bc4 Bc5 4. O-O Nf6 5. d3 d6 1-0\n\n[Event"));
        // the pieces of the stream can end anywhere
        for n in [1, 7, 64] { assert_eq!(pick(C, &text, n).0, all); }
        assert_eq!(pick(Choice { slow: true, ..C }, &text, 999).1, 3);
        // it stops as soon as there are enough
        assert_eq!((pick(Choice { games: 1, ..C }, &text, 999).1, pick(Choice { games: 1, ..C }, &text, 999).2), (1, true));
    }

    #[test]
    fn long_games_are_wrapped() {
        let (s, n) = plain_moves(&"12. Nf3 Nf6 ".repeat(40));
        assert_eq!(n, 80);
        assert!(s.lines().all(|l| l.len() <= 80) && s.lines().count() > 5);
        assert_eq!(plain_moves("1. e4 { never closed"), ("1. e4".to_string(), 1));
    }

    #[test]
    fn months_and_notes() {
        // 5 January 2027
        assert_eq!(months(1_799_107_200_000), ["2026-12".to_string(), "2026-11".to_string()]);
        let dir = std::env::temp_dir().join(format!("rs-amfetch-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        assert_eq!(on_disk(&dir), None);
        let first = Have { path: free_name(&dir, &C, "2026-11"), choice: C, month: "2026-11".into() };
        std::fs::write(&first.path, "x").unwrap();
        remember(&first, "").unwrap();
        assert_eq!(on_disk(&dir), Some(first.clone()));
        // a second download with the same choice, while the first file is open, and a third one when it is not
        let second = Have { path: free_name(&dir, &C, "2026-11"), ..first.clone() };
        assert_ne!(second.path, first.path);
        std::fs::write(&second.path, "x").unwrap();
        remember(&second, &first.path.to_string_lossy()).unwrap();
        assert!(first.path.exists());
        remember(&second, "").unwrap();
        assert!(!first.path.exists());
        assert_eq!(on_disk(&dir), Some(second));
        std::fs::remove_dir_all(&dir).unwrap();
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Downloads what an update of the titled players' database needs: the monthly broadcast files of Lichess that the
//! database does not have yet, and the tournaments that ended after the last of them. Runs on a background thread
//! and only when the user asked for the update. rsengine's `tdupdate` then filters the files and adds the new games.
//!
//! These addresses are used, and nothing is sent but the request itself:
//!   https://database.lichess.org/broadcast/lichess_db_broadcast_<year>-<month>.pgn.zst   one file a month
//!   https://lichess.org/api/broadcast/top?page=<n>   the tournaments of the weeks since
//!   https://lichess.org/api/broadcast/calendar/<year>/<month>   the ones of a month that this list no longer has
//!   https://lichess.org/broadcast/<id>/players       who played in one of them, with titles
//!   https://lichess.org/api/broadcast/<id>.pgn       its games
//! Lichess sends the games of a tournament at about ten a second and asks for one request at a time. A tournament
//! where hardly any game can be one between two titled players is therefore not downloaded: the few there are come
//! with the file of the month, which downloads at full speed.
//! Lichess releases the broadcast games under CC BY-SA 4.0, the license the shipped database already has.

use std::collections::HashSet;
use std::fs::File;
use std::io::{BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use serde_json::Value;

/// A monthly file has 20 to 35 MB; one that is far larger is something else.
const MAX_MONTH: u64 = 400 << 20;
const MAX_MONTH_UNPACKED: u64 = 4 << 30;
const MAX_TOUR: u64 = 100 << 20;
/// The list of finished tournaments has 24 a page and about a week on a page and a half.
/// Lichess has five pages and answers "400" to a request for a sixth.
const MAX_PAGES: u32 = 5;
/// Tournaments taken in one run. More than that wait for the next run, or for the monthly file.
pub const MAX_TOURS: usize = 120;

/// What an earlier update already brought (rsdb command tdstate)
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Known { pub month: String, pub tours: HashSet<String>, pub updated: String, pub games: u64 }

#[derive(Clone, Debug, PartialEq)]
pub struct Tour { pub id: String, pub day: String, pub name: String, pub finished: i64 }

/// How far the tournaments are. `games` is an estimate until a tournament is complete; `secs` is what is left.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Progress { pub tour: usize, pub tours: usize, pub games: usize, pub all_games: usize, pub secs: u64 }

/// Seconds Lichess needs for one game, and bytes of one game with clock times and evaluations (measured 17 Dec 2026)
const SECS_PER_GAME: f64 = 0.11;
const BYTES_PER_GAME: u64 = 4600;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Fetched {
    /// the list for `tdupdate`; None when there was nothing to download
    pub list: Option<PathBuf>,
    pub months: Vec<String>,
    pub tours: usize,
    /// tournaments left for the next run: over the limit of one run, or Lichess asked to slow down
    pub waiting: usize,
    /// tournaments with few titled players, left to the file of the month
    pub left_out: usize,
}

#[derive(Clone, Debug, PartialEq)]
pub enum Stage {
    /// the file of a month: bytes so far and in all (0 when the server did not say)
    Month(String, u64, u64),
    Unpack(String),
    /// the page of the list of finished tournaments
    Listing(u32),
    Tours(Progress),
    Ready(Fetched),
    Failed(String),
    Cancelled,
}

pub struct TdFetch { stage: Arc<Mutex<Stage>>, cancel: Arc<AtomicBool> }

impl TdFetch {
    pub fn stage(&self) -> Stage { self.stage.lock().map(|s| s.clone()).unwrap_or(Stage::Failed("internal error".into())) }
    pub fn cancel(&self) { self.cancel.store(true, Ordering::Relaxed); }

    /// Downloads into `dir`. A tournament that an earlier run already brought there is not downloaded again.
    /// `cancel` during the tournaments ends with those that are complete. `now_ms`: the time in milliseconds since 1970.
    pub fn start(dir: PathBuf, known: Known, now_ms: i64, wake: impl Fn() + Send + 'static) -> TdFetch {
        let stage = Arc::new(Mutex::new(Stage::Listing(0)));
        let cancel = Arc::new(AtomicBool::new(false));
        let (st, c) = (stage.clone(), cancel.clone());
        std::thread::spawn(move || {
            let end = match run(&dir, &known, now_ms, &st, &c) {
                Ok(f) => Stage::Ready(f),
                Err(_) if c.load(Ordering::Relaxed) => Stage::Cancelled,
                Err(e) => Stage::Failed(e),
            };
            if let Ok(mut s) = st.lock() { *s = end; }
            wake();
        });
        TdFetch { stage, cancel }
    }
}

fn set(st: &Arc<Mutex<Stage>>, s: Stage) { if let Ok(mut x) = st.lock() { *x = s; } }

// ---- dates ----

/// Year, month and day of a time in milliseconds since 1970 (UTC)
pub fn ymd(ms: i64) -> (i64, u32, u32) {
    let z = ms.div_euclid(86_400_000) + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    (yoe + era * 400 + i64::from(m <= 2), m, d)
}

pub fn day_of(ms: i64) -> String { let (y, m, d) = ymd(ms); format!("{y:04}-{m:02}-{d:02}") }

/// "2026-11" -> (2026, 11)
fn parse_month(m: &str) -> Option<(i64, u32)> {
    let (y, mo) = m.split_once('-')?;
    let (y, mo) = (y.parse::<i64>().ok()?, mo.parse::<u32>().ok()?);
    if m.len() == 7 && (1990..=2100).contains(&y) && (1..=12).contains(&mo) { Some((y, mo)) } else { None }
}

fn next_month((y, m): (i64, u32)) -> (i64, u32) { if m == 12 { (y + 1, 1) } else { (y, m + 1) } }

/// The first millisecond of a month (UTC)
pub fn month_start_ms((y, m): (i64, u32)) -> i64 {
    let y = if m <= 2 { y - 1 } else { y };
    let era = y.div_euclid(400);
    let yoe = y.rem_euclid(400);
    let mp = if m > 2 { m - 3 } else { m + 9 } as i64;
    let doy = (153 * mp + 2) / 5;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    (era * 146_097 + doe - 719_468) * 86_400_000
}

/// The months after `last` that are over at `now_ms`: their files may be there. At most three years of them.
pub fn months_to_fetch(last: &str, now_ms: i64) -> Vec<String> {
    let Some(mut m) = parse_month(last) else { return vec![] };
    let (y, mo, _) = ymd(now_ms);
    let mut out = vec![];
    loop {
        m = next_month(m);
        if m >= (y, mo) || out.len() >= 36 { break; }
        out.push(format!("{:04}-{:02}", m.0, m.1));
    }
    out
}

// ---- the list of finished tournaments ----

/// Reads one page of /api/broadcast/top. Returns the finished official tournaments that ended at `cutoff_ms` or
/// later and are not in `known`, and whether an earlier page can still hold some: false once every tournament of the
/// page ended before the cutoff, or when there is no further page.
pub fn pick_tours(v: &Value, cutoff_ms: i64, known: &HashSet<String>) -> (Vec<Tour>, bool) {
    let page = &v["past"];
    let items = page["currentPageResults"].as_array().cloned().unwrap_or_default();
    let mut out = vec![];
    let mut recent = 0;
    for x in &items {
        let (tour, round) = (&x["tour"], &x["round"]);
        let end = round["finishedAt"].as_i64().or(round["startsAt"].as_i64()).or(tour["dates"].as_array().and_then(|d| d.last()).and_then(|d| d.as_i64())).unwrap_or(0);
        if end >= cutoff_ms { recent += 1; } else { continue; }
        // official: Lichess gave it a tier and no user runs it (the rule of the Live tab)
        if !(3..=5).contains(&tour["tier"].as_i64().unwrap_or(0)) || !tour["communityOwner"].is_null() { continue; }
        if round["finished"].as_bool() != Some(true) { continue; }
        // The round shown is the last one played. If the tournament's own end is more than half a day after that
        // round began, further rounds are still to come, and its games wait for a later update.
        let dates: Vec<i64> = tour["dates"].as_array().map(|d| d.iter().filter_map(|x| x.as_i64()).collect()).unwrap_or_default();
        if let (Some(start), true) = (round["startsAt"].as_i64(), dates.len() == 2) { if dates[1] > start + 12 * 3_600_000 { continue; } }
        let Some(id) = tour["id"].as_str().filter(|s| crate::online::valid_lichess_id(s)) else { continue };
        if known.contains(id) || out.iter().any(|t: &Tour| t.id == id) { continue; }
        out.push(Tour { id: id.to_string(), day: day_of(end), name: tour["name"].as_str().unwrap_or("").trim().to_string(), finished: end });
    }
    let more = recent > 0 && page["nextPage"].as_i64().is_some();
    (out, more)
}

/// The same choice from the calendar of a month (a plain list). Its round is the first one of the month, so a
/// tournament counts as finished a day after its last round began.
pub fn pick_calendar(v: &Value, cutoff_ms: i64, now_ms: i64, known: &HashSet<String>) -> Vec<Tour> {
    let mut out: Vec<Tour> = vec![];
    for x in v.as_array().into_iter().flatten() {
        let tour = &x["tour"];
        let Some(end) = tour["dates"].as_array().and_then(|d| d.last()).and_then(|d| d.as_i64()) else { continue };
        if end < cutoff_ms || end + 86_400_000 > now_ms { continue; }
        if !(3..=5).contains(&tour["tier"].as_i64().unwrap_or(0)) || !tour["communityOwner"].is_null() { continue; }
        let Some(id) = tour["id"].as_str().filter(|s| crate::online::valid_lichess_id(s)) else { continue };
        if known.contains(id) || out.iter().any(|t| t.id == id) { continue; }
        out.push(Tour { id: id.to_string(), day: day_of(end), name: tour["name"].as_str().unwrap_or("").trim().to_string(), finished: end });
    }
    out
}

/// From the list of players of a tournament: is it worth its download, and how many games does it have? At least
/// half of the seats must be taken by players with a title, which makes about a quarter of the games ones we keep.
/// A list that says nothing about games (a tournament without a table) gives the benefit of the doubt.
pub fn worth_it(players: &Value) -> (bool, usize) {
    const TITLES: [&str; 8] = ["GM", "IM", "FM", "CM", "WGM", "WIM", "WFM", "WCM"];
    let Some(list) = players.as_array() else { return (true, 0) };
    let (mut seats, mut titled, mut people) = (0u64, 0u64, 0u32);
    for p in list {
        let n = p["played"].as_u64().unwrap_or(0).min(1000);
        seats += n;
        if p["title"].as_str().is_some_and(|t| TITLES.contains(&t)) { titled += n; people += 1; }
    }
    if seats == 0 { return (true, 0); }
    (people >= 2 && titled * 2 >= seats, (seats / 2) as usize)
}

// ---- downloads ----

pub fn month_url(month: &str) -> Option<String> {
    parse_month(month).map(|_| format!("https://database.lichess.org/broadcast/lichess_db_broadcast_{month}.pgn.zst"))
}

pub fn tour_url(id: &str) -> Option<String> {
    if crate::online::valid_lichess_id(id) { Some(format!("https://lichess.org/api/broadcast/{id}.pgn")) } else { None }
}

fn players_url(id: &str) -> Option<String> {
    if crate::online::valid_lichess_id(id) { Some(format!("https://lichess.org/broadcast/{id}/players")) } else { None }
}

fn calendar_url((y, m): (i64, u32)) -> String { format!("https://lichess.org/api/broadcast/calendar/{y}/{m}") }

fn list_url(page: u32) -> String { format!("https://lichess.org/api/broadcast/top?page={page}") }

#[derive(Debug, PartialEq)]
enum Get { Done, Missing, Busy, Failed(String) }

/// What curl's error text means: 404 is a file that does not exist (yet), 429 is Lichess asking to slow down.
fn curl_error(err: &str) -> Get {
    if crate::online::answered(err, 404) { Get::Missing }
    else if crate::online::answered(err, 429) { Get::Busy }
    else if crate::online::refused(err) { Get::Failed(crate::online::REFUSED.into()) }
    else if crate::online::no_connection(err) { Get::Failed("No internet connection, or Lichess cannot be reached".into()) }
    else { Get::Failed(format!("Download failed: {}", err.trim())) }
}

/// Downloads `url` into `dst` through a ".part" file. `on_bytes` hears the size so far.
fn get(url: &str, dst: &Path, max: u64, max_secs: u32, cancel: &AtomicBool, mut on_bytes: impl FnMut(u64)) -> Get {
    let mut part = dst.as_os_str().to_owned();
    part.push(".part");
    let part = PathBuf::from(part);
    let _ = std::fs::remove_file(&part);
    let child = crate::pzfetch::curl_cmd()
        .args(["-sS", "-L", "--fail", "--proto", "=https", "--proto-redir", "=https", "--max-time", &max_secs.to_string(), "--speed-limit", "1", "--speed-time", "60", "--max-filesize", &max.to_string(), "-A", crate::online::USER_AGENT, "-o"])
        .arg(&part).arg(url)
        .stdout(Stdio::null()).stderr(Stdio::piped())
        .spawn();
    let Ok(mut child) = child else { return Get::Failed("curl was not found. It normally ships with Windows 10/11, macOS and Linux.".into()) };
    loop {
        if cancel.load(Ordering::Relaxed) {
            let _ = child.kill();
            let _ = child.wait();
            let _ = std::fs::remove_file(&part);
            return Get::Failed("cancelled".into());
        }
        on_bytes(std::fs::metadata(&part).map(|m| m.len()).unwrap_or(0));
        match child.try_wait() {
            Ok(Some(status)) if status.success() => break,
            Ok(Some(_)) => {
                let mut err = String::new();
                if let Some(mut e) = child.stderr.take() { let _ = e.read_to_string(&mut err); }
                let _ = std::fs::remove_file(&part);
                return curl_error(&err);
            }
            Ok(None) => std::thread::sleep(Duration::from_millis(150)),
            Err(e) => return Get::Failed(format!("Download failed: {e}")),
        }
    }
    let _ = std::fs::remove_file(dst);
    match std::fs::rename(&part, dst) { Ok(()) => Get::Done, Err(e) => Get::Failed(format!("Could not save: {e}")) }
}

/// The size the server announces for a file (0 when unknown)
fn remote_size(url: &str) -> u64 {
    let out = crate::pzfetch::curl_cmd().args(["-sS", "-I", "-L", "--proto", "=https", "--proto-redir", "=https", "--max-time", "30", "-A", crate::online::USER_AGENT, url]).output();
    out.map(|o| crate::pzfetch::content_length(&String::from_utf8_lossy(&o.stdout))).unwrap_or(0)
}

struct Capped { inner: File, left: u64 }

impl Write for Capped {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        if buf.len() as u64 > self.left { return Err(std::io::Error::other("it unpacks to more than 4 GB")); }
        let n = self.inner.write(buf)?;
        self.left -= n as u64;
        Ok(n)
    }
    fn flush(&mut self) -> std::io::Result<()> { self.inner.flush() }
}

struct Stoppable<'a, R: Read> { inner: R, cancel: &'a AtomicBool }

impl<R: Read> Read for Stoppable<'_, R> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        if self.cancel.load(Ordering::Relaxed) { return Err(std::io::Error::other("cancelled")); }
        self.inner.read(buf)
    }
}

pub fn unpack(src: &Path, dst: &Path, cancel: &AtomicBool) -> Result<(), String> {
    let run = || -> Result<(), String> {
        let f = File::open(src).map_err(|_| "A downloaded file could not be read".to_string())?;
        let mut input = BufReader::with_capacity(1 << 20, Stoppable { inner: f, cancel });
        let file = File::create(dst).map_err(|e| format!("Could not write the unpacked file: {e}"))?;
        let mut out = BufWriter::with_capacity(1 << 20, Capped { inner: file, left: MAX_MONTH_UNPACKED });
        let frames = crate::pzfetch::unzstd(&mut input, &mut out).map_err(|e| match e {
            crate::pzfetch::Unzstd::NotZstd(e) | crate::pzfetch::Unzstd::Damaged(e) => format!("The downloaded file is damaged: {e}"),
        })?;
        out.flush().map_err(|e| format!("Could not write the unpacked file: {e}"))?;
        if frames == 0 { return Err("The downloaded file is empty".into()); }
        Ok(())
    };
    let r = run();
    if r.is_err() { let _ = std::fs::remove_file(dst); }
    r
}

fn pause(ms: u64, cancel: &AtomicBool) -> Result<(), String> {
    for _ in 0..ms / 50 {
        if cancel.load(Ordering::Relaxed) { return Err("cancelled".into()); }
        std::thread::sleep(Duration::from_millis(50));
    }
    Ok(())
}

fn run(dir: &Path, known: &Known, now_ms: i64, st: &Arc<Mutex<Stage>>, cancel: &AtomicBool) -> Result<Fetched, String> {
    std::fs::create_dir_all(dir).map_err(|e| format!("Could not save: {e}"))?;
    let mut lines: Vec<String> = vec![];
    let mut out = Fetched::default();
    let path = |p: &Path| p.to_string_lossy().to_string();

    // 1. The monthly files. The first one that is not there yet ends this part: Lichess publishes a month a few
    //    days after it is over, and the tournaments below cover the time until then.
    let mut month = known.month.clone();
    for m in months_to_fetch(&known.month, now_ms) {
        let Some(url) = month_url(&m) else { break };
        let zst = dir.join(format!("{m}.pgn.zst"));
        let total = remote_size(&url);
        set(st, Stage::Month(m.clone(), 0, total));
        match get(&url, &zst, MAX_MONTH, 3600, cancel, |got| set(st, Stage::Month(m.clone(), got, total))) {
            Get::Done => {}
            Get::Missing => break,
            Get::Busy => return Err("The site received too many requests; try again in a minute".into()),
            Get::Failed(e) => return Err(e),
        }
        set(st, Stage::Unpack(m.clone()));
        let pgn = dir.join(format!("{m}.pgn"));
        unpack(&zst, &pgn, cancel)?;
        let _ = std::fs::remove_file(&zst);
        lines.push(format!("month\t{m}\t{}", path(&pgn)));
        out.months.push(m.clone());
        month = m;
    }

    // 2. The tournaments that ended after the last monthly file
    let cutoff = parse_month(&month).map(|m| month_start_ms(next_month(m))).ok_or("This database cannot be updated")?;
    let mut tours: Vec<Tour> = vec![];
    for page in 1..=MAX_PAGES {
        set(st, Stage::Listing(page));
        let json = crate::online::fetch_text(&list_url(page), "application/json", 30)?;
        let v: Value = serde_json::from_str(&json).map_err(|_| "Unexpected answer from Lichess.".to_string())?;
        let (found, more) = pick_tours(&v, cutoff, &known.tours);
        for t in found { if !tours.iter().any(|x| x.id == t.id) { tours.push(t); } }
        pause(700, cancel)?;
        if !more { break; }
        if page < MAX_PAGES { continue; }
        // the list ends before the cutoff: the older tournaments are in the calendars of the months
        let (y, mo, _) = ymd(now_ms);
        let mut at = parse_month(&month).map(next_month).unwrap_or((y, mo));
        while at <= (y, mo) {
            let json = crate::online::fetch_text(&calendar_url(at), "application/json", 60)?;
            let v: Value = serde_json::from_str(&json).map_err(|_| "Unexpected answer from Lichess.".to_string())?;
            for t in pick_calendar(&v, cutoff, now_ms, &known.tours) { if !tours.iter().any(|x| x.id == t.id) { tours.push(t); } }
            at = next_month(at);
            pause(700, cancel)?;
        }
    }
    // oldest first, so that what one run leaves over is the newest and the next run goes on from there
    tours.sort_by_key(|t| t.finished);
    let file_of = |t: &Tour| dir.join(format!("t_{}.pgn", t.id));
    let here = |t: &Tour| std::fs::metadata(file_of(t)).is_ok_and(|m| m.len() > 0);
    // who played there? When Lichess does not answer, the rest is taken without asking.
    let mut take: Vec<(Tour, usize)> = vec![];
    let mut ask = true;
    for t in tours {
        let mut games = 0;
        if ask && !here(&t) {
            let Some(url) = players_url(&t.id) else { continue };
            match crate::online::fetch_text(&url, "application/json", 30).ok().and_then(|x| serde_json::from_str::<Value>(&x).ok()) {
                Some(v) => {
                    let (worth, n) = worth_it(&v);
                    if !worth { out.left_out += 1; pause(200, cancel)?; continue; }
                    games = n;
                }
                None => ask = false,
            }
            pause(200, cancel)?;
        }
        take.push((t, games));
    }
    if take.len() > MAX_TOURS { out.waiting = take.len() - MAX_TOURS; take.truncate(MAX_TOURS); }
    let n = take.len();
    let all_games: usize = take.iter().map(|x| x.1).sum();
    let mut before = 0;   // the games of the tournaments that are done
    for (i, (t, games)) in take.iter().enumerate() {
        let file = file_of(t);
        let got = if here(t) { Get::Done } else {
            let Some(url) = tour_url(&t.id) else { continue };
            let tell = |bytes: u64| {
                let done = before + ((bytes / BYTES_PER_GAME) as usize).min(*games);
                let secs = (all_games - done) as f64 * SECS_PER_GAME + (n - i) as f64;
                set(st, Stage::Tours(Progress { tour: i + 1, tours: n, games: done, all_games, secs: secs.round() as u64 }));
            };
            let g = get(&url, &file, MAX_TOUR, 1800, cancel, tell);
            if g == Get::Done { let _ = pause(500, cancel); }
            g
        };
        before += games;
        match got {
            Get::Done => { lines.push(format!("tour\t{}\t{}\t{}", t.id, t.day, path(&file))); out.tours += 1; }
            Get::Missing => {}
            // Lichess asks to wait a minute after a 429. What is here so far is used, and the rest waits.
            Get::Busy => { out.waiting += n - i; break; }
            // "Stop", or the connection broke: the complete tournaments are used
            Get::Failed(e) if lines.is_empty() => return Err(e),
            Get::Failed(_) => { out.waiting += n - i; break; }
        }
    }
    if !lines.is_empty() {
        let list = dir.join("sources.txt");
        std::fs::write(&list, lines.join("\n") + "\n").map_err(|e| format!("Could not save: {e}"))?;
        out.list = Some(list);
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dates_from_milliseconds_and_back() {
        assert_eq!(day_of(0), "1970-01-01");
        assert_eq!(day_of(1_796_930_588_912), "2026-12-10");
        assert_eq!(day_of(951_782_400_000), "2000-02-29");
        assert_eq!(day_of(month_start_ms((2026, 12))), "2026-12-01");
        assert_eq!(day_of(month_start_ms((2027, 1)) - 1), "2026-12-31");
        assert_eq!(day_of(month_start_ms((2028, 3)) - 1), "2028-02-29");
        assert_eq!(month_start_ms((1970, 1)), 0);
    }

    #[test]
    fn only_months_that_are_over_are_fetched() {
        let at = |y, m, d: i64| month_start_ms((y, m)) + (d - 1) * 86_400_000 + 3_600_000;
        assert!(months_to_fetch("2026-11", at(2026, 12, 17)).is_empty(), "December is not over");
        assert_eq!(months_to_fetch("2026-11", at(2027, 1, 1)), ["2026-12"]);
        assert_eq!(months_to_fetch("2026-11", at(2027, 3, 9)), ["2026-12", "2027-01", "2027-02"]);
        assert!(months_to_fetch("2026-11", at(2026, 11, 30)).is_empty());
        assert!(months_to_fetch("2026-11", at(2025, 1, 1)).is_empty(), "a clock that is behind fetches nothing");
        assert!(months_to_fetch("", at(2027, 1, 1)).is_empty() && months_to_fetch("2026-13", at(2027, 1, 1)).is_empty());
        assert_eq!(months_to_fetch("2020-01", at(2027, 1, 1)).len(), 36, "at most three years in one run");
    }

    #[test]
    fn tournaments_with_few_titled_players_are_left_out() {
        let v = |x: &str| serde_json::from_str::<Value>(x).unwrap();
        assert_eq!(worth_it(&v(r#"[{"title":"GM","played":9},{"title":"IM","played":9},{"played":9},{"played":7}]"#)), (true, 17));
        assert_eq!(worth_it(&v(r#"[{"title":"GM","played":9},{"title":"IM","played":9},{"played":19}]"#)).0, false);
        assert_eq!(worth_it(&v(r#"[{"title":"GM","played":9},{"played":9}]"#)).0, false, "one titled player has no titled opponent");
        assert_eq!(worth_it(&v(r#"[{"title":"BOT","played":9},{"title":"BOT","played":9}]"#)).0, false, "engines");
        assert_eq!(worth_it(&v("[]")), (true, 0));
        assert_eq!(worth_it(&v(r#"{"error":"x"}"#)), (true, 0));
        assert!(players_url("../x").is_none());
    }

    #[test]
    fn addresses_are_built_from_checked_parts() {
        assert_eq!(month_url("2026-12").as_deref(), Some("https://database.lichess.org/broadcast/lichess_db_broadcast_2026-12.pgn.zst"));
        assert_eq!(tour_url("qfkdt8mn").as_deref(), Some("https://lichess.org/api/broadcast/qfkdt8mn.pgn"));
        for bad in ["2026-1", "2026-12/../x", "../etc", ""] { assert!(month_url(bad).is_none(), "{bad}"); }
        for bad in ["qfkdt8m", "qfkdt8mn/x", "qfkdt8m?", ""] { assert!(tour_url(bad).is_none(), "{bad}"); }
    }

    fn entry(id: &str, tier: i64, finished: i64, start: i64, end: Option<i64>, done: bool) -> Value {
        let dates = match end { Some(e) => serde_json::json!([start - 86_400_000, e]), None => serde_json::json!([start]) };
        serde_json::json!({"tour": {"id": id, "name": format!(" Open {id} "), "tier": tier, "dates": dates}, "round": {"id": "rrrrrrrr", "finishedAt": finished, "finished": done, "startsAt": start}})
    }

    #[test]
    fn finished_official_tournaments_after_the_cutoff_are_picked() {
        let cutoff = month_start_ms((2026, 12));
        let day = 86_400_000i64;
        let h = 3_600_000i64;
        let known: HashSet<String> = ["known000".to_string()].into_iter().collect();
        let page = |items: Vec<Value>, next: Option<i64>| serde_json::json!({"active": [], "past": {"currentPage": 1, "currentPageResults": items, "nextPage": next}});
        let mut by_user = entry("userrun1", 4, cutoff + 5 * day, cutoff + 5 * day - 4 * h, Some(cutoff + 5 * day - 4 * h), true);
        by_user["tour"]["communityOwner"] = serde_json::json!({"name": "someone"});
        let v = page(vec![
            entry("aaaaaaa1", 4, cutoff + 9 * day, cutoff + 9 * day - 4 * h, Some(cutoff + 9 * day - 4 * h), true),
            entry("known000", 4, cutoff + 8 * day, cutoff + 8 * day - 4 * h, Some(cutoff + 8 * day - 4 * h), true),
            entry("notier00", 0, cutoff + 7 * day, cutoff + 7 * day - 4 * h, Some(cutoff + 7 * day - 4 * h), true),
            by_user,
            entry("running1", 5, cutoff + 6 * day, cutoff + 6 * day - 4 * h, Some(cutoff + 6 * day - 4 * h), false),
            entry("midway01", 5, cutoff + 6 * day, cutoff + 6 * day - 4 * h, Some(cutoff + 9 * day), true),
            entry("oneday01", 3, cutoff + 2 * day, cutoff + 2 * day - 8 * h, None, true),
            entry("bad id", 3, cutoff + 2 * day, cutoff + 2 * day - 4 * h, None, true),
            entry("november", 4, cutoff - 2 * day, cutoff - 2 * day - 4 * h, Some(cutoff - 2 * day - 4 * h), true),
        ], Some(2));
        let (tours, more) = pick_tours(&v, cutoff, &known);
        let ids: Vec<&str> = tours.iter().map(|t| t.id.as_str()).collect();
        assert_eq!(ids, ["aaaaaaa1", "oneday01"]);
        assert_eq!((tours[0].day.as_str(), tours[0].name.as_str()), ("2026-12-10", "Open aaaaaaa1"));
        assert!(more, "the page has tournaments after the cutoff, so the next one is read");

        let old = page(vec![entry("november", 4, cutoff - 2 * day, cutoff - 2 * day - 4 * h, None, true)], Some(3));
        assert_eq!(pick_tours(&old, cutoff, &known), (vec![], false), "a page from before the cutoff ends the search");
        let last = page(vec![entry("aaaaaaa2", 4, cutoff + day, cutoff + day - 4 * h, None, true)], None);
        assert!(!pick_tours(&last, cutoff, &known).1, "no next page");
        // the calendar: the same tournaments in a plain list, with the first round of the month
        let now = cutoff + 9 * day;
        let v = serde_json::json!([
            entry("aaaaaaa1", 4, cutoff + 2 * day, cutoff + 2 * day, Some(cutoff + 7 * day), true),
            entry("known000", 4, cutoff + 2 * day, cutoff + 2 * day, None, true),
            entry("notier00", 0, cutoff + 2 * day, cutoff + 2 * day, None, true),
            entry("running1", 5, cutoff + 2 * day, cutoff + 2 * day, Some(cutoff + 12 * day), true),
            entry("lastrnd1", 5, cutoff + 2 * day, cutoff + 2 * day, Some(now - 5 * h), true),
            entry("november", 4, cutoff - 3 * day, cutoff - 3 * day, Some(cutoff - 2 * day), true),
        ]);
        let tours = pick_calendar(&v, cutoff, now, &known);
        assert_eq!(tours.iter().map(|t| (t.id.as_str(), t.day.as_str())).collect::<Vec<_>>(), [("aaaaaaa1", "2026-12-08")]);
        assert_eq!(pick_calendar(&serde_json::json!({"error": "x"}), cutoff, now, &known), vec![]);
        assert_eq!(calendar_url((2026, 12)), "https://lichess.org/api/broadcast/calendar/2026/12");
        assert_eq!(pick_tours(&serde_json::json!({"error": "x"}), cutoff, &known), (vec![], false));
    }

    #[test]
    fn curl_errors_are_told_apart() {
        assert_eq!(curl_error("curl: (22) The requested URL returned error: 404"), Get::Missing);
        assert_eq!(curl_error("curl: (22) The requested URL returned error: 429"), Get::Busy);
        assert!(matches!(curl_error("curl: (6) Could not resolve host: lichess.org"), Get::Failed(e) if e.starts_with("No internet")));
        assert!(matches!(curl_error("curl: (28) Operation timed out"), Get::Failed(e) if e.contains("timed out")));
        assert_eq!(curl_error("curl: (22) The requested URL returned error: 403"), Get::Failed(crate::online::REFUSED.into()));
    }

    #[test]
    fn a_packed_month_is_unpacked_and_a_broken_one_is_refused() {
        let dir = std::env::temp_dir().join(format!("rsbase_tdfetch_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let cancel = AtomicBool::new(false);
        // two frames with a skippable frame between them, as pzstd writes them
        let text = "[Event \"x\"]\n\n1. e4 e5 *\n";
        let frame = ruzstd::encoding::compress_to_vec(text.as_bytes(), ruzstd::encoding::CompressionLevel::Fastest);
        let mut packed = frame.clone();
        packed.extend([0x50, 0x2A, 0x4D, 0x18, 4, 0, 0, 0, 1, 2, 3, 4]);
        packed.extend(&frame);
        std::fs::write(dir.join("m.zst"), &packed).unwrap();
        unpack(&dir.join("m.zst"), &dir.join("m.pgn"), &cancel).unwrap();
        assert_eq!(std::fs::read_to_string(dir.join("m.pgn")).unwrap(), format!("{text}{text}"));
        std::fs::write(dir.join("bad.zst"), b"<html>not found</html>").unwrap();
        assert!(unpack(&dir.join("bad.zst"), &dir.join("bad.pgn"), &cancel).is_err() && !dir.join("bad.pgn").exists());
        let _ = std::fs::remove_dir_all(&dir);
    }
}

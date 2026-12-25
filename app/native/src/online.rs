// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Downloads public games from Lichess and Chess.com (to prepare for an opponent or to analyse your own games), the
//! tournament broadcasts of the Live tab, and answers of the Lichess tablebase.
//
// Security: only the official API addresses of these two sites are requested, with a validated user name. The
// requests go through the operating system's own curl (part of Windows 10/11 and macOS, and of most Linux systems),
// so no further Rust dependency is needed. No shell is involved, and arguments are passed directly. Only https is
// allowed, and the size and time of a response are limited.

pub const USER_AGENT: &str = concat!("rsBase/", env!("CARGO_PKG_VERSION"), " (open-source chess database app)");
const MAX_BYTES: usize = 200 * 1024 * 1024;
const MAX_GAMES: u32 = 5000;

/// User names on Lichess and Chess.com: 2-30 characters, letters, digits, _ and -
pub fn valid_user(u: &str) -> bool {
    (2..=30).contains(&u.len()) && u.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
}

/// The speed class chosen in the UI: "" (all), bullet, blitz, rapid, classical, correspondence
pub fn valid_speed(s: &str) -> bool {
    matches!(s, "" | "bullet" | "blitz" | "rapid" | "classical" | "correspondence")
}

/// What a link to Lichess leads to, with its id
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Link<'a> { Study(&'a str), Game(&'a str) }

/// Reads a link to a study or a game. The link of a study may name a chapter ("lichess.org/study/abcdefgh/ijklmnop") or
/// be the one for embedding; the link of a game may name a side and a move ("lichess.org/abcdefgh/black#12"), and a
/// player's own link has four letters more.
pub fn link(text: &str) -> Option<Link<'_>> {
    let rest = text.trim();
    let rest = rest.strip_prefix("https://").or_else(|| rest.strip_prefix("http://")).unwrap_or(rest);
    let rest = rest.strip_prefix("lichess.org/")?.split(['?', '#']).next()?;
    if let Some(r) = rest.strip_prefix("study/") {
        let id = r.strip_prefix("embed/").unwrap_or(r).split(['/', '.']).next()?;
        return valid_lichess_id(id).then_some(Link::Study(id));
    }
    let rest = rest.strip_prefix("embed/").unwrap_or(rest);
    let rest = rest.strip_prefix("game/").unwrap_or(rest).trim_end_matches('/');
    let id = rest.strip_suffix("/white").or_else(|| rest.strip_suffix("/black")).unwrap_or(rest);
    let page = matches!(id, "analysis" | "training" | "practice" | "streamer" | "features");
    (!page && matches!(id.len(), 8 | 12) && id.bytes().all(|b| b.is_ascii_alphanumeric())).then(|| Link::Game(&id[..8]))
}

/// A finished game as PGN. One that is still being played is refused, because the engine would be help from outside.
pub fn game(id: &str) -> Result<String, String> {
    if !valid_lichess_id(id) { return Err("Invalid link".into()); }
    finished(curl(&format!("https://lichess.org/game/export/{id}?clocks=true&evals=false&opening=true&literate=false"), "application/x-chess-pgn")?)
}

fn finished(pgn: String) -> Result<String, String> {
    if header(&pgn, "Result").is_none_or(|r| r == "*") { return Err("This game is not over yet. rsBase opens it when it has a result.".into()); }
    if !playable(&pgn) { return Err("rsBase cannot show this chess variant".into()); }
    Ok(pgn)
}

fn playable(game: &str) -> bool { matches!(header(game, "Variant").unwrap_or("Standard"), "Standard" | "From Position" | "Chess960") }

/// The chapters of a study as PGN, without those of other variants
pub fn study(id: &str) -> Result<String, String> {
    if !valid_lichess_id(id) { return Err("Invalid link".into()); }
    let pgn = curl(&format!("https://lichess.org/api/study/{id}.pgn"), "application/x-chess-pgn")
        .or_else(|e| if answered(&e, 401) || e.starts_with("Not found") { Err("Lichess does not give out this study. It may be private, or the link is wrong.".into()) } else { Err(e) })?;
    study_games(&pgn)
}

fn study_games(pgn: &str) -> Result<String, String> {
    let games: Vec<&str> = split_games(pgn).into_iter().filter(|g| playable(g)).collect();
    if games.is_empty() { return Err("The study has no chapter that rsBase can show".into()); }
    Ok(games.join("\n\n") + "\n")
}

fn allowed_url(url: &str) -> bool {
    url.starts_with("https://lichess.org/api/games/user/")
        || url.starts_with("https://lichess.org/api/broadcast/")
        || url.strip_prefix("https://lichess.org/broadcast/").and_then(|r| r.strip_suffix("/players")).is_some_and(valid_lichess_id)
        || url.strip_prefix("https://lichess.org/api/study/").and_then(|r| r.strip_suffix(".pgn")).is_some_and(valid_lichess_id)
        || url.strip_prefix("https://lichess.org/game/export/").and_then(|r| r.split_once('?')).is_some_and(|r| valid_lichess_id(r.0))
        || url.starts_with("https://api.chess.com/pub/player/")
        || url.starts_with("https://tablebase.lichess.ovh/standard?fen=")
}

/// The address of the Lichess tablebase for a FEN with at most 7 pieces. None for anything else; the characters are
/// checked strictly.
pub fn tablebase_url(fen: &str) -> Option<String> {
    let fen = fen.trim();
    if fen.is_empty() || fen.len() > 100 {
        return None;
    }
    if !fen.chars().all(|c| c.is_ascii_alphanumeric() || c == '/' || c == ' ' || c == '-') {
        return None;
    }
    let board = fen.split(' ').next()?;
    if board.split('/').count() != 8 {
        return None;
    }
    let pieces = board.chars().filter(|c| c.is_ascii_alphabetic()).count();
    if !(2..=7).contains(&pieces) {
        return None;
    }
    Some(format!("https://tablebase.lichess.ovh/standard?fen={}", fen.replace(' ', "_")))
}

fn curl(url: &str, accept: &str) -> Result<String, String> {
    curl_timed(url, accept, 600)
}

pub(crate) const REFUSED: &str = "The site refused the request. A firewall or filter in this network may block it.";

/// Did the site answer with this code? The text of a broken download has other numbers in it, such as its bytes.
pub(crate) fn answered(err: &str, code: u16) -> bool { err.contains(&format!("returned error: {code}")) }
/// What curl's error text means: the site or a proxy answered 403, or nothing answered at all
pub(crate) fn refused(err: &str) -> bool { answered(err, 403) || ["response 403", "code 403"].iter().any(|x| err.contains(x)) }
pub(crate) fn no_connection(err: &str) -> bool {
    ["Could not resolve", "Failed to connect", "Couldn't connect", "Could not connect", "Connection timed out"].iter().any(|x| err.contains(x))
}

/// curl gave up because of --max-time
fn timed_out(err: &str) -> bool { err.contains("Operation timed out") || err.contains("Operation too slow") }
/// An error of the site itself (500 to 599)
fn site_error(err: &str) -> bool { err.split("returned error: ").nth(1).is_some_and(|c| c.starts_with('5')) }

/// curl's message in the words of rsBase
pub(crate) fn curl_error(err: &str) -> String {
    if answered(err, 404) {
        "Not found (check the link or the user name)".into()
    } else if answered(err, 429) {
        "The site received too many requests; try again in a minute".into()
    } else if refused(err) {
        REFUSED.into()
    } else if no_connection(err) {
        "No internet connection, or the site cannot be reached".into()
    } else if timed_out(err) {
        "The site did not answer in time".into()
    } else if site_error(err) {
        "The site has a problem at the moment; try again later".into()
    } else {
        format!("Download failed: {}", err.trim())
    }
}

fn curl_timed(url: &str, accept: &str, max_time: u32) -> Result<String, String> {
    if !allowed_url(url) {
        return Err("address not allowed".into());
    }
    let mut cmd = crate::pzfetch::curl_cmd();
    cmd.args([
        "-sS", "-L", "--fail", "--proto", "=https", "--proto-redir", "=https",
        "--max-time", &max_time.to_string(), "--max-filesize", "209715200",
        "-A", USER_AGENT, "-H", &format!("Accept: {accept}"), url,
    ]);
    let out = cmd.output().map_err(|_| {
        "curl was not found. It normally ships with Windows 10/11, macOS and Linux.".to_string()
    })?;
    if !out.status.success() {
        return Err(curl_error(&String::from_utf8_lossy(&out.stderr)));
    }
    if out.stdout.len() > MAX_BYTES {
        return Err("Response too large".into());
    }
    Ok(String::from_utf8_lossy(&out.stdout).into_owned())
}

pub fn lichess_url(user: &str, max: u32, speed: &str) -> String {
    let mut url = format!(
        "https://lichess.org/api/games/user/{user}?max={max}&clocks=true&evals=false&opening=true&literate=false"
    );
    if !speed.is_empty() {
        url.push_str("&perfType=");
        url.push_str(speed);
    }
    url
}

/// The addresses of the months in Chess.com's archive list, oldest to newest. JSON:
/// {"archives":["https://.../games/2024/01",...]}
pub fn chesscom_months(json: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut rest = json;
    while let Some(i) = rest.find("\"https://api.chess.com/pub/player/") {
        let s = &rest[i + 1..];
        let Some(end) = s.find('"') else { break };
        let url = &s[..end];
        if url.contains("/games/") && url.bytes().all(|b| b.is_ascii_graphic() && b != b'\\') {
            out.push(url.to_string());
        }
        rest = &s[end..];
    }
    out
}

/// A download on its own thread. Poll `try_take` every frame.
pub struct Fetch { rx: std::sync::mpsc::Receiver<Result<String, String>> }

impl Fetch {
    pub fn start(site: String, user: String, max: u32, speed: String, wake: impl Fn() + Send + 'static) -> Fetch {
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || { let _ = tx.send(download(&site, user.trim(), max, &speed)); wake(); });
        Fetch { rx }
    }
    pub fn link(text: String, wake: impl Fn() + Send + 'static) -> Fetch {
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            let _ = tx.send(match link(&text) { Some(Link::Study(id)) => study(id), Some(Link::Game(id)) => game(id), None => Err("Invalid link".into()) });
            wake();
        });
        Fetch { rx }
    }
    #[cfg(test)]
    pub fn ready(text: &str) -> Fetch { let (tx, rx) = std::sync::mpsc::channel(); let _ = tx.send(Ok(text.into())); Fetch { rx } }
    /// The new games of an account
    pub fn update(a: &crate::accounts::Account, wake: impl Fn() + Send + 'static) -> Fetch {
        let (tx, rx) = std::sync::mpsc::channel();
        let a = a.clone();
        std::thread::spawn(move || { let _ = tx.send(update(&a.site, &a.user, &a.speed, a.last)); wake(); });
        Fetch { rx }
    }
    pub fn try_take(&self) -> Option<Result<String, String>> {
        match self.rx.try_recv() { Ok(r) => Some(r), Err(std::sync::mpsc::TryRecvError::Empty) => None, Err(_) => Some(Err("internal error".into())) }
    }
}

/// Splits a PGN text into games. A game starts with its first tag, or with "[Event " when the one before has no moves.
pub fn split_games(pgn: &str) -> Vec<&str> {
    let tag = |l: &str| l.strip_prefix('[').and_then(|x| x.split_once(" \"")).is_some_and(|(n, _)| !n.is_empty() && n.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_'));
    let (mut starts, mut at, mut in_tags, mut gap) = (vec![], 0, false, false);
    for l in pgn.split_inclusive('\n') {
        if tag(l) { if !in_tags || (gap && l.starts_with("[Event ")) { starts.push(at); } (in_tags, gap) = (true, false); } else if l.trim().is_empty() { gap = true; } else { in_tags = false; }
        at += l.len();
    }
    starts.iter().enumerate().map(|(k, &s)| pgn[s..starts.get(k + 1).copied().unwrap_or(at)].trim()).collect()
}

pub fn header<'a>(game: &'a str, tag: &str) -> Option<&'a str> {
    let key = format!("[{tag} \"");
    let i = game.find(&key)? + key.len();
    let e = game[i..].find('"')?;
    Some(&game[i..i + e])
}

/// Speed class of a Chess.com game from its TimeControl header, with the limits of Lichess (estimated time = base +
/// 40 x increment)
pub fn speed_of(game: &str) -> &'static str {
    let Some(tc) = header(game, "TimeControl") else { return "" };
    if tc.contains('/') {
        return "correspondence"; // "1/86400" = daily
    }
    let mut it = tc.split('+');
    let base: u32 = it.next().and_then(|x| x.parse().ok()).unwrap_or(0);
    let inc: u32 = it.next().and_then(|x| x.parse().ok()).unwrap_or(0);
    let est = base + 40 * inc;
    if est < 180 {
        "bullet"
    } else if est < 480 {
        "blitz"
    } else if est < 1500 {
        "rapid"
    } else {
        "classical"
    }
}

/// The games of an account since `last` (seconds since 1970), newest first; empty when there are none. The time has to
/// come from the newest game that is already there, so a few games come twice, and accounts.rs leaves them out.
pub fn update(site: &str, user: &str, speed: &str, last: i64) -> Result<String, String> {
    if last <= 0 { return download(site, user, MAX_GAMES, speed); }
    if !valid_user(user) { return Err("Invalid user name".into()); }
    if !valid_speed(speed) { return Err("Invalid speed class".into()); }
    let mut games: Vec<String> = vec![];
    match site {
        "lichess" => {
            // A correspondence game is listed from its start, but it can only be downloaded when it is over: these are
            // asked for from three months earlier. The oldest come first, so that nothing is left out when there are
            // more than fit in one answer; the next update then goes on from there.
            const DAYS_90: i64 = 90 * 86400;
            let mut asks = vec![(speed, if speed == "correspondence" { last - DAYS_90 } else { last })];
            if speed.is_empty() { asks.push(("correspondence", last - DAYS_90)); }
            for (sp, from) in asks {
                let pgn = curl(&update_url(user, sp, from), "application/x-chess-pgn")?;
                games.extend(split_games(&pgn).into_iter().map(str::to_string));
                // the next update goes on from the newest game, which must not come from the second question then
                if games.len() >= MAX_GAMES as usize { break; }
            }
        }
        "chesscom" => {
            let user = user.to_ascii_lowercase();
            let list = curl(&format!("https://api.chess.com/pub/player/{user}/games/archives"), "application/json")?;
            for month in months_from(chesscom_months(&list), last) {
                let pgn = curl(&format!("{month}/pgn"), "application/x-chess-pgn")?;
                games.extend(split_games(&pgn).into_iter().filter(|g| speed.is_empty() || speed_of(g) == speed).map(str::to_string));
            }
            games.reverse();
        }
        _ => return Err("Unknown site".into()),
    }
    games.sort_by_key(|g| std::cmp::Reverse(crate::accounts::played(g)));
    Ok(games.join("\n\n"))
}

fn update_url(user: &str, speed: &str, from: i64) -> String {
    // Lichess takes no time before its first game
    format!("{}&since={}&sort=dateAsc", lichess_url(user, MAX_GAMES, speed), (from * 1000).max(1_356_998_400_070))
}

/// The archives from the month of `last` on. An address ends in "/2026/12".
fn months_from(months: Vec<String>, last: i64) -> Vec<String> {
    let from = crate::accounts::month_of(last);
    months.into_iter().filter(|m| m.len() > 7 && m.is_char_boundary(m.len() - 7) && m[m.len() - 7..] >= *from).collect()
}

/// At most `max` games from Chess.com, newest first
fn chesscom_games(user: &str, max: u32, speed: &str) -> Result<Vec<String>, String> {
    let user = user.to_ascii_lowercase();
    let list = curl(&format!("https://api.chess.com/pub/player/{user}/games/archives"), "application/json")?;
    let months = chesscom_months(&list);
    let mut games: Vec<String> = Vec::new();
    for month in months.iter().rev() {
        let pgn = curl(&format!("{month}/pgn"), "application/x-chess-pgn")?;
        // a month is listed from oldest to newest, so start at the end
        for g in split_games(&pgn).into_iter().rev() {
            if speed.is_empty() || speed_of(g) == speed {
                games.push(g.to_string());
                if games.len() as u32 >= max {
                    return Ok(games);
                }
            }
        }
    }
    Ok(games)
}

/// Downloads games and returns them as one PGN text, the newest game first.
pub fn download(site: &str, user: &str, max: u32, speed: &str) -> Result<String, String> {
    if !valid_user(user) {
        return Err("Invalid user name".into());
    }
    if !valid_speed(speed) {
        return Err("Invalid speed class".into());
    }
    let max = max.clamp(1, MAX_GAMES);
    let games: Vec<String> = match site {
        "lichess" => {
            let pgn = curl(&lichess_url(user, max, speed), "application/x-chess-pgn")?;
            split_games(&pgn).into_iter().map(str::to_string).collect()
        }
        "chesscom" => chesscom_games(user, max, speed)?,
        _ => return Err("Unknown site".into()),
    };
    if games.is_empty() {
        return Err("No games match these criteria".into());
    }
    Ok(games.join("\n\n") + "\n")
}





// ------------------------------------------------------------------ live analysis (Live tab) Only tournament
// broadcasts are followed. Online games in progress (on Lichess or Chess.com) are not fetched at all, so the app
// cannot be used to get help from an engine during such a game. The UI passes the id of a broadcast round or
// tournament, which is checked. The address is put together here from fixed parts, so the UI cannot make the app
// fetch any other one.

/// The id of a broadcast round or tournament on Lichess: exactly 8 letters or digits
pub fn valid_lichess_id(id: &str) -> bool {
    id.len() == 8 && id.bytes().all(|b| b.is_ascii_alphanumeric())
}

/// "round": all games of a broadcast round (PGN). "tour": a broadcast tournament with its rounds (JSON). "info": the
/// tournament of a round (JSON), so that its tier can be checked before it is followed; the two dashes stand for
/// names in the address that Lichess ignores. Every other kind is refused.
pub fn live_url(kind: &str, id: &str) -> Option<String> {
    if !valid_lichess_id(id) {
        return None;
    }
    match kind {
        "round" => Some(format!("https://lichess.org/api/broadcast/round/{id}.pgn")),
        "tour" => Some(format!("https://lichess.org/api/broadcast/{id}")),
        "info" => Some(format!("https://lichess.org/api/broadcast/-/-/{id}")),
        _ => None,
    }
}

/// Fetches a broadcast round (PGN) or tournament (JSON) for the Live tab.
pub fn live_fetch(kind: &str, id: &str) -> Result<String, String> {
    let url = live_url(kind, id).ok_or_else(|| "Only Lichess tournament broadcasts can be followed".to_string())?;
    let accept = if kind != "round" { "application/json" } else { "application/x-chess-pgn" };
    curl_timed(&url, accept, 30)
}

/// A page of text from one of the allowed addresses, for the update of the titled players' games (tdfetch.rs)
pub fn fetch_text(url: &str, accept: &str, max_time: u32) -> Result<String, String> { curl_timed(url, accept, max_time) }

/// The current official broadcasts (JSON), as listed on lichess.org/broadcast
pub fn broadcast_top() -> Result<String, String> { curl_timed("https://lichess.org/api/broadcast/top", "application/json", 20) }

/// The answer of the Lichess tablebase (JSON) for a position with up to 7 pieces
pub fn tablebase(fen: &str) -> Result<String, String> {
    let url = tablebase_url(fen).ok_or_else(|| "Not a tablebase position (2 to 7 pieces)".to_string())?;
    curl_timed(&url, "application/json", 20)
}

/// Any of these requests on its own thread. Poll `try_take` every frame.
pub struct Job { rx: std::sync::mpsc::Receiver<Result<String, String>> }
impl Job {
    pub fn start(f: impl FnOnce() -> Result<String, String> + Send + 'static, wake: impl Fn() + Send + 'static) -> Job {
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || { let _ = tx.send(f()); wake(); });
        Job { rx }
    }
    pub fn try_take(&self) -> Option<Result<String, String>> {
        match self.rx.try_recv() { Ok(r) => Some(r), Err(std::sync::mpsc::TryRecvError::Empty) => None, Err(_) => Some(Err("internal error".into())) }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn studies_and_games_are_known_by_their_links() {
        for l in ["https://lichess.org/study/aB3dEf9h", " https://lichess.org/study/aB3dEf9h/ijklmnop#12 ", "lichess.org/study/aB3dEf9h?x=1", "http://lichess.org/study/embed/aB3dEf9h/ijklmnop", "https://lichess.org/study/aB3dEf9h.pgn"] {
            assert_eq!(link(l), Some(Link::Study("aB3dEf9h")), "{l}");
        }
        for l in ["", "aB3dEf9h", "https://lichess.org/study/by/someone", "https://lichess.org/study/topic/x", "https://lichess.org/study/aB3dEf9", "https://lichess.org/training", "https://lichess.org/training/aB3dE", "https://lichess.org/analysis", "https://lichess.org/aB3dEf9", "https://lichess.org/@/aB3dEf9h", "https://www.chess.com/game/live/12345678", "https://example.org/lichess.org/study/aB3dEf9h", "https://lichess.org/study/aB3d%2f9h"] {
            assert_eq!(link(l), None, "{l}");
        }
        for l in ["https://lichess.org/aB3dEf9h", "lichess.org/aB3dEf9h/black#31", "https://lichess.org/aB3dEf9hXyZ1", "https://lichess.org/embed/game/aB3dEf9h?theme=auto", "https://lichess.org/aB3dEf9h/white/", "https://lichess.org/game/aB3dEf9h", "https://lichess.org/game/aB3dEf9h/black#31"] {
            assert_eq!(link(l), Some(Link::Game("aB3dEf9h")), "{l}");
        }
        assert!(allowed_url("https://lichess.org/game/export/aB3dEf9h?clocks=true") && !allowed_url("https://lichess.org/game/export/_ids?x") && !allowed_url("https://lichess.org/game/export/aB3dEf9h"));
        let over = |r: &str, v: &str| finished(format!("[Event \"x\"]\n[Result \"{r}\"]\n[Variant \"{v}\"]\n\n1. e4 {r}"));
        assert!(over("1-0", "Standard").is_ok() && over("*", "Standard").is_err() && over("0-1", "Horde").is_err() && finished(String::new()).is_err());
        assert!(allowed_url("https://lichess.org/api/study/aB3dEf9h.pgn") && !allowed_url("https://lichess.org/api/study/by/someone/export.pgn") && !allowed_url("https://lichess.org/api/study/../x.pgn"));
        assert!(study("../../x").is_err());
        let game = |v: &str| format!("[Event \"S: {v}\"]\n[Variant \"{v}\"]\n\n1. e4 *");
        let all = [game("Standard"), game("Atomic"), game("From Position")].join("\n\n\n");
        let got = study_games(&all).unwrap();
        assert_eq!((split_games(&got).len(), got.contains("Atomic")), (2, false));
        assert!(study_games(&game("Horde")).is_err() && study_games("").is_err());
    }

    #[test]
    fn names_speeds_and_games() {
        assert!(valid_user("DrNykterstein") && valid_user("a_b-9") && !valid_user("x") && !valid_user("a b") && !valid_user("../x"));
        assert!(valid_speed("") && valid_speed("blitz") && !valid_speed("ultra"));
        assert_eq!(lichess_url("abc", 50, "rapid"), "https://lichess.org/api/games/user/abc?max=50&clocks=true&evals=false&opening=true&literate=false&perfType=rapid");
        let pgn = "[Event \"a\"]\n\n1. e4 *\n\n[Event \"b\"]\n[TimeControl \"180+2\"]\n\n1. d4 *\n";
        let g = split_games(pgn);
        assert_eq!(g.len(), 2);
        assert_eq!(speed_of(g[1]), "blitz");
        assert_eq!(chesscom_months(r#"{"archives":["https://api.chess.com/pub/player/x/games/2024/01","https://api.chess.com/pub/player/x/games/2024/02"]}"#).len(), 2);
    }

    #[test]
    fn what_curl_says() {
        assert!(timed_out("curl: (28) Operation timed out after 30001 milliseconds with 0 bytes received") && !timed_out("curl: (28) Connection timed out after 5000 ms"));
        assert!(site_error("curl: (22) The requested URL returned error: 503") && !site_error("curl: (22) The requested URL returned error: 404"));
        // the bytes of a download that broke off are no answer of the site
        for n in ["4041234", "4291234", "4031234"] {
            let e = format!("curl: (28) Operation timed out after 30001 milliseconds with {n} out of 52000000 bytes received");
            assert!(curl_error(&e) == "The site did not answer in time" && !refused(&e), "{n}");
        }
        assert!(curl_error("curl: (22) The requested URL returned error: 404").starts_with("Not found") && refused("curl: (56) CONNECT tunnel failed, response 403"));
    }

    #[test]
    fn an_update_asks_from_the_newest_game() {
        let u = update_url("abc", "blitz", 1_797_935_405);
        assert_eq!(u, "https://lichess.org/api/games/user/abc?max=5000&clocks=true&evals=false&opening=true&literate=false&perfType=blitz&since=1797935405000&sort=dateAsc");
        assert!(allowed_url(&u));
        assert!(update_url("abc", "", 5).contains("&since=1356998400070&"));
        let m = |x: &str| format!("https://api.chess.com/pub/player/x/games/{x}");
        assert_eq!(months_from(vec![m("2025/12"), m("2026/11"), m("2026/12"), m("2027/01")], 1_797_935_405), [m("2026/12"), m("2027/01")]);
    }

    #[test]
    fn live_follows_broadcasts_only() {
        assert!(allowed_url("https://lichess.org/broadcast/qfkdt8mn/players") && !allowed_url("https://lichess.org/broadcast/x/../y/players") && !allowed_url("https://lichess.org/broadcast/qfkdt8mn"));
        assert_eq!(live_url("round", "53776lFR").as_deref(), Some("https://lichess.org/api/broadcast/round/53776lFR.pgn"));
        assert_eq!(live_url("tour", "AbCd1234").as_deref(), Some("https://lichess.org/api/broadcast/AbCd1234"));
        assert_eq!(live_url("info", "AbCd1234").as_deref(), Some("https://lichess.org/api/broadcast/-/-/AbCd1234"));
        for kind in ["game", "user", "tv", "cclive", "ccdaily", ""] {
            assert_eq!(live_url(kind, "q7ZvsdUF"), None, "{kind} must be refused");
        }
        assert_eq!(live_url("round", "../x/abc"), None);
        assert!(!allowed_url("https://lichess.org/game/export/q7ZvsdUF"));
        assert!(!allowed_url("https://lichess.org/api/user/someone/current-game"));
        assert!(!allowed_url("https://www.chess.com/callback/live/game/123"));
    }
}

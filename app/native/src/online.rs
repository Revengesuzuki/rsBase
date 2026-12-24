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

fn allowed_url(url: &str) -> bool {
    url.starts_with("https://lichess.org/api/games/user/")
        || url.starts_with("https://lichess.org/api/broadcast/")
        || url.strip_prefix("https://lichess.org/broadcast/").and_then(|r| r.strip_suffix("/players")).is_some_and(valid_lichess_id)
        || url.starts_with("https://api.chess.com/pub/player/")
        || url.starts_with("https://tablebase.lichess.ovh/standard?fen=")
        || url == LATEST_URL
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

/// What curl's error text means: the site or a proxy answered 403, or nothing answered at all
pub(crate) fn refused(err: &str) -> bool { err.contains(" 403") }
pub(crate) fn no_connection(err: &str) -> bool {
    ["Could not resolve", "Failed to connect", "Couldn't connect", "Could not connect", "Connection timed out"].iter().any(|x| err.contains(x))
}

/// curl gave up because of --max-time
fn timed_out(err: &str) -> bool { err.contains("Operation timed out") || err.contains("Operation too slow") }
/// An error of the site itself (500 to 599)
fn site_error(err: &str) -> bool { err.split("returned error: ").nth(1).is_some_and(|c| c.starts_with('5')) }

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
        let err = String::from_utf8_lossy(&out.stderr);
        return Err(if err.contains("404") {
            "Not found (check the link or the user name)".into()
        } else if err.contains("429") {
            "The site received too many requests; try again in a minute".into()
        } else if refused(&err) {
            REFUSED.into()
        } else if no_connection(&err) {
            "No internet connection, or the site cannot be reached".into()
        } else if timed_out(&err) {
            "The site did not answer in time".into()
        } else if site_error(&err) {
            "The site has a problem at the moment; try again later".into()
        } else {
            format!("Download failed: {}", err.trim())
        });
    }
    if out.stdout.len() > MAX_BYTES {
        return Err("Response too large".into());
    }
    Ok(String::from_utf8_lossy(&out.stdout).into_owned())
}

const LATEST_URL: &str = "https://api.github.com/repos/Revengesuzuki/rsBase/releases/latest";

/// "v1.2.3" or "1.2.3" as numbers. None for a pre-release and anything else.
fn version_numbers(v: &str) -> Option<[u32; 3]> {
    let mut it = v.strip_prefix('v').unwrap_or(v).split('.').map(|x| if x.bytes().all(|b| b.is_ascii_digit()) { x.parse().ok() } else { None });
    let n = [it.next()??, it.next()??, it.next()??];
    if it.next().is_none() { Some(n) } else { None }
}

/// The version in GitHub's answer if it is newer than `own` (a pre-release of a version is older than the version).
fn newer(json: &str, own: &str) -> Result<Option<String>, String> {
    let v: serde_json::Value = serde_json::from_str(json).map_err(|_| "The answer could not be read".to_string())?;
    let latest = v["tag_name"].as_str().and_then(version_numbers).ok_or("The answer could not be read")?;
    let mine = version_numbers(own.split('-').next().unwrap_or(own)).ok_or("The answer could not be read")?;
    let is_newer = latest > mine || latest == mine && own.contains('-');
    Ok(is_newer.then(|| format!("{}.{}.{}", latest[0], latest[1], latest[2])))
}

/// Asks GitHub for the newest version, only when the user clicks "Check for updates".
pub struct UpdateCheck { rx: std::sync::mpsc::Receiver<Result<Option<String>, String>> }

impl UpdateCheck {
    pub fn start(wake: impl Fn() + Send + 'static) -> UpdateCheck {
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            let r = curl_timed(LATEST_URL, "application/vnd.github+json", 20).and_then(|j| newer(&j, env!("CARGO_PKG_VERSION")));
            let _ = tx.send(r);
            wake();
        });
        UpdateCheck { rx }
    }
    pub fn try_take(&self) -> Option<Result<Option<String>, String>> {
        match self.rx.try_recv() { Ok(r) => Some(r), Err(std::sync::mpsc::TryRecvError::Empty) => None, Err(_) => Some(Err("internal error".into())) }
    }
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

/// Splits a PGN text into games, at the lines that start with "[Event ".
pub fn split_games(pgn: &str) -> Vec<&str> {
    let mut starts: Vec<usize> = Vec::new();
    if pgn.starts_with("[Event ") {
        starts.push(0);
    }
    let mut from = 0;
    while let Some(i) = pgn[from..].find("\n[Event ") {
        starts.push(from + i + 1);
        from += i + 1;
    }
    let mut games = Vec::with_capacity(starts.len());
    for (k, &s) in starts.iter().enumerate() {
        let e = starts.get(k + 1).copied().unwrap_or(pgn.len());
        let g = pgn[s..e].trim();
        if !g.is_empty() {
            games.push(g);
        }
    }
    games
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
    fn only_a_newer_version_is_an_update() {
        let a = |tag: &str, own: &str| newer(&format!(r#"{{"tag_name": "{tag}"}}"#), own);
        assert_eq!(a("v1.1.0", "1.0.0"), Ok(Some("1.1.0".into())));
        assert_eq!(a("v1.10.0", "1.9.3"), Ok(Some("1.10.0".into())));
        assert_eq!(a("v1.0.0", "1.0.0"), Ok(None));
        assert_eq!(a("v1.0.0", "1.1.0"), Ok(None));
        assert_eq!(a("v1.1.0", "1.1.0-rc.1"), Ok(Some("1.1.0".into())));
        for bad in ["nets-1", "v1.1", "v1.1.0.1", "v1.1.0-rc.1", "v1.+1.0", ""] { assert!(a(bad, "1.0.0").is_err(), "{bad}"); }
        assert!(newer("not json", "1.0.0").is_err());
        assert!(allowed_url(LATEST_URL) && !allowed_url("https://api.github.com/user"));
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

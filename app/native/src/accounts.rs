// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The user's accounts on Lichess and Chess.com, whose games are kept in a PGN file of their own and brought up to
//! date with a click. An update asks only for what came after the newest game; games that are already known, also
//! those the user has deleted from the file since, are not added again. What the user wrote into the file stays.

use std::collections::HashSet;

use crate::online::{header, split_games};

pub const STORE_KEY: &str = "rsbase.accounts";

#[derive(Clone, Debug, Default, PartialEq, serde::Serialize, serde::Deserialize)]
#[serde(default)]
pub struct Account {
    pub path: String,
    /// "lichess" or "chesscom"
    pub site: String,
    pub user: String,
    /// "" for all speeds
    pub speed: String,
    /// when the newest game was played, in seconds since 1970 (UTC)
    pub last: i64,
    /// when the site was last asked
    pub checked: i64,
}

pub fn parse(store: Option<&str>) -> Vec<Account> { store.and_then(|x| serde_json::from_str(x).ok()).unwrap_or_default() }

/// Days since 1970-01-01
fn days(y: i64, m: i64, d: i64) -> i64 {
    let y = if m <= 2 { y - 1 } else { y };
    let era = y.div_euclid(400);
    let yoe = y - era * 400;
    let doy = (153 * (if m > 2 { m - 3 } else { m + 9 }) + 2) / 5 + d - 1;
    era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468
}

/// What the game is called on its site: the end of its address, "q7ZvsdUF" or "live/123456789"
pub fn game_id(game: &str) -> Option<String> {
    // "live/123456789", or "daily/" and 36 characters
    let ok = |id: &str| (6..=64).contains(&id.len()) && id.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'/' || b == b'-');
    let at = |tag: &str, start: &str| header(game, tag).and_then(|x| x.strip_prefix(start)).map(str::to_string);
    // the first eight letters are the game, the rest of a Lichess address says who looks at it: "q7ZvsdUF/black", or four
    // more letters for a player. Since December 2026 the address can be "game/q7ZvsdUF". "study/..." and "broadcast/..."
    // are no games, and their chapters no copies of one.
    let lichess = |x: String| x.strip_prefix("game/").unwrap_or(&x).split(['/', '#', '?']).next().filter(|g| matches!(g.len(), 8 | 12) && g.bytes().all(|b| b.is_ascii_alphanumeric()) && !["analysis", "training"].contains(g)).map(|g| g[..8].to_string());
    at("Site", "https://lichess.org/").and_then(lichess).or_else(|| at("Link", "https://www.chess.com/game/")).filter(|x| ok(x))
}

/// When a game was played, in seconds since 1970 (UTC). A game of Chess.com counts from its end.
pub fn played(game: &str) -> Option<i64> {
    let ends = header(game, "Link").is_some();
    let pick = |a: &str, b: &str| if ends { header(game, a).or_else(|| header(game, b)) } else { header(game, b) };
    let mut d = pick("EndDate", "UTCDate").or_else(|| header(game, "Date"))?.split('.').map(|x| x.parse::<i64>().ok());
    let (y, m, day) = (d.next()??, d.next()??, d.next()??);
    if !(1970..=9999).contains(&y) || !(1..=12).contains(&m) || !(1..=31).contains(&day) { return None; }
    // the end time of Chess.com carries a zone ("12:30:00 GMT+0000"), so only the day of it is used
    let t = if ends { 0 } else { header(game, "UTCTime").map(|x| x.split(':').filter_map(|v| v.parse::<i64>().ok()).fold(0, |a, v| a * 60 + v)).unwrap_or(0) };
    Some(days(y, m, day) * 86400 + t)
}

pub fn newest(pgn: &str) -> i64 { split_games(pgn).into_iter().filter_map(played).max().unwrap_or(0) }

/// "2026/12" for the archive of the month
pub fn month_of(secs: i64) -> String {
    let (y, m, _) = crate::app::modes::civil(secs.div_euclid(86400));
    format!("{y:04}/{m:02}")
}

/// The names of the games that were downloaded before, kept next to the PGN file, so that a game the user deletes
/// does not come back
fn known_path(pgn: &str) -> std::path::PathBuf { format!("{pgn}.known").into() }

/// Adds downloaded games to the text of a file, before the games that are there. Returns the new text and the number
/// of games added.
fn merge(old: &str, fresh: &str, known: &mut HashSet<String>) -> (String, usize) {
    known.extend(split_games(old).into_iter().filter_map(game_id));
    let add: Vec<&str> = split_games(fresh).into_iter().filter(|g| game_id(g).is_none_or(|id| known.insert(id))).collect();
    if add.is_empty() { return (old.to_string(), 0); }
    (format!("{}\n\n{}", add.join("\n\n"), old), add.len())
}

/// Writes the downloaded games into the file of the account. Returns how many are new.
pub fn store(a: &mut Account, fresh: &str, now: i64) -> Result<usize, String> {
    let p = std::path::Path::new(&a.path);
    if let Some(d) = p.parent() { std::fs::create_dir_all(d).map_err(|e| e.to_string())?; }
    let old = match std::fs::read(p) {
        Ok(b) => crate::app::mygames::decode(b),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => String::new(),
        Err(e) => return Err(e.to_string()),
    };
    let mut known: HashSet<String> = std::fs::read_to_string(known_path(&a.path)).unwrap_or_default().lines().map(str::to_string).collect();
    let (text, n) = merge(&old, fresh, &mut known);
    if n > 0 {
        crate::settings::write_atomic(p, &text).map_err(|e| e.to_string())?;
        let mut ids: Vec<String> = known.into_iter().collect();
        ids.sort();
        // without this list only deleted games would come back, so an error here is not worth a message
        let _ = crate::settings::write_atomic(&known_path(&a.path), &(ids.join("\n") + "\n"));
    }
    a.last = a.last.max(newest(fresh));
    a.checked = now;
    Ok(n)
}

/// The file for a new account in the data folder
pub fn file_for(site: &str, user: &str, speed: &str) -> String {
    let name = if site == "chesscom" { "Chess.com" } else { "Lichess" };
    let sp = if speed.is_empty() { String::new() } else { format!(" ({speed})") };
    crate::settings::data_dir().join("online").join(format!("{name} - {}{sp}.pgn", user.to_lowercase())).to_string_lossy().to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn li(id: &str, d: &str, t: &str) -> String { format!("[Event \"Rated blitz game\"]\n[Site \"https://lichess.org/{id}\"]\n[UTCDate \"{d}\"]\n[UTCTime \"{t}\"]\n\n1. e4 *") }

    #[test]
    fn names_and_times() {
        let g = li("q7ZvsdUF", "2026.12.22", "10:30:05");
        assert_eq!(game_id(&g).as_deref(), Some("q7ZvsdUF"));
        assert_eq!(played(&g), Some(1_797_935_405));
        assert_eq!(month_of(1_797_935_405), "2026/12");
        for (site, id) in [("q7ZvsdUF/black", Some("q7ZvsdUF")), ("q7ZvsdUFabcd", Some("q7ZvsdUF")), ("q7ZvsdUF#12", Some("q7ZvsdUF")), ("game/q7ZvsdUF", Some("q7ZvsdUF")), ("game/q7ZvsdUFabcd/white", Some("q7ZvsdUF")), ("game/export/q7ZvsdUF", None), ("study/AbCdEfGh/IjKlMnOp", None), ("broadcast/x/y/AbCdEfGh", None), ("analysis", None)] {
            assert_eq!(game_id(&li(site, "2026.12.22", "10:30:05")).as_deref(), id, "{site}");
        }
        let c = "[Event \"Live Chess\"]\n[Site \"Chess.com\"]\n[Date \"2024.01.31\"]\n[UTCDate \"2024.01.31\"]\n[UTCTime \"23:59:00\"]\n[EndDate \"2024.02.01\"]\n[Link \"https://www.chess.com/game/live/123456789\"]\n\n1. d4 *";
        assert_eq!(game_id(c).as_deref(), Some("live/123456789"));
        let daily = r#"[Link "https://www.chess.com/game/daily/804c837c-ed98-11f1-961a-f1d1c101000b"]"#;
        assert_eq!(game_id(daily).as_deref(), Some("daily/804c837c-ed98-11f1-961a-f1d1c101000b"));
        assert_eq!(month_of(played(c).unwrap()), "2024/02");
        assert_eq!(played("[Event \"x\"]\n[Date \"????.??.??\"]\n\n*"), None);
        assert_eq!(days(1970, 1, 1), 0);
        assert_eq!(days(2000, 2, 29), 11016);
    }

    #[test]
    fn an_update_adds_only_new_games() {
        let dir = std::env::temp_dir().join(format!("rsbase-accounts-{}", std::process::id()));
        let mut a = Account { path: dir.join("a.pgn").to_string_lossy().to_string(), site: "lichess".into(), ..Default::default() };
        let (g1, g2, g3) = (li("aaaaaaaa", "2026.01.01", "10:00:00"), li("bbbbbbbb", "2026.01.02", "10:00:00"), li("cccccccc", "2026.01.03", "10:00:00"));
        assert_eq!(store(&mut a, &format!("{g2}\n\n{g1}\n"), 5), Ok(2));
        assert_eq!((a.last, a.checked), (played(&g2).unwrap(), 5));
        // the user deletes the first game and writes a comment into the second one
        std::fs::write(&a.path, g2.replace("1. e4", "1. e4 { mine }")).unwrap();
        assert_eq!(store(&mut a, &format!("{g3}\n\n{g2}\n\n{g1}\n"), 6), Ok(1));
        let t = std::fs::read_to_string(&a.path).unwrap();
        assert_eq!(split_games(&t).into_iter().filter_map(game_id).collect::<Vec<_>>(), ["cccccccc", "bbbbbbbb"]);
        assert!(t.contains("{ mine }"));
        // nothing new: the file is not touched
        let before = std::fs::metadata(&a.path).unwrap().modified().unwrap();
        assert_eq!(store(&mut a, &g3, 7), Ok(0));
        assert_eq!(std::fs::metadata(&a.path).unwrap().modified().unwrap(), before);
        let _ = std::fs::remove_dir_all(dir);
    }
}

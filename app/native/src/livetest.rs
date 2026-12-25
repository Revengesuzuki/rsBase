// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The downloads against the real sites. Every other test uses sample answers, which cannot tell that a site has
//! changed its files or addresses. They need the internet, so they are ignored in a normal run; live.yml runs them:
//!   cargo test --release livetest -- --ignored --nocapture --test-threads=1
//! RSBASE_LIVE_DIR: where the downloaded files go (they stay there for the checks after the tests).

use std::path::PathBuf;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use crate::online::{header, split_games};
use crate::{accounts, amfetch, online, pzfetch, tbfetch, tdfetch};

fn dir(name: &str) -> PathBuf {
    let d = std::env::var_os("RSBASE_LIVE_DIR").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join("rsbase-live")).join(name);
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).unwrap();
    d
}
fn now_ms() -> i64 { SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_millis() as i64 }

/// Asks every half second until `done` has an answer.
fn wait<T>(minutes: u64, mut done: impl FnMut() -> Option<T>) -> T {
    let t = Instant::now();
    loop {
        if let Some(x) = done() { return x; }
        assert!(t.elapsed() < Duration::from_secs(60 * minutes), "not finished after {minutes} minutes");
        std::thread::sleep(Duration::from_millis(500));
    }
}

fn amateur(name: &str, choice: amfetch::Choice, minutes: u64) -> amfetch::Have {
    let (d, t) = (dir(name), Instant::now());
    let f = amfetch::AmFetch::start(d.clone(), choice, now_ms(), || {});
    let mut read = 0;
    let have = wait(minutes, || match f.stage() {
        amfetch::Stage::Reading(_, bytes, _) => { read = bytes; None }
        amfetch::Stage::Ready(h) => Some(h),
        s => panic!("{name}: {s:?}"),
    });
    println!("{name}: {} games of {} in {:.0} s, about {} MB read", have.choice.games, have.month, t.elapsed().as_secs_f64(), read >> 20);
    let text = std::fs::read_to_string(&have.path).unwrap();
    let games = split_games(&text);
    assert_eq!(games.len(), have.choice.games as usize);
    let mut days = std::collections::BTreeSet::new();
    for g in &games {
        for k in ["WhiteElo", "BlackElo"] { let e: u32 = header(g, k).unwrap().parse().unwrap(); assert!((choice.from..=choice.to).contains(&e), "{g}"); }
        assert!(header(g, "Site").unwrap().starts_with("https://lichess.org/"), "{g}");
        assert!(!g.contains('{') && !g.contains("%clk"), "{g}");
        days.insert(header(g, "Date").unwrap().to_string());
    }
    // new players start at 1500; if many are left, the filter for them does not work
    let new = games.iter().filter(|g| header(g, "WhiteElo") == Some("1500") || header(g, "BlackElo") == Some("1500")).count();
    println!("{name}: {new} games with a rating of 1500");
    println!("{name}: days {:?} to {:?}\n{}", days.first(), days.last(), games[0]);
    amfetch::remember(&have, "").unwrap();
    assert_eq!(amfetch::on_disk(&d).as_ref(), Some(&have));
    have
}

/// What the dialog offers first: 50,000 games around the middle of the ratings
#[test]
#[ignore]
fn amateur_games() {
    let h = amateur("amateur", amfetch::Choice { from: 1400, to: 1599, blitz: true, slow: true, games: 50_000 }, 30);
    assert_eq!(h.choice.games, 50_000);
}

/// A range far from the middle, slow games only: ends at the limit of what is read, or with fewer games
#[test]
#[ignore]
fn rare_range_of_amateur_games() {
    amateur("rare", amfetch::Choice { from: 2200, to: 2399, blitz: false, slow: true, games: 5_000 }, 80);
}

/// "Keep these games" in the middle of a download
#[test]
#[ignore]
fn amateur_games_kept_early() {
    let d = dir("early");
    let f = amfetch::AmFetch::start(d, amfetch::Choice { from: 1600, to: 1799, blitz: true, slow: true, games: 100_000 }, now_ms(), || {});
    let have = wait(10, || match f.stage() {
        amfetch::Stage::Reading(_, _, n) => { if n >= amfetch::WORTH_KEEPING { f.enough(); } None }
        amfetch::Stage::Ready(h) => Some(h),
        s => panic!("early: {s:?}"),
    });
    let games = split_games(&std::fs::read_to_string(&have.path).unwrap()).len();
    println!("early: {games} games kept");
    assert!(games == have.choice.games as usize && (amfetch::WORTH_KEEPING as usize..100_000).contains(&games));
}

/// The games of an account, then "Get new games" as if the newest ones had not been there yet
fn account(site: &str, user: &str, speed: &str) {
    let first = online::download(site, user, 30, speed).unwrap();
    let games = split_games(&first);
    println!("{site}: {} games of {user}, the newest:\n{}", games.len(), games[0]);
    assert_eq!(games.len(), 30);
    for g in &games {
        assert!(accounts::game_id(g).is_some() && accounts::played(g).is_some(), "{g}");
        assert!(speed.is_empty() || online::speed_of(g) == speed, "{g}");
    }
    // the ten oldest are in the file
    let mut a = accounts::Account { path: dir(site).join("games.pgn").to_string_lossy().into(), site: site.into(), user: user.into(), speed: speed.into(), ..Default::default() };
    assert_eq!(accounts::store(&mut a, &games[20..].join("\n\n"), 1).unwrap(), 10);
    let fresh = online::update(site, user, speed, a.last).unwrap();
    let n = accounts::store(&mut a, &fresh, 2).unwrap();
    println!("{site}: {} games since {}, {n} of them new", split_games(&fresh).len(), a.last);
    assert!(n >= 20);
    // everything the first download brought is there now, and a second update adds nothing old
    let text = std::fs::read_to_string(&a.path).unwrap();
    let have: Vec<_> = split_games(&text).into_iter().filter_map(accounts::game_id).collect();
    for g in &games { assert!(have.contains(&accounts::game_id(g).unwrap())); }
    let again = online::update(site, user, speed, a.last).unwrap();
    assert!(accounts::store(&mut a, &again, 3).unwrap() <= 3);
}

#[test]
#[ignore]
fn lichess_account() { account("lichess", "thibault", ""); }

#[test]
#[ignore]
fn chesscom_account() { account("chesscom", "erik", ""); }

/// GitHub's machines share their addresses, so Lichess may already have had enough of this one. Its rule is to wait a
/// minute, which is also what the app tells the user. Another machine may use the address up again meanwhile, so the
/// pauses grow: 1, 2, 4 and 8 minutes.
fn patient(what: &str, f: impl Fn() -> Result<String, String>) -> String {
    for minutes in [1, 2, 4, 8] {
        match f() {
            Err(m) if m.contains("too many requests") => { println!("{what}: {m}"); std::thread::sleep(Duration::from_secs(60 * minutes + 5)); }
            r => return r.unwrap_or_else(|m| panic!("{what}: {m}")),
        }
    }
    f().unwrap_or_else(|m| panic!("{what}: {m}"))
}

#[test]
#[ignore]
fn lichess_pages() {
    let top: serde_json::Value = serde_json::from_str(&patient("list of broadcasts", online::broadcast_top)).unwrap();
    let past = top["past"]["currentPageResults"].as_array().expect("finished broadcasts");
    println!("broadcasts: {} active, {} finished", top["active"].as_array().map_or(0, |a| a.len()), past.len());
    let (tour, round) = (past[0]["tour"]["id"].as_str().unwrap(), past[0]["round"]["id"].as_str().unwrap());
    assert!(patient("tournament", || online::live_fetch("tour", tour)).contains(round));
    assert!(patient("about the round", || online::live_fetch("info", round)).contains(tour));
    let pgn = patient("games of the round", || online::live_fetch("round", round));
    println!("round {round}: {} games", split_games(&pgn).len());
    assert!(!split_games(&pgn).is_empty());
    let t: serde_json::Value = serde_json::from_str(&patient("tablebase", || online::tablebase("8/8/8/8/8/4k3/4p3/4K3 w - - 0 1"))).unwrap();
    assert_eq!(t["category"].as_str(), Some("draw"));
}

/// The newest public study of the person who started Lichess. A fixed one can become private at any time.
#[test]
#[ignore]
fn lichess_study() {
    let list = std::process::Command::new("curl").args(["-sSfL", "-m", "30", "https://lichess.org/api/study/by/thibault"]).output().unwrap();
    let list = String::from_utf8_lossy(&list.stdout).to_string();
    let ids: Vec<String> = list.lines().filter_map(|l| Some(serde_json::from_str::<serde_json::Value>(l).ok()?["id"].as_str()?.to_string())).collect();
    println!("{} studies", ids.len());
    let pgn = patient("study", || online::study(&ids[0]));
    let games = split_games(&pgn);
    println!("study: {} chapters, the first:\n{}", games.len(), games[0]);
    assert!(games.iter().all(|g| header(g, "Event").is_some()));
    let (read, _) = crate::chess::pgn::parse_pgn(&pgn);
    assert_eq!(read.len(), games.len());
    assert!(online::study("aaaaaaaa").unwrap_err().contains("this study"));
    // a finished game that the player's list names, by its link
    let list = patient("games", || online::download("lichess", "DrNykterstein", 1, ""));
    let link = header(&list, "Site").unwrap().to_string();
    let Some(online::Link::Game(id)) = online::link(&link) else { panic!("{link}") };
    let one = patient("game", || online::game(id));
    println!("{link}\n{one}");
    assert_eq!((header(&one, "Site"), header(&one, "White")), (header(&list, "Site"), header(&list, "White")));
    assert_eq!(crate::chess::pgn::parse_pgn(&one).0.len(), 1);
}

#[test]
#[ignore]
fn puzzle_file() {
    let t = Instant::now();
    let f = pzfetch::PzFetch::download(dir("puzzles"), || {});
    let csv = wait(30, || match f.stage() { pzfetch::Stage::Ready(p) => Some(p), s @ (pzfetch::Stage::Failed(_) | pzfetch::Stage::Cancelled) => panic!("{s:?}"), _ => None });
    let text = std::fs::read_to_string(&csv).unwrap();
    println!("puzzles: {} lines in {:.0} s\n{}", text.lines().count(), t.elapsed().as_secs_f64(), text.lines().take(2).collect::<Vec<_>>().join("\n"));
    assert!(text.starts_with("PuzzleId,FEN,Moves,Rating") && text.lines().count() > 1_000_000);
    let _ = std::fs::remove_file(csv);
}

#[test]
#[ignore]
fn endgame_tables() {
    let (d, t) = (dir("tables"), Instant::now());
    let f = tbfetch::TbFetch::start(d.clone(), || {});
    wait(45, || match f.stage() { tbfetch::Stage::Ready => Some(()), s @ (tbfetch::Stage::Failed(_) | tbfetch::Stage::Cancelled) => panic!("{s:?}"), _ => None });
    println!("tables: {} files in {:.0} s", std::fs::read_dir(tbfetch::dir(&d)).unwrap().count(), t.elapsed().as_secs_f64());
}

/// The titled players' games of the last weeks, as if the last update had been five days ago
#[test]
#[ignore]
fn titled_players() {
    let now = now_ms();
    let ago = now - 5 * 86_400_000;
    let known = tdfetch::Known { month: amfetch::months(now)[0].clone(), updated: tdfetch::day_of(ago), games: 1, ..Default::default() };
    let f = tdfetch::TdFetch::start(dir("titled"), known, now, || {});
    let t = Instant::now();
    let r = wait(40, || {
        // a quarter of an hour of tournaments is enough
        if t.elapsed() > Duration::from_secs(900) { f.cancel(); }
        match f.stage() { tdfetch::Stage::Ready(r) => Some(r), s @ (tdfetch::Stage::Failed(_) | tdfetch::Stage::Cancelled) => panic!("{s:?}"), _ => None }
    });
    println!("titled: {r:?} in {:.0} s", t.elapsed().as_secs_f64());
    assert!(r.tours > 0 || !r.months.is_empty());
}

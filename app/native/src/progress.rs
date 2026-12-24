// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! "Am I getting better?": the newer half of the player's analysed games against the older half. The figures are those
//! of the error report, one value per game.
//!
//! The rule for a clear change: with the mean values m1 and m2 of n1 and n2 games, and s the standard deviation of all
//! these values together, the means have to be more than CLEAR standard errors apart: |m2 - m1| > CLEAR * s *
//! sqrt(1/n1 + 1/n2). Every period needs MIN_GAMES values. For values that differ only by chance this happens to about
//! one figure in eighty, which matters because more than ten figures stand below each other.

use std::collections::{BTreeMap, HashMap, HashSet};

use crate::patterns::Pattern;
use crate::trainlogic::{ErrorReport, Worst};

/// So many games each period needs.
pub const MIN_GAMES: usize = 10;
pub const CLEAR: f64 = 2.5;
/// So many games of each period are shown for a figure.
const EXAMPLES: usize = 5;

/// A game of the report, as the comparison sees it
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Played {
    pub gid: u32,
    pub white: String,
    pub black: String,
    /// "2026.03.14", or empty when the game has no full date
    pub date: String,
    /// orders the games of one day
    pub time: String,
    pub result: String,
    /// 1, 0.5 or 0 for the player
    pub score: Option<f64>,
    pub accuracy: Option<f64>,
    pub errors: u32,
    /// mistakes and blunders in the groups of patterns.rs that came up in the game, also where there were none
    pub groups: BTreeMap<String, u32>,
    pub kinds: BTreeMap<String, u32>,
}

/// The date when it is a full one, else ""
pub fn full_date(d: &str) -> String {
    let p: Vec<&str> = d.trim().split('.').collect();
    let n = |i: usize, len: usize| p.get(i).filter(|x| x.len() == len && x.bytes().all(|b| b.is_ascii_digit())).and_then(|x| x.parse::<u32>().ok()).unwrap_or(0);
    if p.len() == 3 && n(0, 4) > 0 && (1..=12).contains(&n(1, 2)) && (1..=31).contains(&n(2, 2)) { p.join(".") } else { String::new() }
}

/// The points of the player for a result
pub fn score_of(result: &str, white: bool) -> Option<f64> {
    match result { "1/2-1/2" => Some(0.5), "1-0" => Some(if white { 1.0 } else { 0.0 }), "0-1" => Some(if white { 0.0 } else { 1.0 }), _ => None }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Verdict { Better, Worse, Unclear, TooFew }

/// The number of games with a value, and the mean of these values
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Mean { pub n: usize, pub mean: f64 }

fn mean(v: &[f64]) -> Mean { Mean { n: v.len(), mean: if v.is_empty() { 0.0 } else { v.iter().sum::<f64>() / v.len() as f64 } } }

/// Compares two sets of values with the rule above.
pub fn judge(before: &[f64], last: &[f64], more_is_better: bool) -> Verdict {
    if before.len() < MIN_GAMES || last.len() < MIN_GAMES { return Verdict::TooFew; }
    let all: Vec<f64> = before.iter().chain(last).copied().collect();
    let m = mean(&all).mean;
    let var = all.iter().map(|x| (x - m).powi(2)).sum::<f64>() / (all.len() - 1) as f64;
    let d = mean(last).mean - mean(before).mean;
    if d.abs() < 1e-9 || d.abs() <= CLEAR * (var * (1.0 / before.len() as f64 + 1.0 / last.len() as f64)).sqrt() { return Verdict::Unclear; }
    if (d > 0.0) == more_is_better { Verdict::Better } else { Verdict::Worse }
}

/// What a line of the comparison shows: the points, the accuracy, all errors, or the errors with a key of patterns.rs
#[derive(Clone, Debug, PartialEq)]
pub enum What { Score, Accuracy, Errors, Key(String) }

/// The games behind a line: for errors the worst one of each game, else the games with the lowest values
#[derive(Clone, Debug)]
pub enum Behind { Errors(Vec<(String, Worst)>), Games(Vec<Played>) }

/// A line of the comparison. The pairs hold the older games first.
#[derive(Clone, Debug)]
pub struct Row { pub what: What, pub means: [Mean; 2], pub verdict: Verdict, pub behind: [Behind; 2] }

#[derive(Clone, Debug)]
pub struct Period { pub from: String, pub to: String, pub games: usize, pub wdl: [u32; 3] }

#[derive(Clone, Debug)]
pub struct Progress { pub periods: [Period; 2], pub rows: Vec<Row> }

/// What the report has to say: the comparison, or why there is none
#[derive(Clone, Debug)]
pub enum Answer { NoPlayer, TooFew { dated: usize }, Compared(Box<Progress>, usize) }

/// The error report's games in two halves. `pats` are its recurring mistakes.
pub fn compare(rep: &ErrorReport, pats: &[Pattern]) -> Answer {
    if rep.played.is_empty() { return Answer::NoPlayer; }
    let mut g: Vec<&Played> = rep.played.iter().filter(|x| !x.date.is_empty()).collect();
    if g.len() < 2 * MIN_GAMES { return Answer::TooFew { dated: g.len() }; }
    g.sort_by(|a, b| (&a.date, &a.time, a.gid).cmp(&(&b.date, &b.time, b.gid)));
    let halves = g.split_at(g.len() / 2);
    let halves = [halves.0, halves.1];
    let periods = halves.map(|h| {
        let of = |s: f64| h.iter().filter(|x| x.score == Some(s)).count() as u32;
        Period { from: h[0].date.clone(), to: h[h.len() - 1].date.clone(), games: h.len(), wdl: [of(1.0), of(0.5), of(0.0)] }
    });
    // every report has the phases, so they are not repeated among the recurring mistakes
    let phases = ["opening", "middlegame", "endgame"];
    let whats = [What::Score, What::Accuracy, What::Errors].into_iter().chain(phases.map(|k| What::Key(k.into())))
        .chain(pats.iter().filter(|p| !phases.contains(&p.key.as_str())).map(|p| What::Key(p.key.clone())));
    let rows = whats.filter_map(|what| {
        // a kind of mistake can come up in every game, a group only where the game had such a move
        let kind = matches!(&what, What::Key(k) if !rep.groups.contains_key(k));
        let value = |x: &Played| match &what {
            What::Score => x.score,
            What::Accuracy => x.accuracy,
            What::Errors => Some(x.errors as f64),
            What::Key(k) if kind => Some(x.kinds.get(k).copied().unwrap_or(0) as f64),
            What::Key(k) => x.groups.get(k).map(|&n| n as f64),
        };
        let v = halves.map(|h| h.iter().filter_map(|x| value(x)).collect::<Vec<f64>>());
        if v[0].is_empty() && v[1].is_empty() { return None; }
        let behind = halves.map(|h| match &what {
            What::Score | What::Accuracy => {
                let mut w: Vec<&Played> = h.iter().copied().filter(|x| value(x).is_some()).collect();
                w.sort_by(|a, b| value(a).unwrap().total_cmp(&value(b).unwrap()).then(a.accuracy.unwrap_or(100.0).total_cmp(&b.accuracy.unwrap_or(100.0))));
                Behind::Games(w.into_iter().take(EXAMPLES).cloned().collect())
            }
            _ => {
                let date: HashMap<u32, &str> = h.iter().map(|x| (x.gid, x.date.as_str())).collect();
                let mut seen = HashSet::new();
                // rep.errors is sorted, so the first one of a game is its worst
                Behind::Errors(rep.errors.iter().filter(|w| match &what { What::Key(k) => w.rec.facts.kind == k.as_str() || w.groups.contains(k), _ => true })
                    .filter_map(|w| Some((date.get(&w.gid)?.to_string(), w))).filter(|(_, w)| seen.insert(w.gid)).take(EXAMPLES).map(|(d, w)| (d, w.clone())).collect())
            }
        });
        Some(Row { means: [mean(&v[0]), mean(&v[1])], verdict: judge(&v[0], &v[1], matches!(what, What::Score | What::Accuracy)), what, behind })
    }).collect();
    Answer::Compared(Box::new(Progress { periods, rows }), rep.played.len() - g.len())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chess::position::Color as Side;
    use crate::patterns::{find, Facts};
    use crate::trainlogic::MoveRec;

    #[test]
    fn the_rule() {
        let v = |a: &[f64], times: usize| a.iter().copied().cycle().take(a.len() * times).collect::<Vec<f64>>();
        // clear: 60 % and 80 % with a small spread
        assert_eq!(judge(&v(&[58.0, 62.0], 10), &v(&[78.0, 82.0], 10), true), Verdict::Better);
        assert_eq!(judge(&v(&[78.0, 82.0], 10), &v(&[58.0, 62.0], 10), true), Verdict::Worse);
        // fewer errors are better
        assert_eq!(judge(&v(&[3.0, 4.0], 10), &v(&[0.0, 1.0], 10), false), Verdict::Better);
        // the same distance of the means with a wide spread says nothing
        assert_eq!(judge(&v(&[20.0, 100.0], 5), &v(&[40.0, 100.0], 5), true), Verdict::Unclear);
        // more games make a small difference clear
        assert_eq!(judge(&v(&[0.0, 1.0], 10), &v(&[0.0, 1.0, 1.0, 1.0], 5), true), Verdict::Unclear);
        assert_eq!(judge(&v(&[0.0, 1.0], 100), &v(&[0.0, 1.0, 1.0, 1.0], 50), true), Verdict::Better);
        // the border: 0 and 4 of 10 is 2.18 standard errors, 0 and 5 of 10 is 2.52
        let of = |k: usize| (0..10).map(|i| if i < k { 1.0 } else { 0.0 }).collect::<Vec<f64>>();
        assert_eq!(judge(&of(0), &of(4), false), Verdict::Unclear);
        assert_eq!(judge(&of(0), &of(5), false), Verdict::Worse);
        // no spread at all
        assert_eq!(judge(&of(0), &of(0), true), Verdict::Unclear);
        assert_eq!(judge(&[0.1 + 0.2; 10], &[0.3; 10], true), Verdict::Unclear);
        // too few values, however far apart
        assert_eq!(judge(&[0.0; 9], &[1.0; 30], true), Verdict::TooFew);
        assert_eq!(judge(&[0.0; 30], &[], true), Verdict::TooFew);
    }

    #[test]
    fn dates_and_points() {
        assert_eq!(full_date("2026.03.14"), "2026.03.14");
        for d in ["", "?", "????.??.??", "2026.??.??", "2026.03.??", "2026.13.01", "2026.02.00", "2026-03-14", "2026.3.14"] { assert_eq!(full_date(d), "", "{d}"); }
        assert_eq!((score_of("1-0", true), score_of("1-0", false), score_of("1/2-1/2", false), score_of("*", true)), (Some(1.0), Some(0.0), Some(0.5), None));
    }

    fn rec(loss: f64, phase: &'static str, kind: &'static str, ply: usize) -> MoveRec {
        MoveRec { fen: String::new(), mover: Side::W, uci: "a1a2".into(), san: "Ra2".into(), loss, best: vec![], move_no: ply as u32 / 2 + 1, ply, win_before: 0.5, phase, clock: String::new(), facts: Facts { kind, ..Default::default() } }
    }
    /// A game with so many errors in the middlegame, all of one kind
    fn add(r: &mut ErrorReport, gid: u32, date: &str, errors: usize, endgame: bool, result: &str) {
        let mut m: Vec<MoveRec> = (0..20).map(|i| rec(if i < errors { 0.2 + i as f64 / 100.0 } else { 0.0 }, "middlegame", if i < errors { "hung" } else { "" }, 30 + i)).collect();
        if endgame { m.push(rec(0.0, "endgame", "", 60)); }
        r.add_game("Me", "You", Some(("B90".into(), String::new())), Some(90.0 - errors as f64), gid, &m);
        r.add_played(true, date, "", result);
    }
    fn compared(r: &ErrorReport) -> (Progress, usize) { match compare(r, &find(r)) { Answer::Compared(p, n) => (*p, n), x => panic!("{x:?}") } }
    fn row<'a>(p: &'a Progress, w: &What) -> &'a Row { p.rows.iter().find(|r| r.what == *w).unwrap() }

    #[test]
    fn fewer_errors_in_the_newer_games() {
        let mut r = ErrorReport::default();
        // the newest games come first, as in a list sorted that way
        for g in 0..24u32 {
            let newer = g < 12;
            add(&mut r, g, &format!("2026.{:02}.10", 12 - g / 2), if newer { 0 } else { 2 + g as usize % 2 }, g % 6 == 0, if g % 2 == 0 { "1-0" } else { "0-1" });
        }
        add(&mut r, 99, "2026.??.??", 9, false, "1-0");
        let (p, undated) = compared(&r);
        assert_eq!(undated, 1);
        assert_eq!((p.periods[0].from.as_str(), p.periods[0].to.as_str(), p.periods[0].games, p.periods[0].wdl), ("2026.01.10", "2026.06.10", 12, [6, 0, 6]));
        assert_eq!((p.periods[1].from.as_str(), p.periods[1].games), ("2026.07.10", 12));
        assert_eq!(row(&p, &What::Score).verdict, Verdict::Unclear);
        assert_eq!(row(&p, &What::Accuracy).verdict, Verdict::Better);
        let e = row(&p, &What::Errors);
        assert_eq!((e.verdict, e.means[0].mean, e.means[1].mean), (Verdict::Better, 2.5, 0.0));
        assert_eq!(row(&p, &What::Key("middlegame".into())).verdict, Verdict::Better);
        // only two games of each half have an endgame
        let eg = row(&p, &What::Key("endgame".into()));
        assert_eq!((eg.verdict, eg.means[0].n, eg.means[1].n), (Verdict::TooFew, 2, 2));
        let k = row(&p, &What::Key("hung".into()));
        assert_eq!((k.verdict, k.means[1].n), (Verdict::Better, 12));
        // the errors behind it: one of each game, only from that half, never from the game without a date
        let Behind::Errors(b) = &k.behind[0] else { panic!() };
        assert_eq!(b.len(), 5);
        assert!(b.iter().all(|(d, w)| w.gid >= 12 && w.gid < 24 && d.as_str() < "2026.07"));
        assert_eq!(b.iter().map(|x| x.1.gid).collect::<HashSet<_>>().len(), 5);
        assert!(matches!(&k.behind[1], Behind::Errors(b) if b.is_empty()));
        assert!(matches!(&row(&p, &What::Accuracy).behind[0], Behind::Games(b) if b.len() == 5 && b[0].accuracy == Some(87.0)));
    }

    #[test]
    fn the_same_play_is_no_change() {
        let mut r = ErrorReport::default();
        for g in 0..40u32 { add(&mut r, g, &format!("2026.{:02}.{:02}", 1 + g / 20, 1 + g % 20), g as usize % 4 + usize::from(g == 39), true, "1/2-1/2"); }
        let (p, undated) = compared(&r);
        assert_eq!(undated, 0);
        assert!(p.rows.iter().all(|x| x.verdict == Verdict::Unclear), "{:?}", p.rows.iter().map(|x| (&x.what, x.verdict)).collect::<Vec<_>>());
    }

    #[test]
    fn no_comparison() {
        let mut r = ErrorReport::default();
        for g in 0..19 { add(&mut r, g, "2026.05.05", 1, false, "1-0"); }
        for g in 20..60 { add(&mut r, g, "????.??.??", 1, false, "1-0"); }
        assert!(matches!(compare(&r, &find(&r)), Answer::TooFew { dated: 19 }));
        // both sides were counted because the name was in no game
        let mut r = ErrorReport::default();
        for g in 0..30 { r.add_game("A", "B", None, None, g, &[rec(0.0, "opening", "", 1)]); }
        assert!(matches!(compare(&r, &find(&r)), Answer::NoPlayer));
    }
}

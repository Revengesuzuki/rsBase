// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Recurring mistakes: what the errors of an error report have in common. A pattern counts only when it comes from at
//! least five different games, and it keeps those games as examples. The user can put a pattern on the study list of the
//! week, where the positions are solved again.

use std::collections::{BTreeMap, HashSet};

use serde::{Deserialize, Serialize};

use crate::chess::position::{type_of, Color as Side, Position};
use crate::commentary::Ev;
use crate::i18n::{t, tn, tv};
use crate::trainlogic::{self as tl, Counts, ErrorReport, MoveRec, Puzzle, Worst};

/// So many different games make a pattern.
pub const MIN_GAMES: usize = 5;
/// So many positions of a pattern go on the study list.
const STUDY_POSITIONS: usize = 10;
pub const STUDY_KEY: &str = "rsbase.study";

/// What is known about a move besides its loss. The strings are keys of patterns, or empty.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Facts { pub kind: &'static str, pub ending: &'static str, pub fast: bool }

/// So much of a line is looked at. The file of analysed games (anacache.rs) keeps no more, so a game gives the same
/// kinds of mistakes when it comes from there.
pub const LINE_PLIES: usize = 9;

fn balance(pos: &Position, side: Side) -> i32 {
    pos.board.iter().filter(|&&p| p != 0).map(|&p| { let v = match type_of(p) { b'p' => 1, b'n' | b'b' => 3, b'r' => 5, b'q' => 9, _ => 0 }; if Side::of(p) == side { v } else { -v } }).sum()
}

/// What `side` wins (or loses, below zero) in material when `line` is played, counted where the exchanges are over
fn material_swing(pos: &Position, line: &[&str], side: Side) -> i32 {
    let start = balance(pos, side);
    let (mut at, mut now, mut quiet) = (*pos, start, start);
    for (i, u) in line.iter().take(LINE_PLIES).enumerate() {
        let Some(m) = at.move_from_uci(u) else { break };
        let next = at.apply(&m);
        let b = balance(&next, side);
        // nothing was taken with this move, so what stood on the board before it was the end of an exchange
        if b == now && i > 0 { quiet = now; }
        (at, now) = (next, b);
        // where the line is only cut off, an exchange may still be going on
        if i + 1 == line.len() && line.len() < LINE_PLIES { quiet = now; }
    }
    quiet - start
}

/// Which kind of mistake it was: mates first, then material, "" for everything else. `best` is the engine's line in the
/// position, `reply` its line after the move that was played; the evaluations are from White's point of view.
pub fn kind_of(pos: &Position, played: &str, best: &[String], reply: &[String], before: Ev, after: Ev) -> &'static str {
    let me = pos.turn;
    // moves to mate, positive when the player gives it
    let mate = |e: Ev| e.mate.map(|m| if me == Side::W { m } else { -m });
    if mate(before).is_some_and(|m| (1..=5).contains(&m)) && mate(after).is_none_or(|m| m < 0) { return "missed-mate"; }
    if mate(after).is_some_and(|m| (-5..=0).contains(&m)) && mate(before).is_none_or(|m| m > 0) { return "allowed-mate"; }
    let b: Vec<&str> = best.iter().map(String::as_str).collect();
    let mut l = vec![played];
    l.extend(reply.iter().map(String::as_str));
    let (with_best, with_played) = (material_swing(pos, &b, me), material_swing(pos, &l, me));
    if with_best - with_played < 2 { return ""; }
    if with_played <= -2 {
        let taken = pos.move_from_uci(played).map(|m| pos.apply(&m)).and_then(|p| { let r = p.move_from_uci(reply.first()?)?; Some(balance(&p.apply(&r), me) < balance(&p, me)) }).unwrap_or(false);
        return if taken { "hung" } else { "tactic" };
    }
    if with_best >= 2 { "missed-material" } else { "" }
}

/// "eg-pawn" or "eg-rook" for an ending of that kind
pub fn ending_of(pos: &Position) -> &'static str {
    let has = |k: u8| pos.board.iter().any(|&p| p != 0 && type_of(p) == k);
    if has(b'q') || has(b'n') || has(b'b') { return ""; }
    if has(b'r') { "eg-rook" } else { "eg-pawn" }
}

/// Was the move played much faster than the time control allows, with enough time on the clock? `base` and `inc` are
/// the time control, `left` the clock after the move.
pub fn too_fast(spent: Option<f64>, left: Option<f64>, tc: Option<(f64, f64)>) -> bool {
    let (Some(s), Some(l), Some((base, inc))) = (spent, left, tc) else { return false };
    l > base / 3.0 && s < (base / 40.0 + inc) / 4.0
}

/// The groups that a move belongs to besides its kind. They are weak spots only when errors are more frequent in them
/// than on average.
pub fn groups(m: &MoveRec, eco: &str, short: bool) -> Vec<String> {
    let mut v = vec![m.phase.to_string(), if m.mover == Side::W { "white" } else { "black" }.to_string()];
    if !m.facts.ending.is_empty() { v.push(m.facts.ending.into()); }
    match tl::situation_of(m.win_before) { "balanced" => {} s => v.push(s.into()) }
    if short { v.push("short".into()); }
    if m.facts.fast { v.push("fast".into()); }
    if m.move_no <= 15 && eco.len() == 3 { v.push(format!("eco:{eco}:{}", m.mover.ch())); }
    v.retain(|x| !x.is_empty());
    v
}

/// How much more frequent errors have to be in a group than on average, and how many moves it needs
fn limits(key: &str) -> (f64, u32) { match key { "short" | "losing" => (1.5, 20), _ => (1.3, 20) } }

#[derive(Clone, Debug)]
pub struct Pattern {
    pub key: String,
    pub errors: u32,
    pub games: u32,
    /// the win chance lost in all of them, which orders the list
    pub cost: f64,
    /// errors per 100 moves in a group and on average; None for a kind of mistake
    pub rate: Option<(f64, f64)>,
    /// the worst error of every game, worst first
    pub examples: Vec<Worst>,
}

/// The patterns of a report, the most expensive first
pub fn find(rep: &ErrorReport) -> Vec<Pattern> {
    let mut by: BTreeMap<String, Vec<&Worst>> = BTreeMap::new();
    for w in &rep.errors {
        if !w.rec.facts.kind.is_empty() { by.entry(w.rec.facts.kind.into()).or_default().push(w); }
        for g in &w.groups { by.entry(g.clone()).or_default().push(w); }
    }
    let avg = rep.total.rate();
    let mut out = vec![];
    for (key, v) in by {
        let mut seen = HashSet::new();
        // rep.errors is sorted, so the first one of a game is its worst
        let examples: Vec<Worst> = v.iter().filter(|w| seen.insert(w.gid)).map(|w| (*w).clone()).collect();
        if examples.len() < MIN_GAMES { continue; }
        let rate = match rep.groups.get(&key) {
            Some(c) => { let (more, moves) = limits(&key); if c.moves < moves || c.rate() < avg * more { continue; } Some((c.rate(), avg)) }
            None => None,
        };
        out.push(Pattern { errors: v.len() as u32, games: examples.len() as u32, cost: v.iter().map(|w| w.rec.loss).sum(), rate, examples, key });
    }
    // an ending of one kind says more than "endgame"
    if out.iter().any(|p| p.key.starts_with("eg-")) { out.retain(|p| p.key != "endgame"); }
    out.sort_by(|a, b| b.cost.total_cmp(&a.cost).then(a.key.cmp(&b.key)));
    out
}

/// The name of a pattern. `eco_name` gives the name of an opening.
pub fn title(key: &str, eco_name: &str) -> String {
    match key {
        "missed-mate" => t("Missed mates"),
        "allowed-mate" => t("Walked into mate"),
        "hung" => t("Pieces that could simply be taken"),
        "tactic" => t("Allowed a tactic that wins material"),
        "missed-material" => t("Missed a win of material"),
        "opening" => t("Errors in the opening"),
        "middlegame" => t("Errors in the middlegame"),
        "endgame" => t("Errors in the endgame"),
        "eg-pawn" => t("Errors in pawn endings"),
        "eg-rook" => t("Errors in rook endings"),
        "winning" => t("Errors in won positions"),
        "losing" => t("Errors in bad positions"),
        "short" => t("Errors with less than a minute left"),
        "fast" => t("Errors in moves played too fast"),
        "white" => t("Errors with White"),
        "black" => t("Errors with Black"),
        _ => match key.strip_prefix("eco:").and_then(|x| x.split_once(':')) {
            Some((eco, side)) => { let o = format!("{eco} {eco_name}"); if side == "w" { tv("Errors in {opening} with White", &[("opening", o.trim())]) } else { tv("Errors in {opening} with Black", &[("opening", o.trim())]) } }
            None => key.to_string(),
        },
    }
}

impl Pattern {
    pub fn detail(&self) -> String {
        let mut s = tv("{errors} in {games}", &[("errors", &tn("{n} error", "{n} errors", self.errors as i64, &[])), ("games", &tn("{n} game", "{n} games", self.games as i64, &[]))]);
        if let Some((r, a)) = self.rate { s += " · "; s += &tv("{rate} per 100 moves, average {avg}", &[("rate", &crate::i18n::num(r, 1)), ("avg", &crate::i18n::num(a, 1))]); }
        s
    }
}

// ====================================================================== the study list of the week

/// A pattern on the study list: its positions, and which of them were solved on the first try
#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Study { pub key: String, pub name: String, pub week: i64, pub items: Vec<Puzzle>, pub solved: Vec<String> }

impl Study {
    pub fn new(p: &Pattern, eco_name: &str, now: f64) -> Study {
        let mut ids = HashSet::new();
        let items: Vec<Puzzle> = p.examples.iter().filter_map(|w| {
            let head = [("White".to_string(), w.white.clone()), ("Black".to_string(), w.black.clone())];
            tl::moment_puzzle(&w.rec, &head, now).map(|mut z| { z.kind = "study".into(); z.plies = 1; z })
        }).filter(|z| ids.insert(z.id.clone())).take(STUDY_POSITIONS).collect();
        Study { key: p.key.clone(), name: eco_name.to_string(), week: week_of(now), items, solved: vec![] }
    }
    pub fn title(&self) -> String { title(&self.key, &self.name) }
    pub fn done(&self) -> usize { self.items.iter().filter(|p| self.solved.contains(&p.id)).count() }
    /// The positions to solve: those still open, or all of them again when none is
    pub fn queue(&self) -> Vec<Puzzle> {
        let v: Vec<Puzzle> = self.items.iter().filter(|p| !self.solved.contains(&p.id)).cloned().collect();
        if v.is_empty() { self.items.clone() } else { v }
    }
}

/// The number of the week, counted from Monday to Sunday (UTC). 1970-01-01 was a Thursday.
pub fn week_of(ms: f64) -> i64 { ((ms / 86_400_000.0).floor() as i64 + 3).div_euclid(7) }

/// The list as it stands this week: what was finished in an earlier week is gone, the rest is carried over.
pub fn load(store: Option<&str>, now: f64) -> Vec<Study> {
    let v: Vec<Study> = store.and_then(|x| serde_json::from_str(x).ok()).unwrap_or_default();
    let week = week_of(now);
    v.into_iter().filter(|s| !s.items.is_empty() && (s.week >= week || s.done() < s.items.len())).collect()
}

/// Adds the counts of one move to its groups
pub fn count(groups: &mut BTreeMap<String, Counts>, keys: &[String], m: &MoveRec, sev: Option<&str>) { for k in keys { groups.entry(k.clone()).or_default().add(m, sev); } }

#[cfg(test)]
mod tests {
    use super::*;

    fn pos(f: &str) -> Position { Position::from_fen(f, false).unwrap() }
    fn kind(f: &str, played: &str, best: &str, reply: &str, before: Ev, after: Ev) -> &'static str {
        let l = |s: &str| s.split_whitespace().map(str::to_string).collect::<Vec<_>>();
        kind_of(&pos(f), played, &l(best), &l(reply), before, after)
    }
    fn cp(c: i32) -> Ev { Ev::cp(c) }
    fn mate(m: i32) -> Ev { Ev { cp: None, mate: Some(m) } }

    #[test]
    fn kinds_of_mistakes() {
        // the queen goes to a square where a pawn takes it
        let f = "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2";
        assert_eq!(kind(f, "d1g4", "e4d5 d8d5 b1c3", "c8g4 h2h3", cp(20), cp(-900)), "hung");
        // an exchange of pawns is no loss
        assert_eq!(kind(f, "e4d5", "e4e5 c7c5", "d8d5 b1c3 d5a5", cp(20), cp(10)), "");
        // the knight fork wins a rook two moves later
        let f = "r3k3/8/8/3N4/8/8/8/4K3 w - - 0 1";
        assert_eq!(kind(f, "e1e2", "d5c7 e8d7 c7a8", "a8a1", cp(500), cp(-300)), "missed-material");
        let f = "4k3/8/8/3n4/8/7P/8/R3K3 w - - 0 1";
        assert_eq!(kind(f, "h3h4", "a1a5", "d5c3 e1d2 c3b1 a1b1", cp(200), cp(200)), "");
        assert_eq!(kind("4k3/8/8/3n4/8/7P/8/R3K3 w - - 0 1", "h3h4", "a1b1", "d5c3 e1f2 c3b5 f2f3", cp(200), cp(200)), "");
        assert_eq!(kind("4k3/8/8/3n4/4K3/7P/8/R7 b - - 0 1", "e8e7", "d5c3 e4d3 c3b5", "e4d5", cp(200), cp(900)), "hung");
        // a longer line says the same as the part of it that is kept
        let long = "a1a2 d5c3 a2a3 c3d5 a3a4 d5c3 a4a5 c3d5 a5d5 e8e7 d5d4";
        let kept = long.split(' ').take(LINE_PLIES).collect::<Vec<_>>().join(" ");
        assert_eq!(kind(f, "h3h4", long, "d5c3", cp(200), cp(0)), kind(f, "h3h4", &kept, "d5c3", cp(200), cp(0)));
        // mates, for both colours
        assert_eq!(kind(f, "a1a2", "a1a8", "e8d7", mate(1), cp(300)), "missed-mate");
        assert_eq!(kind(f, "a1a2", "a1b1", "e8d7", mate(12), cp(300)), "");
        assert_eq!(kind(f, "a1a2", "a1b1", "e8d7", cp(0), mate(-2)), "allowed-mate");
        assert_eq!(kind("4k3/8/8/8/8/8/8/R3K3 b - - 0 1", "e8d8", "e8f7", "a1a8", cp(300), mate(2)), "allowed-mate");
        assert_eq!(kind("4k3/8/8/8/8/8/8/R3K3 b - - 0 1", "e8d8", "e8f7", "a1a8", mate(-1), cp(300)), "missed-mate");
    }

    #[test]
    fn fast_moves_and_endings() {
        assert!(too_fast(Some(1.0), Some(200.0), Some((300.0, 0.0))));
        assert!(!too_fast(Some(6.0), Some(200.0), Some((300.0, 0.0))));
        assert!(!too_fast(Some(1.0), Some(20.0), Some((300.0, 0.0))));
        assert!(!too_fast(None, Some(200.0), Some((300.0, 0.0))));
        assert_eq!(ending_of(&pos("4k3/p7/8/8/8/8/P7/4K3 w - - 0 1")), "eg-pawn");
        assert_eq!(ending_of(&pos("4k3/p7/8/8/8/8/P7/R3K3 w - - 0 1")), "eg-rook");
        assert_eq!(ending_of(&pos("4k3/p7/8/8/8/8/P7/RN2K3 w - - 0 1")), "");
    }

    fn report(games: u32, kind: &'static str) -> ErrorReport {
        let mut r = ErrorReport::default();
        for g in 0..games {
            let mk = |loss: f64, k: &'static str, phase: &'static str, ply: usize| MoveRec { fen: format!("{}k{}/{}p{}/8/8/8/8/8/R3K3 w - - 0 {ply}", 1 + g / 7, 6 - g / 7, 1 + g % 6, 6 - g % 6), mover: Side::W, uci: "a1a2".into(), san: "Ra2".into(), loss, best: vec!["a1a8".into()], move_no: ply as u32 / 2 + 1, ply, win_before: 0.5, phase, clock: String::new(), facts: Facts { kind: k, ..Default::default() } };
            let mut v: Vec<MoveRec> = (0..10).map(|i| mk(0.0, "", "middlegame", 30 + i)).collect();
            v.push(mk(0.3 + g as f64 / 100.0, kind, "endgame", 60));
            v.push(mk(0.2, kind, "endgame", 62));
            v.extend((0..4).map(|i| mk(0.0, "", "endgame", 70 + i)));
            r.add_game("Me", "You", Some(("B90".into(), "Najdorf".into())), None, g, &v);
        }
        r
    }

    #[test]
    fn a_pattern_needs_five_games() {
        assert!(find(&report(4, "hung")).is_empty());
        let r = report(6, "hung");
        let v = find(&r);
        assert_eq!(v.iter().map(|p| p.key.as_str()).collect::<Vec<_>>(), ["endgame", "hung"]);
        for p in &v {
            assert_eq!((p.errors, p.games, p.examples.len()), (12, 6, 6));
            assert_eq!(p.examples[0].gid, 5);
            assert_eq!(p.examples.iter().map(|w| w.gid).collect::<HashSet<_>>().len(), 6);
        }
        assert!(v[0].rate.is_some() && v[1].rate.is_none());
        // the same games in the same order: the same findings
        assert_eq!(format!("{v:?}"), format!("{:?}", find(&report(6, "hung"))));
    }

    #[test]
    fn the_study_list() {
        // 2026-12-21 is a Monday
        let monday = 1_797_811_200_000.0;
        assert_eq!(week_of(monday) - week_of(monday - 1.0), 1);
        assert_eq!(week_of(monday + 6.9 * 86_400_000.0), week_of(monday));
        let v = find(&report(12, "hung"));
        let mut s = Study::new(&v[0], "", monday);
        assert_eq!((s.items.len(), s.done()), (10, 0));
        s.solved.push(s.items[0].id.clone());
        assert_eq!((s.done(), s.queue().len()), (1, 9));
        let next = monday + 7.0 * 86_400_000.0;
        let j = |s: &Study| serde_json::to_string(&vec![s.clone()]).unwrap();
        assert_eq!(load(Some(&j(&s)), next).iter().map(|x| x.done()).collect::<Vec<_>>(), [1]);
        s.solved = s.items.iter().map(|p| p.id.clone()).collect();
        assert_eq!(s.queue().len(), 10);
        assert_eq!(load(Some(&j(&s)), monday).len(), 1);
        assert!(load(Some(&j(&s)), next).is_empty());
        assert!(load(Some("{"), next).is_empty());
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Merges a backup of another computer into the data of this one: repertoires, review dates, own puzzles, training
//! results and saved searches. Nothing here is removed. Other settings, engines, open tabs and the list of databases
//! stay as they are, because they belong to the computer.
//!
//! Merging the same backup twice changes nothing the second time. So counts are never added up: a counter that is 40
//! here and 50 there becomes 50, because both may contain the same 40.

use std::collections::{BTreeMap, HashMap};

use serde::de::DeserializeOwned;
use serde::Serialize;
use serde_json::Value;

use super::repertoire::{Repertoire, MAX_POSITIONS};
use super::replist::{data_key, RepList, FIRST_KEY, LIST_KEY};
use super::repline::clean_note;
use crate::chess::position::Color as Side;
use crate::i18n::{t, tn, tv};
use crate::patterns::{Study, STUDY_KEY};
use crate::pattern::SavedSearch;
use super::mask::MAX_SAVED;
use super::training::DATA_FILES;
use crate::trainlogic::{EgEntry, Puzzle, PuzzleStore, RepCard, RepReview, SetState, BOX_DAYS, PUZZLES_KEY, REP_REVIEW_KEY};

/// The settings in a backup
pub const SETTINGS_KEY: &str = "rs.settings.v1";
const EG_KEY: &str = "rs.endgames.v1";
const SET_KEY: &str = "rs.puzzleSet.v1";
const STREAK_KEY: &str = "rs.streak.best.v1";
const DAILY_KEY: &str = "rs.daily.v1";
const HIDDEN_KEY: &str = "rs.hidden.v1";
const CYCLE_KEY: &str = "rs.cycle.v1";
/// Records of the form (day, best of the day, best ever)
const DAY_BESTS: [&str; 2] = ["rs.timed.v1", "rs.sight.v1"];

pub type Keys = BTreeMap<String, String>;

/// What the merge brings
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Gain {
    pub repertoires: usize,
    pub moves: usize,
    pub notes: usize,
    /// review cards that are new or were asked later on the other computer
    pub cards: usize,
    pub puzzles: usize,
    /// puzzles of both computers that were trained later on the other one
    pub trained: usize,
    pub results: usize,
    pub searches: usize,
    /// saved searches for which the list has no room
    pub searches_out: Vec<String>,
    /// repertoires for which the list has no room
    pub left_out: Vec<String>,
    /// moves for which a repertoire has no room
    pub no_room: usize,
}

impl Gain {
    pub fn is_empty(&self) -> bool { self.repertoires + self.moves + self.notes + self.cards + self.puzzles + self.trained + self.results + self.searches == 0 }
    pub fn text(&self) -> String {
        let mut v = vec![];
        if self.repertoires > 0 { v.push(tn("{n} new repertoire", "{n} new repertoires", self.repertoires as i64, &[])); }
        if self.moves > 0 { v.push(tn("{n} repertoire move", "{n} repertoire moves", self.moves as i64, &[])); }
        if self.notes > 0 { v.push(tn("{n} note", "{n} notes", self.notes as i64, &[])); }
        if self.cards > 0 { v.push(tn("{n} review date", "{n} review dates", self.cards as i64, &[])); }
        if self.puzzles > 0 { v.push(tn("{n} puzzle", "{n} puzzles", self.puzzles as i64, &[])); }
        if self.trained > 0 { v.push(tn("{n} puzzle result", "{n} puzzle results", self.trained as i64, &[])); }
        if self.results > 0 { v.push(tn("{n} training record", "{n} training records", self.results as i64, &[])); }
        if self.searches > 0 { v.push(tn("{n} saved search", "{n} saved searches", self.searches as i64, &[])); }
        v.join(", ")
    }
}

fn read<T: DeserializeOwned>(k: &Keys, key: &str) -> Option<T> { k.get(key).and_then(|s| serde_json::from_str(s).ok()) }
fn write<T: Serialize>(out: &mut Keys, key: &str, v: &T) { if let Ok(s) = serde_json::to_string(v) { out.insert(key.into(), s); } }

/// When a card was last asked: the due date without the days of its box. 0 for one that was never asked.
fn asked(seen: u32, due: f64, bx: usize) -> f64 { if seen == 0 { 0.0 } else { due - BOX_DAYS[bx.min(BOX_DAYS.len() - 1)] as f64 * 86_400_000.0 } }

/// Two notes on one position. Both stay, unless one contains the other.
fn join_notes(mine: &str, theirs: &str) -> String {
    if mine.contains(theirs) { mine.into() } else if theirs.contains(mine) { theirs.into() } else { clean_note(&format!("{mine}\n{theirs}")) }
}

/// Adds the moves and notes of `from` to `to`. Returns (new moves, new or longer notes, moves that found no place).
fn merge_repertoire(to: &mut Repertoire, from: &Repertoire) -> (usize, usize, usize) {
    let mut moves = 0;
    let mut left = std::collections::HashSet::new();
    let mut full = 0;
    for side in [Side::W, Side::B] {
        for e in if side == Side::W { from.w.values() } else { from.b.values() } {
            let steps: Vec<_> = e.moves.iter().map(|m| (e.fen.clone(), m.uci.clone(), m.san.clone())).collect();
            moves += to.add_line_up_to(side, &steps, MAX_POSITIONS, &mut left);
        }
        full += std::mem::take(&mut left).len();
    }
    let mut notes = 0;
    for (k, theirs) in &from.n {
        let old = to.n.get(k).cloned().unwrap_or_default();
        let new = if old.is_empty() { theirs.clone() } else { join_notes(&old, theirs) };
        to.set_note(k, &new);
        if to.n.get(k).is_some_and(|n| *n != old) { notes += 1; }
    }
    (moves, notes, full)
}

/// The review cards of one repertoire. The key of the first has no number in front (see replist::card_key).
fn card_of(key: &str) -> (u32, &str) {
    match key.split_once(':') { Some((id, k)) => match id.parse() { Ok(id) => (id, k), Err(_) => (0, key) }, None => (0, key) }
}
fn card_key(id: u32, k: &str) -> String { if id == 0 { k.into() } else { format!("{id}:{k}") } }

fn merge_repertoires(mine: &Keys, theirs: &Keys, out: &mut Keys, g: &mut Gain) {
    let mut list = RepList::from_keys(mine);
    let before = list.clone();
    let other = RepList::from_keys(theirs);
    // the number of each repertoire of the other computer here
    let mut ids: HashMap<u32, u32> = HashMap::new();
    for r in &other.items {
        let Some(from) = read::<Repertoire>(theirs, &data_key(r.id)) else { continue };
        if from == Repertoire::default() { continue; }
        let label = other.label(r.id);
        let same = list.items.iter().find(|x| list.label(x.id).to_lowercase() == label.to_lowercase()).map(|x| x.id);
        let id = match same {
            Some(id) => id,
            None => {
                let active = list.active;
                let Some(id) = list.add(&label) else { g.left_out.push(label); continue };
                list.active = active;
                g.repertoires += 1;
                id
            }
        };
        let mut to = read::<Repertoire>(mine, &data_key(id)).unwrap_or_default();
        let (moves, notes, full) = merge_repertoire(&mut to, &from);
        g.moves += moves;
        g.notes += notes;
        g.no_room += full;
        if moves + notes > 0 || same.is_none() { write(out, &data_key(id), &to); }
        ids.insert(r.id, id);
    }
    if list != before { out.insert(LIST_KEY.into(), list.to_json()); }

    let mut cards = RepReview::load(mine.get(REP_REVIEW_KEY).map(|s| s.as_str()));
    let mut changed = 0;
    for (k, c) in RepReview::load(theirs.get(REP_REVIEW_KEY).map(|s| s.as_str())).cards {
        let (id, k) = card_of(&k);
        let Some(&id) = ids.get(&id) else { continue };
        let k = card_key(id, k);
        let new = match cards.cards.get(&k) {
            None => c,
            Some(old) => {
                let late = if asked(c.seen, c.due, c.bx) > asked(old.seen, old.due, old.bx) { &c } else { old };
                RepCard { bx: late.bx, due: late.due, seen: c.seen.max(old.seen), wrong: c.wrong.max(old.wrong) }
            }
        };
        if cards.cards.get(&k) != Some(&new) { cards.cards.insert(k, new); changed += 1; }
    }
    g.cards = changed;
    if changed > 0 { out.insert(REP_REVIEW_KEY.into(), cards.to_json()); }
}

fn merge_puzzles(mine: &Keys, theirs: &Keys, out: &mut Keys, g: &mut Gain) {
    let get = |k: &Keys| PuzzleStore::from_json(k.get(PUZZLES_KEY).map(|s| s.as_str()));
    let (mut to, from) = (get(mine), get(theirs));
    let at: HashMap<String, usize> = to.items.iter().enumerate().map(|(i, p)| (p.id.clone(), i)).collect();
    let mut new: Vec<Puzzle> = vec![];
    for p in from.items {
        let Some(&i) = at.get(&p.id) else { new.push(p); continue };
        let old = &mut to.items[i];
        let was = (old.bx, old.due, old.seen, old.solved);
        if asked(p.seen, p.due, p.bx) > asked(old.seen, old.due, old.bx) { (old.bx, old.due) = (p.bx, p.due); }
        old.seen = old.seen.max(p.seen);
        old.solved = old.solved.max(p.solved);
        if was != (old.bx, old.due, old.seen, old.solved) { g.trained += 1; }
    }
    // the store has a limit, and the puzzles of this computer come first
    new.truncate(crate::trainlogic::MAX_PUZZLES.saturating_sub(to.items.len()));
    g.puzzles = to.add(new);
    if g.puzzles + g.trained > 0 { out.insert(PUZZLES_KEY.into(), to.to_json()); }
}

fn merge_results(mine: &Keys, theirs: &Keys, today: &str, out: &mut Keys, g: &mut Gain) {
    // endgames
    let mut eg: BTreeMap<String, EgEntry> = read(mine, EG_KEY).unwrap_or_default();
    let mut n = 0;
    for (id, e) in read::<BTreeMap<String, EgEntry>>(theirs, EG_KEY).unwrap_or_default() {
        let to = eg.entry(id).or_default();
        let new = EgEntry { tries: to.tries.max(e.tries), wins: to.wins.max(e.wins), best: match (to.best, e.best) { (Some(a), Some(b)) => Some(a.min(b)), (a, b) => a.or(b) } };
        if (new.tries, new.wins, new.best) != (to.tries, to.wins, to.best) { *to = new; n += 1; }
    }
    if n > 0 { write(out, EG_KEY, &eg); g.results += n; }

    // the puzzle rating: the one with more games. The chosen level and themes stay.
    if let Some(theirs) = theirs.get(SET_KEY) {
        let theirs = SetState::load(Some(theirs));
        let own = SetState::load(mine.get(SET_KEY).map(|s| s.as_str()));
        if theirs.games > own.games {
            write(out, SET_KEY, &SetState { rating: theirs.rating, games: theirs.games, wins: theirs.wins, streak: theirs.streak, glicko: theirs.glicko, rd: theirs.rd, vol: theirs.vol, ..own });
            g.results += 1;
        }
    }

    for key in DAY_BESTS {
        type Rec = (String, u32, u32);
        let Some(b) = read::<Rec>(theirs, key) else { continue };
        let new = match read::<Rec>(mine, key) {
            None => b,
            Some(a) => {
                let best = a.2.max(b.2);
                let (day, today) = match a.0.cmp(&b.0) { std::cmp::Ordering::Equal => (a.0, a.1.max(b.1)), std::cmp::Ordering::Less => (b.0, b.1), std::cmp::Ordering::Greater => (a.0, a.1) };
                (day, today, best)
            }
        };
        if read::<Rec>(mine, key).as_ref() != Some(&new) { write(out, key, &new); g.results += 1; }
    }

    let streak = |k: &Keys| k.get(STREAK_KEY).and_then(|s| s.trim().parse::<u32>().ok()).unwrap_or(0);
    if streak(theirs) > streak(mine) { out.insert(STREAK_KEY.into(), streak(theirs).to_string()); g.results += 1; }

    // the daily puzzle of today, solved when either computer has it solved; the mark of an earlier day has no use
    let daily = |k: &Keys| read::<(String, bool)>(k, DAILY_KEY).filter(|d| d.0 == today);
    if let Some(b) = daily(theirs) {
        let a = daily(mine);
        let new = (b.0, b.1 || a.as_ref().is_some_and(|a| a.1));
        if a.as_ref() != Some(&new) { write(out, DAILY_KEY, &new); g.results += 1; }
    }

    // the hidden board: level, counts and row belong together, so the record with more puzzles counts
    let tried = |k: &Keys| read::<Value>(k, HIDDEN_KEY).and_then(|v| v["tried"].as_u64()).unwrap_or(0);
    if tried(theirs) > tried(mine) { out.insert(HIDDEN_KEY.into(), theirs[HIDDEN_KEY].clone()); g.results += 1; }

    // the repeated set: there is room for one. The same set goes on where more passes are done. Another set comes only
    // when no pass is finished here.
    let cycle = |k: &Keys| read::<Value>(k, CYCLE_KEY).and_then(|v| {
        let ids: Option<Vec<String>> = v["set"].as_array()?.iter().map(|x| x["id"].as_str().map(String::from)).collect();
        Some((ids.filter(|i| !i.is_empty())?, v["times"].as_array().map_or(0, |a| a.len())))
    });
    if let Some((set, passes)) = cycle(theirs) {
        let brings = match cycle(mine) { None => true, Some((own, n)) => passes > n && (n == 0 || own == set) };
        if brings { out.insert(CYCLE_KEY.into(), theirs[CYCLE_KEY].clone()); g.results += 1; }
    }

    // the study list of the week: what was solved on either computer is solved
    let list = |k: &Keys| crate::patterns::load(k.get(STUDY_KEY).map(|s| s.as_str()), crate::trainlogic::now_ms());
    let mut study: Vec<Study> = list(mine);
    let mut n = 0;
    for s in list(theirs) {
        match study.iter_mut().find(|x| x.key == s.key && x.name == s.name) {
            None => { study.push(s); n += 1; }
            Some(to) => {
                let had = to.solved.len();
                for id in s.solved { if !to.solved.contains(&id) && to.items.iter().any(|p| p.id == id) { to.solved.push(id); } }
                if to.solved.len() > had { n += 1; }
            }
        }
    }
    if n > 0 { write(out, STUDY_KEY, &study); g.results += n; }
}

/// The saved searches with a name that is new here. The other settings stay.
fn merge_searches(mine: &Keys, theirs: &Keys, out: &mut Keys, g: &mut Gain) {
    let get = |k: &Keys| k.get(SETTINGS_KEY).map(|s| crate::settings::Settings::parse(s).0);
    let Some(from) = get(theirs) else { return };
    let mut to = get(mine).unwrap_or_default();
    for s in from.searches {
        if to.searches.iter().any(|x: &SavedSearch| x.name.to_lowercase() == s.name.to_lowercase()) { continue; }
        if to.searches.len() >= MAX_SAVED { g.searches_out.push(s.name); continue; }
        to.searches.push(s);
        g.searches += 1;
    }
    to.searches.sort_by_key(|x| x.name.to_lowercase());
    if g.searches > 0 { write(out, SETTINGS_KEY, &to); }
}

/// The attempts at the puzzle set and the list of the puzzles shown: the lines of both computers, each once, the
/// attempts in the order of their time
fn merge_files(mine: &Keys, theirs: &Keys, out: &mut Keys, g: &mut Gain) {
    for (key, file) in DATA_FILES {
        let Some(from) = theirs.get(key) else { continue };
        let mut lines: Vec<&str> = mine.get(key).map(|s| s.lines().collect()).unwrap_or_default();
        let had: std::collections::HashSet<&str> = lines.iter().copied().collect();
        let new: Vec<&str> = from.lines().filter(|l| !l.trim().is_empty() && !had.contains(l)).collect();
        if new.is_empty() { continue; }
        lines.extend(&new);
        if file == crate::trainlogic::HISTORY_FILE {
            g.trained += new.len();
            lines.sort_by_cached_key(|l| serde_json::from_str::<crate::trainlogic::Attempt>(l).map_or(0, |a| a.t as i64));
        }
        out.insert(key.into(), lines.join("\n") + "\n");
    }
}

/// The keys that change, with their new values, and what the backup brings
pub fn merge(mine: &Keys, theirs: &Keys) -> (Keys, Gain) {
    let (mut out, mut g) = (Keys::new(), Gain::default());
    if theirs.keys().any(|k| k == FIRST_KEY || k.starts_with("rsbase.repertoire.")) { merge_repertoires(mine, theirs, &mut out, &mut g); }
    merge_puzzles(mine, theirs, &mut out, &mut g);
    merge_results(mine, theirs, &crate::trainlogic::today_utc(), &mut out, &mut g);
    merge_searches(mine, theirs, &mut out, &mut g);
    merge_files(mine, theirs, &mut out, &mut g);
    (out, g)
}

/// The text of the dialog that asks before the merge
pub fn question(when: &str, g: &Gain) -> Vec<String> {
    let mut v = vec![tv("Backup from {when}. It adds: {gain}.", &[("when", when), ("gain", &g.text())]),
        t("Nothing on this computer is removed. If a position or a puzzle is in both, the later review counts. Something you deleted on only one of the computers comes back. Settings, engines and the database list stay as they are here.")];
    if !g.left_out.is_empty() { v.push(tv("The list has no room for these repertoires: {names}.", &[("names", &g.left_out.join(", "))])); }
    if !g.searches_out.is_empty() { v.push(tv("The list has no room for these saved searches: {names}.", &[("names", &g.searches_out.join(", "))])); }
    if g.no_room > 0 { v.push(super::repertoire::left_out_text(g.no_room)); }
    v
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::repertoire::{REntry, RMove};

    const DAY: f64 = 86_400_000.0;
    const START: &str = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -";

    fn rep(moves: &[(&str, &str)], note: &str) -> Repertoire {
        let mut r = Repertoire::default();
        r.w.insert(START.into(), REntry { fen: format!("{START} 0 1"), moves: moves.iter().map(|(u, s)| RMove { uci: u.to_string(), san: s.to_string() }).collect() });
        if !note.is_empty() { r.n.insert(START.into(), note.into()); }
        r
    }
    fn keys(v: &[(&str, String)]) -> Keys { v.iter().map(|(k, s)| (k.to_string(), s.clone())).collect() }
    fn js<T: Serialize>(v: &T) -> String { serde_json::to_string(v).unwrap() }
    fn apply(mine: &Keys, out: &Keys) -> Keys { let mut m = mine.clone(); m.extend(out.clone()); m }
    fn puzzle(id: &str, bx: usize, due: f64, seen: u32) -> Puzzle { Puzzle { id: id.into(), fen: START.into(), line: vec!["e2e4".into()], bx, due, seen, solved: seen, ..Default::default() } }

    /// One computer has "My repertoire" and "Blitz", the other "My repertoire" and "blitz " under another number
    fn two() -> (Keys, Keys) {
        let now = 100.0 * DAY;
        let card = |bx: usize, at: f64, seen: u32, wrong: u32| RepCard { bx, due: at + BOX_DAYS[bx] as f64 * DAY, seen, wrong };
        let a = keys(&[
            ("rsbase.repertoire", js(&rep(&[("e2e4", "e4")], "mine"))), ("rsbase.repertoire.1", js(&rep(&[("d2d4", "d4")], ""))),
            ("rsbase.repertoires", r#"{"active":1,"next":2,"items":[{"id":0,"name":""},{"id":1,"name":"Blitz"}]}"#.into()),
            (REP_REVIEW_KEY, js(&BTreeMap::from([(format!("w|{START}"), card(3, now - 5.0 * DAY, 4, 0)), (format!("1:w|{START}"), card(1, now, 2, 1))]))),
            (PUZZLES_KEY, js(&vec![puzzle("p1", 2, now, 2), puzzle("p2", 5, now, 9)])),
            (EG_KEY, r#"{"kpk":{"tries":4,"wins":2,"best":1}}"#.into()), (STREAK_KEY, "7".into()), ("rs.timed.v1", r#"["2026-12-20",9,14]"#.into()),
            ("rs.settings.v1", "{}".into()),
        ]);
        let b = keys(&[
            ("rsbase.repertoire", js(&rep(&[("e2e4", "e4"), ("c2c4", "c4")], "theirs"))), ("rsbase.repertoire.4", js(&rep(&[("g1f3", "Nf3")], ""))), ("rsbase.repertoire.5", js(&rep(&[("b2b3", "b3")], ""))),
            ("rsbase.repertoires", r#"{"active":0,"next":6,"items":[{"id":0,"name":""},{"id":4,"name":"blitz"},{"id":5,"name":"Fun"}]}"#.into()),
            (REP_REVIEW_KEY, js(&BTreeMap::from([(format!("w|{START}"), card(0, now - DAY, 3, 2)), (format!("4:w|{START}"), card(2, now - 9.0 * DAY, 5, 0)), (format!("5:w|{START}"), card(1, now, 1, 0))]))),
            (PUZZLES_KEY, js(&vec![puzzle("p2", 1, now, 3), puzzle("p3", 0, 0.0, 0)])),
            (EG_KEY, r#"{"kpk":{"tries":3,"wins":3,"best":0},"krk":{"tries":1,"wins":0,"best":null}}"#.into()), (STREAK_KEY, "11".into()), ("rs.timed.v1", r#"["2026-12-22",5,12]"#.into()),
            (SET_KEY, js(&SetState { rating: 1700, games: 50, wins: 30, glicko: 1700.0, rd: 60.0, vol: 0.06, theme: "fork".into(), ..Default::default() })),
            ("rs.settings.v1", r#"{"theme":"light"}"#.into()), ("rs.tabs", "[]".into()),
        ]);
        (a, b)
    }

    #[test]
    fn repertoires_meet_by_name() {
        let (a, b) = two();
        let (out, g) = merge(&a, &b);
        let m = apply(&a, &out);
        assert_eq!((g.repertoires, g.moves, g.notes), (1, 3, 1));
        let first: Repertoire = read(&m, "rsbase.repertoire").unwrap();
        assert_eq!(first.w[START].moves.iter().map(|x| x.san.as_str()).collect::<Vec<_>>(), ["e4", "c4"]);
        assert_eq!(first.n[START], "mine\ntheirs");
        let blitz: Repertoire = read(&m, "rsbase.repertoire.1").unwrap();
        assert_eq!(blitz.w[START].moves.len(), 2);
        let list = RepList::from_keys(&m);
        assert_eq!((list.active, list.items.len()), (1, 3));
        let fun = list.items.iter().find(|x| x.name == "Fun").unwrap().id;
        assert_eq!(read::<Repertoire>(&m, &data_key(fun)).unwrap().w[START].moves[0].san, "b3");
        // the cards follow their repertoire to its number here
        assert!(RepReview::load(m.get(REP_REVIEW_KEY).map(|s| s.as_str())).cards.contains_key(&format!("{fun}:w|{START}")));
    }

    #[test]
    fn the_later_review_counts() {
        let (a, b) = two();
        let m = apply(&a, &merge(&a, &b).0);
        let cards = RepReview::load(m.get(REP_REVIEW_KEY).map(|s| s.as_str())).cards;
        // asked five days ago here and yesterday there
        assert_eq!((cards[&format!("w|{START}")].bx, cards[&format!("w|{START}")].seen, cards[&format!("w|{START}")].wrong), (0, 4, 2));
        assert_eq!((cards[&format!("1:w|{START}")].bx, cards[&format!("1:w|{START}")].seen), (1, 5));
        let p = PuzzleStore::from_json(m.get(PUZZLES_KEY).map(|s| s.as_str())).items;
        assert_eq!(p.iter().map(|x| (x.id.as_str(), x.bx, x.seen)).collect::<Vec<_>>(), [("p1", 2, 2), ("p2", 1, 9), ("p3", 0, 0)]);
    }

    #[test]
    fn the_best_results_stay() {
        let (a, b) = two();
        let (out, _) = merge(&a, &b);
        let m = apply(&a, &out);
        let eg: BTreeMap<String, EgEntry> = read(&m, EG_KEY).unwrap();
        assert_eq!((eg["kpk"].tries, eg["kpk"].wins, eg["kpk"].best, eg["krk"].tries), (4, 3, Some(0), 1));
        assert_eq!(m[STREAK_KEY], "11");
        assert_eq!(m["rs.timed.v1"], r#"["2026-12-22",5,14]"#);
        let set = SetState::load(Some(&m[SET_KEY]));
        assert_eq!((set.rating, set.games, set.theme.as_str()), (1700, 50, ""));
        // what belongs to the computer stays
        assert!(!out.contains_key("rs.settings.v1") && !out.contains_key("rs.tabs"));
    }

    #[test]
    fn the_daily_mark_the_hidden_board_and_the_repeated_set_meet() {
        let get = |mine: &[(&str, &str)], theirs: &[(&str, &str)]| {
            let k = |v: &[(&str, &str)]| v.iter().map(|(k, s)| (k.to_string(), s.to_string())).collect::<Keys>();
            let (mine, theirs, mut out, mut g) = (k(mine), k(theirs), Keys::new(), Gain::default());
            merge_results(&mine, &theirs, "2026-12-23", &mut out, &mut g);
            assert_eq!(g.results, out.len());
            let mut again = Keys::new();
            merge_results(&apply(&mine, &out), &theirs, "2026-12-23", &mut again, &mut g);
            assert!(again.is_empty(), "{again:?}");
            out.into_values().next()
        };
        let (won, lost, old) = (r#"["2026-12-23",true]"#, r#"["2026-12-23",false]"#, r#"["2026-12-22",true]"#);
        let daily = |a, b| get(&[(DAILY_KEY, a)], &[(DAILY_KEY, b)]);
        assert_eq!((daily(old, lost).as_deref(), daily(lost, won).as_deref(), daily(won, lost), daily(won, won)), (Some(lost), Some(won), None, None));
        assert_eq!((get(&[], &[(DAILY_KEY, old)]), get(&[], &[(DAILY_KEY, won)]).as_deref()), (None, Some(won)));

        let (few, many) = (r#"{"level":1500,"solved":4,"tried":5,"row":4}"#, r#"{"level":1300,"solved":4,"tried":12,"row":0}"#);
        assert_eq!((get(&[(HIDDEN_KEY, few)], &[(HIDDEN_KEY, many)]).as_deref(), get(&[(HIDDEN_KEY, many)], &[(HIDDEN_KEY, few)])), (Some(many), None));
        assert_eq!(get(&[], &[(HIDDEN_KEY, few)]).as_deref(), Some(few));

        let set = |id: &str, times: &str| format!(r#"{{"set":[{{"id":"{id}","fen":"","first":"","line":[],"rating":1200}}],"times":[{times}]}}"#);
        let cycle = |a: &str, b: &str| get(&[(CYCLE_KEY, a)], &[(CYCLE_KEY, b)]);
        let (a0, a1, a2, b1, b2) = (set("a", ""), set("a", "[9000,50]"), set("a", "[9000,50],[4000,55]"), set("b", "[8000,40]"), set("b", "[8000,40],[3000,41]"));
        assert_eq!((cycle(&a1, &a2), cycle(&a2, &a1), cycle(&a1, &b2), cycle(&a0, &b1)), (Some(a2.clone()), None, None, Some(b1)));
        assert_eq!((get(&[], &[(CYCLE_KEY, &a0)]), cycle(&a1, r#"{"set":[]}"#), cycle(&a1, "7")), (Some(a0), None, None));
    }

    #[test]
    fn saved_searches_and_the_puzzle_history_meet() {
        let set = |names: &[&str], theme: &str| js(&crate::settings::Settings { theme: theme.into(), searches: names.iter().map(|n| SavedSearch { name: n.to_string(), position: true, ..Default::default() }).collect(), ..Default::default() });
        let at = |id: &str, t: u32| format!(r#"{{"id":"{id}","t":{t}}}"#);
        let (hist, seen) = (DATA_FILES[0].0, DATA_FILES[1].0);
        let a = keys(&[(SETTINGS_KEY, set(&["Tal", "carlsbad"], "dark")), (hist, format!("{}\n{}\n", at("p", 1), at("q", 5))), (seen, "p\nq\n".into())]);
        let b = keys(&[(SETTINGS_KEY, set(&["Carlsbad", "Rook endings"], "light")), (hist, format!("{}\n{}\n", at("p", 1), at("r", 3))), (seen, "p\nr\n".into())]);
        let (out, g) = merge(&a, &b);
        assert_eq!((g.searches, g.trained), (1, 1));
        let s = crate::settings::Settings::parse(&out[SETTINGS_KEY]).0;
        assert_eq!((s.theme.as_str(), s.searches.iter().map(|x| x.name.as_str()).collect::<Vec<_>>()), ("dark", vec!["carlsbad", "Rook endings", "Tal"]));
        assert_eq!(crate::trainlogic::parse_history(&out[hist]).iter().map(|x| x.id.clone()).collect::<Vec<_>>(), ["p", "r", "q"]);
        assert_eq!(out[seen], "p\nq\nr\n");
        assert!(merge(&apply(&a, &out), &b).1.is_empty());
        let full = keys(&[(SETTINGS_KEY, set(&(0..MAX_SAVED).map(|_| "x").collect::<Vec<_>>(), "dark"))]);
        assert_eq!(merge(&full, &b).1.searches_out, ["Carlsbad", "Rook endings"]);
    }

    #[test]
    fn a_second_merge_changes_nothing() {
        let (a, b) = two();
        let m = apply(&a, &merge(&a, &b).0);
        let (out, g) = merge(&m, &b);
        assert!(out.is_empty() && g.is_empty(), "{g:?}");
        // and the other computer gets the same from the merged data, whichever way round
        let n = apply(&b, &merge(&b, &m).0);
        assert!(merge(&m, &n).1.is_empty() && merge(&n, &m).1.is_empty());
    }

    #[test]
    fn a_full_list_names_what_is_left_out() {
        let (mut a, b) = two();
        let items: Vec<String> = (0..20).map(|i| format!(r#"{{"id":{i},"name":"R{i}"}}"#)).collect();
        a.insert(LIST_KEY.into(), format!(r#"{{"active":0,"next":20,"items":[{}]}}"#, items.join(",")));
        let (_, g) = merge(&a, &b);
        assert_eq!(g.repertoires, 0);
        assert_eq!(g.left_out.len(), 3);
    }

    #[test]
    fn an_empty_or_broken_backup_adds_nothing() {
        let (a, _) = two();
        assert!(merge(&a, &Keys::new()).1.is_empty());
        let bad = keys(&[("rsbase.repertoire", "{".into()), (PUZZLES_KEY, "7".into()), (EG_KEY, "[]".into()), (REP_REVIEW_KEY, "x".into())]);
        assert!(merge(&a, &bad).1.is_empty());
    }
}

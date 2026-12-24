// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Repertoire → "My games against my repertoire": compares the user's own games with the repertoire of one colour. The
//! games come from the accounts in the list of databases, from My analysed games and from the open PGN file; a game
//! that is in more than one of them counts once. The result has the form of a repertoire scan (repscan.rs) and is
//! shown in its dialog. Kind 0 is a move of the user that differs from the prepared ones, the other kinds are those of
//! the scan.
//!
//! Positions are compared, so another order of moves is no difference. A game that is back in the repertoire within
//! AWAY half-moves has not left it, and only the last time that a game leaves it counts.

use std::collections::{BTreeMap, HashMap, HashSet};
use std::sync::mpsc::{channel, Receiver};

use super::repertoire::REntry;
use super::repscan::{From, Hole, RepScan};
use super::RsApp;
use crate::chess::pgn;
use crate::chess::position::{Color as Side, Position};
use crate::i18n::t;
use crate::trainlogic::{norm_name, sides_for};

/// How long a game may be away from the repertoire and still come back to it
const AWAY: usize = 10;
/// No repertoire is longer (half-moves)
const LONGEST: usize = 100;
/// A larger open file is not read
const MAX_OPEN: u64 = 256 * 1024 * 1024;

/// A file with games of the user, and the names the user has in it
pub struct Source { pub label: String, pub path: String, pub names: Vec<String> }

/// The side of the user in a game. A name that is exactly one of the user's goes before one that only contains it:
/// "ali" is also a word of "ali-b".
fn my_side(white: &str, black: &str, names: &[String]) -> Vec<Side> {
    let same = |h: &str| { let h = norm_name(h); !h.is_empty() && names.iter().any(|n| norm_name(n) == h) };
    match (same(white), same(black)) { (true, false) => vec![Side::W], (false, true) => vec![Side::B], _ => sides_for(white, black, names, false) }
}

/// "2026-12-01", or as much of the date as is known
fn date_of(h: &dyn Fn(&str) -> String) -> String {
    let d = Some(h("UTCDate")).filter(|d| !d.is_empty()).unwrap_or_else(|| h("Date"));
    d.split('.').take_while(|x| !x.is_empty() && x.bytes().all(|b| b.is_ascii_digit())).collect::<Vec<_>>().join("-")
}

struct Exit { kind: u8, key: String, ply: usize, uci: String, prepared: Vec<String> }

struct Book<'a> {
    moves: &'a BTreeMap<String, REntry>,
    /// every position of the repertoire, also those at the ends of the lines
    known: HashSet<String>,
}

impl<'a> Book<'a> {
    fn new(moves: &'a BTreeMap<String, REntry>) -> Self {
        let mut known: HashSet<String> = moves.iter().filter(|(_, e)| !e.moves.is_empty()).map(|(k, _)| k.clone()).collect();
        for e in moves.values() {
            let Ok(p) = Position::from_fen(&e.fen, false) else { continue };
            for m in &e.moves { if let Some(x) = p.move_from_uci(&m.uci) { known.insert(p.apply(&x).key()); } }
        }
        Book { moves, known }
    }

    /// Where a game leaves the repertoire, and its moves up to a little after that. None if it ends inside.
    fn walk(&self, sans: &[String], c: Side) -> (Option<Exit>, Vec<String>) {
        let mut pos = Position::start();
        let mut line: Vec<String> = vec![];
        let mut out: Option<Exit> = None;
        for san in sans.iter().take(LONGEST) {
            let key = pos.key();
            if out.is_some() && self.known.contains(&key) { out = None; }
            if out.as_ref().is_some_and(|x| line.len() > x.ply + AWAY) { break; }
            let Some(m) = pos.move_from_san(san) else { return (out, line) };
            let uci = pos.to_uci(&m);
            if out.is_none() {
                let mine = pos.turn == c;
                let prepared: Vec<String> = self.moves.get(&key).map(|e| e.moves.iter().map(|m| m.uci.clone()).collect()).unwrap_or_default();
                let kind = if prepared.contains(&uci) { None } else { Some(match (prepared.is_empty(), mine) { (false, true) => 0, (false, false) => 1, (true, true) => 2, (true, false) => 3 }) };
                if let Some(kind) = kind { out = Some(Exit { kind, key, ply: line.len(), uci: uci.clone(), prepared }); }
            }
            line.push(uci);
            pos = pos.apply(&m);
        }
        if self.known.contains(&pos.key()) { out = None; }
        (out, line)
    }
}

/// Compares the games of the texts with the repertoire of one colour. `texts`: (name of the source, names of the user,
/// PGN)
pub fn compare(texts: &[(String, Vec<String>, String)], moves: &BTreeMap<String, REntry>, c: Side) -> RepScan {
    let book = Book::new(moves);
    let mut d = RepScan { color: c, source: String::new(), from: From::Mine, games: 0, entered: 0, avg10: 0, hole_games: 0, holes: vec![], own: 0, kept: 0 };
    let (mut ids, mut seen) = (HashSet::new(), HashSet::new());
    // by kind, position and move; with the answers
    let mut holes: HashMap<(u8, String, String), (Hole, BTreeMap<String, u64>)> = HashMap::new();
    let mut labels = vec![];
    for (label, names, text) in texts {
        let before = d.games;
        for g in pgn::index_pgn(text) {
            let h = |k: &str| g.headers.iter().find(|x| x.0 == k).map(|x| x.1.trim().to_string()).unwrap_or_default();
            if !my_side(&h("White"), &h("Black"), names).contains(&c) { continue; }
            if !h("FEN").is_empty() || !matches!(h("Variant").to_lowercase().as_str(), "" | "standard" | "chess") { continue; }
            let body = &text[g.start..g.end];
            let sans = pgn::mainline_sans(body);
            if sans.is_empty() { continue; }
            // the copy in My analysed games keeps the address of the game; without one the moves decide
            let id = crate::accounts::game_id(body);
            let same = (norm_name(&h("White")), norm_name(&h("Black")), date_of(&h), h("Round"), sans.iter().map(|s| s.trim_end_matches(['+', '#'])).collect::<Vec<_>>().join(" "));
            let known = match &id { Some(id) => ids.contains(id), None => seen.contains(&same) };
            let date = same.2.clone();
            seen.insert(same);
            ids.extend(id);
            if known { continue; }
            d.games += 1;
            let (exit, line) = book.walk(&sans, c);
            let Some(x) = exit else { d.kept += 1; continue };
            if x.kind == 0 { d.own += 1; }
            let score = match h("Result").as_str() { "1-0" => Some(if c == Side::W { 2 } else { 0 }), "0-1" => Some(if c == Side::B { 2 } else { 0 }), "1/2-1/2" => Some(1), _ => None };
            let mv = if x.kind == 2 { String::new() } else { x.uci.clone() };
            let (hole, answers) = holes.entry((x.kind, x.key.clone(), mv)).or_default();
            hole.games += 1;
            if let Some(s) = score { hole.known += 1; hole.score2 += s; }
            if let Some(a) = line.get(if x.kind == 2 { x.ply } else { x.ply + 1 }) { *answers.entry(a.clone()).or_default() += 1; }
            // the line is that of the last game
            if hole.games == 1 || date > hole.last {
                (hole.kind, hole.key, hole.mv, hole.prepared, hole.last) = (x.kind, x.key, x.uci, x.prepared, date);
                hole.line = line[..x.ply].to_vec();
            }
        }
        if d.games > before { labels.push(label.clone()); }
    }
    d.source = labels.join(", ");
    d.entered = d.games;
    d.holes = holes.into_values().map(|(mut h, a)| {
        h.answers = a.into_iter().collect();
        h.answers.sort_by(|x, y| y.1.cmp(&x.1).then(x.0.cmp(&y.0)));
        h
    }).collect();
    d.holes.sort_by(|a, b| b.games.cmp(&a.games).then_with(|| b.last.cmp(&a.last)).then_with(|| a.line.cmp(&b.line)).then_with(|| a.mv.cmp(&b.mv)));
    d
}

impl RsApp {
    /// The files in which the user's own games are looked for
    fn repmine_sources(&self) -> Vec<Source> {
        let lib = self.library_files();
        let mut v: Vec<Source> = self.accounts().into_iter().filter(|a| lib.contains(&a.path))
            .map(|a| Source { label: format!("{} · {}", if a.site == "chesscom" { t("Chess.com") } else { t("Lichess") }, a.user), path: a.path, names: vec![a.user] }).collect();
        // for a game against the engine here the user is "You"
        v.push(Source { label: t("My analysed games"), path: super::mygames::my_games_path().to_string_lossy().to_string(), names: self.my_names() });
        let open = self.db_path();
        let names = crate::trainlogic::split_names(&self.s.my_names);
        if !names.is_empty() && self.db.total > 0 && self.db.kind == "user" && open.to_lowercase().ends_with(".pgn") && !v.iter().any(|s| s.path == open) {
            v.push(Source { label: self.db.title_text().to_string(), path: open, names });
        }
        v
    }

    /// Reads the games in a thread, so that the window stays alive with large files
    pub(super) fn repmine_start(&mut self, ctx: &egui::Context, c: Side) -> Receiver<RepScan> {
        let (tx, rx) = channel();
        let sources = self.repmine_sources();
        let book = { let r = self.rep(); if c == Side::W { r.w.clone() } else { r.b.clone() } };
        let ctx = ctx.clone();
        std::thread::spawn(move || {
            let texts: Vec<(String, Vec<String>, String)> = sources.into_iter()
                .filter(|s| std::fs::metadata(&s.path).is_ok_and(|m| m.len() <= MAX_OPEN))
                .filter_map(|s| Some((s.label, s.names, super::mygames::decode(std::fs::read(&s.path).ok()?)))).collect();
            let _ = tx.send(compare(&texts, &book, c));
            ctx.request_repaint();
        });
        rx
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use super::super::repertoire::Repertoire;
    use crate::chess::game::Game;

    fn rep(lines: &[&str], c: Side) -> BTreeMap<String, REntry> {
        let mut r = Repertoire::default();
        for l in lines {
            let mut g = Game::default();
            let mut at = g.root;
            for s in l.split(' ') { at = g.play_san(s, at).unwrap(); }
            r.add_game(c, &g);
        }
        if c == Side::W { r.w } else { r.b }
    }

    fn game(white: &str, black: &str, date: &str, result: &str, moves: &str) -> String {
        format!("[Event \"x\"]\n[White \"{white}\"]\n[Black \"{black}\"]\n[Date \"{date}\"]\n[Result \"{result}\"]\n\n{moves} {result}\n\n")
    }

    fn run(names: &[&str], games: &[String], rep: &BTreeMap<String, REntry>, c: Side) -> RepScan {
        compare(&[("a".into(), names.iter().map(|n| n.to_string()).collect(), games.concat())], rep, c)
    }

    /// "kind line move games score2/known last"
    fn rows(d: &RepScan) -> Vec<String> { d.holes.iter().map(|h| format!("{} {} {} {} {}/{} {}", h.kind, h.line.join(","), h.mv, h.games, h.score2, h.known, h.last)).collect() }

    #[test]
    fn white_leaves_and_is_left() {
        let r = rep(&["e4 e5 Nf3 Nc6 Bb5 a6 Ba4", "e4 c5 Nf3 d6"], Side::W);
        let d = run(&["Şahin, Ali"], &[
            game("Sahin, Ali", "B", "2026.01.05", "1-0", "1. e4 e5 2. Nf3 {x} Nc6 (2... d6 3. d4) 3. Bc4! Bc5 4. c3"),
            game("SAHIN, ALI", "C", "2026.03.01", "0-1", "1.e4 e5 2.Nf3 Nc6 3.Bc4 Nf6"),
            // an opponent's move without an answer, and a prepared one after which nothing is prepared
            game("Sahin, Ali", "D", "2026.02.??", "1/2-1/2", "1. e4 e6 2. d4 d5"),
            game("Sahin, Ali", "E", "????.??.??", "*", "1. e4 c5 2. Nf3 d6 3. d4 cxd4"),
            // the end of a line, a game that ends inside the repertoire, and games of others
            game("Sahin, Ali", "F", "2026.01.01", "1-0", "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O"),
            game("Sahin, Ali", "G", "2026.01.01", "1-0", "1. e4 e5 2. Nf3 Nc6"),
            game("X", "Y", "2026.01.01", "1-0", "1. d4 d5"),
            game("X", "Sahin, Ali", "2026.01.01", "1-0", "1. d4 d5"),
        ], &r, Side::W);
        assert_eq!((d.games, d.own, d.kept, d.source.as_str()), (6, 2, 1, "a"));
        assert_eq!(rows(&d), [
            "0 e2e4,e7e5,g1f3,b8c6 f1c4 2 2/2 2026-03-01",
            "1 e2e4 e7e6 1 1/1 2026-02",
            "3 e2e4,e7e5,g1f3,b8c6,f1b5,a7a6,b5a4 g8f6 1 2/1 2026-01-01",
            "2 e2e4,c7c5,g1f3,d7d6 d2d4 1 0/0 ",
        ]);
        assert_eq!(d.holes[0].prepared, ["f1b5"]);
        assert_eq!(d.holes[1].answers, [("d2d4".to_string(), 1)]);
        assert_eq!(d.holes[3].answers, [("d2d4".to_string(), 1)]);
    }

    /// The chapters of a study and the games of a broadcast share the start of their address, which is no game's id.
    #[test]
    fn games_from_a_study_are_all_counted() {
        let r = rep(&["e4 e5"], Side::W);
        for site in ["study/AbCdEfGh", "broadcast/some-open/round-3/AbCdEfGh"] {
            let games: Vec<String> = ["1. e4 e5 2. Nf3", "1. d4 d5", "1. c4 e5"].iter().enumerate()
                .map(|(i, m)| game("me", "a", "2026.01.01", "1-0", m).replace("[White", &format!("[Site \"https://lichess.org/{site}/Chapter{i}\"]\n[White"))).collect();
            assert_eq!(run(&["me"], &games, &r, Side::W).games, 3, "{site}");
        }
    }

    #[test]
    fn another_order_of_moves() {
        let r = rep(&["d4 d5 c4 e6 Nc3 Nf6 Bg5"], Side::W);
        let d = run(&["me"], &[
            // back in the repertoire after 1.c4 e6 2.Nc3 d5 3.d4, and there the prepared move or another one is played
            game("me", "a", "2026.01.01", "1-0", "1. c4 e6 2. Nc3 d5 3. d4 Nf6 4. Bg5"),
            game("me", "b", "2026.01.02", "0-1", "1. c4 e6 2. Nc3 d5 3. d4 Nf6 4. Nf3"),
            game("me", "c", "2026.01.03", "0-1", "1. d4 Nf6 2. c4 e6 3. Nc3 d5 4. Nf3"),
            // it does not come back
            game("me", "d", "2026.01.04", "1-0", "1. c4 e5 2. Nc3"),
        ], &r, Side::W);
        assert_eq!((d.games, d.own, d.kept), (4, 3, 1));
        // two orders of moves, one position; the line is that of the last game
        assert_eq!(rows(&d), ["0 d2d4,g8f6,c2c4,e7e6,b1c3,d7d5 g1f3 2 0/2 2026-01-03", "0  c2c4 1 2/1 2026-01-04"]);
    }

    #[test]
    fn black_and_the_same_game_twice() {
        let r = rep(&["e4 c5 Nf3 d6 d4 cxd4", "d4 Nf6 c4 e6"], Side::B);
        let g = "[Event \"x\"]\n[Site \"https://lichess.org/abcdefgh\"]\n[White \"w\"]\n[Black \"me\"]\n[UTCDate \"2026.01.02\"]\n[Result \"0-1\"]\n\n1. e4 c5 2. c3 d5 0-1\n\n";
        let copy = g.replace("lichess.org/abcdefgh", "lichess.org/abcdefgh/black").replace("c5 2.", "c5 {good} 2.");
        let texts = [
            ("one".to_string(), vec!["Me".to_string()], format!("{g}{}{}", game("ali-me", "me", "2026.01.01", "1-0", "1. e4 e5"), game("w", "me", "2026.01.01", "1-0", "1. e4 c5 2. Nf3 d6 3. d4 cxd4"))),
            ("two".to_string(), vec!["me".to_string()], format!("{copy}{}", game("w", "me", "2026.01.01", "1-0", "1. e4 c5 2. Nf3 d6 3. d4 cxd4"))),
        ];
        let d = compare(&texts, &r, Side::B);
        assert_eq!((d.games, d.own, d.kept, d.source.as_str()), (3, 1, 1, "one"));
        assert_eq!(rows(&d), ["1 e2e4,c7c5 c2c3 1 2/1 2026-01-02", "0 e2e4 e7e5 1 0/1 2026-01-01"]);
        assert_eq!(d.holes[1].prepared, ["c7c5"]);
        // the opponent "ali-me" contains the name too, but the exact one decides
        assert_eq!(compare(&texts, &rep(&["e4"], Side::W), Side::W).games, 0);
    }

    #[test]
    fn games_from_other_positions_do_not_count() {
        let r = rep(&["e4 e5 Nf3"], Side::W);
        let set = game("me", "a", "2026.01.01", "1-0", "1. d4").replace("[Date", "[FEN \"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1\"]\n[Date");
        let variant = game("me", "a", "2026.01.01", "1-0", "1. d4").replace("[Date", "[Variant \"Atomic\"]\n[Date");
        assert_eq!(run(&["me"], &[set, variant], &r, Side::W).games, 0);
        assert_eq!(run(&[], &[game("me", "a", "2026.01.01", "1-0", "1. d4")], &r, Side::W).games, 0);
    }
}

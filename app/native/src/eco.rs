// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Classifies openings (ECO code and English name) and provides the opening book, both from the
//! lichess-org/chess-openings data (CC0, assets/data/openings.tsv). Positions are compared, so transpositions are
//! found.

use std::collections::HashMap;
use std::sync::OnceLock;

use crate::chess::game::{Game, NodeId};
use crate::chess::position::Position;

#[derive(Clone, Debug)]
pub struct Opening { pub eco: String, pub name: String, pub plies: usize }

#[derive(Clone, Debug)]
pub struct BookMove { pub uci: String, pub san: String, pub lines: u32, pub eco: String, pub name: String }

struct BookEntry { uci: String, san: String, lines: u32, child: String, shortest: usize }

struct Data { lines: Vec<(String, String, Vec<String>)>, table: HashMap<String, Opening>, book: HashMap<String, Vec<BookEntry>> }

static DATA: OnceLock<Data> = OnceLock::new();

fn data() -> &'static Data {
    DATA.get_or_init(|| {
        let txt = include_str!("../assets/data/openings.tsv");
        let lines: Vec<(String, String, Vec<String>)> = txt.lines().filter(|l| !l.starts_with('#') && !l.is_empty())
            .filter_map(|l| { let mut it = l.splitn(3, '|'); Some((it.next()?.to_string(), it.next()?.to_string(), it.next()?.split(' ').map(String::from).collect())) }).collect();
        let mut table: HashMap<String, Opening> = HashMap::new();
        let mut book: HashMap<String, Vec<BookEntry>> = HashMap::new();
        let mut seen: HashMap<String, (Position, String, String)> = HashMap::new();
        let start = Position::start();
        for (idx, (eco, name, moves)) in lines.iter().enumerate() {
            let mut p = start;
            let mut k = start.key();
            let mut prefix = String::new();
            let mut ok = true;
            for san in moves {
                let next = if prefix.is_empty() { san.clone() } else { format!("{prefix} {san}") };
                let hit = match seen.get(&next) {
                    Some(h) => h.clone(),
                    None => {
                        let Some(m) = p.move_from_san(san) else { ok = false; break };
                        let q = p.apply(&m);
                        let h = (q, q.key(), p.to_uci(&m));
                        seen.insert(next.clone(), h.clone());
                        h
                    }
                };
                let list = book.entry(k.clone()).or_default();
                if let Some(x) = list.iter_mut().find(|x| x.uci == hit.2) {
                    x.lines += 1;
                    if moves.len() < lines[x.shortest].2.len() { x.shortest = idx; }
                } else {
                    list.push(BookEntry { uci: hit.2.clone(), san: san.clone(), lines: 1, child: hit.1.clone(), shortest: idx });
                }
                p = hit.0;
                k = hit.1;
                prefix = next;
            }
            if !ok { continue; }
            let replace = match table.get(&k) { None => true, Some(prev) => prev.plies < moves.len() };
            if replace { table.insert(k, Opening { eco: eco.clone(), name: name.clone(), plies: moves.len() }); }
        }
        Data { lines, table, book }
    })
}

/// The book's moves from a position, the most played line first
pub fn book_moves(pos: &Position) -> Vec<BookMove> {
    let d = data();
    let Some(list) = d.book.get(&pos.key()) else { return vec![] };
    let mut out: Vec<BookMove> = list.iter().map(|x| {
        let (eco, name) = match d.table.get(&x.child) { Some(o) => (o.eco.clone(), o.name.clone()), None => (d.lines[x.shortest].0.clone(), d.lines[x.shortest].1.clone()) };
        BookMove { uci: x.uci.clone(), san: x.san.clone(), lines: x.lines, eco, name }
    }).collect();
    out.sort_by(|a, b| b.lines.cmp(&a.lines).then_with(|| a.san.cmp(&b.san)));
    out
}

/// Is the move theory? Some lines of the book show a trap, such as 1.f3 e5 2.g4 Qh4#. A move that allows mate in one
/// is not theory.
pub fn in_book(pos: &Position, uci: &str) -> bool {
    data().book.get(&pos.key()).is_some_and(|l| l.iter().any(|x| x.uci == uci)) && !pos.move_from_uci(uci).is_some_and(|m| mate_in_one(&pos.apply(&m)))
}

fn mate_in_one(pos: &Position) -> bool { pos.legal_moves().iter().any(|m| pos.apply(m).is_checkmate()) }

/// The deepest known opening in a sequence of positions, starting at the root
pub fn classify(positions: &[Position]) -> Option<Opening> {
    let d = data();
    let mut best = None;
    for p in positions { if let Some(h) = d.table.get(&p.key()) { best = Some(h.clone()); } }
    best
}

/// The opening of the moves up to a node of the game tree (first 40 positions)
pub fn classify_node(game: &Game, id: NodeId) -> Option<Opening> {
    let mut ps = vec![game.node(game.root).pos];
    for n in game.path(id) { ps.push(game.node(n).pos); }
    ps.truncate(40);
    classify(&ps)
}

/// The same for every node of a tree
pub fn openings_in(game: &Game) -> Vec<Option<&'static Opening>> {
    let d = data();
    let mut out = vec![None; game.nodes.len()];
    let mut todo = vec![(game.root, 1, None)];
    while let Some((n, depth, before)) = todo.pop() {
        let op = if depth <= 40 { d.table.get(&game.node(n).pos.key()).or(before) } else { before };
        out[n] = op;
        todo.extend(game.node(n).children.iter().map(|&c| (c, depth + 1, op)));
    }
    out
}

/// How many plies a line of nodes, root first, follows the opening book
pub fn book_plies(game: &Game, nodes: &[NodeId]) -> usize {
    let mut n = 0;
    for i in 1..nodes.len() {
        if !in_book(&game.node(nodes[i - 1]).pos, &game.node(nodes[i]).uci) { break; }
        n = i;
    }
    n
}

/// The shortest opening name with a given ECO code
pub fn name_of(code: &str) -> Option<String> {
    static NAMES: OnceLock<HashMap<String, String>> = OnceLock::new();
    let m = NAMES.get_or_init(|| {
        let mut m: HashMap<String, String> = HashMap::new();
        for (eco, name, _) in &data().lines {
            match m.get(eco) { Some(prev) if prev.chars().count() <= name.chars().count() => {}, _ => { m.insert(eco.clone(), name.clone()); } }
        }
        m
    });
    m.get(code).cloned()
}

/// The opening lines with at least `min_plies` moves: (eco, name, SAN moves)
pub fn lines_min(min_plies: usize) -> Vec<(String, String, Vec<String>)> {
    data().lines.iter().filter(|l| l.2.len() >= min_plies).cloned().collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_trap_in_the_book_is_not_theory() {
        let after = |moves: &[&str]| { let mut p = Position::start(); for m in moves { let x = p.move_from_san(m).unwrap(); p = p.apply(&x); } p };
        assert!(in_book(&after(&[]), "f2f3") && in_book(&after(&["f3"]), "e7e5"));
        assert!(!in_book(&after(&["f3", "e5"]), "g2g4"), "2.g4 allows mate");
        assert!(book_moves(&after(&["f3", "e5"])).iter().any(|m| m.uci == "g2g4"), "the line itself stays in the book");
        assert!(in_book(&after(&["e4", "e5", "Nf3"]), "b8c6"));
        // of all lines of the book, only a few have such a move
        let n = data().lines.iter().filter(|l| { let mut p = Position::start(); l.2.iter().any(|s| { let m = p.move_from_san(s).unwrap(); let bad = !in_book(&p, &p.to_uci(&m)); p = p.apply(&m); bad }) }).count();
        println!("{n} of {} lines", data().lines.len());
        assert!((1..=20).contains(&n), "{n}");
    }
}

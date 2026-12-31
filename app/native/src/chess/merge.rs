// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Merges games: the moves of one game are added to another as variations.
//!
//! - Moves that both games share are walked together. Comments, symbols, evaluations and training questions that the
//!   target lacks are taken over.
//! - Where the source leaves the target's moves, its continuation becomes a new variation. If that continuation
//!   reaches a position that the target already has (a transposition), only the moves up to it are added and merging
//!   goes on from the target's node for that position, so the same moves are not stored twice.
//! - The first move of each new variation can carry a label, for example "Carlsen – Nepomniachtchi, 2021".

use std::collections::{HashMap, HashSet};

use super::game::{Game, Node, NodeId};
use crate::i18n::t;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Stats { pub added: usize, pub transpositions: usize, pub ok: bool, pub reason: String }

/// "Carlsen – Nepomniachtchi, 2021" from the headers of a game, or "" when nothing is known
pub fn game_label(g: &Game) -> String {
    let get = |k: &str| g.header(k).map(|v| v.trim()).filter(|v| !v.is_empty() && *v != "?").unwrap_or("").to_string();
    let surname = |n: String| if n.contains(',') { n.split(',').next().unwrap_or("").trim().to_string() } else { n };
    let (w, b) = (surname(get("White")), surname(get("Black")));
    let date = get("Date");
    let year = if date.len() >= 4 && date.as_bytes()[..4].iter().all(|c| c.is_ascii_digit()) { date[..4].to_string() } else { String::new() };
    let players = if !w.is_empty() || !b.is_empty() { format!("{} – {}", if w.is_empty() { "?" } else { &w }, if b.is_empty() { "?" } else { &b }) } else { String::new() };
    [players, year].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(", ")
}

fn take_annotations(dst: &mut Node, src: &Node) {
    if dst.comment.is_empty() && !src.comment.is_empty() { dst.comment = src.comment.clone(); }
    if dst.pre_comment.is_empty() && !src.pre_comment.is_empty() { dst.pre_comment = src.pre_comment.clone(); }
    if dst.nags.is_empty() && !src.nags.is_empty() { dst.nags = src.nags.clone(); }
    if dst.eval.is_none() && src.eval.is_some() { dst.eval = src.eval; }
    if dst.shapes.is_empty() && !src.shapes.is_empty() { dst.shapes = src.shapes.clone(); }
    if dst.clock.is_empty() && !src.clock.is_empty() { dst.clock = src.clock.clone(); }
    if dst.quiz.is_none() { dst.quiz = src.quiz.clone(); }
    if dst.critical == 0 { dst.critical = src.critical; }
    if dst.other.is_empty() { dst.other = src.other.clone(); }
}

/// Copies the source node under `parent`, without linking it yet.
fn copy_node(tg: &mut Game, parent: NodeId, src: &Node) -> NodeId {
    let mut n = src.clone();
    n.parent = Some(parent);
    n.depth = tg.node(parent).depth + 1;
    n.children.clear();
    if let Some(m) = src.mv { n.san = tg.node(parent).pos.to_san(&m); }
    let id = tg.nodes.len();
    tg.nodes.push(n);
    id
}

/// Copies `s` and everything after it and attaches the copy to `parent`. With `stop_at`, the main line is copied only
/// up to that node, together with the side variations on the way. Returns the copy of `s`.
fn copy_line(tg: &mut Game, src: &Game, parent: NodeId, s0: NodeId, stop_at: Option<NodeId>, st: &mut Stats) -> NodeId {
    let first = copy_node(tg, parent, src.node(s0));
    tg.nodes[parent].children.push(first);
    st.added += 1;
    let (mut s, mut d) = (s0, first);
    loop {
        if Some(s) == stop_at { break; }
        let kids = src.node(s).children.clone();
        if kids.is_empty() { break; }
        for &k in &kids[1..] { copy_line(tg, src, d, k, None, st); }
        let next = copy_node(tg, d, src.node(kids[0]));
        tg.nodes[d].children.insert(0, next);   // the main continuation stays first
        st.added += 1;
        s = kids[0];
        d = next;
    }
    first
}

/// The positions of the target tree. The main line comes first, so that a transposition prefers it.
fn position_map(g: &Game) -> HashMap<String, NodeId> {
    let mut map = HashMap::new();
    map.insert(g.node(g.root).pos.key(), g.root);
    for n in g.mainline() { map.entry(g.node(n).pos.key()).or_insert(n); }
    let mut stack = vec![g.root];
    // depth first, in the order of the children
    let mut order = vec![];
    while let Some(n) = stack.pop() { order.push(n); for &c in g.node(n).children.iter().rev() { stack.push(c); } }
    for n in order { map.entry(g.node(n).pos.key()).or_insert(n); }
    map
}

/// Merges `source` into `target`, which is changed in place. `label` goes before the first move of each new
/// variation.
pub fn merge_into(target: &mut Game, source: &Game, label: &str) -> Stats {
    let mut st = Stats { ok: true, ..Default::default() };
    if target.node(target.root).pos.key() != source.node(source.root).pos.key() {
        st.ok = false;
        st.reason = t("The games start from different positions");
        return st;
    }
    let map = position_map(target);
    let mut seen: HashSet<(NodeId, NodeId)> = HashSet::new();
    let labelled = |g: &mut Game, n: NodeId| {
        if !label.is_empty() && !g.node(n).pre_comment.contains(label) {
            let pc = &mut g.node_mut(n).pre_comment;
            *pc = if pc.is_empty() { label.to_string() } else { format!("{label} {pc}") };
        }
    };
    // (target node, source node) pairs on an explicit stack, because long games would need deep recursion
    let mut work = vec![(target.root, source.root)];
    while let Some((tn, sn)) = work.pop() {
        if !seen.insert((tn, sn)) { continue; }
        let src_node = source.node(sn).clone();
        take_annotations(target.node_mut(tn), &src_node);
        let mut later = vec![];
        for &sc in &src_node.children {
            let uci = &source.node(sc).uci;
            if let Some(&same) = target.node(tn).children.iter().find(|&&c| target.node(c).uci == *uci) { later.push((same, sc)); continue; }
            // new moves: follow the source's line and look for a position the target already has
            let mut hit = None;
            let mut x = Some(sc);
            while let Some(xi) = x {
                if let Some(&m) = map.get(&source.node(xi).pos.key()) { if m != tn { hit = Some((m, xi)); break; } }
                x = source.node(xi).children.first().copied();
            }
            match hit {
                Some((m, at)) => {
                    let first = copy_line(target, source, tn, sc, Some(at), &mut st);
                    labelled(target, first);
                    st.transpositions += 1;
                    // the moves after the transposition are merged at the target's node for that position
                    later.push((m, at));
                }
                None => { let first = copy_line(target, source, tn, sc, None, &mut st); labelled(target, first); }
            }
        }
        // reversed, so that the first child is merged first
        for w in later.into_iter().rev() { work.push(w); }
    }
    st
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chess::pgn;

    #[test]
    fn a_training_question_on_a_shared_move_comes_along() {
        let mut a = pgn::parse_game("1. e4 e5 2. Nf3 *").unwrap();
        let b = pgn::parse_game("1. e4 e5 {[%quiz 2 30 What now?][%emt 0:00:12]} 2. Bc4 *").unwrap();
        merge_into(&mut a, &b, "");
        let pgn = pgn::write_pgn(&a, true, true);
        assert!(pgn.contains("[%quiz 2 30 What now?]") && pgn.contains("[%emt 0:00:12]"), "{pgn}");
    }

    #[test]
    fn merge_variations_and_transpositions() {
        let mut a = pgn::parse_game("[White \"Carlsen, Magnus\"]\n[Black \"Nepo\"]\n[Date \"2021.12.03\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 *").unwrap();
        // the same start, but b leaves it at move 1 and transposes back: 1.Nf3 Nc6 2.e4 e5 reaches 1.e4 e5 2.Nf3 Nc6
        let b = pgn::parse_game("[White \"Anand\"]\n[Black \"Kramnik\"]\n[Date \"2008.??.??\"]\n\n1. Nf3 Nc6 2. e4 e5 3. Bc4 {new} *").unwrap();
        let st = merge_into(&mut a, &b, &game_label(&b));
        assert!(st.ok);
        assert_eq!(st.transpositions, 1);
        // Nf3 Nc6 e4 e5 are copied (4), and Bc4 after the transposition (1)
        assert_eq!(st.added, 5);
        for id in 0..a.nodes.len() { assert_eq!(a.ply(id), std::iter::successors(a.node(id).parent, |&p| a.node(p).parent).count()); }
        let txt = pgn::write_pgn(&a, true, true);
        assert!(txt.contains("Anand – Kramnik, 2008"), "{txt}");
        assert!(txt.contains("Bc4 {new}"), "{txt}");
        // merging a game with itself adds nothing
        let same = a.clone();
        let st2 = merge_into(&mut a, &same, "x");
        assert_eq!(st2.added, 0);
        assert_eq!(game_label(&a), "Carlsen – Nepo, 2021");
        let c = pgn::parse_game("[FEN \"8/8/8/8/8/8/k7/2K5 w - - 0 1\"]\n\n*").unwrap();
        assert!(!merge_into(&mut a, &c, "").ok);
    }
}

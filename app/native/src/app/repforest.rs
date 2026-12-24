// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! What the Repertoire screen, the practice of lines and the print show of one side of a repertoire: its trees, the
//! lines in them, and the layout of the list. A large repertoire has tens of thousands of lines, so all of it is built
//! once after a change and kept until the next one.

use std::cell::OnceCell;
use std::collections::{BTreeMap, HashMap, HashSet};

use super::repertoire::{pos_key, Repertoire};
use crate::chess::game::{Game, NodeId};
use crate::chess::position::{Color as Side, START_FEN};
use crate::eco::Opening;
use crate::gfx;
use crate::i18n::{local_san, t, tv};

/// A line: the number of its tree, and its moves from the root to a leaf
#[derive(Clone, Debug, PartialEq)]
pub struct Line { pub tree: usize, pub path: Vec<NodeId> }

/// A line by what it says, so that it is found again after a change: the FEN it starts from and its moves
pub type LineId = (String, Vec<String>);

impl Line {
    pub fn end(&self) -> NodeId { *self.path.last().unwrap() }
    pub fn id(&self, games: &[Game]) -> LineId { let g = &games[self.tree]; (g.start_fen.clone(), self.path.iter().map(|&n| g.node(n).uci.clone()).collect()) }
    pub fn is(&self, games: &[Game], id: &LineId) -> bool {
        let g = &games[self.tree];
        // the last moves differ most often
        self.path.len() == id.1.len() && self.path.iter().rev().zip(id.1.iter().rev()).all(|(&n, u)| g.node(n).uci == *u) && g.start_fen == id.0
    }
}

/// All lines of the trees
pub fn lines_of(games: &[Game]) -> Vec<Line> {
    let mut out = vec![];
    for (tree, g) in games.iter().enumerate() {
        let mut path: Vec<NodeId> = vec![];
        let mut todo: Vec<(usize, NodeId)> = g.node(g.root).children.iter().rev().map(|&c| (0, c)).collect();
        while let Some((depth, n)) = todo.pop() {
            path.truncate(depth);
            path.push(n);
            let ch = &g.node(n).children;
            if ch.is_empty() { out.push(Line { tree, path: path.clone() }); }
            todo.extend(ch.iter().rev().map(|&c| (depth + 1, c)));
        }
    }
    out
}

/// For each position of the trees, by its key, the shortest moves that lead there ("1.e4 c5 2.Nf3")
pub fn path_texts(games: &[Game]) -> BTreeMap<String, String> {
    let mut out = BTreeMap::new();
    for g in games {
        let mut queue = std::collections::VecDeque::from([(g.root, String::new())]);
        while let Some((n, text)) = queue.pop_front() {
            let node = g.node(n);
            let k = pos_key(&node.pos.to_fen());
            if out.contains_key(&k) { continue; }
            for &ch in &node.children {
                let c = g.node(ch);
                let p = node.pos;
                let num = if p.turn == Side::W { format!("{}.", p.fullmove) } else if text.is_empty() { format!("{}…", p.fullmove) } else { String::new() };
                let mv = format!("{num}{}", local_san(&c.san));
                queue.push_back((ch, if text.is_empty() { mv } else { format!("{text} {mv}") }));
            }
            out.insert(k, text);
        }
    }
    out
}

/// A line as a game of its own, with its last move on the board
pub fn line_game(tree: &Game, path: &[NodeId]) -> Game {
    let mut g = Game::new(&tree.start_fen, false).unwrap_or_default();
    let mut at = g.root;
    for &n in path { match g.play_uci(&tree.node(n).uci, at) { Some(c) => at = c, None => break } }
    g.go_to(at);
    g
}

/// The moves of a line that no other line uses: from the end back to the first position with a branch. Another line
/// that reaches a position of this one by other moves goes on with the same moves, so the moves after it stay.
pub fn own_moves(games: &[Game], line: &Line) -> std::ops::Range<usize> {
    let (tree, path) = (&games[line.tree], &line.path);
    let mut k = path.len() - 1;
    while k > 0 && tree.node(path[k - 1]).children.len() == 1 { k -= 1; }
    let key = |g: &Game, n: NodeId| pos_key(&g.node(n).pos.to_fen());
    let mine: HashMap<String, usize> = (k..path.len()).rev().map(|i| (key(tree, path[i]), i)).collect();
    let on_path: HashSet<NodeId> = path.iter().copied().collect();
    let mut end = path.len();
    for (t, g) in games.iter().enumerate() {
        for n in 0..g.nodes.len() {
            if t == line.tree && on_path.contains(&n) { continue; }
            if let Some(&i) = mine.get(&key(g, n)) { end = end.min(i + 1); }
        }
    }
    k..end
}

pub fn move_text(g: &Game, path: &[NodeId]) -> String {
    path.iter().enumerate().map(|(i, &n)| {
        let p = &g.node(g.node(n).parent.unwrap()).pos;
        let san = local_san(&g.node(n).san);
        if p.turn == Side::W { format!("{}.{san}", p.fullmove) } else if i == 0 { format!("{}...{san}", p.fullmove) } else { san }
    }).collect::<Vec<_>>().join(" ")
}

/// Where the moves behind each position stand, by its key. They stand once, so a line that reaches the position in
/// another order ends there.
pub type GoesOn = HashMap<String, (usize, NodeId)>;
pub fn goes_on(games: &[Game], lines: &[Line]) -> GoesOn {
    let mut out = GoesOn::new();
    let mut seen = HashSet::new();
    for l in lines { let g = &games[l.tree]; for &n in &l.path { if !g.node(n).children.is_empty() && seen.insert((l.tree, n)) { out.entry(pos_key(&g.node(n).pos.to_fen())).or_insert((l.tree, n)); } } }
    // a line can also come back to the position a tree starts from
    for (t, g) in games.iter().enumerate() { if !g.node(g.root).children.is_empty() { out.insert(pos_key(&g.node(g.root).pos.to_fen()), (t, g.root)); } }
    out
}

/// "goes on as after 1.d4 Nf6 2.c4 e6", for the position after these moves
pub fn goes_on_text(games: &[Game], (tree, n): (usize, NodeId)) -> String {
    let g = &games[tree];
    if n == g.root { return t("goes on as from the starting position"); }
    tv("goes on as after {moves}", &[("moves", &move_text(g, &g.path(n)))])
}

/// The name for a line that no opening is known for
pub fn other_lines(g: &Game) -> String { if g.start_fen == START_FEN { t("Other lines") } else { t("Lines from another position") } }

/// One side of the repertoire for the screen
pub struct RepView {
    /// the first one starts from the start position and can be empty
    pub games: Vec<Game>,
    pub lines: Vec<Line>,
    /// the opening of each line
    pub openings: Vec<Option<&'static Opening>>,
    /// positions, and those among them that the practice asks about
    pub positions: usize,
    pub drill: usize,
    goes_on: GoesOn,
    /// the lines in lower case, for the filter
    texts: OnceCell<Vec<String>>,
}

impl RepView {
    pub fn new(rep: &Repertoire, c: Side) -> RepView {
        let games = rep.forest(c);
        let lines = lines_of(&games);
        let known: Vec<_> = games.iter().map(crate::eco::openings_in).collect();
        let openings = lines.iter().map(|l| known[l.tree][l.end()]).collect();
        let goes_on = goes_on(&games, &lines);
        RepView { goes_on, games, lines, openings, positions: rep.size(c), drill: rep.drill_count(c), texts: OnceCell::new() }
    }

    /// Where the moves after the end of a line stand, if it reaches a position that another line goes on from
    pub fn next_of(&self, l: &Line) -> Option<(usize, NodeId)> { self.goes_on.get(&pos_key(&self.games[l.tree].node(l.end()).pos.to_fen())).copied() }

    /// A line with the moves behind its transposition, as a game of its own: the first prepared move at each branch, up
    /// to the end or to a position that the line had before. Beside it the place of each move in the trees.
    pub fn through(&self, l: &Line) -> (Game, Vec<(usize, NodeId)>) {
        let mut g = line_game(&self.games[l.tree], &l.path);
        let mut at = g.current;
        let mut places: Vec<(usize, NodeId)> = l.path.iter().map(|&n| (l.tree, n)).collect();
        let mut seen: HashSet<String> = g.path(at).iter().chain([&g.root]).map(|&n| pos_key(&g.node(n).pos.to_fen())).collect();
        let mut from = self.next_of(l);
        while let Some((t, n)) = from {
            let Some(&c) = self.games[t].node(n).children.first() else { break };
            let nd = self.games[t].node(c);
            if !seen.insert(pos_key(&nd.pos.to_fen())) { break; }
            let Some(x) = g.play_uci(&nd.uci, at) else { break };
            at = x;
            places.push((t, c));
            from = if nd.children.is_empty() { self.goes_on.get(&pos_key(&nd.pos.to_fen())).copied() } else { Some((t, c)) };
        }
        (g, places)
    }

    /// The lines that match the filter, by opening
    fn groups(&self, q: &str) -> Vec<Vec<usize>> {
        let mut groups: Vec<Vec<usize>> = vec![];
        let mut at: HashMap<(&str, &str), usize> = HashMap::new();
        for (i, l) in self.lines.iter().enumerate() {
            let op = self.openings[i];
            if !q.is_empty() {
                let texts = self.texts.get_or_init(|| self.lines.iter().map(|l| move_text(&self.games[l.tree], &l.path).to_lowercase()).collect());
                let name = match op { Some(o) => format!("{} {}", o.eco, o.name), None => other_lines(&self.games[l.tree]) };
                if !texts[i].contains(q) && !format!("{} {}", name.to_lowercase(), texts[i]).contains(q) { continue; }
            }
            let key = match op { Some(o) => (o.eco.as_str(), o.name.as_str()), None => ("", if self.games[l.tree].start_fen == START_FEN { "" } else { "?" }) };
            let j = *at.entry(key).or_insert_with(|| { groups.push(vec![]); groups.len() - 1 });
            groups[j].push(i);
        }
        groups
    }
}

/// The widths of the moves and move numbers of the list. The same few thousand texts come up in all lines.
#[derive(Default)]
pub struct Widths { san: HashMap<String, f32>, num: HashMap<(u32, bool), f32>, scale: f32 }

/// A piece of a line in the list: its place, and the move it stands for, or None for the move number before it
pub struct Tok { pub x: f32, pub y: f32, pub mv: usize, pub num: bool }
pub const TOK_H: f32 = 21.6;
/// The height of "goes on as after ..." below the moves of a line
pub const NOTE_H: f32 = 20.0;

pub fn num_text(g: &Game, n: NodeId) -> String { let p = &g.node(g.node(n).parent.unwrap()).pos; format!("{}{}", p.fullmove, if p.turn == Side::W { "." } else { "..." }) }

/// Lays the moves of a line out in rows of the width `mw`. Returns the height.
pub fn layout(p: &egui::Painter, w: &mut Widths, g: &Game, path: &[NodeId], mw: f32, mut put: impl FnMut(Tok)) -> f32 {
    let (mut x, mut y) = (0.0f32, 0.0f32);
    for (i, &n) in path.iter().enumerate() {
        let pp = &g.node(g.node(n).parent.unwrap()).pos;
        let white = pp.turn == Side::W;
        if white || i == 0 {
            let nw = *w.num.entry((pp.fullmove as u32, white)).or_insert_with(|| gfx::text_width(p, &num_text(g, n), gfx::font(12.5, 400)));
            let nw = nw + if x > 0.0 { 4.0 } else { 0.0 };
            if x + nw > mw && x > 0.0 { x = 0.0; y += TOK_H + 2.0; }
            put(Tok { x: x + if x > 0.0 { 4.0 } else { 0.0 }, y, mv: i, num: true });
            x += nw + 2.0;
        }
        let san = &g.node(n).san;
        let sw = match w.san.get(san) { Some(&x) => x, None => { let x = gfx::text_width(p, &local_san(san), gfx::font(13.5, 500)); w.san.insert(san.clone(), x); x } } + 8.0;
        if x + sw > mw && x > 0.0 { x = 0.0; y += TOK_H + 2.0; }
        put(Tok { x, y, mv: i, num: false });
        x += sw + 2.0;
    }
    y + TOK_H
}

pub enum RowKind { Group { eco: Option<&'static str>, name: String, lines: usize }, Line(usize) }
pub struct Row { pub kind: RowKind, pub h: f32 }

/// The rows of the list for one filter and one width
pub struct RepRows { black: bool, q: String, mw: f32, scale: f32, pub rows: Vec<Row>, pub shown: usize, pub openings: usize, pub height: f32 }

pub const GROUP_H: f32 = 10.0 + 16.25 + 8.0 + 1.0;

impl RepRows {
    pub fn fits(&self, black: bool, q: &str, mw: f32, scale: f32) -> bool { self.black == black && self.q == q && self.mw == mw && self.scale == scale }
    pub fn new(p: &egui::Painter, w: &mut Widths, v: &RepView, black: bool, q: &str, mw: f32, scale: f32) -> RepRows {
        if w.scale != scale { *w = Widths { scale, ..Default::default() }; }
        let groups = v.groups(q);
        let mut rows = Vec::with_capacity(v.lines.len() + groups.len());
        let mut shown = 0;
        for lines in &groups {
            let op = v.openings[lines[0]];
            let name = match op { Some(o) => o.name.clone(), None => other_lines(&v.games[v.lines[lines[0]].tree]) };
            rows.push(Row { kind: RowKind::Group { eco: op.map(|o| o.eco.as_str()), name, lines: lines.len() }, h: GROUP_H });
            for &i in lines {
                let l = &v.lines[i];
                rows.push(Row { kind: RowKind::Line(i), h: 8.0 + layout(p, w, &v.games[l.tree], &l.path, mw, |_| {}) + if v.next_of(l).is_some() { NOTE_H } else { 0.0 } + 8.0 + 1.0 });
            }
            shown += lines.len();
        }
        let height = rows.iter().map(|r| r.h).sum();
        RepRows { black, q: q.into(), mw, scale, rows, shown, openings: groups.iter().filter(|g| v.openings[g[0]].is_some()).count(), height }
    }
}

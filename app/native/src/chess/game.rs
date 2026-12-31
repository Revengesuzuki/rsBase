// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The game tree: main line, nested variations, comments and NAGs. Nodes are stored in an arena, and a node index
//! stays valid for the life of the game, because deleted nodes are only unlinked.

use super::position::{Move, Position, START_FEN};

pub type NodeId = usize;

/// A null move as PGN writes it and as UCI sends it
pub const NULL_SAN: &str = "--";
pub const NULL_UCI: &str = "0000";
/// "--", and "Z0", which some programs write
pub fn is_null_san(s: &str) -> bool { matches!(s.trim().trim_end_matches(['+', '#', '!', '?']), "--" | "Z0") }

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Eval { Cp(i32), Mate(i32) }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ShapeColor { Green, Red, Blue, Yellow }
impl ShapeColor {
    pub fn letter(self) -> char { match self { ShapeColor::Green => 'G', ShapeColor::Red => 'R', ShapeColor::Blue => 'B', ShapeColor::Yellow => 'Y' } }
    pub fn from_letter(c: char) -> Option<Self> { match c { 'G' => Some(Self::Green), 'R' => Some(Self::Red), 'B' => Some(Self::Blue), 'Y' => Some(Self::Yellow), _ => None } }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Shape { pub from: u8, pub to: u8, pub color: ShapeColor }

#[derive(Clone, Debug, PartialEq)]
/// a training question: up to two hints, and the answers with points or a text of their own (from ChessBase)
pub struct Quiz { pub points: u32, pub seconds: u32, pub text: String, pub hints: Vec<String>, pub answers: Vec<Answer> }

#[derive(Clone, Debug, PartialEq)]
/// 0 points: a wrong answer
pub struct Answer { pub san: String, pub uci: String, pub points: u32, pub text: String }

#[derive(Clone, Debug)]
pub struct Node {
    pub parent: Option<NodeId>,
    /// The number of moves from the start of the game, see `ply`
    pub depth: usize,
    pub pos: Position,
    pub mv: Option<Move>,
    pub san: String,
    pub uci: String,
    pub children: Vec<NodeId>,
    pub comment: String,
    pub pre_comment: String,
    pub nags: Vec<u8>,
    pub eval: Option<(Eval, u32)>,
    pub shapes: Vec<Shape>,
    pub clock: String,
    pub quiz: Option<Quiz>,
    /// The move leads to a critical position: 0 no, otherwise a kind of `CRITICAL`
    pub critical: u8,
    /// Comment commands without a field of their own, as they stood in the file: the time spent on the move
    /// (`[%emt 0:00:12]`, read by `spent`) and other programs' marks. They are written back so that the file keeps them.
    pub other: Vec<String>,
    /// The variation that starts with this move is folded in the notation. Not written to the PGN.
    pub folded: bool,
}

impl Node {
    fn new(parent: Option<NodeId>, depth: usize, pos: Position, mv: Option<Move>, san: String, uci: String) -> Self {
        Node { parent, depth, pos, mv, san, uci, children: vec![], comment: String::new(), pre_comment: String::new(), nags: vec![], eval: None, shapes: vec![], clock: String::new(), quiz: None, critical: 0, other: vec![], folded: false }
    }

    /// The time spent on the move as the file has it, "0:00:12" (`[%emt ...]`, which ChessBase writes in place of a clock)
    pub fn spent(&self) -> Option<&str> {
        self.other.iter().find_map(|c| c.strip_prefix("[%emt ")?.strip_suffix(']')).map(str::trim)
    }

    /// The clock after the move ("1:29:30"), or the time spent on it with a plus sign ("+0:12") when the file has no clock
    pub fn time_text(&self) -> String {
        if !self.clock.is_empty() { return super::pgn::clock_text(&self.clock); }
        let spent = self.spent().map(super::pgn::clock_text).unwrap_or_default();
        if spent.is_empty() { spent } else { format!("+{spent}") }
    }
}

pub fn nag_symbol(n: u8) -> Option<&'static str> {
    Some(match n {
        1 => "!", 2 => "?", 3 => "!!", 4 => "??", 5 => "!?", 6 => "?!", 7 => "□", 10 => "=", 13 => "∞",
        14 => "⩲", 15 => "⩱", 16 => "±", 17 => "∓", 18 => "+−", 19 => "−+", 22 => "⨀", 32 => "⟳", 36 => "→", 40 => "↑", 132 => "⇆", 146 => "N",
        _ => return None,
    })
}
/// The kinds of a critical position, as `Node::critical` counts them from 1: the word in the PGN (`[%crit opening]`)
/// and in a search, and the name
pub const CRITICAL: [(&str, &str); 3] = [("opening", "Opening"), ("middlegame", "Middlegame"), ("endgame", "Endgame")];
pub const MOVE_NAGS: [u8; 6] = [1, 2, 3, 4, 5, 6];
pub const POS_NAGS: [u8; 8] = [10, 13, 14, 15, 16, 17, 18, 19];

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum AddHow { Variation, Main, Overwrite, Insert }

#[derive(Clone, Debug)]
pub struct Outcome { pub result: &'static str, pub reason: &'static str }

#[derive(Clone, Debug)]
pub struct Game {
    pub headers: Vec<(String, String)>,
    pub start_fen: String,
    pub chess960: bool,
    pub nodes: Vec<Node>,
    pub root: NodeId,
    pub current: NodeId,
    pub warnings: u32,
}

impl Default for Game { fn default() -> Self { Game::new(START_FEN, false).unwrap() } }

impl Game {
    pub fn new(fen: &str, chess960: bool) -> Result<Game, String> {
        let pos = Position::from_fen(fen, chess960)?;
        let mut headers: Vec<(String, String)> = [("Event", "?"), ("Site", "?"), ("Date", "????.??.??"), ("Round", "?"), ("White", "?"), ("Black", "?"), ("Result", "*")]
            .iter().map(|(a, b)| (a.to_string(), b.to_string())).collect();
        let start_fen = pos.to_fen();
        if pos.chess960 { headers.push(("Variant".into(), "Chess960".into())); }
        if start_fen != START_FEN {
            headers.push(("SetUp".into(), "1".into()));
            headers.push(("FEN".into(), start_fen.clone()));
        }
        Ok(Game { headers, chess960: pos.chess960, start_fen, nodes: vec![Node::new(None, 0, pos, None, String::new(), String::new())], root: 0, current: 0, warnings: 0 })
    }

    // ---- headers, kept in the order in which they were added ----
    pub fn header(&self, k: &str) -> Option<&str> { self.headers.iter().find(|(a, _)| a == k).map(|(_, b)| b.as_str()) }
    pub fn set_header(&mut self, k: &str, v: &str) {
        if let Some(e) = self.headers.iter_mut().find(|(a, _)| a == k) { e.1 = v.to_string(); } else { self.headers.push((k.to_string(), v.to_string())); }
    }
    pub fn remove_header(&mut self, k: &str) { self.headers.retain(|(a, _)| a != k); }

    pub fn node(&self, id: NodeId) -> &Node { &self.nodes[id] }
    pub fn node_mut(&mut self, id: NodeId) -> &mut Node { &mut self.nodes[id] }
    pub fn cur(&self) -> &Node { &self.nodes[self.current] }
    pub fn pos(&self) -> &Position { &self.nodes[self.current].pos }

    /// The notation asks this for every move in every frame, so it must not walk back to the start
    pub fn ply(&self, id: NodeId) -> usize { self.nodes[id].depth }
    pub fn is_mainline(&self, id: NodeId) -> bool {
        let mut x = id;
        while let Some(p) = self.nodes[x].parent { if self.nodes[p].children.first() != Some(&x) { return false; } x = p; }
        true
    }
    /// False for a node that was deleted: deleted nodes stay in `nodes`, so that the ids of the others do not change
    pub fn contains(&self, id: NodeId) -> bool {
        if id >= self.nodes.len() { return false; }
        let mut x = id;
        while let Some(p) = self.nodes[x].parent { if !self.nodes[p].children.contains(&x) { return false; } x = p; }
        x == self.root
    }
    pub fn is_ancestor_or_self(&self, anc: NodeId, of: NodeId) -> bool {
        let mut x = Some(of);
        while let Some(n) = x { if n == anc { return true; } x = self.nodes[n].parent; }
        false
    }

    /// Adds a move. If the move already exists, goes to it instead.
    pub fn play(&mut self, m: &Move, at: NodeId) -> NodeId { self.play_as(m, at, None) }
    /// The same for a move whose SAN is known already, which saves half of the time in a large tree
    pub fn play_as(&mut self, m: &Move, at: NodeId, san: Option<&str>) -> NodeId {
        let pos = self.nodes[at].pos;
        let uci = pos.to_uci(m);
        if let Some(&e) = self.nodes[at].children.iter().find(|&&c| self.nodes[c].uci == uci) { self.current = e; return e; }
        let san = san.map_or_else(|| pos.to_san(m), String::from);
        let id = self.nodes.len();
        self.nodes.push(Node::new(Some(at), self.nodes[at].depth + 1, pos.apply(m), Some(*m), san, uci));
        self.nodes[at].children.push(id);
        self.current = id;
        id
    }
    /// A null move: a node without a move, written "--" and sent to engines as "0000". Returns None in check.
    pub fn play_null(&mut self, at: NodeId) -> Option<NodeId> {
        if let Some(&e) = self.nodes[at].children.iter().find(|&&c| self.nodes[c].uci == NULL_UCI) { self.current = e; return Some(e); }
        let pos = self.nodes[at].pos.after_null()?;
        let id = self.nodes.len();
        self.nodes.push(Node::new(Some(at), self.nodes[at].depth + 1, pos, None, NULL_SAN.into(), NULL_UCI.into()));
        self.nodes[at].children.push(id);
        self.current = id;
        Some(id)
    }
    pub fn play_san(&mut self, san: &str, at: NodeId) -> Option<NodeId> {
        if is_null_san(san) { return self.play_null(at); }
        let m = self.nodes[at].pos.move_from_san(san)?;
        Some(self.play(&m, at))
    }
    pub fn play_uci(&mut self, uci: &str, at: NodeId) -> Option<NodeId> {
        if uci == NULL_UCI { return self.play_null(at); }
        let m = self.nodes[at].pos.move_from_uci(uci)?;
        Some(self.play(&m, at))
    }

    pub fn go_to(&mut self, id: NodeId) { self.current = id; }
    pub fn back(&mut self) { if let Some(p) = self.nodes[self.current].parent { self.current = p; } }
    pub fn to_end(&mut self) { while let Some(&c) = self.nodes[self.current].children.first() { self.current = c; } }

    pub fn mainline(&self) -> Vec<NodeId> {
        let mut out = vec![];
        let mut n = self.root;
        while let Some(&c) = self.nodes[n].children.first() { out.push(c); n = c; }
        out
    }
    pub fn path(&self, id: NodeId) -> Vec<NodeId> {
        let mut out = vec![];
        let mut x = id;
        while let Some(p) = self.nodes[x].parent { out.push(x); x = p; }
        out.reverse();
        out
    }

    fn unlink(&mut self, id: NodeId) {
        if let Some(p) = self.nodes[id].parent { self.nodes[p].children.retain(|&c| c != id); }
    }

    pub fn delete_from(&mut self, id: NodeId) {
        let Some(parent) = self.nodes[id].parent else { return };
        let was_inside = self.is_ancestor_or_self(id, self.current);
        self.unlink(id);
        if was_inside { self.current = parent; }
    }

    /// Moves the variation up one level, in front of the line it branches from.
    pub fn promote(&mut self, id: NodeId) {
        let mut n = id;
        while let Some(p) = self.nodes[n].parent {
            let sibs = &mut self.nodes[p].children;
            let i = sibs.iter().position(|&c| c == n).unwrap();
            if i > 0 { sibs.remove(i); sibs.insert(0, n); return; }
            n = p;
        }
    }

    /// First move of the variation that contains the node, or None on the main line
    pub fn variation_start(&self, id: NodeId) -> Option<NodeId> {
        let mut n = id;
        while let Some(p) = self.nodes[n].parent { if self.nodes[p].children.first() != Some(&n) { return Some(n); } n = p; }
        None
    }

    /// How many moves the variation from this move on has, with the variations inside it
    pub fn moves_after(&self, id: NodeId) -> usize {
        let mut stack = self.nodes[id].children.clone();
        let mut n = 0;
        while let Some(x) = stack.pop() { n += 1; stack.extend(&self.nodes[x].children); }
        n
    }

    /// The first moves of all variations that have something to fold
    pub fn foldable(&self) -> Vec<NodeId> {
        let mut out = vec![];
        let mut stack = vec![self.root];
        while let Some(x) = stack.pop() {
            let kids = &self.nodes[x].children;
            out.extend(kids.iter().skip(1).copied().filter(|&k| !self.nodes[k].children.is_empty()));
            stack.extend(kids);
        }
        out
    }

    /// Opens the folded variations around the current move, so that it is always visible
    pub fn unfold_current(&mut self) {
        let mut x = self.current;
        while let Some(p) = self.nodes[x].parent { self.nodes[p].folded = false; x = p; }
    }

    /// Ctrl+Y: deletes the whole variation that contains the node
    pub fn delete_variation(&mut self, id: NodeId) -> bool {
        let Some(v) = self.variation_start(id) else { return false };
        let back = self.nodes[v].parent.unwrap();
        let inside = self.is_ancestor_or_self(v, self.current);
        self.unlink(v);
        if inside { self.current = back; }
        true
    }

    /// ']': deletes all moves after this one
    pub fn cut_after(&mut self, id: NodeId) -> bool {
        if self.nodes[id].children.is_empty() { return false; }
        self.nodes[id].children.clear();
        self.current = id;
        true
    }

    /// '[': deletes the moves before this position, so the game starts from here
    pub fn cut_before(&mut self, id: NodeId) -> bool {
        if self.nodes[id].parent.is_none() { return false; }
        let fen = self.nodes[id].pos.to_fen();
        let inside = self.is_ancestor_or_self(id, self.current);
        let n = &mut self.nodes[id];
        n.parent = None; n.mv = None; n.san.clear(); n.uci.clear(); n.nags.clear(); n.critical = 0; n.pre_comment.clear();
        let mut todo = vec![(id, 0)];
        while let Some((x, depth)) = todo.pop() {
            self.nodes[x].depth = depth;
            todo.extend(self.nodes[x].children.iter().map(|&c| (c, depth + 1)));
        }
        self.root = id;
        self.start_fen = fen.clone();
        self.set_header("SetUp", "1");
        self.set_header("FEN", &fen);
        if !inside { self.current = id; }
        true
    }

    /// Ctrl+Shift+Y: removes all variations and comments
    pub fn strip_all(&mut self) {
        let mut n = Some(self.root);
        while let Some(id) = n {
            let x = &mut self.nodes[id];
            x.children.truncate(1);
            x.comment.clear(); x.pre_comment.clear(); x.nags.clear(); x.shapes.clear(); x.quiz = None; x.critical = 0; x.other.clear();
            n = x.children.first().copied();
        }
        if !self.is_mainline(self.current) { self.current = self.root; self.to_end(); }
    }

    /// Ctrl+Alt+Y: deletes all arrows and coloured squares
    pub fn clear_shapes(&mut self) { for n in &mut self.nodes { n.shapes.clear(); } }

    /// Adds a move in one of the ways that the dialog for a new move offers
    pub fn add_move(&mut self, m: &Move, how: AddHow, at: NodeId) -> NodeId {
        let uci = self.nodes[at].pos.to_uci(m);
        if let Some(&e) = self.nodes[at].children.iter().find(|&&c| self.nodes[c].uci == uci) { self.current = e; return e; }
        if how == AddHow::Overwrite && !self.nodes[at].children.is_empty() { self.nodes[at].children.remove(0); }
        let old = self.nodes[at].children.first().copied();
        let n = self.play(m, at);
        if how != AddHow::Variation {
            let ch = &mut self.nodes[at].children;
            ch.retain(|&c| c != n);
            ch.insert(0, n);
        }
        if let (AddHow::Insert, Some(old)) = (how, old) {
            // the moves behind the old one are played again after the new one, with their variations
            let mut all = true;
            let mut todo = vec![(old, n)];
            while let Some((from, to)) = todo.pop() {
                for s in self.nodes[from].children.clone() {
                    let dp = self.nodes[to].pos;
                    let mut c = if is_null_san(&self.nodes[s].san) {
                        let Some(after) = dp.after_null() else { all = false; continue };
                        Node::new(Some(to), self.nodes[to].depth + 1, after, None, NULL_SAN.into(), NULL_UCI.into())
                    } else {
                        let Some(mv) = dp.move_from_san(&self.nodes[s].san) else { all = false; continue };
                        Node::new(Some(to), self.nodes[to].depth + 1, dp.apply(&mv), Some(mv), dp.to_san(&mv), dp.to_uci(&mv))
                    };
                    let o = &self.nodes[s];
                    c.comment = o.comment.clone();
                    c.pre_comment = o.pre_comment.clone();
                    c.quiz = o.quiz.clone();
                    c.critical = o.critical;
                    c.other = o.other.clone();
                    c.nags = o.nags.clone();
                    c.shapes = o.shapes.clone();
                    c.clock = o.clock.clone();
                    c.folded = o.folded;
                    let id = self.nodes.len();
                    self.nodes.push(c);
                    self.nodes[to].children.push(id);
                    todo.push((s, id));
                }
            }
            // a move that is not possible any more would be lost, so then the old line stays as a variation
            let ch = &mut self.nodes[at].children;
            ch.retain(|&c| c != old);
            if !all { ch.insert(1, old); }
        }
        self.current = n;
        n
    }

    /// The node of a move number on the main line
    pub fn find_move(&self, move_no: u32, white: bool) -> Option<NodeId> {
        let rp = &self.nodes[self.root].pos;
        let ply0 = (rp.fullmove as i64 - 1) * 2 + if rp.turn == super::position::Color::B { 1 } else { 0 };
        let target = (move_no as i64 - 1) * 2 + if white { 0 } else { 1 } + 1 - ply0;
        if target < 0 { return None; }
        let mut n = self.root;
        let mut i = 0;
        while i < target { match self.nodes[n].children.first() { Some(&c) => { n = c; i += 1; } None => break } }
        if i == target { Some(n) } else { None }
    }


    pub fn repetition_count(&self, id: NodeId) -> u32 {
        let key = self.nodes[id].pos.key();
        let mut c = 0;
        let mut n = Some(id);
        while let Some(x) = n {
            if self.nodes[x].pos.key() == key { c += 1; }
            if self.nodes[x].pos.halfmove == 0 && x != id { break; }
            n = self.nodes[x].parent;
        }
        c
    }

    pub fn outcome(&self, id: NodeId) -> Option<Outcome> {
        let p = &self.nodes[id].pos;
        if p.is_checkmate() { return Some(Outcome { result: if p.turn == super::position::Color::W { "0-1" } else { "1-0" }, reason: "checkmate" }); }
        if p.is_stalemate() { return Some(Outcome { result: "1/2-1/2", reason: "stalemate" }); }
        if p.insufficient_material() { return Some(Outcome { result: "1/2-1/2", reason: "insufficient material" }); }
        if p.halfmove >= 100 { return Some(Outcome { result: "1/2-1/2", reason: "50-move rule" }); }
        if self.repetition_count(id) >= 3 { return Some(Outcome { result: "1/2-1/2", reason: "threefold repetition" }); }
        None
    }

    /// The ply number of the root (0 = White to move at move 1)
    pub fn start_ply(&self) -> usize {
        let rp = &self.nodes[self.root].pos;
        (rp.fullmove as usize - 1) * 2 + if rp.turn == super::position::Color::B { 1 } else { 0 }
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn variations_can_be_folded() {
        let mut g = crate::chess::pgn::parse_game("1. e4 e5 (1... c5 2. Nf3 d6 (2... Nc6 3. d4) 3. d4) (1... e6) 2. Nf3 *").unwrap();
        let heads = g.foldable();
        assert_eq!(heads.len(), 2, "1...e6 has nothing to fold");
        let sicilian = heads.iter().copied().find(|&h| g.node(h).san == "c5").unwrap();
        let inner = heads.iter().copied().find(|&h| g.node(h).san == "Nc6").unwrap();
        assert_eq!((g.moves_after(sicilian), g.moves_after(inner)), (5, 1));
        for &h in &heads { g.node_mut(h).folded = true; }
        g.current = inner;
        g.unfold_current();
        assert!(!g.node(sicilian).folded, "the variation around the current move opens");
        assert!(g.node(inner).folded, "its own variation may stay folded");
    }

    #[test]
    fn a_deleted_node_is_no_longer_in_the_game() {
        let mut g = crate::chess::pgn::parse_game("1. e4 e5 2. Nf3 Nc6 *").unwrap();
        let ids = g.mainline();
        assert!(g.contains(g.root) && ids.iter().all(|&n| g.contains(n)) && !g.contains(g.nodes.len()));
        // cutting behind a move while a later one is on the board
        g.go_to(ids[3]);
        assert!(g.cut_after(ids[1]));
        assert_eq!(g.current, ids[1], "the board goes back to a move that is still there");
        assert!(g.contains(ids[1]) && !g.contains(ids[2]) && !g.contains(ids[3]));
        // the only move of the game
        g.delete_from(ids[0]);
        assert!(!g.contains(ids[0]) && !g.is_mainline(ids[0]) && g.variation_start(ids[0]) == Some(ids[0]));
        // moves before the new start
        let mut g = crate::chess::pgn::parse_game("1. e4 e5 2. Nf3 Nc6 *").unwrap();
        assert!(g.cut_before(ids[1]));
        assert!(!g.contains(ids[0]) && g.contains(ids[1]) && g.contains(ids[3]));
    }

    #[test]
    fn an_overwriting_move_comes_before_the_variations() {
        let mut g = crate::chess::pgn::parse_game("1. e4 e5 (1... c5) 2. Nf3 *").unwrap();
        let at = g.mainline()[0];
        let m = g.node(at).pos.move_from_san("e6").unwrap();
        g.add_move(&m, super::AddHow::Overwrite, at);
        assert!(crate::chess::pgn::write_pgn(&g, true, true).contains("1. e4 e6 (1... c5) *"));
    }

    #[test]
    fn an_inserted_move_loses_nothing_behind_it() {
        let insert = |pgn: &str, san: &str| {
            let mut g = crate::chess::pgn::parse_game(pgn).unwrap();
            let at = g.mainline()[0];
            let m = g.node(at).pos.move_from_san(san).unwrap();
            g.add_move(&m, super::AddHow::Insert, at);
            crate::chess::pgn::write_pgn(&g, true, true).split("\n\n").nth(1).unwrap().split_whitespace().collect::<Vec<_>>().join(" ")
        };
        assert_eq!(insert("1. e4 e5 2. Nf3 (2. f4 d6 (2... d5)) 2... Nc6 *", "e6"), "1. e4 e6 2. Nf3 (2. f4 d6 (2... d5)) 2... Nc6 *");
        // 2...Nc6 cannot be played after 1...Nc6
        assert_eq!(insert("1. e4 e5 2. Nf3 Nc6 3. Bb5 *", "Nc6"), "1. e4 Nc6 (1... e5 2. Nf3 Nc6 3. Bb5) 2. Nf3 *");
    }

    /// Random editing, as a user would do it from the menus and the keys: the board always shows a node of the game, and
    /// the game that is written can be read again without a change
    #[test]
    fn random_editing_never_leaves_the_game() {
        use super::{AddHow::*, Game};
        let mut seed = 0x9E37_79B9_7F4A_7C15u64;
        let mut rnd = move |n: usize| { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; (seed >> 20) as usize % n.max(1) };
        for round in 0..300 {
            let mut g = Game::default();
            let mut ops = vec![];
            for _ in 0..40 {
                let alive: Vec<_> = (0..g.nodes.len()).filter(|&n| g.contains(n)).collect();
                let n = alive[rnd(alive.len())];
                if rnd(3) == 0 { g.go_to(n); }
                let at = if rnd(4) == 0 { n } else { g.current };
                let op = rnd(20);
                ops.push((op, n, at));
                match op {
                    0 => g.delete_from(n),
                    1 => g.promote(n),
                    2 => { g.delete_variation(n); }
                    3 => { g.cut_after(n); }
                    4 if rnd(4) == 0 => { g.cut_before(n); }
                    5 if rnd(4) == 0 => g.strip_all(),
                    6 => { g.play_null(at); }
                    k => {
                        let legal = g.node(at).pos.legal_moves();
                        if legal.is_empty() { continue; }
                        let m = legal[rnd(legal.len())];
                        match k { 7..=11 => { g.play(&m, at); } 12 | 13 => { g.add_move(&m, Insert, at); } 14 | 15 => { g.add_move(&m, Overwrite, at); } 16 | 17 => { g.add_move(&m, Main, at); } _ => { g.add_move(&m, Variation, at); } }
                    }
                }
                assert!(g.contains(g.current), "round {round}: the board shows a deleted node after {ops:?}");
                for x in (0..g.nodes.len()).filter(|&x| g.contains(x)) {
                    let up = std::iter::successors(g.node(x).parent, |&p| g.node(p).parent).count();
                    assert_eq!(g.ply(x), up, "round {round}: the move number after {ops:?}");
                }
                let _ = (g.is_mainline(n), g.variation_start(n), g.moves_after(n), g.outcome(n), g.repetition_count(n));
            }
            let text = crate::chess::pgn::write_pgn(&g, true, true);
            let again = crate::chess::pgn::parse_game(&text).unwrap();
            assert_eq!(again.warnings, 0, "round {round}: {text}\n{ops:?}");
            assert_eq!(crate::chess::pgn::write_pgn(&again, true, true), text, "round {round}: {ops:?}");
        }
    }

    #[test]
    fn an_inserted_move_keeps_the_annotations_behind_it() {
        let mut g = crate::chess::pgn::parse_game("1. e4 e5 2. Nf3 {[%quiz 2 0 Why?] note [%emt 0:00:12]} *").unwrap();
        let at = g.mainline()[0];
        let m = g.node(at).pos.move_from_san("c5").unwrap();
        g.add_move(&m, super::AddHow::Insert, at);
        let nf3 = g.node(*g.mainline().last().unwrap());
        assert_eq!((nf3.san.as_str(), nf3.comment.as_str(), nf3.quiz.is_some(), nf3.other.len()), ("Nf3", "note", true, 1));
    }
}

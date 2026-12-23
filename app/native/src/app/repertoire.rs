//! The opening repertoire. For White and for Black it stores the moves the user has prepared, and the replies for
//! which they were prepared. The key is the position, so transpositions are recognised. The Repertoire view shows the
//! lines by opening with a board, imports lines from a PGN file, and exports and prints them. On the analysis board
//! lines can be added (⋯ → Repertoire…), they are practised in Training, and the comment box points out where a game
//! leaves the repertoire.

use std::collections::{BTreeMap, HashSet};

use egui::{Pos2, Rect, Vec2};
use serde::{Deserialize, Serialize};

use super::form::{self, BtnKind};
use super::replist::{card_key, data_key, file_part, NameAsk, RepList};
use super::{RsApp, View};
use crate::board::{Board, BoardView};
use crate::chess::game::{Game, NodeId, NULL_UCI};
use crate::chess::pgn;
use crate::chess::position::Color as Side;
use crate::gfx;
use crate::i18n::{local_san, t, tn, tv};
use crate::theme;
use crate::trainlogic::{Prompt, Puzzle, RepReview, REP_REVIEW_KEY};
use crate::widgets::Kit;

pub const MAX_POSITIONS: usize = 20000;
const MAX_NODES: usize = 5000;
const MAX_LINES: usize = 300;

pub fn pos_key(fen: &str) -> String { fen.split(' ').take(4).collect::<Vec<_>>().join(" ") }

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct RMove { pub uci: String, pub san: String }
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct REntry { pub fen: String, pub moves: Vec<RMove> }

#[derive(Clone, Debug, Default, Serialize, Deserialize, PartialEq)]
pub struct Repertoire {
    pub w: BTreeMap<String, REntry>, pub b: BTreeMap<String, REntry>,
    /// notes on positions, by the key of the position
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub n: BTreeMap<String, String>,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Kind { Prepared, Deviation, Covered, New }

impl Repertoire {
    pub fn load(s: Option<&str>) -> Repertoire {
        let mut r: Repertoire = s.and_then(|x| serde_json::from_str(x).ok()).unwrap_or_default();
        // versions before 2.5.0 took null moves from imported games
        for book in [&mut r.w, &mut r.b] { for e in book.values_mut() { e.moves.retain(|m| m.uci != NULL_UCI); } book.retain(|_, e| !e.moves.is_empty()); }
        r
    }
    pub fn to_json(&self) -> String { serde_json::to_string(self).unwrap_or_else(|_| "{\"w\":{},\"b\":{}}".into()) }
    fn book(&self, c: Side) -> &BTreeMap<String, REntry> { if c == Side::W { &self.w } else { &self.b } }
    fn book_mut(&mut self, c: Side) -> &mut BTreeMap<String, REntry> { if c == Side::W { &mut self.w } else { &mut self.b } }
    pub fn size(&self, c: Side) -> usize { self.book(c).len() }
    /// Stores every move of a line and returns how many were new. steps: (FEN before the move, UCI, SAN)
    pub fn add_line(&mut self, c: Side, steps: &[(String, String, String)]) -> usize {
        let book = self.book_mut(c);
        let mut added = 0;
        for (fen, uci, san) in steps {
            if fen.is_empty() || uci.is_empty() { continue; }
            if book.len() >= MAX_POSITIONS { break; }
            let e = book.entry(pos_key(fen)).or_insert_with(|| REntry { fen: fen.clone(), moves: vec![] });
            if !e.moves.iter().any(|m| m.uci == *uci) { e.moves.push(RMove { uci: uci.clone(), san: if san.is_empty() { uci.clone() } else { san.clone() } }); added += 1; }
        }
        added
    }
    pub fn moves_at(&self, c: Side, fen: &str) -> Vec<RMove> { self.book(c).get(&pos_key(fen)).map(|e| e.moves.clone()).unwrap_or_default() }
    pub fn classify(&self, c: Side, fen: &str, uci: &str) -> Option<Kind> {
        let moves = self.moves_at(c, fen);
        if moves.is_empty() { return None; }
        let mine = fen.split(' ').nth(1) == Some(&c.ch().to_string()[..]);
        let known = moves.iter().any(|m| m.uci == uci);
        Some(match (mine, known) { (true, true) => Kind::Prepared, (true, false) => Kind::Deviation, (false, true) => Kind::Covered, (false, false) => Kind::New })
    }
    pub fn remove_move(&mut self, c: Side, fen: &str, uci: &str) -> bool {
        let k = pos_key(fen);
        let book = self.book_mut(c);
        let Some(e) = book.get_mut(&k) else { return false };
        e.moves.retain(|m| m.uci != uci);
        if e.moves.is_empty() { book.remove(&k); }
        true
    }
    /// Empties one side. The notes belong to both, so they go with the last one.
    pub fn clear(&mut self, c: Side) { self.book_mut(c).clear(); if self.w.is_empty() && self.b.is_empty() { self.n.clear(); } }
    /// The note on a position, or an empty text
    pub fn note(&self, fen: &str) -> &str { self.n.get(&pos_key(fen)).map_or("", |s| s.as_str()) }
    /// Sets the note on a position; an empty text removes it
    pub fn set_note(&mut self, key: &str, text: &str) {
        let s = super::repline::clean_note(text);
        if s.is_empty() { self.n.remove(key); } else { self.n.insert(key.to_string(), s); }
    }
    /// Positions where the user is to move, which the practice asks about
    pub fn drill_positions(&self, c: Side) -> Vec<REntry> { self.book(c).values().filter(|e| e.fen.split(' ').nth(1) == Some(&c.ch().to_string()[..]) && !e.moves.is_empty()).cloned().collect() }

    /// Adds every variation of a game and returns how many moves were new. Its comments become notes where a position
    /// has none yet.
    pub fn add_game(&mut self, c: Side, g: &Game) -> usize {
        if g.node(g.root).children.is_empty() { return 0; }
        let mut added = 0;
        // the main line first, so that its moves stay in front of the variations
        let mut todo = vec![g.root];
        while let Some(n) = todo.pop() {
            let nd = g.node(n);
            if let Some(p) = nd.parent {
                // a null move ("--", an annotator's threat) cannot be prepared or practised, so the line ends before it
                if nd.uci == NULL_UCI { continue; }
                added += self.add_line(c, &[(g.node(p).pos.to_fen(), nd.uci.clone(), nd.san.clone())]);
            }
            if !nd.comment.is_empty() {
                let k = pos_key(&nd.pos.to_fen());
                if !self.n.contains_key(&k) { self.set_note(&k, &nd.comment); }
            }
            todo.extend(nd.children.iter().rev());
        }
        added
    }

    /// Adds the prepared moves from node n on. After a transposition the moves are not repeated.
    fn grow(&self, c: Side, g: &mut Game, n: NodeId, seen: &mut HashSet<String>, left: &mut usize) {
        let fen = g.node(n).pos.to_fen();
        if !seen.insert(pos_key(&fen)) { return; }
        for m in self.moves_at(c, &fen) {
            if *left == 0 { return; }
            *left -= 1;
            if let Some(ch) = g.play_uci(&m.uci, n) { self.grow(c, g, ch, seen, left); }
        }
    }

    /// The repertoire of one side as a tree from the start position, for the screen
    pub fn tree(&self, c: Side) -> Game {
        let mut g = Game::default();
        let root = g.root;
        self.grow(c, &mut g, root, &mut HashSet::new(), &mut MAX_NODES.clone());
        g.go_to(root);
        g
    }

    /// Writes the notes into a tree as comments
    pub fn put_notes(&self, g: &mut Game) { for nd in &mut g.nodes { nd.comment = self.note(&nd.pos.to_fen()).to_string(); } }

    /// Everything one side has, for a PGN file: the tree from the start position without a limit, then a game for each
    /// position that no line from there reaches (lines from a set-up position, or behind a removed move)
    pub fn games(&self, c: Side) -> Vec<Game> {
        let (mut seen, mut left) = (HashSet::new(), usize::MAX);
        let mut g = Game::default();
        let root = g.root;
        self.grow(c, &mut g, root, &mut seen, &mut left);
        let mut out = if g.node(root).children.is_empty() { vec![] } else { vec![g] };
        // the early positions first, because later ones often follow from them
        let mut rest: Vec<&REntry> = self.book(c).values().filter(|e| !seen.contains(&pos_key(&e.fen))).collect();
        rest.sort_by_key(|e| { let mut f = e.fen.split(' '); let black = f.nth(1) == Some("b"); (f.nth(3).and_then(|n| n.parse::<u32>().ok()).unwrap_or(1), black) });
        for e in rest {
            if seen.contains(&pos_key(&e.fen)) { continue; }
            let Ok(mut g) = Game::new(&e.fen, false) else { continue };
            let root = g.root;
            self.grow(c, &mut g, root, &mut seen, &mut left);
            if !g.node(root).children.is_empty() { out.push(g); }
        }
        for g in &mut out { self.put_notes(g); }
        out
    }
}

/// For each position of the tree, by its key, the shortest moves that lead there ("1.e4 c5 2.Nf3")
pub fn path_texts(g: &Game) -> BTreeMap<String, String> {
    let mut out = BTreeMap::new();
    let mut queue = std::collections::VecDeque::from([(g.root, String::new())]);
    while let Some((n, text)) = queue.pop_front() {
        let node = g.node(n);
        if out.contains_key(&pos_key(&node.pos.to_fen())) { continue; }
        out.insert(pos_key(&node.pos.to_fen()), text.clone());
        for &ch in &node.children {
            let c = g.node(ch);
            let p = node.pos;
            let num = if p.turn == Side::W { format!("{}.", p.fullmove) } else if text.is_empty() { format!("{}…", p.fullmove) } else { String::new() };
            let mv = format!("{num}{}", local_san(&c.san));
            queue.push_back((ch, if text.is_empty() { mv } else { format!("{text} {mv}") }));
        }
    }
    out
}

/// All lines of a tree from the root to a leaf
pub fn lines_of(g: &Game) -> Vec<Vec<NodeId>> {
    let mut out = vec![];
    fn walk(g: &Game, n: NodeId, path: &mut Vec<NodeId>, out: &mut Vec<Vec<NodeId>>) {
        if out.len() >= MAX_LINES { return; }
        if g.node(n).children.is_empty() { if !path.is_empty() { out.push(path.clone()); } return; }
        for &c in &g.node(n).children { path.push(c); walk(g, c, path, out); path.pop(); }
    }
    walk(g, g.root, &mut vec![], &mut out);
    out
}

/// A line of the tree as a game of its own, with its last move on the board
fn line_game(tree: &Game, path: &[NodeId]) -> Game {
    let mut g = Game::default();
    let mut at = g.root;
    for &n in path { match g.play_uci(&tree.node(n).uci, at) { Some(c) => at = c, None => break } }
    g.go_to(at);
    g
}

/// The moves of a line that no other line uses: from the end back to the first position with a branch. Another line
/// that reaches a position of this one by other moves goes on with the same moves, so the moves after it stay.
fn own_moves(tree: &Game, path: &[NodeId]) -> std::ops::Range<usize> {
    let mut k = path.len() - 1;
    while k > 0 && tree.node(path[k - 1]).children.len() == 1 { k -= 1; }
    let key = |n: NodeId| pos_key(&tree.node(n).pos.to_fen());
    let elsewhere: HashSet<String> = (0..tree.nodes.len()).filter(|n| !path.contains(n)).map(key).collect();
    let end = (k..path.len()).find(|&i| elsewhere.contains(&key(path[i]))).map_or(path.len(), |i| i + 1);
    k..end
}

fn move_text(g: &Game, path: &[NodeId]) -> String {
    path.iter().enumerate().map(|(i, &n)| {
        let p = &g.node(g.node(n).parent.unwrap()).pos;
        let san = local_san(&g.node(n).san);
        if p.turn == Side::W { format!("{}.{san}", p.fullmove) } else if i == 0 { format!("{}...{san}", p.fullmove) } else { san }
    }).collect::<Vec<_>>().join(" ")
}

/// The Repertoire view's state
#[derive(Default)]
pub struct RepUi {
    /// the moves of the active repertoire, and the names of all of them (replist.rs)
    data: Option<Repertoire>,
    pub(super) list: Option<RepList>,
    pub(super) name_ask: Option<NameAsk>,
    pub(super) confirm_delete: bool,
    pub(super) note: Option<super::repline::NoteDlg>,
    pub color_black: bool,
    /// the selected line (its moves), and the selected move in it
    sel_line: Option<Vec<String>>,
    sel: Option<usize>,
    hover_line: Option<Vec<String>>,
    q: String,
    scroll: f32,
    board: Board,
    confirm_clear: bool,
    /// the moves before the last line was removed or a side was cleared, for Ctrl+Z on the Repertoire screen. Any other
    /// change of the repertoire ends it.
    undo: Option<(u32, Repertoire)>,
    pub print_ask: bool,
    /// "Add a line": lines played on the analysis board go into this repertoire while the bar in the side panel is
    /// shown
    adding: Option<Side>,
}

impl RepUi {
    pub fn any_dialog(&self) -> bool { self.confirm_clear || self.print_ask || self.confirm_delete || self.name_ask.is_some() || self.note.is_some() }
    /// for the walk through the screens (tour.rs)
    pub(super) fn ask_clear(&mut self) { self.confirm_clear = true; }
    pub(super) fn close_dialogs(&mut self) { self.confirm_clear = false; self.print_ask = false; self.confirm_delete = false; self.name_ask = None; self.note = None; }
    /// Forgets what belongs to the repertoire on the screen, because another one is shown from now on
    pub(super) fn forget(&mut self) { self.data = None; self.sel_line = None; self.sel = None; self.hover_line = None; self.q.clear(); self.scroll = 0.0; }
}

impl RsApp {
    pub(super) fn rep(&mut self) -> &mut Repertoire {
        if self.md.rep.data.is_none() { let k = data_key(self.rep_list().active); self.md.rep.data = Some(Repertoire::load(self.store.get(&k))); }
        self.md.rep.data.as_mut().unwrap()
    }
    pub(super) fn rep_save(&mut self) { let k = data_key(self.rep_list().active); let j = self.rep().to_json(); self.store.set(&k, &j); self.md.rep.undo = None; }
    pub(super) fn rep_reload(&mut self) { self.md.rep.undo = None; self.md.rep.list = None; self.md.rep.forget(); }

    /// Opens the menu Repertoire… of the analysis board.
    pub(super) fn open_rep_menu(&mut self, at: Pos2) {
        let n = self.game.current;
        let has_line = self.game.node(n).parent.is_some();
        let (dw, db) = (self.rep().drill_positions(Side::W).len(), self.rep().drill_positions(Side::B).len());
        let (cw, cb) = (self.rep().size(Side::W), self.rep().size(Side::B));
        let (rw, rb) = (self.rep_review_counts(Side::W), self.rep_review_counts(Side::B));
        let can_remove = match self.game.node(n).parent { Some(p) => { let fen = self.game.node(p).pos.to_fen(); let u = self.game.node(n).uci.clone(); self.rep().classify(Side::W, &fen, &u).is_some() || self.rep().classify(Side::B, &fen, &u).is_some() } None => false };
        let item = |label: String, key: &'static str, on: bool| Some((label, String::new(), if on { key } else { "" }));
        let mut items = match self.rep_name_if_several() { Some(n) => vec![item(tv("Repertoire: {name}…", &[("name", &n)]), "gm-rep-list", true), None], None => vec![] };
        items.extend([
            item(t("Add this line to my White repertoire"), "gm-rep-addw", has_line),
            item(t("Add this line to my Black repertoire"), "gm-rep-addb", has_line),
            item(tv("Review my White repertoire ({count})", &[("count", &tn("{n} position", "{n} positions", rw.0 as i64, &[]))]), "gm-rep-drillw", cw > 0 && dw > 0),
            item(tv("Review my Black repertoire ({count})", &[("count", &tn("{n} position", "{n} positions", rb.0 as i64, &[]))]), "gm-rep-drillb", cb > 0 && db > 0),
            item(tv("Hard positions, White ({count})", &[("count", &rw.1.to_string())]), "gm-rep-hardw", rw.1 > 0),
            item(tv("Hard positions, Black ({count})", &[("count", &rb.1.to_string())]), "gm-rep-hardb", rb.1 > 0),
            item(t("Remove this move from the repertoire"), "gm-rep-remove", can_remove),
        ]);
        self.menu = Some(super::deep::Menu { at, items });
    }

    /// The menu of the button Review: the positions one by one, or whole lines
    pub(super) fn open_rep_review(&mut self, at: Pos2, c: Side) {
        let (due, hard) = self.rep_review_counts(c);
        let w = c == Side::W;
        let item = |label: String, key: &'static str, on: bool| Some((label, String::new(), if on { key } else { "" }));
        self.menu = Some(super::deep::Menu { at, items: vec![
            item(tv("Positions to review ({count})", &[("count", &due.to_string())]), if w { "gm-rep-drillw" } else { "gm-rep-drillb" }, true),
            item(tv("Hard positions ({count})", &[("count", &hard.to_string())]), if w { "gm-rep-hardw" } else { "gm-rep-hardb" }, hard > 0),
            item(t("Lines from start to end"), if w { "gm-rep-linesw" } else { "gm-rep-linesb" }, true),
        ] });
    }

    pub(super) fn add_to_repertoire(&mut self, c: Side) {
        let steps: Vec<(String, String, String)> = self.game.path(self.game.current).iter().map(|&n| (self.game.node(self.game.node(n).parent.unwrap()).pos.to_fen(), self.game.node(n).uci.clone(), self.game.node(n).san.clone())).collect();
        let n = self.rep().add_line(c, &steps);
        if n > 0 { self.rep_save(); }
        self.show_toast(&if n > 0 { tv("{count} added to your {x} repertoire", &[("count", &tn("{n} move", "{n} moves", n as i64, &[])), ("x", &if c == Side::W { t("White") } else { t("Black") })]) } else { t("This line is already in the repertoire") }, false);
        self.cm.cache.clear();
        self.cm.schedule();
    }

    pub(super) fn rep_remove_current(&mut self) {
        let n = self.game.current;
        let Some(p) = self.game.node(n).parent else { return };
        let fen = self.game.node(p).pos.to_fen();
        let u = self.game.node(n).uci.clone();
        for c in [Side::W, Side::B] { self.rep().remove_move(c, &fen, &u); }
        self.rep_save();
        self.show_toast(&t("Removed"), false);
        self.cm.schedule();
    }

    /// Notes for the comment box: (text, is it a warning)
    pub(super) fn repertoire_notes(&mut self, n: NodeId) -> Vec<(String, bool)> {
        let Some(p) = self.game.node(n).parent else { return vec![] };
        let fen = self.game.node(p).pos.to_fen();
        let uci = self.game.node(n).uci.clone();
        let san = local_san(&self.game.node(n).san);
        let mut out = vec![];
        for c in [Side::W, Side::B] {
            let Some(k) = self.rep().classify(c, &fen, &uci) else { continue };
            let name = if c == Side::W { t("White") } else { t("Black") };
            let moves = self.rep().moves_at(c, &fen).iter().map(|m| local_san(&m.san)).collect::<Vec<_>>().join(", ");
            match k {
                Kind::Prepared => out.push((tv("Repertoire ({name}): your prepared move.", &[("name", &name)]), false)),
                Kind::Deviation => out.push((tv("Repertoire ({name}): you prepared {moves} here.", &[("name", &name), ("moves", &moves)]), true)),
                Kind::New => out.push((tv("Repertoire ({name}): {san} is new; you prepared only for {moves}.", &[("name", &name), ("san", &san), ("moves", &moves)]), true)),
                Kind::Covered => {}
            }
        }
        let after = self.game.node(n).pos.to_fen();
        let note = self.rep().note(&after).to_string();
        if !note.is_empty() { out.push((note, false)); }
        out
    }

    /// Repertoire review: the positions where the user is to move are cards with spaced repetition (1, 3, 7, 16, 35,
    /// 80 days). A session takes the due cards first, then up to ten positions that were never asked. Every prepared
    /// move is accepted. The moves that lead to the position are shown with it. `hard`: only the positions that were
    /// answered wrong most often.
    pub(super) fn start_repertoire_drill(&mut self, ctx: &egui::Context, c: Side) { self.start_rep_review(ctx, c, false); }

    pub(super) fn start_rep_review(&mut self, ctx: &egui::Context, c: Side, hard: bool) {
        let items = self.rep().drill_positions(c);
        if items.is_empty() { return; }
        let id = self.rep_list().active;
        let review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        let by_key: BTreeMap<String, REntry> = items.into_iter().map(|e| (card_key(id, c, &e.fen), e)).collect();
        let keys: Vec<String> = by_key.keys().cloned().collect();
        let now = crate::trainlogic::now_ms();
        let mut chosen = if hard { review.hard(&keys) } else { review.session(&keys, now) };
        if chosen.is_empty() {
            let msg = if hard { t("No position is on the hard list yet") } else {
                match review.next_due(&keys) {
                    Some(d) => tv("Nothing to review now. The next position is due on {date}.", &[("date", &crate::trainlogic::date_of_days((d / 86_400_000.0).floor() as i64))]),
                    None => t("Nothing to review now"),
                }
            };
            self.show_toast(&msg, false);
            return;
        }
        // due cards keep their order, and new ones come in random order
        let first_new = chosen.iter().position(|k| !review.cards.contains_key(k)).unwrap_or(chosen.len());
        for i in (first_new + 1..chosen.len()).rev() { let j = first_new + super::modes::rand_below(i + 1 - first_new); chosen.swap(i, j); }
        self.rep_drill(ctx, c, &chosen.iter().filter_map(|k| Some((format!("rep|{k}"), k.clone(), by_key.get(k)?.clone()))).collect::<Vec<_>>());
    }

    /// Practises the given positions (their keys), whether they are due or not. A right answer moves a card on only
    /// when it is due or new, as in the practice of whole lines.
    pub(super) fn start_rep_positions(&mut self, ctx: &egui::Context, c: Side, keys: &[String]) {
        let id = self.rep_list().active;
        let items = self.rep().drill_positions(c);
        let queue: Vec<(String, String, REntry)> = keys.iter().filter_map(|k| {
            let e = items.iter().find(|e| pos_key(&e.fen) == *k)?;
            let card = card_key(id, c, &e.fen);
            Some((format!("repmine|{card}"), card, e.clone()))
        }).collect();
        if !queue.is_empty() { self.rep_drill(ctx, c, &queue); }
    }

    /// Starts a practice of positions: (id of the puzzle, key of the card, position)
    fn rep_drill(&mut self, ctx: &egui::Context, c: Side, items: &[(String, String, REntry)]) {
        let review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        let tree = self.rep().tree(c);
        let paths = path_texts(&tree);
        let x = if c == Side::W { t("White") } else { t("Black") };
        let queue: Vec<Puzzle> = items.iter().map(|(pid, k, e)| {
            let card = review.cards.get(k);
            let what = match card { None => t("New position"), Some(c) if c.wrong >= crate::trainlogic::REP_HARD => tn("Missed {n} time before", "Missed {n} times before", c.wrong as i64, &[]), Some(_) => t("Review") };
            let path = paths.get(&pos_key(&e.fen)).cloned().unwrap_or_default();
            let sub = if path.is_empty() { what } else { format!("{what} · {path}") };
            Puzzle {
                id: pid.clone(), fen: e.fen.clone(), line: vec![e.moves[0].uci.clone()], accept: e.moves.iter().map(|m| m.uci.clone()).collect(), side: c.ch().to_string(),
                prompt: Some(Prompt { title: tv("{x} to move: play your prepared move", &[("x", &x)]), sub }),
                ..Default::default()
            }
        }).collect();
        let total = queue.len();
        self.md.tr.drill = Some(super::training::Drill { queue, total, solved: 0, retry: false, study: String::new() });
        self.md.tr.puzset = None;
        self.start_training(ctx, None);
    }

    /// Grades a card after the first answer. Called by Training.
    pub(super) fn rep_review_grade(&mut self, puzzle_id: &str, ok: bool) {
        if let Some(key) = puzzle_id.strip_prefix("repmine|") { self.rep_line_grade(key, ok); return; }
        let Some(key) = puzzle_id.strip_prefix("rep|") else { return };
        let mut review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        review.grade(key, ok, crate::trainlogic::now_ms());
        self.store.set(REP_REVIEW_KEY, &review.to_json());
    }

    /// For the menu: (due now, on the hard list) for one side
    fn rep_review_counts(&mut self, c: Side) -> (usize, usize) {
        let id = self.rep_list().active;
        let keys: Vec<String> = self.rep().drill_positions(c).iter().map(|e| card_key(id, c, &e.fen)).collect();
        let review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        let now = crate::trainlogic::now_ms();
        (review.session(&keys, now).len(), review.hard(&keys).len())
    }

    // ------------------------------------------------------------------ the Repertoire view

    pub(super) fn repertoire_view(&mut self, ui: &mut egui::Ui, body: Rect) {
        let pal = self.pal;
        let ctx = ui.ctx().clone();
        let color = if self.md.rep.color_black { Side::B } else { Side::W };
        let tree = self.rep().tree(color);
        let lines = lines_of(&tree);
        let drill = self.rep().drill_positions(color).len();
        let positions = self.rep().size(color);
        let counts = [lines_of(&self.rep().tree(Side::W)).len(), lines_of(&self.rep().tree(Side::B)).len()];
        let page = Rect::from_min_max(Pos2::new(body.left() + ((body.width() - 1240.0) / 2.0).max(0.0) + 24.0, body.top() + 18.0), Pos2::new(body.right() - ((body.width() - 1240.0) / 2.0).max(0.0) - 24.0, body.bottom()));
        let p = ui.painter().clone();
        let mut svg = std::mem::take(&mut self.svg);
        let mut act: Option<&str> = None;
        let mut head_h = 36.0;
        let picked = self.rep_list().active_label();
        let mut list_at = None;
        let mut review_at = None;
        if std::mem::take(&mut self.db.shot_repscan) && positions > 0 { act = Some("scan"); }
        {
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            gfx::text_in_line(&p, page.left(), page.top(), head_h, &t("Repertoire"), gfx::font(20.0, 700), pal.text);
            let mut x = page.left() + gfx::text_width(&p, &t("Repertoire"), gfx::font(20.0, 700)) + 10.0;
            // the name of the active repertoire opens the list of them
            let label = gfx::ellipsize(&p, &picked, &gfx::font(13.0, 600), 190.0);
            let (r, rr) = form::btn(&mut kit, &p, Pos2::new(x, page.top() + (head_h - 28.0) / 2.0), 28.0, "rep-list", &format!("{label}  ▾"), BtnKind::Normal, true, None);
            if r.on_hover_text(t("Choose, add, rename or delete a repertoire")).clicked() { list_at = Some(Pos2::new(rr.left(), rr.bottom() + 4.0)); }
            x = rr.right() + 12.0;
            // the tabs for White and Black
            let tabs: Vec<(Side, String, usize)> = vec![(Side::W, t("White"), counts[0]), (Side::B, t("Black"), counts[1])];
            let tw: Vec<f32> = tabs.iter().map(|(_, l, n)| 11.0 + 10.0 + 7.0 + gfx::text_width(&p, l, gfx::font(13.0, 600)) + if *n > 0 { 7.0 + gfx::text_width(&p, &n.to_string(), gfx::font(11.5, 400)) } else { 0.0 } + 11.0).collect();
            let tr = Rect::from_min_size(Pos2::new(x, page.top() + (head_h - 36.0) / 2.0), Vec2::new(tw.iter().sum::<f32>() + 3.0 * 3.0 + 2.0, 36.0));
            gfx::box_rect(&p, tr, 6.0, pal.panel, pal.line_soft);
            let mut tx = tr.left() + 4.0;
            for (i, (c, l, n)) in tabs.iter().enumerate() {
                let r = Rect::from_min_size(Pos2::new(tx, tr.top() + 4.0), Vec2::new(tw[i], 28.0));
                let resp = kit.hit(r, ("rep-tab", i), true);
                let on = *c == color;
                if on { gfx::box_rect(&p, r, 4.0, pal.panel2, pal.line); } else if resp.hovered() { gfx::fill_rect(&p, r, 4.0, pal.panel2); }
                let dc = Pos2::new(r.left() + 11.0 + 5.0, r.center().y);
                p.circle_filled(dc, 5.0, if *c == Side::W { theme::rgb(0xf2, 0xf2, 0xee) } else { theme::rgb(0x2a, 0x2c, 0x2b) });
                p.circle_stroke(dc, 5.0, egui::Stroke::new(1.0, pal.faint));
                let lr = gfx::text_vcenter(&p, r.left() + 11.0 + 10.0 + 7.0, r.top(), 28.0, l, gfx::font(13.0, if on { 600 } else { 500 }), if on || resp.hovered() { pal.text } else { pal.muted });
                if *n > 0 { gfx::text_vcenter(&p, lr.right() + 7.0, r.top(), 28.0, &n.to_string(), gfx::font(11.5, 400), pal.faint); }
                if resp.clicked() && !on { act = Some(if *c == Side::W { "tab-w" } else { "tab-b" }); }
                tx += tw[i] + 3.0;
            }
            x = tr.right();
            // small buttons at the right
            let acts: [(&str, String, &str, bool); 7] = [("add", t("Add a line"), "plus", true), ("scan", t("Scan a database"), "search", positions > 0), ("drill", t("Review"), "target", drill > 0), ("import", t("Import PGN"), "open", true), ("export", t("Export PGN"), "save", !lines.is_empty()), ("print", t("Print"), "print", !lines.is_empty()), ("clear", t("Clear"), "trash", !lines.is_empty())];
            // with long labels the gaps become smaller first, then the icons are left out
            let mut avail = page.right() - x - 16.0 - 12.0;
            let sum = |icons: bool| acts.iter().map(|a| form::btn_width(&p, &a.1, BtnKind::Ghost, icons.then_some(a.2)) - 4.0).sum::<f32>();
            // and when that is not enough, the buttons get a line of their own
            let mut top = page.top() + (head_h - 28.0) / 2.0;
            let below = sum(false) > avail;
            if below { avail = page.width() - 16.0; top = page.top() + head_h + 8.0; }
            let icons = sum(true) + 2.0 * acts.len() as f32 <= avail;
            let gap = ((avail - sum(icons)) / (acts.len() as f32 - 1.0)).clamp(0.0, 16.0).floor();
            let mut rx = page.right();
            if below { rx = (page.left() + sum(icons) + gap * (acts.len() as f32 - 1.0) + 16.0).min(page.right()); head_h += 36.0; }
            for (key, label, ic, on) in acts.iter().rev() {
                let ic = icons.then_some(*ic);
                let w = form::btn_width(&p, label, BtnKind::Ghost, ic) - 4.0;
                rx -= w;
                let (r, _) = form::btn(&mut kit, &p, Pos2::new(rx, top), 28.0, &format!("rep-{key}"), label, BtnKind::Ghost, *on, ic);
                if r.clicked() { act = Some(key); review_at = Some(Pos2::new(rx, top + 32.0)); }
                rx -= gap;
                // "Clear" empties the repertoire, so it stands apart from the harmless buttons
                if *key == "clear" { rx -= 8.0; p.vline(rx + 12.0, (top + 5.0)..=(top + 23.0), egui::Stroke::new(1.0, pal.line)); rx -= 8.0; }
            }
        }
        gfx::hline(&p, page.left(), page.right(), page.top() + head_h + 14.0, pal.line);
        let bt = page.top() + head_h + 15.0 + 18.0;
        // The left column is 46% of the window height wide, between 260 and 440px, and at most 45% of the page.
        let left_w = ((body.height() + 44.0) * 0.46).min(440.0).max(260.0).min(page.width() * 0.45).floor();
        let left = Rect::from_min_size(Pos2::new(page.left(), bt), Vec2::new(left_w, 0.0));
        let right = Rect::from_min_max(Pos2::new(left.right() + 24.0, bt), Pos2::new(page.right(), page.bottom() - 16.0));
        // the lines, grouped by opening
        let lmoves = |path: &Vec<NodeId>| path.iter().map(|&n| tree.node(n).uci.clone()).collect::<Vec<_>>();
        let q = self.md.rep.q.trim().to_lowercase();
        let mut groups: Vec<(String, Option<crate::eco::Opening>, Vec<Vec<NodeId>>)> = vec![];
        let mut shown = 0;
        for path in &lines {
            let op = crate::eco::classify_node(&tree, *path.last().unwrap());
            let key = op.as_ref().map(|o| format!("{} {}", o.eco, o.name)).unwrap_or_else(|| t("Other"));
            if !q.is_empty() && !format!("{key} {}", move_text(&tree, path)).to_lowercase().contains(&q) { continue; }
            shown += 1;
            match groups.iter().position(|g| g.0 == key) { Some(i) => groups[i].2.push(path.clone()), None => groups.push((key, op, vec![path.clone()])) }
        }
        let sel_path = self.md.rep.sel_line.as_ref().and_then(|ml| lines.iter().find(|p| lmoves(p) == *ml).cloned());
        if sel_path.is_none() { self.md.rep.sel_line = None; self.md.rep.sel = None; }
        let sel_node = sel_path.as_ref().and_then(|p| self.md.rep.sel.and_then(|i| p.get(i).copied()));
        let hover_node = self.md.rep.hover_line.as_ref().and_then(|ml| lines.iter().find(|p| lmoves(p) == *ml)).and_then(|p| p.last().copied());
        let show_node = sel_node.or(hover_node);
        // ---- left: board, buttons for navigation, caption
        let lp = 12.0;
        let bs = (left.width() - 2.0 * lp - 2.0).floor();
        let nav_h = if sel_path.is_some() { 34.0 + 12.0 } else { 0.0 };
        let op = show_node.and_then(|n| crate::eco::classify_node(&tree, n));
        let path_text = show_node.map(|n| move_text(&tree, &tree.path(n))).unwrap_or_default();
        let pg = gfx::galley_lines(&p, &path_text, gfx::font(12.5, 400), pal.muted, bs, 18.75);
        // the caption: the opening (24), and the moves below it if there are any
        let mut cap_h = 2.0 + 24.0 + if path_text.is_empty() { 0.0 } else { 4.0 + pg.rows.len() as f32 * 18.75 };
        // the note on the position, as much of it as the window has room for, and the button to write it
        let note_top = cap_h;
        let note = self.rep().note(&tree.node(show_node.unwrap_or(tree.root)).pos.to_fen()).to_string();
        let note_btn = !lines.is_empty();
        let ng = gfx::galley_lines(&p, &note, gfx::font(13.0, 400), pal.text, bs - 2.0, 19.5);
        let room = page.bottom() - 16.0 - left.top() - (1.0 + lp + bs + 12.0 + nav_h + cap_h + 8.0 + 34.0 + lp + 1.0);
        let note_h = if note.is_empty() { 0.0 } else { (ng.rows.len() as f32).min((room / 19.5).floor().max(1.0)) * 19.5 + 8.0 };
        if note_btn { cap_h += note_h + 34.0; }
        let mut practise: Option<Vec<String>> = None;
        let mut play_on: Option<Vec<NodeId>> = None;
        let lbox = Rect::from_min_size(left.min, Vec2::new(bs + 2.0 * lp + 2.0, 1.0 + lp + bs + 12.0 + nav_h + cap_h + lp + 1.0));
        gfx::shadow(&p, lbox, 8.0, pal.shadow_a * 0.5);
        gfx::box_rect(&p, lbox, 8.0, pal.panel, pal.line_soft);
        let br = Rect::from_min_size(Pos2::new(lbox.left() + 1.0 + lp, lbox.top() + 1.0 + lp), Vec2::splat(bs));
        let pos = show_node.map(|n| tree.node(n).pos).unwrap_or_else(|| tree.node(tree.root).pos);
        let last = show_node.and_then(|n| tree.node(n).mv).map(|m| (m.from, m.to));
        let bt_ = self.s.board_theme.clone();
        let ps = self.s.piece_style.clone();
        {
            let v = BoardView { pos: &pos, flipped: color == Side::B, last_move: last, can_move: false, coords: self.s.coords, marks: self.s.marks(), board_theme: &bt_, piece_style: &ps, user_shapes: &[], auto_shapes: &[], hints: &[], hint_shapes: false };
            let _ = self.md.rep.board.show(ui, br, &v, &mut svg, pal.panel, pal.panel2, pal.line);
        }
        let mut y = br.bottom() + 12.0;
        let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
        if let Some(path) = &sel_path {
            let mut x = br.left();
            for (key, ic, tip) in [("first", "first", t("Start of the line")), ("prev", "prev", t("Back")), ("next", "next", t("Forward")), ("last", "last", t("End of the line"))] {
                if kit.icon_button(Rect::from_min_size(Pos2::new(x, y), Vec2::new(34.0, 34.0)), ("rep-nav", key), ic, 16.0, pal.faint, 4.0, &tip, true).clicked() {
                    let i = self.md.rep.sel.map(|i| i as i64).unwrap_or(-1);
                    let len = path.len() as i64;
                    let j = match key { "first" => 0, "last" => len - 1, "next" => (i + 1).min(len - 1), _ => (i - 1).max(-1) };
                    self.md.rep.sel = if j < 0 { None } else { Some(j as usize) };
                }
                x += 36.0;
            }
            let label = t("Open on the board");
            let bw = form::btn_width(&p, &label, BtnKind::Ghost, Some("analysis"));
            if form::btn(&mut kit, &p, Pos2::new(br.right() - bw, y + 3.0), 28.0, "rep-open", &label, BtnKind::Ghost, true, Some("analysis")).0.clicked() { act = Some("open-sel"); }
            y += nav_h;
        }
        y += 2.0;
        let mut cx = br.left() + 2.0;
        if let Some(o) = &op {
            let f = gfx::mono(11.0);
            let ew = gfx::text_width(&p, &o.eco, f.clone()) + 12.0;
            let er = Rect::from_min_size(Pos2::new(cx, y + 3.0), Vec2::new(ew, 16.0));
            { let g = super::dossier::gold(&pal); gfx::box_rect(&p, er, 4.0, theme::with_alpha(g, 0.10), theme::with_alpha(g, 0.35)); gfx::text_center(&p, er.center(), &o.eco, f, g); }
            cx += ew + 8.0;
        }
        let name = op.as_ref().map(|o| o.name.clone()).unwrap_or_else(|| t("Starting position"));
        let name = gfx::ellipsize(&p, &name, &gfx::font(14.0, 600), br.right() - cx);
        gfx::text_in_line(&p, cx, y + 1.0, 22.0, &name, gfx::font(14.0, 600), pal.text);
        y += 24.0 + 4.0;
        gfx::paint_lines(&p, br.left() + 2.0, y, 18.75, 12.5, pg, pal.muted);
        if note_btn {
            let mut ny = y - 28.0 + note_top - 2.0;
            if !note.is_empty() {
                let nr = Rect::from_min_size(Pos2::new(br.left(), ny + 8.0), Vec2::new(bs, note_h - 4.0));
                gfx::paint_lines(&p.with_clip_rect(nr.intersect(p.clip_rect())), nr.left() + 2.0, nr.top(), 19.5, 13.0, ng.clone(), pal.text);
                if ng.rows.len() as f32 * 19.5 > nr.height() { kit.ui.interact(nr, egui::Id::new("rep-note-all"), egui::Sense::hover()).on_hover_text(note.as_str()); }
                ny += note_h;
            }
            let label = if note.is_empty() { t("Add a note") } else { t("Edit the note") };
            if form::btn(&mut kit, &p, Pos2::new(br.left() - 6.0, ny + 6.0), 28.0, "rep-note", &label, BtnKind::Ghost, true, Some("edit")).0.clicked() { act = Some("note"); }
        }
        // ---- right: search and summary, then the list
        let summary = if lines.is_empty() { String::new() } else { format!("{}{} · {} · {}", if q.is_empty() { String::new() } else { format!("{shown} / ") }, tn("{n} line", "{n} lines", lines.len() as i64, &[]), tn("{n} opening", "{n} openings", groups.len() as i64, &[]), tn("{n} position", "{n} positions", positions as i64, &[])) };
        let mut ly = right.top();
        // an empty summary still takes its gap of 10px
        if lines.is_empty() { ly += 10.0; }
        if !lines.is_empty() {
            // in a narrow window the field gives way to the numbers beside it
            let sf = gfx::font(12.5, 400);
            let room = right.width() - 14.0 - gfx::text_width(&p, &summary, sf.clone()).ceil();
            let sr = Rect::from_min_size(Pos2::new(right.left(), ly), Vec2::new(room.clamp(right.width() * 0.35, 340.0f32.min(right.width() * 0.6)), 32.0));
            let mut qq = self.md.rep.q.clone();
            form::text_field(&mut kit, &p, sr, "rep-search", &mut qq, &t("Filter by opening or move (e.g. Najdorf, Bb5)"), 80, false);
            if qq != self.md.rep.q { self.md.rep.q = qq; self.md.rep.scroll = 0.0; }
            gfx::text_vcenter(&p, sr.right() + 14.0, ly, 32.0, &gfx::ellipsize(&p, &summary, &sf, right.right() - sr.right() - 14.0), sf, pal.faint);
            ly += 32.0 + 10.0;
        }
        let list = Rect::from_min_max(Pos2::new(right.left(), ly), right.max);
        gfx::shadow(&p, list, 8.0, pal.shadow_a * 0.5);
        gfx::box_rect(&p, list, 8.0, pal.panel, pal.line_soft);
        let clip = list.shrink(1.0);
        let pc = p.with_clip_rect(clip);
        if lines.is_empty() {
            let mut yy = list.top() + 24.0;
            // a whole sentence for each colour, because a name inserted into "{name}" cannot have the right case in
            // every language
            gfx::text_in_line(&p, list.left() + 22.0, yy, 21.7, &t(if color == Side::W { "No lines for White yet." } else { "No lines for Black yet." }), gfx::font(14.0, 400), pal.text);
            yy += 21.7 + 10.0;
            let g = gfx::galley_lines(&p, &t("“Add a line” opens the board: play the moves and add them. Or import a PGN file: every variation in it becomes a line."), gfx::font(14.0, 400), pal.muted, (list.width() - 44.0).min(520.0), 21.7);
            let gh = g.rows.len() as f32 * 21.7;
            gfx::paint_lines(&p, list.left() + 22.0, yy, 21.7, 14.0, g, pal.muted);
            yy += gh + 10.0;
            let (ar, arect) = form::btn(&mut kit, &p, Pos2::new(list.left() + 22.0, yy), 28.0, "rep-empty-add", &t("Add a line"), BtnKind::Normal, true, Some("plus"));
            if ar.clicked() { act = Some("add"); }
            if form::btn(&mut kit, &p, Pos2::new(arect.right() + 8.0, yy), 28.0, "rep-empty-import", &t("Import PGN"), BtnKind::Normal, true, Some("open")).0.clicked() { act = Some("import"); }
        } else {
            // the places of all rows
            struct Row { group: Option<(Option<String>, String, usize)>, path: Option<Vec<NodeId>>, toks: Vec<(f32, f32, String, Option<usize>)>, h: f32 }
            let mut rows: Vec<Row> = vec![];
            let mw = clip.width() - 14.0 - 10.0 - 8.0 - 104.0;
            for (_, op, paths) in &groups {
                rows.push(Row { group: Some((op.as_ref().map(|o| o.eco.clone()), op.as_ref().map(|o| o.name.clone()).unwrap_or_else(|| t("Other lines")), paths.len())), path: None, toks: vec![], h: 10.0 + 16.25 + 8.0 + 1.0 });
                for path in paths {
                    let mut toks = vec![];
                    let (mut x, mut yy) = (0.0f32, 0.0f32);
                    for (i, &n) in path.iter().enumerate() {
                        let pp = &tree.node(tree.node(n).parent.unwrap()).pos;
                        let num = if pp.turn == Side::W { Some(format!("{}.", pp.fullmove)) } else if i == 0 { Some(format!("{}...", pp.fullmove)) } else { None };
                        if let Some(nm) = num {
                            let w = gfx::text_width(&p, &nm, gfx::font(12.5, 400)) + if x > 0.0 { 4.0 } else { 0.0 };
                            if x + w > mw && x > 0.0 { x = 0.0; yy += 21.6 + 2.0; }
                            toks.push((x + if x > 0.0 { 4.0 } else { 0.0 }, yy, nm, None));
                            x += w + 2.0;
                        }
                        let san = local_san(&tree.node(n).san);
                        let w = gfx::text_width(&p, &san, gfx::font(13.5, 500)) + 8.0;
                        if x + w > mw && x > 0.0 { x = 0.0; yy += 21.6 + 2.0; }
                        toks.push((x, yy, san, Some(i)));
                        x += w + 2.0;
                    }
                    rows.push(Row { group: None, path: Some(path.clone()), toks, h: 8.0 + yy + 21.6 + 8.0 + 1.0 });
                }
            }
            let mut extra = 32.0;
            if lines.len() >= MAX_LINES || shown == 0 { extra += 40.0; }
            let total: f32 = rows.iter().map(|r| r.h).sum::<f32>() + extra;
            let over = (total - clip.height()).max(0.0);
            if kit.ui.rect_contains_pointer(clip) { let d = kit.ui.ctx().input(|i| i.smooth_scroll_delta.y); self.md.rep.scroll = (self.md.rep.scroll - d).clamp(0.0, over); }
            self.md.rep.scroll = self.md.rep.scroll.min(over);
            let mut yy = clip.top() - self.md.rep.scroll;
            let mut hover = None;
            let mut sticky: Option<(Option<String>, String, usize)> = None;
            for (ri, r) in rows.iter().enumerate() {
                if let Some(g) = &r.group { if yy <= clip.top() { sticky = Some(g.clone()); } }
                if yy > clip.bottom() || yy + r.h < clip.top() { yy += r.h; continue; }
                let rr = Rect::from_min_size(Pos2::new(clip.left(), yy), Vec2::new(clip.width(), r.h));
                if let Some((eco, name, count)) = &r.group {
                    paint_group(&pc, &pal, rr, eco.as_deref(), name, *count);
                } else if let Some(path) = &r.path {
                    let ml = lmoves(path);
                    let on = sel_path.as_ref().is_some_and(|sp| lmoves(sp) == ml);
                    let resp = kit.ui.interact(rr.intersect(clip), egui::Id::new(("rep-line", ri)), egui::Sense::click()); crate::a11y::named(&resp);
                    if resp.hovered() { hover = Some(ml.clone()); }
                    if on { pc.rect_filled(rr, 0.0, pal.accent_soft); pc.rect_filled(Rect::from_min_size(rr.min, Vec2::new(2.0, rr.height())), 0.0, pal.accent); } else if resp.hovered() { pc.rect_filled(rr, 0.0, pal.panel2); }
                    let mx = rr.left() + 14.0;
                    let mut clicked_move = None;
                    for (tx, ty, txt, idx) in &r.toks {
                        let top = rr.top() + 8.0 + ty;
                        match idx {
                            None => { gfx::text_in_line(&pc, mx + tx, top, 21.6, txt, gfx::font(12.5, 400), pal.faint); }
                            Some(i) => {
                                let w = gfx::text_width(&p, txt, gfx::font(13.5, 500)) + 8.0;
                                let mr = Rect::from_min_size(Pos2::new(mx + tx, top), Vec2::new(w, 21.6));
                                let selm = on && self.md.rep.sel == Some(*i);
                                let mresp = kit.ui.interact(mr.intersect(clip), egui::Id::new(("rep-mv", ri, *i)), egui::Sense::click()); crate::a11y::named(&mresp);
                                if selm { gfx::fill_rect(&pc, mr, 4.0, pal.accent); } else if mresp.hovered() { gfx::fill_rect(&pc, mr, 4.0, pal.panel3); }
                                gfx::text_in_line(&pc, mr.left() + 4.0, top, 21.6, txt, gfx::font(13.5, 500), if selm { pal.accent_ink } else { pal.text });
                                // a dot marks a move with a note
                                if self.rep().n.contains_key(&pos_key(&tree.node(path[*i]).pos.to_fen())) { pc.circle_filled(Pos2::new(mr.right() - 2.0, mr.top() + 5.0), 2.0, super::dossier::gold(&pal)); }
                                if mresp.clicked() { clicked_move = Some(*i); }
                            }
                        }
                    }
                    // the buttons of a line, shown when the mouse is over it or it is selected
                    let mut btn_clicked = None;
                    if on || resp.hovered() {
                        let bx = rr.right() - 10.0 - 24.0 * 4.0 - 6.0;
                        for (k, (ic, tip)) in [("target", t("Practise this line from start to end")), ("play", t("Play on from the end of the line")), ("next", t("Open this line on the analysis board")), ("close", t("Remove this line from the repertoire"))].iter().enumerate() {
                            if kit.icon_button(Rect::from_min_size(Pos2::new(bx + k as f32 * 26.0, rr.top() + 7.0), Vec2::splat(24.0)), ("rep-act", ri, k), ic, 14.0, pal.faint, 4.0, tip, true).clicked() { btn_clicked = Some(k); }
                        }
                    }
                    if btn_clicked == Some(0) { practise = Some(ml); act = Some("line"); }
                    else if btn_clicked == Some(1) { play_on = Some(path.clone()); }
                    else if let Some(k) = btn_clicked { self.md.rep.sel_line = None; self.md.rep.sel = None; if k == 2 { self.rep_open_line(&tree, path); } else { self.rep_remove_line(color, &tree, path); } return_after(&mut act); }
                    else if let Some(i) = clicked_move { self.md.rep.sel_line = Some(ml); self.md.rep.sel = Some(i); }
                    else if resp.double_clicked() { self.rep_open_line(&tree, path); return_after(&mut act); }
                    else if resp.clicked() { self.md.rep.sel_line = Some(ml); self.md.rep.sel = Some(path.len() - 1); }
                }
                yy += r.h;
            }
            if let Some(g) = sticky { paint_group(&pc, &pal, Rect::from_min_size(clip.min, Vec2::new(clip.width(), 10.0 + 16.25 + 8.0 + 1.0)), g.0.as_deref(), &g.1, g.2); }
            if shown == 0 { gfx::text_in_line(&pc, clip.left() + 14.0, yy + 10.0, 20.0, &t("No line matches the filter."), gfx::font(13.5, 400), pal.muted); }
            else if lines.len() >= MAX_LINES { gfx::text_in_line(&pc, clip.left() + 14.0, yy + 10.0, 18.0, &tv("The first {MAX_LINES} lines are listed; Export PGN has all of them.", &[("MAX_LINES", &MAX_LINES.to_string())]), gfx::font(12.0, 400), pal.muted); }
            self.md.rep.hover_line = hover;
        }
        drop(kit);
        self.svg = svg;
        if let Some(at) = list_at { self.open_rep_list(at); }
        if let Some(path) = play_on { self.play_from_line(color, line_game(&tree, &path)); return; }
        match act {
            Some("tab-w") => { self.md.rep.color_black = false; self.md.rep.sel_line = None; self.md.rep.sel = None; self.md.rep.q.clear(); self.md.rep.scroll = 0.0; }
            Some("tab-b") => { self.md.rep.color_black = true; self.md.rep.sel_line = None; self.md.rep.sel = None; self.md.rep.q.clear(); self.md.rep.scroll = 0.0; }
            Some("drill") => self.open_rep_review(review_at.unwrap_or(page.min), color),
            Some("note") => self.edit_rep_note(&tree, show_node.unwrap_or(tree.root)),
            Some("line") => { if let Some(l) = practise { self.start_rep_lines(&ctx, color, Some(l)); } }
            Some("scan") => match review_at {
                // the button opens a menu; the walk through the screens scans at once
                Some(at) => {
                    let item = |label: String, key: &'static str| Some((label, String::new(), key));
                    self.menu = Some(super::deep::Menu { at, items: vec![item(t("Scan a database for gaps"), "gm-rep-scan"), item(t("My games against my repertoire"), "gm-rep-mine"), item(t("Prepare for an opponent…"), "gm-rep-prep")] });
                }
                None => self.start_repscan(&ctx, color),
            },
            Some("import") => self.rep_import(color),
            Some("add") => {
                // from the selected position, or else from the start
                let k = self.md.rep.sel;
                let path = sel_path.map(|p| match k { Some(i) => p[..(i + 1).min(p.len())].to_vec(), None => vec![] }).unwrap_or_default();
                self.rep_open_line(&tree, &path);
                if self.view == View::Analysis { self.md.rep.adding = Some(color); self.flipped = color == Side::B; }
            }
            Some("export") => self.rep_export(color),
            Some("print") => self.md.rep.print_ask = true,
            Some("clear") => self.md.rep.confirm_clear = true,
            Some("open-sel") => { if let Some(p) = sel_path { self.rep_open_line(&tree, &p); } }
            _ => {}
        }
    }

    /// For tests: "Add a line" for White, with two moves on the board
    pub(super) fn shot_rep_add(&mut self) {
        let mut g = Game::default();
        let mut at = g.root;
        for m in ["e2e4", "c7c5"] { if let Some(c) = g.play_uci(m, at) { at = c; } }
        self.rep_open_line(&g, &g.mainline());
        self.md.rep.adding = Some(Side::W);
    }

    /// The bar above the notation while lines are added. Returns the y below it.
    pub(super) fn rep_bar(&mut self, kit: &mut Kit, inner: Rect, top: f32) -> f32 {
        let Some(c) = self.md.rep.adding else { return top };
        if !self.in_analysis() { return top; }
        let pal = *kit.pal;
        let p = kit.painter();
        let r = Rect::from_min_size(Pos2::new(inner.left() + 14.0, top), Vec2::new(inner.width() - 28.0, 36.0));
        gfx::box_rect(&p, r, 4.0, pal.well, pal.line_soft);
        let label = t("Add this line");
        let bw = form::btn_width(&p, &label, BtnKind::Normal, None);
        let xr = Rect::from_min_size(Pos2::new(r.right() - 30.0, r.center().y - 12.0), Vec2::splat(24.0));
        let can = self.game.current != self.game.root;
        if form::btn(kit, &p, Pos2::new(xr.left() - 6.0 - bw, r.center().y - 13.0), 26.0, "rep-add-line", &label, BtnKind::Normal, can, None).0.clicked() { self.add_to_repertoire(c); }
        let tw = r.width() - bw - 53.0;
        let mut text = t(if c == Side::W { "White repertoire" } else { "Black repertoire" });
        if let Some(n) = self.rep_name_if_several() { text = format!("{n}: {text}"); }
        let f = gfx::fit_font(&p, &text, &[12.5, 12.0, 11.5, 11.0], 500, tw);
        gfx::text_vcenter(&p, r.left() + 11.0, r.top(), r.height(), &gfx::ellipsize(&p, &text, &f, tw), f, pal.text);
        if kit.icon_button(xr, "rep-add-x", "close", 14.0, pal.faint, 4.0, &t("Back to the repertoire"), true).clicked() {
            self.md.rep.adding = None;
            self.view = View::Repertoire;
        }
        r.bottom() + 8.0
    }

    fn rep_open_line(&mut self, tree: &Game, path: &[NodeId]) {
        let g = line_game(tree, path);
        let at = g.current;
        if !self.tab_for_open() { return; }
        self.leave_modes();
        self.set_mode_game(g);
        self.game.go_to(at);
        self.changed(false);
        self.view = View::Analysis;
    }

    /// Removes only the moves that no other line uses.
    fn rep_remove_line(&mut self, color: Side, tree: &Game, path: &[NodeId]) {
        let before = (self.rep_list().active, self.rep().clone());
        for i in own_moves(tree, path).rev() {
            let n = path[i];
            let fen = tree.node(tree.node(n).parent.unwrap()).pos.to_fen();
            let u = tree.node(n).uci.clone();
            self.rep().remove_move(color, &fen, &u);
        }
        self.rep_save();
        self.md.rep.undo = Some(before);
        self.cm.schedule();
        self.show_toast(&t("Line removed. Ctrl+Z brings it back."), false);
    }

    /// Ctrl+Z on the Repertoire screen: the moves as they were before the last line was removed or a side was cleared
    pub(super) fn rep_undo(&mut self) {
        let id = self.rep_list().active;
        let Some((_, r)) = self.md.rep.undo.take_if(|u| u.0 == id) else { self.show_toast(&t("Nothing to undo"), false); return };
        *self.rep() = r;
        self.rep_save();
        self.cm.schedule();
        self.show_toast(&t("Undone"), false);
    }

    fn rep_import(&mut self, color: Side) {
        let Some(f) = rfd::FileDialog::new().add_filter("PGN", &["pgn", "PGN"]).pick_file() else { return };
        let Ok(bytes) = std::fs::read(&f) else { self.show_toast(&t("Could not read the PGN"), true); return };
        let text = super::mygames::decode(bytes);
        let (games, _) = pgn::parse_pgn(&text);
        let notes = self.rep().n.len();
        let added: usize = games.iter().map(|g| self.rep().add_game(color, g)).sum();
        if added > 0 || self.rep().n.len() > notes { self.rep_save(); }
        if games.is_empty() { self.show_toast(&t("No games in this file"), true); }
        else { self.show_toast(&tv("{count} added from {count2}", &[("count", &tn("{n} move", "{n} moves", added as i64, &[])), ("count2", &tn("{n} game", "{n} games", games.len() as i64, &[]))]), false); }
    }

    fn rep_export(&mut self, color: Side) {
        let several = self.rep_name_if_several();
        let mut games = self.rep().games(color);
        for g in &mut games {
            let mine = if color == Side::W { "My White repertoire" } else { "My Black repertoire" };
            g.set_header("Event", &match &several { Some(n) => format!("{n}: {mine}"), None => mine.to_string() });
            g.set_header("White", &if color == Side::W { t("Me") } else { "?".into() });
            g.set_header("Black", &if color == Side::B { t("Me") } else { "?".into() });
        }
        let side = if color == Side::W { t("White") } else { t("Black") };
        let name = match several { Some(n) => format!("{} {side}", file_part(&n)), None => side };
        let Some(path) = rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(tv("Repertoire {name}.pgn", &[("name", &name)])).save_file() else { return };
        let text = games.iter().map(|g| pgn::write_pgn(g, true, true)).collect::<Vec<_>>().join("\n");
        match std::fs::write(&path, text) {
            Ok(()) => self.show_toast(&tv("Saved: {path}", &[("path", &path.to_string_lossy())]), false),
            Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &e.to_string())]), true),
        }
    }

    /// The question before Clear, and the dialog for printing
    pub(super) fn rep_modals(&mut self, ui: &mut egui::Ui, full: Rect) {
        self.rep_list_modals(ui, full);
        let color = if self.md.rep.color_black { Side::B } else { Side::W };
        let name = if color == Side::W { t("White") } else { t("Black") };
        if self.md.rep.confirm_clear {
            let text = tv("All {count} of your {name} repertoire are deleted. Export it first if you may want it back.", &[("count", &tn("{n} position", "{n} positions", self.rep().size(color) as i64, &[])), ("name", &name)]);
            let p0 = ui.painter().clone();
            let h = gfx::galley_lines(&p0, &text, gfx::font(13.5, 400), self.pal.text, 418.0, 19.575).rows.len() as f32 * 19.575;
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-clear", &tv("Clear the {name} repertoire?", &[("name", &name)]), 460.0, h, &[t("Cancel"), t("Clear")]);
            let p = ui.painter().clone().with_layer_id(layer);
            let g = gfx::galley_lines(&p, &text, gfx::font(13.5, 400), self.pal.text, body.width(), 19.575);
            gfx::paint_lines(&p, body.left(), body.top(), 19.575, 13.5, g, self.pal.text);
            if clicked == Some(1) { let before = (self.rep_list().active, self.rep().clone()); self.rep().clear(color); self.rep_save(); self.md.rep.undo = Some(before); self.md.rep.sel_line = None; }
            if close || clicked.is_some() { self.md.rep.confirm_clear = false; }
        }
        if self.md.rep.print_ask {
            let a = t("Every line grouped by opening, with a diagram of the position the lines of each opening share.");
            let b = t("For a PDF choose “Save as PDF” (or “Microsoft Print to PDF”) as the printer.");
            let p0 = ui.painter().clone();
            let h = gfx::galley_lines(&p0, &a, gfx::font(13.5, 400), self.pal.text, 558.0, 19.575).rows.len() as f32 * 19.575 + 14.0 + form::small_para_height(&p0, &self.pal, 558.0, &b);
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-print", &tv("Print the {side} repertoire", &[("side", &name)]), 600.0, h, &[t("Cancel"), t("Save as HTML…"), t("Print or PDF…")]);
            let p = ui.painter().clone().with_layer_id(layer);
            let g = gfx::galley_lines(&p, &a, gfx::font(13.5, 400), self.pal.text, body.width(), 19.575);
            let gh = g.rows.len() as f32 * 19.575;
            gfx::paint_lines(&p, body.left(), body.top(), 19.575, 13.5, g, self.pal.text);
            form::small_para(&p, &self.pal, body.left(), body.top() + gh + 14.0, body.width(), &b, Some(self.pal.faint));
            if let Some(i) = clicked.filter(|&i| i > 0) {
                let mut tree = self.rep().tree(color);
                self.rep().put_notes(&mut tree);
                let doc = crate::printdoc::repertoire_doc(&tree, color == Side::W, &super::modes::today().replace('.', "-"), &self.s.piece_style);
                let title = tv("Repertoire {side}", &[("side", &name)]);
                self.doc_out(&title, &doc, i == 2);
            }
            if close || clicked.is_some() { self.md.rep.print_ask = false; }
        }
    }
}

impl RsApp {
    /// Prints a page (it opens in the browser, which shows its print dialog), or asks for a file name and saves it
    pub(super) fn doc_out(&mut self, title: &str, doc: &str, print: bool) {
        if !print {
            let name: String = title.chars().map(|c| if "<>:\"/\\|?*".contains(c) { '-' } else { c }).collect();
            if let Some(path) = rfd::FileDialog::new().add_filter("HTML", &["html", "htm"]).set_file_name(format!("{name}.html")).save_file() {
                match std::fs::write(&path, crate::printdoc::html_file(title, doc, crate::i18n::lang(), false)) { Ok(()) => self.show_toast(&tv("Saved: {path}", &[("path", &path.to_string_lossy())]), false), Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &e.to_string())]), true) }
            }
            return;
        }
        let dir = std::env::temp_dir().join("rsBase print");
        let _ = std::fs::create_dir_all(&dir);
        let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|x| x.as_millis()).unwrap_or(0);
        let path = dir.join(format!("print-{stamp}.html"));
        let res = std::fs::write(&path, crate::printdoc::html_file(title, doc, crate::i18n::lang(), true)).and_then(|_| super::print::open_with_system(&path));
        if res.is_err() { self.show_toast(&t("Printing is not available here; use Save as HTML and print the file from a browser"), true); }
    }
}

fn return_after(_: &mut Option<&str>) {}

/// A heading in the list: the opening, its ECO code and the number of lines
fn paint_group(p: &egui::Painter, pal: &theme::Palette, r: Rect, eco: Option<&str>, name: &str, count: usize) {
    p.rect_filled(r, 0.0, theme::mix(pal.panel, pal.panel2, 0.5));
    gfx::hline(p, r.left(), r.right(), r.bottom() - 1.0, pal.line_soft);
    let mut x = r.left() + 14.0;
    let y = r.top() + 10.0;
    if let Some(e) = eco {
        let f = gfx::mono(11.0);
        let ew = gfx::text_width(p, e, f.clone()) + 12.0;
        let er = Rect::from_min_size(Pos2::new(x, y), Vec2::new(ew, 16.0));
        let g = super::dossier::gold(pal); gfx::box_rect(p, er, 4.0, theme::with_alpha(g, 0.10), theme::with_alpha(g, 0.35)); gfx::text_center(p, er.center(), e, f, g);
        x += ew + 8.0;
    }
    let n = tn("{n} line", "{n} lines", count as i64, &[]);
    let nw = gfx::text_width(p, &n, gfx::font(12.0, 500));
    let name = gfx::ellipsize(p, name, &gfx::font(12.5, 600), r.right() - 14.0 - nw - 12.0 - x);
    gfx::text_in_line(p, x, y, 16.25, &name, gfx::font(12.5, 600), pal.muted);
    gfx::text_in_line(p, r.right() - 14.0 - nw, y, 16.25, &n, gfx::font(12.0, 500), pal.faint);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chess::position::START_FEN;

    #[test]
    fn removing_a_line_keeps_what_a_transposition_needs() {
        let mut r = Repertoire::default();
        for l in ["1. d4 Nf6 2. c4 e6 3. Nc3 Bb4 *", "1. c4 Nf6 2. d4 e6 *"] { r.add_game(Side::W, &pgn::parse_game(l).unwrap()); }
        let texts = |r: &Repertoire| { let g = r.tree(Side::W); lines_of(&g).iter().map(|p| move_text(&g, p)).collect::<Vec<_>>() };
        assert_eq!(texts(&r), ["1.d4 Nf6 2.c4 e6 3.Nc3 Bb4", "1.c4 Nf6 2.d4"]);
        let g = r.tree(Side::W);
        let path = lines_of(&g)[0].clone();
        assert_eq!(own_moves(&g, &path), 0..3);
        for &n in &path[own_moves(&g, &path)] { r.remove_move(Side::W, &g.node(g.node(n).parent.unwrap()).pos.to_fen(), &g.node(n).uci); }
        assert_eq!(texts(&r), ["1.c4 Nf6 2.d4 e6 3.Nc3 Bb4"]);
        // a line that shares nothing goes from the last branch on
        r.add_game(Side::W, &pgn::parse_game("1. c4 e5 2. Nc3 *").unwrap());
        let g = r.tree(Side::W);
        assert_eq!(own_moves(&g, &lines_of(&g)[1]), 1..3);
    }

    #[test]
    fn the_main_line_stays_first() {
        let mut r = Repertoire::default();
        r.add_game(Side::W, &pgn::parse_game("1. e4 (1. Nf3 d5) (1. d4 d5 2. c4) 1... e5 (1... c5 2. Nf3) 2. Nf3 *").unwrap());
        let text = pgn::write_pgn(&r.games(Side::W)[0], true, true);
        assert!(text.contains("1. e4 (1. Nf3 d5) (1. d4 d5 2. c4) 1... e5 (1... c5 2. Nf3) 2. Nf3"), "{text}");
        let mut back = Repertoire::default();
        back.add_game(Side::W, &pgn::parse_game(&text).unwrap());
        assert_eq!(back, r);
    }

    #[test]
    fn null_moves_are_no_lines() {
        let mut r = Repertoire::default();
        assert_eq!(r.add_game(Side::B, &pgn::parse_game("1. d4 d5 2. c4 -- {threat} 3. cxd5 *").unwrap()), 3);
        assert_eq!((r.size(Side::B), r.drill_positions(Side::B).len(), r.n.len()), (3, 1, 0));
        let old = r#"{"w":{},"b":{"k":{"fen":"k","moves":[{"uci":"0000","san":"--"}]}}}"#;
        assert_eq!(Repertoire::load(Some(old)).size(Side::B), 0);
    }

    #[test]
    fn repertoire_store() {
        let mut r = Repertoire::default();
        let s = crate::chess::position::Position::start();
        let e4 = s.move_from_uci("e2e4").unwrap();
        let after = s.apply(&e4);
        let steps = vec![(START_FEN.to_string(), "e2e4".to_string(), "e4".to_string()), (after.to_fen(), "e7e5".to_string(), "e5".to_string())];
        assert_eq!(r.add_line(Side::W, &steps), 2);
        assert_eq!(r.add_line(Side::W, &steps), 0);
        assert_eq!(r.classify(Side::W, START_FEN, "e2e4"), Some(Kind::Prepared));
        assert_eq!(r.classify(Side::W, START_FEN, "d2d4"), Some(Kind::Deviation));
        assert_eq!(r.classify(Side::W, &after.to_fen(), "c7c5"), Some(Kind::New));
        assert_eq!(r.classify(Side::B, START_FEN, "e2e4"), None);
        assert_eq!(r.drill_positions(Side::W).len(), 1);
        let tree = r.tree(Side::W);
        assert_eq!(lines_of(&tree).len(), 1);
        let back = Repertoire::load(Some(&r.to_json()));
        assert_eq!(back, r);
        assert!(r.to_json().contains("\"w\":{") && r.to_json().contains("\"moves\":[{\"uci\":\"e2e4\""));
        r.remove_move(Side::W, START_FEN, "e2e4");
        assert_eq!(r.size(Side::W), 1);
        let doc = crate::printdoc::repertoire_doc(&back.tree(Side::W), true, "2026-12-12", "classic");
        assert!(doc.contains("White repertoire") && doc.contains("1.e4 e5"));
        // the notes are printed once each, and a black move after a note gets its number
        r.add_line(Side::W, &[steps[0].clone(), (after.to_fen(), "c7c5".into(), "c5".into()), steps[1].clone()]);
        r.set_note(&pos_key(START_FEN), "start & go");
        r.set_note(&pos_key(&after.to_fen()), "best <by> test");
        let mut tree = r.tree(Side::W);
        r.put_notes(&mut tree);
        let doc = crate::printdoc::repertoire_doc(&tree, true, "2026-12-12", "classic");
        assert_eq!((doc.matches("start &amp; go").count(), doc.matches("best &lt;by&gt; test").count()), (1, 1));
        assert!(doc.contains("1.e4 <span class=\"pd-c\">best &lt;by&gt; test</span> 1...c5") && doc.contains("1.e4 e5"));
    }

    /// Random lines with transpositions, more than the screen shows, come back from PGN without a loss.
    #[test]
    fn pgn_keeps_every_move() {
        let mut r = Repertoire::default();
        let mut x = 7u64;
        let mut line = |r: &mut Repertoire, fen: &str, len: usize| {
            let mut g = Game::new(fen, false).unwrap();
            let mut at = g.root;
            for _ in 0..len {
                let moves = g.node(at).pos.legal_moves();
                if moves.is_empty() { break; }
                x = x.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
                let m = moves[(x >> 33) as usize % moves.len().min(6)].clone();
                at = g.play(&m, at);
            }
            r.add_game(Side::B, &g)
        };
        for _ in 0..500 { line(&mut r, START_FEN, 16); }
        line(&mut r, "4k3/8/8/8/8/8/4P3/4K3 w - - 0 1", 12);
        let count = |r: &Repertoire| r.b.values().map(|e| e.moves.len()).sum::<usize>();
        assert!(count(&r) > MAX_NODES, "{}", count(&r));
        let games = r.games(Side::B);
        assert_eq!(games.len(), 2);
        let text = games.iter().map(|g| pgn::write_pgn(g, true, true)).collect::<Vec<_>>().join("\n");
        let mut back = Repertoire::default();
        for g in &pgn::parse_pgn(&text).0 { back.add_game(Side::B, g); }
        assert_eq!((back.size(Side::B), count(&back)), (r.size(Side::B), count(&r)));
        for (k, e) in &r.b { for m in &e.moves { assert!(back.b[k].moves.contains(m), "{k} {m:?}"); } }
    }
}

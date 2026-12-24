// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Shows comments on the board: when the mouse points at a sentence in the comment box, its moves are drawn as arrows
//! and the squares it names are circled. The first move of the line has the blue of the engine, and the moves after
//! it have the warm grey of the other engine lines, each one lighter than the one before.

use crate::board::{ArrowColor, AutoShape};
use crate::chess::game::{Game, NodeId};
use crate::chess::position::{sq_from_name, Color as Side, Move, Position};
use crate::chess::typed::parse_typed;
use crate::commentary::{sentences, squares_in};

/// What the mouse points at: the node of the text, the sentence, and the shapes for it
pub struct Pointed { pub node: NodeId, pub sentence: String, pub shapes: Vec<AutoShape> }

/// With more arrows than this the board becomes unreadable.
const MAX_ARROWS: usize = 5;

/// "27...Re1+" -> (27, Black, "Re1+"). None for a move number alone or a word without one.
fn numbered(word: &str) -> Option<(u32, Side, &str)> {
    let digits = word.bytes().take_while(u8::is_ascii_digit).count();
    if digits == 0 || digits > 3 { return None; }
    let rest = &word[digits..];
    let (side, san) = if let Some(s) = rest.strip_prefix("...") { (Side::B, s) } else { (Side::W, rest.strip_prefix('.')?) };
    if san.is_empty() { return None; }
    Some((word[..digits].parse().ok()?, side, san))
}

/// The word without surrounding punctuation and without a Turkish suffix ("Fd6'yı")
fn bare(word: &str) -> &str {
    let marks = |c: char| matches!(c, '(' | ')' | ',' | ';' | ':' | '"' | '«' | '»' | '!' | '?');
    let w = word.trim_start_matches(marks).split(['\'', '’']).next().unwrap_or("");
    w.trim_end_matches(|c| marks(c) || c == '.')
}

/// Does the word look like a move, and not like a square or an ordinary word? It must contain a square, and a piece
/// letter or a capture, or it must be castling.
fn looks_like_move(w: &str, letters: &[&str; 5]) -> bool {
    if w.starts_with("O-O") || w.starts_with("0-0") { return true; }
    let lead = letters.iter().any(|l| w.starts_with(l)) || w.starts_with(['K', 'Q', 'R', 'B', 'N']) || w.contains('x');
    lead && !squares_in(w.trim_end_matches(['+', '#'])).is_empty()
}

fn key(p: &Position) -> (u32, Side) { (p.fullmove, p.turn) }

/// The positions from which the moves of a text can start: the line being read in this sentence, then the game up to
/// the node, then the lines of the earlier sentences
struct Reader<'a> { game: &'a Game, node: NodeId, line: Option<Position>, seen: Vec<Position> }

impl Reader<'_> {
    fn position(&self, at: (u32, Side)) -> Option<Position> {
        if let Some(p) = self.line.as_ref().filter(|p| key(p) == at) { return Some(*p); }
        let mut n = Some(self.node);
        while let Some(x) = n {
            let nd = self.game.node(x);
            if key(&nd.pos) == at { return Some(nd.pos); }
            n = nd.parent;
        }
        self.seen.iter().rev().find(|p| key(p) == at).copied()
    }
    fn play(&mut self, from: Position, m: Move) {
        let after = from.apply(&m);
        self.seen.push(from);
        self.seen.push(after);
        self.line = Some(after);
    }
}

/// The shapes for one sentence of `text`, which was written for `node`
pub fn shapes_of(game: &Game, node: NodeId, text: &str, sentence: &str, letters: &[&str; 5]) -> Vec<AutoShape> {
    let mut r = Reader { game, node, line: None, seen: vec![] };
    for s in sentences(text) {
        let (moves, squares) = read(&mut r, s, letters);
        if s != sentence { continue; }
        let mut out: Vec<AutoShape> = vec![];
        for m in &moves {
            if out.len() >= MAX_ARROWS { break; }
            if out.iter().any(|x| (x.from, x.to) == (m.from, m.to)) { continue; }
            let i = out.len() as f32;
            out.push(if out.is_empty() { AutoShape { from: m.from, to: m.to, color: ArrowColor::Engine, width: 13.0, opacity: 0.82 } }
                     else { AutoShape { from: m.from, to: m.to, color: ArrowColor::EngineAlt, width: 10.0 - i, opacity: 0.66 - 0.08 * i } });
        }
        for q in squares {
            if out.iter().any(|x| x.to == q || x.from == q) { continue; }
            out.push(AutoShape { from: q, to: q, color: ArrowColor::Engine, width: 6.0, opacity: 0.7 });
        }
        // the board draws the list from its end, so the first move stays on top
        return out;
    }
    vec![]
}

/// The moves and squares that a sentence names, in their order
fn read(r: &mut Reader, sentence: &str, letters: &[&str; 5]) -> (Vec<Move>, Vec<u8>) {
    let (mut moves, mut squares) = (vec![], vec![]);
    r.line = None;
    let mut after_move = false;   // the previous word was a move: "18.Nd5+ cxd5"
    for word in sentence.split_whitespace() {
        let ends = word.ends_with([',', ';', ')', '.', ':']);
        let w = bare(word);
        let found = if let Some((n, side, san)) = numbered(w) {
            r.position((n, side)).and_then(|p| parse_typed(&p, san, letters).ok().map(|m| (p, m, true)))
        } else if after_move && !w.is_empty() {
            r.line.and_then(|p| parse_typed(&p, w, letters).ok().map(|m| (p, m, true)))
        } else if looks_like_move(w, letters) {
            // "threatens Nxc7" is a move by the side that has just moved, as if the other side had passed
            threat(&r.game.node(r.node).pos, w, letters)
        } else { None };
        match found {
            Some((p, m, plays)) => {
                moves.push(m);
                if plays { r.play(p, m); }
                after_move = plays && !ends;
            }
            None => {
                after_move = false;
                for s in squares_in(w) { if let Some(q) = sq_from_name(&s) { if !squares.contains(&q) { squares.push(q); } } }
            }
        }
    }
    (moves, squares)
}

fn threat(pos: &Position, w: &str, letters: &[&str; 5]) -> Option<(Position, Move, bool)> {
    if !pos.in_check(pos.turn) {
        let mut q = *pos;
        q.turn = pos.turn.other();
        q.ep = -1;
        if let Ok(m) = parse_typed(&q, w, letters) { return Some((q, m, false)); }
    }
    parse_typed(pos, w, letters).ok().map(|m| (*pos, m, false))
}

/// The sentence at a character of the text, and its range in characters
pub fn sentence_at(text: &str, ch: usize) -> Option<(&str, std::ops::Range<usize>)> {
    let mut at = 0;   // the byte offset from which the search continues
    for s in sentences(text) {
        let b = at + text[at..].find(s)?;
        let from = text[..b].chars().count();
        let to = from + s.chars().count();
        if ch < to { return (ch >= from).then_some((s, from..to)); }
        at = b + s.len();
    }
    None
}

/// The character under the mouse in lines that were painted from (x, top), of which `shown` are visible
pub fn char_under(g: &egui::Galley, pointer: egui::Pos2, x: f32, top: f32, line_h: f32, shown: usize) -> Option<usize> {
    let i = ((pointer.y - top) / line_h).floor();
    if i < 0.0 || i as usize >= shown.min(g.rows.len()) { return None; }
    let i = i as usize;
    let row = &g.rows[i];
    let dx = pointer.x - x - row.pos.x;
    if row.row.glyphs.is_empty() || dx < row.row.glyphs[0].pos.x || dx > row.row.size.x { return None; }
    let before: usize = g.rows[..i].iter().map(|r| r.row.glyphs.len() + r.ends_with_newline as usize).sum();
    let col = row.row.glyphs.iter().position(|gl| dx < gl.pos.x + gl.advance_width).unwrap_or(row.row.glyphs.len() - 1);
    Some(before + col)
}

/// Paints a soft band behind the characters `range` of these lines.
pub fn paint_band(p: &egui::Painter, g: &egui::Galley, range: &std::ops::Range<usize>, x: f32, top: f32, line_h: f32, shown: usize, fill: egui::Color32) {
    let mut at = 0;
    for (i, row) in g.rows.iter().enumerate().take(shown) {
        let n = row.row.glyphs.len();
        let (a, b) = (range.start.max(at), range.end.min(at + n));
        if a < b {
            let (l, r) = (&row.row.glyphs[a - at], &row.row.glyphs[b - 1 - at]);
            let band = egui::Rect::from_min_max(egui::pos2(x + row.pos.x + l.pos.x - 2.0, top + line_h * i as f32 + 1.0),
                                                egui::pos2(x + row.pos.x + r.pos.x + r.advance_width + 2.0, top + line_h * (i + 1) as f32 - 1.0));
            crate::gfx::fill_rect(p, band, 4.0, fill);
        }
        at += n + row.ends_with_newline as usize;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    const EN: [&str; 5] = ["K", "Q", "R", "B", "N"];
    const TR: [&str; 5] = ["Ş", "V", "K", "F", "A"];

    fn game(fen: &str, moves: &[&str]) -> Game {
        let mut g = Game::new(fen, false).unwrap();
        for m in moves { g.current = g.play_uci(m, g.current).unwrap(); }
        g
    }
    fn names(v: &[AutoShape]) -> Vec<String> {
        v.iter().map(|x| if x.from == x.to { crate::chess::position::sq_name(x.from) } else { crate::chess::position::sq_name(x.from) + &crate::chess::position::sq_name(x.to) }).collect()
    }

    // 17...Nxd4 18.Bxd4 Qxd4 19.Bb5+ axb5 20.Rxd4 in a small position: first the line, then a sentence about its
    // motif that refers back to it
    const FEN: &str = "3qk3/8/p1n5/8/3P4/3BB3/8/3RK3 b - - 0 17";

    #[test]
    fn a_line_and_the_sentence_after_it() {
        let g = game(FEN, &["c6d4"]);
        let text = "17...Nxd4 takes the pawn on d4. It allows 18.Bxd4 Qxd4 19.Bb5+ axb5 20.Rxd4, and White wins a rook. 19.Bb5 opens the line of the rook on d1 to d4.";
        let s = sentences(text);
        assert_eq!(names(&shapes_of(&g, g.current, text, s[0], &EN)), ["c6d4"]);
        assert_eq!(names(&shapes_of(&g, g.current, text, s[1], &EN)), ["e3d4", "d8d4", "d3b5", "a6b5", "d1d4"]);
        assert_eq!(names(&shapes_of(&g, g.current, text, s[2], &EN)), ["d3b5", "d1", "d4"]);
        let text = "Better was 17...Ne7 (17...Ne7 18.Bb5+ Kf7 19.Bc4+).";
        assert_eq!(names(&shapes_of(&g, g.current, text, text, &EN)), ["c6e7", "d3b5", "e8f7", "b5c4"]);
    }

    #[test]
    fn turkish_letters_and_suffixes() {
        let g = game(FEN, &["c6d4"]);
        let text = "Motor 17...Şd7'yi tercih ediyor. Siyah 18.Fxd4 Vxd4 oynar.";
        let s = sentences(text);
        assert_eq!(names(&shapes_of(&g, g.current, text, s[0], &TR)), ["e8d7"]);
        assert_eq!(names(&shapes_of(&g, g.current, text, s[1], &TR)), ["e3d4", "d8d4"]);
    }

    #[test]
    fn a_threat_is_a_move_of_the_side_that_moved() {
        let g = game("4k3/2p5/8/8/8/2N5/8/4K3 w - - 0 10", &["c3d5"]);
        let text = "10.Nd5 threatens Nxc7+, winning a pawn.";
        assert_eq!(names(&shapes_of(&g, g.current, text, text, &EN)), ["c3d5", "d5c7"]);
    }

    #[test]
    fn plain_words_give_nothing() {
        let g = game(FEN, &["c6d4"]);
        for t in ["Black is better.", "Both kings are safe, and 2 pawns are left.", "Kings matter in the endgame."] {
            assert!(shapes_of(&g, g.current, t, t, &EN).is_empty(), "{t}");
        }
    }

    #[test]
    fn the_sentence_under_the_pointer() {
        let t = "Şah c8'de. İkinci cümle.";
        assert_eq!(sentence_at(t, 3).unwrap().0, "Şah c8'de.");
        let (s, r) = sentence_at(t, 12).unwrap();
        assert_eq!((s, r), ("İkinci cümle.", 11..24));
        assert!(sentence_at(t, 40).is_none());
    }
}

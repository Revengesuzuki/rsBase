// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Builds the filter for the search mask. The searches themselves run in the C++ database core
//! (engine/src/db/rsdb.cpp); this module only makes the arguments of its "filter" command and the short texts of the
//! chips above the list.
//!
//! Filter text, as rsdb receives it:
//!   mat=<wQ>,<wR>,<wB>,<wN>,<wP>,<bQ>,<bR>,<bB>,<bN>,<bP>  each field "lo-hi", "n" or empty (any number)
//!   pawns=<8 ranks from the 8th, '/' between>  P white pawn, p black pawn, X no white pawn, x no black pawn,
//!                                              o no pawn at all, digits skip squares (like a FEN)
//!   pcs=<8 ranks from the 8th>                 K Q R B N P / k q r b n p a piece here, o empty square
//!   pexact=1  no other pawns   rev=1  also with the colours reversed   hold=<n>  for n plies in a row
//!   text, nag, man, sac, theme, tside, beauty: annotation and move search

use crate::chess::game::nag_symbol;
use serde::{Deserialize, Serialize};

use crate::i18n::{local_san, mid_sentence, t, tn, tv};

pub const PIECES: [char; 5] = ['Q', 'R', 'B', 'N', 'P'];
/// the order in which clicks on the pawn board cycle through the marks
pub const PAWN_MARKS: [char; 6] = [' ', 'P', 'p', 'X', 'x', 'o'];
pub const PIECE_KINDS: [char; 12] = ['K', 'Q', 'R', 'B', 'N', 'P', 'k', 'q', 'r', 'b', 'n', 'p'];
pub const SPEEDS: [(&str, &str); 6] = [("bullet", "Bullet"), ("blitz", "Blitz"), ("rapid", "Rapid"), ("classical", "Classical"), ("correspondence", "Correspondence"), ("unknown", "Not given")];

/// "Classical, Rapid"
pub fn speed_names(keys: &[String]) -> String {
    keys.iter().map(|s| t(SPEEDS.iter().find(|x| x.0 == s).map(|x| x.1).unwrap_or(s))).collect::<Vec<_>>().join(", ")
}
/// key, name, short form in the list. Medals are stored as [Medals "tactics endgame"].
pub const MEDALS: [(&str, &str, &str); 14] = [
    ("best", "Best game", "Best"), ("novelty", "Novelty", "Nov"), ("opening", "Model opening", "Opn"), ("strategy", "Strategy", "Str"),
    ("tactics", "Tactics", "Tac"), ("attack", "Attack", "Att"), ("sacrifice", "Sacrifice", "Sac"), ("defence", "Defence", "Def"),
    ("endgame", "Endgame", "End"), ("material", "Material", "Matl"), ("pieceplay", "Piece play", "Pce"), ("blunder", "Blunder", "Bln"),
    ("tournament", "Decided the tournament", "Trn"), ("user", "My mark", "Mine"),
];
pub const SACRIFICES: [(u32, &str); 4] = [(2, "The exchange or more"), (3, "A piece or more"), (5, "A rook or more"), (9, "The queen")];
/// strategic themes that the database core finds in the main line (THEME_NAMES in rsdb.cpp)
pub const THEMES: [(&str, &str); 4] = [("kingside", "Kingside attack"), ("minority", "Minority attack"), ("space", "Space advantage"), ("oppcastle", "Kings castled on opposite wings")];
pub const BEAUTY: [(u32, &str); 3] = [(1, "★ or more"), (2, "★★ or more"), (3, "★★★")];
/// typical structures for the pawn board, seen from White; "either color" finds the reversed ones too
pub const PAWN_PRESETS: [(&str, &str); 7] = [
    ("Isolated queen's pawn", "8/2X1X3/2X1X3/2X1X3/2XPX3/2X1X3/2X1X3/8"),
    ("Hanging pawns (c4 + d4)", "8/1X2X3/1X2X3/1X2X3/1XPPX3/1X2X3/1X2X3/8"),
    ("Carlsbad (QGD exchange)", "8/4x3/2p1x3/3px3/2XP4/2X1P3/2X5/8"),
    ("Maróczy bind", "8/2x5/2xp4/2x5/2PXP3/3X4/3X4/8"),
    ("Stonewall (d4, e3, f4)", "8/8/8/8/3P1P2/4P3/8/8"),
    ("Hedgehog (a6 b6 d6 e6 vs c4 e4)", "8/2x5/pp1pp3/2x5/2P1P3/8/8/8"),
    ("Closed center (d5 e4 vs d6 e5)", "8/8/3p4/3Pp3/4P3/8/8/8"),
];

/// The part of the search mask about the data of the game
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Mask {
    pub white: String,
    pub black: String,
    pub any_color: bool,
    pub exact: bool,
    pub event: String,
    pub event_exact: bool,
    pub elo_min: u32,
    pub elo_max: u32,
    pub elo_both: bool,
    pub moves_from: u32,
    pub moves_to: u32,
    pub year_from: u32,
    pub year_to: u32,
    pub eco_from: String,
    pub eco_to: String,
    pub medal: String,
    pub speeds: Vec<String>,
}

impl Default for Mask {
    fn default() -> Self {
        Mask { white: String::new(), black: String::new(), any_color: true, exact: false, event: String::new(), event_exact: false, elo_min: 0, elo_max: 0, elo_both: false, moves_from: 0, moves_to: 0,
            year_from: 0, year_to: 0, eco_from: String::new(), eco_to: String::new(), medal: String::new(), speeds: vec![] }
    }
}

impl Mask {
    pub fn is_empty(&self) -> bool {
        self.white.is_empty() && self.black.is_empty() && self.event.is_empty() && self.elo_min == 0 && self.elo_max == 0 && self.moves_from == 0 && self.moves_to == 0 && self.year_from == 0 && self.year_to == 0
            && self.eco_from.is_empty() && self.eco_to.is_empty() && self.medal.is_empty() && self.speeds.is_empty()
    }
}

/// Material, pawn structure and piece placement
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Pattern { pub mat: String, pub pawns: String, pub pexact: bool, pub pcs: String, pub rev: bool, pub hold: u32 }

/// Annotations and moves
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct MoveQuery { pub text: String, pub nags: Vec<u8>, pub critical: Vec<String>, pub man: String, pub sac: u32, pub theme: String, pub tside: String, pub beauty: u32, pub query: String }

/// A search of the game list that was saved under a name. `position` = the position on the analysis board, whatever it is
/// when the search runs.
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SavedSearch { pub name: String, pub mask: Option<Mask>, pub pattern: Option<Pattern>, pub moves: Option<MoveQuery>, pub position: bool }

impl SavedSearch {
    pub fn is_empty(&self) -> bool { self.mask.is_none() && self.pattern.is_none() && self.moves.is_none() && !self.position }
}

impl MoveQuery {
    pub fn is_empty(&self) -> bool { self.text.is_empty() && self.nags.is_empty() && self.critical.is_empty() && self.man.is_empty() && self.sac == 0 && self.theme.is_empty() && self.beauty == 0 && self.query.is_empty() }
}

/// The filter arguments for the mask, the pattern, the position and the move query
pub fn filter_args(mask: Option<&Mask>, pos: Option<&str>, pt: Option<&Pattern>, mq: Option<&MoveQuery>) -> Vec<String> {
    fn add(a: &mut Vec<String>, k: &str, v: &str) { if !v.is_empty() && v != "0" { a.push(format!("{k}={v}")); } }
    let b = |x: bool| if x { "1" } else { "" };
    let mut a = vec![];
    if let Some(m) = mask {
        add(&mut a, "white", &m.white); add(&mut a, "black", &m.black);
        a.push(format!("any={}", if m.any_color { 1 } else { 0 }));
        add(&mut a, "exact", b(m.exact));
        add(&mut a, "event", &m.event); add(&mut a, "eventExact", b(m.event_exact));
        add(&mut a, "elo", &m.elo_min.to_string()); add(&mut a, "eloMax", &m.elo_max.to_string()); add(&mut a, "eloBoth", b(m.elo_both));
        add(&mut a, "y1", &m.year_from.to_string()); add(&mut a, "y2", &m.year_to.to_string());
        add(&mut a, "moves1", &m.moves_from.to_string()); add(&mut a, "moves2", &m.moves_to.to_string());
        add(&mut a, "eco1", &m.eco_from); add(&mut a, "eco2", &m.eco_to);
        add(&mut a, "medal", &m.medal); add(&mut a, "tc", &m.speeds.join(","));
    }
    if let Some(f) = pos { add(&mut a, "pos", f); }
    if let Some(p) = pt {
        add(&mut a, "mat", &p.mat); add(&mut a, "pawns", &p.pawns); add(&mut a, "pexact", b(p.pexact));
        add(&mut a, "pcs", &p.pcs); add(&mut a, "rev", b(p.rev));
        if p.hold > 1 { add(&mut a, "hold", &p.hold.to_string()); }
    }
    if let Some(q) = mq { a.extend(move_query_args(q)); }
    a
}

/// The texts of the chips above the list
pub fn chips(mask: Option<&Mask>, pos: bool, pt: Option<&Pattern>, mq: Option<&MoveQuery>) -> Vec<String> {
    let mut out = vec![];
    if let Some(m) = mask {
        let who = [m.white.as_str(), m.black.as_str()].iter().filter(|s| !s.is_empty()).cloned().collect::<Vec<_>>().join(" / ");
        if !m.any_color {
            for (side, n) in [(t("White"), &m.white), (t("Black"), &m.black)] { if !n.is_empty() { out.push(format!("{side}: {n}")); } }
        } else if !m.white.is_empty() || !m.black.is_empty() { out.push(tv("Player: {who}{x}", &[("who", &who), ("x", &t(" (either color)"))])); }
        if !m.event.is_empty() { out.push(tv("Event: {event}", &[("event", &m.event)])); }
        if m.elo_min > 0 || m.elo_max > 0 {
            let (lo, hi, x) = (m.elo_min.to_string(), m.elo_max.to_string(), if m.elo_both { t(" (both)") } else { String::new() });
            out.push(if m.elo_min == m.elo_max { tv("Elo: {n}{x}", &[("n", &lo), ("x", &x)]) }
                else if m.elo_max == 0 { tv("Elo ≥ {eloMin}{x}", &[("eloMin", &lo), ("x", &x)]) }
                else if m.elo_min == 0 { tv("Elo ≤ {eloMax}{x}", &[("eloMax", &hi), ("x", &x)]) }
                else { tv("Elo: {eloMin}–{eloMax}{x}", &[("eloMin", &lo), ("eloMax", &hi), ("x", &x)]) });
        }
        let end = |n: u32| if n > 0 { n.to_string() } else { "…".into() };
        if m.year_from > 0 || m.year_to > 0 {
            out.push(if m.year_from == m.year_to { tv("Year: {n}", &[("n", &end(m.year_from))]) } else { tv("Year: {yearFrom}–{yearTo}", &[("yearFrom", &end(m.year_from)), ("yearTo", &end(m.year_to))]) });
        }
        if m.moves_from > 0 || m.moves_to > 0 {
            out.push(if m.moves_from == m.moves_to { tv("Moves: {n}", &[("n", &end(m.moves_from))]) } else { tv("Moves: {from}–{to}", &[("from", &end(m.moves_from)), ("to", &end(m.moves_to))]) });
        }
        if !m.eco_from.is_empty() || !m.eco_to.is_empty() {
            let (from, to) = (if m.eco_from.is_empty() { "A00" } else { &m.eco_from }, if m.eco_to.is_empty() { "E99" } else { &m.eco_to });
            out.push(if from == to { format!("ECO: {from}") } else { format!("ECO: {from}–{to}") });
        }
        if !m.medal.is_empty() {
            out.push(if m.medal == "any" { t("Medal: any") } else { tv("Medal: {x}", &[("x", &t(MEDALS.iter().find(|x| x.0 == m.medal).map(|x| x.1).unwrap_or("")))]) });
        }
        if !m.speeds.is_empty() {
            out.push(tv("Time control: {map}", &[("map", &speed_names(&m.speeds))]));
        }
    }
    if pos { out.push(t("Board position")); }
    if let Some(p) = pt { out.push(describe_pattern(p)); }
    if let Some(q) = mq { out.push(describe_move_query(q)); }
    out
}

// ---- material

/// "2", "1-3" or "" for any number. Some(None) = any, Some(Some((lo, hi))) = a range, None = invalid.
pub fn parse_range(f: &str) -> Option<Option<(u32, u32)>> {
    let f: String = f.chars().filter(|c| !c.is_whitespace()).collect();
    if f.is_empty() { return Some(None); }
    let (a, b) = match f.split_once('-') { Some((a, b)) => (a, Some(b)), None => (f.as_str(), None) };
    let num = |s: &str| if (1..=2).contains(&s.len()) && s.bytes().all(|c| c.is_ascii_digit()) { s.parse::<u32>().ok() } else { None };
    let lo = num(a)?;
    let hi = match b { Some(b) => num(b)?, None => lo };
    if lo <= hi && hi <= 15 { Some(Some((lo, hi))) } else { None }
}

/// ranges[side][piece], where None is any number. Returns "…,…", or "" when every field is free.
pub fn material_spec(ranges: &[[Option<(u32, u32)>; 5]; 2]) -> String {
    let mut out = vec![];
    let mut any = false;
    for side in ranges {
        for r in side {
            match r { None => out.push(String::new()), Some((lo, hi)) => { any = true; out.push(if lo == hi { lo.to_string() } else { format!("{lo}-{hi}") }); } }
        }
    }
    if any { out.join(",") } else { String::new() }
}

// ---- pawns and pieces: 64 marks, a1 = 0, ' ' = anything

pub fn board_spec(marks: &[char; 64]) -> String {
    if marks.iter().all(|&m| m == ' ') { return String::new(); }
    let mut ranks = vec![];
    for r in (0..8).rev() {
        let mut s = String::new();
        let mut gap = 0;
        for f in 0..8 {
            let m = marks[r * 8 + f];
            if m == ' ' { gap += 1; continue; }
            if gap > 0 { s.push_str(&gap.to_string()); gap = 0; }
            s.push(m);
        }
        if gap > 0 { s.push_str(&gap.to_string()); }
        ranks.push(s);
    }
    ranks.join("/")
}

fn parse_board(spec: &str, allowed: &str) -> Option<[char; 64]> {
    let mut marks = [' '; 64];
    let ranks: Vec<&str> = spec.split('/').collect();
    if ranks.len() != 8 { return None; }
    for (i, rank) in ranks.iter().enumerate() {
        let r = 7 - i;
        let mut f = 0;
        for ch in rank.chars() {
            if ('1'..='8').contains(&ch) { f += ch as usize - '0' as usize; continue; }
            if f > 7 || !allowed.contains(ch) { return None; }
            if (ch == 'P' || ch == 'p') && (r == 0 || r == 7) { return None; }
            marks[r * 8 + f] = ch;
            f += 1;
        }
        if f != 8 { return None; }
    }
    Some(marks)
}

pub fn parse_pawns(spec: &str) -> Option<[char; 64]> { parse_board(spec, "PpXxo") }

pub fn parse_pieces(spec: &str) -> Option<[char; 64]> {
    let m = parse_board(spec, "KQRBNPkqrbnpo")?;
    for k in ['K', 'k'] { if m.iter().filter(|&&x| x == k).count() > 1 { return None; } }
    Some(m)
}

/// The board of a FEN as marks: every piece where it stands, and nothing said about the empty squares
pub fn marks_from_fen(fen: &str) -> Option<[char; 64]> { parse_pieces(fen.split_whitespace().next().unwrap_or("")) }

fn sq_name(i: usize) -> String { format!("{}{}", (b'a' + (i & 7) as u8) as char, (i >> 3) + 1) }

/// "Nf3 Bg2 / Nf6, empty square: d1"
pub fn describe_pieces(spec: &str) -> String {
    let Some(marks) = parse_pieces(spec) else { return String::new() };
    let list = |white: bool| -> Vec<String> {
        marks.iter().enumerate().filter(|(_, &m)| m != ' ' && m != 'o' && m.is_ascii_uppercase() == white)
            .map(|(i, &m)| { let u = m.to_ascii_uppercase(); format!("{}{}", if u == 'P' { String::new() } else { local_san(&u.to_string()) }, sq_name(i)) }).collect()
    };
    let cut = |a: &[String]| if a.len() > 4 { format!("{} +{}", a[..4].join(" "), a.len() - 4) } else { a.join(" ") };
    let (w, b) = (list(true), list(false));
    let e: Vec<String> = marks.iter().enumerate().filter(|(_, &m)| m == 'o').map(|(i, _)| sq_name(i)).collect();
    let dash = |s: String| if s.is_empty() { "—".to_string() } else { s };
    let mut s = format!("{} / {}", dash(cut(&w)), dash(cut(&b)));
    if !e.is_empty() { s.push_str(&format!(", {}: {}", t("empty square"), cut(&e))); }
    s
}

/// "Rook + Bishop – Rook" from the material the endgame index gives, the exact numbers of Q R B N of both sides
pub fn ending_name(mat: &str) -> String {
    let n: Vec<usize> = mat.split(',').map(|v| v.parse().unwrap_or(0)).collect();
    if n.iter().all(|&v| v == 0) { return t("Pawn endgame"); }
    let side = |s: &[usize]| {
        let v: Vec<String> = s.iter().zip(["Queen", "Rook", "Bishop", "Knight"]).flat_map(|(&k, name)| std::iter::repeat_n(t(name), k)).collect();
        if v.is_empty() { t("King") } else { v.join(" + ") }
    };
    n.chunks(5).map(side).collect::<Vec<_>>().join(" – ")
}

pub fn describe_pattern(p: &Pattern) -> String {
    let mut parts = vec![];
    if !p.mat.is_empty() {
        let f: Vec<&str> = p.mat.split(',').collect();
        let side = |o: usize| -> String {
            PIECES.iter().enumerate().map(|(i, pc)| {
                let v = f.get(o + i).copied().unwrap_or("");
                if v.is_empty() || v == "0" || v == "0-0" { String::new() }
                else if v.contains('-') { format!("{pc}({v})") } else if v == "1" { pc.to_string() } else { format!("{pc}{v}") }
            }).collect()
        };
        let (w, b) = (local_san(&side(0)), local_san(&side(5)));
        parts.push(tv("Material: {white} vs {black}", &[("white", if w.is_empty() { "—" } else { &w }), ("black", if b.is_empty() { "—" } else { &b })]));
    }
    if !p.pawns.is_empty() { parts.push(if p.pexact { t("Exact pawn structure") } else { t("Pawn structure") }); }
    if !p.pcs.is_empty() { parts.push(tv("Pieces: {list}", &[("list", &describe_pieces(&p.pcs))])); }
    let mut s = parts.join(", ");
    if p.rev { s.push_str(&t(" (either color)")); }
    if p.hold > 1 { s.push_str(&tn(", {n} ply", ", {n} plies", p.hold as i64, &[])); }
    s
}

// ---- annotations and moves

/// "Nd2-f1-g3" from the piece, the colour ('w'/'b') and the squares as typed ("d2 f1 g3", "d2-f1-g3"), or None when
/// it cannot be read
pub fn manoeuvre_spec(piece: char, color: char, squares: &str) -> Option<String> {
    let p = piece.to_ascii_uppercase();
    if !"KQRBNP".contains(p) { return None; }
    let low = squares.to_lowercase();
    let b = low.as_bytes();
    let mut sq = vec![];
    let mut rest = String::new();
    let mut i = 0;
    while i < b.len() {
        if i + 1 < b.len() && (b'a'..=b'h').contains(&b[i]) && (b'1'..=b'8').contains(&b[i + 1]) { sq.push(low[i..i + 2].to_string()); i += 2; continue; }
        let c = low[i..].chars().next().unwrap();
        if !(c.is_whitespace() || c == ',' || c == '-' || c == '–' || c == '>') { rest.push(c); }
        i += c.len_utf8();
    }
    if !rest.is_empty() || sq.len() < 2 || sq.len() > 12 { return None; }
    if sq.windows(2).any(|w| w[0] == w[1]) { return None; }
    Some(format!("{}{}", if color == 'b' { p.to_ascii_lowercase() } else { p }, sq.join("-")))
}

pub fn move_query_args(q: &MoveQuery) -> Vec<String> {
    let mut a = vec![];
    if !q.text.is_empty() { a.push(format!("text={}", q.text)); }
    if !q.nags.is_empty() { a.push(format!("nag={}", q.nags.iter().map(|n| n.to_string()).collect::<Vec<_>>().join(","))); }
    if !q.critical.is_empty() { a.push(format!("crit={}", q.critical.join(","))); }
    if !q.man.is_empty() { a.push(format!("man={}", q.man)); }
    if q.sac > 0 { a.push(format!("sac={}", q.sac)); }
    if THEMES.iter().any(|x| x.0 == q.theme) {
        a.push(format!("theme={}", q.theme));
        if (q.tside == "w" || q.tside == "b") && q.theme != "oppcastle" { a.push(format!("tside={}", q.tside)); }
    }
    if (1..=3).contains(&q.beauty) { a.push(format!("beauty={}", q.beauty)); }
    if !q.query.is_empty() { a.push(format!("cql={}", q.query)); }
    a
}

/// Position queries to start from: the name, and the query in the language of engine/docs/QUERY.md
pub const QUERIES: [(&str, &str); 6] = [
    ("Isolated queen’s pawn", "flipcolor { isolatedpawns & Pd4  movenumber >= 12 }"),
    ("Smothered mate", "flipcolor {\n  mate  n attacks K\n  anydirection 1 K in A\n}"),
    ("Queen sacrifice, then check", "flipcolor {\n  line --> move from Q capture [prbn]\n       --> move capture Q\n       --> move from A\n       --> check\n}"),
    ("Rook on the seventh, king on the eighth rank", "flipcolor { R7  k8 }"),
    ("Bishops of opposite colors", "#B == 1  #b == 1\n#(light [Bb]) == 1\n#[QRNqrn] == 0"),
    ("Underpromotion", "move promote [RBN]"),
];

/// A sentence for the error "query <what> <character> <word>" of the core, None for any other text
pub fn query_error(e: &str) -> Option<String> {
    let mut it = e.strip_prefix("query ")?.splitn(3, ' ');
    let (what, n, w) = (it.next()?, it.next()?, it.next().unwrap_or(""));
    let x = [("n", n), ("w", w)];
    Some(match what {
        "end" => t("Position query: something is missing at the end"),
        "unknown" => tv("Position query, character {n}: “{w}” is not a known word", &x),
        "unsupported" => tv("Position query, character {n}: “{w}” belongs to CQL, but rsBase does not support it", &x),
        "set" => tv("Position query, character {n}: “{w}” does not stand for squares or pieces, which are needed here", &x),
        "number" => tv("Position query, character {n}: “{w}” is not a number, which is needed here", &x),
        "complex" => t("Position query: too long or too deeply nested"),
        _ => tv("Position query, character {n}: “{w}” does not fit here", &x),
    })
}

pub fn stars(n: u32) -> String { "★".repeat(n.min(3) as usize) }

pub fn describe_move_query(q: &MoveQuery) -> String {
    let mut parts = vec![];
    if !q.text.is_empty() { parts.push(tv("Comment: “{text}”", &[("text", &q.text)])); }
    if !q.nags.is_empty() {
        let l: Vec<String> = q.nags.iter().map(|&n| nag_symbol(n).map(|s| s.to_string()).unwrap_or(format!("${n}"))).collect();
        parts.push(tv("Symbol: {list}", &[("list", &l.join(" "))]));
    }
    if !q.critical.is_empty() {
        let l: Vec<String> = crate::chess::game::CRITICAL.iter().filter(|c| q.critical.iter().any(|x| x == c.0)).map(|c| t(c.1)).collect();
        parts.push(format!("{}: {}", t("Critical position"), l.join(", ")));
    }
    if !q.man.is_empty() {
        let mut ch = q.man.chars();
        let first = ch.next().unwrap();
        let m = local_san(&format!("{}{}", first.to_ascii_uppercase(), ch.as_str()));
        parts.push(if first.is_ascii_lowercase() { tv("Manoeuvre: Black {m}", &[("m", &m)]) } else { tv("Manoeuvre: White {m}", &[("m", &m)]) });
    }
    if q.sac > 0 {
        let what = SACRIFICES.iter().find(|x| x.0 == q.sac).map(|x| t(x.1)).unwrap_or_else(|| tv("{n} pawns or more", &[("n", &q.sac.to_string())]));
        parts.push(tv("Sacrifice: {what}", &[("what", &mid_sentence(&what))]));
    }
    if !q.theme.is_empty() {
        let name = THEMES.iter().find(|x| x.0 == q.theme).map(|x| t(x.1)).unwrap_or(q.theme.clone());
        let by = if q.theme != "oppcastle" && (q.tside == "w" || q.tside == "b") { if q.tside == "w" { t(" by White") } else { t(" by Black") } } else { String::new() };
        parts.push(tv("Theme: {name}{by}", &[("name", &mid_sentence(&name)), ("by", &by)]));
    }
    if (1..=3).contains(&q.beauty) {
        parts.push(if q.beauty < 3 { tv("Beauty: {stars} or more", &[("stars", &stars(q.beauty))]) } else { tv("Beauty: {stars}", &[("stars", &stars(q.beauty))]) });
    }
    if !q.query.is_empty() {
        let one: String = q.query.split_whitespace().collect::<Vec<_>>().join(" ");
        let cut: String = one.chars().take(48).collect();
        parts.push(tv("Query: {q}", &[("q", &if cut.len() < one.len() { cut + "…" } else { one })]));
    }
    parts.join(", ")
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A saved search comes back from the settings file as it was, also when a later version adds a field.
    #[test]
    fn a_saved_search_survives_the_settings_file() {
        let s = SavedSearch { name: "Carlsbad, 2700".into(), mask: Some(Mask { white: "Carlsen".into(), elo_min: 2700, elo_max: 2800, moves_from: 20, moves_to: 40, speeds: vec!["rapid".into()], ..Default::default() }),
            pattern: Some(Pattern { pawns: PAWN_PRESETS[2].1.into(), rev: true, hold: 6, ..Default::default() }), moves: Some(MoveQuery { nags: vec![3], critical: vec!["endgame".into()], man: "Nd2-f1-g3".into(), ..Default::default() }), position: false };
        let text = serde_json::to_string(&s).unwrap();
        assert_eq!(serde_json::from_str::<SavedSearch>(&text).unwrap(), s);
        let old: SavedSearch = serde_json::from_str(r#"{"name":"x","mask":{"white":"Tal"}}"#).unwrap();
        assert!(old.mask.unwrap().any_color, "a missing field gets its usual value");
        // as version 2.4.0 wrote it, without the highest Elo and the number of moves
        let old: SavedSearch = serde_json::from_str(r#"{"name":"y","mask":{"white":"","black":"","any_color":true,"exact":false,"event":"","event_exact":false,"elo_min":2600,"elo_both":true,"year_from":0,"year_to":0,"eco_from":"","eco_to":"","medal":"","speeds":[]},"pattern":null,"moves":null,"position":false}"#).unwrap();
        assert_eq!(old.mask, Some(Mask { elo_min: 2600, elo_both: true, ..Default::default() }));
    }

    #[test]
    fn ranges() {
        assert_eq!(parse_range(""), Some(None));
        assert_eq!(parse_range(" 2 "), Some(Some((2, 2))));
        assert_eq!(parse_range("1-3"), Some(Some((1, 3))));
        assert_eq!(parse_range("3-1"), None);
        assert_eq!(parse_range("16"), None);
        assert_eq!(parse_range("x"), None);
        let mut r = [[None; 5]; 2];
        assert_eq!(material_spec(&r), "");
        r[0][0] = Some((0, 0)); r[1][0] = Some((0, 0)); r[0][4] = Some((1, 3));
        assert_eq!(material_spec(&r), "0,,,,1-3,0,,,,");
    }

    #[test]
    fn boards() {
        for (_, spec) in PAWN_PRESETS { let m = parse_pawns(spec).unwrap(); assert_eq!(board_spec(&m), spec); }
        assert!(parse_pawns("P7/8/8/8/8/8/8/8").is_none());
        let m = marks_from_fen("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1").unwrap();
        assert_eq!(m[4], 'K'); assert_eq!(m[28], 'P'); assert_eq!(m[60], 'k');
        assert!(parse_pieces("KK6/8/8/8/8/8/8/8").is_none());
        assert_eq!(describe_pieces("8/8/8/8/8/5N2/8/3o4"), "Nf3 / —, empty square: d1");
    }

    #[test]
    fn manoeuvres() {
        assert_eq!(manoeuvre_spec('n', 'w', "d2 f1 g3").as_deref(), Some("Nd2-f1-g3"));
        assert_eq!(manoeuvre_spec('N', 'b', "d7-f8").as_deref(), Some("nd7-f8"));
        assert_eq!(manoeuvre_spec('N', 'w', "d2"), None);
        assert_eq!(manoeuvre_spec('N', 'w', "d2 d2"), None);
        assert_eq!(manoeuvre_spec('N', 'w', "d2 zz f1"), None);
    }

    #[test]
    fn position_queries() {
        let q = MoveQuery { query: "K\nQ".into(), ..Default::default() };
        assert!(!q.is_empty());
        assert_eq!(move_query_args(&q), ["cql=K\nQ"]);
        assert_eq!(describe_move_query(&q), "Query: K Q");
        assert_eq!(query_error("query unknown 5 chek").unwrap(), "Position query, character 5: “chek” is not a known word");
        assert_eq!(query_error("query end 10 ").unwrap(), "Position query: something is missing at the end");
        assert_eq!(query_error("Invalid sacrifice size"), None);
    }

    #[test]
    fn args() {
        let m = Mask { elo_min: 2400, elo_max: 2600, moves_to: 24, ..Default::default() };
        assert_eq!(filter_args(Some(&m), None, None, None), vec!["any=1", "elo=2400", "eloMax=2600", "moves2=24"]);
        assert_eq!(chips(Some(&m), false, None, None), ["Elo: 2400–2600", "Moves: …–24"]);
        let one = Mask { elo_min: 2400, elo_max: 2400, moves_from: 24, moves_to: 24, year_from: 2022, year_to: 2022, eco_from: "B90".into(), eco_to: "B90".into(), ..Default::default() };
        assert_eq!(chips(Some(&one), false, None, None), ["Elo: 2400", "Year: 2022", "Moves: 24", "ECO: B90"]);
        assert_eq!(chips(Some(&Mask { elo_max: 2399, elo_both: true, ..Default::default() }), false, None, None), ["Elo ≤ 2399 (both)"]);
        let m = Mask { white: "Carlsen".into(), exact: true, ..Default::default() };
        let q = MoveQuery { nags: vec![1, 3], theme: "oppcastle".into(), tside: "w".into(), ..Default::default() };
        assert_eq!(ending_name("0,1,1,0,,0,2,0,0,"), "Rook + Bishop – Rook + Rook");
        assert_eq!([ending_name("0,0,0,0,,1,0,0,0,"), ending_name("0,0,0,0,,0,0,0,0,")], ["King – Queen", "Pawn endgame"]);
        let p = Pattern { mat: "0,,,,,0,,,,".into(), rev: true, hold: 3, ..Default::default() };
        assert_eq!(filter_args(Some(&m), Some("8/8/8/8/8/8/8/8 w - - 0 1"), Some(&p), Some(&q)),
            vec!["white=Carlsen", "any=1", "exact=1", "pos=8/8/8/8/8/8/8/8 w - - 0 1", "mat=0,,,,,0,,,,", "rev=1", "hold=3", "nag=1,3", "theme=oppcastle"]);
    }
}

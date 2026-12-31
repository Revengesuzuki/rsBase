// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Chess rules: FEN, legal moves, SAN, UCI. Square index: a1 = 0, h1 = 7, a8 = 56, h8 = 63. Pieces are ASCII letters:
//! upper case (PNBRQK) for White, lower case for Black, 0 for an empty square.

pub const START_FEN: &str = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
const FILES: &[u8; 8] = b"abcdefgh";

pub fn sq_name(s: u8) -> String {
    format!("{}{}", FILES[(s & 7) as usize] as char, (s >> 3) + 1)
}
pub fn sq_from_name(n: &str) -> Option<u8> {
    let b = n.as_bytes();
    if b.len() != 2 || !(b'a'..=b'h').contains(&b[0]) || !(b'1'..=b'8').contains(&b[1]) {
        return None;
    }
    Some((b[1] - b'1') * 8 + (b[0] - b'a'))
}
#[inline]
pub fn file_of(s: u8) -> u8 { s & 7 }
#[inline]
pub fn rank_of(s: u8) -> u8 { s >> 3 }
#[inline]
pub fn is_white(p: u8) -> bool { p.is_ascii_uppercase() }
#[inline]
pub fn type_of(p: u8) -> u8 { p.to_ascii_lowercase() }

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Color { W, B }
impl Color {
    pub fn other(self) -> Color { if self == Color::W { Color::B } else { Color::W } }
    pub fn of(p: u8) -> Color { if is_white(p) { Color::W } else { Color::B } }
    pub fn ch(self) -> char { if self == Color::W { 'w' } else { 'b' } }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub enum Flag {
    #[default]
    Quiet,
    Capture,
    BigPawn,
    EnPassant,
    CastleK,
    CastleQ,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Move {
    pub from: u8,
    pub to: u8,
    pub piece: u8,
    pub captured: u8, // 0 = none
    pub flag: Flag,
    pub promotion: u8, // 0 = none, otherwise the piece letter in the mover's case
    pub rook_from: u8, // for castling only
}

const KNIGHT: [(i8, i8); 8] = [(1, 2), (2, 1), (2, -1), (1, -2), (-1, -2), (-2, -1), (-2, 1), (-1, 2)];
const KING: [(i8, i8); 8] = [(1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1)];
const BISHOP_DIRS: [(i8, i8); 4] = [(1, 1), (1, -1), (-1, 1), (-1, -1)];
const ROOK_DIRS: [(i8, i8); 4] = [(1, 0), (-1, 0), (0, 1), (0, -1)];

#[inline]
fn step(s: u8, df: i8, dr: i8) -> Option<u8> {
    let f = (s & 7) as i8 + df;
    let r = (s >> 3) as i8 + dr;
    if !(0..8).contains(&f) || !(0..8).contains(&r) { None } else { Some((r * 8 + f) as u8) }
}

/// Castling rights in the order K, Q, k, q
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Position {
    pub board: [u8; 64],
    pub turn: Color,
    pub castling: [bool; 4],
    pub castle_rook: [i8; 4],
    pub chess960: bool,
    pub ep: i8,
    pub halfmove: u32,
    pub fullmove: u32,
}

const CK: usize = 0;
const CQ: usize = 1;
const BK: usize = 2;
const BQ: usize = 3;

impl Position {
    pub fn empty() -> Self {
        Position { board: [0; 64], turn: Color::W, castling: [false; 4], castle_rook: [-1; 4], chess960: false, ep: -1, halfmove: 0, fullmove: 1 }
    }
    pub fn start() -> Self { Self::from_fen(START_FEN, false).expect("start fen") }

    pub fn from_fen(fen: &str, chess960: bool) -> Result<Self, String> {
        let mut p = Position::empty();
        p.load_fen(fen, chess960)?;
        Ok(p)
    }

    fn load_fen(&mut self, fen: &str, force960: bool) -> Result<(), String> {
        if fen.len() > 120 { return Err("FEN is too long or invalid".into()); }
        let parts: Vec<&str> = fen.split_whitespace().collect();
        if parts.len() < 4 { return Err("FEN must have at least 4 fields".into()); }
        let rows: Vec<&str> = parts[0].split('/').collect();
        if rows.len() != 8 { return Err("FEN board must have 8 ranks".into()); }
        let mut board = [0u8; 64];
        for (i, row) in rows.iter().enumerate() {
            let r = 7 - i;
            let mut f = 0usize;
            for ch in row.chars() {
                if ('1'..='8').contains(&ch) {
                    f += ch as usize - '0' as usize;
                } else if "pnbrqkPNBRQK".contains(ch) {
                    if f > 7 { return Err("FEN rank is longer than 8 squares".into()); }
                    board[r * 8 + f] = ch as u8;
                    f += 1;
                } else {
                    return Err(format!("Invalid character in FEN: {ch}"));
                }
            }
            if f != 8 { return Err("FEN rank must have 8 squares".into()); }
        }
        let turn = match parts[1] { "w" => Color::W, "b" => Color::B, _ => return Err("Side to move must be w or b".into()) };
        let c = parts[2];
        let castling_ok = c == "-" || (!c.is_empty() && c.len() <= 4 && c.chars().all(|x| "KQkq".contains(x) || ('A'..='H').contains(&x) || ('a'..='h').contains(&x)));
        if !castling_ok { return Err("Invalid castling rights".into()); }
        let ep: i8 = if parts[3] == "-" { -1 } else { match sq_from_name(parts[3]) { Some(s) => s as i8, None => return Err("Invalid en passant square".into()) } };
        let half: i64 = match parts.get(4) { None => 0, Some(x) => x.parse().unwrap_or(-1) };
        let full: i64 = match parts.get(5) { None => 1, Some(x) => x.parse().unwrap_or(-1) };
        if half < 0 || full < 1 { return Err("Invalid move counters".into()); }
        let wk = board.iter().filter(|&&x| x == b'K').count();
        let bk = board.iter().filter(|&&x| x == b'k').count();
        if wk != 1 || bk != 1 { return Err("Each side must have exactly one king".into()); }
        for f in 0..8 {
            if matches!(board[f], b'P' | b'p') || matches!(board[56 + f], b'P' | b'p') {
                return Err("Pawns cannot be on the 1st or 8th rank".into());
            }
        }
        self.board = board;
        self.turn = turn;
        self.castling = [false; 4];
        self.castle_rook = [-1; 4];
        let mut letters = false;
        for color in [Color::W, Color::B] {
            let rank = if color == Color::W { 0 } else { 56 };
            let (kp, rp) = if color == Color::W { (b'K', b'R') } else { (b'k', b'r') };
            let mut kf: i32 = -1;
            for f in 0..8 { if board[rank + f] == kp { kf = f as i32; } }
            if kf < 0 { continue; }
            for ch in c.chars() {
                if !(ch.is_ascii_alphabetic()) { continue; }
                let is_w = ch.is_ascii_uppercase();
                if (color == Color::W) != is_w { continue; }
                let u = ch.to_ascii_uppercase();
                let mut rf: i32 = -1;
                let side_k;
                if u == 'K' {
                    for f in ((kf + 1)..8).rev() { if board[rank + f as usize] == rp { rf = f; break; } }
                    side_k = true;
                } else if u == 'Q' {
                    for f in 0..kf { if board[rank + f as usize] == rp { rf = f; break; } }
                    side_k = false;
                } else {
                    letters = true;
                    rf = u as i32 - 'A' as i32;
                    side_k = rf > kf;
                    if board[rank + rf as usize] != rp { rf = -1; }
                }
                if rf < 0 { continue; }
                let key = match (color, side_k) { (Color::W, true) => CK, (Color::W, false) => CQ, (Color::B, true) => BK, (Color::B, false) => BQ };
                self.castling[key] = true;
                self.castle_rook[key] = (rank as i32 + rf) as i8;
            }
        }
        let standard = |k: usize, sq: i8, s: &Position| !s.castling[k] || s.castle_rook[k] == sq;
        self.chess960 = force960 || letters
            || ((self.castling[CK] || self.castling[CQ]) && board[4] != b'K')
            || ((self.castling[BK] || self.castling[BQ]) && board[60] != b'k')
            || !standard(CK, 7, self) || !standard(CQ, 0, self) || !standard(BK, 63, self) || !standard(BQ, 56, self);
        // An en passant square is kept only when it can be real: a pawn of the other side has just passed over it. With
        // a wrong one the move generator would take whatever stands behind it.
        let dir = if turn == Color::W { 8 } else { -8 };
        let (want, their_pawn) = if turn == Color::W { (5, b'p') } else { (2, b'P') };
        let real = ep >= 0 && ep / 8 == want && self.board[ep as usize] == 0
            && self.board[(ep + dir) as usize] == 0 && self.board[(ep - dir) as usize] == their_pawn;
        self.ep = if real { ep } else { -1 };
        self.halfmove = half as u32;
        self.fullmove = full as u32;
        if self.in_check(self.turn.other()) { return Err("The side not to move cannot be in check".into()); }
        Ok(())
    }

    pub fn to_fen(&self) -> String {
        let mut s = String::new();
        for r in (0..8).rev() {
            let mut empty = 0;
            for f in 0..8 {
                let p = self.board[r * 8 + f];
                if p == 0 { empty += 1; } else {
                    if empty > 0 { s.push_str(&empty.to_string()); }
                    empty = 0;
                    s.push(p as char);
                }
            }
            if empty > 0 { s.push_str(&empty.to_string()); }
            if r > 0 { s.push('/'); }
        }
        let mut c = String::new();
        for (i, k) in ['K', 'Q', 'k', 'q'].iter().enumerate() {
            if !self.castling[i] { continue; }
            if self.chess960 {
                let f = (b'A' + (self.castle_rook[i] as u8 % 8)) as char;
                c.push(if k.is_ascii_uppercase() { f } else { f.to_ascii_lowercase() });
            } else { c.push(*k); }
        }
        let ep = if self.ep >= 0 && self.ep_capturable() { sq_name(self.ep as u8) } else { "-".into() };
        format!("{} {} {} {} {} {}", s, self.turn.ch(), if c.is_empty() { "-".into() } else { c }, ep, self.halfmove, self.fullmove)
    }

    /// The position without its move counters, for finding repetitions
    pub fn key(&self) -> String {
        self.to_fen().split(' ').take(4).collect::<Vec<_>>().join(" ")
    }

    pub fn ep_capturable(&self) -> bool {
        if self.ep < 0 { return false; }
        let ep = self.ep as u8;
        let us = self.turn;
        let pawn = if us == Color::W { b'P' } else { b'p' };
        let dr: i8 = if us == Color::W { -1 } else { 1 };
        for df in [-1i8, 1] {
            if let Some(s) = step(ep, df, dr) {
                if self.board[s as usize] == pawn {
                    let m = Move { from: s, to: ep, piece: pawn, captured: if us == Color::W { b'p' } else { b'P' }, flag: Flag::EnPassant, promotion: 0, rook_from: 0 };
                    if self.is_legal(&m) { return true; }
                }
            }
        }
        false
    }

    pub fn king_square(&self, c: Color) -> i8 {
        let k = if c == Color::W { b'K' } else { b'k' };
        self.board.iter().position(|&p| p == k).map(|x| x as i8).unwrap_or(-1)
    }

    pub fn attacked(&self, s: u8, by: Color) -> bool {
        let b = &self.board;
        let (p, n, bb, r, q, k) = if by == Color::W { (b'P', b'N', b'B', b'R', b'Q', b'K') } else { (b'p', b'n', b'b', b'r', b'q', b'k') };
        let pdr: i8 = if by == Color::W { -1 } else { 1 };
        for df in [-1i8, 1] { if let Some(t) = step(s, df, pdr) { if b[t as usize] == p { return true; } } }
        for (df, dr) in KNIGHT { if let Some(t) = step(s, df, dr) { if b[t as usize] == n { return true; } } }
        for (df, dr) in KING { if let Some(t) = step(s, df, dr) { if b[t as usize] == k { return true; } } }
        for (df, dr) in BISHOP_DIRS {
            let mut t = step(s, df, dr);
            while let Some(x) = t { let c = b[x as usize]; if c != 0 { if c == bb || c == q { return true; } break; } t = step(x, df, dr); }
        }
        for (df, dr) in ROOK_DIRS {
            let mut t = step(s, df, dr);
            while let Some(x) = t { let c = b[x as usize]; if c != 0 { if c == r || c == q { return true; } break; } t = step(x, df, dr); }
        }
        false
    }

    pub fn in_check(&self, c: Color) -> bool {
        let k = self.king_square(c);
        k >= 0 && self.attacked(k as u8, c.other())
    }

    pub fn pseudo_moves(&self) -> Vec<Move> {
        let mut moves = Vec::with_capacity(48);
        let b = &self.board;
        let us = self.turn;
        let add = |moves: &mut Vec<Move>, from: u8, to: u8, flag: Flag, promotion: u8| {
            moves.push(Move { from, to, piece: b[from as usize], captured: b[to as usize], flag, promotion, rook_from: 0 });
        };
        for s in 0..64u8 {
            let p = b[s as usize];
            if p == 0 || Color::of(p) != us { continue; }
            match type_of(p) {
                b'p' => {
                    let dir: i8 = if us == Color::W { 1 } else { -1 };
                    let start_rank = if us == Color::W { 1 } else { 6 };
                    let promo_rank = if us == Color::W { 7 } else { 0 };
                    let push_promo = |moves: &mut Vec<Move>, from: u8, to: u8, flag: Flag| {
                        if rank_of(to) == promo_rank {
                            for pr in [b'q', b'r', b'b', b'n'] { add(moves, from, to, flag, if us == Color::W { pr.to_ascii_uppercase() } else { pr }); }
                        } else { add(moves, from, to, flag, 0); }
                    };
                    if let Some(one) = step(s, 0, dir) {
                        if b[one as usize] == 0 {
                            push_promo(&mut moves, s, one, Flag::Quiet);
                            if rank_of(s) == start_rank {
                                if let Some(two) = step(s, 0, 2 * dir) { if b[two as usize] == 0 { add(&mut moves, s, two, Flag::BigPawn, 0); } }
                            }
                        }
                    }
                    for df in [-1i8, 1] {
                        if let Some(t2) = step(s, df, dir) {
                            let c = b[t2 as usize];
                            if c != 0 && Color::of(c) != us { push_promo(&mut moves, s, t2, Flag::Capture); }
                            else if t2 as i8 == self.ep {
                                moves.push(Move { from: s, to: t2, piece: p, captured: if us == Color::W { b'p' } else { b'P' }, flag: Flag::EnPassant, promotion: 0, rook_from: 0 });
                            }
                        }
                    }
                }
                t @ (b'n' | b'k') => {
                    for (df, dr) in if t == b'n' { KNIGHT } else { KING } {
                        if let Some(t2) = step(s, df, dr) {
                            let c = b[t2 as usize];
                            if c == 0 || Color::of(c) != us { add(&mut moves, s, t2, if c != 0 { Flag::Capture } else { Flag::Quiet }, 0); }
                        }
                    }
                }
                t => {
                    let dirs: &[(i8, i8)] = match t { b'b' => &BISHOP_DIRS, b'r' => &ROOK_DIRS, _ => &[(1, 1), (1, -1), (-1, 1), (-1, -1), (1, 0), (-1, 0), (0, 1), (0, -1)] };
                    for &(df, dr) in dirs {
                        let mut t2 = step(s, df, dr);
                        while let Some(x) = t2 {
                            let c = b[x as usize];
                            if c == 0 { add(&mut moves, s, x, Flag::Quiet, 0); } else {
                                if Color::of(c) != us { add(&mut moves, s, x, Flag::Capture, 0); }
                                break;
                            }
                            t2 = step(x, df, dr);
                        }
                    }
                }
            }
        }
        // castling
        let them = us.other();
        let rank: i32 = if us == Color::W { 0 } else { 56 };
        let (our_king, our_rook) = if us == Color::W { (b'K', b'R') } else { (b'k', b'r') };
        let ks = self.king_square(us) as i32;
        if ks >= rank && ks < rank + 8 && !self.attacked(ks as u8, them) {
            for side_k in [true, false] {
                let right = match (us, side_k) { (Color::W, true) => CK, (Color::W, false) => CQ, (Color::B, true) => BK, (Color::B, false) => BQ };
                if !self.castling[right] { continue; }
                let rs = self.castle_rook[right] as i32;
                if rs < 0 || b[rs as usize] != our_rook || b[ks as usize] != our_king { continue; }
                let kt = rank + if side_k { 6 } else { 2 };
                let rt = rank + if side_k { 5 } else { 3 };
                let lo = ks.min(rs).min(kt).min(rt);
                let hi = ks.max(rs).max(kt).max(rt);
                let mut ok = true;
                for x in lo..=hi { if x != ks && x != rs && b[x as usize] != 0 { ok = false; break; } }
                let dir = if kt > ks { 1 } else { -1 };
                let mut x = ks;
                while ok && x != kt + dir { if x != ks && self.attacked(x as u8, them) { ok = false; } x += dir; }
                if !ok { continue; }
                let to = if self.chess960 { rs } else { kt };
                moves.push(Move { from: ks as u8, to: to as u8, piece: our_king, captured: 0, flag: if side_k { Flag::CastleK } else { Flag::CastleQ }, promotion: 0, rook_from: rs as u8 });
            }
        }
        moves
    }

    pub fn apply(&self, m: &Move) -> Position {
        let mut p = *self;
        let us = self.turn;
        if matches!(m.flag, Flag::CastleK | Flag::CastleQ) {
            let rank: u8 = if us == Color::W { 0 } else { 56 };
            let rs = m.rook_from;
            let king = p.board[m.from as usize];
            let rook = p.board[rs as usize];
            p.board[m.from as usize] = 0;
            p.board[rs as usize] = 0;
            let k = m.flag == Flag::CastleK;
            p.board[(rank + if k { 6 } else { 2 }) as usize] = king;
            p.board[(rank + if k { 5 } else { 3 }) as usize] = rook;
        } else {
            p.board[m.to as usize] = if m.promotion != 0 { m.promotion } else { p.board[m.from as usize] };
            p.board[m.from as usize] = 0;
            if m.flag == Flag::EnPassant {
                let cap = if us == Color::W { m.to - 8 } else { m.to + 8 };
                p.board[cap as usize] = 0;
            }
        }
        if type_of(m.piece) == b'k' {
            if us == Color::W { p.castling[CK] = false; p.castling[CQ] = false; } else { p.castling[BK] = false; p.castling[BQ] = false; }
        }
        for s in [m.from, m.to] {
            for k in 0..4 { if self.castle_rook[k] == s as i8 { p.castling[k] = false; } }
        }
        p.ep = if m.flag == Flag::BigPawn { ((m.from + m.to) >> 1) as i8 } else { -1 };
        p.halfmove = if type_of(m.piece) == b'p' || m.captured != 0 { 0 } else { self.halfmove + 1 };
        if us == Color::B { p.fullmove = self.fullmove + 1; }
        p.turn = us.other();
        p
    }

    /// The position after a null move ("--" in PGN): the other side is to move and nothing else changes. Annotators
    /// use it to show a threat. Not allowed in check.
    pub fn after_null(&self) -> Option<Position> {
        if self.in_check(self.turn) { return None; }
        let mut p = *self;
        p.ep = -1;
        p.halfmove = self.halfmove + 1;
        if self.turn == Color::B { p.fullmove = self.fullmove + 1; }
        p.turn = self.turn.other();
        Some(p)
    }

    pub fn is_legal(&self, m: &Move) -> bool { !self.apply(m).in_check(self.turn) }
    pub fn legal_moves(&self) -> Vec<Move> { self.pseudo_moves().into_iter().filter(|m| self.is_legal(m)).collect() }
    /// The moves the side that is waiting may have after the next move, whichever that is: what it can enter in advance.
    /// Each square pair stands once for every piece a pawn can turn into.
    pub fn premoves(&self) -> Vec<Move> {
        let mut out: Vec<Move> = vec![];
        let mut seen = std::collections::HashSet::new();
        for m in self.legal_moves() { for r in self.apply(&m).legal_moves() { if seen.insert((r.from, r.to, r.promotion)) { out.push(r); } } }
        out
    }
    pub fn moves_from(&self, s: u8) -> Vec<Move> { self.legal_moves().into_iter().filter(|m| m.from == s).collect() }
    pub fn is_checkmate(&self) -> bool { self.in_check(self.turn) && self.legal_moves().is_empty() }
    pub fn is_stalemate(&self) -> bool { !self.in_check(self.turn) && self.legal_moves().is_empty() }

    pub fn insufficient_material(&self) -> bool {
        let pcs: Vec<(u8, u8)> = (0..64u8).filter_map(|s| { let p = self.board[s as usize]; if p != 0 && type_of(p) != b'k' { Some((type_of(p), s)) } else { None } }).collect();
        if pcs.is_empty() { return true; }
        if pcs.len() == 1 && (pcs[0].0 == b'n' || pcs[0].0 == b'b') { return true; }
        if pcs.iter().all(|(t, _)| *t == b'b') {
            let shade = |s: u8| ((s >> 3) + (s & 7)) & 1;
            return pcs.iter().all(|(_, s)| shade(*s) == shade(pcs[0].1));
        }
        false
    }

    pub fn to_san(&self, m: &Move) -> String { self.to_san_with(m, &self.legal_moves()) }

    pub fn to_san_with(&self, m: &Move, legal: &[Move]) -> String {
        let mut san = match m.flag {
            Flag::CastleK => "O-O".to_string(),
            Flag::CastleQ => "O-O-O".to_string(),
            _ => {
                let t = type_of(m.piece);
                let cap = m.captured != 0;
                if t == b'p' {
                    let mut s = String::new();
                    if cap { s.push(FILES[file_of(m.from) as usize] as char); s.push('x'); }
                    s.push_str(&sq_name(m.to));
                    if m.promotion != 0 { s.push('='); s.push(m.promotion.to_ascii_uppercase() as char); }
                    s
                } else {
                    let mut s = String::new();
                    s.push(t.to_ascii_uppercase() as char);
                    let others: Vec<&Move> = legal.iter().filter(|o| o.to == m.to && o.piece == m.piece && o.from != m.from).collect();
                    if !others.is_empty() {
                        let same_file = others.iter().any(|o| file_of(o.from) == file_of(m.from));
                        let same_rank = others.iter().any(|o| rank_of(o.from) == rank_of(m.from));
                        if !same_file { s.push(FILES[file_of(m.from) as usize] as char); }
                        else if !same_rank { s.push_str(&(rank_of(m.from) + 1).to_string()); }
                        else { s.push_str(&sq_name(m.from)); }
                    }
                    if cap { s.push('x'); }
                    s.push_str(&sq_name(m.to));
                    s
                }
            }
        };
        let after = self.apply(m);
        if after.in_check(after.turn) { san.push(if after.legal_moves().is_empty() { '#' } else { '+' }); }
        san
    }

    pub fn to_uci(&self, m: &Move) -> String {
        let mut s = sq_name(m.from) + &sq_name(m.to);
        if m.promotion != 0 { s.push(m.promotion.to_ascii_lowercase() as char); }
        s
    }

    pub fn move_from_uci(&self, s: &str) -> Option<Move> {
        if s.len() < 4 || s.len() > 5 || !s.is_ascii() { return None; }
        let from = sq_from_name(&s[0..2])?;
        let mut to = sq_from_name(&s[2..4])?;
        let promo = s.as_bytes().get(4).copied();
        if let Some(pc) = promo { if !b"qrbn".contains(&pc) { return None; } }
        let pc = self.board[from as usize];
        let own_rook = if self.turn == Color::W { b'R' } else { b'r' };
        // "e1h1": castling written as the king taking its own rook
        if !self.chess960 && pc != 0 && type_of(pc) == b'k' && self.board[to as usize] == own_rook && from % 8 == 4 && matches!(to % 8, 0 | 7) && to / 8 == from / 8 {
            to = if to > from { from + 2 } else { from - 2 };
        }
        // "e1g1" in a Chess960 game whose king starts on e1: no step of the king, so castling
        if self.chess960 && pc != 0 && type_of(pc) == b'k' && self.board[to as usize] != own_rook && to.abs_diff(from) == 2 && to / 8 == from / 8 {
            return self.legal_moves().into_iter().find(|m| m.from == from && (m.flag == Flag::CastleK && to % 8 == 6 || m.flag == Flag::CastleQ && to % 8 == 2));
        }
        self.legal_moves().into_iter().find(|m| m.from == from && m.to == to && if m.promotion != 0 { m.promotion.to_ascii_lowercase() == promo.unwrap_or(b'q') } else { promo.is_none() })
    }

    pub fn move_from_san(&self, input: &str) -> Option<Move> {
        let mut s = input.trim().trim_end_matches(['+', '#', '!', '?']).to_string();
        // a leading "12." or "12..."
        if let Some(i) = s.find(|c: char| !c.is_ascii_digit()) {
            if i > 0 && s[i..].starts_with('.') { s = s[i..].trim_start_matches('.').to_string(); }
        }
        let s = s.replace('0', "O");
        if s.is_empty() { return None; }
        let legal = self.legal_moves();
        if s == "O-O" || s == "O-O-O" {
            let f = if s == "O-O" { Flag::CastleK } else { Flag::CastleQ };
            return legal.into_iter().find(|m| m.flag == f);
        }
        let s = ["e.p.", "e.p", "ep"].iter().find_map(|w| s.strip_suffix(w)).unwrap_or(&s).to_string();
        // reads ^([NBRQK])?([a-h])?([1-8])?x?-?([a-h][1-8])=?([NBRQnbrq])?$
        let b = s.as_bytes();
        let mut i = 0;
        let mut pt = None;
        if i < b.len() && b"NBRQK".contains(&b[i]) { pt = Some(b[i]); i += 1; }
        // the target square is the last [a-h][1-8] before an optional promotion
        let mut end = b.len();
        let mut promo = None;
        if end > 0 && b"NBRQnbrq".contains(&b[end - 1]) && end >= 3 {
            // a letter at the start is the piece, a letter at the end is the promotion
            promo = Some(b[end - 1]);
            end -= 1;
            if end > 0 && b[end - 1] == b'=' { end -= 1; }
        }
        if end < i + 2 { return None; }
        let to_s = std::str::from_utf8(&b[end - 2..end]).ok()?;
        let to_sq = sq_from_name(to_s)?;
        let mut mid = &b[i..end - 2];
        if let Some(&x) = mid.last() { if x == b'-' { mid = &mid[..mid.len() - 1]; } }
        if let Some(&x) = mid.last() { if x == b'x' { mid = &mid[..mid.len() - 1]; } }
        let mut ff = None;
        let mut fr = None;
        let mut j = 0;
        if j < mid.len() && (b'a'..=b'h').contains(&mid[j]) { ff = Some(mid[j]); j += 1; }
        if j < mid.len() && (b'1'..=b'8').contains(&mid[j]) { fr = Some(mid[j]); j += 1; }
        if j != mid.len() { return None; }
        let want = pt.map(|x| x.to_ascii_lowercase()).unwrap_or(b'p');
        let cands: Vec<Move> = legal.into_iter().filter(|m| {
            if m.to != to_sq || type_of(m.piece) != want { return false; }
            if let Some(f) = ff { if FILES[file_of(m.from) as usize] != f { return false; } }
            if let Some(r) = fr { if rank_of(m.from) + b'1' != r { return false; } }
            if m.promotion != 0 { promo.map(|p| p.to_ascii_lowercase() == m.promotion.to_ascii_lowercase()).unwrap_or(false) } else { promo.is_none() }
        }).collect();
        if cands.len() == 1 { return Some(cands[0]); }
        // both squares, as in UCI ("g1f3", "e1g1")
        if pt.is_none() && ff.is_some() && fr.is_some() { return self.move_from_uci(&s); }
        None
    }
}

#[cfg(test)]
pub fn perft(pos: &Position, depth: u32) -> u64 {
    if depth == 0 { return 1; }
    let moves = pos.legal_moves();
    if depth == 1 { return moves.len() as u64; }
    moves.iter().map(|m| perft(&pos.apply(m), depth - 1)).sum()
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn perft_known() {
        let cases = [
            (START_FEN, 4, 197281u64),
            ("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 3, 97862),
            ("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 4, 43238),
            ("r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 3, 9467),
            ("rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 3, 62379),
        ];
        for (fen, d, n) in cases { assert_eq!(perft(&Position::from_fen(fen, false).unwrap(), d), n, "{fen}"); }
    }
    #[test]
    fn impossible_en_passant_square_is_dropped() {
        // on the wrong rank with the king on it, and on the right rank without a pawn to take
        for fen in ["8/8/8/8/3Pk3/8/8/K7 w - e5 0 1", "4k3/8/8/3P4/8/8/8/4K3 w - e6 0 1", "4k3/8/8/8/3p4/8/8/4K3 b - e3 0 1"] {
            assert!(Position::from_fen(fen, false).unwrap().legal_moves().iter().all(|m| m.flag != Flag::EnPassant), "{fen}");
        }
        for fen in ["4k3/8/8/3Pp3/8/8/8/4K3 w - e6 0 1", "4k3/8/8/8/3pP3/8/8/4K3 b - e3 0 1"] {
            assert!(Position::from_fen(fen, false).unwrap().legal_moves().iter().any(|m| m.flag == Flag::EnPassant), "{fen}");
        }
    }
    #[test]
    fn san_roundtrip() {
        let p = Position::start();
        let m = p.move_from_san("Nf3").unwrap();
        assert_eq!(p.to_san(&m), "Nf3");
        assert!(p.move_from_san("e4").is_some());
        assert!(p.move_from_san("1.e4").is_some());
        let q = Position::from_fen("4k3/P7/8/8/8/8/8/4K3 w - - 0 1", false).unwrap();
        let m = q.move_from_san("a8=Q+").unwrap();
        assert_eq!(q.to_san(&m), "a8=Q+");
        assert_eq!(Position::start().to_fen(), START_FEN);
    }
    #[test]
    fn chess960_castle() {
        let p = Position::from_fen("bqnbrkrn/pppppppp/8/8/8/8/PPPPPPPP/BQNBRKRN w GEge - 0 1", false).unwrap();
        assert!(p.chess960);
        assert!(p.castling.iter().all(|&c| c));
        assert_eq!(perft(&p, 4), 197094); // known perft values
        let q = Position::from_fen("2r1kr2/8/8/8/8/8/8/1R2K1R1 w GBfc - 0 1", false).unwrap();
        assert_eq!(perft(&q, 4), 264663);
    }
    #[test]
    fn castling_names_in_chess960() {
        let p = Position::from_fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", true).unwrap();
        assert_eq!(p.move_from_uci("e1g1").map(|m| m.flag), Some(Flag::CastleK));
        assert_eq!(p.move_from_uci("e1c1").map(|m| m.flag), Some(Flag::CastleQ));
        assert_eq!(p.move_from_uci("e1h1").map(|m| m.flag), Some(Flag::CastleK));
        assert!(p.move_from_uci("e1f1").is_some_and(|m| m.flag != Flag::CastleK));
        // a step onto the own rook elsewhere is no castling, but no move
        let r = Position::from_fen("1k6/8/8/8/8/8/4R3/R3K2R w KQ - 0 1", false).unwrap();
        assert!(r.move_from_uci("e1e2").is_none());
        assert_eq!(r.move_from_uci("e1a1").map(|m| m.flag), Some(Flag::CastleQ));
        assert!(Position::from_fen("4k3/8/8/8/8/8/8/RK6 w - - 0 1", false).unwrap().move_from_uci("b1a1").is_none());
        let q = Position::from_fen("r4k1r/pppppppp/8/8/8/8/PPPPPPPP/R4K1R w KQkq - 0 1", false).unwrap();
        assert!(q.move_from_uci("f1g1").is_some_and(|m| m.flag != Flag::CastleK));
        assert_eq!(q.move_from_uci("f1h1").map(|m| m.flag), Some(Flag::CastleK));
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Reads and writes PGN. Broken input never causes a crash; a game that cannot be read is skipped and the reason
//! reported.

use super::game::{Answer, Eval, Game, Node, NodeId, Quiz, Shape, ShapeColor, CRITICAL};
use super::position::{Position, START_FEN};

const MAX_GAME_CHARS: usize = 2_000_000;

fn symbol_nag(s: &str) -> Option<u8> {
    Some(match s { "!" => 1, "?" => 2, "!!" => 3, "??" => 4, "!?" => 5, "?!" => 6, _ => return None })
}

/// Words that some programs and older files write between the moves
enum Extra { Nag(u8), Nothing }
fn extra_word(s: &str) -> Option<Extra> {
    Some(match s {
        "=" | "==" => Extra::Nag(10), "∞" => Extra::Nag(13), "+=" | "⩲" => Extra::Nag(14), "=+" | "⩱" => Extra::Nag(15),
        "+/-" | "±" => Extra::Nag(16), "-/+" | "∓" => Extra::Nag(17), "+-" | "+−" => Extra::Nag(18), "-+" | "−+" => Extra::Nag(19), "N" => Extra::Nag(146),
        "ep" | "e.p." | "e.p" | "+" | "#" | "++" | "D" => Extra::Nothing,
        _ => return None,
    })
}

#[derive(Clone, Debug, Default)]
pub struct GameIndex {
    pub start: usize,
    pub end: usize,
    pub headers: Vec<(String, String)>,
}

/// Reads `[Key "Value"]` at the start of `t`, after optional spaces. Returns (key, value). A tag without its closing
/// quote or bracket, or with a quote inside the value, gives what can be read.
fn parse_header_line(t: &str) -> Option<(String, String)> {
    let b = t.strip_prefix('[')?.trim_start();
    let kend = b.find(|c: char| !(c.is_ascii_alphanumeric() || c == '_'))?;
    if kend == 0 { return None; }
    let key = &b[..kend];
    let rest = b[kend..].trim_start();
    if rest.len() == b[kend..].len() { return None; } // there must be a space after the key
    let rest = rest.strip_prefix('"')?;
    let end = value_end(rest);
    let mut val = String::new();
    let mut chars = rest[..end].chars();
    while let Some(c) = chars.next() {
        if c != '\\' { val.push(c); continue; }
        match chars.next() { Some(c) if c == '"' || c == '\\' => val.push(c), Some(c) => { val.push('\\'); val.push(c); } None => val.push('\\') }
    }
    Some((key.to_string(), if rest[end..].starts_with('"') { val } else { val.trim_end().to_string() }))
}

/// Where the value of a tag ends in `s`, the text after its opening quote: at the quote before a `]`, else at the
/// `]`, else at the last quote or the end of the line.
fn value_end(s: &str) -> usize {
    let line = &s[..s.find('\n').unwrap_or(s.len())];
    let quotes = |s: &str| -> Vec<usize> {
        let (mut out, mut esc) = (vec![], false);
        for (i, c) in s.char_indices() { if esc { esc = false; } else if c == '\\' { esc = true; } else if c == '"' { out.push(i); } }
        out
    };
    let closed = |s: &str, q: &[usize]| q.iter().copied().find(|&i| s[i + 1..].trim_start().starts_with(']'));
    let q = quotes(line);
    // `[White "A" [Black "B"]`: the quote that a new tag follows is the last one of this tag
    if let Some(&i) = q.iter().find(|&&i| line[i + 1..].trim_start().starts_with('[')) { if closed(line, &q).is_none_or(|c| c > i) { return i; } }
    if let Some(i) = closed(line, &q) { return if line[..i].contains("] [") || line[..i].contains("][") { line.find(']').unwrap_or(i) } else { i }; }
    if let Some(i) = line.find(']') { return i; }
    // a value broken over lines, up to the next tag or the empty line before the moves
    let block = &s[..["\n[", "\n\n", "\n\r\n"].iter().filter_map(|x| s.find(x)).min().unwrap_or(s.len())];
    if let Some(i) = closed(block, &quotes(block)) { return i; }
    q.last().copied().unwrap_or(line.len())
}

/// Splits a large file into games without reading the moves: returns the text range and the headers of each game
pub fn index_pgn(text: &str) -> Vec<GameIndex> {
    let mut games = vec![];
    let n = text.len();
    // ChessBase and Windows editors put a byte-order mark in front of the first tag
    let mut i = if text.starts_with('\u{feff}') { 3 } else { 0 };
    let mut cur: Option<GameIndex> = None;
    let mut in_moves = false;
    let mut depth_brace = false;
    while i < n {
        let j = text[i..].find('\n').map(|x| x + i).unwrap_or(n);
        let line = text[i..j].strip_suffix('\r').unwrap_or(&text[i..j]);
        // a line that starts with '%' is not part of the game
        if !depth_brace && line.starts_with('%') { i = j + 1; continue; }
        let t = line.trim_start();
        if !depth_brace && t.starts_with('[') && (in_moves || cur.is_none()) {
            if let Some(mut c) = cur.take() { c.end = i; games.push(c); }
            cur = Some(GameIndex { start: i, end: n, headers: vec![] });
            in_moves = false;
        }
        if cur.is_some() && !depth_brace && t.starts_with('[') {
            if !in_moves { if let Some(h) = parse_header_line(t) { cur.as_mut().unwrap().headers.push(h); } }
        } else if cur.is_some() && !in_moves && !depth_brace && t.trim_end().ends_with("\"]") && !t.contains('{') {
            // the rest of a tag whose value goes over the end of the line
        } else if !t.is_empty() && cur.is_some() {
            if !depth_brace { in_moves = true; }
            for ch in line.chars() {
                match ch {
                    '{' => depth_brace = true,
                    '}' => depth_brace = false,
                    ';' if !depth_brace => break, // a comment to the end of the line: a "{" inside it does not count
                    _ => {}
                }
            }
        } else if !t.is_empty() && cur.is_none() {
            cur = Some(GameIndex { start: i, end: n, headers: vec![] });
            in_moves = true;
        }
        i = j + 1;
    }
    if let Some(mut c) = cur { c.end = n; games.push(c); }
    games
}

/// The number of games in `text`, or 0 if none has a tag or a first move that can be played: any other text would be
/// read as one empty game.
pub fn count_games(text: &str) -> usize {
    let all = index_pgn(text);
    let real = all.iter().any(|g| !g.headers.is_empty() || parse_game(&text[g.start..g.end]).is_ok_and(|x| !x.node(x.root).children.is_empty()));
    if real { all.len() } else { 0 }
}

/// The length of the tag at the start of `s`. A tag that is not closed ends with its value, so that the moves after it
/// are still read.
fn tag_len(s: &str) -> usize {
    let line = s.find('\n').unwrap_or(s.len());
    let Some(q) = s[..line].find('"').filter(|&q| !s[..q].contains(']')) else { return s[..line].find(']').map_or(line, |x| x + 1) };
    let mut at = q + 1 + value_end(&s[q + 1..]);
    if s[at..].starts_with('"') { at += 1; }
    let rest = s[at..].trim_start();
    if rest.starts_with(']') { s.len() - rest.len() + 1 } else { at }
}

#[derive(Debug, Clone, PartialEq)]
enum Tok { Comment(String), Open, Close, Header(String, String), Nag(u32), Result(String), Move(String), Null }

/// The piece letters K Q R B N in place of figurines. A pawn has no letter.
fn from_figurines(w: &str) -> String {
    w.chars().filter_map(|c| match c {
        '♔' | '♚' => Some('K'), '♕' | '♛' => Some('Q'), '♖' | '♜' => Some('R'), '♗' | '♝' => Some('B'), '♘' | '♞' => Some('N'),
        '♙' | '♟' | '\u{fe0e}' | '\u{fe0f}' => None,
        c => Some(c),
    }).collect()
}

/// A move with the German letters K D T L S in English ("Sf3", "exd8=D+"). None when it has an English letter that
/// German does not use, so the two are never mixed in one game.
fn from_german(san: &str) -> Option<String> {
    san.chars().map(|c| match c { 'D' => Some('Q'), 'T' => Some('R'), 'L' => Some('B'), 'S' => Some('N'), 'Q' | 'R' | 'B' | 'N' => None, c => Some(c) }).collect()
}
fn has_german(san: &str) -> bool { san.contains(['D', 'T', 'L', 'S']) }

fn collapse_ws(s: &str) -> String { s.split_whitespace().collect::<Vec<_>>().join(" ") }

/// A comment as rsBase keeps it: no spaces at the ends of its lines, single spaces between words, and its line breaks
pub fn clean_comment(s: &str) -> String {
    s.replace("\r\n", "\n").replace('\r', "\n").split('\n').map(collapse_ws).collect::<Vec<_>>().join("\n").trim().to_string()
}

/// The text between the braces of a file. Most programs break the lines of a file anywhere, so a line end alone is a
/// space. Empty lines are the line breaks of the comment: n of them stand for n breaks (see comment_text).
fn read_comment(s: &str) -> String {
    let s = clean_comment(s);
    if !s.contains('\n') { return s; }
    let (mut out, mut breaks) = (String::new(), 0usize);
    for line in s.split('\n') {
        if !out.is_empty() { if line.is_empty() { breaks += 1; continue; } if breaks == 0 { out.push(' '); } else { out.push_str(&"\n".repeat(breaks)); } }
        breaks = 0;
        out.push_str(line);
    }
    out
}

/// The command in front of a comment that belongs to the main-line move after it. PGN has no sign of its own for
/// that: a comment there counts as one on the move before.
const PRE: &str = "[%pre]";

fn tokenize(s: &str) -> Vec<Tok> {
    let mut toks = vec![];
    let b = s.as_bytes();
    let n = b.len();
    let mut i = 0;
    while i < n {
        let c = b[i];
        match c {
            b' ' | b'\t' | b'\n' | b'\r' => { i += 1; }
            b'{' => {
                let end = s[i + 1..].find('}').map(|x| x + i + 1).unwrap_or(n);
                toks.push(Tok::Comment(read_comment(&s[i + 1..end])));
                i = end + 1;
            }
            b';' => {
                let end = s[i..].find('\n').map(|x| x + i).unwrap_or(n);
                toks.push(Tok::Comment(collapse_ws(&s[i + 1..end]).replace('}', ")")));
                i = end;
            }
            b'%' if i == 0 || b[i - 1] == b'\n' => { i = s[i..].find('\n').map(|x| x + i).unwrap_or(n); }
            b'(' => { toks.push(Tok::Open); i += 1; }
            b')' => { toks.push(Tok::Close); i += 1; }
            b'[' => {
                let end = i + tag_len(&s[i..]).max(1);
                if let Some((k, v)) = parse_header_line(&s[i..end]) { toks.push(Tok::Header(k, v)); }
                i = end;
            }
            b'$' => {
                let mut j = i + 1;
                while j < n && b[j].is_ascii_digit() { j += 1; }
                toks.push(Tok::Nag(s[i + 1..j].parse().unwrap_or(0)));
                i = j;
            }
            _ => {
                let mut j = i;
                while j < n && !b" \t\n\r{}();[$".contains(&b[j]) { j += 1; }
                if j == i { i += 1; continue; }
                // advance to the next UTF-8 character boundary
                while j < n && !s.is_char_boundary(j) { j += 1; }
                let w = &s[i..j];
                i = j;
                let figurines;
                let w = if w.is_ascii() { w } else { figurines = from_figurines(w); figurines.as_str() };
                if matches!(w, "1-0" | "0-1" | "1/2-1/2" | "*") { toks.push(Tok::Result(w.to_string())); continue; }
                // "12." "12..." "12.e4"
                let digits = w.bytes().take_while(|c| c.is_ascii_digit()).count();
                let dots = |c| c == '.' || c == '…';   // they also stand alone: "2. ... Nc6"
                let rest = if w[digits..].starts_with(dots) { w[digits..].trim_start_matches(dots) } else { w };
                if w == "0000" { toks.push(Tok::Null); continue; }
                if rest.is_empty() || rest.bytes().all(|c| c.is_ascii_digit()) { continue; }
                let sym_len = rest.bytes().rev().take_while(|c| *c == b'!' || *c == b'?').count();
                if sym_len >= 1 && sym_len <= 2 && sym_len < rest.len() {
                    let (mv, sym) = rest.split_at(rest.len() - sym_len);
                    toks.push(Tok::Move(mv.to_string()));
                    toks.push(Tok::Nag(symbol_nag(sym).unwrap_or(0) as u32));
                } else if let Some(nag) = symbol_nag(rest) {
                    toks.push(Tok::Nag(nag as u32));
                } else if let Some(x) = extra_word(rest) {
                    if let Extra::Nag(nag) = x { toks.push(Tok::Nag(nag as u32)); }
                } else if rest == "--" || rest == "Z0" {
                    toks.push(Tok::Null);
                } else if sym_len > 2 && sym_len < rest.len() {
                    // "e4!!?" and the like: the move, followed by up to two symbols
                    let (mv, sym) = rest.split_at(rest.len() - 2);
                    toks.push(Tok::Move(mv.to_string()));
                    toks.push(Tok::Nag(symbol_nag(sym).unwrap_or(0) as u32));
                } else {
                    toks.push(Tok::Move(rest.to_string()));
                }
            }
        }
    }
    toks
}

/// The moves of the main line as they are written, up to the first null move. Comments and variations are left out and
/// no move is checked, so this is much faster than parse_game.
pub fn mainline_sans(text: &str) -> Vec<String> {
    let (mut out, mut depth) = (vec![], 0usize);
    for tok in tokenize(text) {
        match tok {
            Tok::Open => depth += 1,
            Tok::Close => depth = depth.saturating_sub(1),
            Tok::Move(m) if depth == 0 => out.push(m),
            Tok::Null | Tok::Result(_) if depth == 0 => break,
            _ => {}
        }
    }
    if out.iter().any(|m| has_german(m)) { if let Some(g) = out.iter().map(|m| from_german(m)).collect::<Option<Vec<_>>>() { return g; } }
    out
}

/// "[%clk 1:59:58]" -> "1:59:58", "0:04:07.3" -> "4:07"
pub fn clock_text(c: &str) -> String {
    let mut it = c.split(':');
    let (Some(h), Some(m), Some(s)) = (it.next(), it.next(), it.next()) else { return String::new() };
    let s2: String = s.chars().take_while(|x| x.is_ascii_digit()).collect();
    if h.is_empty() || !h.bytes().all(|x| x.is_ascii_digit()) || m.is_empty() || m.len() > 2 || !m.bytes().all(|x| x.is_ascii_digit()) || s2.is_empty() || s2.len() > 2 { return String::new(); }
    let hh: u32 = h.parse().unwrap_or(0);
    let mm: u32 = m.parse().unwrap_or(0);
    let ss = format!("{:0>2}", s2);
    if hh > 0 { format!("{hh}:{mm:02}:{ss}") } else { format!("{mm}:{ss}") }
}

/// the longest question, hint or feedback
pub const QUIZ_TEXT_MAX: usize = 500;
pub fn clean_quiz_text(t: &str) -> String {
    let s: String = t.chars().map(|c| if "[]{}".contains(c) || (c as u32) < 0x20 || c as u32 == 0x7f { ' ' } else { c }).collect();
    collapse_ws(&s).chars().take(QUIZ_TEXT_MAX).collect::<String>().trim_end().to_string()
}
/// `[%quiz points seconds text]`, then `[%hint text]` for each hint and `[%answer move points text]` for each answer
/// that has points or a text of its own. Versions before 2.15 keep the last two in the file without using them.
pub fn quiz_token(q: &Quiz) -> String {
    let mut out = format!("[%quiz {} {} {}]", q.points, q.seconds, clean_quiz_text(&q.text)).replace(" ]", "]");
    for h in q.hints.iter().map(|h| clean_quiz_text(h)).filter(|h| !h.is_empty()) { out.push_str(&format!(" [%hint {h}]")); }
    for a in &q.answers { out.push_str(&format!(" [%answer {} {} {}]", a.san, a.points, clean_quiz_text(&a.text)).replace(" ]", "]")); }
    out
}

fn critical_token(n: &Node) -> String { (n.critical as usize).checked_sub(1).and_then(|i| CRITICAL.get(i)).map_or(String::new(), |c| format!("[%crit {}]", c.0)) }

/// All `[%name args]` commands in a comment
fn commands(text: &str) -> Vec<(String, String)> {
    let mut out = vec![];
    let mut i = 0;
    while let Some(p) = text[i..].find("[%") {
        let s = i + p + 2;
        let Some(e) = text[s..].find(']') else { break };
        let body = &text[s..s + e];
        let name: String = body.chars().take_while(|c| c.is_ascii_alphanumeric() || *c == '_').collect();
        out.push((name.clone(), collapse_ws(&body[name.len()..])));
        i = s + e + 1;
    }
    out
}

fn remove_commands(text: &str) -> String {
    let mut out = String::new();
    let mut i = 0;
    while let Some(p) = text[i..].find("[%") {
        out.push_str(&text[i..i + p]);
        match text[i + p..].find(']') { Some(e) => i = i + p + e + 1, None => { out.push_str(&text[i + p..]); i = text.len(); break; } }
    }
    out.push_str(&text[i..]);
    clean_comment(&out)
}

/// What ChessBase writes into comments about the game as a whole, collected while the moves are read.
#[derive(Default)]
struct GameWide {
    /// `[%evp first,last,v,v,...]`: the engine's evaluation after every ply from `first` on, in centipawns for White
    evp: Option<(usize, Vec<i32>)>,
    /// `[%mdl bits]`: the medals set on moves, all of them together
    medals: u32,
}

/// ChessBase's sixteen medals by bit, under rsBase's names (the same table as MEDAL_OF_BIT in the engine's
/// cbimport.cpp)
const CB_MEDALS: [&str; 16] = ["best", "tournament", "opening", "novelty", "strategy", "strategy", "tactics", "attack", "defence", "sacrifice", "material", "pieceplay", "endgame", "blunder", "blunder", "user"];

fn parse_evp(args: &str) -> Option<(usize, Vec<i32>)> {
    let nums: Vec<i32> = args.split(',').map(|x| x.trim().parse::<i32>()).collect::<Result<_, _>>().ok()?;
    if nums.len() < 3 || nums[0] < 0 || nums[1] < nums[0] { return None; }
    Some((nums[0] as usize, nums[2..].to_vec()))
}

/// The fields of `[%tqu ...]`: quoted texts and bare words, separated by commas.
fn tqu_fields(args: &str) -> Vec<String> {
    let mut out = vec![];
    let ch: Vec<char> = args.chars().collect();
    let mut i = 0;
    while i < ch.len() {
        while i < ch.len() && ch[i] == ' ' { i += 1; }
        let mut f = String::new();
        if i < ch.len() && ch[i] == '"' {
            i += 1;
            // a quote ends the text when a comma or the end follows it
            while i < ch.len() {
                if ch[i] == '"' { let mut j = i + 1; while j < ch.len() && ch[j] == ' ' { j += 1; } if j >= ch.len() || ch[j] == ',' { break; } }
                f.push(ch[i]);
                i += 1;
            }
            i += 1;
        } else {
            while i < ch.len() && ch[i] != ',' { f.push(ch[i]); i += 1; }
            f = f.trim().to_string();
        }
        out.push(f);
        while i < ch.len() && ch[i] != ',' { i += 1; }
        i += 1;
    }
    out
}

/// A ChessBase training question: `"question","help","help",move,"feedback",points` and then move, feedback and
/// points again for every further answer. ChessBase does not publish the layout; this is the one its own articles
/// carry in their games. A language code such as "En" may stand in front of it. The question takes the points of the
/// first answer. An answer that cannot be played in `pos` is left out. Returns None for anything that does not fit,
/// so that the command is kept as it is.
fn parse_tqu(args: &str, pos: &Position) -> Option<Quiz> {
    let mut f = tqu_fields(args);
    if f.len() >= 7 && f.len() % 3 == 1 && (2..=3).contains(&f[0].len()) && f[0].chars().all(|c| c.is_ascii_alphabetic()) { f.remove(0); }
    if f.is_empty() || (f.len() > 1 && f.len() < 6) || (f.len() >= 6 && (f.len() - 3) % 3 != 0) { return None; }
    let mut points = 1;
    if f.len() >= 6 {
        let mv = &f[3];
        let looks_like_move = (2..=7).contains(&mv.len()) && mv.starts_with(|c: char| "KQRBNOabcdefgh".contains(c)) && mv.chars().all(|c| c.is_ascii_alphanumeric() || "-+#=x".contains(c));
        if !looks_like_move { return None; }
        points = f[5].trim().parse::<i64>().ok()?.clamp(1, 10) as u32;
    }
    let text = clean_quiz_text(&f[0]);
    if text.is_empty() && f.len() < 6 { return None; }
    let hints = f.iter().skip(1).take(2).map(|h| clean_quiz_text(h)).filter(|h| !h.is_empty()).collect();
    let mut answers: Vec<Answer> = vec![];
    for a in f.get(3..).unwrap_or_default().chunks_exact(3) {
        if let Some(x) = answer(pos, &a[0], a[2].trim().parse().unwrap_or(0), &a[1]) { if !answers.iter().any(|o| o.uci == x.uci) { answers.push(x); } }
    }
    Some(Quiz { points, seconds: 0, text, hints, answers })
}

/// An answer to a training question, given as "Nf3" or "g1f3"
fn answer(pos: &Position, mv: &str, points: i64, text: &str) -> Option<Answer> {
    let m = pos.move_from_san(mv).or_else(|| pos.move_from_uci(mv))?;
    Some(Answer { san: pos.to_san(&m), uci: pos.to_uci(&m), points: points.clamp(0, 10) as u32, text: clean_quiz_text(text) })
}

/// Removes commands such as [%eval ...] and [%clk ...] from a comment and stores them on the node.
fn extract_commands(game: &mut Game, id: NodeId, text: &str, wide: &mut GameWide) -> String {
    for (name, args) in commands(text) {
        // a command rsBase does not use, or cannot read, stays in the file as it is
        let keep = |game: &mut Game| {
            let raw = if args.is_empty() { format!("[%{name}]") } else { format!("[%{name} {args}]") };
            let n = game.node_mut(id);
            if !name.is_empty() && !n.other.contains(&raw) { n.other.push(raw); }
        };
        match name.as_str() {
            "evp" => match parse_evp(&args) { Some(v) if wide.evp.is_none() => wide.evp = Some(v), Some(_) => {}, None => keep(game) },
            "mdl" => match args.parse::<u32>() { Ok(v) if v < 65536 => wide.medals |= v, _ => keep(game) },
            "tqu" => match parse_tqu(&args, &game.node(id).pos) { Some(q) => { if game.node(id).quiz.is_none() { game.node_mut(id).quiz = Some(q); } }, None => keep(game) },
            "eval" => {
                // "0.30", "#-3", and with the depth after a comma as python-chess writes it: "0.30,20"
                let v = args.split_whitespace().next().unwrap_or("");
                let (v, depth) = v.split_once(',').map_or((v, 0), |(a, d)| (a, d.parse().unwrap_or(0)));
                if game.node(id).eval.is_some() { continue; }
                let ev = match v.strip_prefix('#') { Some(m) => m.parse().ok().map(Eval::Mate), None => v.parse::<f64>().ok().filter(|x| x.is_finite()).map(|x| Eval::Cp((x * 100.0).round() as i32)) };
                match ev { Some(e) => game.node_mut(id).eval = Some((e, depth)), None => keep(game) }
            }
            "clk" => {
                if game.node(id).clock.is_empty() && !args.is_empty() && args.chars().all(|c| c.is_ascii_digit() || c == ':' || c == '.') { game.node_mut(id).clock = args.clone(); } else if game.node(id).clock.is_empty() { keep(game); }
            }
            "crit" => match CRITICAL.iter().position(|c| c.0 == args) { Some(i) => game.node_mut(id).critical = i as u8 + 1, None => keep(game) },
            "quiz" => {
                let mut it = args.splitn(3, char::is_whitespace);
                let p = it.next().and_then(|x| if x.len() <= 3 { x.parse::<f64>().ok() } else { None });
                let s = it.next().and_then(|x| if x.len() <= 5 { x.parse::<f64>().ok() } else { None });
                if let (Some(p), Some(s)) = (p, s) {
                    if game.node(id).quiz.is_none() {
                        game.node_mut(id).quiz = Some(Quiz { points: (p.round() as i64).clamp(1, 10) as u32, seconds: (s.round() as i64).clamp(0, 3600) as u32, text: clean_quiz_text(it.next().unwrap_or("")), hints: vec![], answers: vec![] });
                    }
                }
            }
            // these two belong to the question in front of them
            "hint" => {
                let h = clean_quiz_text(&args);
                match &mut game.node_mut(id).quiz { Some(q) if !h.is_empty() && q.hints.len() < 2 => q.hints.push(h), _ => keep(game) }
            }
            "answer" => {
                let mut it = args.splitn(3, char::is_whitespace);
                let (mv, pts) = (it.next().unwrap_or(""), it.next().and_then(|x| x.parse().ok()));
                let a = pts.and_then(|p| answer(&game.node(id).pos, mv, p, it.next().unwrap_or("")));
                match (&mut game.node_mut(id).quiz, a) { (Some(q), Some(a)) if !q.answers.iter().any(|o| o.uci == a.uci) => q.answers.push(a), _ => keep(game) }
            }
            "cal" | "csl" => {
                for it in args.split(',') {
                    let t = it.trim();
                    let ch: Vec<char> = t.chars().collect();
                    let sq = |f: char, r: char| -> Option<u8> { if ('a'..='h').contains(&f) && ('1'..='8').contains(&r) { Some((f as u8 - b'a') + (r as u8 - b'1') * 8) } else { None } };
                    let shape = if name == "cal" && ch.len() == 5 {
                        ShapeColor::from_letter(ch[0]).and_then(|c| Some(Shape { color: c, from: sq(ch[1], ch[2])?, to: sq(ch[3], ch[4])? }))
                    } else if name == "csl" && ch.len() == 3 {
                        ShapeColor::from_letter(ch[0]).and_then(|c| { let s = sq(ch[1], ch[2])?; Some(Shape { color: c, from: s, to: s }) })
                    } else { None };
                    if let Some(sh) = shape {
                        let n = game.node_mut(id);
                        if !n.shapes.iter().any(|x| x.from == sh.from && x.to == sh.to) { n.shapes.push(sh); }
                    }
                }
            }
            _ => keep(game),
        }
    }
    remove_commands(text)
}

pub fn parse_game(text: &str) -> Result<Game, String> {
    if text.len() > MAX_GAME_CHARS { return Err("Game text is too large".into()); }
    let tokens = tokenize(text.strip_prefix('\u{feff}').unwrap_or(text));
    // German piece letters only when the game cannot be read in English, and only when it then reads from start to end
    let german = tokens.iter().any(|t| matches!(t, Tok::Move(m) if has_german(m))).then(|| tokens.iter().map(|t| match t { Tok::Move(m) => from_german(m).map(Tok::Move), t => Some(t.clone()) }).collect::<Option<Vec<_>>>()).flatten();
    let game = read_game(tokens)?;
    if game.warnings > 0 { if let Some(g) = german.and_then(|t| read_game(t).ok()).filter(|g| g.warnings == 0) { return Ok(g); } }
    Ok(game)
}

fn read_game(tokens: Vec<Tok>) -> Result<Game, String> {
    let mut wide = GameWide::default();
    let headers: Vec<(String, String)> = tokens.iter().filter_map(|t| if let Tok::Header(k, v) = t { Some((k.clone(), v.clone())) } else { None }).collect();
    let fen = headers.iter().find(|(k, _)| k == "FEN").map(|(_, v)| v.as_str());
    let variant = headers.iter().find(|(k, _)| k == "Variant").map(|(_, v)| v.to_lowercase());
    let chess960 = variant.map(|v| v.contains("960") || v.contains("fischer")).unwrap_or(false);
    let mut game = Game::new(fen.unwrap_or(START_FEN), chess960)?;
    for (k, v) in &headers { game.set_header(k, v); }

    let mut stack: Vec<(NodeId, NodeId)> = vec![];
    let root = game.root;
    let mut parent = root;
    let mut last = root;
    let mut pending_pre = String::new();
    // the text of a comment marked with PRE, until its move comes
    let mut marked = String::new();
    let join = |to: &mut String, v: String| { if to.is_empty() { *to = v; } else if !v.is_empty() { to.push(' '); to.push_str(&v); } };
    let mut warnings = 0;
    let mut at_var_start = false;
    let mut skip_depth = 0;

    for tk in tokens {
        if skip_depth > 0 {
            match tk {
                Tok::Open => skip_depth += 1,
                Tok::Close => skip_depth -= 1,
                _ => {}
            }
            if skip_depth > 0 { continue; }
        }
        if !marked.is_empty() {
            match tk {
                Tok::Move(_) | Tok::Null => join(&mut pending_pre, std::mem::take(&mut marked)),
                // no move follows, so the text stays with the move before
                Tok::Open | Tok::Close | Tok::Result(_) => join(&mut game.node_mut(last).comment, std::mem::take(&mut marked)),
                _ => {}
            }
        }
        match tk {
            Tok::Move(san) => {
                match game.play_san(&san, last) {
                    None => { warnings += 1; if !stack.is_empty() { skip_depth = 1; } else { break; } }
                    Some(node) => {
                        if !pending_pre.is_empty() { game.node_mut(node).pre_comment = std::mem::take(&mut pending_pre); }
                        parent = last; last = node; at_var_start = false;
                    }
                }
            }
            Tok::Null => {
                match game.play_null(last) {
                    // a null move in check is impossible: the line stops there, as for an illegal move
                    None => { warnings += 1; if !stack.is_empty() { skip_depth = 1; } else { break; } }
                    Some(node) => {
                        if !pending_pre.is_empty() { game.node_mut(node).pre_comment = std::mem::take(&mut pending_pre); }
                        parent = last; last = node; at_var_start = false;
                    }
                }
            }
            Tok::Nag(v) => { if last != root && v > 0 && v < 256 && !game.node(last).nags.contains(&(v as u8)) { game.node_mut(last).nags.push(v as u8); } }
            Tok::Comment(v) => {
                let (pre, v) = match v.strip_prefix(PRE) { Some(x) => (true, x), None => (false, v.as_str()) };
                // before the first move of a variation the commands are about the position it starts from, which is `last`
                let c = extract_commands(&mut game, last, v, &mut wide);
                join(if at_var_start { &mut pending_pre } else if pre { &mut marked } else { &mut game.node_mut(last).comment }, c);
            }
            Tok::Open => { stack.push((parent, last)); last = parent; at_var_start = true; }
            Tok::Close => { if let Some((p, l)) = stack.pop() { parent = p; last = l; } at_var_start = false; pending_pre.clear(); }
            // a tag that is no PGN result, such as "1/2", gives way to the result behind the moves
            Tok::Result(r) => { let cur = game.header("Result").unwrap_or(""); if cur.is_empty() || r != "*" && !["1-0", "0-1", "1/2-1/2"].contains(&cur) { game.set_header("Result", &r); } }
            Tok::Header(..) => {}
        }
    }
    if !marked.is_empty() { join(&mut game.node_mut(last).comment, marked); }
    // The evaluation profile counts plies from the first position of the game. A move that has its own [%eval]
    // keeps it. ChessBase writes a mate as a very large number whose scale is not documented; those are left out.
    if let Some((first, values)) = wide.evp {
        for (k, id) in game.mainline().into_iter().enumerate() {
            let Some(&v) = (k + 1).checked_sub(first).and_then(|i| values.get(i)) else { continue };
            if v.abs() < 20_000 && game.node(id).eval.is_none() { game.node_mut(id).eval = Some((Eval::Cp(v), 0)); }
        }
    }
    // Medals become the [Medals] tag rsBase keeps them in. A game that already has the tag is left as it is.
    if wide.medals != 0 && game.header("Medals").is_none() {
        let mut names: Vec<&str> = vec![];
        for (bit, name) in CB_MEDALS.iter().enumerate() { if wide.medals & (1 << bit) != 0 && !names.contains(name) { names.push(name); } }
        if !names.is_empty() { game.set_header("Medals", &names.join(" ")); }
    }
    game.current = game.root;
    game.warnings = warnings;
    Ok(game)
}

pub fn parse_pgn(text: &str) -> (Vec<Game>, Vec<String>) {
    let mut out = vec![];
    let mut errors = vec![];
    for g in index_pgn(text) {
        match parse_game(&text[g.start..g.end]) { Ok(x) => out.push(x), Err(e) => errors.push(e) }
    }
    (out, errors)
}

// ---- writing ----
const STR: [&str; 7] = ["Event", "Site", "Date", "Round", "White", "Black", "Result"];
fn esc(v: &str) -> String { v.replace('\\', "\\\\").replace('"', "\\\"").replace(['\r', '\n'], " ") }
fn esc_comment(c: &str) -> String { c.replace('}', ")") }

/// A comment for the file, with each of its line breaks as an empty line (see read_comment). A line that starts like a
/// tag or with "%" goes on after a space, because programs that split a file at its lines would take it for one.
fn comment_text(c: &str) -> String {
    if !c.contains(['\n', '\r']) { return c.to_string(); }
    let mut out = String::new();
    let c = clean_comment(c);
    let mut breaks = 0;
    for line in c.split('\n') {
        if !out.is_empty() { breaks += 1; }
        if line.is_empty() { continue; }
        if breaks > 0 { if line.starts_with(['[', '%']) { out.push(' '); } else { out.push_str(&"\n".repeat(breaks + 1)); } }
        breaks = 0;
        out.push_str(line);
    }
    out
}

fn shape_tok(shapes: &[Shape]) -> String {
    if shapes.is_empty() { return String::new(); }
    let nm = |q: u8| format!("{}{}", (b'a' + (q & 7)) as char, (q >> 3) + 1);
    let sq: Vec<String> = shapes.iter().filter(|x| x.from == x.to).map(|x| format!("{}{}", x.color.letter(), nm(x.from))).collect();
    let ar: Vec<String> = shapes.iter().filter(|x| x.from != x.to).map(|x| format!("{}{}{}", x.color.letter(), nm(x.from), nm(x.to))).collect();
    let mut parts = vec![];
    if !sq.is_empty() { parts.push(format!("[%csl {}]", sq.join(","))); }
    if !ar.is_empty() { parts.push(format!("[%cal {}]", ar.join(","))); }
    parts.join(" ")
}

fn eval_token(e: Option<(Eval, u32)>) -> String {
    match e { None => String::new(), Some((Eval::Mate(m), _)) => format!("[%eval #{m}]"), Some((Eval::Cp(c), _)) => format!("[%eval {:.2}]", c as f64 / 100.0) }
}

pub fn write_pgn(game: &Game, comments: bool, variations: bool) -> String {
    let mut lines = vec![];
    for k in STR { lines.push(format!("[{} \"{}\"]", k, esc(game.header(k).unwrap_or("?")))); }
    for (k, v) in &game.headers {
        if !STR.contains(&k.as_str()) && !k.is_empty() && k.chars().all(|c| c.is_ascii_alphanumeric() || c == '_') { lines.push(format!("[{} \"{}\"]", k, esc(v))); }
    }
    lines.push(String::new());
    let mut toks: Vec<String> = vec![];
    let root = game.node(game.root);
    if comments && !root.comment.is_empty() { toks.push(format!("{{{}}}", esc_comment(&comment_text(&root.comment)))); }
    if comments && !root.shapes.is_empty() { toks.push(format!("{{{}}}", shape_tok(&root.shapes))); }
    if comments { if let Some(q) = &root.quiz { toks.push(format!("{{{}}}", quiz_token(q))); } }
    if comments && root.critical > 0 { toks.push(format!("{{{}}}", critical_token(root))); }
    if comments && !root.other.is_empty() { toks.push(format!("{{{}}}", esc_comment(&root.other.join(" ")))); }
    // the evaluation before the first move, without which the first move would have no accuracy when the game is read again
    if root.eval.is_some() { toks.push(format!("{{{}}}", eval_token(root.eval))); }
    let start_ply = game.start_ply();

    fn walk(game: &Game, node: NodeId, force_num: bool, start_ply: usize, comments: bool, variations: bool, toks: &mut Vec<String>) {
        let mut n = Some(node);
        let mut force = force_num;
        while let Some(id) = n {
            let x = game.node(id);
            if comments && !x.pre_comment.is_empty() {
                let first = toks.last().is_some_and(|t| t == "(");
                toks.push(format!("{{{}{}}}", if first { "" } else { "[%pre] " }, esc_comment(&comment_text(&x.pre_comment))));
                force = true;
            }
            let ply = start_ply + game.ply(id) - 1;
            let num = ply / 2 + 1;
            let mut s = String::new();
            if ply % 2 == 0 { s = format!("{num}. "); } else if force { s = format!("{num}... "); }
            s.push_str(&x.san);
            // only the first one as a symbol: "!" and "?" side by side would be read as "!?"
            for (i, &g) in x.nags.iter().enumerate() { if i == 0 && g <= 6 { s.push_str(["", "!", "?", "!!", "??", "!?", "?!"][g as usize]); } else if g > 0 { s.push_str(&format!(" ${g}")); } }
            toks.push(s);
            force = false;
            let clk = if comments && !x.clock.is_empty() && x.clock.chars().all(|c| c.is_ascii_digit() || c == ':' || c == '.') { format!("[%clk {}]", x.clock) } else { String::new() };
            let ev = eval_token(x.eval);
            let parts: Vec<String> = [
                if comments { comment_text(&x.comment) } else { String::new() },
                if comments { shape_tok(&x.shapes) } else { String::new() },
                ev, clk,
                if comments { x.quiz.as_ref().map(quiz_token).unwrap_or_default() } else { String::new() },
                if comments { critical_token(x) } else { String::new() },
                if comments { x.other.join(" ") } else { String::new() },
            ].into_iter().filter(|p| !p.is_empty()).collect();
            if !parts.is_empty() { toks.push(format!("{{{}}}", esc_comment(&parts.join(" ")))); force = true; }
            if let Some(p) = x.parent {
                if variations && game.node(p).children[0] == id {
                    for &alt in &game.node(p).children[1..] {
                        toks.push("(".into());
                        walk(game, alt, true, start_ply, comments, variations, toks);
                        toks.push(")".into());
                        force = true;
                    }
                }
            }
            n = x.children.first().copied();
        }
    }
    if let Some(&first) = root.children.first() {
        walk(game, first, root.pos.turn == super::position::Color::B, start_ply, comments, variations, &mut toks);
    }
    toks.push(game.header("Result").filter(|r| ["1-0", "0-1", "1/2-1/2"].contains(r)).unwrap_or("*").to_string());

    let mut line = String::new();
    let mut body = vec![];
    let mut i = 0;
    while i < toks.len() {
        let mut t = toks[i].clone();
        if t == "(" { t = format!("({}", toks.get(i + 1).cloned().unwrap_or_default()); i += 1; }
        if toks.get(i + 1).map(|x| x == ")").unwrap_or(false) {
            t.push(')'); i += 1;
            while toks.get(i + 1).map(|x| x == ")").unwrap_or(false) { t.push(')'); i += 1; }
        }
        if line.chars().count() + t.chars().count() + 1 > 80 && !line.is_empty() { body.push(std::mem::take(&mut line)); line = t; }
        else if line.is_empty() { line = t; } else { line = format!("{line} {t}"); }
        i += 1;
    }
    if !line.is_empty() { body.push(line); }
    format!("{}\n{}\n", lines.join("\n"), body.join("\n"))
}

#[cfg(test)]
mod tests {
    #[test]
    fn a_sign_right_behind_its_move() {
        let g = super::parse_game("1. e4$1 e5!$14 2. Nf3$2 *").unwrap();
        assert_eq!(g.mainline().iter().map(|&n| g.node(n).nags.clone()).collect::<Vec<_>>(), [vec![1], vec![1, 14], vec![2]]);
    }

    #[test]
    fn a_comment_after_an_unreadable_variation_stays_with_its_move() {
        let g = super::parse_game("1. e4 ({bad} 1. Kd5 (1. d4) c5) {good} 1-0").unwrap();
        assert_eq!((g.warnings, g.node(g.mainline()[0]).comment.as_str()), (1, "good"));
    }

    #[test]
    fn a_broken_tag_does_not_lose_the_game() {
        for (tag, want) in [("[Event \"Club night", "Club night"), ("[Event \"Club night]", "Club night"), ("[Event \"Club night\"", "Club night"),
            ("[Event \"The \"big\" open\"]", "The \"big\" open"), ("[Event \"a [b] c\"]", "a [b] c"), ("[Event \"Club\nnight\"]", "Club\nnight"), ("[Event \"a \\\"b\\\" \\\\\"]", "a \"b\" \\")] {
            for nl in ["\n", "\r\n"] {
                let text = format!("{tag}\n[White \"A\"]\n[Black \"B\"]\n\n1. e4 e5 2. Nf3 *\n").replace('\n', nl);
                let (g, e) = parse_pgn(&text);
                assert!(g.len() == 1 && e.is_empty(), "{text}");
                assert_eq!((g[0].header("Event").map(|x| x.replace('\r', "")), g[0].header("White"), g[0].header("Black"), g[0].mainline().len()), (Some(want.to_string()), Some("A"), Some("B"), 3), "{text}");
            }
        }
        // the last tag, and all on one line
        for text in ["[White \"A\"]\n[Black \"B\n\n1. e4 e5 2. Nf3 *", "[White \"A\" [Black \"B\"] 1. e4 e5 2. Nf3 *", "[White \"A] [Black \"B\"] 1. e4 e5 2. Nf3 *", "[White \"A\"]\n[Black \"B\"\n1. e4 e5 2. Nf3 *", "[White \"A\"] [Black \"B\"] 1. e4 {[%clk 1:00:00]} e5 2. Nf3 *"] {
            let g = parse_game(text).unwrap();
            assert_eq!((g.header("White"), g.header("Black"), g.mainline().len()), (Some("A"), Some("B"), 3), "{text}");
        }
        assert_eq!(parse_game("[Event x]\n[White]\n1. e4 e5 *").unwrap().mainline().len(), 2);
    }

    #[test]
    fn german_letters_and_figurines() {
        let sans = |t: &str| { let g = parse_game(t).unwrap(); (g.mainline().iter().map(|&n| g.node(n).san.clone()).collect::<Vec<_>>().join(" "), g.warnings) };
        let want = ("e4 e5 Nf3 Nc6 Bb5 a6 Bxc6 dxc6 O-O Qf6 Re1".to_string(), 0);
        assert_eq!(sans("1. e4 e5 2. Sf3 Sc6 3. Lb5 (3. Lc4 Dh4) a6 4. Lxc6 dxc6 5. 0-0 Df6 6. Te1 *"), want);
        assert_eq!(sans("1.e4 e5 2.♘f3 ♞c6 3.♗b5! a6 4.♗xc6 dxc6 5.O-O ♛f6 6.♖e1 *"), want);
        assert_eq!(sans("1.♙e4 e5 2.♘\u{fe0e}f3 *"), ("e4 e5 Nf3".into(), 0));
        assert_eq!(sans("[FEN \"4k3/P7/8/8/8/8/8/4K3 w - - 0 1\"]\n\n1. a8=D+ Kd7 2. Dd5+ *").0, "a8=Q+ Kd7 Qd5+");
        assert_eq!(sans("[FEN \"4k3/P7/8/8/8/8/8/4K3 w - - 0 1\"]\n\n1. a8♕+ Kd7 *").0, "a8=Q+ Kd7");
        // English with a wrong move, two notations mixed, and German that does not read to the end: as before, up to the move
        assert_eq!(sans("1. e4 e5 2. Nf3 Sc6 3. Bb5 *"), ("e4 e5 Nf3".into(), 1));
        assert_eq!(sans("1. e4 e5 2. Sf3 Sc6 3. Te5 *"), ("e4 e5".into(), 1));
        assert_eq!(mainline_sans("1. e4 e5 2. Sf3 ♞c6 *"), ["e4", "e5", "Sf3", "Nc6"]);
        assert_eq!(mainline_sans("1. e4 e5 2. Sf3 Sc6 *"), ["e4", "e5", "Nf3", "Nc6"]);
    }

    #[test]
    fn words_between_the_moves_do_not_end_the_game() {
        let g = parse_game("1. e4 e5 2. Nf3 +- Nc6 3. Bb5 = a6 (3... Nf6 N 4. O-O) 4. Ba4 N Nf6 5. O-O ± D Be7 6. d4 b5 7. Bb3 d6 *").unwrap();
        assert_eq!((g.mainline().len(), g.warnings), (14, 0));
        let nags = |k: usize| g.node(g.mainline()[k]).nags.clone();
        assert_eq!((nags(2), nags(4), nags(6), nags(8)), (vec![18], vec![10], vec![146], vec![16]));
        for ep in [" e.p.", "e.p.", "ep"] {
            let g = parse_game(&format!("1. e4 a6 2. e5 d5 3. exd6{ep} cxd6 4. Nf3 *")).unwrap();
            assert_eq!((g.mainline().len(), g.warnings), (7, 0));
        }
        assert_eq!(parse_game("1. e4 e5 2. Nf3 +- Nc6 3. Ke4 a6 *").unwrap().warnings, 1);
    }

    #[test]
    fn dots_apart_from_the_number_and_moves_as_squares() {
        let sans = |t: &str| { let g = parse_game(t).unwrap(); (g.mainline().iter().map(|&n| g.node(n).san.clone()).collect::<Vec<_>>().join(" "), g.warnings) };
        for t in ["1. e4 1. ... e5 2. Nf3 2. ... Nc6 *", "1. e4 e5 2. Nf3 ... Nc6 *", "1. e4 e5 2. Nf3 ...Nc6 *", "1. e4 1… e5 2. Nf3 {x} 2…Nc6 *", "1 . e4 e5 2 . Nf3 Nc6 *"] {
            assert_eq!(sans(t), ("e4 e5 Nf3 Nc6".into(), 0), "{t}");
        }
        assert_eq!(sans("1. e2e4 e7e5 2. g1f3 b8c6 3. f1b5 g8f6 4. e1g1 f6e4 *"), ("e4 e5 Nf3 Nc6 Bb5 Nf6 O-O Nxe4".into(), 0));
        assert_eq!(sans("[FEN \"8/P6k/8/8/8/8/8/K7 w - - 0 1\"]\n\n1. a7a8q h7g7 *"), ("a8=Q Kg7".into(), 0));
        assert_eq!(sans("1. e4 0000 2. d4 *"), ("e4 -- d4".into(), 0));
        // a pawn cannot do it, and neither can the knight
        assert_eq!(sans("1. e2e5 *").1 + sans("1. g1g3 *").1, 2);
    }

    #[test]
    fn null_moves_stay_in_the_game() {
        // an annotator's threat line: "--" in a variation and on the main line, and "Z0"
        let text = "[Event \"x\"]\n\n1. e4 e5 2. Nf3 (2. Bc4 -- { threat } 3. Qh5) Nc6 3. -- Nf6 4. Z0 d5 *\n";
        let g = parse_game(text).unwrap();
        assert_eq!(g.warnings, 0);
        let main: Vec<&str> = g.mainline().iter().map(|&n| g.node(n).san.as_str()).collect();
        assert_eq!(main, ["e4", "e5", "Nf3", "Nc6", "--", "Nf6", "--", "d5"]);
        let null = g.mainline()[4];
        assert!(g.node(null).mv.is_none() && g.node(null).uci == "0000" && g.node(null).pos.turn == crate::chess::position::Color::B);
        let out = write_pgn(&g, true, true);
        assert!(out.contains("2. Bc4 -- {threat} 3. Qh5") || out.contains("2. Bc4 -- { threat } 3. Qh5"), "{out}");
        assert!(out.contains("3. -- Nf6 4. -- d5"), "{out}");
        assert_eq!(write_pgn(&parse_game(&out).unwrap(), true, true), out, "written and read again, the game is the same");
        // a null move in check stops the line, like an illegal move
        let g = parse_game("1. e4 f5 2. Qh5+ -- 3. Qxf5 *").unwrap();
        assert_eq!((g.mainline().len(), g.warnings), (3, 1));
        // the engine gets the position after the last null move
        let moves: Vec<String> = ["e2e4", "0000", "d2d4", "0000", "g1f3"].iter().map(|s| s.to_string()).collect();
        let (fen, rest) = crate::engine::after_last_null(crate::chess::position::START_FEN, &moves);
        assert_eq!(fen, "rnbqkbnr/pppppppp/8/8/3PP3/8/PPP2PPP/RNBQKBNR w KQkq - 1 3", "after e4, --, d4, --: White to move");
        assert_eq!(rest, ["g1f3"]);
        let plain = vec!["e2e4".to_string()];
        assert_eq!(crate::engine::after_last_null(crate::chess::position::START_FEN, &plain).1, plain);
    }

    use super::*;

    /// Everything a PGN file keeps of a game. The depth of an evaluation is not written.
    fn same(a: &Game, b: &Game) -> Result<(), String> {
        let tags = |g: &Game| { let mut h = g.headers.clone(); h.sort(); h };
        if tags(a) != tags(b) { return Err(format!("tags {:?} / {:?}", a.headers, b.headers)); }
        if a.start_fen != b.start_fen { return Err("start".into()); }
        let mut todo = vec![(a.root, b.root)];
        while let Some((x, y)) = todo.pop() {
            let of = |g: &Game, n: NodeId| {
                let d = g.node(n);
                let mut shapes: Vec<String> = d.shapes.iter().map(|s| format!("{s:?}")).collect();
                shapes.sort();
                format!("{:?}", (&d.uci, &d.san, &d.comment, &d.pre_comment, &d.nags, d.eval.map(|e| e.0), shapes, &d.clock, (&d.quiz, d.critical), &d.other, d.children.len()))
            };
            if of(a, x) != of(b, y) { return Err(format!("{}\n{}", of(a, x), of(b, y))); }
            todo.extend(a.node(x).children.iter().copied().zip(b.node(y).children.iter().copied()));
        }
        Ok(())
    }
    fn there_and_back(g: &Game) {
        let text = write_pgn(g, true, true);
        assert_eq!(index_pgn(&text).len(), 1, "{text}");
        let again = parse_game(&text).unwrap();
        if let Err(e) = same(g, &again) { panic!("{e}\n{text}"); }
        assert_eq!((again.warnings, write_pgn(&again, true, true)), (0, text));
    }

    #[test]
    fn a_broken_result_tag_does_not_hide_the_result() {
        for (tag, end, want) in [("1/2", "1/2-1/2", "1/2-1/2"), ("", "1-0", "1-0"), ("?", "0-1", "0-1"), ("*", "1-0", "1-0"), ("1-0", "0-1", "1-0"), ("1/2", "*", "1/2")] {
            let g = parse_game(&format!("[Result \"{tag}\"]\n\n1. e4 e5 {end}\n")).unwrap();
            assert_eq!(g.header("Result"), Some(want), "[Result \"{tag}\"] and {end}");
        }
    }

    #[test]
    fn a_game_with_every_annotation_is_the_same_when_it_is_read_again() {
        for (fen, moves) in [(START_FEN, "e2e4 e7e5 g1f3 b8c6 f1b5"), ("4k3/8/8/8/8/8/4p3/R3K3 b Q - 3 40", "e8d7 a1a7 d7c6 a7a6 c6b5")] {
            let mut g = Game::new(fen, false).unwrap();
            g.set_header("Event", "Open [rapid] \"A\" \\ B");
            g.set_header("Annotator", "Me");
            g.set_header("Result", "1-0");
            let mut at = g.root;
            for u in moves.split(' ') { at = g.play_uci(u, at).unwrap(); }
            let ml = g.mainline();
            // a variation in each place, with one inside it, and a null move
            let other = |g: &Game, n: NodeId, k: usize| { let p = g.node(n).pos; let has: Vec<String> = g.node(n).children.iter().map(|&c| g.node(c).uci.clone()).collect(); p.legal_moves().iter().map(|m| p.to_uci(m)).filter(|u| !has.contains(u)).nth(k).unwrap() };
            for n in std::iter::once(g.root).chain(ml[..4].iter().copied()).collect::<Vec<_>>() {
                let u = other(&g, n, 1); let v = g.play_uci(&u, n).unwrap();
                let u = other(&g, v, 0); let w = g.play_uci(&u, v).unwrap();
                let u = other(&g, v, 1); let x = g.play_uci(&u, v).unwrap();
                let u = other(&g, n, 2); g.play_uci(&u, n).unwrap();
                g.play_null(w);
                g.node_mut(x).pre_comment = "Or\nthis".into();
            }
            let q = |sq: &str| crate::chess::position::sq_from_name(sq).unwrap();
            for n in 0..g.nodes.len() {
                let d = g.node_mut(n);
                d.comment = format!("After {n}: one line,\nanother\n\nand (a third) with 1. e4; [brackets] $5 % x");
                d.eval = Some((if n % 3 == 0 { Eval::Mate(-(n as i32) - 1) } else { Eval::Cp(n as i32 * 7 - 40) }, 0));
                d.shapes = vec![Shape { color: ShapeColor::from_letter('R').unwrap(), from: q("d4"), to: q("d4") }, Shape { color: ShapeColor::from_letter('G').unwrap(), from: q("a1"), to: q("h8") }];
                d.quiz = Some(Quiz { points: 3, seconds: 60, text: "What now?".into(), hints: vec!["Look at f7".into(), "A check".into()], answers: vec![] });
                d.other = vec!["[%emt 0:00:12]".into(), "[%xyz]".into()];
                if d.parent.is_none() { continue; }
                d.pre_comment = format!("Before {n}:\n\nlook");
                d.clock = "1:02:03".into();
                d.nags = [vec![1, 2, 14], vec![16, 3], vec![5, 220], vec![146]][n % 4].clone();
            }
            there_and_back(&g);
            // a comment before a move without anything else around it
            for n in 0..g.nodes.len() { let d = g.node_mut(n); d.comment.clear(); d.eval = None; d.shapes.clear(); d.quiz = None; d.critical = 0; d.other.clear(); d.clock.clear(); }
            there_and_back(&g);
        }
    }

    #[test]
    fn randomly_built_games_are_the_same_when_they_are_read_again() {
        let mut seed = 0x2545_F491_4F6C_DD1Du64;
        let mut r = move |n: usize| { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; (seed >> 20) as usize % n };
        let words = ["good", "1.", "e4", "(", ")", "\n", "\n", ";", "$3", "!?", "[x]", "%", "1-0", "é♘", "\"", "*", "--", "\\", "[Event \"x\"]", "\n[", "\n%"];
        for round in 0..300 {
            let fen = [START_FEN, "r3k2r/pppq1ppp/8/8/8/8/PPPQ1PPP/R3K2R b KQkq - 0 12", "4k3/P6P/8/8/8/8/p6p/4K3 w - - 0 1"][round % 3];
            let mut g = Game::new(fen, false).unwrap();
            for _ in 0..r(40) {
                let at = if r(3) == 0 { r(g.nodes.len()) } else { g.nodes.len() - 1 };
                let ms = g.node(at).pos.legal_moves();
                if r(12) == 0 { g.play_null(at); } else if !ms.is_empty() { let m = ms[r(ms.len())]; g.play(&m, at); }
            }
            // a line that starts like a tag or with "%" is joined to the one before, so those are built joined
            let text = |r: &mut dyn FnMut(usize) -> usize| { let s = (0..r(9)).map(|_| words[r(words.len())]).collect::<Vec<_>>().join(" "); let mut s = clean_comment(&s); while let Some(i) = s.find("\n[").or_else(|| s.find("\n%")) { s.replace_range(i..i + 1, " "); s = clean_comment(&s); } s };
            for n in 0..g.nodes.len() {
                if r(2) == 0 { let t = text(&mut r); g.node_mut(n).comment = t; }
                if r(4) == 0 { g.node_mut(n).eval = Some((Eval::Cp(r(900) as i32 - 450), 0)); }
                if r(6) == 0 { g.node_mut(n).critical = 1 + r(3) as u8; }
                if r(6) == 0 { g.node_mut(n).quiz = Some(Quiz { points: 1 + r(10) as u32, seconds: r(100) as u32, text: "Why?".into(), hints: vec!["Because".into(); r(3) as usize], answers: vec![] }); }
                if r(6) == 0 { g.node_mut(n).other.push("[%emt 0:01:00]".into()); }
                if r(3) == 0 { let mut s: Vec<Shape> = vec![]; for _ in 0..r(4) { let x = Shape { color: ShapeColor::from_letter(['R', 'G', 'B', 'Y'][r(4)]).unwrap(), from: r(64) as u8, to: r(64) as u8 }; if !s.iter().any(|y| (y.from, y.to) == (x.from, x.to)) { s.push(x); } } g.node_mut(n).shapes = s; }
                if g.node(n).parent.is_none() { continue; }
                if r(3) == 0 { let t = text(&mut r); g.node_mut(n).pre_comment = t; }
                if r(4) == 0 { g.node_mut(n).clock = format!("0:{:02}:{:02}", r(60), r(60)); }
                for _ in 0..r(3) { let v = 1 + r(150) as u8; if !g.node(n).nags.contains(&v) { g.node_mut(n).nags.push(v); } }
            }
            there_and_back(&g);
        }
    }

    #[test]
    fn comments_of_other_programs_keep_their_place() {
        // a comment between two moves belongs to the first of them, and a line end in it is a space
        let g = parse_game("{Start} 1. e4 {a\nb} {c} e5 (1... c5 {d}) {e} ({[%csl Rd4][%cal Ge2e4] f\r\n\r\ng} 1... d5 {h}) 2. Nf3 {[%pre] i} *").unwrap();
        let ml = g.mainline();
        assert_eq!((g.node(g.root).comment.as_str(), g.node(ml[0]).comment.as_str(), g.node(ml[1]).comment.as_str()), ("Start", "a b c", "e"));
        // the commands before a variation belong to the position it starts from, and the text to its first move
        assert_eq!(g.node(ml[0]).shapes.len(), 2);
        let d5 = g.node(ml[0]).children[2];
        assert_eq!((g.node(d5).pre_comment.as_str(), g.node(d5).comment.as_str()), ("f\ng", "h"));
        // marked as a comment before a move, but no move follows
        assert_eq!((g.node(ml[2]).comment.as_str(), g.nodes.iter().filter(|n| !n.pre_comment.is_empty()).count()), ("i", 1));
        there_and_back(&g);
    }

    #[test]
    fn roundtrip() {
        let src = "[Event \"Test\"]\n[White \"A\"]\n[Black \"B\"]\n[Result \"1-0\"]\n\n1. e4 {best by test [%clk 0:05:00]} e5 (1... c5 2. Nf3 $14) 2. Nf3! Nc6 {[%cal Ge2e4,Rd1d8]} 3. Bb5 a6?! 1-0\n";
        let (g, e) = parse_pgn(src);
        assert!(e.is_empty());
        let g = &g[0];
        assert_eq!(g.mainline().len(), 6);
        let first = g.mainline()[0];
        assert_eq!(g.node(first).comment, "best by test");
        assert_eq!(g.node(first).clock, "0:05:00");
        let out = write_pgn(g, true, true);
        let (g2, _) = parse_pgn(&out);
        assert_eq!(write_pgn(&g2[0], true, true), out);
        assert!(out.contains("1. e4 {best by test [%clk 0:05:00]} 1... e5 (1... c5 2. Nf3 $14) 2. Nf3! Nc6\n{[%cal Ge2e4,Rd1d8]} 3. Bb5 a6?! 1-0"));
        assert_eq!(clock_text("0:04:07.3"), "4:07");
        assert_eq!(clock_text("1:59:58"), "1:59:58");
    }

    /// A game the way ChessBase saves it as PGN: a byte-order mark, the evaluation profile in the first comment,
    /// a medal, a training question in front of its answer, and the time spent on a move.
    #[test]
    fn brackets_escapes_and_line_comments() {
        // brackets inside a tag value, also in what rsBase writes itself
        let src = "[Event \"Open [rapid] \\\"A\\\"\"]\n[White \"A\"]\n\n1. e4 e5 *\n";
        let g = parse_game(src).unwrap();
        assert_eq!((g.header("Event"), g.mainline().len()), (Some("Open [rapid] \"A\""), 2));
        let again = parse_game(&write_pgn(&g, true, true)).unwrap();
        assert_eq!((again.header("Event"), again.mainline().len()), (Some("Open [rapid] \"A\""), 2));
        // a brace in a ";" comment does not open a comment, and "%" lines are skipped
        let two = "[Event \"a\"]\n\n1. e4 ; good { move\n e5 *\n\n% { [ note\n[Event \"b\"]\n\n1. d4 *\n";
        let (games, errors) = parse_pgn(two);
        assert!(errors.is_empty());
        assert_eq!(games.iter().map(|g| g.mainline().len()).collect::<Vec<_>>(), [2, 1]);
        // a tag without its closing quote or bracket
        for bad in ["[Event \"a]\n\n1. e4 *\n", "[Event \"a\n\n1. e4 *\n", "[A \"\\", "["] { let _ = parse_pgn(bad); }
    }

    #[test]
    fn chessbase_dialect() {
        let ans = |san: &str, uci: &str, points, text: &str| Answer { san: san.into(), uci: uci.into(), points, text: text.into() };
        let src = "\u{feff}[Event \"Test\"]\n[White \"A\"]\n[Black \"B\"]\n[Result \"1-0\"]\n\n{[%evp 0,4,19,31,-25,40,32766]} 1. e4 {[%emt 0:00:12]} e5 {[%eval 0.50]} \
            2. Nf3 {[%mdl 64] sharp [%tqu \"What now, and why?\",\"look at e5\",\"\",Nc6,\"Right, it defends, e5\",7,d6,\"solid\",3]} Nc6 {[%mdl 32768][%xyz 1 2]} 1-0\n";
        assert_eq!(index_pgn(src).len(), 1);
        assert_eq!((count_games(src), count_games("1. e4 e5"), count_games("[White \"A\"]\n\n*\n")), (1, 1, 1));
        for text in ["", " \n\n", "Dear diary,\ntoday I bought 3 apples.\n", "{only a comment}"] { assert_eq!(count_games(text), 0, "{text}"); }
        assert_eq!(index_pgn(src)[0].headers[0], ("Event".to_string(), "Test".to_string()));
        let (g, e) = parse_pgn(src);
        assert!(e.is_empty());
        let g = &g[0];
        assert_eq!(g.header("Event"), Some("Test"));
        let m = g.mainline();
        assert_eq!(m.len(), 4);
        // ply 1 and 3 from the profile, ply 2 from its own [%eval], the mate value at ply 4 left out
        assert_eq!(g.node(m[0]).eval, Some((Eval::Cp(31), 0)));
        assert_eq!(g.node(m[1]).eval, Some((Eval::Cp(50), 0)));
        assert_eq!(g.node(m[2]).eval, Some((Eval::Cp(40), 0)));
        assert_eq!(g.node(m[3]).eval, None);
        assert_eq!(g.header("Medals"), Some("tactics user"));
        // the question stands after 2. Nf3, where its answer 2... Nc6 is the next move
        assert_eq!(g.node(m[2]).quiz, Some(Quiz { points: 7, seconds: 0, text: "What now, and why?".into(), hints: vec!["look at e5".into()],
            answers: vec![ans("Nc6", "b8c6", 7, "Right, it defends, e5"), ans("d6", "d7d6", 3, "solid")] }));
        assert_eq!(g.node(m[2]).comment, "sharp");
        assert_eq!(g.node(m[0]).other, vec!["[%emt 0:00:12]".to_string()]);
        assert_eq!(g.node(m[3]).other, vec!["[%xyz 1 2]".to_string()]);
        let out = write_pgn(g, true, true);
        assert!(out.contains("[Medals \"tactics user\"]") && out.contains("[%emt 0:00:12]") && out.contains("[%xyz 1 2]") && out.contains("[%quiz 7 0 What now, and why?]"), "{out}");
        assert_eq!(parse_game(&out).unwrap().node(m[2]).quiz, g.node(m[2]).quiz);
        assert!(!out.contains("%evp") && !out.contains("%mdl") && !out.contains("%tqu"));
        let (g2, _) = parse_pgn(&out);
        assert_eq!(write_pgn(&g2[0], true, true), out);

        // a question with nothing but its text, a tag that wins over [%mdl], and commands that do not fit
        let (g, _) = parse_pgn("[Event \"T\"]\n[Medals \"best\"]\n\n{[%tqu \"Wie gewinnt Wei\u{df}?\"]} 1. e4 {[%mdl 64] [%mdl many] [%tqu \"En\",\"Q\",\"\",\"\",\"e7e5\",\"\",10] [%tqu \"Q\",\"\",\"\",\"e5\"] [%evp 3,1,5]} *\n");
        let g = &g[0];
        assert_eq!(g.node(g.root).quiz, Some(Quiz { points: 1, seconds: 0, text: "Wie gewinnt Wei\u{df}?".into(), hints: vec![], answers: vec![] }));
        assert_eq!(g.header("Medals"), Some("best"));
        let n = g.node(g.mainline()[0]);
        assert_eq!(n.quiz, Some(Quiz { points: 10, seconds: 0, text: "Q".into(), hints: vec![], answers: vec![ans("e5", "e7e5", 10, "")] }));
        assert_eq!(n.other, vec!["[%mdl many]".to_string(), "[%tqu \"Q\",\"\",\"\",\"e5\"]".to_string(), "[%evp 3,1,5]".to_string()]);
    }

    #[test]
    fn the_accuracy_is_the_same_when_a_game_is_read_again() {
        use crate::commentary::Ev;
        let mut g = parse_game("1. e4 f6 2. d4 g5 3. a3 a6 4. Qh5# *").unwrap();
        let ml = g.mainline();
        for (n, e) in [(g.root, Eval::Cp(27)), (ml[0], Eval::Cp(-31)), (ml[1], Eval::Cp(118)), (ml[2], Eval::Cp(95)), (ml[3], Eval::Mate(1)), (ml[4], Eval::Cp(140)), (ml[5], Eval::Mate(1)), (ml[6], Eval::Cp(10000))] { g.node_mut(n).eval = Some((e, 20)); }
        let acc = |g: &Game| {
            let ev = |n: usize| g.node(n).eval.map(|(e, _)| match e { Eval::Cp(c) => Ev::cp(c), Eval::Mate(m) => Ev { cp: None, mate: Some(m) } });
            let all: Vec<Option<Ev>> = std::iter::once(g.root).chain(g.mainline()).map(ev).collect();
            assert!(all.iter().all(Option::is_some));
            crate::review::game_accuracy(&all, g.node(g.root).pos.turn)
        };
        let text = write_pgn(&g, true, true);
        let again = parse_game(&text).unwrap();
        assert_eq!(acc(&g), acc(&again), "{text}");
        assert!(again.node(again.root).comment.is_empty() && write_pgn(&again, true, true) == text);
    }

    #[test]
    fn evaluations_with_a_depth_are_read() {
        let g = parse_game("1. e4 {[%eval 0.3,20]} e5 {[%eval #-3,18]} 2. Nf3 {[%eval ?]} *").unwrap();
        let ml = g.mainline();
        assert_eq!((g.node(ml[0]).eval, g.node(ml[1]).eval, g.node(ml[2]).eval), (Some((Eval::Cp(30), 20)), Some((Eval::Mate(-3), 18)), None));
        let text = write_pgn(&g, true, true);
        assert!(text.contains("[%eval 0.30]") && text.contains("[%eval #-3]") && text.contains("[%eval ?]"), "{text}");
    }
}

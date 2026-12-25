// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The opening report for the position on the board: the moves played from here and their scores, the score by Elo of
//! the player to move, the main lines, the choice by year, the endgames that were reached, the players, and some
//! games to look at. The C++ core counts ("openrep" in engine/src/db/rsdb.cpp). The games come from the open
//! database, with its current filter, or from the titled players' games that ship with rsBase.

use std::collections::{BTreeMap, HashMap};

use egui::{Color32, Pos2, Rect, Vec2};

use super::dossier::{gold, rep_bar, W4};
use super::database::Src;
use super::RsApp;
use crate::wheel::DialogScroll as _;
use crate::chess::game::{Shape, ShapeColor};
use crate::chess::position::Position;
use crate::gfx;
use crate::i18n::{format_int, local_san, t, tn, tv};
use crate::theme::{self, Palette};
use crate::widgets::Kit;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Mv { pub uci: String, pub san: String, pub r: W4, pub elo: u32, pub y1: i32, pub y2: i32 }
#[derive(Clone, Debug, Default)]
pub struct Line { pub n: u64, pub sans: Vec<String> }
#[derive(Clone, Debug, Default)]
pub struct YearRow { pub year: i32, pub r: W4 }
#[derive(Clone, Debug, Default)]
pub struct Eg { pub kind: String, pub r: W4 }
#[derive(Clone, Debug, Default)]
pub struct Pl { pub name: String, pub n: u64, pub score2: u64, pub elo: u32 }
#[derive(Clone, Debug, Default)]
pub struct Gm { pub gid: u32, pub white: String, pub black: String, pub welo: String, pub belo: String, pub result: String, pub date: String, pub event: String, pub ply: i64, pub len: i64 }
#[derive(Clone, Debug, Default)]
pub struct First { pub gid: u32, pub white: String, pub black: String, pub date: String }
/// Where a piece went after the position. `piece`: a letter, or "OO" and "OOO" for castling, which have no squares.
/// `squares`: the way there, and whether something was captured on the square.
#[derive(Clone, Debug, Default)]
pub struct Plan { pub white: bool, pub piece: String, pub squares: Vec<(u8, bool)>, pub r: W4, pub moves: u32, pub gid: u32, pub ply: i64 }

#[derive(Clone, Debug, Default)]
pub struct Report {
    pub fen: String, pub mover: char, pub total: W4, pub elo: u32, pub y1: i32, pub y2: i32,
    pub moves: Vec<Mv>, pub lines: Vec<Line>, pub years: Vec<YearRow>, pub year_moves: BTreeMap<i32, HashMap<String, u64>>,
    pub endgames: Vec<Eg>, pub players_w: Vec<Pl>, pub players_b: Vec<Pl>,
    /// the strongest players, the most recent, short ones, and wins by the lower rated player
    pub games: [Vec<Gm>; 4],
    pub bands: HashMap<String, [Option<W4>; 4]>, pub first: HashMap<String, First>,
    pub plans: Vec<Plan>,
}

fn n64(f: &[String], i: usize) -> u64 { f.get(i).and_then(|x| x.parse::<f64>().ok()).unwrap_or(0.0).max(0.0) as u64 }
fn w4(f: &[String], i: usize) -> W4 { W4 { n: n64(f, i), w: n64(f, i + 1), d: n64(f, i + 2), l: n64(f, i + 3) } }
fn s(f: &[String], i: usize) -> String { f.get(i).cloned().unwrap_or_default() }

/// "b1 d2 xe4" from the core; None when a square cannot be read
fn read_way(text: &str) -> Option<Vec<(u8, bool)>> {
    if text == "-" { return Some(vec![]); }
    text.split(' ').map(|w| {
        let (takes, sq) = match w.strip_prefix('x') { Some(rest) => (true, rest), None => (false, w) };
        match sq.as_bytes() { [f @ b'a'..=b'h', r @ b'1'..=b'8'] => Some(((f - b'a') + (r - b'1') * 8, takes)), _ => None }
    }).collect()
}

/// rows: the rows of the answer to "openrep"; info: the fields of its last line after "ok"
pub fn parse_report(rows: &[Vec<String>], info: &[String], fen: &str) -> Report {
    let mut r = Report { fen: fen.to_string(), mover: if info.get(8).map(|x| x.as_str()) == Some("w") { 'w' } else { 'b' }, total: w4(info, 0),
        elo: n64(info, 4) as u32, y1: n64(info, 5) as i32, y2: n64(info, 6) as i32, ..Default::default() };
    for f in rows {
        match f.first().map(|x| x.as_str()) {
            Some("mv") => r.moves.push(Mv { uci: s(f, 1), san: s(f, 2), r: w4(f, 3), elo: n64(f, 7) as u32, y1: n64(f, 8) as i32, y2: n64(f, 9) as i32 }),
            Some("ln") => r.lines.push(Line { n: n64(f, 2), sans: f.iter().skip(3).filter(|x| !x.is_empty()).cloned().collect() }),
            Some("yr") => r.years.push(YearRow { year: n64(f, 1) as i32, r: w4(f, 2) }),
            Some("ym") => { r.year_moves.entry(n64(f, 1) as i32).or_default().insert(s(f, 2), n64(f, 3)); }
            Some("eg") => r.endgames.push(Eg { kind: s(f, 1), r: w4(f, 2) }),
            Some("pl") => {
                let p = Pl { name: s(f, 2), n: n64(f, 3), score2: n64(f, 4), elo: n64(f, 5) as u32 };
                match f.get(1).map(|x| x.as_str()) { Some("w") => r.players_w.push(p), Some("b") => r.players_b.push(p), _ => {} }
            }
            Some("gm") => {
                let k = match f.get(1).map(|x| x.as_str()) { Some("top") => 0, Some("recent") => 1, Some("short") => 2, Some("upset") => 3, _ => continue };
                r.games[k].push(Gm { gid: n64(f, 2) as u32, white: s(f, 3), black: s(f, 4), welo: s(f, 5), belo: s(f, 6), result: s(f, 7), date: s(f, 8), event: s(f, 9), ply: n64(f, 10) as i64, len: n64(f, 11) as i64 });
            }
            Some("eb") => {
                let b = f.get(1).and_then(|x| x.parse::<i64>().ok()).unwrap_or(-1);
                if !(0..=3).contains(&b) { continue; }
                r.bands.entry(s(f, 2)).or_insert([None; 4])[b as usize] = Some(w4(f, 3));
            }
            Some("fp") => { r.first.insert(s(f, 1), First { gid: n64(f, 2) as u32, white: s(f, 3), black: s(f, 4), date: s(f, 5) }); }
            Some("pn") => {
                let Some(squares) = read_way(&s(f, 3)) else { continue };
                r.plans.push(Plan { white: s(f, 1) == "w", piece: s(f, 2), squares, r: w4(f, 4), moves: n64(f, 8) as u32, gid: n64(f, 10) as u32, ply: n64(f, 11) as i64 });
            }
            _ => {}
        }
    }
    r.endgames.sort_by(|a, b| (a.kind == "none").cmp(&(b.kind == "none")).then(b.r.n.cmp(&a.r.n)));
    r.years.sort_by_key(|y| y.year);
    r
}

pub fn endgame_label(kind: &str) -> String {
    t(match kind {
        "rook-minor" => "Rooks and minor pieces", "rook" => "Rook endgames", "queen-other" => "Queens with other pieces", "queen" => "Queen endgames",
        "minor" => "Minor-piece endgames", "bishops" => "Bishop endgames", "bishops-opposite" => "Opposite-coloured bishops", "knights" => "Knight endgames",
        "bishop-knight" => "Bishop against knight", "rook-vs-minor" => "Rook against minor pieces", "piece-vs-pawns" => "Pieces against pawns",
        "pawn" => "Pawn endgames", "other" => "Other endgames", "none" => "No endgame (decided earlier)", k => return k.to_string(),
    })
}

/// A label inside a sentence. German nouns keep their capital letter.
fn mid_sentence(s: String) -> String { if crate::i18n::lang() == "de" { s } else { s.to_lowercase() } }

fn band_labels() -> [String; 4] { [t("below 1600"), "1600–1999".into(), "2000–2399".into(), "2400+".into()] }

/// White's score in percent, None without results
pub fn white_score(x: &W4) -> Option<f64> { let k = x.w + x.d + x.l; if k == 0 { None } else { Some((x.w as f64 + x.d as f64 / 2.0) / k as f64 * 100.0) } }
/// The score of the side to move in the position of the report
pub fn mover_score(x: &W4, mover: char) -> Option<f64> { white_score(x).map(|w| if mover == 'w' { w } else { 100.0 - w }) }

/// "2...d6" / "3.d4": a move from this position with its number
pub fn move_label(fen: &str, san: &str) -> String {
    let p: Vec<&str> = fen.split_whitespace().collect();
    let n: i64 = p.get(5).and_then(|x| x.parse().ok()).unwrap_or(1);
    if p.get(1) == Some(&"b") { format!("{n}...{san}") } else { format!("{n}.{san}") }
}

/// SAN moves from this position with move numbers ("2...d6 3.d4 cxd4 4.Nxd4")
pub fn number_line(fen: &str, sans: &[String]) -> String {
    let p: Vec<&str> = fen.split_whitespace().collect();
    let mut n: i64 = p.get(5).and_then(|x| x.parse().ok()).unwrap_or(1);
    let mut black = p.get(1) == Some(&"b");
    let mut out = vec![];
    for (i, m) in sans.iter().enumerate() {
        if !black { out.push(format!("{n}.{m}")); } else if i == 0 { out.push(format!("{n}...{m}")); } else { out.push(m.clone()); }
        if black { n += 1; }
        black = !black;
    }
    out.join(" ")
}

/// The same line with the piece letters of the interface language
pub fn local_line(s: &str) -> String {
    s.split(' ').map(|tok| {
        let i = tok.rfind('.').map(|i| i + 1).unwrap_or(0);
        format!("{}{}", &tok[..i], local_san(&tok[i..]))
    }).collect::<Vec<_>>().join(" ")
}

/// SAN moves from this position as UCI. Stops at the first move that cannot be read.
pub fn line_uci(fen: &str, sans: &[String]) -> Vec<String> {
    let Ok(mut pos) = Position::from_fen(fen, false) else { return vec![] };
    let mut out = vec![];
    for x in sans {
        let Some(m) = pos.move_from_san(x) else { break };
        out.push(pos.to_uci(&m));
        pos = pos.apply(&m);
    }
    out
}

/// The move whose score differs most between players below 2000 and players from 2400 up
pub fn band_gap(r: &Report) -> Option<(String, f64, f64)> {
    let mut best: Option<(String, f64, f64)> = None;
    for m in r.moves.iter().take(6) {
        let Some(b) = r.bands.get(&m.uci) else { continue };
        let low = [b[0], b[1]].iter().flatten().fold(W4::default(), |a, x| W4 { n: a.n + x.n, w: a.w + x.w, d: a.d + x.d, l: a.l + x.l });
        let Some(hi) = b[3] else { continue };
        if low.w + low.d + low.l < 10 || hi.w + hi.d + hi.l < 10 { continue; }
        let (Some(lo), Some(hs)) = (mover_score(&low, r.mover), mover_score(&hi, r.mover)) else { continue };
        if (lo - hs).abs() < 15.0 { continue; }
        if best.as_ref().is_none_or(|b| (lo - hs).abs() > (b.1 - b.2).abs()) { best = Some((m.san.clone(), lo, hs)); }
    }
    best
}

#[derive(Clone, Debug)]
pub struct Trend { pub uci: String, pub san: String, pub before: f64, pub recent: f64, pub change: f64, pub year: i32 }
const TREND_MIN: u64 = 10;

/// How the share of each of the first moves changed in the most recent year, compared with the years before
pub fn trends(r: &Report) -> Vec<Trend> {
    if r.years.len() < 2 { return vec![]; }
    let last = &r.years[r.years.len() - 1];
    let before: u64 = r.years[..r.years.len() - 1].iter().map(|y| y.r.n).sum();
    if last.r.n < TREND_MIN || before < TREND_MIN { return vec![]; }
    r.moves.iter().take(6).map(|m| {
        let (mut nb, mut nr) = (0u64, 0u64);
        for (y, map) in &r.year_moves { let c = map.get(&m.uci).copied().unwrap_or(0); if *y == last.year { nr += c; } else { nb += c; } }
        let pb = nb as f64 / before as f64 * 100.0;
        let pr = nr as f64 / last.r.n as f64 * 100.0;
        Trend { uci: m.uci.clone(), san: m.san.clone(), before: pb, recent: pr, change: pr - pb, year: last.year }
    }).collect()
}
pub fn is_rising(x: &Trend) -> bool { x.change >= 5.0 && x.recent >= x.before * 1.25 }
pub fn is_falling(x: &Trend) -> bool { x.change <= -5.0 && x.recent <= x.before * 0.75 }

/// "Nb1–d2–f1–g3", with the piece letter of the interface language
pub fn plan_text(p: &Plan) -> String {
    if p.squares.is_empty() { return if p.piece == "OOO" { "O-O-O".into() } else { "O-O".into() }; }
    let way: Vec<String> = p.squares.iter().map(|&(q, takes)| format!("{}{}{}", if takes { "x" } else { "" }, (b'a' + q % 8) as char, q / 8 + 1)).collect();
    let letter = if p.piece == "P" { String::new() } else { p.piece.clone() };
    local_san(&format!("{letter}{}", way.join("–")))
}

/// The score of the side in the games with the plan and in all the others. The second is None when every game has it.
pub fn plan_scores(r: &Report, p: &Plan) -> (Option<f64>, Option<f64>) {
    let side = if p.white { 'w' } else { 'b' };
    let rest = W4 { n: r.total.n.saturating_sub(p.r.n), w: r.total.w.saturating_sub(p.r.w), d: r.total.d.saturating_sub(p.r.d), l: r.total.l.saturating_sub(p.r.l) };
    (mover_score(&p.r, side), mover_score(&rest, side))
}

/// Is the difference between the two scores larger than chance explains? Two standard errors; a single game varies by
/// at most 50 points around its mean.
pub fn plan_stands_out(r: &Report, p: &Plan) -> Option<bool> {
    let (Some(a), Some(b)) = plan_scores(r, p) else { return None };
    let (n, m) = ((p.r.w + p.r.d + p.r.l) as f64, (r.total.w + r.total.d + r.total.l) as f64);
    let rest = m - n;
    if rest < 1.0 { return None; }
    let err = 50.0 * (1.0 / n + 1.0 / rest).sqrt();
    if (a - b).abs() < 2.0 * err || (a - b).abs() < 3.0 { None } else { Some(a > b) }
}

fn pct0(v: f64) -> String { crate::i18n::pct(v.round() as i64) }

/// Short sentences for the top of the report
pub fn summary_lines(r: &Report) -> Vec<String> {
    let tt = &r.total;
    if tt.n == 0 { return vec![t("No game of the list reached this position.")]; }
    let mut out = vec![];
    let span = if r.y1 > 0 { if r.y1 == r.y2 { tv(" in {year}", &[("year", &r.y1.to_string())]) } else { tv(" from {y1} to {y2}", &[("y1", &r.y1.to_string()), ("y2", &r.y2.to_string())]) } } else { String::new() };
    let elo = if r.elo > 0 { tv(", average Elo {elo}", &[("elo", &r.elo.to_string())]) } else { String::new() };
    let ws = white_score(tt).map(|w| tv(" White scored {score} ({res}); {draws} draws.", &[("score", &pct0(w)), ("res", &format!("+{} ={} −{}", tt.w, tt.d, tt.l)),
        ("draws", &pct0(tt.d as f64 / (tt.w + tt.d + tt.l) as f64 * 100.0))])).unwrap_or_default();
    out.push(format!("{}{span}{elo}.{ws}", tn("{n} game", "{n} games", tt.n as i64, &[])));
    let played: u64 = r.moves.iter().map(|m| m.r.n).sum();
    if played > 0 {
        let top: Vec<&Mv> = r.moves.iter().take(3).enumerate().filter(|(i, m)| *i == 0 || m.r.n as f64 / played as f64 >= 0.05).map(|x| x.1).collect();
        let share = |m: &Mv| format!("{} ({})", move_label(&r.fen, &m.san), pct0(m.r.n as f64 / played as f64 * 100.0));
        out.push(if top.len() == 1 { tv("Main move: {move}.", &[("move", &share(top[0]))]) }
            else { tv("Most played: {first}, then {rest}.", &[("first", &share(top[0])), ("rest", &top[1..].iter().map(|m| share(m)).collect::<Vec<_>>().join(&t(" and ")))]) });
        let min = 10u64.max((played as f64 * 0.05).ceil() as u64);
        let mut scored: Vec<(&Mv, f64)> = r.moves.iter().filter(|m| m.r.w + m.r.d + m.r.l >= min).filter_map(|m| mover_score(&m.r, r.mover).map(|s| (m, s))).collect();
        if scored.len() >= 2 {
            scored.sort_by(|a, b| b.1.partial_cmp(&a.1).unwrap_or(std::cmp::Ordering::Equal));
            let (m, sc) = scored[0];
            let v = [("move", move_label(&r.fen, &m.san)), ("score", pct0(sc))];
            let v: Vec<(&str, &str)> = v.iter().map(|(a, b)| (*a, b.as_str())).collect();
            out.push(if r.mover == 'w' { tn("Best result for White: {move}, {score} over {n} game.", "Best result for White: {move}, {score} over {n} games.", m.r.n as i64, &v) } else { tn("Best result for Black: {move}, {score} over {n} game.", "Best result for Black: {move}, {score} over {n} games.", m.r.n as i64, &v) });
        }
    } else { out.push(t("Every game ended in this position.")); }
    if let Some((san, lo, hi)) = band_gap(r) {
        out.push(tv("{move} scores {low} for players below 2000 and {high} for players from 2400 up.", &[("move", &move_label(&r.fen, &san)), ("low", &pct0(lo)), ("high", &pct0(hi))]));
    }
    let tr = trends(r);
    let up = tr.iter().filter(|x| is_rising(x)).max_by(|a, b| a.change.partial_cmp(&b.change).unwrap_or(std::cmp::Ordering::Equal));
    let down = tr.iter().filter(|x| is_falling(x)).min_by(|a, b| a.change.partial_cmp(&b.change).unwrap_or(std::cmp::Ordering::Equal));
    if let Some(u) = up { out.push(tv("More popular in {year}: {move} ({before} → {recent} of the games).", &[("year", &u.year.to_string()), ("move", &move_label(&r.fen, &u.san)), ("before", &pct0(u.before)), ("recent", &pct0(u.recent))])); }
    if let Some(d) = down { out.push(tv("Less popular in {year}: {move} ({before} → {recent}).", &[("year", &d.year.to_string()), ("move", &move_label(&r.fen, &d.san)), ("before", &pct0(d.before)), ("recent", &pct0(d.recent))])); }
    let egs: Vec<&Eg> = r.endgames.iter().filter(|e| e.kind != "none").collect();
    let egn: u64 = egs.iter().map(|e| e.r.n).sum();
    if egn >= 5 {
        out.push(tv("{pct} of the games reached an endgame, most often {kind} ({share} of them).", &[("pct", &pct0(egn as f64 / tt.n as f64 * 100.0)),
            ("kind", &mid_sentence(endgame_label(&egs[0].kind))), ("share", &pct0(egs[0].r.n as f64 / egn as f64 * 100.0))]));
    }
    out
}

fn res_text(x: &W4) -> String { format!("+{} ={} −{}", x.w, x.d, x.l) }
fn pad_end(s: &str, n: usize) -> String { let c = s.chars().count(); if c >= n { s.to_string() } else { format!("{s}{}", " ".repeat(n - c)) } }
fn pad_start(s: &str, n: usize) -> String { let c = s.chars().count(); if c >= n { s.to_string() } else { format!("{}{s}", " ".repeat(n - c)) } }

/// The whole report as plain text, for "Copy as text"
pub fn report_text(r: &Report, source: &str) -> String {
    let mut l = vec![tv("Opening report — {source}", &[("source", source)]), tv("Position: {fen}", &[("fen", &r.fen)]), String::new()];
    l.extend(summary_lines(r));
    let side = if r.mover == 'w' { t("White") } else { t("Black") };
    if !r.moves.is_empty() {
        l.push(String::new()); l.push(t("Moves"));
        let played: u64 = r.moves.iter().map(|m| m.r.n).sum::<u64>().max(1);
        for m in &r.moves {
            let sc = mover_score(&m.r, r.mover).map(|v| format!("{side} {}", pct0(v))).unwrap_or_default();
            l.push(format!("  {} {}  {}  {} {sc}{}{}", pad_end(&move_label(&r.fen, &m.san), 12), pad_start(&m.r.n.to_string(), 6), pad_start(&pct0(m.r.n as f64 / played as f64 * 100.0), 4),
                pad_end(&res_text(&m.r), 18), if m.elo > 0 { format!("  Elo {}", m.elo) } else { String::new() }, if m.y2 > 0 { format!("  {}", tv("last in {year}", &[("year", &m.y2.to_string())])) } else { String::new() }));
        }
    }
    if !r.lines.is_empty() {
        l.push(String::new()); l.push(t("Main lines"));
        for x in &r.lines { l.push(format!("  {}  ({})", number_line(&r.fen, &x.sans), tn("{n} game to the end of the line", "{n} games to the end of the line", x.n as i64, &[]))); }
    }
    for white in [true, false] {
        if !r.plans.iter().any(|p| p.white == white) { continue; }
        l.push(String::new()); l.push(if white { t("Plans of White") } else { t("Plans of Black") });
        for p in r.plans.iter().filter(|p| p.white == white) {
            let (a, b) = plan_scores(r, p);
            let sc = |v: Option<f64>| v.map(pct0).unwrap_or_else(|| "–".into());
            l.push(format!("  {} {}  {}  {}  {}", pad_end(&plan_text(p), 18), pad_start(&p.r.n.to_string(), 6), pad_start(&pct0(p.r.n as f64 / r.total.n.max(1) as f64 * 100.0), 4),
                pad_start(&sc(a), 4), tv("other games {score}", &[("score", &sc(b))])));
        }
    }
    if !r.endgames.is_empty() {
        l.push(String::new()); l.push(t("Endgames reached"));
        for e in &r.endgames { l.push(format!("  {} {}  {}", pad_end(&endgame_label(&e.kind), 30), pad_start(&e.r.n.to_string(), 6), res_text(&e.r))); }
    }
    for (c, list) in [('w', &r.players_w), ('b', &r.players_b)] {
        if list.is_empty() { continue; }
        l.push(String::new()); l.push(if c == 'w' { t("Players with White") } else { t("Players with Black") });
        for p in list.iter() { l.push(format!("  {} {}  {}{}", pad_end(&p.name, 30), pad_start(&tn("{n} game", "{n} games", p.n as i64, &[]), 10), pct0(p.score2 as f64 / 2.0 / p.n.max(1) as f64 * 100.0), if p.elo > 0 { format!("  Elo {}", p.elo) } else { String::new() })); }
    }
    if !r.bands.is_empty() {
        l.push(String::new()); l.push(t("Score by the Elo of the player to move"));
        let labels = band_labels();
        for m in r.moves.iter().take(6) {
            let b = r.bands.get(&m.uci);
            let cells: Vec<String> = labels.iter().enumerate().filter_map(|(i, lab)| b.and_then(|b| b[i]).and_then(|x| mover_score(&x, r.mover).map(|v| format!("{lab}: {} ({})", pct0(v), x.n)))).collect();
            let f = r.first.get(&m.uci).map(|f| format!("  {}", tv("first: {white} – {black}, {date}", &[("white", &f.white), ("black", &f.black), ("date", &f.date.replace(".??", ""))]))).unwrap_or_default();
            l.push(format!("  {} {}{f}", pad_end(&move_label(&r.fen, &m.san), 12), cells.join("  ")));
        }
    }
    let titles = ["Strongest players", "Most recent", "Short decisive games", "The lower rated player won"];
    for (k, title) in titles.iter().enumerate() {
        if r.games[k].is_empty() { continue; }
        l.push(String::new()); l.push(t(title));
        for g in &r.games[k] {
            l.push(format!("  {}{} – {}{}  {}  {}  {}  {}", g.white, if g.welo.is_empty() { String::new() } else { format!(" ({})", g.welo) }, g.black, if g.belo.is_empty() { String::new() } else { format!(" ({})", g.belo) },
                g.result, g.date, tn("{n} move", "{n} moves", (g.len + 1) / 2, &[]), g.event));
        }
    }
    format!("{}\n", l.join("\n"))
}

// ---------------------------------------------------------------- state and drawing

/// The report on the screen. `gm`: its games come from the titled players' file.
#[derive(Clone, Debug)]
pub struct OpenRep { pub rep: Report, pub sub: String, pub src: Src, pub content_h: f32 }

/// Where the games of the next report come from
#[derive(Clone, Debug)]
pub enum OrJob { Wait(Src, String), Report(Src, u64, String), Game(Src, u64, i64) }

enum Act { None, Play(Vec<String>), Game(u32, i64), Draw(Vec<(u8, bool)>, bool), Copy }

const LH: f32 = 13.0 * 1.45;
const ROW: f32 = 4.0 + LH + 4.0;

fn h3(p: &egui::Painter, pal: &Palette, x: f32, y: f32, text: &str) -> f32 { gfx::text_in_line(p, x, y + 16.0, 15.0 * 1.45, text, gfx::font(15.0, 600), pal.text); 16.0 + 15.0 * 1.45 + 6.0 }
fn h4(p: &egui::Painter, pal: &Palette, x: f32, y: f32, text: &str, top: f32) -> f32 { gfx::text_in_line(p, x, y + top, 12.0 * 1.45, text, gfx::font(12.0, 600), pal.muted); top + 12.0 * 1.45 + 4.0 }

/// A column of a table: head, width (0 = a share of the rest), right-aligned, tooltip
struct Col { head: String, w: f32, right: bool, tip: String }

fn table_head(kit: &mut Kit, p: &egui::Painter, pal: &Palette, x0: f32, y: f32, cols: &[(Col, f32)], id: &str) -> f32 {
    let hf = gfx::font(12.0, 600);
    let lh = 12.0 * 1.45;
    for (k, (c, x)) in cols.iter().enumerate() {
        let tw = gfx::text_width(p, &c.head, hf.clone());
        let tx = if c.right { x0 + x + c.w - 5.0 - tw } else { x0 + x + 5.0 };
        let r = gfx::text_in_line(p, tx, y + 3.0, lh, &c.head, hf.clone(), pal.muted);
        if !c.tip.is_empty() { let _ = kit.hit(r, (id, "th", k), true).on_hover_text(c.tip.clone()); }
    }
    3.0 + lh + 3.0
}

/// Gives the columns their widths. Those with width 0 share what is left.
fn layout(cols: Vec<Col>, w: f32) -> Vec<(Col, f32)> {
    let fixed: f32 = cols.iter().map(|c| c.w).sum();
    let flex = cols.iter().filter(|c| c.w == 0.0).count().max(1) as f32;
    let rest = ((w - fixed) / flex).max(40.0);
    let mut x = 0.0;
    cols.into_iter().map(|mut c| { if c.w == 0.0 { c.w = rest; } let at = x; x += c.w; (c, at) }).collect()
}

fn cell(p: &egui::Painter, x0: f32, y: f32, c: &(Col, f32), text: &str, f: egui::FontId, col: Color32) {
    let (c, x) = c;
    let s = gfx::ellipsize(p, text, &f, c.w - 10.0);
    let tw = gfx::text_width(p, &s, f.clone());
    let tx = if c.right { x0 + x + c.w - 5.0 - tw } else { x0 + x + 5.0 };
    gfx::text_in_line(p, tx, y + 4.0, LH, &s, f, col);
}

fn text_w(p: &egui::Painter, list: &[String], f: &egui::FontId) -> f32 { list.iter().map(|s| gfx::text_width(p, s, f.clone())).fold(0.0, f32::max).ceil() + 10.0 }

/// "Choice by year": the share of the first moves in each year, for at most 4 moves and without years that have fewer
/// than 10 games
fn trend_chart(kit: &mut Kit, p: &egui::Painter, pal: &Palette, x0: f32, y0: f32, w: f32, r: &Report) -> f32 {
    let years: Vec<&YearRow> = r.years.iter().filter(|y| y.r.n >= 10).collect();
    let moves: Vec<&Mv> = r.moves.iter().take(4).collect();
    if years.len() < 2 || moves.len() < 2 { return 0.0; }
    // the legend shows the line style of each move in front of it
    let lf = gfx::font(12.0, 400);
    let mut lx = x0;
    for (i, m) in moves.iter().enumerate() {
        let label = local_line(&move_label(&r.fen, &m.san));
        let cy = y0 + 12.0 * 1.45 / 2.0;
        let a = [1.0, 1.0, 0.8, 0.65][i];
        p.circle_filled(Pos2::new(lx + 4.0, cy), 4.0, theme::with_alpha(pal.accent, a));
        let rr = gfx::text_in_line(p, lx + 14.0, y0, 12.0 * 1.45, &label, lf.clone(), pal.muted);
        lx = rr.right() + 14.0;
    }
    let top = y0 + 12.0 * 1.45 + 4.0;
    let s = w / 720.0;
    let (pad_l, pad_r, pad_t, pad_b, hh) = (40.0, 12.0, 12.0, 22.0, 150.0);
    let (ya, yb) = (years[0].year as f32, years[years.len() - 1].year as f32);
    let fx = |yr: f32| x0 + s * (pad_l + (yr - ya) / (yb - ya).max(1.0) * (720.0 - pad_l - pad_r));
    let fy = |v: f32| top + s * (pad_t + (1.0 - v / 100.0) * (hh - pad_t - pad_b));
    let tf = gfx::font(10.5 * s, 400);
    for v in [0.0, 25.0, 50.0, 75.0, 100.0] {
        gfx::hline(p, x0 + s * pad_l, x0 + s * (720.0 - pad_r), fy(v).round(), pal.line_soft);
        let txt = crate::i18n::pct(v as i64);
        let tw = gfx::text_width(p, &txt, tf.clone());
        gfx::text_in_line(p, x0 + s * (pad_l - 6.0) - tw, fy(v) - 10.5 * s * 0.85, 10.5 * s * 1.2, &txt, tf.clone(), pal.faint);
    }
    let every = ((yb - ya + 1.0) / 12.0).ceil().max(1.0) as i32;
    let mut yr = years[0].year;
    while yr as f32 <= yb {
        let txt = yr.to_string();
        let tw = gfx::text_width(p, &txt, tf.clone());
        gfx::text_in_line(p, fx(yr as f32) - tw / 2.0, top + s * (hh - 6.0) - 10.5 * s * 0.95, 10.5 * s * 1.2, &txt, tf.clone(), pal.faint);
        yr += every;
    }
    for (i, m) in moves.iter().enumerate() {
        let a = [1.0, 1.0, 0.8, 0.65][i];
        let col = theme::with_alpha(pal.accent, a);
        let pts: Vec<(Pos2, u64, u64, i32)> = years.iter().map(|y| {
            let c = r.year_moves.get(&y.year).and_then(|mm| mm.get(&m.uci)).copied().unwrap_or(0);
            (Pos2::new(fx(y.year as f32), fy(c as f32 / y.r.n as f32 * 100.0)), c, y.r.n, y.year)
        }).collect();
        let stroke = egui::Stroke::new(1.8 * s, col);
        // the first line is solid, the others are dashed
        let dash: &[f32] = match i { 1 => &[6.0, 4.0], 2 => &[2.0, 3.0], 3 => &[10.0, 3.0, 2.0, 3.0], _ => &[] };
        let line: Vec<Pos2> = pts.iter().map(|x| x.0).collect();
        if dash.is_empty() { p.add(egui::Shape::line(line, stroke)); }
        else {
            let lens: Vec<f32> = dash.iter().step_by(2).map(|d| d * s).collect();
            let gaps: Vec<f32> = dash.iter().skip(1).step_by(2).map(|d| d * s).collect();
            p.extend(egui::Shape::dashed_line_with_offset(&line, stroke, &lens, &gaps, 0.0));
        }
        for (k, (c, n, tot, year)) in pts.iter().enumerate() {
            p.circle_filled(*c, 2.6 * s, col);
            let tip = tn("{year}: {move} in {c} of {n} game ({pct}%)", "{year}: {move} in {c} of {n} games ({pct}%)", *tot as i64, &[("year", &year.to_string()), ("move", &local_line(&move_label(&r.fen, &m.san))), ("c", &n.to_string()), ("pct", &((*n as f64 / *tot as f64 * 100.0).round() as i64).to_string())]);
            let _ = kit.hit(Rect::from_center_size(*c, Vec2::splat(10.0)), ("or-dot", i, k), true).on_hover_text(tip);
        }
    }
    (top - y0) + hh * s
}

/// Paints the report from the top and returns its height.
#[allow(clippy::too_many_arguments)]
fn report_body(kit: &mut Kit, p: &egui::Painter, pal: &Palette, x0: f32, w: f32, top: f32, d: &OpenRep, act: &mut Act) -> f32 {
    let r = &d.rep;
    let f = gfx::font(13.0, 400);
    let fb = gfx::font(13.0, 600);
    let mut y = top;
    // the summary: a line of 2px on the left, text of 14px, and 4 between the paragraphs
    let sw = w - 16.0;
    let mut sy = y + 10.0;
    let lines = summary_lines(r);
    for (i, s) in lines.iter().enumerate() {
        let g = gfx::galley_lines(p, &local_line_text(s), gfx::font(14.0, 400), pal.text, sw, 14.0 * 1.45);
        let n = g.rows.len() as f32;
        gfx::paint_lines(p, x0 + 16.0, sy, 14.0 * 1.45, 14.0, g, pal.text);
        sy += n * 14.0 * 1.45 + if i + 1 < lines.len() { 4.0 } else { 0.0 };
    }
    sy += 10.0;
    p.rect_filled(Rect::from_min_max(Pos2::new(x0, y), Pos2::new(x0 + 2.0, sy)), 0.0, pal.line);
    y = sy;
    let played: u64 = r.moves.iter().map(|m| m.r.n).sum::<u64>().max(1);
    let side = if r.mover == 'w' { t("White") } else { t("Black") };
    let gold = gold(pal);
    if !r.moves.is_empty() {
        y += h3(p, pal, x0, y, &t("Moves"));
        let tr: HashMap<String, Trend> = trends(r).into_iter().map(|x| (x.uci.clone(), x)).collect();
        let labels: Vec<String> = r.moves.iter().map(|m| local_line(&move_label(&r.fen, &m.san))).collect();
        let years: Vec<String> = r.moves.iter().map(|m| if m.y1 == 0 { String::new() } else if m.y1 == m.y2 { m.y1.to_string() } else { format!("{}–{}", m.y1, m.y2) }).collect();
        let cols = layout(vec![
            Col { head: t("Move"), w: text_w(p, &labels, &fb).max(70.0), right: false, tip: String::new() },
            Col { head: t("Games"), w: 70.0, right: true, tip: String::new() },
            Col { head: t("Share"), w: 60.0, right: true, tip: String::new() },
            Col { head: t("Results"), w: 90.0, right: false, tip: String::new() },
            Col { head: side.clone(), w: 70.0, right: true, tip: tv("{sideName}’s score after the move", &[("sideName", &side)]) },
            Col { head: t("Elo"), w: 60.0, right: true, tip: tv("Average Elo of the {sideName} players who chose it", &[("sideName", &side.to_lowercase())]) },
            Col { head: t("Years"), w: text_w(p, &years, &f).max(70.0), right: true, tip: String::new() },
            Col { head: String::new(), w: 0.0, right: false, tip: String::new() },
        ], w);
        y += table_head(kit, p, pal, x0, y, &cols, "or-mv");
        for (i, m) in r.moves.iter().enumerate() {
            let rr = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, ROW));
            let resp = kit.hit(rr, ("or-mv-row", i), true).on_hover_text(t("Play this move on the board"));
            if resp.hovered() { p.rect_filled(rr, 0.0, pal.panel2); }
            if resp.clicked() { *act = Act::Play(vec![m.uci.clone()]); }
            cell(p, x0, y, &cols[0], &labels[i], fb.clone(), gold);
            cell(p, x0, y, &cols[1], &format_int(m.r.n as i64), f.clone(), pal.text);
            cell(p, x0, y, &cols[2], &pct0(m.r.n as f64 / played as f64 * 100.0), f.clone(), pal.text);
            rep_bar(p, pal, x0 + cols[3].1 + 5.0, y + ROW / 2.0, &m.r);
            cell(p, x0, y, &cols[4], &mover_score(&m.r, r.mover).map(pct0).unwrap_or_default(), f.clone(), pal.text);
            cell(p, x0, y, &cols[5], &if m.elo > 0 { m.elo.to_string() } else { String::new() }, f.clone(), pal.text);
            cell(p, x0, y, &cols[6], &years[i], f.clone(), pal.muted);
            let note = tr.get(&m.uci).map(|x| if is_rising(x) { tv("more often in {year}", &[("year", &x.year.to_string())]) } else if is_falling(x) { tv("less often in {year}", &[("year", &x.year.to_string())]) } else { String::new() }).unwrap_or_default();
            cell(p, x0, y, &cols[7], &note, f.clone(), pal.muted);
            y += ROW;
        }
    }
    if !r.plans.is_empty() {
        y += h3(p, pal, x0, y, &t("Plans"));
        let note = t("Where the pieces and pawns of this position stand 12 moves later, or stood when they were captured, and the usual way there. Green and red scores differ from the other games by more than chance explains; the plan need not be the reason.");
        let g = gfx::galley_lines(p, &note, gfx::font(12.0, 400), pal.muted, w, 17.4);
        let nh = g.rows.len() as f32 * 17.4;
        gfx::paint_lines(p, x0, y, 17.4, 12.0, g, pal.muted);
        y += nh + 4.0;
        for white in [true, false] {
            let list: Vec<&Plan> = r.plans.iter().filter(|x| x.white == white).collect();
            if list.is_empty() { continue; }
            let sname = if white { t("White") } else { t("Black") };
            y += h4(p, pal, x0, y, &if white { t("Plans of White") } else { t("Plans of Black") }, 8.0);
            let labels: Vec<String> = list.iter().map(|x| plan_text(x)).collect();
            let link = t("Model game");
            let cols = layout(vec![
                Col { head: String::new(), w: text_w(p, &labels, &fb).max(120.0), right: false, tip: String::new() },
                Col { head: t("Games"), w: 70.0, right: true, tip: String::new() },
                Col { head: t("Share"), w: 60.0, right: true, tip: String::new() },
                Col { head: t("Results"), w: 90.0, right: false, tip: String::new() },
                Col { head: sname.clone(), w: 70.0, right: true, tip: tv("{sideName}’s score in the games with this plan", &[("sideName", &sname)]) },
                Col { head: t("Others"), w: 80.0, right: true, tip: tv("{sideName}’s score in the other games", &[("sideName", &sname)]) },
                Col { head: t("Moves"), w: 80.0, right: true, tip: t("How many moves it takes on average") },
                Col { head: String::new(), w: 0.0, right: true, tip: String::new() },
            ], w);
            y += table_head(kit, p, pal, x0, y, &cols, if white { "or-pw" } else { "or-pb" });
            for (i, x) in list.iter().enumerate() {
                let rr = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, ROW));
                // the row draws the way on the board, and the link at its end opens the game
                if !x.squares.is_empty() {
                    let resp = kit.hit(rr, ("or-plan", white, i), true).on_hover_text(t("Draw it on the board with arrows"));
                    if resp.hovered() { p.rect_filled(rr, 0.0, pal.panel2); }
                    if resp.clicked() { *act = Act::Draw(x.squares.clone(), x.white); }
                }
                let (a, b) = plan_scores(r, x);
                let col = match plan_stands_out(r, x) { Some(true) => pal.good, Some(false) => pal.blunder, None => pal.text };
                cell(p, x0, y, &cols[0], &labels[i], fb.clone(), gold);
                cell(p, x0, y, &cols[1], &format_int(x.r.n as i64), f.clone(), pal.text);
                cell(p, x0, y, &cols[2], &pct0(x.r.n as f64 / r.total.n.max(1) as f64 * 100.0), f.clone(), pal.text);
                rep_bar(p, pal, x0 + cols[3].1 + 5.0, y + ROW / 2.0, &x.r);
                cell(p, x0, y, &cols[4], &a.map(pct0).unwrap_or_default(), f.clone(), col);
                cell(p, x0, y, &cols[5], &b.map(pct0).unwrap_or_else(|| "–".into()), f.clone(), pal.muted);
                cell(p, x0, y, &cols[6], &x.moves.to_string(), f.clone(), pal.muted);
                let lw = gfx::text_width(p, &link, fb.clone());
                let lr = Rect::from_min_size(Pos2::new(x0 + w - 5.0 - lw, y), Vec2::new(lw, ROW));
                let resp = kit.hit(lr, ("or-plan-game", white, i), true).on_hover_text(tv("A win of {sideName} with this plan by the highest rated players, if there is one", &[("sideName", &sname)]));
                gfx::text_in_line(p, lr.left(), y + 4.0, LH, &link, fb.clone(), if resp.hovered() { pal.accent } else { pal.text });
                if resp.clicked() { *act = Act::Game(x.gid, x.ply); }
                y += ROW;
            }
        }
    }
    if !r.bands.is_empty() {
        y += h3(p, pal, x0, y, &t("By rating"));
        let note = tv("{sideName}’s score after each move, by the Elo of the {side} player; games in brackets.", &[("sideName", &side), ("side", &side.to_lowercase())]);
        let g = gfx::galley_lines(p, &note, gfx::font(12.0, 400), pal.muted, w, 17.4);
        let nh = g.rows.len() as f32 * 17.4;
        gfx::paint_lines(p, x0, y, 17.4, 12.0, g, pal.muted);
        y += nh + 12.0;
        let labels = band_labels();
        let mlabels: Vec<String> = r.moves.iter().take(6).map(|m| local_line(&move_label(&r.fen, &m.san))).collect();
        let mut cv = vec![Col { head: t("Move"), w: text_w(p, &mlabels, &fb).max(70.0), right: false, tip: String::new() }];
        for l in &labels { cv.push(Col { head: l.clone(), w: 100.0, right: true, tip: String::new() }); }
        cv.push(Col { head: t("First played"), w: 0.0, right: false, tip: String::new() });
        let cols = layout(cv, w);
        y += table_head(kit, p, pal, x0, y, &cols, "or-eb");
        for (i, m) in r.moves.iter().take(6).enumerate() {
            cell(p, x0, y, &cols[0], &mlabels[i], fb.clone(), gold);
            let b = r.bands.get(&m.uci).copied().unwrap_or([None; 4]);
            for k in 0..4 {
                let (txt, col) = match b[k].and_then(|x| mover_score(&x, r.mover).map(|v| (x, v))) {
                    Some((x, v)) => (format!("{} ({})", pct0(v), x.n), if x.n < 10 { pal.muted } else { pal.text }),
                    None => ("–".to_string(), pal.text),
                };
                cell(p, x0, y, &cols[1 + k], &txt, f.clone(), col);
            }
            if let Some(fp) = r.first.get(&m.uci) {
                let year: String = fp.date.chars().take(4).filter(|c| c.is_ascii_digit()).collect();
                let label = format!("{} – {}{}", fp.white, fp.black, if year.len() == 4 { format!(", {year}") } else { String::new() });
                let (c, x) = &cols[5];
                let s = gfx::ellipsize(p, &label, &fb, c.w - 10.0);
                let tr = gfx::text_in_line(p, x0 + x + 5.0, y + 4.0, LH, &s, fb.clone(), pal.text);
                let resp = kit.hit(tr, ("or-first", i), true).on_hover_text(format!("{label}\n{}", t("Open the game at the report’s position")));
                if resp.hovered() { gfx::text_in_line(p, x0 + x + 5.0, y + 4.0, LH, &s, fb.clone(), pal.accent); }
                if resp.clicked() { *act = Act::Game(fp.gid, 0); }
            }
            y += ROW;
        }
    }
    if !r.lines.is_empty() {
        y += h3(p, pal, x0, y, &t("Main lines"));
        for (i, l) in r.lines.iter().enumerate() {
            let rr = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, ROW));
            let resp = kit.hit(rr, ("or-line", i), true).on_hover_text(t("Play this line on the board"));
            if resp.hovered() { gfx::fill_rect(p, rr, 4.0, pal.panel2); }
            if resp.clicked() { *act = Act::Play(line_uci(&r.fen, &l.sans)); }
            let cnt = tn("{n} game", "{n} games", l.n as i64, &[]);
            let cw = gfx::text_width(p, &cnt, gfx::font(12.0, 400));
            let txt = gfx::ellipsize(p, &local_line(&number_line(&r.fen, &l.sans)), &f, w - 10.0 - cw - 16.0);
            gfx::text_in_line(p, x0 + 5.0, y + 4.0, LH, &txt, f.clone(), pal.text);
            gfx::text_in_line(p, x0 + w - 5.0 - cw, y + 4.0, LH, &cnt, gfx::font(12.0, 400), pal.muted);
            y += ROW;
        }
    }
    let has_chart = r.years.iter().filter(|y| y.r.n >= 10).count() >= 2 && r.moves.len() >= 2;
    if has_chart {
        y += h3(p, pal, x0, y, &t("Choice by year"));
        y += 10.0 + trend_chart(kit, p, pal, x0, y + 10.0, w, r);
    }
    if !r.endgames.is_empty() {
        y += h3(p, pal, x0, y, &t("Endgames reached"));
        let cols = layout(vec![
            Col { head: t("First endgame of the game"), w: 0.0, right: false, tip: String::new() },
            Col { head: t("Games"), w: 70.0, right: true, tip: String::new() },
            Col { head: t("Share"), w: 60.0, right: true, tip: String::new() },
            Col { head: t("Results"), w: 90.0, right: false, tip: String::new() },
            Col { head: t("White"), w: 70.0, right: true, tip: String::new() },
        ], w.min(640.0));
        y += table_head(kit, p, pal, x0, y, &cols, "or-eg");
        for e in &r.endgames {
            cell(p, x0, y, &cols[0], &endgame_label(&e.kind), f.clone(), if e.kind == "none" { pal.muted } else { pal.text });
            cell(p, x0, y, &cols[1], &format_int(e.r.n as i64), f.clone(), pal.text);
            cell(p, x0, y, &cols[2], &pct0(e.r.n as f64 / r.total.n.max(1) as f64 * 100.0), f.clone(), pal.text);
            rep_bar(p, pal, x0 + cols[3].1 + 5.0, y + ROW / 2.0, &e.r);
            cell(p, x0, y, &cols[4], &mover_score(&e.r, 'w').map(pct0).unwrap_or_default(), f.clone(), pal.text);
            y += ROW;
        }
    }
    // ---- Players, in two columns
    if !r.players_w.is_empty() || !r.players_b.is_empty() {
        y += h3(p, pal, x0, y, &t("Players"));
        let cw = (w - 22.0) / 2.0;
        let mut hmax: f32 = 0.0;
        for (k, (c, list)) in [('w', &r.players_w), ('b', &r.players_b)].iter().enumerate() {
            let cx = x0 + k as f32 * (cw + 22.0);
            let mut cy = y + h4(p, pal, cx, y, &if *c == 'w' { t("With White") } else { t("With Black") }, 4.0);
            if list.is_empty() { gfx::text_in_line(p, cx, cy, 17.4, &t("No names."), gfx::font(12.0, 400), pal.muted); cy += 17.4; }
            let cols = layout(vec![
                Col { head: String::new(), w: 0.0, right: false, tip: String::new() }, Col { head: String::new(), w: 44.0, right: true, tip: String::new() },
                Col { head: String::new(), w: 48.0, right: true, tip: String::new() }, Col { head: String::new(), w: 52.0, right: true, tip: String::new() },
            ], cw);
            for pl in list.iter() {
                cell(p, cx, cy, &cols[0], &pl.name, f.clone(), pal.text);
                cell(p, cx, cy, &cols[1], &pl.n.to_string(), f.clone(), pal.text);
                cell(p, cx, cy, &cols[2], &pct0(pl.score2 as f64 / 2.0 / pl.n.max(1) as f64 * 100.0), f.clone(), pal.text);
                cell(p, cx, cy, &cols[3], &if pl.elo > 0 { pl.elo.to_string() } else { String::new() }, f.clone(), pal.muted);
                cy += ROW;
            }
            hmax = hmax.max(cy - y);
        }
        y += hmax;
    }
    let titles = [t("Strongest players"), t("Most recent"), t("Short decisive games"), t("The lower rated player won")];
    if r.games.iter().any(|g| !g.is_empty()) {
        y += h3(p, pal, x0, y, &t("Games to look at"));
        let mut first = true;
        for (k, list) in r.games.iter().enumerate() {
            if list.is_empty() { continue; }
            y += h4(p, pal, x0, y, &titles[k], if first { 4.0 } else { 12.0 });
            first = false;
            let cols = layout(vec![
                Col { head: String::new(), w: 0.0, right: false, tip: String::new() }, Col { head: String::new(), w: 60.0, right: true, tip: String::new() },
                Col { head: String::new(), w: 90.0, right: true, tip: String::new() }, Col { head: String::new(), w: 96.0, right: true, tip: String::new() },
            ], w);
            for (i, g) in list.iter().enumerate() {
                let rr = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, ROW));
                let resp = kit.hit(rr, ("or-gm", k, i), true).on_hover_text(t("Open the game at the report’s position"));
                if resp.hovered() { p.rect_filled(rr, 0.0, pal.panel2); }
                if resp.clicked() { *act = Act::Game(g.gid, g.ply); }
                let names = format!("{}{} – {}{}", g.white, if g.welo.is_empty() { String::new() } else { format!(" {}", g.welo) }, g.black, if g.belo.is_empty() { String::new() } else { format!(" {}", g.belo) });
                cell(p, x0, y, &cols[0], &names, f.clone(), pal.text);
                cell(p, x0, y, &cols[1], &g.result.replace("1/2-1/2", "½–½"), f.clone(), pal.text);
                cell(p, x0, y, &cols[2], &tn("{n} move", "{n} moves", (g.len + 1) / 2, &[]), f.clone(), pal.muted);
                cell(p, x0, y, &cols[3], &g.date.replace(".??", ""), f.clone(), pal.muted);
                y += ROW;
            }
        }
    }
    y += 12.0;
    let note = t("Click a move or a line to play it on the board, a game to open it. Transpositions count: a game is read from the first time it reaches the position. Endgame: the first position in which both sides have at most 13 points of pieces (queen 9, rook 5, bishop and knight 3).");
    let g = gfx::galley_lines(p, &note, gfx::font(12.0, 400), pal.muted, w, 17.4);
    let nh = g.rows.len() as f32 * 17.4;
    gfx::paint_lines(p, x0, y, 17.4, 12.0, g, pal.muted);
    y += nh;
    y - top
}

/// The piece letters of the interface language in a sentence. Only words that look like moves ("12.Nf3", "2...d6")
/// are changed.
fn local_line_text(s: &str) -> String {
    s.split(' ').map(|tok| {
        let i = tok.rfind('.').map(|i| i + 1).unwrap_or(0);
        if i > 0 && tok[..i].trim_end_matches('.').chars().all(|c| c.is_ascii_digit()) && !tok[..i].trim_end_matches('.').is_empty() { format!("{}{}", &tok[..i], local_san(&tok[i..])) } else { tok.to_string() }
    }).collect::<Vec<_>>().join(" ")
}

impl RsApp {
    /// Tools → "Opening report for the board position…" and the Report button of the tree. src: the games the
    /// tree shows. The open database comes first when there is one, unless the user looks at another source.
    pub(super) fn open_opening_report(&mut self, ctx: Option<&egui::Context>, src: Src) {
        if self.db.or_job.is_some() || self.db.wait.is_some() { return; }
        let fen = self.game.pos().to_fen();
        let db_ok = self.db.total > 0 && self.db.be.ready();
        if db_ok && (src == Src::Db || src == Src::Gm && self.tree.gm_failed()) {
            let name = { let n = self.db.title_text().to_string(); if n.is_empty() { t("Open database") } else { n } };
            let sub = format!("{name}{}", if self.db.view < self.db.total { t(" (the filtered list)") } else { String::new() });
            self.db.wait = Some((t("Opening report"), tv("Reading the games of “{name}”…", &[("name", &name)])));
            if !self.db_openrep_request(fen, sub) { self.db.wait = None; self.show_toast(&t("The opening report needs the database core of rsengine; it is not running for this database."), true); }
            return;
        }
        // without an open database, the menu Tools uses the titled players' games
        let src = if src == Src::Db { Src::Gm } else { src };
        let name = if src == Src::Am { self.am_title() } else { t("Titled players' games") };
        if src == Src::Am {
            self.db.wait = Some((t("Opening report"), tv("Reading the games of “{name}”…", &[("name", &name)])));
            self.db.or_job = Some(OrJob::Wait(src, fen));
            return;
        }
        if let Some(c) = ctx { self.gm_start_pub(c); }
        if self.tree.gm_failed() { self.show_toast(&t("Open a database first (the titled players' games could not be loaded)."), true); return; }
        self.db.wait = Some((t("Opening report"), tv("Reading the games of “{name}”…", &[("name", &name)])));
        self.db.or_job = Some(OrJob::Wait(src, fen));
    }

    pub(super) fn or_core(&mut self, src: Src) -> &mut crate::rsdb::Rsdb { if src == Src::Am { &mut self.tree.am.be } else { &mut self.tree.gm } }

    /// For the titled players' and the amateur games: waits until their file is open, sends the request and takes the answer, or a
    /// game to open.
    pub(super) fn openrep_pump(&mut self, ctx: &egui::Context) {
        let Some(job) = self.db.or_job.clone() else { return };
        // the core may have been stopped meanwhile, because the file got new games
        if let OrJob::Wait(src, _) = job { self.source_start(ctx, src == Src::Am); }
        match job {
            OrJob::Wait(Src::Am, fen) => {
                if !self.tree.am.error.is_empty() { self.db.or_job = None; self.db.wait = None; let e = self.tree.am.error.clone(); self.show_toast(&e, true); return; }
                if self.tree.am.ready {
                    match self.tree.am.be.request("openrep", &[&fen]) {
                        Some(id) => self.db.or_job = Some(OrJob::Report(Src::Am, id, fen)),
                        None => { self.db.or_job = None; self.db.wait = None; }
                    }
                }
            }
            OrJob::Wait(_, fen) => {
                if self.tree.gm_failed() { self.db.or_job = None; self.db.wait = None; self.show_toast(&t("Open a database first (the titled players' games could not be loaded)."), true); return; }
                if self.tree.gm_is_open() {
                    match self.tree.gm.request("openrep", &[&fen]) {
                        Some(id) => self.db.or_job = Some(OrJob::Report(Src::Gm, id, fen)),
                        None => { self.db.or_job = None; self.db.wait = None; }
                    }
                }
            }
            OrJob::Report(src, id, fen) => {
                let name = if src == Src::Am { self.am_title() } else { t("Titled players' games") };
                if let Some(r) = self.or_core(src).take(id) { self.db.or_job = None; self.openrep_answer(fen, name, src, r); }
            }
            OrJob::Game(src, id, ply) => {
                if let Some(r) = self.or_core(src).take(id) {
                    self.db.or_job = None;
                    match r {
                        Ok(r) => {
                            let text = r.rows.iter().map(|f| f.get(1).cloned().unwrap_or_default()).collect::<Vec<_>>().join("\n");
                            if self.open_pgn_text(&text, "") {
                                self.mark_clean();
                                if ply > 0 { let mut n = self.game.root; for _ in 0..ply { match self.game.node(n).children.first() { Some(&c) => n = c, None => break } } self.game.go_to(n); self.changed_pub(); }
                                self.view = super::View::Analysis;
                            }
                        }
                        Err(e) => self.show_toast(&tv("Could not open the game: {message}", &[("message", &e)]), true),
                    }
                }
            }
        }
    }

    pub(super) fn openrep_answer(&mut self, fen: String, sub: String, src: Src, r: Result<crate::rsdb::Reply, String>) {
        self.db.wait = None;
        let r = match r { Ok(r) => r, Err(e) => { self.show_toast(&tv("Could not build the report: {message}", &[("message", &e)]), true); return; } };
        let rep = parse_report(&r.rows, &r.info, &fen);
        self.db.openrep = Some(OpenRep { rep, sub, src, content_h: 600.0 });
    }

    /// Plays UCI moves from the position of the report, but only while the board still shows it.
    fn openrep_play(&mut self, fen: &str, ucis: &[String]) -> bool {
        if self.game.pos().to_fen() != fen { self.show_toast(&t("The board has moved on; go back to the report’s position first"), false); return false; }
        // a running game, match or exercise takes its moves only from its players
        let over = matches!(&self.md.mode, super::modes::Mode::Play(p) if p.over);
        if self.run.is_some() || !self.in_analysis() && !over {
            let why = self.busy_reason().unwrap_or_else(|| t("Analysis is off during a game or match"));
            self.show_toast(&why, false);
            return false;
        }
        let (start, had) = (self.game.current, self.game.nodes.len());
        self.snapshot();
        for u in ucis { let at = self.game.current; if self.game.play_uci(u, at).is_none() { break; } }
        if self.game.nodes.len() == had { self.ed.undo.pop(); }
        let any = self.game.current != start;
        if any { self.changed_struct_pub(); }
        any
    }

    /// Draws the way of a piece on the board, White's in green and Black's in blue. The arrows belong to the position,
    /// like the ones drawn with the mouse.
    fn openrep_draw(&mut self, fen: &str, way: &[(u8, bool)], white: bool) -> bool {
        if self.game.pos().to_fen() != fen { self.show_toast(&t("The board has moved on; go back to the report’s position first"), false); return false; }
        let color = if white { ShapeColor::Green } else { ShapeColor::Blue };
        let at = self.game.current;
        if self.in_analysis() { self.snapshot(); }
        let shapes = &mut self.game.node_mut(at).shapes;
        for w in way.windows(2) {
            let sh = Shape { from: w[0].0, to: w[1].0, color };
            if !shapes.contains(&sh) { shapes.push(sh); }
        }
        self.changed_struct_pub();
        self.view = super::View::Analysis;
        true
    }

    /// The dialog "Opening report: {sub}". Without games it shows only a note and the moves of the opening book.
    pub(super) fn openrep_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.openrep.clone() else { return };
        let pal = self.pal;
        let title = tv("Opening report: {sub}", &[("sub", &d.sub)]);
        let mut act = Act::None;
        if d.rep.total.n == 0 {
            // no games from here: the summary, a note and the moves of the opening book, in a dialog of normal width
            let w = 460.0f32.min(full.width() - 40.0);
            let bw = w - 42.0;
            let p0 = ui.painter().clone();
            let sline = summary_lines(&d.rep).join(" ");
            let sg = gfx::galley_lines(&p0, &sline, gfx::font(14.0, 400), pal.text, bw - 16.0, 14.0 * 1.45);
            let filtered = d.sub.ends_with(&t(" (the filtered list)"));
            let note = if filtered { t("Only the games of the filtered list were read; clear the filter to read the whole database.") } else { t("Transpositions count: a game is read from the first time it reaches the position.") };
            let ng = gfx::galley_lines(&p0, &note, gfx::font(12.0, 400), pal.muted, bw, 17.4);
            let book = Position::from_fen(&d.rep.fen, false).map(|p| crate::eco::book_moves(&p)).unwrap_or_default();
            let book: Vec<_> = book.into_iter().take(12).collect();
            let sh = 20.0 + sg.rows.len() as f32 * 14.0 * 1.45;
            let nh = 12.0 + ng.rows.len() as f32 * 17.4;
            let bh = if book.is_empty() { 0.0 } else { 16.0 + 15.0 * 1.45 + 6.0 + book.len() as f32 * ROW };
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "openrep", &title, w, sh + nh + bh, &[t("Close")]);
            let p = ui.painter().clone().with_layer_id(layer);
            p.rect_filled(Rect::from_min_size(body.min, Vec2::new(2.0, sh)), 0.0, pal.line);
            gfx::paint_lines(&p, body.left() + 16.0, body.top() + 10.0, 14.0 * 1.45, 14.0, sg, pal.text);
            gfx::paint_lines(&p, body.left(), body.top() + sh + 12.0, 17.4, 12.0, ng, pal.muted);
            if !book.is_empty() {
                let mut svg = std::mem::take(&mut self.svg);
                let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
                let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
                let mut y = body.top() + sh + nh;
                y += h3(&p, &pal, body.left(), y, &t("Theory from the opening book"));
                for (i, b) in book.iter().enumerate() {
                    let rr = Rect::from_min_size(Pos2::new(body.left(), y), Vec2::new(body.width(), ROW));
                    let resp = kit.hit(rr, ("or-book", i), true).on_hover_text(t("Play this move on the board"));
                    if resp.hovered() { gfx::fill_rect(&p, rr, 4.0, pal.panel2); }
                    if resp.clicked() { act = Act::Play(vec![b.uci.clone()]); }
                    let san = local_line(&move_label(&d.rep.fen, &b.san));
                    let sr = gfx::text_in_line(&p, rr.left() + 5.0, y + 4.0, LH, &san, gfx::font(13.0, 600), pal.text);
                    let ew = gfx::text_width(&p, &b.eco, gfx::font(12.0, 400));
                    gfx::text_in_line(&p, rr.right() - 5.0 - ew, y + 4.0, LH, &b.eco, gfx::font(12.0, 400), pal.faint);
                    let nm = gfx::ellipsize(&p, &b.name, &gfx::font(12.5, 400), rr.right() - 5.0 - ew - 10.0 - (sr.right() + 10.0));
                    gfx::text_in_line(&p, sr.right() + 10.0, y + 4.0, LH, &nm, gfx::font(12.5, 400), pal.muted);
                    y += ROW;
                }
                drop(cui);
                self.svg = svg;
            }
            if let Act::Play(u) = act { let fen = d.rep.fen.clone(); if self.openrep_play(&fen, &u) { self.db.openrep = None; } return; }
            if close || clicked.is_some() { self.db.openrep = None; }
            return;
        }
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "openrep", &title, 860.0, d.content_h, &[t("Copy as text"), t("Close")]);
        let mut svg = std::mem::take(&mut self.svg);
        let clip = body.expand2(Vec2::new(20.0, 16.0));
        let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(clip));
        cui.set_clip_rect(clip);
        let content_h = egui::ScrollArea::vertical().id_salt("openrep-scroll").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
            let top = ui.cursor().min.y + 16.0;
            let p = ui.painter().clone();
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            let h = report_body(&mut kit, &p, &pal, body.left(), body.width(), top, &d, &mut act);
            kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(body.left(), top - 16.0), Vec2::new(body.width(), h + 32.0)), egui::Sense::hover());
            h
        }).inner;
        drop(cui);
        self.svg = svg;
        d.content_h = content_h;
        if clicked == Some(0) { act = Act::Copy; }
        let (fen, src) = (d.rep.fen.clone(), d.src);
        let text = report_text(&d.rep, &d.sub);
        self.db.openrep = Some(d);
        match act {
            Act::Play(u) => { if self.openrep_play(&fen, &u) { self.db.openrep = None; } }
            Act::Game(gid, ply) => {
                self.db.openrep = None;
                if src != Src::Db { if let Some(id) = self.or_core(src).request("game", &[&gid.to_string()]) { self.db.or_job = Some(OrJob::Game(src, id, ply)); } }
                else { self.db_open_gid(gid, ply); }
            }
            Act::Draw(way, white) => { if self.openrep_draw(&fen, &way, white) { self.db.openrep = None; } }
            Act::Copy => { ui.ctx().copy_text(text); self.show_toast(&tv("{what} copied", &[("what", &t("Report"))]), false); }
            Act::None => {}
        }
        if close || clicked == Some(1) { self.db.openrep = None; }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn row(s: &str) -> Vec<String> { s.split('\t').map(|x| x.to_string()).collect() }
    const FEN: &str = "rnbqkbnr/pp1ppppp/8/2p5/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2";

    fn sample() -> Report {
        let rows = vec![
            row("mv\td7d6\td6\t60\t25\t20\t15\t2650\t2025\t2026"), row("mv\tb8c6\tNc6\t40\t10\t20\t10\t2600\t2025\t2026"),
            row("ln\td7d6\t30\td6\td4\tcxd4\tNxd4"), row("yr\t2025\t50\t20\t20\t10"), row("yr\t2026\t50\t15\t20\t15"),
            row("ym\t2025\td7d6\t20"), row("ym\t2026\td7d6\t40"), row("ym\t2025\tb8c6\t30"), row("ym\t2026\tb8c6\t10"),
            row("eg\tnone\t40\t10\t20\t10"), row("eg\trook\t60\t25\t20\t15"), row("pl\tw\tCarlsen, M.\t5\t7\t2830"),
            row("gm\ttop\t4\tA\tB\t2800\t2700\t1-0\t2025.01.01\tWch\t3\t80"), row("eb\t3\td7d6\t20\t5\t10\t5"), row("fp\td7d6\t9\tX\tY\t2025.02.??\tE"),
            row("pn\tw\tN\tb1 c3 xd5\t20\t15\t4\t1\t6\t18\t7\t3"), row("pn\tb\tOOO\t-\t10\t3\t4\t3\t8\t10\t8\t3"), row("pn\tb\tN\tz9\t10\t3\t4\t3\t8\t10\t8\t3"),
        ];
        let info: Vec<String> = "100 35 40 25 2620 2025 2026 3 b".split(' ').map(|x| x.to_string()).collect();
        parse_report(&rows, &info, FEN)
    }

    #[test]
    fn parses_the_rows() {
        let r = sample();
        assert_eq!(r.mover, 'b');
        assert_eq!(r.total, W4 { n: 100, w: 35, d: 40, l: 25 });
        assert_eq!(r.moves.len(), 2);
        assert_eq!(r.endgames[0].kind, "rook");
        assert_eq!(r.endgames[1].kind, "none");
        assert_eq!(r.players_w[0].score2, 7);
        assert_eq!(r.games[0][0].gid, 4);
        assert!(r.bands["d7d6"][3].is_some());
        assert_eq!(r.first["d7d6"].gid, 9);
    }

    #[test]
    fn plans_have_a_way_and_two_scores() {
        let r = sample();
        assert_eq!(r.plans.len(), 2); // the way that cannot be read is left out
        assert_eq!(plan_text(&r.plans[0]), "Nb1–c3–xd5");
        assert_eq!(plan_text(&r.plans[1]), "O-O-O");
        assert_eq!((r.plans[0].gid, r.plans[0].ply, r.plans[0].moves), (7, 3, 6));
        // 17 of 20, and 38 of the other 80
        let (a, b) = plan_scores(&r, &r.plans[0]);
        assert_eq!((a.unwrap().round(), b.unwrap().round()), (85.0, 48.0));
        assert_eq!(plan_stands_out(&r, &r.plans[0]), Some(true));
        assert_eq!(plan_stands_out(&r, &r.plans[1]), None);
        assert!(report_text(&r, "Test").contains("Nb1–c3–xd5"));
    }

    #[test]
    fn labels_lines_and_scores() {
        assert_eq!(move_label(FEN, "d6"), "2...d6");
        let sans: Vec<String> = ["d6", "d4", "cxd4", "Nxd4"].iter().map(|s| s.to_string()).collect();
        assert_eq!(number_line(FEN, &sans), "2...d6 3.d4 cxd4 4.Nxd4");
        assert_eq!(line_uci(FEN, &sans), vec!["d7d6", "d2d4", "c5d4", "f3d4"]);
        let r = sample();
        // Black is to move, so this is Black's score after d6: 100 - (25 + 10) / 60
        assert_eq!(mover_score(&r.moves[0].r, 'b').map(|v| v.round()), Some(42.0));
        let tr = trends(&r);
        assert!(is_rising(&tr[0]));
        assert!(is_falling(&tr[1]));
        let s = summary_lines(&r);
        assert!(s[0].starts_with("100 games from 2025 to 2026"));
        assert!(report_text(&r, "Test").contains("2...d6 3.d4 cxd4 4.Nxd4"));
    }

    #[cfg(unix)]
    #[test]
    fn a_line_of_the_report_is_played_on_the_analysis_board_only() {
        let (mut a, dir, _one) = crate::app::tabs::tests::app();
        let line: Vec<String> = ["e2e4", "e7e5", "g1f3"].iter().map(|s| s.to_string()).collect();
        a.reset_board();
        let start = a.game.pos().to_fen();
        assert!(a.openrep_play(&start, &line) && a.game.mainline().len() == 3);
        // Ctrl+Z takes the line back as one step
        a.undo();
        assert!(a.game.mainline().is_empty());
        a.s.engine_path = "/bin/cat".into(); // stands in for an engine that never answers
        a.start_play(&egui::Context::default(), crate::chess::position::Color::W, 60000.0, 0.0, 0, 0, (start.clone(), vec![]), false, crate::engines::BUILTIN, None);
        assert!(!a.in_analysis() && a.game.pos().to_fen() == start);
        assert!(!a.openrep_play(&start, &line) && a.game.mainline().is_empty());
        let _ = std::fs::remove_dir_all(dir);
    }
}

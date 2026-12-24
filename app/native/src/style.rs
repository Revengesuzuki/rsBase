// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The style report. It turns the rows of the database core's "style" command (cmd_style in rsdb.cpp) into figures
//! for the player dossier: each figure next to the same one for the whole database, a short summary, and plain text
//! for "Copy as text". Every figure is a count from the main lines, made without an engine.

use crate::i18n::{t, tn, tv};

/// The risk index needs this many games of the player; below that the database core sends an empty one.
pub const STYLE_MIN_GAMES: u64 = 20;

/// The fields of one "sg" row, in order
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Group {
    pub n: f64, pub w: f64, pub d: f64, pub l: f64, pub dec_plies: f64, pub dec_n: f64, pub draw_plies: f64, pub draw_n: f64,
    pub short_dec: f64, pub short_draw: f64, pub sac_own: f64, pub sac_opp: f64, pub opp_castle: f64, pub ks_own: f64,
    pub ks_opp: f64, pub queens_early: f64, pub eg_n: f64, pub eg_score2: f64, pub eg_known: f64,
}

impl Group {
    fn from_fields(f: &[String]) -> Group {
        let v = |i: usize| f.get(i).and_then(|x| x.parse::<f64>().ok()).unwrap_or(0.0);
        Group { n: v(0), w: v(1), d: v(2), l: v(3), dec_plies: v(4), dec_n: v(5), draw_plies: v(6), draw_n: v(7), short_dec: v(8), short_draw: v(9),
            sac_own: v(10), sac_opp: v(11), opp_castle: v(12), ks_own: v(13), ks_opp: v(14), queens_early: v(15), eg_n: v(16), eg_score2: v(17), eg_known: v(18) }
    }
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Wdl { pub label: String, pub kind: String, pub up_to: u32, pub n: u64, pub w: u64, pub d: u64, pub l: u64 }

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Beauty { pub gid: u32, pub stars: u32, pub points: u32, pub ply: i64, pub white: String, pub black: String, pub welo: u32, pub belo: u32, pub result: String, pub date: String, pub event: String }

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Style { pub name: String, pub games: u64, pub all: Group, pub base: Group, pub risk: Option<i64>, pub endgames: Vec<Wdl>, pub lengths: Vec<Wdl>, pub beauty: Vec<Beauty> }

/// A figure: the value of the player, that of the database, and "more" or "less" when they clearly differ
#[derive(Clone, Debug, PartialEq)]
pub struct Figure { pub key: &'static str, pub label: String, pub words: String, pub mine: Option<f64>, pub db: Option<f64>, pub note: &'static str, pub unit: Option<String> }

/// The name of a type of endgame
pub fn endgame_label(k: &str) -> String {
    let s = match k {
        "rook-minor" => "Rooks and minor pieces", "rook" => "Rook endgames", "queen-other" => "Queens with other pieces", "queen" => "Queen endgames",
        "minor" => "Minor-piece endgames", "bishops" => "Bishop endgames", "bishops-opposite" => "Opposite-coloured bishops", "knights" => "Knight endgames",
        "bishop-knight" => "Bishop against knight", "rook-vs-minor" => "Rook against minor pieces", "piece-vs-pawns" => "Pieces against pawns",
        "pawn" => "Pawn endgames", "other" => "Other endgames", "none" => "No endgame", _ => return k.to_string(),
    };
    t(s)
}

pub fn parse(rows: &[Vec<String>], info: &[String]) -> Style {
    let mut out = Style { name: info.first().cloned().unwrap_or_default(), games: info.get(1).and_then(|x| x.parse().ok()).unwrap_or(0), ..Default::default() };
    let u = |f: &Vec<String>, i: usize| f.get(i).and_then(|x| x.parse::<u64>().ok()).unwrap_or(0);
    for f in rows {
        match f.first().map(|s| s.as_str()) {
            Some("sg") => {
                let g = Group::from_fields(&f[2.min(f.len())..]);
                match f.get(1).map(|s| s.as_str()) { Some("all") => out.all = g, Some("base") => out.base = g, _ => {} }
            }
            Some("rk") => out.risk = f.get(1).filter(|x| !x.is_empty()).and_then(|x| x.parse::<f64>().ok()).map(|x| x.round() as i64),
            Some("seg") => { let k = f.get(1).cloned().unwrap_or_default(); out.endgames.push(Wdl { label: endgame_label(&k), kind: k, up_to: 0, n: u(f, 2), w: u(f, 3), d: u(f, 4), l: u(f, 5) }); }
            Some("sl") => out.lengths.push(Wdl { label: String::new(), kind: String::new(), up_to: u(f, 1) as u32, n: u(f, 2), w: u(f, 3), d: u(f, 4), l: u(f, 5) }),
            Some("sb") => {
                let s = |i: usize| f.get(i).cloned().unwrap_or_default();
                out.beauty.push(Beauty { gid: u(f, 1) as u32, stars: u(f, 2) as u32, points: u(f, 3) as u32, ply: f.get(4).and_then(|x| x.parse().ok()).unwrap_or(0),
                    white: s(5), black: s(6), welo: u(f, 7) as u32, belo: u(f, 8) as u32, result: s(9), date: s(10), event: s(11) });
            }
            _ => {}
        }
    }
    out.endgames.sort_by(|a, b| ((a.kind == "none") as u8).cmp(&((b.kind == "none") as u8)).then(b.n.cmp(&a.n)));
    out
}

fn pct(x: f64, n: f64) -> Option<f64> { if n > 0.0 { Some(100.0 * x / n) } else { None } }
fn moves(plies: f64, n: f64) -> Option<f64> { if n > 0.0 { Some((plies / n / 2.0).round()) } else { None } }

pub fn note_text(f: &Figure) -> String { match f.note { "more" => t("more often"), "less" => t("less often"), _ => String::new() } }

pub fn figures(st: &Style) -> Vec<Figure> {
    let (p, b) = (&st.all, &st.base);
    let enough = p.n >= STYLE_MIN_GAMES as f64;
    let rows: [(&'static str, &str, &str, Option<f64>, Option<f64>); 11] = [
        ("decisive", "Decisive games", "decisive games", pct(p.dec_n, p.n), pct(b.dec_n, b.n)),
        ("shortDraw", "Draws in 25 moves or less", "short draws", pct(p.short_draw, p.n), pct(b.short_draw, b.n)),
        ("shortDec", "Decided in 30 moves or less", "games decided in 30 moves", pct(p.short_dec, p.n), pct(b.short_dec, b.n)),
        ("sacOwn", "Sacrificed material", "sacrifices", pct(p.sac_own, p.n), pct(b.sac_own, b.n)),
        ("sacOpp", "Faced a sacrifice", "sacrifices by the opponent", pct(p.sac_opp, p.n), pct(b.sac_opp, b.n)),
        ("ksOwn", "Attacked the enemy king", "attacks on the enemy king", pct(p.ks_own, p.n), pct(b.ks_own, b.n)),
        ("ksOpp", "King came under attack", "attacks on the player’s king", pct(p.ks_opp, p.n), pct(b.ks_opp, b.n)),
        ("oppCastle", "Kings on opposite wings", "kings on opposite wings", pct(p.opp_castle, p.n), pct(b.opp_castle, b.n)),
        ("queensEarly", "Queens off by move 20", "early queen trades", pct(p.queens_early, p.n), pct(b.queens_early, b.n)),
        ("egN", "Reached an endgame", "endgames", pct(p.eg_n, p.n), pct(b.eg_n, b.n)),
        // the endgame score of the whole database is always 50%, because every game counts from both sides, so no
        // value is shown for it
        ("egScore", "Score in the endgames reached", "endgame score", pct(p.eg_score2 / 2.0, p.eg_known), None),
    ];
    let mut out: Vec<Figure> = rows.iter().map(|(key, label, words, mine, db)| {
        let mut note = "";
        if let (true, Some(m), Some(d)) = (enough, mine, db) {
            let diff = m - d;
            if (diff.abs() >= 5.0 && diff.abs() >= d.max(1.0) * 0.25) || diff.abs() >= 10.0 { note = if diff > 0.0 { "more" } else { "less" }; }
        }
        Figure { key, label: t(label), words: t(words), mine: *mine, db: *db, note, unit: None }
    }).collect();
    out.push(Figure { key: "lenDec", label: t("Average length of decisive games"), words: String::new(), mine: moves(p.dec_plies, p.dec_n), db: moves(b.dec_plies, b.dec_n), note: "", unit: Some(t("moves")) });
    out.push(Figure { key: "lenDraw", label: t("Average length of draws"), words: String::new(), mine: moves(p.draw_plies, p.draw_n), db: moves(b.draw_plies, b.draw_n), note: "", unit: Some(t("moves")) });
    out
}

pub fn risk_words(risk: i64) -> String {
    t(if risk < 35 { "much calmer than the database" } else if risk < 45 { "calmer than the database" } else if risk <= 55 { "close to the database" } else if risk <= 65 { "sharper than the database" } else { "much sharper than the database" })
}

fn fmt_pct(x: Option<f64>) -> String { x.map(|v| crate::i18n::pct(v.round() as i64)).unwrap_or_else(|| "–".into()) }

/// Two to four sentences for the top of the section
pub fn summary(st: &Style) -> Vec<String> {
    let p = &st.all;
    if p.n == 0.0 { return vec![]; }
    let mut lines = vec![];
    let tot = p.w + p.d + p.l;
    let score = if tot > 0.0 { Some((((p.w + p.d / 2.0) / tot) * 100.0).round() as i64) } else { None };
    let mut first = format!("{}: {}", tn("{n} game", "{n} games", st.games as i64, &[]), tv("{pct} decisive", &[("pct", &fmt_pct(pct(p.dec_n, p.n)))]));
    if let Some(s) = score { first.push_str(&tv(", {score}% score", &[("score", &s.to_string())])); }
    first.push_str(crate::i18n::stop());
    lines.push(first);
    match st.risk {
        Some(r) => lines.push(tv("Risk index {risk}, {words} (50).", &[("risk", &r.to_string()), ("words", &risk_words(r))])),
        None => lines.push(tv("The risk index needs at least {n} games.", &[("n", &STYLE_MIN_GAMES.to_string())])),
    }
    let all = figures(st);
    let list = |a: &[String]| -> String { if a.len() > 1 { format!("{}{}{}", a[..a.len() - 1].join(", "), t(" and "), a[a.len() - 1]) } else { a.first().cloned().unwrap_or_default() } };
    let more: Vec<String> = all.iter().filter(|f| f.note == "more" && f.key != "egScore").map(|f| f.words.clone()).collect();
    let less: Vec<String> = all.iter().filter(|f| f.note == "less" && f.key != "egScore").map(|f| f.words.clone()).collect();
    if !more.is_empty() { lines.push(tv("More often than in the database: {list}.", &[("list", &list(&more))])); }
    if !less.is_empty() { lines.push(tv(if more.is_empty() { "Less often than in the database: {list}." } else { "Less often: {list}." }, &[("list", &list(&less))])); }
    if let Some(eg) = all.iter().find(|f| f.key == "egScore") {
        if let (Some(m), true) = (eg.mine, p.eg_known >= 10.0) { lines.push(tv("{pct}% score in the endgames reached.", &[("pct", &(m.round() as i64).to_string())])); }
    }
    lines
}

pub fn length_label(up_to: u32, prev: u32) -> String {
    if up_to >= 999 { tv("over {n}", &[("n", &prev.to_string())]) } else if prev > 0 { format!("{}–{}", prev + 1, up_to) } else { tv("up to {n}", &[("n", &up_to.to_string())]) }
}

pub fn fig_value(f: &Figure, x: Option<f64>, with_unit: bool) -> String {
    match (x, &f.unit) {
        (None, _) => "–".into(),
        (Some(v), Some(u)) => if with_unit { format!("{} {u}", v as i64) } else { format!("{}", v as i64) },
        (Some(v), None) => crate::i18n::pct(v.round() as i64),
    }
}

pub fn text(st: &Style) -> String {
    let mut out = vec![tv("Style report: {name}", &[("name", &st.name)])];
    out.extend(summary(st));
    out.push(String::new());
    out.push(t("Figure | player | database"));
    for f in figures(st) {
        let note = if f.note.is_empty() { String::new() } else { format!(" ({})", note_text(&f)) };
        out.push(format!("{} | {} | {}{note}", f.label, fig_value(&f, f.mine, true), fig_value(&f, f.db, true)));
    }
    if !st.lengths.is_empty() {
        out.push(String::new());
        out.push(t("Length (moves) | games | +/=/-"));
        let mut prev = 0;
        for x in &st.lengths { out.push(format!("{} | {} | +{} ={} -{}", length_label(x.up_to, prev), x.n, x.w, x.d, x.l)); prev = x.up_to; }
    }
    if !st.endgames.is_empty() {
        out.push(String::new());
        out.push(t("First endgame | games | +/=/-"));
        for e in &st.endgames { out.push(format!("{} | {} | +{} ={} -{}", e.label, e.n, e.w, e.d, e.l)); }
    }
    if !st.beauty.is_empty() {
        out.push(String::new());
        out.push(t("Wins with a beauty mark"));
        for g in &st.beauty {
            let ev = if g.event.is_empty() { String::new() } else { format!(", {}", g.event) };
            let dt = if g.date.is_empty() { String::new() } else { format!(" {}", g.date) };
            out.push(format!("{} {} - {} {}{ev}{dt}", "*".repeat(g.stars as usize), g.white, g.black, g.result));
        }
    }
    out.join("\n")
}

#[cfg(test)]
mod tests {
    use super::*;
    fn row(s: &str) -> Vec<String> { s.split('\t').map(|x| x.to_string()).collect() }
    #[test]
    fn parse_and_figures() {
        // 40 games with 30 decisive (75%) against 50% in the database give "more"; sacrifices at 5% on both sides
        // give no note
        let rows = vec![
            row("sg\tall\t40\t20\t10\t10\t2400\t30\t800\t10\t12\t2\t2\t1\t3\t4\t2\t5\t10\t12\t10"),
            row("sg\tbase\t1000\t300\t500\t200\t60000\t500\t40000\t500\t150\t100\t50\t50\t60\t70\t70\t120\t300\t300\t300"),
            row("rk\t61.6"), row("seg\tnone\t20\t9\t6\t5"), row("seg\trook\t12\t5\t4\t3"), row("sl\t30\t10\t5\t3\t2"), row("sl\t999\t30\t15\t7\t8"),
            row("sb\t7\t2\t40\t31\tA\tB\t2700\t2650\t1-0\t2025.01.02\tWijk"),
        ];
        let st = parse(&rows, &["A".into(), "40".into()]);
        assert_eq!(st.risk, Some(62));
        assert_eq!(st.endgames[0].kind, "rook");
        assert_eq!(st.beauty[0].ply, 31);
        let f = figures(&st);
        assert_eq!(f[0].note, "more");
        assert_eq!(f[3].note, "");
        assert_eq!(f[11].mine, Some(40.0));
        assert_eq!(length_label(999, 30), "over 30");
        assert_eq!(length_label(30, 0), "up to 30");
        let s = summary(&st);
        assert!(s[0].starts_with("40 games: 75% decisive, 63% score"), "{}", s[0]);
        assert!(text(&st).contains("** A - B 1-0, Wijk 2025.01.02"));
    }
}

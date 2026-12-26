// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Games for printing: one game or several, each on a new page, as a self-contained HTML file. All text is escaped.
//! The only markup not built here is the SVG of the pieces, which comes from the app's own piece sets.

use crate::chess::game::{nag_symbol, Game, NodeId, Shape, ShapeColor};
use crate::chess::pgn::clock_text;
use crate::chess::position::{Color, Position, START_FEN};
use crate::i18n::{local_san, t, tn, tv};

/// Square colours on paper: light greys print clearly on any printer, and the pieces stay readable
const PAPER_LIGHT: &str = "#f2f2f2";
const PAPER_DARK: &str = "#bdbdbd";
const DIAGRAM_PX: f32 = 216.0;
pub const DIAGRAM_NAG: u8 = 220;

#[derive(Clone, Copy, Debug)]
pub struct Opts { pub variations: bool, pub comments: bool, pub diagrams: bool, pub clocks: bool, pub flip: bool }

impl Default for Opts { fn default() -> Self { Opts { variations: true, comments: true, diagrams: true, clocks: false, flip: false } } }

pub fn esc(s: &str) -> String { s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;").replace('\'', "&#39;") }

fn known(v: Option<&str>) -> Option<String> { v.filter(|v| !v.is_empty() && *v != "?" && *v != "-").map(|s| s.to_string()) }

/// "2024.05.??" -> "2024.05", "????.??.??" -> ""
pub fn date_text(d: &str) -> String {
    let mut out = vec![];
    for p in d.split('.') { if p.is_empty() || !p.chars().all(|c| c.is_ascii_digit()) { break; } out.push(p); }
    out.join(".")
}

pub fn result_text(r: &str) -> &'static str { match r { "1/2-1/2" => "½–½", "1-0" => "1–0", "0-1" => "0–1", _ => "" } }

fn span(cls: &str, text: &str) -> String { if cls.is_empty() { format!("<span>{}</span>", esc(text)) } else { format!("<span class=\"{cls}\">{}</span>", esc(text)) } }

/// The board for paper: grey squares, a thin frame, the last move marked, seen from Black's side if asked
pub fn diagram_svg(pos: &Position, last: Option<(u8, u8)>, flip: bool, piece_style: &str) -> String {
    board_svg(pos, last, flip, piece_style, (PAPER_LIGHT, PAPER_DARK), "#8a8a8a")
}

/// The same board in colours of your choice: the light and dark squares, and the mark of the last move
pub fn board_svg(pos: &Position, last: Option<(u8, u8)>, flip: bool, piece_style: &str, (light_sq, dark_sq): (&str, &str), mark: &str) -> String {
    let size = DIAGRAM_PX;
    let q = size / 8.0;
    let xy = |s: u8| { let (f, r) = ((s % 8) as f32, (s / 8) as f32); if flip { ((7.0 - f) * q, r * q) } else { (f * q, (7.0 - r) * q) } };
    let mut out = vec![format!("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 {size} {size}\" width=\"{size}\" height=\"{size}\">")];
    for s in 0..64u8 {
        let (x, y) = xy(s);
        let light = ((s % 8) + s / 8) % 2 == 1;
        out.push(format!("<rect x=\"{x}\" y=\"{y}\" width=\"{q}\" height=\"{q}\" fill=\"{}\"/>", if light { light_sq } else { dark_sq }));
    }
    if let Some((a, b)) = last { for s in [a, b] { let (x, y) = xy(s); out.push(format!("<rect x=\"{x}\" y=\"{y}\" width=\"{q}\" height=\"{q}\" fill=\"{mark}\" fill-opacity=\"0.35\"/>")); } }
    for s in 0..64u8 {
        let p = pos.board[s as usize];
        if p == 0 { continue; }
        let (x, y) = xy(s);
        let m = crate::pieces::markup(p, piece_style);
        let inner = m.replacen("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">", "", 1).replace("</svg>", "");
        out.push(format!("<g transform=\"translate({x} {y}) scale({})\">{inner}</g>", q / 100.0));
    }
    out.push(format!("<rect x=\"0.5\" y=\"0.5\" width=\"{}\" height=\"{}\" fill=\"none\" stroke=\"#555\" stroke-width=\"1\"/>", size - 1.0, size - 1.0));
    out.push("</svg>".into());
    out.join("")
}

/// Draws the arrows and coloured squares of a position over its board
fn with_shapes(svg: String, shapes: &[Shape], flip: bool) -> String {
    if shapes.is_empty() { return svg; }
    let q = DIAGRAM_PX / 8.0;
    let mid = |s: u8| { let (f, r) = ((s % 8) as f32, (s / 8) as f32); if flip { ((7.5 - f) * q, (r + 0.5) * q) } else { ((f + 0.5) * q, (7.5 - r) * q) } };
    let mut out = String::from("<g opacity=\"0.75\">");
    for s in shapes {
        let col = match s.color { ShapeColor::Green => "#2f8f3f", ShapeColor::Red => "#c0392b", ShapeColor::Blue => "#2c6fbb", ShapeColor::Yellow => "#d19a00" };
        let ((x, y), (tx, ty)) = (mid(s.from), mid(s.to));
        if s.from == s.to { out.push_str(&format!("<circle cx=\"{x}\" cy=\"{y}\" r=\"{}\" fill=\"none\" stroke=\"{col}\" stroke-width=\"2.5\"/>", q / 2.0 - 2.0)); continue; }
        let len = ((tx - x).powi(2) + (ty - y).powi(2)).sqrt();
        let (dx, dy) = ((tx - x) / len, (ty - y) / len);
        let (hx, hy) = (tx - dx * 10.0, ty - dy * 10.0);
        out.push_str(&format!("<line x1=\"{x}\" y1=\"{y}\" x2=\"{hx:.1}\" y2=\"{hy:.1}\" stroke=\"{col}\" stroke-width=\"4\"/><polygon points=\"{tx:.1},{ty:.1} {:.1},{:.1} {:.1},{:.1}\" fill=\"{col}\"/>", hx - dy * 6.0, hy + dx * 6.0, hx + dy * 6.0, hy - dx * 6.0));
    }
    out.push_str("</g></svg>");
    format!("{}{out}", svg.trim_end_matches("</svg>"))
}

/// The head of a page about a game: the players, the result, where it was played, the opening and the annotator
pub fn game_head(g: &Game) -> String {
    let get = |k: &str| known(g.header(k)).unwrap_or_default();
    let player = |name: String, elo: String| format!("{}{}", span("pd-name", if name.is_empty() { "?" } else { &name }), if elo.is_empty() { String::new() } else { span("pd-elo", &format!(" {elo}")) });
    let res = result_text(g.header("Result").unwrap_or(""));
    let title = format!("<h1 class=\"pd-players\">{}{}{}{}</h1>", player(get("White"), get("WhiteElo")), span("pd-dash", " – "), player(get("Black"), get("BlackElo")), if res.is_empty() { String::new() } else { span("pd-res", res) });
    let round = get("Round");
    let where_: Vec<String> = [get("Event"), get("Site"), if round.is_empty() { String::new() } else { format!("{} {round}", t("Round")) }, date_text(g.header("Date").unwrap_or(""))].into_iter().filter(|x| !x.is_empty()).collect();
    let main = g.mainline();
    let mut name = [get("Opening"), get("Variation")].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(", ");
    let mut eco = get("ECO");
    if name.is_empty() && !main.is_empty() && g.start_fen == START_FEN {
        if let Some(op) = crate::eco::classify_node(g, main[main.len().min(40) - 1]) { if eco.is_empty() || op.eco == eco { name = op.name; eco = op.eco; } }
    }
    let opening = [eco, name].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(" ");
    let mut head = format!("<header class=\"pd-head\">{title}");
    if !where_.is_empty() { head.push_str(&format!("<p class=\"pd-meta\">{}</p>", span("", &where_.join(" · ")))); }
    if !opening.is_empty() { head.push_str(&format!("<p class=\"pd-meta\">{}</p>", span("", &opening))); }
    let ann = get("Annotator");
    if !ann.is_empty() { head.push_str(&format!("<p class=\"pd-meta\">{}</p>", span("", &tv("Annotated by {name}", &[("name", &ann)])))); }
    head + "</header>"
}

struct Doc<'a> { g: &'a Game, o: Opts, start_ply: usize, style: &'a str }

impl Doc<'_> {
    fn ply(&self, n: NodeId) -> usize { self.start_ply + self.g.ply(n) - 1 }
    /// "After 23.Rxf7" / "After 23...Rxf7"
    fn after(&self, n: NodeId) -> String { let p = self.ply(n); tv("After {x}{san}", &[("x", &format!("{}{}", p / 2 + 1, if p % 2 == 0 { "." } else { "..." })), ("san", &local_san(&self.g.node(n).san))]) }

    /// `n`: the node whose arrows and coloured squares are drawn on the board
    fn figure(&self, n: NodeId, last: Option<(u8, u8)>, caption: &str) -> String {
        let pos = &self.g.node(n).pos;
        let to_move = if pos.turn == Color::W { t("White to move") } else { t("Black to move") };
        let cap = if caption.is_empty() { to_move } else { format!("{caption} · {to_move}") };
        format!("<figure class=\"pd-fig\"><div class=\"pd-board\">{}</div><figcaption>{}</figcaption></figure>", with_shapes(diagram_svg(pos, last, self.o.flip, self.style), &self.g.node(n).shapes, self.o.flip), esc(&cap))
    }
    fn fig_after(&self, n: NodeId) -> String {
        let nd = self.g.node(n);
        self.figure(n, nd.mv.map(|m| (m.from, m.to)), &self.after(n))
    }
    fn quiz(&self, n: NodeId) -> Option<String> {
        let q = self.g.node(n).quiz.as_ref()?;
        let text = if q.text.is_empty() { t("Find the best move") } else { q.text.clone() };
        Some(span("pd-quiz", &format!("{}: {text}", t("Question"))))
    }
    fn move_span(&self, n: NodeId, force: bool, cls: &str) -> String {
        let nd = self.g.node(n);
        let p = self.ply(n);
        let pre = if p % 2 == 0 { format!("{}.", p / 2 + 1) } else if force { format!("{}...", p / 2 + 1) } else { String::new() };
        let nags: String = nd.nags.iter().filter_map(|&v| nag_symbol(v)).collect();
        let clk = if self.o.clocks && !nd.clock.is_empty() { clock_text(&nd.clock) } else { String::new() };
        let critical = ["", " pd-crit pd-crit-o", " pd-crit pd-crit-m", " pd-crit pd-crit-e"][nd.critical.min(3) as usize];
        format!("<span class=\"{cls}{critical}\">{}{}</span>", span("", &format!("{pre}{}{nags}", local_san(&nd.san))), if clk.is_empty() { String::new() } else { span("pd-clk", &format!(" {clk}")) })
    }

    /// a variation written inline, with deeper variations in parentheses
    fn inline(&self, out: &mut String, first: NodeId, depth: usize) {
        let mut n = Some(first);
        let mut force = true;
        while let Some(id) = n {
            let nd = self.g.node(id);
            if self.o.comments && !nd.pre_comment.is_empty() { out.push_str(&span("pd-c", &nd.pre_comment)); out.push_str(&span("", " ")); force = true; }
            out.push_str(&self.move_span(id, force, "pd-mv"));
            out.push_str(&span("", " "));
            force = false;
            if self.o.comments && !nd.comment.is_empty() { out.push_str(&span("pd-c", &nd.comment)); out.push_str(&span("", " ")); force = true; }
            if self.o.comments { if let Some(q) = self.quiz(id) { out.push_str(&q); out.push_str(&span("", " ")); force = true; } }
            if self.o.diagrams && nd.nags.contains(&DIAGRAM_NAG) { out.push_str(&self.fig_after(id)); force = true; }
            let parent = nd.parent.map(|p| self.g.node(p));
            let alts: Vec<NodeId> = match parent { Some(p) if self.o.variations && p.children.first() == Some(&id) => p.children[1..].to_vec(), _ => vec![] };
            for alt in alts {
                let mut sub = span("", "(");
                self.inline(&mut sub, alt, depth + 1);
                let sp = span("", " ");
                if sub.ends_with(&sp) { sub.truncate(sub.len() - sp.len()); }
                sub.push_str(&span("", ") "));
                out.push_str(&format!("<div class=\"pd-sub d{}\">{sub}</div>", depth.min(3)));
                force = true;
            }
            n = nd.children.first().copied();
        }
    }

    fn game(&self) -> String {
        let g = self.g;
        let main = g.mainline();
        let head = game_head(g);
        let res = result_text(g.header("Result").unwrap_or(""));
        let mut body: Vec<String> = vec![];
        let root = g.node(g.root);
        if g.start_fen != START_FEN { body.push(self.figure(g.root, None, &t("Start position"))); }
        if self.o.comments && !root.comment.is_empty() { body.push(format!("<p class=\"pd-c pd-block\">{}</p>", span("", &root.comment))); }
        if self.o.comments { if let Some(q) = self.quiz(g.root) { body.push(format!("<p class=\"pd-block\">{q}</p>")); } }
        // the main line as paragraphs; a variation off the main line gets its own indented block
        let mut para = String::new();
        let mut force = true;
        for &id in &main {
            let nd = g.node(id);
            if self.o.comments && !nd.pre_comment.is_empty() { para.push_str(&span("pd-c", &nd.pre_comment)); para.push_str(&span("", " ")); force = true; }
            para.push_str(&self.move_span(id, force, "pd-mv pd-m"));
            para.push_str(&span("", " "));
            force = false;
            if self.o.comments && !nd.comment.is_empty() { para.push_str(&span("pd-c", &nd.comment)); para.push_str(&span("", " ")); force = true; }
            if self.o.comments { if let Some(q) = self.quiz(id) { para.push_str(&q); para.push_str(&span("", " ")); force = true; } }
            let fig = self.o.diagrams && nd.nags.contains(&DIAGRAM_NAG);
            let alts: Vec<NodeId> = if self.o.variations { nd.parent.map(|p| g.node(p).children[1..].to_vec()).unwrap_or_default() } else { vec![] };
            if fig || !alts.is_empty() {
                body.push(format!("<p class=\"pd-main\">{}</p>", std::mem::take(&mut para)));
                if fig { body.push(self.fig_after(id)); }
                // a div, because a paragraph ends where a diagram starts, and the rest would lose its indent
                for alt in alts { let mut v = String::new(); self.inline(&mut v, alt, 1); body.push(format!("<div class=\"pd-var\">{v}</div>")); }
                force = true;
            }
        }
        if main.is_empty() { para.push_str(&span("pd-c", &t("No moves."))); }
        if !res.is_empty() { para.push_str(&span("pd-end", res)); }
        body.push(format!("<p class=\"pd-main\">{para}</p>"));
        let body: Vec<String> = body.into_iter().filter(|b| b != "<p class=\"pd-main\"></p>").collect();
        format!("<section class=\"pd-game\">{head}<div class=\"pd-moves\">{}</div></section>", body.join(""))
    }
}

/// Several games, each on a new page
pub fn games_doc(games: &[Game], o: Opts, piece_style: &str) -> String {
    let parts: Vec<String> = games.iter().map(|g| {
        let root = g.node(g.root);
        let start_ply = (root.pos.fullmove.max(1) as usize - 1) * 2 + if root.pos.turn == Color::B { 1 } else { 0 };
        Doc { g, o, start_ply, style: piece_style }.game()
    }).collect();
    format!("<div class=\"pd-doc\">{}</div>", parts.join(""))
}

/// The print styles that the HTML file needs
pub const PRINT_CSS: &str = r#"@page { margin: 16mm 15mm; }
:root { color-scheme: light !important; }
html, body { height: auto !important; overflow: visible !important; zoom: 1 !important; }
html, body, .pd-page { background: #fff !important; color: #111 !important; font: 10.5pt/1.5 "Segoe UI", system-ui, -apple-system, "Helvetica Neue", Arial, sans-serif; print-color-adjust: exact; -webkit-print-color-adjust: exact; }
.pd-page { max-width: 760px; margin: 32px auto; padding: 0 20px; }
.pd-game + .pd-game { break-before: page; }
@media screen { .pd-game + .pd-game { margin-top: 36px; } }
.pd-head { margin: 0 0 14px; padding-bottom: 8px; border-bottom: 1px solid #999; }
.pd-players { font-size: 15pt; font-weight: 600; margin: 0 0 3px; line-height: 1.3; }
.pd-elo { font-weight: 400; color: #555; font-size: 11pt; }
.pd-dash { font-weight: 400; color: #555; }
.pd-res { float: right; font-weight: 600; }
.pd-meta { margin: 0; color: #444; font-size: 9.5pt; }
.pd-moves p { margin: 0 0 7px; }
.pd-main .pd-m { font-weight: 600; }
.pd-crit { padding: 0 2px; border: 1px solid; border-radius: 3px; }
.pd-crit-o { border-color: #2c6fbb; background: #e4eefa; }
.pd-crit-m { border-color: #c0392b; background: #fbe9e7; }
.pd-crit-e { border-color: #2f8f3f; background: #e6f4e8; }
.pd-var { margin: 0 0 7px 18px; color: #222; font-size: 9.8pt; }
.pd-var .pd-fig { margin-left: 0; }
.pd-sub { display: inline; color: #333; }
.pd-c { font-style: italic; color: #333; }
.pd-quiz { font-weight: 400; text-decoration: underline; text-decoration-color: #999; text-underline-offset: 2px; }
.pd-block { margin-bottom: 9px; }
.pd-clk { font-size: 8pt; color: #666; font-weight: 400; }
.pd-end { font-weight: 600; margin-left: 4px; }
.pd-fig { display: block; margin: 8px 0 12px 18px; break-inside: avoid; }
.pd-board svg { display: block; width: 216px; height: 216px; }
.pd-fig figcaption { font-size: 8.5pt; color: #555; margin-top: 3px; }
.pd-rep-group { break-inside: avoid; margin: 0 0 16px; padding-top: 4px; }
.pd-rep-group h2 { font-size: 11.5pt; font-weight: 600; margin: 0 0 6px; }
.pd-eco { color: #555; font-weight: 400; margin-right: 2px; }
.pd-rep-lead { display: flex; gap: 18px; align-items: flex-start; }
.pd-rep-lead .pd-fig { margin: 2px 0 0; flex: none; }
.pd-rep-lines { flex: 1; min-width: 0; }
.pd-rep-lines p { margin: 0 0 3px; }
.pd-rep-trunk { font-weight: 600; margin-bottom: 6px !important; }
.pd-rep-line { padding-left: 12px; }
.pd-rep .pd-c { font-weight: 400; white-space: pre-line; }
.pd-prep { columns: 2; column-gap: 8mm; font-size: 9pt; margin-top: 8px; }
.pd-prep .pd-rep-group { break-inside: auto; margin-bottom: 8px; padding-top: 0; }
.pd-prep h2 { font-size: 10.5pt; margin-bottom: 4px; break-after: avoid; }
.pd-prep p { break-inside: avoid; margin: 0 0 4px; padding-left: 0; line-height: 1.3; }
.pd-prep .pd-eco { font-size: 8pt; }
.pd-report h2 { font-size: 11.5pt; font-weight: 600; margin: 14px 0 6px; break-after: avoid; }
.pd-report p { margin: 0 0 5px; }
.pd-report .pd-note { font-size: 8.5pt; color: #555; margin-top: 6px; }
.pd-report .pd-moments + .pd-note { margin-top: 14px; }
.pd-report svg { display: block; }
.pd-two { display: flex; gap: 10mm; break-inside: avoid; }
.pd-two > section { flex: 1; min-width: 0; }
.pd-quality { border-collapse: collapse; width: 100%; font-size: 9.5pt; }
.pd-quality th, .pd-quality td { padding: 2px 4px; border-bottom: 1px solid #ddd; text-align: right; vertical-align: bottom; }
.pd-quality th { font-weight: 600; }
.pd-quality td:first-child { text-align: left; }
.pd-acc td { font-weight: 600; }
.pd-moments { display: grid; grid-template-columns: 1fr 1fr; gap: 12px 8mm; }
.pd-moment { display: flex; gap: 10px; break-inside: avoid; font-size: 9.5pt; }
.pd-moment > div:last-child { min-width: 0; }
.pd-moment .pd-board { flex: none; }
.pd-moment .pd-board svg { width: 150px; height: 150px; }
.pd-tasks { display: grid; grid-template-columns: repeat(3, 1fr); gap: 10px 8mm; }
.pd-task { break-inside: avoid; }
.pd-task p { margin: 0 0 4px; font-size: 9.5pt; }
.pd-task .pd-board svg { width: 100%; max-width: 158px; height: auto; }
.pd-answer { height: 18px; border-bottom: 1px solid #999; }
.pd-solutions { break-before: page; }
.pd-solutions h2 { font-size: 11.5pt; font-weight: 600; margin: 14px 0 6px; }
.pd-solutions ol { columns: 2; column-gap: 8mm; margin: 0; padding-left: 24px; font-size: 9.5pt; }
.pd-solutions li { break-inside: avoid; margin-bottom: 6px; }"#;

/// The whole HTML file. With print = true the browser opens its print dialog when the page has loaded. This is the
/// only script, and the page's own security policy allows no other; a saved file has no script at all.
pub fn html_file(title: &str, doc: &str, lang: &str, print: bool) -> String {
    let csp = if print { "default-src 'none'; style-src 'unsafe-inline'; img-src data:; script-src 'unsafe-inline'" } else { "default-src 'none'; style-src 'unsafe-inline'; img-src data:" };
    let script = if print { "<script>window.addEventListener('load', function () { setTimeout(function () { window.print(); }, 150); });</script>\n" } else { "" };
    format!("<!doctype html>\n<html lang=\"{}\">\n<head>\n<meta charset=\"utf-8\">\n<meta http-equiv=\"Content-Security-Policy\" content=\"{csp}\">\n<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n<meta name=\"generator\" content=\"rsBase\">\n<title>{}</title>\n<style>\n{PRINT_CSS}\n</style>\n{script}</head>\n<body class=\"pd-page\">\n{doc}\n</body>\n</html>\n",
        esc(lang), esc(title))
}


/// The repertoire of one side as a printable document. The lines are grouped by opening. Each group shows the moves
/// that its lines share once, with a diagram of the position they lead to. The comments of the tree are the notes on
/// the positions; each stands once, after its move.
pub fn repertoire_doc(games: &[Game], white: bool, date: &str, piece_style: &str) -> String {
    let lines = crate::app::repforest::lines_of(games);
    let known: Vec<_> = games.iter().map(crate::eco::openings_in).collect();
    // grouped by the name of the opening without its sub-variation. Lines from another position than the start position
    // have a group of their own, because the moves before it are not known.
    let from_start = |i: usize| games[i].start_fen == crate::chess::position::START_FEN;
    struct Group { name: String, set_up: bool, ecos: Vec<String>, tree: usize, paths: Vec<Vec<NodeId>> }
    let mut groups: Vec<Group> = vec![];
    let mut at: std::collections::HashMap<(String, usize), usize> = Default::default();
    for l in lines.iter() {
        let op = known[l.tree][l.end()];
        let name = op.map(|o| o.name.split(", ").next().unwrap_or("").to_string()).unwrap_or_default();
        let i = *at.entry((name.clone(), l.tree)).or_insert_with(|| { groups.push(Group { name, set_up: !from_start(l.tree), ecos: vec![], tree: l.tree, paths: vec![] }); groups.len() - 1 });
        if let Some(o) = op { if !groups[i].ecos.contains(&o.eco) { groups[i].ecos.push(o.eco.clone()); } }
        groups[i].paths.push(l.path.clone());
    }
    let eco_of = |e: &[String]| { let mut e = e.to_vec(); e.sort(); match e.len() { 0 => String::new(), 1 => e[0].clone(), n => format!("{}–{}", e[0], e[n - 1]) } };
    groups.sort_by_cached_key(|g| (g.set_up, g.name.is_empty(), eco_of(&g.ecos), g.name.clone()));
    let mut noted: std::collections::HashSet<(usize, NodeId)> = Default::default();
    let mut moves = |tree_no: usize, path: &[NodeId], from: usize, to: usize| -> String {
        let tree = &games[tree_no];
        let mut force = true;
        (from..to).map(|i| { let n = path[i]; let nd = tree.node(n); let p = &tree.node(nd.parent.unwrap()).pos;
            let san = local_san(&nd.san);
            let mv = esc(&if p.turn == Color::W { format!("{}.{san}", p.fullmove) } else if force { format!("{}...{san}", p.fullmove) } else { san });
            force = !nd.comment.is_empty() && noted.insert((tree_no, n));
            if force { format!("{mv} {}", span("pd-c", &nd.comment)) } else { mv } }).collect::<Vec<_>>().join(" ")
    };
    // the moves behind a position stand once, so a line that reaches it in another order says where they are
    let goes_on = crate::app::repforest::goes_on(games, &lines);
    let see = |tree_no: usize, path: &[NodeId]| -> String {
        let at = path.last().and_then(|&n| goes_on.get(&crate::app::repertoire::pos_key(&games[tree_no].node(n).pos.to_fen())));
        at.map(|&x| format!(" {}", span("pd-c", &crate::app::repforest::goes_on_text(games, x)))).unwrap_or_default()
    };
    let mut start_noted: std::collections::HashSet<usize> = Default::default();
    let mut sections = vec![];
    for Group { name, set_up, ecos, tree: tree_no, paths } in &groups {
        let tree = &games[*tree_no];
        let mut common = 0;
        while paths.iter().all(|p| p.len() > common && tree.node(p[common]).uci == tree.node(paths[0][common]).uci) { common += 1; }
        let h2 = if name.is_empty() { esc(&t(if *set_up { "Lines from another position" } else { "Other lines" })) } else { format!("{} {}", span("pd-eco", &eco_of(ecos)), esc(name)) };
        let mut lead = String::new();
        // the moves of a line from another position mean nothing without the position they start from
        if common > 0 || *set_up {
            let nd = tree.node(if common > 0 && !set_up { paths[0][common - 1] } else { tree.root });
            let to_move = if nd.pos.turn == Color::W { t("White to move") } else { t("Black to move") };
            let cap = match nd.parent { None => to_move, Some(p) => { let p = &tree.node(p).pos; format!("{} · {to_move}", tv("After {x}{san}", &[("x", &format!("{}{}", p.fullmove, if p.turn == Color::W { "." } else { "..." })), ("san", &local_san(&nd.san))])) } };
            lead.push_str(&format!("<figure class=\"pd-fig\"><div class=\"pd-board\">{}</div><figcaption>{}</figcaption></figure>", diagram_svg(&nd.pos, nd.mv.map(|m| (m.from, m.to)), !white, piece_style), esc(&cap)));
        }
        let mut list = String::new();
        let note = &tree.node(tree.root).comment;
        if *set_up && !note.is_empty() && start_noted.insert(*tree_no) { list.push_str(&format!("<p class=\"pd-c pd-block\">{}</p>", esc(note))); }
        if common > 0 { list.push_str(&format!("<p class=\"pd-rep-trunk\">{}{}</p>", moves(*tree_no, &paths[0], 0, common), if paths[0].len() == common { see(*tree_no, &paths[0]) } else { String::new() })); }
        for p in paths { if p.len() > common { list.push_str(&format!("<p class=\"pd-rep-line\">{}{}</p>", moves(*tree_no, p, common, p.len()), see(*tree_no, p))); } }
        sections.push(format!("<section class=\"pd-rep-group\"><h2>{h2}</h2><div class=\"pd-rep-lead\">{lead}<div class=\"pd-rep-lines\">{list}</div></div></section>"));
    }
    let title = t(if white { "White repertoire" } else { "Black repertoire" });
    let count = format!("{} · {}", tn("{n} line", "{n} lines", lines.len() as i64, &[]), tn("{n} opening", "{n} openings", groups.iter().filter(|g| !g.name.is_empty()).map(|g| &g.name).collect::<std::collections::HashSet<_>>().len() as i64, &[]));
    let meta = [count, date.to_string()].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(" · ");
    let root_note = games.first().filter(|_| from_start(0)).map_or("", |g| &g.node(g.root).comment);
    let start = if root_note.is_empty() { String::new() } else { format!("<p class=\"pd-c pd-block\">{}</p>", esc(root_note)) };
    let body = if sections.is_empty() { format!("<p class=\"pd-c\">{}</p>", esc(&t("The repertoire is empty."))) } else { sections.join("") };
    format!("<div class=\"pd-doc pd-rep\"><header class=\"pd-head\"><h1 class=\"pd-players\">{}</h1><p class=\"pd-meta\">{}</p></header>{start}{body}</div>", esc(&title), esc(&meta))
}

/// The file name for a game: "Carlsen - Nepomniachtchi, Dubai 2021"
pub fn game_file_name(g: &Game) -> String {
    let get = |k: &str| known(g.header(k)).unwrap_or_default();
    let last = |n: String| n.split(',').next().unwrap_or("").trim().to_string();
    let who = [last(get("White")), last(get("Black"))].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(" - ");
    let year: String = date_text(g.header("Date").unwrap_or("")).chars().take(4).collect();
    let ev = [get("Event"), year].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(" ");
    let s = [who, ev].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(", ");
    let s: String = s.chars().filter(|c| !matches!(c, '<' | '>' | ':' | '"' | '/' | '\\' | '|' | '?' | '*')).collect();
    if s.trim().is_empty() { "Game".into() } else { s.trim().to_string() }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chess::pgn::parse_game;

    #[test]
    fn a_game_with_a_variation_and_a_diagram() {
        let g = parse_game("[White \"Carlsen, M.\"]\n[Black \"<Nepo>\"]\n[Result \"1-0\"]\n[Date \"2021.12.??\"]\n\n1. e4 {best by test} e5 (1... c5 2. Nf3) 2. Nf3 $220 Nc6 1-0").unwrap();
        let d = games_doc(&[g.clone()], Opts::default(), "classic");
        assert!(d.contains("&lt;Nepo&gt;"));
        assert!(d.contains("<div class=\"pd-var\">"));
        assert!(d.contains("1...c5"));
        assert!(d.contains("After 2.Nf3"));
        assert!(d.contains("best by test"));
        assert_eq!(d.matches("<figure").count(), 1);
        let plain = games_doc(&[g.clone()], Opts { variations: false, comments: false, diagrams: false, ..Default::default() }, "classic");
        assert!(!plain.contains("pd-var") && !plain.contains("best by test") && !plain.contains("<figure"));
        assert_eq!(game_file_name(&g), "Carlsen - Nepo, 2021");
        assert_eq!(date_text("2024.05.??"), "2024.05");
        let f = html_file("x", &d, "en", false);
        assert!(!f.contains("<script"));
        assert!(html_file("x", &d, "en", true).contains("window.print"));
    }

    #[test]
    fn a_set_up_position_prints_with_its_arrows() {
        let g = parse_game("[SetUp \"1\"]\n[FEN \"8/8/8/4k3/8/8/4P3/4K3 b - - 0 40\"]\n\n{Hold [%csl Re4][%cal Ge5e4]} 40... Ke4 {[%cal Be1d2] near} 41. Kd2 $220 {[%cal Yd2d3]} (41. Kf2 Kd4) *").unwrap();
        let d = games_doc(&[g.clone()], Opts::default(), "classic");
        assert_eq!((d.matches("<figure").count(), d.matches("<line ").count(), d.matches("<circle cx=\"121.5\" cy=\"121.5\"").count()), (2, 2, 1));
        assert!(d.contains("40...K") && d.contains("41.Kf2") && d.contains("Hold") && d.contains("near") && !d.contains("[%"));
        assert_eq!(d.matches("<svg").count(), d.matches("</svg>").count());
    }

    #[test]
    fn a_printed_line_says_where_it_goes_on_after_a_transposition() {
        let mut r = crate::app::repertoire::Repertoire::default();
        for x in ["1. d4 Nf6 2. c4 e6 3. Nc3 Bb4 *", "1. c4 e6 2. d4 Nf6 *"] { r.add_game(Color::W, &parse_game(x).unwrap()); }
        let d = repertoire_doc(&r.games(Color::W), true, "2026-12-12", "classic");
        assert_eq!(d.matches("goes on as after").count(), 1);
        assert!(d.contains("goes on as after 1.d4 Nf6 2.c4 e6<"));
    }
}

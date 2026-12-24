// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The game report as a page to print: the players and their accuracy, the graph with the time of each move below it,
//! the quality of the moves, the summary, and a diagram for each of the key moments. printdoc.rs adds the styles.

use super::*;
use crate::printdoc::{diagram_svg, esc};

/// What the report on the screen has worked out already
pub(super) struct PageTexts<'a> {
    pub story: &'a [Vec<Part>],
    pub novelty: Option<NodeId>,
    pub critical: Option<&'a str>,
    pub hard: Option<&'a str>,
    pub time: Option<&'a str>,
    pub foot: &'a str,
}

const W: f64 = 680.0;
const GRAPH_H: f64 = 130.0;
const TIMES_H: f64 = 44.0;
/// Room for the move numbers
const AXIS_H: f64 = 16.0;

/// The graph: `wins` are the winning chances of White (0 to 1) from the start position on, `times` the seconds of
/// each move (true: White's move), `marks` the points to mark with their sign, `axis` the move numbers.
fn graph_svg(wins: &[f64], times: &[(bool, Option<f64>)], marks: &[(usize, &str)], axis: &[(usize, u32)]) -> String {
    let n = wins.len().max(2) - 1;
    let x = |i: usize| i as f64 / n as f64 * (W - 20.0) + 10.0;
    let y = |w: f64| (1.0 - w) * GRAPH_H;
    let has_times = times.iter().any(|t| t.1.is_some());
    let h = GRAPH_H + AXIS_H + if has_times { TIMES_H } else { 0.0 };
    let mut out = format!("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 {W} {h}\" width=\"100%\">");
    let line: Vec<String> = wins.iter().enumerate().map(|(i, &w)| format!("{:.1},{:.1}", x(i), y(w))).collect();
    let mid = GRAPH_H / 2.0;
    out += &format!("<rect x=\"0.5\" y=\"0.5\" width=\"{}\" height=\"{}\" fill=\"none\" stroke=\"#bbb\"/>", W - 1.0, GRAPH_H - 1.0);
    out += &format!("<polygon points=\"{:.1},{mid} {} {:.1},{mid}\" fill=\"#dcdcdc\"/>", x(0), line.join(" "), x(wins.len().max(1) - 1));
    out += &format!("<line x1=\"0\" y1=\"{mid}\" x2=\"{W}\" y2=\"{mid}\" stroke=\"#999\" stroke-dasharray=\"3 3\"/>");
    out += &format!("<polyline points=\"{}\" fill=\"none\" stroke=\"#222\" stroke-width=\"1.5\"/>", line.join(" "));
    for &(i, sign) in marks {
        let Some(&w) = wins.get(i) else { continue };
        // the sign goes to the side with more room
        let ty = if w > 0.5 { y(w) + 17.0 } else { y(w) - 8.0 };
        out += &format!("<circle cx=\"{:.1}\" cy=\"{:.1}\" r=\"3.5\" fill=\"#111\" stroke=\"#fff\"/><text x=\"{:.1}\" y=\"{ty:.1}\" font-size=\"12\" font-weight=\"600\" text-anchor=\"middle\" fill=\"#111\">{sign}</text>", x(i), y(w), x(i));
    }
    for &(i, m) in axis { out += &format!("<text x=\"{:.1}\" y=\"{}\" font-size=\"10\" text-anchor=\"middle\" fill=\"#666\">{m}</text>", x(i), GRAPH_H + 12.0); }
    if has_times {
        let base = GRAPH_H + AXIS_H + TIMES_H / 2.0;
        let max = times.iter().filter_map(|t| t.1).fold(1.0, f64::max).sqrt();
        let bw = ((W - 20.0) / n as f64 * 0.7).clamp(1.5, 5.0);
        out += &format!("<line x1=\"0\" y1=\"{base}\" x2=\"{W}\" y2=\"{base}\" stroke=\"#999\" stroke-width=\"0.7\"/>");
        for (i, &(white, t)) in times.iter().enumerate() {
            let Some(t) = t else { continue };
            let bh = (t.max(0.0).sqrt() / max * (TIMES_H / 2.0 - 2.0)).max(0.8);
            out += &format!("<rect x=\"{:.1}\" y=\"{:.1}\" width=\"{bw:.1}\" height=\"{bh:.1}\" fill=\"{}\"/>", x(i + 1) - bw / 2.0, if white { base - bh } else { base }, if white { "#999" } else { "#333" });
        }
    }
    out + "</svg>"
}

impl RsApp {
    pub(super) fn report_page(&self, d: &ReportData, x: &PageTexts) -> String {
        let ml = self.game.mainline();
        let nodes: Vec<NodeId> = std::iter::once(self.game.root).chain(ml.iter().copied()).collect();
        let mut out = format!("<div class=\"pd-doc pd-report\">{}", crate::printdoc::game_head(&self.game));

        let mut win = 0.5;
        let wins: Vec<f64> = nodes.iter().map(|&n| { if let Some(e) = self.node_ev(n) { win = e.win(); } win }).collect();
        let white = |i: usize| self.game.node(nodes[i]).pos.turn == Side::W;
        let times: Vec<(bool, Option<f64>)> = self.move_times_of(&ml).map(|(t, _, _)| t.into_iter().enumerate().map(|(i, s)| (white(i), s)).collect()).unwrap_or_default();
        let marks: Vec<(usize, &str)> = d.moments.iter().filter_map(|m| Some((nodes.iter().position(|&n| n == m.n)?, m.lab.map(|l| quality_sign(l.1)).unwrap_or("")))).collect();
        let moves = ml.len().div_ceil(2);
        let axis = axis_moves(&self.game, &nodes, if moves > 60 { 20 } else if moves > 30 { 10 } else { 5 });
        out += &format!("<h2>{}</h2>{}", esc(&t("Evaluation")), graph_svg(&wins, &times, &marks, &axis));
        for s in [x.time, x.hard].into_iter().flatten() { out += &format!("<p class=\"pd-note\">{}</p>", esc(s)); }

        // the table on the left, the summary on the right
        let names = [self.player_name(0), self.player_name(1)];
        let acc = |s: usize| d.acc[s].map(|v| crate::i18n::decimal(&format!("{v:.1}"))).unwrap_or("–".into());
        out += &format!("<div class=\"pd-two\"><section><h2>{}</h2><table class=\"pd-quality\"><tr><th></th><th>{}</th><th>{}</th></tr><tr class=\"pd-acc\"><td>{}</td><td>{}</td><td>{}</td></tr>",
            esc(&t("Move quality")), esc(&names[0]), esc(&names[1]), esc(&t("Accuracy")), acc(0), acc(1));
        for k in QUALITY {
            let c = |s: usize| d.kinds[s].get(k).map(|v| v.len()).unwrap_or(0);
            out += &format!("<tr><td>{} <b>{}</b></td><td>{}</td><td>{}</td></tr>", esc(&cmt::label_text(k)), quality_sign(k), c(0), c(1));
        }
        out += "</table>";
        if let Some(s) = x.critical { out += &format!("<p class=\"pd-note\">{}</p>", esc(s)); }
        out += &format!("</section><section><h2>{}</h2>", esc(&t("Summary")));
        for sent in x.story {
            let s: String = sent.iter().map(|p| if p.ply.is_some() { format!("<b>{}</b>", esc(&p.text)) } else { esc(&p.text) }).collect();
            out += &format!("<p>{s}</p>");
        }
        if let Some(n) = x.novelty { out += &format!("<p>{}: <b>{}</b>. {}.</p>", esc(&t("Novelty")), esc(&self.move_name(n)), esc(&t("Leaves the titled players' games"))); }
        out += "</section></div>";

        out += &format!("<h2>{}</h2>", esc(&t("Key moments")));
        if d.moments.is_empty() { out += &format!("<p>{}</p>", esc(&t("No inaccuracies, mistakes or blunders."))); }
        // in the order of the game, for reading it move by move
        let mut moments: Vec<&Moment> = d.moments.iter().collect();
        moments.sort_by_key(|m| nodes.iter().position(|&n| n == m.n));
        out += "<div class=\"pd-moments\">";
        for m in moments {
            let nd = self.game.node(m.p);
            let black = nd.pos.turn == Side::B;
            let label = m.lab.map(|l| cmt::label_text(l.1)).unwrap_or_default();
            out += &format!("<div class=\"pd-moment\"><div class=\"pd-board\">{}</div><div><p><b>{}</b></p><p>{}</p><p>{} → {}</p>",
                diagram_svg(&nd.pos, nd.mv.map(|v| (v.from, v.to)), black, &self.s.piece_style), esc(&self.move_name(m.n)), esc(&label), fmt(m.be), fmt(m.ae));
            let line = self.pv_san(m.p, 5);
            if !line.is_empty() { out += &format!("<p>{}</p>", esc(&tv("Better: {move}", &[("move", &line)]))); }
            out += &format!("<p class=\"pd-eco\">{}</p></div></div>", esc(&if black { t("Black to move") } else { t("White to move") }));
        }
        out + &format!("</div><p class=\"pd-note\">{}</p></div>", esc(x.foot))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_graph_has_a_bar_for_each_known_time_and_a_sign_for_each_mark() {
        let s = graph_svg(&[0.5, 0.6, 0.2], &[(true, Some(4.0)), (false, None)], &[(2, "??"), (9, "?")], &[(1, 1)]);
        assert_eq!(s.matches("<rect").count(), 2);   // the frame and one bar
        assert_eq!((s.matches("<circle").count(), s.matches("??").count()), (1, 1));
        assert!(!s.contains("NaN"));
        let bare = graph_svg(&[0.5], &[], &[], &[]);
        assert!(!bare.contains("NaN") && bare.matches("<rect").count() == 1);
    }
}

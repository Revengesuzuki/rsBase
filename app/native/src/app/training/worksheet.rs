// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! A worksheet to print: diagrams of puzzles with a line for the answer, and the solutions on a page of their own. The
//! puzzles come from the puzzle set, with the difficulty, themes and opening chosen in the training menu, or from the
//! user's own mistakes. Printing changes neither the rating nor the dates for repetition.

use super::*;
use crate::chess::position::Position;
use crate::printdoc::{diagram_svg, esc};

const COUNTS: [usize; 4] = [6, 12, 24, 48];

/// The question of the dialog
#[derive(Clone, Default)]
pub struct SheetAsk { own: bool, count: usize }

/// A puzzle at the position where the solver moves: the position, the opponent's last move and the solution
struct Task { pos: Position, last: Option<(u8, u8)>, solution: String }

/// None for a puzzle whose moves cannot be played.
fn task(p: &Puzzle) -> Option<Task> {
    let mut pos = Position::from_fen(&p.fen, false).ok()?;
    let mut last = None;
    if !p.first.is_empty() {
        let m = pos.move_from_uci(&p.first)?;
        last = Some((m.from, m.to));
        pos = pos.apply(&m);
    }
    let start = pos;
    let mut out: Vec<String> = vec![];
    // up to the user's last move
    for u in p.line.iter().take(2 * p.user_plies() - 1) {
        let Some(m) = pos.move_from_uci(u) else { break };
        let san = local_san(&pos.to_san(&m));
        out.push(if pos.turn == Side::W { format!("{}.{san}", pos.fullmove) } else if out.is_empty() { format!("{}...{san}", pos.fullmove) } else { san });
        pos = pos.apply(&m);
    }
    (!out.is_empty()).then(|| Task { pos: start, last, solution: out.join(" ") })
}

/// The page. `about`: what the puzzles are, below the title
fn sheet_doc(puzzles: &[Puzzle], about: &str, piece_style: &str) -> String {
    let tasks: Vec<(Task, &Puzzle)> = puzzles.iter().filter_map(|p| Some((task(p)?, p))).collect();
    let mut out = format!("<div class=\"pd-doc pd-sheet\"><header class=\"pd-head\"><h1 class=\"pd-players\">{}</h1><p class=\"pd-meta\">{}</p></header><div class=\"pd-tasks\">", esc(&t("Worksheet")), esc(about));
    for (i, (k, _)) in tasks.iter().enumerate() {
        let black = k.pos.turn == Side::B;
        out += &format!("<div class=\"pd-task\"><p><b>{}.</b> {}</p><div class=\"pd-board\">{}</div><div class=\"pd-answer\"></div></div>",
            i + 1, esc(&if black { t("Black to move") } else { t("White to move") }), diagram_svg(&k.pos, k.last, black, piece_style));
    }
    out += &format!("</div><section class=\"pd-solutions\"><h2>{}</h2><ol>", esc(&t("Solutions")));
    for (k, p) in &tasks {
        let note = if p.kind == "set" {
            let themes = p.themes.iter().filter(|x| !tl::HIDDEN_THEMES.contains(&x.as_str())).take(3).map(|x| tl::theme_label(x));
            std::iter::once(p.rating.to_string()).chain(themes).collect::<Vec<_>>().join(" · ")
        } else { RsApp::train_prompt(p).1 };
        out += &format!("<li><b>{}</b><br><span class=\"pd-eco\">{}</span></li>", esc(&k.solution), esc(&note));
    }
    out + "</ol></section></div>"
}

impl RsApp {
    pub(super) fn open_sheet(&mut self, own: bool) { self.md.tr.sheet = Some(SheetAsk { own, count: 12 }); }

    /// The puzzles of the set that the menu asks for, in words
    fn sheet_about(&mut self, own: bool) -> String {
        let date = crate::printdoc::date_text(&super::super::modes::today());
        if own { return format!("{} · {date}", t("From your games")); }
        let ss = self.set_state().clone();
        let mut v = vec![t("Puzzle set")];
        v.push(tl::LEVELS.iter().find(|l| l.0 == ss.level).map(|l| t(l.1)).unwrap_or_default());
        v.extend([&ss.theme, &ss.theme2].into_iter().filter(|x| !x.is_empty()).map(|x| tl::theme_label(x)));
        if let Some(o) = ss.pick_opening(&self.md.tr.set_openings) { v.push(tl::opening_title(&o, &self.md.tr.set_openings)); }
        v.push(date);
        v.join(" · ")
    }

    /// Own puzzles come in the order of the practice: the ones least known first.
    fn own_for_sheet(&mut self, count: usize) -> Vec<Puzzle> {
        let mut v: Vec<Puzzle> = self.puzzles().items.iter().filter(|p| task(p).is_some()).cloned().collect();
        v.sort_by(|a, b| a.bx.cmp(&b.bx).then(b.loss.total_cmp(&a.loss)).then(a.due.total_cmp(&b.due)));
        v.truncate(count);
        v
    }

    fn sheet_start(&mut self, a: &SheetAsk, print: bool) {
        if a.own { let v = self.own_for_sheet(a.count); self.sheet_out(&v, true, print); }
        else { self.sheet_request(a.count, print, 0); }
    }

    /// Asks the set for puzzles at random, first near the user's level and then in a wider window
    fn sheet_request(&mut self, count: usize, print: bool, widen: usize) {
        let st = self.set_state().clone();
        let (lo, hi) = if widen < tl::WINDOWS.len() { tl::rating_window(st.rating, &st.level, widen) } else { (0, 4000) };
        let (themes, all) = st.pick_themes();
        let (n, lo, hi, seed) = (count.to_string(), lo.to_string(), hi.to_string(), (1 + (tl::now_ms() as u64 % 2_147_483_646)).to_string());
        let mut args = vec![n.as_str(), &lo, &hi, &themes, &seed, "0"];
        if all { args.push("all"); }
        let op = st.pick_opening(&self.md.tr.set_openings).map(|o| format!("op:{o}"));
        if let Some(o) = &op { args.push(o); }
        match self.md.tr.core.request("pzpick", &args) {
            Some(id) => { self.md.tr.reqs.insert(id, CoreReq::PzSheet(count, print, widen)); }
            None => self.show_toast(&t("The puzzle set needs rsengine (the engine that ships with rsBase)."), true),
        }
    }

    pub(super) fn sheet_answer(&mut self, count: usize, print: bool, widen: usize, rep: &Result<crate::rsdb::Reply, String>) {
        let mut items: Vec<Puzzle> = match rep {
            Ok(r) => r.rows.iter().filter_map(|f| tl::parse_pick_row(f)).map(|x| tl::to_train_puzzle(&x)).collect(),
            Err(e) => { self.show_toast(&crate::i18n::t_err(e), true); return; }
        };
        if items.len() < count && widen < tl::WINDOWS.len() { self.sheet_request(count, print, widen + 1); return; }
        items.sort_by_key(|p| p.rating);
        self.sheet_out(&items, false, print);
    }

    fn sheet_out(&mut self, v: &[Puzzle], own: bool, print: bool) {
        if v.is_empty() { self.show_toast(&t("No puzzles match this theme; choose another one"), true); return; }
        let doc = sheet_doc(v, &self.sheet_about(own), &self.s.piece_style);
        self.doc_out(&t("Worksheet"), &doc, print);
    }

    pub(in crate::app) fn sheet_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.md.tr.sheet.clone() else { return };
        let pal = self.pal;
        let set = self.md.tr.set == SetStatus::Ready;
        let own = self.puzzles().items.len();
        if !set { a.own = true; }
        if own == 0 { a.own = false; }
        let about = if a.own { t("The puzzles that need practice most come first.") } else { self.sheet_about(false) };
        let note = t("Twelve diagrams on a page, each with a line for the answer. The solutions are on a page of their own at the end.");
        let w = 460.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let p0 = ui.painter().clone();
        let (ah, nh) = (form::small_para_height(&p0, &pal, bw, &about), form::small_para_height(&p0, &pal, bw, &note));
        let both = set && own > 0;
        let sources = [t("Puzzle set"), t("From your games")];
        let counts: Vec<String> = COUNTS.iter().map(|n| n.to_string()).collect();
        let (src_rows, n_rows) = (form::seg_rows(&p0, &sources, bw, true), form::seg_rows(&p0, &counts, bw, true));
        let body_h = if both { form::seg_field_h(&src_rows) + 8.0 } else { 0.0 } + ah + 14.0 + form::seg_field_h(&n_rows) + 14.0 + nh;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "worksheet", &t("Worksheet"), w, body_h, &[t("Cancel"), t("Save as HTML…"), t("Print or PDF…")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            if both {
                let (pick, h) = form::seg(&mut kit, &p, x, y, bw, "sheet-src", &t("Puzzles from"), &sources, usize::from(a.own), true);
                if let Some(i) = pick { a.own = i == 1; }
                y += h + 8.0;
            }
            form::small_para(&p, &pal, x, y, bw, &about, None);
            y += ah + 14.0;
            let sel = COUNTS.iter().position(|&n| n == a.count).unwrap_or(1);
            let (pick, h) = form::seg(&mut kit, &p, x, y, bw, "sheet-n", &t("Number of puzzles"), &counts, sel, true);
            if let Some(i) = pick { a.count = COUNTS[i]; }
            form::small_para(&p, &pal, x, y + h + 14.0, bw, &note, None);
        }
        self.svg = svg;
        match clicked {
            Some(i @ (1 | 2)) => { self.md.tr.sheet = None; self.sheet_start(&a, i == 2); }
            _ => self.md.tr.sheet = if close || clicked.is_some() { None } else { Some(a) },
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_worksheet_has_a_diagram_and_a_solution_for_each_playable_puzzle() {
        // a puzzle of the set starts with the opponent's move, an own one does not
        let set = Puzzle { kind: "set".into(), fen: "6k1/5ppp/8/8/8/8/5PPP/3R2K1 b - - 1 30".into(), first: "g7g6".into(), line: vec!["d1d8".into(), "g8g7".into(), "d8d7".into()], plies: 2, side: "w".into(), rating: 1020, themes: vec!["short".into(), "endgame".into()], ..Default::default() };
        let own = Puzzle { fen: "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 1 30".into(), line: vec!["d1d8".into()], white: "A".into(), black: "B & C".into(), side: "w".into(), ..Default::default() };
        let broken = Puzzle { line: vec!["a1a8".into()], ..own.clone() };
        assert_eq!((task(&set).unwrap().solution, task(&own).unwrap().solution), ("31.Rd8+ Kg7 32.Rd7".to_string(), "30.Rd8#".to_string()));
        assert!(task(&broken).is_none());
        let d = sheet_doc(&[set, own, broken], "x", "rsbase");
        assert_eq!((d.matches("class=\"pd-task\"").count(), d.matches("<li>").count()), (2, 2));
        assert!(d.contains("1020") && d.contains("B &amp; C") && !d.contains("B & C"));
    }
}

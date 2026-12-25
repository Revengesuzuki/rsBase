// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Practical chances (⋯ menu): which of the good moves is hardest to answer for an opponent of the chosen strength.
//! rsengine works it out ("go practical", engine/src/search/practical.cpp); this file asks the question and shows the
//! answer.

use std::time::Instant;

use egui::{Context, Key, Pos2, Rect, Vec2};

use super::{form, RsApp};
use crate::chess::game::NodeId;
use crate::chess::position::{Color as Side, Position};
use crate::engine::{self, Go, Job};
use crate::gfx;
use crate::i18n::{local_san, pct, stops, t, tv};
use crate::wheel::DialogScroll as _;
use crate::widgets::Kit;

const ELOS: [u32; 6] = [1000, 1300, 1600, 1900, 2200, 2500];
const TIMES: [(u32, &str); 4] = [(5000, "5 s"), (10000, "10 s"), (30000, "30 s"), (60000, "1 min")];
/// A reply that gives away more points than this (in thousandths) is a mistake, the limit of practical.cpp
const MISTAKE: u32 = 40;
/// Mistakes that this opponent makes less often are not named (in thousandths)
const SELDOM: u32 = 50;
const LH: f32 = 12.5 * 1.45;

/// A reply to a move: shares and points in thousandths, the score from the point of view of the side that asks
#[derive(Clone, Debug, PartialEq)]
struct Reply { uci: String, chance: u32, loss: u32, cp: Option<i32>, mate: Option<i32> }

#[derive(Clone, Debug, Default, PartialEq)]
struct Row { uci: String, cp: Option<i32>, mate: Option<i32>, best: u32, against: u32, holds: u32, good: u32, replies: Vec<Reply> }

/// Collects the "info string practical …" lines. feed() returns the rows and the number of moves that will be looked at
/// at the end of each report.
#[derive(Default)]
struct Reader { rows: Vec<Row>, planned: usize }

impl Reader {
    fn feed(&mut self, text: &str) -> Option<(Vec<Row>, usize)> {
        let w: Vec<&str> = text.split_whitespace().collect();
        if w.first() != Some(&"practical") { return None; }
        let val = |k: &str| w.iter().position(|x| *x == k).and_then(|i| w.get(i + 1)).and_then(|x| x.parse::<i64>().ok());
        let n = |k: &str| val(k).unwrap_or(0).clamp(0, 1000) as u32;
        let score = || match val("mate") { Some(m) => (None, Some(m as i32)), None => (val("cp").map(|c| c as i32), None) };
        match w.get(1).copied() {
            Some("begin") => { self.rows.clear(); self.planned = val("of").unwrap_or(0).max(0) as usize; }
            Some("move") => { let (cp, mate) = score(); self.rows.push(Row { uci: w.get(2)?.to_string(), cp, mate, best: n("best"), against: n("against"), holds: n("holds"), good: n("good"), replies: vec![] }); }
            Some("reply") => { let (cp, mate) = score(); let r = Reply { uci: w.get(2)?.to_string(), chance: n("chance"), loss: n("loss"), cp, mate }; self.rows.last_mut()?.replies.push(r); }
            Some("end" | "done") => return Some((std::mem::take(&mut self.rows), self.planned)),
            _ => {}
        }
        None
    }
}

struct Run { tag: u64, t0: Instant, was_on: bool, pending: Option<Job> }

/// The dialog: the question, a running search and the answer
pub struct Practical { node: NodeId, pos: Position, elo: u32, ms: u32, run: Option<Run>, reader: Reader, rows: Vec<Row>, planned: usize, asked: bool }

/// "5.Ng5" or "5...d5"
fn numbered(pos: &Position, uci: &str) -> Option<(String, Position)> {
    let m = pos.move_from_uci(uci)?;
    Some((format!("{}{}{}", pos.fullmove, if pos.turn == Side::W { "." } else { "..." }, local_san(&pos.to_san(&m))), pos.apply(&m)))
}

fn share(n: u32) -> String { pct((n as i64 + 5) / 10) }

/// What there is to say about one move: its name, its score, the points and two sentences
struct Words { name: String, score: String, points: String, text: String, slips: String }

fn words(pos: &Position, r: &Row) -> Option<Words> {
    let (name, after) = numbered(pos, &r.uci)?;
    let s = if pos.turn == Side::W { 1 } else { -1 };
    let shown = |cp: Option<i32>, mate: Option<i32>| engine::shown_score(cp.map(|c| c * s), mate.map(|m| m * s));
    let points = format!("{} → {}", share(r.best), share(r.against));
    let Some(best) = r.replies.first() else { return Some(Words { name, score: shown(r.cp, r.mate), points, text: t("The game is over after this move."), slips: String::new() }) };
    let say = |x: &Reply| numbered(&after, &x.uci).map(|x| x.0).unwrap_or_default();
    let text = if r.good == 1 { tv("Only {reply} holds, and this opponent finds it {n} of the time.", &[("reply", &say(best)), ("n", &share(r.holds))]) }
        else { tv("This opponent finds a good reply {n} of the time.", &[("n", &share(r.holds))]) };
    let mut slips: Vec<&Reply> = r.replies.iter().filter(|x| x.loss > MISTAKE && x.chance >= SELDOM).collect();
    slips.sort_by_key(|x| std::cmp::Reverse(x.chance * x.loss));
    let list: Vec<String> = slips.iter().take(3).map(|x| format!("{} {} ({})", say(x), share(x.chance), shown(x.cp, x.mate))).collect();
    let slips = if list.is_empty() { t("No mistake is likely here.") } else { tv("Likely mistakes: {list}", &[("list", &list.join(", "))]) };
    Some(Words { name, score: shown(r.cp, r.mate), points, text: stops(text), slips })
}

impl RsApp {
    pub(super) fn practical_running(&self) -> bool { self.practical.as_ref().is_some_and(|p| p.run.is_some()) }

    pub(super) fn practical_open(&mut self) {
        if !self.why_possible() { return; }
        if self.game.outcome(self.game.current).is_some() { self.show_toast(&t("The game is over in this position"), false); return; }
        let elo = if ELOS.contains(&self.s.practical_elo) { self.s.practical_elo } else { 1600 };
        let ms = if TIMES.iter().any(|x| x.0 == self.s.practical_ms) { self.s.practical_ms } else { 10000 };
        self.practical = Some(Practical { node: self.game.current, pos: *self.game.pos(), elo, ms, run: None, reader: Reader::default(), rows: vec![], planned: 0, asked: false });
    }

    fn practical_start(&mut self, ctx: &Context) {
        if self.long_job() || !self.ensure_engine(ctx) { if let Some(e) = self.engine_error.clone() { self.show_toast(&e, true); } return; }
        if !self.engine.name.is_empty() && !self.engine.name.to_lowercase().starts_with("rsengine") {
            self.show_toast(&t("Practical chances need rsengine as the main engine (Settings → Engine file)"), true);
            return;
        }
        let was_on = self.engine_on;
        let mut ev = vec![];
        self.engine.stop(&mut ev);
        self.search_tag += 1;
        self.search_node = None;
        let tag = self.search_tag;
        let Some(d) = &mut self.practical else { return };
        let moves: Vec<String> = self.game.path(d.node).iter().map(|&x| self.game.node(x).uci.clone()).collect();
        let job = Job { tag, fen: self.game.start_fen.clone(), moves, go: Go::Practical { movetime: d.ms as u64, elo: d.elo }, multipv: None, searchmoves: vec![] };
        (d.rows, d.planned, d.asked, d.reader) = (vec![], 0, true, Reader::default());
        d.run = Some(Run { tag, t0: Instant::now(), was_on, pending: Some(job) });
        (self.s.practical_elo, self.s.practical_ms) = (d.elo, d.ms);
        self.s.save();
        self.practical_tick();
    }

    /// Starts the search when the engine is ready
    pub(super) fn practical_tick(&mut self) {
        let Some(r) = self.practical.as_mut().and_then(|d| d.run.as_mut()) else { return };
        if r.pending.is_none() { return; }
        if !self.engine.running() { self.practical_finish(true); return; }
        if self.engine.state == engine::State::Starting { return; }
        let job = r.pending.take().unwrap();
        r.t0 = Instant::now();
        let mut ev = vec![];
        self.engine.search(job, &mut ev);
    }

    /// Takes the lines of the engine that belong to it
    pub(super) fn practical_line(&mut self, text: &str) -> bool {
        if !text.starts_with("practical ") { return false; }
        if let Some(d) = self.practical.as_mut().filter(|d| d.run.is_some()) {
            if let Some((rows, planned)) = d.reader.feed(text) { (d.rows, d.planned) = (rows, planned); }
        }
        true
    }

    pub(super) fn practical_best(&mut self, tag: u64) -> bool {
        let mine = self.practical.as_ref().and_then(|d| d.run.as_ref()).is_some_and(|r| r.tag == tag);
        if mine { self.practical_finish(false); }
        mine
    }

    pub(super) fn practical_cancelled(&mut self, tag: u64) {
        if self.practical.as_ref().and_then(|d| d.run.as_ref()).is_some_and(|r| r.tag == tag) { self.practical_finish(true); }
    }

    /// The search is over. `lost`: the engine closed or was given something else to do.
    pub(super) fn practical_finish(&mut self, lost: bool) {
        let Some(r) = self.practical.as_mut().and_then(|d| d.run.take()) else { return };
        if lost && self.practical.as_ref().is_some_and(|d| d.rows.is_empty()) { if let Some(d) = &mut self.practical { d.asked = false; } }
        if r.was_on && self.engine_on { self.start_analysis(); }
    }

    /// Closes the dialog and ends its search
    pub(super) fn practical_close(&mut self) {
        let Some(d) = self.practical.take() else { return };
        let Some(r) = d.run else { return };
        let mut ev = vec![];
        self.engine.stop(&mut ev);
        if r.was_on && self.engine_on { self.start_analysis(); }
    }

    pub(super) fn practical_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(d) = &self.practical else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 620.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let elos: Vec<String> = ELOS.iter().map(|x| x.to_string()).collect();
        let times: Vec<String> = TIMES.iter().map(|x| t(x.1)).collect();
        let (er, tr) = (form::seg_rows(&p0, &elos, bw, true), form::seg_rows(&p0, &times, bw, true));
        let running = d.run.is_some();
        let list: Vec<Words> = d.rows.iter().filter_map(|r| words(&d.pos, r)).collect();
        let status = match &d.run {
            Some(_) if d.planned == 0 => t("Looking for the good moves…"),
            Some(_) => tv("{n} of {count} moves examined", &[("n", &d.rows.len().to_string()), ("count", &d.planned.to_string())]),
            None if d.asked && d.planned == 1 => t("No other move comes close to this one."),
            None if !list.is_empty() => t("Points to expect against the best replies → against this opponent. The move that promises the most is on top."),
            None => t("Often several moves are about equally good. rsengine looks for the one that this opponent is most likely to answer badly. The replies come from rsengine’s own playing level at that Elo, so this is an estimate and not a statistic about people."),
        };
        let lines_h = |x: &Words| 22.0 + [&x.text, &x.slips].iter().filter(|s| !s.is_empty()).map(|s| gfx::galley_lines(&p0, s, gfx::font(12.5, 400), pal.muted, bw - 20.0, LH).rows.len() as f32 * LH).sum::<f32>() + 14.0;
        let list_h: f32 = list.iter().map(|x| lines_h(x) + 6.0).sum();
        let seg_h = (23.0 + form::seg_height(er.len()) + 16.0) + (23.0 + form::seg_height(tr.len()) + 16.0);
        let bar_h = if running { 10.0 } else { 0.0 };
        let status_h = form::small_para_height(&p0, &pal, bw, &status) + bar_h + 10.0;
        // room for the answer from the start, so that the dialog keeps its size while the moves come in
        let want = if running || d.asked { list_h.max(200.0) } else { 0.0 };
        let shown = want.min((full.height() - 16.0 - 130.0 - seg_h - status_h).max(90.0));
        let buttons = [if running { t("Stop") } else { t("Close") }, t("Start")];
        let part = d.run.as_ref().map(|r| (r.t0.elapsed().as_millis() as f32 / d.ms as f32).min(1.0)).unwrap_or(0.0);
        let (mut elo, mut ms) = (d.elo, d.ms);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "practical", &t("Practical chances"), w, seg_h + status_h + if want > 0.0 { shown } else { 0.0 }, &buttons[..if running { 1 } else { 2 }]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        let mut y = body.top();
        let mut play = None;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            if running { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let at = ELOS.iter().position(|x| *x == elo).unwrap_or(2);
            if let Some(i) = super::deep::seg_control(&mut kit, &p, body, &mut y, &t("Elo of the opponent"), &elos, &er, at, "practical-elo") { elo = ELOS[i]; }
            let at = TIMES.iter().position(|x| x.0 == ms).unwrap_or(1);
            if let Some(i) = super::deep::seg_control(&mut kit, &p, body, &mut y, &t("Time"), &times, &tr, at, "practical-time") { ms = TIMES[i].0; }
        }
        if running {
            let bar = Rect::from_min_size(Pos2::new(body.left(), y), Vec2::new(bw, 4.0));
            gfx::fill_rect(&p, bar, 2.0, pal.well);
            gfx::fill_rect(&p, Rect::from_min_size(bar.min, Vec2::new(bw * part, 4.0)), 2.0, pal.accent);
            y += bar_h;
            ui.ctx().request_repaint_after(std::time::Duration::from_millis(100));
        }
        y += form::small_para(&p, &pal, body.left(), y, bw, &status, None) + 10.0;
        if !list.is_empty() {
            let area = Rect::from_min_max(Pos2::new(body.left(), y), Pos2::new(body.right(), (y + shown).min(body.bottom())));
            let mut lui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(area));
            lui.set_clip_rect(area);
            egui::ScrollArea::vertical().id_salt("practical-list").auto_shrink([false, false]).show_in_dialog(&mut lui, |ui| {
                let (_, whole) = ui.allocate_space(Vec2::new(bw, list_h));
                let p = ui.painter().clone();
                let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
                let mut y = whole.top();
                for (i, x) in list.iter().enumerate() {
                    let r = Rect::from_min_size(Pos2::new(whole.left(), y), Vec2::new(bw, lines_h(x)));
                    let resp = kit.hit(r, ("practical-row", i), !running);
                    gfx::box_rect(&p, r, 6.0, if resp.hovered() { pal.panel2 } else { pal.well }, if i == 0 && !running { pal.accent_line } else { pal.line_soft });
                    let (lx, ty) = (r.left() + 10.0, r.top() + 7.0);
                    let nr = gfx::text_in_line(&p, lx, ty, 20.0, &x.name, gfx::font(14.5, 600), pal.text);
                    gfx::text_in_line(&p, nr.right() + 12.0, ty, 20.0, &x.score, gfx::font(13.0, 400), pal.muted);
                    let pw = gfx::text_width(&p, &x.points, gfx::font(13.5, 600));
                    gfx::text_in_line(&p, r.right() - 10.0 - pw, ty, 20.0, &x.points, gfx::font(13.5, 600), pal.text);
                    let mut ly = ty + 22.0;
                    for s in [&x.text, &x.slips] {
                        if s.is_empty() { continue; }
                        let g = gfx::galley_lines(&p, s, gfx::font(12.5, 400), pal.muted, bw - 20.0, LH);
                        let h = g.rows.len() as f32 * LH;
                        gfx::paint_lines(&p, lx, ly, LH, 12.5, g, pal.muted);
                        ly += h;
                    }
                    if resp.clicked() { play = Some(i); }
                    y += r.height() + 6.0;
                }
            });
        }
        self.svg = svg;
        if let Some(d) = &mut self.practical { (d.elo, d.ms) = (elo, ms); }
        let enter = !running && ui.ctx().input(|i| i.key_pressed(Key::Enter));
        if let Some(uci) = play.and_then(|i| self.practical.as_ref()?.rows.get(i).map(|r| r.uci.clone())) {
            let at = self.practical.as_ref().map(|d| d.node).unwrap_or(self.game.current);
            self.practical_close();
            self.snapshot();
            if let Some(n) = self.game.play_uci(&uci, at) { self.game.go_to(n); }
            self.changed(true);
        } else if clicked == Some(1) || enter {
            let ctx = ui.ctx().clone();
            self.practical_start(&ctx);
        } else if running && clicked == Some(0) {
            // the engine answers with what it has
            let mut ev = vec![];
            self.engine.stop(&mut ev);
        } else if close || clicked == Some(0) { self.practical_close(); }
    }

    /// For the walk through the screens: an answer with made-up numbers
    pub(super) fn tour_practical(&mut self) {
        self.game = crate::chess::pgn::parse_game("1. e4 e5 2. Nf3 Nc6 3. Bc4 Nf6 *").unwrap_or_default();
        self.game.to_end();
        self.practical_open();
        let Some(d) = &mut self.practical else { return };
        for l in ["begin elo 1600 moves 2 of 2", "move f3g5 score cp 1 best 501 against 577 holds 657 good 1 depth 14", "reply d7d5 chance 657 loss 0 score cp 1 pv e4d5",
            "reply f8c5 chance 108 loss 83 score cp 85 pv", "reply f6d5 chance 96 loss 392 score cp 285 pv", "reply c6d4 chance 54 loss 302 score mate 5 pv",
            "move d2d3 score cp 8 best 507 against 531 holds 857 good 3 depth 14", "reply f8c5 chance 900 loss 0 score cp 8 pv", "done"] {
            if let Some((rows, planned)) = d.reader.feed(&format!("practical {l}")) { (d.rows, d.planned, d.asked) = (rows, planned, true); }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_report_is_read_and_put_into_words() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.tour_practical();
        let d = a.practical.as_ref().unwrap();
        assert_eq!((d.rows.len(), d.planned, d.rows[0].replies.len()), (2, 2, 4));
        let w = words(&d.pos, &d.rows[0]).unwrap();
        assert_eq!((w.name.as_str(), w.score.as_str(), w.points.as_str()), ("4.Ng5", "+0.01", "50% → 58%"));
        assert_eq!(w.text, "Only 4...d5 holds, and this opponent finds it 66% of the time.");
        assert_eq!(w.slips, "Likely mistakes: 4...Nd5 10% (+2.85), 4...Nd4 5% (#5), 4...Bc5 11% (+0.85)");
        let w = words(&d.pos, &d.rows[1]).unwrap();
        assert_eq!((w.text.as_str(), w.slips.as_str()), ("This opponent finds a good reply 86% of the time.", "No mistake is likely here."));
        // a line of another search, and a report that is cut short
        let mut r = Reader::default();
        assert!(r.feed("deep begin round 1").is_none() && r.feed("practical move").is_none() && r.feed("practical reply d7d5 chance 1").is_none());
        assert_eq!(r.feed("practical done"), Some((vec![], 0)));
    }

    #[test]
    fn scores_are_shown_from_whites_side() {
        let pos = Position::start().apply(&Position::start().move_from_uci("e2e4").unwrap());
        let row = Row { uci: "e7e5".into(), cp: Some(-20), best: 480, against: 480, good: 0, ..Row::default() };
        let w = words(&pos, &row).unwrap();
        assert_eq!((w.name.as_str(), w.score.as_str(), w.text.as_str(), w.slips.as_str()), ("1...e5", "+0.20", "The game is over after this move.", ""));
        assert!(words(&pos, &Row { uci: "e2e4".into(), ..Row::default() }).is_none());
    }
}

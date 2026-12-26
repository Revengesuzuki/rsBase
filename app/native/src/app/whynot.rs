// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! "Why not this move?": the user names a move without playing it, on the board, in the engine lines or in the opening
//! tree. rsengine explains it in the Explain dialog, next to the scores of the move and of the best move. The dialog
//! lies over the side panel, and the board shows the position after the move with the engine's answer as an arrow.

use std::collections::HashMap;

use egui::{Context, Pos2, Rect, Vec2};

use super::{RsApp, View};
use crate::chess::game::{Game, NodeId};
use crate::chess::position::{Color as Side, Position};
use crate::board::{ArrowColor, AutoShape};
use crate::commentary::{self as cmt, Ev, NodeEngine, WhyAsk, WhyKind, WhyRow, WhyView};
use crate::engine;
use crate::gfx;
use crate::i18n::{local_san, t, tv};
use crate::theme::Palette;
use crate::widgets::Kit;

/// The height of one row with a move and its score
pub(super) const ROW_H: f32 = 24.0;
/// So many moves of the engine's answer go into the variation, and as many into a row of the dialog
const REPLY_MOVES: usize = 8;

/// "12." or "12..." for the side to move
fn number(p: &Position) -> String { format!("{}{}", p.fullmove, if p.turn == Side::W { "." } else { "..." }) }

/// A line in SAN with move numbers: "2...Nc6 3.Bb5 a6"
pub(super) fn line_text(pos: &Position, line: &[String]) -> String {
    let mut p = *pos;
    let mut out: Vec<String> = vec![];
    for (i, u) in line.iter().enumerate() {
        let Some(m) = p.move_from_uci(u) else { break };
        out.push(format!("{}{}", if i == 0 || p.turn == Side::W { number(&p) } else { String::new() }, local_san(&p.to_san(&m))));
        p = p.apply(&m);
    }
    out.join(" ")
}

/// The position after a line, None if a move is not legal
fn after_line(pos: &Position, line: &[String]) -> Option<Position> {
    line.iter().try_fold(*pos, |p, u| p.move_from_uci(u).map(|m| p.apply(&m)))
}

/// The copy of the game in which the line is played, and the node after its last move. None if a move is not legal.
fn scratch(game: &Game, ask: &WhyAsk) -> Option<(Game, NodeId)> {
    let mut g = game.clone();
    let mut n = ask.at;
    for u in &ask.line { n = g.play_uci(u, n)?; }
    (n != ask.at).then_some((g, n))
}

/// The rows of the dialog: the move with the engine's answer to it, then the best move if it is another one
fn rows(g: &Game, node: NodeId, before: Option<&NodeEngine>, after: Option<&NodeEngine>) -> Vec<WhyRow> {
    let nd = g.node(node);
    let Some(p) = nd.parent.map(|p| g.node(p).pos) else { return vec![] };
    let score = |e: &NodeEngine| engine::shown_score(e.ev.cp, e.ev.mate);
    let own = match (after, g.outcome(node)) {
        (Some(a), _) => (score(a), line_text(&nd.pos, &a.pv[..a.pv.len().min(REPLY_MOVES)])),
        (None, Some(o)) => (o.result.replace("1/2-1/2", "½-½"), crate::i18n::reason_text(o.reason)),
        (None, None) => (String::new(), String::new()),
    };
    let mut out = vec![WhyRow { kind: WhyKind::This, mv: line_text(&p, std::slice::from_ref(&nd.uci)), score: own.0, cont: own.1 }];
    if let Some(b) = before.filter(|b| b.pv.first().is_some_and(|u| *u != nd.uci)) {
        if let Some(m) = p.move_from_uci(&b.pv[0]) {
            // the two scores come from separate short searches, so the other move can turn out better
            let good = |e: &NodeEngine| { let w = engine::win_chance(e.ev.cp, e.ev.mate); if p.turn == Side::W { w } else { 1.0 - w } };
            let kind = if after.is_some_and(|a| good(a) >= good(b)) { WhyKind::First } else { WhyKind::Best };
            out.push(WhyRow { kind, mv: line_text(&p, &b.pv[..1]), score: score(b), cont: line_text(&p.apply(&m), &b.pv[1..b.pv.len().min(REPLY_MOVES + 1)]) });
        }
    }
    out
}

/// How much the move costs, in words, from the same two searches as the scores and the label. Empty when the move is
/// the engine's first choice or when the scores are missing.
fn verdict(g: &Game, node: NodeId, before: Option<&NodeEngine>, after: Option<&NodeEngine>) -> String {
    let nd = g.node(node);
    let (Some(p), Some(b)) = (nd.parent.map(|p| g.node(p).pos), before) else { return String::new() };
    if nd.pos.is_checkmate() || b.pv.first().is_none_or(|u| *u == nd.uci) || p.move_from_uci(&b.pv[0]).is_none() { return String::new(); }
    let (ea, wa) = match after {
        Some(a) => (a.ev, a.wdl),
        None if g.outcome(node).is_some() => (Ev::cp(0), None),
        None => return String::new(),
    };
    // plain scores are in centipawns up to the tablebase range; beyond it a difference in pawns means nothing
    let sign = if p.turn == Side::W { 1 } else { -1 };
    let mate = |e: &Ev| e.mate.map(|m| m * sign);
    let say = |k: &str, n: String| tv(k, &[("move", &line_text(&p, std::slice::from_ref(&nd.uci))), ("best", &line_text(&p, &b.pv[..1])), ("n", &n)]);
    match (mate(&b.ev), mate(&ea)) {
        (Some(m), Some(a)) if m > 0 && a > 0 => return say("{move} is just as good as {best}: it forces mate too.", String::new()),
        (_, Some(a)) if a > 0 => return say("{move} forces mate in {n}.", a.to_string()),
        (Some(m), Some(_)) if m < 0 => return say("{move} changes nothing: {best} does not prevent mate either.", String::new()),
        (Some(m), None) if m > 0 => return say("{best} forces mate in {n}; after {move} the search finds no mate.", m.to_string()),
        (_, Some(_)) => return say("{move} allows a forced mate.", String::new()),
        _ => {}
    }
    let (Some(cb), Some(ca)) = (b.ev.cp, ea.cp) else { return String::new() };
    let pawns = (cb - ca) * sign;
    let loss = cmt::loss_between(b.ev, ea, b.wdl, wa, p.turn);
    let plain = cb.abs() < engine::TB_SCORE && ca.abs() < engine::TB_SCORE;
    let n = crate::i18n::num(((pawns + 5) / 10) as f64 / 10.0, 1);
    match cmt::classify(loss, false, false, false).1 {
        "Excellent" if pawns < 30 => say("{move} is just as good as {best}.", n),
        // a large gap that changes the chances by less than 5 points: the game is decided with both moves
        l if l == "Excellent" || (l == "Good" && pawns >= 150) => say("{move} scores lower than {best}, but the chances stay about the same.", n),
        // under 0.05 the text would read "0.0"
        _ if !plain || pawns < 5 => say("{move} is weaker than {best}.", n),
        "Good" => say("{move} is playable, but {n} pawns weaker than {best}.", n),
        _ => say("{move} costs {n} pawns compared with {best}.", n),
    }
}

pub(super) fn paint_rows(p: &egui::Painter, pal: &Palette, rows: &[WhyRow], at: Pos2, w: f32) {
    let label = |r: &WhyRow| match r.kind { WhyKind::This => t("This move"), WhyKind::Best => t("Best move"), WhyKind::First => t("First choice") };
    let (lf, mf, cf) = (gfx::font(12.5, 400), gfx::font(14.0, 600), gfx::font(12.5, 400));
    let widest = |f: &dyn Fn(&WhyRow) -> f32| rows.iter().map(f).fold(0.0, f32::max);
    let c1 = widest(&|r| gfx::text_width(p, &label(r), lf.clone())) + 12.0;
    let c2 = widest(&|r| gfx::text_width(p, &r.mv, mf.clone())) + 12.0;
    let c3 = widest(&|r| gfx::text_width(p, &r.score, mf.clone())) + 12.0;
    for (i, r) in rows.iter().enumerate() {
        let y = at.y + ROW_H * i as f32;
        gfx::text_in_line(p, at.x, y, ROW_H, &label(r), lf.clone(), pal.muted);
        gfx::text_in_line(p, at.x + c1, y, ROW_H, &r.mv, mf.clone(), pal.text);
        let sw = gfx::text_width(p, &r.score, mf.clone());
        gfx::text_in_line(p, at.x + c1 + c2 + c3 - 12.0 - sw, y, ROW_H, &r.score, mf.clone(), pal.text);
        let x = at.x + c1 + c2 + c3;
        gfx::text_in_line(p, x, y, ROW_H, &gfx::ellipsize(p, &r.cont, &cf, at.x + w - x), cf.clone(), pal.muted);
    }
}

impl RsApp {
    /// Waits for a move. The same key or menu entry again ends the waiting.
    pub(super) fn why_start(&mut self, ctx: &Context) {
        if self.why_cancel() || self.explain.is_some() || self.dialog.is_some() || self.view != View::Analysis { return; }
        if !self.why_possible() { return; }
        if self.game.pos().legal_moves().is_empty() { self.show_toast(&t("There is no legal move in this position"), false); return; }
        self.board.clear_selection();
        self.why_pick = true;
        ctx.request_repaint();
    }

    pub(super) fn why_possible(&mut self) -> bool {
        if !self.in_analysis() { self.show_toast(&t("Analysis is off during a game or match"), false); return false; }
        if self.run.is_some() || self.deep.is_some() || self.jobs.run.is_some() || self.md.playout.is_some() { self.show_toast(&t("An analysis is running; stop it first"), false); return false; }
        true
    }

    /// Asks about the last move of `line`, which starts at the node `at`
    pub(super) fn why_ask(&mut self, at: NodeId, line: Vec<String>) {
        self.why_pick = false;
        self.board.cancel_anim();
        self.board.clear_selection();
        if self.explain.is_some() || self.dialog.is_some() || !self.why_possible() { return; }
        let Some(ctx) = self.ctx.clone() else { return };
        let ask = WhyAsk { at, line };
        let Some((g, node)) = scratch(&self.game, &ask) else { return };
        self.explain_start(&ctx, g, node, Some(ask));
        if self.explain.is_none() { if let Some(e) = self.engine_error.clone() { self.show_toast(&e, true); } }
    }

    /// Ends the waiting or the searches. Returns true when there was something to end.
    pub(super) fn why_cancel(&mut self) -> bool {
        if self.why_pick { self.why_pick = false; self.board.clear_selection(); return true; }
        if self.explain.as_ref().is_some_and(|j| j.ask.is_some()) { self.explain_stop(); return true; }
        false
    }

    /// Ends the waiting where it is not possible, and drops an answer or a search about a position that is no longer on
    /// the board
    pub(super) fn why_tick(&mut self) {
        let here = self.view == View::Analysis && self.in_analysis();
        let gone = |a: &WhyAsk| !here || a.at != self.game.current;
        let old = self.dialog.as_ref().and_then(|d| d.why.as_ref()).is_some_and(|v| gone(&v.ask) || after_line(self.game.pos(), &v.ask.line).is_none_or(|p| p.to_fen() != v.board.0.to_fen()));
        let stop = self.explain.as_ref().and_then(|j| j.ask.as_ref()).is_some_and(gone);
        if old { self.dialog = None; }
        if stop { self.explain_stop(); }
        if self.why_pick && (self.view != View::Analysis || !self.in_analysis() || self.run.is_some() || self.deep.is_some()) { self.why_pick = false; }
    }

    /// The menu of a move in the engine lines or the opening tree (right-click)
    pub(super) fn why_menu(&mut self, line: Vec<String>, at: Pos2, engine_line: bool) {
        if !self.in_analysis() { return; }
        self.why_line = Some(WhyAsk { at: self.game.current, line });
        let mut items = vec![Some((t("Why not this move?"), String::new(), "gm-why-line"))];
        // a move of the opening tree belongs to no engine line
        if engine_line { items.push(Some((t("Explain the engine’s line"), String::new(), "gm-walk-line"))); }
        self.menu = Some(super::deep::Menu { at, items });
    }

    /// The texts are there: opens the Explain dialog with the scores of both moves
    pub(super) fn why_done(&mut self, move_text: Option<String>, pos_text: Option<String>) {
        let Some(j) = self.explain.as_ref() else { return };
        let Some(ask) = j.ask.clone() else { return };
        let (g, node) = (&j.game, j.node);
        let Some(p) = g.node(node).parent else { return };
        let rows = rows(g, node, j.before.as_ref(), j.after.as_ref());
        // the label is read from the same two searches as the scores
        let found: HashMap<NodeId, NodeEngine> = [(p, &j.before), (node, &j.after)].into_iter().filter_map(|(n, e)| e.clone().map(|e| (n, e))).collect();
        let label = cmt::label_of(g, &found, node, false, false);
        let title = tv("Why not {move}?", &[("move", &line_text(&g.node(p).pos, std::slice::from_ref(&g.node(node).uci)))]);
        let reply = j.after.as_ref().map(|a| a.pv.iter().take(REPLY_MOVES).cloned().collect()).unwrap_or_default();
        let verdict = crate::i18n::stops(verdict(g, node, j.before.as_ref(), j.after.as_ref()));
        let text = match (&move_text, &pos_text) {
            (None, None) => t("This engine cannot write commentary; it is an rsengine feature"),
            (Some(m), _) if !m.trim().is_empty() => crate::i18n::stops(m.clone()),
            _ if !verdict.is_empty() => String::new(),
            _ if j.before.as_ref().and_then(|b| b.pv.first()) == Some(&g.node(node).uci) => t("This is the engine’s first choice."),
            _ => t("rsengine has no remark on this move. The scores show the difference."),
        };
        let text = [verdict, text].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(" ");
        let pos_text = pos_text.filter(|p| !p.trim().is_empty()).map(|p| cmt::position_text(&p, None));
        let nd = g.node(node);
        let board = (nd.pos, nd.mv.map(|m| (m.from, m.to)));
        self.explain_finish();
        self.dialog = Some(cmt::ExplainDialog { node, title, move_text: Some(text), pos_text, why: Some(WhyView { ask, reply, label, rows, board }) });
    }

    /// While the answer is open the board shows the position after the move, and the engine's answer as an arrow
    pub(super) fn why_board(&self) -> Option<(Position, Option<(u8, u8)>, Vec<AutoShape>)> {
        let v = self.dialog.as_ref()?.why.as_ref()?;
        let reply = v.reply.first().and_then(|u| v.board.0.move_from_uci(u));
        let arrows = reply.map(|m| AutoShape { from: m.from, to: m.to, color: ArrowColor::Red, width: 14.0, opacity: 0.82 }).into_iter().collect();
        Some((v.board.0, v.board.1, arrows))
    }

    /// Puts the move and the engine's answer into the game and goes to the position after the move
    pub(super) fn why_show(&mut self, v: &WhyView) {
        if !self.can_edit() { return; }
        self.snapshot();
        let mut n = v.ask.at;
        for u in &v.ask.line { match self.game.play_uci(u, n) { Some(c) => n = c, None => return } }
        let shown = n;
        for u in &v.reply { match self.game.play_uci(u, n) { Some(c) => n = c, None => break } }
        self.board.cancel_anim();
        self.game.go_to(shown);
        self.changed(true);
    }

    /// While a move is awaited or examined: a frame around the board, and a strip over the head of the side panel that
    /// says so and has a button to cancel
    pub(super) fn why_strip(&mut self, ui: &mut egui::Ui, board: Rect, side: Rect) {
        let asked = self.explain.as_ref().filter(|j| j.ask.is_some()).map(|j| { let nd = j.game.node(j.node); nd.parent.map(|p| line_text(&j.game.node(p).pos, std::slice::from_ref(&nd.uci))).unwrap_or_default() });
        let text = match &asked {
            Some(m) => tv("The engine examines {move}…", &[("move", m)]),
            None if self.why_pick => t("Why not this move? Make it on the board or click it in the engine lines or the opening tree. It is not added to the game."),
            None => return,
        };
        let pal = self.pal;
        ui.painter().rect_stroke(board.expand(3.0), 0.0, egui::Stroke::new(2.0, pal.accent_line), egui::StrokeKind::Middle);
        let layer = egui::LayerId::new(egui::Order::Middle, egui::Id::new("why-strip"));
        let p = ui.painter().clone().with_layer_id(layer);
        let label = t("Cancel");
        let bw = gfx::text_width(&p, &label, gfx::font(12.5, 500)) + 24.0;
        let tw = side.width() - 14.0 * 2.0 - bw - 12.0;
        let g = gfx::galley_lines(&p, &text, gfx::font(13.5, 500), pal.text, tw, 20.0);
        let r = Rect::from_min_size(side.min, Vec2::new(side.width(), (20.0 * g.rows.len() as f32).max(30.0) + 20.0));
        gfx::shadow(&p, r, 8.0, pal.shadow_a);
        gfx::box_rect(&p, r, 8.0, pal.menu_bg, pal.accent_line);
        let gh = 20.0 * g.rows.len() as f32;
        gfx::paint_lines(&p, r.left() + 14.0, r.center().y - gh / 2.0, 20.0, 13.5, g, pal.text);
        let mut svg = std::mem::take(&mut self.svg);
        let clicked = {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
            // the strip takes the clicks, so that nothing under it reacts
            cui.interact(r, egui::Id::new("why-strip-back"), egui::Sense::click());
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            kit.button(Pos2::new(r.right() - 14.0 - bw, r.center().y - 15.0), 30.0, "why-cancel", None, &label, None, true, "Esc").0.clicked()
        };
        self.svg = svg;
        if clicked { self.why_cancel(); }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn found(cp: i32, pv: &str) -> NodeEngine { NodeEngine { ev: Ev::cp(cp), pv: pv.split(' ').map(String::from).collect(), depth: 12, wdl: None, more: vec![] } }

    #[test]
    fn a_move_is_asked_about_in_a_copy_of_the_game() {
        let g = crate::chess::pgn::parse_game("1. e4 e5 2. Nf3 *").unwrap();
        let at = g.mainline().into_iter().find(|&n| g.node(n).san == "e5").unwrap();
        let count = g.nodes.len();
        let (c, n) = scratch(&g, &WhyAsk { at, line: vec!["d1h5".into()] }).unwrap();
        assert_eq!((g.nodes.len(), c.nodes.len(), c.node(n).san.as_str(), c.node(n).parent), (count, count + 1, "Qh5", Some(at)));
        // a move of the game keeps its node, and an illegal one is refused
        let (c, n) = scratch(&g, &WhyAsk { at, line: vec!["g1f3".into()] }).unwrap();
        assert_eq!((c.nodes.len(), c.node(n).san.as_str()), (count, "Nf3"));
        assert!(scratch(&g, &WhyAsk { at, line: vec!["e1e3".into()] }).is_none());
        assert!(scratch(&g, &WhyAsk { at, line: vec![] }).is_none());
        // the answer is dropped when the same line no longer gives the same position
        assert_eq!(after_line(&g.node(at).pos, &["g1f3".into()]).unwrap().to_fen(), c.node(n).pos.to_fen());
        assert!(after_line(&g.node(at).pos, &["e1e3".into()]).is_none());
        // a later move of an engine line
        let (c, n) = scratch(&g, &WhyAsk { at, line: vec!["f1c4".into(), "g8f6".into()] }).unwrap();
        assert_eq!((c.node(n).san.as_str(), c.node(c.node(n).parent.unwrap()).san.as_str()), ("Nf6", "Bc4"));
    }

    #[test]
    fn the_rows_name_the_move_and_the_best_move() {
        let g = crate::chess::pgn::parse_game("1. e4 e5 *").unwrap();
        let at = *g.mainline().last().unwrap();
        let (c, n) = scratch(&g, &WhyAsk { at, line: vec!["d1h5".into()] }).unwrap();
        let best = found(30, "g1f3 b8c6 f1b5");
        let r = rows(&c, n, Some(&best), Some(&found(-40, "b8c6 f1c4")));
        assert_eq!(r.len(), 2);
        assert_eq!((r[0].kind, r[0].mv.as_str(), r[0].score.as_str(), r[0].cont.as_str()), (WhyKind::This, "2.Qh5", "−0.40", "2...Nc6 3.Bc4"));
        assert_eq!((r[1].kind, r[1].mv.as_str(), r[1].score.as_str(), r[1].cont.as_str()), (WhyKind::Best, "2.Nf3", "+0.30", "2...Nc6 3.Bb5"));
        // a move that scores better than the first choice is not set against a "best move"
        assert_eq!(rows(&c, n, Some(&best), Some(&found(45, "b8c6")))[1].kind, WhyKind::First);
        // the best move itself has one row
        let (c, n) = scratch(&g, &WhyAsk { at, line: vec!["g1f3".into()] }).unwrap();
        assert_eq!(rows(&c, n, Some(&best), Some(&found(30, "b8c6"))).len(), 1);
    }

    #[test]
    fn the_verdict_says_what_the_move_costs() {
        let g = crate::chess::pgn::parse_game("1. e4 e5 *").unwrap();
        let at = *g.mainline().last().unwrap();
        let (c, n) = scratch(&g, &WhyAsk { at, line: vec!["d1h5".into()] }).unwrap();
        let ev = |cp: Option<i32>, mate: Option<i32>| NodeEngine { ev: Ev { cp, mate }, ..found(0, "g1f3 b8c6") };
        let v = |b: &NodeEngine, a: &NodeEngine| verdict(&c, n, Some(b), Some(a));
        let best = found(30, "g1f3 b8c6");
        assert_eq!(v(&best, &found(-340, "b8c6")), "2.Qh5 costs 3.7 pawns compared with 2.Nf3.");
        assert_eq!(v(&best, &found(25, "b8c6")), "2.Qh5 is just as good as 2.Nf3.");
        assert_eq!(v(&best, &found(60, "b8c6")), "2.Qh5 is just as good as 2.Nf3.");
        assert_eq!(v(&best, &found(-5, "b8c6")), "2.Qh5 is playable, but 0.4 pawns weaker than 2.Nf3.");
        // far ahead with both moves: no price, because the chances are the same
        assert_eq!(v(&found(1500, "g1f3"), &found(900, "b8c6")), "2.Qh5 scores lower than 2.Nf3, but the chances stay about the same.");
        assert_eq!(v(&ev(None, Some(3)), &found(200, "b8c6")), "2.Nf3 forces mate in 3; after 2.Qh5 the search finds no mate.");
        assert_eq!(v(&ev(None, Some(3)), &ev(None, Some(5))), "2.Qh5 is just as good as 2.Nf3: it forces mate too.");
        assert_eq!(v(&best, &ev(None, Some(4))), "2.Qh5 forces mate in 4.");
        assert_eq!(v(&best, &ev(None, Some(-2))), "2.Qh5 allows a forced mate.");
        assert_eq!(v(&ev(None, Some(-4)), &ev(None, Some(-2))), "2.Qh5 changes nothing: 2.Nf3 does not prevent mate either.");
        // the first choice itself, and a search without a result
        assert_eq!(v(&found(30, "d1h5 b8c6"), &found(-340, "b8c6")), "");
        assert_eq!((verdict(&c, n, None, Some(&best)), verdict(&c, n, Some(&best), None)), (String::new(), String::new()));
    }

    #[test]
    fn the_verdict_is_read_from_the_side_that_moves() {
        let g = crate::chess::pgn::parse_game("1. e4 *").unwrap();
        let at = *g.mainline().last().unwrap();
        let (c, n) = scratch(&g, &WhyAsk { at, line: vec!["f7f6".into()] }).unwrap();
        assert_eq!(verdict(&c, n, Some(&found(30, "e7e5 g1f3")), Some(&found(150, "d2d4"))), "1...f6 costs 1.2 pawns compared with 1...e5.");
        let mate = NodeEngine { ev: Ev { cp: None, mate: Some(2) }, ..found(0, "d2d4") };
        assert_eq!(verdict(&c, n, Some(&found(30, "e7e5 g1f3")), Some(&mate)), "1...f6 allows a forced mate.");
        // a promotion, and castling in Chess960 (the king takes its own rook)
        let g = Game::new("8/1P3k2/8/8/3r4/5K2/5P2/8 w - - 0 1", false).unwrap();
        let (c, n) = scratch(&g, &WhyAsk { at: g.root, line: vec!["b7b8r".into()] }).unwrap();
        assert_eq!(verdict(&c, n, Some(&found(900, "b7b8q f7e6")), Some(&found(60, "d4d6"))), "1.b8=R costs 8.4 pawns compared with 1.b8=Q.");
        let g = Game::new("1k6/8/8/8/8/8/PPP5/1KR5 w C - 0 1", true).unwrap();
        let (c, n) = scratch(&g, &WhyAsk { at: g.root, line: vec!["b1c1".into()] }).unwrap();
        assert_eq!(verdict(&c, n, Some(&found(500, "c2c4 b8b7")), Some(&found(499, "b8b7"))), "1.O-O is just as good as 1.c4.");
    }

    #[test]
    fn a_stalemate_costs_the_whole_lead() {
        let g = Game::new("7k/5Q2/8/6K1/8/8/8/8 w - - 0 1", false).unwrap();
        let (c, n) = scratch(&g, &WhyAsk { at: g.root, line: vec!["g5g6".into()] }).unwrap();
        assert_eq!(verdict(&c, n, Some(&found(900, "g5h6")), None), "1.Kg6 costs 9.0 pawns compared with 1.Kh6.");
    }

    #[test]
    fn a_move_that_ends_the_game_shows_the_result() {
        let g = Game::new("7k/5Q2/8/6K1/8/8/8/8 w - - 0 1", false).unwrap();
        let (c, n) = scratch(&g, &WhyAsk { at: g.root, line: vec!["g5g6".into()] }).unwrap();
        let r = rows(&c, n, Some(&found(900, "g5h6")), None);
        assert_eq!((r[0].score.as_str(), r[0].cont.is_empty()), ("½-½", false));
    }
}

//! "Why not this move?": the user names a move without playing it, on the board, in the engine lines or in the opening
//! tree. rsengine explains it in the Explain dialog, next to the scores of the move and of the best move.

use std::collections::HashMap;

use egui::{Context, Pos2, Rect, Vec2};

use super::{RsApp, View};
use crate::chess::game::{Game, NodeId};
use crate::chess::position::{Color as Side, Position};
use crate::commentary::{self as cmt, NodeEngine, WhyAsk, WhyKind, WhyRow, WhyView};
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
fn line_text(pos: &Position, line: &[String]) -> String {
    let mut p = *pos;
    let mut out: Vec<String> = vec![];
    for (i, u) in line.iter().enumerate() {
        let Some(m) = p.move_from_uci(u) else { break };
        out.push(format!("{}{}", if i == 0 || p.turn == Side::W { number(&p) } else { String::new() }, local_san(&p.to_san(&m))));
        p = p.apply(&m);
    }
    out.join(" ")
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
    let score = |e: &NodeEngine| engine::format_score(e.ev.cp, e.ev.mate);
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

    fn why_possible(&mut self) -> bool {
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

    pub(super) fn why_tick(&mut self) {
        if self.why_pick && (self.view != View::Analysis || !self.in_analysis() || self.run.is_some() || self.deep.is_some()) { self.why_pick = false; }
    }

    /// The menu of a move in the engine lines or the opening tree (right-click)
    pub(super) fn why_menu(&mut self, line: Vec<String>, at: Pos2) {
        if !self.in_analysis() { return; }
        self.why_line = Some(WhyAsk { at: self.game.current, line });
        self.menu = Some(super::deep::Menu { at, items: vec![Some((t("Why not this move?"), String::new(), "gm-why-line"))] });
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
        let label = cmt::label_of(g, &found, node, false, "");
        let title = tv("Why not {move}?", &[("move", &line_text(&g.node(p).pos, std::slice::from_ref(&g.node(node).uci)))]);
        let reply = j.after.as_ref().map(|a| a.pv.iter().take(REPLY_MOVES).cloned().collect()).unwrap_or_default();
        let text = match (&move_text, &pos_text) {
            (None, None) => t("This engine cannot write commentary; it is an rsengine feature"),
            (Some(m), _) if !m.trim().is_empty() => crate::i18n::stops(m.clone()),
            _ => t("rsengine has no remark on this move. The scores show the difference."),
        };
        let pos_text = pos_text.filter(|p| !p.trim().is_empty()).map(|p| cmt::position_text(&p, None));
        self.explain_finish();
        self.dialog = Some(cmt::ExplainDialog { node, title, move_text: Some(text), pos_text, why: Some(WhyView { ask, reply, label, rows }) });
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
    use crate::commentary::Ev;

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
    fn a_move_that_ends_the_game_shows_the_result() {
        let g = Game::new("7k/5Q2/8/6K1/8/8/8/8 w - - 0 1", false).unwrap();
        let (c, n) = scratch(&g, &WhyAsk { at: g.root, line: vec!["g5g6".into()] }).unwrap();
        let r = rows(&c, n, Some(&found(900, "g5h6")), None);
        assert_eq!((r[0].score.as_str(), r[0].cont.is_empty()), ("½-½", false));
    }
}

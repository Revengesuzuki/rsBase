// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Play out the position: an engine plays the position on the board to the end several times, against itself or
//! against a second engine of the list, and the results show how the position tends to go. The board does not show
//! these games. Afterwards they can be added as variations or opened as a database.

use std::time::Instant;

use egui::{Color32, Context, Pos2, Rect, Vec2};

use super::form;
use super::modes::{Eng, EngOut};
use super::{RsApp, View};
use crate::chess::game::{Game, NodeId};
use crate::chess::pgn;
use crate::chess::position::Color as Side;
use crate::engine::{Go, Info};
use crate::engines::{self as el, Entry};
use crate::gfx;
use crate::i18n::{local_san, reason_text, t, tn, tv};
use crate::theme;
use crate::widgets::Kit;

const TIMES: [u64; 4] = [200, 500, 1000, 3000];
const COUNTS: [usize; 4] = [2, 4, 10, 20];
const VARY_PLIES: usize = 6;
const VARY_CP: i32 = 30;
const MAX_PLIES: usize = 400;
const MATE: i32 = 100000;

/// The score of a line for the side to move (a mate in n is MATE - n)
pub fn score_of(l: &Info) -> Option<i32> {
    if let Some(m) = l.mate { return Some(if m > 0 { MATE - m } else { -MATE - m }); }
    l.cp
}

/// Picks one of the MultiPV lines for variety: any move within max_loss of the best. A forced mate is always played.
pub fn pick_varied(lines: &[Option<Info>], max_loss: i32, rnd: usize) -> Option<String> {
    let ok: Vec<&Info> = lines.iter().flatten().filter(|l| !l.pv.is_empty() && score_of(l).is_some()).collect();
    let first = ok.first()?;
    let best = score_of(first)?;
    if first.mate.is_some_and(|m| m > 0) { return Some(first.pv[0].clone()); }
    let near: Vec<&&Info> = ok.iter().filter(|l| best - score_of(l).unwrap() <= max_loss && !l.mate.is_some_and(|m| m < 0)).collect();
    if near.is_empty() { return Some(first.pv[0].clone()); }
    Some(near[rnd % near.len()].pv[0].clone())
}

/// Ends a game early when the result is clear: 10 pawns (or a mate) for 6 plies in a row, or level after move 40.
pub struct Adjudicator { win_side: Option<Side>, win_n: u32, draw: u32, ply: u32 }
impl Default for Adjudicator { fn default() -> Self { Adjudicator { win_side: None, win_n: 0, draw: 0, ply: 0 } } }
impl Adjudicator {
    pub fn feed(&mut self, turn: Side, line: Option<&Info>) -> Option<(&'static str, String)> {
        self.ply += 1;
        let Some(s) = line.and_then(score_of) else { self.win_side = None; self.win_n = 0; self.draw = 0; return None };
        let white = if turn == Side::W { s } else { -s };
        let side = if white >= 1000 { Some(Side::W) } else if white <= -1000 { Some(Side::B) } else { None };
        if side.is_some() && side == self.win_side { self.win_n += 1; } else { self.win_side = side; self.win_n = if side.is_some() { 1 } else { 0 }; }
        if self.win_n >= 6 { return Some((if side == Some(Side::W) { "1-0" } else { "0-1" }, format!("adjudicated ({})", fmt_cp(white)))); }
        self.draw = if white.abs() <= 15 { self.draw + 1 } else { 0 };
        if self.ply >= 80 && self.draw >= 16 { return Some(("1/2-1/2", "adjudicated (level)".into())); }
        None
    }
}
fn fmt_cp(white: i32) -> String {
    if white.abs() > MATE - 1000 { return format!("{}M{}", if white > 0 { "+" } else { "−" }, MATE - white.abs()); }
    format!("{}{:.1}", if white >= 0 { "+" } else { "−" }, white.abs() as f64 / 100.0)
}

#[derive(Clone, Debug)]
pub struct Played { pub moves: Vec<String>, pub result: String, pub reason: String, pub label: String, pub pgn: String }

/// (n, White wins, draws, Black wins, score of the mover in %, average number of plies)
pub fn tally(games: &[Played], turn: Side) -> (u32, u32, u32, u32, Option<u32>, u32) {
    let (mut n, mut w, mut d, mut b, mut len) = (0, 0, 0, 0, 0usize);
    for g in games { match g.result.as_str() { "1-0" => w += 1, "0-1" => b += 1, "1/2-1/2" => d += 1, _ => continue } n += 1; len += g.moves.len(); }
    if n == 0 { return (0, 0, 0, 0, None, 0); }
    let pts = if turn == Side::W { w } else { b } as f64 + d as f64 / 2.0;
    (n, w, d, b, Some((pts / n as f64 * 100.0).round() as u32), (len as f64 / n as f64).round() as u32)
}

pub fn summary_line(t6: (u32, u32, u32, u32, Option<u32>, u32), turn: Side) -> String {
    let (n, w, d, b, mover, _) = t6;
    if n == 0 { return t("No game was finished."); }
    let head = [tv("White won {w}", &[("w", &w.to_string())]), tn("{n} draw", "{n} draws", d as i64, &[]), tv("Black won {b}", &[("b", &b.to_string())])].join(", ") + &tn(" of {n} game.", " of {n} games.", n as i64, &[]);
    let pct = mover.unwrap_or(0).to_string();
    format!("{head} {}", if turn == Side::W { tv("White (to move) scored {pct}%.", &[("pct", &pct)]) } else { tv("Black (to move) scored {pct}%.", &[("pct", &pct)]) })
}

/// Adds the games as variations from `at`, with shared moves only once. Returns the number of new moves.
pub fn add_as_variations(game: &mut Game, at: NodeId, games: &[Played]) -> usize {
    let keep = game.current;
    let mut added = 0;
    for g in games {
        let mut n = at;
        let mut first = None;
        for u in &g.moves {
            let had = game.node(n).children.iter().copied().find(|&c| game.node(c).uci == *u);
            let next = match had { Some(c) => Some(c), None => game.play_uci(u, n) };
            let Some(next) = next else { break };
            if had.is_none() { added += 1; if first.is_none() { first = Some(next); } }
            n = next;
        }
        if n == at { continue; }
        if let Some(f) = first { if !g.label.is_empty() && game.node(f).pre_comment.is_empty() { game.node_mut(f).pre_comment = g.label.clone(); } }
        let note = if g.reason.is_empty() { g.result.clone() } else { format!("{}, {}", g.result, g.reason) };
        let c = &mut game.node_mut(n).comment;
        if c.is_empty() { *c = note; } else if !c.contains(&note) { c.push(' '); c.push_str(&note); }
    }
    game.current = keep;
    added
}

#[derive(Clone)]
pub struct PlayoutAsk { eng: usize, opp: usize, tm: usize, n: usize, vary: bool, opts: Vec<(String, String)> }

pub struct PlayoutRun {
    pub a: Eng,
    pub b: Option<Eng>,
    ms: u64,
    games: usize,
    vary: bool,
    start_fen: String,
    prefix: Vec<String>,
    at: NodeId,
    /// the position it started from; the move that led there can be taken back meanwhile
    at_fen: String,
    turn: Side,
    names: String,
    k: usize,
    g: Option<Game>,
    node: NodeId,
    moves: Vec<String>,
    judge: Adjudicator,
    tag: u64,
    done: Vec<Played>,
    stopped: bool,
    was_on: bool,
    started: bool,
    pub label: String,
    pub progress: f32,
}

pub struct PlayoutResults { turn: Side, done: Vec<Played>, games: usize, names: String, ms: u64, at: NodeId, at_fen: String, game_root_fen: String }

impl RsApp {
    /// For the walk through the screens: the results of six games played out from the position on the board
    pub(super) fn tour_playout_results(&mut self) {
        let at = self.game.current;
        let turn = self.game.pos().turn;
        let game = |result: &str, reason: &str, n: usize| Played { moves: vec!["e2e4".to_string(); n], result: result.into(), reason: reason.into(), label: String::new(), pgn: String::new() };
        let done = vec![game("1-0", "checkmate", 61), game("1/2-1/2", "threefold repetition", 88), game("0-1", "time forfeit", 74), game("1/2-1/2", "200-move limit", 400), game("1/2-1/2", "50-move rule", 143), game("1-0", "checkmate", 67)];
        self.md.po_results = Some(PlayoutResults { turn, done, games: 6, names: "rsengine 1.0.0-rc.1 – Stockfish 17.1 (UCI_Elo 2800)".into(), ms: 500, at, at_fen: self.game.pos().to_fen(), game_root_fen: self.game.start_fen.clone() });
    }

    pub(super) fn start_playout_dialog(&mut self) {
        if self.md.playout.is_some() { self.show_toast(&t("The position is being played out; stop it first"), false); return; }
        if self.run.is_some() || self.deep.is_some() || self.jobs.run.is_some() { self.show_toast(&t("An analysis is running; stop it first"), false); return; }
        if !self.in_analysis() { self.show_toast(&t("Playing out works on the analysis board (Analysis in the top bar)"), false); return; }
        if self.game.outcome(self.game.current).is_some() { self.show_toast(&t("The game is over in this position"), false); return; }
        self.view = View::Analysis;
        let name = { let n = super::modes::short(&self.engine.name); if n.is_empty() { "rsengine".to_string() } else { n } };
        let opts: Vec<(String, String)> = el::choices(&self.engine_list(), false).into_iter().map(|(id, l)| if id == el::BUILTIN { (id, tv("{engineLabel} (built in)", &[("engineLabel", &name)])) } else { (id, l) }).collect();
        let st = |k: &str| self.store.get(k).map(String::from);
        let eng = st("rs.playout.engine").and_then(|v| opts.iter().position(|o| o.0 == v)).unwrap_or(0);
        let opp = match st("rs.playout.opp") { Some(v) if !v.is_empty() => opts.iter().position(|o| o.0 == v).map(|i| i + 1).unwrap_or(0), _ => 0 };
        let tm = st("rs.playout.ms").and_then(|v| TIMES.iter().position(|x| x.to_string() == v)).unwrap_or(1);
        let n = st("rs.playout.n").and_then(|v| COUNTS.iter().position(|x| x.to_string() == v)).unwrap_or(2);
        self.md.playout_ask = Some(PlayoutAsk { eng, opp, tm, n, vary: st("rs.playout.vary").as_deref() != Some("0"), opts });
    }

    pub(super) fn playout_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.md.playout_ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 600.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let engs: Vec<String> = a.opts.iter().map(|o| o.1.clone()).collect();
        let mut opps = vec![t("The same engine")];
        opps.extend(engs.iter().cloned());
        let tms: Vec<String> = TIMES.iter().map(|&x| crate::i18n::seconds(x)).collect();
        let ns: Vec<String> = COUNTS.iter().map(|x| x.to_string()).collect();
        let ck = tv("Vary the first {n} moves of each game", &[("n", &(VARY_PLIES / 2).to_string())]);
        let turn = if self.game.pos().turn == Side::W { t("White") } else { t("Black") };
        let hint = tv("{turn} to move. The games are played next to your game, which stays as it is. With variety on, the first moves of each game after the first are picked among moves within 0.3 of the engine's best. Clearly won or dead level games are stopped early.", &[("turn", &turn)]);
        let two = a.opts.len() >= 2;
        let fh = |o: &[String]| form::seg_field_h(&form::seg_rows(&p0, o, bw, true)) + 16.0;
        let h = fh(&engs) + if two { fh(&opps) } else { 0.0 } + fh(&tms) + fh(&ns) + form::check_height(&p0, &pal, &ck, bw) + 16.0 + form::small_para_height(&p0, &pal, bw, &hint);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "playout-ask", &t("Play out the position"), w, h, &[t("Cancel"), t("Start")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "po-eng", &t("Engine"), &engs, a.eng, true); if let Some(i) = c { a.eng = i; } y += hh + 16.0;
            if two { let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "po-opp", &t("Opponent"), &opps, a.opp, true); if let Some(i) = c { a.opp = i; } y += hh + 16.0; }
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "po-tm", &t("Time per move"), &tms, a.tm, true); if let Some(i) = c { a.tm = i; } y += hh + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "po-n", &t("Games"), &ns, a.n, true); if let Some(i) = c { a.n = i; } y += hh + 16.0;
            let (tg, hh) = form::check(&mut kit, &p, x, y, bw, "po-vary", &ck, a.vary); if tg { a.vary = !a.vary; } y += hh + 16.0;
            form::small_para(&p, &pal, x, y, bw, &hint, Some(pal.faint));
        }
        self.svg = svg;
        if close || clicked == Some(0) { self.md.playout_ask = None; return; }
        if clicked == Some(1) {
            self.md.playout_ask = None;
            self.store.set("rs.playout.engine", &a.opts[a.eng].0.clone());
            self.store.set("rs.playout.opp", &if a.opp == 0 { String::new() } else { a.opts[a.opp - 1].0.clone() });
            self.store.set("rs.playout.ms", &TIMES[a.tm].to_string());
            self.store.set("rs.playout.n", &COUNTS[a.n].to_string());
            self.store.set("rs.playout.vary", if a.vary { "1" } else { "0" });
            let list = self.engine_list();
            let main = self.main_engine_path();
            let ea = el::resolve_id(&list, &a.opts[a.eng].0, &main);
            let eb = if a.opp == 0 { None } else { el::resolve_id(&list, &a.opts[a.opp - 1].0, &main) };
            let Some(ea) = ea else { self.show_toast(&tv("Could not start the engine: {message}", &[("message", &t("engine file not found"))]), true); return };
            let ctx = ui.ctx().clone();
            self.run_playout(&ctx, ea, eb, TIMES[a.tm], COUNTS[a.n], a.vary);
            return;
        }
        self.md.playout_ask = Some(a);
    }

    fn playout_engine(&self, ctx: &Context, e: &Entry, half: bool) -> Result<Eng, String> {
        let mut opts: Vec<(String, String)> = if e.builtin { self.engine_opts().into_iter().filter(|(k, _)| !half || (k != "Threads" && k != "Hash")).filter(|(k, _)| k != "OwnBook").collect() } else { e.options.iter().map(|(k, v)| (k.clone(), v.clone())).collect() };
        if half || !e.builtin {
            let (threads, hash) = if half { ((self.s.threads / 2).max(1), (self.s.hash / 2).clamp(16, 256)) } else { (self.s.threads, self.s.hash) };
            if !e.options.contains_key("Threads") { opts.push(("Threads".into(), threads.to_string())); }
            if !e.options.contains_key("Hash") { opts.push(("Hash".into(), hash.to_string())); }
        }
        opts.push(("OwnBook".into(), "false".into()));
        opts.push(("UCI_LimitStrength".into(), "false".into()));
        let mut eng = Eng::start(&e.path, opts, ctx)?;
        eng.label = if e.builtin { String::new() } else { e.name.clone() };
        Ok(eng)
    }

    fn run_playout(&mut self, ctx: &Context, ea: Entry, eb: Option<Entry>, ms: u64, games: usize, vary: bool) {
        let two = eb.as_ref().is_some_and(|b| b.id != ea.id);
        let a = match self.playout_engine(ctx, &ea, two) { Ok(e) => e, Err(m) => { self.show_toast(&tv("Could not start the engine: {message}", &[("message", &crate::i18n::t_err(&m))]), true); return } };
        let b = if two { match self.playout_engine(ctx, eb.as_ref().unwrap(), true) { Ok(e) => Some(e), Err(m) => { let mut a = a; a.quit(); self.show_toast(&tv("Could not start the engine: {message}", &[("message", &crate::i18n::t_err(&m))]), true); return } } } else { None };
        let was_on = self.engine_on;
        self.toggle_engine(ctx, Some(false));
        self.engine2_off();
        let at = self.game.current;
        let prefix: Vec<String> = self.game.path(at).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        let turn = self.game.node(at).pos.turn;
        self.md.playout = Some(PlayoutRun { a, b, ms, games, vary, start_fen: self.game.start_fen.clone(), prefix, at, at_fen: self.game.node(at).pos.to_fen(), turn, names: String::new(), k: 0, g: None, node: 0, moves: vec![], judge: Adjudicator::default(),
            tag: 0, done: vec![], stopped: false, was_on, started: false, label: t("Starting…"), progress: 0.0 });
    }

    pub(super) fn playout_progress(&self) -> Option<(String, f32)> { self.md.playout.as_ref().map(|r| (r.label.clone(), r.progress)) }

    fn playout_new_game(&mut self) {
        let Some(r) = self.md.playout.as_mut() else { return };
        let Ok(mut g) = Game::new(&r.start_fen, false) else { return };
        let mut node = g.root;
        for u in &r.prefix { match g.play_uci(u, node) { Some(n) => node = n, None => break } }
        r.g = Some(g);
        r.node = node;
        r.moves.clear();
        r.judge = Adjudicator::default();
        self.playout_step();
    }

    fn playout_label(r: &mut PlayoutRun) {
        let tt = tally(&r.done, r.turn);
        let plies = r.moves.len();
        r.progress = ((r.k as f32 + (plies as f32 / 120.0).min(1.0)) / r.games as f32).min(1.0);
        r.label = tv("Playing out · game {n}/{games} · {count}", &[("n", &(r.k + 1).to_string()), ("games", &r.games.to_string()), ("count", &tn("{n} move", "{n} moves", plies.div_ceil(2) as i64, &[]))])
            + &if tt.0 > 0 { tv(" · White {w} · draws {d} · Black {b}", &[("w", &tt.1.to_string()), ("d", &tt.2.to_string()), ("b", &tt.3.to_string())]) } else { String::new() };
    }

    /// The next move of the game that is being played out, or its end
    fn playout_step(&mut self) {
        self.search_tag += 1;
        let tag = self.search_tag;
        let Some(r) = self.md.playout.as_mut() else { return };
        let g = r.g.as_ref().unwrap();
        let end = if let Some(o) = g.outcome(r.node) { Some((o.result.to_string(), o.reason.to_string())) } else if r.moves.len() >= MAX_PLIES { Some(("1/2-1/2".to_string(), format!("{}-move limit", MAX_PLIES / 2))) } else { None };
        if let Some((res, why)) = end { self.playout_game_end(&res, &why); return; }
        let turn = g.node(r.node).pos.turn;
        let a_white = r.k % 2 == 0;
        let use_b = r.b.is_some() && ((turn == Side::W) != a_white);
        let varied = r.vary && r.k > 0 && r.moves.len() < VARY_PLIES;
        let mut moves = r.prefix.clone();
        moves.extend(r.moves.iter().cloned());
        let fen = r.start_fen.clone();
        r.tag = tag;
        Self::playout_label(r);
        let e = if use_b { r.b.as_mut().unwrap() } else { &mut r.a };
        e.search(tag, &fen, moves, Go::Limits(vec![("movetime", r.ms)]), if varied { 3 } else { 1 });
    }

    fn playout_game_end(&mut self, result: &str, reason: &str) {
        let Some(r) = self.md.playout.as_mut() else { return };
        let two = r.b.is_some();
        let a_white = r.k % 2 == 0;
        let la = if r.a.label.is_empty() { super::modes::short(&r.a.e.name) } else { r.a.label.clone() };
        let lb = r.b.as_ref().map(|b| if b.label.is_empty() { super::modes::short(&b.e.name) } else { b.label.clone() }).unwrap_or_else(|| la.clone());
        let (la, lb) = if two && la == lb { (format!("{la} (A)"), format!("{lb} (B)")) } else { (la, lb) };
        r.names = if two { format!("{la} – {lb}") } else { la.clone() };
        let (wl, bl) = if !two { (la.clone(), la.clone()) } else if a_white { (la.clone(), lb.clone()) } else { (lb.clone(), la.clone()) };
        let mut g = r.g.take().unwrap();
        g.set_header("Event", "rsBase play-out");
        g.set_header("Round", &(r.k + 1).to_string());
        g.set_header("White", &wl);
        g.set_header("Black", &bl);
        g.set_header("Date", &super::modes::today());
        g.set_header("Result", result);
        g.set_header("Termination", reason);
        g.set_header("TimeControl", &format!("{} s per move", r.ms as f64 / 1000.0));
        let label = tv("Play-out {n}{x}", &[("n", &(r.k + 1).to_string()), ("x", &if two { format!(", {wl} – {bl}") } else { String::new() })]);
        r.done.push(Played { moves: r.moves.clone(), result: result.to_string(), reason: reason.to_string(), label, pgn: pgn::write_pgn(&g, true, true) });
        r.k += 1;
        if r.k >= r.games || r.stopped { self.playout_finish(); } else { self.playout_new_game(); }
    }

    fn playout_finish(&mut self) {
        let Some(mut r) = self.md.playout.take() else { return };
        r.a.quit();
        if let Some(b) = r.b.as_mut() { b.quit(); }
        if r.was_on { if let Some(c) = self.ctx.clone() { self.toggle_engine(&c, Some(true)); } }
        if r.done.is_empty() { if !r.stopped { self.show_toast(&t("No game was finished"), true); } return; }
        self.md.po_results = Some(PlayoutResults { turn: r.turn, done: r.done, games: r.games, names: r.names, ms: r.ms, at: r.at, at_fen: r.at_fen, game_root_fen: r.start_fen });
    }

    pub(super) fn playout_tick(&mut self, _ctx: &Context) {
        let Some(r) = self.md.playout.as_mut() else { return };
        let mut outs = r.a.poll();
        if let Some(b) = r.b.as_mut() { outs.extend(b.poll()); }
        if !r.started {
            if r.a.ready() && r.b.as_ref().is_none_or(|b| b.ready()) { r.started = true; self.playout_new_game(); }
            return;
        }
        for o in outs {
            match o {
                EngOut::Best { tag, best, lines } => {
                    let Some(r) = self.md.playout.as_mut() else { return };
                    if tag != r.tag { continue; }
                    r.tag = 0;
                    if r.stopped { self.playout_finish(); return; }
                    let varied = r.vary && r.k > 0 && r.moves.len() < VARY_PLIES;
                    let uci = if varied { pick_varied(&lines, VARY_CP, super::modes::rand_below(1000)).unwrap_or(best.clone()) } else { best.clone() };
                    let g = r.g.as_mut().unwrap();
                    let turn = g.node(r.node).pos.turn;
                    let next = if !uci.is_empty() && uci != "(none)" { g.play_uci(&uci, r.node) } else { None };
                    let Some(next) = next else {
                        let why = if !uci.is_empty() && uci != "(none)" { format!("illegal move {uci}") } else { "engine returned no move".to_string() };
                        self.playout_game_end(if turn == Side::W { "0-1" } else { "1-0" }, &why);
                        return;
                    };
                    let verdict = r.judge.feed(turn, lines.first().and_then(|l| l.as_ref()));
                    r.node = next;
                    r.moves.push(uci);
                    if let Some((res, why)) = verdict { self.playout_game_end(res, &why); return; }
                    self.playout_step();
                }
                EngOut::Failed { tag } => { if self.md.playout.as_ref().is_some_and(|r| r.tag == tag) { self.playout_finish(); return; } }
                EngOut::Dead(m) => { self.show_toast(&m.text(&t("Engine")), true); if let Some(r) = self.md.playout.as_mut() { r.stopped = true; } self.playout_finish(); return; }
            }
        }
    }

    pub(super) fn playout_act(&mut self, _ctx: &Context, a: &str) {
        if a == "stop" {
            let Some(r) = self.md.playout.as_mut() else { return };
            r.stopped = true;
            r.a.stop();
            if let Some(b) = r.b.as_mut() { b.stop(); }
            self.playout_finish();
        }
    }

    /// The results: a bar with wins, draws and losses, the counts, the summary and the games, which can be added as
    /// variations or opened
    pub(super) fn playout_results_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(res) = self.md.po_results.as_ref() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 600.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let tt = tally(&res.done, res.turn);
        let summary = summary_line(tt, res.turn);
        let info = tv("{names} at {n} s per move, {count} averaging {count2}.", &[("names", &res.names), ("n", &crate::i18n::decimal(&format!("{}", res.ms as f64 / 1000.0))), ("count", &tn("{n} game", "{n} games", res.done.len() as i64, &[])), ("count2", &tn("{n} move", "{n} moves", (tt.5 as f64 / 2.0).round() as i64, &[]))]);
        let still = self.game.start_fen == res.game_root_fen && self.game.contains(res.at) && self.game.node(res.at).pos.to_fen() == res.at_fen;
        // the first moves of each game
        let short = |pl: &Played| -> String {
            let Ok(mut pos) = crate::chess::position::Position::from_fen(&res.at_fen, false) else { return String::new() };
            let mut parts = vec![];
            for (i, u) in pl.moves.iter().take(6).enumerate() {
                let Some(m) = pos.move_from_uci(u) else { break };
                let num = if pos.turn == Side::W { format!("{}.", pos.fullmove) } else if i == 0 { format!("{}...", pos.fullmove) } else { String::new() };
                parts.push(format!("{num}{}", local_san(&pos.to_san(&m))));
                pos = pos.apply(&m);
            }
            format!("{}{}", parts.join(" "), if pl.moves.len() > 6 { " …" } else { "" })
        };
        let rows: Vec<String> = res.done.iter().enumerate().map(|(i, g)| format!("{}. {}  {}, {}: {}", i + 1, if g.result == "1/2-1/2" { "½-½".to_string() } else { g.result.clone() }, reason_text(&g.reason), tn("{n} move", "{n} moves", g.moves.len().div_ceil(2) as i64, &[]), short(g))).collect();
        let lh = 12.0 * 1.45;
        let rows_h: f32 = rows.iter().map(|r| gfx::galley_lines(&p0, r, gfx::font(12.0, 400), pal.text, bw, lh).rows.len() as f32 * lh + 2.0).sum();
        let h = 14.0 + 10.0 + 18.0 + 10.0 + gfx::galley_lines(&p0, &summary, gfx::font(13.5, 400), pal.text, bw, 19.6).rows.len() as f32 * 19.6 + 10.0 + form::small_para_height(&p0, &pal, bw, &info) + 10.0 + rows_h;
        let title = if res.done.len() < res.games { t("Play-out stopped") } else { t("Play-out finished") };
        let mut buttons = vec![t("Close"), t("Open games in database")];
        if still { buttons.push(t("Add as variations")); }
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "playout-res", &title, w, h.min(full.height() - 200.0), &buttons);
        let p = ui.painter().clone().with_layer_id(layer).with_clip_rect(body);
        let (x, mut y) = (body.left(), body.top());
        // the bar with the shares of White, draws and Black
        if tt.0 > 0 {
            let n = tt.0 as f32;
            let mut bx = x;
            for (v, c) in [(tt.1, theme::rgb(0xec, 0xe8, 0xe0)), (tt.2, theme::rgb(0x9a, 0x95, 0x8c)), (tt.3, theme::rgb(0x2b, 0x2e, 0x33))] {
                let ww = bw * v as f32 / n;
                if ww > 0.0 { p.rect_filled(Rect::from_min_size(Pos2::new(bx, y), Vec2::new(ww, 14.0)), 0.0, c); }
                bx += ww;
            }
            p.rect_stroke(Rect::from_min_size(Pos2::new(x, y), Vec2::new(bw, 14.0)), gfx::radius(3.0), egui::Stroke::new(1.0, pal.line_soft), egui::StrokeKind::Inside);
        }
        y += 14.0 + 10.0;
        let mut cx = x;
        for s in [tv("White {w}", &[("w", &tt.1.to_string())]), tv("Draws {d}", &[("d", &tt.2.to_string())]), tv("Black {b}", &[("b", &tt.3.to_string())])] { let r = gfx::text_in_line(&p, cx, y, 18.0, &s, gfx::font(12.5, 500), pal.muted); cx = r.right() + 16.0; }
        y += 18.0 + 10.0;
        let g = gfx::galley_lines(&p, &summary, gfx::font(13.5, 400), pal.text, bw, 19.6);
        let gh = g.rows.len() as f32 * 19.6;
        gfx::paint_lines(&p, x, y, 19.6, 13.5, g, pal.text);
        y += gh + 10.0;
        y += form::small_para(&p, &pal, x, y, bw, &info, None) + 10.0;
        for r in &rows {
            let g = gfx::galley_lines(&p, r, gfx::font(12.0, 400), pal.text, bw, lh);
            let gh = g.rows.len() as f32 * lh;
            gfx::paint_lines(&p, x, y, lh, 12.0, g, pal.text);
            y += gh + 2.0;
        }
        let _ = Color32::WHITE;
        if close || clicked == Some(0) { self.md.po_results = None; return; }
        if clicked == Some(1) {
            let r = self.md.po_results.take().unwrap();
            let text = r.done.iter().map(|g| g.pgn.clone()).collect::<Vec<_>>().join("\n\n") + "\n";
            self.view = View::Database;
            let c = ui.ctx().clone();
            self.db.want_back = Some(super::database::WantBack::Playout(r));
            self.db_open_text(&c, t("Play-out.pgn"), text);
            return;
        }
        if clicked == Some(2) && still {
            let r = self.md.po_results.take().unwrap();
            self.snapshot();
            let added = add_as_variations(&mut self.game, r.at, &r.done);
            self.changed(true);
            self.show_toast(&if added > 0 { tv("{count} added. Ctrl+Z removes them.", &[("count", &tn("{n} move", "{n} moves", added as i64, &[]))]) } else { t("These lines are already in the game") }, false);
        }
        let _ = Instant::now();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn l(u: &str, cp: Option<i32>, mate: Option<i32>) -> Option<Info> { let mut i = Info::default(); i.pv = vec![u.into()]; i.cp = cp; i.mate = mate; Some(i) }

    /// A play-out takes minutes, and the move it started after can be taken back meanwhile. The end of the play-out read
    /// that move (a crash).
    #[cfg(unix)]
    #[test]
    fn the_move_before_a_playout_can_be_taken_back() {
        let (mut a, dir, _one) = crate::app::tabs::tests::app();
        a.s.engine_path = "/bin/cat".into(); // stands in for an engine that never answers
        let ctx = Context::default();
        a.reset_board();
        a.snapshot();
        let n = a.game.play_uci("e2e4", a.game.current).unwrap();
        a.game.go_to(n);
        let fen = a.game.pos().to_fen();
        let e = el::resolve_id(&a.engine_list(), el::BUILTIN, &a.main_engine_path()).unwrap();
        a.run_playout(&ctx, e, None, 100, 4, false);
        a.md.playout.as_mut().unwrap().done.push(Played { moves: vec!["e7e5".into()], result: "1-0".into(), reason: String::new(), label: String::new(), pgn: String::new() });
        a.undo();
        a.playout_act(&ctx, "stop");
        assert_eq!(a.md.po_results.as_ref().unwrap().at_fen, fen);
        a.quit_mode_engines();
        drop(a);
        let _ = std::fs::remove_dir_all(dir);
    }

    #[test]
    fn playout_rules() {
        let lines = vec![l("e2e4", Some(30), None), l("d2d4", Some(10), None), l("g2g4", Some(-80), None)];
        for r in 0..10 { let u = pick_varied(&lines, 30, r).unwrap(); assert!(u == "e2e4" || u == "d2d4"); }
        assert_eq!(pick_varied(&[l("h7h8q", None, Some(2)), l("a2a3", Some(900), None)], 30, 1).as_deref(), Some("h7h8q"));
        let mut j = Adjudicator::default();
        let win = l("x", Some(1500), None);
        let mut out = None;
        let lose = l("y", Some(-1500), None);
        for i in 0..6 { out = j.feed(if i % 2 == 0 { Side::W } else { Side::B }, if i % 2 == 0 { win.as_ref() } else { lose.as_ref() }); }
        assert_eq!(out.map(|o| o.0), Some("1-0"));
        let played = vec![Played { moves: vec!["e2e4".into()], result: "1-0".into(), reason: String::new(), label: "P1".into(), pgn: String::new() },
            Played { moves: vec!["e2e4".into(), "e7e5".into()], result: "1/2-1/2".into(), reason: String::new(), label: "P2".into(), pgn: String::new() }];
        let tt = tally(&played, Side::W);
        assert_eq!((tt.0, tt.1, tt.2, tt.4), (2, 1, 1, Some(75)));
        let mut g = Game::default();
        let root = g.root;
        assert_eq!(add_as_variations(&mut g, root, &played), 2);
        assert_eq!(add_as_variations(&mut g, root, &played), 0);
        assert_eq!(g.node(g.node(root).children[0]).pre_comment, "P1");
    }
}

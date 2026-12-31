// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Play against an engine: the dialog, the clocks, the engine's moves, take back, resign, and the coach (rsengine
//! checks each move of the user and offers to take a blunder back). The opponent has a process of its own, so the
//! analysis engine keeps its settings. In the opening it can answer as the players of a database did: each move comes
//! as often as in their games, until few games are left. The running game is stored after each move, so that it can be
//! continued when rsBase was closed or crashed.
//!
//! While the opponent thinks, the user can enter the next move (pre-move). It is played at once when the opponent's
//! move allows it, and dropped otherwise. Only one is kept: a second one would need a board with a position that the
//! game does not have, and the opponent's answer decides what the first one was worth.

use std::time::Instant;

use egui::{Context, Key, Pos2, Rect, Vec2};

use super::database::{Src, TreeMove};
use super::form::{self, BtnKind};
use super::modes::{pbtn, Eng, EngOut, Mode, Msg, PItem, Tone};
use super::{RsApp, View};
use crate::chess::game::{Game, NodeId};
use crate::chess::position::{sq_name, type_of, Move, Color as Side, Position, START_FEN};
use crate::commentary::{self as cmt, Ev};
use crate::engine::{self, Go, Info};
use crate::engines as el;
use crate::i18n::{local_san, reason_text, t, tv};
use crate::widgets::Kit;

/// (label, base in seconds, increment in seconds); the last one is "Other"
const TIME_CONTROLS: [(&str, u32, u32); 7] = [("1+0", 60, 0), ("3+2", 180, 2), ("5+3", 300, 3), ("10+0", 600, 0), ("15+10", 900, 10), ("30+0", 1800, 0), ("Other", 0, 0)];
const CUSTOM_TC: usize = 6;
/// (label, UCI_Elo, depth for an engine without UCI_Elo)
const STRENGTHS: [(&str, u32, u32); 7] = [("Full", 0, 0), ("2400", 2400, 12), ("2000", 2000, 8), ("1600", 1600, 5), ("1200", 1200, 3), ("800", 800, 1), ("600", 600, 1)];
const COACH_MS: u64 = 300;
/// The running game (SavedPlay)
const GAME_KEY: &str = "rs.play.game";
const BLUNDER_LOSS: f64 = 0.2;
/// The engine plays on alone from positions with fewer games than this.
const LEAST_GAMES: u64 = 10;
/// The opponent agrees to a draw when it sees at most this much for itself (centipawns)...
const DRAW_CP: i32 = 15;
/// ...and either this many half-moves were played or no more pieces than this are left, kings and pawns included.
const DRAW_PLIES: usize = 60;
const DRAW_PIECES: usize = 14;
/// How long the database may take for an answer. Reading the titled players' games takes a few seconds at first.
const OPENING_WAIT_S: u64 = 30;

/// A move of the position by chance, as often as it was played. `pick` is below the number it is given. Moves that
/// fewer than one game in 200 has are left out, unless nothing else is there.
fn opening_move(rows: &[TreeMove], pick: impl Fn(usize) -> usize) -> Option<(String, u64, u64)> {
    let all: u64 = rows.iter().map(|m| m.n).sum();
    if all < LEAST_GAMES { return None; }
    let usual: Vec<&TreeMove> = rows.iter().filter(|m| m.n * 200 >= all).collect();
    let mut at = pick(usual.iter().map(|m| m.n as usize).sum()) as u64;
    for m in usual { if at < m.n { return Some((m.uci.clone(), m.n, all)); } at -= m.n; }
    None
}

/// Reads "minutes+seconds" ("25+10", "0.5+1") as (base in seconds, increment in seconds). None when it cannot be
/// used.
pub fn parse_time_control(text: &str) -> Option<(f64, f64)> {
    let s = text.trim();
    let (a, b) = match s.split_once('+') { Some((a, b)) => (a.trim(), b.trim()), None => (s, "0") };
    let num = |x: &str| -> Option<f64> { if x.is_empty() || !x.chars().all(|c| c.is_ascii_digit() || c == '.' || c == ',') || x.matches(['.', ',']).count() > 1 { return None; } x.replace(',', ".").parse().ok() };
    let (min, inc) = (num(a)?, num(b)?);
    if !(0.25..=300.0).contains(&min) || !(0.0..=180.0).contains(&inc) { return None; }
    let hundredths = |x: f64| (x * 100.0).round() / 100.0;
    Some((hundredths(min * 60.0), hundredths(inc)))
}

/// The clock after a move, as it stands in a PGN file: `[%clk 0:04:59]`
pub fn clk_tag(ms: f64) -> String { let s = (ms.max(0.0) / 1000.0) as u64; format!("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60) }

/// A time control for the PGN tag, in seconds ("300+3", "7.5+0.05")
pub fn tc_tag(base_ms: f64, inc_ms: f64) -> String { format!("{}+{}", base_ms / 1000.0, inc_ms / 1000.0) }

#[derive(Clone)]
pub struct PlayAsk { color: usize, tc: usize, custom: String, st: usize, from_pos: bool, coach: bool, opening: Option<Src>, engine: String, choices: Vec<(String, String)>, focus: bool,
    /// what is said about the game that can be continued; None when there is none
    resume: Option<String>,
    /// opened for the end of a line of the repertoire: the colour is that of the line and is not remembered
    line: bool }

pub struct Check { node: NodeId, tags: [u64; 2] }

/// A running game as it is stored after each move
#[derive(Debug, serde::Serialize, serde::Deserialize)]
struct SavedPlay {
    pgn: String,
    /// the half-moves that were on the board when the game started
    start: usize,
    /// "w" or "b"
    human: String,
    /// what is left on the clocks and the increment, in milliseconds
    clock: [f64; 2],
    inc: f64,
    engine: String,
    eng_name: String,
    elo: u32,
    depth: u32,
    coach: bool,
    takebacks: u32,
    opening: String,
    score: Option<(Option<i32>, Option<i32>)>,
    /// the opponent has declined a draw in the last position
    declined: bool,
}

impl SavedPlay {
    /// The stored game with its board. None when there is none, or nothing of it can be played on.
    fn read(text: Option<&str>) -> Option<(SavedPlay, Game)> {
        let s: SavedPlay = serde_json::from_str(text?).ok()?;
        let mut g = crate::chess::pgn::parse_game(&s.pgn).ok()?;
        g.current = g.root;
        g.to_end();
        let ok = s.start < g.mainline().len() && g.outcome(g.current).is_none() && s.clock.iter().all(|&c| c > 0.0) && s.inc >= 0.0;
        ok.then_some((s, g))
    }
    fn side(&self) -> Side { if self.human == "b" { Side::B } else { Side::W } }
}

fn src_key(s: Option<Src>) -> &'static str { match s { None => "", Some(Src::Gm) => "gm", Some(Src::Am) => "am", Some(Src::Db) => "db" } }
fn src_of(k: &str) -> Option<Src> { match k { "gm" => Some(Src::Gm), "am" => Some(Src::Am), "db" => Some(Src::Db), _ => None } }

pub struct PlayState {
    pub eng: Eng,
    pub eng_name: String,
    engine_id: String,
    pub human: Side,
    inc: f64,
    depth: u32,
    elo: u32,
    clock: [f64; 2],
    pub over: bool,
    last: Instant,
    /// the tag of the engine's search while it is thinking (0 = it is not)
    pub thinking: u64,
    coach: bool,
    pub check: Option<Check>,
    /// the coach has asked something, and the clock is stopped meanwhile
    asking: Option<NodeId>,
    takebacks: u32,
    /// the position the game started from; Take back goes no further
    start: NodeId,
    message: String,
    /// whose games the opponent follows in the opening, until it leaves them
    opening: Option<Src>,
    /// the position the database was asked about, and since when
    asked: Option<(String, Instant)>,
    /// how often its last move was played there
    opening_note: String,
    /// the opponent's score for its last move, from its side (centipawns, mate)
    score: Option<(Option<i32>, Option<i32>)>,
    /// the position in which it declined a draw; it is not asked again there
    declined: Option<NodeId>,
    /// it answered with an illegal move or none, and was asked again
    retried: bool,
    /// the user's next move, entered while the opponent is thinking
    premove: Option<Move>,
}

/// Has the side nothing but its king? Then it cannot win on time.
pub fn only_king(pos: &Position, side: Side) -> bool { pos.board.iter().all(|&p| p == 0 || Side::of(p) != side || type_of(p) == b'k') }

/// Does the opponent agree to a draw? `score` is its view of its last move, none when it came from a database.
fn takes_draw(score: Option<(Option<i32>, Option<i32>)>, plies: usize, pieces: usize) -> bool {
    let level = match score { Some((_, Some(m))) => m < 0, Some((Some(cp), None)) => cp <= DRAW_CP, _ => false };
    level && (plies >= DRAW_PLIES || pieces <= DRAW_PIECES)
}

fn ix(s: Side) -> usize { if s == Side::W { 0 } else { 1 } }

impl PlayState {
    /// Does the opponent wait for the coach?
    pub fn coaching(&self) -> bool { self.check.is_some() || self.asking.is_some() }
    pub fn clock_now(&self, s: Side) -> f64 { self.clock[ix(s)] }
}

impl RsApp {
    pub(super) fn start_play_dialog(&mut self) {
        if matches!(self.md.mode, Mode::Match(_)) { self.view = View::Analysis; self.show_toast(&t("An engine match is running; stop it with the button in the panel"), false); return; }
        if matches!(&self.md.mode, Mode::Play(p) if !p.over) { self.view = View::Analysis; self.confirm_leave_game("play-dialog"); return; }
        self.view = View::Analysis;
        let st = |k: &str| self.store.get(k).map(String::from);
        let color = match st("rs.play.color").as_deref() { Some("r") => 1, Some("b") => 2, _ => 0 };
        let tc = st("rs.play.tc").and_then(|v| v.parse::<usize>().ok()).unwrap_or(2).min(CUSTOM_TC);
        let list = self.engine_list();
        let choices = if list.is_empty() { vec![] } else { el::choices(&list, false) };
        let opening = src_of(st("rs.play.opening").as_deref().unwrap_or(""));
        let engine = self.engine_jobs().get("play").cloned().unwrap_or_else(|| el::BUILTIN.to_string());
        self.md.play_ask = Some(PlayAsk {
            color, tc, custom: st("rs.play.custom").unwrap_or_else(|| "25+10".into()), st: st("rs.play.st").and_then(|v| v.parse::<usize>().ok()).unwrap_or(0).min(STRENGTHS.len() - 1),
            from_pos: false, coach: st("rs.play.coach").as_deref() == Some("1"), opening, engine, choices, focus: false, resume: self.resume_text(), line: false,
        });
    }

    /// Puts the line on the analysis board and asks how to play on from its end.
    pub(super) fn play_from_line(&mut self, human: Side, mut line: Game) {
        // a running game or match has to end first, and the dialog says so
        if matches!(self.md.mode, Mode::Match(_)) || matches!(&self.md.mode, Mode::Play(p) if !p.over) { self.start_play_dialog(); return; }
        line.to_end();
        let end = line.current;
        if !self.tab_for_open() { return; }
        self.leave_modes();
        self.set_mode_game(line);
        self.game.go_to(end);
        self.changed(false);
        // the line is in the repertoire, so it needs no tab of its own
        self.mark_clean();
        self.flipped = human == Side::B;
        self.start_play_dialog();
        if let Some(a) = &mut self.md.play_ask { a.color = if human == Side::W { 0 } else { 2 }; a.from_pos = true; a.line = true; a.resume = None; }
    }

    /// The games the opponent can follow in the opening, with their names
    fn opening_sources(&mut self) -> Vec<(Option<Src>, String)> {
        let mut v = vec![(None, t("Engine"))];
        if !self.tree.gm_failed() && self.gm_missing().is_none() { v.push((Some(Src::Gm), t("Titled players' games"))); }
        if self.am_have().is_some() { v.push((Some(Src::Am), self.am_title())); }
        if self.db.total > 0 && !matches!(self.db.kind, "gm" | "am") { v.push((Some(Src::Db), self.db.title_text().chars().take(40).collect())); }
        v
    }

    /// The dialog for a new game
    pub(super) fn play_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.md.play_ask.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 460.0f32.min(full.width() - 40.0);
        let bw = w - 42.0;
        let many = !a.choices.is_empty();
        let colors = vec![format!("\u{1}w{}", t("White")), format!("\u{1}r{}", t("Random")), format!("\u{1}b{}", t("Black"))];
        let tcs: Vec<String> = TIME_CONTROLS.iter().map(|x| if x.0 == "Other" { t("Other") } else { x.0.to_string() }).collect();
        let sts: Vec<String> = STRENGTHS.iter().map(|x| if x.0 == "Full" { t("Full") } else { x.0.to_string() }).collect();
        let sources = self.opening_sources();
        let opens: Vec<String> = sources.iter().map(|x| x.1.clone()).collect();
        let open_hint = t("With the games of a database, the opponent plays each opening move as often as the players there did. When fewer than 10 games are left, the engine plays on.");
        let engs: Vec<String> = a.choices.iter().map(|c| c.1.clone()).collect();
        let hint = t("Below full strength rsengine thinks less deeply and sometimes picks a weaker move. The Elo levels were measured in games against Stockfish’s Elo levels; ratings on chess sites can differ. An engine without an Elo setting plays to a fixed depth instead.");
        let c1 = t("Start from the position on the board");
        let c2 = t("Coach: after each of your moves rsengine checks it, and when it throws the game away you may take it back (your clock stops meanwhile)");
        let mut h = 0.0;
        let go_on = [(t("Continue the last game"), BtnKind::Normal, true, None)];
        if let Some(text) = &a.resume { h += form::small_para_height(&p0, &pal, bw, text) + 8.0 + 32.0 + 16.0; }
        if many { h += form::seg_field_h(&form::seg_rows(&p0, &engs, bw, true)) + 16.0; }
        h += form::seg_field_h(&form::seg_rows(&p0, &colors, bw, false)) + 16.0;
        h += form::seg_field_h(&form::seg_rows(&p0, &tcs, bw, true)) + 16.0;
        if a.tc == CUSTOM_TC { h += form::FIELD_H + 16.0; }
        h += form::seg_field_h(&form::seg_rows(&p0, &sts, bw, true)) + 16.0;
        h += form::seg_field_h(&form::seg_rows(&p0, &opens, bw, true)) + 16.0;
        h += form::check_height(&p0, &pal, &c1, bw) + 16.0 + form::check_height(&p0, &pal, &c2, bw);
        // a low window has no room for the two paragraphs
        let paras = form::small_para_height(&p0, &pal, bw, &hint) + 16.0 + form::small_para_height(&p0, &pal, bw, &open_hint) + 16.0;
        let hints = h + paras + 150.0 < full.height();
        if hints { h += paras; }
        let title = if many { t("Play against an engine") } else { t("Play against rsengine") };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "play-ask", &title, w, h, &[t("Engine match…"), t("Cancel"), t("Start game")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let (sy, clip) = form::scroll_body(ui, &p, &pal, "play-ask", body, h);
        let p = p.with_clip_rect(clip);
        let mut svg = std::mem::take(&mut self.svg);
        let mut enter = false;
        let mut resume = false;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            cui.set_clip_rect(clip);
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top() - sy);
            if let Some(text) = &a.resume {
                y += form::small_para(&p, &pal, x, y, bw, text, Some(pal.text)) + 8.0;
                let (c, hh) = form::btn_row(&mut kit, &p, x, y, bw, "play-resume", &go_on);
                resume = c.is_some();
                y += hh + 16.0;
            }
            if many {
                let sel = a.choices.iter().position(|c| c.0 == a.engine).unwrap_or(0);
                let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "play-eng", &t("Engine"), &engs, sel, true);
                if let Some(i) = c { a.engine = a.choices[i].0.clone(); }
                y += hh + 16.0;
            }
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "play-color", &t("Your color"), &colors, a.color, false);
            if let Some(i) = c { a.color = i; }
            y += hh + 16.0;
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "play-tc", &t("Time (minutes + increment in seconds)"), &tcs, a.tc, true);
            if let Some(i) = c { a.tc = i; if i == CUSTOM_TC { a.focus = true; } }
            y += hh + 16.0;
            if a.tc == CUSTOM_TC {
                let top = form::label(&p, &pal, x, y, &t("Your time control (minutes + increment in seconds)"));
                enter = form::text_field(&mut kit, &p, Rect::from_min_size(Pos2::new(x, top), Vec2::new(bw, 32.0)), "play-custom", &mut a.custom, "e.g. 25+10", 12, std::mem::take(&mut a.focus));
                y += form::FIELD_H + 16.0;
            }
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "play-st", &t("Engine strength (Elo)"), &sts, a.st, true);
            if let Some(i) = c { a.st = i; }
            y += hh + 16.0;
            if hints { y += form::small_para(&p, &pal, x, y, bw, &hint, Some(pal.faint)) + 16.0; }
            let sel = sources.iter().position(|x| x.0 == a.opening).unwrap_or(0);
            let (c, hh) = form::seg(&mut kit, &p, x, y, bw, "play-opening", &t("Opening moves of the opponent"), &opens, sel, true);
            if let Some(i) = c { a.opening = sources[i].0; }
            y += hh + 16.0;
            if hints { y += form::small_para(&p, &pal, x, y, bw, &open_hint, Some(pal.faint)) + 16.0; }
            let (tg, hh) = form::check(&mut kit, &p, x, y, bw, "play-from", &c1, a.from_pos);
            if tg { a.from_pos = !a.from_pos; }
            y += hh + 16.0;
            let (tg, _) = form::check(&mut kit, &p, x, y, bw, "play-coach", &c2, a.coach);
            if tg { a.coach = !a.coach; }
        }
        self.svg = svg;
        let enter = enter || ui.ctx().input(|i| i.key_pressed(Key::Enter)) && !ui.ctx().egui_wants_keyboard_input();
        if resume { self.md.play_ask = None; let c = ui.ctx().clone(); self.continue_play(&c); return; }
        if close || clicked == Some(1) { self.md.play_ask = None; return; }
        if clicked == Some(0) { self.md.play_ask = None; let c = ui.ctx().clone(); self.start_match_dialog(&c); return; }
        if clicked == Some(2) || enter {
            if a.from_pos && self.game.outcome(self.game.current).is_some() { self.show_toast(&t("The game is over in this position"), false); self.md.play_ask = Some(a); return; }
            let (mut base, mut inc) = (TIME_CONTROLS[a.tc].1 as f64, TIME_CONTROLS[a.tc].2 as f64);
            if a.tc == CUSTOM_TC {
                match parse_time_control(&a.custom) {
                    Some((b, i)) => { base = b; inc = i; self.store.set("rs.play.custom", a.custom.trim()); }
                    None => { self.show_toast(&t("Write the time as minutes+seconds, e.g. 25+10 (0.25 to 300 minutes, increment up to 180 s)"), true); a.focus = true; self.md.play_ask = Some(a); return; }
                }
            }
            self.store.set("rs.play.tc", &a.tc.to_string());
            self.store.set("rs.play.st", &a.st.to_string());
            if !a.line { self.store.set("rs.play.color", ["w", "r", "b"][a.color]); }
            self.store.set("rs.play.coach", if a.coach { "1" } else { "0" });
            let opening = a.opening.filter(|o| sources.iter().any(|x| x.0 == Some(*o)));
            self.store.set("rs.play.opening", src_key(opening));
            if many { self.set_job("play", &a.engine); }
            let human = match a.color { 0 => Side::W, 2 => Side::B, _ => if super::modes::rand_below(2) == 0 { Side::W } else { Side::B } };
            let (_, elo, depth) = STRENGTHS[a.st];
            // the moves that led to the position belong to the game
            let from = if !a.from_pos { (START_FEN.to_string(), vec![]) } else if self.game.chess960 { (self.game.pos().to_fen(), vec![]) }
                else { (self.game.start_fen.clone(), self.game.path(self.game.current).into_iter().filter(|&n| n != self.game.root).map(|n| self.game.node(n).uci.clone()).collect()) };
            self.md.play_ask = None;
            let ctx = ui.ctx().clone();
            self.start_play(&ctx, human, base * 1000.0, inc * 1000.0, elo, depth, from, a.coach, &a.engine.clone(), opening);
            return;
        }
        self.md.play_ask = Some(a);
    }

    pub(super) fn start_play(&mut self, ctx: &Context, human: Side, base_ms: f64, inc_ms: f64, elo: u32, depth: u32, (fen, before): (String, Vec<String>), coach: bool, engine_id: &str, opening: Option<Src>) {
        let (list, main) = (self.engine_list(), self.main_engine_path());
        let entry = el::resolve_id(&list, engine_id, &main).or_else(|| el::resolve_id(&list, el::BUILTIN, &main));
        let Some((entry, eng)) = self.opponent_start(ctx, entry, elo) else { return };
        let Ok(mut g) = Game::new(&fen, false) else { return };
        // a game with unsaved work keeps its tab
        if !self.tab_for_open() { return; }
        self.leave_modes();
        // the new game takes the place of the one that could be continued
        self.store.remove(GAME_KEY);
        self.engines_off(ctx);
        let mut at = g.root;
        for u in &before { match g.play_uci(u, at) { Some(n) => at = n, None => break } }
        let eng_name = if entry.builtin { let n = super::modes::short(&self.engine.name); if n.is_empty() { "rsengine".to_string() } else { n } } else { entry.name.clone() };
        g.set_header("Event", "rsBase game");
        g.set_header("Date", &super::modes::today());
        let (you, them) = if human == Side::W { ("White", "Black") } else { ("Black", "White") };
        g.set_header(you, "You");
        g.set_header(them, &if elo > 0 { format!("{eng_name} ({elo})") } else { eng_name.clone() });
        if elo > 0 { g.set_header(&format!("{them}Elo"), &elo.to_string()); }
        g.set_header("TimeControl", &tc_tag(base_ms, inc_ms));
        self.set_mode_game(g);
        self.game.go_to(at);
        self.md.mode = Mode::Play(Box::new(PlayState { eng, eng_name, engine_id: entry.id.clone(), human, inc: inc_ms, depth, elo, clock: [base_ms, base_ms], over: false, last: Instant::now(), thinking: 0, coach, check: None, asking: None, takebacks: 0, start: at, message: String::new(), opening, asked: None, opening_note: String::new(), score: None, declined: None, retried: false, premove: None }));
        self.flipped = human == Side::B;
        self.view = View::Analysis;
        self.tab = super::SideTab::Notation;
        if self.game.pos().turn != human { self.engine_turn(); }
    }

    /// Starts the opponent's engine with its options. None when it cannot be started, and a message says why.
    fn opponent_start(&mut self, ctx: &Context, entry: Option<el::Entry>, elo: u32) -> Option<(el::Entry, Eng)> {
        let Some(entry) = entry else { self.show_toast(&t("engine file not found"), true); return None };
        if entry.path.is_empty() { self.show_toast(&t("engine file not found"), true); return None; }
        let mut opts: Vec<(String, String)> = if entry.builtin { self.engine_opts().into_iter().filter(|(k, _)| k != "OwnBook" && k != "Language").collect() } else { entry.options.iter().map(|(k, v)| (k.clone(), v.clone())).collect() };
        // The book is used only at full strength, because weaker levels should play their own moves. It belongs to
        // rsengine.
        opts.push(("OwnBook".into(), if entry.builtin && self.s.play_book && elo == 0 { "true" } else { "false" }.into()));
        opts.push(("UCI_LimitStrength".into(), if elo > 0 { "true" } else { "false" }.into()));
        if elo > 0 { opts.push(("UCI_Elo".into(), elo.to_string())); }
        let eng = match Eng::start(&entry.path, opts, ctx) {
            Ok(e) => e,
            Err(m) => { self.show_toast(&tv("Could not start {name}: {message}", &[("name", &entry.name), ("message", &crate::i18n::t_err(&m))]), true); return None; }
        };
        Some((entry, eng))
    }

    /// Stores the running game for "Continue the last game". A game without a move of its own is not worth it.
    pub(super) fn save_play(&mut self) {
        let Mode::Play(p) = &self.md.mode else { return };
        if p.over { return; }
        let last = self.last_mainline();
        if last == p.start { self.store.remove(GAME_KEY); return; }
        let s = SavedPlay {
            pgn: crate::chess::pgn::write_pgn(&self.game, true, true), start: self.game.path(p.start).len(), human: p.human.ch().to_string(), clock: p.clock, inc: p.inc,
            engine: p.engine_id.clone(), eng_name: p.eng_name.clone(), elo: p.elo, depth: p.depth, coach: p.coach, takebacks: p.takebacks, opening: src_key(p.opening).into(),
            score: p.score, declined: p.declined == Some(last),
        };
        if let Ok(text) = serde_json::to_string(&s) { self.store.set(GAME_KEY, &text); }
    }

    /// What the dialog says about the game that can be continued
    fn resume_text(&self) -> Option<String> {
        let (s, g) = SavedPlay::read(self.store.get(GAME_KEY))?;
        Some(tv("Your last game against {engName} is not finished: move {n}, {clock} left on your clock. A new game takes its place.",
            &[("engName", &s.eng_name), ("n", &g.pos().fullmove.to_string()), ("clock", &super::modes::fmt_clock(s.clock[ix(s.side())]))]))
    }

    /// Goes on with the stored game: in the tab that still holds it, otherwise as a game that is opened.
    fn continue_play(&mut self, ctx: &Context) {
        let Some((s, g)) = SavedPlay::read(self.store.get(GAME_KEY)) else { return };
        if let Some(w) = self.busy_reason() { self.show_toast(&w, false); return; }
        let entry = el::resolve_id(&self.engine_list(), &s.engine, &self.main_engine_path());
        let Some((_, mut eng)) = self.opponent_start(ctx, entry, s.elo) else { return };
        self.end_exercise();
        match self.tab_with(&s.pgn) {
            Some(k) => self.switch_tab(k),
            None => if !self.tab_for_open() { eng.quit(); return; }
        }
        self.leave_modes();
        self.engines_off(ctx);
        let (human, last) = (s.side(), g.current);
        let start = if s.start == 0 { g.root } else { g.mainline()[s.start - 1] };
        self.set_mode_game(g);
        self.game.go_to(last);
        self.md.mode = Mode::Play(Box::new(PlayState { eng, eng_name: s.eng_name, engine_id: s.engine, human, inc: s.inc, depth: s.depth, elo: s.elo, clock: s.clock, over: false, last: Instant::now(), thinking: 0, coach: s.coach, check: None, asking: None, takebacks: s.takebacks, start, message: String::new(), opening: src_of(&s.opening), asked: None, opening_note: String::new(), score: s.score, declined: s.declined.then_some(last), retried: false, premove: None }));
        self.changed(true);
        self.flipped = human == Side::B;
        self.view = View::Analysis;
        self.tab = super::SideTab::Notation;
        // the user's last move has no answer yet, and the coach may not have seen it
        if self.game.pos().turn != human { if s.coach { self.coach_check(ctx, last); } else { self.engine_turn(); } }
    }

    /// The opponent's move: from the games it follows in the opening, or from the engine
    fn engine_turn(&mut self) {
        let fen = self.game.node(self.last_mainline()).pos.to_fen();
        if let Mode::Play(p) = &mut self.md.mode {
            if p.opening.is_some() { p.asked = Some((fen, Instant::now())); return; }
        }
        self.engine_search();
    }

    /// Asks the database for the moves of the position and plays one of them. The opponent's clock stands meanwhile.
    fn opening_tick(&mut self, ctx: &Context) {
        let Mode::Play(p) = &self.md.mode else { return };
        let (Some(src), Some((fen, since)), false) = (p.opening, p.asked.clone(), p.over) else { return };
        let ready = match src {
            Src::Gm => { self.gm_start_pub(ctx); if self.tree.gm_failed() { None } else { Some(self.tree.gm_is_ready()) } }
            Src::Am => { self.am_start(ctx); if self.tree.am.error.is_empty() { Some(self.tree.am.ready) } else { None } }
            Src::Db => if self.db.total > 0 { Some(self.db.tree_ready) } else { None },
        };
        let rows = match ready { None => Some(None), Some(false) => None, Some(true) => self.tree_moves(src, &fen) };
        if rows.is_none() && since.elapsed().as_secs() < OPENING_WAIT_S { ctx.request_repaint_after(std::time::Duration::from_millis(60)); return; }
        let found = rows.flatten().and_then(|(m, _)| opening_move(&m, super::modes::rand_below));
        let Mode::Play(p) = &mut self.md.mode else { return };
        p.asked = None;
        p.last = Instant::now();
        if let Some((uci, n, all)) = found {
            let pct = format!("{:.0}", (n as f64 / all as f64 * 100.0).max(1.0));
            p.opening_note = tv("The opponent’s move was played in {pct}% of {n} games.", &[("pct", &pct), ("n", &crate::i18n::format_int(all as i64))]);
            p.score = None;
            if self.opponent_moves(ctx, &uci) { return; }
        }
        if let Mode::Play(p) = &mut self.md.mode { p.opening = None; p.opening_note = t("Too few games from here. The engine plays on."); }
        self.engine_search();
    }

    /// Plays the opponent's move. False when it is not legal.
    fn opponent_moves(&mut self, ctx: &Context, uci: &str) -> bool {
        let last = self.last_mainline();
        let before = self.game.node(last).pos;
        let Some(n) = self.game.play_uci(uci, last) else { return false };
        if let Some(m) = self.game.node(n).mv { if self.s.animate { self.board.animate(&before, &m, false, 160.0); } }
        let held = self.board.held();
        if let Mode::Play(p) = &mut self.md.mode { p.thinking = 0; }
        self.game.go_to(n);
        self.changed(true);
        self.after_play_move(ctx);
        // a piece the user is just moving stays in the hand
        let pos = *self.game.pos();
        self.board.hold(held, &pos);
        self.play_premove(ctx);
        true
    }

    // ------------------------------------------------------------------ the move entered in advance

    /// Can the user enter the next move now? Only at the end of the game, while the opponent is to move.
    pub(super) fn can_premove(&self) -> bool {
        let Mode::Play(p) = &self.md.mode else { return false };
        self.s.premove && !p.over && p.asking.is_none() && self.game.pos().turn != p.human && self.game.current == self.last_mainline()
    }
    pub(super) fn premove_squares(&self) -> Option<(u8, u8)> { if let Mode::Play(p) = &self.md.mode { p.premove.map(|m| (m.from, m.to)) } else { None } }
    pub(super) fn set_premove(&mut self, m: Move) {
        if !self.can_premove() { return; }
        if let Mode::Play(p) = &mut self.md.mode { p.premove = Some(m); }
    }
    /// Esc or the right button: takes back the move entered in advance, or lets go of the piece
    pub(super) fn cancel_premove(&mut self) {
        let Mode::Play(p) = &mut self.md.mode else { return };
        p.premove = None;
        self.board.clear_selection();
    }
    /// After the opponent's move: plays the move entered in advance if it is legal now, and forgets it in any case.
    fn play_premove(&mut self, ctx: &Context) {
        let on = self.s.premove;
        let Mode::Play(p) = &mut self.md.mode else { return };
        let Some(m) = p.premove.take() else { return };
        if !on || p.over { return; }
        let Some(m) = self.game.pos().legal_moves().into_iter().find(|x| (x.from, x.to, x.promotion) == (m.from, m.to, m.promotion)) else { return };
        let old = self.board.take_anim();
        self.mode_user_move(ctx, m, false);
        self.board.animate_after(old);
    }

    fn engine_search(&mut self) {
        let fen = self.game.start_fen.clone();
        let last = self.last_mainline();
        let moves: Vec<String> = self.game.path(last).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        self.search_tag += 1;
        let tag = self.search_tag;
        let Mode::Play(p) = &mut self.md.mode else { return };
        let depth = if p.eng.e.has("UCI_Elo") && p.eng.e.has("UCI_LimitStrength") { 0 } else if p.elo > 0 { p.depth } else { 0 };
        let go = if depth > 0 { Go::Limits(vec![("depth", depth as u64)]) } else {
            Go::Limits(vec![("wtime", p.clock[0].max(1.0) as u64), ("btime", p.clock[1].max(1.0) as u64), ("winc", p.inc as u64), ("binc", p.inc as u64)])
        };
        p.thinking = tag;
        p.eng.search(tag, &fen, moves, go, 1);
    }

    pub(super) fn last_mainline(&self) -> NodeId { let mut n = self.game.root; while let Some(&c) = self.game.node(n).children.first() { n = c; } n }

    /// After a move by either side: the clock, the end of the game, and then the other side's turn
    pub(super) fn after_play_move(&mut self, ctx: &Context) {
        let turn = self.game.pos().turn;
        let mover = turn.other();
        let last = self.game.current;
        let out = self.game.outcome(last);
        let Mode::Play(p) = &mut self.md.mode else { return };
        if p.over { return; }
        p.clock[ix(mover)] += p.inc;
        self.game.node_mut(last).clock = clk_tag(p.clock[ix(mover)]);
        // the stored tab gets the clock too, because a game is found again by its text
        self.changed(true);
        if let Some(o) = out { self.finish_play(o.result, o.reason); return; }
        self.save_play();
        let Mode::Play(p) = &self.md.mode else { return };
        let (human, coach) = (p.human, p.coach);
        if turn != human {
            if coach && mover == human { self.coach_check(ctx, last); } else { self.engine_turn(); }
        }
    }

    /// The coach: rsengine makes two short searches at full strength, before and after the user's move, before the
    /// opponent answers.
    fn coach_check(&mut self, ctx: &Context, node: NodeId) {
        let Some(parent) = self.game.node(node).parent else { self.engine_turn(); return };
        let fen = self.game.start_fen.clone();
        let path: Vec<String> = self.game.path(parent).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        let mut after = path.clone();
        after.push(self.game.node(node).uci.clone());
        let a = self.mq_search(ctx, &fen, path, Go::Limits(vec![("movetime", COACH_MS)]), 1, vec![]);
        let b = self.mq_search(ctx, &fen, after, Go::Limits(vec![("movetime", COACH_MS)]), 1, vec![]);
        if let Mode::Play(p) = &mut self.md.mode { p.check = Some(Check { node, tags: [a, b] }); }
    }

    fn coach_result(&mut self, node: NodeId, best: Option<Info>, after: Option<Info>) {
        let resume = |s: &mut Self| { if let Mode::Play(p) = &mut s.md.mode { p.check = None; p.last = Instant::now(); } };
        let (Some(b), Some(a)) = (best, after) else { resume(self); self.engine_turn(); return };
        let Some(parent) = self.game.node(node).parent else { resume(self); self.engine_turn(); return };
        let before = self.game.node(parent).pos;
        let mover = before.turn;
        let wb = engine::white_pov(&b, mover == Side::W);
        let wa = engine::white_pov(&a, mover != Side::W);
        let (eb, ea) = (Ev { cp: wb.cp, mate: wb.mate }, Ev { cp: wa.cp, mate: wa.mate });
        let loss = cmt::loss_between(eb, ea, wb.wdl, wa.wdl, mover);
        let uci = self.game.node(node).uci.clone();
        let blunder = loss >= BLUNDER_LOSS && b.pv.first().is_some_and(|u| *u != uci);
        if !blunder { resume(self); self.engine_turn(); return; }
        let mate_in = match ea.mate { Some(m) if (m > 0) != (mover == Side::W) => m.abs(), _ => 0 };
        let no = format!("{}{}", before.fullmove, if mover == Side::W { "." } else { "..." });
        let what = if mate_in != 0 { tv("allows mate in {mateIn}", &[("mateIn", &mate_in.to_string())]) }
            else { tv("gives away the game ({score} before, {score2} after; White's view)", &[("score", &engine::shown_score(eb.cp, eb.mate)), ("score2", &engine::shown_score(ea.cp, ea.mate))]) };
        // the check is over; left in place it would let the opponent answer behind the question
        if let Mode::Play(p) = &mut self.md.mode { p.asking = Some(node); p.check = None; }
        self.md.msg = Some(Msg { key: "coach", title: t("Coach"), paras: vec![(format!("{no}{} {what}.", local_san(&self.game.node(node).san)), false),
            (t("Take it back and look for something better, or play on. The better move is shown after the game, in the analysis."), true)],
            buttons: vec![(t("Play on"), "play-coach-on".into()), (t("Take it back"), "play-coach-back".into())], width: 460.0, close_act: "play-coach-on".into() });
    }

    pub(super) fn play_tick(&mut self, ctx: &Context) {
        // the side to move in the game; the board may show an earlier position
        let pos = self.game.node(self.last_mainline()).pos;
        let turn = pos.turn;
        let bare = only_king(&pos, turn.other());
        let mut flag = None;
        let mut outs = vec![];
        let mut check_tags = None;
        if let Mode::Play(p) = &mut self.md.mode {
            outs = p.eng.poll();
            if !p.over {
                let now = Instant::now();
                if !p.coaching() && p.asked.is_none() { p.clock[ix(turn)] -= (now - p.last).as_secs_f64() * 1000.0; }
                p.last = now;
                if p.clock[ix(turn)] <= 0.0 {
                    p.clock[ix(turn)] = 0.0;
                    // on time, but an opponent with only a king cannot win, so the game is a draw
                    flag = Some(if bare { ("1/2-1/2", "time forfeit, the opponent has only a king") } else { (if turn == Side::W { "0-1" } else { "1-0" }, "time forfeit") });
                }
            }
            check_tags = p.check.as_ref().map(|c| (c.node, c.tags));
        }
        if let Some((r, why)) = flag { self.finish_play(r, why); return; }
        self.opening_tick(ctx);
        for o in outs {
            match o {
                EngOut::Best { tag, best, lines } => {
                    let Mode::Play(p) = &mut self.md.mode else { return };
                    if tag != p.thinking || p.over { continue; }
                    p.thinking = 0;
                    p.score = lines.into_iter().next().flatten().map(|l| (l.cp, l.mate));
                    let retried = std::mem::replace(&mut p.retried, false);
                    let no_move = best.is_empty() || best == "(none)";
                    if !no_move && self.opponent_moves(ctx, &best) { continue; }
                    // as in an engine match: the engine is asked once more, then it has lost
                    if !retried {
                        self.engine_search();
                        if let Mode::Play(p) = &mut self.md.mode { p.retried = true; }
                        continue;
                    }
                    let reason = if no_move { "engine returned no move".to_string() } else { format!("illegal move {best}") };
                    self.finish_play(if turn == Side::W { "0-1" } else { "1-0" }, &reason);
                }
                EngOut::Failed { .. } => {}
                EngOut::Dead(m) => {
                    let name = if let Mode::Play(p) = &self.md.mode { p.eng_name.clone() } else { String::new() };
                    self.show_toast(&m.text(&name), true);
                    if let Mode::Play(p) = &mut self.md.mode { if !p.over { p.over = true; p.premove = None; p.message = crate::i18n::t_err(&m.why); } }
                }
            }
        }
        // One message at a time: the coach waits for another one to be closed, and asks again when one took its place.
        if self.md.msg.is_some() { return; }
        if matches!(&self.md.mode, Mode::Play(p) if p.asking.is_some()) { self.play_act(ctx, "stay"); return; }
        if let Some((node, [a, b])) = check_tags {
            if self.mq_done(a) && self.mq_done(b) {
                let la = self.mq_take(a).flatten().and_then(|l| l.into_iter().next().flatten());
                let lb = self.mq_take(b).flatten().and_then(|l| l.into_iter().next().flatten());
                if let Mode::Play(p) = &mut self.md.mode { if p.over { p.check = None; return; } }
                self.coach_result(node, la, lb);
            }
        }
    }

    fn finish_play(&mut self, result: &str, reason: &str) {
        let Mode::Play(p) = &mut self.md.mode else { return };
        if p.over { return; }
        p.over = true;
        p.premove = None;
        let start = p.start;
        p.eng.stop();
        p.check = None;
        p.asked = None;
        let won = (result == "1-0" && p.human == Side::W) || (result == "0-1" && p.human == Side::B);
        let shown = reason_text(reason);
        p.message = if result == "1/2-1/2" { tv("Draw ({reason})", &[("reason", &shown)]) } else if won { tv("You won ({reason})", &[("reason", &shown)]) } else { tv("You lost ({reason})", &[("reason", &shown)]) };
        self.game.set_header("Result", result);
        self.game.set_header("Termination", reason);
        self.store.remove(GAME_KEY);
        if self.last_mainline() != start { self.save_played_game(); }
        self.changed(true);
    }

    pub(super) fn play_resign(&mut self) {
        if let Mode::Play(p) = &self.md.mode { let r = if p.human == Side::W { "0-1" } else { "1-0" }; self.finish_play(r, "resignation"); }
    }

    /// The user offers a draw; the opponent answers at once.
    fn offer_draw(&mut self) {
        let last = self.last_mainline();
        let plies = self.game.path(last).len();
        let pos = self.game.node(last).pos;
        let Mode::Play(p) = &mut self.md.mode else { return };
        if p.over || pos.turn != p.human || p.thinking != 0 || p.coaching() || p.declined == Some(last) { return; }
        if takes_draw(p.score, plies, pos.board.iter().filter(|&&x| x != 0).count()) { self.finish_play("1/2-1/2", "agreement"); return; }
        p.declined = Some(last);
        let text = tv("{engName} declines the draw", &[("engName", &p.eng_name)]);
        self.save_play();
        self.show_toast(&text, false);
    }

    /// A game with moves in it is running, so it is not left without a question.
    fn game_at_stake(&self) -> bool { matches!(&self.md.mode, Mode::Play(p) if !p.over && self.last_mainline() != p.start) }

    /// Called every frame: a window that is asked to close during a game asks first. The game can be continued later.
    /// True when it asked.
    pub(super) fn play_guard_close(&mut self, ctx: &Context) -> bool {
        if !ctx.input(|i| i.viewport().close_requested()) || !self.game_at_stake() || std::env::var_os("RSBASE_SHOTS").is_some() { return false; }
        // already answered; the database may have a question of its own and then close the window itself
        if std::mem::take(&mut self.md.play_quit) || self.db.allow_close { return false; }
        ctx.send_viewport_cmd(egui::ViewportCommand::CancelClose);
        self.view = View::Analysis;
        self.confirm_close_game();
        true
    }

    fn confirm_close_game(&mut self) {
        let Mode::Play(p) = &self.md.mode else { return };
        let text = tv("Your game against {engName} is still running. rsBase keeps it with the clocks as they are when it closes. To go on later, open the dialog for a new game and choose “{button}”.", &[("engName", &p.eng_name), ("button", &t("Continue the last game"))]);
        self.md.msg = Some(Msg { key: "leave", title: t("Close rsBase?"), paras: vec![(text, false)], buttons: vec![(t("Keep playing"), "play-stay".into()), (t("Close rsBase"), "quit".into())], width: 460.0, close_act: "play-stay".into() });
    }

    /// Ends the opponent's process together with the game.
    pub(super) fn play_end(&mut self, mut p: Box<PlayState>) { p.eng.quit(); }

    pub(super) fn end_play_mode(&mut self) {
        if let Mode::Play(_) = &self.md.mode { self.leave_modes(); }
        self.view = View::Analysis;
        self.changed(false);
    }

    fn takeback(&mut self) {
        let Mode::Play(p) = &self.md.mode else { return };
        if p.thinking != 0 || p.asked.is_some() || p.coaching() || p.over { return; }
        let (human, start) = (p.human, p.start);
        let mut n = self.last_mainline();
        // back to the position before the user's last move
        let mut steps = if self.game.node(n).parent.is_some_and(|pp| self.game.node(pp).pos.turn == human) { 1 } else { 2 };
        if self.game.node(n).pos.turn == human { steps = 2; }
        while steps > 0 && n != start { let Some(pp) = self.game.node(n).parent else { break }; self.game.delete_from(n); n = pp; steps -= 1; }
        self.game.go_to(n);
        self.changed(true);
        // the score belongs to a move that is gone
        if let Mode::Play(p) = &mut self.md.mode { p.score = None; p.declined = None; p.premove = None; }
        self.save_play();
        // when the engine's first move from the start position is taken back, the engine has to move again
        if self.game.node(n).pos.turn != human { self.engine_turn(); }
    }

    pub(super) fn play_act(&mut self, ctx: &Context, a: &str) {
        match a {
            "resign" => self.play_resign(),
            "takeback" => self.takeback(),
            "draw" => self.offer_draw(),
            "back" if self.game_at_stake() => self.confirm_leave_game("analysis"),
            "back" | "close" => self.end_play_mode(),
            "new" => self.start_play_dialog(),
            "analyze" => { self.end_play_mode(); self.analyze_game_click(); }
            // the question about closing took the place of a question of the coach, which comes again
            "stay" => {
                let Mode::Play(p) = &mut self.md.mode else { return };
                if let (Some(node), false) = (p.asking.take(), p.over) { self.coach_check(ctx, node); }
            }
            "coach-on" => {
                if let Mode::Play(p) = &mut self.md.mode { p.asking = None; p.check = None; p.last = Instant::now(); }
                self.engine_turn();
            }
            "coach-back" => {
                let Mode::Play(p) = &mut self.md.mode else { return };
                let Some(node) = p.asking.take() else { return };
                p.check = None;
                p.premove = None;
                p.last = Instant::now();
                p.takebacks += 1;
                // the move is not made, so its increment goes too
                let h = ix(p.human);
                p.clock[h] -= p.inc;
                let tb = p.takebacks;
                if let Some(parent) = self.game.node(node).parent {
                    self.game.delete_from(node);
                    self.game.go_to(parent);
                    self.game.set_header("Annotator", &format!("rsBase coach ({tb} move{} taken back)", if tb == 1 { "" } else { "s" }));
                    self.changed(true);
                    self.save_play();
                }
            }
            _ => { let _ = ctx; }
        }
    }

    pub(super) fn play_items(&mut self) -> Vec<PItem> {
        let last = self.last_mainline();
        let Mode::Play(p) = &self.md.mode else { return vec![] };
        let status = if p.over { p.message.clone() } else if p.coaching() { t("The coach is looking at your move…") } else if p.asked.is_some() { t("Looking at the games…") } else if p.thinking != 0 { tv("{engName} is thinking…", &[("engName", &p.eng_name)]) } else { t("Your move") };
        let mut b = vec![];
        if p.over { b.push(pbtn("play-analyze", t("Analyze game"), BtnKind::Primary)); } else { b.push(pbtn("play-resign", t("Resign"), BtnKind::Normal)); }
        if !p.over { b.push(pbtn("play-takeback", t("Take back"), BtnKind::Normal).off(last == p.start || p.thinking != 0 || p.asked.is_some() || p.coaching())); }
        if !p.over { b.push(pbtn("play-draw", t("Offer a draw"), BtnKind::Normal).off(last == p.start || p.thinking != 0 || p.asked.is_some() || p.coaching() || p.declined == Some(last))); }
        b.push(pbtn(if p.over { "play-new" } else { "play-back" }, if p.over { t("New game") } else { t("Back to analysis") }, BtnKind::Normal));
        if p.over { b.push(pbtn("play-close", t("Close"), BtnKind::Normal)); }
        let mut v = vec![PItem::Status(status, Tone::Normal)];
        if !p.over && !p.opening_note.is_empty() { v.push(PItem::Para(p.opening_note.clone(), false)); }
        v.push(PItem::Buttons(b));
        // below the buttons, so that they stay where they are
        if let (Some(m), true) = (&p.premove, self.s.premove) {
            let mv = format!("{}–{}{}", sq_name(m.from), sq_name(m.to), if m.promotion != 0 { format!("={}", local_san(&(m.promotion.to_ascii_uppercase() as char).to_string())) } else { String::new() });
            v.push(PItem::Para(tv("Pre-move: {move}. Right-click or Esc takes it back.", &[("move", &mv)]), true));
        }
        v
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::database::tree_move;

    #[test]
    fn opening_moves_come_as_often_as_in_the_games() {
        let rows = [tree_move("e2e4", 600), tree_move("d2d4", 390), tree_move("a2a3", 10), tree_move("h2h4", 4)];
        // the 4 games of h4 are fewer than one in 200
        let at = |i: usize| opening_move(&rows, |n| { assert_eq!(n, 1000); i }).unwrap();
        assert_eq!(at(0), ("e2e4".into(), 600, 1004));
        assert_eq!((at(599).0, at(600).0, at(989).0, at(990).0, at(999).0), ("e2e4".into(), "d2d4".into(), "d2d4".into(), "a2a3".into(), "a2a3".into()));
        assert_eq!(opening_move(&[tree_move("e2e4", 9)], |_| 0), None);
        assert_eq!(opening_move(&[], |_| 0), None);
    }

    /// While the coach asks, the opponent does not answer the move, and the clock stands.
    #[cfg(unix)]
    #[test]
    fn the_opponent_waits_for_the_coach() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.s.engine_path = "/bin/cat".into(); // stands in for an engine that never answers
        let ctx = Context::default();
        a.reset_board();
        a.start_play(&ctx, Side::W, 60000.0, 5000.0, 0, 0, (START_FEN.into(), vec!["f2f3".into(), "e7e5".into()]), true, el::BUILTIN, None);
        let n = a.game.play_uci("g2g4", a.game.current).unwrap();
        a.after_play_move(&ctx);
        let info = |cp, mate, pv: &str| Some(Info { cp, mate, pv: vec![pv.into()], ..Default::default() });
        a.coach_result(n, info(Some(-50), None, "e2e4"), info(None, Some(1), "d8h4"));
        assert!(a.md.msg.is_some());
        for _ in 0..3 { a.play_tick(&ctx); }
        let Mode::Play(p) = &a.md.mode else { panic!() };
        assert!(p.coaching() && p.thinking == 0 && p.clock[0] > 64000.0, "{} {}", p.thinking, p.clock[0]);
        // another message took the place of the question: the coach goes on once it is closed
        a.md.msg = None;
        a.play_tick(&ctx);
        assert!(matches!(&a.md.mode, Mode::Play(p) if p.asking.is_none() && p.check.is_some()), "the game stands still");
        if let Mode::Play(p) = &mut a.md.mode { p.check = None; }
        a.coach_result(n, info(Some(-50), None, "e2e4"), info(None, Some(1), "d8h4"));
        a.play_act(&ctx, "coach-back");
        let Mode::Play(p) = &a.md.mode else { panic!() };
        assert!(!p.coaching() && p.thinking == 0 && p.clock[0] <= 60000.0);
        assert_eq!(a.game.mainline().len(), 2);
        a.quit_mode_engines();
    }

    /// Every way a game ends reaches the panel and the tags of the game.
    #[cfg(unix)]
    #[test]
    fn games_end_as_the_rules_say() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.s.engine_path = "/bin/cat".into();
        let ctx = Context::default();
        let shuffle = ["g1f3", "g8f6", "f3g1", "f6g8", "g1f3", "g8f6", "f3g1", "f6g8"];
        for (fen, moves, result, reason) in [
            ("7k/8/6K1/8/8/8/8/1Q6 w - - 0 1", &["b1b8"][..], "1-0", "checkmate"),
            ("7k/8/6K1/8/8/8/8/5Q2 w - - 0 1", &["f1f7"][..], "1/2-1/2", "stalemate"),
            ("7k/8/6K1/8/8/8/8/5Q2 w - - 99 80", &["f1f2"][..], "1/2-1/2", "50-move rule"),
            ("8/6p1/6K1/8/8/8/8/k7 w - - 0 1", &["g6g7"][..], "1/2-1/2", "insufficient material"),
            (START_FEN, &shuffle[..], "1/2-1/2", "threefold repetition"),
        ] {
            a.reset_board();
            a.start_play(&ctx, Side::W, 60000.0, 0.0, 0, 0, (fen.into(), vec![]), false, el::BUILTIN, None);
            for (i, u) in moves.iter().enumerate() {
                assert!(matches!(&a.md.mode, Mode::Play(p) if !p.over), "{reason} came early, at {i}");
                let n = a.game.play_uci(u, a.last_mainline()).unwrap();
                a.game.go_to(n);
                a.after_play_move(&ctx);
            }
            assert!(matches!(&a.md.mode, Mode::Play(p) if p.over && !p.message.is_empty()), "{reason}");
            assert_eq!((a.game.header("Result"), a.game.header("Termination")), (Some(result), Some(reason)));
        }
        // out of time: a loss, and a draw against a lone king
        for (fen, result) in [("7k/8/6K1/8/8/8/8/5Q2 w - - 0 1", "1/2-1/2"), (START_FEN, "0-1")] {
            a.reset_board();
            a.start_play(&ctx, Side::W, 1.0, 0.0, 0, 0, (fen.into(), vec![]), false, el::BUILTIN, None);
            std::thread::sleep(std::time::Duration::from_millis(5));
            a.play_tick(&ctx);
            assert_eq!(a.game.header("Result"), Some(result));
        }
        a.quit_mode_engines();
    }

    /// What becomes of a move entered in advance, for every rule that can allow or forbid it.
    #[cfg(unix)]
    #[test]
    fn a_move_in_advance_is_played_when_the_answer_allows_it() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.s.engine_path = "/bin/cat".into();
        let ctx = Context::default();
        a.ctx = Some(ctx.clone());
        for (what, fen, mine, theirs, played) in [
            ("a plain move", START_FEN, "e7e5", "e2e4", true),
            ("the way is blocked", "4k3/4p3/8/8/8/5N2/8/4K3 w - - 0 1", "e7e5", "f3e5", false),
            ("a capture that is there now", START_FEN, "d8d5", "e2e4", false),
            ("out of a check by the bishop", "4k3/8/2n5/1B2p3/8/8/8/4K3 w - - 0 1", "e8d8", "b5c6", true),
            ("the piece is gone", "4k3/8/2n5/1B2p3/8/8/8/4K3 w - - 0 1", "c6d4", "b5c6", false),
            ("a recapture", "4k3/1p6/2n5/1B6/8/8/8/4K3 w - - 0 1", "b7c6", "b5c6", true),
            ("castling", "4k2r/8/8/8/8/8/P7/4K3 w k - 0 1", "e8g8", "a2a3", true),
            ("castling through an attacked square", "4k2r/8/8/8/8/8/R7/4K3 w k - 0 1", "e8g8", "a2f2", false),
            ("castling long", "r3k3/8/8/8/8/8/P7/4K3 w q - 0 1", "e8c8", "a2a3", true),
            ("en passant", "4k3/8/8/8/3p4/8/4P3/4K3 w - - 0 1", "d4e3", "e2e4", true),
            ("en passant after one step", "4k3/8/8/8/3p4/8/4P2P/4K3 w - - 0 1", "d4e3", "h2h3", false),
            ("a promotion", "4k3/8/8/8/8/8/p6P/4K3 w - - 0 1", "a2a1n", "h2h3", true),
            ("a promotion that is blocked", "4k3/8/8/8/8/8/p7/3RK3 w - - 0 1", "a2a1q", "d1a1", false),
            ("a promotion with a capture", "4k3/8/8/8/8/8/p7/3RK3 w - - 0 1", "a2b1q", "d1b1", true),
            ("in check: does not answer it", "4k3/8/8/8/8/p7/8/3RK3 w - - 0 1", "a3a2", "d1d8", false),
            ("in check: steps out", "4k3/8/8/8/8/8/8/R3K3 w - - 0 1", "e8e7", "a1a8", true),
            ("a knight that is not pinned", "4k3/4n3/8/8/8/8/8/R3K3 w - - 0 1", "e7c6", "e1d1", true),
            ("pinned now, by a rook", "4k3/4n3/8/8/8/8/R7/3K4 w - - 0 1", "e7c6", "a2e2", false),
        ] {
            a.leave_modes();
            a.reset_board();
            a.start_play(&ctx, Side::B, 60000.0, 2000.0, 0, 0, (fen.into(), vec![]), false, el::BUILTIN, None);
            let at = a.last_mainline();
            let pos = *a.game.pos();
            let m = pos.premoves().into_iter().find(|m| pos.to_uci(m) == mine);
            // a move that no answer allows is not even offered; the first capture is one of these
            let Some(m) = m else { assert!(!played && what.contains("there now"), "{what}"); continue };
            assert!(a.can_premove(), "{what}");
            a.set_premove(m);
            assert_eq!(a.premove_squares(), Some((m.from, m.to)));
            assert!(a.opponent_moves(&ctx, theirs), "{what}");
            let line: Vec<String> = a.game.mainline().iter().map(|&n| a.game.node(n).uci.clone()).collect();
            assert_eq!(line, if played { vec![theirs, mine] } else { vec![theirs] }, "{what}");
            assert_eq!(a.premove_squares(), None, "{what}: used up or dropped");
            let Mode::Play(p) = &a.md.mode else { panic!() };
            assert_eq!(p.thinking != 0, played, "{what}: whose turn it is");
            assert_eq!(p.clock, [62000.0, if played { 62000.0 } else { 60000.0 }], "{what}: it takes no time and brings the increment");
            assert!(at != a.last_mainline());
        }
        a.quit_mode_engines();
    }

    /// The rest of the game around it: replacing, taking back, the coach, the end, the switch, a restart.
    #[cfg(unix)]
    #[test]
    fn a_move_in_advance_does_not_outlive_its_moment() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.s.engine_path = "/bin/cat".into();
        let ctx = Context::default();
        a.ctx = Some(ctx.clone());
        let begin = |a: &mut RsApp, fen: &str, coach: bool| { a.leave_modes(); a.reset_board(); a.start_play(&ctx, Side::B, 60000.0, 0.0, 0, 0, (fen.into(), vec![]), coach, el::BUILTIN, None); };
        let enter = |a: &mut RsApp, u: &str| { let pos = *a.game.pos(); let m = pos.premoves().into_iter().find(|m| pos.to_uci(m) == u).unwrap(); a.set_premove(m); };
        let count = |a: &RsApp| a.game.mainline().len();
        // the second one takes the place of the first; Esc and the right button both come here
        begin(&mut a, START_FEN, false);
        enter(&mut a, "e7e5"); enter(&mut a, "c7c5");
        assert!(a.play_items().iter().any(|i| matches!(i, PItem::Para(x, _) if x.contains("c7–c5"))));
        a.cancel_premove();
        assert!(a.premove_squares().is_none() && a.opponent_moves(&ctx, "e2e4") && count(&a) == 1);
        // it is the user's turn: moves are made, not entered in advance
        assert!(!a.can_premove() && a.board_can_move());
        // on the user's own move there is nothing left of it after a take back either
        let m = a.game.pos().legal_moves()[0];
        a.mode_user_move(&ctx, m, false);
        enter(&mut a, "b8c6");
        if let Mode::Play(p) = &mut a.md.mode { p.thinking = 0; }
        a.play_act(&ctx, "takeback");
        assert!(a.premove_squares().is_none() && count(&a) == 1);
        // the board shows an earlier position: no entering there, but the one that is set is played
        let m = a.game.pos().legal_moves()[0];
        a.mode_user_move(&ctx, m, false);
        enter(&mut a, "b8c6");
        a.game.go_to(a.game.root);
        assert!(!a.can_premove() && a.opponent_moves(&ctx, "h2h3"));
        assert_eq!((count(&a), a.game.current == a.last_mainline()), (4, true));
        // turned off
        begin(&mut a, START_FEN, false);
        enter(&mut a, "e7e5");
        a.s.premove = false;
        assert!(!a.can_premove() && a.opponent_moves(&ctx, "e2e4") && count(&a) == 1 && a.premove_squares().is_none());
        a.s.premove = true;
        // the opponent mates, the user resigns, the time runs out
        begin(&mut a, "6k1/5ppp/8/8/8/8/8/R3K3 w - - 0 1", false);
        enter(&mut a, "h7h6");
        assert!(a.opponent_moves(&ctx, "a1a8") && count(&a) == 1 && a.game.header("Result") == Some("1-0") && a.premove_squares().is_none() && !a.can_premove());
        begin(&mut a, START_FEN, false);
        enter(&mut a, "e7e5");
        a.play_act(&ctx, "resign");
        assert!(a.premove_squares().is_none() && !a.can_premove());
        begin(&mut a, START_FEN, false);
        enter(&mut a, "e7e5");
        if let Mode::Play(p) = &mut a.md.mode { p.clock[0] = 0.0; }
        a.play_tick(&ctx);
        assert!(a.game.header("Result") == Some("0-1") && count(&a) == 0 && a.premove_squares().is_none());
        // a move in advance can end the game
        begin(&mut a, "4r1k1/8/8/8/8/8/P4PPP/6K1 w - - 0 1", false);
        enter(&mut a, "e8e1");
        assert!(a.opponent_moves(&ctx, "a2a3") && a.game.header("Termination") == Some("checkmate") && a.game.header("Result") == Some("0-1"));
        // the coach looks at it like at any other move, and what was entered meanwhile goes when the move is taken back
        begin(&mut a, START_FEN, true);
        enter(&mut a, "g7g5");
        assert!(a.opponent_moves(&ctx, "e2e4"));
        assert!(matches!(&a.md.mode, Mode::Play(p) if p.check.is_some() && p.thinking == 0));
        enter(&mut a, "b8c6");
        let n = a.last_mainline();
        if let Mode::Play(p) = &mut a.md.mode { p.check = None; p.asking = Some(n); }
        assert!(!a.can_premove());
        a.play_act(&ctx, "coach-back");
        assert!(a.premove_squares().is_none() && count(&a) == 1);
        // "Play on" keeps it
        let m = a.game.pos().legal_moves()[0];
        a.mode_user_move(&ctx, m, false);
        enter(&mut a, "b8c6");
        let n = a.last_mainline();
        if let Mode::Play(p) = &mut a.md.mode { p.check = None; p.asking = Some(n); }
        a.play_act(&ctx, "coach-on");
        assert!(a.premove_squares().is_some());
        // a stored game goes on without it
        a.save_play();
        a.leave_modes();
        a.continue_play(&ctx);
        assert!(matches!(&a.md.mode, Mode::Play(p) if !p.over) && a.premove_squares().is_none() && a.can_premove());
        a.quit_mode_engines();
    }

    #[test]
    fn a_draw_is_taken_only_without_an_advantage() {
        assert!(takes_draw(Some((Some(0), None)), 60, 30) && takes_draw(Some((Some(-300), None)), 4, 8) && takes_draw(Some((None, Some(-3))), 60, 30));
        assert!(!takes_draw(Some((Some(0), None)), 20, 30), "too early");
        assert!(!takes_draw(Some((Some(40), None)), 90, 6) && !takes_draw(Some((None, Some(5))), 90, 6) && !takes_draw(None, 90, 6));
    }

    /// An engine that answers with an illegal move or none loses. The game used to wait until its time was up.
    #[cfg(unix)]
    #[test]
    fn an_engine_without_a_legal_move_loses() {
        use std::os::unix::fs::PermissionsExt;
        let (mut a, dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        for (answer, reason) in [("a1a8", "illegal move a1a8"), ("(none)", "engine returned no move")] {
            let file = dir.join("engine.sh");
            std::fs::write(&file, format!("#!/bin/sh\nwhile read x; do case \"$x\" in uci) echo uciok;; isready) echo readyok;; go*) echo 'bestmove {answer}';; quit) exit;; esac; done\n")).unwrap();
            std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o755)).unwrap();
            a.s.engine_path = file.to_string_lossy().into_owned();
            a.reset_board();
            a.start_play(&ctx, Side::W, 60000.0, 0.0, 0, 0, (START_FEN.into(), vec![]), false, el::BUILTIN, None);
            let n = a.game.play_uci("e2e4", a.game.current).unwrap();
            a.game.go_to(n);
            a.after_play_move(&ctx);
            let since = Instant::now();
            while !matches!(&a.md.mode, Mode::Play(p) if p.over) && since.elapsed().as_secs() < 10 { a.play_tick(&ctx); std::thread::sleep(std::time::Duration::from_millis(5)); }
            assert_eq!((a.game.header("Result"), a.game.header("Termination")), (Some("1-0"), Some(reason)));
            a.leave_modes();
        }
    }

    /// The draw offer, the question before a running game is left, and the result that stays in the game
    #[cfg(unix)]
    #[test]
    fn a_running_game_is_not_left_by_accident() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.s.engine_path = "/bin/cat".into();
        let ctx = Context::default();
        a.ctx = Some(ctx.clone());
        a.reset_board();
        a.start_play(&ctx, Side::W, 60000.0, 0.0, 0, 0, ("4k3/8/8/8/8/8/4P3/4K3 w - - 0 1".into(), vec![]), false, el::BUILTIN, None);
        let move_now = |a: &mut RsApp, u: &str| { let n = a.game.play_uci(u, a.last_mainline()).unwrap(); a.game.go_to(n); };
        move_now(&mut a, "e2e4");
        move_now(&mut a, "e8e7");
        if let Mode::Play(p) = &mut a.md.mode { p.score = Some((Some(90), None)); }
        a.play_act(&ctx, "draw");
        assert!(matches!(&a.md.mode, Mode::Play(p) if !p.over && p.declined.is_some()));
        a.play_act(&ctx, "back");
        assert!(matches!(&a.md.mode, Mode::Play(p) if !p.over) && a.md.msg.as_ref().is_some_and(|m| m.key == "leave"));
        a.md.msg = None;
        move_now(&mut a, "e1e2");
        move_now(&mut a, "e7e6");
        if let Mode::Play(p) = &mut a.md.mode { p.score = Some((Some(-90), None)); }
        a.play_act(&ctx, "draw");
        assert!(matches!(&a.md.mode, Mode::Play(p) if p.over));
        assert_eq!((a.game.header("Result"), a.game.header("Termination")), (Some("1/2-1/2"), Some("agreement")));
        a.play_act(&ctx, "back");
        assert!(a.md.mode.is_analysis());
        a.quit_mode_engines();
    }

    /// A game that was running when the program ended goes on with its moves, clocks and opponent, in its own tab.
    #[cfg(unix)]
    #[test]
    fn a_running_game_can_be_continued_after_a_restart() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        let restart = |a: &mut RsApp| {
            a.quit_mode_engines();
            crate::settings::Store::flush();
            *a = RsApp::new(&eframe::CreationContext::_new_kittest(Default::default()));
            a.ctx = Some(ctx.clone());
            a.s.engine_path = "/bin/cat".into();
        };
        restart(&mut a);
        while a.tabs_count() > 1 { a.close_tab(0, true); }
        a.reset_board();
        assert!(a.resume_text().is_none());
        a.start_play(&ctx, Side::B, 60000.0, 5000.0, 1600, 5, (START_FEN.into(), vec!["e2e4".into(), "e7e5".into()]), false, el::BUILTIN, Some(Src::Gm));
        assert!(a.store.get(GAME_KEY).is_none(), "nothing was played yet");
        for u in ["g1f3", "b8c6"] {
            let n = a.game.play_uci(u, a.last_mainline()).unwrap();
            a.game.go_to(n);
            a.changed(true);
            if let Mode::Play(p) = &mut a.md.mode { p.clock[ix(if u == "g1f3" { Side::W } else { Side::B })] -= 20000.0; p.score = Some((Some(12), None)); }
            a.after_play_move(&ctx);
        }
        // the user looks at an earlier move when the program crashes
        a.game.go_to(a.game.root);
        restart(&mut a);
        assert!(a.md.mode.is_analysis() && a.resume_text().is_some_and(|x| x.contains("move 3") && x.contains("0:45")), "{:?}", a.resume_text());
        assert_eq!(a.game.mainline().len(), 4);
        // another tab has the board meanwhile
        assert!(a.new_tab());
        a.continue_play(&ctx);
        assert_eq!((a.tabs_index(), a.game.mainline().len(), a.game.current == a.last_mainline(), a.flipped), (0, 4, true, true));
        let Mode::Play(p) = &a.md.mode else { panic!() };
        assert_eq!((p.human, p.inc, p.elo, p.depth, p.clock, p.opening, p.score), (Side::B, 5000.0, 1600, 5, [45000.0, 45000.0], Some(Src::Gm), Some((Some(12), None))));
        assert!(p.asked.is_some(), "it is the turn of the opponent");
        assert!(a.game.mainline().iter().skip(2).all(|&n| a.game.node(n).clock == "0:00:45"), "the game keeps the clocks: {:?}", a.game.mainline().iter().map(|&n| a.game.node(n).clock.clone()).collect::<Vec<_>>());
        // the move that is taken back is gone from the stored game too
        if let Mode::Play(p) = &mut a.md.mode { p.asked = None; }
        a.play_act(&ctx, "takeback");
        assert_eq!((a.game.mainline().len(), SavedPlay::read(a.store.get(GAME_KEY)).unwrap().1.mainline().len()), (3, 3));
        a.play_resign();
        assert!(a.store.get(GAME_KEY).is_none() && a.resume_text().is_none());
        a.play_act(&ctx, "back");

        // the coach had not answered yet, and the board shows something else than the game: it gets a tab of its own
        a.reset_board();
        a.start_play(&ctx, Side::W, 60000.0, 0.0, 0, 0, (START_FEN.into(), vec![]), true, el::BUILTIN, None);
        let n = a.game.play_uci("d2d4", a.game.current).unwrap();
        a.game.go_to(n);
        a.changed(true);
        a.after_play_move(&ctx);
        restart(&mut a);
        let n = a.game.play_uci("d7d5", a.game.current).unwrap();
        a.game.go_to(n);
        a.changed(true);
        let tabs = a.tabs_index();
        a.continue_play(&ctx);
        assert!(matches!(&a.md.mode, Mode::Play(p) if p.check.is_some() && !p.over));
        assert_eq!((a.game.mainline().len(), a.tabs_index() > tabs), (1, true));
        // closing keeps it, and "Keep playing" brings the question of the coach back
        if let Mode::Play(p) = &mut a.md.mode { p.check = None; p.asking = Some(p.start + 1); }
        a.confirm_close_game();
        a.play_act(&ctx, "stay");
        assert!(matches!(&a.md.mode, Mode::Play(p) if p.check.is_some() && p.asking.is_none()));
        // an engine that is gone is not replaced by another one
        let text = a.store.get(GAME_KEY).unwrap().replace("\"engine\":\"builtin\"", "\"engine\":\"gone\"").replace("\"engine\":\"rsengine\"", "\"engine\":\"gone\"");
        a.play_resign();
        a.play_act(&ctx, "back");
        a.store.set(GAME_KEY, &text);
        a.continue_play(&ctx);
        assert!(a.md.mode.is_analysis() && a.store.get(GAME_KEY).is_some());
        // a stored text that cannot be used offers nothing
        for bad in ["", "{", "{}", &text.replace("1. d4", "1. d5")] { assert!(SavedPlay::read(Some(bad)).is_none(), "{bad}"); }
        a.quit_mode_engines();
    }

    #[test]
    fn a_lone_king_cannot_win_on_time() {
        let p = Position::from_fen("8/5k2/8/8/8/3K4/4P3/8 w - - 0 1", false).unwrap();
        assert!(only_king(&p, Side::B) && !only_king(&p, Side::W));
    }

    #[test]
    fn time_controls() {
        assert_eq!(parse_time_control("25+10"), Some((1500.0, 10.0)));
        assert_eq!(parse_time_control(" 0.5 + 1 "), Some((30.0, 1.0)));
        assert_eq!(parse_time_control("3"), Some((180.0, 0.0)));
        assert_eq!(parse_time_control("0,25+0"), Some((15.0, 0.0)));
        // no part of a second is lost
        assert_eq!(parse_time_control("7.5+0.05"), Some((450.0, 0.05)));
        assert_eq!(parse_time_control("0.33+0.25"), Some((19.8, 0.25)));
        assert_eq!((tc_tag(450_000.0, 50.0), tc_tag(19_800.0, 250.0), tc_tag(7500.0, 0.0)), ("450+0.05".to_string(), "19.8+0.25".to_string(), "7.5+0".to_string()));
        assert_eq!(parse_time_control("0.1+0"), None);
        assert_eq!(parse_time_control("10+200"), None);
        assert_eq!(parse_time_control("abc"), None);
        assert_eq!(parse_time_control(""), None);
    }
}

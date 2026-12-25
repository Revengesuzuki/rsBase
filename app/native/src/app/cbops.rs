// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Further commands of the analysis screen: show the threat (X), find the novelty compared with the open database
//! (Shift+F6), save the game to the database or update it there (Ctrl+S / Ctrl+R), go to the next or previous game of
//! the list (F10 / F11, or with Ctrl or Shift backwards), classify the opening (Ctrl+Alt+C) and search the database
//! for the position on the board (Ctrl+Shift+F).

use egui::{Context, Key, Modifiers};

use super::{RsApp, View};
use crate::board::{ArrowColor, AutoShape};
use crate::chess::game::NodeId;
use crate::chess::pgn;
use crate::chess::position::{Color as Side, Position, START_FEN};
use crate::engine::{self, Go, Info, Job};
use crate::i18n::{t, tn, tv};

#[derive(Default)]
pub struct CbState {
    /// the search for the threat: (tag, node, fen)
    threat_job: Option<(u64, NodeId, String)>,
    /// the arrow of the threat and the node to which it belongs
    pub threat: Option<(NodeId, AutoShape)>,
    /// the search for the novelty: the index in the main line
    novelty: Option<usize>,
    /// steps for test screenshots that wait for the next frame
    shot: Vec<String>,
}

impl RsApp {
    /// for test screenshots: -opendb (RSBASE_DBFILE), -threat, -novelty, -classify, -newtab, -tab0
    pub(super) fn cb_shot_step(&mut self, name: &str) {
        for k in ["-opendb", "-threat", "-novelty", "-classify", "-newtab", "-tab0", "-savedb"] { if name.contains(k) { self.cb.shot.push(k.to_string()); } }
    }
    pub(super) fn cb_shot_tick(&mut self, ctx: &Context) {
        for k in std::mem::take(&mut self.cb.shot) {
            match k.as_str() {
                "-opendb" => if let Ok(p) = std::env::var("RSBASE_DBFILE") { if super::cbimport::is_chessbase(&p) { self.cb_import(ctx, &p); } else { self.db_open(ctx, &p, "user"); } },
                "-threat" => self.show_threat(ctx),
                "-novelty" => self.find_novelty(),
                "-classify" => self.classify_game(),
                "-newtab" => { self.new_tab(); }
                "-tab0" => self.switch_tab(0),
                "-savedb" => self.save_to_db(),
                _ => {}
            }
        }
    }
    /// Handles the keys of these commands. Returns true when the key was one of them.
    pub(super) fn cb_key(&mut self, ctx: &Context, k: Key, m: Modifiers) -> bool {
        let ctrl = m.ctrl || m.command;
        match (k, ctrl, m.shift, m.alt) {
            (Key::S, true, false, false) => self.save_to_db(),
            (Key::F10, c, s, false) | (Key::F11, c, s, false) => self.relative_game(if c || s { -1 } else { 1 }),
            (Key::Tab, true, s, false) => self.cycle_tab(if s { -1 } else { 1 }),
            (Key::T, true, false, false) if self.view != View::Database => { self.new_tab(); }
            (Key::W, true, false, false) => { let i = self.tabs_index(); self.close_tab(i, false); }
            _ if self.view != View::Analysis => return false,
            (Key::R, true, false, false) => self.replace_in_db(),
            (Key::F, true, true, false) => self.search_board_position(),
            (Key::C, true, false, true) if self.can_edit() => self.classify_game(),
            (Key::X, false, false, false) => self.show_threat(ctx),
            (Key::F6, false, true, false) => self.find_novelty(),
            _ => return false,
        }
        true
    }

    pub(super) fn classify_game(&mut self) {
        if self.game.start_fen != START_FEN { self.show_toast(&t("The game does not start from the standard position; it cannot be classified"), false); return; }
        let ml = self.game.mainline();
        let at = if !ml.is_empty() { ml[ml.len().min(40) - 1] } else { self.game.root };
        let Some(op) = crate::eco::classify_node(&self.game, at) else { self.show_toast(&t("No known opening found"), false); return };
        self.snapshot();
        self.game.set_header("ECO", &op.eco);
        self.game.set_header("Opening", &op.name);
        self.changed(false);
        self.show_toast(&tv("Classified: {eco} {name}", &[("eco", &op.eco), ("name", &op.name)]), false);
    }

    pub(super) fn search_board_position(&mut self) {
        if self.db.total == 0 || self.db.at_home { self.show_toast(&t("Open a PGN database first to search for a position"), true); return; }
        self.db.pos_filter = Some(self.game.pos().to_fen());
        self.db.index = None;
        self.db.toast_found = true;
        self.db_apply_filter();
        self.view = View::Database;
    }

    pub(super) fn save_to_db(&mut self) {
        // without an open database (also before the Database screen was shown once) the game goes to a file
        if self.db.total == 0 || self.db.at_home { self.save_game(); return; }
        let text = pgn::write_pgn(&self.game, true, true);
        if !self.db_put_game(&text, None) { self.show_toast(&tv("Could not save: {message}", &[("message", &t("The database core closed; reopen the database"))]), true); }
    }

    pub(super) fn replace_in_db(&mut self) {
        let Some((_, gid)) = self.db.cur.filter(|_| !self.db.at_home) else { self.show_toast(&t("This game was not opened from a database; save it as a new game with Ctrl+S"), false); return };
        if self.game.warnings > 0 { self.show_toast(&t("This game was not read completely, so it cannot replace the one in the database. Ctrl+S saves it as a new game."), true); return; }
        let text = pgn::write_pgn(&self.game, true, true);
        if !self.db_put_game(&text, Some(gid)) { self.show_toast(&tv("Could not update: {message}", &[("message", &t("The database core closed; reopen the database"))]), true); }
    }

    pub(super) fn relative_game(&mut self, d: i64) {
        if self.db.total == 0 { self.show_toast(&t("No database is open"), false); return; }
        let n = self.db.view as i64;
        if n == 0 { return; }
        let cur = self.db.cur.map(|c| c.0).filter(|&i| i != usize::MAX).map(|i| i as i64).unwrap_or(-1);
        let i = if cur < 0 { if d > 0 { 0 } else { n - 1 } } else { cur + d };
        if i < 0 || i >= n { self.show_toast(&if d > 0 { t("You are at the end of the list") } else { t("You are at the start of the list") }, false); return; }
        self.db_open_index(i as usize);
    }

    // ------------------------------------------------------------------ threat

    pub(super) fn show_threat(&mut self, ctx: &Context) {
        if self.engine_taken() { self.show_toast(&t("An analysis is running; stop it first"), false); return; }
        let pos = *self.game.pos();
        if pos.in_check(pos.turn) { self.show_toast(&t("No threat is shown while in check"), false); return; }
        let mut parts: Vec<String> = pos.to_fen().split(' ').map(String::from).collect();
        parts[1] = if parts[1] == "w" { "b".into() } else { "w".into() };
        parts[3] = "-".into();
        let fen = parts.join(" ");
        if Position::from_fen(&fen, pos.chess960).map(|p| p.in_check(p.turn)).unwrap_or(true) { self.show_toast(&t("A threat cannot be computed in this position"), false); return; }
        if !self.engine.running() && !self.ensure_engine(ctx) { return; }
        self.show_toast(&t("Computing the threat…"), false);
        self.search_tag += 1;
        let tag = self.search_tag;
        self.search_node = None;
        let job = Job { tag, fen: fen.clone(), moves: vec![], go: Go::Limits(vec![("movetime", 800)]), multipv: Some(1), searchmoves: vec![] };
        let mut ev = vec![];
        self.engine.search(job, &mut ev);
        self.cb.threat_job = Some((tag, self.game.current, fen));
    }

    /// Another game came to the board (see forget_searches), or a move was taken back and the next one gets its number.
    pub(super) fn threat_forget(&mut self) { self.cb.threat = None; self.cb.threat_job = None; self.cb.novelty = None; }

    /// The result of the search for the threat. Returns true when the tag belonged to it.
    pub(super) fn threat_best(&mut self, tag: u64, lines: &[Option<Info>]) -> bool {
        let Some((jt, node, fen)) = self.cb.threat_job.clone() else { return false };
        if jt != tag { return false; }
        self.cb.threat_job = None;
        let restart = |s: &mut RsApp| if s.engine_on { s.start_analysis(); };
        if self.game.current != node { restart(self); return true; }
        let top = lines.first().cloned().flatten();
        let tp = match Position::from_fen(&fen, self.game.pos().chess960) { Ok(p) => p, Err(_) => { restart(self); return true; } };
        let m = top.as_ref().and_then(|x| x.pv.first()).and_then(|u| tp.move_from_uci(u));
        let (Some(m), Some(top)) = (m, top) else { self.show_toast(&t("No threat found"), false); restart(self); return true };
        self.cb.threat = Some((node, AutoShape { from: m.from, to: m.to, color: ArrowColor::Red, width: 15.0, opacity: 0.85 }));
        let w = engine::white_pov(&top, tp.turn == Side::W);
        self.show_toast(&tv("Threat: {toSAN} ({score})", &[("toSAN", &crate::i18n::local_san(&tp.to_san(&m))), ("score", &engine::shown_score(w.cp, w.mate))]), false);
        // live analysis continues after a moment, and the arrow stays while the board shows this position
        restart(self);
        true
    }

    /// The arrow of the threat, which replaces the engine's arrows while its position is on the board
    pub(super) fn threat_arrow(&mut self) -> Option<AutoShape> {
        match &self.cb.threat { Some((n, s)) if *n == self.game.current => Some(s.clone()), Some(_) => { self.cb.threat = None; None } None => None }
    }

    // ------------------------------------------------------------------ novelty

    pub(super) fn find_novelty(&mut self) {
        if self.db.total == 0 || self.db.at_home || !self.db.tree_ready { self.show_toast(&t("Open a PGN database first (its tree must be ready)"), true); return; }
        self.cb.novelty = Some(0);
        self.novelty_tick();
    }

    /// Takes one position of the main line for each answer of the core.
    pub(super) fn novelty_tick(&mut self) {
        let Some(mut i) = self.cb.novelty else { return };
        let ml = self.game.mainline();
        loop {
            if i >= ml.len() { self.cb.novelty = None; self.show_toast(&t("Every move of the game is in the database; no novelty"), false); return; }
            let n = ml[i];
            let parent = self.game.node(n).parent.unwrap_or(self.game.root);
            let fen = self.game.node(parent).pos.to_fen();
            let Some(r) = self.tree_moves(super::database::Src::Db, &fen) else { self.cb.novelty = Some(i); return };
            let Some((moves, _)) = r else { self.cb.novelty = None; return };
            let uci = self.game.node(n).uci.clone();
            // a game of this database is not a predecessor of itself
            let own = u64::from(self.db.cur.is_some() && moves.iter().any(|m| m.uci == uci));
            if moves.iter().any(|m| m.uci == uci && m.n as u64 > own) { i += 1; continue; }
            self.cb.novelty = None;
            let games: u64 = moves.iter().map(|m| m.n as u64).sum::<u64>() - own;
            self.snapshot();
            if !self.game.node(n).nags.contains(&146) { self.game.node_mut(n).nags.push(146); }
            self.game.go_to(n);
            self.changed(false);
            let san = crate::i18n::local_san(&self.game.node(n).san);
            self.show_toast(&if games > 0 { tv("Novelty: {san}. {x} in the database reached this position; none played this move.", &[("san", &san), ("x", &tn("{n} game", "{n} games", games as i64, &[]))]) }
                else { tv("Novelty: {san}. The position is not in the database.", &[("san", &san)]) }, false);
            return;
        }
    }
}

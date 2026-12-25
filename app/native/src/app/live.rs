// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Live analysis: follows a tournament broadcast on Lichess and analyses its games while they are played. Online
//! games in progress (a Lichess game, the current game of a player, TV, Chess.com) are not followed, so the app
//! cannot be used to get help from an engine during such a game. The download code gets only the id of a broadcast,
//! with 8 characters, and builds the address on Lichess itself (src/online.rs). New moves are added to the end of the
//! game on the board and the user's own variations stay. The board follows the game only while it shows the newest
//! live move.

use std::time::{Duration, Instant};

use egui::{Context, Pos2, Rect, Vec2};

use super::form::{self, BtnKind};
use super::{RsApp, View};
use crate::chess::game::{Game, NodeId};
use crate::chess::pgn;
use crate::chess::position::Color as Side;
use crate::gfx;
use crate::i18n::{local_san, t, tn, tv};
use crate::online;
use crate::theme;
use crate::widgets::Kit;

#[derive(Clone, Debug, PartialEq)]
pub enum Link { Round(String, Option<String>), Tour(String), Blocked(&'static str) }

fn is_id(s: &str) -> bool { s.len() == 8 && s.bytes().all(|b| b.is_ascii_alphanumeric()) }
fn is_user(s: &str) -> bool { (2..=30).contains(&s.len()) && s.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-') }

/// Reads a link for the Live tab. Only broadcasts are accepted; links to games, players, TV and Chess.com are
/// refused.
pub fn parse_link(text: &str) -> Option<Link> {
    let s = text.trim();
    if s.is_empty() { return None; }
    if is_id(s) { return Some(Link::Blocked("game")); }
    let s = if s.to_ascii_lowercase().starts_with("http://") || s.to_ascii_lowercase().starts_with("https://") { s.to_string() } else { format!("https://{s}") };
    let rest = s.split_once("://")?.1;
    let (host, path) = match rest.find(['/', '?', '#']) { Some(i) => (&rest[..i], &rest[i..]), None => (rest, "") };
    let host = host.to_ascii_lowercase();
    let host = host.split(':').next().unwrap_or("");
    if host == "chess.com" || host == "www.chess.com" { return Some(Link::Blocked("chesscom")); }
    if host != "lichess.org" && host != "www.lichess.org" { return None; }
    let path = path.split(['?', '#']).next().unwrap_or("");
    let mut seg: Vec<&str> = path.split('/').filter(|x| !x.is_empty()).collect();
    if seg.is_empty() { return None; }
    if seg[0] == "@" && seg.len() > 1 && is_user(seg[1]) { return Some(Link::Blocked("player")); }
    if seg[0] == "tv" { return Some(Link::Blocked("tv")); }
    if seg[0] == "broadcast" {
        let r = &seg[1..];
        if r.len() >= 4 && is_id(r[2]) && is_id(r[3]) { return Some(Link::Round(r[2].into(), Some(r[3].into()))); }
        if r.len() >= 3 && is_id(r[2]) { return Some(Link::Round(r[2].into(), None)); }
        if r.len() == 2 && is_id(r[1]) { return Some(Link::Tour(r[1].into())); }
        if r.len() == 1 && is_id(r[0]) { return Some(Link::Tour(r[0].into())); }
        return None;
    }
    if seg[0] == "embed" && seg.get(1) == Some(&"game") && seg.len() > 2 { seg.drain(0..2); }
    const RESERVED: [&str; 22] = ["training", "analysis", "tournament", "swiss", "practice", "streamer", "study", "team", "player", "insights", "editor", "paste", "learn", "coordinate", "broadcast", "simul", "storm", "racer", "streak", "opening", "variant", "blog"];
    if RESERVED.contains(&seg[0]) || seg[0] == "forum" { return None; }
    if (seg[0].len() == 8 || seg[0].len() == 12) && seg[0].bytes().all(|b| b.is_ascii_alphanumeric()) { return Some(Link::Blocked("game")); }
    None
}

/// The id of the Lichess game or chapter in the headers of a game (GameURL, ChapterURL or Site), or ""
pub fn game_id_of(g: &Game) -> String {
    for k in ["ChapterURL", "GameURL", "Site"] {
        let Some(v) = g.header(k) else { continue };
        let Some(i) = v.find("lichess.org/") else { continue };
        let tail = v[i + 12..].split(['?', '#']).next().unwrap_or("").trim_end_matches('/');
        let last = tail.rsplit('/').next().unwrap_or("");
        if (last.len() == 8 || last.len() == 12) && last.bytes().all(|b| b.is_ascii_alphanumeric()) { return last[..8].to_string(); }
    }
    String::new()
}

pub struct LGame { pub key: String, pub game: Game, pub text: String }

/// The games of a round, each with its own text. One that cannot be read (a position with an error) is left out.
fn read_round(text: &str) -> Vec<LGame> {
    pgn::index_pgn(text).iter().enumerate().filter_map(|(i, x)| {
        let text = &text[x.start..x.end];
        let game = pgn::parse_game(text).ok()?;
        let k = game_id_of(&game);
        Some(LGame { key: if k.is_empty() { format!("#{}", i + 1) } else { k }, text: text.to_string(), game })
    }).collect()
}

/// Is the round over? Every game must have a result, and at least one must have been played.
fn round_over(games: &[LGame]) -> bool {
    games.iter().any(|g| !g.game.mainline().is_empty()) && games.iter().all(|g| matches!(g.game.header("Result"), Some("1-0" | "0-1" | "1/2-1/2")))
}

/// What a request is for: the tournament behind a link, the check of a round, or the games of the round
#[derive(Clone, Copy, PartialEq)]
enum Ask { Tour, Check, Games }

#[derive(Default)]
pub struct Live {
    pub src: Option<Link>,
    round: String,
    title: String,
    pub games: Vec<LGame>,
    key: String,
    /// the followed game is on the board: its headers and the node of its newest live move
    board: Option<(String, String, String)>,
    last_node: Option<NodeId>,
    fed: Vec<String>,
    input: String,
    status: String,
    status_err: bool,
    job: Option<(online::Job, Ask)>,
    next: Option<Instant>,
    updated: Option<Instant>,
    error: String,
    backoff: u64,
    focus: bool,
    first: bool,
}

impl RsApp {
    fn live_status(&mut self, s: String, err: bool) { self.md.live.status = s; self.md.live.status_err = err; }

    fn live_follow(&mut self, ctx: &Context) {
        let text = self.md.live.input.clone();
        let src = parse_link(&text);
        let msg = |w: &str| match w {
            "player" => t("A player's current game is not followed. Their finished games can be downloaded with Database → Online games."),
            "tv" => t("Lichess TV is not followed. Live analysis follows tournament broadcasts only."),
            "chesscom" => t("Chess.com games are not followed. Finished games can be downloaded with Database → Online games."),
            _ => t("Games in progress are not followed. When the game is over, download it with Database → Online games."),
        };
        match src {
            Some(Link::Blocked(w)) => { self.live_status(msg(w), true); return; }
            None => { self.live_status(t("This is not a Lichess broadcast link."), true); return; }
            _ => {}
        }
        let l = &mut self.md.live;
        l.src = src.clone();
        l.games.clear();
        l.board = None;
        l.last_node = None;
        l.fed.clear();
        l.title.clear();
        l.error.clear();
        l.backoff = 0;
        l.first = true;
        match src.unwrap() {
            Link::Round(id, ch) => { l.round = id; l.key = ch.unwrap_or_default(); self.live_check(ctx); }
            Link::Tour(id) => { l.round.clear(); l.key.clear(); let c = ctx.clone(); l.job = Some((online::Job::start(move || online::live_fetch("tour", &id), move || c.request_repaint()), Ask::Tour)); }
            _ => {}
        }
        self.live_status(t("Connecting…"), false);
    }

    /// Asks for the tournament of the round first, because only official broadcasts are followed
    /// (broadcasts::may_follow).
    fn live_check(&mut self, ctx: &Context) {
        let id = self.md.live.round.clone();
        let c = ctx.clone();
        self.md.live.job = Some((online::Job::start(move || online::live_fetch("info", &id), move || c.request_repaint()), Ask::Check));
    }

    fn live_request(&mut self, ctx: &Context, _again: bool) {
        let id = self.md.live.round.clone();
        if id.is_empty() || self.md.live.job.is_some() { return; }
        let c = ctx.clone();
        self.md.live.job = Some((online::Job::start(move || online::live_fetch("round", &id), move || c.request_repaint()), Ask::Games));
    }

    pub(super) fn live_stop(&mut self) {
        let l = &mut self.md.live;
        l.src = None; l.games.clear(); l.board = None; l.last_node = None; l.key.clear(); l.job = None; l.next = None; l.fed.clear();
        self.live_status(t("Stopped."), false);
    }

    /// Every frame: handles the answers and asks for new moves when it is time.
    pub(super) fn live_tick(&mut self, ctx: &Context) {
        if self.md.live.src.is_none() { return; }
        if let Some((job, ask)) = &self.md.live.job {
            let ask = *ask;
            if let Some(res) = job.try_take() {
                self.md.live.job = None;
                match (res, ask) {
                    (Ok(json), Ask::Tour) => {
                        let v: serde_json::Value = serde_json::from_str(&json).unwrap_or_default();
                        let rounds = v["rounds"].as_array().cloned().unwrap_or_default();
                        if rounds.is_empty() { self.live_status(t("This broadcast has no rounds yet."), true); self.md.live.src = None; return; }
                        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as i64).unwrap_or(0);
                        let r = rounds.iter().find(|x| x["ongoing"].as_bool() == Some(true))
                            .or_else(|| rounds.iter().rev().find(|x| x["startsAt"].as_i64().is_none_or(|s| s <= now))).unwrap_or(&rounds[0]);
                        let id = r["id"].as_str().unwrap_or("").to_string();
                        if !is_id(&id) { self.live_status(t("Unexpected answer from Lichess."), true); self.md.live.src = None; return; }
                        self.md.live.round = id;
                        self.md.live.title = [v["tour"]["name"].as_str().unwrap_or(""), r["name"].as_str().unwrap_or("")].iter().filter(|s| !s.is_empty()).copied().collect::<Vec<_>>().join(" · ");
                        self.live_check(ctx);
                    }
                    (Ok(json), Ask::Check) => {
                        let v: serde_json::Value = serde_json::from_str(&json).unwrap_or_default();
                        if !super::broadcasts::may_follow(&v) {
                            self.live_status(t("This broadcast was set up by a Lichess user and may show online games in progress. Only official tournament broadcasts are followed."), true);
                            self.md.live.src = None;
                            return;
                        }
                        if self.md.live.title.is_empty() { self.md.live.title = [v["tour"]["name"].as_str().unwrap_or(""), v["round"]["name"].as_str().unwrap_or("")].iter().filter(|s| !s.is_empty()).copied().collect::<Vec<_>>().join(" · "); }
                        self.live_request(ctx, false);
                    }
                    (Ok(text), Ask::Games) => self.live_round(text),
                    (Err(e), _) => {
                        let first = self.md.live.first;
                        let l = &mut self.md.live;
                        l.error = e.clone();
                        l.backoff = if e.to_lowercase().contains("too many") { 60 } else { (if l.backoff > 0 { l.backoff } else { self.s.live_interval.max(5) as u64 } * 2).min(60) };
                        self.live_status(crate::i18n::t_err(&e), true);
                        if first && self.md.live.games.is_empty() { self.md.live.src = None; return; }
                        self.md.live.next = Some(Instant::now() + Duration::from_secs(self.md.live.backoff));
                        let status = format!("{} ({})", self.md.live.status, t("connection problem, retrying"));
                        self.live_status(status, true);
                    }
                }
            } else { ctx.request_repaint_after(Duration::from_millis(200)); }
            return;
        }
        if let Some(n) = self.md.live.next { if Instant::now() >= n { self.md.live.next = None; self.live_request(ctx, true); } else { ctx.request_repaint_after(n - Instant::now()); } }
    }

    fn live_round(&mut self, text: String) {
        let games = read_round(&text);
        if games.is_empty() { self.md.live.error = t("No games in this round yet."); self.live_status(t("No games in this round yet."), true); self.md.live.next = Some(Instant::now() + Duration::from_secs(self.s.live_interval.max(5) as u64)); return; }
        self.md.live.games = games;
        if self.md.live.title.is_empty() { self.md.live.title = match self.md.live.games[0].game.header("Event") { Some(e) if e != "?" => e.to_string(), _ => t("Broadcast") }; }
        self.md.live.updated = Some(Instant::now());
        self.md.live.error.clear();
        self.md.live.backoff = 0;
        self.live_status(String::new(), false);
        self.live_merge();
        let first = std::mem::take(&mut self.md.live.first);
        // after the round a correction may still come, but nothing that is worth asking for every few seconds
        let wait = if round_over(&self.md.live.games) { 300 } else { self.s.live_interval.max(5) as u64 };
        self.md.live.next = Some(Instant::now() + Duration::from_secs(wait));
        if first {
            let key = self.md.live.key.clone();
            if !key.is_empty() && self.md.live.games.iter().any(|g| g.key == key) { self.live_open(&key); }
            else if self.md.live.games.len() == 1 { let k = self.md.live.games[0].key.clone(); self.live_open(&k); }
        }
    }

    fn live_on_board(&self) -> bool {
        let Some((w, b, e)) = &self.md.live.board else { return false };
        let get = |k: &str| self.game.header(k).unwrap_or("").to_string();
        if get("White") != *w || get("Black") != *b || get("Event") != *e { return false; }
        let Some(ln) = self.md.live.last_node else { return false };
        if ln >= self.game.nodes.len() { return false; }
        let path: Vec<String> = self.game.path(ln).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        path == self.md.live.fed
    }

    /// The newest live move while the followed game is on the board. Moves that the user plays after it are tries:
    /// the notation shows them as variations below it and never as the next move of the game (as on Lichess).
    pub(super) fn live_tip(&self) -> Option<NodeId> {
        if self.md.live.src.is_none() || !self.live_on_board() { return None; }
        self.md.live.last_node
    }

    /// Where the End key goes: the end of the line, or the newest live move when the board shows an earlier move of
    /// the live game
    pub(super) fn end_node(&self) -> NodeId {
        let cur = self.game.current;
        if let Some(t) = self.live_tip() { if self.game.is_ancestor_or_self(cur, t) { return t; } }
        let mut n = cur;
        while let Some(&c) = self.game.node(n).children.first() { n = c; }
        n
    }

    /// Goes back to the newest live move, so that the board follows the game again.
    pub(super) fn live_jump(&mut self) {
        if let Some(n) = self.live_tip() { self.go_to(n); }
    }

    /// Puts a game of the list on the analysis board and switches the engine on.
    pub(super) fn live_open(&mut self, key: &str) {
        let Some(g) = self.md.live.games.iter().find(|x| x.key == key) else { return };
        let fresh = pgn::parse_game(&g.text).ok().unwrap_or_else(|| g.game.clone());
        if !self.tab_for_open() { return; }
        self.leave_modes();
        self.set_mode_game(fresh);
        self.game.to_end();
        self.md.live.key = key.to_string();
        self.live_mark_board();
        self.view = View::Analysis;
        self.changed(false);
        if !self.engine_on { if let Some(c) = self.ctx.clone() { self.toggle_engine(&c, Some(true)); } }
    }

    fn live_mark_board(&mut self) {
        let get = |k: &str| self.game.header(k).unwrap_or("").to_string();
        self.md.live.board = Some((get("White"), get("Black"), get("Event")));
        let last = self.last_mainline();
        self.md.live.last_node = Some(last);
        self.md.live.fed = self.game.path(last).iter().map(|&n| self.game.node(n).uci.clone()).collect();
    }

    /// Adds the new moves of the followed game to the main line. The user's moves stay as variations, and the board
    /// moves along only if it showed the newest live move. When a live move was taken back, the game is built again.
    fn live_merge(&mut self) {
        if !self.live_on_board() { return; }
        let key = self.md.live.key.clone();
        let Some(src) = self.md.live.games.iter().find(|x| x.key == key) else { return };
        let nw: Vec<(String, String)> = src.game.mainline().iter().map(|&n| (src.game.node(n).uci.clone(), src.game.node(n).clock.clone())).collect();
        let heads: Vec<(String, String)> = ["Result", "WhiteElo", "BlackElo", "Round"].iter().filter_map(|k| src.game.header(k).map(|v| (k.to_string(), v.to_string()))).collect();
        let text = src.text.clone();
        let fed = self.md.live.fed.clone();
        let mut i = 0;
        while i < fed.len() && i < nw.len() && fed[i] == nw[i].0 { i += 1; }
        for (k, v) in &heads { self.game.set_header(k, v); }
        let last = self.md.live.last_node.unwrap();
        if i < fed.len() {
            if let Ok(fresh) = pgn::parse_game(&text) { self.set_mode_game(fresh); self.game.to_end(); self.live_mark_board(); self.changed(false); }
            return;
        }
        if i == nw.len() { if let Some(l) = nw.last() { self.game.node_mut(last).clock = l.1.clone(); } return; }
        let keep = self.game.current;
        let follow = keep == last;
        let mut at = last;
        for (u, clk) in nw.iter().skip(i) {
            let Some(n) = self.game.play_uci(u, at) else { break };
            let sibs = &mut self.game.node_mut(at).children;
            if sibs.first() != Some(&n) { sibs.retain(|&c| c != n); sibs.insert(0, n); }
            self.game.node_mut(n).clock = clk.clone();
            self.deep_release(n);
            at = n;
        }
        self.md.live.last_node = Some(at);
        self.md.live.fed = self.game.path(at).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        self.game.go_to(if follow { at } else { keep });
        self.changed(true);
        // the headers were changed above, and the board must still be recognised as the followed game
        let get = |k: &str| self.game.header(k).unwrap_or("").to_string();
        self.md.live.board = Some((get("White"), get("Black"), get("Event")));
    }

    fn live_ago(&self) -> String {
        let Some(u) = self.md.live.updated else { return String::new() };
        let s = u.elapsed().as_secs();
        if s < 5 { t("just now") } else if s < 60 { tv("{s} s ago", &[("s", &s.to_string())]) } else { tv("{round} min ago", &[("round", &((s as f64 / 60.0).round() as i64).to_string())]) }
    }

    /// The line under the field: how old the games are, or what went wrong. A refused link is said while a round is
    /// followed too.
    fn live_line(&self) -> String {
        let l = &self.md.live;
        if l.src.is_none() || l.status_err || l.games.is_empty() { return l.status.clone(); }
        tn("{n} game · updated {ago}", "{n} games · updated {ago}", l.games.len() as i64, &[("ago", &self.live_ago())])
    }

    pub(super) fn live_select_opts(&self) -> (Vec<(String, String)>, String) {
        let short = |n: Option<&str>| match n { Some(v) if v != "?" => v.split(',').next().unwrap_or("").to_string(), _ => "?".into() };
        (self.md.live.games.iter().map(|g| (g.key.clone(), format!("{} – {}", short(g.game.header("White")), short(g.game.header("Black"))))).collect(), self.md.live.key.clone())
    }
    pub(super) fn live_pick(&mut self, key: &str) { let k = key.to_string(); self.live_open(&k); }

    /// The Live tab
    pub(super) fn live_view(&mut self, ui: &mut egui::Ui, body: Rect) {
        let pal = self.pal;
        let ctx = ui.ctx().clone();
        let w = 820.0f32.min(body.width());
        let x0 = body.left() + ((body.width() - w) / 2.0).max(0.0) + 24.0;
        let cw = w - 48.0;
        let p = ui.painter().clone();
        let mut y = body.top() + 28.0;
        gfx::text_in_line(&p, x0, y, 26.4, &t("Live analysis"), gfx::font(22.0, 700), pal.text);
        y += 26.4 + 14.0;
        let intro = t("Pick a tournament broadcast from the list or paste its Lichess link. The games of the round are listed and their moves come in as they are played; you can step through a game and try your own lines meanwhile.");
        let g = gfx::galley_lines(&p, &intro, gfx::font(14.0, 400), pal.muted, cw.min(680.0), 21.7);
        let gh = g.rows.len() as f32 * 21.7;
        gfx::paint_lines(&p, x0, y, 21.7, 14.0, g, pal.muted);
        y += gh + 14.0;
        let mut svg = std::mem::take(&mut self.svg);
        let mut act: Option<String> = None;
        {
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            // the field for the link
            let fr = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(cw, 38.0 + 24.0 + 2.0));
            gfx::shadow(&p, fr, 8.0, pal.shadow_a * 0.5);
            gfx::box_rect(&p, fr, 8.0, pal.panel, pal.line_soft);
            let active = self.md.live.src.is_some();
            let fl = t("Follow");
            let sl = t("Stop");
            let fw = form::btn_width(&p, &fl, BtnKind::Primary, Some("live")) + 8.0;
            let sw = if active { form::btn_width(&p, &sl, BtnKind::Normal, Some("stop")) + 8.0 } else { 0.0 };
            let ir = Rect::from_min_max(Pos2::new(fr.left() + 13.0, fr.top() + 13.0), Pos2::new(fr.right() - 13.0 - fw - 8.0 - if active { sw + 8.0 } else { 0.0 }, fr.top() + 13.0 + 38.0));
            let first = !self.md.live.focus;
            self.md.live.focus = true;
            let mut inp = self.md.live.input.clone();
            let enter = form::text_field(&mut kit, &p, ir, "live-input", &mut inp, &t("Lichess broadcast link (tournament or round)"), 300, first && !active);
            self.md.live.input = inp;
            let (r, _) = form::btn(&mut kit, &p, Pos2::new(ir.right() + 8.0, ir.top()), 38.0, "live-follow", &fl, BtnKind::Primary, true, Some("live"));
            if r.clicked() || enter { act = Some("follow".into()); }
            if active { let (r, _) = form::btn(&mut kit, &p, Pos2::new(ir.right() + 8.0 + fw + 8.0, ir.top()), 38.0, "live-stop", &sl, BtnKind::Normal, true, Some("stop")); if r.clicked() { act = Some("stop".into()); } }
            y = fr.bottom() + 12.0;
            let hint = t("Online games in progress are not followed, so rsBase cannot give engine help during a game. Download a finished game with Database → Online games. Only the broadcast id is sent to Lichess.");
            let hg = gfx::galley_lines(&p, &hint, gfx::font(12.0, 400), pal.faint, cw.min(680.0), 18.6);
            let hh = hg.rows.len() as f32 * 18.6;
            gfx::paint_lines(&p, x0, y, 18.6, 12.0, hg, pal.faint);
            y += hh + 14.0;
            let status = self.live_line();
            if !status.is_empty() { y += form::small_para(&p, &pal, x0, y, cw, &status, Some(if self.md.live.status_err { pal.blunder } else { pal.muted })) + 14.0; }
            if active && !self.md.live.title.is_empty() {
                gfx::text_in_line(&p, x0, y + 6.0, 19.5, &self.md.live.title, gfx::font(15.0, 600), pal.text);
                let mut bx = x0 + cw;
                if round_over(&self.md.live.games) {
                    let bl = t("Analyze the round…");
                    let bw = form::btn_width(&p, &bl, BtnKind::Normal, None);
                    bx -= bw;
                    let (r, _) = form::btn(&mut kit, &p, Pos2::new(bx, y + 2.0), 28.0, "live-analyze", &bl, BtnKind::Normal, true, None);
                    if r.on_hover_text(t("Every game of this round is over: open them as a database and analyze them all")).clicked() { act = Some("analyze".into()); }
                    bx -= 8.0;
                }
                if self.md.live.board.is_some() {
                    let bl = t("Back to the board");
                    let bw = form::btn_width(&p, &bl, BtnKind::Ghost, None);
                    if form::btn(&mut kit, &p, Pos2::new(bx - bw, y + 2.0), 28.0, "live-back", &bl, BtnKind::Ghost, true, None).0.clicked() { act = Some("back".into()); }
                }
                y += 6.0 + 28.0 + 14.0;
            }
            if !active {
                let area = Rect::from_min_max(Pos2::new(x0, y + 6.0), Pos2::new(x0 + cw, body.bottom()));
                if let Some(id) = self.broadcasts_list(&mut kit, area) { act = Some(format!("round:{id}")); }
            }
            // the games as cards, in as many columns of at least 250px as fit
            let cols = (((cw + 10.0) / 260.0).floor() as usize).max(1);
            let card_w = (cw - 10.0 * (cols as f32 - 1.0)) / cols as f32;
            let card_h = 13.0 + 20.0 + 5.0 + 20.0 + 5.0 + 2.0 + 17.4 + 13.0;
            let on_board = self.live_on_board();
            let list_top = y;
            let clip = Rect::from_min_max(Pos2::new(body.left(), list_top), body.max);
            let rows = self.md.live.games.len().div_ceil(cols);
            let total = rows as f32 * (card_h + 10.0) + 48.0;
            let over = (total - clip.height()).max(0.0);
            let sid = egui::Id::new("live-scroll");
            let mut scroll: f32 = kit.ui.ctx().data(|d| d.get_temp(sid)).unwrap_or(0.0);
            if kit.ui.rect_contains_pointer(clip) { scroll = (scroll - kit.ui.ctx().input(|i| i.smooth_scroll_delta.y)).clamp(0.0, over); }
            kit.ui.ctx().data_mut(|d| d.insert_temp(sid, scroll));
            let pc = p.with_clip_rect(clip);
            for (i, lg) in self.md.live.games.iter().enumerate() {
                let (c, r) = (i % cols, i / cols);
                let cr = Rect::from_min_size(Pos2::new(x0 + c as f32 * (card_w + 10.0), list_top + r as f32 * (card_h + 10.0) - scroll), Vec2::new(card_w, card_h));
                if !clip.intersects(cr) { continue; }
                let resp = kit.ui.interact(cr.intersect(clip), egui::Id::new(("live-card", i)), egui::Sense::click()); crate::a11y::named(&resp);
                if resp.hovered() { kit.ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
                let cur = lg.key == self.md.live.key && on_board;
                gfx::box_rect(&pc, cr, 6.0, if cur { pal.accent_soft } else if resp.hovered() { pal.panel2 } else { pal.panel }, if cur { pal.accent_line } else if resp.hovered() { pal.line } else { pal.line_soft });
                let hd = &lg.game;
                let elo = |k: &str| hd.header(k).filter(|v| *v != "?" && !v.is_empty()).unwrap_or("").to_string();
                for (k, (side, name_k, elo_k)) in [(Side::W, "White", "WhiteElo"), (Side::B, "Black", "BlackElo")].iter().enumerate() {
                    let ry = cr.top() + 13.0 + k as f32 * 25.0;
                    let dc = Pos2::new(cr.left() + 15.0 + 4.5, ry + 10.0);
                    pc.circle_filled(dc, 4.5, if *side == Side::W { theme::rgb(0xf2, 0xf2, 0xef) } else { theme::rgb(0x26, 0x2b, 0x30) });
                    pc.circle_stroke(dc, 4.5, egui::Stroke::new(1.0, pal.faint));
                    let e = elo(elo_k);
                    let ew = if e.is_empty() { 0.0 } else { gfx::text_width(&p, &e, gfx::font(12.5, 400)) + 8.0 };
                    let nm = gfx::ellipsize(&p, hd.header(name_k).unwrap_or("?"), &gfx::font(13.5, 600), card_w - 30.0 - 17.0 - ew);
                    gfx::text_in_line(&pc, cr.left() + 15.0 + 9.0 + 8.0, ry, 20.0, &nm, gfx::font(13.5, 600), pal.text);
                    if !e.is_empty() { gfx::text_in_line(&pc, cr.right() - 15.0 - ew + 8.0, ry, 20.0, &e, gfx::font(12.5, 400), pal.muted); }
                }
                let ml = hd.mainline();
                let res = hd.header("Result").unwrap_or("*");
                let move_txt = ml.last().map(|&n| { let pp = &hd.node(hd.node(n).parent.unwrap()).pos; format!("{}{}{}", pp.fullmove, if pp.turn == Side::W { "." } else { "…" }, local_san(&hd.node(n).san)) }).unwrap_or_else(|| t("not started"));
                let sy = cr.top() + 13.0 + 50.0 + 2.0;
                let (rt, rc) = if res != "*" && !res.is_empty() { (res.replace("1/2-1/2", "½-½"), pal.text) } else { (t("playing"), theme::rgb(0xd9, 0x53, 0x4a)) };
                let rr = gfx::text_in_line(&pc, cr.left() + 15.0, sy, 17.4, &rt, gfx::font(12.0, 700), rc);
                gfx::text_in_line(&pc, rr.right() + 8.0, sy, 17.4, &move_txt, gfx::font(12.0, 400), pal.muted);
                if resp.clicked() { act = Some(format!("open:{}", lg.key)); }
            }
        }
        self.svg = svg;
        match act.as_deref() {
            Some("follow") => self.live_follow(&ctx),
            Some(k) if k.starts_with("round:") => { self.md.live.input = format!("https://lichess.org/broadcast/-/-/{}", &k[6..]); self.live_follow(&ctx); }
            Some("stop") => self.live_stop(),
            Some("back") => self.view = View::Analysis,
            Some("analyze") => self.live_analyze_round(&ctx),
            Some(k) if k.starts_with("open:") => { let key = k[5..].to_string(); self.live_open(&key); }
            _ => {}
        }
    }

    /// Opens the games of a finished round as a database and then the dialog "Analyze games".
    fn live_analyze_round(&mut self, ctx: &Context) {
        if !round_over(&self.md.live.games) { return; }
        if self.long_job() { self.show_toast(&t("An analysis is already running"), false); return; }
        let text: String = self.md.live.games.iter().filter(|g| !g.game.mainline().is_empty()).map(|g| g.text.trim()).collect::<Vec<_>>().join("\n\n") + "\n";
        let label = format!("{}.pgn", self.md.live.title);
        self.live_stop();
        self.jobs.round_ask = 1;
        self.view = View::Database;
        self.db_open_list(ctx, label, text, true);
    }

    /// The bar in the side panel while the followed game is on the board. Returns its height with the margin.
    pub(super) fn live_bar(&mut self, kit: &mut Kit, inner: Rect, top: f32) -> f32 {
        if self.md.live.src.is_none() || !self.live_on_board() { return top; }
        let pal = *kit.pal;
        let p = kit.painter();
        let r = Rect::from_min_size(Pos2::new(inner.left() + 14.0, top), Vec2::new(inner.width() - 28.0, 34.0));
        gfx::box_rect(&p, r, 4.0, pal.well, pal.line_soft);
        let res = self.game.header("Result").unwrap_or("*").to_string();
        let done = !res.is_empty() && res != "*";
        let err = !self.md.live.error.is_empty();
        let mut x = r.left() + 11.0;
        let cy = r.center().y;
        let dc = if done { pal.faint } else if err { pal.mistake } else { theme::rgb(0xd9, 0x53, 0x4a) };
        if !done && !err { p.circle_filled(Pos2::new(x + 4.0, cy), 7.0, theme::rgba(217, 83, 74, 0.22)); }
        p.circle_filled(Pos2::new(x + 4.0, cy), 4.0, dc);
        x += 8.0 + 8.0;
        let word = if done { res.replace("1/2-1/2", "½-½") } else { t("Live") };
        let wr = gfx::text_vcenter(&p, x, r.top(), r.height(), &word, gfx::font(12.5, 700), pal.text);
        x = wr.right() + 8.0;
        let meta = if err { t("connection problem, retrying") } else { tv("updated {ago}", &[("ago", &self.live_ago())]) };
        let mr = gfx::text_vcenter(&p, x, r.top(), r.height(), &meta, gfx::font(12.0, 400), pal.muted);
        x = mr.right() + 8.0;
        let lc = |c: Side| { let ml = self.game.mainline(); ml.iter().rev().find(|&&n| self.game.node(self.game.node(n).parent.unwrap()).pos.turn == c && !self.game.node(n).clock.is_empty()).map(|&n| super::modes::clock_text(&self.game.node(n).clock)).unwrap_or_default() };
        let (wc, bc) = (lc(Side::W), lc(Side::B));
        // at the right: choose a game, go to the list, stop
        let bx = r.right() - 6.0 - 24.0 * 2.0 - 2.0;
        if !wc.is_empty() || !bc.is_empty() {
            let s = format!("{} · {}", if wc.is_empty() { "–".into() } else { wc }, if bc.is_empty() { "–".into() } else { bc });
            // without room for the list of games beside them, the clocks are left out (they are in the notation too)
            let room = bx - 8.0 - x - if self.md.live.games.len() > 1 { 120.0 } else { 0.0 };
            if gfx::text_width(&p, &s, gfx::font(12.0, 400)) + 8.0 <= room {
                let cr = gfx::text_vcenter(&p, x, r.top(), r.height(), &s, gfx::font(12.0, 400), pal.muted);
                kit.ui.interact(cr, kit.ui.id().with("live-clk"), egui::Sense::hover()).on_hover_text(t("Clocks: White · Black"));
                x = cr.right() + 8.0;
            }
        }
        if kit.icon_button(Rect::from_min_size(Pos2::new(bx, cy - 12.0), Vec2::splat(24.0)), "live-all", "live", 14.0, pal.faint, 4.0, &t("All games of the round"), true).clicked() { self.view = View::Live; }
        if kit.icon_button(Rect::from_min_size(Pos2::new(bx + 26.0, cy - 12.0), Vec2::splat(24.0)), "live-x", "close", 14.0, pal.faint, 4.0, &t("Stop following"), true).clicked() { self.live_stop(); }
        if self.md.live.games.len() > 1 {
            let (opts, cur) = self.live_select_opts();
            let label = opts.iter().find(|o| o.0 == cur).map(|o| o.1.clone()).unwrap_or_default();
            let sw = 150.0f32.min(bx - 8.0 - x - 10.0).max(60.0);
            let sr = Rect::from_min_size(Pos2::new(bx - 8.0 - sw, cy - 13.0), Vec2::new(sw, 26.0));
            let open = self.md.open_sel.map(|s| s.0) == Some("live-pick");
            if form::select(kit, &p, sr, "live-pick", &label, open, true).clicked() { self.md.open_sel = if open { None } else { Some(("live-pick", sr)) }; } else if open { self.md.open_sel = Some(("live-pick", sr)); }
        }
        r.bottom() + 8.0
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn links() {
        assert_eq!(parse_link("https://lichess.org/broadcast/wcc-2024/round-1/53776lFR"), Some(Link::Round("53776lFR".into(), None)));
        assert_eq!(parse_link("lichess.org/broadcast/wcc/round-1/53776lFR/AbCdEfGh"), Some(Link::Round("53776lFR".into(), Some("AbCdEfGh".into()))));
        assert_eq!(parse_link("https://lichess.org/broadcast/-/-/53776lFR"), Some(Link::Round("53776lFR".into(), None)));
        assert_eq!(parse_link("https://lichess.org/broadcast/tata-steel/AbCd1234"), Some(Link::Tour("AbCd1234".into())));
        assert_eq!(parse_link("https://lichess.org/q7ZvsdUF"), Some(Link::Blocked("game")));
        assert_eq!(parse_link("q7ZvsdUF"), Some(Link::Blocked("game")));
        assert_eq!(parse_link("https://lichess.org/@/DrNykterstein"), Some(Link::Blocked("player")));
        assert_eq!(parse_link("https://lichess.org/tv"), Some(Link::Blocked("tv")));
        assert_eq!(parse_link("https://www.chess.com/game/live/123"), Some(Link::Blocked("chesscom")));
        assert_eq!(parse_link("https://example.com/x"), None);
        assert_eq!(parse_link("https://lichess.org/training"), None);
        let g = pgn::parse_game("[Event \"x\"]\n[GameURL \"https://lichess.org/broadcast/a/b/53776lFR/AbCdEfGh\"]\n\n1. e4 *").unwrap();
        assert_eq!(game_id_of(&g), "AbCdEfGh");
    }

    #[test]
    fn a_refused_link_is_said_while_a_round_is_followed() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.md.live.src = Some(Link::Round("53776lFR".into(), None));
        a.live_round("[Event \"x\"]\n[White \"A\"]\n\n1. e4 *\n\n[Event \"x\"]\n[White \"B\"]\n\n1. d4 *\n".into());
        let games = a.live_line();
        assert!(games.contains('2'), "{games}");
        a.md.live.input = "https://lichess.org/q7ZvsdUF".into();
        a.live_follow(&Context::default());
        assert_ne!(a.live_line(), games);
        assert!(a.md.live.games.len() == 2 && a.md.live.src.is_some());
        drop(a);
    }

    #[test]
    fn a_live_move_that_deep_analysis_shows_already_stays() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let round = |moves: &str| format!("[Event \"x\"]\n[White \"A\"]\n[Black \"B\"]\n\n{moves} *\n");
        a.md.live.src = Some(Link::Round("53776lFR".into(), None));
        a.md.live.first = true;
        a.live_round(round("1. e4"));
        a.deep_for_test();
        let report = |a: &mut RsApp, eval: i32| for l in ["begin depth 9 size 2".to_string(), "node 0 -1 - 9 score cp 20".into(), format!("node 1 0 e7e5 8 score cp {eval}"), "end".into()] { a.deep_line(&format!("deep {l}")); };
        report(&mut a, 20);
        a.live_round(round("1. e4 e5"));
        for eval in [30, 40] { report(&mut a, eval); }
        let main = |a: &RsApp| a.game.mainline().iter().map(|&n| a.game.node(n).uci.clone()).collect::<Vec<_>>();
        a.live_round(round("1. e4 e5 2. Nf3"));
        assert_eq!(main(&a), ["e2e4", "e7e5", "g1f3"]);
        assert!(a.game.mainline().iter().all(|&n| a.game.node(n).comment.is_empty()));
    }

    #[test]
    fn a_live_move_taken_back_closes_the_comment_on_it() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let round = |moves: &str| format!("[Event \"x\"]\n[White \"A\"]\n\n{moves} *\n");
        a.md.live.src = Some(Link::Round("53776lFR".into(), None));
        a.md.live.first = true;
        a.live_round(round("1. e4 e5 2. Nf3"));
        let n = a.game.current;
        a.edit_comment(n, false);
        a.live_round(round("1. e4 c5"));
        assert_eq!(a.game.mainline().len(), 2);
        crate::app::tabs::tests::draw(vec![], (1000.0, 700.0), |ui| { let r = ui.max_rect(); a.comment_modal(ui, r) });
        assert!(!a.ed.busy());
    }

    #[test]
    fn a_game_that_cannot_be_read_does_not_move_the_others() {
        let g = |n: &str, fen: &str, mv: &str| format!("[Event \"x\"]\n[White \"{n}\"]\n{fen}\n{mv} *\n\n");
        let text = g("A", "[SetUp \"1\"]\n[FEN \"9/8 w - -\"]\n", "1. e4") + &g("B", "", "1. d4") + &g("C", "", "1. c4");
        let v = super::read_round(&text);
        assert_eq!(v.len(), 2);
        for x in &v { assert_eq!(pgn::parse_game(&x.text).unwrap().header("White"), x.game.header("White")); }
    }

    #[test]
    fn a_round_is_over_when_every_game_has_a_result() {
        let game = |res: &str, mv: &str| LGame { key: String::new(), text: String::new(), game: pgn::parse_game(&format!("[Event \"x\"]\n[Result \"{res}\"]\n\n{mv} {res}")).unwrap() };
        assert!(round_over(&[game("1-0", "1. e4"), game("1/2-1/2", "1. d4")]));
        assert!(round_over(&[game("1-0", "1. e4"), game("0-1", "")]), "a forfeit does not hold the round open");
        assert!(!round_over(&[game("1-0", "1. e4"), game("*", "1. d4")]));
        assert!(!round_over(&[game("1-0", "")]));
        assert!(!round_over(&[]));
    }
}

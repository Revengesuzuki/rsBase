// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Repertoire → "Scan a database": the C++ core (rsdb "repscan") follows every game of a database as long as it stays
//! in the repertoire for one colour, and reports where the opponents leave it. Kind 1 is a move for which nothing is
//! prepared, kind 2 a prepared move without an answer to it, kind 3 a move after the end of a line. The core also says
//! how often each one is met by somebody who plays the repertoire, and the dialog lists those that come up at least once
//! in as many games as the user chose as the goal. The titled players' games are scanned unless the user
//! chooses the open database (with its filter) or the downloaded amateur games in the dialog. A click on a line shows
//! it on the board, where ⋯ → Repertoire adds the answer.
//!
//! The user's own games are a further source of the same dialog. They are compared in repmine.rs, which also finds the
//! moves with which the user left the repertoire (kind 0).

use egui::{Pos2, Rect, Vec2};

use super::{form, RsApp};
use crate::wheel::DialogScroll as _;
use crate::chess::game::Game;
use crate::chess::position::{Color as Side, Position};
use crate::gfx;
use crate::i18n::{format_int, local_san, t, tn, tv};
use crate::rsdb::Rsdb;
use crate::widgets::Kit;

/// Where the games come from
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub enum From { Open, #[default] Gm, Am, Mine }

#[derive(Clone, Debug, Default)]
pub struct Hole {
    /// 0 only in the user's own games: the user played another move than the prepared ones
    pub kind: u8,
    pub line: Vec<String>,
    pub mv: String,
    pub games: u64,
    pub score2: u64,
    pub known: u64,
    /// how often it is met: games in a million
    pub reach: u64,
    /// what the side of the repertoire played next (UCI, games): after the opponent's move (kind 1), or as answers to
    /// the prepared move (kind 2)
    pub answers: Vec<(String, u64)>,
    /// in the user's own games: the key of the position, the moves prepared in it and the date of the last game
    /// ("2026-12-01")
    pub key: String,
    pub prepared: Vec<String>,
    pub last: String,
}

#[derive(Clone, Debug)]
pub struct RepScan {
    pub color: Side,
    pub source: String,
    pub from: From,
    pub games: u64,
    pub entered: u64,
    #[allow(dead_code)] // sent by the core, but the screen shows only the number of games that entered the repertoire
    pub avg10: u64,
    #[allow(dead_code)]
    pub hole_games: u64,
    pub holes: Vec<Hole>,
    /// of the user's own games: those that the user left by another move, and those that stayed in the repertoire
    pub own: u64,
    pub kept: u64,
}

/// The titled players' and the amateur games have a core of their own: wait until their file is open, then send the
/// request. The user's own games are compared in a thread.
pub enum RepScanJob { Wait(From, Side), Sent(From, u64, Side), Mine(std::sync::mpsc::Receiver<RepScan>) }

/// The goals to choose from: ready for every move that comes up at least once in so many games
pub const GOALS: [u64; 6] = [25, 50, 100, 200, 500, 1000];
/// Positions in one practice of the moves that the user played differently
const PRACTISE: usize = 20;
const GOAL_KEY: &str = "rs.repGoal";
/// The core sends everything down to the last goal, so that another choice needs no new scan
pub const LIMIT: usize = 2000;
/// The arguments of the request to the core
pub fn scan_args(c: Side) -> [String; 3] { [if c == Side::W { "w" } else { "b" }.to_string(), LIMIT.to_string(), GOALS[GOALS.len() - 1].to_string()] }

/// The repertoire of one colour in the form that the core reads: "<FEN>\t<uci> <uci>..." for each position
pub fn rep_text(rep: &super::repertoire::Repertoire, c: Side) -> String {
    let book = if c == Side::W { &rep.w } else { &rep.b };
    let mut s = String::new();
    for e in book.values() {
        s.push_str(&e.fen);
        s.push('\t');
        s.push_str(&e.moves.iter().map(|m| m.uci.as_str()).collect::<Vec<_>>().join(" "));
        s.push('\n');
    }
    s
}

/// Sends a text with putchunk and ignores the replies. Each piece has at most about 3800 bytes when encoded.
pub fn send_chunks(be: &mut Rsdb, text: &str) -> bool {
    let chars: Vec<char> = text.chars().collect();
    let mut i = 0;
    while i < chars.len() {
        let mut n = 1200.min(chars.len() - i);
        loop {
            let chunk: String = chars[i..i + n].iter().collect();
            if n <= 1 || crate::rsdb::enc(&chunk).len() <= 3800 { break; }
            n /= 2;
        }
        let chunk: String = chars[i..i + n].iter().collect();
        match be.request("putchunk", &[&chunk]) { Some(id) => be.forget(id), None => return false }
        i += n;
    }
    true
}

pub fn parse_scan(color: Side, source: String, r: &crate::rsdb::Reply) -> RepScan {
    let num = |s: Option<&String>| s.and_then(|x| x.parse::<u64>().ok()).unwrap_or(0);
    let entered = num(r.info.get(1));
    let holes = r.rows.iter().filter(|f| f.len() >= 8 && f[0] == "hole").map(|f| Hole {
        kind: f[1].parse().unwrap_or(1),
        line: f[3].split(' ').filter(|x| !x.is_empty()).map(String::from).collect(),
        mv: f[4].clone(),
        games: num(f.get(5)),
        score2: num(f.get(6)),
        known: num(f.get(7)),
        // an engine from before 1.1 does not send it: then the share of the games
        reach: f.get(9).map(|x| num(Some(x))).unwrap_or_else(|| num(f.get(5)) * 1_000_000 / entered.max(1)),
        answers: f.get(8).map(|a| a.split(',').filter_map(|x| { let (m, n) = x.split_once(':')?; Some((m.to_string(), n.parse().ok()?)) }).collect()).unwrap_or_default(),
        ..Default::default()
    }).collect();
    RepScan { color, source, from: From::Gm, games: num(r.info.first()), entered, avg10: num(r.info.get(2)), hole_games: num(r.info.get(3)), holes, own: 0, kept: 0 }
}

impl RepScan {
    /// The gaps that come up at least once in `goal` games, most often first. Among many games, a gap that only one or
    /// two of them show says nothing about how often it comes up.
    pub fn gaps(&self, goal: u64) -> Vec<&Hole> {
        let least = if self.entered >= 1000 { 3 } else { 1 };
        self.holes.iter().filter(|h| h.reach * goal >= 999_999 && h.games >= least).collect()
    }
}

/// "once in 37 games"
pub(super) fn how_often(reach: u64) -> String {
    let n = (1_000_000 + reach / 2) / reach.max(1);
    if n < 2 { t("in almost every game") } else { tn("once in {n} game", "once in {n} games", n as i64, &[]) }
}

/// The SAN of UCI moves from the start position, with numbers ("1.e4 e5 2.Nf3") and the piece letters of the
/// interface language
pub fn san_line(moves: &[String]) -> Vec<String> {
    let mut pos = Position::start();
    let mut out = vec![];
    for (i, u) in moves.iter().enumerate() {
        let Some(m) = pos.move_from_uci(u) else { break };
        let san = local_san(&pos.to_san(&m));
        let n = i / 2 + 1;
        out.push(if i % 2 == 0 { format!("{n}.{san}") } else if i == 0 { format!("{n}...{san}") } else { san });
        pos = pos.apply(&m);
    }
    out
}

/// The SAN of a move after a line, with its number ("3.Nxe5", "5...g6")
pub fn san_after(line: &[String], mv: &str) -> String {
    let mut pos = Position::start();
    for u in line { match pos.move_from_uci(u) { Some(m) => pos = pos.apply(&m), None => return mv.to_string() } }
    let Some(m) = pos.move_from_uci(mv) else { return mv.to_string() };
    let n = line.len() / 2 + 1;
    let san = local_san(&pos.to_san(&m));
    if line.len() % 2 == 0 { format!("{n}.{san}") } else { format!("{n}...{san}") }
}

impl RsApp {
    /// The button "Scan a database" of the Repertoire view. Uses the games that were chosen in the dialog the last
    /// time, or the titled players' games.
    pub(super) fn start_repscan(&mut self, ctx: &egui::Context, c: Side) {
        let from = self.db.rs_from;
        self.run_repscan(ctx, c, from);
    }

    /// Is a database open that can be scanned?
    fn repscan_open_ok(&self) -> bool { self.db.total > 0 && self.db.be.ready() }

    /// "games of “name”" for the open database, with the number of games when a filter is on
    fn repscan_open_name(&self) -> String {
        let n = self.db.title_text().to_string();
        let n = if n.is_empty() { t("Open database") } else { n };
        if self.db.view < self.db.total { format!("{n}{}", t(" (the filtered list)")) } else { n }
    }

    fn repscan_name(&mut self, from: From) -> String {
        match from { From::Open => self.repscan_open_name(), From::Gm => t("Titled players' games"), From::Am => self.am_title(), From::Mine => t("My games") }
    }

    pub(super) fn run_repscan(&mut self, ctx: &egui::Context, c: Side, from: From) {
        if self.db.rs_job.is_some() || self.db.wait.is_some() { return; }
        let text = rep_text(self.rep(), c);
        if text.is_empty() { return; }
        // a source that is gone since the last time
        let from = match from { From::Open if !self.repscan_open_ok() => From::Gm, From::Am if self.am_have().is_none() => From::Gm, x => x };
        let name = self.repscan_name(from);
        if from == From::Mine {
            self.db.wait = Some((t("My games against my repertoire"), t("Reading the games…")));
            self.db.rs_job = Some(RepScanJob::Mine(self.repmine_start(ctx, c)));
            return;
        }
        self.db.rs_from = from;
        let wait = Some((t("Repertoire scan"), tv("Reading the games of “{name}”…", &[("name", &name)])));
        if from == From::Open {
            self.db.wait = wait;
            if !(send_chunks(&mut self.db.be, &text) && self.db_repscan_request(c, name)) {
                self.db.wait = None;
                self.show_toast(&t("The database core closed; reopen the database"), true);
            }
            return;
        }
        if from == From::Am { self.am_start(ctx); } else {
            self.gm_start_pub(ctx);
            if self.tree.gm_failed() && self.repscan_open_ok() { return self.run_repscan(ctx, c, From::Open); }
        }
        if let Some(e) = self.repscan_core_error(from) { self.show_toast(&e, true); return; }
        self.db.wait = wait;
        self.db.rs_job = Some(RepScanJob::Wait(from, c));
    }

    fn repscan_core(&mut self, from: From) -> &mut Rsdb { if from == From::Am { &mut self.tree.am.be } else { &mut self.tree.gm } }

    /// Why the games of a source with a core of its own cannot be read
    fn repscan_core_error(&self, from: From) -> Option<String> {
        if from == From::Am { Some(self.tree.am.error.clone()).filter(|e| !e.is_empty()) }
        else { self.tree.gm_failed().then(|| t("Open a database first (the titled players' games could not be loaded).")) }
    }

    pub(super) fn repscan_cancel(&mut self) {
        match self.db.rs_job.take() {
            Some(RepScanJob::Sent(from, id, _)) => self.repscan_core(from).cancel(id),
            Some(RepScanJob::Wait(..)) | None => {}
            mine => self.db.rs_job = mine,
        }
    }

    pub(super) fn repscan_pump(&mut self, ctx: &egui::Context) {
        self.rep_import_pump();
        let Some(job) = self.db.rs_job.take() else { return };
        match job {
            RepScanJob::Wait(from, c) => {
                self.source_start(ctx, from == From::Am);
                if let Some(e) = self.repscan_core_error(from) { self.db.wait = None; self.show_toast(&e, true); return; }
                if !(if from == From::Am { self.tree.am.ready } else { self.tree.gm_is_open() }) { self.db.rs_job = Some(job); return; }
                let text = rep_text(self.rep(), c);
                let args = scan_args(c);
                let core = self.repscan_core(from);
                let id = if send_chunks(core, &text) { core.request("repscan", &[&args[0], &args[1], &args[2]]) } else { None };
                match id { Some(id) => self.db.rs_job = Some(RepScanJob::Sent(from, id, c)), None => self.db.wait = None }
            }
            RepScanJob::Sent(from, id, c) => match self.repscan_core(from).take(id) {
                Some(r) => { let name = self.repscan_name(from); self.repscan_answer(from, c, name, r); }
                None => self.db.rs_job = Some(job),
            },
            RepScanJob::Mine(ref rx) => match rx.try_recv() {
                Ok(d) => {
                    self.db.wait = None;
                    // the user's own moves come first, if there are any
                    self.db.rs_mine_opp = !d.holes.is_empty() && d.holes.iter().all(|h| h.kind != 0);
                    self.db.repscan = Some(d);
                }
                Err(std::sync::mpsc::TryRecvError::Empty) => self.db.rs_job = Some(job),
                Err(_) => { self.db.wait = None; self.show_toast(&t("Could not read the PGN"), true); }
            },
        }
    }

    pub(super) fn repscan_answer(&mut self, from: From, c: Side, source: String, r: Result<crate::rsdb::Reply, String>) {
        self.db.wait = None;
        match r {
            Ok(r) => { let mut d = parse_scan(c, source, &r); d.from = from; self.db.repscan = Some(d); }
            Err(e) => self.show_toast(&tv("Could not build the report: {message}", &[("message", &e)]), true),
        }
    }

    fn repscan_open(&mut self, h: &Hole, c: Side) {
        let mut g = Game::default();
        let mut at = g.root;
        let mut moves = h.line.clone();
        if h.kind != 2 { moves.push(h.mv.clone()); }
        for u in &moves { match g.play_uci(u, at) { Some(c) => at = c, None => break } }
        if !self.tab_for_open() { return; }
        self.db.repscan = None;
        self.leave_modes();
        self.set_mode_game(g);
        self.game.go_to(at);
        self.changed_pub();
        self.flipped = c == Side::B;
        self.view = super::View::Analysis;
    }

    pub(super) fn repscan_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(d) = self.db.repscan.clone() else { return };
        let goal = self.store.get(GOAL_KEY).and_then(|x| x.parse::<u64>().ok()).filter(|g| GOALS.contains(g)).unwrap_or(100);
        let mine = d.from == From::Mine;
        let own: Vec<&Hole> = d.holes.iter().filter(|h| h.kind == 0).collect();
        let opp: Vec<&Hole> = d.holes.iter().filter(|h| h.kind != 0).collect();
        let tabs = [tv("You played another move ({count})", &[("count", &format_int(own.len() as i64))]), tv("No answer prepared ({count})", &[("count", &format_int(opp.len() as i64))])];
        // the positions to practise, those that came up most often first
        let practise: Vec<String> = own.iter().map(|h| &h.key).fold(vec![], |mut v: Vec<String>, k| { if v.len() < PRACTISE && !v.contains(k) { v.push(k.clone()); } v });
        let show_opp = self.db.rs_mine_opp;
        let gaps = if !mine { d.gaps(goal) } else if show_opp { opp } else { own };
        let pal = self.pal;
        let w = 660.0f32.min(full.width() - 40.0);
        let inner = w - 42.0;
        let p0 = ui.painter().clone();
        let white = d.color == Side::W;
        // one line that says what the dialog is for, before the numbers
        let ilh = 12.5 * 1.45;
        let intro = if mine { t("Where your own games left this repertoire: the positions in which you played another move than the one you prepared, and the opponent moves you have no answer to. Most frequent first.") }
            else if white { t("Games that start with your White repertoire, and the opponent moves in them you have not prepared for, most frequent first.") }
            else { t("Games that start with your Black repertoire, and the opponent moves in them you have not prepared for, most frequent first.") };
        let ig = gfx::galley_lines(&p0, &intro, gfx::font(12.5, 400), pal.muted, inner, ilh);
        let slh = 13.5 * 1.45;
        let mut summary = if mine && d.games == 0 {
            let who = if white { t("No games found that you played with White.") } else { t("No games found that you played with Black.") };
            format!("{who} {}", t("rsBase looks through your Lichess and Chess.com accounts in the list of databases, through My analysed games and through the open PGN file. For the last two, enter your player names in Settings → Training."))
        } else if mine {
            let n = if white { tn("{n} game of yours with White.", "{n} games of yours with White.", d.games as i64, &[]) } else { tn("{n} game of yours with Black.", "{n} games of yours with Black.", d.games as i64, &[]) };
            if d.holes.is_empty() { format!("{n} {}", t("None of them left the repertoire.")) } else {
                format!("{n} {}", tv("Left by your own move: {own}. Left because no answer is prepared: {opp}. Not left: {rest}.", &[("own", &format_int(d.own as i64)), ("opp", &format_int((d.games - d.own - d.kept) as i64)), ("rest", &format_int(d.kept as i64))]))
            }
        } else if d.entered == 0 {
            t("None of these games enters the repertoire.")
        } else if white {
            tn("{n} game starts with your White repertoire.", "{n} games start with your White repertoire.", d.entered as i64, &[])
        } else {
            tn("{n} game starts with your Black repertoire.", "{n} games start with your Black repertoire.", d.entered as i64, &[])
        };
        if d.entered > 0 && !mine {
            summary.push(' ');
            let g = [("goal", &format_int(goal as i64)[..])];
            summary.push_str(&if gaps.is_empty() { tv("Goal reached: you are ready for every move that comes up at least once in {goal} games.", &g) }
                else { tn("{n} move is missing to be ready for everything that comes up at least once in {goal} games.", "{n} moves are missing to be ready for everything that comes up at least once in {goal} games.", gaps.len() as i64, &g) });
        }
        let sg = gfx::galley_lines(&p0, &summary, gfx::font(13.5, 400), pal.text, inner, slh);
        let src = format!("{} \u{b7} {}", tv("Source: {name}", &[("name", &d.source)]), tn("{n} game", "{n} games", d.games as i64, &[]));
        // the other sources, side by side as far as they fit
        let mut others = vec![];
        for from in [From::Open, From::Gm, From::Am, From::Mine] {
            let there = match from { From::Open => self.repscan_open_ok(), From::Am => self.am_have().is_some(), _ => true };
            if from != d.from && there { others.push((from, self.repscan_name(from))); }
        }
        let olabel = t("Other games:");
        let lf = gfx::font(12.5, 500);
        let ox = gfx::text_width(&p0, &olabel, gfx::font(12.5, 400)) + 8.0;
        let (mut x, mut row) = (ox, 0usize);
        let links: Vec<(From, String, f32, usize)> = others.into_iter().map(|(from, n)| {
            let n = gfx::ellipsize(&p0, &n, &lf, (inner - ox).min(260.0));
            let w = gfx::text_width(&p0, &n, lf.clone());
            if x > ox && x + w > inner { x = ox; row += 1; }
            let at = (from, n, x, row);
            x += w + 16.0;
            at
        }).collect();
        let nlh = 12.5 * 1.45;
        let note = if mine && !show_opp { t("Click a line to open it on the board.") } else { t("Click a line to open it on the board, then add your move with ⋯ → Repertoire.") };
        let note = format!("{note} {}", if mine { t("A game that gets back into the repertoire by another order of moves counts as if it had not left it.") } else { t("How often a move comes up is worked out as if you always play the moves of your repertoire.") });
        let ng = gfx::galley_lines(&p0, &note, gfx::font(12.5, 400), pal.muted, inner, nlh);
        let row_h = 52.0;
        let content_h = gaps.len() as f32 * row_h;
        let with_seg = if mine { !d.holes.is_empty() } else { d.entered > 0 };
        let goal_h = if !with_seg { 0.0 } else if mine { 14.0 + form::seg_height(1) } else { 14.0 + 18.0 + 5.0 + form::seg_height(1) };
        let intro_h = ig.rows.len() as f32 * ilh + 8.0;
        let sum_h = sg.rows.len() as f32 * slh;
        let src_h = nlh * (row + 1) as f32 + if d.source.is_empty() { 0.0 } else { nlh } + 3.0;
        // the list gets what the frame (148) and the texts leave, and is lower than 160 only when the window needs it
        let rest = full.height() - 148.0 - (intro_h + sum_h + 4.0 + src_h + goal_h + 26.0 + ng.rows.len() as f32 * nlh);
        // too low even for two rows: the note below the list moves to the end of the list
        let note_in = !gaps.is_empty() && rest < 2.0 * row_h;
        let rest = if note_in { rest + 12.0 + ng.rows.len() as f32 * nlh } else { rest };
        let list_h = if gaps.is_empty() { 0.0 } else { content_h.min((rest - 60.0).clamp((rest - 16.0).clamp(row_h, 160.0), 420.0)) };
        let body_h = intro_h + sum_h + 4.0 + src_h + goal_h + if gaps.is_empty() { 0.0 } else { 14.0 + list_h + if note_in { 6.0 } else { 12.0 + ng.rows.len() as f32 * nlh } };
        let mut buttons = vec![t("Close")];
        if mine && !practise.is_empty() { buttons.push(tn("Practise {n} position", "Practise {n} positions", practise.len() as i64, &[])); }
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "repscan", &if mine { t("My games against my repertoire") } else { t("Repertoire scan") }, w, body_h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::paint_lines(&p, body.left(), body.top(), ilh, 12.5, ig, pal.muted);
        let mut y = body.top() + intro_h;
        gfx::paint_lines(&p, body.left(), y, slh, 13.5, sg, pal.text);
        y += sum_h + 4.0;
        let sf = gfx::font(12.5, 400);
        if !d.source.is_empty() {
            gfx::text_in_line(&p, body.left(), y, nlh, &gfx::ellipsize(&p, &src, &sf, inner), sf.clone(), pal.muted);
            y += nlh;
        }
        y += 3.0;
        let mut swap = None;
        gfx::text_in_line(&p, body.left(), y, nlh, &olabel, sf.clone(), pal.muted);
        for (from, label, x, row) in &links {
            let ly = y + *row as f32 * nlh;
            let r = gfx::text_in_line(&p, body.left() + x, ly, nlh, label, lf.clone(), pal.accent);
            let hit = Rect::from_min_size(Pos2::new(body.left() + x, ly), Vec2::new(r.width(), nlh));
            let cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(hit));
            let resp = cui.interact(hit, cui.id().with(("repscan-src", *from as u8)), egui::Sense::click()); crate::a11y::named(&resp);
            if resp.hovered() {
                cui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand);
                p.hline(hit.x_range(), (r.bottom() - 2.5).round() + 0.5, egui::Stroke::new(1.0, pal.accent));
            }
            if resp.clicked() { swap = Some(*from); }
        }
        y += nlh * (row + 1) as f32;
        if mine && with_seg {
            y += 14.0;
            let mut svg = std::mem::take(&mut self.svg);
            let picked = {
                let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
                let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
                form::seg(&mut kit, &p, body.left(), y, body.width(), "repscan-mine", "", &tabs, usize::from(show_opp), false).0
            };
            self.svg = svg;
            if let Some(i) = picked { self.db.rs_mine_opp = i == 1; }
            y += goal_h - 14.0;
        }
        if !mine && with_seg {
            y += 14.0;
            let opts: Vec<String> = GOALS.iter().map(|g| format_int(*g as i64)).collect();
            let row: Vec<(usize, f32)> = opts.iter().enumerate().map(|(i, o)| (i, gfx::text_width(&p, o, gfx::font(13.0, 600)) + 20.0)).collect();
            let sel = GOALS.iter().position(|g| *g == goal).unwrap_or(2);
            let mut svg = std::mem::take(&mut self.svg);
            let picked = {
                let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
                let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
                let mut yy = y;
                super::deep::seg_control(&mut kit, &p, body, &mut yy, &t("Goal: ready for every move that comes up once in this many games"), &opts, &[row], sel, "repscan-goal")
            };
            self.svg = svg;
            if let Some(i) = picked { self.store.set(GOAL_KEY, &GOALS[i].to_string()); }
            y += goal_h - 14.0;
        }
        let side_name = if white { t("White") } else { t("Black") };
        let mut open: Option<Hole> = None;
        if !gaps.is_empty() {
            let list = Rect::from_min_size(Pos2::new(body.left(), y + 14.0), Vec2::new(body.width(), list_h));
            gfx::hline(&p, list.left(), list.right(), list.top() - 6.0, pal.line_soft);
            gfx::hline(&p, list.left(), list.right(), list.bottom() + 6.0, pal.line_soft);
            let mut svg = std::mem::take(&mut self.svg);
            {
                let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(list));
                cui.set_clip_rect(list);
                egui::ScrollArea::vertical().id_salt(("repscan-list", show_opp)).auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
                    let top = ui.cursor().min.y;
                    let p = ui.painter().clone();
                    let right = list.right() - 12.0;
                    let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
                    let lf = gfx::font(14.0, 400);
                    let mf = gfx::font(14.0, 600);
                    for (i, h) in gaps.iter().enumerate() {
                        let r = Rect::from_min_size(Pos2::new(list.left(), top + i as f32 * row_h), Vec2::new(right - list.left(), row_h - 2.0));
                        let resp = kit.hit(r, ("repscan-row", i), true);
                        if resp.hovered() { gfx::fill_rect(&p, r, 6.0, pal.panel2); }
                        // first line: the moves inside the repertoire, then in bold the move that leaves it (not for kind 2)
                        let mut words = san_line(&h.line);
                        // the move that leaves it continues the line: "1.e4 e6" and not "1.e4 1...e6"
                        let tail = if h.kind == 2 { String::new() } else {
                            let s = san_after(&h.line, &h.mv);
                            match s.find("...") { Some(i) if !h.line.is_empty() => s[i + 3..].to_string(), _ => s }
                        };
                        let tw = if tail.is_empty() { 0.0 } else { gfx::text_width(&p, &tail, mf.clone()) + 5.0 };
                        let avail = r.width() - 20.0 - tw;
                        let mut head = words.join(" ");
                        while gfx::text_width(&p, &head, lf.clone()) > avail && words.len() > 1 { words.remove(0); head = format!("\u{2026} {}", words.join(" ")); }
                        let x0 = r.left() + 10.0;
                        let hr = gfx::text_in_line(&p, x0, r.top() + 6.0, 20.0, &head, lf.clone(), pal.text);
                        if !tail.is_empty() { gfx::text_in_line(&p, if head.is_empty() { x0 } else { hr.right() + 5.0 }, r.top() + 6.0, 20.0, &tail, mf.clone(), pal.text); }
                        // second line: the reason, the games, the score of the repertoire's side, and what it played
                        // next
                        let games = tn("{n} game", "{n} games", h.games as i64, &[]);
                        let mut line = h.line.clone();
                        if h.kind != 2 { line.push(h.mv.clone()); }
                        let next = h.answers.iter().take(3).map(|(m, n)| format!("{} ({})", san_after(&line, m), format_int(*n as i64))).collect::<Vec<_>>();
                        let why = match h.kind { 0 => tv("prepared: {moves}", &[("moves", &h.prepared.iter().map(|m| san_after(&h.line, m)).collect::<Vec<_>>().join(", "))]), 1 => t("Not prepared"), 2 => t("No answer prepared"), _ => t("The line ends here") };
                        let mut info = if mine { format!("{games} \u{b7} {why}") } else { format!("{} \u{b7} {why} \u{b7} {games}", how_often(h.reach)) };
                        if h.known > 0 {
                            let v = (h.score2 * 50 + h.known / 2) / h.known;
                            info.push_str(&format!(" \u{b7} {}", tv("{side} scored {pct}", &[("side", &side_name), ("pct", &crate::i18n::pct(v as i64))])));
                        }
                        if !h.last.is_empty() { info.push_str(&format!(" \u{b7} {}", tv("last on {date}", &[("date", &h.last)]))); }
                        // as many of the moves as fit, at least one; all of them show under the mouse
                        let with = |n: usize| {
                            if next.is_empty() || h.kind == 0 { return info.clone(); }
                            let moves = next[..n].join(", ");
                            format!("{info} \u{b7} {}", if h.kind != 2 { tv("then: {moves}", &[("moves", &moves)]) } else { tv("played: {moves}", &[("moves", &moves)]) })
                        };
                        let all = with(next.len());
                        let fits = |s: &str| gfx::text_width(&p, s, sf.clone()) <= r.width() - 20.0;
                        let info = (1..=next.len()).rev().map(with).find(|s| fits(s)).unwrap_or_else(|| with(next.len().min(1)));
                        gfx::text_in_line(&p, x0, r.top() + 6.0 + 20.0 + 2.0, 18.0, &gfx::ellipsize(&p, &info, &sf, r.width() - 20.0), sf.clone(), pal.muted);
                        let resp = if !fits(&all) { resp.on_hover_text(all.as_str()) } else { resp };
                        if resp.clicked() { open = Some((*h).clone()); }
                    }
                    let mut h = content_h;
                    if note_in {
                        gfx::paint_lines(&p, list.left(), top + h + 6.0, nlh, 12.5, ng.clone(), pal.muted);
                        h += 6.0 + ng.rows.len() as f32 * nlh;
                    }
                    kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(list.left(), top), Vec2::new(list.width(), h)), egui::Sense::hover());
                });
            }
            self.svg = svg;
            if !note_in { gfx::paint_lines(&p, body.left(), list.bottom() + 12.0, nlh, 12.5, ng, pal.muted); }
        }
        if let Some(h) = open { self.repscan_open(&h, d.color); return; }
        if let Some(from) = swap {
            self.db.repscan = None;
            let ctx = ui.ctx().clone();
            self.run_repscan(&ctx, d.color, from);
            return;
        }
        if clicked == Some(1) {
            self.db.repscan = None;
            let ctx = ui.ctx().clone();
            self.start_rep_positions(&ctx, d.color, &practise);
            return;
        }
        if close || clicked == Some(0) { self.db.repscan = None; }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lines_and_rows() {
        let l: Vec<String> = ["e2e4", "e7e5", "g1f3", "g8f6"].iter().map(|s| s.to_string()).collect();
        assert_eq!(san_line(&l).join(" "), "1.e4 e5 2.Nf3 Nf6");
        assert_eq!(san_after(&l, "f3e5"), "3.Nxe5");
        assert_eq!(san_after(&l[..1], "e7e6"), "1...e6");
        let row = |v: &[&str]| v.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        let r = crate::rsdb::Reply {
            rows: vec![row(&["hole", "1", "fen", "e2e4", "e7e6", "3", "3", "3", ""]), row(&["hole", "2", "fen", "e2e4 e7e5 g1f3 g8f6", "f3e5", "2", "4", "2", "f3e5:2"])],
            info: row(&["9", "8", "25", "6", "2", "1"]),
        };
        let s = parse_scan(Side::W, "x".into(), &r);
        assert_eq!((s.games, s.entered, s.avg10, s.hole_games), (9, 8, 25, 6));
        assert_eq!(s.holes.len(), 2);
        assert_eq!(s.holes[1].answers, vec![("f3e5".to_string(), 2)]);
        // without the last field, the share of the 8 games
        assert_eq!((s.holes[0].reach, s.gaps(3).len(), s.gaps(2).len()), (375_000, 1, 0));
        assert_eq!(s.gaps(4).len(), 2);
    }
}

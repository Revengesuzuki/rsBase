// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Amateur games from Lichess as a source of the opening tree: the dialog that chooses the rating range and starts
//! the download (amfetch.rs), and the database core that reads the downloaded file. The titled players' games show
//! what masters play; these show what a player of the user's own strength meets.
//!
//! Nothing is downloaded before the user presses "Download" in the dialog, which names the address.

use egui::Rect;

use super::database::Src;
use super::{form, RsApp};
use crate::amfetch::{self, AmFetch, Choice, Have, Stage};
use crate::gfx;
use crate::i18n::{format_int, t, t_err, tn, tv};
use crate::rsdb::{DbEvent, Rsdb, State};
use crate::widgets::Kit;

/// The rating ranges. Lichess ratings begin at 400 and hardly anybody is above 3000.
const RANGES: [(u32, u32); 5] = [(400, 1199), (1200, 1499), (1500, 1799), (1800, 2099), (2100, 3500)];
const COUNTS: [u32; 3] = [20_000, 50_000, 100_000];

#[derive(Default, Clone, Copy, PartialEq, Debug)]
enum Step { #[default] Closed, Asking, Running, Failed }

pub struct AmState {
    pub be: Rsdb,
    pub ready: bool,
    open: bool,
    req: Option<u64>,
    /// why the games cannot be shown
    pub error: String,
    /// what is on disk: None until it was looked up
    have: Option<Option<Have>>,
    step: Step,
    fetch: Option<AmFetch>,
    hidden: bool,
    range: usize,
    /// 0 blitz, 1 rapid and classical, 2 both
    speed: usize,
    count: usize,
    message: String,
    /// for tests: a stage to show without a download
    sample: Option<Stage>,
}

impl Default for AmState {
    fn default() -> Self {
        AmState { be: Rsdb::default(), ready: false, open: false, req: None, error: String::new(), have: None, step: Step::Closed, fetch: None, hidden: false, range: 2, speed: 2, count: 1, message: String::new(), sample: None }
    }
}

fn dir() -> std::path::PathBuf { crate::settings::data_dir().join("databases").join("amateur") }

fn range_text((from, to): (u32, u32)) -> String {
    if from == RANGES[0].0 { tv("{n} and below", &[("n", &to.to_string())]) } else if to == RANGES[4].1 { tv("{n} and above", &[("n", &from.to_string())]) } else { format!("{from}–{to}") }
}

fn speed_text(blitz: bool, slow: bool) -> String { if blitz && slow { t("Blitz, rapid and classical") } else if slow { t("Rapid and classical") } else { t("Blitz") } }

impl RsApp {
    /// The downloaded games, if there are any
    pub(super) fn am_have(&mut self) -> Option<Have> { self.tree.am.have.get_or_insert_with(|| amfetch::on_disk(&dir())).clone() }

    /// "Amateur games, 1500–1799"
    pub(super) fn am_title(&mut self) -> String {
        match self.am_have() { Some(h) => tv("Amateur games, {range}", &[("range", &range_text((h.choice.from, h.choice.to)))]), None => t("Amateur games") }
    }

    /// The second line of the entry on the start page
    pub(super) fn am_detail(&self, h: &Have) -> String {
        let month = match h.month.split_once('-') { Some((y, m)) => format!("{m}/{y}"), None => h.month.clone() };
        format!("Lichess, {month} · {} · {}", speed_text(h.choice.blitz, h.choice.slow), t("both players in this rating range · feeds the opening tree"))
    }

    pub(super) fn am_button(&self) -> String {
        match self.tree.am.fetch.as_ref().map(|f| f.stage()) {
            Some(Stage::Reading(_, _, n)) => tv("Downloading: {n}", &[("n", &format_int(n as i64))]),
            _ => t("Download"),
        }
    }

    pub(super) fn am_dialog(&mut self) {
        self.tree.am.hidden = false;
        if self.tree.am.step != Step::Closed { return; }
        if let Some(h) = self.am_have() {
            let c = h.choice;
            if let Some(i) = RANGES.iter().position(|r| *r == (c.from, c.to)) { self.tree.am.range = i; }
            self.tree.am.speed = if c.blitz && c.slow { 2 } else { usize::from(c.slow) };
        }
        self.tree.am.step = Step::Asking;
    }

    /// Stops the process that reads the games, because their file is about to change
    pub(super) fn am_release(&mut self) {
        let am = &mut self.tree.am;
        am.be.stop();
        (am.open, am.ready, am.req) = (false, false, None);
        am.error.clear();
        self.tree.forget(Src::Am);
    }

    /// Starts the core for the downloaded games if it does not run yet, and takes its messages
    pub(super) fn am_start(&mut self, ctx: &egui::Context) {
        if !self.tree.am.error.is_empty() || self.tree.am.be.state != State::Off { return; }
        if self.am_have().is_none() || (self.db.kind == "am" && self.db_saving()) { return; }
        let c = ctx.clone();
        let ok = self.engine_path_for_db().is_some_and(|p| self.tree.am.be.start(&p, move || c.request_repaint()));
        if !ok { self.tree.am.error = t("Database files need the rsengine database core"); }
    }

    /// Starts the core for the titled players' or for the downloaded games, if it does not run
    pub(super) fn source_start(&mut self, ctx: &egui::Context, am: bool) { if am { self.am_start(ctx); } else { self.gm_start_pub(ctx); } }

    pub(super) fn am_pump(&mut self, ctx: &egui::Context) {
        if self.tree.am.be.state == State::Off { return; }
        let path = self.am_have().map(|h| h.path.to_string_lossy().to_string());
        let am = &mut self.tree.am;
        am.be.poll();
        let mut fresh = false;
        let mut built = None;
        for ev in std::mem::take(&mut am.be.events) {
            match ev { DbEvent::Progress(what, done, known) if what == "build" => built = Some((done, known)), DbEvent::TreeReady(..) => { am.ready = true; fresh = true; } DbEvent::Exit => { am.open = false; am.ready = false; } _ => {} }
        }
        if am.be.state == State::Failed { am.error = t("The database core closed"); }
        if am.be.ready() && !am.open && am.req.is_none() { if let Some(p) = path { am.req = am.be.request("open", &[&p, "tree"]); } }
        if let Some(r) = am.req.and_then(|id| am.be.take(id)) {
            am.req = None;
            match r { Ok(_) => am.open = true, Err(e) => { am.error = tv("Could not open: {message}", &[("message", &e)]); am.be.stop(); } }
        }
        if am.be.state == State::Starting || (am.open && !am.ready) { ctx.request_repaint_after(std::time::Duration::from_millis(60)); }
        if let Some((done, known)) = built { self.build_progress(done, known); }
        if fresh { self.tree.forget(Src::Am); }
    }

    /// For the walk through the dialogs
    pub(super) fn am_sample(&mut self, which: &str) {
        self.tree.am.hidden = false;
        self.tree.am.step = match which { "ask" => Step::Asking, "run" => Step::Running, _ => Step::Failed };
        self.tree.am.sample = Some(Stage::Reading("2026-11".into(), 96 << 20, 31_250));
        self.tree.am.message = t("There are too few games in this rating range. Choose a wider one.");
    }

    fn am_tick(&mut self) {
        let Some(stage) = self.tree.am.fetch.as_ref().map(|f| f.stage()) else { return };
        match stage {
            Stage::Reading(..) => return,
            Stage::Ready(h) => {
                self.am_release();
                let busy = if self.db.kind == "am" { self.db.path.clone() } else { String::new() };
                if let Err(e) = amfetch::remember(&h, &busy) { self.tree.am.message = tv("Could not write the games: {e}", &[("e", &e.to_string())]); self.tree.am.step = Step::Failed; }
                else {
                    self.show_toast(&tn("{n} amateur game downloaded", "{n} amateur games downloaded", h.choice.games as i64, &[]), false);
                    self.tree.am.have = Some(Some(h));
                    self.tree_source(Src::Am);
                    self.tree.am.step = Step::Closed;
                }
            }
            Stage::Failed(e) => {
                let e = t_err(&e);
                if self.tree.am.hidden { self.show_toast(&e, true); self.tree.am.step = Step::Closed; } else { self.tree.am.message = e; self.tree.am.step = Step::Failed; }
            }
            Stage::Cancelled => self.tree.am.step = Step::Closed,
        }
        self.tree.am.fetch = None;
    }

    pub(super) fn am_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        self.am_tick();
        let step = self.tree.am.step;
        if step == Step::Running { ui.ctx().request_repaint_after(std::time::Duration::from_millis(if self.tree.am.hidden { 1000 } else { 200 })); }
        if step == Step::Closed || self.tree.am.hidden { return; }
        let pal = self.pal;
        let w = 560.0f32.min(full.width() - 40.0);
        let inner = w - 42.0;
        let p0 = ui.painter().clone();
        let title = t("Amateur games for the opening tree");
        let lh = form::LH;
        let para = |text: &str| gfx::galley_lines(&p0, text, gfx::font(13.5, 400), pal.text, inner, lh);

        if step == Step::Failed {
            let g = para(&self.tree.am.message.clone());
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "amateur", &title, w, g.rows.len() as f32 * lh, &[t("Close"), t("Try again")]);
            gfx::paint_lines(&ui.painter().clone().with_layer_id(layer), body.left(), body.top(), lh, 13.5, g, pal.text);
            if clicked == Some(1) { self.tree.am.step = Step::Asking; } else if close || clicked == Some(0) { self.tree.am.step = Step::Closed; }
            return;
        }

        if step == Step::Running {
            let stage = self.tree.am.fetch.as_ref().map(|f| f.stage()).or(self.tree.am.sample.clone());
            let Some(Stage::Reading(_, bytes, n)) = stage else { return };
            let want = COUNTS[self.tree.am.count];
            let line = tv("{n} of {total} games found, {mb} MB read", &[("n", &format_int(n as i64)), ("total", &format_int(want as i64)), ("mb", &format_int((bytes >> 20) as i64))]);
            let note = t("You can go on working meanwhile; it often takes several minutes. “Keep these games” ends the download with the games found so far. “Stop” keeps none of the new games; the ones you have stay.");
            let nh = form::small_para_height(&p0, &pal, inner, &note);
            let mut buttons = vec![t("Stop"), t("Continue in the background")];
            let keep = n >= amfetch::WORTH_KEEPING;
            if keep { buttons.insert(1, t("Keep these games")); }
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "amateur", &title, w, lh + 10.0 + 4.0 + 12.0 + nh, &buttons);
            let p = ui.painter().clone().with_layer_id(layer);
            gfx::text_in_line(&p, body.left(), body.top(), lh, &line, gfx::font(13.5, 400), pal.text);
            form::progress(&p, &pal, body.left(), body.top() + lh + 10.0, inner, n as f32 / want as f32);
            form::small_para(&p, &pal, body.left(), body.top() + lh + 26.0, inner, &note, None);
            if clicked == Some(0) { match &self.tree.am.fetch { Some(f) => f.cancel(), None => self.tree.am.step = Step::Closed } }
            else if keep && clicked == Some(1) { if let Some(f) = &self.tree.am.fetch { f.enough(); } }
            else if close || clicked.is_some() { self.tree.am.hidden = true; }
            return;
        }

        // the question: range, speed and number of games
        let g = para(&t("See what players of your strength play in a position, and how it goes for them. Both players are in the range you choose. Lichess ratings are often higher than those of a federation."));
        let net = t("This connects to database.lichess.org, now and only because you asked. rsBase reads the games of last month until it has enough of them, usually some hundred MB and at most 2 GB, and keeps only those that fit. Games you downloaded here before are replaced. Lichess releases them into the public domain (CC0).");
        let nh = form::small_para_height(&p0, &pal, inner, &net);
        let ranges: Vec<String> = RANGES.iter().map(|r| range_text(*r)).collect();
        let speeds = vec![speed_text(true, false), speed_text(false, true), speed_text(true, true)];
        let counts: Vec<String> = COUNTS.iter().map(|n| format_int(*n as i64)).collect();
        let layout = |o: &[String]| form::seg_rows(&p0, o, inner, true);
        let rows = [layout(&ranges), layout(&speeds), layout(&counts)];
        let th = g.rows.len() as f32 * lh + 16.0;
        let body_h = th + rows.iter().map(|r| 23.0 + form::seg_height(r.len()) + 16.0).sum::<f32>() + nh;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "amateur", &title, w, body_h, &[t("Cancel"), t("Download")]);
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::paint_lines(&p, body.left(), body.top(), lh, 13.5, g, pal.text);
        let mut y = body.top() + th;
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let am = &mut self.tree.am;
            let mut seg = |label: String, opts: &[String], rows: &[Vec<(usize, f32)>], sel: &mut usize, id: &str| if let Some(i) = super::deep::seg_control(&mut kit, &p, body, &mut y, &label, opts, rows, *sel, id) { *sel = i; };
            seg(t("Lichess rating of both players"), &ranges, &rows[0], &mut am.range, "am-range");
            seg(t("Time control"), &speeds, &rows[1], &mut am.speed, "am-speed");
            seg(t("Number of games"), &counts, &rows[2], &mut am.count, "am-count");
        }
        self.svg = svg;
        form::small_para(&p, &pal, body.left(), y, inner, &net, None);
        if clicked == Some(1) {
            let am = &mut self.tree.am;
            let (from, to) = RANGES[am.range];
            let choice = Choice { from, to, blitz: am.speed != 1, slow: am.speed != 0, games: COUNTS[am.count] };
            let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as i64).unwrap_or(0);
            let c = ui.ctx().clone();
            am.fetch = Some(AmFetch::start(dir(), choice, now, move || c.request_repaint()));
            am.step = Step::Running;
        } else if close || clicked == Some(0) { self.tree.am.step = Step::Closed; }
    }
}

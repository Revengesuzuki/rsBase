// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! New versions. Once a day rsBase looks for one, downloads it in the background, and puts it in place when it is closed;
//! after that it shows what is new. The dialog is for everything else: the user clicked "Check for updates" or switched
//! the installing off, rsBase may not write in its own folder, or a version failed several times. update.rs does the work.

use std::sync::mpsc::{channel, Receiver};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use egui::{Rect, Vec2, ViewportCommand};

use super::settings_view::RELEASES_URL;
use super::{form, RsApp};
use crate::gfx;
use crate::i18n::{t, t_err, tv};
use crate::update::{self, Fetch, Place, Release, Stage, CHECKED_KEY, NEWS_KEY};

const LINE: f32 = 13.5 * 1.45;
const WIDTH: f32 = 600.0;
/// The version the user does not want to hear about
const SKIP_KEY: &str = "update.skip";
const DAY: u64 = 24 * 3600;
/// The first check waits until rsBase has opened its files.
const FIRST: Duration = Duration::from_secs(8);
/// After a check by itself that failed
const AGAIN: Duration = Duration::from_secs(3600);

type Answer = Result<Option<Release>, String>;

#[derive(Default)]
pub struct Updates {
    /// a check that is under way, and whether the user asked for it
    asking: Option<(Receiver<Answer>, bool)>,
    /// the answer to the user's own check, for the Settings screen
    pub answer: Option<Result<(), String>>,
    pub found: Option<Release>,
    place: Option<Place>,
    fetch: Option<Fetch>,
    failed: Option<String>,
    pub ready: bool,
    /// the new version is fetched and installed without a question
    quiet: bool,
    /// what the version that came by itself has brought; shown once, when nothing else is going on
    news: Option<Release>,
    /// frames drawn so far, up to OPEN
    frames: u8,
    open: bool,
    /// a new version was found without being asked for: the dialog waits until nothing else is going on
    offer: bool,
    /// "Restart now" was clicked and the window is closing
    closing: Option<Instant>,
    next: Option<Instant>,
    scroll: f32,
}

/// After so many frames the window is there and draws.
const OPEN: u8 = 3;

impl Updates {
    /// for the Settings screen
    pub fn state(&self) -> Option<String> {
        let r = self.found.as_ref()?;
        Some(if self.ready { t("The new version is ready and is put in place when you close rsBase.") }
            else if self.quiet { tv("rsBase {version} is being downloaded in the background.", &[("version", &r.version)]) }
            else { tv("rsBase {version} is available.", &[("version", &r.version)]) })
    }
    pub fn checking(&self) -> bool { self.asking.is_some() }
    /// for the walk through the screens (tour.rs)
    pub fn show_sample(&mut self, ready: bool, news: bool) {
        let notes = "New\n• A dialog for new versions of rsBase, with what is new in them.\n• Settings keep the choice.\n\nFixed\n• An example of a line that is long enough to need a second row in the dialog, whatever the size of the window is.";
        self.found = Some(Release { version: "9.9.9".into(), package: "x".into(), size: 104_000_000, notes: notes.into(), ..Default::default() });
        (self.open, self.ready) = (true, ready);
        if news { self.news = self.found.take(); }
    }
}

/// Is it time for the daily check? A clock that was set back does not stop it for good.
fn due(last: Option<&str>, now: u64) -> bool { last.and_then(|s| s.parse::<u64>().ok()).is_none_or(|l| now >= l.saturating_add(DAY) || l > now + DAY) }

fn now() -> u64 { SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs()) }

impl RsApp {
    pub(super) fn update_check(&mut self, ctx: &egui::Context, by_hand: bool) {
        // a click during the daily check gets its answer too
        if let Some((_, asked)) = &mut self.upd.asking { *asked |= by_hand; return; }
        let (tx, rx) = channel();
        let c = ctx.clone();
        std::thread::spawn(move || { let _ = tx.send(update::check()); c.request_repaint(); });
        self.upd.answer = None;
        self.upd.asking = Some((rx, by_hand));
    }

    pub(super) fn update_dialog(&mut self) { self.upd.open = self.upd.found.is_some(); }

    /// Once per frame: the daily check, its answer, the end of the download.
    pub(super) fn update_tick(&mut self, ctx: &egui::Context) {
        if self.upd.frames < OPEN {
            self.upd.frames += 1;
            if self.upd.frames == OPEN { update::opened(); }
            ctx.request_repaint();
        }
        if let Some(v) = self.store.get(update::DONE_KEY).map(str::to_string) { self.update_done(&v); }
        if let Some(e) = self.store.get(update::FAILED_KEY).map(str::to_string) { self.store.remove(update::FAILED_KEY); self.show_toast(&tv("The update did not work, and the old version stays: {e}", &[("e", &t_err(&e))]), true); }

        let auto = self.s.auto_update && self.shots.is_empty() && !cfg!(test);
        if self.upd.quiet && !(self.s.auto_update && self.s.auto_install) { self.update_unwanted(); }
        let next = *self.upd.next.get_or_insert_with(|| Instant::now() + FIRST);
        if auto && self.upd.asking.is_none() && self.upd.found.is_none() && Instant::now() >= next {
            self.upd.next = Some(Instant::now() + AGAIN);
            if update::unattended() || due(self.store.get(CHECKED_KEY), now()) { self.update_check(ctx, false); }
        } else if auto && self.upd.found.is_none() && Instant::now() < next { ctx.request_repaint_after(next - Instant::now()); }

        let got = self.upd.asking.as_ref().and_then(|(rx, by_hand)| match rx.try_recv() {
            Ok(a) => Some((a, *by_hand)),
            Err(std::sync::mpsc::TryRecvError::Empty) => None,
            Err(_) => Some((Err("internal error".into()), *by_hand)),
        });
        if let Some((a, by_hand)) = got {
            self.upd.asking = None;
            self.update_answer(a, by_hand);
            if self.upd.quiet && self.upd.fetch.is_none() && !self.upd.ready { self.update_get(ctx); }
        }

        // not over another dialog, a game, an analysis or a text that is being typed
        if (self.upd.offer || (self.upd.news.is_some() && !self.upd.open)) && self.update_quiet(ctx) { self.upd.offer = false; self.upd.open = true; }
        if let Some(f) = self.upd.fetch.as_ref().filter(|_| self.upd.quiet) { f.hold(self.busy_reason().is_some() || self.jobs.run.is_some()); }
        match self.upd.fetch.as_ref().map(|f| f.stage()) {
            None | Some(Stage::Download(_) | Stage::Unpack) => {}
            Some(end) => {
                self.upd.fetch = None;
                if update::unattended() { eprintln!("update: {end:?}"); }
                self.update_end(end);
                if self.upd.ready && update::closes_itself() { ctx.send_viewport_cmd(ViewportCommand::Close); }
            }
        }
        // the user kept the window open after all, so rsBase does not start again when it is closed later
        if self.upd.closing.is_some_and(|c| c.elapsed() > Duration::from_secs(2)) && !self.db_closing() && !crate::wheel::dialog_open(ctx) {
            self.upd.closing = None;
            self.update_when_closed(false);
        }
        if update::by_dialog() && self.upd.open && self.upd.news.is_none() && self.upd.fetch.is_none() && self.upd.failed.is_none() && self.upd.closing.is_none() { if self.upd.ready { self.update_restart(ctx); } else { self.update_get(ctx); } }
    }

    fn update_answer(&mut self, a: Answer, by_hand: bool) {
        if update::unattended() { eprintln!("update: answer {:?}", a.as_ref().map(|r| r.as_ref().map(|r| (&r.version, &r.package, Place::here().is_some())))); }
        match a {
            Err(e) => if by_hand { self.upd.answer = Some(Err(e)); },
            Ok(r) => {
                self.store.set(CHECKED_KEY, &now().to_string());
                let skipped = !by_hand && r.as_ref().is_some_and(|r| self.store.get(SKIP_KEY) == Some(r.version.as_str()));
                if by_hand && r.is_none() { self.upd.answer = Some(Ok(())); }
                let Some(r) = r.filter(|_| !skipped) else { return };
                self.upd.place = if r.package.is_empty() { None } else { Place::here() };
                self.upd.found = Some(r);
                (self.upd.failed, self.upd.scroll) = (None, 0.0);
                self.upd.quiet = !by_hand && self.upd.place.is_some() && self.update_alone();
                if by_hand { self.upd.open = true; } else if !self.upd.quiet { self.upd.offer = true; }
                // until the new version is ready, every start of rsBase goes on with it
                if self.upd.quiet { self.store.remove(CHECKED_KEY); }
            }
        }
    }

    /// May the version that was found be installed without a question?
    fn update_alone(&self) -> bool {
        self.s.auto_install && !update::by_dialog() && self.upd.found.as_ref().is_some_and(|r| update::failures(&self.store, &r.version) < update::ENOUGH)
    }

    /// The download has come to its end, one way or the other.
    fn update_end(&mut self, end: Stage) {
        let Some(r) = self.upd.found.clone() else { return };
        let quiet = std::mem::take(&mut self.upd.quiet);
        match end {
            Stage::Ready => {
                let Some(p) = &self.upd.place else { return };
                update::wait_for_close(p.clone(), false);
                (self.upd.ready, self.upd.quiet) = (true, quiet);
                self.store.set(CHECKED_KEY, &now().to_string());
                if self.upd.open { return; }
                if quiet { self.store.set(NEWS_KEY, &format!("{}\n{}", r.version, r.notes)); }
                self.show_toast(&t("The new version is ready and is put in place when you close rsBase."), false);
            }
            Stage::Failed(e, whole) => {
                if quiet && whole { update::failed(&mut self.store, &r.version, 1); }
                if quiet && !self.upd.open && update::failures(&self.store, &r.version) < update::ENOUGH {
                    // no word about it: it is tried again in an hour, or at the next start
                    self.upd.found = None;
                    self.upd.next = Some(Instant::now() + AGAIN);
                    return;
                }
                self.store.set(CHECKED_KEY, &now().to_string());
                self.upd.failed = Some(e);
                if quiet { self.upd.offer = !self.upd.open; }
                else if !self.upd.open { self.show_toast(&t("The new version could not be downloaded. See Settings, Your data."), true); }
            }
            // the user stopped it: tomorrow again
            _ => self.store.set(CHECKED_KEY, &now().to_string()),
        }
    }

    /// This is the first start of a new version.
    fn update_done(&mut self, version: &str) {
        self.store.remove(update::DONE_KEY);
        let news = self.store.get(NEWS_KEY).map(str::to_string);
        self.store.remove(NEWS_KEY);
        if update::unattended() { self.upd.next = Some(Instant::now() + Duration::from_secs(DAY)); eprintln!("update: done {version}"); }
        if version != super::settings_view::APP_VERSION { return; }
        match news.as_deref().and_then(|n| n.split_once('\n')).filter(|n| n.0 == version && !n.1.is_empty()) {
            Some((v, notes)) => self.upd.news = Some(Release { version: v.into(), notes: notes.into(), ..Default::default() }),
            None => self.show_toast(&tv("rsBase was updated to {version}.", &[("version", version)]), false),
        }
    }

    /// The switch in the settings went off while a version was on its way or waiting.
    fn update_unwanted(&mut self) {
        if self.upd.ready { update::forget(); }
        // dropping it ends the download
        (self.upd.fetch, self.upd.found, self.upd.ready, self.upd.quiet, self.upd.open) = (None, None, false, false, false);
        self.store.remove(NEWS_KEY);
        self.upd.next = Some(Instant::now() + AGAIN);
    }

    fn update_quiet(&self, ctx: &egui::Context) -> bool {
        self.in_analysis() && self.busy_reason().is_none() && self.jobs.run.is_none() && !self.welcome && !crate::wheel::dialog_open(ctx) && !ctx.egui_wants_keyboard_input() && !ctx.input(|i| i.pointer.any_down())
    }

    fn update_get(&mut self, ctx: &egui::Context) {
        let (Some(p), Some(r)) = (self.upd.place.clone(), self.upd.found.clone()) else { return };
        let c = ctx.clone();
        self.upd.failed = None;
        self.upd.fetch = Some(Fetch::start(p, r, move || c.request_repaint()));
    }

    fn update_when_closed(&self, restart: bool) {
        if let Some(p) = &self.upd.place { update::wait_for_close(p.clone(), restart); }
    }

    fn update_restart(&mut self, ctx: &egui::Context) {
        let busy = self.busy_reason().or_else(|| self.jobs.run.as_ref().map(|_| t("An analysis is running; stop it first")));
        if let Some(why) = busy { self.show_toast(&why, false); return; }
        self.upd.open = false;
        self.upd.closing = Some(Instant::now());
        self.update_when_closed(true);
        // the questions about unsaved changes come as always
        ctx.send_viewport_cmd(ViewportCommand::Close);
    }

    pub(super) fn update_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        if !self.upd.open { return; }
        let news = self.upd.news.is_some();
        let Some(r) = self.upd.news.clone().or_else(|| self.upd.found.clone()) else { return };
        let ctx = ui.ctx().clone();
        let pal = self.pal;
        let stage = self.upd.fetch.as_ref().map(|f| f.stage());
        let can = self.upd.place.is_some() || !self.shots.is_empty();
        let size = crate::datafolder::size_text(r.size);
        let page = t("Open the download page");
        let (state, buttons, acts): (String, Vec<String>, Vec<&str>) = if news {
            (t("Your databases, settings and games are as they were."), vec![t("Close")], vec!["close"])
        } else if self.upd.ready {
            (t("The new version is ready. rsBase closes, puts it in place and opens again. Your databases, settings and open games stay as they are."), vec![t("When I close rsBase"), t("Restart now")], vec!["close", "restart"])
        } else if let Some(s) = &stage {
            let s = match s { Stage::Download(n) => tv("Downloading: {done} of {total}", &[("done", &crate::datafolder::size_text(*n)), ("total", &size)]), _ => t("Checking and unpacking…") };
            (s, vec![t("Cancel"), t("Go on in the background")], vec!["cancel", "close"])
        } else if let Some(e) = &self.upd.failed {
            (tv("The update did not work, and the old version stays: {e}", &[("e", &t_err(e))]), vec![page, t("Try again")], vec!["page", "get"])
        } else if can {
            (tv("The download has {size}. Your databases, settings and games stay as they are.", &[("size", &size)]), vec![t("Skip this version"), t("Later"), t("Update")], vec!["skip", "close", "get"])
        } else {
            (t("rsBase cannot replace itself where it is now. The download page has the new version."), vec![t("Skip this version"), t("Later"), page], vec!["skip", "close", "page"])
        };
        let p0 = ui.painter().clone();
        let w = WIDTH.min(full.width() - 40.0) - 42.0;
        let font = || gfx::font(13.5, 400);
        let height = |s: &str, w: f32| gfx::galley_lines(&p0, s, font(), pal.text, w, LINE).rows.len() as f32 * LINE;
        // a space in empty lines: they keep their height
        let notes: String = r.notes.lines().map(|l| if l.is_empty() { " \n".into() } else { format!("{l}\n") }).collect();
        let (notes_h, state_h) = (height(notes.trim_end(), w - 12.0), height(&state, w));
        let bar = if stage.is_some() { 14.0 } else { 0.0 };
        let view_h = notes_h.min(full.height() * 0.45).min(360.0);
        let gap = if r.notes.is_empty() { 0.0 } else { 20.0 };
        let title = if news { tv("rsBase was updated to {version}.", &[("version", &r.version)]) } else { tv("rsBase {version} is available.", &[("version", &r.version)]) };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "update", &title, WIDTH, view_h + gap + state_h + bar, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let area = Rect::from_min_size(body.min, Vec2::new(body.width(), (body.height() - gap - state_h - bar).max(0.0)));
        if !r.notes.is_empty() {
            let over = (notes_h - area.height()).max(0.0);
            if ui.rect_contains_pointer(area) { self.upd.scroll -= ctx.input(|i| i.smooth_scroll_delta.y); }
            ctx.input(|i| for (k, d) in [(egui::Key::ArrowDown, LINE), (egui::Key::ArrowUp, -LINE), (egui::Key::PageDown, area.height()), (egui::Key::PageUp, -area.height())] { if i.key_pressed(k) { self.upd.scroll += d; } });
            self.upd.scroll = self.upd.scroll.clamp(0.0, over);
            let c = p.with_clip_rect(area);
            let g = gfx::galley_lines(&c, notes.trim_end(), font(), pal.text, w - 12.0, LINE);
            gfx::paint_lines(&c, area.left(), area.top() - self.upd.scroll, LINE, 13.5, g, pal.text);
            if over > 0.0 {
                let h = (area.height() * area.height() / notes_h).max(24.0);
                let y = area.top() + (area.height() - h) * self.upd.scroll / over;
                gfx::fill_rect(&p, Rect::from_min_size(egui::pos2(area.right() - 4.0, y), Vec2::new(4.0, h)), 2.0, pal.line);
            }
            gfx::hline(&p, body.left(), body.right(), area.bottom() + 9.0, pal.line_soft);
        }
        let y = area.bottom() + gap;
        let g = gfx::galley_lines(&p, &state, font(), pal.muted, w, LINE);
        gfx::paint_lines(&p, body.left(), y, LINE, 13.5, g, pal.muted);
        if let Some(s) = &stage {
            let part = if let Stage::Download(n) = s { *n as f32 / r.size.max(1) as f32 } else { 1.0 };
            form::progress(&p, &pal, body.left(), y + state_h + 8.0, body.width(), part);
        }
        match clicked.map(|i| acts[i]) {
            Some("get") => self.update_get(&ctx),
            Some("cancel") => if let Some(f) = &self.upd.fetch { f.cancel(); self.upd.open = false; },
            Some("restart") => self.update_restart(&ctx),
            Some("page") => { self.upd.open = false; if let Err(e) = super::print::open_with_system(std::path::Path::new(RELEASES_URL)) { self.show_toast(&e.to_string(), true); } }
            Some("skip") => { self.store.set(SKIP_KEY, &r.version); (self.upd.open, self.upd.found) = (false, None); self.upd.next = Some(Instant::now() + AGAIN); }
            Some(_) => self.upd.open = false,
            None => if close { self.upd.open = false; },
        }
        if news && !self.upd.open { (self.upd.news, self.upd.scroll) = (None, 0.0); }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn once_a_day_and_not_never() {
        let t = 1_800_000_000;
        assert!(due(None, t) && due(Some("x"), t));
        assert!(!due(Some(&t.to_string()), t + DAY - 1) && due(Some(&t.to_string()), t + DAY));
        // the clock was years ahead at the last check
        assert!(due(Some(&(t + 400 * DAY).to_string()), t));
    }

    fn release(version: &str) -> Release { Release { version: version.into(), size: 5, notes: "New".into(), ..Default::default() } }

    #[test]
    fn a_version_that_was_skipped_comes_back_only_when_asked_for() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.store.set(SKIP_KEY, "9.1.0");
        a.update_answer(Ok(Some(release("9.1.0"))), false);
        assert!(a.upd.found.is_none() && !a.upd.offer);
        a.update_answer(Ok(Some(release("9.2.0"))), false);
        assert!(a.upd.found.take().is_some_and(|r| r.version == "9.2.0") && a.upd.offer && !a.upd.open);
        a.update_answer(Ok(Some(release("9.1.0"))), true);
        assert!(a.upd.found.is_some() && a.upd.open);
        assert!(!due(a.store.get(CHECKED_KEY), now()));
    }

    #[test]
    fn a_version_comes_without_a_question() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let found = |a: &mut RsApp| { a.upd = Updates { found: Some(release("9.1.0")), quiet: true, ..Default::default() }; a.store.remove(CHECKED_KEY); };
        // the download broke off: no word, and the next check is not a day away
        for _ in 0..5 {
            found(&mut a);
            a.update_end(Stage::Failed("x".into(), false));
            assert!(a.upd.found.is_none() && !a.upd.offer && a.store.get(CHECKED_KEY).is_none() && a.toast.is_none());
        }
        // a package that does not work: after three times the dialog says so
        for n in 1..=update::ENOUGH {
            found(&mut a);
            assert!(a.update_alone());
            a.update_end(Stage::Failed("x".into(), true));
            assert_eq!((update::failures(&a.store, "9.1.0"), a.upd.offer), (n, n == update::ENOUGH));
        }
        assert!(a.upd.failed.is_some() && a.store.get(CHECKED_KEY).is_some() && !a.update_alone());
        a.upd.found = Some(release("9.2.0"));
        assert!(a.update_alone());
        a.s.auto_install = false;
        assert!(!a.update_alone());
        // switched off on the way
        found(&mut a);
        a.update_unwanted();
        assert!(a.upd.found.is_none() && !a.upd.quiet);
    }

    #[test]
    fn what_is_new_is_shown_once() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let v = super::super::settings_view::APP_VERSION;
        a.store.set(NEWS_KEY, &format!("{v}\nNew\n• x"));
        a.update_done(v);
        assert!(a.upd.news.take().is_some_and(|r| r.version == v && r.notes == "New\n• x") && a.toast.is_none());
        a.update_done(v);
        assert!(a.upd.news.is_none() && a.toast.is_some());
        // notes of another version
        a.store.set(NEWS_KEY, "9.9.9\nNew");
        a.update_done(v);
        assert!(a.upd.news.is_none() && a.store.get(NEWS_KEY).is_none());
    }

    #[test]
    fn an_error_is_shown_only_when_asked_for() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.update_answer(Err("No internet connection, or the site cannot be reached".into()), false);
        assert!(a.upd.answer.is_none() && a.upd.found.is_none() && a.store.get(CHECKED_KEY).is_none());
        a.update_answer(Err("No internet connection, or the site cannot be reached".into()), true);
        assert!(matches!(a.upd.answer, Some(Err(_))));
        a.update_answer(Ok(None), true);
        assert!(matches!(a.upd.answer, Some(Ok(()))));
        // a click while the daily check is under way
        a.upd.asking = Some((channel().1, false));
        a.update_check(&egui::Context::default(), true);
        assert!(a.upd.asking.as_ref().is_some_and(|x| x.1));
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! "Download online games": the public games of an account on Lichess or Chess.com are opened as a new database,
//! which can be saved as PGN, or kept in a file that is brought up to date with a click (src/accounts.rs). The download
//! itself is in src/online.rs.

use egui::{Pos2, Rect, Vec2};

use super::form;
use super::RsApp;
use crate::accounts::{self, Account};
use crate::i18n::{t, tn, tv};
use crate::online;
use crate::widgets::Kit;

const MAXES: [u32; 7] = [50, 100, 200, 500, 1000, 2000, 5000];
const STORE_KEY: &str = "rsbase.online";

/// An update of the accounts, or a first download on its way into its file
pub struct Sync {
    queue: Vec<Account>,
    now: Option<Account>,
    fetch: Option<online::Fetch>,
    got: Option<String>,
    new: usize,
    failed: Option<String>,
    /// the changes to the open file were sent to be saved
    saving: bool,
    /// open the file afterwards
    open: bool,
}

pub struct OnlineDlg { site: String, user: String, max: u32, speed: String, status: String, keep: bool, open: Option<&'static str>, fetch: Option<online::Fetch>, focus: bool }

fn speeds() -> Vec<(String, String)> {
    [("", "All speeds"), ("bullet", "Bullet"), ("blitz", "Blitz"), ("rapid", "Rapid"), ("classical", "Classical"), ("correspondence", "Correspondence / daily")]
        .iter().map(|(k, l)| (k.to_string(), t(l))).collect()
}
fn sites() -> Vec<(String, String)> { vec![("lichess".into(), t("Lichess")), ("chesscom".into(), t("Chess.com"))] }
fn maxes() -> Vec<(String, String)> { MAXES.iter().map(|n| (n.to_string(), crate::i18n::tv("Last {n} games", &[("n", &n.to_string())]))).collect() }
/// The name of a study: the tag for it, or what stands before the name of the first chapter in the event
fn study_name(pgn: &str) -> String {
    let first = online::split_games(pgn).first().copied().unwrap_or("");
    let event = online::header(first, "Event").unwrap_or("").split(": ").next().unwrap_or("");
    let name = online::header(first, "StudyName").unwrap_or(event).trim();
    if name.is_empty() { t("Lichess study") } else { name.chars().take(60).collect() }
}
fn label_of(opts: &[(String, String)], v: &str) -> String { opts.iter().find(|o| o.0 == v).map(|o| o.1.clone()).unwrap_or_default() }

impl RsApp {
    pub(super) fn open_online(&mut self) {
        let last: serde_json::Value = serde_json::from_str(self.store.get(STORE_KEY).unwrap_or("{}")).unwrap_or_default();
        let site = if last["site"] == "chesscom" { "chesscom" } else { "lichess" }.to_string();
        let user = last["user"].as_str().unwrap_or("").to_string();
        let max = last["max"].as_u64().map(|x| x as u32).filter(|x| MAXES.contains(x)).unwrap_or(200);
        let speed = last["speed"].as_str().filter(|s| online::valid_speed(s)).unwrap_or("").to_string();
        self.jobs.online = Some(OnlineDlg { site, user, max, speed, status: String::new(), keep: last["keep"].as_bool().unwrap_or(true), open: None, fetch: None, focus: true });
    }

    /// The same dialog with a link to a Lichess study or game that was pasted on the board
    pub(super) fn open_link(&mut self, link: &str) {
        self.open_online();
        if let Some(d) = self.jobs.online.as_mut() { d.user = link.trim().to_string(); }
    }

    fn online_start(&mut self, ctx: &egui::Context) {
        let Some(d) = self.jobs.online.as_mut() else { return };
        if d.fetch.is_some() { return; }
        let name = d.user.trim().to_string();
        if online::link(&name).is_some() {
            d.status = t("Downloading…");
            let c = ctx.clone();
            d.fetch = Some(online::Fetch::link(name, move || c.request_repaint()));
            return;
        }
        if !online::valid_user(&name) { d.status = t("The user name must be 2-30 characters (letters, digits, _ and -)."); return; }
        d.status = if d.site == "chesscom" { t("Downloading… Chess.com games are fetched month by month, so this can take a while.") } else { t("Downloading…") };
        let c = ctx.clone();
        d.fetch = Some(online::Fetch::start(d.site.clone(), name, d.max, d.speed.clone(), move || c.request_repaint()));
    }

    /// Every frame: opens a finished download as a database.
    pub(super) fn online_tick(&mut self, ctx: &egui::Context) {
        let Some(d) = self.jobs.online.as_mut() else { return };
        let Some(f) = &d.fetch else { return };
        // the new file goes the same way as an update, which has to end first
        let Some(res) = (if self.jobs.sync.is_some() { None } else { f.try_take() }) else { ctx.request_repaint_after(std::time::Duration::from_millis(200)); return };
        d.fetch = None;
        match res {
            Err(e) => d.status = crate::i18n::t_err(&e),
            Ok(text) if online::link(&d.user).is_some() => {
                let game = matches!(online::link(&d.user), Some(online::Link::Game(_)));
                self.jobs.online = None;
                self.view = if game { super::View::Analysis } else { super::View::Database };
                if game { self.open_pgn_text(&text, ""); } else { self.db_open_text(ctx, format!("{}.pgn", study_name(&text)), text); }
            }
            Ok(text) => {
                let name = d.user.trim().to_string();
                let v = serde_json::json!({ "site": d.site, "user": name, "max": d.max, "speed": d.speed, "keep": d.keep });
                let site = if d.site == "chesscom" { t("Chess.com") } else { t("Lichess") };
                let sp = if d.speed.is_empty() { String::new() } else { format!(" ({})", label_of(&speeds(), &d.speed)) };
                let label = format!("{site} - {name}{sp}.pgn");
                let (keep, a) = (d.keep, Account { path: accounts::file_for(&d.site, &name, &d.speed), site: d.site.clone(), user: name, speed: d.speed.clone(), ..Default::default() });
                self.jobs.online = None;
                self.store.set(STORE_KEY, &v.to_string());
                self.view = super::View::Database;
                if keep {
                    let a = self.accounts().into_iter().find(|x| x.path == a.path).unwrap_or(a);
                    self.jobs.sync = Some(Sync { queue: vec![], now: Some(a), fetch: None, got: Some(text), new: 0, failed: None, saving: false, open: true });
                    return;
                }
                self.db_open_text(ctx, label, text);
            }
        }
    }

    pub(super) fn accounts(&self) -> Vec<Account> { accounts::parse(self.store.get(accounts::STORE_KEY)) }

    /// Downloads the new games of one account, or of all of them
    pub(super) fn sync_start(&mut self, path: Option<&str>) {
        if self.jobs.sync.is_some() { return; }
        // a file that the user took off the list is not updated any more
        let lib = self.library_files();
        let queue: Vec<Account> = self.accounts().into_iter().filter(|a| path.map_or(lib.contains(&a.path), |p| a.path == p)).rev().collect();
        if queue.is_empty() { return; }
        self.jobs.sync = Some(Sync { queue, now: None, fetch: None, got: None, new: 0, failed: None, saving: false, open: false });
    }

    /// Every frame: one account after the other
    pub(super) fn sync_tick(&mut self, ctx: &egui::Context) {
        let Some(mut s) = self.jobs.sync.take() else { return };
        if s.now.is_none() {
            let Some(a) = s.queue.pop() else { self.sync_done(&s); return };
            let c = ctx.clone();
            s.fetch = Some(online::Fetch::update(&a, move || c.request_repaint()));
            s.now = Some(a);
        }
        if let Some(f) = &s.fetch {
            match f.try_take() {
                None => { ctx.request_repaint_after(std::time::Duration::from_millis(200)); self.jobs.sync = Some(s); return; }
                Some(Ok(text)) => { s.fetch = None; s.got = Some(text); }
                Some(Err(e)) => { s.fetch = None; s.now = None; s.failed = Some(crate::i18n::t_err(&e)); }
            }
        }
        if let (Some(a), Some(text)) = (s.now.as_mut(), s.got.as_ref()) {
            let shown = self.db.total > 0 && self.db.kind == "user" && self.db_path() == a.path;
            // Changes to the open file go in first, or the two would overwrite each other. New games change the numbers of
            // the others, so whatever goes by the numbers ends first too.
            let unsaved = self.db_unsaved() > 0 || self.db_saving();
            if shown && (unsaved || self.db_numbers_in_use()) {
                if unsaved && !self.db_saving() {
                    if std::mem::replace(&mut s.saving, true) {
                        // they could not be saved: the message says why, and the next update brings the games
                        s.failed = Some(self.toast.as_ref().map_or_else(|| t("Unsaved changes"), |x| x.0.clone()));
                        (s.now, s.got, s.saving) = (None, None, false);
                    } else { self.db_flush("stay"); }
                }
                ctx.request_repaint_after(std::time::Duration::from_millis(100));
                self.jobs.sync = Some(s);
                return;
            }
            let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|x| x.as_secs() as i64).unwrap_or(0);
            match accounts::store(a, text, now) {
                Ok(n) => {
                    s.new += n;
                    let mut all = self.accounts();
                    match all.iter_mut().find(|x| x.path == a.path) { Some(x) => *x = a.clone(), None => all.push(a.clone()) }
                    self.store.set(accounts::STORE_KEY, &serde_json::to_string(&all).unwrap_or_default());
                    self.db_add_library(&a.path.clone());
                    if s.open || (shown && n > 0) { let home = self.db.at_home && !s.open; self.db_open(ctx, &a.path.clone(), "user"); self.db.at_home = home; }
                }
                Err(e) => s.failed = Some(tv("Could not save: {message}", &[("message", &e)])),
            }
            (s.now, s.got, s.saving) = (None, None, false);
        }
        ctx.request_repaint();
        self.jobs.sync = Some(s);
    }

    fn sync_done(&mut self, s: &Sync) {
        match &s.failed {
            Some(e) => self.show_toast(e, true),
            None if s.new == 0 => self.show_toast(&t("No new games"), false),
            None => self.show_toast(&tn("{n} new game", "{n} new games", s.new as i64, &[]), false),
        }
    }

    /// The second line of an account in the list of databases
    pub(super) fn account_detail(&self, a: &Account) -> String {
        let mut v = vec![if a.site == "chesscom" { t("Chess.com") } else { t("Lichess") }, a.user.clone()];
        if !a.speed.is_empty() { v.push(label_of(&speeds(), &a.speed)); }
        if self.jobs.sync.as_ref().and_then(|s| s.now.as_ref()).is_some_and(|x| x.path == a.path) { v.push(t("Downloading…")); }
        else if a.checked > 0 { let (y, m, d) = super::modes::civil(a.checked.div_euclid(86400)); v.push(tv("updated {ago}", &[("ago", &format!("{y:04}-{m:02}-{d:02}"))])); }
        v.join(" · ")
    }

    /// The dialog: user name, site, speed, number of games, and the status
    pub(super) fn online_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.jobs.online.take() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 460.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let col = ((iw - 14.0) / 2.0).floor();
        let busy = d.fetch.is_some();
        let link = online::link(&d.user);
        let (linked, one_game) = (link.is_some(), matches!(link, Some(online::Link::Game(_))));
        let note = if one_game && d.status.is_empty() { t("A Lichess game: it opens on the board.") } else if linked && d.status.is_empty() { t("A Lichess study: its chapters open as a database, with their variations, comments and arrows. “Save as…” keeps them on this computer.") } else if d.status.is_empty() { if d.keep { t("Public games are downloaded; no login needed. The database stays in your list, where a click adds the games you have played since.") } else { t("Public games are downloaded; no login needed. They open as a new database that you can save as PGN.") } } else { d.status.clone() };
        let note_h = form::small_para_height(&p0, &pal, iw, &note);
        let keep_text = t("Keep these games and update them later");
        let keep_h = form::check_height(&p0, &pal, &keep_text, iw);
        let body_h = form::FIELD_H * 3.0 + 12.0 * 4.0 + 2.0 + keep_h + note_h;
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "online", &t("Download online games"), w, body_h, &[t("Cancel"), t("Download")]);
        if close && d.open.is_some() { close = false; d.open = None; }
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        let enter;
        let (site_r, speed_r, max_r);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            if d.open.is_some() || busy { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            let top = form::label(&p, &pal, x, y, &t("User name, or link to a Lichess game or study"));
            let r = Rect::from_min_size(Pos2::new(x, top), Vec2::new(iw, 32.0));
            enter = form::text_field(&mut kit, &p, r, "online-user", &mut d.user, &t("User name"), 120, std::mem::take(&mut d.focus));
            // the choices below are about the games of a player
            if linked { kit.ui.disable(); }
            y += form::FIELD_H + 12.0;
            let (c1, r1) = form::select_field(&mut kit, &p, x, y, col, "online-site", &t("Site"), &label_of(&sites(), &d.site), d.open == Some("site"));
            let (c2, r2) = form::select_field(&mut kit, &p, x + col + 14.0, y, col, "online-speed", &t("Speed"), &label_of(&speeds(), &d.speed), d.open == Some("speed"));
            y += form::FIELD_H + 12.0;
            let (c3, r3) = form::select_field(&mut kit, &p, x, y, col, "online-max", &t("Number of games"), &label_of(&maxes(), &d.max.to_string()), d.open == Some("max"));
            y += form::FIELD_H + 12.0 + 2.0;
            if form::check(&mut kit, &p, x, y, iw, "online-keep", &keep_text, d.keep).0 { d.keep = !d.keep; }
            y += keep_h + 12.0;
            form::small_para(&p, &pal, x, y, iw, &note, None);
            if c1 { d.open = Some("site"); }
            if c2 { d.open = Some("speed"); }
            if c3 { d.open = Some("max"); }
            (site_r, speed_r, max_r) = (r1, r2, r3);
        }
        self.svg = svg;
        if let Some(which) = d.open {
            let (anchor, opts, cur) = match which { "site" => (site_r, sites(), d.site.clone()), "speed" => (speed_r, speeds(), d.speed.clone()), _ => (max_r, maxes(), d.max.to_string()) };
            let mut shut = false;
            if let Some(v) = form::select_popup(ui, full, &pal, anchor, &opts, &cur, "online-pop", &mut shut) {
                match which { "site" => d.site = v, "speed" => d.speed = v, _ => d.max = v.parse().unwrap_or(200) }
            }
            if shut { d.open = None; }
        }
        let go = clicked == Some(1) || (enter && d.open.is_none());
        let cancel = close || clicked == Some(0);
        self.jobs.online = Some(d);
        if go { let c = ui.ctx().clone(); self.online_start(&c); }
        // closing the dialog drops the download; its thread ends by itself and the result is ignored
        if cancel { self.jobs.online = None; }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_study_opens_as_a_database_under_its_name() {
        assert_eq!(study_name("[Event \"My lines: Chapter 1\"]\n\n1. e4 *"), "My lines");
        assert_eq!(study_name("[Event \"x\"]\n[StudyName \"Endings: rooks\"]\n\n1. e4 *"), "Endings: rooks");
        assert_eq!(study_name("[Event \"\"]\n\n1. e4 *"), "Lichess study");
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let link = "https://lichess.org/study/aB3dEf9h/ijklmnop";
        crate::app::tabs::tests::draw(vec![egui::Event::Paste(link.into())], (900.0, 600.0), |ui| a.keyboard(ui.ctx()));
        let d = a.jobs.online.as_mut().unwrap();
        assert_eq!((d.user.as_str(), d.fetch.is_some()), (link, false));   // nothing is fetched before the button
        d.fetch = Some(online::Fetch::ready("[Event \"S: 1\"]\n\n1. c4 *"));
        a.online_tick(&egui::Context::default());
        assert!(a.jobs.online.is_none() && a.jobs.sync.is_none());
        a.open_link("lichess.org/aB3dEf9h/black");
        a.jobs.online.as_mut().unwrap().fetch = Some(online::Fetch::ready("[Event \"x\"]\n[White \"Anna\"]\n[Result \"1-0\"]\n\n1. c4 c5 1-0"));
        a.online_tick(&egui::Context::default());
        assert!(a.jobs.online.is_none() && a.in_analysis());
        assert_eq!((a.game.header("White"), a.game.mainline().len()), (Some("Anna"), 2));
        drop(a);
    }

    /// New games go into the open file only when nothing is left that knows its games by number, and a first download
    /// that ends meanwhile waits for the update.
    #[test]
    fn an_update_waits_for_the_open_list() {
        let (mut a, dir) = crate::app::tabs::tests::app();
        let ctx = egui::Context::default();
        let file = dir.join("a.pgn").to_string_lossy().to_string();
        std::fs::write(&file, "[Event \"old\"]\n\n1. e4 *\n").unwrap();
        let text = || std::fs::read_to_string(&file).unwrap();
        let sync = || Some(Sync { queue: vec![], now: Some(Account { path: file.clone(), site: "lichess".into(), ..Default::default() }), fetch: None, got: Some("[Event \"new\"]\n\n1. d4 *".into()), new: 0, failed: None, saving: false, open: false });
        a.db_shown_for_test(&file);
        a.jobs.sync = sync();
        a.db.wait = Some(("Similar positions".into(), String::new()));
        a.open_online();
        a.jobs.online.as_mut().unwrap().fetch = Some(online::Fetch::ready("[Event \"first\"]\n\n1. c4 *"));
        for _ in 0..3 { a.online_tick(&ctx); a.sync_tick(&ctx); }
        assert!(!text().contains("new") && a.jobs.sync.as_ref().is_some_and(|s| s.now.is_some()) && a.jobs.online.is_some(), "it did not wait");
        a.db.wait = None;
        for _ in 0..3 { a.sync_tick(&ctx); }
        assert!(text().starts_with("[Event \"new\"]") && a.jobs.sync.is_none());
        a.online_tick(&ctx);
        assert!(a.jobs.online.is_none() && a.jobs.sync.is_some());
        // changes that cannot be saved (there is no core here) end the update instead of being tried for ever
        a.jobs.sync = sync();
        a.db.unsaved = 1;
        for _ in 0..4 { a.sync_tick(&ctx); }
        assert!(a.jobs.sync.is_none() && a.toast.as_ref().is_some_and(|x| x.2));
        drop(a);
    }
}

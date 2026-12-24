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

    fn online_start(&mut self, ctx: &egui::Context) {
        let Some(d) = self.jobs.online.as_mut() else { return };
        if d.fetch.is_some() { return; }
        let name = d.user.trim().to_string();
        if !online::valid_user(&name) { d.status = t("The user name must be 2-30 characters (letters, digits, _ and -)."); return; }
        d.status = if d.site == "chesscom" { t("Downloading… Chess.com games are fetched month by month, so this can take a while.") } else { t("Downloading…") };
        let c = ctx.clone();
        d.fetch = Some(online::Fetch::start(d.site.clone(), name, d.max, d.speed.clone(), move || c.request_repaint()));
    }

    /// Every frame: opens a finished download as a database.
    pub(super) fn online_tick(&mut self, ctx: &egui::Context) {
        let Some(d) = self.jobs.online.as_mut() else { return };
        let Some(f) = &d.fetch else { return };
        let Some(res) = f.try_take() else { ctx.request_repaint_after(std::time::Duration::from_millis(200)); return };
        d.fetch = None;
        match res {
            Err(e) => d.status = crate::i18n::t_err(&e),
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
                    self.jobs.sync = Some(Sync { queue: vec![], now: Some(a), fetch: None, got: Some(text), new: 0, failed: None, open: true });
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
        self.jobs.sync = Some(Sync { queue, now: None, fetch: None, got: None, new: 0, failed: None, open: false });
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
            // changes to the open file go in first, or the two would overwrite each other
            if shown && (self.db_unsaved() > 0 || self.db_saving()) {
                if !self.db_saving() { self.db_flush("stay"); }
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
            s.now = None;
            s.got = None;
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
        let note = if d.status.is_empty() { if d.keep { t("Public games are downloaded; no login needed. The database stays in your list, where a click adds the games you have played since.") } else { t("Public games are downloaded; no login needed. They open as a new database that you can save as PGN.") } } else { d.status.clone() };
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
            let top = form::label(&p, &pal, x, y, &t("User name"));
            let r = Rect::from_min_size(Pos2::new(x, top), Vec2::new(iw, 32.0));
            enter = form::text_field(&mut kit, &p, r, "online-user", &mut d.user, &t("User name"), 30, std::mem::take(&mut d.focus));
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

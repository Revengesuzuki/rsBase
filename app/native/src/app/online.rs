//! "Download online games": the public games of an account on Lichess or Chess.com are opened as a new database,
//! which can be saved as PGN. The download itself is in src/online.rs.

use egui::{Pos2, Rect, Vec2};

use super::form;
use super::RsApp;
use crate::i18n::t;
use crate::online;
use crate::widgets::Kit;

const MAXES: [u32; 7] = [50, 100, 200, 500, 1000, 2000, 5000];
const STORE_KEY: &str = "rsbase.online";

pub struct OnlineDlg { site: String, user: String, max: u32, speed: String, status: String, open: Option<&'static str>, fetch: Option<online::Fetch>, focus: bool }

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
        self.jobs.online = Some(OnlineDlg { site, user, max, speed, status: String::new(), open: None, fetch: None, focus: true });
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
                let v = serde_json::json!({ "site": d.site, "user": name, "max": d.max, "speed": d.speed });
                let site = if d.site == "chesscom" { t("Chess.com") } else { t("Lichess") };
                let sp = if d.speed.is_empty() { String::new() } else { format!(" ({})", label_of(&speeds(), &d.speed)) };
                let label = format!("{site} - {name}{sp}.pgn");
                self.jobs.online = None;
                self.store.set(STORE_KEY, &v.to_string());
                self.view = super::View::Database;
                self.db_open_text(ctx, label, text);
            }
        }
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
        let note = if d.status.is_empty() { t("Public games are downloaded; no login needed. They open as a new database that you can save as PGN.") } else { d.status.clone() };
        let note_h = form::small_para_height(&p0, &pal, iw, &note);
        let body_h = form::FIELD_H * 3.0 + 12.0 * 3.0 + 2.0 + note_h;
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

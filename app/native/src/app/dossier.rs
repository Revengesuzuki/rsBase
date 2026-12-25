// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The player dossier, from all games of a player in the open database: Elo and performance by year, tournaments,
//! results by opening with each colour, the most frequent first moves, weak and strong openings, and the playing
//! style. The numbers come from the C++ core (rsdb "report" and "style").

use egui::{Color32, Pos2, Rect, Vec2};

use super::RsApp;
use crate::wheel::DialogScroll as _;
use crate::gfx;
use crate::i18n::{local_san, t, tn, tv};
use crate::pattern::Mask;
use crate::style::{self, Style};
use crate::theme::{self, Palette};
use crate::widgets::Kit;

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct W4 { pub n: u64, pub w: u64, pub d: u64, pub l: u64 }

impl W4 {
    pub fn pct(&self) -> Option<i64> { let t = self.w + self.d + self.l; if t == 0 { None } else { Some((((self.w as f64 + self.d as f64 / 2.0) / t as f64) * 100.0).round() as i64) } }
}

#[derive(Clone, Debug, Default)]
pub struct Side { pub tot: W4, pub eco: Vec<(String, W4)>, pub line: Vec<(String, W4)> }

#[derive(Clone, Debug, Default)]
pub struct Year { pub year: i32, pub n: u64, pub score: f64, pub peak: u32, pub elo: u32, pub tpr: u32 }

#[derive(Clone, Debug, Default)]
pub struct Event { pub name: String, pub year: i32, pub n: u64, pub score: f64, pub opp: u32, pub tpr: u32 }

#[derive(Clone, Debug, Default)]
pub struct Report { pub name: String, pub first: i32, pub last: i32, pub elo: u32, pub w: Side, pub b: Side, pub years: Vec<Year>, pub events: Vec<Event>,
    /// other names that match, with their games
    pub others: Vec<(String, u64)> }

/// The question before the dossier: a name, with the two players of the selected game as shortcuts
#[derive(Clone, Debug)]
pub struct DossierAsk { pub name: String, pub quick: Vec<String>, pub focus: bool }

#[derive(Clone, Debug)]
pub struct Dossier { pub query: String, pub rep: Report, pub style: Option<Result<Style, String>>, pub content_h: f32 }

pub fn parse_report(rows: &[Vec<String>], info: &[String], query: &str) -> Report {
    let mut r = Report { name: info.first().filter(|x| !x.is_empty()).cloned().unwrap_or_else(|| query.to_string()), ..Default::default() };
    let num = |s: Option<&String>| s.and_then(|x| x.parse::<f64>().ok()).unwrap_or(0.0);
    r.first = num(info.get(1)) as i32; r.last = num(info.get(2)) as i32; r.elo = num(info.get(3)) as u32;
    for f in rows {
        let g = |i: usize| num(f.get(i));
        let w4 = |i: usize| W4 { n: g(i) as u64, w: g(i + 1) as u64, d: g(i + 2) as u64, l: g(i + 3) as u64 };
        match f.first().map(|s| s.as_str()) {
            Some("year") => r.years.push(Year { year: g(1) as i32, n: g(2) as u64, score: g(3) / 2.0, peak: g(4) as u32, elo: g(5) as u32, tpr: g(6) as u32 }),
            Some("name") => { let n = f.get(1).cloned().unwrap_or_default(); if n != r.name { r.others.push((n, g(2) as u64)); } }
            Some("event") => r.events.push(Event { name: f.get(1).cloned().unwrap_or_default(), year: g(2) as i32, n: g(3) as u64, score: g(4) / 2.0, opp: g(5) as u32, tpr: g(6) as u32 }),
            Some(kind @ ("tot" | "eco" | "line")) => {
                let side = match f.get(1).map(|s| s.as_str()) { Some("w") => &mut r.w, Some("b") => &mut r.b, _ => continue };
                match kind { "tot" => side.tot = w4(2), "eco" => side.eco.push((f.get(2).cloned().unwrap_or_default(), w4(3))), _ => side.line.push((f.get(2).cloned().unwrap_or_default(), w4(3))) }
            }
            _ => {}
        }
    }
    r
}

/// "e4 e5 Nf3" → "1.e4 e5 2.Nf3" with the piece letters of the interface language
fn number_line(line: &str) -> String {
    line.split(' ').filter(|m| !m.is_empty()).enumerate().map(|(i, m)| if i % 2 == 1 { local_san(m) } else { format!("{}.{}", i / 2 + 1, local_san(m)) }).collect::<Vec<_>>().join(" ")
}

fn fmt_score(x: f64) -> String { if x.fract() != 0.0 { format!("{}½", if x.floor() == 0.0 { String::new() } else { (x.floor() as i64).to_string() }) } else { (x as i64).to_string() } }

/// A bar of 70×7 with the shares of the three results
pub(super) fn rep_bar(p: &egui::Painter, pal: &Palette, x: f32, cy: f32, v: &W4) {
    let r = Rect::from_min_size(Pos2::new(x, (cy - 3.5).round()), Vec2::new(70.0, 7.0));
    gfx::fill_rect(p, r, 3.5, pal.line);
    let tot = (v.w + v.d + v.l).max(1) as f32;
    let mut sx = r.left();
    let mut shape = vec![];
    for (k, c) in [(v.w, theme::rgb(0xec, 0xeb, 0xe4)), (v.d, theme::rgb(0x89, 0x91, 0x99)), (v.l, theme::rgb(0x1e, 0x22, 0x27))] {
        let w = r.width() * k as f32 / tot;
        if w > 0.0 { shape.push((Rect::from_min_size(Pos2::new(sx, r.top()), Vec2::new(w, 7.0)), c)); }
        sx += w;
    }
    let clip = p.clip_rect().intersect(r);
    let pc = p.with_clip_rect(clip);
    for (i, (sr, c)) in shape.iter().enumerate() {
        let nw = if i == 0 { 3 } else { 0 };
        let ne = if i + 1 == shape.len() { 3 } else { 0 };
        pc.rect_filled(*sr, egui::CornerRadius { nw, sw: nw, ne, se: ne }, *c);
    }
}

/// "strong" or "weak spot", from as many games as the preparation asks for
fn tag(v: &W4) -> Option<(String, bool)> {
    let p = v.pct()?;
    if v.n < 5 { return None; }
    if p <= 40 { Some((t("weak spot"), true)) } else if p >= 65 { Some((t("strong"), false)) } else { None }
}

pub(super) fn gold(pal: &Palette) -> Color32 { if pal.dark { theme::rgb(0xc6, 0xc0, 0xb6) } else { theme::rgb(0x4a, 0x47, 0x41) } }

/// What a click in the dossier does
enum Act { None, All, Prep, Eco(char, String), Event(String, i32), Name(String), Game(u32, i64), Copy }

const LH: f32 = 13.0 * 1.45;
const ROW: f32 = 4.0 + LH + 4.0;

impl RsApp {
    pub(super) fn open_dossier_dialog(&mut self) {
        let sel = self.db.selected.and_then(|i| self.db.rows.get(&i));
        let quick: Vec<String> = sel.map(|r| [r.white().to_string(), r.black().to_string()].into_iter().filter(|x| !x.is_empty() && x != "?").collect()).unwrap_or_default();
        let guess = self.mask_player();
        self.db.dossier_ask = Some(DossierAsk { name: guess, quick, focus: true });
    }

    pub(super) fn dossier_show(&mut self, name: &str) {
        self.db.dossier = None;
        self.db_report_request(name.to_string());
    }

    pub(super) fn report_answer(&mut self, query: String, r: Result<crate::rsdb::Reply, String>) {
        let r = match r { Ok(r) => r, Err(e) => { self.show_toast(&tv("Could not build the report: {message}", &[("message", &e)]), true); return; } };
        let rep = parse_report(&r.rows, &r.info, &query);
        if rep.w.tot.n + rep.b.tot.n == 0 { self.show_toast(&tv("No games of “{name}” in this database", &[("name", &query)]), true); return; }
        self.db.dossier = Some(Dossier { query: query.clone(), rep, style: None, content_h: 640.0 });
        self.db_style_request(query);
    }

    pub(super) fn style_answer(&mut self, query: String, r: Result<crate::rsdb::Reply, String>) {
        let Some(d) = self.db.dossier.as_mut() else { return };
        if d.query != query { return; }
        d.style = Some(r.map(|r| style::parse(&r.rows, &r.info)));
    }

    /// Lists games that a dossier, a crosstable or a preparation counted: those of the mask in the whole database, so
    /// nothing else that was searched for stays
    pub(super) fn dossier_filter(&mut self, m: Mask, fen: Option<String>) {
        self.db.dossier = None;
        self.db.mask = Some(m);
        self.db.pos_filter = fen;
        self.db.pattern = None;
        self.db.mq = None;
        self.db.search.clear();
        self.db.result = 0;
        self.db.index = None;
        self.db_apply_filter();
    }

    /// The dialog that asks for the player
    pub(super) fn dossier_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.dossier_ask.clone() else { return };
        let pal = self.pal;
        let w = 460.0f32.min(full.width() - 40.0);
        let para = t("Every game of this player in the database: Elo and performance by year, tournaments, results by opening with each colour, the first moves played, where the player scores badly, and the style of the games (risk, draws, length, endgames, sacrifices).");
        let pl = 12.5 * 1.45;
        let g = gfx::galley_lines(&ui.painter().clone(), &para, gfx::font(12.5, 400), pal.muted, w - 42.0, pl);
        let quick_h = if d.quick.is_empty() { 0.0 } else { 10.0 + 28.0 };
        let body_h = 55.0 + quick_h + 14.0 + g.rows.len() as f32 * pl;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "dossier-ask", &t("Player dossier"), w, body_h, &[t("Cancel"), t("Show dossier")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let enter;
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let y;
            (enter, y) = player_field(&mut kit, &p, body, &t("Player"), "dossier-name", &mut d.name, &d.quick, &mut d.focus);
            gfx::paint_lines(&p, body.left(), y + 14.0, pl, 12.5, g, pal.muted);
        }
        self.svg = svg;
        if clicked == Some(1) || enter {
            let v = d.name.trim().to_string();
            if v.is_empty() { self.db.dossier_ask = Some(d); return; }
            self.db.dossier_ask = None;
            self.dossier_show(&v);
            return;
        }
        self.db.dossier_ask = if close || clicked == Some(0) { None } else { Some(d) };
    }

    /// The dialog with the dossier; its content scrolls
    pub(super) fn dossier_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.dossier.clone() else { return };
        let pal = self.pal;
        let title = tv("Player dossier: {name}", &[("name", &d.rep.name)]);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "dossier", &title, 860.0, d.content_h, &[t("Close")]);
        let mut act = Act::None;
        let mut svg = std::mem::take(&mut self.svg);
        let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body.expand2(Vec2::new(20.0, 16.0))));
        cui.set_clip_rect(body.expand2(Vec2::new(20.0, 16.0)));
        let content_h = egui::ScrollArea::vertical().id_salt("dossier-scroll").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
            let top = ui.cursor().min.y + 16.0;
            let p = ui.painter().clone();
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            let h = dossier_body(&mut kit, &p, &pal, body.left(), body.width(), top, &mut d, &mut act);
            kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(body.left(), top - 16.0), Vec2::new(body.width(), h + 32.0)), egui::Sense::hover());
            h
        }).inner;
        drop(cui);
        self.svg = svg;
        d.content_h = content_h;
        let name = d.rep.name.clone();
        let style_text = d.style.as_ref().and_then(|s| s.as_ref().ok()).map(style::text);
        self.db.dossier = Some(d);
        match act {
            Act::All => self.dossier_filter(Mask { white: name, any_color: true, exact: true, ..Default::default() }, None),
            Act::Prep => { self.db.dossier = None; self.open_prep_dialog(Some(name), None); }
            // the same tournament in another year has a row of its own
            Act::Event(ev, year) => { let y = year.max(0) as u32; self.dossier_filter(Mask { white: name, any_color: true, exact: true, event: ev, event_exact: true, year_from: y, year_to: y, ..Default::default() }, None); }
            Act::Name(n) => self.dossier_show(&n),
            Act::Eco(c, eco) => {
                self.dossier_filter(Mask { white: if c == 'w' { name.clone() } else { String::new() }, black: if c == 'b' { name } else { String::new() }, any_color: false, exact: true, eco_from: eco.clone(), eco_to: eco, ..Default::default() }, None);
            }
            Act::Game(gid, ply) => { self.db.dossier = None; self.db_open_gid(gid, ply); }
            Act::Copy => { if let Some(s) = style_text { ui.ctx().copy_text(s); self.show_toast(&t("Style report copied"), false); } }
            Act::None => {}
        }
        if close || clicked == Some(0) { self.db.dossier = None; }
    }
}

/// The field for a player's name, with the players of the selected game as buttons below it. Returns whether Enter was
/// pressed and where the next line starts.
#[allow(clippy::too_many_arguments)]
pub(super) fn player_field(kit: &mut Kit, p: &egui::Painter, body: Rect, title: &str, id: &'static str, name: &mut String, quick: &[String], focus: &mut bool) -> (bool, f32) {
    gfx::text_in_line(p, body.left(), body.top(), 18.0, title, gfx::font(12.5, 500), kit.pal.muted);
    let r = Rect::from_min_size(Pos2::new(body.left(), body.top() + 23.0), Vec2::new(body.width(), 32.0));
    let enter = super::form::text_field(kit, p, r, id, name, &t("Player name, e.g. Carlsen"), 80, std::mem::take(focus));
    if quick.is_empty() { return (enter, r.bottom()); }
    let at = r.bottom() + 10.0;
    let mut x = body.left();
    for (i, nm) in quick.iter().enumerate() {
        let label = gfx::ellipsize(p, nm, &gfx::font(12.5, 500), body.width() / 2.0 - 30.0);
        let (rsp, br) = kit.button(Pos2::new(x, at), 28.0, (id, i), None, &label, None, true, "");
        if rsp.clicked() { *name = nm.clone(); }
        x = br.right() + 8.0;
    }
    (enter, at + 28.0)
}

fn h3(p: &egui::Painter, pal: &Palette, x: f32, y: f32, text: &str) { gfx::text_in_line(p, x, y, 15.0 * 1.45, text, gfx::font(15.0, 600), pal.text); }
fn h4(p: &egui::Painter, pal: &Palette, x: f32, y: f32, text: &str) { gfx::text_in_line(p, x, y, 12.0 * 1.45, text, gfx::font(12.0, 600), pal.muted); }

/// A right-aligned number
fn num(p: &egui::Painter, right: f32, y: f32, text: &str, f: egui::FontId, c: Color32) {
    let w = gfx::text_width(p, text, f.clone());
    gfx::text_in_line(p, right - w, y, ROW, text, f, c);
}

/// Paints the whole dossier from the top and returns its height.
#[allow(clippy::too_many_arguments)]
fn dossier_body(kit: &mut Kit, p: &egui::Painter, pal: &Palette, x0: f32, w: f32, top: f32, d: &mut Dossier, act: &mut Act) -> f32 {
    let r = &d.rep;
    let mut y = top;
    // number of games, the years, and "List all games"
    let total = r.w.tot.n + r.b.tot.n;
    let mut sub = vec![];
    if r.elo > 0 { sub.push(tv("peak Elo {elo}", &[("elo", &r.elo.to_string())])); }
    if r.first > 0 { sub.push(if r.first == r.last { r.first.to_string() } else { format!("{}–{}", r.first, r.last) }); }
    let mut head = tn("{n} game", "{n} games", total as i64, &[]);
    if !sub.is_empty() { head = format!("{head} · {}", sub.join(" · ")); }
    let bl = t("List all games");
    let bw = 10.0 + gfx::text_width(p, &bl, gfx::font(12.5, 500)) + 10.0;
    let (resp, _) = kit.button(Pos2::new(x0 + w - bw.round(), y), 28.0, "dos-all", None, &bl, None, true, "");
    if resp.clicked() { *act = Act::All; }
    let pl = t("Prepare for this player");
    let pw = 10.0 + gfx::text_width(p, &pl, gfx::font(12.5, 500)) + 10.0;
    if kit.button(Pos2::new(x0 + w - bw.round() - 8.0 - pw.round(), y), 28.0, "dos-prep", None, &pl, None, true, "").0.clicked() { *act = Act::Prep; }
    let bw = bw + 8.0 + pw;
    gfx::text_in_line(p, x0, y, 28.0, &gfx::ellipsize(p, &head, &gfx::font(13.5, 400), w - bw - 20.0), gfx::font(13.5, 400), pal.muted);
    y += 28.0;
    if !r.others.is_empty() {
        y += 10.0;
        if let Some(n) = super::prep::other_names(kit, p, x0, w, &mut y, &r.others, "dos-name") { *act = Act::Name(n); }
    }
    // the Elo chart
    let pts: Vec<&Year> = r.years.iter().filter(|y| y.elo > 0 || y.peak > 0).collect();
    if pts.len() >= 2 {
        y += 10.0;
        let lf = gfx::font(12.0, 400);
        let mut lx = x0;
        p.circle_filled(Pos2::new(lx + 4.0, y + 8.7), 4.0, pal.text);
        let r1 = gfx::text_in_line(p, lx + 14.0, y, 17.4, &t("Elo (end of year)"), lf.clone(), pal.muted);
        lx = r1.right() + 14.0;
        p.circle_stroke(Pos2::new(lx + 4.0, y + 8.7), 3.5, egui::Stroke::new(1.0, pal.muted));
        gfx::text_in_line(p, lx + 14.0, y, 17.4, &t("Performance"), lf, pal.muted);
        y += 17.4;
        y += elo_chart(kit, p, pal, x0, y, w, &pts);
    }
    // tournaments, in an area of at most 230 that scrolls
    if !r.events.is_empty() {
        let evs = r.events.clone();
        let name_r = x0 + w - 5.0 - 70.0 - 10.0 - 80.0 - 10.0 - 90.0 - 10.0;
        let inner_h = 16.0 + 15.0 * 1.45 + 6.0 + ROW + evs.len() as f32 * ROW;
        let box_h = inner_h.min(230.0);
        let br = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, box_h));
        let mut cui = kit.ui.new_child(egui::UiBuilder::new().max_rect(br));
        cui.set_clip_rect(br.intersect(kit.ui.clip_rect()));
        let mut svg2 = std::mem::take(kit.svg);
        egui::ScrollArea::vertical().id_salt("dos-events").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
            let t0 = ui.cursor().min.y;
            let p = ui.painter().clone();
            let mut k2 = Kit { ui, pal, svg: &mut svg2 };
            let mut yy = t0 + 16.0;
            h3(&p, pal, x0, yy, &t("Tournaments"));
            yy += 15.0 * 1.45 + 6.0;
            let hf = gfx::font(12.0, 600);
            let cols = [x0 + 5.0 + 40.0, name_r, x0 + w - 5.0 - 70.0 - 10.0 - 80.0 - 10.0, x0 + w - 5.0 - 70.0 - 10.0, x0 + w - 5.0];
            num(&p, cols[0], yy, &t("Year"), hf.clone(), pal.muted);
            gfx::text_in_line(&p, x0 + 5.0 + 50.0, yy, ROW, &t("Event"), hf.clone(), pal.muted);
            num(&p, cols[2], yy, &t("Score"), hf.clone(), pal.muted);
            num(&p, cols[3], yy, &t("Opp. Elo"), hf.clone(), pal.muted);
            num(&p, cols[4], yy, &t("Perf."), hf, pal.muted);
            yy += ROW;
            let f = gfx::font(13.0, 400);
            for (i, e) in evs.iter().enumerate() {
                let rr = Rect::from_min_size(Pos2::new(x0, yy), Vec2::new(w, ROW));
                let resp = k2.hit(rr, ("dos-ev", i), true).on_hover_text(t("Show these games"));
                if resp.hovered() { p.rect_filled(rr, 0.0, pal.panel2); }
                if e.year > 0 { num(&p, cols[0], yy, &e.year.to_string(), f.clone(), pal.text); }
                let nm = gfx::ellipsize(&p, &e.name, &f, (name_r - (x0 + 55.0)).min(360.0));
                gfx::text_in_line(&p, x0 + 5.0 + 50.0, yy, ROW, &nm, f.clone(), pal.text);
                num(&p, cols[2], yy, &format!("{} / {}", fmt_score(e.score), e.n), f.clone(), pal.text);
                if e.opp > 0 { num(&p, cols[3], yy, &e.opp.to_string(), f.clone(), pal.text); }
                if e.tpr > 0 { num(&p, cols[4], yy, &e.tpr.to_string(), gfx::font(13.0, 600), pal.text); }
                if resp.clicked() { *act = Act::Event(e.name.clone(), e.year); }
                yy += ROW;
            }
            k2.ui.allocate_rect(Rect::from_min_size(Pos2::new(x0, t0), Vec2::new(w, yy - t0)), egui::Sense::hover());
        });
        *kit.svg = svg2;
        y += box_h;
    }
    // openings with each colour, in two columns
    y += 16.0;
    h3(p, pal, x0, y, &t("Openings"));
    y += 15.0 * 1.45 + 6.0;
    let cw = (w - 22.0) / 2.0;
    let name = r.name.clone();
    let (wside, bside) = (r.w.clone(), r.b.clone());
    let hw = opp_col(kit, p, pal, x0, y, cw, 'w', &wside, &name, act);
    let hb = opp_col(kit, p, pal, x0 + cw + 22.0, y, cw, 'b', &bside, &name, act);
    y += hw.max(hb);
    y += 16.0;
    h3(p, pal, x0, y, &t("Style"));
    y += 15.0 * 1.45 + 6.0;
    y += style_section(kit, p, pal, x0, y, w, d.style.as_ref(), act);
    y += 10.0;
    let g = gfx::galley_lines(p, &t("Click an opening or a tournament to list those games. “Weak spot”: 40% or less over at least 5 games. Performance: average opponent + 400 · log10(score / (1 − score)), at most ±800."), gfx::font(12.5, 400), pal.muted, w, 12.5 * 1.45);
    let n = g.rows.len() as f32;
    gfx::paint_lines(p, x0, y, 12.5 * 1.45, 12.5, g, pal.muted);
    y += n * 12.5 * 1.45;
    y - top
}

/// The line of the Elo (at the end of the year, or else the highest of the year) and the dots of the performance,
/// drawn at 720×150 and scaled to the width
fn elo_chart(kit: &mut Kit, p: &egui::Painter, pal: &Palette, x0: f32, y0: f32, w: f32, pts: &[&Year]) -> f32 {
    let s = w / 720.0;
    let (pad_l, pad_r, pad_t, pad_b, hh) = (40.0, 12.0, 12.0, 22.0, 150.0);
    let vals: Vec<f32> = pts.iter().flat_map(|y| [if y.elo > 0 { y.elo } else { y.peak }, y.tpr]).filter(|v| *v > 0).map(|v| v as f32).collect();
    let mn = vals.iter().cloned().fold(f32::INFINITY, f32::min);
    let mx = vals.iter().cloned().fold(f32::NEG_INFINITY, f32::max);
    let mut lo = ((mn - 20.0) / 50.0).floor() * 50.0;
    let mut hi = ((mx + 20.0) / 50.0).ceil() * 50.0;
    if hi - lo < 100.0 { lo -= 50.0; hi += 50.0; }
    let (ya, yb) = (pts[0].year as f32, pts[pts.len() - 1].year as f32);
    let fx = |yr: f32| x0 + s * (pad_l + ((yr - ya) / (yb - ya).max(1.0)) * (720.0 - pad_l - pad_r));
    let fy = |v: f32| y0 + s * (pad_t + (1.0 - (v - lo) / (hi - lo)) * (hh - pad_t - pad_b));
    let tf = gfx::font(10.5 * s, 400);
    let step = if (hi - lo) / 50.0 > 6.0 { 100.0 } else { 50.0 };
    let mut v = lo;
    while v <= hi {
        gfx::hline(p, x0 + s * pad_l, x0 + s * (720.0 - pad_r), fy(v).round(), pal.line_soft);
        let txt = (v as i64).to_string();
        let tw = gfx::text_width(p, &txt, tf.clone());
        gfx::text_in_line(p, x0 + s * (pad_l - 6.0) - tw, fy(v) - 10.5 * s * 0.85, 10.5 * s * 1.2, &txt, tf.clone(), pal.faint);
        v += step;
    }
    let every = ((yb - ya + 1.0) / 12.0).ceil().max(1.0) as i32;
    let mut yr = pts[0].year;
    while yr as f32 <= yb {
        let txt = yr.to_string();
        let tw = gfx::text_width(p, &txt, tf.clone());
        gfx::text_in_line(p, fx(yr as f32) - tw / 2.0, y0 + s * (hh - 6.0) - 10.5 * s * 0.95, 10.5 * s * 1.2, &txt, tf.clone(), pal.faint);
        yr += every;
    }
    let line: Vec<Pos2> = pts.iter().map(|y| Pos2::new(fx(y.year as f32), fy(if y.elo > 0 { y.elo } else { y.peak } as f32))).collect();
    p.add(egui::Shape::line(line.clone(), egui::Stroke::new(1.8 * s, pal.accent)));
    for (k, (y, c)) in pts.iter().zip(&line).enumerate() {
        p.circle_filled(*c, 3.0 * s, pal.accent);
        // the tooltip: Elo, score and performance of the year
        let elo = if y.elo > 0 { y.elo } else { y.peak };
        let peak = if y.peak > 0 && y.peak != y.elo { format!(" ({})", tv("peak Elo {elo}", &[("elo", &y.peak.to_string())])) } else { String::new() };
        let perf = if y.tpr > 0 { format!(" · {}: {}", t("Performance"), y.tpr) } else { String::new() };
        let tip = tv("{year}: Elo {elo}{x} · {score}/{n}{x2}", &[("year", &y.year.to_string()), ("elo", &elo.to_string()), ("x", &peak), ("score", &fmt_score(y.score)), ("n", &y.n.to_string()), ("x2", &perf)]);
        let _ = kit.hit(Rect::from_center_size(*c, Vec2::splat(12.0)), ("dos-dot", k), true).on_hover_text(tip);
        if y.tpr > 0 { p.circle_stroke(Pos2::new(c.x, fy((y.tpr as f32).clamp(lo, hi))), 2.5 * s, egui::Stroke::new(1.2 * s, pal.muted)); }
    }
    hh * s
}

/// The column for one colour: the total, the openings by ECO code and the most frequent first moves. Returns its
/// height.
#[allow(clippy::too_many_arguments)]
fn opp_col(kit: &mut Kit, p: &egui::Painter, pal: &Palette, x: f32, y0: f32, w: f32, c: char, s: &Side, name: &str, act: &mut Act) -> f32 {
    let mut y = y0;
    h3(p, pal, x, y, &if c == 'w' { t("With White") } else { t("With Black") });
    y += 15.0 * 1.45 + 4.0;
    if s.tot.n == 0 { gfx::text_in_line(p, x, y, LH, &t("No games."), gfx::font(13.0, 400), pal.muted); return y + LH - y0; }
    let bf = gfx::font(13.0, 700);
    let r1 = gfx::text_in_line(p, x, y, LH, &tn("{n} game", "{n} games", s.tot.n as i64, &[]), bf, pal.text);
    let rest = format!(" · +{} ={} −{}{}", s.tot.w, s.tot.d, s.tot.l, s.tot.pct().map(|v| format!(" · {}", crate::i18n::pct(v))).unwrap_or_default());
    gfx::text_in_line(p, r1.right(), y, LH, &rest, gfx::font(13.0, 400), pal.text);
    y += LH + 8.0;
    let f = gfx::font(13.0, 400);
    let tagw = 5.0 + gfx::text_width(p, &t("weak spot"), gfx::font(12.0, 600)).max(gfx::text_width(p, &t("strong"), gfx::font(12.0, 600))) + 5.0;
    // Columns from the right: tag, percentage (44), bar (80), number (44). The ECO code gets 44 and the name the
    // rest, at most 150.
    let x_tag = x + w - tagw;
    let x_pct = x_tag;
    let x_bar = x_pct - 44.0 - 75.0;
    let x_n = x_bar - 5.0;
    for (i, (eco, v)) in s.eco.iter().take(10).enumerate() {
        let rr = Rect::from_min_size(Pos2::new(x, y), Vec2::new(w, ROW));
        // games without an opening code cannot be listed
        let known = eco != "?";
        let resp = kit.hit(rr, ("dos-eco", c, i), known).on_hover_text(t("Show these games"));
        if known && resp.hovered() { p.rect_filled(rr, 0.0, pal.panel2); }
        let er = gfx::text_in_line(p, x + 5.0, y, ROW, eco, gfx::font(13.0, 600), gold(pal));
        let nx = (x + 5.0 + 34.0).max(er.right() + 10.0);
        let nm = crate::eco::name_of(eco).unwrap_or_default();
        gfx::text_in_line(p, nx, y, ROW, &gfx::ellipsize(p, &nm, &f, (x_n - 44.0 - nx - 5.0).min(150.0)), f.clone(), pal.muted);
        num(p, x_n, y, &v.n.to_string(), f.clone(), pal.text);
        rep_bar(p, pal, x_bar, y + ROW / 2.0, v);
        if let Some(pc) = v.pct() { num(p, x_pct - 5.0, y, &crate::i18n::pct(pc), f.clone(), pal.text); }
        if let Some((tg, weak)) = tag(v) { gfx::text_in_line(p, x_tag + 5.0, y, ROW, &tg, gfx::font(12.0, 600), if weak { pal.blunder } else { pal.good }); }
        if resp.clicked() { let _ = name; *act = Act::Eco(c, eco.clone()); }
        y += ROW;
    }
    y += 14.0;
    h4(p, pal, x, y, &t("Most played first moves"));
    y += 12.0 * 1.45 + 6.0;
    let mf = gfx::font(14.0, 500);
    let lh = 14.0 * 1.4 + 6.0;
    for (line, v) in s.line.iter().take(6) {
        let mut rx = x + w;
        if let Some((tg, weak)) = tag(v) { let tw = gfx::text_width(p, &tg, gfx::font(12.0, 600)); rx -= tw; gfx::text_in_line(p, rx, y, lh, &tg, gfx::font(12.0, 600), if weak { pal.blunder } else { pal.good }); rx -= 8.0; }
        if let Some(pc) = v.pct() { let s = crate::i18n::pct(pc); let tw = gfx::text_width(p, &s, gfx::font(12.0, 400)); rx -= tw; gfx::text_in_line(p, rx, y, lh, &s, gfx::font(12.0, 400), pal.text); rx -= 8.0; }
        rx -= 70.0; rep_bar(p, pal, rx, y + lh / 2.0, v); rx -= 8.0;
        let cnt = format!("{}×", v.n);
        let tw = gfx::text_width(p, &cnt, gfx::font(12.0, 400)); rx -= tw;
        gfx::text_in_line(p, rx, y, lh, &cnt, gfx::font(12.0, 400), pal.muted);
        let ml = number_line(line);
        gfx::text_in_line(p, x, y, lh, &gfx::ellipsize(p, &ml, &mf, rx - 8.0 - x), mf.clone(), pal.text);
        y += lh;
    }
    y - y0
}

/// The section about the playing style. Returns its height.
#[allow(clippy::too_many_arguments)]
fn style_section(kit: &mut Kit, p: &egui::Painter, pal: &Palette, x0: f32, y0: f32, w: f32, st: Option<&Result<Style, String>>, act: &mut Act) -> f32 {
    let f = gfx::font(13.0, 400);
    let st = match st {
        None => { gfx::text_in_line(p, x0, y0, LH, &t("Reading the games…"), f, pal.muted); return LH; }
        Some(Err(e)) => { gfx::text_in_line(p, x0, y0, LH, &tv("Could not build the style report: {message}", &[("message", e)]), f, pal.muted); return LH; }
        Some(Ok(s)) => s,
    };
    if st.all.n == 0.0 { gfx::text_in_line(p, x0, y0, LH, &t("No games of this player."), f, pal.muted); return LH; }
    let mut y = y0;
    // the summary with a bold first line, and the risk scale to its right (220 wide, gap of 24)
    let sum_w = if st.risk.is_some() { w - 24.0 - 220.0 } else { w };
    let mut sy = y;
    for (i, line) in style::summary(st).iter().enumerate() {
        let ff = gfx::font(13.0, if i == 0 { 600 } else { 400 });
        let g = gfx::galley_lines(p, line, ff, pal.text, sum_w, LH);
        let n = g.rows.len() as f32;
        gfx::paint_lines(p, x0, sy, LH, 13.0, g, pal.text);
        sy += n * LH + 4.0;
    }
    let mut top_h = sy - y;
    if let Some(risk) = st.risk {
        let rx = x0 + w - 220.0;
        let sc = Rect::from_min_size(Pos2::new(rx, y + 4.0), Vec2::new(220.0, 6.0));
        gfx::fill_rect(p, sc, 3.0, pal.line);
        p.rect_filled(Rect::from_min_size(Pos2::new(sc.center().x.round(), sc.top() - 3.0), Vec2::new(1.0, 12.0)), 0.0, pal.muted);
        let at = sc.left() + 220.0 * (risk.clamp(0, 100) as f32 / 100.0);
        p.circle_filled(Pos2::new(at, sc.center().y), 7.0, pal.panel);
        p.circle_filled(Pos2::new(at, sc.center().y), 5.0, pal.accent);
        let ef = gfx::font(11.0, 400);
        let ey = sc.bottom() + 6.0;
        gfx::text_in_line(p, sc.left(), ey, 16.0, &t("calmer"), ef.clone(), pal.muted);
        let mid = t("database");
        gfx::text_in_line(p, sc.center().x - gfx::text_width(p, &mid, ef.clone()) / 2.0, ey, 16.0, &mid, ef.clone(), pal.muted);
        let sh = t("sharper");
        gfx::text_in_line(p, sc.right() - gfx::text_width(p, &sh, ef.clone()), ey, 16.0, &sh, ef, pal.muted);
        top_h = top_h.max(4.0 + 6.0 + 6.0 + 16.0);
    }
    y += top_h + 8.0;
    // the figures: label (52% of the width), player, database, note
    let hf = gfx::font(12.0, 600);
    let c1 = x0 + w * 0.52;
    let c2 = c1 + 90.0;
    let c3 = c2 + 90.0;
    num(p, c1 + 85.0, y, &t("Player"), hf.clone(), pal.muted);
    num(p, c2 + 85.0, y, &t("Database"), hf, pal.muted);
    y += ROW;
    for fg in style::figures(st) {
        let label = match &fg.unit { Some(u) => format!("{} ({u})", fg.label), None => fg.label.clone() };
        gfx::text_in_line(p, x0 + 5.0, y, ROW, &gfx::ellipsize(p, &label, &f, c1 - x0 - 10.0), f.clone(), pal.text);
        num(p, c1 + 85.0, y, &style::fig_value(&fg, fg.mine, false), gfx::font(13.0, 600), pal.text);
        num(p, c2 + 85.0, y, &style::fig_value(&fg, fg.db, false), f.clone(), pal.text);
        gfx::text_in_line(p, c3 + 10.0, y, ROW, &style::note_text(&fg), gfx::font(12.0, 400), pal.muted);
        y += ROW;
    }
    // length of the games and the first endgames, side by side
    y += 4.0;
    let cw = (w - 22.0) / 2.0;
    let mut prev = 0;
    let lens: Vec<(String, style::Wdl)> = st.lengths.iter().map(|x| { let l = style::length_label(x.up_to, prev); prev = x.up_to; (l, x.clone()) }).collect();
    let egs: Vec<(String, style::Wdl)> = st.endgames.iter().map(|e| (e.label.clone(), e.clone())).collect();
    let mut hs = [0.0f32; 2];
    for (k, (title, rows)) in [(t("Game length (moves)"), &lens), (t("First endgame reached"), &egs)].iter().enumerate() {
        let x = x0 + k as f32 * (cw + 22.0);
        let mut yy = y + 14.0;
        h4(p, pal, x, yy, title);
        yy += 12.0 * 1.45 + 6.0;
        for (lbl, v) in rows.iter() {
            let w4 = W4 { n: v.n, w: v.w, d: v.d, l: v.l };
            let muted = v.kind == "none";
            let wdl = format!("+{} ={} −{}", v.w, v.d, v.l);
            let ww = gfx::text_width(p, &wdl, gfx::font(12.0, 400));
            let bx = x + cw - 5.0 - ww - 10.0 - 70.0;
            gfx::text_in_line(p, x + 5.0, yy, ROW, &gfx::ellipsize(p, lbl, &f, bx - 44.0 - x - 10.0), f.clone(), if muted { pal.muted } else { pal.text });
            num(p, bx - 10.0, yy, &v.n.to_string(), f.clone(), pal.text);
            rep_bar(p, pal, bx, yy + ROW / 2.0, &w4);
            num(p, x + cw - 5.0, yy, &wdl, gfx::font(12.0, 400), pal.muted);
            yy += ROW;
        }
        hs[k] = yy - y;
    }
    y += hs[0].max(hs[1]);
    // wins that have a mark for beauty
    if !st.beauty.is_empty() {
        y += 14.0;
        h4(p, pal, x0, y, &t("Wins with a beauty mark"));
        y += 12.0 * 1.45 + 6.0;
        for (i, g) in st.beauty.iter().enumerate() {
            let rr = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w, ROW));
            let resp = kit.hit(rr, ("dos-beauty", i), true).on_hover_text(t("Open the game at the first sacrifice"));
            if resp.hovered() { p.rect_filled(rr, 0.0, pal.panel2); }
            gfx::text_in_line(p, x0 + 5.0, y, ROW, &"★".repeat(g.stars as usize), gfx::font(13.0, 400), gold(pal));
            let me_w = g.result == "1-0";
            let opp = if me_w { format!("{}{}", g.black, if g.belo > 0 { format!(" {}", g.belo) } else { String::new() }) } else { format!("{}{}", g.white, if g.welo > 0 { format!(" {}", g.welo) } else { String::new() }) };
            let who = tv("{color} against {opponent}", &[("color", &if me_w { t("White") } else { t("Black") }), ("opponent", &opp)]);
            let date = g.date.replace(".??", "");
            let dw = gfx::text_width(p, &date, f.clone());
            let ex = x0 + 5.0 + 58.0 + (w - 58.0) * 0.42;
            gfx::text_in_line(p, x0 + 5.0 + 58.0, y, ROW, &gfx::ellipsize(p, &who, &f, ex - x0 - 58.0 - 15.0), f.clone(), pal.text);
            gfx::text_in_line(p, ex, y, ROW, &gfx::ellipsize(p, &g.event, &f, (x0 + w - 5.0 - dw - 15.0 - ex).min(360.0)), f.clone(), pal.text);
            num(p, x0 + w - 5.0, y, &date, f.clone(), pal.text);
            if resp.clicked() { *act = Act::Game(g.gid, g.ply); }
            y += ROW;
        }
    }
    // the note and "Copy as text"
    y += 10.0;
    let bl = t("Copy as text");
    let bw = (10.0 + gfx::text_width(p, &bl, gfx::font(12.5, 500)) + 10.0).round();
    let note = tv("Counted from the main lines, without an engine. The database column counts every game of this database once from each side. A sacrifice is material still missing a few moves later, given up by a side that did not lose. The risk index needs {STYLE_MIN_GAMES} games. Decisive games, sacrifices, king attacks and opposite castling raise it, short draws and early queen trades lower it, and the database sits at 50.", &[("STYLE_MIN_GAMES", &style::STYLE_MIN_GAMES.to_string())]);
    let g = gfx::galley_lines(p, &note, gfx::font(12.5, 400), pal.muted, w - bw - 10.0, 12.5 * 1.45);
    let n = g.rows.len() as f32;
    gfx::paint_lines(p, x0, y, 12.5 * 1.45, 12.5, g, pal.muted);
    let (resp, _) = kit.button(Pos2::new(x0 + w - bw, y), 28.0, "dos-copy", None, &bl, None, true, "");
    if resp.clicked() { *act = Act::Copy; }
    y += (n * 12.5 * 1.45).max(28.0);
    y - y0
}

#[cfg(test)]
mod tests {
    use super::*;
    fn row(s: &str) -> Vec<String> { s.split('\t').map(|x| x.to_string()).collect() }
    #[test]
    fn a_few_games_are_no_weak_spot() {
        let w = |n, w, d, l| W4 { n, w, d, l };
        assert!(tag(&w(4, 0, 0, 4)).is_none() && tag(&w(4, 4, 0, 0)).is_none());
        assert!(tag(&w(5, 1, 1, 3)).is_some_and(|x| x.1) && tag(&w(5, 4, 0, 1)).is_some_and(|x| !x.1) && tag(&w(6, 3, 0, 3)).is_none());
    }

    #[test]
    fn report_rows() {
        let rows = vec![row("tot\tw\t10\t5\t3\t2"), row("eco\tw\tB90\t4\t1\t1\t2"), row("line\tb\te4 c5 Nf3 d6\t3\t0\t1\t2"), row("year\t2025\t12\t15\t2810\t2800\t2850"), row("event\tWijk\t2025\t13\t17\t2740\t2851"),
            row("name\tCarlsen, Magnus\t12"), row("name\tCarlsen, Hans\t3")];
        let r = parse_report(&rows, &["Carlsen, Magnus".into(), "2025".into(), "2026".into(), "2839".into()], "carlsen");
        assert_eq!(r.name, "Carlsen, Magnus");
        assert_eq!(r.others, [("Carlsen, Hans".to_string(), 3)]);
        assert_eq!(r.w.tot, W4 { n: 10, w: 5, d: 3, l: 2 });
        assert_eq!(r.w.tot.pct(), Some(65));
        assert_eq!(r.w.eco[0].1.pct(), Some(38));
        assert!(tag(&r.w.eco[0].1).is_none(), "four games are too few");
        assert_eq!(r.years[0].score, 7.5);
        assert_eq!(fmt_score(8.5), "8½");
        assert_eq!(fmt_score(0.5), "½");
        assert_eq!(number_line("e4 c5 Nf3 d6"), "1.e4 c5 2.Nf3 d6");
    }

    #[test]
    fn the_games_of_a_dossier_are_listed_without_the_search_before() {
        let (mut a, dir, _one) = crate::app::tabs::tests::app();
        a.db.pos_filter = Some(crate::chess::position::START_FEN.into());
        a.db.search = "olympiad".into();
        a.db.result = 1;
        a.dossier_filter(Mask { white: "Carlsen, Magnus".into(), any_color: true, exact: true, ..Default::default() }, None);
        assert!(a.db.pos_filter.is_none() && a.db.search.is_empty() && a.db.result == 0);
        assert_eq!(a.mask_player(), "Carlsen, Magnus");
        let _ = std::fs::remove_dir_all(dir);
    }
}

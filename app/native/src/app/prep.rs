// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Preparation for one opponent: what this player is likely to play against the user's colour, where the user's
//! repertoire has no answer to it, and the positions in which the player scores badly or well. The numbers come from the
//! C++ core (rsdb "prep"), from the games of the open database. Each of them counts the games that reach a position,
//! and the button at the end of a row lists exactly these games.

use egui::{Pos2, Rect, Vec2};

use super::dossier::W4;
use super::repscan::{rep_text, san_after, san_line, send_chunks};
use super::{RsApp, View};
use crate::wheel::DialogScroll as _;
use crate::chess::game::Game;
use crate::chess::position::Color as Side;
use crate::gfx;
use crate::i18n::{format_int, pct, t, tn, tv};
use crate::pattern::Mask;
use crate::printdoc::esc;
use crate::theme;
use crate::widgets::Kit;

/// The question: the opponent, and the user's colour
#[derive(Clone, Debug)]
pub struct PrepAsk { pub name: String, pub quick: Vec<String>, pub white: bool, pub focus: bool }

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Kind { Line, Gap(u8), Weak, Strong }

#[derive(Clone, Debug)]
pub struct Row {
    pub kind: Kind,
    pub fen: String,
    pub line: Vec<String>,
    /// how often it is to be expected: games in a million
    pub share: u64,
    /// results of the opponent in the games that reach the position
    pub r: W4,
    pub year: i32,
    /// what was played against it (UCI, games)
    pub answers: Vec<(String, u64)>,
    /// a weak or strong spot that the user's repertoire leads to
    pub mine: bool,
}

#[derive(Clone, Debug, Default)]
pub struct Data {
    pub name: String,
    /// other names that match, with their games
    pub others: Vec<(String, u64)>,
    pub tot: W4,
    pub first: i32,
    pub last: i32,
    pub elo: u32,
    /// the first year that was read, or 0 for all
    pub since: i32,
    pub rows: Vec<Row>,
}

#[derive(Clone, Debug)]
pub struct Prep { pub white: bool, pub years: u32, pub empty_rep: bool, pub d: Data, pub content_h: f32 }

/// The periods to choose from, in years up to the player's last game; 0 is everything
const YEARS: [u32; 3] = [0, 3, 1];
/// With fewer games than this the screen says that the numbers are only a hint
const FEW: u64 = 20;
const SHOW_GAPS: usize = 12;

pub fn parse(rows: &[Vec<String>], info: &[String]) -> Data {
    let n = |f: &[String], i: usize| f.get(i).and_then(|x| x.parse::<u64>().ok()).unwrap_or(0);
    let s = |f: &[String], i: usize| f.get(i).cloned().unwrap_or_default();
    let w4 = |f: &[String], i: usize| W4 { n: n(f, i), w: n(f, i + 1), d: n(f, i + 2), l: n(f, i + 3) };
    let moves = |x: String| x.split(' ').filter(|m| !m.is_empty()).map(String::from).collect::<Vec<_>>();
    let mut d = Data { name: s(info, 0), tot: w4(info, 1), first: n(info, 5) as i32, last: n(info, 6) as i32, elo: n(info, 7) as u32, since: n(info, 8) as i32, ..Default::default() };
    for f in rows {
        let row = match f.first().map(String::as_str) {
            Some("name") => { if s(f, 1) != d.name { d.others.push((s(f, 1), n(f, 2))); } continue; }
            Some("line") => Row { kind: Kind::Line, fen: s(f, 1), line: moves(s(f, 2)), share: n(f, 3), r: w4(f, 4), year: n(f, 8) as i32, answers: vec![], mine: false },
            Some("gap") => Row {
                kind: Kind::Gap(n(f, 1) as u8), fen: s(f, 2), line: moves(s(f, 3)), share: n(f, 4), r: w4(f, 5), year: n(f, 9) as i32,
                answers: s(f, 10).split(',').filter_map(|x| { let (m, k) = x.split_once(':')?; Some((m.to_string(), k.parse().ok()?)) }).collect(), mine: true,
            },
            Some(k @ ("weak" | "strong")) => Row { kind: if k == "weak" { Kind::Weak } else { Kind::Strong }, fen: s(f, 1), line: moves(s(f, 2)), share: 0, r: w4(f, 3), year: n(f, 7) as i32, answers: vec![], mine: s(f, 8) == "1" },
            _ => continue,
        };
        d.rows.push(row);
    }
    d
}

fn share_text(share: u64) -> String { if share < 10_000 { format!("< {}", pct(1)) } else { pct(((share + 5_000) / 10_000) as i64) } }

impl Prep {
    /// How often the opponent leaves the repertoire with a move that has no answer in it, before the user's line ends
    fn unanswered(&self) -> u64 { self.d.rows.iter().filter(|r| matches!(r.kind, Kind::Gap(1 | 2))).map(|r| r.share).sum() }

    /// The texts above the lists
    fn notes(&self) -> Vec<String> {
        let mut v = vec![];
        if self.d.tot.n < FEW { v.push(tn("Only {n} game: take the numbers as a hint, not as a rule.", "Only {n} games: take the numbers as a hint, not as a rule.", self.d.tot.n as i64, &[])); }
        if self.empty_rep {
            v.push(if self.white { t("Your White repertoire is empty, so the moves you have no answer for cannot be shown.") } else { t("Your Black repertoire is empty, so the moves you have no answer for cannot be shown.") });
        } else if self.d.tot.n > 0 && self.unanswered() < 10_000 {
            v.push(t("Your repertoire has an answer to every move this player is likely to play before your line ends."));
        } else {
            v.push(tv("If you play your repertoire, expect a move you have no answer for in about {pct} of the games, before your line ends.", &[("pct", &share_text(self.unanswered()))]));
        }
        v
    }

    /// The lists with their titles. Those without rows are left out.
    fn sections(&self) -> Vec<(String, Vec<&Row>)> {
        let pick = |f: &dyn Fn(Kind) -> bool, n: usize| self.d.rows.iter().filter(|r| f(r.kind)).take(n).collect::<Vec<_>>();
        let all = [
            (t("What to expect"), pick(&|k| k == Kind::Line, 8)),
            (t("Where your repertoire has no answer"), pick(&|k| matches!(k, Kind::Gap(_)), SHOW_GAPS)),
            (t("Where this player scores badly"), pick(&|k| k == Kind::Weak, 5)),
            (t("Where this player scores well"), pick(&|k| k == Kind::Strong, 5)),
        ];
        all.into_iter().filter(|x| !x.1.is_empty()).collect()
    }

    fn head(&self) -> String {
        let d = &self.d;
        let mut v = vec![if self.white { tn("{n} game with Black", "{n} games with Black", d.tot.n as i64, &[]) } else { tn("{n} game with White", "{n} games with White", d.tot.n as i64, &[]) }];
        v.push(results(&d.tot));
        if d.first > 0 { v.push(if d.first == d.last { d.first.to_string() } else { format!("{}–{}", d.first, d.last) }); }
        if d.elo > 0 { v.push(format!("Elo {}", d.elo)); }
        v.join(" · ")
    }

    /// The page to print
    pub fn doc(&self, date: &str) -> String {
        let side = if self.white { t("You have White") } else { t("You have Black") };
        let mut out = format!("<div class=\"pd-doc pd-rep\"><header class=\"pd-head\"><h1 class=\"pd-players\">{}</h1><p class=\"pd-meta\">{}</p><p class=\"pd-meta\">{}</p></header>",
            esc(&self.d.name), esc(&format!("{side} · {date}")), esc(&self.head()));
        for n in self.notes() { out.push_str(&format!("<p>{}</p>", esc(&n))); }
        // two columns, so that it fits on one page
        out.push_str("<div class=\"pd-prep\">");
        for (title, rows) in self.sections() {
            out.push_str(&format!("<section class=\"pd-rep-group\"><h2>{}</h2><div class=\"pd-rep-lines\">", esc(&title)));
            for r in rows { out.push_str(&format!("<p class=\"pd-rep-line\"><b>{}</b><br><span class=\"pd-eco\">{}</span></p>", esc(&san_line(&r.line).join(" ")), esc(&row_info(r)))); }
            out.push_str("</div></section>");
        }
        out + "</div></div>"
    }
}

/// "+12 =8 −4 · 67%"
fn results(r: &W4) -> String { format!("+{} ={} −{}{}", r.w, r.d, r.l, r.pct().map(|v| format!(" · {}", pct(v))).unwrap_or_default()) }

/// The second line of a row
fn row_info(r: &Row) -> String {
    let mut v = vec![];
    if r.share > 0 { v.push(share_text(r.share)); }
    match r.kind {
        Kind::Gap(1) => v.push(t("Not prepared")),
        Kind::Gap(2) => v.push(t("No answer prepared")),
        Kind::Gap(_) => v.push(t("The line ends here")),
        _ => {}
    }
    v.push(tn("{n} game", "{n} games", r.r.n as i64, &[]));
    if r.r.n > 0 { v.push(results(&r.r)); }
    if r.year > 0 { v.push(tv("last in {year}", &[("year", &r.year.to_string())])); }
    if !r.answers.is_empty() {
        let next = r.answers.iter().map(|(m, n)| format!("{} ({})", san_after(&r.line, m), format_int(*n as i64))).collect::<Vec<_>>().join(", ");
        v.push(tv("then: {moves}", &[("moves", &next)]));
    }
    if r.mine && matches!(r.kind, Kind::Weak | Kind::Strong) { v.push(t("in your repertoire")); }
    v.join(" · ")
}

enum Act { None, Board(Vec<String>), Games(Option<String>), Name(String), Side(bool), Years(u32) }

impl RsApp {
    /// Opens the question. The name is that of the selected game or of the last time.
    pub(super) fn open_prep_dialog(&mut self, name: Option<String>, white: Option<bool>) {
        if self.db.total == 0 || !self.db.be.ready() { self.show_toast(&t("Open a database with games of your opponent first, or download them with Database → Online games."), true); return; }
        let quick: Vec<String> = self.db.selected.and_then(|i| self.db.rows.get(&i)).map(|r| [r.white().to_string(), r.black().to_string()].into_iter().filter(|x| !x.is_empty() && x != "?").collect()).unwrap_or_default();
        let last = self.db.prep_last.clone();
        self.db.prep_ask = Some(PrepAsk { name: name.or(last.as_ref().map(|x| x.0.clone())).unwrap_or_default(), quick, white: white.or(last.map(|x| x.1)).unwrap_or(true), focus: true });
    }

    pub(super) fn prep_start(&mut self, name: &str, white: bool, years: u32) {
        if self.db.wait.is_some() { return; }
        let c = if white { Side::W } else { Side::B };
        let text = rep_text(self.rep(), c);
        self.db.prep_last = Some((name.to_string(), white));
        self.db.wait = Some((t("Prepare for an opponent"), tv("Reading the games of “{name}”…", &[("name", name)])));
        let args = [if white { "w" } else { "b" }.to_string(), name.to_string(), years.to_string()];
        if !(send_chunks(&mut self.db.be, &text) && self.db_prep_request(args, years, text.is_empty())) {
            self.db.wait = None;
            self.show_toast(&t("The database core closed; reopen the database"), true);
        }
    }

    pub(super) fn prep_answer(&mut self, name: String, white: bool, years: u32, empty_rep: bool, r: Result<crate::rsdb::Reply, String>) {
        self.db.wait = None;
        let d = match r { Ok(r) => parse(&r.rows, &r.info), Err(e) => { self.show_toast(&tv("Could not build the report: {message}", &[("message", &e)]), true); return; } };
        if d.name.is_empty() { self.show_toast(&tv("No games of “{name}” in this database", &[("name", &name)]), true); return; }
        self.db.prep = Some(Prep { white, years, empty_rep, d, content_h: 640.0 });
    }

    /// Lists the games of the opponent, all of them or those that reach a position
    fn prep_games(&mut self, d: &Prep, fen: Option<String>) {
        let name = d.d.name.clone();
        let (w, b) = if d.white { (String::new(), name) } else { (name, String::new()) };
        self.db.mask = Some(Mask { white: w, black: b, any_color: false, exact: true, year_from: d.d.since.max(0) as u32, ..Default::default() });
        self.db.pos_filter = fen;
        self.db.pattern = None;
        self.db.mq = None;
        self.db.search.clear();
        self.db.result = 0;
        self.db.index = None;
        self.db.at_home = false;
        self.db_apply_filter();
        self.view = View::Database;
    }

    fn prep_board(&mut self, moves: &[String], white: bool) {
        let mut g = Game::default();
        let mut at = g.root;
        for u in moves { match g.play_uci(u, at) { Some(c) => at = c, None => break } }
        if !self.tab_for_open() { return; }
        self.db.prep = None;
        self.leave_modes();
        self.set_mode_game(g);
        self.game.go_to(at);
        self.changed_pub();
        self.flipped = !white;
        self.view = View::Analysis;
    }

    pub(super) fn prep_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.prep_ask.clone() else { return };
        let pal = self.pal;
        let w = 460.0f32.min(full.width() - 40.0);
        let para = t("Shows what this player is likely to play against you, where your repertoire has no answer to it, and in which positions the player scores badly. The games come from the open database.");
        let pl = 12.5 * 1.45;
        let g = gfx::galley_lines(&ui.painter().clone(), &para, gfx::font(12.5, 400), pal.muted, w - 42.0, pl);
        let quick_h = if d.quick.is_empty() { 0.0 } else { 10.0 + 28.0 };
        let seg_h = 18.0 + 5.0 + super::form::seg_height(1);
        let body_h = 55.0 + quick_h + 16.0 + seg_h + 14.0 + g.rows.len() as f32 * pl;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "prep-ask", &t("Prepare for an opponent"), w, body_h, &[t("Cancel"), t("Prepare")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut enter = false;
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            gfx::text_in_line(&p, body.left(), body.top(), 18.0, &t("Opponent"), gfx::font(12.5, 500), pal.muted);
            let r = Rect::from_min_size(Pos2::new(body.left(), body.top() + 23.0), Vec2::new(body.width(), 32.0));
            let eid = egui::Id::new("prep-name");
            let focused = kit.ui.ctx().memory(|m| m.has_focus(eid));
            if focused { p.rect_stroke(r.expand(1.5), 7.5, egui::Stroke::new(3.0, theme::with_alpha(pal.accent, 0.22)), egui::StrokeKind::Middle); }
            gfx::box_rect(&p, r, 6.0, pal.well, if focused { pal.accent } else { pal.line_soft });
            let er = Rect::from_min_max(Pos2::new(r.left() + 11.0, r.top() + 6.0), Pos2::new(r.right() - 11.0, r.bottom() - 6.0));
            let mut iui = kit.ui.new_child(egui::UiBuilder::new().max_rect(er));
            let resp = iui.add_sized(er.size(), egui::TextEdit::singleline(&mut d.name).id(eid).frame(egui::Frame::NONE).margin(egui::Margin::ZERO).font(gfx::font(14.0, 400))
                .text_color(pal.text).hint_text(egui::RichText::new(t("Player name, e.g. Carlsen")).color(pal.faint)).desired_width(er.width()).char_limit(80));
            if d.focus { resp.request_focus(); d.focus = false; }
            if resp.lost_focus() && iui.ctx().input(|i| i.key_pressed(egui::Key::Enter)) { enter = true; }
            let mut y = body.top() + 55.0;
            if !d.quick.is_empty() {
                y += 10.0;
                let mut x = body.left();
                for (i, nm) in d.quick.clone().iter().enumerate() {
                    let label = gfx::ellipsize(&p, nm, &gfx::font(12.5, 500), body.width() / 2.0 - 30.0);
                    let (rsp, br) = kit.button(Pos2::new(x, y), 28.0, ("prep-q", i), None, &label, None, true, "");
                    // a player of the selected game: the user takes the other colour
                    if rsp.clicked() { d.name = nm.clone(); }
                    x = br.right() + 8.0;
                }
                y += 28.0;
            }
            y += 16.0;
            if let Some(i) = side_control(&mut kit, &p, body, &mut y, d.white, "prep-ask-side") { d.white = i; }
            gfx::paint_lines(&p, body.left(), y - 2.0, pl, 12.5, g, pal.muted);
        }
        self.svg = svg;
        if clicked == Some(1) || enter {
            let v = d.name.trim().to_string();
            if v.is_empty() { self.db.prep_ask = Some(d); return; }
            self.db.prep_ask = None;
            self.prep_start(&v, d.white, 0);
            return;
        }
        self.db.prep_ask = if close || clicked == Some(0) { None } else { Some(d) };
    }

    /// The dialog with the preparation; its content scrolls
    pub(super) fn prep_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.prep.take() else { return };
        let pal = self.pal;
        let title = tv("Preparation: {name}", &[("name", &d.d.name)]);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "prep", &title, 860.0, d.content_h, &[t("Close"), t("Save as HTML…"), t("Print or PDF…")]);
        let mut act = Act::None;
        let mut svg = std::mem::take(&mut self.svg);
        let clip = body.expand2(Vec2::new(20.0, 16.0));
        let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(clip));
        cui.set_clip_rect(clip);
        d.content_h = egui::ScrollArea::vertical().id_salt("prep-scroll").auto_shrink([false, false]).show_in_dialog(&mut cui, |ui| {
            let top = ui.cursor().min.y + 16.0;
            let p = ui.painter().clone();
            let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
            let h = prep_body(&mut kit, &p, body.left(), body.width(), top, &d, &mut act);
            kit.ui.allocate_rect(Rect::from_min_size(Pos2::new(body.left(), top - 16.0), Vec2::new(body.width(), h + 32.0)), egui::Sense::hover());
            h
        }).inner;
        drop(cui);
        self.svg = svg;
        if let Some(i @ (1 | 2)) = clicked { let doc = d.doc(&super::modes::today().replace('.', "-")); self.doc_out(&title, &doc, i == 2); }
        match act {
            Act::Board(m) => { let white = d.white; self.db.prep = Some(d); self.prep_board(&m, white); }
            Act::Games(fen) => self.prep_games(&d, fen),
            Act::Name(n) => self.prep_start(&n, d.white, d.years),
            Act::Side(w) => self.prep_start(&d.d.name.clone(), w, d.years),
            Act::Years(y) => self.prep_start(&d.d.name.clone(), d.white, y),
            Act::None => if !close && clicked != Some(0) { self.db.prep = Some(d); },
        }
    }
}

/// "You play: White | Black"
fn side_control(kit: &mut Kit, p: &egui::Painter, body: Rect, y: &mut f32, white: bool, id: &str) -> Option<bool> {
    let opts = [t("White"), t("Black")];
    let row: Vec<(usize, f32)> = opts.iter().enumerate().map(|(i, o)| (i, gfx::text_width(p, o, gfx::font(13.0, 600)) + 20.0)).collect();
    super::deep::seg_control(kit, p, body, y, &t("You play"), &opts, &[row], if white { 0 } else { 1 }, id).map(|i| i == 0)
}

/// Other players whose name matches too, as buttons. Returns the one that was clicked.
pub(super) fn other_names(kit: &mut Kit, p: &egui::Painter, x0: f32, w: f32, y: &mut f32, others: &[(String, u64)], id: &'static str) -> Option<String> {
    let lh = 13.5 * 1.45;
    let c = kit.pal.text;
    let g = gfx::galley_lines(p, &t("Other names match too. Click one if it is the player you mean:"), gfx::font(13.5, 400), c, w, lh);
    let n = g.rows.len() as f32;
    gfx::paint_lines(p, x0, *y, lh, 13.5, g, c);
    *y += n * lh + 8.0;
    let mut x = x0;
    let mut out = None;
    for (i, (nm, n)) in others.iter().enumerate() {
        let label = gfx::ellipsize(p, &format!("{nm} ({})", format_int(*n as i64)), &gfx::font(12.5, 500), w - 24.0);
        let bw = gfx::text_width(p, &label, gfx::font(12.5, 500)) + 20.0;
        if x > x0 && x + bw > x0 + w { x = x0; *y += 34.0; }
        let (r, br) = kit.button(Pos2::new(x, *y), 28.0, (id, i), None, &label, None, true, "");
        if r.clicked() { out = Some(nm.clone()); }
        x = br.right() + 8.0;
    }
    *y += 28.0 + 10.0;
    out
}

/// Paints the preparation from the top and returns its height
fn prep_body(kit: &mut Kit, p: &egui::Painter, x0: f32, w: f32, top: f32, d: &Prep, act: &mut Act) -> f32 {
    let pal = *kit.pal;
    let mut y = top;
    let bl = t("List all games");
    let bw = (gfx::text_width(p, &bl, gfx::font(12.5, 500)) + 20.0).round();
    if d.d.tot.n > 0 && kit.button(Pos2::new(x0 + w - bw, y), 28.0, "prep-all", None, &bl, None, true, "").0.clicked() { *act = Act::Games(None); }
    gfx::text_in_line(p, x0, y, 28.0, &gfx::ellipsize(p, &d.head(), &gfx::font(13.5, 400), w - bw - 20.0), gfx::font(13.5, 400), pal.muted);
    y += 28.0 + 14.0;
    // the colour, and the years to read
    let half = (w - 22.0) / 2.0;
    let (mut y1, mut y2) = (y, y);
    if let Some(v) = side_control(kit, p, Rect::from_min_size(Pos2::new(x0, y), Vec2::new(half, 60.0)), &mut y1, d.white, "prep-side") { if v != d.white { *act = Act::Side(v); } }
    let opts: Vec<String> = YEARS.iter().map(|n| if *n == 0 { t("All") } else { tn("Last {n} year", "Last {n} years", *n as i64, &[]) }).collect();
    let row: Vec<(usize, f32)> = opts.iter().enumerate().map(|(i, o)| (i, gfx::text_width(p, o, gfx::font(13.0, 600)) + 20.0)).collect();
    let sel = YEARS.iter().position(|x| *x == d.years).unwrap_or(0);
    if let Some(i) = super::deep::seg_control(kit, p, Rect::from_min_size(Pos2::new(x0 + half + 22.0, y), Vec2::new(half, 60.0)), &mut y2, &t("Games of this player"), &opts, &[row], sel, "prep-years") { if i != sel { *act = Act::Years(YEARS[i]); } }
    y = y1.max(y2);
    let para = |text: &str, y: &mut f32, c: egui::Color32| {
        let lh = 13.5 * 1.45;
        let g = gfx::galley_lines(p, text, gfx::font(13.5, 400), c, w, lh);
        let n = g.rows.len() as f32;
        gfx::paint_lines(p, x0, *y, lh, 13.5, g, c);
        *y += n * lh + 4.0;
    };
    if !d.d.others.is_empty() { if let Some(n) = other_names(kit, p, x0, w, &mut y, &d.d.others, "prep-name") { *act = Act::Name(n); } }
    if d.d.tot.n == 0 {
        para(&if d.white { t("There are no games in which this player has Black.") } else { t("There are no games in which this player has White.") }, &mut y, pal.text);
        return y - top;
    }
    for n in d.notes() { para(&n, &mut y, pal.text); }
    let (lf, sf) = (gfx::font(14.0, 500), gfx::font(12.5, 400));
    let gl = t("Games");
    let gw = (gfx::text_width(p, &gl, gfx::font(12.5, 500)) + 20.0).round();
    for (k, (title, rows)) in d.sections().into_iter().enumerate() {
        y += 14.0;
        gfx::text_in_line(p, x0, y, 15.0 * 1.45, &title, gfx::font(15.0, 600), pal.text);
        y += 15.0 * 1.45 + 6.0;
        for (i, r) in rows.into_iter().enumerate() {
            let rr = Rect::from_min_size(Pos2::new(x0, y), Vec2::new(w - gw - 10.0, 48.0));
            let resp = kit.hit(rr, ("prep-row", k, i), true).on_hover_text(t("Open this position on the board"));
            if resp.hovered() { gfx::fill_rect(p, rr, 6.0, pal.panel2); }
            if resp.clicked() { *act = Act::Board(r.line.clone()); }
            let tw = rr.width() - 16.0;
            // the end of the line matters most, so a long one loses its first moves
            let mut words = san_line(&r.line);
            let mut head = words.join(" ");
            while gfx::text_width(p, &head, lf.clone()) > tw && words.len() > 1 { words.remove(0); head = format!("\u{2026} {}", words.join(" ")); }
            gfx::text_in_line(p, rr.left() + 8.0, rr.top() + 4.0, 20.0, &head, lf.clone(), pal.text);
            gfx::text_in_line(p, rr.left() + 8.0, rr.top() + 26.0, 18.0, &gfx::ellipsize(p, &row_info(r), &sf, tw), sf.clone(), pal.muted);
            if r.r.n > 0 && kit.button(Pos2::new(x0 + w - gw, y + 10.0), 28.0, ("prep-games", k, i), None, &gl, None, true, &t("Show these games")).0.clicked() { *act = Act::Games(Some(r.fen.clone())); }
            y += 50.0;
        }
    }
    y += 12.0;
    let note = t("The percentage in front says how often to expect it if you play your repertoire. Results are those of this player. Bad: 40% or less in at least 5 games and at least 10 points below the player's average with this colour. Good: 65% or more, and 10 points above it.");
    let g = gfx::galley_lines(p, &note, gfx::font(12.0, 400), pal.muted, w, 17.4);
    let n = g.rows.len() as f32;
    gfx::paint_lines(p, x0, y, 17.4, 12.0, g, pal.muted);
    y + n * 17.4 - top
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rows_notes_and_page() {
        let row = |s: &str| s.split('\t').map(String::from).collect::<Vec<_>>();
        let rows = vec![
            row("name\tSmith, J\t12"), row("name\tSmith, Jane\t3"),
            row("line\tF1\te2e4 c7c5\t600000\t7\t4\t2\t1\t2026"),
            row("gap\t1\tF2\te2e4 e7e6\t250000\t3\t1\t1\t1\t2025\td2d4:2,g1f3:1"), row("gap\t3\tF3\te2e4 c7c5 g1f3 d7d6\t4000\t1\t0\t1\t0\t2024\t"),
            row("weak\tF4\te2e4 e7e5\t5\t0\t2\t3\t2026\t1"),
        ];
        let d = parse(&rows, &row("Smith, J\t12\t5\t4\t3\t2019\t2026\t2200\t0\t1000000\t0"));
        assert_eq!(d.others, [("Smith, Jane".to_string(), 3)]);
        assert_eq!((d.tot, d.first, d.last, d.elo, d.rows.len()), (W4 { n: 12, w: 5, d: 4, l: 3 }, 2019, 2026, 2200, 4));
        let p = Prep { white: true, years: 0, empty_rep: false, d, content_h: 0.0 };
        assert_eq!(p.unanswered(), 250_000);
        assert_eq!(p.notes().len(), 2);
        assert_eq!(p.sections().iter().map(|s| s.1.len()).collect::<Vec<_>>(), [1, 2, 1]);
        assert_eq!(row_info(&p.d.rows[1]), "25% · Not prepared · 3 games · +1 =1 −1 · 50% · last in 2025 · then: 2.d4 (2), 2.Nf3 (1)");
        assert!(row_info(&p.d.rows[2]).starts_with("< 1% · The line ends here"));
        assert!(row_info(&p.d.rows[3]).ends_with("in your repertoire"));
        let doc = p.doc("2026-12-22");
        assert!(doc.contains("Smith, J") && doc.contains("1.e4 e6") && !doc.contains("Smith, Jane"));
    }
}

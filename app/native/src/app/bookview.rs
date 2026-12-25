// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The viewer for opening books: the moves of a Polyglot book (.bin) in any position, with their weights and how
//! often the engine would pick them. Weights can be changed, and moves added and removed. Nothing is written before
//! "Save". The C++ core reads and writes the book (bookopen, bookmoves, bookset and booksave in rsdb.cpp). The dialog
//! has its own line of moves, so the game on the board does not change.

use egui::{Pos2, Rect, Vec2};

use super::form::{self, BtnKind};
use super::training::CoreReq;
use super::RsApp;
use crate::chess::position::{Color as Side, Position};
use crate::gfx;
use crate::i18n::{format_int, local_san, t, tn, tv};
use crate::rsdb::{Reply, State};
use crate::widgets::Kit;

const ROW_H: f32 = 34.0;
/// Visible rows. A position in a book seldom has more moves.
const ROWS: usize = 8;

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum BookReq { New, Open, Moves, Set, Save }

#[derive(Clone, Debug, PartialEq)]
struct Row { uci: String, san: String, weight: u32, text: String }

#[derive(Clone)]
pub struct BookView {
    path: String,
    /// the book that stays when the next one cannot be opened
    before: String,
    /// the ChessBase book these moves were read from, while they have no Polyglot file of their own
    from: String,
    /// the positions from the start of the line; the last one is shown
    line: Vec<(Position, String)>,
    rows: Vec<Row>,
    entries: usize,
    positions: usize,
    add: String,
    note: String,
    err: bool,
    dirty: bool,
    /// "Close" was pressed with unsaved changes; pressing it again closes the dialog
    closing: bool,
    /// a request that waits until the core has started
    want: Option<BookReq>,
    /// a file is being read: until it is here, the core still holds the book before it
    opening: bool,
    /// the core ended, and the book with it. Another core has an empty one, which must not be saved over the file.
    lost: bool,
    /// tells the answers for this dialog from late ones for a dialog that was closed
    serial: u64,
    scroll: f32,
}

static SERIAL: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);

impl BookView {
    fn pos(&self) -> &Position { &self.line.last().unwrap().0 }
    fn say(&mut self, s: String, err: bool) { self.note = s; self.err = err; }
}

/// The share of each move in percent. The engine picks by weight, so a move with weight 0 is never played.
fn shares(w: &[u32]) -> Vec<f64> {
    let sum: u64 = w.iter().map(|&x| x as u64).sum();
    w.iter().map(|&x| if sum == 0 { 0.0 } else { 100.0 * x as f64 / sum as f64 }).collect()
}

/// The line as "1.e4 e5 2.Nf3", with the piece letters of the interface language
fn line_text(line: &[(Position, String)]) -> String {
    let mut out: Vec<String> = vec![];
    for i in 1..line.len() {
        let before = &line[i - 1].0;
        let san = local_san(&line[i].1);
        out.push(if before.turn == Side::W { format!("{}.{san}", before.fullmove) } else if i == 1 { format!("{}...{san}", before.fullmove) } else { san });
    }
    out.join(" ")
}

impl RsApp {
    pub(super) fn open_book_view(&mut self) {
        let path = if !self.s.book_file.is_empty() { self.s.book_file.clone() } else { super::shipped_book(&self.engine.path) };
        // for tests: the book to show, as "Open…" would pick it
        let path = std::env::var("RSBASE_BOOK").unwrap_or(path);
        self.show_book(path, *self.game.pos(), String::new());
    }

    pub(super) fn show_book(&mut self, path: String, pos: Position, note: String) {
        let want = if path.is_empty() { Some(BookReq::New) } else { Some(BookReq::Open) };
        self.book_view = Some(BookView { path, before: String::new(), from: String::new(), line: vec![(pos, String::new())], rows: vec![], entries: 0, positions: 0, add: String::new(),
            note, err: false, dirty: false, closing: false, want, opening: false, lost: false, serial: SERIAL.fetch_add(1, std::sync::atomic::Ordering::Relaxed), scroll: 0.0 });
        self.ensure_core();
    }

    fn book_send(&mut self, r: BookReq, args: &[&str]) {
        let Some(serial) = self.book_view.as_mut().map(|b| { b.opening |= r == BookReq::Open; b.serial }) else { return };
        let cmd = match r { BookReq::New => "booknew", BookReq::Open => "bookopen", BookReq::Moves => "bookmoves", BookReq::Set => "bookset", BookReq::Save => "booksave" };
        match self.md.tr.core.request(cmd, args) {
            Some(id) => { self.md.tr.reqs.insert(id, CoreReq::Book(r, serial)); }
            None => self.book_lost(),
        }
    }

    /// The core has ended, and the book it held is gone.
    pub(super) fn book_lost(&mut self) {
        if let Some(b) = self.book_view.as_mut() { b.want = None; b.lost = true; b.say(t("The database core closed"), true); }
    }

    /// While a ChessBase book is read: the number of positions so far
    pub(super) fn book_progress(&mut self, positions: u64) {
        if let Some(b) = self.book_view.as_mut().filter(|b| b.opening) { b.say(tn("Reading the ChessBase book: {n} position…", "Reading the ChessBase book: {n} positions…", positions as i64, &[]), false); }
    }

    fn book_moves(&mut self) {
        let Some(fen) = self.book_view.as_ref().map(|b| b.pos().to_fen()) else { return };
        self.book_send(BookReq::Moves, &[&fen]);
    }

    pub(super) fn book_answer(&mut self, r: BookReq, serial: u64, rep: Result<Reply, String>) {
        let Some(b) = self.book_view.as_mut().filter(|b| b.serial == serial && !b.lost) else { return };
        if r == BookReq::Open { b.opening = false; }
        match rep {
            Err(e) => { b.say(crate::i18n::t_err(&e), true); // the core keeps the book it had. Without one before this in the dialog it starts empty.
                match r {
                    BookReq::Open => { b.path = std::mem::take(&mut b.before); if b.path.is_empty() { self.book_send(BookReq::New, &[]); } else { self.book_moves(); } }
                    BookReq::Set => self.book_moves(),
                    _ => {}
                }
            }
            Ok(rep) => {
                let num = |i: usize| rep.info.get(i).and_then(|x| x.parse().ok()).unwrap_or(0);
                (b.entries, b.positions) = (num(0), num(1));
                match r {
                    BookReq::New => { b.dirty = false; self.book_moves(); }
                    BookReq::Open => {
                        b.dirty = false;
                        // A ChessBase book was converted in memory. It has no file of its own yet, so "Save" asks
                        // for a name, and closing without saving warns.
                        let ctg = |k: &str| rep.rows.iter().find(|f| f.first().is_some_and(|x| x == "ctg") && f.get(1).is_some_and(|x| x == k)).and_then(|f| f.get(2)?.parse::<i64>().ok());
                        b.from.clear();
                        if let Some(positions) = ctg("positions") {
                            b.from = std::mem::take(&mut b.path);
                            b.dirty = true;
                            let left = (ctg("entries").unwrap_or(0) - ctg("reached").unwrap_or(0)).max(0);
                            let note = if left == 0 { tn("{n} position read from the ChessBase book. Save writes a Polyglot book.", "{n} positions read from the ChessBase book. Save writes a Polyglot book.", positions, &[]) }
                                else { tn("{n} position read from the ChessBase book; {left} not reached from the starting position.", "{n} positions read from the ChessBase book; {left} not reached from the starting position.", positions, &[("left", &crate::i18n::format_int(left))]) };
                            b.say(note, false);
                        }
                        self.book_moves();
                    }
                    BookReq::Set => { b.dirty = true; b.closing = false; self.book_moves(); }
                    BookReq::Save => { b.dirty = false; b.from.clear(); b.say(t("Saved. The engine reads the book when it starts."), false); }
                    BookReq::Moves => {
                        let pos = *b.pos();
                        b.rows = rep.rows.iter().filter_map(|f| {
                            let m = pos.move_from_uci(f.get(1)?)?;
                            let weight: u32 = f.get(2)?.parse().ok()?;
                            Some(Row { uci: f[1].clone(), san: pos.to_san(&m), weight, text: weight.to_string() })
                        }).collect();
                        b.rows.sort_by_key(|r| std::cmp::Reverse(r.weight));
                        b.scroll = 0.0;
                    }
                }
            }
        }
    }

    pub(super) fn book_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        // the core is started together with the dialog, and the first request is sent when it is ready
        if let Some(w) = self.book_view.as_ref().and_then(|b| b.want) {
            match self.md.tr.core.state {
                State::Ready => {
                    let path = { let b = self.book_view.as_mut().unwrap(); b.want = None; b.path.clone() };
                    if w == BookReq::Open { self.book_send(BookReq::Open, &[&path]); } else { self.book_send(BookReq::New, &[]); }
                }
                State::Failed => self.book_lost(),
                _ => {}
            }
        }
        let Some(mut b) = self.book_view.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 520.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let intro = if !b.path.is_empty() { b.path.clone() } else if !b.from.is_empty() { tv("From {file}, not saved yet", &[("file", &b.from)]) } else { t("A new, empty book. Add moves below.") };
        let line = line_text(&b.line);
        let shown = b.rows.len().clamp(3, ROWS);
        let h = 20.0 + 20.0 + 12.0 + 30.0 + 10.0 + shown as f32 * ROW_H + 12.0 + 34.0 + 8.0 + 20.0;
        let buttons = [if b.dirty && b.closing { t("Close without saving") } else { t("Close") }, t("Open…"), t("Save as…"), t("Save")];
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "book", &t("Opening book"), w, h, &buttons);
        let p = p0.with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        let mut act: Option<(String, String)> = None;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let (x, mut y) = (body.left(), body.top());
            gfx::text_in_line(&p, x, y, 20.0, &gfx::ellipsize(&p, &intro, &gfx::font(12.5, 400), iw), gfx::font(12.5, 400), pal.muted);
            y += 20.0;
            let counts = format!("{} · {}", tn("{n} move", "{n} moves", b.entries as i64, &[("n", &format_int(b.entries as i64))]), tn("{n} position", "{n} positions", b.positions as i64, &[("n", &format_int(b.positions as i64))]));
            gfx::text_in_line(&p, x, y, 20.0, &counts, gfx::font(12.5, 400), pal.muted);
            y += 20.0 + 12.0;
            // the moves so far, and a button to take one back
            let back = t("Back");
            let bw = form::btn_width(&p, &back, BtnKind::Normal, None);
            if form::btn(&mut kit, &p, Pos2::new(x + iw - bw, y), 30.0, "book-back", &back, BtnKind::Normal, b.line.len() > 1, None).0.clicked() { act = Some(("back".into(), String::new())); }
            let head = if !line.is_empty() { line } else if b.line[0].0 == Position::start() { t("Starting position") } else { t("The position on the board") };
            gfx::text_in_line(&p, x, y + 5.0, 20.0, &gfx::ellipsize(&p, &head, &gfx::font(14.0, 600), iw - bw - 12.0), gfx::font(14.0, 600), pal.text);
            y += 30.0 + 10.0;
            let area = Rect::from_min_size(Pos2::new(x, y), Vec2::new(iw, shown as f32 * ROW_H));
            let over = (b.rows.len() as f32 * ROW_H - area.height()).max(0.0);
            if kit.ui.rect_contains_pointer(area) { b.scroll = (b.scroll - kit.ui.ctx().input(|i| i.smooth_scroll_delta.y)).clamp(0.0, over); }
            let pc = p.with_clip_rect(area);
            if b.rows.is_empty() { gfx::text_in_line(&p, x, y + 7.0, 20.0, &t("The book has no move here."), gfx::font(13.5, 400), pal.muted); }
            let pct = shares(&b.rows.iter().map(|r| r.weight).collect::<Vec<_>>());
            for i in 0..b.rows.len() {
                let ry = y + i as f32 * ROW_H - b.scroll;
                let rr = Rect::from_min_size(Pos2::new(x, ry), Vec2::new(iw, ROW_H));
                // a row that is cut off by the edge of the list is painted but cannot be clicked
                let whole = ry >= area.top() - 0.5 && rr.bottom() <= area.bottom() + 0.5;
                if !area.intersects(rr) { continue; }
                gfx::hline(&pc, x, x + iw, rr.bottom() - 1.0, pal.line_soft);
                let mr = Rect::from_min_size(Pos2::new(x, ry), Vec2::new(iw - 190.0, ROW_H - 1.0));
                let resp = kit.hit(mr, ("book-mv", i), whole);
                if resp.hovered() { gfx::fill_rect(&pc, mr, 4.0, pal.panel2); }
                let r = &mut b.rows[i];
                gfx::text_in_line(&pc, x + 8.0, ry + 7.0, 20.0, &local_san(&r.san), gfx::font(14.0, 600), pal.text);
                gfx::text_in_line(&pc, x + 100.0, ry + 7.0, 20.0, &crate::i18n::pct1(pct[i] as f64), gfx::font(13.0, 400), pal.muted);
                if resp.on_hover_text(t("Follow this move")).clicked() { act = Some(("go".into(), r.uci.clone())); }
                if whole {
                    let fr = Rect::from_min_size(Pos2::new(x + iw - 182.0, ry + 3.0), Vec2::new(78.0, 28.0));
                    form::text_field(&mut kit, &p, fr, &format!("book-w{i}"), &mut r.text, "0", 5, false);
                    r.text.retain(|c| c.is_ascii_digit());
                    let v = r.text.parse::<u32>().unwrap_or(0).min(65535);
                    let focused = kit.ui.ctx().memory(|m| m.focused()).is_some();
                    let enter = kit.ui.ctx().input(|i| i.key_pressed(egui::Key::Enter));
                    if v != r.weight && (enter || !focused) && act.is_none() { act = Some(("set".into(), format!("{} {v}", r.uci))); }
                    let dl = t("Remove");
                    let dw = form::btn_width(&p, &dl, BtnKind::Ghost, None).min(98.0);
                    if form::btn(&mut kit, &p, Pos2::new(x + iw - dw, ry + 3.0), 28.0, &format!("book-del{i}"), &dl, BtnKind::Ghost, true, None).0.clicked() { act = Some(("set".into(), format!("{} -1", r.uci))); }
                }
            }
            y += area.height() + 12.0;
            let al = t("Add move");
            let aw = form::btn_width(&p, &al, BtnKind::Normal, None);
            form::text_field(&mut kit, &p, Rect::from_min_size(Pos2::new(x, y), Vec2::new(iw - aw - 10.0, 32.0)), "book-add", &mut b.add, &t("For example e4, Nf3, O-O or e2e4"), 12, false);
            if form::btn(&mut kit, &p, Pos2::new(x + iw - aw, y + 1.0), 30.0, "book-addb", &al, BtnKind::Normal, !b.add.trim().is_empty(), None).0.clicked() { act = Some(("add".into(), b.add.clone())); }
            y += 34.0 + 8.0;
            if !b.note.is_empty() { gfx::text_in_line(&p, x, y, 20.0, &gfx::ellipsize(&p, &b.note, &gfx::font(12.5, 400), iw), gfx::font(12.5, 400), if b.err { pal.blunder } else { pal.muted }); }
        }
        self.svg = svg;
        if close || clicked == Some(0) {
            if b.dirty && !b.closing && !b.lost { b.closing = true; b.say(t("The changes are not saved yet."), true); self.book_view = Some(b); } else { self.book_view = None; }
            return;
        }
        if b.opening || b.lost { self.book_view = Some(b); return; }
        let fen = b.pos().to_fen();
        let path = b.path.clone();
        if act.is_some() { b.note.clear(); }
        let mut add_err = None;
        match act.as_ref().map(|(a, v)| (a.as_str(), v.as_str())) {
            Some(("back", _)) => { b.line.pop(); }
            Some(("go", u)) => {
                let pos = *b.pos();
                if let Some(m) = pos.move_from_uci(u) { b.line.push((pos.apply(&m), pos.to_san(&m))); }
            }
            Some(("add", x)) => match crate::chess::typed::parse_typed(b.pos(), x, &crate::i18n::piece_letters()) {
                Ok(m) => {
                    let u = b.pos().to_uci(&m);
                    if b.rows.iter().any(|r| r.uci == u) { add_err = Some(t("This move is already in the book.")); }
                    else {
                        b.add.clear();
                        // a new move gets the highest weight in this position
                        let w = b.rows.iter().map(|r| r.weight).max().unwrap_or(0).max(1);
                        act = Some(("set".into(), format!("{u} {w}")));
                    }
                }
                Err(c) => add_err = Some(if c.is_empty() { t("No legal move matches") } else { tv("Which one: {moves}", &[("moves", &c.iter().map(|x| local_san(x)).collect::<Vec<_>>().join(", "))]) }),
            },
            _ => {}
        }
        if let Some(e) = add_err { b.say(e, true); }
        self.book_view = Some(b);
        match act.as_ref().map(|(a, v)| (a.as_str(), v.as_str())) {
            Some(("back" | "go", _)) => self.book_moves(),
            Some(("set", v)) => { if let Some((u, w)) = v.split_once(' ') { self.book_send(BookReq::Set, &[&fen, u, w]); } }
            _ => {}
        }
        match clicked {
            Some(1) => {
                if self.book_view.as_ref().is_some_and(|b| b.dirty) { if let Some(b) = self.book_view.as_mut() { b.say(t("Save the changes first."), true); } return; }
                if let Some(f) = rfd::FileDialog::new().add_filter("Polyglot, ChessBase", &["bin", "ctg", "BIN", "CTG"]).pick_file() {
                    let f = f.to_string_lossy().to_string();
                    if let Some(b) = self.book_view.as_mut() {
                        b.before = std::mem::replace(&mut b.path, f.clone());
                        if f.to_ascii_lowercase().ends_with(".ctg") { b.say(t("Reading the ChessBase book…"), false); } else { b.note.clear(); }
                    }
                    self.book_send(BookReq::Open, &[&f]);
                }
            }
            Some(2) => self.book_save_as(),
            Some(3) => if path.is_empty() { self.book_save_as() } else { self.book_send(BookReq::Save, &[&path]) },
            _ => {}
        }
    }

    fn book_save_as(&mut self) {
        let Some(f) = rfd::FileDialog::new().add_filter("Polyglot", &["bin"]).set_file_name("book.bin").save_file() else { return };
        let f = f.to_string_lossy().to_string();
        if let Some(b) = self.book_view.as_mut() { b.path = f.clone(); }
        self.book_send(BookReq::Save, &[&f]);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn shares_follow_the_weights() {
        assert_eq!(shares(&[30, 10, 0]), vec![75.0, 25.0, 0.0]);
        assert_eq!(shares(&[0, 0]), vec![0.0, 0.0]);
    }

    #[test]
    fn late_answers_and_a_lost_core() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.open_book_view();
        let old = a.book_view.as_ref().unwrap().serial;
        // the dialog is closed while a ChessBase book is read, and opened again
        a.book_view = None;
        a.open_book_view();
        let b = a.book_view.as_mut().unwrap();
        (b.path, b.opening) = ("mine.bin".into(), true);
        let new = b.serial;
        let rep = || Reply { rows: vec![vec!["ctg".into(), "positions".into(), "5".into()]], info: vec!["7".into(), "5".into()] };
        a.book_answer(BookReq::Open, old, Ok(rep()));
        a.book_answer(BookReq::Open, old, Err("This is not a Polyglot opening book".into()));
        let b = a.book_view.as_ref().unwrap();
        assert_eq!((b.path.as_str(), b.entries, b.opening, b.dirty), ("mine.bin", 0, true, false));
        // the core ends: its successor has an empty book, which is not the one on the screen
        a.md.tr.core.events.push(crate::rsdb::DbEvent::Exit);
        a.md.tr.reqs.insert(9400, CoreReq::Book(BookReq::Moves, new));
        a.train_global_tick(&egui::Context::default());
        assert!(a.book_view.as_ref().unwrap().lost);
        a.book_answer(BookReq::New, new, Ok(rep()));
        assert_eq!(a.book_view.as_ref().unwrap().entries, 0);
        drop(a);
    }

    #[test]
    fn the_line_is_numbered() {
        let p0 = Position::from_fen("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1", false).unwrap();
        let m = p0.move_from_uci("e7e5").unwrap();
        let p1 = p0.apply(&m);
        let m2 = p1.move_from_uci("g1f3").unwrap();
        let line = vec![(p0, String::new()), (p1, p0.to_san(&m)), (p1.apply(&m2), p1.to_san(&m2))];
        assert_eq!(line_text(&line), "1...e5 2.Nf3");
    }
}

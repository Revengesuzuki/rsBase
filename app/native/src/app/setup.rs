// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Set up a position, with the pencil button of the board. Pieces are placed with the left mouse button and erased
//! with the right one, also while dragging. There are controls for the side to move, castling rights, start position,
//! clear and flip, a field for the FEN, and a box for a PGN, which loads a whole game.

use egui::{Color32, Pos2, Rect, Vec2};

use super::mask::{piece, Ctx};
use super::RsApp;
use crate::wheel::DialogScroll as _;
use crate::chess::position::{sq_name, Color as Side, Position, START_FEN};
use crate::chess::pgn;
use crate::gfx;
use crate::i18n::{t, tv};
use crate::theme;
use crate::widgets::Kit;

pub struct SetupDlg {
    board: [u8; 64],
    white: bool,
    castle: [bool; 4],
    /// where the rooks of these castlings stand. In Chess960 another rook can stand further out.
    rooks: [i8; 4],
    ep: String,
    /// half-moves since the last capture or pawn move, and the number of the move
    counters: (u32, u32),
    /// a Chess960 position: castling does not need the king on e1 and the rooks in the corners
    c960: bool,
    brush: char,
    flipped: bool,
    fen: String,
    /// asked to close while a pasted game is not loaded yet, see close_with_text
    leave: bool,
    err: String,
    pgn: String,
    pgn_text: Option<String>,
    pgn_info: String,
    /// while placing or erasing with the mouse: Some(erase)
    painting: Option<bool>,
    last_sq: Option<usize>,
    turn_open: Option<Rect>,
}

impl SetupDlg {
    fn new(fen: &str, flipped: bool) -> Self {
        let p = Position::from_fen(fen, false).unwrap_or_else(|_| Position::start());
        let mut d = SetupDlg { board: [0; 64], white: true, castle: [false; 4], rooks: [-1; 4], ep: "-".into(), counters: (0, 1), c960: false, brush: 'P', flipped, fen: String::new(), leave: false, err: String::new(), pgn: String::new(), pgn_text: None, pgn_info: String::new(), painting: None, last_sq: None, turn_open: None };
        d.load(&p);
        d.sync(false);
        d
    }

    fn fen_of(&self) -> String {
        let mut s = String::new();
        for r in (0..8).rev() {
            let mut e = 0;
            for f in 0..8 {
                let p = self.board[r * 8 + f];
                if p == 0 { e += 1; } else { if e > 0 { s += &e.to_string(); } e = 0; s.push(p as char); }
            }
            if e > 0 { s += &e.to_string(); }
            if r > 0 { s.push('/'); }
        }
        let c: String = ['K', 'Q', 'k', 'q'].iter().enumerate().filter(|&(i, _)| self.castle[i] && self.can_castle(i)).map(|(i, &k)| self.rook_letter(i).unwrap_or(k)).collect();
        format!("{s} {} {} {} {} {}", if self.white { 'w' } else { 'b' }, if c.is_empty() { "-".into() } else { c }, self.ep, self.counters.0, self.counters.1)
    }

    /// Do the king and a rook stand where this castling (White O-O, O-O-O, Black O-O, O-O-O) starts? Without them the
    /// tick is off and cannot be set, and its letter in the FEN would make the position Chess960.
    fn can_castle(&self, i: usize) -> bool {
        let (kp, rp, home) = if i < 2 { (b'K', b'R', 0) } else { (b'k', b'r', 56) };
        let row = &self.board[home..home + 8];
        if !self.c960 { return row[4] == kp && row[if i % 2 == 0 { 7 } else { 0 }] == rp; }
        let Some(k) = row.iter().position(|&p| p == kp) else { return false };
        if i % 2 == 0 { row[k..].contains(&rp) } else { row[..k].contains(&rp) }
    }

    /// The letter of the file for a castling whose rook is not the outermost one, which K, Q, k and q would mean
    fn rook_letter(&self, i: usize) -> Option<char> {
        let at = usize::try_from(self.rooks[i]).ok().filter(|_| self.c960)?;
        let (rook, king) = if i < 2 { (b'R', b'K') } else { (b'r', b'k') };
        let k = self.board.iter().position(|&p| p == king)?;
        let outer = if i % 2 == 0 { at + 1..at / 8 * 8 + 8 } else { at / 8 * 8..at };
        if self.board[at] != rook || (at > k) != (i % 2 == 0) || !self.board[outer].contains(&rook) { return None; }
        let f = (b'a' + (at % 8) as u8) as char;
        Some(if i < 2 { f.to_ascii_uppercase() } else { f })
    }

    fn sync(&mut self, from_pgn: bool) {
        if !from_pgn && self.pgn_text.is_some() { self.pgn_text = None; self.pgn_info.clear(); }
        self.fen = self.fen_of();
        self.err = match Position::from_fen(&self.fen, false) { Ok(_) => String::new(), Err(e) => crate::i18n::t_err(&e) };
    }

    fn load(&mut self, p: &Position) {
        self.board = p.board;
        self.white = p.turn == Side::W;
        self.castle = p.castling;
        self.rooks = p.castle_rook;
        self.ep = if p.ep >= 0 { sq_name(p.ep as u8) } else { "-".into() };
        self.counters = (p.halfmove, p.fullmove);
        self.c960 = p.chess960;
    }

    fn set_fen(&mut self, f: &str) {
        match Position::from_fen(f.trim(), false) {
            Ok(p) => { self.load(&p); self.sync(false); }
            Err(e) => self.err = crate::i18n::t_err(&e),
        }
    }

    /// The keyboard leaves the field. A FEN that was only looked at or copied leaves a pasted game as it is.
    fn fen_done(&mut self, f: &str) {
        if f.trim() == self.fen_of() { self.sync(self.pgn_text.is_some()); } else { self.set_fen(f); }
    }

    fn paint(&mut self, s: usize, erase: bool, toggle: bool) {
        let b = self.brush as u8;
        if erase || self.brush == 'x' { self.board[s] = 0; } else { self.board[s] = if self.board[s] == b && toggle { 0 } else { b }; }
        self.ep = "-".into();
        self.counters.0 = 0;
        self.sync(false);
    }

    fn pgn_changed(&mut self) {
        let text = self.pgn.trim().to_string();
        if text.is_empty() { self.pgn_text = None; self.pgn_info.clear(); self.sync(false); return; }
        let (games, _) = pgn::parse_pgn(&text);
        let Some(g) = games.first() else { self.err = t("This is not a readable PGN"); self.pgn_text = None; self.pgn_info.clear(); return; };
        let mut g = g.clone();
        g.to_end();
        let p = *g.pos();
        self.load(&p);
        self.sync(true);
        self.pgn_text = Some(text);
        let n = g.mainline().len();
        let x = if games.len() > 1 { tv(" (first of {length} games)", &[("length", &games.len().to_string())]) } else { String::new() };
        self.pgn_info = tv("{n} half-moves read{x}. The board shows the final position.", &[("n", &n.to_string()), ("x", &x)]);
        self.err.clear();
    }
}

impl RsApp {
    pub(super) fn open_setup(&mut self) { self.setup = Some(SetupDlg::new(&self.game.pos().to_fen(), self.flipped)); }

    pub(super) fn setup_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.setup.take() else { return };
        let pal = self.pal;
        let ok_label = if d.pgn_text.is_some() { t("Load this game") } else { t("Start from this position") };
        let buttons = [if d.leave { t("Close without saving") } else { t("Cancel") }, ok_label];
        let right_w = 330.0;
        // squares of 48px, or smaller ones when the window is too low for the board and the pieces below it
        // (164 = the frame of the dialog and its distance from the window, 102 = the pieces)
        let cell = ((full.height() - 164.0 - 102.0 - 2.0) / 8.0).floor().clamp(33.0, 48.0);
        let side = 8.0 * cell;
        let w = side + 2.0 + 22.0 + right_w + 44.0;
        let body_h = side + 2.0 + 10.0 + 44.0 * 2.0 + 4.0;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "setup", &t("Set up position"), w, body_h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let (sq_light, sq_dark) = theme::board_colors(&self.s.board_theme);
        let style = self.s.piece_style.clone();
        let mut svg = std::mem::take(&mut self.svg);
        let mut turn_click = None;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body.expand(4.0)));
            if d.turn_open.is_some() { cui.disable(); }
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut c = Ctx { kit: &mut kit, p: p.clone(), pal, enter: false, wants_kb: false };
            // ---- board
            let br = Rect::from_min_size(body.min, Vec2::splat(side + 2.0));
            gfx::box_rect(&p, br, 6.0, pal.panel, pal.line);
            let resp = c.kit.ui.interact(br, egui::Id::new("setup-board"), egui::Sense::drag());
            let (down_l, down_r, pos) = c.kit.ui.ctx().input(|i| (i.pointer.primary_down(), i.pointer.secondary_down(), i.pointer.interact_pos()));
            for i in 0..64 {
                let (row, col) = (i / 8, i % 8);
                let (r, f) = (7 - row, col);
                let s = if d.flipped { (7 - r) * 8 + (7 - f) } else { r * 8 + f };
                let cr = Rect::from_min_size(Pos2::new(br.left() + 1.0 + col as f32 * cell, br.top() + 1.0 + row as f32 * cell), Vec2::splat(cell));
                let light = (r + f) % 2 == 1;
                let rad = egui::CornerRadius { nw: if i == 0 { 5 } else { 0 }, ne: if i == 7 { 5 } else { 0 }, sw: if i == 56 { 5 } else { 0 }, se: if i == 63 { 5 } else { 0 } };
                p.rect_filled(cr, rad, if light { sq_light } else { sq_dark });
                if d.board[s] != 0 { piece(c.kit, &style, d.board[s] as char, cr); }
                if resp.hovered() && pos.is_some_and(|q| cr.contains(q)) { c.kit.ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
            }
            let sq_at = |q: Pos2| -> Option<usize> {
                if !br.shrink(1.0).contains(q) { return None; }
                let col = ((q.x - br.left() - 1.0) / cell).floor().clamp(0.0, 7.0) as usize;
                let row = ((q.y - br.top() - 1.0) / cell).floor().clamp(0.0, 7.0) as usize;
                let (r, f) = (7 - row, col);
                Some(if d.flipped { (7 - r) * 8 + (7 - f) } else { r * 8 + f })
            };
            let pressed = c.kit.ui.ctx().input(|i| (i.pointer.button_pressed(egui::PointerButton::Primary), i.pointer.button_pressed(egui::PointerButton::Secondary)));
            if let Some(q) = pos {
                if (pressed.0 || pressed.1) && resp.hovered() {
                    if let Some(s) = sq_at(q) { d.paint(s, pressed.1, true); d.painting = Some(pressed.1); d.last_sq = Some(s); }
                } else if let Some(erase) = d.painting {
                    if (erase && down_r) || (!erase && down_l) {
                        if let Some(s) = sq_at(q) { if d.last_sq != Some(s) { d.paint(s, erase, false); d.last_sq = Some(s); } }
                    } else { d.painting = None; d.last_sq = None; }
                }
            }
            // ---- the pieces to choose from
            let py = br.bottom() + 10.0;
            let cw = (side - 6.0 * 4.0) / 7.0;
            for (i, pc) in "KQRBNPxkqrbnp".chars().enumerate() {
                let (row, col) = (i / 7, i % 7);
                let pr = Rect::from_min_size(Pos2::new(br.left() + col as f32 * (cw + 4.0), py + row as f32 * 48.0), Vec2::new(cw, 44.0));
                let on = d.brush == pc;
                let r = c.kit.hit(pr, ("setup-pal", i), true).on_hover_text(if pc == 'x' { t("Erase") } else { pc.to_string() });
                // a light square behind the pieces, because the black ones are hard to see on the dark theme
                let bg = if pc != 'x' { sq_light } else if on { pal.accent_soft } else { pal.well };
                gfx::box_rect(&p, pr, 6.0, bg, if on { pal.accent } else { pal.line });
                if on { p.rect_stroke(pr.expand(1.0), 7.0, egui::Stroke::new(2.0, pal.accent), egui::StrokeKind::Middle); }
                if pc == 'x' { gfx::text_center(&p, pr.center(), "×", gfx::font(20.0, 400), pal.muted); }
                else { let s = pr.height() - 4.0; piece(c.kit, &style, pc, Rect::from_center_size(pr.center(), Vec2::splat(s))); }
                if r.clicked() { d.brush = pc; }
            }
            // ---- right column
            let x = br.right() + 22.0;
            let rw = body.right() - x;
            // in a low window the field for the PGN gets smaller, and the empty line for errors is left out
            let low = body.height() < 456.0;
            let pgn_h = if low { (body.height() - 340.0).clamp(40.0, 84.0) } else { 84.0 };
            let mut y = body.top();
            c.label(x, y, &t("Side to move"));
            let tr = Rect::from_min_size(Pos2::new(x, y + 23.0), Vec2::new(rw, 32.0));
            if c.select(tr, "setup-turn", &if d.white { t("White to move") } else { t("Black to move") }, d.turn_open.is_some()) { turn_click = Some(tr); }
            y += 55.0 + 14.0;
            c.label(x, y, &t("Castling rights"));
            y += 23.0;
            let half = (rw - 10.0) / 2.0;
            let labels = [t("White O-O"), t("White O-O-O"), t("Black O-O"), t("Black O-O-O")];
            let mut changed = false;
            for (i, l) in labels.iter().enumerate() {
                let can = d.can_castle(i);
                let was = d.castle[i] && can;
                let mut on = was;
                let ink = c.pal;
                if !can { c.pal.text = ink.faint; c.pal.muted = ink.line; c.pal.faint = ink.line; }
                c.check(x + (i % 2) as f32 * (half + 10.0), y + (i / 2) as f32 * (LINE + 6.0), half, &format!("setup-c{i}"), &mut on, l);
                c.pal = ink;
                if can && on != was { d.castle[i] = on; changed = true; }
            }
            if changed { d.sync(false); }
            y += 2.0 * LINE + 6.0 + 14.0;
            let mut bx = x;
            for (i, l) in [t("Start position"), t("Clear"), t("Flip")].iter().enumerate() {
                let bw = (gfx::text_width(&p, l, gfx::font(13.0, 500)) + 26.0).ceil();
                let r = Rect::from_min_size(Pos2::new(bx, y), Vec2::new(bw, 32.0));
                let resp = c.kit.hit(r, ("setup-btn", i), true);
                gfx::box_rect(&p, r, 6.0, if resp.hovered() { pal.panel3 } else { pal.panel2 }, if resp.hovered() { pal.faint } else { pal.line });
                gfx::text_center(&p, r.center(), l, gfx::font(13.0, 500), pal.text);
                if resp.clicked() {
                    match i { 0 => d.set_fen(START_FEN), 1 => { d.board = [0; 64]; d.castle = [false; 4]; d.ep = "-".into(); d.counters = (0, 1); d.c960 = false; d.sync(false); } _ => d.flipped = !d.flipped }
                }
                bx += bw + 8.0;
            }
            y += 32.0 + 14.0;
            c.label(x, y, &t("FEN"));
            let fr = Rect::from_min_size(Pos2::new(x, y + 23.0), Vec2::new(rw, 32.0));
            let mut f = d.fen.clone();
            let eid = egui::Id::new("setup-fen");
            let had = c.kit.ui.ctx().memory(|m| m.has_focus(eid));
            gfx::box_rect(&p, fr, 6.0, pal.well, if had { pal.accent } else { pal.line_soft });
            {
                let er = fr.shrink2(Vec2::new(11.0, 7.0));
                let mut iu = c.kit.ui.new_child(egui::UiBuilder::new().max_rect(er));
                let r = iu.add_sized(er.size(), egui::TextEdit::singleline(&mut f).id(eid).frame(egui::Frame::NONE).margin(egui::Margin::ZERO).font(gfx::mono(11.5)).text_color(pal.text).char_limit(120));
                if r.lost_focus() { d.fen_done(&f); } else if r.changed() { d.fen = f; }
            }
            y += 55.0 + 14.0;
            c.label(x, y, &t("PGN"));
            let pr = Rect::from_min_size(Pos2::new(x, y + 23.0), Vec2::new(rw, pgn_h));
            gfx::box_rect(&p, pr, 6.0, pal.well, pal.line_soft);
            {
                let er = pr.shrink2(Vec2::new(11.0, 7.0));
                let mut iu = c.kit.ui.new_child(egui::UiBuilder::new().max_rect(er));
                let mut tx = d.pgn.clone();
                let r = egui::ScrollArea::vertical().id_salt("setup-pgn-sc").max_height(er.height()).show_in_dialog(&mut iu, |su| su.add_sized(Vec2::new(er.width(), er.height()), egui::TextEdit::multiline(&mut tx).id(egui::Id::new("setup-pgn")).frame(egui::Frame::NONE).margin(egui::Margin::ZERO).font(gfx::mono(11.5)).text_color(pal.text)
                    .hint_text(egui::RichText::new(t("Paste a PGN (moves, optionally with headers) to load a whole game")).color(pal.faint)).desired_width(er.width()))).inner;
                if r.changed() { d.pgn = tx; d.leave = false; d.pgn_changed(); }
            }
            y += 23.0 + pgn_h + 4.0;
            if !d.pgn_info.is_empty() { y += c.hint(x, y, rw, &d.pgn_info) + 4.0; }
            y += 10.0;
            if !d.err.is_empty() {
                let g = gfx::galley_lines(&p, &d.err, gfx::font(13.0, 400), pal.blunder, rw, 19.0);
                let n = g.rows.len() as f32;
                gfx::paint_lines(&p, x, y, 19.0, 13.0, g, pal.blunder);
                y += n * 19.0;
            } else if !low { y += 20.0; }
            if !low { y += 14.0; }
            c.hint(x, y, rw, &t("Left click places a piece, right click erases. Drag to paint."));
        }
        self.svg = svg;
        if let Some(r) = turn_click { d.turn_open = Some(r); }
        if let Some(anchor) = d.turn_open {
            let opts = vec![("w".to_string(), t("White to move")), ("b".to_string(), t("Black to move"))];
            match super::settings_view::popup(ui, full, &pal, anchor, &opts, if d.white { "w" } else { "b" }, "setup-turn-pop") {
                super::settings_view::PopOut::Pick(v) => { if d.white != (v == "w") { d.white = v == "w"; d.ep = "-".into(); } d.turn_open = None; d.sync(false); }
                super::settings_view::PopOut::Close => d.turn_open = None,
                super::settings_view::PopOut::None => {}
            }
        }
        match clicked {
            Some(1) => {
                if let Some(text) = d.pgn_text.clone() {
                    if self.open_pgn_text(&text, "") { self.game.to_end(); self.changed(false); }
                    return;
                }
                match Position::from_fen(&d.fen, false) {
                    Ok(pos) => { let f = pos.to_fen(); self.open_new_game(&f); }
                    Err(e) => { d.err = crate::i18n::t_err(&e); self.setup = Some(d); }
                }
            }
            Some(_) => {}
            None => {
                // the first Esc closes an open list of choices
                let list = d.turn_open.is_some();
                if close { d.turn_open = None; }
                let typed = !d.pgn.trim().is_empty();
                if list || !self.close_with_text(egui::Id::new("setup-pgn"), &mut d.leave, typed, close) { self.setup = Some(d); }
            }
        }
        let _ = Color32::TRANSPARENT;
    }
}

const LINE: f32 = 13.5 * 1.45;

#[cfg(test)]
mod tests {
    use super::*;
    fn put(d: &mut SetupDlg, pc: char, s: &str) { d.brush = pc; let at = crate::chess::position::sq_from_name(s).unwrap() as usize; d.paint(at, false, false); }

    #[test]
    fn castling_keeps_its_rook() {
        for f in ["1r2kr1r/8/8/8/8/8/8/RR2KR1R w FBfb - 0 1", "rnbqkbnr/8/8/8/8/8/8/RNBQKBNR w KQkq - 0 1", "4k3/8/8/8/8/8/8/1RK2R1R w HB - 0 1", "4k3/8/8/8/8/8/8/1RK2R1R w F - 0 1"] {
            let p = Position::from_fen(f, false).unwrap();
            let d = SetupDlg::new(f, false);
            assert_eq!(Position::from_fen(&d.fen, false).unwrap().to_fen(), p.to_fen());
        }
    }

    #[test]
    fn a_castled_position_is_no_chess960() {
        let mut d = SetupDlg::new(START_FEN, false);
        for (pc, s) in [('x', "e1"), ('x', "h1"), ('K', "g1"), ('R', "f1")] { put(&mut d, pc, s); }
        assert!(d.fen.ends_with(" w kq - 0 1"), "{}", d.fen);
        assert!(!Position::from_fen(&d.fen, false).unwrap().chess960);
        // the ticks go with the king or the rook, and come back with it
        assert_eq!([0, 1, 2, 3].map(|i| d.can_castle(i)), [false, false, true, true]);
        for (pc, s) in [('K', "e1"), ('x', "g1"), ('R', "h1"), ('x', "a1")] { put(&mut d, pc, s); }
        assert_eq!([0, 1, 2, 3].map(|i| d.can_castle(i)), [true, false, true, true]);
        assert!(d.fen.ends_with(" w Kkq - 0 1"), "{}", d.fen);
        // a Chess960 position keeps its castling rights
        let f = crate::app::edit::chess960_fen(100);
        let d = SetupDlg::new(&f, false);
        assert_eq!(Position::from_fen(&d.fen, false).unwrap().to_fen(), Position::from_fen(&f, false).unwrap().to_fen());
    }

    #[test]
    fn a_pasted_game_survives_a_look_at_the_fen() {
        let mut d = SetupDlg::new(START_FEN, false);
        d.pgn = "1. e4 e5".into();
        d.pgn_changed();
        let f = d.fen.clone();
        d.fen_done(&f);
        assert!(d.pgn_text.is_some() && !d.pgn_info.is_empty() && d.err.is_empty());
        d.fen_done("8/5k2/8/8/8/3K4/4P3/8 b - - 12 57");
        assert!(d.pgn_text.is_none());
        d.set_fen("x");
        assert!(!d.err.is_empty());
        let f = d.fen_of();
        d.fen_done(&f);
        assert!(d.err.is_empty());
    }

    #[test]
    fn the_move_number_is_kept() {
        let f = "8/5k2/8/8/8/3K4/4P3/8 b - - 12 57";
        let mut d = SetupDlg::new(f, false);
        assert_eq!(d.fen, f);
        put(&mut d, 'P', "a2");
        assert!(d.fen.ends_with(" b - - 0 57"));
    }
}

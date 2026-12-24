// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The chess board: squares, coordinates, last move, selection, targets of the selected piece, moves by dragging or
//! clicking, promotion picker, arrows and coloured squares drawn with the right button, engine arrows, and the 160 ms
//! animation of a move. Pieces, arrows and marks are SVG pictures drawn by resvg.

use std::time::Instant;

use egui::{Color32, CursorIcon, PointerButton, Pos2, Rect, Sense, Vec2};

use crate::chess::game::{Shape, ShapeColor};
use crate::chess::position::{Color as Side, Flag, Move, Position};
use crate::gfx::{self, SvgCache};
use crate::theme::{self, rgba};

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum ArrowColor { Green, Red, Blue, Yellow, Engine, Slate, EngineAlt }
impl ArrowColor {
    fn hex(self) -> &'static str {
        match self { Self::Green => "#4f8a57", Self::Red => "#b4513f", Self::Blue => "#3f6fae", Self::Yellow => "#c0922c", Self::Engine => "#2f62a6", Self::Slate => "#4d535c", Self::EngineAlt => "#6a645b" }
    }
    pub fn from_shape(c: ShapeColor) -> Self { match c { ShapeColor::Green => Self::Green, ShapeColor::Red => Self::Red, ShapeColor::Blue => Self::Blue, ShapeColor::Yellow => Self::Yellow } }
}

#[derive(Clone, Debug, PartialEq)]
pub struct AutoShape { pub from: u8, pub to: u8, pub color: ArrowColor, pub width: f32, pub opacity: f32 }

/// Square: the left button was pressed on any square. Only the "Board sight" training uses it.
pub enum BoardEvent { Move(Move), Shapes(Vec<Shape>), Select(u8), Square(u8) }

struct Drag { from: u8, start: Pos2, moved: bool, was_selected: bool }
struct Anim { moves: Vec<(u8, u8, u8)>, start: Instant, ms: f32 } // (piece, from, to)

#[derive(Default)]
pub struct Board {
    pub selected: Option<u8>,
    drag: Option<Drag>,
    right_from: Option<(u8, ShapeColor)>,
    promo: Option<(u8, Vec<Move>)>,
    anim: Option<Anim>,
    pub hover_sq: Option<u8>,
}

/// The marks that the board draws by itself, each with its own switch in Settings → Appearance
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Marks { pub last_move: bool, pub legal_moves: bool, pub check: bool }

pub struct BoardView<'a> {
    pub pos: &'a Position,
    pub flipped: bool,
    pub last_move: Option<(u8, u8)>,
    pub can_move: bool,
    pub coords: bool,
    pub marks: Marks,
    pub board_theme: &'a str,
    pub piece_style: &'a str,
    pub user_shapes: &'a [Shape],
    pub auto_shapes: &'a [AutoShape],
    pub hints: &'a [(u8, u8)], // (square, 0 good / 1 ok / 2 bad) for assisted analysis
    pub hint_shapes: bool,     // the set for colour blindness: a shape of its own for each class
}

/// A target square of the assisted analysis for colour-blind users: blue dot good, yellow ring so-so, orange square bad
fn hint_shape(p: &egui::Painter, r: Rect, class: u8) {
    let (c, s) = (r.center(), r.width());
    let edge = egui::Stroke::new(1.5, rgba(20, 20, 20, 0.75));
    match class {
        0 => { p.circle(c, s * 0.17, theme::rgb(0, 114, 178), edge); }
        1 => { p.circle_stroke(c, s * 0.17, egui::Stroke::new(s * 0.07 + 3.0, rgba(20, 20, 20, 0.75))); p.circle_stroke(c, s * 0.17, egui::Stroke::new(s * 0.07, theme::rgb(240, 228, 66))); }
        _ => { p.rect(Rect::from_center_size(c, Vec2::splat(s * 0.30)), 0.0, theme::rgb(213, 94, 0), edge, egui::StrokeKind::Middle); }
    }
}

impl Board {
    /// Starts the animation of a move that was just made (the pieces slide for 160 ms). The app calls it when it
    /// steps by one move.
    pub fn animate(&mut self, before: &Position, m: &Move, back: bool, ms: f32) {
        if ms <= 0.0 { self.anim = None; return; }
        let mut moves = vec![];
        let rank = if before.turn == Side::W { 0u8 } else { 56 };
        match m.flag {
            Flag::CastleK | Flag::CastleQ => {
                let k = m.flag == Flag::CastleK;
                let (kt, rt) = (rank + if k { 6 } else { 2 }, rank + if k { 5 } else { 3 });
                moves.push((m.piece, m.from, kt));
                moves.push((before.board[m.rook_from as usize], m.rook_from, rt));
            }
            _ => moves.push((if m.promotion != 0 && !back { m.promotion } else { m.piece }, m.from, m.to)),
        }
        if back { for x in &mut moves { std::mem::swap(&mut x.1, &mut x.2); } }
        self.anim = Some(Anim { moves, start: Instant::now(), ms });
    }
    pub fn cancel_anim(&mut self) { self.anim = None; }
    pub fn animating(&self) -> bool { self.anim.as_ref().is_some_and(|a| a.start.elapsed().as_secs_f32() * 1000.0 < a.ms) }
    pub fn clear_selection(&mut self) { self.selected = None; self.promo = None; self.drag = None; }

    pub fn sq_rect(rect: Rect, s: u8, flipped: bool) -> Rect {
        let size = rect.width() / 8.0;
        let (f, r) = ((s & 7) as f32, (s >> 3) as f32);
        let (x, y) = if flipped { (7.0 - f, r) } else { (f, 7.0 - r) };
        Rect::from_min_size(Pos2::new(rect.left() + x * size, rect.top() + y * size), Vec2::splat(size))
    }
    fn sq_at(rect: Rect, p: Pos2, flipped: bool) -> Option<u8> {
        if !rect.contains(p) { return None; }
        let size = rect.width() / 8.0;
        let x = (((p.x - rect.left()) / size).floor() as i32).clamp(0, 7);
        let y = (((p.y - rect.top()) / size).floor() as i32).clamp(0, 7);
        let (f, r) = if flipped { (7 - x, y) } else { (x, 7 - y) };
        Some((r * 8 + f) as u8)
    }

    pub fn show(&mut self, ui: &mut egui::Ui, rect: Rect, v: &BoardView, svg: &mut SvgCache, pal_panel: Color32, pal_panel2: Color32, pal_line: Color32) -> Vec<BoardEvent> {
        let mut events = vec![];
        let ctx = ui.ctx().clone();
        let id = ui.id().with("board");
        let resp = ui.interact(rect, id, Sense::click_and_drag());
        crate::a11y::board(&resp, v.pos);
        let painter = ui.painter_at(rect.expand(2.0));
        let size = rect.width() / 8.0;
        let (light, dark) = theme::board_colors(v.board_theme);
        let pointer = ctx.input(|i| i.pointer.interact_pos().or(i.pointer.hover_pos()));

        // ---- input
        if self.promo.is_none() {
            let (pressed_l, pressed_r, released_l, released_r, mods) = ctx.input(|i| (
                i.pointer.button_pressed(PointerButton::Primary), i.pointer.button_pressed(PointerButton::Secondary),
                i.pointer.button_released(PointerButton::Primary), i.pointer.button_released(PointerButton::Secondary), i.modifiers));
            if let Some(p) = pointer {
                if resp.hovered() && pressed_r {
                    if let Some(s) = Self::sq_at(rect, p, v.flipped) {
                        let c = if mods.shift { ShapeColor::Red } else if mods.alt { ShapeColor::Blue } else if mods.ctrl || mods.command { ShapeColor::Yellow } else { ShapeColor::Green };
                        self.right_from = Some((s, c));
                    }
                }
                if released_r {
                    if let Some((from, color)) = self.right_from.take() {
                        if let Some(to) = Self::sq_at(rect, p, v.flipped) {
                            let mut shapes = v.user_shapes.to_vec();
                            if let Some(i) = shapes.iter().position(|x| x.from == from && x.to == to) { shapes.remove(i); } else { shapes.push(Shape { from, to, color }); }
                            events.push(BoardEvent::Shapes(shapes));
                        }
                    }
                }
                if resp.hovered() && pressed_l {
                    if let Some(s) = Self::sq_at(rect, p, v.flipped) {
                        events.push(BoardEvent::Square(s));
                        let own = v.pos.board[s as usize] != 0 && Side::of(v.pos.board[s as usize]) == v.pos.turn && v.can_move;
                        let target_of_sel = self.selected.map(|sel| sel != s && (!own || v.pos.moves_from(sel).iter().any(|m| m.to == s))).unwrap_or(false);
                        if target_of_sel {
                            let from = self.selected.unwrap();
                            self.try_move(v.pos, from, s, &mut events);
                        } else if !own {
                            self.selected = None;
                        } else {
                            let was = self.selected == Some(s);
                            self.selected = Some(s);
                            if !was { events.push(BoardEvent::Select(s)); }
                            self.drag = Some(Drag { from: s, start: p, moved: false, was_selected: was });
                        }
                    }
                }
                if let Some(d) = &mut self.drag {
                    if !d.moved && (p - d.start).length() >= 4.0 { d.moved = true; }
                    self.hover_sq = if d.moved { Self::sq_at(rect, p, v.flipped) } else { None };
                }
                if released_l {
                    if let Some(d) = self.drag.take() {
                        self.hover_sq = None;
                        if !d.moved { if d.was_selected { self.selected = None; } }
                        else {
                            match Self::sq_at(rect, p, v.flipped) {
                                Some(t) if t != d.from => self.try_move(v.pos, d.from, t, &mut events),
                                _ => self.selected = None,
                            }
                        }
                    }
                }
            }
            if resp.hovered() {
                if let Some(p) = pointer { if let Some(s) = Self::sq_at(rect, p, v.flipped) {
                    let pc = v.pos.board[s as usize];
                    if (pc != 0 && Side::of(pc) == v.pos.turn && v.can_move) || self.selected.is_some() { ctx.set_cursor_icon(if self.drag.as_ref().map(|d| d.moved).unwrap_or(false) { CursorIcon::Grabbing } else { CursorIcon::PointingHand }); }
                } }
            }
        }

        // ---- squares and highlights
        for s in 0..64u8 {
            let r = Self::sq_rect(rect, s, v.flipped);
            let is_light = ((s >> 3) + (s & 7)) % 2 == 1;
            painter.rect_filled(r, 0.0, if is_light { light } else { dark });
            if let Some((a, b)) = v.last_move.filter(|_| v.marks.last_move) { if s == a || s == b { painter.rect_filled(r, 0.0, theme::sq_last()); } }
            if self.selected == Some(s) { painter.rect_filled(r, 0.0, theme::sq_sel()); }
        }
        // a soft red glow under a king in check
        if v.marks.check && v.pos.in_check(v.pos.turn) {
            let k = v.pos.king_square(v.pos.turn);
            if k >= 0 {
                let r = Self::sq_rect(rect, k as u8, v.flipped);
                let key = "check-glow";
                let svgt = || "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\"><defs><radialGradient id=\"g\" cx=\"50%\" cy=\"50%\" r=\"70.7%\"><stop offset=\"0\" stop-color=\"rgb(212,72,60)\" stop-opacity=\"0.95\"/><stop offset=\"0.4\" stop-color=\"rgb(212,72,60)\" stop-opacity=\"0.55\"/><stop offset=\"0.72\" stop-color=\"rgb(212,72,60)\" stop-opacity=\"0\"/></radialGradient></defs><rect width=\"100\" height=\"100\" fill=\"url(#g)\"/></svg>".to_string();
                if let Some(t) = svg.get(&ctx, key, svgt, r.size()) { gfx::paint_texture(&painter, &t, r, Color32::WHITE); }
            }
        }
        // coloured squares stored in the game, drawn under the pieces
        for sh in v.user_shapes.iter().filter(|x| x.from == x.to) {
            let r = Self::sq_rect(rect, sh.from, v.flipped);
            let c = hex_color(ArrowColor::from_shape(sh.color).hex());
            painter.rect_filled(r, 0.0, theme::with_alpha(c, 0.5));
        }
        // targets of the selected piece
        if let Some(sel) = self.selected {
            // the colours of the assisted analysis have their own switch, so they are drawn without the other targets too
            for m in if v.marks.legal_moves || !v.hints.is_empty() { v.pos.moves_from(sel) } else { vec![] } {
                let r = Self::sq_rect(rect, m.to, v.flipped);
                let hint = v.hints.iter().find(|h| h.0 == m.to).map(|h| h.1);
                if hint.is_none() && !v.marks.legal_moves { continue; }
                let col = match hint { Some(0) => rgba(86, 178, 92, 0.9), Some(1) => rgba(222, 178, 52, 0.9), Some(2) => rgba(214, 78, 66, 0.9), _ => theme::sq_target() };
                let capture = v.pos.board[m.to as usize] != 0 && m.flag != Flag::CastleK && m.flag != Flag::CastleQ || m.flag == Flag::EnPassant;
                // on a piece that can be captured the shape goes into the corner, because the piece would cover it
                if let (true, Some(h)) = (v.hint_shapes, hint) {
                    let r = if capture { Rect::from_center_size(Pos2::new(r.right() - size * 0.17, r.top() + size * 0.17), Vec2::splat(size * 0.7)) } else { r };
                    hint_shape(&painter, r, h);
                    continue;
                }
                if capture {
                    let rr = r.shrink(size * 0.04);
                    painter.circle_stroke(rr.center(), rr.width() / 2.0 - 2.5, egui::Stroke::new(5.0, col));
                } else {
                    painter.circle_filled(r.center(), size * 0.15, col);
                }
            }
            if let Some(h) = self.hover_sq { let r = Self::sq_rect(rect, h, v.flipped); painter.rect_stroke(r.shrink(2.0), 0.0, egui::Stroke::new(4.0, rgba(255, 255, 255, 0.55)), egui::StrokeKind::Middle); }
        }
        // coordinates: files along the bottom edge, ranks along the left edge
        if v.coords {
            let f = gfx::font(10.0, 600);
            let on_light = theme::rgb(125, 115, 102);
            let on_dark = theme::rgb(241, 236, 228);
            for i in 0..8u8 {
                // squares of the bottom row
                let s = if v.flipped { 56 + (7 - i) } else { i };
                let r = Self::sq_rect(rect, s, v.flipped);
                let light_sq = ((s >> 3) + (s & 7)) % 2 == 1;
                let file = (b'a' + (s & 7)) as char;
                let fw = gfx::text_width(&painter, &file.to_string(), f.clone());
                gfx::text_in_line(&painter, r.right() - 3.0 - fw, r.bottom() - 15.0, 14.5, &file.to_string(), f.clone(), if light_sq { on_light } else { on_dark });
                // squares of the left column
                let s = if v.flipped { 7 + 8 * i } else { 8 * (7 - i) };
                let r = Self::sq_rect(rect, s, v.flipped);
                let light_sq = ((s >> 3) + (s & 7)) % 2 == 1;
                let rank = ((s >> 3) + 1).to_string();
                gfx::text_in_line(&painter, r.left() + 3.0, r.top() + 1.0, 14.5, &rank, f.clone(), if light_sq { on_light } else { on_dark });
            }
        }

        // ---- pieces (with the move animation)
        let anim_t = self.anim.as_ref().map(|a| (a.start.elapsed().as_secs_f32() * 1000.0 / a.ms).min(1.0));
        if let Some(t) = anim_t { if t >= 1.0 { self.anim = None; } else { ctx.request_repaint(); } }
        let dragging = self.drag.as_ref().filter(|d| d.moved).map(|d| d.from);
        let piece_tex = |svg: &mut SvgCache, p: u8| svg.get(&ctx, &format!("pc-{}-{}", v.piece_style, p as char), || crate::pieces::markup(p, v.piece_style), Vec2::splat(size));
        for s in 0..64u8 {
            let p = v.pos.board[s as usize];
            if p == 0 { continue; }
            let mut r = Self::sq_rect(rect, s, v.flipped);
            if let (Some(a), Some(t)) = (&self.anim, anim_t) {
                if let Some(&(_, from, _)) = a.moves.iter().find(|x| x.2 == s && x.0 == p) {
                    let e = ease(t);
                    let fr = Self::sq_rect(rect, from, v.flipped);
                    r = r.translate((fr.min - r.min) * (1.0 - e));
                }
            }
            if let Some(tx) = piece_tex(svg, p) {
                let tint = if dragging == Some(s) { Color32::from_white_alpha(77) } else { Color32::WHITE };
                gfx::paint_texture(&painter, &tx, r, tint);
            }
        }

        // ---- arrows and circles: the engine's lines first, the user's own on top
        let mut svg_body = String::new();
        let center = |s: u8| { let r = Self::sq_rect(Rect::from_min_size(Pos2::ZERO, Vec2::splat(800.0)), s, v.flipped); (r.center().x as f64, r.center().y as f64) };
        let mut all: Vec<AutoShape> = v.auto_shapes.iter().rev().cloned().collect();
        for sh in v.user_shapes.iter().filter(|x| x.from != x.to) { all.push(AutoShape { from: sh.from, to: sh.to, color: ArrowColor::from_shape(sh.color), width: 14.0, opacity: 0.78 }); }
        for sh in &all {
            if sh.from == sh.to {
                let (cx, cy) = center(sh.from);
                svg_body += &format!("<circle cx=\"{cx}\" cy=\"{cy}\" r=\"43\" fill=\"none\" stroke=\"{}\" stroke-width=\"6\" opacity=\"{}\"/>", sh.color.hex(), sh.opacity);
            } else {
                svg_body += &arrow_svg(center(sh.from), center(sh.to), sh.width as f64, sh.color.hex(), sh.opacity);
            }
        }
        if !svg_body.is_empty() {
            let key = format!("arrows-{:x}", hash(&svg_body));
            let body = svg_body.clone();
            if let Some(t) = svg.get(&ctx, &key, move || format!("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 800 800\">{body}</svg>"), rect.size()) {
                gfx::paint_texture(&painter, &t, rect, Color32::WHITE);
            }
        }

        // ---- the piece being dragged follows the pointer
        if let (Some(from), Some(p)) = (dragging, pointer) {
            let pc = v.pos.board[from as usize];
            if pc != 0 {
                if let Some(tx) = piece_tex(svg, pc) {
                    let r = Rect::from_center_size(p, Vec2::splat(size));
                    let top = ctx.layer_painter(egui::LayerId::new(egui::Order::Tooltip, id.with("drag")));
                    // shadow 6px below the piece, blurred by 8px, 35% black
                    if let Some(sh) = svg.get(&ctx, &format!("pcs-{}-{}", v.piece_style, pc as char), || shadow_markup(pc, v.piece_style), Vec2::splat(size)) {
                        gfx::paint_texture(&top, &sh, r.translate(Vec2::new(0.0, 6.0)), Color32::from_black_alpha(90));
                    }
                    gfx::paint_texture(&top, &tx, r, Color32::WHITE);
                }
            }
        }

        // ---- promotion picker. A game that ends on time meanwhile takes it away.
        if !v.can_move { self.promo = None; }
        if let Some((to, cands)) = self.promo.clone() {
            painter.rect_filled(rect, 0.0, rgba(12, 16, 20, 0.48));
            let r = Self::sq_rect(rect, to, v.flipped);
            let top = (r.top() - rect.top()).abs() < 1.0;
            let bx = Rect::from_min_size(Pos2::new(r.left(), if top { rect.top() } else { rect.center().y }), Vec2::new(size, rect.height() / 2.0));
            gfx::shadow(&painter, bx, 4.0, 0.3);
            gfx::box_rect(&painter, bx, 4.0, pal_panel, pal_line);
            let order: [u8; 4] = if top { *b"qnrb" } else { *b"brnq" };
            let white = v.pos.turn == Side::W;
            let mut chosen: Option<Option<u8>> = None;
            for (i, t) in order.iter().enumerate() {
                let cell = Rect::from_min_size(Pos2::new(bx.left(), bx.top() + i as f32 * bx.height() / 4.0), Vec2::new(size, bx.height() / 4.0));
                let rr = ui.interact(cell, id.with(("promo", i)), Sense::click());
                if rr.hovered() { painter.rect_filled(cell.shrink(1.0), 3.0, pal_panel2); ctx.set_cursor_icon(CursorIcon::PointingHand); }
                let pc = if white { t.to_ascii_uppercase() } else { *t };
                if let Some(tx) = piece_tex(svg, pc) { gfx::paint_texture(&painter, &tx, cell.shrink(size * 0.04), Color32::WHITE); }
                if rr.clicked() { chosen = Some(Some(*t)); }
            }
            if chosen.is_none() && ctx.input(|i| i.pointer.any_pressed()) {
                if let Some(p) = pointer { if !bx.contains(p) { chosen = Some(None); } }
            }
            if ctx.input(|i| i.key_pressed(egui::Key::Escape)) { chosen = Some(None); }
            if let Some(c) = chosen {
                self.promo = None;
                if let Some(t) = c { if let Some(m) = cands.iter().find(|m| m.promotion.to_ascii_lowercase() == t) { events.push(BoardEvent::Move(*m)); } }
            }
        }
        events
    }

    fn try_move(&mut self, pos: &Position, from: u8, to: u8, events: &mut Vec<BoardEvent>) {
        let legal = pos.legal_moves();
        let mut cands: Vec<Move> = legal.iter().filter(|m| m.from == from && m.to == to).copied().collect();
        if cands.is_empty() && pos.chess960 {
            let rank = if pos.turn == Side::W { 0 } else { 56 };
            cands = legal.iter().filter(|m| m.from == from && matches!(m.flag, Flag::CastleK | Flag::CastleQ) && rank + if m.flag == Flag::CastleK { 6 } else { 2 } == to).copied().collect();
        }
        self.selected = None;
        if cands.is_empty() { return; }
        if cands.len() > 1 { self.promo = Some((to, cands)); return; }
        events.push(BoardEvent::Move(cands[0]));
    }
}

fn ease(t: f32) -> f32 {
    // cubic-bezier(0.2, 0.7, 0.2, 1), the easing curve used everywhere in the app, solved for x = t
    let (x1, y1, x2, y2) = (0.2f32, 0.7f32, 0.2f32, 1.0f32);
    let bez = |a: f32, b: f32, s: f32| 3.0 * a * s * (1.0 - s).powi(2) + 3.0 * b * s * s * (1.0 - s) + s.powi(3);
    let (mut lo, mut hi) = (0.0f32, 1.0f32);
    for _ in 0..24 { let m = (lo + hi) / 2.0; if bez(x1, x2, m) < t { lo = m; } else { hi = m; } }
    bez(y1, y2, (lo + hi) / 2.0)
}

fn hash(s: &str) -> u64 { use std::hash::{Hash, Hasher}; let mut h = std::collections::hash_map::DefaultHasher::new(); s.hash(&mut h); h.finish() }

pub fn hex_color(h: &str) -> Color32 {
    let v = u32::from_str_radix(h.trim_start_matches('#'), 16).unwrap_or(0);
    Color32::from_rgb((v >> 16) as u8, (v >> 8) as u8, v as u8)
}

/// A dark silhouette of a piece, for the shadow while dragging
fn shadow_markup(p: u8, style: &str) -> String {
    let m = crate::pieces::markup(p, style);
    m.replacen("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">", "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"-10 -10 120 120\"><defs><filter id=\"b\"><feGaussianBlur stdDeviation=\"5\"/></filter></defs><g filter=\"url(#b)\" fill=\"#ffffff\">", 1)
        .replace("</svg>", "</g></svg>")
}

/// One arrow as a single outline of shaft and head. The arrow of a knight move bends once.
fn arrow_svg(a: (f64, f64), b: (f64, f64), w: f64, color: &str, opacity: f32) -> String {
    let (x1, y1) = a;
    let (x2, y2) = b;
    let sx = ((x2 - x1) / 100.0).round();
    let sy = ((y2 - y1) / 100.0).round();
    let knight = (sx.abs() == 1.0 && sy.abs() == 2.0) || (sx.abs() == 2.0 && sy.abs() == 1.0);
    let pts: Vec<(f64, f64)> = if knight { if sy.abs() == 2.0 { vec![a, (x1, y2), b] } else { vec![a, (x2, y1), b] } } else { vec![a, b] };
    let head = w * 2.1;
    let wing = w * 1.45;
    let (px, py) = pts[pts.len() - 2];
    let l = ((x2 - px).powi(2) + (y2 - py).powi(2)).sqrt().max(1.0);
    let (ux, uy) = ((x2 - px) / l, (y2 - py) / l);
    let tip = (x2 - ux * 6.0, y2 - uy * 6.0);
    let base = (tip.0 - ux * head, tip.1 - uy * head);
    let (qx, qy) = pts[1];
    let l0 = ((qx - x1).powi(2) + (qy - y1).powi(2)).sqrt().max(1.0);
    let start = (x1 + (qx - x1) / l0 * 14.0, y1 + (qy - y1) / l0 * 14.0);
    let mut line = vec![start];
    line.extend(pts[1..pts.len() - 1].iter().copied());
    line.push(base);
    let poly = line.iter().map(|p| format!("{:.2},{:.2}", p.0, p.1)).collect::<Vec<_>>().join(" ");
    let (nx, ny) = (-uy, ux);
    let bb = (base.0 + ux, base.1 + uy);
    format!(
        "<g opacity=\"{opacity}\"><polyline points=\"{poly}\" fill=\"none\" stroke=\"{color}\" stroke-width=\"{w}\" stroke-linejoin=\"round\" stroke-linecap=\"round\"/><path d=\"M{:.2},{:.2} L{:.2},{:.2} L{:.2},{:.2} L{:.2},{:.2} Z\" fill=\"{color}\" stroke=\"{color}\" stroke-width=\"2\" stroke-linejoin=\"round\"/></g>",
        tip.0, tip.1, base.0 + nx * wing, base.1 + ny * wing, bb.0, bb.1, base.0 - nx * wing, base.1 - ny * wing
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use egui::{pos2, vec2, Event, Modifiers};

    const ALL: Marks = Marks { last_move: true, legal_moves: true, check: true };
    const OFF: Marks = Marks { last_move: false, legal_moves: false, check: false };

    /// Draws the board once per entry of `frames`, each with its own input. Returns the number of shapes in the last
    /// frame and all moves that were made. White is in check from the bishop that went from d8 to h4.
    fn draw(b: &mut Board, marks: Marks, frames: Vec<Vec<Event>>) -> (usize, Vec<String>) {
        let pos = Position::from_fen("4k3/8/8/8/7b/8/6P1/4K2R w - - 0 1", false).unwrap();
        let ctx = egui::Context::default();
        gfx::install_fonts(&ctx);
        let mut svg = SvgCache::default();
        let (mut shapes, mut moves) = (0, vec![]);
        for events in frames {
            let input = egui::RawInput { screen_rect: Some(Rect::from_min_size(Pos2::ZERO, vec2(400.0, 400.0))), events, ..Default::default() };
            let mut out = ctx.run_ui(input, |ui| {
                let v = BoardView { pos: &pos, flipped: false, last_move: Some((59, 31)), can_move: true, coords: true, marks, board_theme: "stone", piece_style: "classic", user_shapes: &[], auto_shapes: &[], hints: &[], hint_shapes: false };
                let rect = Rect::from_min_size(Pos2::ZERO, vec2(400.0, 400.0));
                for e in b.show(ui, rect, &v, &mut svg, Color32::WHITE, Color32::WHITE, Color32::WHITE) { if let BoardEvent::Move(m) = e { moves.push(pos.to_uci(&m)); } }
            });
            out.textures_delta.clear();
            shapes = out.shapes.len();
        }
        (shapes, moves)
    }

    #[test]
    fn every_mark_can_be_turned_off_alone() {
        let count = |marks, selected| draw(&mut Board { selected, ..Default::default() }, marks, vec![vec![]; 2]).0;
        let king = Some(4); // Kd1, Kd2, Ke2 and Kf1
        let all = count(ALL, king);
        assert_eq!(all - count(Marks { last_move: false, ..ALL }, king), 2, "the two squares of the last move");
        assert_eq!(all - count(Marks { legal_moves: false, ..ALL }, king), 4, "the dots");
        assert_eq!(all - count(Marks { check: false, ..ALL }, king), 1, "the red glow");
        assert_eq!(all - count(OFF, king), 7);
        assert_eq!(count(ALL, Some(7)) - count(Marks { legal_moves: false, ..ALL }, Some(7)), 1, "the ring around the bishop");
    }

    #[test]
    fn moves_are_made_the_same_way_without_the_marks() {
        let button = |p: Pos2, pressed| Event::PointerButton { pos: p, button: PointerButton::Primary, pressed, modifiers: Modifiers::NONE };
        let (e1, e2, e4) = (pos2(225.0, 375.0), pos2(225.0, 325.0), pos2(225.0, 225.0));
        let click = |p| vec![vec![Event::PointerMoved(p)], vec![button(p, true)], vec![button(p, false)]];
        let drag = |a, b| vec![vec![Event::PointerMoved(a)], vec![button(a, true)], vec![Event::PointerMoved(b)], vec![button(b, false)]];
        for marks in [ALL, OFF] {
            assert_eq!(draw(&mut Board::default(), marks, [click(e1), click(e2)].concat()).1, ["e1e2"]);
            assert_eq!(draw(&mut Board::default(), marks, drag(e1, e2)).1, ["e1e2"]);
            // not a legal move
            assert!(draw(&mut Board::default(), marks, [click(e1), click(e4)].concat()).1.is_empty());
            assert!(draw(&mut Board::default(), marks, drag(e1, e4)).1.is_empty());
        }
    }
}

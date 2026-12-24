// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The controls for dialogs: labelled fields, drop-downs with their list of choices, check boxes with a wrapped
//! label, text fields, progress bars and tables. Their sizes follow a CSS design.

use egui::{Color32, Key, Pos2, Rect, Response, Vec2};

use super::settings_view::{popup, PopOut};
use crate::gfx;
use crate::theme::{self, Palette};
use crate::widgets::Kit;

/// line height of text with 13.5px, at 1.45
pub const LH: f32 = 13.5 * 1.45;
/// height of a labelled field: the label of 12.5px, a gap of 5px and the control of 32px
pub const FIELD_H: f32 = 18.125 + 5.0 + 32.0;

/// Paints a label above a control and returns the top of the control.
pub fn label(p: &egui::Painter, pal: &Palette, x: f32, y: f32, text: &str) -> f32 {
    gfx::text_in_line(p, x, y, 18.125, text, gfx::font(12.5, 500), pal.muted);
    y + 18.125 + 5.0
}

/// A drop-down. Returns its response.
pub fn select(kit: &mut Kit, p: &egui::Painter, r: Rect, id: &str, text: &str, open: bool, enabled: bool) -> Response {
    let pal = *kit.pal;
    let resp = kit.hit(r, ("form-sel", id.to_string()), enabled);
    let a = if enabled { 1.0 } else { 0.5 };
    gfx::box_rect(p, r, 6.0, pal.well, theme::with_alpha(if open { pal.accent } else if resp.hovered() { pal.line } else { pal.line_soft }, a));
    let f = gfx::fit_font(p, text, &[14.0, 13.0, 12.0], 400, r.width() - 41.0);
    let lab = gfx::ellipsize(p, text, &f, r.width() - 41.0);
    gfx::text_in_line(p, r.left() + 11.0, r.top(), 32.0, &lab, f, theme::with_alpha(pal.text, a));
    kit.icon("caret", Pos2::new(r.right() - 16.0, r.center().y), 14.0, pal.muted);
    resp
}

/// A labelled drop-down. Returns true when it was clicked.
pub fn select_field(kit: &mut Kit, p: &egui::Painter, x: f32, y: f32, w: f32, id: &str, label_text: &str, value: &str, open: bool) -> (bool, Rect) {
    let pal = *kit.pal;
    let top = label(p, &pal, x, y, label_text);
    let r = Rect::from_min_size(Pos2::new(x, top), Vec2::new(w, 32.0));
    (select(kit, p, r, id, value, open, true).clicked(), r)
}

/// The choices of an open drop-down. Returns Some(value) when one was picked; `close` is set when the list should
/// close.
pub fn select_popup(ui: &mut egui::Ui, full: Rect, pal: &Palette, anchor: Rect, opts: &[(String, String)], cur: &str, id: &str, close: &mut bool) -> Option<String> {
    match popup(ui, full, pal, anchor, opts, cur, id) {
        PopOut::Pick(v) => { *close = true; Some(v) }
        PopOut::Close => { *close = true; None }
        PopOut::None => None,
    }
}

/// The height of a check box with this label at this width
pub fn check_height(p: &egui::Painter, pal: &Palette, text: &str, w: f32) -> f32 {
    let g = gfx::galley_lines(p, text, gfx::font(13.5, 400), pal.text, w - 23.0, LH);
    (g.rows.len() as f32 * LH).max(17.0)
}

/// A check box of 15px with a wrapped label. Returns (toggled, height).
pub fn check(kit: &mut Kit, p: &egui::Painter, x: f32, y: f32, w: f32, id: &str, text: &str, on: bool) -> (bool, f32) {
    let pal = *kit.pal;
    let g = gfx::galley_lines(p, text, gfx::font(13.5, 400), pal.text, w - 23.0, LH);
    let tw = g.rows.iter().map(|r| r.rect().width()).fold(0.0, f32::max);
    let h = (g.rows.len() as f32 * LH).max(17.0);
    let cr = Rect::from_min_size(Pos2::new(x, y), Vec2::new(23.0 + tw, h));
    let resp = kit.hit(cr, ("form-check", id.to_string()), true);
    let bx = Rect::from_min_size(Pos2::new(x, y + 2.0), Vec2::splat(15.0));
    if on { gfx::fill_rect(p, bx, 3.0, pal.accent); kit.icon("check", bx.center(), 13.0, pal.accent_ink); }
    else { gfx::box_rect(p, bx, 3.0, pal.panel, if resp.hovered() { pal.muted } else { pal.faint }); }
    gfx::paint_lines(p, x + 23.0, y, LH, 13.5, g, pal.text);
    (resp.clicked(), h)
}

/// A text field with one line. Returns (Enter was pressed in it, has focus).
pub fn text_field(kit: &mut Kit, p: &egui::Painter, r: Rect, id: &str, v: &mut String, hint: &str, limit: usize, focus_now: bool) -> bool {
    let pal = *kit.pal;
    let eid = egui::Id::new(("form-in", id.to_string()));
    let has_focus = kit.ui.ctx().memory(|m| m.has_focus(eid));
    let hovered = kit.ui.rect_contains_pointer(r);
    if has_focus { p.rect_stroke(r.expand(1.5), 7.5, egui::Stroke::new(3.0, theme::with_alpha(pal.accent, 0.22)), egui::StrokeKind::Middle); }
    gfx::box_rect(p, r, 6.0, pal.well, if has_focus { pal.accent } else if hovered { pal.line } else { pal.line_soft });
    let er = Rect::from_min_max(Pos2::new(r.left() + 11.0, r.top() + 6.0), Pos2::new(r.right() - 11.0, r.bottom() - 6.0));
    let mut cui = kit.ui.new_child(egui::UiBuilder::new().max_rect(er).layer_id(p.layer_id()));
    let te = egui::TextEdit::singleline(v).id(eid).frame(egui::Frame::NONE).margin(egui::Margin::ZERO).font(gfx::font(14.0, 400))
        .text_color(pal.text).hint_text(egui::RichText::new(hint).color(pal.faint)).desired_width(er.width()).char_limit(limit);
    let resp = cui.add_sized(er.size(), te);
    if focus_now { resp.request_focus(); }
    has_focus && kit.ui.ctx().input(|i| i.key_pressed(Key::Enter))
}

/// A paragraph of muted text with 12px. Returns its height.
pub fn small_para(p: &egui::Painter, pal: &Palette, x: f32, y: f32, w: f32, text: &str, color: Option<Color32>) -> f32 {
    let lh = 12.0 * 1.45;
    let g = gfx::galley_lines(p, text, gfx::font(12.0, 400), color.unwrap_or(pal.muted), w, lh);
    let h = g.rows.len() as f32 * lh;
    gfx::paint_lines(p, x, y, lh, 12.0, g, color.unwrap_or(pal.muted));
    h
}

pub fn small_para_height(p: &egui::Painter, pal: &Palette, w: f32, text: &str) -> f32 {
    let lh = 12.0 * 1.45;
    gfx::galley_lines(p, text, gfx::font(12.0, 400), pal.muted, w, lh).rows.len() as f32 * lh
}

/// A progress bar: 4px high, with the finished part in the accent colour
pub fn progress(p: &egui::Painter, pal: &Palette, x: f32, y: f32, w: f32, frac: f32) {
    let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(w, 4.0));
    gfx::fill_rect(p, r, 2.0, pal.line);
    let d = Rect::from_min_size(r.min, Vec2::new((w * frac.clamp(0.0, 1.0)).round(), 4.0));
    if d.width() > 0.0 { gfx::fill_rect(p, d, 2.0, pal.accent); }
}

/// One cell of a table: the text, left-aligned or centred, and whether it is bold
#[derive(Clone)]
pub struct Cell { pub text: String, pub left: bool, pub bold: bool }

pub fn cell(text: impl Into<String>) -> Cell { Cell { text: text.into(), left: false, bold: false } }
pub fn lcell(text: impl Into<String>) -> Cell { Cell { text: text.into(), left: true, bold: false } }

/// The widths of the columns of a table (padding 5px 8px, no wrapping)
pub fn xt_widths(p: &egui::Painter, head: &[Cell], rows: &[Vec<Cell>]) -> Vec<f32> {
    let mut w: Vec<f32> = head.iter().map(|c| gfx::text_width(p, &c.text, gfx::font(12.0, 600)) + 16.0).collect();
    for r in rows { for (i, c) in r.iter().enumerate() { if i < w.len() { w[i] = w[i].max(gfx::text_width(p, &c.text, gfx::font(13.0, if c.bold { 700 } else { 400 })) + 16.0); } } }
    w.iter().map(|x| x.ceil()).collect()
}

/// Height of the head of a table and of its rows
pub const XT_HEAD_H: f32 = 5.0 + 15.6 + 5.0 + 1.0;
pub const XT_ROW_H: f32 = 5.0 + 16.9 + 5.0 + 1.0;

/// Paints a table at (x, y) with the given column widths. `clip` limits the drawing to the visible part when the
/// table scrolls.
pub fn paint_xt(p: &egui::Painter, pal: &Palette, x: f32, y: f32, widths: &[f32], head: &[Cell], rows: &[Vec<Cell>]) -> f32 {
    let total: f32 = widths.iter().sum();
    let mut cx = x;
    for (i, c) in head.iter().enumerate() {
        let w = widths[i];
        let f = gfx::font(12.0, 600);
        if c.left { gfx::text_in_line(p, cx + 8.0, y + 5.0, 15.6, &c.text, f, pal.muted); }
        else { let tw = gfx::text_width(p, &c.text, f.clone()); gfx::text_in_line(p, cx + (w - tw) / 2.0, y + 5.0, 15.6, &c.text, f, pal.muted); }
        cx += w;
    }
    let mut yy = y + XT_HEAD_H;
    gfx::hline(p, x, x + total, yy - 1.0, pal.line);
    for r in rows {
        if yy > p.clip_rect().bottom() { yy += XT_ROW_H; continue; }
        let mut cx = x;
        for (i, c) in r.iter().enumerate() {
            let Some(&w) = widths.get(i) else { break };
            let f = gfx::font(13.0, if c.bold { 700 } else { 400 });
            if c.left { gfx::text_in_line(p, cx + 8.0, yy + 5.0, 16.9, &c.text, f, pal.text); }
            else { let tw = gfx::text_width(p, &c.text, f.clone()); gfx::text_in_line(p, cx + (w - tw) / 2.0, yy + 5.0, 16.9, &c.text, f, pal.text); }
            cx += w;
        }
        yy += XT_ROW_H;
        gfx::hline(p, x, x + total, yy - 1.0, pal.line_soft);
    }
    yy - y
}

/// Kinds of buttons: outlined, primary (the main action, raised), ghost (only text) and link
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum BtnKind { Normal, Primary, Ghost, Link }

/// The width of a button (text of 13px, padding 0 12, and for an icon 16px with a gap of 6px)
pub fn btn_width(p: &egui::Painter, label: &str, kind: BtnKind, icon: Option<&str>) -> f32 {
    if kind == BtnKind::Link { return gfx::text_width(p, label, gfx::font(12.5, 400)).ceil(); }
    let f = gfx::font(13.0, if kind == BtnKind::Primary { 600 } else { 500 });
    (12.0 + icon.map(|_| 16.0 + 6.0).unwrap_or(0.0) + gfx::text_width(p, label, f) + 12.0 + 2.0).ceil()
}

/// A button at `pos` with height h. Returns (response, rect).
pub fn btn(kit: &mut Kit, p: &egui::Painter, pos: Pos2, h: f32, id: &str, label: &str, kind: BtnKind, enabled: bool, icon: Option<&str>) -> (Response, Rect) {
    let pal = *kit.pal;
    let w = btn_width(p, label, kind, icon);
    let r = Rect::from_min_size(pos, Vec2::new(w, h));
    let resp = kit.hit(r, ("form-btn", id.to_string()), enabled);
    let hov = enabled && resp.hovered();
    let a = if enabled { 1.0 } else { 0.42 };
    if kind == BtnKind::Link {
        let c = theme::with_alpha(if hov { pal.text } else { pal.muted }, a);
        let tr = gfx::text_in_line(p, r.left(), r.top(), h, label, gfx::font(12.5, 400), c);
        if hov { p.hline(tr.x_range(), (tr.bottom() - 1.5).round() + 0.5, egui::Stroke::new(1.0, c)); }
        return (resp, r);
    }
    let (bg, border, fg) = match kind {
        BtnKind::Primary => (if hov { if pal.dark { theme::rgb(0x3a, 0x40, 0x47) } else { pal.panel2 } } else if pal.dark { pal.panel3 } else { pal.bg }, if pal.dark { Color32::TRANSPARENT } else { pal.line }, pal.text),
        BtnKind::Ghost => (if hov { pal.panel2 } else { Color32::TRANSPARENT }, Color32::TRANSPARENT, if hov { pal.text } else { pal.muted }),
        _ => (if hov { pal.panel2 } else { Color32::TRANSPARENT }, pal.line, pal.text),
    };
    gfx::box_rect(p, r, 6.0, theme::with_alpha(bg, a), theme::with_alpha(border, a));
    let f = gfx::font(13.0, if kind == BtnKind::Primary { 600 } else { 500 });
    let tw = gfx::text_width(p, label, f.clone());
    let content = icon.map(|_| 22.0).unwrap_or(0.0) + tw;
    let mut x = r.center().x - content / 2.0;
    if let Some(ic) = icon { kit.icon(ic, Pos2::new(x + 8.0, r.center().y), 16.0, theme::with_alpha(if kind == BtnKind::Primary { pal.muted } else { fg }, a)); x += 22.0; }
    gfx::text_in_line(p, x, r.top(), h, label, f, theme::with_alpha(fg, a));
    (resp, r)
}

/// A row of buttons that wraps, with gaps of 8. Returns (index of the clicked one, height).
pub fn btn_row(kit: &mut Kit, p: &egui::Painter, x: f32, y: f32, w: f32, id: &str, items: &[(String, BtnKind, bool, Option<&str>)]) -> (Option<usize>, f32) {
    let mut cx = x;
    let mut cy = y;
    let mut out = None;
    let link = items.iter().all(|it| it.1 == BtnKind::Link);
    let (h, gx, gy) = if link { (19.0, 14.0, 2.0) } else { (32.0, 8.0, 8.0) };
    for (i, (label, kind, en, icon)) in items.iter().enumerate() {
        let bw = btn_width(p, label, *kind, *icon);
        if cx > x && cx + bw > x + w { cx = x; cy += h + gy; }
        let (r, _) = btn(kit, p, Pos2::new(cx, cy), h, &format!("{id}-{i}"), label, *kind, *en, *icon);
        if r.clicked() { out = Some(i); }
        cx += bw + gx;
    }
    (out, if items.is_empty() { 0.0 } else { cy + h - y })
}

/// Divides a row of choices into rows. Each button is 22 wider than its text. Returns [(index, width)] for each row.
pub fn seg_rows(p: &egui::Painter, opts: &[String], w: f32, wrap: bool) -> Vec<Vec<(usize, f32)>> {
    let mut rows: Vec<Vec<(usize, f32)>> = vec![vec![]];
    let mut used = 0.0;
    for (i, o) in opts.iter().enumerate() {
        let bw = gfx::text_width(p, o, gfx::font(13.0, 600)) + 20.0 + if o.starts_with('\u{1}') { 19.0 } else { 0.0 };
        if wrap && !rows.last().unwrap().is_empty() && used + SEG_GAP + bw > w - 2.0 * SEG_PAD { rows.push(vec![]); used = 0.0; }
        used += if rows.last().unwrap().is_empty() { bw } else { SEG_GAP + bw };
        rows.last_mut().unwrap().push((i, bw));
    }
    rows
}

/// A row of choices has no border, a padding of 2, and buttons 30 high with gaps of 2, also between wrapped rows.
pub const SEG_PAD: f32 = 2.0;
pub const SEG_GAP: f32 = 2.0;
pub fn seg_height(rows: usize) -> f32 { 2.0 * SEG_PAD + rows as f32 * 30.0 + (rows as f32 - 1.0).max(0.0) * SEG_GAP }

/// The height of a labelled row of choices
pub fn seg_field_h(rows: &[Vec<(usize, f32)>]) -> f32 { 18.125 + 5.0 + seg_height(rows.len()) }

/// The background of one button in a row of choices: the chosen one stands out more than the one under the mouse.
pub fn seg_btn_bg(p: &egui::Painter, pal: &Palette, r: Rect, on: bool, hovered: bool) {
    if on { gfx::fill_rect(p, r, 4.0, pal.panel3); } else if hovered { gfx::fill_rect(p, r, 4.0, pal.panel2); }
}

/// A dialog whose contents (height `h`) do not fit into the window: the mouse wheel moves them. Returns how far they
/// are scrolled and the part of the window they may paint in; `ui` and the painter are clipped to it by the caller.
pub fn scroll_body(ui: &egui::Ui, p: &egui::Painter, pal: &Palette, key: &str, body: Rect, h: f32) -> (f32, Rect) {
    let over = h - body.height();
    if over < 1.0 { return (0.0, p.clip_rect()); }
    let clip = body.expand2(Vec2::new(10.0, 4.0));
    let id = egui::Id::new(("dialog-scroll", key));
    let (at, wheel) = ui.input(|i| (i.pointer.hover_pos(), i.smooth_scroll_delta.y));
    let mut y = ui.data(|d| d.get_temp::<f32>(id)).unwrap_or(0.0);
    if at.is_some_and(|q| clip.contains(q)) { y -= wheel; }
    let y = y.clamp(0.0, over);
    ui.data_mut(|d| d.insert_temp(id, y));
    let bar = body.height() * body.height() / h;
    gfx::fill_rect(p, Rect::from_min_size(Pos2::new(body.right() + 6.0, body.top() + y / over * (body.height() - bar)), Vec2::new(3.0, bar)), 1.5, pal.line);
    (y, clip)
}

/// A labelled row of choices. An option can start with "\u{1}w", "\u{1}b" or "\u{1}r" to get a coloured dot. Returns
/// (index of the picked one, height).
pub fn seg(kit: &mut Kit, p: &egui::Painter, x: f32, y: f32, w: f32, id: &str, label: &str, opts: &[String], sel: usize, wrap: bool) -> (Option<usize>, f32) {
    let pal = *kit.pal;
    let mut yy = y;
    if !label.is_empty() { gfx::text_in_line(p, x, yy, 18.125, label, gfx::font(12.5, 500), pal.muted); yy += 18.125 + 5.0; }
    let rows = seg_rows(p, opts, w, wrap);
    let sh = seg_height(rows.len());
    let sr = Rect::from_min_size(Pos2::new(x, yy), Vec2::new(w, sh));
    gfx::fill_rect(p, sr, 6.0, pal.well);
    let mut out = None;
    let mut by = sr.top() + SEG_PAD;
    for row in &rows {
        let content: f32 = row.iter().map(|x| x.1).sum::<f32>() + SEG_GAP * (row.len() as f32 - 1.0);
        let extra = ((sr.width() - 2.0 * SEG_PAD - content) / row.len() as f32).max(0.0);
        let mut bx = sr.left() + SEG_PAD;
        for &(i, bw) in row {
            let br = Rect::from_min_size(Pos2::new(bx, by), Vec2::new(bw + extra, 30.0));
            let resp = kit.hit(br, ("seg", id.to_string(), i), true);
            let on = i == sel;
            seg_btn_bg(p, &pal, br, on, resp.hovered());
            let col = if on || resp.hovered() { pal.text } else { pal.muted };
            let f = gfx::font(13.0, if on { 600 } else { 400 });
            let (dot, text) = match opts[i].strip_prefix('\u{1}') { Some(rest) => (rest.chars().next(), rest[1..].to_string()), None => (None, opts[i].clone()) };
            let tw = gfx::text_width(p, &text, f.clone());
            let cw = tw + if dot.is_some() { 19.0 } else { 0.0 };
            let mut tx = br.center().x - cw / 2.0;
            if let Some(d) = dot {
                let c = Pos2::new(tx + 6.0, br.center().y);
                match d {
                    'w' => { p.circle_filled(c, 6.0, theme::rgb(0xf2, 0xf2, 0xee)); }
                    'b' => { p.circle_filled(c, 6.0, theme::rgb(0x1c, 0x1d, 0x1c)); }
                    _ => {
                        p.circle_filled(c, 6.0, theme::rgb(0xf2, 0xf2, 0xee));
                        p.with_clip_rect(Rect::from_min_max(Pos2::new(c.x, c.y - 7.0), Pos2::new(c.x + 7.0, c.y + 7.0))).circle_filled(c, 6.0, theme::rgb(0x1c, 0x1d, 0x1c));
                    }
                }
                p.circle_stroke(c, 6.0, egui::Stroke::new(1.0, pal.line));
                tx += 19.0;
            }
            gfx::text_in_line(p, tx, br.top(), 30.0, &text, f, col);
            if resp.clicked() { out = Some(i); }
            bx += bw + extra + SEG_GAP;
        }
        by += 30.0 + SEG_GAP;
    }
    (out, yy + sh - y)
}

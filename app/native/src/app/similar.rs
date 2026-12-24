// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Database → Tools → Similar positions: the games of the list whose main line comes closest to the position on the
//! board, judged by the pawn structure and, if wanted, the material. The C++ core searches ("similar" in
//! engine/src/db/rsdb.cpp). A game opens at its most similar position.

use egui::{Color32, Key, Pos2, Rect, Vec2};

use super::RsApp;
use crate::wheel::DialogScroll as _;
use crate::gfx;
use crate::i18n::{format_int, t, tn, tv};
use crate::theme;
use crate::widgets::Kit;

const MINS: [i32; 5] = [60, 70, 80, 90, 100];
pub const MAX_ROWS: usize = 200;
const STORE_KEY: &str = "rs.similar.v1";

/// The question: how similar, and whether the material counts. `open`: the drop-down is open.
#[derive(Clone, Debug)]
pub struct SimilarAsk { pub fen: String, pub min: i32, pub mat: bool, pub open: bool }

#[derive(Clone, Debug, PartialEq)]
pub struct SimRow { pub gid: u32, pub ply: i64, pub pct: i64, pub white: String, pub black: String, pub welo: String, pub belo: String, pub result: String, pub date: String, pub event: String }

#[derive(Clone, Debug)]
pub struct SimilarResult { pub rows: Vec<SimRow>, pub found: u64, pub read: u64, pub min: i32, pub mat: bool }

/// Reads the "sm" rows of the core's answer.
pub fn parse_rows(rows: &[Vec<String>]) -> Vec<SimRow> {
    let g = |f: &Vec<String>, i: usize| f.get(i).cloned().unwrap_or_default();
    let n = |f: &Vec<String>, i: usize| f.get(i).and_then(|x| x.parse::<i64>().ok()).unwrap_or(0);
    rows.iter().filter(|f| f.first().map(|s| s.as_str()) == Some("sm")).map(|f| SimRow {
        gid: n(f, 1) as u32, ply: n(f, 2), pct: n(f, 3), white: g(f, 4), black: g(f, 5), welo: g(f, 6), belo: g(f, 7), result: g(f, 8), date: g(f, 9), event: g(f, 10),
    }).collect()
}

/// "12." / "12…" / "start": the move after which the game is most similar
pub fn move_no(ply: i64) -> String { if ply <= 0 { "start".into() } else { format!("{}{}", (ply + 1) / 2, if ply % 2 == 1 { "." } else { "…" }) } }

fn min_label(v: i32) -> String { if v == 100 { t("Only the same structure (100%)") } else { tv("At least {v}% alike", &[("v", &v.to_string())]) } }

/// A picture of the position with only its pawns and kings, seen from White
fn structure_svg(fen: &str, style: &str, board_theme: &str) -> String {
    let (light, dark) = theme::board_colors(board_theme);
    let hex = |c: Color32| format!("#{:02x}{:02x}{:02x}", c.r(), c.g(), c.b());
    let q = 21.0;
    let mut out = vec!["<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 168 168\" width=\"168\" height=\"168\">".to_string()];
    let place = fen.split(' ').next().unwrap_or("");
    let mut board = [0u8; 64];
    for (ri, row) in place.split('/').enumerate() {
        let mut f = 0usize;
        for c in row.bytes() {
            if c.is_ascii_digit() { f += (c - b'0') as usize; } else if f < 8 && ri < 8 { board[(7 - ri) * 8 + f] = c; f += 1; }
        }
    }
    for s in 0..64usize {
        let (f, r) = (s % 8, s / 8);
        let is_light = (f + r) % 2 == 1;
        out.push(format!("<rect x=\"{}\" y=\"{}\" width=\"{q}\" height=\"{q}\" fill=\"{}\"/>", f as f32 * q, (7 - r) as f32 * q, hex(if is_light { light } else { dark })));
    }
    for (s, &p) in board.iter().enumerate() {
        if !b"pPkK".contains(&p) || p == 0 { continue; }
        let (f, r) = (s % 8, s / 8);
        let m = crate::pieces::markup(p, style);
        let inner = m.replacen("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">", "", 1).replace("</svg>", "");
        out.push(format!("<g transform=\"translate({} {}) scale({})\">{inner}</g>", f as f32 * q, (7 - r) as f32 * q, q / 100.0));
    }
    out.push("</svg>".into());
    out.join("")
}

const LH: f32 = 13.5 * 1.45;

impl RsApp {
    pub(super) fn open_similar(&mut self) {
        if self.db.view == 0 { self.show_toast(&t("Open a database first"), false); return; }
        let saved = self.store.get(STORE_KEY).map(|s| s.to_string()).unwrap_or_default();
        let min = saved.split(['{', ',', '}']).find_map(|kv| kv.trim().strip_prefix("\"min\":").and_then(|v| v.trim().parse::<i32>().ok())).filter(|v| MINS.contains(v)).unwrap_or(80);
        let mat = !saved.contains("\"mat\":false");
        self.db.similar_ask = Some(SimilarAsk { fen: self.game.pos().to_fen(), min, mat, open: false });
    }

    fn similar_run(&mut self, a: &SimilarAsk) {
        self.store.set(STORE_KEY, &format!("{{\"min\":{},\"mat\":{}}}", a.min, a.mat));
        self.db.similar = None;
        self.db.wait = Some((t("Similar positions"), t("Reading the games…")));
        if !self.db_similar_request(a.fen.clone(), a.min, a.mat) { self.db.wait = None; self.show_toast(&t("The database core closed; reopen the database"), true); }
    }

    pub(super) fn similar_answer(&mut self, min: i32, mat: bool, r: Result<crate::rsdb::Reply, String>) {
        self.db.wait = None;
        let r = match r { Ok(r) => r, Err(e) => { self.show_toast(&tv("Could not search: {message}", &[("message", &e)]), true); return; } };
        let rows = parse_rows(&r.rows);
        let found = r.info.first().and_then(|x| x.parse().ok()).unwrap_or(0);
        let read = r.info.get(1).and_then(|x| x.parse().ok()).unwrap_or(0);
        if rows.is_empty() {
            self.show_toast(&tv("No game of the {count} came {min}% close", &[("count", &tn("{n} game", "{n} games", read as i64, &[])), ("min", &min.to_string())]), false);
            return;
        }
        self.db.similar = Some(SimilarResult { rows, found, read, min, mat });
    }

    /// The dialog "Similar positions": the picture of the pawn structure, an explanation, the drop-down and the check
    /// box
    pub(super) fn similar_ask_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut a) = self.db.similar_ask.clone() else { return };
        let pal = self.pal;
        let w = 460.0f32.min(full.width() - 40.0);
        let gw = w - 42.0 - 168.0 - 16.0;
        let p0 = ui.painter().clone();
        let para = tv("Compares the pawn structure on the board with every position of the games in the list ({count}). Pawns on the same squares count; pawns on only one of the two boards count against.",
            &[("count", &tn("{n} game", "{n} games", self.db.view as i64, &[]))]);
        let pl = 12.0 * 1.45;
        let pg = gfx::galley_lines(&p0, &para, gfx::font(12.0, 400), pal.muted, gw, pl);
        let check_text = t("Same material too (each piece more or less: −15%)");
        let cg = gfx::galley_lines(&p0, &check_text, gfx::font(13.5, 400), pal.text, gw - 23.0, LH);
        let para_h = pg.rows.len() as f32 * pl;
        let field_y = para_h + 12.0;
        let check_y = field_y + 55.0 + 12.0;
        let grow_h = check_y + cg.rows.len() as f32 * LH;
        let body_h = grow_h.max(168.0);
        let (body, layer, clicked, mut close) = self.modal_frame(ui, full, "similar-ask", &t("Similar positions"), w, body_h, &[t("Cancel"), t("Search")]);
        if close && a.open { close = false; a.open = false; }
        let p = ui.painter().clone().with_layer_id(layer);
        let style = self.s.piece_style.clone();
        let bt = self.s.board_theme.clone();
        let mut svg = std::mem::take(&mut self.svg);
        let sel_rect: Rect;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            if a.open { cui.disable(); }
            let ctx = cui.ctx().clone();
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let pic = Rect::from_min_size(body.min, Vec2::splat(168.0));
            let key = format!("sim-pic:{}:{style}:{bt}", a.fen.split(' ').next().unwrap_or(""));
            if let Some(tex) = kit.svg.get(&ctx, &key, || structure_svg(&a.fen, &style, &bt), pic.size()) {
                // the picture is square; for round corners the corners are covered with the colour of the dialog
                gfx::paint_texture(&p, &tex, pic, Color32::WHITE);
            }
            let gx = body.left() + 168.0 + 16.0;
            gfx::paint_lines(&p, gx, body.top(), pl, 12.0, pg, pal.muted);
            gfx::text_in_line(&p, gx, body.top() + field_y, 18.0, &t("Similarity"), gfx::font(12.5, 500), pal.muted);
            sel_rect = Rect::from_min_size(Pos2::new(gx, body.top() + field_y + 23.0), Vec2::new(gw, 32.0));
            let resp = kit.hit(sel_rect, "sim-min", true);
            gfx::box_rect(&p, sel_rect, 6.0, pal.well, if a.open { pal.accent } else if resp.hovered() { pal.line } else { pal.line_soft });
            let lab = gfx::ellipsize(&p, &min_label(a.min), &gfx::font(14.0, 400), gw - 41.0);
            gfx::text_in_line(&p, sel_rect.left() + 11.0, sel_rect.top(), 32.0, &lab, gfx::font(14.0, 400), pal.text);
            kit.icon("caret", Pos2::new(sel_rect.right() - 16.0, sel_rect.center().y), 14.0, pal.muted);
            if resp.clicked() { a.open = true; }
            // the check box
            let tw = cg.rows.iter().map(|r| r.rect().width()).fold(0.0, f32::max);
            let cr = Rect::from_min_size(Pos2::new(gx, body.top() + check_y), Vec2::new(23.0 + tw, (cg.rows.len() as f32 * LH).max(17.0)));
            let cresp = kit.hit(cr, "sim-mat", true);
            let bx = Rect::from_min_size(Pos2::new(gx, cr.top() + 2.0), Vec2::splat(15.0));
            if a.mat { gfx::fill_rect(&p, bx, 3.0, pal.accent); kit.icon("check", bx.center(), 13.0, pal.accent_ink); }
            else { gfx::box_rect(&p, bx, 3.0, pal.panel, if cresp.hovered() { pal.muted } else { pal.faint }); }
            gfx::paint_lines(&p, gx + 23.0, cr.top(), LH, 13.5, cg, pal.text);
            if cresp.clicked() { a.mat = !a.mat; }
        }
        self.svg = svg;
        if a.open {
            let layer2 = crate::overflow::layer(egui::LayerId::new(egui::Order::Tooltip, egui::Id::new("sim-pop")));
            let p2 = ui.painter().clone().with_layer_id(layer2);
            let item_h = 30.0;
            let h = 12.0 + MINS.len() as f32 * item_h;
            let r = Rect::from_min_size(Pos2::new(sel_rect.left(), sel_rect.bottom() + 4.0), Vec2::new(sel_rect.width(), h));
            let pui = ui.new_child(egui::UiBuilder::new().layer_id(layer2).max_rect(full));
            let back = pui.interact(full, egui::Id::new("sim-pop-back"), egui::Sense::click());
            gfx::shadow(&p2, r, 8.0, pal.shadow_a);
            gfx::box_rect(&p2, r, 8.0, if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg }, pal.line);
            let mut pick = None;
            for (i, v) in MINS.iter().enumerate() {
                let ir = Rect::from_min_size(Pos2::new(r.left() + 6.0, r.top() + 6.0 + i as f32 * item_h), Vec2::new(r.width() - 12.0, item_h));
                let resp = pui.interact(ir, egui::Id::new(("sim-pop-o", i)), egui::Sense::click()); crate::a11y::named(&resp);
                let sel = *v == a.min;
                if resp.hovered() || sel { gfx::fill_rect(&p2, ir, 4.0, if sel { pal.accent_soft } else { pal.panel2 }); }
                gfx::text_in_line(&p2, ir.left() + 10.0, ir.top(), item_h, &min_label(*v), gfx::font(13.0, 400), pal.text);
                if resp.clicked() { pick = Some(*v); }
            }
            if let Some(v) = pick { a.min = v; a.open = false; }
            else if back.clicked() && !r.contains(back.interact_pointer_pos().unwrap_or(r.center())) { a.open = false; }
        }
        let enter = !a.open && ui.ctx().input(|i| i.key_pressed(Key::Enter));
        if clicked == Some(1) || enter { self.db.similar_ask = None; self.similar_run(&a); return; }
        self.db.similar_ask = if close || clicked == Some(0) { None } else { Some(a) };
    }

    /// The dialog "Reading the games…" while a tool waits for the core
    pub(super) fn wait_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some((title, text)) = self.db.wait.clone() else { return };
        let pal = self.pal;
        let can_stop = self.db_report_waits();
        let buttons = if can_stop { vec![t("Cancel")] } else { vec![] };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "tool-wait", &title, 460.0, LH, &buttons);
        if can_stop && (close || clicked == Some(0)) { self.db_report_cancel(); return; }
        let text = match self.db_status_text() { Some(s) if can_stop => format!("{text}   {}", s.rsplit(": ").next().unwrap_or("")), _ => text };
        let p = ui.painter().clone().with_layer_id(layer);
        gfx::text_in_line(&p, body.left(), body.top(), LH, &text, gfx::font(13.5, 400), pal.muted);
        ui.ctx().request_repaint_after(std::time::Duration::from_millis(60));
    }

    /// The results as a table (Alike, White, Black, Result, After, Date, Event). A click opens the game at the
    /// similar position.
    pub(super) fn similar_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(res) = self.db.similar.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let f = gfx::font(13.0, 400);
        let bf = gfx::font(13.0, 700);
        let hf = gfx::font(12.0, 600);
        let tw = |s: &str, f: &egui::FontId| gfx::text_width(&p0, s, f.clone());
        let mut cells: Vec<[String; 7]> = res.rows.iter().map(|r| [
            crate::i18n::pct(r.pct as i64),
            if r.welo.is_empty() { r.white.clone() } else { format!("{} {}", r.white, r.welo) },
            if r.belo.is_empty() { r.black.clone() } else { format!("{} {}", r.black, r.belo) },
            r.result.replace("1/2-1/2", "½–½"),
            if r.ply > 0 { move_no(r.ply) } else { t("start") },
            r.date.replace(".??", ""),
            String::new(),
        ]).collect();
        let heads = [t("Alike"), t("White"), t("Black"), t("Result"), t("After"), t("Date"), t("Event")];
        let left = [false, true, true, false, false, false, true];
        let width_of = |cells: &[[String; 7]], c: usize| {
            let cw = cells.iter().map(|row| tw(&row[c], if c == 0 { &bf } else { &f })).fold(0.0, f32::max);
            (tw(&heads[c], &hf).max(cw) + 16.0).ceil()
        };
        let bw = 860.0f32.min(full.width() - 40.0) - 42.0;
        // the event gets what the other columns leave, up to 240
        let ev_max = (bw - (0..6).map(|c| width_of(&cells, c)).sum::<f32>() - 17.0).clamp(90.0, 240.0);
        for (row, r) in cells.iter_mut().zip(&res.rows) { row[6] = gfx::ellipsize(&p0, &r.event, &f, ev_max); }
        let widths: Vec<f32> = (0..7).map(|c| width_of(&cells, c)).collect();
        let row_h = (13.0f32 * 1.45).round() + 10.0 + 1.0;
        let head_h = (12.0f32 * 1.45).round() + 10.0 + 1.0;
        let table_w: f32 = widths.iter().sum();
        let table_h = head_h + cells.len() as f32 * row_h;
        let x = if res.mat { t(" (material compared too)") } else { String::new() };
        let mut note = tv("{count} of {read} came at least {min}% close{x}", &[("count", &tn("{n} game", "{n} games", res.found as i64, &[])), ("read", &format_int(res.read as i64)), ("min", &res.min.to_string()), ("x", &x)]);
        let shown = if res.found > res.rows.len() as u64 { tv("; the {length} closest are shown", &[("length", &res.rows.len().to_string())]) } else { String::new() };
        note.push_str(&tv("{x}. Equal scores: stronger players first. Click a game to open it where it comes closest.", &[("x", &shown)]));
        let ng = gfx::galley_lines(&p0, &note, gfx::font(12.0, 400), pal.muted, bw, 17.4);
        let note_h = 12.0 + ng.rows.len() as f32 * 17.4;
        let wrap_h = table_h.min((full.height() - 220.0).max(120.0)) + if table_w > bw { 10.0 } else { 0.0 };
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "similar", &t("Similar positions"), 860.0, wrap_h + note_h, &[t("Close")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let wrap = Rect::from_min_size(body.min, Vec2::new(body.width(), wrap_h.min(body.height() - note_h).max(60.0)));
        let mut open: Option<SimRow> = None;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(wrap));
            egui::ScrollArea::both().id_salt("sim-wrap").max_width(wrap.width()).max_height(wrap.height()).auto_shrink([true, true]).show_in_dialog(&mut cui, |ui| {
                let (r, _) = ui.allocate_exact_size(Vec2::new(table_w, table_h), egui::Sense::hover());
                let tp = ui.painter().clone();
                for (i, row) in cells.iter().enumerate() {
                    let y = r.top() + head_h + i as f32 * row_h;
                    let rr = Rect::from_min_size(Pos2::new(r.left(), y), Vec2::new(table_w, row_h - 1.0));
                    let resp = ui.interact(rr, egui::Id::new(("sim-row", i)), egui::Sense::click()).on_hover_text(t("Open the game at this position")); crate::a11y::named(&resp);
                    if resp.hovered() { tp.rect_filled(rr, 0.0, pal.panel2); ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
                    if resp.clicked() { open = Some(res.rows[i].clone()); }
                    let mut x = r.left();
                    for c in 0..7 {
                        let w = widths[c];
                        let cf = if c == 0 { bf.clone() } else { f.clone() };
                        let col = if c == 6 { pal.muted } else { pal.text };
                        let cx = if left[c] { x + 8.0 } else { x + (w - tw(&row[c], &cf)) / 2.0 };
                        gfx::text_in_line(&tp, cx, y + 5.0, (13.0f32 * 1.45).round(), &row[c], cf, col);
                        x += w;
                    }
                    gfx::hline(&tp, r.left(), r.right(), y + row_h - 1.0, pal.line_soft);
                }
                let mut x = r.left();
                for c in 0..7 {
                    let w = widths[c];
                    let hx = if left[c] { x + 8.0 } else { x + (w - tw(&heads[c], &hf)) / 2.0 };
                    let hr = gfx::text_in_line(&tp, hx, r.top() + 5.0, (12.0f32 * 1.45).round(), &heads[c], hf.clone(), pal.muted);
                    if c == 4 { let _ = ui.interact(hr, egui::Id::new("sim-after"), egui::Sense::hover()).on_hover_text(t("The move after which the game comes closest")); }
                    x += w;
                }
                gfx::hline(&tp, r.left(), r.right(), r.top() + head_h - 1.0, pal.line);
            });
        }
        gfx::paint_lines(&p, body.left(), wrap.bottom() + 12.0, 17.4, 12.0, ng, pal.muted);
        if let Some(r) = open { self.db.similar = None; self.db_open_gid(r.gid, r.ply.max(0)); return; }
        if close || clicked.is_some() { self.db.similar = None; }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn row(s: &str) -> Vec<String> { s.split('\t').map(|x| x.to_string()).collect() }

    #[test]
    fn rows_and_move_numbers() {
        let rows = vec![row("sm\t12\t23\t94\tCarlsen, M.\tNakamura, H.\t2830\t2780\t1-0\t2025.03.??\tNorway Chess"), row("x\t1")];
        let r = parse_rows(&rows);
        assert_eq!(r.len(), 1);
        assert_eq!((r[0].gid, r[0].ply, r[0].pct), (12, 23, 94));
        assert_eq!(r[0].event, "Norway Chess");
        assert_eq!(move_no(23), "12.");
        assert_eq!(move_no(24), "12…");
        assert_eq!(move_no(0), "start");
    }

    #[test]
    fn structure_keeps_pawns_and_kings() {
        let s = structure_svg("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1", "classic", "wood");
        // 64 squares + 16 pawns + 2 kings
        assert_eq!(s.matches("<rect").count(), 64);
        assert_eq!(s.matches("<g transform").count(), 18);
    }
}

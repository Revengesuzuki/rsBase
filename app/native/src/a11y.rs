// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Names for the controls that the app paints itself, so that a screen reader can say what they are.
//!
//! The controls are clickable rectangles with text and icons painted over them (gfx.rs), and egui does not know about
//! that text. Passing a name with every control would be a lot of work, so the texts painted in a frame are
//! remembered with their place, and in the next frame a control is named after the texts inside it. A control that
//! shows only an icon is named after its tooltip. All of this runs only while a screen reader asks for the
//! accessibility tree.

use std::cell::RefCell;

use egui::{Context, Pos2, Rect, Response, WidgetInfo, WidgetType};

use crate::chess::position::{Color as Side, Position};
use crate::i18n::{piece_letters, t};

#[derive(Default)]
struct State { on: bool, last: Vec<(Rect, String)>, now: Vec<(Rect, String)> }

thread_local! { static STATE: RefCell<State> = RefCell::default(); }

/// Call at the start of every frame.
pub fn begin(ctx: &Context) {
    let on = ctx.has_accesskit_node(egui::accesskit_root_id());
    STATE.with_borrow_mut(|s| {
        s.on = on;
        s.last = std::mem::take(&mut s.now);
    });
}

pub fn on() -> bool { STATE.with_borrow(|s| s.on) }

/// Remembers a text painted at `at`; called by gfx.rs.
pub fn painted(at: Rect, text: &str) {
    STATE.with_borrow_mut(|s| if s.on && !text.trim().is_empty() { s.now.push((at, text.trim().to_string())); });
}

/// The texts inside a rectangle, in reading order
fn text_in(r: Rect) -> String {
    STATE.with_borrow(|s| {
        let mut v: Vec<&(Rect, String)> = s.last.iter().filter(|(a, _)| r.contains(Pos2::new(a.left() + 1.0, a.center().y))).collect();
        v.sort_by(|a, b| ((a.0.center().y / 8.0).round(), a.0.left()).partial_cmp(&((b.0.center().y / 8.0).round(), b.0.left())).unwrap_or(std::cmp::Ordering::Equal));
        v.iter().map(|x| x.1.as_str()).collect::<Vec<_>>().join(", ")
    })
}

/// Names a button after the text painted on it
pub fn named(r: &Response) {
    if !on() { return; }
    let text = text_in(r.rect);
    r.widget_info(|| WidgetInfo::labeled(WidgetType::Button, r.enabled(), text.clone()));
}

/// Names a button after a given text, such as an icon's tooltip
pub fn label(r: &Response, text: &str) {
    if !on() || text.is_empty() { return; }
    r.widget_info(|| WidgetInfo::labeled(WidgetType::Button, r.enabled(), text));
}

/// Names a switch after its tooltip, or the text to its left on the same line
pub fn switch(r: &Response, value: bool, tip: &str) {
    if !on() { return; }
    let text = if tip.is_empty() {
        STATE.with_borrow(|s| s.last.iter().filter(|(a, _)| a.right() <= r.rect.left() + 1.0 && a.top() <= r.rect.center().y && a.bottom() >= r.rect.center().y)
            .max_by(|a, b| a.0.right().total_cmp(&b.0.right())).map(|x| x.1.clone()).unwrap_or_default())
    } else { tip.to_string() };
    r.widget_info(|| WidgetInfo::selected(WidgetType::CheckBox, r.enabled(), value, text.clone()));
}

/// Describes the board, which is a single element: its name says where the pieces stand.
pub fn board(r: &Response, pos: &Position) {
    if !on() { return; }
    let text = describe(pos);
    r.widget_info(|| WidgetInfo::labeled(WidgetType::Image, true, text.clone()));
}

/// "Chess board. White to move. White: Kg1, Qd1, e4. Black: Ke8, …", with the piece letters of the interface language
pub fn describe(pos: &Position) -> String {
    let fen = pos.to_fen();
    let l = piece_letters();
    let mut men: [Vec<(usize, String)>; 2] = Default::default();
    for (i, row) in fen.split(' ').next().unwrap_or("").split('/').enumerate() {
        let mut file = 0u8;
        for c in row.chars() {
            if let Some(d) = c.to_digit(10) { file += d as u8; continue; }
            let k = "KQRBNP".find(c.to_ascii_uppercase()).unwrap_or(5);
            let name = if k < 5 { l[k] } else { "" };
            men[c.is_ascii_lowercase() as usize].push((k, format!("{name}{}{}", (b'a' + file) as char, 8 - i)));
            file += 1;
        }
    }
    let mut side = |i: usize| { men[i].sort(); men[i].iter().map(|x| x.1.as_str()).collect::<Vec<_>>().join(", ") };
    let (w, b) = (side(0), side(1));
    format!("{}. {}. {}: {w}. {}: {b}.", t("Chess board"), if pos.turn == Side::W { t("White to move") } else { t("Black to move") }, t("White"), t("Black"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::widgets::Kit;

    #[test]
    fn painted_controls_get_names() {
        let ctx = Context::default();
        ctx.enable_accesskit();
        crate::gfx::install_fonts(&ctx);
        let pal = crate::theme::Palette::for_theme("light");
        let mut svg = crate::gfx::SvgCache::default();
        let mut names = vec![];
        for _ in 0..3 {
            let mut out = ctx.run_ui(egui::RawInput { screen_rect: Some(Rect::from_min_size(Pos2::ZERO, egui::vec2(400.0, 300.0))), ..Default::default() }, |ui| {
                begin(ui.ctx());
                let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
                let r = Rect::from_min_size(Pos2::new(10.0, 10.0), egui::vec2(200.0, 40.0));
                kit.hit(r, "row", true);
                let p = kit.painter();
                crate::gfx::text_in_line(&p, 120.0, 14.0, 20.0, "2026", crate::gfx::font(13.0, 400), pal.text);
                crate::gfx::text_in_line(&p, 14.0, 14.0, 20.0, "Sample Open", crate::gfx::font(13.0, 400), pal.text);
                kit.icon_button(Rect::from_min_size(Pos2::new(10.0, 80.0), egui::vec2(24.0, 24.0)), "x", "close", 14.0, pal.text, 4.0, "Close it", true);
                crate::gfx::text_in_line(&p, 14.0, 120.0, 20.0, "Sound", crate::gfx::font(13.0, 400), pal.text);
                kit.switch(Rect::from_min_size(Pos2::new(120.0, 121.0), egui::vec2(32.0, 18.0)), "s", true, "");
            });
            // nothing is drawn here, and egui's debug build panics when texture changes are dropped without clear()
            out.textures_delta.clear();
            names = out.platform_output.accesskit_update.map(|u| u.nodes.iter().filter_map(|(_, n)| n.label().map(|l| l.to_string())).collect()).unwrap_or_default();
        }
        for want in ["Sample Open, 2026", "Close it", "Sound"] { assert!(names.iter().any(|n| n == want), "{want} is missing from {names:?}"); }
    }

    #[test]
    fn the_board_in_words() {
        let p = Position::from_fen("4k3/8/8/8/4P3/8/8/R3K3 b - - 0 1", false).unwrap();
        assert_eq!(describe(&p), "Chess board. Black to move. White: Ke1, Ra1, e4. Black: Ke8.");
    }
}

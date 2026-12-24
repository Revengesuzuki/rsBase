// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The small controls of the interface: icon buttons, outlined buttons, switches, tabs, separators, tooltips. The
//! caller gives every control its exact rectangle.

use egui::emath::GuiRounding;
use egui::{Color32, CursorIcon, Pos2, Rect, Response, Sense, Ui, Vec2};

use crate::gfx::{self, SvgCache};
use crate::theme::Palette;

pub struct Kit<'a> {
    pub ui: &'a mut Ui,
    pub pal: &'a Palette,
    pub svg: &'a mut SvgCache,
}

impl<'a> Kit<'a> {
    pub fn painter(&self) -> egui::Painter { self.ui.painter().clone() }

    pub fn icon(&mut self, name: &str, center: Pos2, size: f32, color: Color32) {
        let ctx = self.ui.ctx().clone();
        let n = name.to_string();
        if let Some(t) = self.svg.get(&ctx, &format!("icon-{name}"), move || crate::icons::svg(&n, 1.6), Vec2::splat(size)) {
            let r = Rect::from_center_size(center, Vec2::splat(size));
            let r = Rect::from_min_size(r.min.round_to_pixels(ctx.pixels_per_point()), r.size());
            gfx::paint_texture(&self.ui.painter().clone(), &t, r, color);
        }
    }

    pub fn hit(&mut self, rect: Rect, id: impl std::hash::Hash + std::fmt::Debug, enabled: bool) -> Response {
        let r = self.ui.interact(rect, self.ui.id().with(id), if enabled { Sense::click() } else { Sense::hover() });
        if enabled && r.hovered() { self.ui.ctx().set_cursor_icon(CursorIcon::PointingHand); }
        if enabled { crate::a11y::named(&r); }
        if r.gained_focus() && crate::keyfocus::by_keys() { self.ui.scroll_to_rect(rect.expand(4.0), None); }
        r
    }

    /// A transparent square button with an icon in `color`. Under the pointer the ground changes to panel2 and the
    /// icon to the text colour.
    pub fn icon_button(&mut self, rect: Rect, id: impl std::hash::Hash + std::fmt::Debug, icon: &str, icon_size: f32, color: Color32, radius: f32, tip: &str, enabled: bool) -> Response {
        let r = self.hit(rect, id, enabled);
        let hovered = enabled && r.hovered();
        let p = self.painter();
        if hovered { gfx::fill_rect(&p, rect, radius, self.pal.panel2); }
        let c = if !enabled { crate::theme::with_alpha(color, 0.4) } else if hovered { self.pal.text } else { color };
        // An icon that is wider than the space between the border (1px) and the padding (6px) starts at the left edge
        // of that space and overflows to the right.
        let content_w = rect.width() - 2.0 - 12.0;
        let cx = if icon_size > content_w { rect.left() + 7.0 + icon_size / 2.0 } else { rect.center().x };
        self.icon(icon, Pos2::new(cx, rect.center().y), icon_size, c);
        crate::a11y::label(&r, tip);
        if !tip.is_empty() { r.on_hover_text(tip) } else { r }
    }

    /// An outlined button of height h with 10px padding and a 6px gap, with an optional icon (14px) and a hint for
    /// its shortcut
    pub fn button(&mut self, pos: Pos2, h: f32, id: impl std::hash::Hash + std::fmt::Debug, icon: Option<&str>, label: &str, kbd: Option<&str>, enabled: bool, tip: &str) -> (Response, Rect) {
        let p = self.painter();
        let f = gfx::font(12.5, 500);
        let tw = gfx::text_width(&p, label, f.clone());
        let kf = gfx::mono(10.5);
        let kw = kbd.map(|k| gfx::text_width(&p, k, kf.clone()) + 2.0 + 2.0).unwrap_or(0.0);
        let w = 10.0 + icon.map(|_| 14.0 + 6.0).unwrap_or(0.0) + tw + if kbd.is_some() { 6.0 + kw } else { 0.0 } + 10.0;
        let rect = Rect::from_min_size(pos, Vec2::new(w.round(), h));
        let r = self.hit(rect, id, enabled);
        let hovered = enabled && r.hovered();
        let alpha = if enabled { 1.0 } else { 0.42 };
        gfx::box_rect(&p, rect, 6.0, if hovered { self.pal.panel2 } else { Color32::TRANSPARENT }, crate::theme::with_alpha(self.pal.line, alpha));
        let mut x = rect.left() + 10.0;
        if let Some(ic) = icon { self.icon(ic, Pos2::new(x + 7.0, rect.center().y), 14.0, crate::theme::with_alpha(self.pal.muted, alpha)); x += 20.0; }
        gfx::text_in_line(&p, x, rect.top(), h, label, f, crate::theme::with_alpha(self.pal.text, alpha));
        x += tw + 6.0;
        if let Some(k) = kbd { gfx::text_in_line(&p, x + 2.0, rect.top(), h, k, kf, crate::theme::with_alpha(self.pal.faint, alpha)); }
        (if !tip.is_empty() { r.on_hover_text(tip) } else { r }, rect)
    }

    /// A switch: a pill of 32×18 with a 12px knob, in the accent colour when it is on
    pub fn switch(&mut self, rect: Rect, id: impl std::hash::Hash + std::fmt::Debug, on: bool, tip: &str) -> Response {
        // every switch has its own animation, so two switches in one panel do not share it
        let aid = self.ui.id().with(("switch-anim", format!("{id:?}")));
        let r = self.hit(rect, id, true);
        crate::a11y::switch(&r, on, tip);
        let p = self.painter();
        let anim = self.ui.ctx().animate_bool_with_time(aid, on, 0.15);
        let bg = crate::theme::mix(self.pal.panel3, self.pal.accent, anim);
        gfx::fill_rect(&p, rect, rect.height() / 2.0, bg);
        let knob_c = crate::theme::mix(self.pal.muted, self.pal.accent_ink, anim);
        let x = rect.left() + 3.0 + 6.0 + anim * (rect.width() - 18.0);
        p.circle_filled(Pos2::new(x, rect.center().y), 6.0, knob_c);
        if !tip.is_empty() { r.on_hover_text(tip) } else { r }
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The colours of the interface, in a light and a dark theme

use egui::Color32;

pub const fn rgb(r: u8, g: u8, b: u8) -> Color32 { Color32::from_rgb(r, g, b) }
/// A colour with opacity a in 0..1, as rgba() in CSS; egui stores premultiplied colours
pub fn rgba(r: u8, g: u8, b: u8, a: f32) -> Color32 { Color32::from_rgba_unmultiplied(r, g, b, (a * 255.0).round() as u8) }

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Palette {
    pub dark: bool,
    pub bg: Color32,
    pub well: Color32,
    pub panel: Color32,
    pub panel2: Color32,
    pub panel3: Color32,
    pub line: Color32,
    pub line_soft: Color32,
    pub text: Color32,
    pub muted: Color32,
    pub faint: Color32,
    pub accent: Color32,
    pub accent_hover: Color32,
    pub accent_ink: Color32,
    pub accent_soft: Color32,
    pub accent_line: Color32,
    pub good: Color32,
    pub blunder: Color32,
    pub mistake: Color32,
    pub dubious: Color32,
    pub brilliant: Color32,
    pub great: Color32,
    pub interesting: Color32,
    pub menu_bg: Color32,
    pub shadow_a: f32,
    pub modal_back: Color32,
}

impl Palette {
    pub fn dark() -> Self {
        Palette {
            dark: true,
            bg: rgb(0x1b, 0x1a, 0x18),
            well: rgb(0x1e, 0x1d, 0x1a),
            panel: rgb(0x21, 0x1f, 0x1c),
            panel2: rgb(0x2a, 0x28, 0x25),
            panel3: rgb(0x35, 0x32, 0x2e),
            line: rgba(236, 226, 206, 0.11),
            line_soft: rgba(236, 226, 206, 0.065),
            text: rgb(0xeb, 0xe8, 0xe2),
            muted: rgb(0xc6, 0xc0, 0xb6),
            faint: rgb(0xac, 0xa6, 0x9c),
            accent: rgb(0x9f, 0xb7, 0xd6),
            accent_hover: rgb(0xb4, 0xc7, 0xe0),
            accent_ink: rgb(0x1b, 0x1a, 0x18),
            accent_soft: rgba(159, 183, 214, 0.17),
            accent_line: rgba(159, 183, 214, 0.40),
            good: rgb(0x93, 0xb9, 0x8a),
            blunder: rgb(0xe4, 0x87, 0x7a),
            mistake: rgb(0xe3, 0xa4, 0x6f),
            dubious: rgb(0xd4, 0xbf, 0x78),
            brilliant: rgb(0x7c, 0xc0, 0xc9),
            great: rgb(0x8f, 0xb3, 0xe3),
            interesting: rgb(0xb9, 0xa0, 0xd6),
            menu_bg: rgb(0x2a, 0x28, 0x25),
            shadow_a: 0.38,
            modal_back: rgba(10, 12, 15, 0.36),
        }
    }
    pub fn light() -> Self {
        Palette {
            dark: false,
            bg: rgb(0xfc, 0xfb, 0xf8),
            well: rgb(0xfa, 0xf8, 0xf4),
            panel: rgb(0xf6, 0xf4, 0xef),
            panel2: rgb(0xee, 0xeb, 0xe4),
            panel3: rgb(0xe5, 0xe1, 0xd9),
            line: rgba(64, 52, 32, 0.14),
            line_soft: rgba(64, 52, 32, 0.085),
            text: rgb(0x25, 0x24, 0x1f),
            muted: rgb(0x4a, 0x47, 0x41),
            faint: rgb(0x62, 0x5e, 0x57),
            accent: rgb(0x35, 0x5c, 0x8c),
            accent_hover: rgb(0x2b, 0x4d, 0x77),
            accent_ink: rgb(0xff, 0xff, 0xff),
            accent_soft: rgba(53, 92, 140, 0.12),
            accent_line: rgba(53, 92, 140, 0.34),
            good: rgb(0x3f, 0x7a, 0x3a),
            blunder: rgb(0xb0, 0x41, 0x2f),
            mistake: rgb(0x9c, 0x4f, 0x17),
            dubious: rgb(0x7f, 0x6a, 0x16),
            brilliant: rgb(0x1f, 0x78, 0x83),
            great: rgb(0x2c, 0x5c, 0x9c),
            interesting: rgb(0x6c, 0x4f, 0x98),
            menu_bg: rgb(0xfd, 0xfc, 0xfa),
            shadow_a: 0.10,
            modal_back: rgba(48, 40, 26, 0.20),
        }
    }
    pub fn for_theme(name: &str) -> Self { if name == "light" { Self::light() } else { Self::dark() } }
}

/// Colours of the board (Settings → Board). "Stone" is the default. They are the same in both themes.
pub fn board_colors(name: &str) -> (Color32, Color32) {
    match name {
        "tournament" => (rgb(0xeb, 0xe9, 0xd1), rgb(0x73, 0x93, 0x5f)),
        "slate" => (rgb(0xd8, 0xde, 0xe2), rgb(0x7f, 0x8f, 0x9b)),
        "walnut" => (rgb(0xe4, 0xd6, 0xbd), rgb(0xa3, 0x80, 0x5e)),
        "olive" => (rgb(0xe2, 0xe4, 0xd2), rgb(0x8c, 0x9a, 0x6e)),
        "marble" => (rgb(0xec, 0xeb, 0xe8), rgb(0xa7, 0xa6, 0xa2)),
        _ => (rgb(0xdf, 0xd9, 0xce), rgb(0xa9, 0x9f, 0x92)),
    }
}
pub fn sq_last() -> Color32 { rgba(92, 132, 190, 0.40) }
pub fn sq_sel() -> Color32 { rgba(92, 132, 190, 0.60) }
/// a move entered in advance
pub fn sq_premove() -> Color32 { rgba(150, 82, 176, 0.55) }
pub fn sq_target() -> Color32 { rgba(20, 30, 38, 0.28) }

/// Mix of two colours, where t is the share of b
pub fn mix(a: Color32, b: Color32, t: f32) -> Color32 {
    let [ar, ag, ab, aa] = a.to_srgba_unmultiplied();
    let [br, bg, bb, ba] = b.to_srgba_unmultiplied();
    let f = |x: u8, y: u8| (x as f32 * (1.0 - t) + y as f32 * t).round() as u8;
    Color32::from_rgba_unmultiplied(f(ar, br), f(ag, bg), f(ab, bb), f(aa, ba))
}
pub fn with_alpha(c: Color32, a: f32) -> Color32 {
    let [r, g, b, x] = c.to_srgba_unmultiplied();
    Color32::from_rgba_unmultiplied(r, g, b, (x as f32 * a).round() as u8)
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The markers for move quality on the board: a flat disc in the colour of the label, with a 1px darker rim and a
//! faint light ring inside, so it can be read on light and dark squares without a shadow. The disc and the vector
//! glyphs (star, check, book) are one SVG per class, drawn at the screen's pixel size. The text signs (!! ! ?! ? ??
//! !? # 1) are set on top in Source Sans 3 Bold.

/// Fill colour of a marker class. It is the same in both themes, because the board squares do not change with the
/// theme.
pub fn fill(class: &str) -> (u8, u8, u8) {
    match class {
        "brilliant" => (0x3d, 0x8f, 0x99), "great" => (0x4a, 0x73, 0xa8), "best" => (0x5d, 0x7f, 0x57), "excellent" => (0x6b, 0x8a, 0x65),
        "interesting" => (0x7d, 0x66, 0x99), "inaccuracy" => (0xa8, 0x90, 0x3a), "mistake" => (0xb8, 0x73, 0x3c), "blunder" => (0xb0, 0x4a, 0x3c),
        "only" => (0x64, 0x74, 0x82), "mate" => (0x46, 0x43, 0x3e), "book" => (0x5d, 0x66, 0x72), _ => (0x77, 0x77, 0x77),
    }
}

/// Glyph drawn as a path inside the disc (24×24 box), for the classes that have one
fn glyph_path(class: &str) -> Option<&'static str> {
    match class {
        // five-pointed star, flat fill
        "best" => Some("<path d=\"M12 6.1l1.73 3.6 3.95.5-2.9 2.75.73 3.92L12 14.95l-3.51 1.92.73-3.92-2.9-2.75 3.95-.5z\" fill=\"#fff\"/>"),
        "excellent" => Some("<path d=\"M7.6 12.3l3 3 5.8-6.3\" fill=\"none\" stroke=\"#fff\" stroke-width=\"2.3\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>"),
        // open book, two strokes with round caps
        "book" => Some("<g transform=\"translate(12 12) scale(.56) translate(-12 -12.6)\" fill=\"none\" stroke=\"#fff\" stroke-width=\"2.6\" stroke-linecap=\"round\" stroke-linejoin=\"round\"><path d=\"M3.5 5.5h6a2.5 2.5 0 0 1 2.5 2.5v12a2 2 0 0 0-2-2H3.5z\"/><path d=\"M20.5 5.5h-6a2.5 2.5 0 0 0-2.5 2.5v12a2 2 0 0 1 2-2h6.5z\"/></g>"),
        _ => None,
    }
}

/// The sign set as text on the disc, or None when the glyph is a path
pub fn sign(class: &str, sym: &str) -> Option<String> {
    if glyph_path(class).is_some() { None } else { Some(sym.to_string()) }
}

/// SVG markup of the disc and its path glyph
pub fn disc_svg(class: &str) -> String {
    let (r, g, b) = fill(class);
    let dk = |c: u8| (c as f32 * 0.74) as u8;
    format!(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\"><circle cx=\"12\" cy=\"12\" r=\"11.5\" fill=\"#{r:02x}{g:02x}{b:02x}\"/>\
<circle cx=\"12\" cy=\"12\" r=\"11.3\" fill=\"none\" stroke=\"#{:02x}{:02x}{:02x}\" stroke-width=\"1.1\"/>\
<circle cx=\"12\" cy=\"12\" r=\"10.1\" fill=\"none\" stroke=\"#ffffff\" stroke-opacity=\".26\" stroke-width=\".8\"/>{}</svg>",
        dk(r), dk(g), dk(b), glyph_path(class).unwrap_or(""))
}

#[cfg(test)]
mod tests {
    #[test]
    fn discs_rasterize() {
        for c in ["brilliant", "great", "best", "excellent", "interesting", "inaccuracy", "mistake", "blunder", "only", "mate", "book"] {
            assert!(crate::gfx::rasterize(&super::disc_svg(c), 48, 48).is_some(), "{c}");
        }
    }
}

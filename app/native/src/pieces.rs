// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The piece set of rsBase, drawn for this project (GPL like the code), in a 100×100 box.
//! White: light fill and dark outline. Black: dark fill and light inner lines.

const BASE: &str = "M22 88h56a3 3 0 0 0 3-3v-3a5 5 0 0 0-5-5H24a5 5 0 0 0-5 5v3a3 3 0 0 0 3 3z";

fn shape(t: u8) -> (&'static str, &'static str) {
    match t {
        b'p' => ("M50 18a11 11 0 0 0-7 19.5c-5 2.5-8 6-8 10 0 2 1 3 2.5 3.5H40c-1 9-4 16-10 26h40c-6-10-9-17-10-26h2.5c1.5-.5 2.5-1.5 2.5-3.5 0-4-3-7.5-8-10A11 11 0 0 0 50 18z", "M37 51h26"),
        b'r' => ("M28 20h9v7h7v-7h12v7h7v-7h9v17l-7 6v4H35v-4l-7-6z M35 47h30c0 12 2 21 6 30H29c4-9 6-18 6-30z", "M28 37h44M35 47h30M31 72h38"),
        b'n' => ("M28 77c0-12 6-18 15-25 3-2 4-5 3-8-4 3-9 4-13 7-3 2-6 2-8 0-3-3-2-7 0-10 6-8 11-15 15-21l1-8 6 6c13 1 23 9 27 22 4 12 4 25 1 37z", "M40 31a2.5 2.5 0 1 0 .01 0M54 22c9 4 15 12 17 24"),
        b'b' => ("M50 12a5 5 0 0 1 3 9c9 5 15 13 15 22 0 7-4 11-8 13 2 7 5 13 9 21H31c4-8 7-14 9-21-4-2-8-6-8-13 0-9 6-17 15-22a5 5 0 0 1 3-9z", "M52 30l-8 12M40 56h20"),
        b'q' => ("M20 30a5 5 0 1 0 .01 0M35 22a5 5 0 1 0 .01 0M50 18a5 5 0 1 0 .01 0M65 22a5 5 0 1 0 .01 0M80 30a5 5 0 1 0 .01 0 M20 35l10 30h40l10-30-14 17-1-25-9 22-6-25-6 25-9-22-1 25z M30 65h40l-2 12H32z", "M30 65h40M32 72h36"),
        _ => ("M46 10h8v6h6v8h-6v6c11 2 22 8 22 19 0 6-3 10-8 14l-2 14H34l-2-14c-5-4-8-8-8-14 0-11 11-17 22-19v-6h-6v-8h6z", "M34 63h32M33 71h34M50 30v18"),
    }
}

pub struct Style { pub key: &'static str, pub label: &'static str, w: [&'static str; 3], b: [&'static str; 3], width: f32 }

pub const STYLES: [Style; 4] = [
    Style { key: "classic", label: "Classic", w: ["#f4f2ee", "#1d2125", "#1d2125"], b: ["#2a2f35", "#111417", "#c9ced3"], width: 3.0 },
    Style { key: "contrast", label: "High contrast", w: ["#ffffff", "#000000", "#000000"], b: ["#000000", "#000000", "#ffffff"], width: 4.0 },
    Style { key: "wood", label: "Boxwood & ebony", w: ["#efe2c8", "#3a2a1a", "#3a2a1a"], b: ["#3b2a1f", "#1c130c", "#d9c39a"], width: 3.0 },
    Style { key: "flat", label: "Flat", w: ["#f7f7f5", "#2b2f33", "none"], b: ["#30363c", "#30363c", "none"], width: 2.0 },
];

pub fn style(name: &str) -> &'static Style { STYLES.iter().find(|s| s.key == name).unwrap_or(&STYLES[0]) }

/// SVG markup of a piece, also used for diagrams
pub fn markup(piece: u8, style_name: &str) -> String {
    let white = piece.is_ascii_uppercase();
    let (body, detail) = shape(piece.to_ascii_lowercase());
    let set = style(style_name);
    let st = if white { set.w } else { set.b };
    let body = format!("{BASE} {body}");
    let mut s = format!(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\"><path d=\"{}\" fill=\"{}\" stroke=\"{}\" stroke-width=\"{}\" stroke-linejoin=\"round\" fill-rule=\"nonzero\"/>",
        body, st[0], st[1], set.width
    );
    if st[2] != "none" {
        s += &format!("<path d=\"{}\" fill=\"none\" stroke=\"{}\" stroke-width=\"2.4\" stroke-linecap=\"round\" opacity=\"{}\"/>", detail, st[2], if white { 0.85 } else { 0.75 });
    }
    s + "</svg>"
}

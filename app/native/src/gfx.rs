// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Drawing helpers: the Source Sans 3 fonts, text, SVG pictures (icons, pieces, arrows) drawn by resvg at the
//! screen's real pixel size, and the boxes the interface is made of. The layout follows CSS rules for lines and
//! borders, so sizes can be taken from a CSS design.

use std::collections::HashMap;
use std::sync::Arc;

use egui::{Align2, Color32, CornerRadius, FontFamily, FontId, Galley, Painter, Pos2, Rect, Stroke, TextureHandle, TextureOptions, Vec2};

pub const W400: &str = "w400";
pub const W500: &str = "w500";
pub const W600: &str = "w600";
pub const W700: &str = "w700";
pub const I400: &str = "i400";
pub const I600: &str = "i600";
pub const MONO: &str = "mono";

pub fn install_fonts(ctx: &egui::Context) {
    let mut defs = egui::FontDefinitions::default();
    let add = |defs: &mut egui::FontDefinitions, name: &str, data: &'static [u8]| {
        defs.font_data.insert(name.to_string(), Arc::new(egui::FontData::from_static(data)));
    };
    // Source Sans 3, one file per weight and range of characters (Latin, Latin Extended, Cyrillic)
    add(&mut defs, "ss3-latin-400", include_bytes!("../assets/fonts/ss3-latin-400.ttf"));
    add(&mut defs, "ss3-latin-ext-400", include_bytes!("../assets/fonts/ss3-latin-ext-400.ttf"));
    add(&mut defs, "ss3-cyrillic-400", include_bytes!("../assets/fonts/ss3-cyrillic-400.ttf"));
    add(&mut defs, "ss3-cyrillic-ext-400", include_bytes!("../assets/fonts/ss3-cyrillic-ext-400.ttf"));
    add(&mut defs, "ss3-latin-500", include_bytes!("../assets/fonts/ss3-latin-500.ttf"));
    add(&mut defs, "ss3-latin-ext-500", include_bytes!("../assets/fonts/ss3-latin-ext-500.ttf"));
    add(&mut defs, "ss3-cyrillic-500", include_bytes!("../assets/fonts/ss3-cyrillic-500.ttf"));
    add(&mut defs, "ss3-cyrillic-ext-500", include_bytes!("../assets/fonts/ss3-cyrillic-ext-500.ttf"));
    add(&mut defs, "ss3-latin-600", include_bytes!("../assets/fonts/ss3-latin-600.ttf"));
    add(&mut defs, "ss3-latin-ext-600", include_bytes!("../assets/fonts/ss3-latin-ext-600.ttf"));
    add(&mut defs, "ss3-cyrillic-600", include_bytes!("../assets/fonts/ss3-cyrillic-600.ttf"));
    add(&mut defs, "ss3-cyrillic-ext-600", include_bytes!("../assets/fonts/ss3-cyrillic-ext-600.ttf"));
    add(&mut defs, "ss3-latin-700", include_bytes!("../assets/fonts/ss3-latin-700.ttf"));
    add(&mut defs, "ss3-latin-ext-700", include_bytes!("../assets/fonts/ss3-latin-ext-700.ttf"));
    add(&mut defs, "ss3-cyrillic-700", include_bytes!("../assets/fonts/ss3-cyrillic-700.ttf"));
    add(&mut defs, "ss3-cyrillic-ext-700", include_bytes!("../assets/fonts/ss3-cyrillic-ext-700.ttf"));
    add(&mut defs, "ss3-latin-i400", include_bytes!("../assets/fonts/ss3-latin-i400.ttf"));
    add(&mut defs, "ss3-latin-ext-i400", include_bytes!("../assets/fonts/ss3-latin-ext-i400.ttf"));
    add(&mut defs, "ss3-cyrillic-i400", include_bytes!("../assets/fonts/ss3-cyrillic-i400.ttf"));
    add(&mut defs, "ss3-cyrillic-ext-i400", include_bytes!("../assets/fonts/ss3-cyrillic-ext-i400.ttf"));
    add(&mut defs, "ss3-latin-i600", include_bytes!("../assets/fonts/ss3-latin-i600.ttf"));
    add(&mut defs, "ss3-latin-ext-i600", include_bytes!("../assets/fonts/ss3-latin-ext-i600.ttf"));
    add(&mut defs, "ss3-cyrillic-i600", include_bytes!("../assets/fonts/ss3-cyrillic-i600.ttf"));
    add(&mut defs, "ss3-cyrillic-ext-i600", include_bytes!("../assets/fonts/ss3-cyrillic-ext-i600.ttf"));
    // Hindi: subsets of Noto Sans Devanagari (OFL), one per weight. egui forms the conjuncts itself.
    add(&mut defs, "noto-deva-400", include_bytes!("../assets/fonts/noto-devanagari-400.ttf"));
    add(&mut defs, "noto-deva-500", include_bytes!("../assets/fonts/noto-devanagari-500.ttf"));
    add(&mut defs, "noto-deva-600", include_bytes!("../assets/fonts/noto-devanagari-600.ttf"));
    add(&mut defs, "noto-deva-700", include_bytes!("../assets/fonts/noto-devanagari-700.ttf"));
    // the system's monospace font on Windows (Cascadia Mono or Consolas), otherwise the one that egui brings along
    #[allow(unused_mut)] // set only in the Windows branch below
    let mut mono_sys: Option<String> = None;
    #[cfg(windows)]
    for f in ["C:\\Windows\\Fonts\\CascadiaMono.ttf", "C:\\Windows\\Fonts\\consola.ttf"] {
        if let Ok(bytes) = std::fs::read(f) {
            defs.font_data.insert("sysmono".into(), Arc::new(egui::FontData::from_owned(bytes)));
            mono_sys = Some("sysmono".into());
            break;
        }
    }
    // signs that Source Sans 3 does not have (→, ★) come from the system's UI font
    let mut sys: Vec<String> = vec![];
    let sys_files: &[&str] = if cfg!(windows) { &["C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\seguisym.ttf"] }
        else if cfg!(target_os = "macos") { &["/System/Library/Fonts/Apple Symbols.ttf"] }
        else { &["/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/dejavu/DejaVuSans.ttf"] };
    for (i, f) in sys_files.iter().enumerate() {
        if let Ok(bytes) = std::fs::read(f) {
            let name = format!("sysui{i}");
            defs.font_data.insert(name.clone(), Arc::new(egui::FontData::from_owned(bytes)));
            sys.push(name);
        }
    }
    // Names in Chinese, Japanese and Korean, which occur in the included games. The first system font that has them
    // is used; without one these names would be drawn as empty boxes.
    let cjk_files: &[&str] = if cfg!(windows) { &["C:\\Windows\\Fonts\\msyh.ttc", "C:\\Windows\\Fonts\\simsun.ttc", "C:\\Windows\\Fonts\\YuGothM.ttc", "C:\\Windows\\Fonts\\malgun.ttf"] }
        else if cfg!(target_os = "macos") { &["/System/Library/Fonts/Hiragino Sans GB.ttc", "/System/Library/Fonts/STHeiti Medium.ttc", "/System/Library/Fonts/AppleSDGothicNeo.ttc"] }
        else { &["/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc", "/usr/share/fonts/wenquanyi/wqy-microhei/wqy-microhei.ttc"] };
    for f in cjk_files {
        if let Ok(bytes) = std::fs::read(f) {
            defs.font_data.insert("syscjk".into(), Arc::new(egui::FontData::from_owned(bytes)));
            sys.push("syscjk".into());
            break;
        }
    }
    let mut fallbacks = sys;
    // chess annotation signs that a system font may lack (⩲ ⩱ ∓ ⨀ ⟳): a 3 KB subset of Noto Sans Math (OFL)
    defs.font_data.insert("mathsym".into(), Arc::new(egui::FontData::from_static(include_bytes!("../assets/fonts/noto-math-symbols.ttf"))));
    fallbacks.push("mathsym".into());
    fallbacks.extend(defs.families.get(&FontFamily::Proportional).cloned().unwrap_or_default());
    for (fam, st) in [(W400, "400"), (W500, "500"), (W600, "600"), (W700, "700"), (I400, "i400"), (I600, "i600")] {
        let mut list: Vec<String> = ["latin", "latin-ext", "cyrillic", "cyrillic-ext"].iter().map(|sub| format!("ss3-{sub}-{st}")).collect();
        list.push(format!("noto-deva-{}", st.trim_start_matches('i')));
        list.extend(fallbacks.iter().cloned());
        defs.families.insert(FontFamily::Name(fam.into()), list);
    }
    let mut mono = defs.families.get(&FontFamily::Monospace).cloned().unwrap_or_default();
    if let Some(m) = mono_sys { mono.insert(0, m); }
    mono.push("noto-deva-400".into());   // "Ctrl + चाल" in the list of shortcuts
    defs.families.insert(FontFamily::Name(MONO.into()), mono);
    // the default proportional font is Source Sans 3 too (tooltips, text fields)
    let mut prop: Vec<String> = ["latin", "latin-ext", "cyrillic", "cyrillic-ext"].iter().map(|sub| format!("ss3-{sub}-400")).collect();
    prop.push("noto-deva-400".into());
    prop.extend(fallbacks);
    defs.families.insert(FontFamily::Proportional, prop);
    ctx.set_fonts(defs);
}

pub fn font(size: f32, weight: u16) -> FontId {
    let fam = match weight { 0..=449 => W400, 450..=549 => W500, 550..=649 => W600, _ => W700 };
    FontId::new(size, FontFamily::Name(fam.into()))
}
pub fn italic(size: f32, weight: u16) -> FontId { FontId::new(size, FontFamily::Name(if weight >= 550 { I600 } else { I400 }.into())) }
pub fn mono(size: f32) -> FontId { FontId::new(size, FontFamily::Name(MONO.into())) }

pub fn galley(p: &Painter, text: &str, f: FontId, color: Color32) -> Arc<Galley> { p.layout_no_wrap(text.to_string(), f, color) }
pub fn galley_wrap(p: &Painter, text: &str, f: FontId, color: Color32, width: f32) -> Arc<Galley> { p.layout(text.to_string(), f, color, width) }
pub fn text_width(p: &Painter, text: &str, f: FontId) -> f32 { galley(p, text, f, Color32::WHITE).size().x }

/// The baseline of a laid-out text, measured from the top of the galley
pub fn baseline_of(g: &Galley) -> f32 {
    g.rows.first().map(|r| r.pos.y + r.row.glyphs.first().map(|gl| gl.pos.y).unwrap_or(r.row.size.y * 0.77)).unwrap_or(0.0)
}

/// Where CSS puts the baseline of a line of Source Sans 3 in a line box, on the pixel grid. The font's ascent is
/// 1.024 em and its descent 0.400 em, centred in the line height.
pub fn css_baseline(top: f32, line_h: f32, size: f32) -> f32 {
    // as in Chrome: round ascent and descent to whole pixels, centre them in the line and round the result down
    let (a, d) = ((1.024 * size).round(), (0.4 * size).round());
    (top + 0.001).floor() + ((line_h - (a + d)) / 2.0 + 0.001).floor() + a
}

/// Text with a line height of 1.45 times its size (the app's default), centred vertically in a box
pub fn text_vcenter(p: &Painter, x: f32, box_top: f32, box_h: f32, text: &str, f: FontId, color: Color32) -> Rect {
    let lh = f.size * 1.45;
    text_in_line(p, x, box_top + (box_h - lh) / 2.0, lh, text, f, color)
}

/// Text centred vertically in a line box of height `line_h` whose top is `top`, like line-height in CSS
pub fn text_in_line(p: &Painter, x: f32, top: f32, line_h: f32, text: &str, f: FontId, color: Color32) -> Rect {
    let size = f.size;
    let g = galley(p, text, f, color);
    let y = css_baseline(top, line_h, size) - baseline_of(&g);
    let pos = Pos2::new(x, y);
    let r = Rect::from_min_size(pos, g.size());
    crate::a11y::painted(r, text);
    p.galley(pos, g, color);
    r
}

/// Wrapped text with a CSS line height. Returns the galley, to be painted at (x, top).
pub fn galley_lines(p: &Painter, text: &str, f: FontId, color: Color32, width: f32, line_h: f32) -> Arc<Galley> {
    let mut job = egui::text::LayoutJob::single_section(text.to_string(), egui::TextFormat { font_id: f, color, line_height: Some(line_h), ..Default::default() });
    job.wrap.max_width = width;
    p.layout_job(job)
}
/// galley_lines for running text. CSS lets the space at the end of a line hang out of the box, while egui counts it,
/// so the wrap width is one space larger here. A word itself still has to fit.
pub fn galley_lines_hang(p: &Painter, text: &str, f: FontId, color: Color32, width: f32, line_h: f32) -> Arc<Galley> {
    let sp = text_width(p, "a a", f.clone()) - text_width(p, "aa", f.clone());
    galley_lines(p, text, f, color, width + sp.max(0.0), line_h)
}
/// The text of every row of a galley. Row::text() cannot be used for this: once a script is shaped it returns the first
/// letter of a cluster for each of its letters, so Devanagari "का" comes back as "कक". A row has one glyph per letter,
/// which lets the rows be cut out of the galley's own text.
pub fn row_texts(g: &Galley) -> Vec<String> {
    let chars: Vec<char> = g.text().chars().collect();
    let mut at = 0;
    g.rows.iter().map(|r| {
        let end = (at + r.row.glyphs.len()).min(chars.len());
        let s: String = chars[at..end].iter().collect();
        at = (end + usize::from(r.ends_with_newline)).min(chars.len());
        s
    }).collect()
}
/// Paints a galley from galley_lines with every line at its CSS position.
pub fn paint_lines(p: &Painter, x: f32, top: f32, line_h: f32, size: f32, g: Arc<Galley>, color: Color32) {
    let y = css_baseline(top, line_h, size) - baseline_of(&g);
    crate::a11y::painted(Rect::from_min_size(Pos2::new(x, y), g.size()), g.text());
    p.galley(Pos2::new(x, y), g, color);
}
/// Text centred on a point
pub fn text_center(p: &Painter, c: Pos2, text: &str, f: FontId, color: Color32) -> Rect {
    let r = p.text(c, Align2::CENTER_CENTER, text, f, color);
    crate::a11y::painted(r, text);
    r
}
/// Shortens a text with "…" so that it fits into `max_w`. Meant for names, paths and other data of any length; a
/// text of the interface that gets shortened here is reported by overflow.rs.
pub fn ellipsize(p: &Painter, text: &str, f: &FontId, max_w: f32) -> String {
    let cut = ellipsize_quiet(p, text, f, max_w);
    if cut != text { crate::overflow::shortened(text, &cut, text_width(p, text, f.clone()) - max_w); }
    cut
}
/// ellipsize for a sentence around a name of any length: the name gives way and the words around it stay, so that
/// "… with White" and "… with Black" are still told apart. Without room for a piece of the name the end is cut.
pub fn ellipsize_name(p: &Painter, text: &str, name: &str, f: &FontId, max_w: f32) -> String {
    let w = text_width(p, text, f.clone());
    if w <= max_w { return text.to_string(); }
    if let Some((head, tail)) = text.split_once(name).filter(|_| !name.is_empty()) {
        let room = text_width(p, name, f.clone()) - (w - max_w) - 1.0;
        let short = ellipsize_quiet(p, name, f, room);
        let s = format!("{head}{short}{tail}");
        if short.chars().count() > 4 && text_width(p, &s, f.clone()) <= max_w { return s; }
    }
    ellipsize(p, text, f, max_w)
}
/// ellipsize for a text that the user can unfold, such as the commentary above "More"
pub fn ellipsize_quiet(p: &Painter, text: &str, f: &FontId, max_w: f32) -> String {
    if text_width(p, text, f.clone()) <= max_w { return text.to_string(); }
    let chars: Vec<char> = text.chars().collect();
    let (mut lo, mut hi) = (0usize, chars.len());
    while lo < hi {
        let mid = (lo + hi + 1) / 2;
        let s: String = chars[..mid].iter().collect::<String>() + "…";
        if text_width(p, &s, f.clone()) <= max_w { lo = mid; } else { hi = mid - 1; }
    }
    chars[..lo].iter().collect::<String>().trim_end().to_string() + "…"
}
/// The largest of `sizes` at which a text of the interface fits into `max_w`; the last one if none does
pub fn fit_font(p: &Painter, text: &str, sizes: &[f32], weight: u16, max_w: f32) -> FontId {
    let f = sizes.iter().map(|&s| font(s, weight)).find(|f| text_width(p, text, f.clone()) <= max_w);
    f.unwrap_or_else(|| font(sizes[sizes.len() - 1], weight))
}

pub fn radius(r: f32) -> CornerRadius { CornerRadius::same(r.round() as u8) }
pub fn fill_rect(p: &Painter, r: Rect, rad: f32, c: Color32) { p.rect_filled(r, radius(rad), c); }
/// A box with a 1px border inside its rectangle, like border-box in CSS
pub fn box_rect(p: &Painter, r: Rect, rad: f32, fill: Color32, border: Color32) {
    p.rect_filled(r, radius(rad), fill);
    if border.a() > 0 { p.rect_stroke(r.shrink(0.5), radius((rad - 0.5).max(0.0)), Stroke::new(1.0, border), egui::StrokeKind::Middle); }
}
pub fn hline(p: &Painter, x0: f32, x1: f32, y: f32, c: Color32) {
    p.rect_filled(Rect::from_min_max(Pos2::new(x0, y), Pos2::new(x1, y + 1.0)), 0.0, c);
}
pub fn vline(p: &Painter, x: f32, y0: f32, y1: f32, c: Color32) {
    p.rect_filled(Rect::from_min_max(Pos2::new(x, y0), Pos2::new(x + 1.0, y1)), 0.0, c);
}
/// The shadow of menus and dialogs (two CSS shadows, 0 10px 28px and 0 1px 2px), approximated by soft layers
pub fn shadow(p: &Painter, r: Rect, rad: f32, strength: f32) {
    let s = egui::epaint::Shadow { offset: [0, 10], blur: 28, spread: 0, color: Color32::from_black_alpha((strength * 255.0) as u8) };
    p.add(s.as_shape(r, radius(rad)));
    let s2 = egui::epaint::Shadow { offset: [0, 1], blur: 2, spread: 0, color: Color32::from_black_alpha((strength * 0.8 * 255.0) as u8) };
    p.add(s2.as_shape(r, radius(rad)));
}

/// SVG pictures, drawn once per pixel size and kept as textures
#[derive(Default)]
pub struct SvgCache {
    map: HashMap<(String, u32, u32), TextureHandle>,
    /// Pictures as large as the board, oldest first. Nearly every engine update makes a new one for the arrows. Only
    /// the last few are kept, because hundreds of them would fill the graphics memory.
    big: std::collections::VecDeque<(String, u32, u32)>,
}

/// How many of these pictures are kept
const BIG_KEEP: usize = 16;

impl SvgCache {
    /// key: a stable name for the picture; svg: its markup; size: in points
    pub fn get(&mut self, ctx: &egui::Context, key: &str, svg: impl FnOnce() -> String, size: Vec2) -> Option<TextureHandle> {
        let ppp = ctx.pixels_per_point();
        let w = (size.x * ppp).round().max(1.0) as u32;
        let h = (size.y * ppp).round().max(1.0) as u32;
        let k = (key.to_string(), w, h);
        if let Some(t) = self.map.get(&k) { return Some(t.clone()); }
        let img = rasterize(&svg(), w, h)?;
        let t = ctx.load_texture(format!("svg:{key}:{w}x{h}"), img, TextureOptions::LINEAR);
        if self.map.len() > 600 { self.map.clear(); self.big.clear(); }
        if key.starts_with("arrows-") {
            self.big.push_back(k.clone());
            while self.big.len() > BIG_KEEP { if let Some(old) = self.big.pop_front() { self.map.remove(&old); } }
        }
        self.map.insert(k, t.clone());
        Some(t)
    }
}

pub fn rasterize(svg: &str, w: u32, h: u32) -> Option<egui::ColorImage> {
    let opt = resvg::usvg::Options::default();
    let tree = resvg::usvg::Tree::from_str(svg, &opt, &resvg::usvg::Resolvers::default()).ok()?;
    let mut pix = resvg::tiny_skia::Pixmap::new(w, h)?;
    let sz = tree.size();
    let tr = resvg::tiny_skia::Transform::from_scale(w as f32 / sz.width(), h as f32 / sz.height());
    resvg::render(&tree, tr, &mut pix.as_mut());
    Some(egui::ColorImage::from_rgba_premultiplied([w as usize, h as usize], pix.data()))
}

pub fn paint_texture(p: &Painter, t: &TextureHandle, r: Rect, tint: Color32) {
    p.image(t.id(), r, Rect::from_min_max(Pos2::ZERO, Pos2::new(1.0, 1.0)), tint);
}


#[cfg(test)]
mod tests {
    use super::*;

    /// No text of the interface may show an empty box: every font family has every character of the nine languages.
    #[test]
    fn fonts_have_every_letter_of_the_languages() {
        let ctx = egui::Context::default();
        install_fonts(&ctx);
        let _ = ctx.run_ui(Default::default(), |_| {}).textures_delta.clear();
        let mut letters: Vec<char> = ["tr", "es", "de", "fr", "ru", "pt-BR", "hi", "id", "fil"].iter().flat_map(|l| crate::i18n::raw(l).unwrap_or("").chars().filter(|c| c.is_alphabetic())).collect();
        letters.sort();
        letters.dedup();
        assert!(letters.len() > 150);
        for fam in [W400, W500, W600, W700, MONO] {
            let f = FontId::new(13.0, FontFamily::Name(fam.into()));
            let missing: String = ctx.fonts_mut(|x| letters.iter().filter(|&&c| !x.has_glyph(&f, c)).collect());
            assert!(missing.is_empty(), "{fam} has no {missing}");
        }
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Finds texts that do not fit the place they were given: cut off, shortened with "…", running out of their box or
//! into another text or an icon. For developers, switched on with RSBASE_OVERFLOW_LOG (1 for overflow.log in the data folder, or
//! the path of a file).
//!
//! The check reads the shapes that egui is about to draw, so it covers every text of the interface without a call at
//! each label. Each problem is written once per screen, as one line with tabs between the columns: language, scale
//! in percent, window size, screen, kind, how many points are missing, the English key ("-" for names, moves and
//! other data) and the text.

use std::cell::RefCell;
use std::collections::HashSet;
use std::io::Write;

use egui::epaint::{ClippedShape, RectShape, TextShape};
use egui::{Context, LayerId, Pos2, Rect, Shape};

/// Differences up to this many points are rounding and the side bearing of letters.
const SLACK: f32 = 1.5;

/// A text that was shortened: the whole text, what is left of it, and how many points were missing
struct Short { text: String, cut: String, missing: f32 }

#[derive(Default)]
struct State { path: Option<std::path::PathBuf>, short: Vec<Short>, seen: HashSet<String>, keys: Vec<Pattern>, layers: Vec<LayerId> }

thread_local! { static STATE: RefCell<State> = RefCell::default(); }

/// One text of the dictionary in the language of the interface: the pieces between its {variables}
struct Pattern { key: String, parts: Vec<String> }

/// Call once at the start, after the language is known.
pub fn init() {
    let path = match std::env::var("RSBASE_OVERFLOW_LOG") {
        Ok(v) if v == "1" => crate::settings::data_dir().join("overflow.log"),
        Ok(v) if !v.is_empty() && v != "0" => v.into(),
        _ => return,
    };
    let keys = crate::i18n::entries().into_iter().map(|(key, text)| Pattern { key, parts: pieces(&text) }).collect();
    STATE.with_borrow_mut(|s| { s.path = Some(path); s.keys = keys; });
}

pub fn on() -> bool { STATE.with_borrow(|s| s.path.is_some()) }

/// Notes a layer that is painted on without an egui::Area, as the dialogs and menus are: egui does not list these.
/// The keyboard goes to the topmost of them (keyfocus.rs).
pub fn layer(id: LayerId) -> LayerId {
    crate::keyfocus::layer(id);
    STATE.with_borrow_mut(|s| if s.path.is_some() && !s.layers.contains(&id) { s.layers.push(id); });
    id
}

/// Called by gfx::ellipsize when a text had to be shortened.
pub fn shortened(text: &str, cut: &str, missing: f32) {
    STATE.with_borrow_mut(|s| if s.path.is_some() { s.short.push(Short { text: text.to_string(), cut: cut.to_string(), missing }); });
}

/// Splits "Found {n} games" into "Found " and " games".
fn pieces(text: &str) -> Vec<String> {
    let mut out = vec![];
    let mut rest = text;
    while let Some(a) = rest.find('{') {
        let Some(b) = rest[a..].find('}') else { break };
        out.push(rest[..a].to_string());
        rest = &rest[a + b + 1..];
    }
    out.push(rest.to_string());
    out
}

/// The key of a text on the screen. A text with variables has to match every piece in order, and the pieces must
/// hold some letters, so that "{a}: {b}" does not match everything.
fn key_of(keys: &[Pattern], text: &str) -> Option<String> {
    let text = text.trim().trim_end_matches('…').trim_end();
    if let Some(k) = keys.iter().find(|k| k.parts.len() == 1 && k.parts[0].trim().trim_end_matches('…').trim_end() == text) { return Some(k.key.clone()); }
    keys.iter().filter(|k| k.parts.len() > 1 && k.parts.iter().map(|p| p.chars().filter(|c| c.is_alphabetic()).count()).sum::<usize>() >= 3).find(|k| {
        let (first, last) = (&k.parts[0], &k.parts[k.parts.len() - 1]);
        if !text.starts_with(first.as_str()) { return false; }
        let mut at = first.len();
        for p in &k.parts[1..k.parts.len() - 1] { match text[at..].find(p.as_str()) { Some(i) => at += i + p.len(), None => return false } }
        text.len() >= at + last.len() && text.ends_with(last.as_str())
    }).map(|k| k.key.clone())
}

#[derive(Debug, PartialEq)]
struct Problem { kind: &'static str, missing: f32, text: String, field: bool }

/// A row of text as it is drawn, with its index among the shapes of the layer
struct Row { at: usize, galley: usize, ink: Rect, clip: Rect, text: String }

fn flatten<'a>(clip: Rect, s: &'a Shape, out: &mut Vec<(Rect, &'a Shape)>) {
    match s { Shape::Vec(v) => v.iter().for_each(|x| flatten(clip, x, out)), Shape::Noop => {} _ => out.push((clip, s)) }
}

fn rows_of(at: usize, galley: usize, clip: Rect, t: &TextShape, out: &mut Vec<Row>) {
    // rotated text and text that is fading away
    if t.angle != 0.0 || t.opacity_factor < 0.05 { return; }
    for r in &t.galley.rows {
        let b = r.row.visuals.mesh_bounds;
        if !b.is_positive() { continue; }
        let ink = b.translate(t.pos.to_vec2() + r.pos.to_vec2());
        // rows scrolled out of view
        if !clip.intersects(ink) { continue; }
        // The text of the galley, because in Hindi the glyphs of a row stand in another order than the letters. Only
        // a long text is named by its row.
        let whole = t.galley.text().trim();
        let text = if whole.chars().count() <= 120 { whole.to_string() } else { r.row.glyphs.iter().map(|g| g.chr).collect::<String>().trim().to_string() };
        // the signs on the badges of the board, which may touch the edge of their circle
        if !text.chars().any(char::is_alphanumeric) { continue; }
        out.push(Row { at, galley, ink, clip, text });
    }
}

/// Whether a shape is a box that text can stand in, not a line or a small mark
fn is_box(r: &RectShape) -> bool { r.brush.is_none() && r.blur_width == 0.0 && (r.fill.a() > 0 || (r.stroke.width > 0.0 && r.stroke.color.a() > 0)) }

/// The problems of one layer. The visible rows of text that end in "…" are added to `dots`.
fn check_layer(screen: Rect, shapes: &[&ClippedShape], dots: &mut HashSet<String>) -> Vec<Problem> {
    let mut flat = vec![];
    for c in shapes { flatten(c.clip_rect, &c.shape, &mut flat); }
    let mut rows = vec![];
    for (i, (clip, s)) in flat.iter().enumerate() { if let Shape::Text(t) = s { rows_of(i, i, clip.intersect(screen), t, &mut rows); } }
    // the small pictures: icons of buttons, arrows of menus
    let icons: Vec<(usize, Rect)> = flat.iter().enumerate().filter(|(_, (_, s))| matches!(s, Shape::Mesh(_)) || matches!(s, Shape::Rect(b) if b.brush.is_some()))
        .map(|(i, (c, s))| (i, s.visual_bounding_rect().intersect(*c))).filter(|(_, r)| r.is_positive() && r.width() <= 20.0 && r.height() <= 20.0).collect();
    // separating lines, such as the one above the buttons of a dialog
    let lines: Vec<(usize, Rect)> = flat.iter().enumerate().filter_map(|(i, (c, s))| match s { Shape::Rect(b) if b.fill.a() > 0 && b.rect.height() <= 1.5 && b.rect.width() >= 100.0 => Some((i, b.rect.intersect(*c))), _ => None }).filter(|(_, l)| l.width() > 0.0 && l.height() > 0.0).collect();
    let dialog = flat.iter().find_map(|(_, s)| match s { Shape::Rect(b) => Some(b.rect.contains_rect(screen) && b.fill.a() < 255), _ => None }).unwrap_or(false);
    // something opaque drawn later, such as a dialog, hides what is under it
    let hidden = |r: Rect, after: usize| flat[after + 1..].iter().any(|(c, s)| matches!(s, Shape::Rect(b) if b.fill.a() == 255 && b.blur_width == 0.0 && b.rect.intersect(*c).expand(0.5).contains_rect(r)));
    let mut out = vec![];
    for (i, r) in rows.iter().enumerate() {
        let seen = r.ink.intersect(r.clip);
        if hidden(seen, r.at) { continue; }
        if r.text.ends_with('…') { dots.insert(r.text.clone()); }
        let mut cut = (r.clip.left() - r.ink.left()).max(r.ink.right() - r.clip.right());
        // text cut by the edge of a scroll area is in order, text cut by the lower edge of the window is not
        if r.clip.bottom() >= screen.bottom() && r.clip.top() <= screen.top() { cut = cut.max(r.ink.bottom() - screen.bottom()); }
        if cut > SLACK { out.push(Problem { kind: "cut", missing: cut, text: r.text.clone(), field: r.clip.height() < 40.0 }); continue; }
        // the innermost box that the text starts in, or is centred in
        let anchors = [Pos2::new(seen.left() + 1.0, seen.center().y), seen.center()];
        let boxed = anchors.iter().find_map(|a| flat[..r.at].iter().rev().find_map(|(c, s)| match s {
            Shape::Rect(b) if is_box(b) && b.rect.height() >= seen.height() && b.rect.intersect(*c).contains(*a) => Some(b.rect),
            _ => None,
        }));
        // In the layer of a dialog the first shape is the see-through ground over the whole window, so a text that has
        // only that behind it has left the dialog.
        if boxed.is_some_and(|b| b.contains_rect(screen)) && dialog { out.push(Problem { kind: "outside", missing: seen.height(), text: r.text.clone(), field: false }); continue; }
        if lines.iter().any(|(k, l)| l.top() > seen.top() + SLACK && l.bottom() < seen.bottom() - SLACK && l.left() < seen.right() && l.right() > seen.left() && !hidden(*l, r.at.min(*k))) {
            out.push(Problem { kind: "line", missing: seen.height() / 2.0, text: r.text.clone(), field: false });
            continue;
        }
        // a row that is mostly scrolled away has no box to speak of
        if let Some(b) = boxed.filter(|_| seen.height() > 0.5 * r.ink.height()) {
            let over = (b.left() - seen.left()).max(seen.right() - b.right()).max(b.top() - seen.top()).max(seen.bottom() - b.bottom());
            if over > SLACK { out.push(Problem { kind: "box", missing: over, text: r.text.clone(), field: false }); continue; }
        }
        for (k, pic) in &icons {
            let both = seen.intersect(*pic);
            if both.width() > 2.0 * SLACK && both.height() > 2.0 * SLACK && !hidden(both, r.at.min(*k)) { out.push(Problem { kind: "icon", missing: both.width(), text: r.text.clone(), field: false }); break; }
        }
        for o in &rows[i + 1..] {
            if o.galley == r.galley { continue; }
            let both = seen.intersect(o.ink.intersect(o.clip));
            if both.width() <= SLACK || both.height() <= SLACK || hidden(both, r.at) { continue; }
            out.push(Problem { kind: "overlap", missing: both.width().min(both.height()), text: format!("{} | {}", r.text, o.text), field: false });
        }
    }
    for (_, s) in &flat {
        if let Shape::Text(t) = s { if t.galley.elided { out.push(Problem { kind: "shortened", missing: 0.0, text: t.galley.text().to_string(), field: false }); } }
    }
    out
}

/// Call at the end of a frame. `name` says which screen is open.
pub fn check(ctx: &Context, name: &str) {
    if !on() { return; }
    let screen = ctx.content_rect();
    let (mut found, mut dots) = (vec![], HashSet::new());
    let mut layers: Vec<LayerId> = ctx.memory(|m| m.layer_ids().collect());
    for id in STATE.with_borrow(|s| s.layers.clone()).into_iter().chain([LayerId::background()]) { if !layers.contains(&id) { layers.push(id); } }
    ctx.graphics(|g| for id in &layers {
        if let Some(list) = g.get(*id) { found.extend(check_layer(screen, &list.all_entries().collect::<Vec<_>>(), &mut dots)); }
    });
    STATE.with_borrow_mut(|s| {
        // many views lay out more than they show, so count only what is on the screen
        for x in std::mem::take(&mut s.short) { if dots.contains(x.cut.trim()) { found.push(Problem { kind: "shortened", missing: x.missing, text: x.text, field: false }); } }
        let Some(path) = s.path.clone() else { return };
        let mut out = String::new();
        for x in found {
            let keys: Vec<String> = if x.kind == "overlap" { x.text.split(" | ").collect() } else { vec![x.text.as_str()] }.into_iter().map(|t| key_of(&s.keys, t).unwrap_or_else(|| "-".into())).collect();
            // a long name or opening shortened with "…" is meant to be
            if x.kind == "shortened" && keys.iter().all(|k| k == "-") { continue; }
            // so is one in a text field of one line
            if x.field && keys.iter().all(|k| k == "-") { continue; }
            if !s.seen.insert(format!("{name}\t{}\t{}", x.kind, x.text)) { continue; }
            let line = format!("{}\t{:.0}\t{:.0}x{:.0}\t{name}\t{}\t{:.1}\t{}\t{}", crate::i18n::lang(), ctx.pixels_per_point() * 100.0, screen.width(), screen.height(), x.kind, x.missing, keys.join(" | "), x.text);
            out.push_str(&line.replace(['\n', '\r'], " "));
            out.push('\n');
        }
        if out.is_empty() { return; }
        if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(path) { let _ = f.write_all(out.as_bytes()); }
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::gfx;
    use egui::{vec2, Color32, Painter};

    /// Paints one frame of 400 x 300 and returns what the check finds in it, as "kind text".
    fn problems(paint: impl Fn(&Painter)) -> Vec<String> {
        let ctx = Context::default();
        gfx::install_fonts(&ctx);
        let mut found = vec![];
        for _ in 0..2 {
            let mut out = ctx.run_ui(egui::RawInput { screen_rect: Some(Rect::from_min_size(Pos2::ZERO, vec2(400.0, 300.0))), ..Default::default() }, |ui| paint(ui.painter()));
            out.textures_delta.clear();
            let screen = Rect::from_min_size(Pos2::ZERO, vec2(400.0, 300.0));
            found = check_layer(screen, &out.shapes.iter().collect::<Vec<_>>(), &mut HashSet::new()).into_iter().map(|p| format!("{} {}", p.kind, p.text)).collect();
        }
        found
    }
    fn say(p: &Painter, x: f32, y: f32, text: &str) { gfx::text_in_line(p, x, y, 20.0, text, gfx::font(13.0, 400), Color32::BLACK); }
    fn at(x: f32, y: f32, w: f32, h: f32) -> Rect { Rect::from_min_size(Pos2::new(x, y), vec2(w, h)) }
    const NONE: [String; 0] = [];

    #[test]
    fn finds_texts_that_do_not_fit() {
        // past the edge of the window, out of a button, into another text
        assert_eq!(problems(|p| say(p, 380.0, 10.0, "Open a file")), ["cut Open a file"]);
        assert_eq!(problems(|p| { p.rect_filled(at(10.0, 10.0, 40.0, 20.0), 0.0, Color32::GRAY); say(p, 14.0, 10.0, "Open a file"); }), ["box Open a file"]);
        assert_eq!(problems(|p| { say(p, 10.0, 10.0, "Open a file"); say(p, 40.0, 10.0, "Save"); }), ["overlap Open a file | Save"]);
    }

    #[test]
    fn finds_texts_that_leave_a_dialog() {
        let dialog = |p: &Painter| { p.rect_filled(at(0.0, 0.0, 400.0, 300.0), 0.0, Color32::from_black_alpha(60)); p.rect_filled(at(50.0, 50.0, 200.0, 150.0), 8.0, Color32::WHITE); gfx::hline(p, 51.0, 249.0, 160.0, Color32::GRAY); };
        assert_eq!(problems(|p| { dialog(p); say(p, 60.0, 220.0, "Open a file"); }), ["outside Open a file"]);
        assert_eq!(problems(|p| { dialog(p); say(p, 60.0, 151.0, "Open a file"); }), ["line Open a file"]);
        assert_eq!(problems(|p| { dialog(p); say(p, 60.0, 130.0, "Open a file"); say(p, 60.0, 165.0, "Save"); }), NONE);
    }

    #[test]
    fn leaves_texts_that_fit_alone() {
        assert_eq!(problems(|p| { p.rect_filled(at(10.0, 10.0, 120.0, 20.0), 0.0, Color32::GRAY); say(p, 14.0, 10.0, "Open a file"); say(p, 14.0, 40.0, "Save"); }), NONE);
        // under a dialog, and scrolled out of a list
        assert_eq!(problems(|p| { say(p, 10.0, 10.0, "Open a file"); say(p, 40.0, 10.0, "Save"); p.rect_filled(at(0.0, 0.0, 200.0, 100.0), 0.0, Color32::WHITE); }), NONE);
        assert_eq!(problems(|p| say(&p.with_clip_rect(at(0.0, 0.0, 400.0, 100.0)), 10.0, 92.0, "Open a file")), NONE);
    }

    #[test]
    fn finds_the_key_of_a_text() {
        let keys: Vec<Pattern> = [("Save", "Kaydet"), ("{n} games found", "{n} oyun bulundu"), ("{a}: {b}", "{a}: {b}"), ("Print…", "Yazdır…")].iter().map(|(k, t)| Pattern { key: k.to_string(), parts: pieces(t) }).collect();
        assert_eq!(key_of(&keys, "Kaydet").as_deref(), Some("Save"));
        assert_eq!(key_of(&keys, "1.204 oyun bulundu").as_deref(), Some("{n} games found"));
        assert_eq!(key_of(&keys, "Yazdır…").as_deref(), Some("Print…"));
        assert_eq!(key_of(&keys, "Carlsen: 2830"), None);
    }
}

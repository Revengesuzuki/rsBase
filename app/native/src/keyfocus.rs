// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The keyboard in dialogs and menus: Tab and Shift+Tab go from control to control in reading order, the arrow keys do
//! the same from a button or a choice, and Space or Enter presses it. The control that has the keyboard gets a ring.
//!
//! egui moves the focus in the order in which the controls are made and through every layer, so it would leave the dialog
//! for the screen behind it, and it draws nothing on the rectangles that the app paints itself. Here the controls of the
//! topmost dialog or menu are taken from what egui knows of the frame before. Outside dialogs egui's own order stays, and
//! the screens with keys of their own take the keyboard back (free_keys in app.rs).

use std::cell::RefCell;
use std::collections::HashMap;

use egui::{Context, Event, FocusDirection, Id, Key, LayerId, Rect};

#[derive(Default)]
struct State {
    /// the layers of dialogs and menus in the order in which they are painted, in this frame and in the one before
    now: Vec<LayerId>,
    last: Vec<LayerId>,
    /// the buttons at the foot of a dialog and its close button: they come after the contents, in this order
    tail: Vec<Id>,
    last_tail: Vec<Id>,
    /// what had the keyboard at the end of the frame before
    focus: Option<Id>,
    /// the control last reached on a layer, for when a list of choices above it closes
    memo: HashMap<LayerId, Id>,
    /// the keyboard was used after the mouse
    keys: bool,
}

thread_local! { static STATE: RefCell<State> = RefCell::default(); }

/// Notes a layer with a dialog or a menu. The message line and the help for the search terms are none: the one has
/// nothing to press, and the other belongs to its text field.
pub fn layer(id: LayerId) {
    if id.id == Id::new("toast") || id.id == Id::new("db-terms-help") { return; }
    STATE.with_borrow_mut(|s| if !s.now.contains(&id) { s.now.push(id); });
}

/// Notes a control that comes after the contents of its dialog.
pub fn tail(id: Id) { STATE.with_borrow_mut(|s| if !s.tail.contains(&id) { s.tail.push(id); }); }

/// Did the keyboard bring the focus here, so that a list has to scroll to it?
pub fn by_keys() -> bool { STATE.with_borrow(|s| s.keys) }

fn is_text(ctx: &Context, id: Id) -> bool { egui::text_edit::TextEditState::load(ctx, id).is_some() }

/// Reading order: line by line from the top, each line from the left. A control belongs to the line of the first one when
/// its middle is beside it, so a low check box and a high button on one line stay together.
fn reading_order(mut v: Vec<(Id, Rect)>) -> Vec<Id> {
    let by = |a: f32, b: f32| a.total_cmp(&b);
    v.sort_by(|a, b| by(a.1.top(), b.1.top()).then(by(a.1.left(), b.1.left())));
    let mut out = vec![];
    while !v.is_empty() {
        let first = v[0].1;
        let (mut line, rest): (Vec<_>, Vec<_>) = v.into_iter().partition(|x| x.1.center().y <= first.bottom() && x.1.center().y >= first.top() || x.1.top() == first.top());
        line.sort_by(|a, b| by(a.1.left(), b.1.left()));
        out.extend(line.into_iter().map(|x| x.0));
        v = rest;
    }
    out
}

/// The controls of the topmost layer that has any
fn controls(ctx: &Context, layers: &[LayerId], tail: &[Id]) -> Option<(LayerId, Vec<Id>)> {
    // a list of choices lies on an area as large as the window, which takes the clicks beside it and is no control
    let whole = ctx.viewport_rect().width() - 1.0;
    layers.iter().rev().find_map(|&l| {
        let all: Vec<(Id, Rect)> = ctx.viewport(|v| v.prev_pass.widgets.get_layer(l).filter(|w| w.enabled && w.sense.is_focusable() && w.sense.senses_click() && w.rect.width() < whole).map(|w| (w.id, w.rect)).collect());
        if all.is_empty() { return None; }
        let (end, body): (Vec<_>, Vec<_>) = all.into_iter().partition(|x| tail.contains(&x.0));
        let mut ids = reading_order(body);
        ids.extend(tail.iter().filter(|t| end.iter().any(|x| x.0 == **t)));
        Some((l, ids))
    })
}

/// At the start of a frame: the keys for the topmost dialog or menu
pub fn begin(ctx: &Context) {
    let (layers, tail, before) = STATE.with_borrow_mut(|s| {
        let old = std::mem::take(&mut s.last);
        s.last = std::mem::take(&mut s.now);
        s.last.sort_by_key(|l| l.order);   // as egui paints them; the ones of the same order stay as they came
        s.last_tail = std::mem::take(&mut s.tail);
        for l in s.last.iter().filter(|l| !old.contains(l)) { s.memo.remove(l); }
        (s.last.clone(), s.last_tail.clone(), s.focus)
    });
    let (mut step, mut arrow, mut pressed) = (0i32, 0i32, false);
    ctx.input(|i| for e in &i.events {
        match e {
            Event::Key { key, pressed: true, modifiers: m, .. } if !m.ctrl && !m.alt && !m.command => match key {
                Key::Tab => step += if m.shift { -1 } else { 1 },
                Key::ArrowDown | Key::ArrowRight if !m.shift => arrow += 1,
                Key::ArrowUp | Key::ArrowLeft if !m.shift => arrow -= 1,
                _ => {}
            },
            Event::PointerButton { pressed: true, .. } => pressed = true,
            _ => {}
        }
    });
    if step != 0 || pressed { STATE.with_borrow_mut(|s| s.keys = step != 0); }
    let Some((top, ids)) = controls(ctx, &layers, &tail) else { return };
    let mut cur = ctx.memory(|m| m.focused());
    // egui has moved the focus for an arrow key already, perhaps to a control behind the dialog
    let arrows = arrow != 0 && before.is_some_and(|b| ids.contains(&b) && !is_text(ctx, b));
    if arrows { cur = before; step += arrow; }
    if step != 0 {
        ctx.memory_mut(|m| m.move_focus(FocusDirection::None));   // egui does not move it as well
        ctx.input_mut(|i| i.events.retain(|e| !matches!(e, Event::Key { key: Key::Tab, pressed: true, modifiers: m, .. } if !m.ctrl && !m.alt && !m.command)));
        if arrows { ctx.input_mut(|i| i.events.retain(|e| !matches!(e, Event::Key { key: Key::ArrowDown | Key::ArrowUp | Key::ArrowLeft | Key::ArrowRight, pressed: true, .. }))); }
        let n = ids.len() as i32;
        let at = cur.and_then(|c| ids.iter().position(|x| *x == c)).map(|x| x as i32);
        let to = match at { Some(x) => x + step, None if step > 0 => step - 1, None => n + step };
        cur = Some(ids[to.rem_euclid(n) as usize]);
    } else if by_keys() && !cur.is_some_and(|c| ids.contains(&c)) {
        // a list of choices has opened, or it has closed again and the control that opened it is next
        let memo = STATE.with_borrow(|s| s.memo.get(&top).copied()).filter(|x| ids.contains(x));
        cur = memo.or_else(|| ids.first().copied().filter(|_| layers.len() > 1));
    }
    let Some(c) = cur.filter(|c| ids.contains(c)) else { return };
    if ctx.memory(|m| m.focused()) != Some(c) { ctx.memory_mut(|m| m.request_focus(c)); }
    STATE.with_borrow_mut(|s| { s.memo.insert(top, c); });
    // Enter presses the control, and the main button of the dialog is not pressed as well
    if !is_text(ctx, c) {
        ctx.input_mut(|i| for e in &mut i.events {
            if let Event::Key { key, physical_key, pressed: true, modifiers, .. } = e { if *key == Key::Enter && !modifiers.any() { *key = Key::Space; *physical_key = None; } }
        });
    }
}

/// At the end of a frame: the ring around the control that has the keyboard. A text field shows it with its cursor.
pub fn end(ctx: &Context, color: egui::Color32) {
    let id = ctx.memory(|m| m.focused());
    // a list of choices that has just opened or closed gets or gives back the keyboard in the next frame
    if STATE.with_borrow_mut(|s| { s.focus = id; s.keys && s.now.len() != s.last.len() }) { ctx.request_repaint(); }
    let Some(id) = id.filter(|&i| !is_text(ctx, i)) else { return };
    let Some(w) = ctx.viewport(|v| v.this_pass.widgets.get(id).copied()) else { return };
    if !w.interact_rect.is_positive() || !w.sense.senses_click() { return; }
    let p = ctx.layer_painter(w.layer_id).with_clip_rect(w.interact_rect.expand(3.0));
    p.rect_stroke(w.rect.expand(1.0), 7.0, egui::Stroke::new(2.0, color), egui::StrokeKind::Middle);
}


#[cfg(test)]
mod tests {
    use super::*;
    use crate::widgets::Kit;
    use egui::{Modifiers, Pos2, RawInput, Vec2};

    #[test]
    fn lines_from_the_left() {
        let r = |x: f32, y: f32, h: f32| Rect::from_min_size(Pos2::new(x, y), Vec2::new(50.0, h));
        let id = Id::new;
        // the check box at the right begins a little lower than the button on its left, and the next line comes after both
        let v = vec![(id("d"), r(0.0, 50.0, 30.0)), (id("c"), r(200.0, 8.0, 15.0)), (id("b"), r(100.0, 0.0, 30.0)), (id("a"), r(0.0, 0.0, 30.0))];
        assert_eq!(reading_order(v), [id("a"), id("b"), id("c"), id("d")]);
    }

    /// A screen with a button, and in front of it a dialog with two choices, two buttons at its foot and a close button
    #[test]
    fn the_keys_stay_in_the_dialog() {
        let ctx = Context::default();
        crate::gfx::install_fonts(&ctx);
        let pal = crate::theme::Palette::for_theme("light");
        let mut svg = crate::gfx::SvgCache::default();
        let rect = |x: f32, y: f32| Rect::from_min_size(Pos2::new(x, y), Vec2::new(60.0, 24.0));
        let key = |k: Key, shift: bool| Event::Key { key: k, physical_key: None, pressed: true, repeat: false, modifiers: Modifiers { shift, ..Default::default() } };
        let mut run = |dialog: bool, ev: Option<Event>| {
            let (mut clicked, mut enter, mut ring) = (vec![], false, vec![]);
            for events in [ev.into_iter().collect::<Vec<_>>(), vec![]] {
                let mut out = ctx.run_ui(RawInput { screen_rect: Some(Rect::from_min_size(Pos2::ZERO, Vec2::new(400.0, 300.0))), events, ..Default::default() }, |ui| {
                    begin(ui.ctx());
                    if (Kit { ui, pal: &pal, svg: &mut svg }).hit(rect(300.0, 10.0), "behind", true).clicked() { clicked.push("behind"); }
                    if dialog {
                        let l = LayerId::new(egui::Order::Foreground, Id::new("dlg"));
                                        layer(l);
                        ui.new_child(egui::UiBuilder::new().layer_id(l)).interact(Rect::from_min_size(Pos2::ZERO, Vec2::new(400.0, 300.0)), Id::new("back"), egui::Sense::click());
                        let mut c = ui.new_child(egui::UiBuilder::new().layer_id(l).max_rect(ui.max_rect()));
                        let mut kit = Kit { ui: &mut c, pal: &pal, svg: &mut svg };
                        for (n, x, y) in [("close", 200.0, 20.0), ("ok", 200.0, 200.0), ("cancel", 100.0, 200.0), ("two", 100.0, 60.0), ("one", 20.0, 62.0)] {
                            let r = kit.hit(rect(x, y), n, true);
                            if r.clicked() { clicked.push(n); }
                        }
                        for n in ["cancel", "ok", "close"] { tail(kit.ui.id().with(n)); }
                        enter |= ui.input(|i| i.key_pressed(Key::Enter));
                    }
                    end(ui.ctx(), pal.accent);
                });
                ring = out.shapes.iter().filter_map(|s| if let egui::Shape::Rect(r) = &s.shape { (r.stroke.color == pal.accent).then_some(r.rect) } else { None }).collect();
                out.textures_delta.clear();
            }
            (clicked, enter, ring)
        };
        let at = |ring: &[Rect], x: f32, y: f32| { assert_eq!(ring.len(), 1); assert!((ring[0].center() - rect(x, y).center()).length() < 1.0, "{ring:?} is not at {x},{y}"); };
        run(true, None);
        assert!(run(true, None).2.is_empty(), "no ring before the first Tab");
        for (x, y) in [(20.0, 62.0), (100.0, 60.0), (100.0, 200.0), (200.0, 200.0), (200.0, 20.0), (20.0, 62.0)] { at(&run(true, Some(key(Key::Tab, false))).2, x, y); }
        at(&run(true, Some(key(Key::Tab, true))).2, 200.0, 20.0);
        at(&run(true, Some(key(Key::Tab, true))).2, 200.0, 200.0);
        assert_eq!(run(true, Some(key(Key::Space, false))).0, ["ok"]);
        at(&run(true, Some(key(Key::ArrowLeft, false))).2, 100.0, 200.0);
        // Enter presses the control that has the ring, and nobody else sees it
        let r = run(true, Some(key(Key::Enter, false)));
        assert_eq!((r.0, r.1), (vec!["cancel"], false));
        // without a dialog the keyboard is not kept
        run(false, None);
        assert!(run(false, None).2.is_empty());
        assert!(run(true, Some(key(Key::Enter, false))).0.is_empty());
    }
}

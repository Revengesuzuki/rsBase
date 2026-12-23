//! The mouse wheel while a dialog is open. The dialogs are painted on a layer of their own, which egui does not take for
//! something under the pointer: without this module the wheel would scroll the list behind the dialog, and a scroll area
//! in the dialog would only move with its bar.

use egui::{Context, Id, ScrollArea, Ui, Vec2};

fn open_id() -> Id { Id::new("wheel-dialog") }
fn kept_id() -> Id { Id::new("wheel-kept") }

/// At the start of a frame: with a dialog open in the frame before, the wheel is kept back from what lies behind it.
pub fn begin(ctx: &Context) {
    ctx.data_mut(|d| d.remove::<Vec2>(kept_id()));
    if !ctx.data_mut(|d| d.remove_temp::<bool>(open_id())).unwrap_or(false) { return; }
    let v = ctx.input_mut(|i| std::mem::take(&mut i.smooth_scroll_delta));
    if v != Vec2::ZERO { ctx.data_mut(|d| d.insert_temp(kept_id(), v)); }
}

/// When a dialog is painted: it gets the wheel back.
pub fn dialog(ctx: &Context) {
    ctx.data_mut(|d| d.insert_temp(open_id(), true));
    if let Some(v) = ctx.data_mut(|d| d.remove_temp::<Vec2>(kept_id())) { ctx.input_mut(|i| i.smooth_scroll_delta += v); }
}

/// How far a scroll area can follow the wheel: `view` and `content` as (start, end) on one axis
fn follow(delta: f32, view: (f32, f32), content: (f32, f32)) -> f32 {
    if delta > 0.0 { delta.min((view.0 - content.0).max(0.0)) } else { delta.max((view.1 - content.1).min(0.0)) }
}

/// A scroll area in a dialog
pub trait DialogScroll {
    fn show_in_dialog<R>(self, ui: &mut Ui, add: impl FnOnce(&mut Ui) -> R) -> egui::scroll_area::ScrollAreaOutput<R>;
}

impl DialogScroll for ScrollArea {
    fn show_in_dialog<R>(self, ui: &mut Ui, add: impl FnOnce(&mut Ui) -> R) -> egui::scroll_area::ScrollAreaOutput<R> {
        self.show(ui, |ui| {
            let r = add(ui);
            // after the content, so that a list within the content comes first
            let (clip, all) = (ui.clip_rect(), ui.min_rect());
            let over = ui.input(|i| i.pointer.hover_pos()).is_some_and(|p| clip.contains(p));
            let d = ui.input(|i| i.smooth_scroll_delta);
            if over && d != Vec2::ZERO {
                let v = Vec2::new(follow(d.x, (clip.left(), clip.right()), (all.left(), all.right())), follow(d.y, (clip.top(), clip.bottom()), (all.top(), all.bottom())));
                if v != Vec2::ZERO {
                    ui.scroll_with_delta_animation(v, egui::style::ScrollAnimation::none());
                    ui.input_mut(|i| { if v.x != 0.0 { i.smooth_scroll_delta.x = 0.0; } if v.y != 0.0 { i.smooth_scroll_delta.y = 0.0; } });
                }
            }
            r
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use egui::{Event, Modifiers, MouseWheelUnit, Pos2, RawInput, Rect, TouchPhase};

    #[test]
    fn follows_up_to_the_end() {
        assert_eq!(follow(-50.0, (0.0, 100.0), (0.0, 300.0)), -50.0);
        assert_eq!(follow(-50.0, (0.0, 100.0), (-180.0, 120.0)), -20.0);
        assert_eq!(follow(50.0, (0.0, 100.0), (-30.0, 270.0)), 30.0);
        assert_eq!(follow(50.0, (0.0, 100.0), (0.0, 80.0)), 0.0);
        assert_eq!(follow(-50.0, (0.0, 100.0), (0.0, 80.0)), 0.0);
    }

    /// A list behind and a scroll area in a dialog on another layer, both under the pointer
    #[test]
    fn the_dialog_scrolls_and_not_the_list_behind() {
        let ctx = Context::default();
        let screen = Rect::from_min_size(Pos2::ZERO, Vec2::new(400.0, 300.0));
        let (mut back, mut front) = (0.0, 0.0);
        for k in 0..30 {
            let mut events = vec![Event::PointerMoved(Pos2::new(200.0, 150.0))];
            if k >= 5 { events.push(Event::MouseWheel { unit: MouseWheelUnit::Point, delta: Vec2::new(0.0, -20.0), phase: TouchPhase::Move, modifiers: Modifiers::NONE, source: egui::MouseWheelSource::Wheel }); }
            let input = RawInput { screen_rect: Some(screen), time: Some(k as f64 / 60.0), events, ..Default::default() };
            let mut out = ctx.run_ui(input, |ui| {
                begin(ui.ctx());
                let mut b = ui.new_child(egui::UiBuilder::new().max_rect(screen));
                back = ScrollArea::vertical().id_salt("back").show(&mut b, |ui| { ui.allocate_space(Vec2::new(300.0, 5000.0)); }).state.offset().y;
                dialog(ui.ctx());
                let layer = egui::LayerId::new(egui::Order::Foreground, Id::new("dialog"));
                let r = screen.shrink(50.0);
                let mut c = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
                c.set_clip_rect(r);
                front = ScrollArea::vertical().id_salt("front").show_in_dialog(&mut c, |ui| { ui.allocate_space(Vec2::new(200.0, 5000.0)); }).state.offset().y;
            });
            out.textures_delta.clear();   // nothing is drawn here; egui complains about textures that nobody took
        }
        assert_eq!(back, 0.0);
        assert!(front > 100.0, "{front}");
    }
}

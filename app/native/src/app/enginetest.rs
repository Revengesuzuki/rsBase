// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Database → Tools → Engine test: an engine looks for the best move at the start of every game of the list, as in a
//! test suite (.epd). The job runs in dbjobs.rs, and batch::test_moves says which moves count. This is its result.

use egui::{Pos2, Rect, Vec2};

use super::form::{self, cell, lcell, Cell};
use super::RsApp;
use crate::commentary::Ev;
use crate::engine;
use crate::i18n::{local_san, t, tn, tv};

#[derive(Clone, Debug, PartialEq)]
pub struct TestRow { pub gid: u32, pub name: String, pub want: String, pub got: String, pub ev: Ev, pub ok: bool }

#[derive(Clone, Debug)]
pub struct TestReport { pub rows: Vec<TestRow>, pub eng_name: String, pub ms: u64, pub skipped: u32, pub partial: bool }

/// The players, or the name of the position: a position from an .epd file has its name in the place of White.
pub(super) fn name_of(g: &crate::chess::game::Game) -> String {
    let h = |k: &str| g.header(k).filter(|x| !x.is_empty() && *x != "?");
    match (h("White"), h("Black")) { (Some(a), Some(b)) => format!("{a} – {b}"), (a, b) => a.or(b).or(h("Event")).unwrap_or("?").to_string() }
}

impl TestReport {
    fn summary(&self) -> String {
        let ok = self.rows.iter().filter(|r| r.ok).count();
        let pct = crate::i18n::pct((ok * 100 / self.rows.len().max(1)) as i64);
        format!("{} ({pct})", tv("{done} of {total} solved", &[("done", &ok.to_string()), ("total", &self.rows.len().to_string())]))
    }

    fn cells(&self) -> Vec<Vec<Cell>> {
        self.rows.iter().map(|r| vec![lcell(&r.name), lcell(local_san(&r.want)), Cell { text: local_san(&r.got), left: true, bold: r.ok }, cell(engine::shown_score(r.ev.cp, r.ev.mate)), cell(if r.ok { "✓" } else { "–" })]).collect()
    }

    fn notes(&self) -> Vec<String> {
        let mut v = vec![format!("{}, {}{}{}", self.eng_name, tv("{t} per position", &[("t", &crate::i18n::seconds(self.ms))]), if self.partial { t(" (stopped early)") } else { String::new() }, crate::i18n::stop())];
        if self.skipped > 0 { v.push(tn("{n} game without a move to find was skipped.", "{n} games without a move to find were skipped.", self.skipped as i64, &[])); }
        v.push(t("Click a line to open it on the board."));
        v
    }

    fn text(&self, head: &[Cell]) -> String {
        let line = |c: &[Cell]| c.iter().map(|x| x.text.as_str()).collect::<Vec<_>>().join("\t");
        let mut out = vec![self.summary(), self.notes()[0].clone(), String::new(), line(head)];
        out.extend(self.cells().iter().map(|c| line(c)));
        out.join("\n") + "\n"
    }
}

impl RsApp {
    pub(super) fn test_report_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(rep) = self.jobs.test_report.clone() else { return };
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let w = 620.0f32.min(full.width() - 40.0);
        let iw = w - 42.0;
        let head = vec![lcell(t("Position")), lcell(t("Best move")), lcell(t("Engine")), cell(t("Evaluation")), cell(t("Solved"))];
        let mut rows = rep.cells();
        let mut widths = form::xt_widths(&p0, &head, &rows);
        // long names give way to the other columns
        let rest: f32 = widths[1..].iter().sum();
        widths[0] = widths[0].min((iw - rest).max(120.0));
        for r in &mut rows { r[0].text = crate::gfx::ellipsize(&p0, &r[0].text, &crate::gfx::font(13.0, 400), widths[0] - 16.0); }
        let notes = rep.notes();
        let notes_h: f32 = notes.iter().map(|n| form::small_para_height(&p0, &pal, iw, n) + 6.0).sum();
        let table_h = form::XT_HEAD_H + rows.len() as f32 * form::XT_ROW_H;
        let shown = table_h.min((full.height() - 220.0 - notes_h).max(120.0));
        let title = format!("{}: {}", t("Engine test"), rep.summary());
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "test-report", &title, w, shown + 10.0 + notes_h, &[t("Copy as text"), t("Close")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let wrap = Rect::from_min_size(body.min, Vec2::new(body.width(), shown.min((body.height() - 10.0 - notes_h).max(60.0))));
        let over = (table_h - wrap.height()).max(0.0);
        if ui.rect_contains_pointer(wrap) && over > 0.0 { let d = ui.ctx().input(|i| i.smooth_scroll_delta.y); self.jobs.report_scroll = (self.jobs.report_scroll - d).clamp(0.0, over); }
        let top = wrap.top() - self.jobs.report_scroll;
        let mut open = None;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(wrap));
            cui.set_clip_rect(wrap);
            for (i, r) in rep.rows.iter().enumerate() {
                let y = top + form::XT_HEAD_H + i as f32 * form::XT_ROW_H;
                let rr = Rect::from_min_size(Pos2::new(wrap.left(), y), Vec2::new(widths.iter().sum(), form::XT_ROW_H - 1.0));
                if !rr.intersects(wrap) { continue; }
                let resp = cui.interact(rr, egui::Id::new(("test-row", i)), egui::Sense::click());
                crate::a11y::named(&resp);
                if resp.hovered() { p.with_clip_rect(wrap).rect_filled(rr, 0.0, pal.panel2); cui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
                if resp.clicked() { open = Some(r.gid); }
            }
        }
        form::paint_xt(&p.with_clip_rect(wrap), &pal, wrap.left(), top, &widths, &head, &rows);
        let mut y = wrap.bottom() + 10.0;
        for n in &notes { y += form::small_para(&p, &pal, body.left(), y, iw, n, None) + 6.0; }
        if clicked == Some(0) {
            ui.ctx().copy_text(rep.text(&head));
            self.show_toast(&tv("{what} copied", &[("what", &t("Report"))]), false);
        }
        if let Some(g) = open { self.jobs.test_report = None; self.db_open_gid(g, 0); } else if close || clicked == Some(1) { self.jobs.test_report = None; }
    }

    /// For the walk through the screens: a result with made-up numbers
    pub(super) fn tour_test_report(&mut self) {
        let row = |name: &str, want: &str, got: &str, cp: i32, ok: bool| TestRow { gid: 0, name: name.into(), want: want.into(), got: got.into(), ev: Ev::cp(cp), ok };
        self.jobs.report_scroll = 0.0;
        self.jobs.test_report = Some(TestReport { rows: vec![row("WAC.001", "Qg6", "Qg6", 912, true), row("WAC.002", "Rxb2", "Rxb2", -431, true), row("A test position with a very long name, taken from an old magazine for problems and studies", "Nxe6, Bxh7+", "Rfe1", 35, false)],
            eng_name: "rsengine 1.0.0-rc.1".into(), ms: 500, skipped: 2, partial: true });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn report_counts_and_names_the_solved() {
        let row = |ok| TestRow { gid: 1, name: "x".into(), want: "Nf3".into(), got: "Nf3".into(), ev: Ev::cp(20), ok };
        let rep = TestReport { rows: vec![row(true), row(false), row(true)], eng_name: "E".into(), ms: 500, skipped: 0, partial: false };
        assert_eq!(rep.summary(), "2 of 3 solved (66%)");
        let text = rep.text(&[lcell("Position")]);
        assert!(text.contains("x\tNf3\tNf3\t") && text.lines().count() == 7, "{text}");
        assert_eq!(rep.notes().len(), 2);
    }
}

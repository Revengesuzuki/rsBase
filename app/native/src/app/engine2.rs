// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The second engine: a UCI engine from the list (Settings → Engines, job "second") that analyses the position at the
//! same time as the main engine (Alt+F3). It gets half of the cores and at most 256 MB of hash, unless the list has
//! other values for it. Its best move is a grey arrow.

use egui::{Context, Pos2, Rect, Vec2};

use super::RsApp;
use crate::board::{ArrowColor, AutoShape};
use crate::chess::game::NodeId;
use crate::chess::position::Color as Side;
use crate::engine::{self, Engine, Event, Info, Job};
use crate::gfx;
use crate::i18n::{local_san, t, tv};
use crate::widgets::Kit;

#[derive(Default)]
pub struct E2 {
    pub on: bool,
    pub e: Engine,
    lines: Vec<Option<Info>>,
    node: Option<NodeId>,
    tag: u64,
    pub name: String,
    /// the engine that is selected in the dialog "Second engine"
    pub choose: Option<String>,
}

impl RsApp {
    fn engine2_entry(&self) -> Option<crate::engines::Entry> { self.job_engine("second").filter(|e| !e.path.is_empty()) }

    pub(super) fn toggle_engine2(&mut self, ctx: &Context) {
        if self.e2.on { self.engine2_off(); return; }
        if !self.in_analysis() && !matches!(&self.md.mode, super::modes::Mode::Play(p) if p.over) { self.show_toast(&t("Analysis is off during a game or match"), false); return; }
        let Some(entry) = self.engine2_entry() else {
            self.show_toast(&t("Choose a second UCI engine for side-by-side analysis, for example Stockfish or another rsengine build"), false);
            self.e2.choose = Some(self.engine_list().first().map(|e| e.id.clone()).unwrap_or_default());
            return;
        };
        if !self.e2.e.running() {
            let mut opts: Vec<(String, String)> = if entry.builtin { self.engine_opts().into_iter().filter(|(k, _)| k != "Threads" && k != "Hash").collect() } else { entry.options.iter().map(|(k, v)| (k.clone(), v.clone())).collect() };
            if !entry.options.contains_key("Threads") { opts.push(("Threads".into(), (self.s.threads / 2).max(1).to_string())); }
            if !entry.options.contains_key("Hash") { opts.push(("Hash".into(), self.s.hash.min(256).to_string())); }
            opts.push(("UCI_ShowWDL".into(), "true".into()));
            opts.push(("Language".into(), crate::i18n::lang().to_string()));
            let c = ctx.clone();
            if let Err(m) = self.e2.e.start(&entry.path, opts, move || c.request_repaint()) {
                self.show_toast(&tv("Could not start the second engine: {message}", &[("message", &crate::i18n::t_err(&m))]), true);
                return;
            }
            self.e2.name = if entry.builtin { String::new() } else { entry.name.clone() };
        }
        self.e2.on = true;
        self.start_analysis2();
    }

    pub(super) fn engine2_off(&mut self) {
        if !self.e2.on { return; }
        self.e2.on = false;
        self.e2.lines.clear();
        let mut ev = vec![];
        self.e2.e.stop(&mut ev);
    }

    /// Another game came to the board (see forget_searches).
    pub(super) fn engine2_forget(&mut self) { self.e2.node = None; self.e2.lines.clear(); }

    /// Ends the second engine, because another one was chosen or the list has changed.
    pub(super) fn engine2_quit(&mut self) { self.engine2_off(); self.e2.e.quit(); }

    pub(super) fn start_analysis2(&mut self) {
        if !self.e2.on || !self.e2.e.running() || self.run.is_some() || self.md.playout.is_some() { return; }
        if self.e2.e.state == engine::State::Starting { return; }
        let node = self.game.current;
        self.e2.lines.clear();
        let mut ev = vec![];
        if self.game.outcome(node).is_some() { self.e2.e.stop(&mut ev); return; }
        self.search_tag += 1;
        self.e2.tag = self.search_tag;
        self.e2.node = Some(node);
        let moves: Vec<String> = self.game.path(node).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        self.e2.e.search(Job { tag: self.e2.tag, fen: self.game.start_fen.clone(), moves, go: self.s.live_go(), multipv: Some(2), searchmoves: vec![] }, &mut ev);
    }

    pub(super) fn engine2_tick(&mut self) {
        if !self.e2.e.running() && !self.e2.on { return; }
        for ev in self.e2.e.poll() {
            match ev {
                Event::Ready => { if self.e2.on { self.start_analysis2(); } }
                Event::Info { tag, lines } => {
                    if tag != self.e2.tag || self.e2.node != Some(self.game.current) { continue; }
                    let white = self.game.pos().turn == Side::W;
                    self.e2.lines = lines.iter().map(|l| l.as_ref().map(|x| engine::white_pov(x, white))).collect();
                }
                Event::Closed(Some(m)) => { if self.e2.on { self.show_toast(&format!("{}: {m}", t("Second engine")), true); } self.e2.on = false; self.e2.lines.clear(); }
                Event::Error(m) => { if self.e2.on { self.show_toast(&tv("Could not start the second engine: {message}", &[("message", &crate::i18n::t_err(&m))]), true); } self.e2.on = false; self.e2.lines.clear(); }
                Event::Closed(None) => { self.e2.on = false; }
                _ => {}
            }
        }
        if self.e2.on && self.e2.node != Some(self.game.current) && self.e2.e.state != engine::State::Starting { self.start_analysis2(); }
    }

    pub(super) fn engine2_arrow(&self) -> Option<AutoShape> {
        if !self.e2.on || !self.s.arrows || self.e2.node != Some(self.game.current) { return None; }
        let l = self.e2.lines.iter().flatten().next()?;
        let m = self.game.pos().move_from_uci(l.pv.first()?)?;
        Some(AutoShape { from: m.from, to: m.to, color: ArrowColor::Slate, width: 11.0, opacity: 0.7 })
    }

    /// The height that the panel of the second engine takes at most
    pub(super) fn engine2_height(&self) -> f32 {
        if self.engine2_entry().is_none() && !self.e2.on && self.engine_list().is_empty() { return 0.0; }
        if self.e2.on { 1.0 + 36.0 + 2.0 * 26.0 + 6.0 } else { 1.0 + 32.0 }
    }

    /// The panel under the lines of the main engine: a single row when it is off (switch, name, "off · Alt+F3"), its
    /// lines when it is on
    pub(super) fn engine2_panel(&mut self, kit: &mut Kit, inner: Rect, top: f32) -> f32 {
        if self.engine2_entry().is_none() && !self.e2.on && self.engine_list().is_empty() { return top; }
        let pal = *kit.pal;
        let p = kit.painter();
        let on = self.e2.on;
        let head_h = if on { 36.0 } else { 32.0 };
        gfx::hline(&p, inner.left(), inner.right(), top, pal.line_soft);
        let cy = top + 1.0 + head_h / 2.0;
        let sw = if on { Rect::from_min_size(Pos2::new(inner.left() + 14.0, cy - 9.0), Vec2::new(32.0, 18.0)) } else { Rect::from_min_size(Pos2::new(inner.left() + 14.0, cy - 7.5), Vec2::new(27.0, 15.0)) };
        let ctx = kit.ui.ctx().clone();
        if kit.switch(sw, "engine2-switch", on, &t("Second engine on/off (Alt+F3)")).clicked() { self.toggle_engine2(&ctx); }
        let name = if !self.e2.name.is_empty() { self.e2.name.clone() } else {
            let n = super::modes::short(&self.e2.e.name);
            if !n.is_empty() { n } else { self.engine2_entry().map(|e| e.name).filter(|n| !n.is_empty()).unwrap_or_else(|| t("Second engine")) }
        };
        let nr = gfx::text_vcenter(&p, sw.right() + 8.0, cy - 10.0, 20.0, &name, gfx::font(12.5, if on { 600 } else { 500 }), if on { pal.text } else { pal.muted });
        let top_line = self.e2.lines.iter().flatten().next().cloned();
        // score, depth and speed; "depth" is not translated
        let speed = |n: u64| if n >= 1_000_000 { format!("{} MN/s", crate::i18n::num(n as f64 / 1e6, 1)) } else { format!("{} kN/s", (n as f64 / 1000.0).round()) };
        let stats = if !on { t("off · Alt+F3") } else { match &top_line { Some(l) => [Some(engine::shown_score(l.cp, l.mate)), Some(tv("depth {n}", &[("n", &l.depth.unwrap_or(0).to_string())])), l.nps.filter(|&n| n > 0).map(speed)].into_iter().flatten().collect::<Vec<_>>().join(" · "), None => String::new() } };
        gfx::text_vcenter(&p, nr.right() + 8.0, cy - 10.0, 20.0, &stats, gfx::font(11.5, 400), pal.faint);
        let br = Rect::from_min_size(Pos2::new(inner.right() - 12.0 - 24.0, cy - 12.0), Vec2::splat(24.0));
        if kit.icon_button(br, "engine2-pick", "open", 14.0, pal.faint, 6.0, &t("Choose the second engine"), true).clicked() {
            self.e2.choose = Some(self.engine_jobs().get("second").cloned().unwrap_or_default());
        }
        let mut y = top + 1.0 + head_h;
        if on {
            let line_h = 26.0;
            let lines: Vec<Info> = if self.e2.node == Some(self.game.current) { self.e2.lines.iter().flatten().cloned().collect() } else { vec![] };
            if lines.is_empty() { gfx::text_in_line(&p, inner.left() + 14.0, y, line_h, &t("Calculating…"), gfx::font(13.0, 400), pal.muted); y += line_h; }
            let pos = *self.game.pos();
            let start_ply = (pos.fullmove as usize - 1) * 2 + if pos.turn == Side::B { 1 } else { 0 };
            // the same layout as the lines of the main engine
            for (idx, l) in lines.iter().take(2).enumerate() {
                let row = Rect::from_min_size(Pos2::new(inner.left() + 8.0, y), Vec2::new(inner.width() - 16.0, line_h));
                if kit.ui.rect_contains_pointer(row) { gfx::fill_rect(&p, row, 4.0, pal.panel2); }
                let sc = engine::shown_score(l.cp, l.mate);
                let sf = gfx::font(12.5, if idx == 0 { 600 } else { 500 });
                let w = gfx::text_width(&p, &sc, sf.clone());
                gfx::text_in_line(&p, row.left() + 6.0 + 44.0 - 2.0 - w, y + (line_h - 15.625) / 2.0, 15.625, &sc, sf, if idx == 0 { pal.text } else { pal.muted });
                let mut x = row.left() + 6.0 + 44.0 + 8.0;
                let maxx = row.right() - 4.0;
                let ell = gfx::text_width(&p, "…", gfx::font(13.0, 400));
                let mut pp = pos;
                let mut cut = false;
                for (i, u) in l.pv.iter().take(14).enumerate() {
                    let Some(m) = pp.move_from_uci(u) else { break };
                    let ply = start_ply + i;
                    let num = if ply % 2 == 0 { Some(format!("{}.", ply / 2 + 1)) } else if i == 0 { Some(format!("{}…", ply / 2 + 1)) } else { None };
                    if let Some(n) = num {
                        if i > 0 { x += 6.0; }
                        let nf = gfx::font(12.0, 400);
                        let nw = gfx::text_width(&p, &n, nf.clone());
                        if x + nw > maxx { cut = true; break; }
                        gfx::text_in_line(&p, x, y, line_h, &n, nf, pal.faint);
                        x += nw + 2.0;
                    }
                    let san = local_san(&pp.to_san(&m));
                    let f = gfx::font(13.0, 400);
                    let w = gfx::text_width(&p, &san, f.clone()) + 4.0;
                    let last = i + 1 >= l.pv.len().min(14);
                    if x + w + if last { 0.0 } else { ell } > maxx { cut = true; break; }
                    gfx::text_in_line(&p, x + 2.0, y, line_h, &san, f, pal.text);
                    x += w;
                    pp = pp.apply(&m);
                }
                if cut { gfx::text_in_line(&p, x, y, line_h, "…", gfx::font(13.0, 400), pal.muted); }
                y += line_h;
            }
            y += 6.0;
        }
        y
    }
}

impl RsApp {
    /// The dialog "Second engine": the engines of the list and None, "Add engine file…", Cancel, Use
    pub(super) fn engine2_choose_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut value) = self.e2.choose.clone() else { return };
        let pal = self.pal;
        let list = self.engine_list();
        let choices = crate::engines::choices(&list, true);
        let row_h = |e: &str| if list.iter().any(|x| x.id == e) { 8.0 + 19.6 + 2.0 + 16.7 + 8.0 + 2.0 } else { 8.0 + 19.6 + 8.0 + 2.0 };
        let hint = t("Engines are added and set up in Settings → Engines.");
        let p0 = ui.painter().clone();
        let bw = 600.0f32.min(full.width() - 40.0) - 42.0;
        let hg = gfx::galley_lines(&p0, &hint, gfx::font(12.0, 400), pal.faint, bw, 12.0 * 1.45);
        let list_h: f32 = choices.iter().map(|(id, _)| row_h(id)).sum::<f32>() + 6.0 * (choices.len() as f32 - 1.0);
        let body_h = list_h + 14.0 + hg.rows.len() as f32 * 12.0 * 1.45;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "engine2-choose", &t("Second engine"), 600.0, body_h, &[t("Add engine file…"), t("Cancel"), t("Use")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let mut y = body.top();
            for (id, label) in &choices {
                let h = row_h(id);
                let r = Rect::from_min_size(Pos2::new(body.left(), y), Vec2::new(body.width(), h));
                let resp = kit.hit(r, ("e2c", id.as_str()), true);
                let on = *id == value;
                let (bg, border) = if on { (pal.accent_soft, pal.accent_line) } else if resp.hovered() { (pal.panel2, pal.faint) } else { (pal.well, pal.line) };
                gfx::box_rect(&p, r, 6.0, bg, border);
                let nc = if on || resp.hovered() { pal.text } else { pal.muted };
                gfx::text_in_line(&p, r.left() + 12.0, r.top() + 9.0, 19.6, label, gfx::font(13.5, if on { 600 } else { 400 }), nc);
                if let Some(e) = list.iter().find(|x| x.id == *id) {
                    let path = gfx::ellipsize(&p, &e.path, &gfx::mono(11.5), r.width() - 24.0);
                    gfx::text_in_line(&p, r.left() + 12.0, r.top() + 9.0 + 19.6 + 2.0, 16.7, &path, gfx::mono(11.5), pal.muted);
                }
                if resp.clicked() { value = id.clone(); }
                y += h + 6.0;
            }
            gfx::paint_lines(&p, body.left(), y - 6.0 + 14.0, 12.0 * 1.45, 12.0, hg, pal.faint);
        }
        self.svg = svg;
        match clicked {
            Some(0) => {
                let d = rfd::FileDialog::new();
                let f = if cfg!(windows) { d.add_filter("Engine", &["exe"]).pick_file() } else { d.pick_file() };
                if let Some(pth) = f {
                    match crate::engines::add_engine(&list, &pth.to_string_lossy(), "") {
                        Ok((l, e)) => { let j = self.engine_jobs(); self.save_list(&l, &j); value = e.id; }
                        Err(m) => self.show_toast(&m, true),
                    }
                }
                self.e2.choose = Some(value);
            }
            Some(2) => {
                self.e2.choose = None;
                self.set_job("second", &value);
                self.engine2_quit();
                if self.engine2_entry().is_some() { if let Some(c) = self.ctx.clone() { self.toggle_engine2(&c); } }
            }
            _ if close || clicked == Some(1) => self.e2.choose = None,
            _ => self.e2.choose = Some(value),
        }
    }
}

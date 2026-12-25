// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Game tabs: up to 8 open games above the side panel. Ctrl+T opens a tab, Ctrl+W closes one (after a question when
//! the game has unsaved moves), Ctrl+Tab and Ctrl+Shift+Tab switch, and the middle mouse button closes. A game opened
//! from a database or a file gets a new tab when the game on the board has unsaved work. The other tabs are stored as
//! PGN in "rs.tabs", the active one in "rs.current". The move on the board is stored with each game.

use egui::{Pos2, Rect, Vec2};

use super::edit::UndoStep;
use super::RsApp;
use crate::chess::game::Game;
use crate::chess::pgn;
use crate::chess::position::START_FEN;
use crate::gfx;
use crate::i18n::{t, tv};
use crate::widgets::Kit;

pub const MAX_TABS: usize = 8;
/// The move on the board in the active tab, as the moves that lead to it ("e2e4 e7e5")
pub const PLACE_KEY: &str = "rs.current.at";

pub struct Tab { game: Option<Game>, db_cur: Option<(usize, u32)>, flipped: bool, undo: Vec<UndoStep>, clean: Option<String> }

impl Tab { fn new(flipped: bool) -> Tab { Tab { game: None, db_cur: None, flipped, undo: vec![], clean: None } } }

pub struct Tabs { list: Vec<Tab>, i: usize, pub ask_close: Option<usize> }
impl Default for Tabs { fn default() -> Self { Tabs { list: vec![Tab::new(false)], i: 0, ask_close: None } } }

/// The short name for a tab: the surname, or for an engine its name without the version ("Stockfish 17.1" is Stockfish)
fn surname(n: &str) -> String {
    let n = n.trim();
    if n.is_empty() || n == "?" { return String::new(); }
    if let Some((a, _)) = n.split_once(',') { return a.trim().to_string(); }
    let version = |w: &&str| w.starts_with(|c: char| c.is_ascii_digit()) || w.starts_with('(');
    n.split_whitespace().rfind(|w| !version(w)).unwrap_or(n).to_string()
}
fn is_empty(g: &Game) -> bool { g.node(g.root).children.is_empty() && g.start_fen == START_FEN }

fn place(g: &Game) -> String { g.path(g.current).iter().map(|&n| g.node(n).uci.as_str()).collect::<Vec<_>>().join(" ") }

/// Goes along the stored moves, also through variations, as far as the game has them.
pub fn go_to_place(g: &mut Game, at: Option<&str>) {
    let Some(at) = at else { return };
    let mut n = g.root;
    for u in at.split(' ') { match g.node(n).children.iter().find(|&&c| g.node(c).uci == u) { Some(&c) => n = c, None => break } }
    g.go_to(n);
}

pub fn tab_label(g: &Game) -> String {
    // games against the engine store the user as "You", see player_label
    let own_game = matches!(g.header("Event"), Some("rsBase game" | "Endgame practice"));
    let short = |k: &str| match g.header(k) { Some("You") if own_game => t("You"), v => surname(v.unwrap_or("")) };
    let (w, b) = (short("White"), short("Black"));
    if !w.is_empty() || !b.is_empty() { return format!("{} – {}", if w.is_empty() { "?" } else { &w }, if b.is_empty() { "?" } else { &b }); }
    if is_empty(g) { t("New game") } else if g.start_fen == START_FEN { t("Analysis") } else { t("Position") }
}

/// Spreads tabs of these widths over one row, or over two when one row would cut the names. Returns the tabs of each row
/// and the factor for their widths.
fn tab_rows(natural: &[f32], width: f32) -> Vec<(std::ops::Range<usize>, f32)> {
    let fit = |r: std::ops::Range<usize>| {
        let room = width - 4.0 * (r.len() as f32 - 1.0);
        (r.clone(), (room / natural[r].iter().sum::<f32>()).min(1.0))
    };
    let n = natural.len();
    let one = fit(0..n);
    if one.1 == 1.0 || n < 3 { return vec![one]; }
    // the split that cuts the names least; among equals the one with the fuller first row
    let mut best = vec![fit(0..1), fit(1..n)];
    for k in 2..n {
        let two = vec![fit(0..k), fit(k..n)];
        if two[0].1.min(two[1].1) >= best[0].1.min(best[1].1) { best = two; }
    }
    best
}

impl RsApp {
    pub(super) fn busy_reason(&self) -> Option<String> {
        if self.deep.is_some() { return Some(t("Deep Analysis is running; stop it first")); }
        if self.run.is_some() { return Some(t("A game analysis is running; stop it first")); }
        if matches!(self.md.mode, super::modes::Mode::Match(_)) { return Some(t("An engine match is running; stop it first")); }
        if matches!(&self.md.mode, super::modes::Mode::Play(p) if !p.over) { return Some(t("Finish or stop the game first")); }
        if self.md.playout.is_some() { return Some(t("Playing out is running; stop it first")); }
        None
    }

    fn game_of(&self, k: usize) -> &Game { if k == self.tabs.i { &self.game } else { self.tabs.list[k].game.as_ref().unwrap_or(&self.game) } }

    fn reusable(&self) -> bool {
        is_empty(&self.game) || self.tabs.list[self.tabs.i].clean.as_deref() == Some(pgn::write_pgn(&self.game, true, true).as_str())
    }
    /// The tab whose game is exactly this text
    pub(super) fn tab_with(&self, pgn: &str) -> Option<usize> { (0..self.tabs.list.len()).find(|&k| pgn::write_pgn(self.game_of(k), true, true) == pgn) }
    pub(super) fn tabs_index(&self) -> usize { self.tabs.i }
    #[cfg(test)]
    pub(super) fn tabs_count(&self) -> usize { self.tabs.list.len() }
    pub(super) fn mark_clean(&mut self) { let s = pgn::write_pgn(&self.game, true, true); self.mark_clean_as(s); }
    /// `text` is the game as it was saved
    pub(super) fn mark_clean_as(&mut self, text: String) { let i = self.tabs.i; self.tabs.list[i].clean = Some(text); self.save_tabs(); }

    /// The numbers of the database games are no longer valid, so no open game may be written back by its number.
    pub(super) fn unlink_games(&mut self) {
        self.db.cur = None;
        for tb in &mut self.tabs.list { tb.db_cur = None; }
        for u in self.ed.undo.iter_mut().chain(&mut self.ed.redo).chain(self.tabs.list.iter_mut().flat_map(|tb| &mut tb.undo)) { u.db_cur = None; }
        if let Some(s) = &mut self.md.saved { s.db_cur = None; }
        if let super::modes::Mode::Quiz(q) = &mut self.md.mode { q.db_cur = None; }
    }

    /// Called before another game replaces the one on the board. Opens a new tab if that game has work in it.
    pub(super) fn tab_for_open(&mut self) -> bool {
        // a running game or analysis would be lost when another game takes its place
        if let Some(w) = self.busy_reason() { self.show_toast(&w, false); return false; }
        self.end_exercise();
        if self.reusable() { return true; }
        if self.tabs.list.len() >= MAX_TABS { self.show_toast(&tv("{MAX_TABS} games are open; close one (Ctrl+W) or open the game in this tab after saving it", &[("MAX_TABS", &MAX_TABS.to_string())]), false); return false; }
        self.store_tab();
        let mut tb = Tab::new(self.flipped);
        tb.game = None;
        self.tabs.list.push(tb);
        let i = self.tabs.i;
        // The game that is being replaced stays in its own tab. store_tab leaves the tab's game empty, because the
        // active game is in self.game, and the caller is about to load the new game there.
        self.tabs.list[i].game = Some(self.game.clone());
        self.tabs.list[i].undo = std::mem::take(&mut self.ed.undo);
        self.tabs.i = self.tabs.list.len() - 1;
        self.db.cur = None;
        self.save_tabs(); // a crash must not lose the game that has just left the board
        true
    }

    fn store_tab(&mut self) {
        let i = self.tabs.i;
        let t = &mut self.tabs.list[i];
        t.game = None; // the active game is in self.game
        t.db_cur = self.db.cur;
        t.flipped = self.flipped;
    }

    fn show_tab(&mut self, k: usize) {
        let prev = self.tabs.i;
        let mut nt = std::mem::replace(&mut self.tabs.list[k], Tab::new(false));
        let old_game = std::mem::replace(&mut self.game, nt.game.take().unwrap_or_default());
        self.tabs.list[prev].game = Some(old_game);
        self.tabs.list[prev].undo = std::mem::replace(&mut self.ed.undo, std::mem::take(&mut nt.undo));
        self.db.cur = nt.db_cur;
        self.flipped = nt.flipped;
        self.tabs.list[k] = nt;
        self.tabs.i = k;
        self.after_game_swap();
        self.save_tabs();
    }

    fn after_game_swap(&mut self) {
        self.abort_run();
        self.rev = Default::default();
        self.blunders.clear();
        self.report = None;
        self.cm.reset();
        self.board.cancel_anim();
        self.forget_searches();
        self.last_sound_node = None;
        self.bc = None;
        self.open_lines.clear();
        self.changed(true);
    }

    pub(super) fn switch_tab(&mut self, k: usize) {
        if k == self.tabs.i || k >= self.tabs.list.len() { return; }
        if let Some(w) = self.busy_reason() { self.show_toast(&w, false); return; }
        self.end_exercise();
        self.store_tab();
        self.show_tab(k);
        self.view = super::View::Analysis;
    }

    /// Training, replay training and questions have a board of their own. They end before the tabs change, and the
    /// game of the tab comes back to the board.
    pub(super) fn end_exercise(&mut self) { if matches!(self.md.mode, super::modes::Mode::Train(_) | super::modes::Mode::Replay(_) | super::modes::Mode::Quiz(_)) { self.open_analysis(); } }

    pub(super) fn cycle_tab(&mut self, d: i64) {
        let n = self.tabs.list.len() as i64;
        if n < 2 { return; }
        self.switch_tab(((self.tabs.i as i64 + d + n) % n) as usize);
    }

    pub(super) fn new_tab(&mut self) -> bool {
        if let Some(w) = self.busy_reason() { self.show_toast(&w, false); return false; }
        if self.tabs.list.len() >= MAX_TABS { self.show_toast(&tv("{MAX_TABS} games are open; close one (Ctrl+W) to open another", &[("MAX_TABS", &MAX_TABS.to_string())]), false); return false; }
        self.end_exercise();
        self.store_tab();
        let mut tb = Tab::new(self.flipped);
        tb.game = Some(Game::default());
        self.tabs.list.push(tb);
        let k = self.tabs.list.len() - 1;
        self.show_tab(k);
        self.view = super::View::Analysis;
        true
    }

    /// Scratch board: opens the position on the board in a new tab with its own engine lines. The game from which it
    /// comes stays as it is.
    pub(super) fn open_scratch(&mut self) {
        let pos = *self.game.pos();
        let flipped = self.flipped;
        let Ok(mut g) = Game::new(&pos.to_fen(), pos.chess960) else { return };
        g.set_header("Event", &t("Scratch board"));
        if !self.new_tab() { return; }
        self.flipped = flipped;
        self.set_mode_game(g);
    }

    pub(super) fn close_tab(&mut self, k: usize, asked: bool) {
        if k >= self.tabs.list.len() { return; }
        if self.tabs.list.len() < 2 { self.show_toast(&t("This is the only open game"), false); return; }
        if k == self.tabs.i { if let Some(w) = self.busy_reason() { self.show_toast(&w, false); return; } self.end_exercise(); }
        let clean = { let g = self.game_of(k); is_empty(g) || self.tabs.list[k].clean.as_deref() == Some(pgn::write_pgn(g, true, true).as_str()) };
        if !clean && !asked { self.tabs.ask_close = Some(k); return; }
        if k == self.tabs.i {
            self.store_tab();
            let next = if k == self.tabs.list.len() - 1 { k - 1 } else { k + 1 };
            self.show_tab(next);
            self.tabs.list.remove(k);
            self.tabs.i = if next > k { next - 1 } else { next };
        } else {
            self.tabs.list.remove(k);
            if k < self.tabs.i { self.tabs.i -= 1; }
        }
        self.save_tabs();
    }

    pub(super) fn save_place(&mut self) { let at = place(self.md.own_game().unwrap_or(&self.game)); self.store.set(PLACE_KEY, &at); }

    pub(super) fn save_tabs(&mut self) {
        let pgns: Vec<serde_json::Value> = (0..self.tabs.list.len()).map(|k| if k == self.tabs.i { serde_json::Value::Null } else { serde_json::Value::String(pgn::write_pgn(self.game_of(k), true, true)) }).collect();
        let clean: Vec<&Option<String>> = self.tabs.list.iter().map(|tb| &tb.clean).collect();
        let at: Vec<String> = (0..self.tabs.list.len()).map(|k| if k == self.tabs.i { String::new() } else { place(self.game_of(k)) }).collect();
        self.store.set("rs.tabs", &serde_json::json!({ "i": self.tabs.i, "pgns": pgns, "clean": clean, "at": at }).to_string());
        self.save_place();
    }

    pub(super) fn restore_tabs(&mut self) {
        let Some(v) = self.store.get("rs.tabs").and_then(|s| serde_json::from_str::<serde_json::Value>(s).ok()) else { return };
        let Some(arr) = v.get("pgns").and_then(|a| a.as_array()) else { return };
        let mut list = vec![];
        let mut active = 0;
        for (k, p) in arr.iter().take(MAX_TABS).enumerate() {
            let mut tb = Tab::new(false);
            // the text the game was read from or saved as, so that a game without new moves is still known as saved
            tb.clean = v["clean"][k].as_str().map(str::to_string);
            match p {
                serde_json::Value::Null => { active = list.len(); list.push(tb); }
                serde_json::Value::String(s) => if let Ok(mut g) = pgn::parse_game(s) { g.to_end(); go_to_place(&mut g, v["at"][k].as_str()); tb.game = Some(g); list.push(tb); },
                _ => {}
            }
        }
        if !list.iter().any(|tb| tb.game.is_none()) { return; }
        self.tabs.list = list;
        self.tabs.i = active;
    }

    /// After a backup was restored: the games of the backup take the place of the open ones. A backup without a game
    /// leaves the board as it is.
    pub(super) fn reload_tabs(&mut self) {
        let Some(mut g) = self.store.get("rs.current").and_then(|x| pgn::parse_game(x).ok()) else { self.save_tabs(); return };
        go_to_place(&mut g, self.store.get(PLACE_KEY));
        self.tabs = Tabs::default();
        self.ed.undo.clear();
        self.db.cur = None;
        self.flipped = false;
        self.game = g;
        self.restore_tabs();
        self.after_game_swap();
        self.save_tabs();
    }

    /// The tabs above the head of the side panel, shown only when there are two or more. Returns the height.
    pub(super) fn tab_strip(&mut self, ui: &mut egui::Ui, inner: Rect) -> f32 {
        if self.tabs.list.len() < 2 { return 0.0; }
        let pal = self.pal;
        let p = ui.painter().clone().with_clip_rect(inner);
        let labels: Vec<(String, String)> = (0..self.tabs.list.len()).map(|k| { let g = self.game_of(k); (tab_label(g), g.header("Event").unwrap_or("").to_string()) }).collect();
        let add_w = 24.0;
        let width = inner.width() - 24.0 - add_w - 4.0;
        let f = |on: bool| gfx::font(12.0, if on { 600 } else { 400 });
        let natural: Vec<f32> = labels.iter().enumerate().map(|(k, l)| (10.0 + gfx::text_width(&p, &l.0, f(k == self.tabs.i)) + 3.0 + 18.0 + 5.0 + 2.0).min(180.0)).collect();
        let rows = tab_rows(&natural, width);
        let h = 8.0 + 32.0 * rows.len() as f32 + 2.0;
        let (mut x, mut y) = (inner.left() + 12.0, inner.top() + 8.0);
        let mut kit = Kit { ui, pal: &pal, svg: &mut self.svg };
        let mut act: Option<(usize, bool)> = None;
        let mut add = false;
        for (k, (label, ev)) in labels.iter().enumerate() {
            let on = k == self.tabs.i;
            let row = rows.iter().position(|r| r.0.contains(&k)).unwrap_or(0);
            if row > 0 && rows[row].0.start == k { x = inner.left() + 12.0; y += 32.0; }
            let w = natural[k] * rows[row].1;
            let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(w, 28.0));
            let resp = kit.hit(r, ("gtab", k), true);
            let tip = if !ev.is_empty() && ev != "?" { format!("{label} · {ev}") } else { label.clone() };
            if on { if pal.dark { gfx::fill_rect(&p, r, 6.0, pal.panel2); } else { gfx::box_rect(&p, r, 6.0, pal.bg, pal.line_soft); } }
            else if resp.hovered() { gfx::fill_rect(&p, r, 6.0, pal.panel2); }
            // a cut name gets the room of the close button until the pointer is there
            let close = on || rows[row].1 == 1.0 || kit.ui.rect_contains_pointer(r);
            let s = gfx::ellipsize(&p, label, &f(on), w - 10.0 - if close { 28.0 } else { 6.0 });
            gfx::text_in_line(&p, r.left() + 10.0, r.top(), 28.0, &s, f(on), if on || resp.hovered() { pal.text } else { pal.muted });
            let xr = Rect::from_min_size(Pos2::new(r.right() - 5.0 - 1.0 - 18.0, r.top() + 5.0), Vec2::splat(18.0));
            let xresp = kit.hit(xr, ("gtab-x", k), true).on_hover_text(t("Close (Ctrl+W)"));
            if xresp.hovered() { gfx::fill_rect(&p, xr, 4.0, pal.panel3); }
            if close { kit.icon("close", xr.center(), 12.0, if xresp.hovered() { pal.text } else { pal.faint }); }
            if xresp.clicked() { act = Some((k, true)); }
            else if resp.middle_clicked() { act = Some((k, true)); }
            else if resp.on_hover_text(tip).clicked() { act = Some((k, false)); }
            x += w + 4.0;
        }
        let ar = Rect::from_min_size(Pos2::new(x, y + 2.0), Vec2::splat(24.0));
        if kit.icon_button(ar, "gtab-add", "plus", 14.0, pal.muted, 6.0, &t("New game tab (Ctrl+T)"), true).clicked() { add = true; }
        match act { Some((k, true)) => self.close_tab(k, false), Some((k, false)) => self.switch_tab(k), None => {} }
        if add { self.new_tab(); }
        h
    }

    pub(super) fn close_tab_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(k) = self.tabs.ask_close else { return };
        if k >= self.tabs.list.len() { self.tabs.ask_close = None; return; }
        let pal = self.pal;
        let text = tv("“{tabLabel}” has moves or analysis that are not saved in a database or a file.", &[("tabLabel", &tab_label(self.game_of(k)))]);
        let lh = 13.5 * 1.45;
        let g = gfx::galley_lines(&ui.painter().clone(), &text, gfx::font(13.5, 400), pal.text, 460.0 - 44.0, lh);
        let h = g.rows.len() as f32 * lh;
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "close-tab", &t("Close this game?"), 460.0, h, &[t("Cancel"), t("Close")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let g = gfx::galley_lines(&p, &text, gfx::font(13.5, 400), pal.text, body.width(), lh);
        gfx::paint_lines(&p, body.left(), body.top(), lh, 13.5, g, pal.text);
        if clicked == Some(1) { self.tabs.ask_close = None; self.close_tab(k, true); }
        else if close || clicked.is_some() { self.tabs.ask_close = None; }
    }
}

#[cfg(test)]
pub(super) mod tests {
    use super::{surname, tab_rows};
    use crate::app::RsApp;
    use crate::chess::position::START_FEN;

    #[test]
    fn many_tabs_take_two_rows_and_stay_inside() {
        assert_eq!(tab_rows(&[100.0, 120.0, 90.0], 370.0), vec![(0..3, 1.0)]);
        // 8 tabs at the least width of the panel
        for (n, w) in [(4, 120.0), (5, 100.0), (8, 140.0), (8, 180.0)] {
            let widths = vec![w; n];
            let rows = tab_rows(&widths, 370.0);
            assert_eq!(rows.len(), 2);
            assert_eq!((rows[0].0.start, rows[0].0.end, rows[1].0.end), (0, rows[1].0.start, n));
            for (r, k) in rows {
                assert!(w * k * r.len() as f32 + 4.0 * (r.len() as f32 - 1.0) <= 370.1, "{n} tabs: too wide");
                assert!(w * k > 80.0, "{n} tabs: no room for a name");
            }
        }
    }

    /// The data folder of a test; it goes at the end of the test
    pub struct Home(std::path::PathBuf, #[allow(dead_code)] std::sync::MutexGuard<'static, ()>);
    impl Drop for Home { fn drop(&mut self) { let _ = std::fs::remove_dir_all(&self.0); } }
    impl std::ops::Deref for Home { type Target = std::path::PathBuf; fn deref(&self) -> &Self::Target { &self.0 } }

    /// The app without a window, with an empty data folder
    /// The tests that use it run one after another: the folder comes from the environment, which they share.
    pub fn app() -> (RsApp, Home) {
        static ONE: std::sync::Mutex<()> = std::sync::Mutex::new(());
        let one = ONE.lock().unwrap_or_else(|e| e.into_inner());
        let dir = std::env::temp_dir().join(format!("rsbase-tabs-test-{}", std::process::id()));
        for k in ["APPDATA", "XDG_DATA_HOME", "HOME"] { std::env::set_var(k, &dir); }
        // The test before removed its folder, perhaps with changes still to be saved. They can only be written, and so be
        // gone, when the folder is there; otherwise they would turn up in the store of this test.
        std::fs::create_dir_all(crate::settings::data_dir()).unwrap();
        crate::settings::Store::flush();
        let _ = std::fs::remove_dir_all(&dir);
        assert_eq!(crate::settings::Store::load().keys(), Vec::<String>::new());
        (RsApp::new(&eframe::CreationContext::_new_kittest(Default::default())), Home(dir, one))
    }

    /// Draws one frame and returns the texts on it
    pub fn draw(events: Vec<egui::Event>, size: (f32, f32), f: impl FnMut(&mut egui::Ui)) -> Vec<String> {
        let ctx = egui::Context::default();
        crate::gfx::install_fonts(&ctx);
        let rect = egui::Rect::from_min_size(Default::default(), size.into());
        let mut out = ctx.run_ui(egui::RawInput { events, screen_rect: Some(rect), ..Default::default() }, f);
        out.textures_delta.clear();
        out.shapes.iter().filter_map(|s| if let egui::Shape::Text(t) = &s.shape { Some(t.galley.text().into()) } else { None }).collect()
    }

    fn play(a: &mut RsApp, san: &str) { let at = a.game.current; let n = a.game.play_san(san, at).unwrap(); a.game.go_to(n); a.changed(true); }

    /// Lines that an engine still sends for the game before are not taken for a node of the new one, which may be
    /// shorter (a crash) or have another position there.
    #[cfg(unix)]
    #[test]
    fn late_engine_lines_belong_to_the_game_before() {
        use std::os::unix::fs::PermissionsExt;
        let (mut a, dir) = app();
        let file = dir.join("engine.sh");
        std::fs::write(&file, "#!/bin/sh\nwhile read x; do case \"$x\" in uci) echo uciok;; isready) echo readyok;; go*) echo 'info depth 9 multipv 1 score cp 77 pv d2d4';; quit) exit;; esac; done\n").unwrap();
        std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o755)).unwrap();
        for next in ["[Event \"x\"]\n\n*", "1. d4 d5 2. c4 e6 3. Nc3 *"] {
            a.load_pgn_text("1. e4 e5 2. Nf3 Nc6 *");
            a.game.to_end();
            a.engine.start(&file.to_string_lossy(), vec![], || {}).unwrap();
            a.engine_on = true;
            let node = a.game.current;
            let since = std::time::Instant::now();
            while a.search_node != Some(node) && since.elapsed().as_secs() < 10 { a.poll_engine(); std::thread::sleep(std::time::Duration::from_millis(5)); }
            assert_eq!(a.search_node, Some(node));
            std::thread::sleep(std::time::Duration::from_millis(300));
            a.engine_on = false;
            let arrow = crate::board::AutoShape { from: 1, to: 2, color: crate::board::ArrowColor::Red, width: 1.0, opacity: 1.0 };
            a.cb.threat = Some((a.game.root, arrow));
            assert!(a.load_pgn_text(next));
            assert!(a.cb.threat.is_none(), "the threat of the game before");
            a.game.to_end();
            a.poll_engine();
            assert!(a.cm.engine.is_empty() && a.lines.is_empty(), "{next}");
            a.engine.quit();
        }
    }

    /// rsengine still writes about a move of one game when another one comes to the board, or when Ctrl+Z takes the moves
    /// back: the text must not go to a move of the new game, nor to a move that is gone (a crash).
    #[cfg(unix)]
    #[test]
    fn a_late_text_belongs_to_the_game_before() {
        use std::os::unix::fs::PermissionsExt;
        let (mut a, dir) = app();
        let file = dir.join("engine.sh");
        std::fs::write(&file, "#!/bin/sh\nn=0\nwhile read x; do case \"$x\" in uci) echo uciok;; isready) echo readyok;; explain*) n=$((n+1)); sleep 0.2; echo \"explanation $n.\";; quit) exit;; esac; done\n").unwrap();
        std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o755)).unwrap();
        a.engine.start(&file.to_string_lossy(), vec![], || {}).unwrap();
        let wait = |a: &mut RsApp, done: &dyn Fn(&RsApp) -> bool| {
            let since = std::time::Instant::now();
            while !done(a) && since.elapsed().as_secs() < 10 { a.poll_engine(); std::thread::sleep(std::time::Duration::from_millis(5)); }
            assert!(done(a), "{:?} {:?}", a.engine.state, a.engine.log);
        };
        wait(&mut a, &|a| a.engine.state == crate::engine::State::Idle);
        a.load_pgn_text("1. e4 e5 *");
        a.comment_moves_for_test();
        assert!(a.load_pgn_text("1. d4 d5 *"));
        a.comment_moves_for_test();
        wait(&mut a, &|a| !a.comments_running());
        let said: Vec<String> = a.game.mainline().iter().map(|&n| a.game.node(n).comment.clone()).collect();
        assert_eq!(said, ["2.", "3."], "text 1 was about 1. e4");
        a.game.to_end();
        play(&mut a, "c4");
        a.snapshot();
        play(&mut a, "e6");
        a.comment_moves_for_test();
        assert!(a.comments_running());
        a.undo();
        for _ in 0..80 { a.poll_engine(); std::thread::sleep(std::time::Duration::from_millis(5)); }
        assert!(!a.comments_running());
        a.engine.quit();
    }

    /// A change of a setting restarts rsengine, also while it writes. The questions that it had not answered were never
    /// asked again: no comments for the rest of the game, and an annotated PGN stayed at its place.
    #[cfg(unix)]
    #[test]
    fn a_restarted_engine_is_asked_again() {
        use std::os::unix::fs::PermissionsExt;
        let (mut a, dir) = app();
        let engine = |name: &str, answer: &str| {
            let file = dir.join(name);
            std::fs::write(&file, format!("#!/bin/sh\nwhile read x; do case \"$x\" in uci) echo uciok;; isready) echo readyok;; explain*|describe*|complexity*|go*) {answer};; quit) exit;; esac; done\n")).unwrap();
            std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o755)).unwrap();
            file.to_string_lossy().to_string()
        };
        let (silent, good) = (engine("silent.sh", ":"), engine("good.sh", "echo \"explanation ok\"; echo \"info depth 9 score cp 12 pv a2a3\"; echo \"bestmove a2a3\""));
        let wait = |a: &mut RsApp, done: &dyn Fn(&RsApp) -> bool| {
            let since = std::time::Instant::now();
            while !done(a) && since.elapsed().as_secs() < 10 { a.poll_engine(); a.comment_tick(); a.mq_tick(); std::thread::sleep(std::time::Duration::from_millis(5)); }
            assert!(done(a), "{:?} {:?}", a.engine.state, a.engine.log);
        };
        a.engine.start(&silent, vec![], || {}).unwrap();
        wait(&mut a, &|a| a.engine.state == crate::engine::State::Idle);
        a.load_pgn_text("1. e4 e5 *");
        a.cx_request();
        a.comment_moves_for_test();
        a.engine.quit();
        a.engine.start(&good, vec![], || {}).unwrap();
        wait(&mut a, &|a| !a.comments_running());
        assert!(a.game.mainline().iter().all(|&n| !a.game.node(n).comment.is_empty()));
        assert!(a.cx.waiting.is_none());
        // the same for searches: the analysis of a game, and the check of a move in a training
        for replay in [false, true] {
            a.engine.quit();
            a.engine.start(&silent, vec![], || {}).unwrap();
            wait(&mut a, &|a| a.engine.state == crate::engine::State::Idle);
            a.load_pgn_text("1. e4 e5 2. Nf3 *");
            let ctx = egui::Context::default();
            let tag = if replay { a.mq_search(&ctx, crate::chess::position::START_FEN, vec![], crate::engine::Go::Limits(vec![("movetime", 50)]), 1, vec![]) } else { a.start_run(&ctx, 50, false, ""); 0 };
            wait(&mut a, &|a| a.engine.state == crate::engine::State::Searching);
            a.engine.quit();
            a.engine.start(&good, vec![], || {}).unwrap();
            wait(&mut a, &|a| if replay { a.mq_done(tag) } else { a.game.mainline().iter().all(|n| a.cm.engine.contains_key(n)) && a.cm.engine.contains_key(&a.game.root) });
            if replay { assert!(a.mq_take(tag).flatten().is_some(), "the search has no result"); } else { a.abort_run(); }
        }
        // New threads or hash end the search that is running. Its half result does not count, and it is done again.
        let half = engine("half.sh", "case \"$x\" in go*) ;; *) continue;; esac; if [ -z \"$n\" ]; then n=1; echo \"info depth 1 score cp 900 pv a2a3\"; else echo \"info depth 9 score cp 12 pv a2a3\"; echo \"bestmove a2a3\"; fi;; stop) echo \"bestmove a2a3\"");
        for replay in [false, true] {
            a.engine.quit();
            a.engine.start(&half, vec![], || {}).unwrap();
            wait(&mut a, &|a| a.engine.state == crate::engine::State::Idle);
            a.load_pgn_text("1. e4 e5 2. Nf3 *");
            let ctx = egui::Context::default();
            let tag = if replay { a.mq_search(&ctx, crate::chess::position::START_FEN, vec![], crate::engine::Go::Limits(vec![("movetime", 50)]), 1, vec![]) } else { a.start_run(&ctx, 50, false, ""); 0 };
            wait(&mut a, &|a| a.engine.state == crate::engine::State::Searching);
            a.set_engine_number("hash", 32);
            wait(&mut a, &|a| if replay { a.mq_done(tag) } else { a.game.mainline().iter().all(|n| a.cm.engine.contains_key(n)) && a.cm.engine.contains_key(&a.game.root) });
            if replay { assert_eq!(a.mq_take(tag).flatten().unwrap()[0].as_ref().unwrap().depth, Some(9)); }
            else { assert!(a.cm.engine.values().all(|e| e.depth == 9), "a half search counts"); a.abort_run(); }
        }
        a.engine.quit();
    }

    /// The marks of a move go when it is taken back: the next move gets its number.
    #[test]
    fn a_new_move_has_no_marks_of_the_one_that_was_taken_back() {
        let (mut a, _dir) = app();
        a.reset_board();
        a.snapshot();
        play(&mut a, "e4");
        let n = a.game.current;
        a.gm_book.insert(n);
        a.rev.great.insert(n);
        a.rev.theory.insert(n, "x".into());
        a.cb.threat = Some((n, crate::board::AutoShape { from: 1, to: 2, color: crate::board::ArrowColor::Red, width: 1.0, opacity: 1.0 }));
        a.undo();
        play(&mut a, "h4");
        assert_eq!(a.game.current, n);
        assert!(!a.gm_book.contains(&n) && !a.rev.great.contains(&n) && a.rev.theory.is_empty() && a.cb.threat.is_none());
        // a game without names, then another one
        a.gm_book.insert(n);
        a.load_pgn_text("1. a3 *");
        assert!(!a.gm_book.contains(&n));
    }

    /// A file that cannot be read, or that holds no game, leaves the board and the list of databases as they are and
    /// says why.
    #[test]
    fn a_file_without_a_game_changes_nothing() {
        let (mut a, dir) = app();
        while a.tabs.list.len() > 1 { a.close_tab(0, true); }
        a.reset_board();
        assert!(a.load_pgn_text("[White \"A\"]\n\n1. e4 e5 *"));
        a.mark_clean();
        let files = dir.join("files");
        std::fs::create_dir_all(files.join("folder.pgn")).unwrap();
        std::fs::write(files.join("empty.pgn"), "").unwrap();
        std::fs::write(files.join("text.pgn"), "Dear diary,\ntoday I bought 3 apples.\n").unwrap();
        let ctx = egui::Context::default();
        for (name, part) in [("empty.pgn", "No games"), ("text.pgn", "No games"), ("folder.pgn", "folder"), ("missing.pgn", "not there")] {
            a.toast = None;
            a.open_path(&ctx, &files.join(name));
            assert!(a.toast.as_ref().is_some_and(|x| x.2 && x.0.contains(part)), "{name}: {:?}", a.toast.as_ref().map(|x| &x.0));
            assert_eq!((a.game.mainline().len(), a.tabs.list.len()), (2, 1), "{name}");
        }
        a.toast = None;
        a.db_add_library("/a drive that is away/games.pgn");
        a.db_open(&ctx, "/a drive that is away/games.pgn", "user");
        assert!(a.toast.as_ref().is_some_and(|x| x.0.contains("not there")));
        assert!(a.library_files().iter().any(|x| x == "/a drive that is away/games.pgn"));
        std::fs::remove_dir_all(&files).unwrap();
    }

    /// Another game takes the board neither from a running game against the engine nor from unsaved work.
    #[cfg(unix)]
    #[test]
    fn a_running_game_is_not_replaced() {
        let (mut a, _dir) = app();
        while a.tabs.list.len() > 1 { a.close_tab(0, true); }
        a.reset_board();
        assert!(a.load_pgn_text("[White \"A\"]\n\n1. e4 e5 *"));
        a.s.engine_path = "/bin/cat".into(); // stands in for an engine that never answers
        let ctx = egui::Context::default();
        a.start_play(&ctx, crate::chess::position::Color::W, 60000.0, 0.0, 0, 0, (START_FEN.into(), vec![]), false, crate::engines::BUILTIN, None);
        assert_eq!((a.tabs.list.len(), a.game.mainline().len()), (2, 0));
        play(&mut a, "d4");
        assert!(!a.open_pgn_text("1. c4 *", "") && !a.open_new_game(START_FEN));
        assert!(matches!(a.md.mode, super::super::modes::Mode::Play(_)));
        assert_eq!((a.game.mainline().len(), a.tabs.list.len()), (1, 2));
        a.quit_mode_engines();
        a.md.mode = Default::default();
        a.switch_tab(0);
        assert_eq!(a.game.header("White"), Some("A"));
    }

    /// A game written back with Ctrl+R has to land on the game it came from.
    #[test]
    fn a_game_keeps_its_own_place_in_the_database() {
        let (mut a, _dir) = app();
        assert!(a.load_pgn_text("[White \"A\"]\n\n1. e4 *"));
        a.db.cur = Some((0, 7));
        a.mark_clean();
        a.game.to_end();
        play(&mut a, "e5");
        // a second game: the first one has a new move, so it moves to a tab of its own, and at once into the store
        assert!(a.tab_for_open() && a.load_pgn_text("[White \"B\"]\n\n1. d4 *"));
        a.db.cur = Some((1, 8));
        a.mark_clean();
        assert!(a.store.get("rs.tabs").unwrap().contains("1. e4 e5"));
        a.switch_tab(0);
        assert_eq!((a.game.header("White"), a.db.cur), (Some("A"), Some((0, 7))));
        a.switch_tab(1);
        assert_eq!((a.game.header("White"), a.db.cur), (Some("B"), Some((1, 8))));

        // a pasted game belongs to no database, and Ctrl+Z does not bring back a game that was not kept
        a.game.to_end();
        play(&mut a, "d5");
        a.snapshot();
        a.mark_clean();
        assert!(a.open_pgn_text("1. c4 *", ""));
        assert_eq!((a.tabs.list.len(), a.db.cur, a.ed.undo.len()), (2, None, 0));

        // the reset button keeps the game as a step, with its place
        a.db.cur = Some((3, 9));
        a.reset_board();
        assert_eq!(a.db.cur, None);
        a.undo();
        assert_eq!((a.game.mainline().len(), a.db.cur), (1, Some((3, 9))));

        // a new game does not replace unsaved work
        assert!(a.open_new_game(START_FEN));
        assert_eq!((a.tabs.list.len(), a.game.mainline().len()), (3, 0));

        // Chess960: unsaved moves keep their tab, and the new game belongs to no database
        play(&mut a, "g3");
        a.db.cur = Some((5, 11));
        a.new_chess960(100);
        assert_eq!((a.tabs.list.len(), a.db.cur), (4, None));
        a.close_tab(3, true);
        a.switch_tab(2);
        a.reset_board();

        // other games in the database: no open game may be written back by its old number
        play(&mut a, "Nf3");
        a.db.cur = Some((4, 10));
        a.reset_board();
        a.unlink_games();
        a.undo();
        assert_eq!((a.game.mainline().len(), a.db.cur), (1, None));
        a.switch_tab(0);
        assert_eq!(a.db.cur, None);
    }

    /// Opening the same file again after a restart must not add a second tab with the same game.
    #[test]
    fn a_saved_game_is_still_saved_after_a_restart() {
        let (mut a, _dir) = app();
        while a.tabs.list.len() > 1 { a.close_tab(0, true); }
        let text = "[White \"A\"]\n[Black \"B\"]\n\n1. e4 {good} (1. d4 d5) 1... e5 2. Nf3 *";
        let restart = |a: &mut RsApp| {
            a.changed(true);
            a.game = crate::chess::pgn::parse_game(a.store.get("rs.current").unwrap()).unwrap();
            a.tabs = super::Tabs::default();
            a.restore_tabs();
        };
        a.reset_board();
        assert!(a.open_pgn_text(text, ""));
        a.mark_clean();
        restart(&mut a);
        assert!(a.open_pgn_text(text, ""));
        a.mark_clean();
        assert_eq!(a.tabs.list.len(), 1);
        // with a new move it is unsaved work and keeps its tab
        a.game.to_end();
        play(&mut a, "Nc6");
        restart(&mut a);
        assert!(a.open_pgn_text(text, ""));
        assert_eq!(a.tabs.list.len(), 2);
    }

    /// Every open game comes back at the move that was on the board, also in a variation.
    #[test]
    fn a_restart_keeps_the_move_on_the_board() {
        let (mut a, _dir) = app();
        while a.tabs.list.len() > 1 { a.close_tab(0, true); }
        assert!(a.load_pgn_text("[White \"A\"]\n\n1. e4 e5 (1... c5 2. Nf3 d6) 2. Nf3 *"));
        let first = a.game.node(a.game.root).children[0];
        let c5 = a.game.node(first).children[1];
        a.game.go_to(a.game.node(c5).children[0]);
        assert!(a.new_tab() && a.load_pgn_text("[White \"B\"]\n\n1. d4 d5 2. c4 *"));
        a.game.to_end();
        a.game.back();
        let restart = |a: &mut RsApp| { a.save_tabs(); crate::settings::Store::flush(); *a = RsApp::new(&eframe::CreationContext::_new_kittest(Default::default())); };
        let on = |a: &RsApp| (a.game.header("White").unwrap().to_string(), a.game.path(a.game.current).iter().map(|&n| a.game.node(n).san.clone()).collect::<Vec<_>>().join(" "));
        restart(&mut a);
        assert_eq!(on(&a), ("B".into(), "d4 d5".into()));
        a.switch_tab(0);
        assert_eq!(on(&a), ("A".into(), "e4 c5 Nf3".into()));
        // the start position is a place too
        a.game.go_to(a.game.root);
        restart(&mut a);
        assert_eq!(on(&a), ("A".into(), "".into()));
        // a place that the game does not have ends at the last move they share
        super::go_to_place(&mut a.game, Some("e2e4 e7e6 d2d4"));
        assert_eq!(on(&a).1, "e4");
    }

    /// A backup carries the puzzle history and the saved searches to an empty installation.
    #[test]
    fn a_backup_holds_the_training_files() {
        let (mut a, dir) = app();
        let ctx = egui::Context::default();
        let file = dir.join("backup.json");
        std::env::set_var("RSBASE_BACKUP", &file);
        let data = crate::settings::data_dir();
        let text = "{\"id\":\"p\",\"t\":1.0,\"won\":true}\n";
        std::fs::write(data.join("puzzle_history.jsonl"), text).unwrap();
        std::fs::write(data.join("puzzles_seen.txt"), "p\n").unwrap();
        a.s.searches = vec![crate::pattern::SavedSearch { name: "Tal".into(), position: true, ..Default::default() }];
        a.store.set("rs.streak.best.v1", "12");
        a.save_backup();
        for f in ["puzzle_history.jsonl", "puzzles_seen.txt"] { std::fs::remove_file(data.join(f)).unwrap(); }
        a.s.searches.clear();
        a.store.remove("rs.streak.best.v1");
        // merged into an empty installation, then restored over one with other data
        a.pick_backup(true);
        a.do_merge();
        assert_eq!((a.s.searches.len(), a.store.get("rs.streak.best.v1")), (1, Some("12")));
        assert_eq!(std::fs::read_to_string(data.join("puzzle_history.jsonl")).unwrap(), text);
        std::fs::write(data.join("puzzles_seen.txt"), "q\n").unwrap();
        a.s.searches.clear();
        a.pick_backup(false);
        a.do_restore(&ctx);
        assert_eq!((a.s.searches.len(), std::fs::read_to_string(data.join("puzzles_seen.txt")).unwrap().as_str()), (1, "p\n"));
        assert!(!a.store.keys().iter().any(|k| super::super::DATA_FILES.iter().any(|f| f.0 == k)));
        std::env::remove_var("RSBASE_BACKUP");
        a.engine.quit();
    }

    /// A saved search gets another name and keeps its place in the list and what it searches for.
    #[test]
    fn a_saved_search_can_be_renamed() {
        let (mut a, _dir) = app();
        a.s.searches = ["Ivory", "Tal"].map(|n| crate::pattern::SavedSearch { name: n.into(), position: true, ..Default::default() }).to_vec();
        a.rename_search("Ivory", " Zugzwang  now ");
        assert_eq!(a.s.searches.iter().map(|x| (x.name.as_str(), x.position)).collect::<Vec<_>>(), [("Tal", true), ("Zugzwang now", true)]);
        // a name that is taken is refused
        a.rename_search("Tal", "zugzwang now");
        assert_eq!(a.s.searches[0].name, "Tal");
    }

    /// A saved search is replaced only after a question.
    #[test]
    fn a_saved_search_is_replaced_after_a_question() {
        let (mut a, _dir) = app();
        let names = |a: &RsApp| a.s.searches.iter().map(|x| (x.name.clone(), x.mask.as_ref().unwrap().white.clone())).collect::<Vec<_>>();
        a.save_search("Tal", "Tal");
        assert!(a.db.confirm.is_none());
        for (yes, white) in [(false, "Tal"), (true, "Karpov")] {
            a.save_search("tal", "Karpov");
            assert_eq!((a.db.confirm.take().unwrap().key, names(&a)), ("search-replace", vec![("Tal".to_string(), "Tal".to_string())]));
            a.mask_replace_answer(yes);
            assert_eq!(names(&a)[0].1, white);
        }
        assert_eq!(names(&a).len(), 1);
    }

    /// T goes one move back, and the next move becomes a variation without the question.
    #[test]
    fn after_t_the_next_move_is_a_variation() {
        let (mut a, _dir) = app();
        assert!(a.load_pgn_text("1. e4 e5 *"));
        a.game.to_end();
        a.s.new_move_dialog = true;
        let go = |a: &mut RsApp, u: &str| { let m = a.game.pos().move_from_uci(u).unwrap(); a.play_move(m, true); };
        a.more_key(egui::Key::T, egui::Modifiers::NONE);
        go(&mut a, "c7c5");
        assert!(a.ed.new_move.is_none());
        assert_eq!((a.game.mainline().len(), a.game.node(a.game.current).san.as_str()), (2, "c5"));
        // Backspace asks
        a.more_key(egui::Key::Backspace, egui::Modifiers::NONE);
        go(&mut a, "e7e6");
        assert!(a.ed.new_move.take().is_some());
    }

    #[test]
    fn a_restored_backup_brings_its_games_back() {
        let (mut a, _dir) = app();
        while a.tabs.list.len() > 1 { a.close_tab(0, true); }
        a.reset_board();
        play(&mut a, "e4");
        assert!(a.new_tab());
        play(&mut a, "d4");
        a.save_tabs();
        let (current, tabs) = (a.store.get("rs.current").unwrap().to_string(), a.store.get("rs.tabs").unwrap().to_string());
        // other work in its place
        a.close_tab(0, true);
        a.reset_board();
        play(&mut a, "c4");
        a.store.set("rs.current", &current);
        a.store.set("rs.tabs", &tabs);
        a.reload_tabs();
        assert_eq!((a.tabs.list.len(), a.tabs.i), (2, 1));
        assert!(crate::chess::pgn::write_pgn(&a.game, true, true).contains("1. d4"));
        assert!(crate::chess::pgn::write_pgn(a.game_of(0), true, true).contains("1. e4"));
        assert!(a.store.get("rs.current").unwrap().contains("1. d4") && a.store.get("rs.tabs").unwrap().contains("1. e4"));
    }

    /// A puzzle or an exercise on the board must not take the place of the user's game, in the tabs or in the store.
    #[test]
    fn an_exercise_keeps_the_games_of_the_tabs() {
        let (mut a, _dir) = app();
        let ctx = egui::Context::default();
        while a.tabs.list.len() > 1 { a.close_tab(0, true); } // from another test, when the folder was chosen before
        let whites = |a: &mut RsApp| (0..a.tabs.list.len()).map(|k| { a.switch_tab(k); a.game.header("White").unwrap_or("").to_string() }).collect::<Vec<_>>();
        assert!(a.load_pgn_text("[White \"A\"]\n\n1. e4 e5 *"));
        assert!(a.new_tab() && a.load_pgn_text("[White \"B\"]\n\n1. d4 d5 2. c4 e6 *"));
        a.open_training_menu(&ctx);
        assert!(a.store.get("rs.current").unwrap().contains("1. d4 d5"), "closing the app in Training keeps the game");
        a.switch_tab(0);
        assert_eq!(a.game.header("White"), Some("A"));
        a.open_analysis();
        assert_eq!(whites(&mut a), ["A", "B"]);

        // replay training: the game with the guesses is a new one, and unsaved work of the original stays in its tab
        a.start_replay(&ctx, "w", 0, false);
        assert!(a.store.get("rs.current").unwrap().contains("2. c4 e6"));
        a.open_analysis();
        assert_eq!((a.tabs.list.len(), a.game.mainline().len()), (2, 4), "left without a guess");
        a.start_replay(&ctx, "w", 0, false);
        let m = a.game.pos().move_from_uci("d2d4").unwrap();
        a.mode_user_move(&ctx, m, true);
        a.open_analysis();
        assert_eq!((a.tabs.list.len(), a.game.mainline().len()), (3, 1));
        a.switch_tab(1);
        assert_eq!((a.game.header("White"), a.game.mainline().len()), (Some("B"), 4));
    }

    #[test]
    fn short_names_of_players_and_engines() {
        for (name, short) in [("Carlsen, Magnus", "Carlsen"), ("Magnus Carlsen", "Carlsen"), ("rsengine 1.0.0-rc.1", "rsengine"), ("rsengine 1.0.0-rc.1 (2000)", "rsengine"),
            ("Stockfish 17.1", "Stockfish"), ("Tablebase", "Tablebase"), ("2700chess", "2700chess"), ("?", ""), ("", "")] {
            assert_eq!(surname(name), short, "{name}");
        }
    }
}

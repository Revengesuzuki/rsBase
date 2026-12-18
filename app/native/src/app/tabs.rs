//! Game tabs: up to 8 open games above the side panel. Ctrl+T opens a tab, Ctrl+W closes one (after a question when
//! the game has unsaved moves), Ctrl+Tab and Ctrl+Shift+Tab switch, and the middle mouse button closes. A game opened
//! from a database or a file gets a new tab when the game on the board has unsaved work. The other tabs are stored as
//! PGN in "rs.tabs", the active one in "rs.current".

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

pub fn tab_label(g: &Game) -> String {
    // games against the engine store the user as "You", see player_label
    let own_game = matches!(g.header("Event"), Some("rsBase game" | "Endgame practice"));
    let short = |k: &str| match g.header(k) { Some("You") if own_game => t("You"), v => surname(v.unwrap_or("")) };
    let (w, b) = (short("White"), short("Black"));
    if !w.is_empty() || !b.is_empty() { return format!("{} – {}", if w.is_empty() { "?" } else { &w }, if b.is_empty() { "?" } else { &b }); }
    if is_empty(g) { t("New game") } else if g.start_fen == START_FEN { t("Analysis") } else { t("Position") }
}

impl RsApp {
    fn busy_reason(&self) -> Option<String> {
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
    pub(super) fn tabs_index(&self) -> usize { self.tabs.i }
    pub(super) fn mark_clean(&mut self) { let s = pgn::write_pgn(&self.game, true, true); let i = self.tabs.i; self.tabs.list[i].clean = Some(s); }

    /// Called before a game from a database or a file replaces the one on the board. Opens a new tab if that game has
    /// work in it.
    pub(super) fn tab_for_open(&mut self) -> bool {
        if self.busy_reason().is_some() || self.reusable() { return true; }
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
        self.lines.clear();
        self.last_sound_node = None;
        self.bc = None;
        self.hint_job = None;
        self.search_node = None;
        self.cb.threat = None;
        self.open_lines.clear();
        self.changed(true);
    }

    pub(super) fn switch_tab(&mut self, k: usize) {
        if k == self.tabs.i || k >= self.tabs.list.len() { return; }
        if let Some(w) = self.busy_reason() { self.show_toast(&w, false); return; }
        self.store_tab();
        self.show_tab(k);
        self.view = super::View::Analysis;
    }

    pub(super) fn cycle_tab(&mut self, d: i64) {
        let n = self.tabs.list.len() as i64;
        if n < 2 { return; }
        self.switch_tab(((self.tabs.i as i64 + d + n) % n) as usize);
    }

    pub(super) fn new_tab(&mut self) -> bool {
        if let Some(w) = self.busy_reason() { self.show_toast(&w, false); return false; }
        if self.tabs.list.len() >= MAX_TABS { self.show_toast(&tv("{MAX_TABS} games are open; close one (Ctrl+W) to open another", &[("MAX_TABS", &MAX_TABS.to_string())]), false); return false; }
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
        // from a puzzle: training ends first, and its saved game goes back to its tab
        if matches!(self.md.mode, super::modes::Mode::Train(_) | super::modes::Mode::Replay(_) | super::modes::Mode::Quiz(_)) { self.open_analysis(); }
        if !self.new_tab() { return; }
        self.flipped = flipped;
        self.set_mode_game(g);
    }

    pub(super) fn close_tab(&mut self, k: usize, asked: bool) {
        if k >= self.tabs.list.len() { return; }
        if self.tabs.list.len() < 2 { self.show_toast(&t("This is the only open game"), false); return; }
        if k == self.tabs.i { if let Some(w) = self.busy_reason() { self.show_toast(&w, false); return; } }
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

    pub(super) fn save_tabs(&mut self) {
        let pgns: Vec<serde_json::Value> = (0..self.tabs.list.len()).map(|k| if k == self.tabs.i { serde_json::Value::Null } else { serde_json::Value::String(pgn::write_pgn(self.game_of(k), true, true)) }).collect();
        self.store.set("rs.tabs", &serde_json::json!({ "i": self.tabs.i, "pgns": pgns }).to_string());
    }

    pub(super) fn restore_tabs(&mut self) {
        let Some(v) = self.store.get("rs.tabs").and_then(|s| serde_json::from_str::<serde_json::Value>(s).ok()) else { return };
        let Some(arr) = v.get("pgns").and_then(|a| a.as_array()) else { return };
        if arr.len() < 2 { return; }
        let mut list = vec![];
        let mut active = 0;
        for p in arr.iter().take(MAX_TABS) {
            match p {
                serde_json::Value::Null => { active = list.len(); list.push(Tab::new(false)); }
                serde_json::Value::String(s) => if let Ok(mut g) = pgn::parse_game(s) { g.to_end(); let mut tb = Tab::new(false); tb.game = Some(g); list.push(tb); },
                _ => {}
            }
        }
        if list.len() < 2 { return; }
        self.tabs.list = list;
        self.tabs.i = active;
    }

    /// The tabs above the head of the side panel, shown only when there are two or more. Returns the height.
    pub(super) fn tab_strip(&mut self, ui: &mut egui::Ui, inner: Rect) -> f32 {
        if self.tabs.list.len() < 2 { return 0.0; }
        let pal = self.pal;
        let p = ui.painter().clone().with_clip_rect(inner);
        let h = 8.0 + 28.0 + 6.0;
        let labels: Vec<(String, String)> = (0..self.tabs.list.len()).map(|k| { let g = self.game_of(k); (tab_label(g), g.header("Event").unwrap_or("").to_string()) }).collect();
        let n = labels.len();
        let add_w = 24.0;
        let avail = inner.width() - 24.0 - add_w - 4.0 - 4.0 * (n as f32 - 1.0);
        let f = |on: bool| gfx::font(12.0, if on { 600 } else { 400 });
        let natural: Vec<f32> = labels.iter().enumerate().map(|(k, l)| (10.0 + gfx::text_width(&p, &l.0, f(k == self.tabs.i)) + 3.0 + 18.0 + 5.0 + 2.0).min(180.0)).collect();
        let sum: f32 = natural.iter().sum();
        let scale = if sum > avail { avail / sum } else { 1.0 };
        let mut x = inner.left() + 12.0;
        let mut kit = Kit { ui, pal: &pal, svg: &mut self.svg };
        let mut act: Option<(usize, bool)> = None;
        let mut add = false;
        for (k, (label, ev)) in labels.iter().enumerate() {
            let on = k == self.tabs.i;
            let w = (natural[k] * scale).max(50.0);
            let r = Rect::from_min_size(Pos2::new(x, inner.top() + 8.0), Vec2::new(w, 28.0));
            let resp = kit.hit(r, ("gtab", k), true);
            let tip = if !ev.is_empty() && ev != "?" { format!("{label} · {ev}") } else { label.clone() };
            if on { if pal.dark { gfx::fill_rect(&p, r, 6.0, pal.panel2); } else { gfx::box_rect(&p, r, 6.0, pal.bg, pal.line_soft); } }
            else if resp.hovered() { gfx::fill_rect(&p, r, 6.0, pal.panel2); }
            let s = gfx::ellipsize(&p, label, &f(on), w - 10.0 - 3.0 - 18.0 - 5.0 - 2.0);
            gfx::text_in_line(&p, r.left() + 10.0, r.top(), 28.0, &s, f(on), if on || resp.hovered() { pal.text } else { pal.muted });
            let xr = Rect::from_min_size(Pos2::new(r.right() - 5.0 - 1.0 - 18.0, r.top() + 5.0), Vec2::splat(18.0));
            let xresp = kit.hit(xr, ("gtab-x", k), true).on_hover_text(t("Close (Ctrl+W)"));
            if xresp.hovered() { gfx::fill_rect(&p, xr, 4.0, pal.panel3); }
            kit.icon("close", xr.center(), 12.0, if xresp.hovered() { pal.text } else { pal.faint });
            if xresp.clicked() { act = Some((k, true)); }
            else if resp.middle_clicked() { act = Some((k, true)); }
            else if resp.on_hover_text(tip).clicked() { act = Some((k, false)); }
            x += w + 4.0;
        }
        let ar = Rect::from_min_size(Pos2::new(x, inner.top() + 8.0 + 2.0), Vec2::splat(24.0));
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
mod tests {
    use super::surname;

    #[test]
    fn short_names_of_players_and_engines() {
        for (name, short) in [("Carlsen, Magnus", "Carlsen"), ("Magnus Carlsen", "Carlsen"), ("rsengine 1.0.0-rc.1", "rsengine"), ("rsengine 1.0.0-rc.1 (2000)", "rsengine"),
            ("Stockfish 17.1", "Stockfish"), ("Tablebase", "Tablebase"), ("2700chess", "2700chess"), ("?", ""), ("", "")] {
            assert_eq!(surname(name), short, "{name}");
        }
    }
}

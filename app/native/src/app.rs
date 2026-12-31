// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The rsBase window: the top bar, the five views, the analysis screen (board and side panel), keyboard, sounds and
//! the engine analysis. All sizes are in points.

use std::collections::{HashMap, HashSet};
use std::time::Instant;

use egui::{Color32, Context, Key, Modifiers, Pos2, Rect, Vec2};

mod allsearch;
mod amateur;
mod assist;
mod bookview;
mod database;
mod deep;
mod edit;
mod extras;
mod crosstable;
mod game_analysis;
mod mask;
mod rowmenu;
mod tools;
mod names;
mod repmine;
mod repbuild;
mod repscan;
mod dossier;
mod backmerge;
pub use training::DATA_FILES;
mod openrep;
mod print;
mod similar;
mod settings_view;
mod setup;
mod cbops;
mod cbimport;
mod tdupdate;
mod tabs;
mod tagedit;
pub mod mygames;
mod shortcuts;
mod form;
mod dbjobs;
mod online;
pub mod modes;
mod play;
mod matches;
mod mkbook;
mod training;
mod replay;
mod quiz;
mod playout;
mod practical;
mod walk;
pub mod repertoire;
pub(crate) mod repforest;
mod prep;
mod repline;
mod replist;
mod broadcasts;
mod welcome;
mod whynot;
mod live;
mod engine2;
mod enginetest;
mod tbnote;
mod terms;
mod tour;
mod updates;
pub mod cmarks;

use crate::board::{ArrowColor, AutoShape, Board, BoardEvent, BoardView};
use crate::chess::game::{Game, NodeId};
use crate::chess::pgn;
use crate::commentary::{self as cmt, Commentary, Ev, ExplainDialog, ExplainJob, ExplainStep};
use crate::chess::position::{Color as Side, Move, START_FEN};
use crate::engine::{self, Engine, Event, Go, Info, Job};

/// An engine line that gives away this much win chance (0..1) or more gets no arrow.
const ALT_ARROW_MAX_LOSS: f64 = 0.2;
use crate::gfx::{self, SvgCache};
use crate::i18n::{local_san, t, tn, tv};
use crate::settings::{Settings, Store};
use crate::sound::{self, Sound};
use crate::theme::{self, Palette};
use crate::widgets::Kit;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum View { Analysis, Live, Database, Repertoire, Settings }

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum SideTab { Notation, Tree, Info }

pub struct RsApp {
    pub s: Settings,
    store: Store,
    pal: Palette,
    svg: SvgCache,
    sound: Sound,
    pub view: View,
    pub game: Game,
    flipped: bool,
    board: Board,
    tab: SideTab,
    engine: Engine,
    engine_on: bool,
    engine_error: Option<String>,
    lines: Vec<Option<Info>>,
    /// the last score the evaluation bar showed; it stays until the next one is there
    bar_score: Option<Info>,
    search_tag: u64,
    search_node: Option<NodeId>,
    open_lines: HashSet<usize>,
    last_sound_node: Option<NodeId>,
    toast: Option<(String, Instant, bool)>,
    scroll_to_current: bool,
    note_page: f32,   // Page Up / Page Down in the notation: pages still to scroll
    book: HashSet<NodeId>,
    /// moves found in at least two of the titled players' games (or marked as theory by "Analyze game"), and moves
    /// known not to be
    gm_book: HashSet<NodeId>,
    gm_not: HashSet<NodeId>,
    gm_book_game: String,
    book_for: usize,
    shots: Vec<String>,
    frame: u64,
    shot_wait: bool,
    started: Instant,
    auto_engine: bool,
    shot_slot: std::sync::Arc<std::sync::Mutex<Option<std::sync::Arc<egui::ColorImage>>>>,
    cm: Commentary,
    explain: Option<ExplainJob>,
    dialog: Option<ExplainDialog>,
    /// "Why not this move?" waits for a move
    why_pick: bool,
    /// the move under the mouse when the menu of the engine lines or the opening tree was opened
    why_line: Option<cmt::WhyAsk>,
    /// where the side panel is; the answer to "Why not this move?" lies over it
    why_side: Rect,
    shot_explain: bool,
    run: Option<game_analysis::Run>,
    rev: game_analysis::Review,
    /// the complexity of each position of the main line, for the game report
    cx: game_analysis::Cx,
    comments: Option<game_analysis::CommentJob>,
    ask: Option<game_analysis::AskDialog>,
    report: Option<game_analysis::ReportUi>,
    shot_analyze: bool,
    blunders: assist::BlunderMap,
    bc: Option<assist::BlunderJob>,
    hint_job: Option<assist::HintJob>,
    hints: assist::Hints,
    shot_bc: bool,
    deep: Option<deep::DeepRun>,
    book_view: Option<bookview::BookView>,
    deep_ask: Option<deep::DeepAsk>,
    practical: Option<practical::Practical>,
    walk: Option<walk::Walk>,
    menu: Option<deep::Menu>,
    shot_deep: bool,
    ed: edit::EditState,
    engine_started_once: bool,
    notation_rect: Rect,
    db: database::DbState,
    /// the tournament crosstable that is open
    xt: Option<crosstable::Crosstable>,
    print: Option<print::PrintDlg>,
    tree: database::TreeState,
    set_ui: settings_view::SetUi,
    upd: updates::Updates,
    jobs: dbjobs::Jobs,
    gif: Option<std::sync::mpsc::Receiver<std::io::Result<()>>>,
    setup: Option<setup::SetupDlg>,
    cb: cbops::CbState,
    tabs: tabs::Tabs,
    /// what the board is used for (play, match, training, …), and the dialogs of these features
    md: modes::ModeState,
    /// the second engine (Alt+F3)
    e2: engine2::E2,
    /// the window's context, for code that starts engines outside the drawing of a frame
    pub ctx: Option<egui::Context>,
    /// the file named on the command line ("Open with rsBase")
    open_arg: Option<std::path::PathBuf>,
    /// show the page for the first start instead of the board (welcome.rs)
    welcome: bool,
    /// the puzzle set is installed; the first page says so
    puzzles_here: bool,
    /// The frame in which the board was last drawn. A move made later in the same frame (by a click on the board, the
    /// buttons under the notation or an engine reply) would otherwise leave the old position on the screen for one
    /// more frame, or until the mouse moves.
    board_drawn: u64,
    /// the move of an engine line under the mouse; the board shows its position
    pv_preview: Option<(crate::chess::position::Position, Option<(u8, u8)>)>,
}

/// Shift with a digit is a move annotation on every keyboard, whatever character it types: Shift+2 is " on a German keyboard
/// and ' on a Turkish one, where egui reports the key of that character. + stays the key for more engine lines (Shift+4 on
/// a Turkish keyboard) while the engine runs.
fn digit_key(key: Key, physical: Option<Key>, m: Modifiers, engine_on: bool) -> Key {
    const DIGITS: [Key; 7] = [Key::Num0, Key::Num1, Key::Num2, Key::Num3, Key::Num4, Key::Num5, Key::Num6];
    match physical {
        Some(p) if m.shift && !m.ctrl && !m.command && !m.alt && DIGITS.contains(&p) && !(engine_on && key == Key::Plus) => p,
        _ => key,
    }
}

/// Does a text field have the keyboard? With a screen reader any control that has it counts.
pub(crate) fn typing(ctx: &Context) -> bool { if crate::a11y::on() { ctx.egui_wants_keyboard_input() } else { ctx.text_edit_focused() } }

/// Tab gives the keyboard to the first control of the window. The controls do not show that they have it, and Enter would
/// press one unseen, so a screen with keys of its own takes it back. A screen reader needs it and keeps it.
pub(crate) fn free_keys(ctx: &Context) {
    if crate::a11y::on() || ctx.text_edit_focused() { return; }
    ctx.memory_mut(|m| { m.move_focus(egui::FocusDirection::None); if let Some(id) = m.focused() { m.surrender_focus(id); } });
}

/// The height of two rows of the notation, which stay in sight in a low window
const TWO_ROWS: f32 = 56.0;

impl RsApp {
    pub fn new(cc: &eframe::CreationContext) -> RsApp {
        let first_run = Settings::first_run();
        let s = Settings::load();
        crate::i18n::init(&crate::i18n::pick_language(&s.lang, &crate::i18n::system_language()));
        crate::overflow::init();
        gfx::install_fonts(&cc.egui_ctx);
        let store = Store::load();
        let ctx = cc.egui_ctx.clone();
        Store::on_save_error(move || ctx.request_repaint());
        let mut game = Game::default();
        // restore the last game
        if let Some(txt) = store.get("rs.current") { if let Ok(mut g) = pgn::parse_game(txt) { tabs::go_to_place(&mut g, store.get(tabs::PLACE_KEY)); game = g; } }
        if let Ok(p) = std::env::var("RSBASE_PGN") { if let Ok(txt) = std::fs::read_to_string(p) { if let Ok(g) = pgn::parse_game(&txt) { game = g; } } }
        let pal = Palette::for_theme(&s.theme);
        let shots = std::env::var("RSBASE_SHOTS").ok().map(|x| tour::shots(&x)).unwrap_or_default();
        let mut app = RsApp {
            pal, svg: SvgCache::default(), sound: Sound::new(), view: View::Analysis, game, flipped: false, board: Board::default(), tab: SideTab::Notation,
            engine: Engine::new(), engine_on: false, engine_error: None, lines: vec![], bar_score: None, search_tag: 0, search_node: None, open_lines: HashSet::new(),
            last_sound_node: None, toast: None, scroll_to_current: true, note_page: 0.0, book: HashSet::new(), gm_book: HashSet::new(), gm_not: HashSet::new(), gm_book_game: String::new(), book_for: usize::MAX, store, s, shots, frame: 0, shot_wait: false, shot_slot: Default::default(), started: Instant::now(), auto_engine: std::env::var("RSBASE_ENGINE_ON").is_ok(),
            cm: Commentary::default(), explain: None, dialog: None, why_pick: false, why_line: None, why_side: Rect::NOTHING, shot_explain: false,
            run: None, rev: Default::default(), cx: Default::default(), comments: None, ask: None, report: None, shot_analyze: false, blunders: Default::default(), bc: None, hint_job: None, hints: Default::default(), shot_bc: false, deep: None, book_view: None, deep_ask: None, practical: None, walk: None, menu: None, shot_deep: false, ed: Default::default(), engine_started_once: false, notation_rect: Rect::NOTHING, db: Default::default(), xt: None, print: None, tree: Default::default(), set_ui: Default::default(), upd: Default::default(), jobs: Default::default(), gif: None, setup: None, cb: Default::default(), tabs: Default::default(), md: Default::default(), e2: Default::default(), ctx: Some(cc.egui_ctx.clone()), open_arg: std::env::args_os().nth(1).map(std::path::PathBuf::from).filter(|p| p.is_file()), pv_preview: None, board_drawn: 0, welcome: false, puzzles_here: false,
        };
        if std::env::var("RSBASE_SHOTS").is_err() || std::env::var("RSBASE_WELCOME").is_ok() { app.welcome_check(first_run); }
        app.migrate_engines();
        app.restore_tabs();
        app.set_ui.notice = crate::crashlog::unseen(&app.store).len();
        app.apply_style(&cc.egui_ctx);
        if let Ok(v) = std::env::var("RSBASE_VIEW") { app.view = match v.as_str() { "live" => View::Live, "database" => View::Database, "repertoire" => View::Repertoire, "settings" => View::Settings, _ => View::Analysis }; }
        app
    }

    /// Takes the colours of the chosen theme. "system" follows the operating system, also when it changes while rsBase
    /// is open; where the system does not tell (many Linux desktops), it is the dark theme.
    fn apply_theme(&mut self, ctx: &Context) {
        self.pal = match self.s.theme.as_str() {
            "system" if ctx.system_theme() == Some(egui::Theme::Light) => Palette::light(),
            "system" => Palette::dark(),
            name => Palette::for_theme(name),
        };
        self.apply_style(ctx);
    }

    fn follow_system_theme(&mut self, ctx: &Context) {
        if self.s.theme == "system" && self.pal.dark == (ctx.system_theme() == Some(egui::Theme::Light)) { self.apply_theme(ctx); }
    }

    fn apply_style(&self, ctx: &Context) {
        let dark = self.pal.dark;
        // a fixed theme also sets the title bar, and the system's own setting could then no longer be read
        ctx.set_theme(if self.s.theme == "system" { egui::ThemePreference::System } else if dark { egui::ThemePreference::Dark } else { egui::ThemePreference::Light });
        let mut st = (*ctx.style_of(if dark { egui::Theme::Dark } else { egui::Theme::Light })).clone();
        st.visuals = if self.pal.dark { egui::Visuals::dark() } else { egui::Visuals::light() };
        st.visuals.panel_fill = self.pal.bg;
        st.visuals.window_fill = self.pal.menu_bg;
        st.visuals.extreme_bg_color = self.pal.well;
        st.visuals.override_text_color = Some(self.pal.text);
        st.visuals.selection.bg_fill = self.pal.accent_soft;
        st.visuals.widgets.noninteractive.bg_stroke.color = self.pal.line;
        st.spacing.scroll = egui::style::ScrollStyle { bar_width: 8.0, floating: true, floating_allocated_width: 0.0, ..egui::style::ScrollStyle::floating() };
        st.interaction.tooltip_delay = 0.5;
        st.text_styles.insert(egui::TextStyle::Body, gfx::font(13.0, 400));
        st.text_styles.insert(egui::TextStyle::Button, gfx::font(13.0, 500));
        st.text_styles.insert(egui::TextStyle::Small, gfx::font(12.0, 400));
        ctx.set_style_of(if dark { egui::Theme::Dark } else { egui::Theme::Light }, st);
        ctx.set_zoom_factor(self.s.text_scale.clamp(90, 130) as f32 / 100.0);
    }

    // ------------------------------------------------------------------ game operations

    pub(super) fn changed_pub(&mut self) { self.changed(false); }
    pub(super) fn changed_struct_pub(&mut self) { self.changed(true); }

    fn changed(&mut self, structure: bool) {
        if structure { self.ed.redo.clear(); }
        // a game was loaded, pasted or started while the page of the first start was shown
        if structure && self.frame > 0 { self.welcome_done(); }
        if let Some(c) = &self.ctx {
            // Draw the new position at once. If the board has already been drawn in this pass, that picture still
            // shows the old position without its selection, so discard the pass and run it again.
            c.request_repaint();
            if self.board_drawn == self.frame { c.request_discard("the position changed after the board was drawn"); }
        }
        if structure { self.store.set("rs.current", &pgn::write_pgn(self.md.own_game().unwrap_or(&self.game), true, true)); self.save_place(); self.book_for = usize::MAX; }
        self.board.clear_selection();
        self.scroll_to_current = true;
        self.move_sound();
        self.cm.schedule();
        if self.engine_on { self.start_analysis(); }
        if self.e2.on { self.start_analysis2(); }
    }

    /// Plays a sound when the board steps one move forward or back, but not when it jumps.
    fn move_sound(&mut self) {
        let node = self.game.current;
        let prev = self.last_sound_node.replace(node);
        if !self.s.sound { return; }
        let Some(prev) = prev.filter(|&p| p < self.game.nodes.len()) else { return };
        let vol = self.s.sound_volume as f32 / 100.0;
        let set = self.s.sound_set.clone();
        if self.game.node(prev).parent == Some(node) && !self.game.node(prev).san.is_empty() {
            self.sound.play(sound::for_san(&self.game.node(prev).san), vol, &set);
            return;
        }
        if self.game.node(node).parent != Some(prev) || self.game.node(node).san.is_empty() { return; }
        let out = self.game.outcome(node);
        if let Some(o) = &out { if o.reason == "checkmate" { self.sound.play("checkmate", vol, &set); return; } }
        self.sound.play(sound::for_san(&self.game.node(node).san), vol, &set);
        if out.is_some() { self.sound.play_later("stalemate", vol, &set, 220); }
    }

    fn step(&mut self, forward: bool) {
        self.ed.vary_at = None;
        let cur = self.game.current;
        let target = if forward { self.game.node(cur).children.first().copied() } else { self.game.node(cur).parent };
        let Some(target) = target else { return };
        let anim_ms = if self.s.animate { 160.0 } else { 0.0 };
        if forward {
            if let Some(m) = self.game.node(target).mv { let before = self.game.node(cur).pos; self.board.animate(&before, &m, false, anim_ms); }
        } else if let Some(m) = self.game.node(cur).mv { let before = self.game.node(target).pos; self.board.animate(&before, &m, true, anim_ms); }
        self.game.go_to(target);
        self.changed(false);
    }

    fn go_to(&mut self, id: NodeId) {
        if id == self.game.current { return; }
        let cur = self.game.current;
        if self.game.node(id).parent == Some(cur) || self.game.node(cur).parent == Some(id) { self.step(self.game.node(id).parent == Some(cur)); return; }
        self.board.cancel_anim();
        self.game.go_to(id);
        self.changed(false);
    }

    /// Plays a move from the board. Returns false when the "New move" question took over, whether it is still open or
    /// entered the move.
    fn play_move(&mut self, m: Move, dragged: bool) -> bool {
        if self.why_pick { let u = self.game.pos().to_uci(&m); self.why_ask(self.game.current, vec![u]); return false; }
        if self.user_move(m, dragged) { return false; }
        let at = self.game.current;
        let before = self.game.node(at).pos;
        let existing = self.game.node(at).children.iter().copied().find(|&c| self.game.node(c).uci == before.to_uci(&m));
        // Ctrl+Z takes the new move back; without a step of its own it would go together with the edit before it
        if existing.is_none() { self.snapshot(); }
        self.game.play(&m, at);
        if !dragged && self.s.animate { self.board.animate(&before, &m, false, 160.0); } else { self.board.cancel_anim(); }
        self.changed(existing.is_none());
        true
    }

    pub fn load_pgn_text(&mut self, txt: &str) -> bool {
        match pgn::parse_game(txt) {
            Ok(g) if g.node(g.root).children.len() + g.headers.len() > 0 => {
                if matches!(self.md.mode, modes::Mode::Match(_)) { self.show_toast(&t("An engine match is running; stop it first"), false); return false; }
                self.leave_modes();
                self.md.saved = None;
                self.db.cur = None;
                self.undo_for_new_game();
                self.abort_run();
                self.rev = Default::default();
                self.blunders.clear();
                self.bc = None;
                self.report = None;
                self.game = g; self.cm.reset(); self.forget_searches(); self.board.cancel_anim(); self.last_sound_node = None; self.changed(true);
                if self.s.auto_flip {
                    let h = |k: &str| self.game.header(k).unwrap_or("");
                    let mine = crate::trainlogic::sides_for(h("White"), h("Black"), &self.my_names(), false);
                    if mine.len() == 1 { self.flipped = mine[0] == Side::B; }
                }
                if self.game.warnings > 0 { self.show_toast(&t("Some moves of this game could not be read and are missing here"), true); }
                true
            }
            _ => { self.show_toast(&t("Could not read the PGN"), true); false }
        }
    }

    fn new_game(&mut self, fen: &str) {
        if matches!(self.md.mode, modes::Mode::Match(_)) { self.show_toast(&t("An engine match is running; stop it first"), false); return; }
        if matches!(&self.md.mode, modes::Mode::Play(p) if !p.over) { self.show_toast(&t("Finish or stop the game first"), false); return; }
        self.leave_modes();
        self.md.saved = None;
        if let Ok(g) = Game::new(fen, false) { self.db.cur = None; self.undo_for_new_game(); self.abort_run(); self.rev = Default::default(); self.blunders.clear(); self.bc = None; self.report = None; self.game = g; self.cm.reset(); self.forget_searches(); self.last_sound_node = None; self.board.cancel_anim(); self.changed(true); }
    }

    /// A new game from a position. The game on the board moves to a tab of its own if it has unsaved work.
    fn open_new_game(&mut self, fen: &str) -> bool { let ok = self.tab_for_open(); if ok { self.new_game(fen); } ok }
    /// The same with a game as PGN text. `done` is shown when all its moves were read.
    pub(crate) fn open_pgn_text(&mut self, txt: &str, done: &str) -> bool {
        if pgn::parse_game(txt).is_err() { self.show_toast(&t("Could not read the PGN"), true); return false; }
        let ok = self.tab_for_open() && self.load_pgn_text(txt);
        if ok && self.game.warnings == 0 && !done.is_empty() { self.show_toast(done, false); }
        ok
    }

    fn show_toast(&mut self, msg: &str, error: bool) { self.toast = Some((if error { crate::i18n::t_err(msg) } else { msg.to_string() }, Instant::now(), error)); }

    /// One game goes to the board, a file with several opens as a database, as when it is dropped on the window.
    fn open_pgn_file(&mut self, ctx: &egui::Context) {
        if let Some(p) = rfd::FileDialog::new().add_filter("PGN", &["pgn", "PGN"]).pick_file() { self.open_path(ctx, &p); }
    }

    fn save_game(&mut self) {
        let name = format!("{} - {}.pgn", self.game.header("White").unwrap_or("White"), self.game.header("Black").unwrap_or("Black"))
            .chars().map(|c| if c.is_alphanumeric() || " .-_,".contains(c) { c } else { '_' }).collect::<String>();
        if let Some(p) = rfd::FileDialog::new().add_filter("PGN", &["pgn"]).set_file_name(&name).save_file() {
            let txt = pgn::write_pgn(&self.game, true, true);
            match crate::settings::write_atomic(&p, &txt) { Ok(_) => { self.mark_clean_as(txt); self.show_toast(&t("Saved"), false) } Err(e) => self.show_toast(&tv("Could not save: {message}", &[("message", &crate::i18n::io_err(&e))]), true) }
        }
    }

    fn flip(&mut self) { self.flipped = !self.flipped; self.board.cancel_anim(); }

    // ------------------------------------------------------------------ engine

    /// The folder of the Syzygy tables: the one chosen in the settings, or else the tables that ship with rsBase (""
    /// = none)
    pub(crate) fn syzygy_dir(&self) -> String {
        if !self.s.syzygy_path.is_empty() { return self.s.syzygy_path.clone(); }
        crate::engine::bundled_syzygy_dir().unwrap_or_default()
    }

    fn engine_opts(&self) -> Vec<(String, String)> {
        let mut o: Vec<(String, String)> = vec![
            ("Threads".into(), self.s.threads.to_string()), ("Hash".into(), self.s.hash.to_string()), ("UCI_ShowWDL".into(), "true".into()),
            ("Language".into(), crate::i18n::lang().to_string()), ("SearchMode".into(), self.s.search_mode.clone()), ("EvalMode".into(), self.s.eval_mode.clone()),
        ];
        if !self.s.eval_file.is_empty() { o.push(("EvalFile".into(), self.s.eval_file.clone())); }
        let tb = self.syzygy_dir();
        if !tb.is_empty() { o.push(("SyzygyPath".into(), tb)); }
        let book = if !self.s.book_file.is_empty() { self.s.book_file.clone() } else { shipped_book(&self.engine.path) };
        if !book.is_empty() { o.push(("BookFile".into(), book)); }
        o.push(("OwnBook".into(), "false".into()));
        o
    }

    fn ensure_engine(&mut self, ctx: &Context) -> bool {
        if self.engine.running() { return true; }
        let mut paths = vec![];
        if !self.s.engine_path.is_empty() { paths.push(self.s.engine_path.clone()); }
        if let Some(d) = engine::default_engine_path() { if !paths.contains(&d) { paths.push(d); } }
        let mut last_err = None;
        for p in paths {
            self.engine.path = p.clone();
            let opts = self.engine_opts();
            let c = ctx.clone();
            match self.engine.start(&p, opts, move || c.request_repaint()) {
                Ok(()) => { self.engine_error = None; return true; }
                Err(e) => last_err = Some(e),
            }
        }
        if last_err.is_none() && !engine::cpu_supported() {
            self.engine_error = Some(t("rsengine needs a processor with AVX2 (Intel from 2013, AMD Ryzen) or Apple Silicon, and this one does not have it. You can still choose another UCI engine in Settings → Engine."));
            return false;
        }
        let why = last_err.map(|e| crate::i18n::t_err(&e)).unwrap_or_else(|| t("engine file not found"));
        self.engine_error = Some(crate::i18n::file_names(tv("Could not start the engine: {why}. Check that rsengine.exe is in the engine folder, or choose it in Settings.", &[("why", &why)])));
        false
    }

    fn toggle_engine(&mut self, ctx: &Context, force: Option<bool>) {
        let on = force.unwrap_or(!self.engine_on);
        if on == self.engine_on { return; }
        if on && !self.in_analysis() { self.show_toast(&t("Analysis is off during a game or match"), false); return; }
        if on {
            self.engine_on = true;
            if !self.ensure_engine(ctx) { self.engine_on = false; return; }
            self.start_analysis();
        } else {
            self.engine_on = false;
            let mut ev = vec![];
            self.engine.stop(&mut ev);
            self.lines.clear();
        }
    }

    /// A long job has the main engine. A search started now would cut its own short.
    fn engine_taken(&self) -> bool { self.long_job() || self.md.mq_busy() }

    /// The analysis of a game, a Deep Analysis or a job over many games. Only one of them runs at a time.
    fn long_job(&self) -> bool { self.run.is_some() || self.deep.is_some() || self.jobs.run.is_some() || self.practical_running() }

    fn start_analysis(&mut self) {
        if !self.engine_on || !self.engine.running() || self.explain.is_some() || self.engine_taken() { return; }
        let node = self.game.current;
        self.lines.clear();
        if self.game.outcome(node).is_some() { let mut ev = vec![]; self.engine.stop(&mut ev); return; }
        if self.engine.state == engine::State::Starting { return; } // the search starts when the engine is ready
        self.search_tag += 1;
        self.search_node = Some(node);
        let moves: Vec<String> = self.game.path(node).iter().map(|&n| self.game.node(n).uci.clone()).collect();
        let job = Job { tag: self.search_tag, fen: self.game.start_fen.clone(), moves, go: self.s.live_go(), multipv: Some(self.s.multipv), searchmoves: vec![] };
        let mut ev = vec![];
        self.engine.search(job, &mut ev);
    }

    /// Another game came to the board: what the engines still send belongs to the old one, whose node numbers mean
    /// nothing here. Dialogs about a move of the old game close.
    fn forget_searches(&mut self) {
        (self.dialog, self.ed.comment, self.md.quiz_edit) = (None, None, None);
        self.practical_close();
        self.search_node = None;
        self.lines.clear();
        self.hint_job = None;
        self.hints = Default::default();
        self.threat_forget();
        self.engine2_forget();
        self.db.board_no += 1;
        self.gm_book.clear();
        self.gm_not.clear();
    }

    fn poll_engine(&mut self) {
        for ev in self.engine.poll() {
            match ev {
                Event::Unanswered { tags } => {
                    self.cm.forget_questions();
                    self.cx.waiting = None;
                    if self.explain.as_ref().is_some_and(|j| j.tag == u64::MAX) { self.explain_finish(); }
                    if let Some(j) = self.comments.as_mut() { j.waiting = None; }
                    if let Some(r) = self.jobs.run.as_mut() { r.waiting = None; }
                    self.search_again(tags);
                }
                Event::Again { tags } => self.search_again(tags),
                Event::Ready => { self.cm.schedule(); if self.report.is_some() { self.cx_request(); } if self.engine_on { self.start_analysis(); } self.run_tick(); }
                Event::Info { tag, lines } => {
                    // the searched node keeps its best line, because the comments and the move label use it
                    if tag == self.search_tag {
                        if let (Some(node), Some(Some(top))) = (self.search_node, lines.first()) {
                            let w = engine::white_pov(top, self.game.node(node).pos.turn == Side::W);
                            let white = self.game.node(node).pos.turn == Side::W;
                            // lines 2 and 3 of the same search for the comment on the move, but only when they are as
                            // deep as line 1
                            let more: Vec<(Ev, Vec<String>)> = lines.iter().skip(1).take(2).flatten()
                                .filter(|l| l.depth == top.depth && !l.pv.is_empty())
                                .map(|l| { let x = engine::white_pov(l, white); (Ev { cp: x.cp, mate: x.mate }, x.pv.clone()) }).collect();
                            if self.cm.on_info(&self.game, node, Ev { cp: w.cp, mate: w.mate }, &top.pv, top.depth.unwrap_or(0), w.wdl, more) { self.cm.schedule(); }
                        }
                    }
                    if tag != self.search_tag || self.search_node != Some(self.game.current) { continue; }
                    let white = self.game.pos().turn == Side::W;
                    self.lines = lines.iter().map(|l| l.as_ref().map(|x| engine::white_pov(x, white))).collect();
                }
                Event::Error(e) => { self.explain_finish(); self.abort_run(); self.deep_finish(true); self.practical_finish(true); self.mq_closed(); self.engine_on = false; self.engine_error = Some(crate::i18n::file_names(tv("Could not start the engine: {why}. Check that rsengine.exe is in the engine folder, or choose it in Settings.", &[("why", &crate::i18n::t_err(&e))]))); }
                Event::Closed(e) => { if self.engine_on { self.engine_on = false; self.engine_error = e; } self.explain_finish(); self.abort_run(); self.deep_finish(true); self.practical_finish(true); self.mq_closed(); }
                Event::Answer { id, prefix, text } => {
                    if !self.cx_answer(&prefix, &text) && !(prefix == cmt::WALK_PREFIX && self.walk_answer(id, text.clone())) && !self.explain_answer(id, &prefix, text.clone()) && !self.cm.on_answer(id, &prefix, text.clone()) && !self.job_answer(id, &prefix, text.clone()) { self.comment_answer(id, &prefix, text); }
                }
                Event::Best { tag, lines, .. } => { if !self.practical_best(tag) && !self.mq_best(tag, &lines) && !self.job_best(tag, &lines) && !self.threat_best(tag, &lines) && !self.deep_best(tag) && !self.run_best(tag, &lines) && !self.bc_best(tag, &lines) && !self.hint_best(tag, &lines) { self.explain_best(tag, &lines); } }
                Event::Cancelled { tag } => { self.mq_cancelled(tag); if self.explain.as_ref().is_some_and(|j| j.tag == tag) { self.explain_finish(); } self.run_cancelled(tag); self.job_cancelled(tag); self.hint_cancelled(tag); self.deep_cancelled(tag); self.practical_cancelled(tag); }
                Event::Str(s) => if !self.practical_line(&s) { self.deep_line(&s) },
            }
        }
    }

    /// The engine was restarted or got new threads during these searches. The long jobs go on where they were.
    fn search_again(&mut self, tags: Vec<u64>) {
        for tag in tags {
            self.run_again(tag);
            self.job_again(tag);
            self.mq_again(tag);
            if self.explain.as_ref().is_some_and(|j| j.tag == tag) { self.explain_finish(); }
            self.hint_cancelled(tag);
            self.deep_cancelled(tag);
            self.practical_cancelled(tag);
        }
        self.run_tick();
    }

    /// The lines the engine shows for the position on the board
    fn live_lines(&self) -> Vec<Info> {
        if self.search_node == Some(self.game.current) { self.lines.iter().flatten().cloned().collect() } else { vec![] }
    }

    fn set_multipv(&mut self, n: u32) {
        let n = n.clamp(1, 5);
        if n == self.s.multipv { return; }
        self.s.multipv = n;
        self.s.save();
        if self.engine_on { self.start_analysis(); }
    }

    fn engine_arrows(&self) -> Vec<AutoShape> {
        if !self.s.arrows { return vec![]; }
        let node = self.game.current;
        let pos = self.game.pos();
        let mut out = vec![];
        // variations in the notation that start here: thin grey arrows (the main continuation gets none)
        for &c in self.game.node(node).children.iter().skip(1).take(5) {
            if let Some(m) = pos.move_from_uci(&self.game.node(c).uci) { out.push(AutoShape { from: m.from, to: m.to, color: ArrowColor::Slate, width: 6.0, opacity: 0.5 }); }
        }
        if self.engine_on && self.search_node == Some(node) {
            // The best move has the engine's colour. The other lines are warm grey and become thinner the more win
            // chance they give away (0 to 20 points, as on Lichess); beyond that they are not drawn. The best arrow
            // is drawn last so that it lies on top.
            let n = if self.s.arrow_count > 0 { self.s.arrow_count } else { self.s.multipv } as usize;
            let lines: Vec<&engine::Info> = self.lines.iter().flatten().take(n).collect();
            let best_wc = lines.first().map(|l| engine::win_chance(l.cp, l.mate));
            let mut best = None;
            let mut alts = 0;
            for (i, l) in lines.iter().enumerate() {
                let Some(u) = l.pv.first() else { continue };
                let Some(m) = pos.move_from_uci(u) else { continue };
                if i == 0 { best = Some(AutoShape { from: m.from, to: m.to, color: ArrowColor::Engine, width: 14.0, opacity: 0.82 }); continue; }
                let loss = (best_wc.unwrap_or(0.5) - engine::win_chance(l.cp, l.mate)).max(0.0);
                if loss >= ALT_ARROW_MAX_LOSS || alts >= 3 { continue; }
                let k = (loss / ALT_ARROW_MAX_LOSS) as f32;
                out.push(AutoShape { from: m.from, to: m.to, color: ArrowColor::EngineAlt, width: 11.0 - 7.0 * k, opacity: 0.55 - 0.2 * k });
                alts += 1;
            }
            if let Some(b) = best { out.push(b); }
        }
        out
    }

    // ------------------------------------------------------------------ keyboard (Space = next move)

    fn keyboard(&mut self, ctx: &Context) {
        if self.settings_record_key(ctx) { return; }
        let modal = crate::wheel::dialog_open(ctx) || self.book_view.is_some() || self.jobs.any() || self.md.any_dialog() || self.md.playout_ask.is_some() || self.e2.choose.is_some() || self.setup.is_some() || self.tabs.ask_close.is_some() || self.set_ui.opts.is_some() || self.set_ui.confirm.is_some() || self.set_ui.errlog || self.set_ui.f1;
        let no_dialog = !modal && self.dialog.is_none() && self.ask.is_none() && self.report.is_none() && self.deep_ask.is_none() && self.menu.is_none() && !self.ed.busy();
        if no_dialog && matches!(self.view, View::Analysis) { free_keys(ctx); }
        if !typing(ctx) && !modal && self.dialog.is_none() && self.ask.is_none() && self.report.is_none() && self.deep_ask.is_none() && self.menu.is_none() {
            let keys: Vec<(Key, Modifiers)> = ctx.input(|i| i.events.iter().filter_map(|e| if let egui::Event::Key { key, pressed: true, modifiers, .. } = e { Some((*key, *modifiers)) } else { None }).collect());
            for (k, m) in keys {
                if self.run_user_key(ctx, k, m) { ctx.input_mut(|i| i.events.retain(|e| !matches!(e, egui::Event::Key { key, pressed: true, .. } if *key == k))); return; }
                if k == Key::F1 && !m.any() { self.set_ui.f1 = true; return; }
            }
        }
        if modal { return; }
        if typing(ctx) || self.dialog.is_some() || self.ask.is_some() || self.report.is_some() || self.deep_ask.is_some() || self.menu.is_some() || self.ed.busy() { return; }
        let keys: Vec<(Key, Modifiers)> = ctx.input(|i| i.events.iter().filter_map(|e| if let egui::Event::Key { key, physical_key, pressed: true, modifiers, .. } = e { Some((digit_key(*key, *physical_key, *modifiers, self.engine_on), *modifiers)) } else { None }).collect());
        let mut nag_key = false;
        let star = ctx.input(|i| i.events.iter().any(|e| matches!(e, egui::Event::Text(t) if t == "*")));
        for (k, m) in keys {
            // during a game, a match or training the board reacts only to stepping through the moves
            // (a finished game can be saved, printed or followed by a new one)
            let over = m.ctrl | m.command && matches!(&self.md.mode, modes::Mode::Play(p) if p.over);
            if self.view == View::Analysis && !self.in_analysis() && !over && !matches!(k, Key::ArrowLeft | Key::ArrowRight | Key::Home | Key::End | Key::ArrowUp | Key::ArrowDown) {
                // a move can be typed during a game and in training too
                if (k == Key::K && (m.ctrl || m.command)) || (k == Key::Slash && !m.ctrl && !m.alt) { self.open_typed_move(); }
                if k == Key::F && !m.any() && self.sight_on() { self.flip(); }
                if k == Key::Escape { self.cancel_premove(); }
                continue;
            }
            if k == Key::Escape && self.why_cancel() { continue; }
            if self.cb_key(ctx, k, m) { continue; }
            if k == Key::F3 && m.alt && !m.ctrl && !m.shift { self.toggle_engine2(ctx); continue; }
            if k == Key::P && (m.ctrl || m.command) && !m.alt && !m.shift && self.view == View::Repertoire { self.md.rep.print_ask = true; continue; }
            if k == Key::Z && (m.ctrl || m.command) && !m.alt && !m.shift && self.view == View::Repertoire { self.rep_undo(); continue; }
            // these two work on every screen, and the game then shows on the board
            if k == Key::O && (m.ctrl || m.command) && !m.alt && !m.shift { self.open_pgn_file(ctx); continue; }
            if k == Key::N && (m.ctrl || m.command) && !m.alt && !m.shift { if self.open_new_game(START_FEN) { self.view = View::Analysis; } continue; }
            if self.view != View::Analysis { continue; }
            if self.ed.autoplay.is_some() && !star { self.ed.autoplay = None; }
            if self.edit_key(k, m) { if m.shift && !m.ctrl { nag_key = true; } continue; }
            if self.more_key(k, m) { continue; }
            match (k, m.ctrl || m.command, m.shift, m.alt) {
                (Key::ArrowRight, false, _, false) | (Key::Space, false, false, false) => self.step(true),
                (Key::ArrowLeft, false, _, false) => self.step(false),
                (Key::Home, false, _, _) => { self.board.cancel_anim(); let r = self.game.root; self.go_to(r); }
                (Key::End, false, _, _) => { self.board.cancel_anim(); let n = self.end_node(); self.go_to(n); }
                (Key::ArrowUp, false, _, false) => self.sibling(-1),
                (Key::ArrowDown, false, _, false) => self.sibling(1),
                (Key::F, true, false, false) => self.flip(),
                (Key::F2, false, false, true) => { let c = ctx.clone(); self.toggle_engine(&c, None); }
                (Key::S, true, true, false) => self.save_game(),
                (Key::C, true, true, false) => self.run_action(ctx, "copyFen"),
                (Key::Escape, _, _, _) => self.board.clear_selection(),
                (Key::E, false, false, false) => self.explain_current(ctx),
                (Key::E, false, true, false) => self.why_start(ctx),
                _ => {}
            }
        }
        // characters that arrive as text: [ and ] need AltGr on Turkish and German keyboards, and also ? and !
        if self.view == View::Analysis {
            let texts: Vec<String> = ctx.input(|i| i.events.iter().filter_map(|e| if let egui::Event::Text(s) = e { Some(s.clone()) } else { None }).collect());
            for s in texts {
                if nag_key || !self.in_analysis() { continue; }
                match s.as_str() {
                    "*" => self.toggle_autoplay(),
                    "+" | "-" | "−" if self.engine_on => { let n = self.s.multipv as i32 + if s == "+" { 1 } else { -1 }; self.set_multipv(n.max(1) as u32); }
                    _ => self.edit_text(&s),
                }
            }
            // Ctrl+C copies the game as PGN; egui turns it into a copy event
            if ctx.input(|i| i.events.iter().any(|e| matches!(e, egui::Event::Copy))) { self.run_action(ctx, "copyPgn"); }
        }
        // Ctrl+V pastes a PGN or a FEN
        let pasted: Option<String> = ctx.input(|i| i.events.iter().find_map(|e| if let egui::Event::Paste(s) = e { Some(s.clone()) } else { None }));
        if let Some(txt) = pasted {
            let txt = txt.trim().to_string();
            if txt.is_empty() || txt.len() > 20_000_000 {}
            else if crate::online::link(&txt).is_some() { self.view = View::Database; self.open_link(&txt); }
            else if crate::chess::position::Position::from_fen(&txt, false).is_ok() { if self.open_new_game(&txt) { self.show_toast(&t("FEN loaded"), false); } }
            else {
                // several games open as a database, a single game on the board
                let (games, _) = pgn::parse_pgn(&txt);
                if games.len() > 1 {
                    let n = games.len() as i64;
                    self.view = View::Database;
                    self.db_open_text(ctx, t("Pasted games"), txt);
                    self.show_toast(&crate::i18n::tn("{n} game pasted", "{n} games pasted", n, &[]), false);
                } else if games.len() == 1 && (!games[0].mainline().is_empty() || games[0].start_fen != START_FEN) {
                    self.open_pgn_text(&txt, &t("PGN loaded"));
                } else { self.show_toast(&t("The clipboard text is neither FEN nor PGN"), true); }
            }
        }
    }

    fn sibling(&mut self, d: i32) {
        let cur = self.game.current;
        let Some(p) = self.game.node(cur).parent else { return };
        let sibs = self.game.node(p).children.clone();
        let i = sibs.iter().position(|&c| c == cur).unwrap() as i32 + d;
        if i >= 0 && (i as usize) < sibs.len() { self.board.cancel_anim(); self.game.go_to(sibs[i as usize]); self.changed(false); }
    }

    /// Is this move theory? It is when the opening book (CC0 lines) has it or when it was played in at least two of
    /// the titled players' games. A move that turns out badly (see spoils) is not theory, because the lines of
    /// the book include traps, and titled players make mistakes too.
    pub(super) fn is_book(&self, n: NodeId) -> bool { self.in_theory(n) && !self.spoils(n) }
    fn in_theory(&self, n: NodeId) -> bool { self.book.contains(&n) || self.gm_book.contains(&n) }

    /// Did the blunder check find a better move, or do the scores before and after the move show a blunder? A move that
    /// only the titled players' games have needs less, a mistake; a gambit of the opening book may cost that much.
    pub(super) fn spoils(&self, n: NodeId) -> bool {
        if matches!(self.blunders.get(&n), Some(Some(_))) { return true; }
        let Some(p) = self.game.node(n).parent else { return false };
        // as in label_of, the engine's own first choice is never a mistake
        if self.cm.engine.get(&p).and_then(|e| e.pv.first()).is_some_and(|u| *u == self.game.node(n).uci) { return false; }
        let ev = |x| cmt::eval_of(&self.game, &self.cm.engine, x);
        let wdl = |x| cmt::wdl_of(&self.game, &self.cm.engine, x);
        let (Some(a), Some(b)) = (ev(p), ev(n)) else { return false };
        cmt::loss_between(a, b, wdl(p), wdl(n), self.game.node(p).pos.turn) >= if self.book.contains(&n) { crate::review::LOSS_BLUNDER } else { crate::review::LOSS_MISTAKE }
    }

    /// Finds out whether the current move is theory while the user steps through a game. The move and all moves
    /// before it must be theory. The tree of the titled players' games is asked about positions that the opening book
    /// does not know (first 40 plies, analysis only).
    fn gm_book_tick(&mut self, ctx: &Context) {
        let gkey = format!("{}|{}|{}", self.game.header("White").unwrap_or(""), self.game.header("Black").unwrap_or(""), self.game.start_fen);
        if gkey != self.gm_book_game { self.gm_book_game = gkey; self.gm_book.clear(); self.gm_not.clear(); }
        if !self.in_analysis() || self.view != View::Analysis || self.game.start_fen != START_FEN || self.tree.gm_failed() { return; }
        let cur = self.game.current;
        if self.game.node(cur).parent.is_none() || self.game.ply(cur) > 40 || self.in_theory(cur) || self.gm_not.contains(&cur) { return; }
        let path = self.game.path(cur);
        for &c in &path {
            if self.in_theory(c) { continue; }
            if self.gm_not.contains(&c) { self.gm_not.insert(cur); return; }
            if !self.tree.gm_is_ready() { self.gm_start_pub(ctx); return; }
            let parent = self.game.node(c).parent.unwrap();
            let fen = self.game.node(parent).pos.to_fen();
            match self.tree_moves(database::Src::Gm, &fen) {
                None => { ctx.request_repaint_after(std::time::Duration::from_millis(100)); return; }
                Some(None) => { self.gm_not.insert(c); return; }
                Some(Some((rows, _))) => {
                    let u = self.game.node(c).uci.clone();
                    if rows.iter().any(|r| r.uci == u && r.n >= 2) { self.gm_book.insert(c); } else { self.gm_not.insert(c); return; }
                }
            }
        }
    }

    fn update_book(&mut self) {
        let key = self.game.nodes.len() ^ (self.game.root << 20);
        if self.book_for == key { return; }
        self.book_for = key;
        self.book.clear();
        if self.game.start_fen != START_FEN { return; }
        // in every line, the moves from the start that follow the opening book
        let mut stack = vec![self.game.root];
        while let Some(n) = stack.pop() {
            for &c in &self.game.node(n).children {
                if crate::eco::in_book(&self.game.node(n).pos, &self.game.node(c).uci) { self.book.insert(c); stack.push(c); }
            }
        }
    }
}

fn shipped_book(engine_path: &str) -> String {
    if engine_path.is_empty() { return String::new(); }
    let p = std::path::Path::new(engine_path);
    p.parent().map(|d| d.join("books").join("rsbase_book.bin").to_string_lossy().to_string()).unwrap_or_default()
}

// ====================================================================== drawing

impl eframe::App for RsApp {
    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        crate::a11y::begin(ui.ctx());
        crate::wheel::begin(ui.ctx());
        crate::keyfocus::begin(ui.ctx());
        let ctx = &ui.ctx().clone();
        self.frame += 1;
        if self.auto_engine { self.auto_engine = false; self.toggle_engine(ctx, Some(true)); }
        // The engine process starts together with the app, but without a search, so that the comments and the
        // engine's name are there at once. If the engine is missing, this is not reported until the user switches it
        // on.
        if !self.engine_started_once { self.engine_started_once = true; if !self.engine.running() && !self.ensure_engine(ctx) { self.engine_error = None; } }
        self.ctx = Some(ctx.clone());
        self.follow_system_theme(ctx);
        if let Some(m) = crate::settings::take_notice() { self.show_toast(&m, true); }
        if let Some(p) = self.open_arg.take().or_else(crate::onewindow::asked_file) { self.open_path(ctx, &p); }
        self.poll_settings_jobs(ctx);
        self.update_tick(ctx);
        self.poll_engine();
        self.engine2_tick();
        self.mode_tick(ctx);
        self.live_tick(ctx);
        if self.shot_explain && self.engine.running() { self.shot_explain = false; self.explain_current(ctx); }
        self.why_tick();
        self.explain_tick();
        if self.shot_analyze { self.shot_analyze = false; self.start_run(ctx, 300, true, crate::engines::BUILTIN); }
        if self.shot_bc { self.shot_bc = false; self.blunder_check(ctx); }
        if self.shot_deep { self.shot_deep = false; self.deep_start(ctx, 6000, 3); }
        self.run_alt_poll();
        self.run_tick();
        self.comment_tick();
        self.bc_tick();
        self.deep_tick();
        self.practical_tick();
        self.walk_tick();
        let ready = self.engine.running() && self.engine.state != engine::State::Starting;
        if self.commentary_visible() && !self.comments.as_ref().is_some_and(|j| j.waiting.is_some()) { if let Some(d) = { let book = self.is_book(self.game.current); self.cm.tick(&self.game, &mut self.engine, ready, book) } { ctx.request_repaint_after(d); } }
        // the verdict follows the score of the node, which is also the score of the evaluation bar
        if self.commentary_visible() && ready { self.cm.verdict_tick(&self.game, &mut self.engine); }
        self.ed.mods = ctx.input(|i| i.modifiers);
        if !self.play_guard_close(ctx) { self.db_guard_close(ctx); }
        self.db_pump(ctx);
        self.job_tick();
        self.online_tick(ctx);
        self.sync_tick(ctx);
        self.dgt_tick(ctx);
        self.novelty_tick();
        self.cb_shot_tick(ctx);
        self.autoplay_tick(ctx);
        self.dropped_files(ctx);
        if std::mem::take(&mut self.ed.bc_pending) { self.blunder_check(ctx); }
        self.keyboard(ctx);
        self.update_book();
        self.gm_book_tick(ctx);
        if std::env::var("RSBASE_CAL").is_ok() {
            // for developers: a grid of texts to check their placement
            let p = ui.painter().clone();
            let full = ui.max_rect();
            p.rect_filled(full, 0.0, Color32::WHITE);
            let sizes = [9.0, 10.0, 10.5, 11.0, 11.5, 12.0, 12.5, 13.0, 13.5, 14.0, 14.5, 15.0, 16.0, 18.0, 20.0];
            for (i, s) in sizes.iter().enumerate() { for (j, w) in [400u16, 500, 600, 700].iter().enumerate() {
                gfx::text_in_line(&p, full.left() + j as f32 * 80.0, full.top() + i as f32 * 40.0, 30.0, "HxgH", gfx::font(*s, *w), Color32::BLACK);
            } }
        } else {
            let full = ui.max_rect();
            ui.painter().rect_filled(full, 0.0, self.pal.bg);
            self.top_bar(ui, full);
            let body = Rect::from_min_max(Pos2::new(full.left(), full.top() + 44.0), full.max);
            match self.view {
                _ if self.welcome => self.welcome_view(ui, body),
                View::Analysis => self.analysis_view(ui, body),
                View::Database => self.database_view(ui, body),
                View::Settings => self.settings_view(ui, body),
                View::Live => self.live_view(ui, body),
                View::Repertoire => self.repertoire_view(ui, body),
            }
            self.confirm_modal(ui, full);
            self.explain_modal(ui, full);
            self.ask_modal(ui, full);
            self.report_modal(ui, full);
            self.deep_modal(ui, full);
            self.practical_modal(ui, full);
            self.walk_modal(ui, full);
            self.paint_menu(ui, full);
            self.new_move_modal(ui, full);
            self.comment_modal(ui, full);
            self.num_modal(ui, full);
            self.typed_modal(ui, full);
            self.book_modal(ui, full);
            self.all_modal(ui, full);
            self.mask_modal(ui, full);
            self.crosstable_modal(ui, full);
            self.medals_modal(ui, full);
            self.cb_report_modal(ui, full);
            self.cbz_modal(ui, full);
            self.td_modal(ui, full);
            self.am_modal(ui, full);
            self.copy_to_modal(ui, full);
            self.backups_modal(ui, full);
            self.names_modal(ui, full);
            self.repscan_modal(ui, full);
            self.build_modals(ui, full);
            self.dossier_ask_modal(ui, full);
            self.dossier_modal(ui, full);
            self.prep_ask_modal(ui, full);
            self.prep_modal(ui, full);
            self.similar_ask_modal(ui, full);
            self.similar_modal(ui, full);
            self.openrep_modal(ui, full);
            self.print_modal(ui, full);
            self.wait_modal(ui, full);
            self.online_modal(ui, full);
            self.batch_ask_modal(ui, full);
            self.conf_ask_modal(ui, full);
            self.job_modal(ui, full);
            self.conf_report_modal(ui, full);
            self.test_report_modal(ui, full);
            self.book_ask_modal(ui, full);
            self.tag_ask_modal(ui, full);
            self.settings_modals(ui, full);
            self.update_modal(ui, full);
            self.setup_modal(ui, full);
            self.close_tab_modal(ui, full);
            self.play_ask_modal(ui, full);
            self.match_ask_modal(ui, full);
            self.tour_ask_modal(ui, full);
            self.tour_table_modal(ui, full);
            self.replay_ask_modal(ui, full);
            self.quiz_edit_modal(ui, full);
            self.playout_ask_modal(ui, full);
            self.playout_results_modal(ui, full);
            self.mistakes_ask_modal(ui, full);
            self.er_modal(ui, full);
            self.import_modal(ui, full);
            self.mine_modal(ui, full);
            self.dash_modal(ui, full);
            self.sheet_modal(ui, full);
            self.rep_modals(ui, full);
            self.msg_modal(ui, full);
            self.engine2_choose_modal(ui, full);
            self.mode_popups(ui, full);
            self.paint_move_menu(ui, full);
            self.paint_toast(ui, full);
        }
        crate::keyfocus::end(ctx, self.pal.accent);
        if self.engine.state == engine::State::Searching { ctx.request_repaint_after(std::time::Duration::from_millis(100)); }
        // for tests: RSBASE_SHOTS=path1,... saves screenshots of the first frames
        let wait_ms: u128 = std::env::var("RSBASE_SHOT_WAIT").ok().and_then(|v| v.parse().ok()).unwrap_or(0);
        let wait_ms = self.shots.first().and_then(|s| tour::wait(s)).unwrap_or(wait_ms);
        if !self.shots.is_empty() && self.frame >= 6 && !self.shot_wait && self.run.is_none() && self.comments.is_none() && !self.shot_analyze && !self.shot_deep && self.deep.is_none() && self.bc.is_none() && self.hint_job.is_none() && !self.shot_bc && self.db.wait.is_none() && self.db.or_job.is_none() && !self.db.shot_orgm && !(self.jobs.run.is_some() && std::env::var("RSBASE_JOB_WAIT").is_ok()) && self.started.elapsed().as_millis() >= wait_ms {
            self.shot_wait = true;
            crate::overflow::check(ctx, tour::stem(&self.shots[0]).split('-').next().unwrap_or(""));
            let slot = self.shot_slot.clone();
            let c = ctx.clone();
            ctx.request_screenshot(move |img| { *slot.lock().unwrap() = Some(img); c.request_repaint(); });
        }
        if self.shots.is_empty() && crate::overflow::on() { let name = format!("{:?}", self.view); crate::overflow::check(ctx, &name); }
        ctx.request_repaint_after(std::time::Duration::from_millis(if self.shots.is_empty() { 1000 } else { 50 }));
        let shot = self.shot_slot.lock().unwrap().take();
        if let Some(img) = shot {
            self.shot_wait = false;
            self.frame = 0;
            if !self.shots.is_empty() {
                let path = self.shots.remove(0);
                save_png(&path, &img);
                self.started = Instant::now();
                if self.shots.is_empty() { ctx.send_viewport_cmd(egui::ViewportCommand::Close); }
                else if let Some(next) = self.shots.first().cloned() { self.apply_shot_step(&next); }
            }
        }
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) { self.db_leave(); self.save_play(); self.quit_mode_engines(); self.e2.e.quit(); self.engine.quit(); self.s.save(); self.save_tabs(); Store::flush(); self.set_ui.dgt.disconnect(); }
}

impl RsApp {
    /// for tests: the name of a screenshot can say what to show (a view or a tab)
    fn apply_shot_step(&mut self, name: &str) {
        if tour::is_stop(name) && !name.contains("-go_keep") { self.tour_reset(name); }
        self.tour_step(name);
        for (k, v) in [("live", View::Live), ("database", View::Database), ("repertoire", View::Repertoire), ("settings", View::Settings), ("analysis", View::Analysis)] {
            if name.contains(&format!("-{k}")) { self.view = v; }
        }
        if name.contains("-tree") { self.tab = SideTab::Tree; } else if name.contains("-info") { self.tab = SideTab::Info; } else if name.contains("-notation") { self.tab = SideTab::Notation; }
        if name.contains("-end") { self.game.to_end(); self.changed(false); }
        if name.contains("-prev") { self.step(false); }
        if name.contains("-next") { self.step(true); }
        if name.contains("-full") { self.cm.full = true; }
        if name.contains("-explain") { self.shot_explain = true; }
        if name.contains("-analyze") { self.shot_analyze = true; }
        if name.contains("-deep") { self.shot_deep = true; }
        if name.contains("-dbgm") { self.db.shot_gm = true; }
        if name.contains("-cbreport") { self.cb_report_sample(); }
        for k in ["ask", "run", "done", "fail"] { if name.contains(&format!("-td{k}")) { self.td_sample(k); } }
        for k in ["ask", "run", "fail"] { if name.contains(&format!("-am{k}")) { self.am_sample(k); } }
        if name.contains("-tdopen") { self.db.td.shot_open = true; }
        if name.contains("-bclist") { if let Some(j) = std::env::var("RSBASE_BROADCASTS").ok().and_then(|p| std::fs::read_to_string(p).ok()) { self.shot_broadcasts(&j); } }
        if name.contains("-repadd") { self.shot_rep_add(); }
        if name.contains("-dbinterest") { self.db_tool_action("tool-interest"); }
        if name.contains("-dbspeed") { self.db.shot_speed(); }
        if name.contains("-printgame") { self.print_game(); }
        if name.contains("-orgm") { self.db.shot_orgm = true; }
        if name.contains("-num960") { self.ask_chess960(); }
        if name.contains("-diagram") { let svg = self.diagram_svg(640.0, true); let _ = std::fs::write("/tmp/diagram.svg", svg); if let Some(img) = gfx::rasterize(&self.diagram_svg(640.0, false), 640, 640) { save_png("/tmp/diagram.png", &img); } }
        if name.contains("-new960") { self.new_chess960(0); }
        if name.contains("-players") { self.db.shot_index = Some("players"); }
        if name.contains("-events") { self.db.shot_index = Some("events"); }
        if name.contains("-openings") { self.db.shot_index = Some("openings"); }
        if name.contains("-endings") { self.db.shot_index = Some("endings"); }
        if name.contains("-pickp") { self.db.shot_index = Some("players"); self.db.shot_pick = true; }
        if let Some(i) = name.find("-masktab") { let tab = name[i + 8..].chars().next().and_then(|c| c.to_digit(10)).unwrap_or(0) as usize; self.db.shot_mask = Some((tab, name.contains("-maskfill"))); }
        for k in ["menu", "medals", "del", "undel"] { if name.contains(&format!("-row{k}.")) || name.contains(&format!("-row{k}-")) { self.db.shot_row = Some(k); } }
        for k in ["tools", "dups", "backups", "unsaved", "savehere", "names", "copyto", "dossier", "dosask", "prep", "prepask", "clip", "merge", "simask", "similar", "openrep", "printdb", "batchask", "batchrun", "confask", "confrun", "mistakesrun", "online"] { if name.contains(&format!("-{k}.")) || name.contains(&format!("-{k}-")) { self.db.shot_tool = Some(k); } }
        if name.contains("-xt") { self.db.shot_index = Some("events"); self.db.shot_xt = true; }
        if name.contains("-repbuild") { self.db.shot_build = if name.contains("-repbuildrun") { 2 } else { 1 }; }
        if name.contains("-repscan") { self.db.shot_repscan = true; }
        if name.contains("-namesapply") { self.db.shot_names_apply = true; }
        if name.contains("-maskapply") { self.db.shot_mask_apply = true; }
        if name.contains("-dbhome") { self.db.at_home = true; }
        if name.contains("-row0") { self.db_open_row0(); }
        if name.contains("-mvmenu") { let n = self.game.current; let c = self.board_center_hint(); self.open_move_menu(n, c); }
        if name.contains("-comment") { let n = self.game.current; self.edit_comment(n, false); }
        if name.contains("-newmove") { self.shot_new_move(); }
        if name.contains("-menu") { self.open_game_menu(Rect::from_min_size(Pos2::new(1300.0, 60.0), Vec2::splat(30.0))); }
        // -uci_e2e4 plays a move (after which the blunder check runs), -pick_e2 picks up a piece (assisted analysis)
        for part in name.trim_end_matches(".png").split('-') {
            if let Some(u) = part.strip_prefix("uci_") { if let Some(m) = self.game.pos().move_from_uci(u) { if !self.in_analysis() { let c = self.ctx.clone().unwrap(); self.mode_user_move(&c, m, true); } else if self.play_move(m, true) { self.shot_bc = true; } } }
            if let Some(sq) = part.strip_prefix("pick_") {
                let b = sq.as_bytes();
                if b.len() == 2 { let s = (b[1] - b'1') * 8 + (b[0] - b'a'); self.board.selected = Some(s); self.assisted_hints(s); }
            }
        }
        if name.contains("-noreport") { self.report = None; }
        if name.contains("-report") { self.report = Some(Default::default()); }
        if name.contains("-ask") { self.analyze_game_click(); }
        if name.contains("-setup") { self.open_setup(); }
        if name.contains("-typed") { self.open_typed_move(); if let Some(d) = self.ed.typed.as_mut() { d.set_text(if name.contains("-typedamb") { "Ne2" } else { "Nf3" }); } }
        self.settings_shot_step(name);
        self.cb_shot_step(name);
        self.mode_shot_step(name);
    }

    fn top_bar(&mut self, ui: &mut egui::Ui, full: Rect) {
        let pal = self.pal;
        let p = ui.painter().clone();
        let bar = Rect::from_min_size(full.min, Vec2::new(full.width(), 44.0));
        p.rect_filled(bar, 0.0, pal.bg);
        gfx::hline(&p, bar.left(), bar.right(), bar.bottom() - 1.0, pal.line_soft);
        // logo (29×20) and "rsBase"
        let ctx = ui.ctx().clone();
        let logo = Rect::from_min_size(Pos2::new(bar.left() + 14.0, bar.top() + 12.0), Vec2::new(29.0, 20.0));
        if let Some(tex) = logo_texture(&ctx) { p.image(tex.id(), logo, Rect::from_min_max(Pos2::ZERO, Pos2::new(1.0, 1.0)), Color32::WHITE); }
        gfx::text_in_line(&p, bar.left() + 51.0, bar.top() + 14.0, 15.0, "rsBase", gfx::font(15.0, 600), pal.text);
        let items: [(View, &str, &str); 5] = [(View::Analysis, "analysis", "Analysis"), (View::Live, "live", "Live analysis"), (View::Database, "database", "Database"), (View::Repertoire, "book", "Repertoire"), (View::Settings, "settings", "Settings")];
        let mut x = bar.left() + 120.0;
        let chip = self.dgt_chip();
        let mut kit = Kit { ui, pal: &pal, svg: &mut self.svg };
        let mut clicked = None;
        let all: Vec<(Option<View>, &str, String)> = vec![
            (Some(items[0].0), items[0].1, t(items[0].2)), (Some(items[1].0), items[1].1, t(items[1].2)), (Some(items[2].0), items[2].1, t(items[2].2)),
            (Some(items[3].0), items[3].1, t(items[3].2)), (None, "play", t("Play")), (None, "target", t("Training")), (Some(items[4].0), items[4].1, t(items[4].2)),
        ];
        let mode = &self.md.mode;
        let play_on = self.view == View::Analysis && matches!(mode, modes::Mode::Play(_) | modes::Mode::Match(_));
        let train_on = self.view == View::Analysis && matches!(mode, modes::Mode::Train(_) | modes::Mode::Replay(_) | modes::Mode::Quiz(_));
        // Where the names are too long for the window (large text, a small window), first the icons go, then space and size.
        let avail = bar.right() - 14.0 - 32.0 - 6.0 - if chip.is_some() { 64.0 } else { 0.0 } - x;
        let need = |icons: bool, pad: f32, size: f32| -> f32 { all.iter().map(|a| gfx::text_width(&p, &a.2, gfx::font(size, 600)) + 2.0 * pad + if icons { 23.0 } else { 0.0 } + 4.0).sum() };
        const STEPS: [(bool, f32, f32); 5] = [(true, 11.0, 13.0), (false, 11.0, 13.0), (false, 7.0, 13.0), (false, 6.0, 12.0), (false, 4.0, 11.0)];
        let (icons, pad, size) = STEPS.into_iter().find(|s| need(s.0, s.1, s.2) <= avail).unwrap_or(STEPS[4]);
        let lead = pad + if icons { 23.0 } else { 0.0 };
        for (i, (v, ic, label)) in all.iter().enumerate() {
            let active = match (*v, *ic) {
                _ if self.welcome => false,
                (Some(View::Analysis), _) => self.view == View::Analysis && mode.is_analysis(),
                (Some(v), _) => v == self.view,
                (None, "play") => play_on,
                _ => train_on,
            };
            let f = gfx::font(size, if active { 600 } else { 500 });
            let tw = gfx::text_width(&p, label, f.clone());
            let w = (lead + tw + pad).round();
            let r = Rect::from_min_size(Pos2::new(x, bar.top() + 7.0), Vec2::new(w, 30.0));
            let resp = kit.hit(r, ("nav", i), true);
            let col = if active || resp.hovered() { pal.text } else { pal.muted };
            let icol = if active { theme::with_alpha(pal.text, 0.85) } else { theme::with_alpha(col, 0.7) };
            if icons { kit.icon(ic, Pos2::new(r.left() + pad + 8.0, r.center().y), 16.0, icol); }
            gfx::text_vcenter(&p, r.left() + lead, r.top(), 30.0, label, f, col);
            if active { gfx::fill_rect(&p, Rect::from_min_max(Pos2::new(r.left() + pad - 1.0, bar.bottom() - 2.0), Pos2::new(r.right() - pad + 1.0, bar.bottom())), 1.0, pal.text); }
            if resp.clicked() { clicked = Some((*v, *ic)); }
            x += w + 4.0;
        }
        // sound on/off, at the right edge
        let sr = Rect::from_min_size(Pos2::new(bar.right() - 14.0 - 32.0, bar.top() + 7.0), Vec2::new(32.0, 30.0));
        // to its left the state of the DGT board, while one is connected
        if let Some((differs, tip)) = chip {
            let f = gfx::font(12.5, 600);
            let w = (11.0 + 8.0 + 6.0 + gfx::text_width(&p, "DGT", f.clone()) + 11.0).round();
            let cr = Rect::from_min_size(Pos2::new(sr.left() - 6.0 - w, bar.top() + 7.0), Vec2::new(w, 30.0));
            let resp = kit.hit(cr, "dgt-chip", true).on_hover_text(tip);
            if resp.hovered() { gfx::fill_rect(&p, cr, 6.0, pal.panel2); }
            p.circle_filled(Pos2::new(cr.left() + 11.0 + 4.0, cr.center().y), 4.0, if differs { theme::rgb(0xd9, 0x8b, 0x2b) } else { theme::rgb(0x5f, 0xa8, 0x6b) });
            gfx::text_vcenter(&p, cr.left() + 11.0 + 8.0 + 6.0, cr.top(), 30.0, "DGT", f, pal.text);
            if resp.clicked() { clicked = Some((Some(View::Settings), "settings")); }
        }
        let resp = kit.hit(sr, "sound", true);
        let col = if resp.hovered() { pal.text } else { theme::with_alpha(pal.muted, 0.7) };
        kit.icon(if self.s.sound { "volume" } else { "mute" }, sr.center(), 16.0, col);
        let resp = resp.on_hover_text(if self.s.sound { t("Sound on (click to mute)") } else { t("Sound off (click to turn on)") });
        if resp.clicked() { self.s.sound = !self.s.sound; self.s.save(); }
        if let Some((v, ic)) = clicked {
            self.welcome_done();
            match (v, ic) {
                (Some(View::Analysis), _) => self.open_analysis(),
                (Some(v), _) => self.view = v,
                (None, "play") => {
                    if matches!(self.md.mode, modes::Mode::Match(_)) { self.view = View::Analysis; self.show_toast(&t("An engine match is running; stop it with the button in the panel"), false); }
                    else { self.start_play_dialog(); }
                }
                _ => { let c = ctx.clone(); self.open_training_menu(&c); }
            }
        }
    }

    fn paint_toast(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some((msg, at, err)) = self.toast.clone() else { return };
        let age = at.elapsed().as_secs_f32();
        if age > 3.2 { self.toast = None; return; }
        ui.ctx().request_repaint();
        // above the dialogs, which show messages about their fields
        let mut p = ui.ctx().layer_painter(crate::overflow::layer(egui::LayerId::new(egui::Order::Tooltip, egui::Id::new("toast"))));
        let f = gfx::font(13.5, 400);
        let g = gfx::galley_lines(&p, &msg, f, self.pal.text, full.width() - 80.0, 20.0);
        let size = Vec2::new(g.size().x + 32.0, 22.0 + 20.0 * g.rows.len() as f32);
        // the buttons of a dialog are at the bottom, so the message moves to the top
        let y = if crate::wheel::dialog_open(ui.ctx()) { full.top() + 12.0 } else { full.bottom() - 24.0 - size.y };
        let r = Rect::from_min_size(Pos2::new((full.center().x - size.x / 2.0).round(), y), size);
        let a = if age < 0.15 { age / 0.15 } else if age > 2.9 { (3.2 - age) / 0.3 } else { 1.0 };
        gfx::shadow(&p, r, 8.0, self.pal.shadow_a * a);
        gfx::box_rect(&p, r, 8.0, theme::with_alpha(self.pal.menu_bg, a), theme::with_alpha(if err { self.pal.blunder } else { self.pal.line }, a));
        p.set_opacity(a);
        gfx::paint_lines(&p, r.left() + 16.0, r.top() + 11.0, 20.0, 13.5, g, self.pal.text);
    }

    // ------------------------------------------------------------------ analysis view

    fn analysis_view(&mut self, ui: &mut egui::Ui, body: Rect) {
        let (vw, vh) = (body.width(), body.height());
        let narrow = vw <= 1120.0;
        let (gap, pad_x) = if narrow { (14.0, 12.0) } else { (18.0, 16.0) };
        let pad_y = if vh + 44.0 <= 760.0 { 10.0 } else { 14.0 };
        let side_w = if narrow { (vw * 0.34).clamp(330.0, 390.0) } else { (vw * 0.31).clamp(380.0, 600.0) }.round();
        let bar_w = 22.0 + 8.0;
        let col_w = vw - side_w - gap - pad_x * 2.0 - bar_w;
        // Player rows above and below the board (during a game, a match or training, or when names are shown): 2 × 26
        // + 2 × 4
        let players = self.show_players();
        let reserved = if players { 26.0 + 26.0 + 8.0 } else { 0.0 };
        let size = (((col_w.min(vh - pad_y * 2.0 - reserved)) / 8.0).floor() * 8.0).max(240.0);
        // the board and the side panel are centred together
        let total = bar_w + size + gap + side_w;
        let left = body.left() + ((vw - total) / 2.0).max(pad_x).round();
        let top = body.top() + pad_y;
        // player 26, gap 4, board, gap 4, bottom row 36 with the other player centred in it; all of it centred in the
        // column
        let stage_top = if players { top + ((vh - pad_y * 2.0 - (26.0 + 4.0 + size + 4.0 + 36.0)) / 2.0).round() + 30.0 } else { top + ((vh - pad_y * 2.0 - size) / 2.0).max(0.0).round() };
        let bar = Rect::from_min_size(Pos2::new(left, stage_top), Vec2::new(22.0, size));
        let board_rect = Rect::from_min_size(Pos2::new(left + bar_w, bar.top()), Vec2::splat(size));
        let side = Rect::from_min_size(Pos2::new(board_rect.right() + gap, top), Vec2::new(side_w, vh - pad_y * 2.0));
        self.eval_bar(ui, bar);
        // the board
        let last = self.game.cur().mv.map(|m| (m.from, if self.game.cur().pos.chess960 { m.to } else { m.to }));
        let mut auto = if !self.in_analysis() { self.md.shapes.clone() } else { match self.threat_arrow() { Some(a) => vec![a], None => match self.cm.pointed.as_ref().filter(|x| x.node == self.game.current) { Some(x) => x.shapes.clone(), None => self.engine_arrows() } } };
        if let Some(a) = self.engine2_arrow() { auto.push(a); }
        let hints = self.current_hints();
        let mut shapes = self.game.cur().shapes.clone();
        let mut pos = *self.game.pos();
        let mut can_move = self.in_analysis() || self.board_can_move();
        let mut last = last;
        let mut hints = hints;
        let answer = self.why_board().or_else(|| self.walk_board());
        let preview = self.pv_preview.take().or_else(|| answer.as_ref().map(|a| (a.0, a.1)));
        if let Some((pp, lm)) = &preview { pos = *pp; last = *lm; shapes.clear(); auto.clear(); hints.clear(); can_move = false; }
        if let Some(a) = answer { auto = a.2; }
        // for a hidden-board puzzle the board stays at the first position while the moves are typed
        if let Some(n) = self.hidden_board() {
            let node = self.game.node(n);
            pos = node.pos;
            last = node.mv.map(|m| (m.from, m.to));
            shapes.clear();
            hints.clear();
            can_move = false;
            if n != self.game.current { self.board.cancel_anim(); }
        }
        let can_move = can_move && !self.sight_on();
        let ahead = preview.is_none() && !self.sight_on() && self.can_premove();
        let v = BoardView { pos: &pos, flipped: self.flipped, last_move: last, can_move, can_premove: ahead, premove: if ahead { self.premove_squares() } else { None }, coords: self.s.coords && !self.sight_on(), marks: self.s.marks(), board_theme: &self.s.board_theme.clone(), piece_style: &self.s.piece_style.clone(), user_shapes: &shapes, auto_shapes: &auto, hints: &hints, hint_shapes: self.s.hint_colors == "colorblind" };
        let evs = self.board.show(ui, board_rect, &v, &mut self.svg, self.pal.panel, self.pal.panel2, self.pal.line);
        self.board_drawn = self.frame;
        for e in evs {
            match e {
                BoardEvent::Move(m) => {
                    let dragged = ui.ctx().input(|i| i.pointer.any_released());
                    let c = ui.ctx().clone();
                    if !self.in_analysis() { self.mode_user_move(&c, m, dragged); }
                    else if self.play_move(m, dragged) { self.blunder_check(&c); }
                }
                BoardEvent::Shapes(sh) => { let c = self.game.current; if self.in_analysis() { self.snapshot(); } self.game.node_mut(c).shapes = sh; self.changed(true); }
                BoardEvent::Premove(m) => self.set_premove(m),
                BoardEvent::CancelPremove => self.cancel_premove(),
                BoardEvent::Select(s) => self.assisted_hints(s),
                BoardEvent::Square(s) => self.sight_click(s),
            }
        }
        if preview.is_some() {
            // a 2px accent outline, 2px away from the board, while it shows a preview
            ui.painter().rect_stroke(board_rect.expand(3.0), 0.0, egui::Stroke::new(2.0, self.pal.accent_line), egui::StrokeKind::Middle);
        } else if self.hidden_board().is_none() { self.paint_move_badge(ui, board_rect); }
        if players {
            let top_side = if self.flipped { Side::W } else { Side::B };
            let row_w = bar_w + size;
            self.paint_player(ui, Rect::from_min_size(Pos2::new(left, bar.top() - 4.0 - 26.0), Vec2::new(row_w, 26.0)), board_rect.left(), top_side);
            self.paint_player(ui, Rect::from_min_size(Pos2::new(left, bar.bottom() + 4.0 + 5.0), Vec2::new(row_w, 26.0)), board_rect.left(), top_side.other());
        }
        if std::env::var("RSBASE_BADGES").is_ok() { self.paint_badge_sheet(ui, board_rect); }
        self.side_panel(ui, side);
        self.why_side = side;
        self.why_strip(ui, board_rect, side);
    }

    fn eval_bar(&mut self, ui: &mut egui::Ui, r: Rect) {
        let p = ui.painter().clone();
        let (light, dark) = theme::board_colors(&self.s.board_theme);
        let top = if self.engine_on && self.search_node == Some(self.game.current) { self.lines.first().cloned().flatten() } else { None };
        // There is no score for a moment after every move, and while the engine colours the target squares of a piece
        // in hand. The bar then stays where it is; falling back to the middle looked like a change of the evaluation.
        if !self.engine_on || !self.in_analysis() { self.bar_score = None; } else if top.is_some() { self.bar_score = top; }
        let over = if self.engine_on { self.game.outcome(self.game.current).map(|_| { let pos = self.game.pos(); (pos.is_checkmate(), pos.turn == crate::chess::position::Color::W) }) } else { None };
        let top = if over.is_some() { None } else { self.bar_score.clone() };
        let wc = match over {
            Some((true, white_to_move)) => if white_to_move { 0.0 } else { 1.0 },
            Some((false, _)) => 0.5,
            None => top.as_ref().map(|i| engine::win_chance(i.cp, i.mate)).unwrap_or(0.5) as f32,
        };
        let pct = if self.flipped { 1.0 - wc } else { wc };
        let shown = ui.ctx().animate_value_with_time(ui.id().with("evalfill"), pct, 0.35);
        let (bg, fill) = if self.flipped { (light, dark) } else { (dark, light) };
        // a square without a border; the middle is marked with a thin dark line
        p.rect_filled(r, 0.0, bg);
        let fr = Rect::from_min_max(Pos2::new(r.left(), r.bottom() - r.height() * shown), r.max);
        p.rect_filled(fr, 0.0, fill);
        p.rect_filled(Rect::from_min_size(Pos2::new(r.left(), (r.top() + r.height() / 2.0).floor()), Vec2::new(r.width(), 1.0)), 0.0, theme::rgba(28, 31, 36, 0.45));
        if let Some(i) = top {
            let s = engine::format_score(i.cp, i.mate);
            let s = s.trim_start_matches(['+', '−', '-']).to_string();
            let s = if let Some(rest) = s.strip_prefix('#') { format!("#{}", rest.trim_start_matches(['+', '−', '-'])) } else { s };
            // from 10 pawns on without decimals, which would not fit into the bar
            let s = match s.split_once('.') { Some((whole, _)) if whole.len() > 1 => whole.to_string(), _ => crate::i18n::decimal(&s) };
            let on_white = (wc >= 0.5) == !self.flipped;
            let f = gfx::font(9.0, 700);
            if on_white { gfx::text_center(&p, Pos2::new(r.center().x, r.bottom() - 6.0 - 4.5), &s, f, theme::rgb(0x1b, 0x1e, 0x1c)); }
            else { gfx::text_center(&p, Pos2::new(r.center().x, r.top() + 6.0 + 4.5), &s, f, theme::rgb(0xf1, 0xf1, 0xec)); }
        }
    }

    fn side_panel(&mut self, ui: &mut egui::Ui, side: Rect) {
        let pal = self.pal;
        let p = ui.painter().clone();
        gfx::box_rect(&p, side, 8.0, pal.panel, pal.line_soft);
        let inner = side.shrink(1.0);
        let tall = side.height() + 44.0 + 28.0 > 980.0;
        // ---- head: title, second line, tools
        let head_pad_top = if tall { 13.0 } else { 10.0 };
        // the tabs of the open games above the head, which then needs less space at its top
        let strip_h = self.tab_strip(ui, inner);
        let inner = if strip_h > 0.0 { Rect::from_min_max(Pos2::new(inner.left(), inner.top() + strip_h - (head_pad_top - 10.0)), inner.max) } else { inner };
        let tools_w = 30.0 * 3.0 + 2.0 * 2.0;
        let title_x = inner.left() + 14.0;
        let title_w = inner.width() - 28.0 - 8.0 - tools_w;
        let title = format!("{} – {}", self.player_label("White"), self.player_label("Black"));
        let ev = self.game.header("Event").unwrap_or("").to_string();
        let date = self.game.header("Date").unwrap_or("").replace(".??", "");
        let res = self.game.header("Result").unwrap_or("").to_string();
        let sub: Vec<String> = [t_event(&ev), date, res].into_iter().filter(|v| !v.is_empty() && v != "?" && v != "????" && v != "*").collect();
        let sub = sub.join(", ");
        let tg = gfx::galley_lines(&p, &title, gfx::font(15.0, 600), pal.text, title_w, 19.5);
        let rows = tg.rows.len().min(2);
        let line_h = 19.5;
        let mut y = inner.top() + head_pad_top;
        let tg = if tg.rows.len() > 2 {
            // cut after two lines
            let mut s = title.clone();
            while s.chars().count() > 3 && gfx::galley_lines(&p, &(s.clone() + "…"), gfx::font(15.0, 600), pal.text, title_w, 19.5).rows.len() > 2 { s.pop(); }
            gfx::galley_lines(&p, &(s.trim_end().to_string() + "…"), gfx::font(15.0, 600), pal.text, title_w, 19.5)
        } else { tg };
        gfx::paint_lines(&p, title_x, y, line_h, 15.0, tg.clone(), pal.text);
        let title_rect = Rect::from_min_size(Pos2::new(title_x, y), Vec2::new(title_w, line_h * rows as f32));
        ui.interact(title_rect, ui.id().with("title-tip"), egui::Sense::hover()).on_hover_text(&title);
        y += line_h * rows as f32;
        let show_sub = !sub.is_empty() && side.height() + 44.0 + 28.0 > 700.0;
        if show_sub {
            y += 1.0;
            let f = gfx::font(12.0, 400);
            let s = gfx::ellipsize(&p, &sub, &f, title_w);
            gfx::text_in_line(&p, title_x, y, 17.0, &s, f, pal.faint);
            y += 17.0;
        }
        let head_bottom = (y + if tall { 6.0 } else { 4.0 }).max(inner.top() + head_pad_top + 30.0 + 4.0);
        let mut svg = std::mem::take(&mut self.svg);
        let mut kit = Kit { ui, pal: &pal, svg: &mut svg };
        let tx = inner.right() - 14.0 - tools_w;
        let ty = inner.top() + head_pad_top - 2.0;
        let mut act = None;
        let mut more_rect = Rect::NOTHING;
        for (i, (ic, tip)) in [("open", t("Open PGN (Ctrl+O)")), ("save", t("Save as PGN file (Ctrl+Shift+S)")), ("more", t("New game, Chess960, save to database, copy, Deep Analysis, repertoire"))].iter().enumerate() {
            let r = Rect::from_min_size(Pos2::new(tx + i as f32 * 32.0, ty), Vec2::splat(30.0));
            if i == 2 { more_rect = r; }
            if kit.icon_button(r, ("tool", i), ic, 18.0, pal.faint, 6.0, tip, true).clicked() { act = Some(i); }
        }
        let mut y = head_bottom;
        // ---- opening name
        if self.game.start_fen == START_FEN {
            if let Some(op) = crate::eco::classify_node(&self.game, self.game.current) {
                let f1 = gfx::font(12.0, 600);
                let ew = gfx::text_width(&p, &op.eco, f1.clone());
                gfx::text_in_line(&p, inner.left() + 14.0, y, 18.0, &op.eco, f1, pal.faint);
                let f2 = gfx::font(12.5, 400);
                let nm = gfx::ellipsize(&p, &op.name, &f2, inner.width() - 28.0 - ew - 8.0);
                gfx::text_in_line(&p, inner.left() + 14.0 + ew + 8.0, y, 18.0, &nm, f2, pal.muted);
                y += 18.0 + if tall { 10.0 } else { 7.0 };
            }
        }
        // ---- the followed live game
        y = self.live_bar(&mut kit, inner, y);
        // ---- lines being added to the repertoire
        y = self.rep_bar(&mut kit, inner, y);
        if self.in_analysis() {
            // ---- the comments, one of the three main parts of the app, directly under the game
            y = self.commentary_box(&mut kit, inner, side, y, tall);
            // ---- the engine panel, with the second engine below it
            y = self.engine_panel(&mut kit, inner, y, tall);
            y = self.engine2_panel(&mut kit, inner, y);
        } else {
            // ---- during a game, a match or training, its panel replaces the comments and the engines
            y = self.mode_panel(&mut kit, inner, y, tall);
        }
        // ---- tabs
        let tabs_top = y;
        let tab_h = if tall { 2.0 + 9.0 + 19.0 + 8.0 } else { 2.0 + 7.0 + 19.0 + 6.0 };
        gfx::hline(&p, inner.left(), inner.right(), tabs_top + tab_h - 1.0, pal.line_soft);
        let mut tx = inner.left() + 14.0;
        for (i, (tab, label)) in [(SideTab::Notation, t("Notation")), (SideTab::Tree, t("Opening tree")), (SideTab::Info, t("Game info"))].into_iter().enumerate() {
            let active = self.tab == tab;
            let f = gfx::font(13.0, if active { 600 } else { 400 });
            let w = gfx::text_width(&p, &label, f.clone()).ceil();
            let r = Rect::from_min_size(Pos2::new(tx, tabs_top), Vec2::new(w, tab_h));
            let resp = kit.hit(r, ("tab", i), true);
            gfx::text_in_line(&p, tx, tabs_top + if tall { 9.0 } else { 7.0 }, 19.0, &label, f, if active || resp.hovered() { pal.text } else { pal.muted });
            if active { p.rect_filled(Rect::from_min_max(Pos2::new(r.left(), r.bottom() - 2.0), r.max), 0.0, pal.text); }
            if resp.clicked() { self.tab = tab; }
            tx += w + 18.0;
        }
        // ---- nav bar at the bottom
        let nav_h = if tall { 3.0 + 34.0 + 3.0 } else { 3.0 + 32.0 + 3.0 };
        let nav = Rect::from_min_max(Pos2::new(inner.left(), inner.bottom() - nav_h - 1.0), inner.max);
        gfx::hline(&p, nav.left(), nav.right(), nav.top(), pal.line_soft);
        let (mut strip_h, mut graph_h) = self.review_heights(tall);
        // When the panel is too full to leave room for two rows of the notation, as on a long training page, the
        // accuracy strip and the graph are left out.
        if tabs_top + tab_h + TWO_ROWS > nav.top() - strip_h - graph_h { strip_h = 0.0; graph_h = 0.0; }
        let body = Rect::from_min_max(Pos2::new(inner.left(), tabs_top + tab_h), Pos2::new(inner.right(), (nav.top() - strip_h - graph_h).max(tabs_top + tab_h)));
        if strip_h + graph_h > 0.0 { self.review_panel(&mut kit, inner, nav.top(), tall); }
        let nav_act = self.nav_bar(&mut kit, nav, tall);
        drop(kit);
        self.svg = svg;
        match self.tab {
            SideTab::Notation => self.notation(ui, body),
            SideTab::Tree => self.tree_pane(ui, body),
            SideTab::Info => self.info_pane(ui, body),
        }
        match act { Some(0) => self.open_pgn_file(&ui.ctx().clone()), Some(1) => self.save_game(), Some(2) => self.open_game_menu(more_rect), _ => {} }
        match nav_act {
            Some("reset") => self.reset_board(),
            Some("first") => { self.board.cancel_anim(); let r = self.game.root; self.go_to(r); }
            Some("prev") => self.step(false),
            Some("next") => self.step(true),
            Some("last") => { self.board.cancel_anim(); let n = self.end_node(); self.go_to(n); }
            Some("flip") => self.flip(),
            Some("image") => { let at = ui.ctx().input(|i| i.pointer.interact_pos()).unwrap_or(Pos2::new(1300.0, 840.0)); self.open_diagram_menu(at); }
            Some("edit") => self.open_setup(),
            _ => {}
        }
    }

    fn engine_panel(&mut self, kit: &mut Kit, inner: Rect, top: f32, tall: bool) -> f32 {
        let pal = *kit.pal;
        let p = kit.painter();
        let head_h = if tall { 44.0 } else { 44.0 };
        let cy = top + head_h / 2.0;
        // switch
        let sw = Rect::from_min_size(Pos2::new(inner.left() + 14.0, (cy - 9.0).round()), Vec2::new(32.0, 18.0));
        let ctx = kit.ui.ctx().clone();
        // while a deep analysis runs: its lines at the position from which it started (the notation has the same
        // lines)
        let deep_view = self.deep.as_ref().map(|d| (d.root, d.lines.clone(), d.stats.clone()));
        let on = self.engine_on || deep_view.is_some();
        if kit.switch(sw, "engine-switch", self.engine_on, &t("Engine analysis on/off (Alt+F2)")).clicked() { self.toggle_engine(&ctx, None); }
        // name and stats
        let full = if self.engine.name.is_empty() { "rsengine".to_string() } else { self.engine.name.clone() };
        let name = match full.find(" (") { Some(i) if full.ends_with(')') => full[..i].to_string(), _ => full.clone() };
        let top_line = if let Some((_, l, _)) = &deep_view { l.first().cloned().flatten() } else if self.engine_on && self.search_node == Some(self.game.current) { self.lines.first().cloned().flatten() } else { None };
        let mut meta_x = sw.right() + 8.0;
        // up to the buttons for the number of lines, whose first 6px are empty
        let name_w = |x: f32| inner.right() - 12.0 - 58.0 - 8.0 - 66.0 - x;
        // where the name is too long, the version goes first
        let short_name = |n: &str, f: &egui::FontId, x: f32| {
            let s = if gfx::text_width(&p, n, f.clone()) > name_w(x) { n.rsplit_once(' ').map_or(n, |a| a.0) } else { n };
            gfx::ellipsize(&p, s, f, name_w(x))
        };
        // with the game over in this position there is nothing to calculate
        let over = self.game.outcome(self.game.current).is_some();
        if on {
            // the score of the best line, 17px semibold, centred in at least 56px
            let txt = match &top_line { Some(i) => engine::shown_score(i.cp, i.mate), None if over => "–".into(), None => "…".into() };
            let f = gfx::font(17.0, 600);
            let w = (gfx::text_width(&p, &txt, f.clone()) + 8.0).max(56.0);
            let er = Rect::from_min_size(Pos2::new(meta_x, cy - 13.35), Vec2::new(w, 26.7));
            let tw = gfx::text_width(&p, &txt, f.clone());
            gfx::text_in_line(&p, er.center().x - tw / 2.0, er.top() + 4.0, 18.7, &txt, f, pal.text);
            meta_x = er.right() + 8.0;
        }
        let stats = if let Some((_, _, st)) = &deep_view {
            // the number of positions goes when it would run under the buttons
            if gfx::text_width(&p, st, gfx::font(11.5, 400)) > name_w(meta_x) { st.split(" · ").next().unwrap_or("").to_string() } else { st.clone() }
        } else { match &top_line {
            Some(i) => {
                let mut v = vec![tv("depth {n}", &[("n", &i.depth.unwrap_or(0).to_string())])];
                if let Some(n) = i.nps.filter(|&n| n > 0) { v.push(if n >= 1_000_000 { format!("{} MN/s", crate::i18n::num(n as f64 / 1e6, 1)) } else { format!("{} kN/s", (n as f64 / 1000.0).round()) }); }
                // is there only one good move, or are several about as good? This needs two lines or more.
                let shown: Vec<Info> = if self.search_node == Some(self.game.current) { self.lines.iter().flatten().cloned().collect() } else { vec![] };
                match engine::move_difficulty(&shown, self.game.pos().turn == Side::W) {
                    Some(0) => v.push(t("only move")),
                    Some(n) => v.push(tn("{n} close move", "{n} close moves", n as i64, &[])),
                    None => {}
                }
                // the line must not run under the MultiPV buttons, so drop the speed first and then this note
                let avail = (inner.right() - 12.0 - 58.0 - 8.0 - 66.0 - 8.0) - meta_x;
                while v.len() > 1 && gfx::text_width(&p, &v.join(" · "), gfx::font(11.5, 400)) > avail {
                    let drop = if v.len() >= 3 && v[1].ends_with("N/s") { 1 } else { v.len() - 1 };
                    v.remove(drop);
                }
                v.join(" · ")
            }
            None if self.engine_on && !over => t("calculating…"),
            None => String::new(),
        } };
        if on {
            let name = short_name(&name, &gfx::font(12.5, 600), meta_x);
            let nr = gfx::text_in_line(&p, meta_x, cy - 17.3, 18.125, &name, gfx::font(12.5, 600), pal.text);
            kit.ui.interact(nr, kit.ui.id().with("eng-name"), egui::Sense::hover()).on_hover_text(&full);
            if !stats.is_empty() {
                let sr = gfx::text_in_line(&p, meta_x, cy + 1.8, 15.525, &stats, gfx::font(11.5, 400), pal.faint);
                if let Some(i) = &top_line {
                    let tip: Vec<String> = [i.seldepth.map(|d| tv("selective depth {seldepth}", &[("seldepth", &d.to_string())])), i.nodes.map(|n| tv("{n} nodes", &[("n", &crate::i18n::format_int(n as i64))]))].into_iter().flatten().collect();
                    if !tip.is_empty() { kit.ui.interact(sr, kit.ui.id().with("eng-stats"), egui::Sense::hover()).on_hover_text(tip.join(", ")); }
                }
            }
        } else {
            let name = short_name(&name, &gfx::font(13.5, 600), meta_x);
            gfx::text_in_line(&p, meta_x, cy - 18.0, 20.0, &name, gfx::font(13.5, 600), pal.text);
            if !stats.is_empty() { gfx::text_in_line(&p, meta_x, cy + 3.0, 15.5, &stats, gfx::font(11.5, 400), pal.faint); }
        }
        // buttons: explain, analyse game
        let ax = inner.right() - 12.0 - 28.0 * 2.0 - 2.0;
        let analyzing = self.run.is_some() || self.deep.is_some() || self.md.playout.is_some();
        for (i, (ic, tip)) in [("bulb", t("Explain the last move and the position (E)")), (if analyzing { "stop" } else { "analysis" }, if self.md.playout.is_some() { t("Stop playing out") } else if self.deep.is_some() { t("Stop Deep Analysis") } else if analyzing { t("Stop the analysis") } else { t("Analyze the whole game (report with accuracy)") })].iter().enumerate() {
            let r = Rect::from_min_size(Pos2::new(ax + i as f32 * 30.0, cy - 14.0), Vec2::splat(28.0));
            let enabled = i != 0 || self.explain.is_none();
            if kit.icon_button(r, ("eng-act", i), ic, 18.0, pal.faint, 6.0, tip, enabled).clicked() {
                if i == 0 { self.explain_current(&ctx); } else if self.md.playout.is_some() { self.mode_act(&ctx, "playout-stop"); } else if self.deep.is_some() { self.deep_click(); } else { self.analyze_game_click(); }
            }
        }
        // MultiPV − n +
        let mx = ax - 8.0 - 66.0;
        let mr = Rect::from_min_size(Pos2::new(mx, cy - 12.0), Vec2::new(66.0, 24.0));
        if kit.icon_button(Rect::from_min_size(Pos2::new(mr.left() + 2.0, mr.top() + 1.0), Vec2::splat(22.0)), "mpv-", "minus", 14.0, pal.faint, 6.0, &t("Fewer lines"), self.s.multipv > 1).clicked() { self.set_multipv(self.s.multipv - 1); }
        gfx::text_center(&p, Pos2::new(mr.left() + 2.0 + 22.0 + 1.0 + 8.0, cy), &self.s.multipv.to_string(), gfx::font(12.0, 600), pal.text);
        if kit.icon_button(Rect::from_min_size(Pos2::new(mr.left() + 2.0 + 22.0 + 1.0 + 16.0 + 1.0, mr.top() + 1.0), Vec2::splat(22.0)), "mpv+", "plus", 14.0, pal.faint, 6.0, &t("More lines"), self.s.multipv < 5).clicked() { self.set_multipv(self.s.multipv + 1); }
        let mut y = top + head_h;
        y = self.paint_progress(&p, inner, y);
        // the lines, or two buttons when the engine is off
        if !on {
            y += 2.0 + 2.0; // the padding of both
            if let Some(err) = self.engine_error.clone() {
                let g = gfx::galley_wrap(&p, &err, gfx::font(13.0, 400), pal.muted, inner.width() - 28.0);
                let h = g.size().y;
                p.galley(Pos2::new(inner.left() + 14.0, y), g, pal.muted);
                y += h + 8.0;
            }
            let (r1, rect1) = kit.button(Pos2::new(inner.left() + 14.0, y), 30.0, "cta-start", Some("play"), &t("Start analysis"), Some(&t("Alt+F2")), true, &t("Live engine analysis of the position on the board"));
            let can_game = self.game.mainline().len() > 1;
            let (r2, _) = kit.button(Pos2::new(rect1.right() + 8.0, y), 30.0, "cta-game", Some("analysis"), &t("Analyze game"), None, can_game,
                &if can_game { t("Analyze every move of the game: accuracy, mistakes, report") } else { t("Play or open a game first") });
            if r1.clicked() { self.toggle_engine(&ctx, Some(true)); }
            if r2.clicked() { self.analyze_game_click(); }
            y += 30.0 + 10.0 + 8.0;
        } else {
            y += 2.0;
            let line_h = if tall { 28.0 } else { 26.0 };
            y += 0.0;
            let lines: Vec<Info> = if let Some((_, l, _)) = &deep_view { l.iter().flatten().cloned().collect() } else if self.search_node == Some(self.game.current) { self.lines.iter().flatten().cloned().collect() } else { vec![] };
            let over = if deep_view.is_none() { self.game.outcome(self.game.current) } else { None };
            if let Some(o) = &over {
                let txt = tv("Game over: {result} ({reason})", &[("result", o.result), ("reason", &crate::i18n::reason_text(o.reason))]);
                let g = gfx::galley_wrap(&p, &txt, gfx::font(13.0, 400), pal.text, inner.width() - 28.0);
                let h = g.size().y;
                p.galley(Pos2::new(inner.left() + 14.0, y + 6.0), g, pal.text);
                y += h + 12.0;
            } else if lines.is_empty() {
                gfx::text_in_line(&p, inner.left() + 14.0, y, line_h, &t("Calculating…"), gfx::font(13.0, 400), pal.muted);
                y += line_h;
            }
            let pos = match &deep_view { Some((r, _, _)) => self.game.node(*r).pos, None => *self.game.pos() };
            let start_ply = (pos.fullmove as usize - 1) * 2 + if pos.turn == Side::B { 1 } else { 0 };
            let mut play: Option<(Vec<String>, usize)> = None;
            let mut hover_pv: Option<(Vec<String>, usize)> = None;
            let mut toggle: Option<usize> = None;
            let mut ask_at: Option<(Vec<String>, Pos2)> = None;
            let lines = if over.is_some() { vec![] } else { lines };
            for (idx, l) in lines.iter().enumerate().take(5) {
                // A line of the engine: 26 or 28 high, with the score right-aligned in 44px and the moves cut with
                // "…". An open line is wrapped and shown whole, with a line height of 23px.
                let open = self.open_lines.contains(&idx);
                let row_x = inner.left() + 8.0;
                let row_w = inner.width() - 16.0;
                let maxx = row_x + row_w - 4.0 - 24.0 - 8.0;
                let x0 = row_x + 6.0 + 44.0 + 8.0;
                let pv_rows = if open { self.pv_rows(&p, &pos, &l.pv, maxx - x0) } else { 1 };
                let row_h = if open { 8.0 + 23.0 * pv_rows as f32 } else { line_h };
                let row = Rect::from_min_size(Pos2::new(row_x, y), Vec2::new(row_w, row_h));
                let hov = kit.ui.rect_contains_pointer(row);
                if hov { gfx::fill_rect(&p, row, 4.0, pal.panel2); }
                let sc = engine::shown_score(l.cp, l.mate);
                let sf = gfx::font(12.5, if idx == 0 { 600 } else { 500 });
                let sw_ = gfx::text_width(&p, &sc, sf.clone());
                let sy = if open { y + 4.0 + 2.0 } else { y + (line_h - 15.625) / 2.0 };
                gfx::text_in_line(&p, row.left() + 6.0 + 44.0 - 2.0 - sw_, sy, 15.625, &sc, sf, if idx == 0 { pal.text } else { pal.muted });
                // the caret that opens or closes the line, visible while the row is hovered or open
                let cr = Rect::from_min_size(Pos2::new(row.right() - 4.0 - 24.0, if open { y + 4.0 } else { y + (line_h - 24.0) / 2.0 }), Vec2::splat(24.0));
                let cresp = kit.hit(cr, ("caret", idx), true).on_hover_text(if open { t("Show one line") } else { t("Show the whole line") });
                if hov || open || cresp.hovered() {
                    let a = if cresp.hovered() { 1.0 } else { 0.75 };
                    let c = cr.center();
                    let d = 3.5;
                    let pts = if open { [Pos2::new(c.x - d, c.y + d / 2.0), Pos2::new(c.x, c.y - d / 2.0), Pos2::new(c.x + d, c.y + d / 2.0)] } else { [Pos2::new(c.x - d, c.y - d / 2.0), Pos2::new(c.x, c.y + d / 2.0), Pos2::new(c.x + d, c.y - d / 2.0)] };
                    p.line(pts.to_vec(), egui::Stroke::new(1.6, theme::with_alpha(pal.muted, a)));
                }
                if cresp.clicked() { toggle = Some(idx); }
                let mut x = x0;
                let mut ly = if open { y + 4.0 } else { y };
                let lh_ = if open { 23.0 } else { line_h };
                let mut pp = pos;
                let ell = gfx::text_width(&p, "…", gfx::font(13.0, 400));
                let mut cut = false;
                let max_moves = if open { 64 } else { 14 };
                for (i, u) in l.pv.iter().take(max_moves).enumerate() {
                    let Some(m) = pp.move_from_uci(u) else { break };
                    let ply = start_ply + i;
                    let num = if ply % 2 == 0 { Some(format!("{}.", ply / 2 + 1)) } else if i == 0 { Some(format!("{}…", ply / 2 + 1)) } else { None };
                    let san = local_san(&pp.to_san(&m));
                    let f = gfx::font(13.0, 400);
                    let w = gfx::text_width(&p, &san, f.clone()) + 4.0;
                    if let Some(n) = num {
                        let nf = gfx::font(12.0, 400);
                        let nw = gfx::text_width(&p, &n, nf.clone());
                        let gap = if i > 0 && x > x0 { 6.0 } else { 0.0 };
                        // a number stays together with its move when the line wraps
                        if open && x + gap + nw + 2.0 + w > maxx && x > x0 { x = x0; ly += lh_; }
                        else { x += gap; }
                        if !open && x + nw > maxx { cut = true; break; }
                        gfx::text_in_line(&p, x, ly, lh_, &n, nf, pal.faint);
                        x += nw + 2.0;
                    } else if open && x + w > maxx && x > x0 { x = x0; ly += lh_; }
                    // leave room for "…" when more moves follow
                    let last = i + 1 >= l.pv.len().min(max_moves);
                    if !open && x + w + if last { 0.0 } else { ell } > maxx { cut = true; break; }
                    let mr = Rect::from_min_size(Pos2::new(x, ly), Vec2::new(w, lh_ + 2.0));
                    let resp = kit.hit(mr, ("pv", idx, i), true);
                    if resp.hovered() { gfx::fill_rect(&p, mr.shrink2(Vec2::new(0.0, 4.0)), 3.0, pal.panel3); hover_pv = Some((l.pv.clone(), i)); }
                    gfx::text_in_line(&p, x + 2.0, ly, lh_, &san, f, pal.text);
                    if resp.clicked() { play = Some((l.pv.clone(), i)); }
                    if resp.secondary_clicked() && deep_view.is_none() { ask_at = Some((l.pv[..=i].to_vec(), resp.interact_pointer_pos().unwrap_or(mr.center()))); }
                    x += w;
                    pp = pp.apply(&m);
                }
                if cut && x + ell <= maxx + 24.0 { gfx::text_in_line(&p, x, y, line_h, "…", gfx::font(13.0, 400), pal.muted); }
                y += row_h;
            }
            y += 8.0;
            if let Some(i) = toggle { if !self.open_lines.remove(&i) { self.open_lines.insert(i); } }
            // the board shows the line up to the move under the mouse
            if let Some((pv, upto)) = &hover_pv {
                let mut pp = pos;
                let mut lm = None;
                for u in pv.iter().take(upto + 1) { let Some(m) = pp.move_from_uci(u) else { break }; lm = Some((m.from, m.to)); pp = pp.apply(&m); }
                if self.pv_preview.as_ref().map(|x| x.0.to_fen()) != Some(pp.to_fen()) { kit.ui.ctx().request_repaint(); }
                self.pv_preview = Some((pp, lm));
            } else if play.is_none() && self.pv_preview.is_some() { kit.ui.ctx().request_repaint(); }
            if let (Some((pv, upto)), Some((root, _, _))) = (&play, &deep_view) {
                // a move of a deep analysis line: go to it in the notation, as far as the tree has it
                let mut n = *root;
                for u in pv.iter().take(upto + 1) { match self.game.node(n).children.iter().find(|&&c| self.game.node(c).uci == *u) { Some(&c) => n = c, None => break } }
                self.go_to(n);
            } else if let Some((pv, upto)) = play.as_ref().filter(|_| self.why_pick) {
                self.why_ask(self.game.current, pv[..=*upto].to_vec());
            } else if let Some((pv, upto)) = play {
                let mut node = self.game.current;
                self.snapshot();
                for u in pv.iter().take(upto + 1) { match self.game.play_uci(u, node) { Some(n) => node = n, None => break } }
                self.game.go_to(node);
                self.changed(true);
            }
            if let Some((line, at)) = ask_at { self.why_menu(line, at, true); }
        }
        y
    }

    /// How many rows a line of the engine takes when it is shown whole (wrapped in the same way as when it is
    /// painted)
    fn pv_rows(&self, p: &egui::Painter, pos: &crate::chess::position::Position, pv: &[String], width: f32) -> usize {
        let start_ply = (pos.fullmove as usize - 1) * 2 + if pos.turn == Side::B { 1 } else { 0 };
        let mut pp = *pos;
        let (mut x, mut rows) = (0.0f32, 1usize);
        for (i, u) in pv.iter().take(64).enumerate() {
            let Some(m) = pp.move_from_uci(u) else { break };
            let ply = start_ply + i;
            let w = gfx::text_width(p, &local_san(&pp.to_san(&m)), gfx::font(13.0, 400)) + 4.0;
            let num = if ply % 2 == 0 { Some(format!("{}.", ply / 2 + 1)) } else if i == 0 { Some(format!("{}…", ply / 2 + 1)) } else { None };
            if let Some(n) = num {
                let nw = gfx::text_width(p, &n, gfx::font(12.0, 400));
                let gap = if i > 0 && x > 0.0 { 6.0 } else { 0.0 };
                if x + gap + nw + 2.0 + w > width && x > 0.0 { x = 0.0; rows += 1; } else { x += gap; }
                x += nw + 2.0;
            } else if x + w > width && x > 0.0 { x = 0.0; rows += 1; }
            x += w;
            pp = pp.apply(&m);
        }
        rows
    }

    fn nav_bar(&mut self, kit: &mut Kit, nav: Rect, tall: bool) -> Option<&'static str> {
        let pal = *kit.pal;
        let p = kit.painter();
        let btn_h = if tall { 34.0 } else { 32.0 };
        let items: [Option<(&'static str, String)>; 11] = [
            Some(("reset", t("Reset the board to the starting position (Ctrl+Z brings the game back)"))), None,
            Some(("first", t("Start (Home)"))), Some(("prev", t("Back (←)"))), Some(("next", t("Forward (→)"))), Some(("last", t("End (End)"))), None,
            Some(("flip", t("Flip board (Ctrl+F)"))), Some(("edit", t("Set up a position: place pieces, or paste a FEN or a PGN"))), Some(("image", t("Board diagram: save as SVG or copy as an image"))), None,
        ];
        let items: Vec<&Option<(&'static str, String)>> = items.iter().take(10).collect();
        let content = Rect::from_min_max(Pos2::new(nav.left() + 8.0, nav.top() + 1.0 + 3.0), Pos2::new(nav.right() - 8.0, nav.top() + 1.0 + 3.0 + btn_h));
        // 8 buttons, at most 48 wide, and 2 separators (1px with margins of 4px), spread over the width
        let n_btn = items.iter().filter(|x| x.is_some()).count() as f32;
        let n_sep = items.len() as f32 - n_btn;
        let free = content.width() - n_sep * 9.0;
        let bw = (free / n_btn).min(48.0);
        let gap = (content.width() - n_btn * bw - n_sep * 9.0) / (items.len() as f32 - 1.0);
        let mut x = content.left();
        let mut out = None;
        let cur = self.game.current;
        for it in items {
            match it {
                Some((ic, tip)) => {
                    let r = Rect::from_min_size(Pos2::new(x, content.top()), Vec2::new(bw, btn_h));
                    let enabled = true;
                    let _ = cur;
                    if kit.icon_button(r, ("nav", *ic), ic, 19.0, pal.faint, 4.0, tip, enabled).clicked() { out = Some(*ic); }
                    x += bw + gap;
                }
                None => {
                    gfx::vline(&p, (x + 4.0).round(), content.center().y - 9.0, content.center().y + 9.0, pal.line_soft);
                    x += 9.0 + gap;
                }
            }
        }
        out
    }

    // ------------------------------------------------------------------ notation (table)

    fn notation(&mut self, ui: &mut egui::Ui, full: Rect) {
        let pal = self.pal;
        // When a broadcast is followed but a move other than the newest one is shown, a bar under the moves leads
        // back ("Back to the live move").
        let away = self.live_tip().is_some_and(|n| n != self.game.current);
        let body = if away { Rect::from_min_max(full.min, Pos2::new(full.right(), full.bottom() - 38.0)) } else { full };
        if away {
            let r = Rect::from_min_max(Pos2::new(full.left(), full.bottom() - 38.0), full.max);
            let resp = ui.interact(r, ui.id().with("live-back-bar"), egui::Sense::click());
            let p = ui.painter();
            p.rect_filled(r, 0.0, if resp.hovered() { pal.panel2 } else { pal.panel });
            gfx::hline(p, r.left(), r.right(), r.top(), pal.line_soft);
            let label = t("Back to the live move");
            let f = gfx::font(13.0, 600);
            let w = gfx::text_width(p, &label, f.clone());
            gfx::text_in_line(p, r.center().x - w / 2.0, r.top(), r.height(), &label, f, pal.text);
            if resp.hovered() { ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
            if resp.clicked() { self.live_jump(); }
        }
        let mut child = ui.new_child(egui::UiBuilder::new().max_rect(body).layout(egui::Layout::top_down(egui::Align::Min)));
        child.set_clip_rect(body);
        let mut goto: Option<NodeId> = None;
        let mut menu_req: Option<(NodeId, Pos2)> = None;
        if self.notation_rect != body { self.notation_rect = body; self.scroll_to_current = true; }
        let scroll_to = std::mem::take(&mut self.scroll_to_current);
        self.game.unfold_current();
        // Ctrl+mouse wheel: the next text size of the list in Settings → Appearance
        if ui.rect_contains_pointer(body) {
            let turned = ui.input(|i| i.zoom_delta()).ln();
            if turned != 0.0 {
                let kept = ui.id().with("notation-zoom");
                let sum = ui.data(|d| d.get_temp::<f32>(kept)).unwrap_or(0.0) + turned;
                let step = sum.abs() >= 0.15;
                ui.data_mut(|d| d.insert_temp(kept, if step { 0.0 } else { sum }));
                if let Some(z) = step.then(|| next_zoom(self.s.notation_zoom, sum > 0.0)).flatten() { self.s.notation_zoom = z; self.s.save(); self.scroll_to_current = true; }
            }
        }
        let page = std::mem::take(&mut self.note_page) * (body.height() - 40.0).max(40.0);
        let zoom = self.s.notation_zoom.clamp(70, 200) as f32 / 100.0;
        egui::ScrollArea::vertical().id_salt("notation").auto_shrink([false, false]).show(&mut child, |ui| {
            if page != 0.0 { ui.scroll_with_delta(Vec2::new(0.0, -page)); }
            let w = body.width();
            let row_h = 28.0 * zoom;
            let num_w = 44.0;
            let cell_w = ((w - num_w) / 2.0).floor();
            // "text": the moves follow each other like words, as in a book, instead of one move pair to a row
            let text = self.s.notation_style == "text";
            let (tl, tr) = (14.0, w - 14.0);
            let mut tx = tl;
            let p = ui.painter().clone();
            let marks = |n: &crate::chess::game::Node| n.nags.iter().filter_map(|&g| crate::chess::game::nag_symbol(g)).map(|s| gfx::text_width(&p, s, gfx::font(14.5 * zoom, 700)) + 2.0).sum::<f32>();
            let origin = ui.cursor().min;
            let mut y = origin.y;
            let start_ply = self.game.start_ply();
            let mut node = self.game.node(self.game.root).children.first().copied();
            let tip = self.live_tip();
            let mut open = false;
            let mut cur_rect: Option<Rect> = None;
            let fnum = gfx::font(12.0 * zoom, 400);
            let mut cells: Vec<(NodeId, Rect)> = vec![];
            let root_comment = self.game.node(self.game.root).comment.clone();
            if !root_comment.is_empty() {
                let g = gfx::galley_wrap(&p, &root_comment, gfx::font(13.0 * zoom, 400), pal.muted, w - 54.0 - 14.0);
                let h = g.size().y + 12.0;
                p.galley(Pos2::new(origin.x + 54.0, y + 5.0), g, pal.muted);
                y += h;
            }
            // the training question at the start
            if let Some(q) = &self.game.node(self.game.root).quiz {
                let label = format!("{}: {}", t("Question"), quiz::quiz_label(q, self.game.node(self.game.root).pos.turn));
                let g = gfx::galley_wrap(&p, &label, gfx::font(13.0 * zoom, 400), pal.text, w - 54.0 - 14.0);
                let h = g.size().y + 12.0;
                p.galley(Pos2::new(origin.x + 54.0, y + 5.0), g, pal.text);
                y += h;
            }
            while let Some(id) = node {
                let ply = start_ply + self.game.ply(id) - 1;
                let white = ply % 2 == 0;
                if text {
                    let n = self.game.node(id);
                    let num = if white { format!("{}.", ply / 2 + 1) } else if !open { format!("{}…", ply / 2 + 1) } else { String::new() };
                    let nw = if num.is_empty() { 0.0 } else { gfx::text_width(&p, &num, fnum.clone()) + 3.0 };
                    let mw = gfx::text_width(&p, &local_san(&n.san), gfx::font(14.5 * zoom, 600)) + marks(n) + 8.0;
                    if tx + nw + mw > tr && tx > tl { tx = tl; y += row_h; }
                    if nw > 0.0 { gfx::text_in_line(&p, origin.x + tx + 4.0, y, row_h, &num, fnum.clone(), pal.faint); }
                    cells.push((id, Rect::from_min_size(Pos2::new(origin.x + tx + nw, y + 2.0), Vec2::new(mw, row_h - 4.0))));
                    tx += nw + mw + if white { 1.0 } else { 7.0 };
                    open = true;
                } else if white || !open {
                    gfx::text_in_line(&p, origin.x + num_w - 10.0 - gfx::text_width(&p, &(ply / 2 + 1).to_string(), fnum.clone()), y, row_h, &(ply / 2 + 1).to_string(), fnum.clone(), pal.faint);
                }
                if !text && !white && !open {
                    gfx::text_in_line(&p, origin.x + num_w + 4.0 + 10.0, y, row_h, "…", gfx::font(14.5 * zoom, 400), pal.faint);
                }
                if !text {
                    let x = origin.x + num_w + if white { 0.0 } else { cell_w };
                    let r = Rect::from_min_size(Pos2::new(x + 4.0, y), Vec2::new(cell_w - 8.0, row_h));
                    cells.push((id, r));
                    if white { open = true; } else { open = false; y += row_h; }
                }
                let n = self.game.node(id);
                let at_tip = tip == Some(id);
                let has_extra = !n.pre_comment.is_empty() || !n.comment.is_empty() || n.quiz.is_some() || n.nags.contains(&edit::DIAGRAM_NAG) || self.game.node(n.parent.unwrap()).children.len() > 1 && self.game.node(n.parent.unwrap()).children[0] == id
                    || at_tip && !n.children.is_empty();
                if has_extra {
                    if text { tx = tl; open = false; y += row_h; }
                    if open {
                        gfx::text_in_line(&p, origin.x + num_w + cell_w + 4.0 + 10.0, y, row_h, "…", gfx::font(14.5 * zoom, 400), pal.faint);
                        open = false;
                        y += row_h;
                    }
                    y = self.extra_box(ui, &p, origin.x, y, w, id, zoom, &mut goto);
                }
                // the main line ends at the newest live move; what follows are the user's own tries
                node = if at_tip { None } else { self.game.node(id).children.first().copied() };
            }
            if open && (!text || tx > tl) { y += row_h; }
            // the cells of the moves, drawn after the layout so that the marks for hover and the current move lie
            // under the text
            for (id, r) in &cells {
                let resp = ui.interact(*r, ui.id().with(("mv", *id)), egui::Sense::click()); crate::a11y::named(&resp);
                let current = *id == self.game.current;
                if current { gfx::fill_rect(&p, *r, 5.0, pal.accent_soft); cur_rect = Some(*r); }
                else if resp.hovered() { gfx::fill_rect(&p, *r, 5.0, pal.panel2); }
                if resp.hovered() { ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
                if resp.clicked() { goto = Some(*id); }
                if resp.secondary_clicked() { menu_req = Some((*id, resp.interact_pointer_pos().unwrap_or(r.center()))); }
                let n = self.game.node(*id);
                let f = gfx::font(14.5 * zoom, if current { 600 } else { 500 });
                let mut x = r.left() + if text { 4.0 } else { 10.0 };
                let san = local_san(&n.san);
                critical_frame(&p, &pal, Rect::from_min_size(Pos2::new(x - 4.0, r.top() + 3.0), Vec2::new(gfx::text_width(&p, &san, f.clone()) + 8.0, r.height() - 6.0)), n.critical, &resp);
                let sr = gfx::text_in_line(&p, x, r.top(), r.height(), &san, f, pal.text);
                x = sr.right() + if n.critical > 0 { 5.0 } else { 2.0 };
                for &g in &n.nags {
                    if let Some(sym) = crate::chess::game::nag_symbol(g) {
                        // annotation symbols: bold, 1px further to the right
                        let c = nag_color(&pal, g);
                        let rr = gfx::text_in_line(&p, x + 1.0, r.top(), r.height(), sym, gfx::font(14.5 * zoom, 700), c);
                        x = rr.right() + 2.0;
                    }
                }
                if text { continue; }
                if self.is_book(*id) {
                    let mut kit = Kit { ui, pal: &pal, svg: &mut self.svg };
                    kit.icon("book", Pos2::new(x + 3.0 + 6.0, r.center().y), 12.0, theme::with_alpha(pal.faint, 0.7));
                    x += 3.0 + 12.0 + 2.0;
                }
                if self.s.show_clocks {
                    let c = n.time_text();
                    if !c.is_empty() {
                        let f = gfx::font(11.5 * zoom, 400);
                        let cw = gfx::text_width(&p, &c, f.clone());
                        gfx::text_in_line(&p, (r.right() - 8.0 - cw).max(x + 6.0), r.top(), r.height(), &c, f, pal.faint);
                    }
                }
            }
            // the result
            let res = self.game.header("Result").unwrap_or("*").to_string();
            if res != "*" && !res.is_empty() {
                gfx::hline(&p, origin.x, origin.x + w, y, pal.line_soft);
                let txt = if res == "1/2-1/2" { "½–½".to_string() } else { res.replacen('-', "–", 1) };
                gfx::text_in_line(&p, origin.x + w / 2.0 - gfx::text_width(&p, &txt, gfx::font(14.5, 600)) / 2.0, y + 10.0, 21.0, &txt, gfx::font(14.5, 600), pal.muted);
                y += 41.0;
            }
            if self.game.node(self.game.root).children.is_empty() {
                // for an empty notation: a short hint and four shortcuts, which do nothing useful in a game or an exercise
                let keys = self.in_analysis();
                let x = origin.x + 14.0 + 6.0;
                let mut yy = y + 12.0 + 8.0;
                let g = gfx::galley_lines(&p, &t("Make a move on the board; the notation appears here."), gfx::font(13.0, 400), pal.muted, w - 40.0, 20.0);
                let rows = g.rows.len() as f32;
                gfx::paint_lines(&p, x, yy, 20.0, 13.0, g, pal.muted);
                yy += rows * 20.0 + 12.0 - 1.0;
                for (k, label) in [("Ctrl+V", t("Paste PGN or FEN")), ("Ctrl+O", t("Open a PGN file")), ("Alt+F2", t("Start the engine")), ("F1", t("All shortcuts"))].into_iter().filter(|_| keys) {
                    let k = &crate::i18n::keys(k.to_string());
                    let kr = Rect::from_min_size(Pos2::new(x, (yy + 0.5).round()), Vec2::new(64.0, 19.0));
                    gfx::fill_rect(&p, kr, 4.0, pal.panel2);
                    let kf = gfx::mono(11.0);
                    let kw = gfx::text_width(&p, k, kf.clone());
                    gfx::text_in_line(&p, kr.center().x - kw / 2.0, kr.top() + 1.0, 16.5, k, kf, pal.muted);
                    gfx::text_in_line(&p, x + 64.0 + 10.0, yy, 20.0, &label, gfx::font(13.0, 400), pal.muted);
                    yy += 27.67;
                }
                y = yy;
            }
            y += 10.0;
            ui.allocate_rect(Rect::from_min_max(origin, Pos2::new(origin.x + w, y)), egui::Sense::hover());
            // at the starting position the list goes back to its first line
            if scroll_to && self.game.current == self.game.root { cur_rect = Some(Rect::from_min_size(origin, Vec2::new(1.0, row_h))); }
            if scroll_to { if let Some(r) = cur_rect { ui.scroll_to_rect(r.expand2(Vec2::new(0.0, row_h)), None); } }
        });
        if let Some(id) = goto { self.go_to(id); }
        if let Some((id, at)) = menu_req { self.open_move_menu(id, at); }
    }

    /// A comment, or the variations after a move of the main line, across the whole width
    fn extra_box(&mut self, ui: &mut egui::Ui, p: &egui::Painter, x0: f32, y0: f32, w: f32, id: NodeId, zoom: f32, goto: &mut Option<NodeId>) -> f32 {
        let pal = self.pal;
        let left = x0 + 54.0;
        let max_w = w - 54.0 - 14.0;
        let fs = 13.0 * zoom;
        let lh = (fs * 1.65).round();
        let mut y = y0 + 5.0;
        // the background of the band is drawn after measuring
        let mut ops: Vec<(Pos2, String, egui::FontId, Color32, Option<NodeId>)> = vec![];
        let n = self.game.node(id).clone();
        let para = |txt: &str, c: Color32, ops: &mut Vec<(Pos2, String, egui::FontId, Color32, Option<NodeId>)>, y: &mut f32| {
            let g = gfx::galley_wrap(p, txt, gfx::italic(fs, 400), c, max_w);
            let rows = g.rows.len().max(1) as f32;
            ops.push((Pos2::new(left, *y), txt.to_string(), gfx::italic(fs, 400), c, None));
            *y += lh * rows;
        };
        if !n.pre_comment.is_empty() { para(&n.pre_comment, pal.muted, &mut ops, &mut y); }
        if !n.comment.is_empty() { para(&n.comment, pal.muted, &mut ops, &mut y); }
        // a training question for the position after the move: the tag "Question" and its text
        let mut quiz_tag: Option<(Rect, String)> = None;
        if let Some(q) = &n.quiz {
            let tag = t("Question");
            let tf = gfx::font(11.0 * zoom, 600);
            let tw = gfx::text_width(p, &tag, tf.clone()) + 10.0;
            let label = quiz::quiz_label(q, n.pos.turn);
            let g = gfx::galley_wrap(p, &label, gfx::font(fs, 400), pal.text, max_w - tw - 6.0);
            let rows = g.rows.len().max(1) as f32;
            let th = (11.0 * zoom * 1.4).round();
            quiz_tag = Some((Rect::from_min_size(Pos2::new(left, y + (lh - th) / 2.0), Vec2::new(tw, th)), tag));
            ops.push((Pos2::new(left + tw + 6.0, y), label, gfx::font(fs, 400), pal.text, None));
            y += lh * rows;
        }
        let mut boards: Vec<(NodeId, Rect)> = vec![];   // the diagrams after moves
        let side = (DIAGRAM_SIDE * zoom).min(max_w).round();
        if n.nags.contains(&edit::DIAGRAM_NAG) {
            boards.push((id, Rect::from_min_size(Pos2::new(left, y + 4.0), Vec2::splat(side))));
            y += side + 8.0;
        }
        let parent = n.parent.unwrap();
        let mut alts: Vec<NodeId> = if self.game.node(parent).children[0] == id { self.game.node(parent).children[1..].to_vec() } else { vec![] };
        if self.live_tip() == Some(id) { alts.extend(self.game.node(id).children.iter().copied()); }
        let mut chips: Vec<(NodeId, Pos2, String)> = vec![];   // "+12" after the first move of a folded variation
        let mut folds: Vec<(NodeId, f32)> = vec![];   // the arrows in the margin, with the top of their line
        for alt in alts {
            // a variation as running text
            let mut toks: Vec<(String, Option<NodeId>, u8, usize)> = vec![];
            self.inline_tokens(alt, true, 1, &mut toks);
            let mut x = left;
            y += 1.0;
            if self.game.node(alt).folded || self.game.moves_after(alt) >= FOLD_ARROW_FROM { folds.push((alt, y)); }
            let mut line_y = y;
            let space = gfx::text_width(p, " ", gfx::font(fs, 400));
            let mut in_mv = false;
            for (txt, nid, kind, depth) in toks {
                if kind == 2 {
                    // a comment has its own line or lines, in italics and muted
                    if x > left { line_y += lh; }
                    let f = gfx::italic(fs, 400);
                    let rows = gfx::galley_wrap(p, &txt, f.clone(), pal.muted, max_w - 8.0).rows.len().max(1) as f32;
                    ops.push((Pos2::new(left + 4.0, line_y), txt.clone(), f, pal.muted, None));
                    line_y += lh * rows;
                    x = left;
                    continue;
                }
                if kind == BOARD {
                    if x > left { line_y += lh; }
                    boards.extend(nid.map(|n| (n, Rect::from_min_size(Pos2::new(left, line_y + 4.0), Vec2::splat(side)))));
                    line_y += side + 8.0;
                    x = left;
                    continue;
                }
                let f = gfx::font(fs, 400);
                let tw = gfx::text_width(p, &txt, f.clone());
                // a move with its number and 3px of padding, and a space after it; "(" stays with the next move
                let paren = txt == "(" || txt == ")";
                let starts_mv = !paren && (kind == 1 || kind == FOLD || (nid.is_some() && !in_mv));
                let need = tw + if starts_mv { 3.0 } else { 0.0 };
                if x + need > left + max_w && x > left { x = left; line_y += lh; }
                if starts_mv { x += 3.0; }
                // the moves of the variation are muted; numbers and nested variations are fainter still
                let c = if kind == FOLD { pal.muted } else if kind == 1 || depth > 1 { pal.faint } else if nid.is_some() { pal.muted } else { pal.faint };
                if kind == FOLD { chips.extend(nid.map(|n| (n, Pos2::new(x, line_y), txt.clone()))); x += tw + 3.0 + space; continue; }
                ops.push((Pos2::new(x, line_y), txt.clone(), f, c, nid));
                x += tw;
                if kind == 1 && !paren { in_mv = true; }
                else if nid.is_some() { x += 3.0 + space; in_mv = false; }
                else if txt == ")" { x += space; }
            }
            if x == left && line_y > y { line_y -= lh; }
            y = line_y + lh + 1.0;
        }
        y += 7.0;
        let band = Rect::from_min_max(Pos2::new(x0, y0), Pos2::new(x0 + w, y));
        p.rect_filled(band, 0.0, pal.panel);
        gfx::hline(p, x0, x0 + w, y0, pal.line_soft);
        gfx::hline(p, x0, x0 + w, y - 1.0, pal.line_soft);
        if let Some((r, tag)) = quiz_tag {
            gfx::fill_rect(p, r, 4.0, pal.panel2);
            gfx::text_center(p, r.center(), &tag, gfx::font(11.0 * zoom, 600), pal.muted);
            ui.interact(r, ui.id().with(("quiz-tag", id)), egui::Sense::hover()).on_hover_text(t("Training question: ⋯ menu → Solve the training questions"));
        }
        for (nid, r) in boards {
            if !ui.is_rect_visible(r) { continue; }
            let nd = self.game.node(nid);
            let (pos, last) = (nd.pos.clone(), nd.mv.map(|m| (m.from, m.to)));
            let (flip, style) = (self.flipped, self.s.piece_style.clone());
            let (light, dark) = theme::board_colors(&self.s.board_theme);
            let key = format!("nd-{}-{last:?}-{flip}-{style}-{}", pos.to_fen(), self.s.board_theme);
            let tex = self.svg.get(ui.ctx(), &key, || crate::printdoc::board_svg(&pos, last, flip, &style, (&extras::hex(light), &extras::hex(dark)), "#ded250"), r.size());
            if let Some(tex) = tex { gfx::paint_texture(p, &tex, r, Color32::WHITE); }
            let resp = ui.interact(r, ui.id().with(("diagram", nid)), egui::Sense::click()); crate::a11y::named(&resp);
            if resp.hovered() { ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
            if resp.clicked() { *goto = Some(nid); }
            if resp.secondary_clicked() { let at = resp.interact_pointer_pos().unwrap_or(r.center()); self.open_move_menu(nid, at); }
        }
        let mut toggle: Option<NodeId> = None;
        for (alt, ly) in folds {
            let folded = self.game.node(alt).folded;
            let r = Rect::from_min_size(Pos2::new(left - 22.0, ly), Vec2::new(18.0, lh));
            let mut kit = Kit { ui: &mut *ui, pal: &pal, svg: &mut self.svg };
            let resp = kit.hit(r, ("fold", alt), true).on_hover_text(if folded { t("Unfold variation") } else { t("Fold variation") });
            kit.icon(if folded { "next" } else { "caret" }, r.center(), 13.0, if resp.hovered() { pal.text } else { pal.faint });
            if resp.clicked() { toggle = Some(alt); }
        }
        for (alt, pos, txt) in chips {
            let f = gfx::font(fs, 400);
            let r = Rect::from_min_size(Pos2::new(pos.x - 3.0, pos.y + 2.0), Vec2::new(gfx::text_width(p, &txt, f.clone()) + 6.0, lh - 4.0));
            let hidden = self.game.moves_after(alt) as i64;
            let resp = ui.interact(r, ui.id().with(("fold-chip", alt)), egui::Sense::click()).on_hover_text(tn("{n} hidden move; click to unfold", "{n} hidden moves; click to unfold", hidden, &[]));
            crate::a11y::named(&resp);
            gfx::fill_rect(p, r, 4.0, if resp.hovered() { pal.panel3 } else { pal.panel2 });
            if resp.hovered() { ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
            gfx::text_in_line(p, pos.x, pos.y, lh, &txt, f, if resp.hovered() { pal.text } else { pal.muted });
            if resp.clicked() { toggle = Some(alt); }
        }
        if let Some(alt) = toggle { self.toggle_fold(alt); }
        for (pos, txt, f, c, nid) in ops {
            if let Some(nid) = nid {
                let g = gfx::galley(p, &txt, f.clone(), c);
                let r = Rect::from_min_size(Pos2::new(pos.x - 3.0, pos.y + 1.0), Vec2::new(g.size().x + 6.0, lh - 2.0));
                let resp = ui.interact(r, ui.id().with(("vmv", nid)), egui::Sense::click()); crate::a11y::named(&resp);
                let current = nid == self.game.current;
                if current { gfx::fill_rect(p, r, 4.0, pal.accent_soft); }
                else if resp.hovered() { gfx::fill_rect(p, r, 4.0, pal.panel2); }
                if resp.hovered() { ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
                if resp.clicked() { *goto = Some(nid); }
                if resp.secondary_clicked() { let at = resp.interact_pointer_pos().unwrap_or(r.center()); self.open_move_menu(nid, at); }
                critical_frame(p, &pal, r, self.game.node(nid).critical, &resp);
                if current { self.scroll_hint(r); }
                let col = if current || resp.hovered() { pal.text } else { c };
                let f2 = if current { gfx::font(f.size, 500) } else { f };
                gfx::text_in_line(p, pos.x, pos.y, lh, &txt, f2, col);
            } else if txt.contains('\n') || gfx::text_width(p, &txt, f.clone()) > left + max_w - pos.x {
                let g = gfx::galley_lines_hang(p, &txt, f.clone(), c, left + max_w - pos.x, lh);
                gfx::paint_lines(p, pos.x, pos.y, lh, f.size, g, c);
            } else {
                gfx::text_in_line(p, pos.x, pos.y, lh, &txt, f, c);
            }
        }
        y
    }

    fn scroll_hint(&mut self, _r: Rect) {}

    /// Folds or unfolds a variation. A current move inside it would be hidden, so its first move becomes the current one.
    fn toggle_fold(&mut self, head: NodeId) {
        let fold = !self.game.node(head).folded;
        if fold && self.game.moves_after(head) == 0 { return; }
        if fold && self.game.current != head && self.game.is_ancestor_or_self(head, self.game.current) { self.go_to(head); }
        self.game.node_mut(head).folded = fold;
    }

    /// Folds every variation, or unfolds all when one is folded
    fn toggle_fold_all(&mut self) {
        let heads = self.game.foldable();
        let fold = !heads.iter().any(|&h| self.game.node(h).folded);
        if fold { if let Some(top) = heads.iter().copied().filter(|&h| h != self.game.current && self.game.is_ancestor_or_self(h, self.game.current)).min_by_key(|&h| self.game.ply(h)) { self.go_to(top); } }
        for h in heads { self.game.node_mut(h).folded = fold; }
        self.game.unfold_current();
    }

    /// Turns a variation into tokens (text, move, kind, depth). kind: 0 = text, 1 = move number, 2 = comment, which
    /// gets its own line in italics, FOLD = the number of moves that a folded variation hides.
    fn inline_tokens(&self, first: NodeId, force_num: bool, depth: usize, out: &mut Vec<(String, Option<NodeId>, u8, usize)>) {
        let start_ply = self.game.start_ply();
        let mut node = Some(first);
        let mut force = force_num;
        while let Some(id) = node {
            let n = self.game.node(id);
            if !n.pre_comment.is_empty() { out.push((n.pre_comment.clone(), None, 2, depth)); force = true; }
            let ply = start_ply + self.game.ply(id) - 1;
            let mut s = String::new();
            if ply % 2 == 0 { s += &format!("{}.", ply / 2 + 1); } else if force { s += &format!("{}…", ply / 2 + 1); }
            if !s.is_empty() { out.push((s, None, 1, depth)); }
            let mut mv = local_san(&n.san);
            for &g in &n.nags { if let Some(sym) = crate::chess::game::nag_symbol(g) { mv += sym; } }
            out.push((mv, Some(id), 0, depth));
            force = false;
            if id == first && n.folded { out.push((format!("+{}", self.game.moves_after(id)), Some(id), FOLD, depth)); return; }
            if !n.comment.is_empty() { out.push((n.comment.clone(), None, 2, depth)); force = true; }
            if let Some(q) = &n.quiz { out.push((format!("{}: {}", t("Question"), quiz::quiz_label(q, n.pos.turn)), None, 2, depth)); force = true; }
            if n.nags.contains(&edit::DIAGRAM_NAG) { out.push((String::new(), Some(id), BOARD, depth)); force = true; }
            let parent = n.parent.unwrap();
            // the tries after the newest live move are listed one by one by extra_box and not nested
            if self.game.node(parent).children[0] == id && self.live_tip() != Some(parent) {
                for &alt in &self.game.node(parent).children[1..] {
                    out.push(("(".into(), None, 1, depth + 1));
                    self.inline_tokens(alt, true, depth + 1, out);
                    out.push((")".into(), None, 0, depth + 1));
                    force = true;
                }
            }
            node = n.children.first().copied();
        }
    }

    fn info_pane(&mut self, ui: &mut egui::Ui, body: Rect) {
        let pal = self.pal;
        let mut child = ui.new_child(egui::UiBuilder::new().max_rect(body.shrink2(Vec2::new(14.0, 12.0))).layout(egui::Layout::top_down(egui::Align::Min)));
        let fields = [("White", t("White")), ("WhiteElo", t("White Elo")), ("Black", t("Black")), ("BlackElo", t("Black Elo")), ("Event", t("Event")), ("Site", t("Place")), ("Date", t("Date")), ("Round", t("Round")), ("ECO", "ECO".to_string()), ("Annotator", t("Annotator"))];
        let mut changed = false;
        egui::ScrollArea::vertical().id_salt("info").auto_shrink([false, false]).show(&mut child, |ui| {
            for (k, label) in fields {
                ui.label(egui::RichText::new(label).font(gfx::font(12.0, 500)).color(pal.muted));
                let cur = self.game.header(k).unwrap_or("").to_string();
                let mut v = if cur == "?" || cur == "????.??.??" { String::new() } else { cur.clone() };
                let r = ui.add(egui::TextEdit::singleline(&mut v).desired_width(f32::INFINITY).font(gfx::font(13.5, 400)).char_limit(200));
                // Every key goes into the game at once, because the field is filled from the game in each frame.
                let done = r.lost_focus() && v != v.trim();
                if r.changed() || done {
                    let v = if done { v.trim() } else { v.as_str() };
                    if !v.is_empty() { self.game.set_header(k, v); }
                    else if ["White", "Black", "Event", "Site", "Round"].contains(&k) { self.game.set_header(k, "?"); }
                    else if k == "Date" { self.game.set_header(k, "????.??.??"); }
                    else { self.game.remove_header(k); }
                    changed = true;
                }
                ui.add_space(8.0);
            }
            ui.label(egui::RichText::new(t("FEN of this position")).font(gfx::font(12.0, 500)).color(pal.muted));
            let mut fen = self.game.pos().to_fen();
            ui.horizontal(|ui| {
                ui.add(egui::TextEdit::singleline(&mut fen).desired_width(ui.available_width() - 70.0).font(gfx::mono(11.5)).interactive(true));
                if ui.button(t("Copy")).clicked() { ui.ctx().copy_text(self.game.pos().to_fen()); }
            });
        });
        if changed { self.store.set("rs.current", &pgn::write_pgn(self.md.own_game().unwrap_or(&self.game), true, true)); }
    }
}

/// The text sizes of the notation, in percent
pub(crate) const NOTATION_ZOOMS: [u32; 8] = [80, 90, 100, 110, 120, 135, 150, 170];

fn next_zoom(now: u32, larger: bool) -> Option<u32> {
    if larger { NOTATION_ZOOMS.into_iter().find(|&z| z > now) } else { NOTATION_ZOOMS.into_iter().rev().find(|&z| z < now) }
}

/// The kind of the token that stands for the hidden moves of a variation
const FOLD: u8 = 3;
/// The kind of the token that stands for the diagram after a move
const BOARD: u8 = 4;
/// The side of a diagram in the notation at 100 % text size
const DIAGRAM_SIDE: f32 = 190.0;
/// A variation with this many moves after its first one has an arrow in the margin
const FOLD_ARROW_FROM: usize = 4;

// ====================================================================== comments and Explain

/// Colours (text, ground) of the badge for a label class
fn badge_colors(pal: &Palette, class: &str) -> (Color32, Color32) {
    match class {
        "best" | "excellent" => (pal.good, theme::with_alpha(pal.good, 0.15)),
        "brilliant" => (pal.brilliant, theme::with_alpha(pal.brilliant, 0.15)),
        "great" => (pal.great, theme::with_alpha(pal.great, 0.15)),
        "inaccuracy" => (pal.dubious, theme::with_alpha(pal.dubious, 0.15)),
        "mistake" => (pal.mistake, theme::with_alpha(pal.mistake, 0.16)),
        "blunder" => (pal.blunder, theme::with_alpha(pal.blunder, 0.16)),
        "book" => (pal.muted, pal.panel3),
        "interesting" => { let c = pal.interesting; (c, theme::with_alpha(c, 0.15)) }
        "mate" => (pal.text, theme::with_alpha(pal.text, 0.10)),
        _ => (pal.muted, pal.panel2),
    }
}

/// The coloured left border of the comment box
fn rail_color(pal: &Palette, class: Option<&str>) -> Color32 {
    match class {
        Some("brilliant") => pal.brilliant, Some("great") => pal.great, Some("best") | Some("excellent") => pal.good,
        Some("interesting") => pal.interesting, Some("mate") => pal.muted,
        Some("inaccuracy") => pal.dubious, Some("mistake") => pal.mistake, Some("blunder") => pal.blunder,
        _ => pal.line_soft,
    }
}

/// Paints a badge at (x, top): 11.5px bold, padding 2 7, radius 4. Returns its width.
fn paint_badge(p: &egui::Painter, pal: &Palette, x: f32, top: f32, class: &str, text: &str) -> f32 {
    let f = gfx::font(11.5, 700);
    let w = gfx::text_width(p, text, f.clone()) + 14.0;
    let (fg, bg) = badge_colors(pal, class);
    gfx::fill_rect(p, Rect::from_min_size(Pos2::new(x, top), Vec2::new(w, 18.375)), 4.0, bg);
    gfx::text_in_line(p, x + 7.0, top + 2.0, 14.375, text, f, fg);
    w
}

/// Wrapped text whose first line starts after `lead` px, to leave room for a badge in front of it
fn galley_lead(p: &egui::Painter, text: &str, f: egui::FontId, color: Color32, width: f32, line_h: f32, lead: f32) -> std::sync::Arc<egui::Galley> {
    let mut job = egui::text::LayoutJob::default();
    job.append(text, lead, egui::TextFormat { font_id: f, color, line_height: Some(line_h), ..Default::default() });
    job.wrap.max_width = width + (gfx::text_width(p, "a a", gfx::font(15.0, 500)) - gfx::text_width(p, "aa", gfx::font(15.0, 500))).max(0.0);
    p.layout_job(job)
}

impl RsApp {
    fn commentary_visible(&self) -> bool { self.s.commentary && self.view == View::Analysis && self.engine.running() && self.in_analysis() && !self.md.mq_busy() }

    /// The comment box under the opening name. Returns the y below it, margin included.
    fn commentary_box(&mut self, kit: &mut Kit, inner: Rect, side: Rect, top: f32, tall: bool) -> f32 {
        let pointed = self.cm.pointed.take();
        if !self.commentary_visible() { return top; }
        // In a low window the box leaves room for the panels of both engines with their lines or buttons, two rows of the notation,
        // the tabs and the buttons at the bottom (79), and the wheel scrolls the text. With less than two lines left
        // there is no box.
        let engine_h = if self.engine_on || self.deep.is_some() { 44.0 + 2.0 + self.s.multipv as f32 * if tall { 28.0 } else { 26.0 } + 8.0 } else { 106.0 }
            + self.engine2_height() + if self.run.is_some() || self.deep.is_some() || self.md.playout.is_some() { 30.0 } else { 0.0 };
        let room = inner.bottom() - 79.0 - engine_h - TWO_ROWS - 10.0 - top;
        if room < 60.0 { return top; }
        let pal = *kit.pal;
        let mut p = kit.painter();
        // While the engine writes the text for a new move (a short pause and then one search), the box keeps showing
        // the last text, dimmed. If it disappeared for a moment, the lines of the engine would jump up and down.
        let mut n = self.game.current;
        let mut stale = false;
        if self.cm.cache.contains_key(&n) {
            self.cm.shown = Some((n, std::time::Instant::now()));
        } else if let Some((s, at)) = self.cm.shown {
            let fresh = at.elapsed() < std::time::Duration::from_secs(5);
            if fresh && !self.cm.unsupported && self.game.contains(s) && self.cm.cache.contains_key(&s) {
                n = s;
                stale = true;
                kit.ui.ctx().request_repaint_after(std::time::Duration::from_millis(250));
            }
        }
        let dim = kit.ui.ctx().animate_bool_with_time(kit.ui.id().with("cm-stale"), stale, 0.15);
        p.set_opacity(1.0 - 0.55 * dim);
        let box_x = inner.left() + 12.0;
        let box_w = inner.width() - 24.0;
        let cx = box_x + 1.0 + 14.0;
        let cw = box_w - 2.0 - 28.0;
        // what to show: the texts of this node, or a message for engines that cannot write comments
        let cm = self.cm.cache.get(&n).cloned();
        if cm.is_none() && !self.cm.unsupported { return top; }   // nothing to say yet, so keep the panel calm
        let label = cm.as_ref().and_then(|c| cmt::label_of(&self.game, &self.cm.engine, n, self.is_book(n), c.sac));
        let fill = theme::mix(pal.panel2, pal.panel, 0.45);
        // ---- measure the content
        struct Part { kind: u8, h: f32 }
        let mut parts: Vec<Part> = vec![];
        let mut pos_rows: Vec<String> = vec![];
        let mut pos_g = None;
        let mut move_shown = String::new();
        let mut clamped = false;
        let mut move_g = None;
        let mut badge_w = 0.0;
        let pos_text;
        let title;
        // the notes of the repertoire (before the move text), the line about the titled players' games, the line
        // about the tablebases
        let lh = |px: f32| px * 1.45;
        let rep_notes: Vec<(std::sync::Arc<egui::Galley>, bool)> = if cm.is_some() { self.repertoire_notes(n).into_iter().map(|(s, warn)| (gfx::galley_lines(&p, &s, gfx::font(12.5, 400), if warn { pal.dubious } else { pal.text }, cw, lh(12.5)), warn)).collect() } else { vec![] };
        let theory = if cm.is_some() { self.rev.theory.get(&n).cloned() } else { None };
        let nw = gfx::text_width(&p, "N", gfx::font(11.5, 700));
        let theory_g = theory.map(|s| gfx::galley_lines(&p, &s, gfx::font(13.0, 400), pal.text, cw - nw - 8.0, lh(13.0)));
        let tb_g = if cm.is_some() { self.tablebase_note(n).map(|s| gfx::galley_lines(&p, &s, gfx::font(12.5, 600), pal.text, cw, lh(12.5))) } else { None };
        if let Some(c) = &cm {
            let nd = self.game.node(n);
            title = match nd.parent {
                Some(pp) => { let pp = &self.game.node(pp).pos; format!("{}{}{}", pp.fullmove, if pp.turn == Side::W { "." } else { "..." }, local_san(&nd.san)) }
                None => t("Starting position"),
            };
            if let Some((cls, l)) = label { badge_w = gfx::text_width(&p, &cmt::label_text(l), gfx::font(11.5, 700)) + 14.0; let _ = cls; }
            if c.move_text.is_empty() { parts.push(Part { kind: 0, h: if label.is_some() { 18.375 } else { 18.125 } + 4.0 }); }
            for (i, (g, _)) in rep_notes.iter().enumerate() { parts.push(Part { kind: 10 + i as u8, h: g.rows.len() as f32 * lh(12.5) + 6.0 }); }
            if !c.move_text.is_empty() {
                let lead = if label.is_some() { badge_w + 7.0 } else { 0.0 };
                move_shown = cmt::shown_move_text(&self.game, &self.cm.cache, n);
                let g = galley_lead(&p, &move_shown, gfx::font(15.0, 500), pal.text, cw - 24.0, 22.5, lead);
                parts.push(Part { kind: 1, h: 22.5 * g.rows.len() as f32 + if tall { 5.0 } else { 3.0 } });
                move_g = Some(g);
            }
            if let Some(g) = &theory_g { parts.push(Part { kind: 6, h: 4.0 + g.rows.len() as f32 * lh(13.0) }); }
            // the verdict is shown only when something happened (cmt::verdict_line); the number is always on the bar
            // and the label
            let book = |x| self.is_book(x);
            let lab = |x| cmt::label_of(&self.game, &self.cm.engine, x, self.is_book(x), self.cm.cache.get(&x).is_some_and(|c| c.sac)).map(|(_, l)| l);
            pos_text = cmt::position_text(&cmt::fresh_pos_text(&self.game, &self.cm.cache, n), cmt::verdict_line(&self.game, &self.cm, n, &book, &lab));
            if !pos_text.is_empty() {
                let f = gfx::font(14.5, 400);
                let pw = cw.min(66.0 * gfx::text_width(&p, "0", f.clone()));
                let g = gfx::galley_lines_hang(&p, &pos_text, f.clone(), pal.text, pw, 21.75);
                pos_rows = gfx::row_texts(&g);
                pos_g = Some(g);
                // in a low window fewer lines, so that about three rows of the notation stay in sight
                let clamp = if tall { 5 } else {
                    let (strip_h, graph_h) = self.review_heights(tall);
                    let others = parts.iter().map(|x| x.h).sum::<f32>() + tb_g.as_ref().map_or(0.0, |g| 6.0 + g.rows.len() as f32 * lh(12.5)) + 26.0 + 20.8;
                    (((room - 34.0 - strip_h - graph_h - others) / 21.75).floor().max(1.0) as usize).min(3)
                };
                if !self.cm.full && pos_rows.len() > clamp {
                    clamped = true;
                    let rest: String = pos_rows[clamp - 1..].concat();
                    pos_rows.truncate(clamp - 1);
                    pos_rows.push(gfx::ellipsize_quiet(&p, rest.trim_end(), &f, pw));
                }
                parts.push(Part { kind: 2, h: 21.75 * pos_rows.len() as f32 });
            }
            if let Some(g) = &tb_g { parts.push(Part { kind: 7, h: 6.0 + g.rows.len() as f32 * lh(12.5) }); }
            if !pos_text.is_empty() && (clamped || self.cm.full) { parts.push(Part { kind: 3, h: 4.0 + 16.8 }); }
        } else { title = String::new(); pos_text = String::new(); }
        let unsupported_g = if cm.is_none() {
            let g = gfx::galley_lines_hang(&p, &t("This engine does not write commentary; it is an rsengine feature (rebuild rsengine if it is an older version)."), gfx::font(12.0, 400), pal.muted, cw, 17.4);
            parts.push(Part { kind: 4, h: 17.4 * g.rows.len() as f32 });
            Some(g)
        } else { None };
        let content_h: f32 = parts.iter().map(|x| x.h).sum();
        let natural = content_h + 24.0 + 2.0;
        let max_h = if self.cm.full { (side.height() * 0.44).floor() } else { f32::INFINITY };
        let max_h = max_h.min(room);
        // the height slides to fit the text, so that the lines under the box do not jump
        let box_h = kit.ui.ctx().animate_value_with_time(kit.ui.id().with("cm-h"), natural.min(max_h), 0.12).min(room);
        let rect = Rect::from_min_size(Pos2::new(box_x, top), Vec2::new(box_w, box_h));
        // ---- a click anywhere opens or closes the whole text, and the wheel scrolls it while it is open
        let resp = kit.ui.interact(rect, kit.ui.id().with("cm-box"), egui::Sense::click()); crate::a11y::named(&resp);
        let hovered = kit.ui.rect_contains_pointer(rect);
        if hovered { kit.ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand); }
        let overflow = (natural - natural.min(max_h)).max(0.0);
        if overflow > 0.0 && hovered {
            let dy = kit.ui.ctx().input(|i| i.smooth_scroll_delta.y);
            self.cm.scroll = (self.cm.scroll - dy).clamp(0.0, overflow);
        } else if overflow == 0.0 { self.cm.scroll = 0.0; }
        // ---- paint
        gfx::box_rect(&p, rect, 8.0, fill, pal.line_soft);
        let rail = rail_color(&pal, label.map(|l| l.0));
        if rail != pal.line_soft {
            // the left border of 1px keeps the colour of the label and follows the rounded corners
            let r = Rect::from_min_size(rect.min, Vec2::new(1.0, rect.height()));
            p.with_clip_rect(r).rect_stroke(rect.shrink(0.5), gfx::radius(7.5), egui::Stroke::new(1.0, rail), egui::StrokeKind::Middle);
        }
        let clip = rect.shrink(1.0);
        let pc = p.with_clip_rect(clip);
        let mut y = top + 1.0 + 12.0 - self.cm.scroll;
        let mut add_clicked = false;
        let mut more_clicked = false;
        // a sentence under the pointer draws its moves and squares on the board (cmarks.rs)
        let pointer = if hovered && !stale { kit.ui.ctx().pointer_hover_pos() } else { None };
        let letters = crate::i18n::piece_letters();
        let mut now: Option<cmarks::Pointed> = None;
        let mut point = |game: &Game, text: &str, ch: usize| -> Option<std::ops::Range<usize>> {
            let (s, range) = cmarks::sentence_at(text, ch)?;
            let shapes = match &pointed {
                Some(x) if x.node == n && x.sentence == s => x.shapes.clone(),
                _ => cmarks::shapes_of(game, n, text, s, &letters),
            };
            if shapes.is_empty() { return None; }
            now = Some(cmarks::Pointed { node: n, sentence: s.to_string(), shapes });
            Some(range)
        };
        let band = theme::with_alpha(pal.text, 0.07);
        for part in &parts {
            match part.kind {
                0 => {
                    let mut x = cx;
                    let row_h = if label.is_some() { 18.375 } else { 18.125 };
                    if let Some((cls, l)) = label { x += paint_badge(&pc, &pal, x, y, cls, &cmt::label_text(l)) + 8.0; }
                    gfx::text_in_line(&pc, x, y + (row_h - 18.125) / 2.0, 18.125, &title, gfx::font(12.5, 500), pal.faint);
                }
                1 => {
                    if let Some((cls, l)) = label { paint_badge(&pc, &pal, cx, y + 2.0, cls, &cmt::label_text(l)); }
                    if let (Some(g), Some(at)) = (&move_g, pointer) {
                        if let Some(r) = cmarks::char_under(g, at, cx, y, 22.5, usize::MAX).and_then(|c| point(&self.game, &move_shown, c)) {
                            cmarks::paint_band(&pc, g, &r, cx, y, 22.5, usize::MAX, band);
                        }
                    }
                    if let Some(g) = move_g.clone() { gfx::paint_lines(&pc, cx, y, 22.5, 15.0, g, pal.text); }
                    // a button of 24px at the top right of the move text, visible while the mouse is over the box
                    let ar = Rect::from_min_size(Pos2::new(cx + cw + 4.0 - 24.0, y - 2.0), Vec2::splat(24.0));
                    if hovered && !stale && clip.intersects(ar) {
                        let r = kit.hit(ar, "cm-add", true);
                        let a = 0.85;
                        if r.hovered() { gfx::fill_rect(&pc, ar, 6.0, theme::with_alpha(pal.panel2, a)); }
                        kit.icon("plus", ar.center(), 14.0, theme::with_alpha(if r.hovered() { pal.text } else { pal.muted }, a));
                        let r = r.on_hover_text(t("Add this explanation to the notation as a comment"));
                        if r.clicked() { add_clicked = true; }
                    }
                }
                2 => {
                    let c = theme::with_alpha(pal.text, 0.88);
                    if let (Some(g), Some(at)) = (&pos_g, pointer) {
                        if let Some(r) = cmarks::char_under(g, at, cx, y, 21.75, pos_rows.len()).and_then(|c| point(&self.game, &pos_text, c)) {
                            cmarks::paint_band(&pc, g, &r, cx, y, 21.75, pos_rows.len(), band);
                        }
                    }
                    for (i, row) in pos_rows.iter().enumerate() {
                        gfx::text_in_line(&pc, cx, y + 21.75 * i as f32, 21.75, row.trim_end(), gfx::font(14.5, 400), c);
                    }
                }
                6 => {
                    if let Some(g) = theory_g.clone() {
                        gfx::text_in_line(&pc, cx, y + 4.0 + (lh(13.0) - 16.0) / 2.0 + 1.0, 16.0, "N", gfx::font(11.5, 700), pal.faint);
                        gfx::paint_lines(&pc, cx + nw + 8.0, y + 4.0, lh(13.0), 13.0, g, pal.text);
                    }
                }
                7 => { if let Some(g) = tb_g.clone() { gfx::paint_lines(&pc, cx, y + 6.0, lh(12.5), 12.5, g, pal.text); } }
                k if k >= 10 => {
                    let (g, warn) = rep_notes[(k - 10) as usize].clone();
                    gfx::paint_lines(&pc, cx, y, lh(12.5), 12.5, g, if warn { pal.dubious } else { pal.text });
                }
                3 => {
                    let label = if self.cm.full { t("Less") } else { t("More") };
                    let f = gfx::font(12.0, 500);
                    let r = gfx::text_in_line(&pc, cx, y + 4.0, 16.8, &label, f, pal.accent);
                    let hit = Rect::from_min_size(Pos2::new(cx, y + 4.0), Vec2::new(r.width(), 16.8));
                    let h = kit.hit(hit, "cm-more", true);
                    if h.hovered() { pc.hline(hit.x_range(), (r.bottom() - 2.5).round() + 0.5, egui::Stroke::new(1.0, pal.accent)); }
                    if h.clicked() && !stale { more_clicked = true; }
                }
                _ => {
                    if let Some(g) = unsupported_g.clone() { gfx::paint_lines(&pc, cx, y, 17.4, 12.0, g, pal.muted); }
                }
            }
            y += part.h;
        }
        if now.as_ref().map(|x| &x.sentence) != pointed.as_ref().map(|x| &x.sentence) { kit.ui.ctx().request_repaint(); }
        self.cm.pointed = now;
        let _ = pos_text;
        if add_clicked {
            if cm.is_some() { let txt = cmt::shown_move_text(&self.game, &self.cm.cache, n); self.add_comment(n, &txt); }
        } else if more_clicked || (resp.clicked() && cm.is_some() && !stale) {
            self.cm.full = !self.cm.full;
            self.cm.scroll = 0.0;
        }
        top + box_h + 10.0
    }

    // ------------------------------------------------------------------ Explain (E): short searches, then a dialog

    fn explain_current(&mut self, ctx: &Context) {
        if self.explain.is_some() || self.dialog.is_some() || self.view != View::Analysis { return; }
        if self.engine_taken() { self.show_toast(&t("An analysis is running; stop it first"), false); return; }
        self.why_pick = false;
        self.explain_start(ctx, self.game.clone(), self.game.current, None);
    }

    /// Starts the searches for the move that leads to `node` of `game`
    fn explain_start(&mut self, ctx: &Context, game: Game, node: NodeId, ask: Option<cmt::WhyAsk>) {
        if !self.ensure_engine(ctx) { return; }
        let was_on = self.engine_on;
        if was_on { let mut ev = vec![]; self.engine.stop(&mut ev); }
        let first = if game.node(node).parent.is_some() { ExplainStep::SearchParent } else { ExplainStep::Answers };
        self.explain = Some(ExplainJob { game, node, ask, step: first, tag: 0, ids: [0; 2], was_on, before: None, after: None, move_text: None, pos_text: None });
        self.explain_tick();
    }

    /// Is the game of the Explain job still the one on the board, up to the position that it is about?
    fn explain_same_game(&self) -> bool {
        let Some(j) = &self.explain else { return false };
        let at = j.ask.as_ref().map(|a| a.at).unwrap_or(j.node);
        let line = |g: &Game| g.path(at).iter().map(|&x| g.node(x).uci.clone()).collect::<Vec<_>>();
        self.game.start_fen == j.game.start_fen && self.game.contains(at) && line(&self.game) == line(&j.game)
    }

    /// Moves the Explain job forward. Its searches start once the engine is ready, and the texts are requested once
    /// the comment box is not waiting for its own.
    fn explain_tick(&mut self) {
        if self.explain.is_some() && !self.explain_same_game() { self.explain_stop(); return; }
        let Some(job) = &self.explain else { return };
        if job.tag != 0 || job.step == ExplainStep::Done { return; }
        if !self.engine.running() { self.explain_finish(); return; }
        if self.engine.state == engine::State::Starting { return; }
        let ms = self.s.analysis_ms.clamp(400, 1500) as u64;
        let node = job.node;
        let target = match job.step {
            ExplainStep::SearchParent => job.game.node(node).parent,
            ExplainStep::SearchNode => Some(node),
            _ => None,
        };
        if let Some(target) = target {
            if job.game.outcome(target).is_some() {
                // a finished game has nothing to search
                let j = self.explain.as_mut().unwrap();
                j.step = if j.step == ExplainStep::SearchParent { ExplainStep::SearchNode } else { ExplainStep::Answers };
                return self.explain_tick();
            }
            self.search_tag += 1;
            let tag = self.search_tag;
            let moves: Vec<String> = job.game.path(target).iter().map(|&x| job.game.node(x).uci.clone()).collect();
            let job_ = Job { tag, fen: job.game.start_fen.clone(), moves, go: Go::Limits(vec![("movetime", ms)]), multipv: Some(1), searchmoves: vec![] };
            self.explain.as_mut().unwrap().tag = tag;
            let mut ev = vec![];
            self.engine.search(job_, &mut ev);
            return;
        }
        // the texts: explain (with the two searches) and describe
        if self.cm.busy() { return; }
        if self.engine.no_commentary { self.explain_done(None, None); return; }
        let j = self.explain.as_mut().unwrap();
        j.tag = u64::MAX;
        let (before, after) = (j.before.clone(), j.after.clone());
        // what the live analysis found belongs to the nodes of the game on the board, and the copy may have more
        let g = &j.game;
        let known: HashMap<NodeId, cmt::NodeEngine> = self.cm.engine.iter().filter(|(&n, _)| n < self.game.nodes.len()).map(|(&n, e)| (n, e.clone())).collect();
        let has_parent = g.node(node).parent;
        if let Some(p) = has_parent {
            // a draw is worth 0; a mate has no score
            let ev_after = after.as_ref().map(|a| a.ev).or_else(|| g.outcome(node).map(|_| if g.node(node).pos.is_checkmate() { Ev { cp: None, mate: Some(0) } } else { Ev::cp(0) }));
            let mut cmd = cmt::explain_cmd(g, p, node, before.as_ref().map(|b| b.pv.as_slice()), after.as_ref().map(|a| a.pv.as_slice()), before.as_ref().map(|b| b.ev), ev_after,
                g.node(p).parent.and_then(|x| cmt::eval_of(g, &known, x)));
            if let Some(e) = known.get(&p) { cmd.push_str(&cmt::more_lines_arg(&e.more, g.node(p).pos.turn)); }
            cmd.push_str(&cmt::was_arg(g, &known, p));
            j.ids[0] = self.engine.command(&cmd, cmt::EXPLAIN_PREFIX, cmt::ANSWER_MS);
        } else { j.move_text = Some(None); }
        let mut cmd = cmt::describe_cmd(&j.game, &known, node);
        // when the live analysis has no line for this position yet, use the one that the Explain search found, so
        // that its quiet plan is named
        if !cmd.contains(" pv ") {
            if let Some(pv) = after.as_ref().map(|a| &a.pv).filter(|a| !a.is_empty()) {
                cmd.push_str(" pv ");
                cmd.push_str(&pv.iter().take(16).cloned().collect::<Vec<_>>().join(" "));
            }
        }
        j.ids[1] = self.engine.command(&cmd, cmt::DESCRIBE_PREFIX, cmt::ANSWER_MS);
    }

    fn explain_best(&mut self, tag: u64, lines: &[Option<Info>]) {
        let Some(j) = &mut self.explain else { return };
        if j.tag != tag || tag == 0 || tag == u64::MAX { return; }
        let target = if j.step == ExplainStep::SearchParent { j.game.node(j.node).parent.unwrap_or(j.node) } else { j.node };
        let white = j.game.node(target).pos.turn == Side::W;
        let top = lines.iter().flatten().find(|l| !l.pv.is_empty())
            .map(|l| { let w = engine::white_pov(l, white); cmt::NodeEngine { ev: Ev { cp: w.cp, mate: w.mate }, pv: l.pv.clone(), depth: l.depth.unwrap_or(0), wdl: w.wdl, more: vec![] } });
        j.tag = 0;
        if j.step == ExplainStep::SearchParent { j.before = top; j.step = ExplainStep::SearchNode; } else { j.after = top; j.step = ExplainStep::Answers; }
        self.explain_tick();
    }

    fn explain_answer(&mut self, id: u64, prefix: &str, text: Option<String>) -> bool {
        let Some(j) = &mut self.explain else { return false };
        if j.tag != u64::MAX { return false; }
        if prefix == cmt::EXPLAIN_PREFIX && j.ids[0] == id && j.move_text.is_none() { j.move_text = Some(text); }
        else if prefix == cmt::DESCRIBE_PREFIX && j.ids[1] == id && j.pos_text.is_none() { j.pos_text = Some(text); }
        else { return false; }
        if let (Some(m), Some(p)) = (j.move_text.clone(), j.pos_text.clone()) {
            // the move may have been taken back since the last frame
            if self.explain_same_game() { self.explain_done(m, p); } else { self.explain_finish(); }
        }
        true
    }

    fn explain_done(&mut self, move_text: Option<String>, pos_text: Option<String>) {
        if self.explain.as_ref().is_some_and(|j| j.ask.is_some()) { self.why_done(move_text, pos_text); return; }
        let Some(j) = self.explain.as_ref() else { return };
        let node = j.node;
        self.explain_finish();
        if move_text.is_none() && pos_text.is_none() { self.show_toast(&t("This engine cannot write commentary; it is an rsengine feature"), true); return; }
        let said = |x: &Option<String>| x.as_ref().is_some_and(|x| !x.trim().is_empty());
        if !said(&move_text) && !said(&pos_text) { self.show_toast(&t("Nothing to explain here yet. Go to a move first."), false); return; }
        let nd = self.game.node(node);
        let title = match nd.parent {
            Some(pp) => { let pp = &self.game.node(pp).pos; tv("After {x}{san}", &[("x", &format!("{}{}", pp.fullmove, if pp.turn == Side::W { "." } else { "..." })), ("san", &local_san(&nd.san))]) }
            None => t("Starting position"),
        };
        // the same verdict as in the comment box, if there is one for this node
        let pos_text = pos_text.map(|p| cmt::position_text(&p, self.cm.verdict_text(node)));
        self.dialog = Some(ExplainDialog { node, title, move_text: move_text.map(crate::i18n::stops), pos_text, why: None });
    }

    /// Ends the job, either because it is done or because the engine is gone. Live analysis continues if it was on
    /// before.
    fn explain_finish(&mut self) {
        let Some(j) = self.explain.take() else { return };
        if j.was_on && self.engine_on { self.start_analysis(); }
    }

    /// Ends the job before it is done and stops its search
    fn explain_stop(&mut self) {
        let mut ev = vec![];
        self.engine.stop(&mut ev);
        self.explain_finish();
    }

    /// The Explain dialog: 460px wide, with a foot for Close and Add as comment. For "Why not this move?" it has the
    /// scores above the text and other buttons, and lies over the side panel.
    fn explain_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(d) = self.dialog.clone() else { return };
        let pal = self.pal;
        let p = ui.painter().clone();
        let layer = crate::overflow::layer(egui::LayerId::new(egui::Order::Foreground, egui::Id::new("explain-modal")));
        let p = p.with_layer_id(layer);
        let back = if pal.dark { theme::rgba(8, 7, 5, 0.45) } else { theme::rgba(48, 40, 26, 0.20) };
        // the answer to "Why not this move?" lies beside the board, which shows the position and stays bright
        let beside = d.why.is_some() && self.why_side.is_positive();
        if !beside { p.rect_filled(full, 0.0, back); }
        let modal_bg = if pal.dark { theme::rgb(0x26, 0x24, 0x1f) } else { pal.menu_bg };
        let buttons: Vec<(String, bool)> = if d.why.is_some() { vec![(t("Try another move"), false), (t("Show on the board as a variation"), true)] }
            else if d.move_text.is_some() { vec![(t("Close"), false), (t("Add as comment"), true)] } else { vec![(t("Close"), false)] };
        let foot_w: f32 = buttons.iter().map(|b| gfx::text_width(&p, &b.0, gfx::font(13.0, if b.1 { 600 } else { 500 })) + 26.0 + 8.0).sum::<f32>() - 8.0;
        let w = if beside { self.why_side.width() } else { 460.0f32 }.max(foot_w + 42.0).min(full.width() - 40.0);
        let bw = w - 2.0 - 40.0;
        let mg = d.move_text.as_ref().map(|m| gfx::galley_lines_hang(&p, m, gfx::font(15.0, 400), pal.text, bw, 23.25));
        let pg = d.pos_text.as_ref().map(|m| gfx::galley_lines_hang(&p, m, gfx::font(14.0, 400), pal.muted, bw, 21.7));
        let mut body_h = 0.0;
        if let Some(g) = &mg { body_h += 23.25 * g.rows.len() as f32 + 10.0; }
        if let Some(g) = &pg { body_h += 21.7 * g.rows.len() as f32 + 10.0; }
        let rows_h = d.why.as_ref().map(|v| whynot::ROW_H * v.rows.len() as f32 + 12.0).unwrap_or(0.0);
        body_h += rows_h;
        let head_h = 13.0 + 32.0 + 12.0;
        let foot_h = 1.0 + 12.0 + 32.0 + 12.0;
        let h = 2.0 + head_h + 16.0 + body_h + 16.0 + foot_h;
        let r = if beside { Rect::from_min_size(Pos2::new(self.why_side.right() - w, self.why_side.top()), Vec2::new(w, h)) } else { Rect::from_center_size(full.center(), Vec2::new(w, h)) };
        let r = Rect::from_min_size(Pos2::new(r.left().round(), r.top().round()), r.size());
        // the area behind the dialog takes every click, and a click there closes the dialog
        let bresp = ui.interact(full, egui::Id::new("explain-back"), egui::Sense::click());
        let mut close = bresp.clicked() && !r.contains(bresp.interact_pointer_pos().unwrap_or(r.center()));
        gfx::shadow(&p, r, 8.0, pal.shadow_a);
        gfx::box_rect(&p, r, 8.0, modal_bg, pal.line);
        let hx = r.left() + 1.0 + 20.0;
        let tr = gfx::text_in_line(&p, hx, r.top() + 1.0 + 13.0 + (32.0 - 20.8) / 2.0, 20.8, &d.title, gfx::font(16.0, 600), pal.text);
        if let Some((class, label)) = d.why.as_ref().and_then(|v| v.label) { paint_badge(&p, &pal, tr.right() + 10.0, r.top() + 1.0 + 13.0 + (32.0 - 18.375) / 2.0, class, &cmt::label_text(label)); }
        let mut svg = std::mem::take(&mut self.svg);
        let ctx = ui.ctx().clone();
        let mut add = false;
        let mut again = false;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(r));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let xr = Rect::from_min_size(Pos2::new(r.right() - 1.0 - 12.0 - 32.0, r.top() + 1.0 + 13.0), Vec2::splat(32.0));
            let xb = kit.icon_button(xr, "explain-x", "close", 18.0, pal.muted, 6.0, &t("Close"), true);
            if xb.clicked() { close = true; }
            let mut foot = vec![xb.id];
            let mut y = r.top() + 1.0 + head_h + 16.0;
            if let Some(v) = &d.why { whynot::paint_rows(&p, &pal, &v.rows, Pos2::new(hx, y), bw); y += rows_h; }
            if let Some(g) = mg.clone() { let n = g.rows.len() as f32; gfx::paint_lines(&p, hx, y, 23.25, 15.0, g, pal.text); y += 23.25 * n + 10.0; }
            if let Some(g) = pg.clone() { gfx::paint_lines(&p, hx, y, 21.7, 14.0, g, pal.muted); }
            let fy = r.bottom() - 1.0 - 12.0 - 32.0;
            gfx::hline(&p, r.left() + 1.0, r.right() - 1.0, fy - 12.0 - 1.0, pal.line_soft);
            let mut x = r.right() - 1.0 - 20.0;
            for (i, (label, primary)) in buttons.iter().enumerate().rev() {
                let f = gfx::font(13.0, if *primary { 600 } else { 500 });
                let bw = gfx::text_width(&p, label, f.clone()) + 24.0 + 2.0;
                x -= bw;
                let br = Rect::from_min_size(Pos2::new(x, fy), Vec2::new(bw, 32.0));
                let resp = kit.hit(br, ("explain-btn", i), true);
                foot.push(resp.id);
                let hov = resp.hovered();
                let (bg, border, fg) = if *primary {
                    (if hov { pal.panel2 } else if pal.dark { pal.panel3 } else { pal.bg }, if pal.dark { Color32::TRANSPARENT } else { pal.line }, pal.text)
                } else { (if hov { pal.panel2 } else { Color32::TRANSPARENT }, Color32::TRANSPARENT, if hov { pal.text } else { pal.muted }) };
                gfx::box_rect(&p, br, 6.0, bg, border);
                gfx::text_in_line(&p, x + 13.0, fy, 32.0, label, f, fg);
                if resp.clicked() { if *primary { add = true; } else { close = true; again = d.why.is_some(); } }
                x -= 8.0;
            }
            for &id in foot.iter().rev() { crate::keyfocus::tail(id); }
        }
        self.svg = svg;
        let keys = ctx.input(|i| (i.key_pressed(Key::Escape), i.key_pressed(Key::Enter)));
        if keys.0 { close = true; }
        if keys.1 && (d.move_text.is_some() || d.why.is_some()) { add = true; }
        if add {
            if let Some(v) = &d.why { self.why_show(v); }
            else if let Some(m) = &d.move_text { self.add_comment(d.node, m); }
            close = true;
        }
        if close { self.dialog = None; }
        if again { self.why_start(&ctx); }
    }
}

fn t_event(ev: &str) -> String {
    match ev {
        "Training" | "Puzzle set" | "Endgame practice" | "rsBase game" | "rsBase play-out" | "My White repertoire" | "My Black repertoire" => t(ev),
        _ => ev.to_string(),
    }
}

/// Critical positions of the opening are blue, of the middlegame red and of the endgame green, as in ChessBase.
fn critical_color(pal: &Palette, kind: u8) -> Color32 { match kind { 1 => pal.great, 2 => pal.blunder, _ => pal.good } }

/// A frame around a move that is marked as a critical position, and what it means
fn critical_frame(p: &egui::Painter, pal: &Palette, r: Rect, kind: u8, resp: &egui::Response) {
    let Some((_, name)) = (kind as usize).checked_sub(1).and_then(|i| crate::chess::game::CRITICAL.get(i)) else { return };
    let c = critical_color(pal, kind);
    gfx::box_rect(p, r, 4.0, theme::with_alpha(c, 0.16), c);
    resp.clone().on_hover_text(format!("{}: {}", t("Critical position"), t(name)));
}

fn nag_color(pal: &Palette, g: u8) -> Color32 {
    match g { 1 => pal.great, 2 => pal.mistake, 3 => pal.brilliant, 4 => pal.blunder, 5 => pal.interesting, 6 => pal.dubious, _ => pal.muted }
}

fn logo_texture(ctx: &Context) -> Option<egui::TextureHandle> {
    let id = egui::Id::new("rsbase-logo");
    if let Some(t) = ctx.data(|d| d.get_temp::<egui::TextureHandle>(id)) { return Some(t); }
    let img = decode_png(include_bytes!("../assets/img/logo.png"))?;
    let t = ctx.load_texture("logo", img, egui::TextureOptions::LINEAR);
    ctx.data_mut(|d| d.insert_temp(id, t.clone()));
    Some(t)
}

pub fn decode_png(bytes: &[u8]) -> Option<egui::ColorImage> {
    let mut dec = png::Decoder::new(std::io::Cursor::new(bytes));
    dec.set_transformations(png::Transformations::normalize_to_color8() | png::Transformations::ALPHA);
    let mut r = dec.read_info().ok()?;
    let mut buf = vec![0; r.output_buffer_size()?];
    let info = r.next_frame(&mut buf).ok()?;
    let (w, h) = (info.width as usize, info.height as usize);
    let data = &buf[..info.buffer_size()];
    let rgba: Vec<u8> = match info.color_type {
        png::ColorType::Rgba => data.to_vec(),
        png::ColorType::GrayscaleAlpha => data.chunks(2).flat_map(|c| [c[0], c[0], c[0], c[1]]).collect(),
        _ => return None,
    };
    Some(egui::ColorImage::from_rgba_unmultiplied([w, h], &rgba))
}

fn save_png(path: &str, img: &egui::ColorImage) {
    if path.starts_with("tour:") { return; }   // the walk of tour.rs without a folder
    let Ok(f) = std::fs::File::create(path) else { return };
    let mut enc = png::Encoder::new(std::io::BufWriter::new(f), img.size()[0] as u32, img.size()[1] as u32);
    enc.set_color(png::ColorType::Rgba);
    enc.set_depth(png::BitDepth::Eight);
    if let Ok(mut w) = enc.write_header() {
        let data: Vec<u8> = img.pixels().iter().flat_map(|c| c.to_srgba_unmultiplied()).collect();
        let _ = w.write_image_data(&data);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_pasted_position_opens_without_moves() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let fen = "8/8/4k3/8/8/4K3/4P3/8 w - - 0 1";
        let paste = |a: &mut RsApp, s: &str| {
            crate::app::tabs::tests::draw(vec![egui::Event::Paste(s.into())], (900.0, 600.0), |ui| a.keyboard(ui.ctx()));
        };
        paste(&mut a, "neither of them");
        assert_eq!(a.game.start_fen, START_FEN);
        paste(&mut a, &format!("[White \"Study\"]\n[SetUp \"1\"]\n[FEN \"{fen}\"]\n\n*\n"));
        assert_eq!((a.game.start_fen.as_str(), a.game.header("White")), (fen, Some("Study")));
    }

    #[test]
    fn move_annotations_on_other_keyboards() {
        // German Shift+2, Turkish Shift+2 and Shift+4, US Shift+1
        for (key, physical) in [(Key::Num2, Key::Num2), (Key::Quote, Key::Num2), (Key::Plus, Key::Num4), (Key::Exclamationmark, Key::Num1)] {
            assert_eq!(digit_key(key, Some(physical), Modifiers::SHIFT, false), physical);
        }
        // more engine lines, + without Shift, Ctrl+Shift, a digit that has no annotation
        assert_eq!(digit_key(Key::Plus, Some(Key::Num4), Modifiers::SHIFT, true), Key::Plus);
        assert_eq!(digit_key(Key::Plus, Some(Key::Num4), Modifiers::NONE, false), Key::Plus);
        assert_eq!(digit_key(Key::Quote, Some(Key::Num2), Modifiers::CTRL | Modifiers::SHIFT, false), Key::Quote);
        assert_eq!(digit_key(Key::Slash, Some(Key::Num7), Modifiers::SHIFT, false), Key::Slash);
    }
}

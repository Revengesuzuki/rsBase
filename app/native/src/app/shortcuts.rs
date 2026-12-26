// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The user's own shortcuts (Settings → Your shortcuts): every action below can get a key, which is checked before
//! the built-in ones. They are stored as settings.keys = {"Ctrl+Alt+D": "deep", ...}.

use egui::{Context, Key, Modifiers};

use super::{RsApp, View};
use crate::chess::pgn;
use crate::chess::position::START_FEN;
use crate::i18n::t;

/// Where a shortcut works. Any = in every view, Board = on the analysis screen, Edit = on the analysis screen while
/// the game can be edited
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Scope { Any, Board, Edit }

pub const ACTIONS: [(&str, &str, Scope); 45] = [
    ("next", "Next move", Scope::Board), ("prev", "Previous move", Scope::Board), ("start", "Start of the game", Scope::Board), ("end", "End of the game", Scope::Board),
    ("varUp", "Previous variation at this point", Scope::Board), ("varDown", "Next variation at this point", Scope::Board), ("exitVar", "Leave the variation", Scope::Board), ("fold", "Fold or unfold the variation (on the main line: all)", Scope::Board),
    ("goto", "Go to move number", Scope::Board), ("typeMove", "Type a move", Scope::Board), ("autoplay", "Autoplay / stop", Scope::Board), ("flip", "Flip board", Scope::Board),
    ("engine", "Engine on / off", Scope::Board), ("engine2", "Second engine on / off", Scope::Board), ("threat", "Show the threat", Scope::Board),
    ("explain", "Explain the move and the position", Scope::Board), ("whynot", "Why not this move?", Scope::Board), ("walk", "Explain the engine’s line", Scope::Board), ("bestMove", "Play the engine’s best move", Scope::Edit),
    ("bestLine", "Add the engine’s best line as a variation", Scope::Edit), ("deep", "Deep Analysis (start / stop)", Scope::Board),
    ("playout", "Play out the position (engine games from here)", Scope::Board), ("analyze", "Analyze the whole game", Scope::Board), ("report", "Game report", Scope::Board),
    ("novelty", "Find the novelty", Scope::Board), ("comment", "Comment after the move", Scope::Edit), ("diagram", "Diagram after the move (on / off)", Scope::Edit),
    ("undo", "Undo", Scope::Edit), ("redo", "Redo", Scope::Edit), ("newGame", "New game", Scope::Any), ("newTab", "New game tab", Scope::Any), ("open", "Open PGN", Scope::Any),
    ("saveDb", "Save to database", Scope::Any), ("savePgn", "Save as PGN file", Scope::Any), ("copyPgn", "Copy PGN", Scope::Board), ("copyFen", "Copy FEN", Scope::Board),
    ("print", "Print the game, PDF or HTML file", Scope::Board), ("replay", "Replay training", Scope::Board), ("quizEdit", "Training question at this position", Scope::Edit),
    ("quizSolve", "Solve the training questions", Scope::Board), ("training", "Training", Scope::Any), ("play", "Play against the engine", Scope::Any),
    ("viewAnalysis", "Analysis screen", Scope::Any), ("viewDatabase", "Database screen", Scope::Any), ("viewSettings", "Settings screen", Scope::Any),
];

pub fn action_label(id: &str) -> String { ACTIONS.iter().find(|a| a.0 == id).map(|a| t(a.1)).unwrap_or_else(|| id.to_string()) }

/// The name of a key as it is stored ("Ctrl+Alt+D", "Shift+F6", "Page Up"), or None for a key without a name
pub fn combo_of(k: Key, m: Modifiers) -> Option<String> {
    let name = k.name();
    let key = match k {
        Key::Space => "Space".to_string(), Key::ArrowLeft => "←".into(), Key::ArrowRight => "→".into(), Key::ArrowUp => "↑".into(), Key::ArrowDown => "↓".into(),
        Key::Enter => "Enter".into(), Key::Tab => "Tab".into(), Key::Backspace => "Backspace".into(), Key::Delete => "Del".into(), Key::Insert => "Ins".into(),
        Key::Home => "Home".into(), Key::End => "End".into(), Key::PageUp => "Page Up".into(), Key::PageDown => "Page Down".into(), Key::Escape => "Esc".into(),
        Key::Num0 | Key::Num1 | Key::Num2 | Key::Num3 | Key::Num4 | Key::Num5 | Key::Num6 | Key::Num7 | Key::Num8 | Key::Num9 => name.to_string(),
        _ if name.len() == 1 => name.to_uppercase(),
        _ if name.starts_with('F') && name[1..].parse::<u32>().is_ok() => name.to_string(),
        Key::Minus => "-".into(), Key::Plus | Key::Equals => "+".into(), Key::Comma => ",".into(), Key::Period => ".".into(), Key::Slash => "/".into(),
        Key::Semicolon => ";".into(), Key::OpenBracket => "[".into(), Key::CloseBracket => "]".into(), Key::Backslash => "\\".into(), Key::Quote => "'".into(), Key::Backtick => "`".into(),
        _ => return None,
    };
    let mut parts = vec![];
    if m.ctrl || m.command || m.mac_cmd { parts.push("Ctrl".to_string()); }
    if m.alt { parts.push("Alt".into()); }
    if m.shift { parts.push("Shift".into()); }
    parts.push(key);
    Some(parts.join("+"))
}

impl RsApp {
    /// The saved shortcuts, without unknown actions
    pub(super) fn user_keys(&self) -> Vec<(String, String)> {
        self.s.keys.iter().filter(|(c, id)| c.len() < 40 && ACTIONS.iter().any(|a| a.0 == id.as_str())).map(|(c, id)| (c.clone(), id.clone())).collect()
    }

    /// Sets a shortcut. An action has one key, and a key has one action.
    pub(super) fn set_key(&mut self, id: &str, combo: &str) {
        self.s.keys.retain(|c, a| a != id && c != combo);
        if !combo.is_empty() { self.s.keys.insert(combo.to_string(), id.to_string()); }
        self.s.save();
    }

    /// The keyboard handler calls this first. Returns true when the key is one of the user's shortcuts and its action
    /// ran.
    pub(super) fn run_user_key(&mut self, ctx: &Context, k: Key, m: Modifiers) -> bool {
        let Some(combo) = combo_of(k, m) else { return false };
        let Some(id) = self.s.keys.get(&combo).cloned() else { return false };
        let Some(&(_, _, scope)) = ACTIONS.iter().find(|a| a.0 == id) else { return false };
        if scope != Scope::Any && self.view != View::Analysis { return false; }
        if scope == Scope::Edit && !self.can_edit() { return false; }
        // during a game, a match or training the board reacts only to stepping through the moves, as for the built-in keys
        if scope != Scope::Any && !self.in_analysis() && !matches!(id.as_str(), "next" | "prev" | "start" | "end" | "varUp" | "varDown" | "typeMove" | "flip" | "copyPgn" | "copyFen" | "print") { return false; }
        self.run_action(ctx, &id);
        true
    }

    pub(super) fn run_action(&mut self, ctx: &Context, id: &str) {
        match id {
            "next" => self.step(true),
            "prev" => self.step(false),
            "start" => { self.board.cancel_anim(); let r = self.game.root; self.go_to(r); }
            "end" => { self.board.cancel_anim(); let n = self.end_node(); self.go_to(n); }
            "varUp" => self.sibling(-1),
            "varDown" => self.sibling(1),
            "exitVar" => { let _ = self.more_key(Key::M, Modifiers::NONE); }
            "fold" => match self.game.variation_start(self.game.current) { Some(h) => self.toggle_fold(h), None => self.toggle_fold_all() },
            "goto" => { let _ = self.more_key(Key::G, Modifiers::CTRL); }
            "typeMove" => self.open_typed_move(),
            "autoplay" => self.toggle_autoplay(),
            "flip" => self.flip(),
            "engine" => self.toggle_engine(ctx, None),
            "explain" => self.explain_current(ctx),
            "whynot" => self.why_start(ctx),
            "walk" => self.walk_open(&[]),
            "bestMove" => self.insert_best(false),
            "bestLine" => self.insert_best(true),
            "deep" => self.deep_click(),
            "analyze" => self.analyze_game_click(),
            "report" => self.open_report(),
            "comment" => { let n = self.game.current; self.edit_comment(n, false); }
            "diagram" => { let n = self.game.current; self.toggle_diagram(n); }
            "undo" => self.undo(),
            "redo" => self.redo(),
            "newGame" => if self.open_new_game(START_FEN) { self.view = View::Analysis; },
            "open" => self.open_pgn_file(ctx),
            "savePgn" => self.save_game(),
            "copyPgn" => { ctx.copy_text(pgn::write_pgn(&self.game, true, true)); self.show_toast(&t("PGN copied"), false); }
            "copyFen" => { ctx.copy_text(self.game.pos().to_fen()); self.show_toast(&t("FEN copied"), false); }
            "print" => self.print_game(),
            "newTab" => { self.new_tab(); }
            "threat" => self.show_threat(ctx),
            "novelty" => self.find_novelty(),
            "saveDb" => self.save_to_db(),
            "viewDatabase" => self.view = View::Database,
            "viewSettings" => self.view = View::Settings,
            other => self.run_more_action(ctx, other),
        }
    }
}

impl RsApp {
    /// Further actions: second engine, play out, replay training, training questions, training, play
    fn run_more_action(&mut self, ctx: &Context, id: &str) {
        match id {
            "engine2" => self.toggle_engine2(ctx),
            "playout" => self.game_menu_action("gm-playout", egui::Pos2::ZERO),
            "replay" => self.start_replay_dialog(),
            "quizEdit" => { let n = self.game.current; if !self.game.node(n).children.is_empty() { self.edit_quiz(n); } }
            "quizSolve" => self.start_quiz(ctx),
            "training" => self.open_training_menu(ctx),
            "play" => self.start_play_dialog(),
            "viewAnalysis" => self.open_analysis(),
            _ => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn redo_can_have_a_key_of_its_own() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        let ctx = Context::default();
        assert!(a.load_pgn_text("1. d4 d5 *"));
        a.view = View::Analysis;
        a.s.keys.insert("Ctrl+Alt+U".into(), "redo".into());
        let d5 = a.game.mainline()[1];
        a.snapshot();
        a.game.node_mut(d5).comment = "solid".into();
        a.undo();
        assert!(a.game.node(d5).comment.is_empty());
        assert!(a.run_user_key(&ctx, Key::U, Modifiers::CTRL | Modifiers::ALT));
        assert_eq!(a.game.node(d5).comment, "solid");
    }

    #[test]
    fn the_list_names_the_keys_of_the_game_list() {
        let all: Vec<String> = crate::app::settings_view::shortcut_groups().into_iter().flat_map(|g| g.1).map(|x| x.0).collect();
        for k in [&crate::i18n::keys("F11 / Ctrl+F11".into()), "↑ ↓ (in the list)", "Page Up / Down (in the list)", "Home / End (in the list)", "Enter (in the list)", "Esc (in the list)"] { assert!(all.iter().any(|x| x == k), "{k}"); }
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! "My analysed games": every game that was analysed with "Analyze game" is kept in one PGN file in the app's data
//! folder. A game that is analysed again replaces its earlier copy (the one with the same rsBaseId tag). A finished game
//! against the engine goes to a file of its own, and moves from there to My analysed games when it is analysed.

use super::RsApp;
use crate::chess::pgn;
use crate::i18n::{t, tv};
use crate::online::split_games;

pub const MY_GAMES_FILE: &str = "My analysed games.pgn";
pub const PLAYED_FILE: &str = "Games against the engine.pgn";
const MAX_GAME: usize = 4 * 1024 * 1024;
const MAX_MY_GAMES: u64 = 512 * 1024 * 1024;

pub fn my_games_path() -> std::path::PathBuf { crate::settings::data_dir().join(MY_GAMES_FILE) }
pub fn played_path() -> std::path::PathBuf { crate::settings::data_dir().join(PLAYED_FILE) }

/// The file of a list: "mine" (analysed) or "played" (against the engine, not analysed yet)
fn path_of(list: &str) -> std::path::PathBuf { if list == "played" { played_path() } else { my_games_path() } }

/// The text of a file. The database core turns old Windows code pages into UTF-8; without it they are read as Latin-1.
pub(crate) fn decode(b: Vec<u8>) -> String {
    let b = if b.starts_with(&[0xEF, 0xBB, 0xBF]) { b[3..].to_vec() } else { b };
    String::from_utf8(b).unwrap_or_else(|e| {
        let b = e.into_bytes();
        crate::rsdb::to_utf8(&b).unwrap_or_else(|| b.iter().map(|&c| c as char).collect())
    })
}

pub fn valid_game_id(id: &str) -> bool { (1..=64).contains(&id.len()) && id.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_') }

fn others<'a>(existing: &'a str, id: &str) -> Vec<&'a str> {
    let tag = format!("[rsBaseId \"{id}\"]");
    split_games(existing).into_iter().filter(|g| !g.contains(&tag)).collect()
}

pub fn replace_game(existing: &str, pgn: &str, id: &str) -> String {
    let mut games = others(existing, id);
    games.push(pgn.trim());
    games.join("\n\n") + "\n"
}

pub fn count(list: &str) -> usize { std::fs::read(path_of(list)).map(decode).map(|t| split_games(&t).len()).unwrap_or(0) }

fn new_id() -> String {
    let mut x = (std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(7) as u64) ^ ((std::process::id() as u64) << 32);
    (0..9).map(|_| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; b"abcdefghijklmnopqrstuvwxyz0123456789"[(x % 36) as usize] as char }).collect()
}

fn save(path: &std::path::Path, pgn_text: &str, id: &str) -> Result<(), String> {
    if pgn_text.len() > MAX_GAME || !pgn_text.contains("[Event ") { return Err("Not a single game".into()); }
    if !valid_game_id(id) { return Err("Invalid game id".into()); }
    if std::fs::metadata(path).map(|m| m.len()).unwrap_or(0) > MAX_MY_GAMES { return Err("The file is full (512 MB)".into()); }
    // only a missing file counts as empty; after any other error the rewrite would leave this one game alone in it
    let existing = match std::fs::read(path) {
        Ok(b) => decode(b),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => String::new(),
        Err(e) => return Err(format!("Could not save: {e}")),
    };
    write(path, &replace_game(&existing, pgn_text, id))
}

fn write(path: &std::path::Path, text: &str) -> Result<(), String> {
    crate::settings::write_atomic(path, text).map_err(|e| format!("Could not save: {e}"))
}

/// Takes a game out of the file. True when it was there. A file without games is deleted.
fn take_out(path: &std::path::Path, id: &str) -> Result<bool, String> {
    let Ok(b) = std::fs::read(path) else { return Ok(false) };
    let text = decode(b);
    let left = others(&text, id);
    if left.len() == split_games(&text).len() { return Ok(false); }
    if left.is_empty() { std::fs::remove_file(path).map_err(|e| format!("Could not save: {e}"))?; } else { write(path, &(left.join("\n\n") + "\n"))?; }
    Ok(true)
}

impl RsApp {
    /// After "Analyze game": stores the game in My analysed games, if the setting is on.
    pub(super) fn save_to_my_games(&mut self) {
        if self.s.save_analysed && !self.game.mainline().is_empty() { self.keep_game("mine"); }
    }

    /// After a game against the engine: stores it, so that it is found again without an analysis.
    pub(super) fn save_played_game(&mut self) { self.keep_game("played"); }

    fn keep_game(&mut self, list: &'static str) {
        let mut id = self.game.header("rsBaseId").unwrap_or("").to_string();
        if !valid_game_id(&id) { id = new_id(); self.game.set_header("rsBaseId", &id); }
        let text = pgn::write_pgn(&self.game, true, true);
        self.mine_store_or_wait(list, text, id);
    }

    /// The list is open and has changes that are not in its file yet: those go in first, or the two would overwrite
    /// each other.
    fn mine_store_or_wait(&mut self, list: &'static str, text: String, id: String) {
        if self.db.kind == list && (self.db_unsaved() > 0 || self.db_saving()) {
            self.db.mine_after.push((list, text, id));
            self.db_flush("stay");
            return;
        }
        self.mine_game_store(list, &text, &id);
    }

    pub(super) fn mine_games_later(&mut self) { for (list, text, id) in std::mem::take(&mut self.db.mine_after) { self.mine_game_store(list, &text, &id); } }

    /// Stores the game in the file of the list. An empty text takes it out of the file.
    fn mine_game_store(&mut self, list: &'static str, text: &str, id: &str) {
        if text.is_empty() {
            if let Ok(true) = take_out(&path_of(list), id) { self.mine_changed(list); }
            return;
        }
        match save(&path_of(list), text, id) {
            Ok(()) => {
                self.mine_changed(list);
                if list == "played" { self.show_toast(&t("Saved to Games against the engine (Database)"), false); return; }
                self.show_toast(&t("Saved to My analysed games (Database)"), false);
                self.mine_store_or_wait("played", String::new(), id.to_string());
            }
            Err(e) if list == "played" => self.show_toast(&tv("Could not save to Games against the engine: {message}", &[("message", &crate::i18n::t_err(&e))]), true),
            Err(e) => self.show_toast(&tv("Could not save to My analysed games: {message}", &[("message", &crate::i18n::t_err(&e))]), true),
        }
    }

    fn mine_changed(&mut self, list: &str) {
        self.db.mine_count = None;
        if self.db.kind != list || self.db.total == 0 { return; }
        // this file is open in the Database view: it is read again, or closed when its last game is gone
        if path_of(list).exists() { self.db.reopen_mine = true; } else { self.db_forget_open(); }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn text_of_old_files_is_read() {
        assert_eq!(decode("\u{feff}Şanal".into()), "Şanal");
        assert_eq!(decode(b"[White \"H\xFCbner\"]\n".to_vec()), "[White \"Hübner\"]\n");
    }

    #[test]
    fn replace_by_id() {
        let a = "[Event \"a\"]\n[rsBaseId \"x1\"]\n\n1. e4 *\n\n[Event \"b\"]\n\n1. d4 *\n";
        let r = replace_game(a, "[Event \"a2\"]\n[rsBaseId \"x1\"]\n\n1. c4 *", "x1");
        assert_eq!(split_games(&r).len(), 2);
        assert!(r.contains("c4") && !r.contains("e4"));
        // games that were copied here from another file, with their tags in another order
        let b = "[White \"A\"]\n[Event \"c\"]\n\n1. b3 *\n\n".to_string() + a + "\n[White \"B\"]\n[Black \"C\"]\n\n{x\n[%clk 1] y} 1. f4 *\n";
        let r = replace_game(&b, "[Event \"b2\"]\n[rsBaseId \"x1\"]\n\n1. c4 *", "x1");
        assert!(split_games(&r).len() == 4 && r.contains("b3") && r.contains("f4"), "{r}");
        assert_eq!(split_games("[Event \"a\"]\n\n[Event \"b\"]\n\n*\n").len(), 2);
    }

    /// A finished game against the engine is kept in a list of its own, once, and moves to My analysed games when it is
    /// analysed. A game without a move is not kept.
    #[cfg(unix)]
    #[test]
    fn a_finished_game_is_kept_until_it_is_analysed() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.s.engine_path = "/bin/cat".into(); // stands in for an engine that never answers
        let ctx = egui::Context::default();
        let game = |a: &mut RsApp, moves: &[&str]| {
            a.reset_board();
            a.start_play(&ctx, crate::chess::position::Color::W, 60000.0, 0.0, 0, 0, (crate::chess::position::START_FEN.into(), vec![]), false, crate::engines::BUILTIN, None);
            for u in moves { let n = a.game.play_uci(u, a.last_mainline()).unwrap(); a.game.go_to(n); }
            a.play_resign();
        };
        game(&mut a, &[]);
        assert!(!played_path().exists());
        game(&mut a, &["d2d4"]);
        game(&mut a, &["e2e4", "e7e5"]);
        assert_eq!((count("played"), count("mine")), (2, 0));
        let text = decode(std::fs::read(played_path()).unwrap());
        assert!(text.contains("[Result \"0-1\"]") && text.contains("[Termination \"resignation\"]"), "{text}");
        // the setting is off: the game stays where it is
        a.s.save_analysed = false;
        a.save_to_my_games();
        assert_eq!((count("played"), count("mine")), (2, 0));
        a.s.save_analysed = true;
        a.save_to_my_games();
        assert_eq!((count("played"), count("mine")), (1, 1));
        assert!(decode(std::fs::read(my_games_path()).unwrap()).contains("e5"));
        // the last game of the open list moves: the list closes
        (a.db.kind, a.db.path, a.db.total) = ("played", played_path().to_string_lossy().to_string(), 1);
        assert!(a.open_pgn_text(&decode(std::fs::read(played_path()).unwrap()), ""));
        a.save_to_my_games();
        assert!(!played_path().exists() && a.db.total == 0 && a.db.at_home && !a.db.reopen_mine);
        assert_eq!(count("mine"), 2);
        a.quit_mode_engines();
    }
}

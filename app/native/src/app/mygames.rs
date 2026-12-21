//! "My analysed games": every game that was analysed with "Analyze game" is kept in one PGN file in the app's data
//! folder. A game that is analysed again replaces its earlier copy (the one with the same rsBaseId tag).

use super::RsApp;
use crate::chess::pgn;
use crate::i18n::{t, tv};

pub const MY_GAMES_FILE: &str = "My analysed games.pgn";
const MAX_GAME: usize = 4 * 1024 * 1024;
const MAX_MY_GAMES: u64 = 512 * 1024 * 1024;

pub fn my_games_path() -> std::path::PathBuf { crate::settings::data_dir().join(MY_GAMES_FILE) }

/// The text of a file: UTF-8, or Latin-1 as in many older PGN files
pub(crate) fn decode(b: Vec<u8>) -> String {
    let b = if b.starts_with(&[0xEF, 0xBB, 0xBF]) { b[3..].to_vec() } else { b };
    match String::from_utf8(b) { Ok(s) => s, Err(e) => e.into_bytes().iter().map(|&c| c as char).collect() }
}

pub fn split_games(pgn: &str) -> Vec<&str> {
    let mut starts = vec![];
    if pgn.starts_with("[Event ") { starts.push(0); }
    let mut from = 0;
    while let Some(i) = pgn[from..].find("\n[Event ") { starts.push(from + i + 1); from += i + 1; }
    let mut out = vec![];
    for (k, &s) in starts.iter().enumerate() {
        let e = starts.get(k + 1).copied().unwrap_or(pgn.len());
        let g = pgn[s..e].trim();
        if !g.is_empty() { out.push(g); }
    }
    out
}

pub fn valid_game_id(id: &str) -> bool { (1..=64).contains(&id.len()) && id.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_') }

pub fn replace_game(existing: &str, pgn: &str, id: &str) -> String {
    let tag = format!("[rsBaseId \"{id}\"]");
    let mut games: Vec<&str> = split_games(existing).into_iter().filter(|g| !g.contains(&tag)).collect();
    games.push(pgn.trim());
    games.join("\n\n") + "\n"
}

pub fn count() -> usize { std::fs::read(my_games_path()).map(decode).map(|t| split_games(&t).len()).unwrap_or(0) }

fn new_id() -> String {
    let mut x = (std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(7) as u64) ^ ((std::process::id() as u64) << 32);
    (0..9).map(|_| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; b"abcdefghijklmnopqrstuvwxyz0123456789"[(x % 36) as usize] as char }).collect()
}

fn save(pgn_text: &str, id: &str) -> Result<(), String> {
    if pgn_text.len() > MAX_GAME || !pgn_text.contains("[Event ") { return Err("Not a single game".into()); }
    if !valid_game_id(id) { return Err("Invalid game id".into()); }
    let path = my_games_path();
    if std::fs::metadata(&path).map(|m| m.len()).unwrap_or(0) > MAX_MY_GAMES { return Err("My analysed games is full (512 MB); start a new file".into()); }
    // only a missing file counts as empty; after any other error the rewrite would leave this one game alone in it
    let existing = match std::fs::read(&path) {
        Ok(b) => decode(b),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => String::new(),
        Err(e) => return Err(format!("Could not save: {e}")),
    };
    let text = replace_game(&existing, pgn_text, id);
    let tmp = path.with_extension("pgn.tmp");
    std::fs::write(&tmp, text.as_bytes()).map_err(|e| format!("Could not save: {e}"))?;
    std::fs::rename(&tmp, &path).map_err(|e| format!("Could not save: {e}"))
}

impl RsApp {
    /// After "Analyze game": stores the game in My analysed games, if the setting is on.
    pub(super) fn save_to_my_games(&mut self) {
        if !self.s.save_analysed || self.game.mainline().is_empty() { return; }
        let mut id = self.game.header("rsBaseId").unwrap_or("").to_string();
        if !valid_game_id(&id) { id = new_id(); self.game.set_header("rsBaseId", &id); }
        let text = pgn::write_pgn(&self.game, true, true);
        // The list is open and has changes that are not in its file yet: those go in first, or the two would
        // overwrite each other.
        if self.db.kind == "mine" && (self.db_unsaved() > 0 || self.db_saving()) {
            self.db.mine_after.push((text, id));
            self.db_flush("stay");
            return;
        }
        self.mine_game_store(&text, &id);
    }

    pub(super) fn mine_games_later(&mut self) { for (text, id) in std::mem::take(&mut self.db.mine_after) { self.mine_game_store(&text, &id); } }

    fn mine_game_store(&mut self, text: &str, id: &str) {
        match save(text, id) {
            Ok(()) => {
                self.db.mine_count = Some(count());
                // if this file is open in the Database view, read it again
                if self.db.kind == "mine" && self.db.total > 0 { self.db.reopen_mine = true; }
                self.show_toast(&t("Saved to My analysed games (Database)"), false);
            }
            Err(e) => self.show_toast(&tv("Could not save to My analysed games: {message}", &[("message", &e)]), true),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn replace_by_id() {
        let a = "[Event \"a\"]\n[rsBaseId \"x1\"]\n\n1. e4 *\n\n[Event \"b\"]\n\n1. d4 *\n";
        let r = replace_game(a, "[Event \"a2\"]\n[rsBaseId \"x1\"]\n\n1. c4 *", "x1");
        assert_eq!(split_games(&r).len(), 2);
        assert!(r.contains("c4") && !r.contains("e4"));
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The menu of a row in the game list, and the actions for selected games: open, medals, copy as PGN (Ctrl+C), add to
//! the clip database, delete (Del) and restore (Ctrl+Z). The C++ core does the work. The numbers of games that are
//! not on the screen are fetched first, 2,000 at a time.

use egui::{Pos2, Rect, Vec2};

use super::deep::Menu;
use super::RsApp;
use crate::gfx;
use crate::i18n::{t, tn, tv};
use crate::pattern::MEDALS;
use crate::widgets::Kit;

/// how many game numbers one rsdb command gets, because a line can have at most 4,000 characters
pub const CHUNK: usize = 300;
// numbers of eight digits, each with an encoded comma
const _: () = assert!(CHUNK * 11 + 40 < 4000);
const COPY_TEXT_MAX: usize = 2000;
/// how many games can be merged into one at a time
const MERGE_MAX: usize = 200;
pub const CLIP_FILE: &str = "Clip database.pgn";

/// A job over the selected rows: "copy", "clip" or "delete"
#[derive(Clone, Debug)]
pub struct PickJob { pub kind: &'static str, pub idx: Vec<usize>, pub gids: Vec<u32>, pub texts: Vec<String>, pub done: usize, pub chunks: usize, pub busy: bool,
    /// for "copyto": the file that receives the games, and its name in the message. For "settag": the tag and
    /// its new text
    pub target: String, pub label: String }

impl PickJob {
    /// Does it read the texts of the games? The other kinds send commands with the numbers of the games.
    fn reads(&self) -> bool { matches!(self.kind, "copy" | "merge-new" | "merge-into" | "print") }
}

/// So many games are asked for before the answers come.
const AHEAD: usize = 200;

#[derive(Clone, Debug)]
pub struct MedalsDlg { pub row: usize, pub gid: u32, pub who: String, pub on: Vec<bool> }

pub fn clip_path() -> String { crate::settings::data_dir().join(CLIP_FILE).to_string_lossy().to_string() }

impl RsApp {
    pub(super) fn picked(&self) -> Vec<usize> {
        if !self.db.marked.is_empty() { self.db.marked.iter().copied().collect() } else { self.db.selected.into_iter().collect() }
    }

    pub(super) fn open_row_menu(&mut self, i: usize, at: Pos2) {
        if !self.db.marked.contains(&i) { self.db.selected = Some(i); self.db.marked = [i].into_iter().collect(); }
        let n = self.db.marked.len().max(1);
        let many = n > 1;
        let games = tn("{n} game", "{n} games", n as i64, &[]);
        let what = if many { games.clone() } else { t("the game") };
        let mut items: Vec<Option<(String, String, &'static str)>> = vec![];
        if !many {
            items.push(Some((t("Open game"), "Enter".into(), "db-open")));
            items.push(Some((t("Medals…"), String::new(), "db-medals")));
            items.push(None);
        }
        let merge_ok = n <= MERGE_MAX;
        items.push(Some((if many { tv("Merge the {games} into a new game", &[("games", &games)]) } else { t("Merge games: pick two or more (Ctrl+click)") }, String::new(), if many && merge_ok { "db-merge-new" } else { "" })));
        items.push(Some((if many { tv("Merge the {games} into the game on the board", &[("games", &games)]) } else { t("Merge into the game on the board") }, String::new(), if merge_ok { "db-merge-into" } else { "" })));
        items.push(None);
        items.push(Some((tv("Copy {x} as PGN", &[("x", &what)]), "Ctrl+C".into(), "db-copy")));
        if self.db.kind != "clip" { items.push(Some((tv("Add {x} to the clip database", &[("x", &what)]), String::new(), "db-clip"))); }
        items.push(Some((tv("Copy {x} to another database…", &[("x", &what)]), String::new(), "db-copyto")));
        items.push(Some((t("Change the game data…"), String::new(), "db-settag")));
        items.push(None);
        items.push(Some((if many { tv("Delete the {games}", &[("games", &games)]) } else { t("Delete game") }, "Del".into(), "db-delete")));
        self.db.menu_row = Some(i);
        self.menu = Some(Menu { at, items });
    }

    pub(super) fn db_menu_action_at(&mut self, i: usize, key: &str) { self.db.menu_row = Some(i); self.db_menu_action(key); }

    pub(super) fn db_menu_action(&mut self, key: &str) {
        let Some(i) = self.db.menu_row.take() else { return };
        match key {
            "db-open" => self.db_open_row(i),
            "db-medals" => self.open_medals(i),
            "db-copy" => self.pick_start("copy"),
            "db-clip" => self.pick_start("clip"),
            "db-delete" => self.pick_start("delete"),
            "db-settag" => self.open_tag_ask(),
            "db-copyto" => self.open_copy_to(),
            "db-merge-new" => self.pick_start("merge-new"),
            "db-merge-into" => self.pick_start("merge-into"),
            _ => {}
        }
    }

    pub(super) fn pick_start(&mut self, kind: &'static str) {
        if self.db.job.is_some() { return; }
        let idx = self.picked();
        if idx.is_empty() { return; }
        if kind.starts_with("merge") && idx.len() > MERGE_MAX {
            self.show_toast(&tv("At most {MERGE_MAX} games can be merged at once", &[("MERGE_MAX", &MERGE_MAX.to_string())]), false);
            return;
        }
        if kind == "merge-new" && idx.len() < 2 { self.show_toast(&t("Pick two or more games (Ctrl+click or Shift+click)"), false); return; }
        if kind == "copy" && idx.len() > COPY_TEXT_MAX {
            self.show_toast(&tv("At most {COPY_TEXT_MAX} games can go to the clipboard; use “Copy to another database”", &[("COPY_TEXT_MAX", &crate::i18n::format_int(COPY_TEXT_MAX as i64))]), false);
            return;
        }
        self.db.job = Some(PickJob { kind, idx, gids: vec![], texts: vec![], done: 0, chunks: 0, busy: false, target: String::new(), label: String::new() });
        self.pick_step();
    }

    /// Copies the selected games to the end of another PGN file.
    pub(super) fn pick_start_to(&mut self, target: String, label: String) { self.pick_start_with("copyto", target, label); }

    pub(super) fn pick_start_with(&mut self, kind: &'static str, target: String, label: String) {
        if self.db.job.is_some() { return; }
        let idx = self.picked();
        if idx.is_empty() { return; }
        self.db.job = Some(PickJob { kind, idx, gids: vec![], texts: vec![], done: 0, chunks: 0, busy: false, target, label });
        self.pick_step();
    }

    /// Sends the next request of the job. Called after each answer.
    pub(super) fn pick_step(&mut self) {
        let Some(mut j) = self.db.job.take() else { return };
        if j.busy { self.db.job = Some(j); return; }
        // 1. the numbers of the games that are not on the screen
        if j.gids.is_empty() {
            let missing: Vec<usize> = j.idx.iter().copied().filter(|i| !self.db.rows.contains_key(i)).collect();
            if let (Some(&a), Some(&b)) = (missing.first(), missing.last()) {
                let n = (b - a + 1).min(2000);
                j.busy = true;
                let tok = self.db.token;
                self.db.job = Some(j);
                if !self.db_pick_request("rows", &[a.to_string(), n.to_string()], tok) { self.db.job = None; }
                return;
            }
            j.gids = j.idx.iter().filter_map(|i| self.db.rows.get(i).map(|r| r.gid())).collect();
            if j.gids.is_empty() { return; }
        }
        let tok = self.db.token;
        match j.kind {
            "copy" | "merge-new" | "merge-into" | "print" => {
                // several games are asked for ahead of the answers, which come in the same order; one per frame would
                // make 200 games take seconds. `chunks` counts the games asked for.
                while j.chunks < j.gids.len() && j.chunks < j.texts.len() + AHEAD {
                    if !self.db_pick_request("game", &[j.gids[j.chunks].to_string()], tok) { return; }
                    j.chunks += 1;
                }
                if j.texts.len() < j.gids.len() { self.db.job = Some(j); return; }
                let all: Vec<String> = j.texts.iter().map(|s| s.trim().to_string()).collect();
                // a game that could not be read was reported when its answer came
                if all.iter().any(|x| x.is_empty()) { return; }
                if j.kind == "print" { self.print_db_texts(&all); return; }
                if j.kind != "copy" { self.merge_texts(&all, j.kind == "merge-into"); return; }
                self.db.copy_text = Some(all.join("\n\n") + "\n");
                self.show_toast(&tv("{count} copied as PGN", &[("count", &tn("{n} game", "{n} games", all.len() as i64, &[]))]), false);
            }
            _ => {
                let start = j.chunks * CHUNK;
                if start < j.gids.len() {
                    let part = j.gids[start..(start + CHUNK).min(j.gids.len())].iter().map(|g| g.to_string()).collect::<Vec<_>>().join(",");
                    j.busy = true;
                    let args = match j.kind { "clip" => vec![clip_path(), part], "copyto" => vec![j.target.clone(), part], "settag" => vec![part, j.target.clone(), j.label.clone()], _ => vec![part] };
                    let cmd = match j.kind { "delete" | "settag" => j.kind, _ => "append" };
                    self.db.job = Some(j);
                    if !self.db_pick_request(cmd, &args, tok) { self.db.job = None; }
                    return;
                }
                if j.kind == "clip" || j.kind == "copyto" {
                    let count = tn("{n} game", "{n} games", j.done as i64, &[]);
                    if j.kind == "clip" { self.show_toast(&tv("{count} added to the clip database", &[("count", &count)]), false); }
                    else { self.show_toast(&tv("{count} copied to {x}", &[("count", &count), ("x", &j.label)]), false); }
                    if j.kind == "clip" || j.target == clip_path() { self.db.clip_count = None; }
                } else if j.kind == "settag" {
                    self.db.tree_ready = false;
                    self.db_apply_filter();
                    self.show_toast(&tn("{n} game changed.", "{n} games changed.", j.done as i64, &[]), false);
                } else {
                    let first = j.idx.iter().copied().min().unwrap_or(0);
                    let one_n = if j.gids.len() == 1 && j.done == 1 { self.db.rows.values().find(|r| r.gid() == j.gids[0]).map(|r| r.n()) } else { None };
                    self.db.last_deleted = j.gids.clone();
                    self.db.total = self.db.total.saturating_sub(j.done);
                    self.db.tree_ready = false;
                    self.db_apply_filter();
                    self.db.selected = Some(first);
                    self.db.marked = [first].into_iter().collect();
                    let msg = match one_n {
                        Some(n) => tv("Game {n} deleted. Ctrl+Z brings it back.", &[("n", &n.to_string())]),
                        None => {
                            let count = tn("{n} game", "{n} games", j.done as i64, &[]);
                            tv("{count} deleted. Ctrl+Z brings them back.", &[("count", &count)])
                        }
                    };
                    self.show_toast(&msg, false);
                }
            }
        }
    }

    /// Handles the core's answer to a request of the job.
    pub(super) fn pick_answer(&mut self, ok: Result<crate::rsdb::Reply, String>) {
        let Some(mut j) = self.db.job.take() else { return };
        j.busy = false;
        let r = match ok {
            Ok(r) => r,
            Err(e) => {
                self.show_toast(&e, true);
                // the answers for the games asked for ahead still come, and must not reach the next job
                if j.gids.is_empty() || !j.reads() { return; }
                Default::default()
            }
        };
        if j.gids.is_empty() {
            // remember the numbers of the games
            for f in &r.rows {
                if f.first().map(|s| s.as_str()) != Some("row") || f.len() < 13 { continue; }
                let vi: usize = f[1].parse().unwrap_or(0);
                if self.db.rows.contains_key(&vi) { continue; }
                let g = |k: usize| f.get(k).cloned().unwrap_or_default();
                self.db.rows.insert(vi, super::database::Row::new(f[2].parse().unwrap_or(0), f[3].parse().unwrap_or(0), [g(4), g(5), g(6), g(7), g(8), g(9), g(10), g(11), g(13), g(14), g(15), g(16)]));
            }
            if r.rows.is_empty() { return; }
        } else if j.reads() {
            j.texts.push(r.rows.iter().map(|x| x.get(1).cloned().unwrap_or_default()).collect::<Vec<_>>().join("\n"));
        } else {
            j.done += r.info.first().and_then(|x| x.parse::<usize>().ok()).unwrap_or(0);
            j.chunks += 1;
        }
        self.db.job = Some(j);
        self.pick_step();
    }

    /// Merges games. into = false: the first game is the base and the others become its variations; Ctrl+Z brings
    /// back the game that was on the board. into = true: all games are merged into the game on the board, as one undo
    /// step.
    fn merge_texts(&mut self, texts: &[String], into: bool) {
        use crate::chess::merge::{game_label, merge_into};
        // a running game, match or exercise keeps its board; its next move would become a variation of what is added here
        let over = matches!(&self.md.mode, super::modes::Mode::Play(p) if p.over);
        let why = self.busy_reason().or_else(|| (into && !over && !self.in_analysis()).then(|| t("Analysis is off during a game or match")));
        if let Some(why) = why { self.show_toast(&why, false); return; }
        let mut games = vec![];
        let mut broken = 0usize;
        for x in texts { match crate::chess::pgn::parse_game(x) { Ok(g) => games.push(g), Err(_) => broken += 1 } }
        let sources: Vec<crate::chess::game::Game> = if into { games.clone() } else { games.iter().skip(1).cloned().collect() };
        if sources.is_empty() { self.show_toast(&t("No game could be read"), true); return; }
        let (mut added, mut trans, mut skipped) = (0usize, 0usize, broken);
        let mut run = |base: &mut crate::chess::game::Game| {
            for g in &sources {
                let r = merge_into(base, g, &game_label(g));
                if !r.ok { skipped += 1; continue; }
                added += r.added; trans += r.transpositions;
            }
        };
        let mut base = if into { self.game.clone() } else { games[0].clone() };
        run(&mut base);
        let tail = [
            tn("{n} move added", "{n} moves added", added as i64, &[]),
            if trans > 0 { tn("{n} transposition joined", "{n} transpositions joined", trans as i64, &[]) } else { String::new() },
            if skipped > 0 { tn("{n} game skipped (another start position or unreadable)", "{n} games skipped (another start position or unreadable)", skipped as i64, &[]) } else { String::new() },
        ].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(", ");
        if into {
            if added > 0 { let cur = self.game.current; self.edit(move |g| { base.current = cur; *g = base; true }, None); }
            self.view = super::View::Analysis;
            let msg = if added > 0 { tv("Merged into the game on the board: {tail}. Ctrl+Z undoes it.", &[("tail", &tail)]) }
                else { tv("Nothing new to add{x}", &[("x", &if skipped > 0 { format!("; {tail}") } else { String::new() })]) };
            self.show_toast(&msg, false);
            return;
        }
        self.snapshot_as(true);
        base.current = base.root;
        let pgn = crate::chess::pgn::write_pgn(&base, true, true);
        if self.load_pgn_text(&pgn) {
            self.view = super::View::Analysis;
            self.show_toast(&tv("Merged {length} games into a new game: {tail}", &[("length", &games.len().to_string()), ("tail", &tail)]), false);
        }
    }

    pub(super) fn undelete_last(&mut self) {
        let gids = std::mem::take(&mut self.db.last_deleted);
        self.db.restoring = (0, 0);
        for part in gids.chunks(CHUNK) {
            if self.db_undelete_request(part.iter().map(|g| g.to_string()).collect::<Vec<_>>().join(",")) { self.db.restoring.0 += 1; }
        }
    }

    /// One part of the deleted games is back; after the last one the list is read again.
    pub(super) fn undelete_answer(&mut self, back: usize) {
        self.db.restoring.0 = self.db.restoring.0.saturating_sub(1);
        self.db.restoring.1 += back;
        if self.db.restoring.0 > 0 { return; }
        let back = self.db.restoring.1;
        self.db.total += back;
        self.db.tree_ready = false;
        self.db_apply_filter();
        self.show_toast(&if back == 1 { t("Game restored") } else { tn("{n} game restored", "{n} games restored", back as i64, &[]) }, false);
    }

    // ---------------------------------------------------------------- medals

    fn open_medals(&mut self, i: usize) {
        let Some(r) = self.db.rows.get(&i) else { return };
        let have: Vec<&str> = r.medals().split([' ', ',']).filter(|s| !s.is_empty()).collect();
        let who = [r.white(), r.black()].iter().filter(|x| !x.is_empty() && **x != "?").cloned().collect::<Vec<_>>().join(" – ");
        let who = if who.is_empty() { format!("#{}", r.n()) } else { who };
        self.db.medals = Some(MedalsDlg { row: i, gid: r.gid(), who, on: MEDALS.iter().map(|m| have.contains(&m.0)).collect() });
    }

    pub(super) fn medals_saved(&mut self, row: usize, medals: String) {
        if !medals.is_empty() { self.db.medal_games = self.db.medal_games.max(1); }
        if let Some(r) = self.db.rows.get_mut(&row) { r.set_medals(medals); }
    }

    /// The dialog for the medals, in two columns
    pub(super) fn medals_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(mut d) = self.db.medals.clone() else { return };
        let pal = self.pal;
        let rows = MEDALS.len().div_ceil(2);
        let line = 13.5f32 * 1.45;
        let body_h = rows as f32 * line + (rows as f32 - 1.0) * 10.0;
        let title = tv("Medals: {who}", &[("who", &d.who)]);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "medals", &title, 460.0, body_h, &[t("Cancel"), t("Save")]);
        let p = ui.painter().clone().with_layer_id(layer);
        let mut svg = std::mem::take(&mut self.svg);
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
            let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
            let cw = (body.width() - 24.0) / 2.0;
            for (k, m) in MEDALS.iter().enumerate() {
                let x = body.left() + (k % 2) as f32 * (cw + 24.0);
                let y = body.top() + (k / 2) as f32 * (line + 10.0);
                let name = t(m.1);
                let r = Rect::from_min_size(Pos2::new(x, y), Vec2::new(23.0 + gfx::text_width(&p, &name, gfx::font(13.5, 400)).min(cw - 23.0), line));
                let resp = kit.hit(r, ("medal", k), true);
                let bx = Rect::from_min_size(Pos2::new(x, y + 2.0), Vec2::splat(15.0));
                if d.on[k] { gfx::fill_rect(&p, bx, 3.0, pal.accent); kit.icon("check", bx.center(), 13.0, pal.accent_ink); }
                else { gfx::box_rect(&p, bx, 3.0, pal.panel, if resp.hovered() { pal.muted } else { pal.faint }); }
                let s = gfx::ellipsize(&p, &name, &gfx::font(13.5, 400), cw - 23.0);
                gfx::text_in_line(&p, x + 23.0, y, line, &s, gfx::font(13.5, 400), pal.text);
                if resp.clicked() { d.on[k] = !d.on[k]; }
            }
        }
        self.svg = svg;
        if clicked == Some(1) {
            self.db.medals = None;
            let keys: Vec<&str> = MEDALS.iter().zip(&d.on).filter(|(_, on)| **on).map(|(m, _)| m.0).collect();
            self.db_medals_request(d.row, d.gid, keys.join(","));
            return;
        }
        if close || clicked == Some(0) { self.db.medals = None; } else { self.db.medals = Some(d); }
    }
}

#[cfg(all(test, unix))]
mod tests {
    #[test]
    fn games_are_not_merged_into_a_running_game() {
        let (mut a, _dir) = crate::app::tabs::tests::app();
        a.s.engine_path = "/bin/cat".into(); // stands in for an engine that never answers
        let ctx = egui::Context::default();
        let start = crate::chess::position::START_FEN.to_string();
        a.start_play(&ctx, crate::chess::position::Color::W, 60000.0, 0.0, 0, 0, (start, vec!["e2e4".into()]), false, crate::engines::BUILTIN, None);
        let other = vec!["1. e4 e5 2. Nf3 *".to_string(); 2];
        a.merge_texts(&other, true);
        a.merge_texts(&other, false);
        assert_eq!((a.game.mainline().len(), a.in_analysis()), (1, false));
        a.md.mode = Default::default();
        a.merge_texts(&other, true);
        assert_eq!(a.game.mainline().len(), 3);
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! For developers: a walk through the screens and dialogs, to look for texts that do not fit (overflow.rs).
//! `RSBASE_SHOTS=tour:<folder>` runs it and saves a screenshot of every stop in the folder; `tour:` alone saves none.
//! It needs rsengine and the included databases. Set XDG_DATA_HOME (Linux) or APPDATA (Windows) to an empty folder
//! first, because the walk adds games, a repertoire and settings of its own.

use egui::{Pos2, Rect, Vec2};

use super::{pgn, RsApp, View};

/// The stops, in the notation of apply_shot_step: a name, then what to open. `wait_N` gives a stop N milliseconds.
const STOPS: &[&str] = &[
    "welcome-go_welcome",
    "analysis-notation-ply_20-wait_1500", "fulltext-ply_20-full-wait_1200", "opening-ply_6-tree-wait_4000", "gameinfo-info", "explained-ply_24-explain-wait_2500",
    "movemenu-ply_20-mvmenu", "critical-go_critical", "commentdlg-ply_20-comment", "newmovedlg-ply_4-newmove", "gamemenu-menu", "typeddlg-typed", "typedambdlg-typed-typedamb",
    "setupdlg-setup", "num960dlg-num960", "analyzedlg-ask", "deepdlg-go_deep", "practicaldlg-ply_20-go_practical", "practicalrows-go_practicalrows", "walkdlg-go_walk", "bookdlg-go_book-wait_500", "printdlg-printgame", "closetab-go_closetab", "updatedlg-go_update", "updateready-go_updready", "updatenews-go_updnews",
    "dgmenu-go_diagram", "engineon-ply_20-engon-wait_2500", "engineoff-go_engoff", "twoengines-ply_20-engon-engine2-wait_2500", "threatened-ply_20-threat-wait_1500",
    "playdlg-playmenu", "playing-playmenu-press-wait_800", "resigned-go_keep-act_play+resign-wait_300", "resigndone-go_keep-press-wait_300",
    "matchdlg-act_match+dialog", "matching-act_match+dialog-press-wait_2000", "tourdlg-tourask", "replaydlg-ply_10-act_replay+dialog", "replaying-ply_10-act_replay+dialog-press-wait_800",
    "replayhint-go_keep-act_replay+hint-wait_1500", "replayshow-go_keep-act_replay+show-wait_600", "quizedit-ply_20-gm_quizedit", "quizzing-go_quiz-act_quiz-wait_500",
    "quizhint-go_keep-act_quiz+hint-wait_300", "quizanswer-go_keep-act_quiz+reveal-wait_300", "playoutdlg-ply_20-act_playout+dialog", "playingout-ply_20-act_playout+dialog-press-wait_2500",
    // the puzzle set takes a moment to open and is closed with the mode, so these stops follow one another
    "trainopening-act_training", "trainmenu-go_keep-wait_6000", "trainlevels-go_keep-go_levels-wait_300",
    // with a set that knows the openings: the list of families, then the variations of the family with the longest name
    "trainopenings-go_keep-go_openings-wait_300", "trainvariations-go_keep-go_closesel-go_family-go_variations-wait_300",
    "trainset-go_keep-go_closesel-act_train+set+solve-wait_1500", "trainhint-go_keep-act_train+hint-wait_500",
    "trainsolved-go_keep-act_train+solution-wait_1500", "traindaily-go_keep-act_train+set+change-act_train+daily-wait_1500", "trainstreak-go_keep-act_train+set+change-act_train+streak-wait_1500",
    "streakover-go_keep-act_train+solution-wait_1500", "traintimed-go_keep-act_train+set+change-act_train+timed-wait_1500", "trainhidden-go_keep-act_train+set+change-act_train+hidden-wait_1500",
    "traincycle-go_keep-act_train+set+change-act_train+cycle-wait_2500", "trainsight-act_training-act_train+sight-wait_300", "trainendgame-act_training-act_train+eg+play-wait_2000",
    "endgamehint-go_keep-act_train+hint-wait_800", "dashdlg-act_training-act_train+set+history-wait_300", "sheetdlg-act_training-act_train+sheet+set-wait_300",
        "live-go_live", "broadcasts-go_live-go_sample",
    "repempty-repertoire", "repfilled-repadd-gm_rep+addw-repertoire-wait_500", "repmenu-go_repmenu", "replist-repertoire-go_replist", "repnew-repertoire-go_repnew", "repdelete-repertoire-go_repdelete", "repreview-repertoire-go_repreview", "repnote-repertoire-go_repnote", "replines-gm_rep+linesw-wait_800", "repclear-repertoire-go_repclear", "repprint-repertoire-go_repprint", "repdrill-gm_rep+drillw-wait_800",
    "dbhome-database-dbhome-wait_400", "dblist-database-dbgm-wait_4000", "dbplayers-database-players-wait_1500", "dbevents-database-events-wait_1500", "dbopenings-database-openings-wait_1500", "dbendings-database-endings-wait_2500", "dbgames-database-go_list-wait_300",
    "allsearch-database-go_allfound", "maskgame-database-masktab0-maskfill", "maskmaterial-database-masktab1-maskfill", "maskpawns-database-masktab2-maskfill", "maskpieces-database-masktab3-maskfill", "maskmoves-database-masktab4-maskfill",
    "cbreportdlg-database-dbhome-cbreport-wait_200", "rowmenu-database-rowmenu-wait_200", "medalsdlg-database-rowmedals-wait_200", "toolsmenu-database-tools-wait_200", "duplicates-database-dups-wait_4000", "nameslist-database-names-wait_3000",
    "copydlg-database-copyto-wait_300", "dossierdlg-database-dosask-wait_200", "dossier-database-dossier-wait_3000", "prepdlg-database-prepask-wait_200", "prep-database-prep-wait_2500", "similardlg-database-simask-wait_200", "similarlist-database-ply_20-similar-wait_5000",
    "openreport-database-ply_8-openrep-wait_5000", "printdbdlg-database-printdb-wait_1500", "batchdlg-database-batchask-wait_200", "confdlg-database-confask-wait_200", "onlinedlg-database-online-wait_200",
    "mistakesdlg-database-mistakesask", "reportdlg-database-errask", "minedlg-database-go_mine", "crosstable-database-xt-wait_2500", "speedmenu-database-dbspeed-wait_800", "repscan-repertoire-repscan-wait_6000", "repbuild-repertoire-repbuild-wait_300", "repbuilt-repertoire-repbuildrun-wait_6000",
    "set0-settings-setsec0", "set1-settings-setsec1", "set2-settings-setsec2", "set3-settings-setsec3", "set4-settings-setsec4", "set5-settings-setsec5", "set6-settings-setsec6", "set7-settings-setsec7", "set8-settings-setsec8", "set9-settings-setsec9",
    "setlang-settings-go_drop", "shortcutsdlg-f1", "errorlog-settings-errlog", "recording-settings-setsec7-recording",
    "analyzed-analyze-wait_500", "gamereport-go_keep-report-wait_800",
    // dialogs that open only while a job runs or after it: shown with made-up numbers and long names
    "importdlg-go_import", "engine2dlg-go_engine2", "tourtable-go_table", "poresults-ply_20-go_poresults", "confreport-database-go_confreport", "testdlg-database-testask-wait_200", "mkbook-database-bookask-wait_200", "testreport-database-go_testreport",
    "errorreport-database-go_errreport", "engineopts-settings-go_engopts", "matchdone-go_matchdone", "batchtoast-database-go_batchtoast",
    // three jobs caught while they run on the first three games of the list, at 0.1 s per position
    "batchjob-database-dbgm-batchrun-wait_4000", "confjob-database-dbgm-confrun-wait_4000", "mistakesjob-database-dbgm-mistakesrun-wait_4000",
];

/// Morphy's Opera Game (1858), short enough to be analysed on the way
const DEMO: &str = "[Event \"Paris\"]\n[Site \"Paris FRA\"]\n[Date \"1858.??.??\"]\n[White \"Morphy, Paul\"]\n[Black \"Duke Karl / Count Isouard\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Nf3 d6 3. d4 Bg4 4. dxe5 Bxf3 5. Qxf3 dxe5 6. Bc4 Nf6 7. Qb3 Qe7 8. Nc3 c6 9. Bg5 b5 10. Nxb5 cxb5 11. Bxb5+ Nbd7 12. O-O-O Rd8 13. Rxd7 Rxd7 14. Rd1 Qe6 15. Bxd7+ Nxd7 16. Qb8+ Nxb8 17. Rd8# 1-0\n";

const BROADCASTS: &str = r#"{"active": [
 {"tour": {"name": "Sample Masters International Chess Tournament 2026", "tier": 5, "info": {"tc": "90+30", "players": "Player A, Player B, Player C"}}, "round": {"id": "sample01", "name": "Round 5", "ongoing": true}},
 {"tour": {"name": "Sample Open", "tier": 4, "info": {"tc": "15+10"}}, "round": {"id": "sample02", "name": "Round 2", "startsAt": 4102444800000}},
 {"tour": {"name": "Sample League", "tier": 3, "info": {}}, "round": {"id": "sample03", "name": "Round 3", "startsAfterPrevious": true}}],
 "past": {"currentPageResults": [{"tour": {"name": "Sample Cup", "tier": 3, "info": {}}, "round": {"id": "sample04", "name": "Final", "finishedAt": 1}}]}}"#;

/// The screenshots to take: the value of RSBASE_SHOTS, or the walk
pub fn shots(value: &str) -> Vec<String> {
    let Some(dir) = value.strip_prefix("tour:") else { return value.split(',').map(String::from).collect() };
    // the first screenshot is taken before any step runs
    std::iter::once("start").chain(STOPS.iter().copied()).map(|s| if dir.is_empty() { format!("tour:{s}") } else { format!("{}/{s}.png", dir.trim_end_matches('/')) }).collect()
}

/// The steps in the name of a screenshot, without folder and ending
pub fn stem(name: &str) -> &str {
    let n = name.rsplit(['/', '\\']).next().unwrap_or(name);
    n.trim_start_matches("tour:").trim_end_matches(".png")
}

/// The wait that a name asks for (`-wait_N`), in milliseconds
pub fn wait(name: &str) -> Option<u128> { stem(name).split('-').find_map(|p| p.strip_prefix("wait_")?.parse().ok()) }

pub fn is_stop(name: &str) -> bool { STOPS.contains(&stem(name)) }

impl RsApp {
    /// Before a stop: closes every dialog, leaves the mode and puts the demo game on the board.
    pub(super) fn tour_reset(&mut self, name: &str) {
        // first, because a job that ends leaves a message
        self.tour_stop_job();
        self.welcome = false;
        self.toast = None;
        self.db.cb = None;
        self.explain = None;
        self.dialog = None;
        self.ask = None;
        self.report = None;
        self.deep_ask = None;
        self.practical_close();
        self.walk = None;
        self.menu = None;
        self.book_view = None;
        self.xt = None;
        self.print = None;
        self.setup = None;
        self.tabs.ask_close = None;
        self.upd = Default::default();
        self.e2.choose = None;
        self.cm.full = false;
        let e = &mut self.ed;
        (e.num, e.typed, e.menu, e.comment, e.new_move) = (None, None, None, None, None);
        self.db.shot_close_menus();
        let d = &mut self.db;
        (d.form, d.medals, d.confirm, d.copy_to, d.names, d.repscan) = (None, None, None, None, None, None);
        (d.build_ask, d.built) = (None, None);
        (d.prep_ask, d.prep, d.all) = (None, None, None);
        (d.dossier_ask, d.dossier, d.similar_ask, d.similar, d.openrep, d.index) = (None, None, None, None, None, None);
        (self.jobs.online, self.jobs.batch_ask, self.jobs.conf_ask, self.jobs.conf_report) = (None, None, None, None);
        (self.jobs.test_report, self.jobs.book_ask, self.jobs.tag_ask) = (None, None, None);
        let s = &mut self.set_ui;
        (s.opts, s.confirm, s.recording, s.errlog, s.f1) = (None, None, None, false, false);
        self.set_ui.close_drop();
        let m = &mut self.md;
        (m.msg, m.play_ask, m.match_ask, m.tour_ask, m.replay_ask, m.quiz_edit) = (None, None, None, None, None, None);
        (m.playout_ask, m.table, m.po_results, m.open_sel) = (None, None, None, None);
        if let Some(mut r) = m.playout.take() { r.a.quit(); if let Some(b) = r.b.as_mut() { b.quit(); } }
        m.rep.close_dialogs();
        let t = &mut m.tr;
        (t.ask, t.mine, t.er, t.import, t.dash, t.sight, t.sheet) = (None, None, None, None, None, None, None);
        if let super::modes::Mode::Match(x) = &mut self.md.mode { for e in x.eng.iter_mut().flatten() { e.quit(); } self.md.mode = super::modes::Mode::Analysis; }
        if !self.md.mode.is_analysis() { self.leave_modes(); }
        self.md.press = false;
        self.view = View::Analysis;
        self.tab = super::SideTab::Notation;
        if let Ok(g) = pgn::parse_game(DEMO) { self.game = g; self.game.to_end(); self.cm.reset(); self.forget_searches(); self.last_sound_node = None; self.changed(true); }
        // the position of the stop, before the dialogs that ask about it
        if let Some(n) = stem(name).split('-').find_map(|p| p.strip_prefix("ply_")?.parse::<usize>().ok()) { if let Some(&at) = self.game.mainline().get(n.wrapping_sub(1)) { self.game.go_to(at); } }
    }

    /// The steps that only the walk needs: `go_NAME`. `go_keep` goes on from the stop before.
    pub(super) fn tour_step(&mut self, name: &str) {
        let Some(ctx) = self.ctx.clone() else { return };
        let at = Pos2::new(700.0, 300.0);
        for part in stem(name).split('-') { match part.strip_prefix("go_").unwrap_or("") {
            "welcome" => self.welcome = true,
            "deep" => self.deep_click(),
            "practical" => self.practical_open(),
            "practicalrows" => self.tour_practical(),
            "walk" => self.tour_walk(),
            "book" => self.open_book_view(),
            "update" => self.upd.show_sample(false, false),
            "updready" => self.upd.show_sample(true, false),
            "updnews" => self.upd.show_sample(false, true),
            "closetab" => self.tabs.ask_close = Some(0),
            "diagram" => self.open_diagram_menu(at),
            "engoff" => { self.toggle_engine(&ctx, Some(false)); }
            // the demo game with a training question
            "quiz" => if let Ok(g) = pgn::parse_game(&DEMO.replace("16. Qb8+", "{[%quiz 3 60 Find the mate in two] [%hint The black knight has to take something] [%answer Rxd7 0 It wins a piece, but there is more]} 16. Qb8+")) { self.game = g; self.last_sound_node = None; self.changed(true); },
            "critical" => { let ml = self.game.mainline(); for (kind, at) in [(1, 7), (2, 20), (3, 30)] { if let Some(&n) = ml.get(at) { self.set_critical(n, kind); } } }
            "levels" => self.md.open_sel = Some(("ps-level", Rect::from_min_size(at, Vec2::new(160.0, 30.0)))),
            "openings" => self.md.open_sel = Some(("ps-opening", Rect::from_min_size(at, Vec2::new(160.0, 30.0)))),
            "family" => self.tour_pick_family(),
            "variations" => self.md.open_sel = Some(("ps-variation", Rect::from_min_size(at, Vec2::new(160.0, 30.0)))),
            "closesel" => self.md.open_sel = None,
            "import" => self.md.tr.import = Some((0.42, false)),
            "engine2" => self.e2.choose = Some(String::new()),
            "table" => self.md.table = Some(super::matches::TourTable::sample()),
            "poresults" => self.tour_playout_results(),
            "testreport" => self.tour_test_report(),
            "confreport" => self.tour_conf_report(),
            "errreport" => self.tour_error_report(),
            "engopts" => self.tour_engine_opts(),
            "matchdone" => self.tour_match_done(),
            "batchtoast" => self.tour_batch_summary(),
            "mine" => self.open_mine_ask(),
            "live" => self.view = View::Live,
            "sample" => self.shot_broadcasts(BROADCASTS),
            "repmenu" => self.open_rep_menu(at),
            "repreview" => self.open_rep_review(at, crate::chess::position::Color::W),
            "repnote" => { let g = crate::chess::game::Game::default(); self.edit_rep_note(&g, g.root); }
            "replist" => self.open_rep_list(at),
            "repnew" => self.rep_list_action("gm-rep-new"),
            "repdelete" => self.rep_list_action("gm-rep-delete"),
            "repclear" => self.md.rep.ask_clear(),
            "repprint" => self.md.rep.print_ask = true,
            "allfound" => self.all_sample(),
            "list" => { self.db.index = None; self.db.at_home = false; }
            "drop" => self.set_ui.open_drop("lang", Rect::from_min_size(Pos2::new(600.0, 200.0), Vec2::new(200.0, 30.0))),
            _ => {}
        } }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_of_stops() {
        assert_eq!(shots("/a/x.png,/a/y-tree.png"), ["/a/x.png", "/a/y-tree.png"]);
        let t = shots("tour:/tmp/out/");
        assert_eq!(t.len(), STOPS.len() + 1);
        assert_eq!(t[1], "/tmp/out/welcome-go_welcome.png");
        assert!(is_stop(&t[1]) && !is_stop("/tmp/x-welcome.png"));
        assert_eq!(wait("/tmp/my-dir/a-wait_250-tree.png"), Some(250));
        assert_eq!(wait("/tmp/wait_9-x/a.png"), None);
        // the first part names the screen in the log, so it has to be unique
        let mut first: Vec<&str> = STOPS.iter().map(|s| s.split('-').next().unwrap()).collect();
        first.sort();
        let n = first.len();
        first.dedup();
        assert_eq!(first.len(), n);
    }
}

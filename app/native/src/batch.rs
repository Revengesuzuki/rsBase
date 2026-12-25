// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Database jobs that run the engine over many games, independent of the UI.
//!
//! Batch analysis writes the engine's results into each game in the same way as the analysis of a single game:
//! [%eval] comments, and ?! ? ?? with the engine's line as a variation. Engine conformity measures how often the
//! moves of a player were among the engine's first choices. Evaluations are from White's point of view
//! (commentary::Ev).

use std::collections::HashMap;

use crate::chess::game::{Eval, Game, NodeId, MOVE_NAGS};
use crate::chess::position::Color as Side;
use crate::commentary::{loss_between, Ev};
use crate::engine;
use crate::i18n::{t, tn, tv};
use crate::review::nag_for;

/// What a search found for a node: the evaluation, the engine's line from there and rsengine's WDL (White's point of
/// view, per mille; None from other engines and for game results)
#[derive(Clone, Debug, PartialEq)]
pub struct Found { pub ev: Ev, pub pv: Vec<String>, pub wdl: Option<[u32; 3]> }

pub fn to_eval(e: Ev) -> Eval { match e.mate { Some(m) => Eval::Mate(m), None => Eval::Cp(e.cp.unwrap_or(0)) } }

// ====================================================================== engine test

/// The moves that a test position asks for, and those that count as wrong: the first moves of the game and of its
/// variations with !, !! or !?, and those with ?, ?? or ?!. Without such a sign the first move of the game is asked for.
/// None when there is nothing to find.
pub fn test_moves(g: &Game) -> Option<(Vec<NodeId>, Vec<NodeId>)> {
    let first = &g.node(g.root).children;
    let with = |signs: [u8; 3]| first.iter().copied().filter(|&n| g.node(n).nags.iter().any(|x| signs.contains(x))).collect::<Vec<_>>();
    let (mut good, bad) = (with([1, 3, 5]), with([2, 4, 6]));
    if good.is_empty() && bad.is_empty() { good.push(*first.first()?); }
    Some((good, bad))
}

/// Did the engine find it? With only moves to avoid, every other move is right.
pub fn test_solved(g: &Game, moves: &(Vec<NodeId>, Vec<NodeId>), played: &str) -> bool {
    let among = |v: &[NodeId]| v.iter().any(|&n| g.node(n).uci == played);
    if moves.0.is_empty() { !played.is_empty() && !among(&moves.1) } else { among(&moves.0) }
}

// ====================================================================== batch analysis

/// A game counts as analysed when an engine annotated it and at least 80% of its moves have evaluations.
pub fn already_analysed(g: &Game) -> bool {
    let ann = g.header("Annotator").unwrap_or("").trim();
    if ann.is_empty() || ann == "?" { return false; }
    let ml = g.mainline();
    if ml.is_empty() { return false; }
    ml.iter().filter(|&&n| g.node(n).eval.is_some()).count() as f64 >= ml.len() as f64 * 0.8
}

/// The evaluation before a move of `mover` that led to `e`: a mate that the mover gives is one move further away.
pub fn one_move_earlier(e: Ev, mover: Side) -> Ev {
    let s = if mover == Side::W { 1 } else { -1 };
    Ev { mate: e.mate.map(|m| if m * s > 0 { m + s } else { m }), ..e }
}

/// Corrects evaluations that contradict each other. The mover could have played the move, so the position before it
/// is at least as good for the mover as the one after it. Works from the end of the game back to the start.
pub fn make_consistent(g: &Game, nodes: &[NodeId], found: &mut HashMap<NodeId, Found>) {
    for i in (1..nodes.len()).rev() {
        let (p, n) = (nodes[i - 1], nodes[i]);
        let (Some(pf), Some(nf)) = (found.get(&p), found.get(&n)) else { continue };
        if loss_between(pf.ev, nf.ev, pf.wdl, nf.wdl, g.node(p).pos.turn) >= -0.01 { continue; }
        let mut pv = vec![g.node(n).uci.clone()];
        pv.extend(nf.pv.iter().cloned());
        pv.truncate(24);
        let (ev, wdl) = (one_move_earlier(nf.ev, g.node(p).pos.turn), nf.wdl);
        found.insert(p, Found { ev, pv, wdl });
    }
}

/// Writes the evaluations into the game as [%eval] after every move.
pub fn write_evals(g: &mut Game, found: &HashMap<NodeId, Found>) {
    for (&n, f) in found { g.node_mut(n).eval = Some((to_eval(f.ev), 0)); }
}

/// Marks the moves that lose winning chances with ?! ? ?? and adds the engine's line as a variation with its score.
/// Symbols and comments that the user wrote are never replaced. Returns (marked, lines).
pub fn annotate(g: &mut Game, nodes: &[NodeId], found: &HashMap<NodeId, Found>, engine_name: &str, marks: bool) -> (u32, u32) {
    let (mut marked, mut lines) = (0, 0);
    if !marks { return (marked, lines); }
    let keep = g.current;
    for i in 1..nodes.len() {
        let (p, n) = (nodes[i - 1], nodes[i]);
        let (Some(pf), Some(nf)) = (found.get(&p), found.get(&n)) else { continue };
        if pf.pv.first() == Some(&g.node(n).uci) { continue; }
        let nag = nag_for(loss_between(pf.ev, nf.ev, pf.wdl, nf.wdl, g.node(p).pos.turn));
        if nag == 0 { continue; }
        if !g.node(n).nags.iter().any(|x| MOVE_NAGS.contains(x)) { g.node_mut(n).nags.push(nag); marked += 1; }
        let pv = &pf.pv;
        if !pv.is_empty() && !g.node(p).children.iter().any(|&c| g.node(c).uci == pv[0]) {
            let mut at = p;
            for u in pv.iter().take(8) { match g.play_uci(u, at) { Some(c) => at = c, None => break } }
            if let Some(&alt) = g.node(p).children.last() {
                if alt != n {
                    if g.node(alt).comment.is_empty() { g.node_mut(alt).comment = format!("{engine_name}: {}", engine::format_score(pf.ev.cp, pf.ev.mate)); }
                    lines += 1;
                }
            }
        }
    }
    g.current = keep;
    (marked, lines)
}

/// Writes the Annotator tag, unless the game already has one.
pub fn sign_game(g: &mut Game, engine_name: &str) {
    let a = g.header("Annotator").unwrap_or("").trim().to_string();
    if a.is_empty() || a == "?" { g.set_header("Annotator", engine_name); }
}

/// The evaluation of the last position of a finished game (mate or draw on the board)
pub fn outcome_ev(g: &Game, n: NodeId) -> Option<Ev> {
    let out = g.outcome(n)?;
    Some(Ev::cp(match out.result { "1-0" => 10000, "0-1" => -10000, _ => 0 }))
}

// ====================================================================== engine conformity

/// moves 1-8 are mostly opening theory, so counting starts here
pub const FROM_MOVE: u32 = 9;
/// positions already won or lost by 3 pawns or more are not counted
pub const DECIDED_CP: i32 = 300;
/// limits the loss of one move, so that a single blunder cannot outweigh the rest of the game in the average
pub const MAX_LOSS: i32 = 500;
/// how many of the engine's choices are compared
pub const LINES: usize = 3;

fn norm(s: &str) -> Vec<String> { crate::trainlogic::norm_name(s).split_whitespace().map(str::to_string).collect() }

/// Which side the player had. Every word of the name must appear in the header, in any order, so "Carlsen" and
/// "Carlsen Magnus" both find "Carlsen, Magnus". None if the name fits neither side or both.
pub fn player_side(white: &str, black: &str, name: &str) -> Option<Side> {
    let want = norm(name);
    if want.is_empty() { return None; }
    let has = |h: &str| { let got = norm(h); want.iter().all(|w| got.contains(w)) };
    match (has(white), has(black)) { (true, false) => Some(Side::W), (false, true) => Some(Side::B), _ => None }
}

/// A score in centipawns from the mover's point of view. Mates count as ±1000 so that the loss stays finite.
pub fn mover_cp(e: Option<Ev>, mover: Side) -> Option<i32> {
    let e = e?;
    let cp = match (e.mate, e.cp) { (Some(m), _) => if m > 0 { 1000 } else { -1000 }, (None, Some(c)) => c.clamp(-1000, 1000), _ => return None };
    Some(if mover == Side::W { cp } else { -cp })
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Judged { Book, Forced, Decided, NoEval, Counted { rank: usize, loss: i32 } }

/// Judges one move. `lines`: the engine's choices in the position before it, best first and from White's point of
/// view. `legal`: the number of legal moves there. `after`: the evaluation of the position after the move.
pub fn judge_move(lines: &[(String, Ev)], legal: usize, mover: Side, uci: &str, after: Option<Ev>, move_no: u32) -> Judged {
    if move_no < FROM_MOVE { return Judged::Book; }
    if legal <= 1 { return Judged::Forced; }
    let Some(best) = mover_cp(lines.first().map(|l| l.1), mover) else { return Judged::NoEval };
    if best.abs() >= DECIDED_CP { return Judged::Decided; }
    let k = lines.iter().position(|l| l.0 == uci);
    let played = match k { Some(k) => mover_cp(Some(lines[k].1), mover), None => mover_cp(after, mover) };
    let Some(played) = played else { return Judged::NoEval };
    Judged::Counted { rank: k.map(|k| k + 1).unwrap_or(0), loss: (best - played).clamp(0, MAX_LOSS) }
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Tally { pub moves: u32, pub t1: u32, pub t3: u32, pub loss: i64, pub book: u32, pub forced: u32, pub decided: u32, pub noeval: u32 }

impl Tally {
    pub fn add(&mut self, j: Judged) {
        match j {
            Judged::Book => self.book += 1,
            Judged::Forced => self.forced += 1,
            Judged::Decided => self.decided += 1,
            Judged::NoEval => self.noeval += 1,
            Judged::Counted { rank, loss } => {
                self.moves += 1;
                if rank == 1 { self.t1 += 1; }
                if (1..=LINES).contains(&rank) { self.t3 += 1; }
                self.loss += loss as i64;
            }
        }
    }
    pub fn merge(&mut self, o: &Tally) {
        self.moves += o.moves; self.t1 += o.t1; self.t3 += o.t3; self.loss += o.loss;
        self.book += o.book; self.forced += o.forced; self.decided += o.decided; self.noeval += o.noeval;
    }
    /// (moves, first choice %, top 3 %, average loss), or None when no move counted
    pub fn summary(&self) -> Option<(u32, f64, f64, f64)> {
        if self.moves == 0 { return None; }
        let m = self.moves as f64;
        Some((self.moves, self.t1 as f64 / m * 100.0, self.t3 as f64 / m * 100.0, self.loss as f64 / m))
    }
}

/// What a conformity search found for a node: the engine's first choices and the number of legal moves
#[derive(Clone, Debug, Default)]
pub struct Choices { pub lines: Vec<(String, Ev)>, pub legal: usize, pub ev: Option<Ev> }

/// Counts both sides of a game that was searched: (player, opponent)
pub fn tally_game(g: &Game, nodes: &[NodeId], side: Side, ch: &HashMap<NodeId, Choices>) -> (Tally, Tally) {
    let (mut me, mut opp) = (Tally::default(), Tally::default());
    for i in 1..nodes.len() {
        let (p, n) = (nodes[i - 1], nodes[i]);
        let pp = &g.node(p).pos;
        let empty = Choices::default();
        let c = ch.get(&p).unwrap_or(&empty);
        let legal = if ch.contains_key(&p) { c.legal } else { 2 };
        let j = judge_move(&c.lines, legal, pp.turn, &g.node(n).uci, ch.get(&n).and_then(|x| x.ev), pp.fullmove);
        if pp.turn == side { me.add(j) } else { opp.add(j) }
    }
    (me, opp)
}

/// One game of the report: date, White, Black, result, and the side and figures of the player
#[derive(Clone, Debug)]
pub struct ConfRow { pub date: String, pub white: String, pub black: String, pub result: String, pub side: Side, pub s: Tally }

pub fn pct(x: Option<f64>) -> String { x.map(crate::i18n::pct1).unwrap_or_else(|| "–".into()) }
pub fn cp0(x: Option<f64>) -> String { x.map(|v| format!("{v:.0}")).unwrap_or_else(|| "–".into()) }

/// The report as plain text for the clipboard
pub fn report_text(name: &str, rows: &[ConfRow], total: &Tally, opp: &Tally, settings_line: &str) -> String {
    let f = |s: &Tally| match s.summary() {
        Some((n, t1, t3, acpl)) => tn("{t1}%  top 3 {t3}%  avg. loss {acpl} cp  ({n} move)", "{t1}%  top 3 {t3}%  avg. loss {acpl} cp  ({n} moves)", n as i64, &[("t1", &crate::i18n::num(t1, 1)), ("t3", &crate::i18n::num(t3, 1)), ("acpl", &format!("{acpl:.0}"))]),
        None => t("no moves counted"),
    };
    let mut out = vec![tv("Engine conformity: {name}", &[("name", name)]), settings_line.to_string(), String::new(),
        tv("{name}: engine's first choice {figures}", &[("name", name), ("figures", &f(total))]),
        tv("Opponents in the same games: {figures}", &[("figures", &f(opp))]), String::new()];
    for r in rows {
        let s = match r.s.summary() { Some((n, t1, _, acpl)) => format!("{} / {acpl:.0} cp ({n})", crate::i18n::pct(t1.round() as i64)), None => "–".into() };
        out.push(format!("{}  {} – {}  {}  {}", r.date, r.white, r.black, r.result, s));
    }
    out.push(String::new());
    out.push(t("A statistic about these games, not a judgement of the player."));
    out.join("\n")
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chess::pgn::parse_game;

    fn line(nodes: &[NodeId], g: &Game) -> Vec<String> { nodes.iter().map(|&n| g.node(n).uci.clone()).collect() }

    #[test]
    fn analysed_needs_an_annotator_and_evals() {
        let mut g = parse_game("[Event \"x\"]\n\n1. e4 { [%eval 0.3] } e5 { [%eval 0.2] } *").unwrap();
        assert!(!already_analysed(&g));
        g.set_header("Annotator", "rsengine");
        assert!(already_analysed(&g));
        let g2 = parse_game("[Event \"x\"]\n[Annotator \"rsengine\"]\n\n1. e4 e5 2. Nf3 { [%eval 0.2] } *").unwrap();
        assert!(!already_analysed(&g2));
    }

    #[test]
    fn test_positions_ask_for_the_marked_moves() {
        let g = |s: &str| parse_game(&format!("[Event \"x\"]\n\n{s} *")).unwrap();
        let ok = |s: &str, uci: &str| { let g = g(s); test_solved(&g, &test_moves(&g).unwrap(), uci) };
        assert!(ok("1. e4 e5", "e2e4") && !ok("1. e4 e5", "d2d4"));
        assert!(ok("1. e4 $1 (1. d4 $1) (1. c4)", "d2d4") && !ok("1. e4 $1 (1. d4 $1) (1. c4)", "c2c4"));
        assert!(ok("1. e4 (1. d4 $1)", "d2d4") && !ok("1. e4 (1. d4 $1)", "e2e4"), "the sign counts, not the main line");
        assert!(ok("1. f3 $2", "e2e4") && !ok("1. f3 $2", "f2f3") && !ok("1. f3 $2", ""));
        assert!(test_moves(&g("")).is_none());
    }

    #[test]
    fn consistency_marks_and_lines() {
        // 1.e4 e5 2.Qh5 Nc6 3.Bc4 Nf6?? 4.Qxf7#
        let mut g = parse_game("[Event \"x\"]\n\n1. e4 e5 2. Qh5 Nc6 3. Bc4 Nf6 4. Qxf7# 1-0").unwrap();
        let mut nodes = vec![g.root];
        nodes.extend(g.mainline());
        let mut f: HashMap<NodeId, Found> = HashMap::new();
        for (i, &n) in nodes.iter().enumerate() { f.insert(n, Found { ev: Ev::cp(30), pv: vec![], wdl: None }); let _ = i; }
        // before Nf6 Black should play g6 (equal); after Nf6 White mates
        let before = nodes[5];
        f.insert(before, Found { ev: Ev::cp(20), pv: vec!["g7g6".into(), "h5f3".into()], wdl: None });
        f.insert(nodes[6], Found { ev: Ev { cp: None, mate: Some(1) }, pv: vec!["h5f7".into()], wdl: None });
        f.insert(nodes[7], outcome_ev(&g, nodes[7]).map(|ev| Found { ev, pv: vec![], wdl: None }).unwrap());
        // an evaluation that is worse for the mover before a move than after it is raised
        f.insert(nodes[2], Found { ev: Ev::cp(-200), pv: vec!["g1f3".into()], wdl: None });
        // 3.Bc4 leads to a mate in 2 that the search before it had missed
        let mut m = f.clone();
        m.insert(nodes[5], Found { ev: Ev { cp: None, mate: Some(2) }, pv: vec![], wdl: None });
        make_consistent(&g, &nodes, &mut m);
        assert_eq!(m[&nodes[4]].ev.mate, Some(3));
        make_consistent(&g, &nodes, &mut f);
        assert_eq!(f[&nodes[2]].ev, Ev::cp(30));
        assert_eq!(f[&nodes[2]].pv[0], g.node(nodes[3]).uci);
        let (marked, lines) = annotate(&mut g, &nodes, &f, "rsengine", true);
        assert_eq!(marked, 1);
        assert_eq!(lines, 1);
        assert!(g.node(nodes[6]).nags.contains(&4));
        let alt = *g.node(before).children.last().unwrap();
        assert_eq!(g.node(alt).uci, "g7g6");
        assert_eq!(g.node(alt).comment, "rsengine: +0.20");
        assert_eq!(line(&g.mainline(), &g).len(), 7);
        sign_game(&mut g, "rsengine");
        assert_eq!(g.header("Annotator"), Some("rsengine"));
        write_evals(&mut g, &f);
        assert!(crate::chess::pgn::write_pgn(&g, true, true).contains("[%eval #1]"));
    }

    #[test]
    fn marks_follow_rsengines_wdl() {
        // +1.00 to +0.60 in a rook ending is a small drop on the win-chance curve and would get no mark. rsengine's
        // WDL says that the win (E 0.80) is now closer to a draw (E 0.65), which is a mistake. The move label and the
        // game report use the same rule.
        let mut g = parse_game("[Event \"x\"]\n\n1. e4 e5 *").unwrap();
        let mut nodes = vec![g.root];
        nodes.extend(g.mainline());
        let mut f = HashMap::new();
        f.insert(nodes[0], Found { ev: Ev::cp(100), pv: vec!["d2d4".into()], wdl: Some([600, 400, 0]) });
        f.insert(nodes[1], Found { ev: Ev::cp(60), pv: vec!["e7e5".into()], wdl: Some([300, 700, 0]) });
        f.insert(nodes[2], Found { ev: Ev::cp(60), pv: vec![], wdl: Some([300, 700, 0]) });
        let (marked, _) = annotate(&mut g, &nodes, &f, "rsengine", true);
        assert_eq!(marked, 1);
        assert!(g.node(nodes[1]).nags.contains(&2));
        // without WDL (another engine) the curve decides, so there is no mark
        let mut g2 = parse_game("[Event \"x\"]\n\n1. e4 e5 *").unwrap();
        let mut n2 = vec![g2.root];
        n2.extend(g2.mainline());
        let mut f2 = HashMap::new();
        f2.insert(n2[0], Found { ev: Ev::cp(100), pv: vec!["d2d4".into()], wdl: None });
        f2.insert(n2[1], Found { ev: Ev::cp(60), pv: vec!["e7e5".into()], wdl: None });
        assert_eq!(annotate(&mut g2, &n2, &f2, "rsengine", true).0, 0);
    }

    #[test]
    fn own_symbols_are_kept() {
        let mut g = parse_game("[Event \"x\"]\n\n1. f3 e5 2. g4!? Qh4# 0-1").unwrap();
        let mut nodes = vec![g.root];
        nodes.extend(g.mainline());
        let mut f = HashMap::new();
        for &n in &nodes { f.insert(n, Found { ev: Ev::cp(0), pv: vec![], wdl: None }); }
        f.insert(nodes[2], Found { ev: Ev::cp(-20), pv: vec!["b1c3".into()], wdl: None });
        f.insert(nodes[3], Found { ev: Ev { cp: None, mate: Some(-1) }, pv: vec!["d8h4".into()], wdl: None });
        f.insert(nodes[4], Found { ev: Ev { cp: None, mate: Some(-1) }, pv: vec![], wdl: None });
        let (marked, lines) = annotate(&mut g, &nodes, &f, "rsengine", true);
        assert_eq!((marked, lines), (0, 1));
        assert_eq!(g.node(nodes[3]).nags, vec![5]);
    }

    #[test]
    fn conformity_rules() {
        assert_eq!(player_side("Carlsen, Magnus", "Nakamura, Hikaru", "carlsen"), Some(Side::W));
        assert_eq!(player_side("Carlsen, Magnus", "Nakamura, Hikaru", "Hikaru Nakamura"), Some(Side::B));
        assert_eq!(player_side("Carlsen, Magnus", "Carlsen, Henrik", "Carlsen"), None);
        assert_eq!(player_side("Öztürk, Çağrı", "B", "Ozturk"), Some(Side::W));
        assert_eq!(player_side("Keymer,Vincent", "B", "Vincent Keymer"), Some(Side::W));
        assert_eq!(player_side("A", "B", "  "), None);
        assert_eq!(mover_cp(Some(Ev::cp(50)), Side::B), Some(-50));
        assert_eq!(mover_cp(Some(Ev { cp: None, mate: Some(-3) }), Side::W), Some(-1000));
        let lines = vec![("e2e4".to_string(), Ev::cp(40)), ("d2d4".to_string(), Ev::cp(30)), ("c2c4".to_string(), Ev::cp(10))];
        assert_eq!(judge_move(&lines, 20, Side::W, "e2e4", None, 5), Judged::Book);
        assert_eq!(judge_move(&lines, 1, Side::W, "e2e4", None, 12), Judged::Forced);
        assert_eq!(judge_move(&lines, 20, Side::W, "d2d4", None, 12), Judged::Counted { rank: 2, loss: 10 });
        assert_eq!(judge_move(&lines, 20, Side::W, "a2a3", Some(Ev::cp(-900)), 12), Judged::Counted { rank: 0, loss: 500 });
        assert_eq!(judge_move(&[("e2e4".into(), Ev::cp(400))], 20, Side::W, "e2e4", None, 12), Judged::Decided);
        assert_eq!(judge_move(&[], 20, Side::W, "e2e4", None, 12), Judged::NoEval);
        let mut t = Tally::default();
        t.add(Judged::Counted { rank: 1, loss: 0 });
        t.add(Judged::Counted { rank: 3, loss: 30 });
        t.add(Judged::Counted { rank: 0, loss: 90 });
        t.add(Judged::Book);
        let (n, t1, t3, acpl) = t.summary().unwrap();
        assert_eq!(n, 3);
        assert!((t1 - 33.333).abs() < 0.01 && (t3 - 66.666).abs() < 0.01 && (acpl - 40.0).abs() < 1e-9);
        assert_eq!(t.book, 1);
    }
}

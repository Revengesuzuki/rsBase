// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The comment box and "Explain". rsengine's C++ commands `explain` and `describe` write the text. This module keeps
//! the engine's scores per node, asks the engine, caches the answers and works out the label of a move. Drawing is
//! done in app.rs.

use std::collections::HashMap;
use std::time::{Duration, Instant};

use crate::chess::game::{Eval, Game, NodeId};
use crate::chess::position::Color as Side;
use crate::chess::position::{file_of, rank_of, sq_from_name, type_of, Move, Position};
use crate::engine::{self, Engine};
use crate::i18n::{t, tv};

pub const EXPLAIN_PREFIX: &str = "explanation ";
pub const DESCRIBE_PREFIX: &str = "description ";
/// The answer to rsengine's "verdict" command, a sentence such as "Equal (+0.28)." above the position text
pub const VERDICT_PREFIX: &str = "verdict ";
pub const WALK_PREFIX: &str = "walkthrough ";
/// how long to wait for an answer
pub const ANSWER_MS: u64 = 4000;

/// A score from White's point of view
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Ev { pub cp: Option<i32>, pub mate: Option<i32> }

impl Ev {
    pub fn cp(c: i32) -> Ev { Ev { cp: Some(c), mate: None } }
    pub fn win(&self) -> f64 { engine::win_chance(self.cp, self.mate) }
}

/// The best line that the live analysis found for a node
#[derive(Clone, Debug)]
pub struct NodeEngine {
    pub ev: Ev, pub pv: Vec<String>, pub depth: u32,
    /// rsengine's WDL for this score (White's point of view, per mille), from which the move label is read
    pub wdl: Option<[u32; 3]>,
    /// the engine's lines 2 and 3 (MultiPV) from White's point of view, sent with the request for the move text as
    /// line2 and line3
    pub more: Vec<(Ev, Vec<String>)>,
}

/// The texts for one node and the search depths for which they were written.
/// `pos_facts`: the sentences about the position with rsengine's key for each fact (empty with an older rsengine).
/// The repeat rule compares keys, so the same fact in other words counts as said.
/// `forms`: the move text in every wording of its first clause, as (frame, text) with rsengine's choice first (empty
/// with an older rsengine). `move_text` is the first of them.
/// `sac`: the move gives up a piece and that is sound, in whatever words and language the text says it.
#[derive(Clone, Debug, Default)]
pub struct Cm { pub key: String, pub move_text: String, pub pos_text: String, pub pos_facts: Vec<(String, String)>, pub forms: Vec<(String, String)>, pub sac: bool }

/// The verdict of a node and the score for which it was written. The whole screen uses one score: the score of the
/// node (`eval_of`), which the evaluation bar and the move label use too, is sent to rsengine, and rsengine picks the
/// words and the format of the number. A new score is sent together with the band shown before, so that the word does
/// not change back and forth as the search gets deeper. `change`: the same verdict with the score before the move
/// ("Black is slightly better (+0.44 → −0.93)."). It is shown for a move marked ?! or worse and is empty when the
/// parent had no score.
#[derive(Clone, Debug)]
pub struct Verdict { pub score: String, pub band: i32, pub text: String, pub change: String }

/// The verdict is shown again after this many plies without one.
pub const VERDICT_QUIET_PLIES: usize = 8;

#[derive(Debug)]
struct Pending { node: NodeId, key: String, /** the numbers of the two questions */ ids: [u64; 2], move_text: Option<Option<String>>, pos_text: Option<Option<String>> }

#[derive(Default)]
pub struct Commentary {
    pub engine: HashMap<NodeId, NodeEngine>,
    pub cache: HashMap<NodeId, Cm>,
    due: Option<Instant>,
    pending: Option<Pending>,
    /// the engine does not answer, so the box says that only rsengine can write comments
    pub unsupported: bool,
    /// show the whole position text, which scrolls within 44% of the side panel
    pub full: bool,
    pub scroll: f32,
    /// the node whose text was shown last, and when; it stays visible, dimmed, while the next text is written
    pub shown: Option<(NodeId, Instant)>,
    /// the verdict of each node
    pub verdicts: HashMap<NodeId, Verdict>,
    /// the node and score of a verdict that was requested and has not arrived yet, and the number of the question
    verdict_pending: Option<(NodeId, String, u64)>,
    /// the sentence under the mouse, and what it draws on the board
    pub pointed: Option<crate::app::cmarks::Pointed>,
}

impl Commentary {
    /// Starts a new game: nothing of the old one is kept.
    pub fn reset(&mut self) {
        self.engine.clear();
        self.cache.clear();
        self.pending = None;
        self.due = None;
        self.unsupported = false;
        self.scroll = 0.0;
        self.shown = None;
        self.verdicts.clear();
        self.verdict_pending = None;
    }

    /// Undo took back the nodes from `len` on: what is known about them is dropped.
    pub fn forget_from(&mut self, len: usize) {
        self.engine.retain(|&n, _| n < len);
        self.cache.retain(|&n, _| n < len);
        self.verdicts.retain(|&n, _| n < len);
        self.shown = self.shown.filter(|x| x.0 < len);
        self.verdict_pending = self.verdict_pending.take().filter(|x| x.0 < len);
        self.pending = self.pending.take().filter(|x| x.node < len);
    }

    /// Requests new texts once the board has been still for 180 ms.
    pub fn schedule(&mut self) { self.due = Some(Instant::now() + Duration::from_millis(180)); }

    pub fn busy(&self) -> bool { self.pending.is_some() }

    /// Called when the live analysis improved the line of a node. Returns true when the comments should be written
    /// again, because the current move or the one before it reached a new depth tier.
    pub fn on_info(&mut self, game: &Game, node: NodeId, ev: Ev, pv: &[String], depth: u32, wdl: Option<[u32; 3]>, more: Vec<(Ev, Vec<String>)>) -> bool {
        if pv.is_empty() { return false; }
        let old = self.engine.get(&node);
        if old.is_some_and(|o| depth < o.depth) { return false; }
        let tier = |d: u32| if d >= 18 { 2 } else if d >= 12 { 1 } else { 0 };
        let retier = old.is_none_or(|o| tier(o.depth) != tier(depth));
        self.engine.insert(node, NodeEngine { ev, pv: pv.to_vec(), depth, wdl, more });
        let cur = game.current;
        retier && (node == cur || game.node(cur).parent == Some(node))
    }

    /// Called every frame; asks the engine when the box needs new text. `ready`: the engine has finished starting.
    /// Its Language option has then been sent, so the first text is not in English by mistake. `book`: the move is
    /// theory, so no text about it is requested.
    pub fn tick(&mut self, game: &Game, engine: &mut Engine, ready: bool, book: bool) -> Option<Duration> {
        let due = self.due?;
        let now = Instant::now();
        if now < due { return Some(due - now); }
        if !ready || self.pending.is_some() { return Some(Duration::from_millis(60)); }
        self.due = None;
        let n = game.current;
        let key = format!("{}|{}", self.key_for(game, n), book as u8);
        if self.cache.get(&n).is_some_and(|c| c.key == key) { return None; }
        if !engine.running() || engine.no_commentary {
            self.unsupported = engine.no_commentary;
            return None;
        }
        let p = game.node(n).parent;
        let mut ids = [0; 2];
        let move_text = if let Some(p) = p.filter(|_| !book) {
            let pe = self.engine.get(&p).map(|x| x.pv.clone());
            let more = self.engine.get(&p).map(|x| x.more.clone()).unwrap_or_default();
            let ne = self.engine.get(&n).map(|x| x.pv.clone());
            let ev_prev = game.node(p).parent.and_then(|g| eval_of(game, &self.engine, g));
            let mut cmd = with_forms(&explain_cmd(game, p, n, pe.as_deref(), ne.as_deref(), eval_of(game, &self.engine, p), eval_of(game, &self.engine, n), ev_prev));
            cmd.push_str(&more_lines_arg(&more, game.node(p).pos.turn));
            cmd.push_str(&was_arg(game, &self.engine, p));
            ids[0] = engine.command(&cmd, EXPLAIN_PREFIX, ANSWER_MS);
            None
        } else { Some(Some(String::new())) };
        ids[1] = engine.command(&with_keys(&describe_cmd(game, &self.engine, n)), DESCRIBE_PREFIX, ANSWER_MS);
        self.pending = Some(Pending { node: n, key, ids, move_text, pos_text: None });
        None
    }

    /// Asks rsengine for the verdict on the current node when its score has changed since the last answer. Only one
    /// question is open at a time. It is cheap, because it needs no search, so it can follow the live analysis. The
    /// parent is asked first: a verdict is shown when the band differs from the parent's (verdict_line), so both
    /// bands must be known. The node is then asked with the parent's band as `prev`, which makes the word change only
    /// 3 points past an edge, and with the parent's score as `from`, for the "before → after" form of a mistake.
    pub fn verdict_tick(&mut self, game: &Game, engine: &mut Engine) {
        if self.verdict_pending.is_some() || !engine.running() || engine.no_commentary { return; }
        let n = game.current;
        let parent = game.node(n).parent;
        let band_of = |x: Option<NodeId>| x.and_then(|x| self.verdicts.get(&x)).map(|v| v.band).filter(|&b| b != 99);
        let mut targets = vec![];
        if let Some(p) = parent { targets.push((p, game.node(p).parent, None)); }
        targets.push((n, parent, parent.and_then(|p| score_arg(eval_of(game, &self.engine, p), Side::W))));
        for (x, xp, from) in targets {
            let Some(score) = score_arg(eval_of(game, &self.engine, x), Side::W) else { continue };
            let prev = band_of(xp).or_else(|| band_of(Some(x)));
            let key = format!("{score}|{}|{}", prev.unwrap_or(99), from.as_deref().unwrap_or(""));
            if self.verdicts.get(&x).is_some_and(|v| v.score == key) { continue; }
            let mut cmd = verdict_cmd(&game.node(x).pos.to_fen(), &score, prev);
            if let Some(f) = &from { cmd.push_str(" from "); cmd.push_str(f); }
            let id = engine.command(&cmd, VERDICT_PREFIX, ANSWER_MS);
            self.verdict_pending = Some((x, key, id));
            return;
        }
    }

    /// The verdict to show for `n`. This is the last answer for the node and may be one score behind for a moment.
    pub fn verdict_text(&self, n: NodeId) -> Option<&str> { self.verdicts.get(&n).map(|v| v.text.as_str()) }

    /// The engine was ended or restarted before it had answered
    pub fn forget_questions(&mut self) { self.pending = None; self.verdict_pending = None; }

    /// Handles an answer of the engine (Event::Answer). Returns true when it belonged to the comments. An answer to a
    /// question about the game before does not: its node numbers mean other moves here.
    pub fn on_answer(&mut self, id: u64, prefix: &str, text: Option<String>) -> bool {
        if prefix == VERDICT_PREFIX {
            let Some((node, score, _)) = self.verdict_pending.take_if(|x| x.2 == id) else { return false };
            // "0 Equal (+0.28)." An empty or missing answer, from an older rsengine or for a score it could not use,
            // is stored as an empty line for this score. Otherwise the same question would be asked again on every
            // frame. Band 99 = none.
            let parsed = text.as_deref().and_then(|t| t.split_once(' ')).and_then(|(b, r)| b.parse::<i32>().ok().map(|b| (b, r.trim().to_string())));
            let (band, text) = parsed.unwrap_or((99, String::new()));
            // with "from" in the question the answer is "Equal (+0.28).\u{1e}Equal (+0.44 → +0.28)."
            let (text, change) = match text.split_once('\u{1e}') { Some((a, b)) => (a.trim().to_string(), b.trim().to_string()), None => (text, String::new()) };
            self.verdicts.insert(node, Verdict { score, band, text, change });
            return true;
        }
        let Some(pd) = &mut self.pending else { return false };
        if prefix == EXPLAIN_PREFIX && pd.ids[0] == id && pd.move_text.is_none() { pd.move_text = Some(text); }
        else if prefix == DESCRIBE_PREFIX && pd.ids[1] == id && pd.pos_text.is_none() { pd.pos_text = Some(text); }
        else { return false; }
        if pd.move_text.is_some() && pd.pos_text.is_some() {
            let pd = self.pending.take().unwrap();
            let (m, p) = (pd.move_text.unwrap(), pd.pos_text.unwrap());
            if m.is_none() && p.is_none() { self.unsupported = true; return true; }
            self.unsupported = false;
            let (pos_text, pos_facts) = split_keyed(&p.unwrap_or_default());
            let m = m.unwrap_or_default();
            let (m, sac) = m.strip_suffix("\tsacrifice").map_or((m.as_str(), false), |m| (m, true));
            let (move_text, forms) = split_forms(m);
            self.cache.insert(pd.node, Cm { key: pd.key, move_text, pos_text, pos_facts, forms, sac });
        }
        true
    }

    /// The depth tier for which the texts were written (9 = a score from the PGN, -1 = none)
    fn key_for(&self, game: &Game, n: NodeId) -> String {
        let dk = |x: Option<NodeId>| -> i32 {
            let Some(x) = x else { return -1 };
            if let Some(e) = self.engine.get(&x) { return (e.depth / 6).min(2) as i32; }
            if game.node(x).eval.is_some() { 9 } else { -1 }
        };
        format!("{}|{}", dk(game.node(n).parent), dk(Some(n)))
    }
}

fn from_eval(e: &Eval) -> Ev { match *e { Eval::Cp(c) => Ev { cp: Some(c), mate: None }, Eval::Mate(m) => Ev { cp: None, mate: Some(m) } } }

/// The evaluation of a node. With a single legal reply engines print no score, so the score after the forced reply is
/// used.
pub fn eval_of(game: &Game, eng: &HashMap<NodeId, NodeEngine>, x: NodeId) -> Option<Ev> {
    eval_at(game, eng, x, 0)
}
fn eval_at(game: &Game, eng: &HashMap<NodeId, NodeEngine>, x: NodeId, depth: u32) -> Option<Ev> {
    let e = eng.get(&x).map(|e| e.ev).or_else(|| game.node(x).eval.as_ref().map(|(e, _)| from_eval(e)));
    if e.is_some() || depth > 3 { return e; }
    if let Some(out) = game.outcome(x) { return Some(Ev::cp(match out.result { "1-0" => 10000, "0-1" => -10000, _ => 0 })); }
    let nd = game.node(x);
    if let Some(&c) = nd.children.first() { if nd.pos.legal_moves().len() == 1 { return eval_at(game, eng, c, depth + 1); } }
    None
}

/// The WDL that the live analysis printed with the node's own score; None for a score that was inherited or stored
pub fn wdl_of(_game: &Game, eng: &HashMap<NodeId, NodeEngine>, x: NodeId) -> Option<[u32; 3]> { eng.get(&x).and_then(|e| e.wdl) }

/// The score in the format of rsengine's commands, from `turn`'s point of view
fn score_arg(e: Option<Ev>, turn: Side) -> Option<String> {
    let e = e?;
    let s = if turn == Side::W { 1 } else { -1 };
    if let Some(m) = e.mate { return if m != 0 { Some(format!("mate {}", m * s)) } else { None }; }
    e.cp.map(|c| format!("cp {}", c * s))
}

/// The "describe" command. With the engine's score (White's point of view), if there is one, the text never praises a
/// side that is clearly worse. From depth 12 on the engine's line is sent along too, and rsengine checks routes and
/// plans against it.
pub fn describe_cmd(game: &Game, eng: &HashMap<NodeId, NodeEngine>, n: NodeId) -> String {
    let fen = game.node(n).pos.to_fen();
    // rsengine only uses the score, to decide which terms it may name and whether there is compensation. It does not
    // print it: the verdict says once who is better (verdict_cmd).
    let mut cmd = match score_arg(eval_of(game, eng, n), Side::W) { Some(ev) => format!("describe fen {fen} eval {ev}"), None => format!("describe fen {fen}") };
    // with the position before the move rsengine says what the move changed ("the pawn on d5 is now passed")
    if let Some(p) = game.node(n).parent {
        cmd.push_str(" prev ");
        cmd.push_str(&game.node(p).pos.to_fen());
    }
    if let Some(e) = eng.get(&n).filter(|e| e.depth >= 12 && !e.pv.is_empty()) {
        cmd.push_str(" pv ");
        cmd.push_str(&e.pv.iter().take(16).cloned().collect::<Vec<_>>().join(" "));
    }
    cmd
}

/// The same command with "keys 1" before the line. rsengine then separates the sentences with U+001E and adds a tab
/// and one key per sentence. An older rsengine ignores the words.
pub fn with_keys(cmd: &str) -> String {
    match cmd.find(" pv ") {
        Some(i) => format!("{} keys 1{}", &cmd[..i], &cmd[i..]),
        None => format!("{cmd} keys 1"),
    }
}

/// Splits an answer with keys into the plain text (sentences joined by a space) and (sentence, key) pairs. A plain
/// answer, or one whose number of keys does not match, gives no pairs, and the repeat rule then compares the words.
pub fn split_keyed(text: &str) -> (String, Vec<(String, String)>) {
    let Some((body, keys)) = text.split_once('\t') else { return (text.to_string(), vec![]) };
    let sents: Vec<String> = body.split('\u{1e}').map(|s| s.trim().to_string()).filter(|s| !s.is_empty()).collect();
    let keys: Vec<String> = keys.split_whitespace().map(str::to_string).collect();
    let plain = sents.iter().map(|s| full_form(s)).collect::<Vec<_>>().join(" ");
    if keys.len() != sents.len() { return (plain, vec![]); }
    (plain, sents.into_iter().zip(keys).collect())
}

/// Adds "forms 1" right after "played <uci>", where an older rsengine skips it. The answer then contains every
/// wording of the first clause.
pub fn with_forms(cmd: &str) -> String {
    let Some(i) = cmd.find(" played ") else { return cmd.to_string() };
    let j = cmd[i + 8..].find(' ').map_or(cmd.len(), |k| i + 8 + k);
    format!("{} forms 1{}", &cmd[..j], &cmd[j..])
}

/// Splits a move text with several wordings, "text0\x1dtext1\tframe0 frame1", into the first text and (frame, text)
/// pairs. A plain answer, or one whose number of frames does not match, gives no pairs.
pub fn split_forms(text: &str) -> (String, Vec<(String, String)>) {
    // nothing to say about the move: the line is trimmed when it is read, and of "\t-" only the frame is left
    if text.trim() == "-" { return (String::new(), vec![]); }
    let Some((body, frames)) = text.split_once('\t') else { return (text.trim().to_string(), vec![]) };
    let texts: Vec<String> = body.split('\u{1d}').map(|s| s.trim().to_string()).collect();
    let frames: Vec<String> = frames.split_whitespace().map(str::to_string).collect();
    let first = texts.first().cloned().unwrap_or_default();
    if frames.len() != texts.len() || texts.len() < 2 { return (first, vec![]); }
    (first, frames.into_iter().zip(texts).collect())
}

/// For how many plies the box remembers the wording of a move text
pub const FORM_PLIES: usize = 10;
/// The sentence that the engine plays the move too ("The engine agrees.", frames "a.*") is shown at most once in this
/// many plies. In between the form without it ("a.-") is used, because the label already marks a best move.
pub const AGREE_PLIES: usize = 6;

/// The move text to show for `n`. Of the wordings that rsengine sent, with its own choice first, this takes the first
/// one that no move text used in the last FORM_PLIES plies, or else the one used longest ago. "6.exd4 recaptures the
/// pawn" and "9.Bxc6 recaptures the knight" close together thus become "recaptures" and "takes back". A node without
/// several wordings shows its text as it is.
pub fn shown_move_text(game: &Game, cache: &HashMap<NodeId, Cm>, n: NodeId) -> String {
    let mut line = vec![n];
    while line.len() <= 2 * FORM_PLIES {
        match game.node(*line.last().unwrap()).parent { Some(p) => line.push(p), None => break }
    }
    line.reverse();
    let mut used: HashMap<&str, usize> = HashMap::new();
    let mut shown = String::new();
    for (ply, &x) in line.iter().enumerate() {
        let Some(c) = cache.get(&x) else { continue };
        let i = pick_form(&c.forms, &used, ply);
        if let Some((f, _)) = c.forms.get(i) {
            for p in f.split('+').filter(|p| *p != "-" && *p != "a.-") {
                used.insert(p, ply);
                if p.starts_with("a.") { used.insert("a", ply); }
            }
        }
        if x == n { shown = c.forms.get(i).map_or_else(|| c.move_text.clone(), |f| f.1.clone()); }
    }
    crate::i18n::stops(shown)
}

/// A frame names the wording of one part ("1.5acfbf44.1") or of several parts joined by '+' (the first clause and the
/// sentence about the engine's line). A form is fresh when none of its parts was used recently. If none is fresh,
/// take the one with the fewest recent parts, and among those the one whose last use is oldest.
fn pick_form(forms: &[(String, String)], used: &HashMap<&str, usize>, ply: usize) -> usize {
    if forms.len() < 2 { return 0; }
    let last = |f: &str| {
        if f == "a.-" { return None; }
        if f.starts_with("a.") { return used.get("a").copied().filter(|&u| ply - u <= AGREE_PLIES); }
        used.get(f).copied().filter(|&u| ply - u <= FORM_PLIES)
    };
    let cost = |f: &str| {
        let recent: Vec<usize> = f.split('+').filter_map(|p| last(p)).collect();
        (recent.len(), recent.iter().max().copied().unwrap_or(0))
    };
    (0..forms.len()).min_by_key(|&i| cost(&forms[i].0)).unwrap_or(0)
}

/// A sentence about a plan can be followed by a sentence for each of its ideas alone, after a '\x1f': "White wants to
/// castle soon and use the d-file.\x1fWhite wants to castle soon.\x1fWhite wants to use the d-file." After a '\x1d'
/// the same forms follow with another verb: "White should castle soon.\x1dWhite wants to castle soon.\x1dWhite aims
/// to castle soon.", with the verb that rsengine chose first.
/// This returns the whole plan with rsengine's verb, as shown when every idea is new.
pub fn full_form(s: &str) -> &str { s.split(['\u{1f}', '\u{1d}']).next().unwrap_or(s) }

/// The forms of a plan sentence for each verb: the whole plan, and its sentences with one idea (none for a plan with
/// a single idea)
fn verb_groups(s: &str) -> Vec<(&str, Vec<&str>)> {
    s.split('\u{1d}').map(|g| { let mut f = g.split('\u{1f}'); (f.next().unwrap_or(g), f.collect()) }).collect()
}

/// Splits the value of a plan into the value itself, the ids of its ideas and the verb of each group:
/// "./w:Pd4#w1a2b3c4d,w5e6f7a8b~102" -> ("./w:Pd4", [w1a2b3c4d, w5e6f7a8b], "102")
fn plan_ideas(value: &str) -> (&str, Vec<&str>, &str) {
    let (value, verbs) = value.split_once('~').unwrap_or((value, ""));
    match value.split_once('#') {
        Some((v, ids)) => (v, ids.split(',').filter(|x| !x.is_empty()).collect(), verbs),
        None => (value, vec![], verbs),
    }
}

/// The "verdict" command, with White's score as score_arg writes it ("cp 28", "mate -3") and the band shown before
pub fn verdict_cmd(fen: &str, score: &str, prev: Option<i32>) -> String {
    match prev { Some(b) => format!("verdict fen {fen} {score} prev {b}"), None => format!("verdict fen {fen} {score}") }
}

/// The "explain" command: the move played from `before`, with the scores and lines around it. `ev_prev` is the score
/// before the opponent's last move (the node before `before`). With it rsengine can say that a move missed a chance
/// to punish the opponent's mistake.
pub fn explain_cmd(game: &Game, before: NodeId, node: NodeId, best_pv: Option<&[String]>, reply_pv: Option<&[String]>, ev_before: Option<Ev>, ev_after: Option<Ev>, ev_prev: Option<Ev>) -> String {
    let b = game.node(before);
    let mover = b.pos.turn;
    let mut parts = vec![format!("explain fen {} played {}", b.pos.to_fen(), game.node(node).uci)];
    if b.parent.is_some() && !b.uci.is_empty() {
        parts.push(format!("prev {}", b.uci));
        if let Some(x) = score_arg(ev_prev, mover) { parts.push(format!("prevscore {x}")); }
    }
    if let Some(x) = score_arg(ev_before, mover) { parts.push(format!("before {x}")); }
    if let Some(x) = score_arg(ev_after, mover) { parts.push(format!("after {x}")); }
    if let Some(pv) = best_pv.filter(|p| !p.is_empty()) { parts.push(format!("best {}", pv.iter().take(10).cloned().collect::<Vec<_>>().join(" "))); }
    if let Some(pv) = reply_pv.filter(|p| !p.is_empty()) { parts.push(format!("reply {}", pv.iter().take(10).cloned().collect::<Vec<_>>().join(" "))); }
    parts.join(" ")
}

/// " line2 <uci...> score2 cp N line3 ...": the engine's lines 2 and 3 before the move, with scores from the mover's
/// point of view. rsengine uses them for its facts about the move (src/explain/facts). Without "alt", line 2 also
/// stands for the second choice in the sentence about an only move.
pub fn more_lines_arg(more: &[(Ev, Vec<String>)], mover: Side) -> String {
    let mut s = String::new();
    for (i, (ev, pv)) in more.iter().take(2).enumerate() {
        let Some(sc) = score_arg(Some(*ev), mover) else { continue };
        if pv.is_empty() { continue; }
        s.push_str(&format!(" line{} {} score{} {}", i + 2, pv.iter().take(10).cloned().collect::<Vec<_>>().join(" "), i + 2, sc));
    }
    s
}

/// " was <uci>": the engine's move at this side's previous turn (two plies before `before`), when the player chose a
/// different one. rsengine mentions it when it no longer works.
pub fn was_arg(game: &Game, engine: &HashMap<NodeId, NodeEngine>, before: NodeId) -> String {
    let Some(mid) = game.node(before).parent else { return String::new() };
    let Some(prev) = game.node(mid).parent else { return String::new() };
    match engine.get(&prev).and_then(|e| e.pv.first()) {
        Some(m) if *m != game.node(mid).uci => format!(" was {m}"),
        _ => String::new(),
    }
}

// ---------------------------------------------------------------------- no repeats over the last plies

/// For how many plies a sentence about the position must not have been shown before it may appear again. A fact that
/// stays true, such as an isolated pawn or a bishop for a knight, then returns only after a long gap. With 3 plies it
/// came back within two moves.
pub const REPEAT_PLIES: usize = 14;

/// Splits a text into sentences. A sentence ends at '.', '!' or '?' followed by a space, except after a move number
/// on its own ("12. Nf3") or a word that contains a dot ("e.p."). "12...Qxc5" has no space and stays whole.
pub fn sentences(text: &str) -> Vec<&str> {
    let b = text.as_bytes();
    let mut out = vec![];
    let mut start = 0;
    for i in 0..b.len() {
        if i < start || !matches!(b[i], b'.' | b'!' | b'?') || i + 1 >= b.len() || b[i + 1] != b' ' { continue; }
        let word = text[start..i].rsplit(' ').next().unwrap_or("");
        if word.is_empty() || word.bytes().all(|c| c.is_ascii_digit()) || word.contains('.') { continue; }
        let s = text[start..=i].trim();
        if !s.is_empty() { out.push(s); }
        start = i + 2;
    }
    let s = text[start..].trim();
    if !s.is_empty() { out.push(s); }
    out
}

/// The squares named in a text ("c5", "e4"). "Nc5" and "12.b4" count as well.
pub fn squares_in(text: &str) -> Vec<String> {
    let b = text.as_bytes();
    let mut out = vec![];
    for i in 0..b.len().saturating_sub(1) {
        if !(b'a'..=b'h').contains(&b[i]) || !(b'1'..=b'8').contains(&b[i + 1]) { continue; }
        if i + 2 < b.len() && b[i + 2].is_ascii_alphanumeric() { continue; }
        // after a lower-case letter it is part of a word ("ka5" is not a square), while a piece letter or a dot is
        // fine
        if i > 0 && b[i - 1].is_ascii_lowercase() && b[i - 1] != b'x' { continue; }
        out.push(text[i..i + 2].to_string());
    }
    out
}

fn norm(s: &str) -> String { s.trim_end_matches(['.', '!', '?']).to_lowercase() }

/// What was said about a fact along the line: the plies on which it was first and last said, its value then, and how
/// often it was said
#[derive(Clone, Debug, PartialEq)]
pub struct Said { pub first: usize, pub last: usize, pub value: String, pub count: u32 }

/// A fact from rsengine: "key" or "key=value" (an older rsengine sends only the key)
fn key_value(token: &str) -> (&str, &str) { token.split_once('=').unwrap_or((token, "")) }

/// The position text to show for `n`, compared with what was already said along the line. For each key the memory
/// holds the first and last ply, the value then and a count. A sentence is left out when its key was said within the
/// last REPEAT_PLIES plies with the same value, when the move text of `n` already says it, or when the box already
/// has that key. A key whose value changed (the pawn on d5 was isolated and is now passed, or the material balance
/// moved) is shown at once, because it is news. Without keys a sentence is identified by its words and has no value.
/// "Said" refers to what this filter let through, so a fact that stays true comes back after REPEAT_PLIES quiet plies
/// instead of disappearing for good.
pub fn fresh_pos_text(game: &Game, cache: &HashMap<NodeId, Cm>, n: NodeId) -> String {
    let (text, _) = fresh_pos_text_mem(game, cache, n);
    text
}

/// The move that led to `n` with its number: "12.b4" / "12...Nc5"
fn move_label(game: &Game, n: NodeId) -> Option<String> {
    let node = game.node(n);
    let p = game.node(node.parent?);
    if node.san.is_empty() { return None; }
    let white = p.pos.turn == Side::W;
    Some(format!("{}{}{}", p.pos.fullmove, if white { "." } else { "..." }, crate::i18n::local_san(&node.san)))
}

// ---------------------------------------------------------------------- following the plans

/// After how many plies without it in rsengine's facts a goal is given up. What counts are the facts that rsengine
/// sent and not what the box showed, because the box hides a plan that it mentioned a moment ago. Measured on 30
/// grandmaster games: of the goals that came back after a gap, 84% did so within 8 plies and 92% within 12.
pub const PLAN_DROP_PLIES: usize = 12;

/// A plan that is reached or stopped within fewer plies than this after it was first mentioned ends without a
/// sentence. "Carries out the plan ... since" would only repeat what was just said, and a plan stopped by the next
/// reply (2.d4 "wants d5", 2...d5) never played a part in the game.
pub const PLAN_MIN_AGE: usize = 3;

/// The goals of a plan. The value of the fact is "occupants/w:Pd4,Nf3" (see side_plans in rsengine's explain.cpp),
/// and each goal is one or more alternatives separated by '|'. An older rsengine sends no '/' part, so there are no
/// goals to follow.
fn plan_goals(value: &str) -> Vec<(Side, String)> {
    let Some((_, g)) = plan_ideas(value).0.split_once('/') else { return vec![] };
    let Some((side, list)) = g.split_once(':') else { return vec![] };
    let side = match side { "w" => Side::W, "b" => Side::B, _ => return vec![] };
    list.split(',').filter(|x| !x.is_empty()).map(|x| (side, x.to_string())).collect()
}

fn piece_of(side: Side, letter: u8) -> u8 { if side == Side::W { letter.to_ascii_uppercase() } else { letter.to_ascii_lowercase() } }

/// Is an alternative of a goal reached after `mv`, the move that led to `pos`? "Pd4": a pawn of `side` on d4, or a
/// promotion there. "*e5": a piece other than a pawn on e5. "Rd": a rook on the d-file. "xd5": a capture by `side` on
/// d5.
fn goal_alt_met(pos: &Position, mv: Option<&Move>, mover: Side, side: Side, alt: &str) -> bool {
    let b = alt.as_bytes();
    let ours = |p: u8| p != 0 && Side::of(p) == side;
    match (b.len(), b.first()) {
        (3, Some(b'x')) => match sq_from_name(&alt[1..]) {
            Some(s) => mover == side && mv.is_some_and(|m| m.to == s && m.captured != 0),
            None => false,
        },
        (3, Some(b'*')) => sq_from_name(&alt[1..]).is_some_and(|s| ours(pos.board[s as usize]) && type_of(pos.board[s as usize]) != b'p'),
        (3, Some(&l)) if b"PNBRQK".contains(&l) => match sq_from_name(&alt[1..]) {
            Some(s) => pos.board[s as usize] == piece_of(side, l) || (l == b'P' && mover == side && mv.is_some_and(|m| m.to == s && m.promotion != 0)),
            None => false,
        },
        (2, Some(&l)) if b"NBRQ".contains(&l) && (b'a'..=b'h').contains(&b[1]) =>
            (0..8).any(|r| pos.board[(r * 8 + (b[1] - b'a')) as usize] == piece_of(side, l)),
        _ => false,
    }
}

/// Can an alternative no longer be reached? This is so when no pawn of ours is behind the square on its file or an
/// enemy pawn blocks the way, when no piece of that kind is left, or when the piece to be captured is gone. Goals for
/// the king or for "any piece" never count as impossible here.
fn goal_alt_dead(pos: &Position, side: Side, alt: &str) -> bool {
    let b = alt.as_bytes();
    let theirs = |p: u8| p != 0 && Side::of(p) != side;
    match (b.len(), b.first()) {
        (3, Some(b'x')) => sq_from_name(&alt[1..]).is_some_and(|s| !theirs(pos.board[s as usize])),
        (3, Some(b'P')) => {
            let Some(s) = sq_from_name(&alt[1..]) else { return false };
            let (f, r) = (file_of(s) as i32, rank_of(s) as i32);
            let up = if side == Side::W { 1 } else { -1 };
            // our most advanced pawn on the file behind the square
            let mut from = None;
            let mut x = r - up;
            while (0..8).contains(&x) {
                if pos.board[(x * 8 + f) as usize] == piece_of(side, b'p') { from = Some(x); break; }
                x -= up;
            }
            let Some(from) = from else { return true };
            let mut y = from + up;
            loop {
                let p = pos.board[(y * 8 + f) as usize];
                if theirs(p) && type_of(p) == b'p' { return true; }
                if y == r { return false; }
                y += up;
            }
        }
        (3, Some(&l)) if b"NBRQ".contains(&l) => !pos.board.iter().any(|&p| p == piece_of(side, l)),
        (2, Some(&l)) if b"NBRQ".contains(&l) => !pos.board.iter().any(|&p| p == piece_of(side, l)),
        _ => false,
    }
}

/// A goal that is being followed: who has the plan, the goal, the ply on which the plan was first mentioned, and the
/// last ply on which rsengine still sent it
#[derive(Clone, Debug)]
struct Trace { side: Side, goal: String, first: usize, seen: usize }

/// The material balance per kind of piece (White minus Black, P N B R Q)
fn piece_counts(pos: &Position) -> [i8; 5] {
    let mut c = [0i8; 5];
    for &p in pos.board.iter() {
        let i = match p.to_ascii_lowercase() { b'p' => 0, b'n' => 1, b'b' => 2, b'r' => 3, b'q' => 4, _ => continue };
        c[i] += if p.is_ascii_uppercase() { 1 } else { -1 };
    }
    c
}

/// fresh_pos_text together with the memory after `n`, for tests and debugging
pub fn fresh_pos_text_mem(game: &Game, cache: &HashMap<NodeId, Cm>, n: NodeId) -> (String, HashMap<String, Said>) {
    // the line from 3 * REPEAT_PLIES plies before n, oldest first, which is enough for the memory to settle
    let mut line = vec![n];
    while line.len() <= 3 * REPEAT_PLIES {
        match game.node(*line.last().unwrap()).parent { Some(p) => line.push(p), None => break }
    }
    line.reverse();
    let mut mem: HashMap<String, Said> = HashMap::new();
    let mut last = String::new();
    let mut traces: Vec<Trace> = vec![];
    // the verb of the last plan sentence, because the next one should use another
    let mut last_verb: Option<u8> = None;
    for (ply, &x) in line.iter().enumerate() {
        // First the goals, on every ply of the line, so that a goal reached on a ply without comments ends there too.
        // A goal can be carried out, made impossible by the opponent (stopped), or disappear from rsengine's plans.
        // The last case is not mentioned, because a missing plan does not prove that the engine gave it up.
        let mut events: Vec<String> = vec![];
        if ply > 0 {
            let node = game.node(x);
            let mover = game.node(line[ply - 1]).pos.turn;
            let mut open = vec![];
            // At most one sentence per side and kind for a move. If one move carries out two plans of the same side
            // (castling was mentioned twice), the older one is named, which comes first in `traces`.
            let mut told: Vec<(bool, Side)> = vec![];
            for t in traces.drain(..) {
                let alts: Vec<&str> = t.goal.split('|').collect();
                let met = alts.iter().any(|a| goal_alt_met(&node.pos, node.mv.as_ref(), mover, t.side, a));
                let dead = !met && alts.iter().all(|a| goal_alt_dead(&node.pos, t.side, a));
                if met || (dead && mover != t.side) {
                    if ply - t.first < PLAN_MIN_AGE || told.contains(&(met, t.side)) { continue; }
                    told.push((met, t.side));
                    let (Some(mv), Some(since)) = (move_label(game, x), move_label(game, line[t.first])) else { continue };
                    let key = match (met, t.side) {
                        (true, Side::W) => "{move} carries out the plan White has had since {since}.",
                        (true, Side::B) => "{move} carries out the plan Black has had since {since}.",
                        (false, Side::W) => "{move} stops the plan White has had since {since}.",
                        (false, Side::B) => "{move} stops the plan Black has had since {since}.",
                    };
                    let e = tv(key, &[("move", &mv), ("since", &since)]);
                    if !events.contains(&e) { events.push(e); }
                } else if !dead && ply - t.seen <= PLAN_DROP_PLIES {
                    open.push(t);
                }
            }
            traces = open;
        }
        let Some(c) = cache.get(&x) else { last = events.join(" "); continue };
        // goals that rsengine still sends stay open
        for (_, k) in &c.pos_facts {
            let (k, v) = key_value(k);
            if !k.starts_with("plan:") { continue; }
            for (side, g) in plan_goals(v) {
                for t in traces.iter_mut().filter(|t| t.side == side && t.goal == g) { t.seen = ply; }
            }
        }
        let said: Vec<String> = sentences(&c.move_text).iter().map(|s| norm(s)).collect();
        let move_squares = squares_in(&c.move_text);
        // with keys a sentence is identified by its key ("structure:c7") and has a value, otherwise by its words
        let items: Vec<(&str, String, String)> = if c.pos_facts.is_empty() {
            sentences(&c.pos_text).into_iter().map(|s| (s, norm(s), String::new())).collect()
        } else {
            c.pos_facts.iter().map(|(s, k)| { let (k, v) = key_value(k); (s.as_str(), format!("\u{1e}{k}"), v.to_string()) }).collect()
        };
        let mut keep: Vec<String> = vec![];
        let mut in_box: Vec<String> = vec![];
        for (s, id, value) in items {
            let groups = verb_groups(s);
            let s = full_form(s);
            if said.contains(&norm(s)) || in_box.contains(&id) { continue; }
            // A plan that has ids for its ideas is judged by its ideas and not by its key. If all of them were shown
            // within the last REPEAT_PLIES plies, nothing is shown; if only one is new, only that one is shown.
            let (_, ideas, verbs) = if id.starts_with("\u{1e}plan:") { plan_ideas(&value) } else { ("", vec![], "") };
            let mut shown_ideas: Vec<String> = vec![];
            let mut sent = s.to_string();
            let mut verb = None;
            if !ideas.is_empty() {
                // the first verb, starting with rsengine's choice, that the previous plan sentence did not use
                let g = if verbs.len() == groups.len() {
                    verbs.bytes().position(|v| Some(v) != last_verb).unwrap_or(0)
                } else { 0 };
                verb = verbs.as_bytes().get(g).copied();
                let (full, alone) = (groups[g].0, &groups[g].1);
                sent = full.to_string();
                let fresh: Vec<usize> = (0..ideas.len()).filter(|&j| {
                    let k = format!("\u{1e}idea:{}", ideas[j]);
                    // The wait grows each time. A plan that stays in the facts for the whole middlegame comes back
                    // after REPEAT_PLIES, then after twice that, and so on.
                    !in_box.contains(&k) && mem.get(&k).is_none_or(|m| ply - m.last > REPEAT_PLIES * m.count.max(1) as usize)
                }).collect();
                if fresh.is_empty() { continue; }
                if fresh.len() < ideas.len() {
                    if alone.len() != ideas.len() { continue; }

                    sent = fresh.iter().map(|&j| alone[j]).collect::<Vec<_>>().join(" ");
                }
                shown_ideas = fresh.iter().map(|&j| format!("\u{1e}idea:{}", ideas[j])).collect();
                // every idea was shown before, long enough ago to be shown again: it is the same plan coming back
                let since = shown_ideas.iter().map(|k| mem.get(k).map(|m| m.first)).collect::<Option<Vec<_>>>().and_then(|v| v.into_iter().min());
                if let Some(mv) = since.and_then(|f| move_label(game, line[f])) {
                    let note = tv("(the plan since {move})", &[("move", &mv)]);
                    match sent.strip_suffix('.') { Some(b) => sent = format!("{b} {note}."), None => sent = format!("{sent} {note}") }
                }
            }
            // "Material is level again" after an imbalance of one ply is only the recapture of an exchange (5...cxd4
            // 6.exd4) and no news. The balance two plies back was the same.
            if id == "\u{1e}event:level" && ply >= 2 && piece_counts(&game.node(line[ply - 2]).pos) == piece_counts(&game.node(x).pos) { continue; }
            if let Some(m) = mem.get(&id).filter(|_| ideas.is_empty()) {
                let changed = !value.is_empty() && !m.value.is_empty() && value != m.value;
                if !changed && ply - m.last <= REPEAT_PLIES { continue; }
            }
            // a tactic that the move text already names ("12.b4 attacks the knight on c5" and "The knight on c5 is
            // attacked") is not shown a second time
            if let Some(sq) = id.strip_prefix("\u{1e}tactic:").or_else(|| id.strip_prefix("\u{1e}check:")) {
                if sq.as_bytes().chunks(2).any(|w| w.len() == 2 && move_squares.iter().any(|m| m.as_bytes() == w)) { continue; }
            }
            // A plan that comes back after the gap is still the same plan, so the text says when it started ("White
            // wants to play Nd5 (the plan since 12.b4).").
            if id.starts_with("\u{1e}plan:") && ideas.is_empty() {
                if let Some(m) = mem.get(&id).filter(|m| m.value == value) {
                    if let Some(mv) = move_label(game, line[m.first]) {
                        let note = tv("(the plan since {move})", &[("move", &mv)]);
                        match sent.strip_suffix('.') { Some(b) => sent = format!("{b} {note}."), None => sent = format!("{sent} {note}") }
                    }
                }
            }
            // a plan that is shown starts following each of its goals, except goals that are already reached
            if id.starts_with("\u{1e}plan:") {
                let pos = &game.node(x).pos;
                let mv = game.node(x).mv.as_ref();
                let mover = game.node(x).parent.map(|p| game.node(p).pos.turn).unwrap_or(pos.turn);
                for (side, g) in plan_goals(&value) {
                    if g.split('|').any(|a| goal_alt_met(pos, mv, mover, side, a)) { continue; }
                    if traces.iter().any(|t| t.side == side && t.goal == g) { continue; }
                    traces.push(Trace { side, goal: g, first: ply, seen: ply });
                }
            }
            keep.push(sent);
            in_box.push(id.clone());
            if verb.is_some() { last_verb = verb; }
            for k in shown_ideas {
                in_box.push(k.clone());
                let e = mem.entry(k).or_insert(Said { first: ply, last: ply, value: String::new(), count: 0 });
                e.last = ply;
                e.count += 1;
            }
            let e = mem.entry(id).or_insert(Said { first: ply, last: ply, value: String::new(), count: 0 });
            e.last = ply;
            e.value = value;
            e.count += 1;
        }
        events.extend(keep);
        last = events.join(" ");
    }
    (last, mem)
}

// ---------------------------------------------------------------------- move labels

const LOSS_EXCELLENT: f64 = 0.02;
const LOSS_INACCURACY: f64 = 0.05;
const LOSS_MISTAKE: f64 = 0.10;
const LOSS_BLUNDER: f64 = 0.20;

/// How much win probability the mover lost. The evaluations are from White's point of view.
pub fn move_loss(before: Ev, after: Ev, mover: Side) -> f64 {
    let (b, a) = (before.win(), after.win());
    if mover == Side::W { b - a } else { a - b }
}

/// How much expected score E = W + D/2 the mover lost, from rsengine's WDL (White's point of view, per mille). The
/// verdict uses the same model (src/explain/score).
pub fn move_loss_wdl(before: [u32; 3], after: [u32; 3], mover: Side) -> f64 {
    let e = |w: [u32; 3]| (w[0] as f64 + w[1] as f64 / 2.0) / (w[0] + w[1] + w[2]).max(1) as f64;
    if mover == Side::W { e(before) - e(after) } else { e(after) - e(before) }
}

/// The loss that every label uses: rsengine's expected score when both nodes have its WDL and neither score is a
/// mate, otherwise the win-chance curve. The live label, the batch analysis and the game report all use this rule.
pub fn loss_between(before: Ev, after: Ev, wb: Option<[u32; 3]>, wa: Option<[u32; 3]>, mover: Side) -> f64 {
    match (wb, wa) {
        (Some(b), Some(a)) if before.mate.is_none() && after.mate.is_none() => move_loss_wdl(b, a, mover),
        _ => move_loss(before, after, mover),
    }
}

/// (class, key of the label) for a move
pub fn classify(loss: f64, top: bool, sacrifice: bool, great: bool) -> (&'static str, &'static str) {
    let label = if top { if sacrifice { "Brilliant" } else if great { "Great move" } else { "Best move" } }
        else if loss >= LOSS_BLUNDER { "Blunder" }
        else if loss >= LOSS_MISTAKE { "Mistake" }
        else if loss >= LOSS_INACCURACY { "Inaccuracy" }
        else if loss < LOSS_EXCELLENT { "Excellent" }
        else { "Good" };
    (label_class(label), label)
}

pub fn label_class(label: &str) -> &'static str {
    match label {
        "Book move" => "book", "Brilliant" => "brilliant", "Great move" => "great", "Best move" => "best", "Checkmate" => "mate",
        "Excellent" => "excellent", "Good" => "good", "Inaccuracy" => "inaccuracy", "Mistake" => "mistake", "Blunder" => "blunder",
        "Interesting" => "interesting", _ => "good",
    }
}

/// The text shown for a label key
pub fn label_text(label: &str) -> String { t(label) }

/// The label of a move: a symbol in the notation wins, otherwise the engine's current judgement
pub fn label_of(game: &Game, eng: &HashMap<NodeId, NodeEngine>, n: NodeId, book: bool, sac: bool) -> Option<(&'static str, &'static str)> {
    let nd = game.node(n);
    let p = nd.parent?;
    nd.mv?;
    for &g in &nd.nags {
        let l = match g { 3 => Some(("brilliant", "Brilliant")), 1 => Some(("great", "Great move")), 5 => Some(("interesting", "Interesting")),
            6 => Some(("inaccuracy", "Inaccuracy")), 2 => Some(("mistake", "Mistake")), 4 => Some(("blunder", "Blunder")), _ => None };
        if l.is_some() { return l; }
    }
    if nd.pos.is_checkmate() { return Some(("mate", "Checkmate")); }
    if book { return Some(("book", "Book move")); }
    let (be, ae) = (eval_of(game, eng, p)?, eval_of(game, eng, n)?);
    let top = eng.get(&p).and_then(|e| e.pv.first()).is_some_and(|u| *u == nd.uci);
    // The engine's own first choice is never called a mistake, because a drop then only reflects search noise.
    let great = top && nd.nags.contains(&1);
    // rsengine's WDL if both nodes have one (mates do not), otherwise the win-chance curve
    let loss = loss_between(be, ae, wdl_of(game, eng, p), wdl_of(game, eng, n), game.node(p).pos.turn);
    let (cls, l) = classify(loss, top, sac, great);
    // ?! only when the move stands out. A move that is also among the engine's other lines, within 15 cp of its first
    // choice, is one of several good moves, and the drop is search noise.
    if l == "Inaccuracy" && near_best(eng.get(&p), &nd.uci) { return Some(("good", "Good")); }
    Some((cls, l))
}

/// Is the move the first move of the engine's line 2 or 3 at `p`, with a score within 15 cp of line 1?
fn near_best(e: Option<&NodeEngine>, uci: &str) -> bool {
    let Some(e) = e else { return false };
    let Some(best) = e.ev.cp else { return false };
    e.more.iter().any(|(ev, pv)| pv.first().is_some_and(|u| u == uci) && ev.cp.is_some_and(|c| (c - best).abs() <= 15))
}

// ---------------------------------------------------------------------- the position text with the verdict

/// Does the label mark a mistake (?!, ?, ??)?
pub fn is_error_label(l: &str) -> bool { matches!(l, "Inaccuracy" | "Mistake" | "Blunder") }

/// The verdict to show for `n`, or None. The number is always on the evaluation bar and the label, so the sentence
/// appears only when something happened: at the start, when the band differs from the parent's, for a move marked ?!
/// or worse (in the "before → after" form), for the first move out of the book, at the end of the game, and after
/// VERDICT_QUIET_PLIES plies without one. `book` and `label` are the functions that the rest of the screen uses for
/// these questions.
pub fn verdict_line<'a>(game: &Game, cm: &'a Commentary, n: NodeId, book: &dyn Fn(NodeId) -> bool, label: &dyn Fn(NodeId) -> Option<&'static str>) -> Option<&'a str> {
    // the mate is on the board, and a score such as +100.00 says nothing more
    if game.node(n).pos.is_checkmate() { return None; }
    let text = |x: NodeId| cm.verdicts.get(&x).map(|v| v.text.as_str()).filter(|t| !t.is_empty());
    let event = |x: NodeId| -> bool {
        let Some(p) = game.node(x).parent else { return true };
        if label(x).is_some_and(is_error_label) { return true; }
        if book(p) && !book(x) { return true; }
        let ended = game.outcome(x).is_some() || (game.node(x).children.is_empty() && game.is_mainline(x)
            && matches!(game.header("Result"), Some("1-0" | "0-1" | "1/2-1/2")));
        if ended { return true; }
        let band = |y: NodeId| cm.verdicts.get(&y).map(|v| v.band).filter(|&b| b != 99);
        matches!((band(p), band(x)), (Some(a), Some(b)) if a != b)
    };
    // The line from 3 * VERDICT_QUIET_PLIES plies before n, oldest first. If that does not reach the start of the
    // game, the verdict counts as shown at its first node.
    let mut line = vec![n];
    while line.len() <= 3 * VERDICT_QUIET_PLIES {
        match game.node(*line.last().unwrap()).parent { Some(p) => line.push(p), None => break }
    }
    line.reverse();
    let mut quiet = 0usize;
    let mut shown = false;
    for &x in &line {
        shown = text(x).is_some() && (event(x) || quiet >= VERDICT_QUIET_PLIES);
        quiet = if shown { 0 } else { quiet + 1 };
    }
    if !shown { return None; }
    let v = cm.verdicts.get(&n)?;
    if label(n).is_some_and(is_error_label) && !v.change.is_empty() { Some(v.change.as_str()) } else { text(n) }
}

/// Puts the verdict in front of the description. Both come from rsengine. The verdict has the only score in the box,
/// which is the score of the node from the same search as the evaluation bar.
pub fn position_text(pos_text: &str, verdict: Option<&str>) -> String {
    let mut s = verdict.map(str::trim).unwrap_or("").to_string();
    let t = pos_text.trim();
    if !t.is_empty() {
        if !s.is_empty() { s.push(' '); }
        s.push_str(t);
    }
    crate::i18n::scores(crate::i18n::stops(s))
}

// ---------------------------------------------------------------------- "Explain"

#[derive(Debug, Clone, PartialEq)]
pub enum ExplainStep { SearchParent, SearchNode, Answers, Done }

/// The work for the Explain dialog: short searches of the positions before and after the move, then the two texts.
/// `game` is a copy, so a move that is only asked about ("Why not this move?") can be played in it.
#[derive(Debug)]
pub struct ExplainJob {
    pub game: Game,
    pub node: NodeId,
    /// set for "Why not this move?"
    pub ask: Option<WhyAsk>,
    pub step: ExplainStep,
    pub tag: u64,
    /// the numbers of the two questions for the texts
    pub ids: [u64; 2],
    pub was_on: bool,
    pub before: Option<NodeEngine>,
    pub after: Option<NodeEngine>,
    pub move_text: Option<Option<String>>,
    pub pos_text: Option<Option<String>>,
}

/// What the dialog shows when it is finished
#[derive(Debug, Clone)]
pub struct ExplainDialog { pub node: NodeId, pub title: String, pub move_text: Option<String>, pub pos_text: Option<String>, pub why: Option<WhyView> }

/// The move of "Why not this move?": the last one of `line`, which starts at the node `at` of the game
#[derive(Debug, Clone, PartialEq)]
pub struct WhyAsk { pub at: NodeId, pub line: Vec<String> }

/// What the Explain dialog shows in addition for a move that is not in the game
#[derive(Debug, Clone)]
pub struct WhyView { pub ask: WhyAsk, pub reply: Vec<String>, pub label: Option<(&'static str, &'static str)>, pub rows: Vec<WhyRow>,
    /// the position after the move, and its two squares
    pub board: (Position, Option<(u8, u8)>) }

/// This: the move that was asked about. Best: the engine's best move. First: the engine's first choice when the search
/// after the move that was asked about found that one at least as good.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum WhyKind { This, Best, First }

/// A move with White's score and how the engine goes on
#[derive(Debug, Clone, PartialEq)]
pub struct WhyRow { pub kind: WhyKind, pub mv: String, pub score: String, pub cont: String }

#[cfg(test)]
mod tests {
    #[test]
    fn sentences_keep_move_numbers_together() {
        let v = super::sentences("12...Qxc5 recaptures the bishop. Material is level. The knight on f6 is pinned!");
        assert_eq!(v, vec!["12...Qxc5 recaptures the bishop.", "Material is level.", "The knight on f6 is pinned!"]);
        assert_eq!(super::sentences("Beyaz daha iyi. e4 piyonu zayıf."), vec!["Beyaz daha iyi.", "e4 piyonu zayıf."]);
        assert_eq!(super::sentences("After 12. Nf3 the pawn on e4 falls. Then e.p. is possible."), vec!["After 12. Nf3 the pawn on e4 falls.", "Then e.p. is possible."]);
        assert_eq!(super::sentences(""), Vec::<&str>::new());
    }

    #[test]
    fn a_sentence_waits_fourteen_plies_before_it_comes_back() {
        use crate::chess::game::Game;
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let mut cache = std::collections::HashMap::new();
        let mut ids = vec![g.current];
        for _ in 0..4 {
            for u in ["g1f3", "g8f6", "f3g1", "f6g8"] {
                let n = g.play_uci(u, g.current).unwrap();
                g.current = n;
                ids.push(n);
            }
        }
        for (i, &n) in ids.iter().enumerate() {
            let pos = if i == 2 { "The e5 pawn is attacked. White leads in development." } else { "White leads in development." };
            cache.insert(n, super::Cm { sac: false, forms: vec![], key: String::new(), move_text: if i == 3 { "It attacks the e5 pawn. The e5 pawn is attacked.".into() } else { String::new() }, pos_text: pos.into(), pos_facts: vec![] });
        }
        let f = |k: usize| super::fresh_pos_text(&g, &cache, ids[k]);
        assert_eq!(f(0), "White leads in development.");
        assert_eq!(f(1), "");
        assert_eq!(f(2), "The e5 pawn is attacked.");
        assert_eq!(f(3), "");
        for k in 4..=14 { assert_eq!(f(k), "", "ply {k}"); }
        assert_eq!(f(15), "White leads in development.");
        assert_eq!(f(16), "");
    }

    #[test]
    fn a_tactic_the_move_text_names_is_not_said_twice() {
        use crate::chess::game::Game;
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let n = g.play_uci("e2e4", g.current).unwrap();
        g.current = n;
        let mut cache = std::collections::HashMap::new();
        let facts = vec![("The knight on c5 is attacked and must be defended.".to_string(), "tactic:c5".to_string()),
                         ("Black's pawn on d5 is isolated.".to_string(), "structure:d5".to_string())];
        cache.insert(n, super::Cm { sac: false, forms: vec![], key: String::new(), move_text: "12.b4 attacks the knight on c5.".into(), pos_text: String::new(), pos_facts: facts });
        assert_eq!(super::fresh_pos_text(&g, &cache, n), "Black's pawn on d5 is isolated.");
        assert_eq!(super::squares_in("12...Nc5 and 13.a3 c5'teki at, ka5 no"), vec!["c5", "a3", "c5"]);
    }

    #[test]
    fn the_same_fact_in_other_words_is_a_repeat() {
        use crate::chess::game::Game;
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let mut cache = std::collections::HashMap::new();
        let mut ids = vec![g.current];
        for u in ["e2e4", "e7e5", "g1f3"] {
            let n = g.play_uci(u, g.current).unwrap();
            g.current = n;
            ids.push(n);
        }
        let texts = ["The pawn on c7 is backward.\u{1e}White wants to play Nc3.\tstructure:c7 plan:c3",
                     "Black's c7 pawn lags behind.\u{1e}Black wants to play d5.\tstructure:c7 plan:d5",
                     "The pawn on c7 is backward.\tstructure:c7",
                     "The c7 pawn is weak.\tstructure:c7"];
        for (i, &n) in ids.iter().enumerate() {
            let (pos_text, pos_facts) = super::split_keyed(texts[i]);
            cache.insert(n, super::Cm { sac: false, forms: vec![], key: String::new(), move_text: String::new(), pos_text, pos_facts });
        }
        let f = |k: usize| super::fresh_pos_text(&g, &cache, ids[k]);
        assert_eq!(f(0), "The pawn on c7 is backward. White wants to play Nc3.");
        assert_eq!(f(1), "Black wants to play d5.");
        assert_eq!(f(2), "");
        assert_eq!(f(3), "");
        assert_eq!(super::split_keyed("Plain text. Two sentences."), ("Plain text. Two sentences.".to_string(), vec![]));
        assert_eq!(super::split_keyed("One.\u{1e}Two.\tk1"), ("One. Two.".to_string(), vec![]));
        assert_eq!(super::with_keys("describe fen x w - - 0 1 eval cp 20 pv e2e4 e7e5"), "describe fen x w - - 0 1 eval cp 20 keys 1 pv e2e4 e7e5");
        assert_eq!(super::with_keys("describe fen x w - - 0 1"), "describe fen x w - - 0 1 keys 1");
    }

    #[test]
    fn a_changed_value_is_news_and_an_unchanged_one_waits() {
        use crate::chess::game::Game;
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let mut cache = std::collections::HashMap::new();
        let mut ids = vec![g.current];
        for u in ["g1f3", "g8f6", "f3g1", "f6g8", "g1f3"] {
            let n = g.play_uci(u, g.current).unwrap();
            g.current = n;
            ids.push(n);
        }
        // The material balance is shown, then unchanged (left out), changed (shown at once) and unchanged again (left
        // out). A key without a value, from an older rsengine, follows the plain repeat rule.
        let texts = ["White has a knight for a bishop.\tmaterial=B-1N+1",
                     "White has a knight for a bishop.\tmaterial=B-1N+1",
                     "White is a pawn up.\tmaterial=P+1",
                     "White is a pawn up.\tmaterial=P+1",
                     "The pawn on d5 is isolated.\u{1e}Black's pawn on d5 is weak.\tstructure:d5=Pi structure:d5=Pi",
                     "The pawn on d5 is passed and isolated.\tstructure:d5=Pip"];
        for (i, &n) in ids.iter().enumerate() {
            let (pos_text, pos_facts) = super::split_keyed(texts[i]);
            cache.insert(n, super::Cm { sac: false, forms: vec![], key: String::new(), move_text: String::new(), pos_text, pos_facts });
        }
        let f = |k: usize| super::fresh_pos_text(&g, &cache, ids[k]);
        assert_eq!(f(0), "White has a knight for a bishop.");
        assert_eq!(f(1), "");
        assert_eq!(f(2), "White is a pawn up.");
        assert_eq!(f(3), "");
        // the same key twice in one text is shown once
        assert_eq!(f(4), "The pawn on d5 is isolated.");
        assert_eq!(f(5), "The pawn on d5 is passed and isolated.");
        let (_, mem) = super::fresh_pos_text_mem(&g, &cache, ids[5]);
        assert_eq!(mem.get("\u{1e}material"), Some(&super::Said { first: 0, last: 2, value: "P+1".into(), count: 2 }));
        assert_eq!(mem.get("\u{1e}structure:d5").map(|m| (m.value.as_str(), m.count)), Some(("Pip", 2)));
    }

    #[test]
    fn a_plan_that_comes_back_says_where_it_started() {
        use crate::chess::game::Game;
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let mut cache = std::collections::HashMap::new();
        let mut ids = vec![g.current];
        for _ in 0..4 {
            for u in ["g1f3", "g8f6", "f3g1", "f6g8"] {
                let n = g.play_uci(u, g.current).unwrap();
                g.current = n;
                ids.push(n);
            }
        }
        for (i, &n) in ids.iter().enumerate() {
            let text = if i == 1 || i == 16 { "White wants to play d4.\tplan:d4" } else { "" };
            let (pos_text, pos_facts) = super::split_keyed(text);
            cache.insert(n, super::Cm { sac: false, forms: vec![], key: String::new(), move_text: String::new(), pos_text, pos_facts });
        }
        let f = |k: usize| super::fresh_pos_text(&g, &cache, ids[k]);
        assert_eq!(f(1), "White wants to play d4.");
        assert_eq!(f(16), "White wants to play d4 (the plan since 1.Nf3).");
        // shown at the start position, where there is no move to name: the plain sentence
        let mut c2 = cache.clone();
        c2.insert(ids[0], super::Cm { sac: false, forms: vec![], key: String::new(), move_text: String::new(), pos_text: "White wants to play d4.".into(), pos_facts: vec![("White wants to play d4.".into(), "plan:d4".into())] });
        c2.remove(&ids[1]);
        assert_eq!(super::fresh_pos_text(&g, &c2, ids[16]), "White wants to play d4.");
    }

    /// A line from the start position. `facts(i)` gives the text with keys that rsengine would send at ply i.
    fn line_with(moves: &[&str], facts: impl Fn(usize) -> &'static str) -> (crate::chess::game::Game, std::collections::HashMap<crate::chess::game::NodeId, super::Cm>, Vec<crate::chess::game::NodeId>) {
        use crate::chess::game::Game;
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let mut ids = vec![g.current];
        for u in moves {
            let n = g.play_uci(u, g.current).unwrap();
            g.current = n;
            ids.push(n);
        }
        let mut cache = std::collections::HashMap::new();
        for (i, &n) in ids.iter().enumerate() {
            let (pos_text, pos_facts) = super::split_keyed(facts(i));
            cache.insert(n, super::Cm { sac: false, forms: vec![], key: String::new(), move_text: String::new(), pos_text, pos_facts });
        }
        (g, cache, ids)
    }

    /// Knights go out and back for `n` plies, which makes a line long enough for the repeat rule.
    fn shuffle(n: usize) -> Vec<&'static str> { ["g1f3", "g8f6", "f3g1", "f6g8"].iter().cycle().take(n).copied().collect() }

    #[test]
    fn a_plan_of_two_ideas_says_only_the_new_one() {
        const CASTLE: &str = "White should castle soon.\tplan:t1=#wc";
        const BOTH: &str = "White wants to castle soon and use the d-file.\u{1f}White wants to castle soon.\u{1f}White wants to use the d-file.\tplan:t2=#wc,wd";
        const FILE: &str = "White aims to use the d-file.\tplan:t3=#wd";
        let moves = shuffle(24);
        let (g, cache, ids) = line_with(&moves, |i| match i { 2 => CASTLE, 4 | 6 => BOTH, 8 => FILE, 20 => BOTH, _ => "" });
        let f = |k: usize| super::fresh_pos_text(&g, &cache, ids[k]);
        assert_eq!(f(2), "White should castle soon.");
        // castling was shown two plies ago, so only the new idea appears, with the verb of the plan
        assert_eq!(f(4), "White wants to use the d-file.");
        // both ideas were shown, so nothing appears, not even under a third key
        assert_eq!(f(6), "");
        assert_eq!(f(8), "");
        // at least fourteen plies after both ideas the whole plan comes back, as the same plan
        assert_eq!(f(20), "White wants to castle soon and use the d-file (the plan since 1...Nf6).");
        // the plain text has no sentences with a single idea
        assert_eq!(super::split_keyed(BOTH).0, "White wants to castle soon and use the d-file.");
    }

    #[test]
    fn two_plan_sentences_in_a_row_take_different_verbs() {
        const W: &str = "White should castle soon.\u{1d}White wants to castle soon.\u{1d}White aims to castle soon.\tplan:t1=#wc~012";
        const B: &str = "Black should play c5.\u{1d}Black wants to play c5.\u{1d}Black aims to play c5.\tplan:t2=#bc~012";
        // a language with two verbs, such as Turkish: rsengine chose verb 1, which the previous sentence used, so the
        // box takes verb 0
        const B2: &str = "Black aims to play e5.\u{1d}Black should play e5.\tplan:t3=#be~10";
        let (g, cache, ids) = line_with(&shuffle(4), |i| match i { 1 => W, 2 => B, 3 => B2, _ => "" });
        let f = |k: usize| super::fresh_pos_text(&g, &cache, ids[k]);
        assert_eq!(f(1), "White should castle soon.");
        assert_eq!(f(2), "Black wants to play c5.");
        assert_eq!(f(3), "Black should play e5.");
        assert_eq!(super::split_keyed(W).0, "White should castle soon.");
    }

    #[test]
    fn a_plan_said_twice_waits_twice_as_long() {
        const CASTLE: &str = "White should castle soon.\tplan:t1=#wc";
        let moves = shuffle(40);
        let (g, cache, ids) = line_with(&moves, |_| CASTLE);
        let shown: Vec<usize> = (0..=40).filter(|&k| !super::fresh_pos_text(&g, &cache, ids[k]).is_empty()).collect();
        // shown at the start and again 15 plies later; the third time would need 29 more plies
        assert_eq!(shown, vec![0, 15]);
    }

    #[test]
    fn a_plan_carried_out_is_said_once_on_the_move_that_does_it() {
        const PLAN: &str = "White wants to play d4.\tplan:d4=./w:Pd4";
        let (g, cache, ids) = line_with(&["g1f3", "g8f6", "e2e3", "e7e6", "d2d4", "b8c6"], |i| if (1..=4).contains(&i) { PLAN } else { "" });
        let f = |k: usize| super::fresh_pos_text(&g, &cache, ids[k]);
        assert_eq!(f(1), "White wants to play d4.");
        assert_eq!(f(4), "");
        assert_eq!(f(5), "3.d4 carries out the plan White has had since 1.Nf3.");
        assert_eq!(f(6), "");
    }

    #[test]
    fn a_plan_the_opponent_blocks_is_stopped() {
        const PLAN: &str = "White wants to play d4.\tplan:d4=./w:Pd4";
        let (g, cache, ids) = line_with(&["g1f3", "d7d5", "g2g3", "d5d4", "f1g2"], |i| if (1..=3).contains(&i) { PLAN } else { "" });
        let f = |k: usize| super::fresh_pos_text(&g, &cache, ids[k]);
        assert_eq!(f(4), "2...d4 stops the plan White has had since 1.Nf3.");
        assert_eq!(f(5), "");
        // the goal is a capture: the pawn moves away, which also ends the plan
        const TARGET: &str = "White should pile up on the pawn on e5.\tplan:e5=p/w:xe5";
        let (g, cache, ids) = line_with(&["d2d4", "e7e5", "b1c3", "b8c6", "g1f3", "e5e4"], |i| (2..=5).contains(&i).then_some(TARGET).unwrap_or(""));
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[6]), "3...e4 stops the plan White has had since 1...e5.");
    }

    #[test]
    fn a_plan_closed_right_after_it_was_said_says_nothing() {
        // 2.d4 "wants d5", and 2...d5 stops it at once, so it never played a part in the game
        const PLAN: &str = "White wants to play d5.\tplan:d5=./w:Pd5";
        let (g, cache, ids) = line_with(&["e2e4", "e7e6", "d2d4", "d7d5"], |i| if i == 3 { PLAN } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[4]), "");
        // carried out on the side's next move, when it had only just been mentioned
        const D4: &str = "White wants to play d4.\tplan:d4=./w:Pd4";
        let (g, cache, ids) = line_with(&["g1f3", "g8f6", "d2d4"], |i| if i == 2 { D4 } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[3]), "");
    }

    #[test]
    fn one_move_that_carries_out_two_plans_of_a_side_is_said_once() {
        // castling was the goal of two plans; the sentence names the older one
        const A: &str = "White should castle.\tplan:castle=./w:Kg1|Kc1";
        const B: &str = "White should get the king to safety.\tplan:safety=./w:Kg1";
        let (g, cache, ids) = line_with(&["e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "e1g1"], |i| match i { 1 => A, 3 => B, _ => "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[7]), "4.O-O carries out the plan White has had since 1.e4.");
    }

    #[test]
    fn a_dropped_plan_or_a_goal_already_reached_says_nothing() {
        // rsengine stops sending the plan, so d4 much later is not connected with it
        const PLAN: &str = "White wants to play d4.\tplan:d4=./w:Pd4";
        let shuffle = ["g1f3", "g8f6", "f3g1", "f6g8", "g1f3", "g8f6", "f3g1", "f6g8", "g1f3", "g8f6", "f3g1", "f6g8", "g1f3", "g8f6", "d2d4"];
        let (g, cache, ids) = line_with(&shuffle, |i| if i == 1 { PLAN } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[15]), "");
        // the plan stays in the facts all the way, hidden by the repeat rule, so it is still being followed
        let (g, cache, ids) = line_with(&shuffle, |i| if (1..15).contains(&i) { PLAN } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[15]), "8.d4 carries out the plan White has had since 1.Nf3.");
        // missing from the facts for 12 plies (PLAN_DROP_PLIES) is still the same plan
        let (g, cache, ids) = line_with(&shuffle, |i| if i == 1 || i == 3 { PLAN } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[15]), "8.d4 carries out the plan White has had since 1.Nf3.");
        // a goal that is already reached when the plan is mentioned is not followed
        const DONE: &str = "White wants to keep the rook on the e-file.\tplan:t1=/w:Re";
        let (g, cache, ids) = line_with(&["e2e4", "e7e5"], |i| if i == 1 { DONE } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[2]), "");
        // an older rsengine without goals: nothing to follow
        let (g, cache, ids) = line_with(&["g1f3", "g8f6", "d2d4"], |i| if i == 1 { "White wants to play d4.\tplan:d4=." } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[3]), "");
    }

    #[test]
    fn level_again_after_a_one_ply_imbalance_says_nothing() {
        // 1.e4 d5 2.exd5 Qxd5 is the recapture of an exchange
        const LEVEL: &str = "Material is level again.\tevent:level";
        let (g, cache, ids) = line_with(&["e2e4", "d7d5", "e4d5", "d8d5"], |i| if i == 4 { LEVEL } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[4]), "");
        // winning back a gambit pawn later is news
        let (g, cache, ids) = line_with(&["d2d4", "d7d5", "c2c4", "d5c4", "e2e3", "b7b5", "a2a4", "c7c6", "a4b5", "c6b5", "f1e2", "g8f6", "e2c4"],
            |i| if i == 13 { LEVEL } else { "" });
        assert_eq!(super::fresh_pos_text(&g, &cache, ids[13]), "Material is level again.");
    }

    /// Counts how often the sentences about plans appear in real games. Reads RSBASE_PLAN_CORPUS, a file with one
    /// JSON object per line: {"moves": [uci...], "texts": [rsengine's describe answer with keys for each position,
    /// from the start]}. engine/tools/describe_corpus.py writes it by asking rsengine in the same way as the app
    /// (score, prev, keys, PV).
    #[test]
    #[ignore]
    fn plan_events_over_a_corpus() {
        let Ok(path) = std::env::var("RSBASE_PLAN_CORPUS") else { return };
        let mut stats = std::collections::BTreeMap::<&str, usize>::new();
        let mut age: Vec<usize> = vec![];
        for line in std::fs::read_to_string(path).unwrap().lines() {
            let v: serde_json::Value = serde_json::from_str(line).unwrap();
            let moves: Vec<&str> = v["moves"].as_array().unwrap().iter().map(|x| x.as_str().unwrap()).collect();
            let texts: Vec<String> = v["texts"].as_array().unwrap().iter().map(|x| x.as_str().unwrap().trim_start_matches("description ").to_string()).collect();
            let mut g = crate::chess::game::Game::new(crate::chess::position::START_FEN, false).unwrap();
            let mut ids = vec![g.current];
            for u in &moves { let n = g.play_uci(u, g.current).unwrap(); g.current = n; ids.push(n); }
            let mut cache = std::collections::HashMap::new();
            for (i, &n) in ids.iter().enumerate() {
                let Some(t) = texts.get(i) else { break };
                let (pos_text, pos_facts) = super::split_keyed(t);
                *stats.entry("plan facts sent").or_default() += pos_facts.iter().filter(|(_, k)| k.starts_with("plan:")).count();
                cache.insert(n, super::Cm { sac: false, forms: vec![], key: String::new(), move_text: String::new(), pos_text, pos_facts });
            }
            for (i, &n) in ids.iter().enumerate().skip(1) {
                *stats.entry("plies").or_default() += 1;
                let text = super::fresh_pos_text(&g, &cache, n);
                if text.contains("(the plan since") { *stats.entry("plan callback").or_default() += 1; if std::env::var("RSBASE_DUMP").is_ok() { eprintln!("CALLBACK\t{i}\t{text}"); } }
                for s in super::sentences(&text) {
                    let kind = if s.contains(" carries out the plan ") { "carried out" } else if s.contains(" stops the plan ") { "stopped" } else { continue };
                    *stats.entry(kind).or_default() += 1;
                    // how long ago the plan started: the move after "since"
                    let since = s.rsplit("since ").next().unwrap_or("").trim_end_matches('.');
                    if let Some(k) = ids.iter().position(|&x| super::move_label(&g, x).as_deref() == Some(since)) { age.push(i - k); }
                    println!("{:>3} {}", i, s);
                }
            }
        }
        age.sort();
        println!("{stats:?}");
        if !age.is_empty() { println!("plies between the plan and its event: median {}, max {}", age[age.len() / 2], age[age.len() - 1]); }
    }

    /// The form in which a sentence with keys was shown: the whole sentence, or for a plan one of its ideas alone
    fn shown_form<'a>(text: &str, s: &'a str) -> Option<&'a str> {
        s.split(['\u{1f}', '\u{1d}']).find(|f| text.contains(f.trim_end_matches('.')))
    }

    /// Finds plans that come and go: for each plan sentence that was shown, whether one of its ideas ("finish
    /// developing the pieces", "prepare the d4-d5 break") had been shown for the same side within the last
    /// REPEAT_PLIES plies under another key. A plan with two ideas has a key of its own, so "White should finish
    /// developing" and, two moves later, "White wants to finish developing and castle soon" are different keys. For
    /// English texts only.
    #[test]
    #[ignore]
    fn plan_ideas_over_a_corpus() {
        let Ok(path) = std::env::var("RSBASE_PLAN_CORPUS") else { return };
        let (mut shown, mut some_old, mut all_old, mut plies) = (0usize, 0usize, 0usize, 0usize);
        let mut by_idea = std::collections::BTreeMap::<String, (usize, usize)>::new();
        for line in std::fs::read_to_string(path).unwrap().lines() {
            let v: serde_json::Value = serde_json::from_str(line).unwrap();
            let moves: Vec<&str> = v["moves"].as_array().unwrap().iter().map(|x| x.as_str().unwrap()).collect();
            let texts: Vec<String> = v["texts"].as_array().unwrap().iter().map(|x| x.as_str().unwrap().trim_start_matches("description ").to_string()).collect();
            let move_texts: Vec<String> = v["move_texts"].as_array().map(|a| a.iter().map(|x| x.as_str().unwrap_or("").trim_start_matches(super::EXPLAIN_PREFIX).to_string()).collect()).unwrap_or_default();
            let mut g = crate::chess::game::Game::new(crate::chess::position::START_FEN, false).unwrap();
            let mut ids = vec![g.current];
            for u in &moves { let n = g.play_uci(u, g.current).unwrap(); g.current = n; ids.push(n); }
            let mut cache = std::collections::HashMap::new();
            for (i, &n) in ids.iter().enumerate() {
                let Some(t) = texts.get(i) else { break };
                let (pos_text, pos_facts) = super::split_keyed(t);
                let raw = if i > 0 { move_texts.get(i - 1).cloned().unwrap_or_default() } else { String::new() };
                let (move_text, forms) = super::split_forms(&raw);
                cache.insert(n, super::Cm { sac: false, forms, key: String::new(), move_text, pos_text, pos_facts });
            }
            let mut last: std::collections::HashMap<String, usize> = std::collections::HashMap::new();
            for (ply, &n) in ids.iter().enumerate().skip(1) {
                let Some(c) = cache.get(&n) else { break };
                plies += 1;
                let text = super::fresh_pos_text(&g, &cache, n);
                for (s, k) in &c.pos_facts {
                    if !k.starts_with("plan:") { continue; }
                    let Some(s) = shown_form(&text, s) else { continue };
                    let Some((side, rest)) = s.split_once(' ') else { continue };
                    let rest = rest.trim_end_matches('.');
                    let body = ["should ", "wants to ", "aims to ", "sides should ", "sides want to "].iter()
                        .find_map(|v| rest.strip_prefix(v)).unwrap_or(rest);
                    let ideas: Vec<String> = body.split(" and ").map(|x| format!("{side}: {}", x.trim())).collect();
                    shown += 1;
                    let old = ideas.iter().filter(|x| last.get(*x).is_some_and(|&p| ply - p <= super::REPEAT_PLIES)).count();
                    if old > 0 { some_old += 1; }
                    if old == ideas.len() { all_old += 1; }
                    if old > 0 { println!("{ply:>3} {s}"); }
                    for x in &ideas {
                        let generic: String = x.split(' ').map(|w| if w.len() >= 2 && w.as_bytes()[0].is_ascii_lowercase() && w.as_bytes()[1].is_ascii_digit() { "SQ" } else { w }).collect::<Vec<_>>().join(" ");
                        let e = by_idea.entry(generic).or_default();
                        e.0 += 1;
                        if last.get(x).is_some_and(|&p| ply - p <= super::REPEAT_PLIES) { e.1 += 1; }
                        last.insert(x.clone(), ply);
                    }
                }
            }
        }
        println!("plies {plies}, plan sentences shown {shown}, with an idea shown in the last {} plies {some_old}, all ideas {all_old}", super::REPEAT_PLIES);
        for (k, (n, r)) in by_idea.iter().filter(|(_, (n, _))| *n >= 3) { println!("{n:>4} {r:>4}  {k}"); }
    }

    /// Counts how often each kind of sentence about the position is shown in real games. A sentence that appears on
    /// more than a fifth of the plies says nothing. Reads the same file as plan_events_over_a_corpus. The kind is the
    /// key up to its first ':' or '=', so "tactic:c5" and "tactic:e4" are of one kind. Prints for each kind on what
    /// share of the plies rsengine sent it and the box showed it, and a few examples.
    #[test]
    #[ignore]
    fn sentence_rates_over_a_corpus() {
        let Ok(path) = std::env::var("RSBASE_PLAN_CORPUS") else { return };
        let kind_of = |k: &str| k.split([':', '=']).next().unwrap_or("").to_string();
        let mut sent = std::collections::BTreeMap::<String, usize>::new();
        let mut shown = std::collections::BTreeMap::<String, usize>::new();
        let mut examples = std::collections::BTreeMap::<String, Vec<String>>::new();
        let (mut plies, mut empty) = (0usize, 0usize);
        for line in std::fs::read_to_string(path).unwrap().lines() {
            let v: serde_json::Value = serde_json::from_str(line).unwrap();
            let moves: Vec<&str> = v["moves"].as_array().unwrap().iter().map(|x| x.as_str().unwrap()).collect();
            let texts: Vec<String> = v["texts"].as_array().unwrap().iter().map(|x| x.as_str().unwrap().trim_start_matches("description ").to_string()).collect();
            // the move texts, if the file has them, because the box leaves out a tactic that the move text already
            // names
            let move_texts: Vec<String> = v["move_texts"].as_array().map(|a| a.iter().map(|x| x.as_str().unwrap_or("").trim_start_matches(super::EXPLAIN_PREFIX).to_string()).collect()).unwrap_or_default();
            let mut g = crate::chess::game::Game::new(crate::chess::position::START_FEN, false).unwrap();
            let mut ids = vec![g.current];
            for u in &moves { let n = g.play_uci(u, g.current).unwrap(); g.current = n; ids.push(n); }
            let mut cache = std::collections::HashMap::new();
            for (i, &n) in ids.iter().enumerate() {
                let Some(t) = texts.get(i) else { break };
                let (pos_text, pos_facts) = super::split_keyed(t);
                let raw = if i > 0 { move_texts.get(i - 1).cloned().unwrap_or_default() } else { String::new() };
                let (move_text, forms) = super::split_forms(&raw);
                cache.insert(n, super::Cm { sac: false, forms, key: String::new(), move_text, pos_text, pos_facts });
            }
            for &n in ids.iter().skip(1) {
                let Some(c) = cache.get(&n) else { break };
                plies += 1;
                let text = super::fresh_pos_text(&g, &cache, n);
                if text.is_empty() { empty += 1; }
                if std::env::var("RSBASE_DUMP").is_ok() { eprintln!("BOX\t{}\t{text}", c.move_text); }
                let mut seen_sent = vec![];
                let mut seen_shown = vec![];
                for (s, k) in &c.pos_facts {
                    let kind = kind_of(k);
                    if !seen_sent.contains(&kind) { *sent.entry(kind.clone()).or_default() += 1; seen_sent.push(kind.clone()); }
                    if shown_form(&text, s).is_some() && !seen_shown.contains(&kind) {
                        *shown.entry(kind.clone()).or_default() += 1;
                        let ex = examples.entry(kind.clone()).or_default();
                        if ex.len() < 3 { ex.push(shown_form(&text, s).unwrap_or_default().to_string()); }
                        if std::env::var("RSBASE_DUMP").is_ok() { eprintln!("SHOWN\t{kind}\t{}", shown_form(&text, s).unwrap_or_default()); }
                        seen_shown.push(kind);
                    }
                }
            }
        }
        println!("plies {plies}, empty box {empty} ({:.1}%)", 100.0 * empty as f64 / plies.max(1) as f64);
        let mut rows: Vec<_> = sent.iter().collect();
        rows.sort_by_key(|(k, n)| (std::cmp::Reverse(shown.get(*k).copied().unwrap_or(0)), std::cmp::Reverse(**n)));
        for (k, n) in rows {
            let s = shown.get(k).copied().unwrap_or(0);
            println!("{:<24} sent {:>5.1}%  shown {:>5.1}%{}", k, 100.0 * *n as f64 / plies as f64, 100.0 * s as f64 / plies as f64,
                if 5 * s > plies { "  OVER 20%" } else { "" });
            for e in examples.get(k).into_iter().flatten() { println!("    {e}"); }
        }
    }

    /// Counts how often a move text starts like one of the last FORM_PLIES move texts shown, with rsengine's own
    /// wording and with the wording that the box picks. Reads RSBASE_PLAN_CORPUS like the tests above.
    /// `RSBASE_PLAN_CORPUS=<file> cargo test --release move_text_openings_over_a_corpus -- --ignored --nocapture`
    #[test]
    #[ignore]
    fn move_text_openings_over_a_corpus() {
        let Ok(path) = std::env::var("RSBASE_PLAN_CORPUS") else { return };
        // "6.exd4 recaptures the pawn ..." -> "recaptures the"
        let opening = |t: &str| t.split_whitespace().skip(1).take(2).collect::<Vec<_>>().join(" ");
        let (mut texts_n, mut with_forms, mut rep_first, mut rep_shown) = (0usize, 0usize, 0usize, 0usize);
        let mut top_first = std::collections::BTreeMap::<String, usize>::new();
        let mut top_shown = std::collections::BTreeMap::<String, usize>::new();
        for line in std::fs::read_to_string(path).unwrap().lines() {
            let v: serde_json::Value = serde_json::from_str(line).unwrap();
            let moves: Vec<&str> = v["moves"].as_array().unwrap().iter().map(|x| x.as_str().unwrap()).collect();
            let move_texts: Vec<String> = v["move_texts"].as_array().map(|a| a.iter().map(|x| x.as_str().unwrap_or("").trim_start_matches(super::EXPLAIN_PREFIX).to_string()).collect()).unwrap_or_default();
            let mut g = crate::chess::game::Game::new(crate::chess::position::START_FEN, false).unwrap();
            let mut ids = vec![g.current];
            for u in &moves { let n = g.play_uci(u, g.current).unwrap(); g.current = n; ids.push(n); }
            let mut cache = std::collections::HashMap::new();
            for (i, raw) in move_texts.iter().enumerate() {
                let (move_text, forms) = super::split_forms(raw);
                cache.insert(ids[i + 1], super::Cm { sac: false, forms, key: String::new(), move_text, pos_text: String::new(), pos_facts: vec![] });
            }
            let (mut first_hist, mut shown_hist): (Vec<String>, Vec<String>) = (vec![], vec![]);
            for &n in ids.iter().skip(1) {
                let Some(c) = cache.get(&n) else { break };
                if c.move_text.is_empty() { first_hist.push(String::new()); shown_hist.push(String::new()); continue; }
                texts_n += 1;
                if !c.forms.is_empty() { with_forms += 1; }
                let shown = super::shown_move_text(&g, &cache, n);
                let (o1, o2) = (opening(&c.move_text), opening(&shown));
                let back = |h: &Vec<String>, o: &str| h.iter().rev().take(super::FORM_PLIES).any(|x| x == o);
                if back(&first_hist, &o1) { rep_first += 1; }
                if back(&shown_hist, &o2) { rep_shown += 1; }
                *top_first.entry(o1.clone()).or_default() += 1;
                *top_shown.entry(o2.clone()).or_default() += 1;
                if std::env::var("RSBASE_DUMP").is_ok() && o1 != o2 { eprintln!("FORM\t{}\t{shown}", c.move_text); }
                if std::env::var("RSBASE_DUMP").is_ok() { eprintln!("MT\t{}\t{shown}", if back(&shown_hist, &o2) { "R" } else { "-" }); }
                first_hist.push(o1);
                shown_hist.push(o2);
            }
        }
        println!("move texts {texts_n}, with other wordings {with_forms}");
        println!("opening repeats one of the last {} plies: rsengine's wording {rep_first}, the box's {rep_shown}", super::FORM_PLIES);
        for (name, top) in [("rsengine", &top_first), ("box", &top_shown)] {
            let mut v: Vec<_> = top.iter().collect();
            v.sort_by_key(|(_, n)| std::cmp::Reverse(**n));
            println!("{name}: {}", v.iter().take(12).map(|(k, n)| format!("{k} {n}")).collect::<Vec<_>>().join(", "));
        }
    }

    #[test]
    fn move_text_forms_are_read_and_asked_for() {
        let (t, f) = super::split_forms("6.exd4 recaptures the pawn on d4.\u{1d}6.exd4 takes back the pawn on d4.\t1.5acfbf44.0 1.5acfbf44.1");
        assert_eq!(t, "6.exd4 recaptures the pawn on d4.");
        assert_eq!(f.len(), 2);
        assert_eq!(f[1], ("1.5acfbf44.1".to_string(), "6.exd4 takes back the pawn on d4.".to_string()));
        // a single wording ("-"), a plain answer from an older rsengine, and a number of frames that does not match
        // all give no forms
        assert_eq!(super::split_forms("1.e4 takes space in the center.\t-"), ("1.e4 takes space in the center.".to_string(), vec![]));
        assert_eq!(super::split_forms("-"), (String::new(), vec![]));
        assert_eq!(super::split_forms("1.e4 takes space."), ("1.e4 takes space.".to_string(), vec![]));
        assert!(super::split_forms("a\u{1d}b\tx").1.is_empty());
        // "forms 1" goes right after the played move, where an older rsengine ignores it
        assert_eq!(super::with_forms("explain fen F w - - 0 1 played e2e4 before cp 20"), "explain fen F w - - 0 1 played e2e4 forms 1 before cp 20");
        assert_eq!(super::with_forms("explain fen F w - - 0 1 played e2e4"), "explain fen F w - - 0 1 played e2e4 forms 1");
    }

    #[test]
    fn two_recaptures_close_together_take_different_wordings() {
        use crate::chess::game::Game;
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let mut ids = vec![];
        for u in ["e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6", "b5c6", "d7c6", "d2d4", "e5d4", "f3d4"] {
            let n = g.play_uci(u, g.current).unwrap(); g.current = n; ids.push(n);
        }
        let mut cache = std::collections::HashMap::new();
        let rec = |mv: &str, what: &str| super::Cm {
            move_text: format!("{mv} recaptures the {what}."),
            forms: vec![("1.aa.0".into(), format!("{mv} recaptures the {what}.")), ("1.aa.1".into(), format!("{mv} takes back the {what}."))],
            ..Default::default()
        };
        cache.insert(ids[7], rec("4...dxc6", "bishop on c6"));
        cache.insert(ids[10], rec("6.Nxd4", "pawn on d4"));
        assert_eq!(super::shown_move_text(&g, &cache, ids[7]), "4...dxc6 recaptures the bishop on c6.");
        assert_eq!(super::shown_move_text(&g, &cache, ids[10]), "6.Nxd4 takes back the pawn on d4.");
        // two parts: the wording of the first clause was used two plies ago, that of the sentence about the engine
        // was not
        cache.insert(ids[9], super::Cm {
            move_text: "5...exd4 takes the pawn on d4. The engine agrees.".into(),
            forms: vec![
                ("3.bb.0+a.cc.1".into(), "5...exd4 takes the pawn on d4. The engine agrees.".into()),
                ("3.bb.1+a.cc.1".into(), "5...exd4 captures the pawn on d4. The engine agrees.".into()),
                ("3.bb.0+a.cc.2".into(), "5...exd4 takes the pawn on d4. The engine plays the same move.".into()),
            ],
            ..Default::default()
        });
        cache.insert(ids[6], super::Cm { move_text: "4.Bxc6 takes the knight.".into(), forms: vec![("3.bb.0".into(), "4.Bxc6 takes the knight.".into()), ("3.bb.1".into(), "4.Bxc6 captures the knight.".into())], ..Default::default() });
        assert_eq!(super::shown_move_text(&g, &cache, ids[6]), "4.Bxc6 takes the knight.");
        assert_eq!(super::shown_move_text(&g, &cache, ids[9]), "5...exd4 captures the pawn on d4. The engine agrees.");
        // "The engine agrees" appears on 5.d4 and is left out on 6.Nxd4 two plies later, whatever its wording
        let agree = |mv: &str, said: &str| super::Cm {
            move_text: format!("{mv} {said} The engine agrees."),
            forms: vec![
                ("9.dd.0+a.ee.1".into(), format!("{mv} {said} The engine agrees.")),
                ("9.dd.0+a.ee.2".into(), format!("{mv} {said} The engine plays the same move.")),
                ("9.dd.0+a.-".into(), format!("{mv} {said}")),
            ],
            ..Default::default()
        };
        let mut c3 = std::collections::HashMap::new();
        c3.insert(ids[8], agree("5.d4", "opens the center."));
        c3.insert(ids[10], agree("6.Nxd4", "centralizes the knight."));
        assert_eq!(super::shown_move_text(&g, &c3, ids[8]), "5.d4 opens the center. The engine agrees.");
        assert_eq!(super::shown_move_text(&g, &c3, ids[10]), "6.Nxd4 centralizes the knight.");
        // a node without several wordings shows its text
        cache.insert(ids[8], super::Cm { move_text: "5.d4 opens the center.".into(), ..Default::default() });
        assert_eq!(super::shown_move_text(&g, &cache, ids[8]), "5.d4 opens the center.");
        // far enough apart, rsengine's own wording is used again
        let mut g2 = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let mut ids2 = vec![];
        let shuffle = ["f3g1", "g8f6", "g1f3", "f6g8"];
        for u in ["e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6", "b5c6", "d7c6"].into_iter().chain(shuffle.iter().cycle().take(12).copied()) {
            let n = g2.play_uci(u, g2.current).unwrap(); g2.current = n; ids2.push(n);
        }
        let mut c2 = std::collections::HashMap::new();
        c2.insert(ids2[7], rec("4...dxc6", "bishop on c6"));
        c2.insert(ids2[19], rec("10...Ng8", "knight on g8"));
        assert_eq!(super::shown_move_text(&g2, &c2, ids2[19]), "10...Ng8 recaptures the knight on g8.");
    }

    #[test]
    fn describe_sends_the_position_before_the_move() {
        use crate::chess::game::Game;
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let start = g.current;
        let n = g.play_uci("e2e4", g.current).unwrap();
        let eng = std::collections::HashMap::new();
        assert!(!super::describe_cmd(&g, &eng, start).contains(" prev "));
        let c = super::describe_cmd(&g, &eng, n);
        assert!(c.ends_with(&format!(" prev {}", crate::chess::position::START_FEN)), "{c}");
        assert!(super::with_keys(&c).ends_with(" keys 1"), "{c}");
    }

    use super::*;

    #[test]
    fn the_verdict_line_comes_first_and_alone() {
        assert_eq!(position_text("Material is level. White wants to play d4.", Some("Equal (+0.20).")), "Equal (+0.20). Material is level. White wants to play d4.");
        assert_eq!(position_text("", Some("White is winning (+3.00).")), "White is winning (+3.00).");
        assert_eq!(position_text("Material is level. ", None), "Material is level.");
        assert_eq!(position_text("", None), "");
    }

    #[test]
    fn verdict_answers_follow_the_score() {
        let g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let n = g.current;
        let mut c = Commentary::default();
        // an answer that nobody asked for is not for the comments
        assert!(!c.on_answer(1, VERDICT_PREFIX, Some("0 Equal (+0.20).".into())));
        c.verdict_pending = Some((n, "cp 20".into(), 1));
        assert!(c.on_answer(1, VERDICT_PREFIX, Some("0 Equal (+0.20).".into())));
        assert_eq!(c.verdict_text(n), Some("Equal (+0.20)."));
        assert_eq!(c.verdicts[&n].band, 0);
        // the next question for the same node carries the band that is shown, which rsengine uses for its hysteresis
        assert_eq!(verdict_cmd("8/8/8/8/8/8/8/K1k5 w - - 0 1", "cp 45", Some(c.verdicts[&n].band)), "verdict fen 8/8/8/8/8/8/8/K1k5 w - - 0 1 cp 45 prev 0");
        assert_eq!(verdict_cmd("8/8/8/8/8/8/8/K1k5 w - - 0 1", "mate -3", None), "verdict fen 8/8/8/8/8/8/8/K1k5 w - - 0 1 mate -3");
        // an engine without the command: no verdict, and nothing else breaks
        c.verdict_pending = Some((n, "cp 30".into(), 1));
        assert!(c.on_answer(1, VERDICT_PREFIX, None));
        assert_eq!(c.verdicts[&n].score, "cp 30");
        assert_eq!(c.verdict_text(n), Some(""));
        assert_eq!(position_text("Material is level.", c.verdict_text(n)), "Material is level.");
    }

    #[test]
    fn the_verdict_line_of_a_deleted_move_does_not_end_the_app() {
        // the box keeps the text of the last move for a moment after that move was deleted
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let n = g.play_uci("e2e4", g.root).unwrap();
        let mut c = Commentary::default();
        c.verdicts.insert(n, Verdict { score: String::new(), band: 0, text: "Equal.".into(), change: String::new() });
        g.delete_from(n);
        let _ = verdict_line(&g, &c, n, &|_| false, &|_| None);
    }

    #[test]
    fn the_verdict_line_is_said_when_something_happens() {
        let mut g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let mut ids = vec![g.current];
        // pawn moves only, so that no position repeats (a threefold repetition would end the game)
        for u in ["a2a3", "a7a6", "b2b3", "b7b6", "c2c3", "c7c6", "d2d3", "d7d6", "e2e3", "e7e6", "f2f3", "f7f6", "g2g3", "g7g6", "h2h3", "h7h6", "a3a4", "a6a5", "b3b4", "b6b5"] {
            let n = g.play_uci(u, g.current).unwrap();
            g.current = n;
            ids.push(n);
        }
        let mut c = Commentary::default();
        // every node has a verdict: band 0 up to ply 5, band 1 from ply 6 on
        for (i, &n) in ids.iter().enumerate() {
            let band = if i >= 6 { 1 } else { 0 };
            c.verdicts.insert(n, Verdict { score: String::new(), band, text: format!("v{i}."), change: format!("v{}->v{i}.", i.saturating_sub(1)) });
        }
        let book = |x: NodeId| x == ids[1] || x == ids[2];
        let lab = |x: NodeId| if x == ids[10] { Some("Inaccuracy") } else { None };
        let v = |k: usize| verdict_line(&g, &c, ids[k], &book, &lab).map(str::to_string);
        assert_eq!(v(0).as_deref(), Some("v0."));          // at the start
        assert_eq!(v(1), None);                             // a book move, and nothing has changed
        assert_eq!(v(2), None);
        assert_eq!(v(3).as_deref(), Some("v3."));          // the first move out of the book
        assert_eq!(v(4), None);
        assert_eq!(v(5), None);
        assert_eq!(v(6).as_deref(), Some("v6."));          // the band has changed
        for k in 7..10 { assert_eq!(v(k), None, "ply {k}"); }
        assert_eq!(v(10).as_deref(), Some("v9->v10."));    // ?!, so before -> after
        for k in 11..=18 { assert_eq!(v(k), None, "ply {k}"); }
        assert_eq!(v(19).as_deref(), Some("v19."));        // after eight quiet plies (11-18)
        // a node without an answer shows nothing
        c.verdicts.get_mut(&ids[20]).unwrap().text.clear();
        assert_eq!(verdict_line(&g, &c, ids[20], &book, &lab), None);
    }

    #[test]
    fn a_verdict_answer_with_from_carries_the_change() {
        let g = Game::new(crate::chess::position::START_FEN, false).unwrap();
        let n = g.current;
        let mut c = Commentary::default();
        c.verdict_pending = Some((n, "cp 93|0|cp 44".into(), 1));
        assert!(c.on_answer(1, VERDICT_PREFIX, Some("1 White is slightly better (+0.93).\u{1e}White is slightly better (+0.44 → +0.93).".into())));
        assert_eq!(c.verdicts[&n].text, "White is slightly better (+0.93).");
        assert_eq!(c.verdicts[&n].change, "White is slightly better (+0.44 → +0.93).");
        assert_eq!(c.verdicts[&n].band, 1);
    }

    #[test]
    fn labels_follow_rsengines_wdl() {
        // E = W + D/2 per mille, from White's point of view: 0.55 to 0.40 costs White 15 points and gains Black 15
        let (b, a) = ([300, 500, 200], [150, 500, 350]);
        assert!((move_loss_wdl(b, a, Side::W) - 0.15).abs() < 1e-9);
        assert!((move_loss_wdl(b, a, Side::B) + 0.15).abs() < 1e-9);
        assert_eq!(classify(move_loss_wdl(b, a, Side::W), false, false, false).1, "Mistake");
    }

    #[test]
    fn lines_two_and_three_go_with_the_move_text() {
        let more = vec![(Ev::cp(-29), vec!["d8c8".to_string(), "c3e4".to_string()]), (Ev::cp(-31), vec!["d8b8".to_string()])];
        // Black is to move, so the scores are sent from Black's point of view, like before and after
        assert_eq!(more_lines_arg(&more, Side::B), " line2 d8c8 c3e4 score2 cp 29 line3 d8b8 score3 cp 31");
        assert_eq!(more_lines_arg(&[], Side::W), "");
    }

    #[test]
    fn one_of_several_equal_moves_is_not_an_inaccuracy() {
        let e = NodeEngine { ev: Ev::cp(40), pv: vec!["d7d5".into()], depth: 20, wdl: None,
                             more: vec![(Ev::cp(30), vec!["c7c5".into()]), (Ev::cp(-20), vec!["e7e6".into()])] };
        assert!(near_best(Some(&e), "c7c5"));
        assert!(!near_best(Some(&e), "e7e6"));
        assert!(!near_best(Some(&e), "a7a6"));
        assert!(!near_best(None, "c7c5"));
    }

    #[test]
    fn labels() {
        assert_eq!(classify(0.25, false, false, false).1, "Blunder");
        assert_eq!(classify(0.12, false, false, false).1, "Mistake");
        assert_eq!(classify(0.06, false, false, false).1, "Inaccuracy");
        assert_eq!(classify(0.03, false, false, false).1, "Good");
        assert_eq!(classify(0.01, false, false, false).1, "Excellent");
        assert_eq!(classify(0.5, true, true, false).1, "Brilliant");
        assert_eq!(score_arg(Some(Ev::cp(35)), Side::B).as_deref(), Some("cp -35"));
        assert_eq!(score_arg(Some(Ev { cp: None, mate: Some(0) }), Side::W), None);
    }

    #[test]
    fn a_sacrifice_is_brilliant_in_every_language() {
        for (text, sac) in [("Der Läufer wird geopfert.\t-\tsacrifice", true), ("a\u{1d}b\tx y\tsacrifice", true), ("a\u{1d}b\tx y", false)] {
            let pd = super::Pending { node: 1, key: String::new(), ids: [1, 2], move_text: None, pos_text: Some(None) };
            let mut c = super::Commentary { pending: Some(pd), ..Default::default() };
            assert!(c.on_answer(1, super::EXPLAIN_PREFIX, Some(text.into())));
            let cm = &c.cache[&1];
            assert!(cm.sac == sac && !cm.move_text.contains('\t') && cm.forms.len() == if text.contains('x') { 2 } else { 0 }, "{cm:?}");
        }
    }

    #[test]
    fn undo_drops_what_is_known_about_the_moves_taken_back() {
        let mut c = super::Commentary::default();
        for n in 0..4 { c.engine.insert(n, super::NodeEngine { ev: Ev::cp(n as i32), pv: vec![], depth: 1, wdl: None, more: vec![] }); c.cache.insert(n, super::Cm::default()); }
        c.shown = Some((3, std::time::Instant::now()));
        c.forget_from(3);
        assert_eq!((c.engine.len(), c.cache.len(), c.engine.contains_key(&3), c.shown.is_none()), (3, 3, false, true));
    }

    #[test]
    fn explain_cmd_sends_the_score_before_the_last_move() {
        let mut g = Game::new("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", false).unwrap();
        let a = g.play_uci("e2e4", g.root).unwrap();
        let b = g.play_uci("e7e5", a).unwrap();
        let c = g.play_uci("g1f3", b).unwrap();
        // 30 for White is -30 for Black, the mover
        let cmd = explain_cmd(&g, b, c, None, None, Some(Ev::cp(40)), Some(Ev::cp(35)), Some(Ev::cp(30)));
        assert!(cmd.contains(" prev e7e5 prevscore cp 30 "), "{cmd}");
        let cmd = explain_cmd(&g, a, b, None, None, Some(Ev::cp(40)), Some(Ev::cp(35)), Some(Ev::cp(30)));
        assert!(cmd.contains(" prev e2e4 prevscore cp -30 "), "{cmd}");
        let cmd = explain_cmd(&g, g.root, a, None, None, None, None, Some(Ev::cp(30)));
        assert!(!cmd.contains("prev"), "{cmd}");
        // the engine wanted 1.d4, so at White's next turn this is the move for "was"
        let mut eng = HashMap::new();
        let e = |m: &str| NodeEngine { ev: Ev::cp(20), pv: vec![m.to_string()], depth: 12, wdl: None, more: vec![] };
        eng.insert(g.root, e("d2d4"));
        assert_eq!(was_arg(&g, &eng, b), " was d2d4");
        eng.insert(g.root, e("e2e4"));
        assert_eq!(was_arg(&g, &eng, b), "");
        assert_eq!(was_arg(&g, &eng, a), "");
    }
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The line about the Lichess tablebase in the comment box. If it is switched on in the settings, positions with up
//! to 7 pieces show the exact result and the best moves. The answers for 500 positions are kept, and only one request
//! runs at a time.

use std::collections::{HashMap, VecDeque};

use super::RsApp;
use crate::chess::game::NodeId;
use crate::chess::position::Color as Side;
use crate::i18n::{local_san, t, tv};
use crate::online;

#[derive(Default)]
pub struct TbNote {
    cache: HashMap<String, Option<serde_json::Value>>,
    order: VecDeque<String>,
    job: Option<(String, online::Job)>,
}

/// The sentence for an answer of the tablebase. None when Lichess does not document the category.
pub fn tb_sentence(j: &serde_json::Value, turn: Side) -> Option<String> {
    let cat = j["category"].as_str()?;
    let white = (turn == Side::W) == ["win", "cursed-win", "maybe-win"].contains(&cat);
    let (win, cursed, maybe) = if white { (t("White wins"), t("White wins, but not within the 50-move rule"), t("White probably wins")) } else { (t("Black wins"), t("Black wins, but not within the 50-move rule"), t("Black probably wins")) };
    let verdict = match cat { "win" | "loss" => win, "draw" => t("draw"), "cursed-win" | "blessed-loss" => cursed, "maybe-win" | "maybe-loss" => maybe, _ => return None };
    let mate = match j["dtm"].as_i64() { Some(d) if d != 0 => tv(", mate in {n}", &[("n", &((d.abs() + 1) / 2).to_string())]), _ => String::new() };
    let best: Vec<String> = j["moves"].as_array().map(|a| a.iter().take(3).filter_map(|m| m["san"].as_str().map(local_san)).collect()).unwrap_or_default();
    let mut s = tv("Tablebase: {verdict}{mate}.", &[("verdict", &verdict), ("mate", &mate)]);
    if !best.is_empty() { s.push(' '); s.push_str(&tv("Best: {moves}.", &[("moves", &best.join(", "))])); }
    Some(s)
}

impl RsApp {
    /// The line for a node, if it is known. Otherwise Lichess is asked, and the box shows the line in a later frame.
    pub(super) fn tablebase_note(&mut self, n: NodeId) -> Option<String> {
        if !self.s.online_tablebase { return None; }
        let pos = self.game.node(n).pos;
        if pos.board.iter().filter(|&&c| c != 0).count() > 7 || self.game.outcome(n).is_some() { return None; }
        let fen = pos.to_fen();
        let key = fen.split(' ').take(4).collect::<Vec<_>>().join(" ");
        let tb = &mut self.md.tb;
        if let Some((k, job)) = &tb.job {
            if let Some(res) = job.try_take() {
                let k = k.clone();
                tb.job = None;
                tb.cache.insert(k.clone(), res.ok().and_then(|s| serde_json::from_str(&s).ok()));
                tb.order.push_back(k);
                if tb.order.len() > 500 { if let Some(old) = tb.order.pop_front() { tb.cache.remove(&old); } }
            }
        }
        match tb.cache.get(&key) {
            Some(Some(j)) => tb_sentence(j, pos.turn),
            Some(None) => None,
            None => {
                if tb.job.is_none() {
                    let c = self.ctx.clone();
                    let f = fen.clone();
                    tb.job = Some((key, online::Job::start(move || online::tablebase(&f), move || { if let Some(c) = &c { c.request_repaint(); } })));
                }
                None
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn sentences() {
        let j: serde_json::Value = serde_json::from_str(r#"{"category":"win","dtm":11,"moves":[{"san":"Kd6"},{"san":"Ke6"}]}"#).unwrap();
        let s = tb_sentence(&j, Side::W).unwrap();
        assert!(s.contains("White wins") && s.contains("mate in 6") && s.contains("Kd6"), "{s}");
        let j: serde_json::Value = serde_json::from_str(r#"{"category":"loss","moves":[]}"#).unwrap();
        assert!(tb_sentence(&j, Side::W).unwrap().contains("Black wins"));
        let j: serde_json::Value = serde_json::from_str(r#"{"category":"unknown"}"#).unwrap();
        assert!(tb_sentence(&j, Side::B).is_none());
    }
}

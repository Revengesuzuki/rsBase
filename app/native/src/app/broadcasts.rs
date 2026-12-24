// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The list of current tournament broadcasts in the Live tab, and the check that a broadcast must pass before it can
//! be followed. Lichess gives its official broadcasts a tier (3 to 5). A broadcast without one was set up by a user
//! and can contain online games in progress, so it is neither listed nor followed.

use std::time::{Duration, Instant};

use egui::{Pos2, Rect, Vec2};
use serde_json::Value;

use super::{form, RsApp};
use crate::gfx;
use crate::i18n::{t, tn};
use crate::online;
use crate::theme;
use crate::widgets::Kit;

const REFRESH: Duration = Duration::from_secs(120);
/// The list is asked for again after this time when the connection failed
const RETRY: Duration = Duration::from_secs(20);
const ROW: f32 = 52.0;

#[derive(Clone, Debug, PartialEq)]
pub enum When { Live, At(i64), AfterPrevious, Over }

#[derive(Clone, Debug, PartialEq)]
pub struct Broadcast { pub round: String, pub name: String, pub round_name: String, pub players: String, pub tc: String, pub tier: i64, pub when: When }

#[derive(Default)]
pub struct List { items: Vec<Broadcast>, job: Option<online::Job>, next: Option<Instant>, error: String, loaded: bool }

/// Is the broadcast official and not run by a user?
fn official(tour: &Value) -> bool { (3..=5).contains(&tour["tier"].as_i64().unwrap_or(0)) && tour["communityOwner"].is_null() }

/// May this round be followed? Checks the JSON of the round: it must be official, and Lichess itself must allow
/// engine analysis of it, which is off for rounds made of games on Lichess.
pub fn may_follow(v: &Value) -> bool { official(&v["tour"]) && v["study"]["features"]["computer"].as_bool() != Some(false) }

/// Reads the answer of /api/broadcast/top: first the rounds being played, then the coming ones by start time, then
/// the finished ones.
pub fn parse(v: &Value) -> Vec<Broadcast> {
    let read = |x: &Value, past: bool| -> Option<Broadcast> {
        let (tour, r) = (&x["tour"], &x["round"]);
        if !official(tour) { return None; }
        let id = r["id"].as_str().filter(|s| online::valid_lichess_id(s))?;
        let s = |v: &Value| v.as_str().unwrap_or("").trim().to_string();
        let when = if r["ongoing"].as_bool() == Some(true) { When::Live }
            else if past || r["finishedAt"].as_i64().is_some() || r["finished"].as_bool() == Some(true) { When::Over }
            else if let Some(at) = r["startsAt"].as_i64() { When::At(at) }
            else { When::AfterPrevious };
        Some(Broadcast { round: id.into(), name: s(&tour["name"]), round_name: s(&r["name"]), players: s(&tour["info"]["players"]), tc: s(&tour["info"]["tc"]), tier: tour["tier"].as_i64().unwrap_or(0), when })
    };
    let arr = |v: &Value| v.as_array().cloned().unwrap_or_default();
    let mut out: Vec<Broadcast> = arr(&v["active"]).iter().filter_map(|x| read(x, false)).collect();
    out.extend(arr(&v["past"]["currentPageResults"]).iter().filter_map(|x| read(x, true)).take(12));
    let mut seen = std::collections::HashSet::new();
    out.retain(|b| seen.insert(b.round.clone()));
    out.sort_by_key(|b| match b.when { When::Live => (0, -b.tier), When::At(at) => (1, at), When::AfterPrevious => (2, -b.tier), When::Over => (3, 0) });
    out
}

/// "in 25 min", "in 3 h", "in 2 days"; a start time that has passed means that the round is about to begin
pub fn until(at_ms: i64, now_ms: i64) -> String {
    let min = (at_ms - now_ms) / 60_000;
    if min < 1 { t("starting") }
    else if min < 60 { tn("in {n} min", "in {n} min", min, &[]) }
    else if min < 48 * 60 { tn("in {n} h", "in {n} h", (min + 30) / 60, &[]) }
    else { tn("in {n} day", "in {n} days", (min + 720) / 1440, &[]) }
}

impl RsApp {
    /// Fetches the list while the Live tab shows it, at most every two minutes.
    fn broadcasts_tick(&mut self, ctx: &egui::Context) {
        let l = &mut self.md.broadcasts;
        if let Some(res) = l.job.as_ref().and_then(|j| j.try_take()) {
            l.job = None;
            let wait = match res.and_then(|s| serde_json::from_str::<Value>(&s).map_err(|_| "Unexpected answer from Lichess.".to_string())) {
                Ok(v) => { l.items = parse(&v); l.error.clear(); l.loaded = true; REFRESH }
                Err(e) => { let many = e.contains("too many"); l.error = crate::i18n::t_err(&e); if many { REFRESH * 2 } else { RETRY } }
            };
            l.next = Some(Instant::now() + wait);
        }
        if l.job.is_none() && l.next.is_none_or(|n| Instant::now() >= n) {
            let c = ctx.clone();
            l.job = Some(online::Job::start(online::broadcast_top, move || c.request_repaint()));
        }
        ctx.request_repaint_after(Duration::from_secs(20));
    }

    /// The list under the link field while nothing is followed. Returns the round that was clicked.
    pub(super) fn broadcasts_list(&mut self, kit: &mut Kit, area: Rect) -> Option<String> {
        let ctx = kit.ui.ctx().clone();
        self.broadcasts_tick(&ctx);
        let pal = *kit.pal;
        let p = kit.painter();
        let l = &self.md.broadcasts;
        let mut y = area.top();
        gfx::text_in_line(&p, area.left(), y, 19.5, &t("Tournament broadcasts"), gfx::font(15.0, 600), pal.text);
        y += 19.5 + 10.0;
        if l.items.is_empty() {
            let msg = if !l.error.is_empty() { l.error.clone() } else if l.loaded { t("No official broadcast right now.") } else { t("Loading the broadcasts…") };
            form::small_para(&p, &pal, area.left(), y, area.width(), &msg, None);
            return None;
        }
        let clip = Rect::from_min_max(Pos2::new(area.left() - 10.0, y), Pos2::new(area.right() + 10.0, area.bottom()));
        let total = l.items.len() as f32 * ROW + 24.0;
        let sid = egui::Id::new("bc-scroll");
        let mut scroll: f32 = ctx.data(|d| d.get_temp(sid)).unwrap_or(0.0);
        if kit.ui.rect_contains_pointer(clip) { scroll -= ctx.input(|i| i.smooth_scroll_delta.y); }
        scroll = scroll.clamp(0.0, (total - clip.height()).max(0.0));
        ctx.data_mut(|d| d.insert_temp(sid, scroll));
        let pc = p.with_clip_rect(clip);
        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as i64).unwrap_or(0);
        let mut pick = None;
        for (i, b) in l.items.iter().enumerate() {
            let r = Rect::from_min_size(Pos2::new(clip.left(), y + i as f32 * ROW - scroll), Vec2::new(clip.width(), ROW));
            if !clip.intersects(r) { continue; }
            gfx::hline(&pc, area.left(), area.right(), r.top(), pal.line_soft);
            let resp = kit.ui.interact(r.intersect(clip), egui::Id::new(("bc-row", &b.round)), egui::Sense::click()); crate::a11y::named(&resp);
            if resp.hovered() { ctx.set_cursor_icon(egui::CursorIcon::PointingHand); gfx::fill_rect(&pc, r.shrink2(Vec2::new(0.0, 2.0)), 6.0, pal.panel2); }
            let (when, live) = match b.when {
                When::Live => (t("Live"), true),
                When::At(at) => (until(at, now), false),
                When::AfterPrevious => (t("after the previous round"), false),
                When::Over => (t("finished"), false),
            };
            let wf = gfx::font(12.5, if live { 600 } else { 400 });
            let ww = gfx::text_width(&p, &when, wf.clone());
            let right = area.right();
            gfx::text_in_line(&pc, right - ww, r.top() + 8.0, 18.0, &when, wf, if live { pal.text } else { pal.muted });
            if live { pc.circle_filled(Pos2::new(right - ww - 11.0, r.top() + 17.0), 4.0, theme::rgb(0xd9, 0x53, 0x4a)); }
            let tw = area.width() - ww - 34.0;
            let title = if b.round_name.is_empty() { b.name.clone() } else { format!("{} · {}", b.name, b.round_name) };
            let tf = gfx::font(13.5, 600);
            gfx::text_in_line(&pc, area.left(), r.top() + 8.0, 18.0, &gfx::ellipsize(&p, &title, &tf, tw), tf, pal.text);
            let sub = [b.tc.as_str(), b.players.as_str()].iter().filter(|s| !s.is_empty()).copied().collect::<Vec<_>>().join(" · ");
            let sf = gfx::font(12.5, 400);
            gfx::text_in_line(&pc, area.left(), r.top() + 27.0, 17.0, &gfx::ellipsize(&p, &sub, &sf, area.width()), sf, pal.muted);
            if resp.clicked() { pick = Some(b.round.clone()); }
        }
        pick
    }

    /// For tests: shows a list from a saved answer instead of the network.
    pub(super) fn shot_broadcasts(&mut self, json: &str) {
        let v: Value = serde_json::from_str(json).unwrap_or_default();
        self.md.broadcasts = List { items: parse(&v), job: None, next: Some(Instant::now() + REFRESH), error: String::new(), loaded: true };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn official_broadcasts_only() {
        let entry = |id: &str, tier: Value, round: Value| { let mut r = round; r["id"] = json!(id); json!({"tour": {"name": id, "tier": tier, "info": {"tc": "90+30", "players": "A, B"}}, "round": r}) };
        let mut user = entry("user0001", json!(4), json!({"ongoing": true}));
        user["tour"]["communityOwner"] = json!({"id": "x", "name": "x"});
        let v = json!({"active": [
            entry("later002", json!(5), json!({"startsAt": 9_000_000})), entry("later001", json!(3), json!({"startsAt": 5_000_000})),
            entry("live0003", json!(3), json!({"ongoing": true})), entry("live0005", json!(5), json!({"ongoing": true})),
            entry("after001", json!(4), json!({"startsAfterPrevious": true})),
            entry("notier01", Value::Null, json!({"ongoing": true})), user, entry("../bad/x", json!(5), json!({"ongoing": true})),
        ], "past": {"currentPageResults": [entry("over0001", json!(4), json!({"finishedAt": 1})), entry("live0005", json!(5), json!({}))]}});
        let l = parse(&v);
        assert_eq!(l.iter().map(|b| b.round.as_str()).collect::<Vec<_>>(), ["live0005", "live0003", "later001", "later002", "after001", "over0001"]);
        assert_eq!(l[2].when, When::At(5_000_000));
        assert_eq!(l[5].when, When::Over);
        assert!(parse(&json!({})).is_empty() && parse(&Value::Null).is_empty());
    }

    #[test]
    fn rounds_that_may_be_followed() {
        let v = |tier: Value, computer: Value| json!({"tour": {"tier": tier}, "study": {"features": {"computer": computer}}});
        assert!(may_follow(&v(json!(4), json!(true))));
        assert!(may_follow(&v(json!(3), Value::Null)));
        assert!(!may_follow(&v(json!(4), json!(false))), "engine analysis is off");
        assert!(!may_follow(&v(Value::Null, json!(true))), "no tier: a user's broadcast");
        assert!(!may_follow(&json!({})));
    }

    #[test]
    fn time_to_the_start() {
        assert_eq!(until(0, 0), "starting");
        assert_eq!(until(25 * 60_000, 0), "in 25 min");
        assert_eq!(until(170 * 60_000, 0), "in 3 h");
        assert_eq!(until(3 * 86_400_000, 0), "in 3 days");
    }
}

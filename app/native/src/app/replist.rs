// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Several repertoires with names. One of them is active: the Repertoire view shows it, the comment box compares with
//! it, and lines are added to it and practised from it.
//!
//! The first repertoire stays under the key that rsBase 1.0 used, so nothing has to be converted and 1.0 can still
//! read it. The others have keys of their own ("rsbase.repertoire.3"), and "rsbase.repertoires" holds the names.

use egui::{Pos2, Rect, Vec2};
use serde::{Deserialize, Serialize};

use super::form;
use super::RsApp;
use crate::chess::position::Color as Side;
use crate::gfx;
use crate::i18n::{t, tn, tv};
use crate::settings::Store;
use crate::trainlogic::{RepReview, REP_REVIEW_KEY};
use crate::widgets::Kit;

pub const LIST_KEY: &str = "rsbase.repertoires";
pub const FIRST_KEY: &str = "rsbase.repertoire";
const NAME_LEN: usize = 40;

/// The menu items that choose a repertoire. A menu takes fixed keys, so this is also the greatest number of them.
const PICK: [&str; 20] = [
    "gm-rep-pick0", "gm-rep-pick1", "gm-rep-pick2", "gm-rep-pick3", "gm-rep-pick4", "gm-rep-pick5", "gm-rep-pick6", "gm-rep-pick7", "gm-rep-pick8", "gm-rep-pick9",
    "gm-rep-pick10", "gm-rep-pick11", "gm-rep-pick12", "gm-rep-pick13", "gm-rep-pick14", "gm-rep-pick15", "gm-rep-pick16", "gm-rep-pick17", "gm-rep-pick18", "gm-rep-pick19",
];

/// A repertoire in the list. The first one of a new user has no name of its own and is shown as "My repertoire".
#[derive(Clone, Debug, Default, Serialize, Deserialize, PartialEq)]
pub struct RepName { pub id: u32, pub name: String }

/// The names, the active repertoire and the next free number. Numbers are never used twice, so the review dates of a
/// deleted repertoire cannot come back in a new one.
#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct RepList { pub active: u32, pub next: u32, pub items: Vec<RepName> }

impl Default for RepList {
    fn default() -> Self { RepList { active: 0, next: 1, items: vec![RepName::default()] } }
}

/// The key under which the moves of a repertoire are stored
pub fn data_key(id: u32) -> String { if id == 0 { FIRST_KEY.into() } else { format!("{FIRST_KEY}.{id}") } }

/// The key of a review card. The first repertoire keeps the cards of 1.0; each other one has its own dates, because
/// the prepared move in the same position can be another one.
pub fn card_key(id: u32, side: Side, fen: &str) -> String {
    let k = RepReview::key(side, fen);
    if id == 0 { k } else { format!("{id}:{k}") }
}

/// The numbers of the repertoires that have moves
fn stored_ids<'a>(keys: impl Iterator<Item = &'a String>) -> Vec<u32> {
    keys.filter_map(|k| if k == FIRST_KEY { Some(0) } else { k.strip_prefix(FIRST_KEY)?.strip_prefix('.')?.parse().ok() }).collect()
}

impl RepList {
    /// Reads the list and repairs it. Repertoires whose name was lost are listed again under their number.
    pub fn load(store: &Store) -> RepList {
        Self::read(store.get(LIST_KEY), &stored_ids(store.keys().iter()))
    }
    /// The list of a backup
    pub fn from_keys(keys: &std::collections::BTreeMap<String, String>) -> RepList { Self::read(keys.get(LIST_KEY).map(|s| s.as_str()), &stored_ids(keys.keys())) }
    fn read(json: Option<&str>, stored: &[u32]) -> RepList {
        let mut l: RepList = json.and_then(|x| serde_json::from_str(x).ok()).unwrap_or(RepList { active: 0, next: 1, items: vec![] });
        let mut seen = std::collections::HashSet::new();
        l.items.retain(|x| seen.insert(x.id));
        let mut lost: Vec<u32> = stored.iter().copied().filter(|id| seen.insert(*id)).collect();
        lost.sort_unstable();
        l.items.extend(lost.into_iter().map(|id| RepName { id, name: if id == 0 { String::new() } else { format!("#{id}") } }));
        if l.items.is_empty() { l.items.push(RepName::default()); }
        l.next = l.next.max(l.items.iter().map(|x| x.id).max().unwrap_or(0).saturating_add(1));
        if !l.items.iter().any(|x| x.id == l.active) { l.active = l.items[0].id; }
        l
    }
    pub fn to_json(&self) -> String { serde_json::to_string(self).unwrap_or_default() }
    pub fn label(&self, id: u32) -> String {
        self.items.iter().find(|x| x.id == id).map(|x| x.name.clone()).filter(|n| !n.is_empty()).unwrap_or_else(|| t("My repertoire"))
    }
    pub fn active_label(&self) -> String { self.label(self.active) }
    pub fn full(&self) -> bool { self.items.len() >= PICK.len() }
    /// Whether another repertoire than `except` has this name already
    pub fn taken(&self, name: &str, except: Option<u32>) -> bool {
        let n = name.trim().to_lowercase();
        self.items.iter().any(|x| Some(x.id) != except && self.label(x.id).to_lowercase() == n)
    }
    /// Adds a repertoire and makes it the active one
    pub fn add(&mut self, name: &str) -> Option<u32> {
        if self.full() { return None; }
        let id = self.next;
        self.next += 1;
        self.items.push(RepName { id, name: name.trim().to_string() });
        self.active = id;
        Some(id)
    }
    /// Takes a repertoire out of the list. The last one stays.
    pub fn delete(&mut self, id: u32) -> bool {
        let Some(i) = self.items.iter().position(|x| x.id == id) else { return false };
        if self.items.len() < 2 { return false; }
        self.items.remove(i);
        if self.active == id { self.active = self.items[i.min(self.items.len() - 1)].id; }
        true
    }
}

/// A name without the characters that a file name cannot have
pub fn file_part(name: &str) -> String {
    let s: String = name.chars().map(|c| if c.is_control() || "/\\:*?\"<>|".contains(c) { ' ' } else { c }).collect();
    s.split_whitespace().collect::<Vec<_>>().join(" ").trim_matches('.').to_string()
}

#[derive(Clone, Copy, PartialEq)]
pub enum NameFor { New, Copy, Rename }
/// The dialog that asks for a name
pub struct NameAsk { what: NameFor, name: String, focus: bool,
    /// the name at the start, and the one typed when the dialog was asked to close, see close_with_text
    before: String, leave: Option<String> }

impl RsApp {
    pub(super) fn rep_list(&mut self) -> &mut RepList {
        if self.md.rep.list.is_none() { self.md.rep.list = Some(RepList::load(&self.store)); }
        self.md.rep.list.as_mut().unwrap()
    }
    fn rep_list_save(&mut self) { let j = self.rep_list().to_json(); self.store.set(LIST_KEY, &j); }

    /// The name of the active repertoire when there is more than one, for texts that name it
    pub(super) fn rep_name_if_several(&mut self) -> Option<String> {
        let l = self.rep_list();
        (l.items.len() > 1).then(|| l.active_label())
    }

    /// After another repertoire became the active one
    fn rep_switched(&mut self) {
        self.rep_list_save();
        self.md.rep.forget();
        self.cm.cache.clear();
        self.cm.schedule();
    }

    /// The menu with the repertoires, and what can be done with the active one
    pub(super) fn open_rep_list(&mut self, at: Pos2) {
        let l = self.rep_list().clone();
        let mut items: Vec<Option<(String, String, &'static str)>> = l.items.iter().zip(PICK).map(|(x, k)| Some((l.label(x.id), if x.id == l.active { "•".to_string() } else { String::new() }, k))).collect();
        items.push(None);
        let item = |label: String, key: &'static str, on: bool| Some((label, String::new(), if on { key } else { "" }));
        items.push(item(t("New repertoire…"), "gm-rep-new", !l.full()));
        items.push(item(t("Copy this repertoire…"), "gm-rep-copy", !l.full()));
        items.push(item(t("Rename this repertoire…"), "gm-rep-rename", true));
        items.push(item(t("Delete this repertoire…"), "gm-rep-delete", l.items.len() > 1));
        self.menu = Some(super::deep::Menu { at, items });
    }

    pub(super) fn rep_list_action(&mut self, k: &str) {
        let name = self.rep_list().active_label();
        let ask = |what, name: String| Some(NameAsk { what, before: name.clone(), name, focus: true, leave: None });
        match k {
            "gm-rep-new" => self.md.rep.name_ask = ask(NameFor::New, String::new()),
            "gm-rep-copy" => self.md.rep.name_ask = ask(NameFor::Copy, String::new()),
            "gm-rep-rename" => self.md.rep.name_ask = ask(NameFor::Rename, name),
            "gm-rep-delete" => self.md.rep.confirm_delete = true,
            _ => {
                let Some(i) = PICK.iter().position(|p| *p == k) else { return };
                let l = self.rep_list();
                let Some(id) = l.items.get(i).map(|x| x.id) else { return };
                if id != l.active { l.active = id; self.rep_switched(); }
            }
        }
    }

    fn rep_name_done(&mut self, what: NameFor, name: &str) {
        let name = name.trim();
        match what {
            NameFor::Rename => {
                let l = self.rep_list();
                let id = l.active;
                if let Some(x) = l.items.iter_mut().find(|x| x.id == id) { x.name = name.to_string(); }
                self.rep_list_save();
            }
            NameFor::New | NameFor::Copy => {
                let moves = if what == NameFor::Copy { self.rep().to_json() } else { super::repertoire::Repertoire::default().to_json() };
                let Some(id) = self.rep_list().add(name) else { return };
                self.store.set(&data_key(id), &moves);
                self.rep_switched();
            }
        }
    }

    /// Deletes the active repertoire with its review dates
    fn rep_delete(&mut self) {
        let id = self.rep_list().active;
        let keys: Vec<String> = [Side::W, Side::B].into_iter().flat_map(|c| self.rep().drill_positions(c).into_iter().map(move |e| card_key(id, c, &e.fen))).collect();
        if !self.rep_list().delete(id) { return; }
        self.store.remove(&data_key(id));
        let mut review = RepReview::load(self.store.get(REP_REVIEW_KEY));
        let before = review.cards.len();
        // the first one has no number in its keys, so its cards are found by their positions
        if id == 0 { for k in &keys { review.cards.remove(k); } } else { let p = format!("{id}:"); review.cards.retain(|k, _| !k.starts_with(&p)); }
        if review.cards.len() != before { self.store.set(REP_REVIEW_KEY, &review.to_json()); }
        self.rep_switched();
    }

    /// The dialog for a name, and the question before a repertoire is deleted
    pub(super) fn rep_list_modals(&mut self, ui: &mut egui::Ui, full: Rect) {
        self.rep_note_modal(ui, full);
        let pal = self.pal;
        if let Some(mut d) = self.md.rep.name_ask.take() {
            let id = self.rep_list().active;
            let taken = self.rep_list().taken(&d.name, (d.what == NameFor::Rename).then_some(id));
            let empty = d.name.trim().is_empty();
            let (title, ok) = match d.what { NameFor::New => (t("New repertoire"), t("Create")), NameFor::Copy => (t("Copy the repertoire"), t("Create")), NameFor::Rename => (t("Rename the repertoire"), t("Save")) };
            let note = if taken { t("Another repertoire has this name.") } else { String::new() };
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-name", &title, 460.0, form::FIELD_H + 8.0 + 17.4, &[t("Cancel"), ok]);
            let p = ui.painter().clone().with_layer_id(layer);
            let mut svg = std::mem::take(&mut self.svg);
            let enter;
            {
                let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(body));
                let mut kit = Kit { ui: &mut cui, pal: &pal, svg: &mut svg };
                let top = form::label(&p, &pal, body.left(), body.top(), &t("Name of the repertoire"));
                enter = form::text_field(&mut kit, &p, Rect::from_min_size(Pos2::new(body.left(), top), Vec2::new(body.width(), 32.0)), "rep-name", &mut d.name, &t("e.g. Tournament, Blitz, Against 1.d4"), NAME_LEN, std::mem::take(&mut d.focus));
                if !note.is_empty() { form::small_para(&p, &pal, body.left(), body.top() + form::FIELD_H + 8.0, body.width(), &note, None); }
            }
            self.svg = svg;
            let go = enter || clicked == Some(1);
            let mut asked = d.leave.as_ref() == Some(&d.name);
            let close = self.close_with_text(egui::Id::new(("form-in", "rep-name".to_string())), &mut asked, d.name.trim() != d.before.trim(), close);
            d.leave = asked.then(|| d.name.clone());
            if go && !taken && !empty { self.rep_name_done(d.what, &d.name); }
            else if !close && clicked != Some(0) { if go { d.focus = true; } self.md.rep.name_ask = Some(d); }
        }
        if self.md.rep.confirm_delete {
            let name = self.rep_list().active_label();
            let n = self.rep().size(Side::W) + self.rep().size(Side::B);
            let text = tv("White and Black together, {count} and their review dates are deleted. Export them first if you may want them back.", &[("count", &tn("{n} position", "{n} positions", n as i64, &[]))]);
            let h = gfx::galley_lines(ui.painter(), &text, gfx::font(13.5, 400), pal.text, 418.0, 19.575).rows.len() as f32 * 19.575;
            let (body, layer, clicked, close) = self.modal_frame(ui, full, "rep-delete", &tv("Delete “{name}”?", &[("name", &name)]), 460.0, h, &[t("Cancel"), t("Delete")]);
            let p = ui.painter().clone().with_layer_id(layer);
            let g = gfx::galley_lines(&p, &text, gfx::font(13.5, 400), pal.text, body.width(), 19.575);
            gfx::paint_lines(&p, body.left(), body.top(), 19.575, 13.5, g, pal.text);
            if clicked == Some(1) { self.rep_delete(); }
            if close || clicked.is_some() { self.md.rep.confirm_delete = false; }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn data_of_1_0_is_the_first_repertoire() {
        let l = RepList::read(None, &[0]);
        assert_eq!(l, RepList::default());
        assert_eq!(data_key(l.active), "rsbase.repertoire");
        let fen = "8/8/8/8/8/8/8/K6k b - - 0 1";
        assert_eq!(card_key(0, Side::B, fen), RepReview::key(Side::B, fen));
        assert_eq!(card_key(3, Side::B, fen), "3:b|8/8/8/8/8/8/8/K6k b - -");
    }

    #[test]
    fn add_choose_delete() {
        let mut l = RepList::default();
        for i in 1..12 { assert_eq!(l.add(&format!("R{i}")), Some(i)); }
        assert_eq!((l.items.len(), l.active), (12, 11));
        assert!(l.taken(" r3 ", None) && !l.taken("R3", Some(3)));
        assert!(l.delete(11) && l.active == 10);
        // a number is not used again
        assert_eq!(l.add("again"), Some(12));
        assert_eq!(RepList::read(Some(&l.to_json()), &[]), l);
        while l.add("x").is_some() {}
        assert_eq!(l.items.len(), PICK.len());
        for id in l.items.iter().map(|x| x.id).collect::<Vec<_>>() { l.delete(id); }
        assert_eq!(l.items.len(), 1);
    }

    #[test]
    fn a_damaged_list_loses_no_repertoire() {
        for bad in [None, Some("{"), Some(r#"{"active":7,"next":1,"items":[]}"#)] {
            let l = RepList::read(bad, &[4, 0, 2]);
            assert_eq!(l.items.iter().map(|x| x.id).collect::<Vec<_>>(), [0, 2, 4]);
            assert_eq!((l.active, l.next), (0, 5));
        }
        // the first one was deleted and does not come back
        let l = RepList::read(Some(r#"{"active":2,"next":3,"items":[{"id":2,"name":"B"}]}"#), &[2]);
        assert_eq!((l.items.len(), l.active, l.active_label()), (1, 2, "B".to_string()));
    }

    #[test]
    fn names_for_files() { assert_eq!(file_part("a/b: \"Sicilian\"?  1.e4."), "a b Sicilian 1.e4"); }
}

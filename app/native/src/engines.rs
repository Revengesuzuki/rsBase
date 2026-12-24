// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The engine list: the UCI engines that the user added, each with its own saved options, and which engine does which
//! job. It is stored in settings.engines and settings.engineJobs. The engine that ships with rsBase is the built-in
//! entry with the id "rsengine" and is never part of the stored list.

use std::collections::{BTreeMap, HashMap, HashSet};

use serde_json::{json, Value};

use crate::engine::UciOption;
use crate::i18n::{t, tv};

pub const BUILTIN: &str = "rsengine";
pub const MAX_ENGINES: usize = 32;
const MAX_NAME: usize = 60;
const MAX_PATH: usize = 1024;
const MAX_VALUE: usize = 256;

/// (job, label). The label is translated with t() when it is shown.
pub const JOBS: [(&str, &str); 6] = [
    ("second", "Second engine (side-by-side analysis, Alt+F3)"),
    ("analysis", "Game analysis"),
    ("batch", "Analyze games (database)"),
    ("play", "Play against the engine"),
    ("matchA", "Engine match: engine A"),
    ("matchB", "Engine match: engine B"),
];

fn job_default(job: &str) -> &'static str { match job { "second" | "matchB" => "", _ => BUILTIN } }

/// Options that rsBase sets itself for each job; they are never saved per engine.
pub const MANAGED: [&str; 8] = ["MultiPV", "UCI_Chess960", "UCI_ShowWDL", "UCI_AnalyseMode", "Ponder", "UCI_LimitStrength", "UCI_Elo", "OwnBook"];
fn managed(n: &str) -> bool { MANAGED.contains(&n) }

#[derive(Clone, Debug, PartialEq)]
pub struct Entry { pub id: String, pub name: String, pub path: String, pub options: BTreeMap<String, String>, pub builtin: bool }

fn printable(s: &str) -> bool { s.bytes().all(|b| (0x20..=0x7e).contains(&b)) }

fn id_ok(id: &str) -> bool {
    let b = id.as_bytes();
    !b.is_empty() && b.len() <= 40 && (b[0].is_ascii_lowercase() || b[0].is_ascii_digit()) && b.iter().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || *c == b'-')
}

/// The engine's name without a "(by ...)" part, or the file name when the engine gave none
pub fn engine_label(name: &str, path: &str) -> String {
    let mut n = name.trim().to_string();
    if n.ends_with(')') { if let Some(i) = n.rfind('(') { n = n[..i].trim().to_string(); } }
    if !n.is_empty() { return n; }
    if path.is_empty() { return String::new(); }
    let file = path.rsplit(['\\', '/']).next().unwrap_or(path);
    let lower = file.to_ascii_lowercase();
    let file = if lower.ends_with(".exe") || lower.ends_with(".bin") || lower.ends_with(".app") { &file[..file.len() - 4] } else { file };
    const NOISE: [&str; 28] = ["windows", "win", "linux", "ubuntu", "macos", "mac", "apple", "x86", "x64", "x86-64", "64", "32", "amd64", "arm64", "aarch64", "universal", "avx2", "avx512", "avx-512", "bmi2", "popcnt", "sse41", "sse4", "modern", "vnni", "native", "release", "portable"];
    let words: Vec<&str> = file.split(['-', '_', ' ', '.']).filter(|w| !w.is_empty() && !NOISE.contains(&w.to_ascii_lowercase().as_str())).collect();
    let out = if words.is_empty() { file.to_string() } else { words.join(" ") };
    let out = out.trim().to_string();
    if out.to_ascii_lowercase().starts_with("rsengine") { return out; }
    let mut c = out.chars();
    match c.next() { Some(f) => f.to_uppercase().collect::<String>() + c.as_str(), None => out }
}

fn clean_name(s: &str) -> String {
    let t: String = s.chars().filter(|c| (' '..='~').contains(c)).collect();
    let t = t.split_whitespace().collect::<Vec<_>>().join(" ");
    t.chars().take(MAX_NAME).collect()
}

fn clean_option_name(s: &str) -> Option<String> {
    if s.is_empty() || s.len() > 128 || !printable(s) || s.trim() != s { None } else { Some(s.to_string()) }
}

fn clean_saved(v: Option<&Value>) -> BTreeMap<String, String> {
    let mut out = BTreeMap::new();
    let Some(Value::Object(m)) = v else { return out };
    for (k, v) in m {
        let Some(name) = clean_option_name(k) else { continue };
        if managed(&name) { continue; }
        let val = match v { Value::String(s) => s.clone(), Value::Null => String::new(), x => x.to_string() };
        if val.len() > MAX_VALUE || val.chars().any(char::is_control) { continue; }
        out.insert(name, val);
        if out.len() >= 200 { break; }
    }
    out
}

/// The stored list, cleaned up: valid ids, unique ids and paths, at most 32 entries
pub fn normalize_list(raw: &[Value]) -> Vec<Entry> {
    let mut out = vec![];
    let mut ids: HashSet<String> = HashSet::from([BUILTIN.to_string()]);
    let mut paths = HashSet::new();
    for e in raw {
        let Value::Object(m) = e else { continue };
        let s = |k: &str| match m.get(k) { Some(Value::String(x)) => x.clone(), Some(Value::Null) | None => String::new(), Some(x) => x.to_string() };
        let id = s("id");
        let path = s("path");
        if !id_ok(&id) || ids.contains(&id) { continue; }
        if path.is_empty() || path.len() > MAX_PATH || path.chars().any(|c| (c as u32) < 0x20) || paths.contains(&path) { continue; }
        let mut name = clean_name(&s("name"));
        if name.is_empty() { name = engine_label("", &path); }
        if name.is_empty() { name = "Engine".into(); }
        out.push(Entry { id: id.clone(), name, path: path.clone(), options: clean_saved(m.get("options")), builtin: false });
        ids.insert(id);
        paths.insert(path);
        if out.len() >= MAX_ENGINES { break; }
    }
    out
}

pub fn list_to_json(list: &[Entry]) -> Vec<Value> {
    list.iter().map(|e| json!({ "id": e.id, "name": e.name, "path": e.path, "options": e.options })).collect()
}

/// job -> engine id. "" means none and is allowed only for the second engine and match engine B.
pub fn normalize_jobs(raw: &BTreeMap<String, Value>, list: &[Entry]) -> BTreeMap<String, String> {
    let known: HashSet<&str> = std::iter::once(BUILTIN).chain(list.iter().map(|e| e.id.as_str())).collect();
    let mut out = BTreeMap::new();
    for (job, _) in JOBS {
        let v = match raw.get(job) { Some(Value::String(s)) => s.clone(), _ => job_default(job).to_string() };
        let v = if v.is_empty() && (job == "second" || job == "matchB") { v } else if known.contains(v.as_str()) { v } else { job_default(job).to_string() };
        out.insert(job.to_string(), v);
    }
    out
}

pub fn jobs_to_json(j: &BTreeMap<String, String>) -> BTreeMap<String, Value> { j.iter().map(|(k, v)| (k.clone(), Value::String(v.clone()))).collect() }

pub fn new_engine_id(list: &[Entry], name: &str) -> String {
    let mut base = String::new();
    for c in clean_name(name).to_ascii_lowercase().chars() {
        if c.is_ascii_lowercase() || c.is_ascii_digit() { base.push(c); } else if !base.ends_with('-') { base.push('-'); }
    }
    let mut base = base.trim_matches('-').to_string();
    if base.is_empty() { base = "engine".into(); }
    base.truncate(32);
    let taken: HashSet<&str> = std::iter::once(BUILTIN).chain(list.iter().map(|e| e.id.as_str())).collect();
    if !taken.contains(base.as_str()) { return base; }
    for i in 2..1000 { let c = format!("{base}-{i}"); if !taken.contains(c.as_str()) { return c; } }
    format!("engine-{}", std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis()).unwrap_or(0))
}

/// The name, or "name (2)", "name (3)" when another engine has it: the lists, the tables and the PGN show only names
pub fn free_name(name: &str, taken: impl Fn(&str) -> bool) -> String {
    if !taken(name) { return name.to_string(); }
    (2..).map(|i| format!("{name} ({i})")).find(|n| !taken(n)).unwrap_or_default()
}

/// Adds a file to the list, or finds it there. Err holds the message for the user.
pub fn add_engine(list: &[Entry], path: &str, name: &str) -> Result<(Vec<Entry>, Entry), String> {
    if path.is_empty() || path.len() > MAX_PATH || path.chars().any(|c| (c as u32) < 0x20) { return Err(t("Invalid engine path")); }
    if let Some(had) = list.iter().find(|e| e.path == path) { return Ok((list.to_vec(), had.clone())); }
    if list.len() >= MAX_ENGINES { return Err(tv("At most {n} engines in the list", &[("n", &MAX_ENGINES.to_string())])); }
    let mut nm = clean_name(name);
    if nm.is_empty() { nm = engine_label("", path); }
    if nm.is_empty() { nm = "Engine".into(); }
    let nm = free_name(&nm, |n| list.iter().any(|e| e.name == n));
    let e = Entry { id: new_engine_id(list, &nm), name: nm, path: path.to_string(), options: BTreeMap::new(), builtin: false };
    let mut l = list.to_vec();
    l.push(e.clone());
    Ok((l, e))
}

pub fn resolve_id(list: &[Entry], id: &str, main_path: &str) -> Option<Entry> {
    if id.is_empty() { return None; }
    if id == BUILTIN { return Some(Entry { id: BUILTIN.into(), name: "rsengine".into(), path: main_path.into(), options: BTreeMap::new(), builtin: true }); }
    list.iter().find(|e| e.id == id).cloned()
}

/// (id, label) pairs for a drop-down; `none` puts "None" first.
pub fn choices(list: &[Entry], none: bool) -> Vec<(String, String)> {
    let mut out = vec![];
    if none { out.push((String::new(), t("None"))); }
    out.push((BUILTIN.into(), t("rsengine (built in)")));
    for e in list { out.push((e.id.clone(), e.name.clone())); }
    out
}

/// Older settings have a single path for the second engine. This turns it into a list entry, once.
pub fn migrate(list: &[Entry], jobs: &BTreeMap<String, String>, engine2: &str) -> (Vec<Entry>, BTreeMap<String, String>, bool) {
    let mut l = list.to_vec();
    let mut j = jobs.clone();
    let mut changed = false;
    if !engine2.is_empty() {
        if let Some(e) = l.iter().find(|e| e.path == engine2) {
            if j.get("second").is_none_or(|s| s.is_empty()) { j.insert("second".into(), e.id.clone()); changed = true; }
        } else if let Ok((nl, e)) = add_engine(&l, engine2, "") {
            l = nl;
            if j.get("second").is_none_or(|s| s.is_empty()) { j.insert("second".into(), e.id); }
            changed = true;
        }
    }
    (l, j, changed)
}

/// Checks a value against the type of the option. None: not valid, so there is nothing to keep.
pub fn clean_value(o: &UciOption, v: &str) -> Option<String> {
    match o.kind.as_str() {
        "spin" => {
            let s = v.trim();
            let mut n: i64 = s.parse().ok()?;
            if let Some(m) = o.min { n = n.max(m); }
            if let Some(m) = o.max { n = n.min(m); }
            Some(n.to_string())
        }
        "check" => (v == "true" || v == "false").then(|| v.to_string()),
        "combo" => o.vars.iter().find(|x| x.eq_ignore_ascii_case(v)).cloned(),
        "string" => (v.len() <= MAX_VALUE && !v.chars().any(char::is_control)).then(|| v.to_string()),
        _ => None,
    }
}

/// The options shown in the dialog, in the engine's order
pub fn editable(opts: &[UciOption]) -> Vec<UciOption> { opts.iter().filter(|o| !managed(&o.name) && o.kind != "button").cloned().collect() }

/// Keeps only the values that differ from the engine's defaults.
pub fn diff_options(opts: &[UciOption], values: &HashMap<String, String>) -> BTreeMap<String, String> {
    let mut out = BTreeMap::new();
    for o in editable(opts) {
        let Some(raw) = values.get(&o.name) else { continue };
        let Some(v) = clean_value(&o, raw) else { continue };
        let def = o.default.as_ref().map(|d| clean_value(&o, d).unwrap_or_else(|| d.clone()));
        if def.as_deref() == Some(v.as_str()) { continue; }
        out.insert(o.name.clone(), v);
    }
    out
}


#[cfg(test)]
mod tests {
    use super::*;

    fn opt(name: &str, kind: &str, def: &str) -> UciOption { UciOption { name: name.into(), kind: kind.into(), default: Some(def.into()), min: Some(1), max: Some(512), vars: vec!["Fast".into(), "Slow".into()] } }

    #[test]
    fn labels() {
        assert_eq!(engine_label("Stockfish 17 (by the Stockfish developers)", ""), "Stockfish 17");
        assert_eq!(engine_label("", r"C:\e\stockfish-windows-x86-64-avx2.exe"), "Stockfish");
        assert_eq!(engine_label("", "/x/rsengine"), "rsengine");
    }

    #[test]
    fn list_and_jobs() {
        let raw = vec![json!({"id": "stockfish", "name": "SF", "path": "/a/sf", "options": {"Hash": "64", "MultiPV": "3"}}), json!({"id": "stockfish", "path": "/b"}), json!({"id": "Bad", "path": "/c"})];
        let l = normalize_list(&raw);
        assert_eq!(l.len(), 1);
        assert_eq!(l[0].options.len(), 1);
        let mut jr = BTreeMap::new();
        jr.insert("second".to_string(), json!("stockfish"));
        jr.insert("play".to_string(), json!("gone"));
        let j = normalize_jobs(&jr, &l);
        assert_eq!(j["second"], "stockfish");
        assert_eq!(j["play"], BUILTIN);
        assert_eq!(j["matchB"], "");
        let (l2, e) = add_engine(&l, "/d/stockfish.exe", "").unwrap();
        let (l3, second) = add_engine(&l2, "/other/engine", &e.name).unwrap();
        let (_, third) = add_engine(&l3, "/third/engine", &e.name).unwrap();
        assert_eq!((second.name, third.name), (format!("{} (2)", e.name), format!("{} (3)", e.name)));
        assert_eq!(e.id, "stockfish-2");
        assert_eq!(l2.len(), 2);
        let (l3, j3, ch) = migrate(&[], &normalize_jobs(&BTreeMap::new(), &[]), "/e/komodo");
        assert!(ch && l3.len() == 1 && j3["second"] == "komodo");
    }

    #[test]
    fn option_values() {
        let o = vec![opt("Hash", "spin", "16"), opt("Mode", "combo", "Fast"), opt("MultiPV", "spin", "1")];
        let mut v = HashMap::new();
        v.insert("Hash".to_string(), "9999".to_string());
        v.insert("Mode".to_string(), "fast".to_string());
        v.insert("MultiPV".to_string(), "4".to_string());
        let d = diff_options(&o, &v);
        assert_eq!(d.get("Hash").map(String::as_str), Some("512"));
        assert!(!d.contains_key("Mode") && !d.contains_key("MultiPV"));
    }
}

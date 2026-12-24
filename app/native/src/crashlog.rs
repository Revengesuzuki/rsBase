// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The error log and the backup file. The log is stored under "rs.crashlog.v1". A backup is
//! {format: "rsbase-backup", version: 1, created, keys}, where the key "rs.settings.v1" holds the settings.

use std::collections::BTreeMap;

use serde_json::{json, Value};

use crate::i18n::{t, tn, tv};
use crate::settings::Store;

pub const LOG_KEY: &str = "rs.crashlog.v1";
pub const SEEN_KEY: &str = "rs.crashlog.seen";
const MAX: usize = 50;

#[derive(Clone, Debug)]
pub struct Entry { pub t: f64, pub kind: String, pub msg: String, pub stack: String, pub n: u32 }

pub fn now_ms() -> f64 { std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis() as f64).unwrap_or(0.0) }

fn clip(s: &str, n: usize) -> String { if s.chars().count() > n { s.chars().take(n - 1).collect::<String>() + "…" } else { s.to_string() } }

/// Shortens file paths to the file name, so that no user name or folder ends up in a bug report.
pub fn scrub(text: &str) -> String {
    text.split_whitespace().map(|w| {
        if w.contains('/') || w.contains('\\') {
            let tail = w.rsplit(['/', '\\']).next().unwrap_or(w);
            if tail.is_empty() { w.to_string() } else { tail.to_string() }
        } else { w.to_string() }
    }).collect::<Vec<_>>().join(" ")
}

pub fn read_log(store: &Store) -> Vec<Entry> {
    let v: Value = store.get(LOG_KEY).and_then(|s| serde_json::from_str(s).ok()).unwrap_or(Value::Null);
    let Value::Array(a) = v else { return vec![] };
    a.iter().filter_map(|e| Some(Entry {
        t: e.get("t")?.as_f64()?, kind: e.get("kind").and_then(|x| x.as_str()).unwrap_or("app").into(), msg: e.get("msg")?.as_str()?.into(),
        stack: e.get("stack").and_then(|x| x.as_str()).unwrap_or("").into(), n: e.get("n").and_then(|x| x.as_u64()).unwrap_or(1) as u32,
    })).collect()
}

fn write_log(store: &mut Store, log: &[Entry]) {
    let v: Vec<Value> = log.iter().map(|e| json!({"t": e.t, "kind": e.kind, "msg": e.msg, "stack": e.stack, "n": e.n})).collect();
    store.set(LOG_KEY, &Value::Array(v).to_string());
}

pub fn record(store: &mut Store, kind: &str, message: &str, stack: &str) {
    let now = now_ms();
    let msg = { let m = scrub(message); clip(if m.trim().is_empty() { "unknown error" } else { m.trim() }, 300) };
    let st = clip(&stack.lines().take(8).map(scrub).collect::<Vec<_>>().join("\n"), 1200);
    let mut log = read_log(store);
    match log.last_mut() {
        Some(l) if l.kind == kind && l.msg == msg && now - l.t < 60000.0 => { l.n += 1; l.t = now; }
        _ => log.push(Entry { t: now, kind: kind.into(), msg, stack: st, n: 1 }),
    }
    while log.len() > MAX { log.remove(0); }
    write_log(store, &log);
}

pub fn unseen(store: &Store) -> Vec<Entry> {
    let seen: f64 = store.get(SEEN_KEY).and_then(|s| s.parse().ok()).unwrap_or(0.0);
    read_log(store).into_iter().filter(|e| e.t > seen).collect()
}
pub fn mark_seen(store: &mut Store) { store.set(SEEN_KEY, &format!("{}", now_ms() as u64)); }
pub fn clear(store: &mut Store) { store.remove(LOG_KEY); store.remove(SEEN_KEY); }

/// "2026-12-12 01:17:03" in UTC
pub fn iso_time(ms: f64) -> String {
    let secs = (ms / 1000.0) as i64;
    let days = secs.div_euclid(86400);
    let rem = secs.rem_euclid(86400);
    // the "civil from days" algorithm by Howard Hinnant
    let z = days + 719468;
    let era = z.div_euclid(146097);
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = if m <= 2 { y + 1 } else { y };
    format!("{y:04}-{m:02}-{d:02} {:02}:{:02}:{:02}", rem / 3600, rem % 3600 / 60, rem % 60)
}

pub fn issue_text(log: &[Entry], version: &str, engine: &str) -> String {
    let mut l: Vec<String> = ["### What happened", "", "(Describe what you were doing.)", "", "### Error log", ""].iter().map(|s| s.to_string()).collect();
    for e in log.iter().rev().take(10) {
        l.push(format!("- {} [{}] {}{}", iso_time(e.t), e.kind, e.msg, if e.n > 1 { format!(" (x{})", e.n) } else { String::new() }));
        if !e.stack.is_empty() { l.push("  ```".into()); for x in e.stack.lines() { l.push(format!("  {x}")); } l.push("  ```".into()); }
    }
    l.push(String::new());
    l.push("### System".into());
    l.push(String::new());
    l.push(format!("- rsBase {version}"));
    l.push(format!("- {} {}", std::env::consts::OS, std::env::consts::ARCH));
    if !engine.is_empty() { l.push(format!("- {engine}")); }
    l.join("\n")
}

/// Writes a panic to the log before the app ends, because the release build aborts on a panic.
pub fn install_panic_hook() {
    let prev = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        let msg = if let Some(s) = info.payload().downcast_ref::<&str>() { s.to_string() } else if let Some(s) = info.payload().downcast_ref::<String>() { s.clone() } else { "panic".into() };
        let at = info.location().map(|l| format!("at {}:{}", l.file(), l.line())).unwrap_or_default();
        let mut store = Store::load();
        record(&mut store, "app", &msg, &at);
        Store::flush();
        prev(info);
    }));
}

// ------------------------------------------------------------------ backup

pub const BACKUP_FORMAT: &str = "rsbase-backup";
pub const BACKUP_VERSION: i64 = 1;
const MAX_BYTES: usize = 50 * 1024 * 1024;

pub fn is_own_key(k: &str) -> bool { k.starts_with("rs.") || k.starts_with("rsbase.") }

/// Everything rsBase stores: the keys of the store, and the settings as "rs.settings.v1"
pub fn collect_backup(store: &Store, settings_json: &str) -> Value {
    let mut keys = serde_json::Map::new();
    for k in store.keys() { if is_own_key(&k) { if let Some(v) = store.get(&k) { keys.insert(k.clone(), Value::String(v.to_string())); } } }
    keys.insert("rs.settings.v1".into(), Value::String(settings_json.to_string()));
    let created = { let s = iso_time(now_ms()); format!("{}T{}Z", &s[..10], &s[11..]) };
    json!({ "format": BACKUP_FORMAT, "version": BACKUP_VERSION, "created": created, "keys": keys })
}

pub struct Parsed { pub keys: BTreeMap<String, String>, pub created: String }

pub fn parse_backup(text: &str) -> Result<Parsed, String> {
    if text.trim().is_empty() { return Err(t("The file is empty.")); }
    if text.len() > MAX_BYTES { return Err(t("The file is too large for an rsBase backup.")); }
    let data: Value = serde_json::from_str(text).map_err(|_| t("This is not an rsBase backup (not valid JSON)."))?;
    let Some(Value::Object(km)) = data.get("keys") else { return Err(t("This is not an rsBase backup.")) };
    if data.get("format").and_then(|f| f.as_str()) != Some(BACKUP_FORMAT) { return Err(t("This is not an rsBase backup.")); }
    match data.get("version").and_then(|v| v.as_i64()) { Some(v) if v <= BACKUP_VERSION => {} _ => return Err(t("The backup was made by a newer rsBase. Update the app first.")) }
    let mut keys = BTreeMap::new();
    for (k, v) in km { if let Value::String(s) = v { if is_own_key(k) { keys.insert(k.clone(), s.clone()); } } }
    if keys.is_empty() { return Err(t("The backup holds no rsBase data.")); }
    Ok(Parsed { keys, created: data.get("created").and_then(|c| c.as_str()).unwrap_or("").to_string() })
}

pub fn describe_backup(keys: &BTreeMap<String, String>) -> String {
    let count = |k: &str| -> usize { match keys.get(k).and_then(|v| serde_json::from_str::<Value>(v).ok()) { Some(Value::Array(a)) => a.len(), Some(Value::Object(o)) => o.len(), _ => 0 } };
    let mut parts = vec![];
    if keys.contains_key("rs.settings.v1") { parts.push(t("settings")); }
    // the first repertoire, and the others with a number behind the key
    let reps: Vec<&String> = keys.iter().filter(|(k, _)| *k == "rsbase.repertoire" || k.starts_with("rsbase.repertoire.")).map(|(_, v)| v).collect();
    if !reps.is_empty() {
        let n: usize = reps.iter().filter_map(|r| serde_json::from_str::<Value>(r).ok()).map(|v| ["w", "b"].iter().map(|s| v.get(*s).and_then(|x| x.as_object()).map_or(0, |o| o.len())).sum::<usize>()).sum();
        let what = if reps.len() > 1 { tn("{n} repertoire", "{n} repertoires", reps.len() as i64, &[]) } else { t("repertoire") };
        parts.push(if n > 0 || reps.len() > 1 { format!("{what} ({})", tn("{n} position", "{n} positions", n as i64, &[])) } else { what });
    }
    if keys.contains_key("rsbase.puzzles") { let n = count("rsbase.puzzles"); parts.push(if n > 0 { tv("training puzzles ({n})", &[("n", &n.to_string())]) } else { t("training puzzles") }); }
    if keys.contains_key("rs.engines.v1") { parts.push(t("engine list")); }
    if keys.contains_key("rs.endgames.v1") { parts.push(t("endgame progress")); }
    if keys.contains_key("rs.puzzleSet.v1") || crate::app::DATA_FILES.iter().any(|f| keys.contains_key(f.0)) { parts.push(t("puzzle set progress")); }
    if keys.contains_key("rsbase.library") || keys.contains_key("rsbase.recent") { parts.push(t("database list")); }
    // the extra repertoires and the list of their names are counted above, and the history belongs to the puzzle set
    let named = crate::app::DATA_FILES.iter().filter(|f| keys.contains_key(f.0)).count() as i64 + keys.contains_key("rsbase.repertoires") as i64 + reps.len().saturating_sub(1) as i64;
    let other = keys.len() as i64 - parts.len() as i64 - named;
    if other > 0 { parts.push(tn("{n} other item", "{n} other items", other, &[])); }
    parts.join(", ")
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn scrub_and_time() {
        assert_eq!(scrub(r"Could not open C:\Users\me\games\a.pgn now"), "Could not open a.pgn now");
        assert_eq!(iso_time(0.0), "1970-01-01 00:00:00");
        assert_eq!(iso_time(1_797_027_332_394.0), "2026-12-11 22:15:32");
    }
    #[test]
    fn backup_roundtrip() {
        let text = r#"{"format":"rsbase-backup","version":1,"created":"x","keys":{"rs.settings.v1":"{}","rsbase.puzzles":"[1,2]","evil":"x"}}"#;
        let p = parse_backup(text).unwrap();
        assert_eq!(p.keys.len(), 2);
        assert!(parse_backup(r#"{"format":"rsbase-backup","version":9,"keys":{"rs.a":"1"}}"#).is_err());
        assert!(describe_backup(&p.keys).contains("(2)"));
        let text = r#"{"format":"rsbase-backup","version":1,"keys":{"rsbase.repertoire":"{\"w\":{\"a\":1},\"b\":{}}","rsbase.repertoire.2":"{\"w\":{},\"b\":{\"a\":1,\"b\":1}}","rsbase.repertoires":"{}"}}"#;
        assert_eq!(describe_backup(&parse_backup(text).unwrap().keys), "2 repertoires (3 positions)");
    }
}

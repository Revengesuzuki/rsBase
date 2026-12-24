// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! What the error report found out about a game, kept in a file, so that the same games always give the same findings
//! and only new games are searched. The key is made of the moves, the engine and the time per move. The file has one
//! line per game: "key<TAB>evaluations<TAB>lines of the positions around mistakes".

use std::collections::HashMap;
use std::io::Write;
use std::path::PathBuf;

use crate::commentary::Ev;
use crate::patterns::LINE_PLIES;

/// Above this size the older half of the file is dropped.
const MAX_BYTES: u64 = 16 << 20;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Entry {
    /// one for every position of the main line that was looked at, from White's point of view
    pub evals: Vec<Option<Ev>>,
    pub lines: HashMap<usize, Vec<String>>,
}

pub struct Cache { path: PathBuf, map: HashMap<u64, String> }

/// FNV-1a with 64 bits
pub fn hash(parts: &[&str]) -> u64 {
    let mut h: u64 = 0xcbf29ce484222325;
    for p in parts { for b in p.bytes().chain([0]) { h ^= b as u64; h = h.wrapping_mul(0x100000001b3); } }
    h
}

/// Stands for the engine file: another version has another size or date
pub fn engine_id(path: &str) -> String {
    let m = std::fs::metadata(path).ok();
    let time = m.as_ref().and_then(|m| m.modified().ok()).and_then(|x| x.duration_since(std::time::UNIX_EPOCH).ok()).map(|d| d.as_secs()).unwrap_or(0);
    format!("{path}|{}|{time}", m.map(|m| m.len()).unwrap_or(0))
}

fn write(e: &Entry) -> String {
    let ev: Vec<String> = e.evals.iter().map(|x| match x { Some(Ev { mate: Some(m), .. }) => format!("m{m}"), Some(Ev { cp: Some(c), .. }) => c.to_string(), _ => "-".into() }).collect();
    let mut keys: Vec<&usize> = e.lines.keys().collect();
    keys.sort();
    let l: Vec<String> = keys.into_iter().map(|k| format!("{k} {}", e.lines[k].iter().take(LINE_PLIES).cloned().collect::<Vec<_>>().join(" "))).collect();
    format!("{}\t{}", ev.join(","), l.join(";"))
}

fn read(s: &str) -> Option<Entry> {
    let (ev, l) = s.split_once('\t')?;
    let evals = ev.split(',').map(|x| {
        if x == "-" { return Some(None); }
        if let Some(m) = x.strip_prefix('m') { return m.parse().ok().map(|m| Some(Ev { cp: None, mate: Some(m) })); }
        x.parse().ok().map(|c| Some(Ev::cp(c)))
    }).collect::<Option<Vec<_>>>()?;
    let mut lines = HashMap::new();
    for x in l.split(';').filter(|x| !x.is_empty()) {
        let mut w = x.split(' ');
        lines.insert(w.next()?.parse().ok()?, w.map(str::to_string).collect());
    }
    Some(Entry { evals, lines })
}

impl Cache {
    pub fn open(path: PathBuf) -> Cache {
        let mut text = std::fs::read(&path).map(|b| String::from_utf8_lossy(&b).into_owned()).unwrap_or_default();
        if text.len() as u64 > MAX_BYTES {
            let half = text.len() / 2;
            let cut = text.bytes().skip(half).position(|b| b == b'\n').map(|i| half + i + 1).unwrap_or(text.len());
            text = text[cut..].to_string();
            let _ = crate::settings::write_atomic(&path, &text);
        }
        let map = text.lines().filter_map(|l| { let (k, v) = l.split_once('\t')?; Some((u64::from_str_radix(k, 16).ok()?, v.to_string())) }).collect();
        Cache { path, map }
    }
    /// What is known about a game with so many positions
    pub fn get(&self, key: u64, positions: usize) -> Option<Entry> { self.map.get(&key).and_then(|s| read(s)).filter(|e| e.evals.len() == positions) }
    /// A game that cannot be written is only searched again the next time, so an error is not reported.
    pub fn put(&mut self, key: u64, e: &Entry) {
        let s = write(e);
        if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(&self.path) { let _ = f.write_all(format!("{key:016x}\t{s}\n").as_bytes()); }
        self.map.insert(key, s);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn games_come_back_as_they_were() {
        let p = std::env::temp_dir().join(format!("rsbase-anacache-{}", std::process::id()));
        let _ = std::fs::remove_file(&p);
        let e = Entry { evals: vec![None, Some(Ev::cp(-35)), Some(Ev { cp: None, mate: Some(-3) })], lines: HashMap::from([(1, vec!["e2e4".to_string(), "e7e5".to_string()])]) };
        let key = hash(&["a", "b"]);
        assert_ne!(key, hash(&["ab"]));
        let mut c = Cache::open(p.clone());
        assert_eq!(c.get(key, 3), None);
        c.put(key, &e);
        // a line that was cut off when the computer went down does not matter
        std::fs::OpenOptions::new().append(true).open(&p).unwrap().write_all(b"00ff\tm").unwrap();
        let c = Cache::open(p.clone());
        assert_eq!(c.get(key, 3), Some(e));
        assert_eq!(c.get(key, 4), None);
        assert_eq!(c.get(0xff, 1), None);
        let _ = std::fs::remove_file(p);
    }
}

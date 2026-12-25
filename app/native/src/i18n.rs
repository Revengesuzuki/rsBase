// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The language of the interface. The English text is the key: t("Flip board") returns the translation in the chosen
//! language, or the English text itself when there is none. {name} in a text is replaced from vars. The language is
//! chosen once at the start, so a change in the settings takes effect after a restart.

use std::collections::HashMap;
use std::sync::OnceLock;

use serde_json::Value;

pub struct Lang { pub code: &'static str, pub name: &'static str, pub review: bool }
pub const LANGUAGES: [Lang; 10] = [
    Lang { code: "en", name: "English", review: true },
    Lang { code: "tr", name: "Türkçe", review: true },
    Lang { code: "es", name: "Español", review: false },
    Lang { code: "de", name: "Deutsch", review: false },
    Lang { code: "fr", name: "Français", review: false },
    Lang { code: "ru", name: "Русский", review: false },
    Lang { code: "pt-BR", name: "Português (Brasil)", review: false },
    Lang { code: "hi", name: "हिन्दी", review: false },
    Lang { code: "id", name: "Bahasa Indonesia", review: false },
    Lang { code: "fil", name: "Filipino", review: false },
];

enum Entry { One(String), Forms(Vec<String>) }

struct Dict { lang: String, map: HashMap<String, Entry> }

static DICT: OnceLock<Dict> = OnceLock::new();

pub(crate) fn raw(code: &str) -> Option<&'static str> {
    Some(match code {
        "tr" => include_str!("../assets/i18n/tr.json"),
        "es" => include_str!("../assets/i18n/es.json"),
        "de" => include_str!("../assets/i18n/de.json"),
        "fr" => include_str!("../assets/i18n/fr.json"),
        "ru" => include_str!("../assets/i18n/ru.json"),
        "pt-BR" => include_str!("../assets/i18n/pt-BR.json"),
        "hi" => include_str!("../assets/i18n/hi.json"),
        "id" => include_str!("../assets/i18n/id.json"),
        "fil" => include_str!("../assets/i18n/fil.json"),
        _ => return None,
    })
}

/// An empty setting means the language of the system.
pub fn pick_language(saved: &str, system: &str) -> String {
    if !saved.is_empty() && (saved == "en" || raw(saved).is_some()) { return saved.to_string(); }
    let s = system.to_lowercase();
    if s.starts_with("pt") { return "pt-BR".into(); }
    let base = s.split(['-', '_', '.']).next().unwrap_or("");
    // Windows and glibc name Filipino "fil"; older systems still say "tl" (Tagalog)
    let base = if base == "tl" { "fil" } else { base };
    if raw(base).is_some() { base.to_string() } else { "en".into() }
}

pub fn system_language() -> String {
    for k in ["LC_ALL", "LC_MESSAGES", "LANG"] {
        if let Ok(v) = std::env::var(k) { if !v.is_empty() && v != "C" && v != "POSIX" { return v; } }
    }
    #[cfg(windows)]
    {
        // the name of the user's locale ("tr-TR"), straight from Windows
        #[link(name = "kernel32")]
        extern "system" { fn GetUserDefaultLocaleName(name: *mut u16, len: i32) -> i32; }
        let mut buf = [0u16; 85];
        let n = unsafe { GetUserDefaultLocaleName(buf.as_mut_ptr(), buf.len() as i32) };
        if n > 1 { return String::from_utf16_lossy(&buf[..(n - 1) as usize]); }
    }
    // an app started from the Finder has none of the variables above
    #[cfg(target_os = "macos")]
    if let Ok(o) = std::process::Command::new("/usr/bin/defaults").args(["read", "-g", "AppleLanguages"]).output() {
        if let Some(l) = String::from_utf8_lossy(&o.stdout).split('"').nth(1) { return l.to_string(); }   // ( "tr-TR", "en-US" )
    }
    "en".into()
}

pub fn init(code: &str) {
    let mut map = HashMap::new();
    if let Some(txt) = raw(code) {
        if let Ok(Value::Object(o)) = serde_json::from_str::<Value>(txt) {
            for (k, v) in o {
                match v {
                    Value::String(s) => { map.insert(k, Entry::One(s)); }
                    Value::Array(a) => { map.insert(k, Entry::Forms(a.into_iter().filter_map(|x| x.as_str().map(String::from)).collect())); }
                    _ => {}
                }
            }
        }
    }
    let _ = DICT.set(Dict { lang: code.to_string(), map });
}

/// Every text of the interface with its translation (each form of a plural separately), for the check in overflow.rs
pub fn entries() -> Vec<(String, String)> {
    if let Some(d) = DICT.get().filter(|d| !d.map.is_empty()) {
        return d.map.iter().flat_map(|(k, e)| match e { Entry::One(s) => vec![(k.clone(), s.clone())], Entry::Forms(f) => f.iter().map(|s| (k.clone(), s.clone())).collect() }).collect();
    }
    // English has no file of its own; its texts are the keys of the others
    match serde_json::from_str::<Value>(raw("tr").unwrap_or("{}")) { Ok(Value::Object(o)) => o.into_iter().map(|(k, _)| (k.clone(), k)).collect(), _ => vec![] }
}

pub fn lang() -> &'static str { DICT.get().map(|d| d.lang.as_str()).unwrap_or("en") }

/// rsengine ends every sentence with '.', and the code that splits its texts into sentences relies on that. Hindi is
/// written with the danda, so a text is passed through here just before it is shown or stored as a comment.
pub fn stops(s: String) -> String { if lang() == "hi" { danda(&s) } else { s } }

/// The sign that ends a sentence the app puts together itself
pub fn stop() -> &'static str { if lang() == "hi" { "।" } else { "." } }

/// '.' at the end of a sentence becomes '।'. The dots of a move number ("12.Nf3", "12...Nf6") and of a score ("+0.28")
/// have a letter, a digit or another dot after them and stay.
fn danda(s: &str) -> String {
    let c: Vec<char> = s.chars().collect();
    let mut out = String::with_capacity(s.len() + 8);
    for (i, &ch) in c.iter().enumerate() {
        let end = match c.get(i + 1) { None => true, Some(n) => n.is_whitespace() || matches!(n, ')' | '"' | '\u{1d}' | '\u{1e}' | '\u{1f}') };
        let after_dot = i > 0 && c[i - 1] == '.';
        out.push(if ch == '.' && end && !after_dot { '।' } else { ch });
    }
    out
}

fn fill(mut s: String, vars: &[(&str, &str)]) -> String {
    for (k, v) in vars { s = s.replace(&format!("{{{k}}}"), v); }
    s
}

pub fn t(text: &str) -> String {
    keys(match DICT.get().and_then(|d| d.map.get(text)) { Some(Entry::One(s)) => s.clone(), _ => text.to_string() })
}
/// {message} stands for the reason of an error, which the database core writes in English.
pub fn tv(text: &str, vars: &[(&str, &str)]) -> String {
    match vars { [("message", m)] => fill(t(text), &[("message", &t_err(m))]), _ => fill(t(text), vars) }
}

/// The names of the keys as they stand on the keyboard of the system. The texts and the saved shortcuts say Ctrl and
/// Alt; both Ctrl and Cmd work on a Mac, and Cmd is the one that people expect there.
pub fn keys(s: String) -> String { if cfg!(target_os = "macos") { mac_keys(&s) } else { s } }

/// "Ctrl+Alt+C" becomes "Cmd+Option+C". macOS keeps Cmd+Tab and Cmd+Space for itself, so these two stay Ctrl.
fn mac_keys(s: &str) -> String {
    if !["Ctrl", "Strg", "Alt"].iter().any(|k| s.contains(k)) { return s.to_string(); }
    let mut out = String::with_capacity(s.len() + 8);
    let mut rest = s;
    let mut word_before = false;
    while let Some(c) = rest.chars().next() {
        let name = if word_before { None } else { ["Ctrl", "Strg", "Alt"].into_iter().find(|k| rest.starts_with(k) && !rest[k.len()..].starts_with(char::is_alphabetic)) };
        if let Some(k) = name {
            let combo = rest.split([' ', ')', ',', '.', ';', '\n']).next().unwrap_or("");
            let last = combo.rsplit('+').next().unwrap_or("");
            let own = ["Tab", "Space", "Leertaste", "Espacio", "Espace", "Espaço", "Spasi", "Boşluk", "Пробел", "स्पेस"].contains(&last);
            out += match k { "Alt" => "Option", _ if own => "Ctrl", _ => "Cmd" };
            rest = &rest[k.len()..];
            word_before = true;
        } else {
            out.push(c);
            rest = &rest[c.len_utf8()..];
            word_before = c.is_alphanumeric();
        }
    }
    out
}

/// Translates an error message that was made in English ("Could not save: <system text>"). The part before ": " is
/// looked up as "<part>: {e}", and the system's own text after it stays as it is.
pub fn t_err(msg: &str) -> String {
    if let Some(i) = msg.find(": ") {
        let key = format!("{}: {{e}}", &msg[..i]);
        if DICT.get().is_some_and(|d| d.map.contains_key(&key)) { return tv(&key, &[("e", &msg[i + 2..])]); }
    }
    t(msg)
}

/// What went wrong with a file, in the language of the app. Rare errors keep the text of the system.
pub fn io_err(e: &std::io::Error) -> String {
    use std::io::ErrorKind as K;
    match e.kind() {
        K::NotFound => t("The file or folder is not there"),
        K::PermissionDenied | K::ReadOnlyFilesystem => t("No permission for this file or folder"),
        K::IsADirectory => t("This is a folder. Pick a file in it."),
        K::StorageFull => t("The disk is full"),
        _ => e.to_string(),
    }
}

/// Why a file cannot be read, or None if it can. Linux opens a folder without an error, Windows calls it a missing
/// permission, so folders are looked at first.
pub fn why_unreadable(p: &std::path::Path) -> Option<String> {
    if p.is_dir() { return Some(io_err(&std::io::ErrorKind::IsADirectory.into())); }
    std::fs::File::open(p).err().map(|e| io_err(&e))
}

pub fn plural_index(n: i64) -> usize {
    match lang() {
        "tr" | "id" | "fil" => 0,
        "ru" => {
            let (m10, m100) = (n % 10, n % 100);
            if m10 == 1 && m100 != 11 { 0 } else if (2..=4).contains(&m10) && !(12..=14).contains(&m100) { 1 } else { 2 }
        }
        "fr" | "pt-BR" | "hi" => if n < 2 { 0 } else { 1 },
        _ => if n == 1 { 0 } else { 1 },
    }
}

/// Singular or plural: tn("{n} game", "{n} games", 3)
pub fn tn(one: &str, other: &str, n: i64, vars: &[(&str, &str)]) -> String {
    let s = match DICT.get().and_then(|d| d.map.get(one)) {
        Some(Entry::Forms(f)) if !f.is_empty() => f[plural_index(n).min(f.len() - 1)].clone(),
        _ => if n == 1 { one.to_string() } else { other.to_string() },
    };
    fill(keys(s).replace("{n}", &format_int(n)), vars)
}

/// A percentage as the language writes it
pub fn pct(v: i64) -> String { pct_in(lang(), &v.to_string()) }

/// A percentage with one decimal
pub fn pct1(v: f64) -> String { pct_in(lang(), &num(v, 1)) }

/// The sign stands in front in Turkish and after a space in German and French.
fn pct_in(lang: &str, v: &str) -> String { match lang { "tr" => format!("%{v}"), "de" | "fr" => format!("{v}\u{a0}%"), _ => format!("{v}%") } }

/// A number with a fixed number of decimals, to be read by the user. PGN, FEN, UCI and saved data always have a point.
pub fn num(v: f64, places: usize) -> String { decimal(&format!("{v:.places$}")) }

/// A short time on a button: "0.5 s"
pub fn seconds(ms: u64) -> String { tv("{n} s", &[("n", &num(ms as f64 / 1000.0, (ms % 1000 != 0) as usize))]) }

/// The decimal sign of the language in a number that was written with a point
pub fn decimal(s: &str) -> String { decimal_in(lang(), s) }

fn decimal_in(lang: &str, s: &str) -> String { if matches!(lang, "tr" | "de" | "es" | "fr" | "pt-BR" | "ru" | "id") { s.replace('.', ",") } else { s.to_string() } }

/// The same for the scores inside a sentence of rsengine: "Equal (+0.28)." Nothing else in it changes.
pub fn scores(s: String) -> String { scores_in(lang(), &s) }

/// Does the number whose point is at `i` begin a word? "(+0", "0" do, "2024.01" of a date does not.
fn s_start(c: &[char], i: usize) -> bool {
    let first = c[..i].iter().rposition(|x| !x.is_ascii_digit());
    first.is_none_or(|k| c[k] != '.' && !c[k].is_alphanumeric())
}

fn scores_in(lang: &str, s: &str) -> String {
    let c: Vec<char> = s.chars().collect();
    let digit = |i: usize| c.get(i).is_some_and(char::is_ascii_digit);
    let sep = decimal_in(lang, ".");
    let mut out = String::with_capacity(s.len());
    for (i, &ch) in c.iter().enumerate() {
        // a point with a digit before it and exactly two after it; a move number has a letter after its point, a date two points
        if ch == '.' && i > 0 && digit(i - 1) && digit(i + 1) && digit(i + 2) && !digit(i + 3) && !(c.get(i + 3) == Some(&'.') && digit(i + 4)) && s_start(&c, i) { out.push_str(&sep); } else { out.push(ch); }
    }
    out
}

/// A number with the thousands separators of the language
pub fn format_int(n: i64) -> String {
    if lang() == "hi" { return indian_int(n); }
    let sep = match lang() { "en" | "fil" => ",", "de" | "tr" | "es" | "pt-BR" | "id" => ".", "fr" => "\u{202f}", _ => "\u{a0}" };
    let s = n.abs().to_string();
    let mut out = String::new();
    for (i, c) in s.chars().enumerate() {
        if i > 0 && (s.len() - i) % 3 == 0 && !(lang() == "es" && s.len() <= 4) { out.push_str(sep); }
        out.push(c);
    }
    if n < 0 { format!("-{out}") } else { out }
}

/// Indian grouping: the last three digits, then pairs (2,86,060)
fn indian_int(n: i64) -> String {
    let s = n.abs().to_string();
    let mut out = String::new();
    for (i, c) in s.chars().enumerate() {
        let left = s.len() - i;
        if i > 0 && (left == 3 || (left > 3 && left % 2 == 1)) { out.push(','); }
        out.push(c);
    }
    if n < 0 { format!("-{out}") } else { out }
}

/// The piece letters shown in the notation: king, queen, rook, bishop, knight. PGN files always use K Q R B N.
pub fn piece_letters() -> [&'static str; 5] { letters_for(lang()) }

/// King, queen, rook, bishop and knight as a language writes them in a move
fn letters_for(lang: &str) -> [&'static str; 5] {
    match lang {
        "tr" => ["Ş", "V", "K", "F", "A"],
        "es" => ["R", "D", "T", "A", "C"],
        "de" => ["K", "D", "T", "L", "S"],
        "fr" => ["R", "D", "T", "F", "C"],
        "ru" => ["Кр", "Ф", "Л", "С", "К"],
        "pt-BR" => ["R", "D", "T", "B", "C"],
        _ => ["K", "Q", "R", "B", "N"],
    }
}

/// SAN with the piece letters of the language; the stored move stays English.
pub fn local_san(san: &str) -> String { san_with(san, &piece_letters()) }

fn san_with(san: &str, l: &[&str; 5]) -> String {
    // English, Indonesian, Hindi and Filipino write the moves with the English letters. German also has K for the king, so the
    // king's letter alone does not tell.
    if *l == ["K", "Q", "R", "B", "N"] { return san.to_string(); }
    san.chars().map(|c| match c {
        'K' => l[0].to_string(), 'Q' => l[1].to_string(), 'R' => l[2].to_string(), 'B' => l[3].to_string(), 'N' => l[4].to_string(),
        x => x.to_string(),
    }).collect()
}

/// A label inside a sentence. German nouns keep their capital letter.
pub fn mid_sentence(s: &str) -> String { if lang() == "de" { s.to_string() } else { s.to_lowercase() } }

/// The words to show for the reason why a game ended, which is stored in English (PGN Termination)
pub fn reason_text(r: &str) -> String {
    match r {
        "checkmate" | "stalemate" | "resignation" | "agreement" | "insufficient material" | "50-move rule" | "threefold repetition" | "time forfeit" | "adjudicated (level)" | "engine returned no move" => t(r),
        _ => {
            if let Some(s) = r.strip_prefix("adjudicated (").and_then(|x| x.strip_suffix(')')) { return tv("adjudicated ({score})", &[("score", &decimal(s))]); }
            if let Some(n) = r.strip_suffix("-move limit") { if n.chars().all(|c| c.is_ascii_digit()) { return tv("{n}-move limit", &[("n", n)]); } }
            if let Some(n) = r.strip_suffix("-ply limit") { if n.chars().all(|c| c.is_ascii_digit()) { return tv("{n}-ply limit", &[("n", n)]); } }
            if let Some(m) = r.strip_prefix("illegal move ") { if !m.contains(' ') { return tv("illegal move {move}", &[("move", m)]); } }
            t(r)
        }
    }
}

/// The texts name files as on Windows; on other systems a path has "/" and a program no ".exe".
pub fn file_names(text: String) -> String { if cfg!(windows) { text } else { unix_names(&text) } }
fn unix_names(text: &str) -> String { text.replace('\\', "/").replace(".exe", "") }

#[cfg(test)]
mod tests {
    #[test]
    fn file_names_of_other_systems() {
        assert_eq!(super::unix_names(r"tablebases\syzygy; rsengine.exe."), "tablebases/syzygy; rsengine.");
    }

    /// The reasons reach reason_text as data, so the test that looks for t("...") does not see them.
    #[test]
    fn every_reason_for_the_end_of_a_game_is_translated() {
        let mut reasons = vec!["checkmate", "stalemate", "insufficient material", "50-move rule", "threefold repetition", "engine returned no move", "illegal move {move}"];
        for src in [include_str!("app/play.rs"), include_str!("app/matches.rs")] {
            let code = src.split("\nmod tests").next().unwrap();
            for call in ["finish_play(", "end_match_game("] {
                for part in code.split(call).skip(1) {
                    let text = part.split(';').next().unwrap();
                    reasons.extend(text.split('"').skip(1).step_by(2).filter(|x| x.len() > 7 && !x.contains(['{', '(']) && !x.ends_with("-ply limit")));
                }
            }
            reasons.extend(code.lines().filter(|l| l.contains("flag = Some(")).flat_map(|l| l.split('"').skip(1).step_by(2)).filter(|x| x.len() > 7));
        }
        assert!(reasons.contains(&"time forfeit, the opponent has only a king") && reasons.contains(&"resignation") && reasons.contains(&"agreement"));
        for l in ["tr", "de", "es", "fr", "pt-BR", "ru", "hi", "id", "fil"] {
            let d: serde_json::Value = serde_json::from_str(super::raw(l).unwrap()).unwrap();
            for r in &reasons { assert!(d.get(r).is_some(), "{l}: {r}"); }
        }
    }

    #[test]
    fn hindi_sentences_end_with_a_danda() {
        assert_eq!(super::danda("12.Nf3 e5 का प्यादा जीतता है. यह साथ ही शह देता है."), "12.Nf3 e5 का प्यादा जीतता है। यह साथ ही शह देता है।");
        assert_eq!(super::danda("12...Nf6 के बाद सफ़ेद थोड़ा बेहतर है (+0.28)."), "12...Nf6 के बाद सफ़ेद थोड़ा बेहतर है (+0.28)।");
        assert_eq!(super::danda("इससे बेहतर था 14.Qg4 (14.Qg4 g6 15.Bxf8)."), "इससे बेहतर था 14.Qg4 (14.Qg4 g6 15.Bxf8)।");
        assert_eq!(super::danda("सफ़ेद के पास पास्ड प्यादा है e4."), "सफ़ेद के पास पास्ड प्यादा है e4।");
    }

    use super::*;

    #[test]
    fn moves_in_the_letters_of_the_language() {
        let san = |m: &str, lang: &str| san_with(m, &letters_for(lang));
        // German shares the K with English and nothing else
        assert_eq!((san("Nxe5+", "de"), san("Qd4", "de"), san("Rfe1", "de"), san("Bb5", "de"), san("Kd2", "de"), san("e8=Q#", "de")), ("Sxe5+".into(), "Dd4".into(), "Tfe1".into(), "Lb5".into(), "Kd2".into(), "e8=D#".into()));
        assert_eq!((san("Nf3", "tr"), san("Kd2", "ru"), san("Nf3", "ru"), san("O-O-O", "fr")), ("Af3".to_string(), "Крd2".to_string(), "Кf3".to_string(), "O-O-O".to_string()));
        for lang in ["en", "id", "hi", "fil", ""] { assert_eq!(san("Nxe5+", lang), "Nxe5+"); }
    }

    /// Reads a Rust string literal that starts right after its opening quote. None for a raw or broken one.
    fn literal(s: &str) -> Option<String> {
        let mut out = String::new();
        let mut it = s.chars();
        while let Some(c) = it.next() {
            match c {
                '"' => return Some(out),
                '\\' => match it.next()? {
                    'n' => out.push('\n'), 't' => out.push('\t'), '\\' => out.push('\\'), '"' => out.push('"'), '\'' => out.push('\''),
                    'u' => {
                        let rest: String = it.by_ref().take_while(|&x| x != '}').collect();
                        out.push(char::from_u32(u32::from_str_radix(rest.trim_start_matches('{'), 16).ok()?)?);
                    }
                    _ => return None,
                },
                _ => out.push(c),
            }
        }
        None
    }

    /// Every English text that the interface looks up: t("…"), tv("…", …), tn("…", …), and the error messages made
    /// with Err("…") or format!("…: {e}") that the screens pass through t_err
    fn ui_keys() -> Vec<(String, String)> {
        let mut keys = vec![];
        let mut stack = vec![std::path::PathBuf::from(concat!(env!("CARGO_MANIFEST_DIR"), "/src"))];
        while let Some(dir) = stack.pop() {
            for e in std::fs::read_dir(&dir).unwrap().flatten() {
                let p = e.path();
                if p.is_dir() { stack.push(p); continue; }
                if p.extension().and_then(|x| x.to_str()) != Some("rs") { continue; }
                let text = std::fs::read_to_string(&p).unwrap();
                // a single test helper may stand in the middle of a file
                let code = text.split("\n#[cfg(test)]\nmod tests").next().unwrap_or("");
                let file = p.file_name().unwrap().to_string_lossy().to_string();
                let b = code.as_bytes();
                for pat in ["t(\"", "tv(\"", "tn(\"", "Err(\"", "ok_or(\"", "map_err(|_| \"", "Failed(\"", "Err(format!(\"", "Failed(format!(\"", "map_err(|e| format!(\""] {
                    let mut from = 0;
                    while let Some(i) = code[from..].find(pat) {
                        let at = from + i;
                        from = at + pat.len();
                        if pat.starts_with('t') && at > 0 && (b[at - 1].is_ascii_alphanumeric() || b[at - 1] == b'_' || b[at - 1] == b'.' || b[at - 1] == b':') { continue; }
                        let Some(lit) = literal(&code[from..]) else { continue };
                        let key = if pat.starts_with('t') { lit } else {
                            if !lit.starts_with(|c: char| c.is_ascii_uppercase()) { continue; }
                            match (pat.contains("format"), lit.find(": {")) { (true, Some(i)) => format!("{}: {{e}}", &lit[..i]), _ => lit }
                        };
                        keys.push((key, file.clone()));
                    }
                }
            }
        }
        keys
    }

    #[test]
    fn numbers_are_written_as_the_language_does() {
        let of = |l| (decimal_in(l, "81.2"), pct_in(l, "52"), scores_in(l, "Equal (+0.28)."));
        let s = |a: &str, b: &str, c: &str| (a.to_string(), b.to_string(), c.to_string());
        assert_eq!(of("en"), s("81.2", "52%", "Equal (+0.28)."));
        assert_eq!(of("tr"), s("81,2", "%52", "Equal (+0,28)."));
        assert_eq!(of("de"), s("81,2", "52\u{a0}%", "Equal (+0,28)."));
        for l in ["es", "pt-BR", "ru", "id"] { assert_eq!(of(l), s("81,2", "52%", "Equal (+0,28)."), "{l}"); }
        for l in ["hi", "fil"] { assert_eq!(of(l).0, "81.2", "{l}"); }
        // moves, dates and other numbers inside a sentence stay
        for x in ["12.Nf3 and 12...Nf6 (#3).", "2024.01.28", "In 2024.", "rsengine 1.0", "1.234"] { assert_eq!(scores_in("de", x), x); }
        assert_eq!(scores_in("de", "−0.40 → +12.05, 0.00."), "−0,40 → +12,05, 0,00.");
    }

    /// The errors of the database core that a user can meet: an import, the puzzle file, the titled players'
    /// games and saving. A path or a reason after ": " is left as it is.
    #[test]
    fn the_errors_of_the_database_core_are_translated() {
        let dir = concat!(env!("CARGO_MANIFEST_DIR"), "/../../engine/src/db/");
        let mut keys: Vec<String> = vec![];
        for f in ["cbimport.cpp", "scidimport.cpp", "pgnpack.cpp", "unpack.cpp", "puzzles.cpp", "titled.cpp", "rsdb.cpp"] {
            let code = std::fs::read_to_string(format!("{dir}{f}")).unwrap();
            for pat in ["err = \"", "end_err(id, \"", "DAMAGED = \""] {
                for part in code.split(pat).skip(1) {
                    let Some((lit, _)) = part.split_once('"') else { continue };
                    // the core's own terms for a wrong request from another program start with a small letter
                    if !lit.starts_with(|c: char| c.is_ascii_uppercase()) || PROTOCOL.iter().any(|x| lit.starts_with(x)) { continue; }
                    keys.push(match lit.strip_suffix(": ") { Some(x) => format!("{x}: {{e}}"), None => lit.to_string() });
                }
            }
        }
        const PROTOCOL: [&str; 9] = ["Invalid", "Unknown", "A manoeuvre", "A side has", "The piece placement", "This computer", "No such move", "No puzzle", "Cannot write "];
        keys.sort();
        keys.dedup();
        assert!(keys.len() > 40, "found only {}", keys.len());
        let mut missing = vec![];
        for l in LANGUAGES.iter().filter(|l| l.code != "en") {
            let Ok(Value::Object(o)) = serde_json::from_str::<Value>(raw(l.code).unwrap()) else { panic!("{} does not parse", l.code) };
            for k in &keys { if !o.contains_key(k) { missing.push(format!("{}: {k:?}", l.code)); } }
        }
        assert!(missing.is_empty(), "{} errors without a translation:\n{}", missing.len(), missing.join("\n"));
    }

    #[test]
    fn every_ui_text_is_translated() {
        let keys = ui_keys();
        assert!(keys.len() > 1000, "found only {} texts; the scan is broken", keys.len());
        let mut missing = vec![];
        for l in LANGUAGES.iter().filter(|l| l.code != "en") {
            let Ok(Value::Object(o)) = serde_json::from_str::<Value>(raw(l.code).unwrap()) else { panic!("{} does not parse", l.code) };
            for (k, f) in &keys { if !o.contains_key(k) { missing.push(format!("{}: {k:?} ({f})", l.code)); } }
        }
        missing.sort();
        missing.dedup();
        assert!(missing.is_empty(), "{} texts without a translation:\n{}", missing.len(), missing.join("\n"));
    }

    /// The themes in the shipped Puzzles.rspz (73). Each one that is shown needs a label in every language and a
    /// place in the menu.
    #[test]
    fn every_puzzle_theme_has_a_label() {
        const FILE_THEMES: &str = "crushing hangingPiece long middlegame advantage endgame short rookEndgame fork mate mateIn2 operaMate master interference kingsideAttack veryLong exposedKing skewer mateIn1 oneMove opening discoveredAttack sacrifice quietMove bishopEndgame deflection pin morphysMate smotheredMate advancedPawn attraction promotion mateIn3 masterVsMaster superGM cornerMate defensiveMove backRankMate queenEndgame queenRookEndgame clearance enPassant pawnEndgame knightEndgame queensideAttack pillsburysMate attackingF2F7 trappedPiece hookMate intermezzo discoveredCheck xRayAttack capturingDefender swallowstailMate doubleCheck arabianMate zugzwang mateIn4 epauletteMate vukovicMate equality dovetailMate triangleMate balestraMate killBoxMate anastasiaMate blindSwineMate collinearMove castling bodenMate doubleBishopMate mateIn5 underPromotion";
        let words = crate::trainlogic::THEME_WORDS;
        let mut bad = vec![];
        for k in FILE_THEMES.split(' ') {
            let Some((_, w)) = words.iter().find(|(x, _)| *x == k) else { bad.push(format!("no label: {k}")); continue };
            for l in LANGUAGES.iter().filter(|l| l.code != "en") {
                let Ok(Value::Object(o)) = serde_json::from_str::<Value>(raw(l.code).unwrap()) else { panic!() };
                if !o.contains_key(*w) { bad.push(format!("{}: {w}", l.code)); }
            }
            let shown = crate::trainlogic::theme_options(&[(k.to_string(), 100)]);
            if !crate::trainlogic::HIDDEN_THEMES.contains(&k) && shown.is_empty() { bad.push(format!("not offered: {k}")); }
        }
        assert!(bad.is_empty(), "{}", bad.join("\n"));
        let all: Vec<(String, u64)> = FILE_THEMES.split(' ').map(|k| (k.to_string(), 100)).collect();
        let order = crate::trainlogic::theme_options(&all);
        assert_eq!(order[0].0, "fork");
        assert!(order.iter().position(|x| x.0 == "anastasiaMate") < order.iter().position(|x| x.0 == "opening"), "the named mates sit with the mates");
    }

    #[test]
    fn translations_keep_their_placeholders() {
        let names = |s: &str| { let mut v: Vec<String> = s.split('{').skip(1).filter_map(|x| x.split_once('}').map(|y| y.0.to_string())).collect(); v.sort(); v.dedup(); v };
        let mut bad = vec![];
        for l in LANGUAGES.iter().filter(|l| l.code != "en") {
            let Ok(Value::Object(o)) = serde_json::from_str::<Value>(raw(l.code).unwrap()) else { panic!() };
            for (k, v) in &o {
                let want = names(k);
                let forms: Vec<String> = match v { Value::String(s) => vec![s.clone()], Value::Array(a) => a.iter().filter_map(|x| x.as_str().map(String::from)).collect(), _ => vec![] };
                for f in forms {
                    // a plural form may leave out {n} ("one game"); all other placeholders must stay
                    let got: Vec<String> = names(&f);
                    let lost: Vec<&String> = want.iter().filter(|w| !got.contains(w) && !(v.is_array() && *w == "n")).collect();
                    let extra: Vec<&String> = got.iter().filter(|g| !want.contains(g)).collect();
                    if !lost.is_empty() || !extra.is_empty() { bad.push(format!("{}: {k:?} -> {f:?}", l.code)); }
                }
            }
        }
        assert!(bad.is_empty(), "{} translations change the placeholders:\n{}", bad.len(), bad.join("\n"));
    }

    #[test]
    fn the_system_language_picks_the_interface() {
        assert_eq!((pick_language("", "fil-PH"), pick_language("", "fil_PH.UTF-8"), pick_language("", "tl_PH"), pick_language("", "tl")), ("fil".to_string(), "fil".to_string(), "fil".to_string(), "fil".to_string()));
        assert_eq!((pick_language("", "id_ID.UTF-8"), pick_language("", "hi-IN"), pick_language("", "pt_PT"), pick_language("", "ja_JP"), pick_language("de", "fil-PH")), ("id".to_string(), "hi".to_string(), "pt-BR".to_string(), "en".to_string(), "de".to_string()));
    }

    #[test]
    fn a_mac_names_its_own_keys() {
        for (a, b) in [("Ctrl+Alt+C", "Cmd+Option+C"), ("Ctrl+Tab  /  Ctrl+Shift+Tab", "Ctrl+Tab  /  Ctrl+Shift+Tab"), ("Ctrl+Space", "Ctrl+Space"), ("Shift+0 / Alt+0", "Shift+0 / Option+0"),
            ("Schließen (Strg+W)", "Schließen (Cmd+W)"), ("Strg+Z holt die Partie zurück.", "Cmd+Z holt die Partie zurück."), ("Alternativen", "Alternativen"), ("Alt satır", "Option satır"), ("F10 / Ctrl+F10", "F10 / Cmd+F10")] {
            assert_eq!(mac_keys(a), b);
        }
    }

    #[test]
    fn indian_grouping() {
        assert_eq!((indian_int(999), indian_int(1000), indian_int(286060), indian_int(-12345678)), ("999".into(), "1,000".into(), "2,86,060".into(), "-1,23,45,678".into()));
    }

    #[test]
    fn t_err_keeps_the_system_text() {
        assert_eq!(t_err("Could not save: disk full"), "Could not save: disk full");
        assert_eq!(t_err("Invalid user name"), "Invalid user name");
    }
}

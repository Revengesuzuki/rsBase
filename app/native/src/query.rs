// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The typed search terms of the search field over the game list, such as `white:carlsen eco:B90-B99 elo:>2600`.
//! A term is a name, a colon and a value without a space between them; a value with spaces stands in quotation marks.
//! Every term becomes a field of the search mask (pattern::Mask), so the core has one filter and no second one.
//!
//! How the terms and the mask agree: both are applied (AND). merge() joins them into one mask, and that joined mask is
//! what the core, the labels over the list and the dialog use. Where the core cannot express both at once, the term is
//! refused with a message. When the mask is changed by mouse, the typed terms move into it first (terms_to_mask in
//! app/terms.rs).
//!
//! The rest of the text is searched as before. A text without any colon is passed on unchanged.

use crate::i18n::{t, tv};
use crate::pattern::{self as pat, Mask, MEDALS, SPEEDS};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Field { White, Black, Player, Event, Result, Eco, Year, Elo, BothElo, Moves, Speed, Medal }

/// The names in the text. The first name of a field is the one that messages show.
const FIELDS: [(&str, Field); 12] = [("white", Field::White), ("black", Field::Black), ("player", Field::Player), ("event", Field::Event), ("result", Field::Result),
    ("eco", Field::Eco), ("year", Field::Year), ("elo", Field::Elo), ("bothelo", Field::BothElo), ("moves", Field::Moves), ("speed", Field::Speed), ("medal", Field::Medal)];

/// The results as the core writes them; the index is the one of the result menu
const RESULTS: [&str; 4] = ["", "1-0", "0-1", "1/2-1/2"];

/// What a text says: the plain words, and the terms as a mask and a result (0 = any)
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Typed { pub plain: String, pub mask: Mask, pub result: usize, terms: Vec<(Field, String)> }

impl Typed {
    pub fn has_terms(&self) -> bool { !self.terms.is_empty() }
    fn raw(&self, f: &[Field]) -> String { self.terms.iter().find(|x| f.contains(&x.0)).map(|x| x.1.clone()).unwrap_or_default() }
}

#[derive(Debug, PartialEq)]
enum Kind { Plain, Term(Field), Unknown(String), Open }

/// A piece of the text: as typed, and the words or the value without the quotation marks
#[derive(Debug)]
struct Tok { raw: String, value: String, quoted: bool, kind: Kind }

fn opens(c: char) -> bool { matches!(c, '"' | '“' | '„' | '”' | '«') }
fn closes(c: char) -> bool { matches!(c, '"' | '“' | '”' | '»') }

fn scan(text: &str) -> Vec<Tok> {
    let c: Vec<char> = text.chars().collect();
    let mut out = vec![];
    let mut i = 0;
    while i < c.len() {
        if c[i].is_whitespace() { i += 1; continue; }
        let start = i;
        // a name of letters and a colon; a minus or an exclamation mark before it would mean "not", which does not exist
        let mut k = i;
        while k < c.len() && matches!(c[k], '-' | '!') { k += 1; }
        let n0 = k;
        while k < c.len() && c[k].is_alphabetic() { k += 1; }
        let mut kind = Kind::Plain;
        if k > n0 && c.get(k) == Some(&':') {
            let name: String = c[start..k].iter().collect::<String>().to_lowercase();
            let empty = c.get(k + 1).is_none_or(|x| x.is_whitespace());
            match FIELDS.iter().find(|f| f.0 == name) {
                Some(f) => kind = Kind::Term(f.1),
                // "Grand Prix: Lausanne" and "https://…" are ordinary texts
                None if empty || c[k + 1..].starts_with(&['/', '/']) => {}
                None => kind = Kind::Unknown(name),
            }
            if kind != Kind::Plain { i = k + 1; }
        }
        let quoted = c.get(i).is_some_and(|&x| opens(x));
        let mut inside = false;
        let mut value = String::new();
        if quoted { inside = true; i += 1; }
        while i < c.len() {
            if inside && closes(c[i]) { inside = false; } else if !inside && c[i].is_whitespace() { break; } else { value.push(c[i]); }
            i += 1;
        }
        if inside { kind = Kind::Open; }
        out.push(Tok { raw: c[start..i].iter().collect(), value: value.trim().to_string(), quoted, kind });
    }
    out
}

/// The names of all fields, for the message about an unknown one
fn names() -> String { FIELDS.iter().map(|f| f.0).collect::<Vec<_>>().join(", ") }

/// Reads the text of the search field and fits its terms to the mask and the result menu. A term that cannot be read, or
/// that does not go together with the mask, is left out, and the message about the first one names it. The rest is used.
pub fn read(text: &str, base: Option<&Mask>, result: usize) -> (Typed, Option<String>) {
    if !text.contains(':') { return (Typed { plain: text.trim().to_string(), ..Default::default() }, None); }
    let mut toks = scan(text);
    let mut err = None;
    let all = toks.len();
    loop {
        let (q, e) = parse(if toks.len() == all { Some(text) } else { None }, &toks);
        if err.is_none() { err = e; }
        match merge(base, result, &q) {
            Ok(_) => return (q, err),
            Err((term, e)) => {
                err.get_or_insert(e);
                let n = toks.len();
                toks.retain(|k| k.raw != term);
                if toks.len() == n { return (Typed { plain: q.plain, ..Default::default() }, err); }
            }
        }
    }
}

/// `text` is the whole text while no term has been left out
fn parse(text: Option<&str>, toks: &[Tok]) -> (Typed, Option<String>) {
    let mut out = Typed::default();
    let mut err = None;
    for k in toks {
        let why = match &k.kind {
            Kind::Open => t("The closing quotation mark is missing."),
            Kind::Unknown(n) => tv("There is no search by “{name}”. Possible are: {list}. Put the text in quotation marks to search for it as it is.", &[("name", n), ("list", &names())]),
            Kind::Term(f) => {
                let mut next = out.clone();
                match term(&mut next, *f, k) { Ok(()) => { out = next; out.terms.push((*f, k.raw.clone())); continue; } Err(why) => why }
            }
            Kind::Plain => continue,
        };
        err.get_or_insert(tv("Cannot read “{term}”.", &[("term", &k.raw)]) + " " + &why);
    }
    // a text without terms and quotation marks is searched exactly as it was typed
    out.plain = match text {
        Some(x) if toks.iter().all(|k| k.kind == Kind::Plain && !k.quoted) => x.trim().to_string(),
        _ => toks.iter().filter(|k| k.kind == Kind::Plain && !k.value.is_empty()).map(|k| k.value.as_str()).collect::<Vec<_>>().join(" "),
    };
    (out, err)
}

/// Fields that cannot stand together: the same one twice, a player with a colour, the Elo of one and of both players
fn clash(a: Field, b: Field) -> bool {
    use Field::*;
    a == b || matches!((a, b), (Player, White | Black) | (White | Black, Player) | (Elo, BothElo) | (BothElo, Elo))
}

/// Adds an example to the text; terms that cannot stand beside it are taken out. For the help list.
pub fn add(text: &str, example: &str) -> String {
    let field = |k: &Tok| if let Kind::Term(f) = k.kind { Some(f) } else { None };
    let new = scan(example).first().and_then(field);
    let mut parts: Vec<String> = scan(text).into_iter().filter(|k| k.kind != Kind::Open && !field(k).zip(new).is_some_and(|(a, b)| clash(a, b))).map(|k| k.raw).collect();
    parts.push(example.to_string());
    parts.join(" ")
}

/// The two ends of a range: "a", "a-b", "a-", "-b", ">a", ">=a", "<b", "<=b" ("" = open). The two flags say that the
/// limit itself is left out.
fn range(v: &str) -> (String, String, bool, bool) {
    let v: String = v.chars().filter(|c| !c.is_whitespace()).map(|c| if matches!(c, '–' | '—') { '-' } else { c }).collect::<String>().replace('≥', ">=").replace('≤', "<=");
    let s = |x: &str| x.to_string();
    if let Some(x) = v.strip_prefix(">=") { return (s(x), s(""), false, false); }
    if let Some(x) = v.strip_prefix("<=") { return (s(""), s(x), false, false); }
    if let Some(x) = v.strip_prefix('>') { return (s(x), s(""), true, false); }
    if let Some(x) = v.strip_prefix('<') { return (s(""), s(x), false, true); }
    match v.split_once('-') { Some((a, b)) => (s(a), s(b), false, false), None => (v.clone(), v, false, false) }
}

/// "B90", or "B9" and "B" for all codes that begin so: (first, last)
fn eco(v: &str) -> Option<(String, String)> {
    let v = v.to_uppercase();
    let b = v.as_bytes();
    if b.is_empty() || b.len() > 3 || !(b'A'..=b'E').contains(&b[0]) || !b[1..].iter().all(|c| c.is_ascii_digit()) { return None; }
    Some((format!("{v}{}", &"00"[..3 - b.len()]), format!("{v}{}", &"99"[..3 - b.len()])))
}

/// Puts one term into the mask. The error says what is wrong with it.
fn term(out: &mut Typed, f: Field, k: &Tok) -> Result<(), String> {
    let v = k.value.as_str();
    if v.is_empty() { return Err(t("A value has to follow the colon without a space.")); }
    if let Some(x) = out.terms.iter().find(|x| clash(x.0, f)) { return Err(tv("It cannot stand beside “{other}”.", &[("other", &x.1)])); }
    let backwards = || t("The range ends before it begins.");
    let m = &mut out.mask;
    match f {
        Field::White => { m.white = v.into(); m.any_color = false; }
        Field::Black => { m.black = v.into(); m.any_color = false; }
        Field::Player => m.white = v.into(),
        Field::Event => m.event = v.into(),
        Field::Result => out.result = match v.replace('–', "-").as_str() {
            "1-0" => 1, "0-1" => 2, "1/2-1/2" | "1/2" | "½-½" | "½" => 3,
            _ => return Err(t("The result can be 1-0, 0-1 or 1/2-1/2.")),
        },
        Field::Eco => {
            let bad = || t("ECO codes go from A00 to E99, as in eco:B90 or eco:B90-B99.");
            if v.contains(['<', '>', '≤', '≥']) { return Err(bad()); }
            let (a, b, ..) = range(v);
            if a.is_empty() && b.is_empty() { return Err(bad()); }
            if !a.is_empty() { m.eco_from = eco(&a).ok_or_else(bad)?.0; }
            if !b.is_empty() { m.eco_to = eco(&b).ok_or_else(bad)?.1; }
            if !a.is_empty() && !b.is_empty() && m.eco_from > m.eco_to { return Err(backwards()); }
        }
        Field::Year => {
            let bad = || t("A year has four digits, as in year:2015, year:2015-2020 or year:>2015.");
            let year = |s: &str| if s.len() == 4 && s.bytes().all(|c| c.is_ascii_digit()) { s.parse::<u32>().ok().filter(|&y| y >= 1000) } else { None };
            let (a, b, over, under) = range(v);
            if a.is_empty() && b.is_empty() { return Err(bad()); }
            if !a.is_empty() { m.year_from = year(&a).ok_or_else(bad)? + over as u32; }
            if !b.is_empty() { m.year_to = year(&b).ok_or_else(bad)? - under as u32; }
            if !a.is_empty() && !b.is_empty() && m.year_from > m.year_to { return Err(backwards()); }
        }
        Field::Elo | Field::BothElo => {
            let bad = || t("An Elo has three or four digits and needs a direction or a range, as in elo:>2600, elo:<2400 or elo:2400-2600.");
            let elo = |s: &str| if (3..=4).contains(&s.len()) && s.bytes().all(|c| c.is_ascii_digit()) { s.parse::<u32>().ok().filter(|&n| n >= 100) } else { None };
            // a number alone could mean "from" or "exactly"
            if v.bytes().all(|c| c.is_ascii_digit()) { return Err(bad()); }
            let (a, b, over, under) = range(&v.replace('+', "-"));
            if a.is_empty() && b.is_empty() { return Err(bad()); }
            if !a.is_empty() { m.elo_min = elo(&a).ok_or_else(bad)? + over as u32; }
            if !b.is_empty() { m.elo_max = elo(&b).ok_or_else(bad)? - under as u32; }
            if m.elo_max > 0 && m.elo_min > m.elo_max { return Err(backwards()); }
            m.elo_both = f == Field::BothElo;
        }
        Field::Moves => {
            let bad = || t("A number of moves goes from 1 to 999, as in moves:40, moves:40-60 or moves:<25.");
            let num = |s: &str| if (1..=3).contains(&s.len()) && s.bytes().all(|c| c.is_ascii_digit()) { s.parse::<u32>().ok().filter(|&n| n > 0) } else { None };
            let (a, b, over, under) = range(&v.replace('+', "-"));
            if a.is_empty() && b.is_empty() { return Err(bad()); }
            if !a.is_empty() { m.moves_from = num(&a).ok_or_else(bad)? + over as u32; }
            // 0 is an open end in the mask, so "fewer than 1" cannot be said
            if !b.is_empty() { m.moves_to = num(&b).map(|n| n - under as u32).filter(|&n| n > 0).ok_or_else(bad)?; }
            if m.moves_to > 0 && m.moves_from > m.moves_to { return Err(backwards()); }
        }
        Field::Speed => for s in v.to_lowercase().split(',') {
            let s = s.trim();
            if !SPEEDS.iter().any(|x| x.0 == s) { return Err(tv("Possible are: {list}.", &[("list", &SPEEDS.map(|x| x.0).join(", "))])); }
            if !m.speeds.iter().any(|x| x == s) { m.speeds.push(s.into()); }
        },
        Field::Medal => {
            let s = v.to_lowercase();
            if s != "any" && !MEDALS.iter().any(|x| x.0 == s) { return Err(tv("Possible are: {list}.", &[("list", &format!("any, {}", MEDALS.map(|x| x.0).join(", ")))])); }
            m.medal = s;
        }
    }
    Ok(())
}

/// Joins the mask and the result menu with the typed terms, so that both hold. The error is the term that cannot be
/// joined with a filter that is set already, and the message.
pub fn merge(base: Option<&Mask>, result: usize, q: &Typed) -> Result<(Option<Mask>, usize), (String, String)> {
    use Field::*;
    let mut m = base.cloned().unwrap_or_default();
    let n = &q.mask;
    let no = |f: &[Field], set: String| Err((q.raw(f), tv("“{term}” does not go together with a filter that is set already: {filter}. Change that filter first.", &[("term", &q.raw(f)), ("filter", &set)])));
    let label = |x: Mask| pat::chips(Some(&x), false, None, None).join(", ");
    let same = |a: &str, b: &str| a.to_lowercase() == b.to_lowercase();
    if !n.white.is_empty() || !n.black.is_empty() {
        let strict = !m.any_color && !n.any_color && !m.exact;
        if m.white.is_empty() && m.black.is_empty() { (m.white, m.black, m.any_color, m.exact) = (n.white.clone(), n.black.clone(), n.any_color, false); }
        else if m.any_color == n.any_color && same(&m.white, &n.white) && same(&m.black, &n.black) {}
        // the mask has the one colour and the term the other
        else if strict && m.black.is_empty() && n.white.is_empty() { m.black = n.black.clone(); }
        else if strict && m.white.is_empty() && n.black.is_empty() { m.white = n.white.clone(); }
        else { return no(&[White, Black, Player], label(Mask { white: m.white, black: m.black, any_color: m.any_color, ..Default::default() })); }
    }
    if !n.event.is_empty() {
        if m.event.is_empty() { m.event = n.event.clone(); m.event_exact = false; }
        else if !same(&m.event, &n.event) { return no(&[Event], label(Mask { event: m.event, ..Default::default() })); }
    }
    if n.elo_min > 0 || n.elo_max > 0 {
        // the ranges as (first, last, both players); an open end is 0 in the mask
        let get = |x: &Mask| (x.elo_min, if x.elo_max > 0 { x.elo_max } else { u32::MAX }, x.elo_both);
        let (a, b) = (get(&m), get(n));
        let within = |x: (u32, u32, bool), y: (u32, u32, bool)| x.0 >= y.0 && x.1 <= y.1;
        // "Both from 2600" already says "one from 2400". "One from 2400" and "one up to 2600" may be two players, which
        // is more than one range can say.
        let both = if m.elo_min == 0 && m.elo_max == 0 { Some(b) }
            else if a.2 && b.2 { Some((a.0.max(b.0), a.1.min(b.1), true)).filter(|x| x.0 <= x.1) }
            else if within(a, b) && (a.2 || !b.2) { Some(a) }
            else if within(b, a) && (b.2 || !a.2) { Some(b) }
            else { None };
        let Some(r) = both else { return no(&[Elo, BothElo], label(Mask { elo_min: m.elo_min, elo_max: m.elo_max, elo_both: m.elo_both, ..Default::default() })) };
        (m.elo_min, m.elo_max, m.elo_both) = (r.0, if r.1 == u32::MAX { 0 } else { r.1 }, r.2);
    }
    if n.moves_from > 0 || n.moves_to > 0 {
        let set = label(Mask { moves_from: m.moves_from, moves_to: m.moves_to, ..Default::default() });
        m.moves_from = m.moves_from.max(n.moves_from);
        if n.moves_to > 0 { m.moves_to = if m.moves_to > 0 { m.moves_to.min(n.moves_to) } else { n.moves_to }; }
        if m.moves_to > 0 && m.moves_from > m.moves_to { return no(&[Moves], set); }
    }
    if n.year_from > 0 || n.year_to > 0 {
        let set = label(Mask { year_from: m.year_from, year_to: m.year_to, ..Default::default() });
        m.year_from = m.year_from.max(n.year_from);
        if n.year_to > 0 { m.year_to = if m.year_to > 0 { m.year_to.min(n.year_to) } else { n.year_to }; }
        if m.year_to > 0 && m.year_from > m.year_to { return no(&[Year], set); }
    }
    if !n.eco_from.is_empty() || !n.eco_to.is_empty() {
        let set = label(Mask { eco_from: m.eco_from.clone(), eco_to: m.eco_to.clone(), ..Default::default() });
        if n.eco_from > m.eco_from { m.eco_from = n.eco_from.clone(); }
        if !n.eco_to.is_empty() && (m.eco_to.is_empty() || n.eco_to < m.eco_to) { m.eco_to = n.eco_to.clone(); }
        if !m.eco_to.is_empty() && m.eco_from > m.eco_to { return no(&[Eco], set); }
    }
    if !n.medal.is_empty() {
        if m.medal.is_empty() || m.medal == "any" { m.medal = n.medal.clone(); }
        else if n.medal != "any" && n.medal != m.medal { return no(&[Medal], label(Mask { medal: m.medal, ..Default::default() })); }
    }
    if !n.speeds.is_empty() {
        let both: Vec<String> = if m.speeds.is_empty() { n.speeds.clone() } else { m.speeds.iter().filter(|s| n.speeds.contains(s)).cloned().collect() };
        if both.is_empty() { return no(&[Speed], label(Mask { speeds: m.speeds, ..Default::default() })); }
        m.speeds = both;
    }
    if q.result > 0 && result > 0 && q.result != result { return no(&[Result], RESULTS[result].into()); }
    Ok((if m.is_empty() { None } else { Some(m) }, if q.result > 0 { q.result } else { result }))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(s: &str) -> Result<Typed, String> { let (q, e) = read(s, None, 0); e.map_or(Ok(q), Err) }
    fn mask(s: &str) -> Mask { parse(s).unwrap().mask }

    #[test]
    fn plain_words_stay_as_they_are() {
        for s in ["", "carlsen", "van  foreest", "Ivan \"Vanya\" x", "B90", "\"half", "a-b <3", "Grand Prix: Lausanne", "https://lichess.org/abc", "2023:Final"] {
            let q = parse(s).unwrap();
            assert_eq!((q.plain.as_str(), q.has_terms()), (s, false));
            assert_eq!(merge(None, 0, &q), Ok((None, 0)));
        }
        assert_eq!(parse("  carlsen ").unwrap().plain, "carlsen");
        assert_eq!(parse("\"Masters:Final\"").unwrap().plain, "Masters:Final");
        assert_eq!(parse("open white:so \"van foreest\"").unwrap().plain, "open van foreest");
    }

    #[test]
    fn the_terms_become_the_fields_of_the_mask() {
        let q = parse("white:carlsen black:\"van foreest\" eco:B90-B99 year:2015-2020 elo:>2600 result:1-0 event:olympiad").unwrap();
        assert_eq!(q.mask, Mask { white: "carlsen".into(), black: "van foreest".into(), any_color: false, event: "olympiad".into(), elo_min: 2601,
            year_from: 2015, year_to: 2020, eco_from: "B90".into(), eco_to: "B99".into(), ..Default::default() });
        assert_eq!((q.result, q.plain.as_str()), (1, ""));
        assert!(mask("player:so").any_color);
        assert_eq!(mask("WHITE:„van Foreest“").white, "van Foreest");
        assert_eq!(mask("white:O'Kelly").white, "O'Kelly");
        let y = |s: &str| { let m = mask(s); (m.year_from, m.year_to) };
        assert_eq!((y("year:2015"), y("year:2015-"), y("year:-2020"), y("year:>2015"), y("year:<=2015"), y("year:<2015")), ((2015, 2015), (2015, 0), (0, 2020), (2016, 0), (0, 2015), (0, 2014)));
        let e = |s: &str| { let m = mask(s); (m.eco_from, m.eco_to) };
        assert_eq!((e("eco:b9"), e("eco:B"), e("eco:B90"), e("eco:A–C4")), (("B90".into(), "B99".into()), ("B00".into(), "B99".into()), ("B90".into(), "B90".into()), ("A00".into(), "C49".into())));
        assert_eq!((mask("elo:>=2600").elo_min, mask("elo:2600+").elo_min, mask("bothelo:>2600").elo_both, mask("elo:>2600").elo_both), (2600, 2600, true, false));
        let e = |s: &str| { let m = mask(s); (m.elo_min, m.elo_max, m.elo_both) };
        assert_eq!((e("elo:2400-2600"), e("elo:<2400"), e("elo:<=2400"), e("elo:-2400"), e("elo:2600-"), e("bothelo:2400–2600"), e("bothelo:<2400")),
            ((2400, 2600, false), (0, 2399, false), (0, 2400, false), (0, 2400, false), (2600, 0, false), (2400, 2600, true), (0, 2399, true)));
        let n = |s: &str| { let m = mask(s); (m.moves_from, m.moves_to) };
        assert_eq!((n("moves:<25"), n("moves:40-60"), n("moves:40"), n("moves:>60"), n("moves:60+"), n("moves:<=25"), n("moves:≥9")), ((0, 24), (40, 60), (40, 40), (61, 0), (60, 0), (0, 25), (9, 0)));
        assert_eq!(mask("speed:blitz,rapid").speeds, ["blitz", "rapid"]);
        assert_eq!(mask("medal:Tactics").medal, "tactics");
        assert_eq!((parse("result:0-1").unwrap().result, parse("result:½-½").unwrap().result, parse("result:1/2-1/2").unwrap().result), (2, 3, 3));
    }

    #[test]
    fn a_wrong_term_is_named() {
        for (s, term) in [("white:", "white:"), ("so wite:carlsen", "wite:carlsen"), ("moves:<1", "moves:<1"), ("moves:0", "moves:0"), ("moves:x", "moves:x"), ("moves:-", "moves:-"), ("moves:1000", "moves:1000"), ("moves:60-40", "moves:60-40"), ("elo:2600", "elo:2600"), ("elo:26", "elo:26"), ("elo:2600-2400", "elo:2600-2400"), ("elo:-", "elo:-"), ("elo:a-b", "elo:a-b"),
            ("year:15", "year:15"), ("year:2020-2015", "year:2020-2015"), ("year:-", "year:-"), ("eco:F10", "eco:F10"), ("eco:B99-B90", "eco:B99-B90"), ("eco:>B90", "eco:>B90"), ("result:*", "result:*"),
            ("speed:fast", "speed:fast"), ("speed:blitz,", "speed:blitz,"), ("medal:gold", "medal:gold"), ("white:\"van", "white:\"van"), ("-white:so", "-white:so"), ("white:a white:b", "white:b"),
            ("white:a player:b", "player:b"), ("elo:>2500 bothelo:>2400", "bothelo:>2400"), ("white:\"\"", "white:\"\"")] {
            let e = parse(s).unwrap_err();
            assert!(e.starts_with(&format!("Cannot read “{term}”.")), "{s}: {e}");
        }
        // the rest is used
        let (q, e) = read("open wite:x white:so \"two words\" year:15 result:1-0", None, 0);
        assert_eq!((q.plain.as_str(), q.mask.white.as_str(), q.mask.year_from, q.result), ("open two words", "so", 0, 1));
        assert!(e.unwrap().contains("wite:x"));
    }

    #[test]
    fn terms_and_mask_hold_together() {
        let j = |b: Mask, r: usize, s: &str| merge(Some(&b), r, &parse(s).unwrap());
        let d = Mask::default;
        assert_eq!(j(d(), 0, "white:so").unwrap().0, Some(mask("white:so")));
        let y = j(Mask { year_from: 2010, year_to: 2018, ..d() }, 0, "year:2015-2020").unwrap().0.unwrap();
        assert_eq!((y.year_from, y.year_to), (2015, 2018));
        let e = j(Mask { eco_to: "B95".into(), ..d() }, 0, "eco:B90-B99").unwrap().0.unwrap();
        assert_eq!((e.eco_from.as_str(), e.eco_to.as_str()), ("B90", "B95"));
        let two = j(Mask { white: "so".into(), any_color: false, ..d() }, 0, "black:van").unwrap().0.unwrap();
        assert_eq!((two.white.as_str(), two.black.as_str(), two.any_color), ("so", "van", false));
        let el = j(Mask { elo_min: 2400, ..d() }, 0, "bothelo:>=2500").unwrap().0.unwrap();
        assert_eq!((el.elo_min, el.elo_both), (2500, true));
        let one = |a: u32, b: u32| Mask { elo_min: a, elo_max: b, ..d() };
        let both = |a: u32, b: u32| Mask { elo_both: true, ..one(a, b) };
        for (b, s, want) in [(one(2400, 0), "elo:2500-2600", one(2500, 2600)), (one(2500, 2600), "elo:<2700", one(2500, 2600)), (both(2400, 0), "bothelo:<=2600", both(2400, 2600)),
            (both(2450, 2500), "elo:2400-2600", both(2450, 2500)), (one(2400, 2600), "bothelo:2450-2500", both(2450, 2500)),
            (Mask { moves_from: 20, ..d() }, "moves:<=40", Mask { moves_from: 20, moves_to: 40, ..d() })] {
            assert_eq!(j(b, 0, s).unwrap().0, Some(want), "{s}");
        }
        assert_eq!(j(d(), 1, "result:1-0").unwrap(), (None, 1));
        for (b, r, s) in [(Mask { white: "so".into(), ..d() }, 0, "white:carlsen"), (Mask { event: "a".into(), ..d() }, 0, "event:b"), (one(2600, 0), 0, "bothelo:>=2400"), (one(2400, 0), 0, "elo:<=2600"), (both(2600, 0), 0, "bothelo:<2500"), (both(2400, 2600), 0, "elo:>2500"), (Mask { moves_to: 24, ..d() }, 0, "moves:>30"), (Mask { year_to: 2000, ..d() }, 0, "year:2001"),
            (Mask { eco_from: "C00".into(), ..d() }, 0, "eco:B"), (Mask { speeds: vec!["blitz".into()], ..d() }, 0, "speed:rapid"), (Mask { medal: "best".into(), ..d() }, 0, "medal:tactics"), (d(), 1, "result:0-1")] {
            let e = j(b.clone(), r, s).unwrap_err();
            assert_eq!(e.0, s);
            let (q, e) = read(&format!("open {s}"), Some(&b), r);
            assert_eq!(q, Typed { plain: "open".into(), ..Default::default() });
            let e = e.unwrap();
            assert!(e.starts_with(&format!("“{s}” does not go together")), "{e}");
        }
    }

    #[test]
    fn an_example_replaces_what_cannot_stand_beside_it() {
        assert_eq!(add("", "elo:>2600"), "elo:>2600");
        assert_eq!(add("open white:so year:2020", "player:\"van foreest\""), "open year:2020 player:\"van foreest\"");
        assert_eq!(add("elo:>2500", "elo:>2600"), "elo:>2600");
        assert_eq!(add("white:\"van", "eco:B"), "eco:B");
    }
}

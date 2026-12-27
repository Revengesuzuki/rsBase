// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Games as an e-book (EPUB 3): one chapter for each game, with the notation and the diagrams of the printed page
//! (printdoc.rs) and a table of contents. The sizes follow the text size of the reader. A toc.ncx is added for readers
//! that only know EPUB 2.

use std::io::Write;

use crate::chess::game::Game;
use crate::printdoc::{self, esc, Opts};

const CSS: &str = r#"body { line-height: 1.45; }
.pd-head { margin: 0 0 1em; padding-bottom: 0.5em; border-bottom: 1px solid #999; }
.pd-players { font-size: 1.3em; font-weight: bold; margin: 0 0 0.2em; line-height: 1.3; text-align: left; }
.pd-elo, .pd-dash { font-weight: normal; font-size: 0.8em; }
.pd-res { margin-left: 0.6em; }
.pd-meta { margin: 0; font-size: 0.9em; text-indent: 0; }
.pd-moves p { margin: 0 0 0.6em; text-indent: 0; }
.pd-main .pd-m, .pd-end { font-weight: bold; }
.pd-crit { border: 1px solid; border-radius: 3px; }
.pd-crit-o { border-color: #2c6fbb; }
.pd-crit-m { border-color: #c0392b; }
.pd-crit-e { border-color: #2f8f3f; }
.pd-var { margin: 0 0 0.6em 1.2em; font-size: 0.93em; }
.pd-sub { display: inline; }
.pd-c { font-style: italic; }
.pd-quiz { text-decoration: underline; }
.pd-clk { font-size: 0.8em; }
.pd-fig { margin: 0.8em 0 1em; page-break-inside: avoid; break-inside: avoid; }
.pd-board svg { display: block; width: 15em; max-width: 100%; height: auto; }
.pd-fig figcaption { font-size: 0.85em; margin-top: 0.3em; }
nav ol { list-style: none; margin: 0; padding: 0; }
nav li { margin: 0 0 0.5em; }"#;

/// The text without the characters that XML does not allow
fn xml(s: &str) -> String { s.chars().filter(|&c| matches!(c, '\t' | '\n' | '\r') || (c >= ' ' && !matches!(c, '\u{fffe}' | '\u{ffff}'))).collect() }

/// A zip archive. The first file stands uncompressed at the start, as an EPUB needs it.
fn zip(files: &[(String, Vec<u8>)]) -> std::io::Result<Vec<u8>> {
    let (mut out, mut dir) = (vec![], vec![]);
    for (i, (name, data)) in files.iter().enumerate() {
        let mut crc = flate2::Crc::new();
        crc.update(data);
        let (method, body) = if i == 0 { (0u16, data.clone()) } else {
            let mut e = flate2::write::DeflateEncoder::new(vec![], flate2::Compression::default());
            e.write_all(data)?;
            (8, e.finish()?)
        };
        // names are UTF-8 (bit 11); the date is 1 January 1980, the first one that the format has
        let mut head = vec![20, 0, 0, 8];
        head.extend(method.to_le_bytes());
        head.extend([0, 0, 0x21, 0]);
        for n in [crc.sum(), body.len() as u32, data.len() as u32] { head.extend(n.to_le_bytes()); }
        head.extend((name.len() as u16).to_le_bytes());
        head.extend([0, 0]);
        dir.extend(*b"PK\x01\x02\x14\x00");
        dir.extend(&head);
        dir.extend([0; 10]);
        dir.extend((out.len() as u32).to_le_bytes());
        dir.extend(name.bytes());
        out.extend(*b"PK\x03\x04");
        out.extend(head);
        out.extend(name.bytes());
        out.extend(body);
    }
    let (at, n) = (out.len() as u32, (files.len() as u16).to_le_bytes());
    let size = dir.len() as u32;
    out.extend(dir);
    out.extend(*b"PK\x05\x06\0\0\0\0");
    out.extend([n[0], n[1], n[0], n[1]]);
    for x in [size, at] { out.extend(x.to_le_bytes()); }
    out.extend([0, 0]);
    Ok(out)
}

fn page(title: &str, lang: &str, body: &str) -> Vec<u8> {
    xml(&format!("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" lang=\"{lang}\" xml:lang=\"{lang}\">\n<head><title>{}</title><link rel=\"stylesheet\" type=\"text/css\" href=\"book.css\"/></head>\n<body>\n{body}\n</body>\n</html>\n", esc(title))).into_bytes()
}

/// A line of the table of contents: the players, the result, the event and the year
fn entry(g: &Game) -> String {
    let get = |k: &str| g.header(k).filter(|v| !v.is_empty() && !v.starts_with('?') && *v != "-").unwrap_or("").to_string();
    let name = |k: &str| { let n = get(k); if n.is_empty() { "?".to_string() } else { n } };
    let year: String = get("Date").chars().take(4).collect();
    let place = [get("Event"), year].into_iter().filter(|x| !x.is_empty()).collect::<Vec<_>>().join(" ");
    let mut s = format!("{} – {}", name("White"), name("Black"));
    let res = printdoc::result_text(g.header("Result").unwrap_or(""));
    if !res.is_empty() { s.push_str(&format!(" {res}")); }
    if !place.is_empty() { s.push_str(&format!(", {place}")); }
    s
}

/// The whole book. `ms`: the time now, which also makes the identifier of the book
pub fn book(title: &str, games: &[Game], o: Opts, piece_style: &str, lang: &str, ms: f64) -> std::io::Result<Vec<u8>> {
    let (tt, lang) = (esc(title), esc(lang));
    let (id, contents) = (format!("rsbase-{ms:.0}"), crate::i18n::t("Table of contents"));
    let mut files: Vec<(String, Vec<u8>)> = vec![
        ("mimetype".into(), b"application/epub+zip".to_vec()),
        ("META-INF/container.xml".into(), b"<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile full-path=\"book/book.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n".to_vec()),
        ("book/book.css".into(), CSS.into()),
    ];
    let (mut items, mut spine, mut nav, mut ncx) = (String::new(), String::new(), String::new(), String::new());
    for (i, g) in games.iter().enumerate() {
        let (k, line) = (i + 1, entry(g));
        let doc = printdoc::games_doc(std::slice::from_ref(g), o, piece_style);
        let svg = if doc.contains("<svg ") { " properties=\"svg\"" } else { "" };
        files.push((format!("book/g{k}.xhtml"), page(&line, &lang, &doc)));
        items.push_str(&format!("<item id=\"g{k}\" href=\"g{k}.xhtml\" media-type=\"application/xhtml+xml\"{svg}/>\n"));
        spine.push_str(&format!("<itemref idref=\"g{k}\"/>"));
        nav.push_str(&format!("<li><a href=\"g{k}.xhtml\">{}</a></li>\n", esc(&line)));
        ncx.push_str(&format!("<navPoint id=\"n{k}\" playOrder=\"{k}\"><navLabel><text>{}</text></navLabel><content src=\"g{k}.xhtml\"/></navPoint>\n", esc(&line)));
    }
    files.push(("book/nav.xhtml".into(), page(title, &lang, &format!("<nav epub:type=\"toc\" id=\"toc\"><h1>{tt}</h1>\n<ol>\n{nav}</ol></nav>"))));
    files.push(("book/toc.ncx".into(), xml(&format!("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\"><head><meta name=\"dtb:uid\" content=\"{id}\"/></head><docTitle><text>{tt}</text></docTitle><navMap>\n{ncx}</navMap></ncx>\n")).into_bytes()));
    files.push(("book/book.opf".into(), xml(&format!("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\" xml:lang=\"{lang}\">\n<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"id\">{id}</dc:identifier><dc:title>{tt}</dc:title><dc:language>{lang}</dc:language><meta property=\"dcterms:modified\">{}</meta></metadata>\n<manifest>\n<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n<item id=\"css\" href=\"book.css\" media-type=\"text/css\"/>\n{items}</manifest>\n<spine toc=\"ncx\"><itemref idref=\"nav\"/>{spine}</spine>\n<guide><reference type=\"toc\" title=\"{}\" href=\"nav.xhtml\"/></guide>\n</package>\n", crate::crashlog::iso_time(ms).replace(' ', "T") + "Z", esc(&contents))).into_bytes()));
    zip(&files)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chess::pgn::parse_game;

    /// The files of an archive that zip() wrote, read by its directory at the end
    fn unzip(z: &[u8]) -> Vec<(String, Vec<u8>)> {
        let n4 = |i: usize| u32::from_le_bytes(z[i..i + 4].try_into().unwrap()) as usize;
        let n2 = |i: usize| u16::from_le_bytes(z[i..i + 2].try_into().unwrap()) as usize;
        let end = z.len() - 22;
        assert_eq!(n4(end), 0x06054b50);
        let (mut at, mut out) = (n4(end + 16), vec![]);
        for _ in 0..n2(end + 10) {
            assert_eq!(n4(at), 0x02014b50);
            let (method, crc, packed, size, len, from) = (n2(at + 10), n4(at + 16), n4(at + 20), n4(at + 24), n2(at + 28), n4(at + 42));
            let name = String::from_utf8(z[at + 46..at + 46 + len].to_vec()).unwrap();
            assert_eq!((n4(from), &z[from + 4..from + 30], &z[from + 30..from + 30 + len]), (0x04034b50, &z[at + 6..at + 32], name.as_bytes()));
            let body = &z[from + 30 + len..from + 30 + len + packed];
            let mut data = vec![];
            if method == 0 { data.extend(body); } else { std::io::Read::read_to_end(&mut flate2::read::DeflateDecoder::new(body), &mut data).unwrap(); }
            let mut c = flate2::Crc::new();
            c.update(&data);
            assert_eq!((data.len(), c.sum() as usize), (size, crc), "{name}");
            out.push((name, data));
            at += 46 + len;
        }
        assert_eq!(at, end);
        out
    }

    #[test]
    fn a_book_has_a_chapter_for_each_game() {
        let games: Vec<Game> = ["[Event \"A & B <Cup>\"]\n[White \"Anna\"]\n[Black \"Bo\u{1}b\"]\n[Date \"2026.12.25\"]\n[Result \"1-0\"]\n\n1. e4 $220 {good \u{2} & <solid>} e5 (1... c5 2. Nf3 (2. c3 $220 d5) d6) 2. Nf3 1-0",
            "[FEN \"4k3/8/8/8/8/8/4P3/4K3 w - - 0 1\"]\n[SetUp \"1\"]\n\n1. e4 *", "[White \"?\"]\n\n1. d4 *"].iter().map(|x| parse_game(x).unwrap()).collect();
        let o = Opts { variations: true, comments: true, diagrams: true, clocks: true, flip: false };
        let z = book("My <games>", &games, o, "classic", "en", 1_798_200_000_000.0).unwrap();
        assert_eq!((&z[..4], &z[30..58]), (&b"PK\x03\x04"[..], &b"mimetypeapplication/epub+zip"[..]));
        let files = unzip(&z);
        let text = |n: &str| String::from_utf8(files.iter().find(|f| f.0 == n).unwrap_or_else(|| panic!("{n}")).1.clone()).unwrap();
        assert_eq!(files.len(), 9);
        assert!(text("book/nav.xhtml").contains("<a href=\"g1.xhtml\">Anna – Bob 1–0, A &amp; B &lt;Cup&gt; 2026</a>"));
        assert!(text("book/nav.xhtml").contains("<a href=\"g3.xhtml\">? – ?</a>"));
        let opf = text("book/book.opf");
        assert!(opf.contains("<meta property=\"dcterms:modified\">2026-12-25T12:00:00Z</meta>"), "{opf}");
        assert!(opf.contains("href=\"g1.xhtml\" media-type=\"application/xhtml+xml\" properties=\"svg\"") && opf.contains("href=\"g3.xhtml\" media-type=\"application/xhtml+xml\"/>"));
        let one = text("book/g1.xhtml");
        assert_eq!(one.matches("<svg ").count(), 2);
        assert!(one.contains("good  &amp; &lt;solid&gt;") && one.chars().all(|c| c >= ' ' || c == '\n'));
        // every element is closed, which XML needs and HTML does not
        for (name, data) in &files {
            if name == "mimetype" || name.ends_with(".css") { continue; }
            resvg::usvg::roxmltree::Document::parse_with_options(std::str::from_utf8(data).unwrap(), resvg::usvg::roxmltree::ParsingOptions { allow_dtd: true, ..Default::default() }).unwrap_or_else(|e| panic!("{name}: {e}"));
        }
        if let Some(p) = std::env::var_os("RSBASE_EPUB_OUT") { std::fs::write(p, z).unwrap(); }
    }
}

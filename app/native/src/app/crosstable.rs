// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! The crosstable of a tournament. The "Table" button in the list of tournaments asks the C++ core for the games of
//! the event ("event"). A tournament held every year under one name is split into its editions. The standings are calculated here, by points, then Sonneborn-Berger, then Elo, and shown in a
//! wide dialog.

use egui::{Pos2, Rect, Vec2};

use super::RsApp;
use crate::wheel::DialogScroll as _;
use crate::gfx;
use crate::i18n::{t, tn, tv};

#[derive(Clone, Debug)]
pub struct XtPlayer { pub name: String, pub elo: u32, pub pts: f64, pub n: u32, pub sb: f64, res: Vec<(String, Vec<f64>)> }

#[derive(Clone, Debug)]
pub struct Crosstable { event: String, editions: Vec<Edition>, at: usize }

#[derive(Clone, Debug)]
struct Edition { dates: String, years: (u32, u32), games: usize, list: Vec<XtPlayer> }

/// Games of one edition of a tournament are at most this many days apart (a league rests over the winter)
const EDITION_GAP: i64 = 90;

/// Splits the games of a tournament into its editions, oldest first, as indices into `dates` ("2024.01.13"). Games
/// without a day belong to the edition of their year. Games without a year are left with the only edition, or come first.
fn editions(dates: &[String]) -> Vec<Vec<usize>> {
    let part = |s: &str, i: usize| s.split('.').nth(i).and_then(|x| x.parse::<i64>().ok()).filter(|&n| n > 0);
    // months of 31 days: the gap needs no exact calendar
    let day = |s: &str| Some(part(s, 0)? * 372 + (part(s, 1)? - 1) * 31 + part(s, 2)?);
    let mut full: Vec<(i64, usize)> = dates.iter().enumerate().filter_map(|(i, s)| Some((day(s)?, i))).collect();
    full.sort();
    let mut out: Vec<(i64, i64, Vec<usize>)> = vec![];   // first and last year, games
    let mut before = i64::MIN / 2;
    for (d, i) in full {
        let y = part(&dates[i], 0).unwrap_or(0);
        if d - before > EDITION_GAP { out.push((y, y, vec![])); }
        before = d;
        if let Some(e) = out.last_mut() { e.1 = y; e.2.push(i); }
    }
    let mut undated = vec![];
    for (i, s) in dates.iter().enumerate().filter(|(_, s)| day(s).is_none()) {
        let Some(y) = part(s, 0) else { undated.push(i); continue };
        match out.iter_mut().find(|e| e.0 <= y && y <= e.1) { Some(e) => e.2.push(i), None => out.push((y, y, vec![i])) }
    }
    out.sort_by_key(|e| e.0);
    if out.len() == 1 { out[0].2.append(&mut undated); }
    if !undated.is_empty() { out.insert(0, (0, 0, undated)); }
    out.into_iter().map(|mut e| { e.2.sort(); e.2 }).collect()
}

/// "2024.01.13 – 2024.01.28", or one date if they are the same
fn date_span(dates: &[&str]) -> String {
    let known = || dates.iter().filter(|s| s.starts_with(|c: char| c.is_ascii_digit()));
    match (known().min(), known().max()) { (Some(a), Some(b)) if a != b => format!("{a} – {b}"), (Some(a), _) => a.to_string(), _ => "?".into() }
}

/// The first and the last year, (0, 0) if no game has one
fn year_span(dates: &[&str]) -> (u32, u32) {
    let y = || dates.iter().filter_map(|s| s.split('.').next()?.parse::<u32>().ok()).filter(|&y| y > 0);
    (y().min().unwrap_or(0), y().max().unwrap_or(0))
}

/// The standings from rows of (White, Black, Result, WhiteElo, BlackElo)
pub fn standings(rows: &[[String; 5]]) -> Vec<XtPlayer> {
    let mut list: Vec<XtPlayer> = vec![];
    fn idx(list: &mut Vec<XtPlayer>, name: &str, elo: u32) -> usize {
        let i = match list.iter().position(|p| p.name == name) {
            Some(i) => i,
            None => { list.push(XtPlayer { name: name.to_string(), elo: 0, pts: 0.0, n: 0, sb: 0.0, res: vec![] }); list.len() - 1 }
        };
        if elo > list[i].elo { list[i].elo = elo; }
        i
    }
    fn push(p: &mut XtPlayer, opp: &str, v: f64) {
        match p.res.iter_mut().find(|r| r.0 == opp) { Some(r) => r.1.push(v), None => p.res.push((opp.to_string(), vec![v])) }
    }
    for g in rows {
        let (w, b) = (g[0].as_str(), g[1].as_str());
        if w.is_empty() || b.is_empty() || w == "?" || b == "?" { continue; }
        let sw = match g[2].as_str() { "1-0" => Some(1.0), "0-1" => Some(0.0), "1/2-1/2" => Some(0.5), _ => None };
        let wi = idx(&mut list, w, g[3].parse().unwrap_or(0));
        let bi = idx(&mut list, b, g[4].parse().unwrap_or(0));
        let Some(sw) = sw else { continue };
        list[wi].pts += sw; list[bi].pts += 1.0 - sw; list[wi].n += 1; list[bi].n += 1;
        push(&mut list[wi], b, sw);
        push(&mut list[bi], w, 1.0 - sw);
    }
    let pts: Vec<(String, f64)> = list.iter().map(|p| (p.name.clone(), p.pts)).collect();
    for p in list.iter_mut() {
        p.sb = p.res.iter().map(|(opp, rs)| { let op = pts.iter().find(|x| &x.0 == opp).map(|x| x.1).unwrap_or(0.0); rs.iter().map(|v| v * op).sum::<f64>() }).sum();
    }
    list.sort_by(|a, b| b.pts.partial_cmp(&a.pts).unwrap().then(b.sb.partial_cmp(&a.sb).unwrap()).then(b.elo.cmp(&a.elo)));
    list
}

/// 2.5 → "2½", 0.5 → "½"
pub fn fmt_pts(v: f64) -> String {
    let i = v.floor() as i64;
    let half = v - i as f64 >= 0.5;
    if i == 0 && half { "½".into() } else { format!("{i}{}", if half { "½" } else { "" }) }
}

impl RsApp {
    /// Shows the edition with games on `date` (of the selected game), or else the newest one
    pub(super) fn crosstable_open(&mut self, event: String, date: &str, rows: &[Vec<String>]) {
        let rows: Vec<&Vec<String>> = rows.iter().filter(|f| f.len() >= 7).collect();
        let dates: Vec<String> = rows.iter().map(|f| f[6].clone()).collect();
        let parts = editions(&dates);
        let at = parts.iter().position(|e| !date.is_empty() && e.iter().any(|&i| dates[i] == date)).unwrap_or(parts.len().saturating_sub(1));
        let editions = parts.iter().map(|e| {
            let games: Vec<[String; 5]> = e.iter().map(|&i| std::array::from_fn(|c| rows[i][c + 1].clone())).collect();
            let days: Vec<&str> = e.iter().map(|&i| dates[i].as_str()).collect();
            Edition { dates: date_span(&days), years: year_span(&days), games: games.len(), list: standings(&games) }
        }).collect();
        self.xt = Some(Crosstable { event, editions, at });
    }

    pub(super) fn crosstable_modal(&mut self, ui: &mut egui::Ui, full: Rect) {
        let Some(all) = self.xt.clone() else { return };
        let count = all.editions.len();
        let xt = all.editions.get(all.at).cloned().unwrap_or(Edition { dates: String::new(), years: (0, 0), games: 0, list: vec![] });
        let pal = self.pal;
        let p0 = ui.painter().clone();
        let f = gfx::font(13.0, 400);
        let hf = gfx::font(12.0, 600);
        let tw = |s: &str, f: &egui::FontId| gfx::text_width(&p0, s, f.clone());
        let full_table = !xt.list.is_empty() && xt.list.len() <= 24;
        let cell = |v: f64| if v == 1.0 { "1" } else if v == 0.0 { "0" } else { "½" };
        // columns: (head, left-aligned, cells)
        let mut cols: Vec<(String, bool, Vec<String>)> = vec![
            ("#".into(), false, (1..=xt.list.len()).map(|i| i.to_string()).collect()),
            (t("Player"), true, xt.list.iter().map(|p| p.name.clone()).collect()),
            (t("Elo"), false, xt.list.iter().map(|p| if p.elo > 0 { p.elo.to_string() } else { String::new() }).collect()),
        ];
        if full_table {
            for (j, q) in xt.list.iter().enumerate() {
                cols.push(((j + 1).to_string(), false, xt.list.iter().map(|p| if p.name == q.name { String::new() } else {
                    p.res.iter().find(|r| r.0 == q.name).map(|r| r.1.iter().map(|&v| cell(v)).collect::<Vec<_>>().join(" ")).unwrap_or_default()
                }).collect()));
            }
        } else {
            cols.push((t("Games"), false, xt.list.iter().map(|p| p.n.to_string()).collect()));
        }
        let pts_col = cols.len();
        cols.push((t("Pts"), false, xt.list.iter().map(|p| fmt_pts(p.pts)).collect()));
        cols.push((t("SB"), false, xt.list.iter().map(|p| crate::i18n::num(p.sb, 2)).collect()));
        let bold = gfx::font(13.0, 700);
        let widths: Vec<f32> = cols.iter().enumerate().map(|(c, (h, _, cells))| {
            let cw = cells.iter().map(|s| tw(s, if c == pts_col { &bold } else { &f })).fold(0.0, f32::max);
            (tw(h, &hf).max(cw) + 16.0).ceil()
        }).collect();
        let row_h = (13.0f32 * 1.45).round() + 10.0 + 1.0;
        let head_h = (12.0f32 * 1.45).round() + 10.0 + 1.0;
        let table_w: f32 = widths.iter().sum();
        let table_h = head_h + xt.list.len() as f32 * row_h;
        let note = tv("{games}, {players}. Ties broken by Sonneborn-Berger (SB), then Elo.", &[("games", &tn("{n} game", "{n} games", xt.games as i64, &[])), ("players", &tn("{n} player", "{n} players", xt.list.len() as i64, &[]))]);
        let note = if count > 1 { format!("{} {note}", tv("Edition {i} of {n}: {dates}.", &[("i", &(all.at + 1).to_string()), ("n", &count.to_string()), ("dates", &xt.dates)])) } else { note };
        let bw = 860.0f32.min(full.width() - 40.0) - 42.0;
        let ng = gfx::galley_lines(&p0, &note, gfx::font(12.0, 400), pal.muted, bw, 17.4);
        let note_h = 12.0 + ng.rows.len() as f32 * 17.4 + 12.0;
        let wrap_h = table_h.min((full.height() - 220.0).max(120.0)) + if table_w > bw { 10.0 } else { 0.0 };
        // the buttons with the edition they lead to
        let mut go: Vec<(String, Option<usize>)> = vec![];
        if all.at > 0 { go.push((t("Earlier edition"), Some(all.at - 1))); }
        if all.at + 1 < count { go.push((t("Later edition"), Some(all.at + 1))); }
        go.push((t("Close"), None));
        let buttons: Vec<String> = go.iter().map(|b| b.0.clone()).collect();
        let title = tv("Crosstable: {eventName}", &[("eventName", &all.event)]);
        let (body, layer, clicked, close) = self.modal_frame(ui, full, "xt", &title, 860.0, wrap_h + note_h, &buttons);
        let p = ui.painter().clone().with_layer_id(layer);
        let wrap = Rect::from_min_size(body.min, Vec2::new(body.width(), wrap_h.min(body.height() - note_h).max(60.0)));
        let mut show: Option<String> = None;
        {
            let mut cui = ui.new_child(egui::UiBuilder::new().layer_id(layer).max_rect(wrap));
            egui::ScrollArea::both().id_salt("xt-wrap").max_width(wrap.width()).max_height(wrap.height()).auto_shrink([true, true]).show_in_dialog(&mut cui, |ui| {
                let (r, _) = ui.allocate_exact_size(Vec2::new(table_w, table_h), egui::Sense::hover());
                let tp = ui.painter().clone();
                // a click on a player lists the games of this player in the tournament
                for (i, q) in xt.list.iter().enumerate() {
                    let rr = Rect::from_min_size(Pos2::new(r.left(), r.top() + head_h + i as f32 * row_h), Vec2::new(table_w, row_h - 1.0));
                    let resp = ui.interact(rr, ui.id().with(("xt-row", i)), egui::Sense::click()).on_hover_cursor(egui::CursorIcon::PointingHand).on_hover_text(t("Show these games"));
                    if resp.hovered() { tp.rect_filled(rr, 0.0, pal.panel2); }
                    if resp.clicked() { show = Some(q.name.clone()); }
                }
                let mut x = r.left();
                for (c, (h, left, cells)) in cols.iter().enumerate() {
                    let w = widths[c];
                    let hx = if *left { x + 8.0 } else { x + (w - tw(h, &hf)) / 2.0 };
                    gfx::text_in_line(&tp, hx, r.top() + 5.0, (12.0f32 * 1.45).round(), h, hf.clone(), pal.muted);
                    for (i, s) in cells.iter().enumerate() {
                        let y = r.top() + head_h + i as f32 * row_h;
                        if full_table && c >= 3 && c < pts_col && c - 3 == i { tp.rect_filled(Rect::from_min_size(Pos2::new(x, y), Vec2::new(w, row_h - 1.0)), 0.0, pal.panel2); }
                        let cf = if c == pts_col { gfx::font(13.0, 700) } else { f.clone() };
                        let cx = if *left { x + 8.0 } else { x + (w - tw(s, &cf)) / 2.0 };
                        gfx::text_in_line(&tp, cx, y + 5.0, (13.0f32 * 1.45).round(), s, cf, pal.text);
                    }
                    x += w;
                }
                gfx::hline(&tp, r.left(), r.right(), r.top() + head_h - 1.0, pal.line);
                for i in 0..xt.list.len() { gfx::hline(&tp, r.left(), r.right(), r.top() + head_h + (i + 1) as f32 * row_h - 1.0, pal.line_soft); }
            });
        }
        gfx::paint_lines(&p, body.left(), wrap.bottom() + 12.0, 17.4, 12.0, ng, pal.muted);
        if let Some(name) = show {
            self.xt = None;
            self.dossier_filter(crate::pattern::Mask { white: name, any_color: true, exact: true, event: all.event.clone(), event_exact: true, year_from: xt.years.0, year_to: xt.years.1, ..Default::default() }, None);
            return;
        }
        match clicked.and_then(|i| go[i].1) {
            Some(at) if !close => if let Some(x) = self.xt.as_mut() { x.at = at; },
            _ => if close || clicked.is_some() { self.xt = None; }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn g(w: &str, b: &str, r: &str) -> [String; 5] { [w.into(), b.into(), r.into(), "2700".into(), "2600".into()] }

    #[test]
    fn a_yearly_tournament_has_editions() {
        let d = |v: &[&str]| editions(&v.iter().map(|s| s.to_string()).collect::<Vec<_>>());
        assert_eq!(d(&["2024.01.13", "2023.01.14", "2024.01.28", "2023.??.??", "????.??.??"]), [vec![4], vec![1, 3], vec![0, 2]]);
        assert_eq!(d(&["2023.10.01", "2023.12.17", "2024.02.10", "", "2024.??.??"]), [vec![0, 1, 2, 3, 4]], "a league season over the winter");
        assert_eq!(d(&["1997.??.??", "1998.??.??"]), [vec![0], vec![1]]);
        assert_eq!(d(&["", ""]), [vec![0, 1]]);
        assert!(d(&[]).is_empty());
        assert_eq!(date_span(&["2024.01.28", "????.??.??", "2024.01.13"]), "2024.01.13 – 2024.01.28");
        assert_eq!(year_span(&["2023.12.28", "????.??.??", "2024.01.13"]), (2023, 2024));
        assert_eq!(year_span(&["", "????.??.??"]), (0, 0));
        assert_eq!((date_span(&["2024.01.28"]), date_span(&[""])), ("2024.01.28".into(), "?".into()));
    }

    #[test]
    fn standings_sb() {
        let rows = vec![g("A", "B", "1-0"), g("B", "C", "1/2-1/2"), g("C", "A", "1/2-1/2"), g("A", "B", "*")];
        let l = standings(&rows);
        assert_eq!(l.iter().map(|p| p.name.as_str()).collect::<Vec<_>>(), vec!["A", "C", "B"]);
        assert_eq!(l[0].pts, 1.5);
        // A: 1 × B's 0.5 + 0.5 × C's 1 = 1.0
        assert!((l[0].sb - 1.0).abs() < 1e-9);
        assert_eq!(fmt_pts(1.5), "1½"); assert_eq!(fmt_pts(0.5), "½"); assert_eq!(fmt_pts(2.0), "2");
    }
}

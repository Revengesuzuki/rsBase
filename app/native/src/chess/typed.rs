// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
//! Reads a move typed on the keyboard: SAN with English piece letters or those of the interface language, with or
//! without "x", "-", "=", "+", "#", castling as O-O or 0-0, or a UCI move ("e2e4", "e7e8q").

use super::position::{Move, Position};

/// The legal move that the text names. Err holds the SAN of every move it could mean, and is empty if there is none.
pub fn parse_typed(pos: &Position, input: &str, local_letters: &[&str; 5]) -> Result<Move, Vec<String>> {
    let legal = pos.legal_moves();
    let mut s: String = input.trim().chars().filter(|c| !matches!(c, '+' | '#' | '!' | '?' | ' ')).collect();
    if s.is_empty() { return Err(vec![]); }
    let up = s.to_uppercase();
    if matches!(up.as_str(), "0-0-0" | "O-O-O" | "000" | "OOO") { s = "O-O-O".into(); } else if matches!(up.as_str(), "0-0" | "O-O" | "00" | "OO") { s = "O-O".into(); }
    if let Some(m) = pos.move_from_uci(&s.replace(['-', 'x'], "").to_lowercase()) { if legal.contains(&m) { return Ok(m); } }
    // turn the interface's piece letters into K Q R B N, the longest first because of the Russian "Кр"
    let english = ["K", "Q", "R", "B", "N"];
    let mut order: Vec<usize> = (0..5).collect();
    order.sort_by_key(|&i| std::cmp::Reverse(local_letters[i].chars().count()));
    // German has K for the king as English does, so the king's letter alone does not tell
    if *local_letters != english {
        // the piece a pawn becomes ("a8=D", "a8D")
        if s.starts_with(|c: char| c.is_ascii_lowercase()) {
            if let Some(i) = (1..5).find(|&i| s.ends_with(local_letters[i])) { s.truncate(s.len() - local_letters[i].len()); s.push_str(english[i]); }
        }
        for i in order {
            let l = local_letters[i];
            if let Some(rest) = s.strip_prefix(l) { s = format!("{}{rest}", english[i]); break; }
        }
    }
    let strip = |x: &str| -> String { x.chars().filter(|c| !matches!(c, 'x' | 'X' | '-' | '=' | '+' | '#' | ':')).collect() };
    let sans: Vec<(Move, String)> = legal.iter().map(|m| (*m, pos.to_san_with(m, &legal).trim_end_matches(['+', '#']).to_string())).collect();
    if let Some((m, _)) = sans.iter().find(|(_, x)| *x == s) { return Ok(*m); }
    let want = strip(&s);
    let exact: Vec<&(Move, String)> = sans.iter().filter(|(_, x)| strip(x) == want).collect();
    if exact.len() == 1 { return Ok(exact[0].0); }
    if exact.len() > 1 { return Err(exact.iter().map(|x| x.1.clone()).collect()); }
    // "nf3": a piece letter in lower case, if that can mean only one move
    let lower = want.to_lowercase();
    let loose: Vec<&(Move, String)> = sans.iter().filter(|(_, x)| strip(x).to_lowercase() == lower).collect();
    if loose.len() == 1 { return Ok(loose[0].0); }
    // a promotion without a piece means a queen
    if let Some(q) = sans.iter().find(|(_, x)| strip(x) == format!("{want}Q")) { return Ok(q.0); }
    if !loose.is_empty() { return Err(loose.iter().map(|x| x.1.clone()).collect()); }
    // more than SAN needs ("Rhf1", "Ng1f3"): piece, file and/or rank of origin, target square, promotion
    let b: Vec<char> = want.chars().collect();
    let (piece, rest) = match b.first() { Some(c) if "KQRBN".contains(*c) => (Some(*c), &b[1..]), _ => (None, &b[..]) };
    let (promo, rest) = match rest.last() { Some(c) if "QRBNqrbn".contains(*c) && rest.len() >= 3 => (Some(c.to_ascii_uppercase()), &rest[..rest.len() - 1]), _ => (None, rest) };
    if rest.len() < 2 || rest.len() > 4 { return Err(vec![]); }
    let (to_f, to_r) = (rest[rest.len() - 2], rest[rest.len() - 1]);
    if !('a'..='h').contains(&to_f) || !('1'..='8').contains(&to_r) { return Err(vec![]); }
    let hint = &rest[..rest.len() - 2];
    let fit: Vec<&(Move, String)> = sans.iter().filter(|(m, x)| {
        let from = (m.from % 8, m.from / 8);
        let to_ok = m.to % 8 == to_f as u8 - b'a' && m.to / 8 == to_r as u8 - b'1';
        let p_ok = match piece { Some(c) => x.starts_with(c), None => x.starts_with(|c: char| c.is_ascii_lowercase()) };
        let h_ok = hint.iter().all(|&c| if ('a'..='h').contains(&c) { from.0 == c as u8 - b'a' } else if ('1'..='8').contains(&c) { from.1 == c as u8 - b'1' } else { false });
        let pr_ok = match promo { Some(q) => x.ends_with(q), None => !x.contains('=') || x.ends_with('Q') };
        to_ok && p_ok && h_ok && pr_ok
    }).collect();
    if fit.len() == 1 { return Ok(fit[0].0); }
    Err(fit.iter().map(|x| x.1.clone()).collect())
}

#[cfg(test)]
mod tests {
    use super::*;
    const EN: [&str; 5] = ["K", "Q", "R", "B", "N"];
    const TR: [&str; 5] = ["Ş", "V", "K", "F", "A"];
    const RU: [&str; 5] = ["Кр", "Ф", "Л", "С", "К"];

    const DE: [&str; 5] = ["K", "D", "T", "L", "S"];

    #[test]
    fn typed_moves_in_german() {
        let p = Position::from_fen("r1bqkbnr/1ppp1ppp/p1n5/1B2p3/4P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 0 4", false).unwrap();
        for (t, want) in [("Lxc6", "Bxc6"), ("Sg5", "Ng5"), ("De2", "Qe2"), ("Tf1", "Rf1"), ("Ke2", "Ke2"), ("0-0", "O-O"), ("Bxc6", "Bxc6"), ("d4", "d4"), ("d2d4", "d4")] { assert_eq!(san(&p, t, &DE), want, "{t}"); }
        let p = Position::from_fen("4k3/P7/8/8/8/8/8/4K3 w - - 0 1", false).unwrap();
        for (t, l, want) in [("a8=D", &DE, "a8=Q+"), ("a8S", &DE, "a8=N"), ("a8=T+", &DE, "a8=R+"), ("a8=N", &DE, "a8=N"), ("a8=K", &TR, "a8=R+"), ("a8=V", &TR, "a8=Q+"), ("a8К", &RU, "a8=N"), ("a8=R", &TR, "a8=R+")] { assert_eq!(san(&p, t, l), want, "{t}"); }
    }

    fn san(pos: &Position, s: &str, l: &[&str; 5]) -> String { parse_typed(pos, s, l).map(|m| pos.to_san(&m)).unwrap_or_else(|e| format!("ERR {}", e.join(","))) }

    #[test]
    fn typed_moves() {
        let start = Position::from_fen(super::super::position::START_FEN, false).unwrap();
        assert_eq!(san(&start, "e4", &EN), "e4");
        assert_eq!(san(&start, "e2e4", &EN), "e4");
        assert_eq!(san(&start, "e2-e4", &EN), "e4");
        assert_eq!(san(&start, "Nf3", &EN), "Nf3");
        assert_eq!(san(&start, "nf3", &EN), "Nf3");
        assert_eq!(san(&start, "Af3", &TR), "Nf3");
        assert_eq!(san(&start, "Кf3", &RU), "Nf3");
        assert_eq!(san(&start, "e5", &EN), "ERR ");
        let p = Position::from_fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", false).unwrap();
        assert_eq!(san(&p, "0-0", &EN), "O-O");
        assert_eq!(san(&p, "o-o-o", &EN), "O-O-O");
        assert_eq!(san(&p, "Rd1", &EN), "Rd1");
        let p = Position::from_fen("4k3/8/8/8/8/8/8/R3K2R w - - 0 1", false).unwrap();
        assert_eq!(san(&p, "Rf1", &EN), "Rf1");
        assert_eq!(san(&p, "Rhf1", &EN), "Rf1");
        let p = Position::from_fen("4k3/8/8/8/8/8/8/R4K1R w - - 0 1", false).unwrap();
        assert_eq!(san(&p, "Rg1", &EN), "Rg1");
        assert!(san(&p, "Rb1", &EN).starts_with("Rb1"));
        let p = Position::from_fen("4k3/8/8/8/8/2N3N1/8/4K3 w - - 0 1", false).unwrap();
        assert_eq!(san(&p, "Ne4", &EN), "ERR Nce4,Nge4");
        assert_eq!(san(&p, "Nce4", &EN), "Nce4");
        let p = Position::from_fen("4k3/P7/8/8/8/8/8/4K3 w - - 0 1", false).unwrap();
        assert_eq!(san(&p, "a8", &EN), "a8=Q+");
        assert_eq!(san(&p, "a8=N", &EN), "a8=N");
        assert_eq!(san(&p, "a7a8r", &EN), "a8=R+");
        let p = Position::from_fen("4k3/8/8/3p4/4P3/8/8/4K3 w - - 0 1", false).unwrap();
        assert_eq!(san(&p, "exd5", &EN), "exd5");
        assert_eq!(san(&p, "ed5", &EN), "exd5");
        assert_eq!(san(&p, "ed", &EN), "ERR ");
        let start = Position::from_fen(super::super::position::START_FEN, false).unwrap();
        assert_eq!(san(&start, "Ng1f3", &EN), "Nf3");
        assert_eq!(san(&start, "Ng1-f3", &EN), "Nf3");
    }
}

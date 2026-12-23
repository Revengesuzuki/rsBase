//! The maths behind the game review, independent of the UI: annotation signs from the loss of winning chance, game
//! accuracy as on Lichess, "only good move", and the short story of a game. Evaluations are from White's point of
//! view (commentary::Ev).

use crate::chess::position::Color as Side;
use crate::commentary::Ev;
use crate::i18n::{t, tv};

pub const LOSS_INACCURACY: f64 = 0.05;
pub const LOSS_MISTAKE: f64 = 0.10;
pub const LOSS_BLUNDER: f64 = 0.20;
/// for is_only_move: the best move must keep at least this much more winning chance than the second choice
pub const GREAT_GAP: f64 = 0.15;

/// NAG for the notation: ?? ? ?! (0 = none)
pub fn nag_for(loss: f64) -> u8 {
    if loss >= LOSS_BLUNDER { 4 } else if loss >= LOSS_MISTAKE { 2 } else if loss >= LOSS_INACCURACY { 6 } else { 0 }
}

/// Accuracy of a move from the win percentages (0..100) before and after it, from the mover's point of view
pub fn move_accuracy(before: f64, after: f64) -> f64 {
    if after >= before { return 100.0; }
    let raw = 103.1668100711649 * (-0.04354415386753951 * (before - after)).exp() - 3.166924740191411;
    raw.clamp(0.0, 100.0)
}

fn mean(xs: &[f64]) -> f64 { xs.iter().sum::<f64>() / xs.len() as f64 }
fn stdev(xs: &[f64]) -> f64 { let m = mean(xs); (xs.iter().map(|x| (x - m).powi(2)).sum::<f64>() / xs.len() as f64).sqrt() }

/// Game accuracy per colour, computed as on Lichess: the average of a volatility-weighted mean and the harmonic mean
/// of the move accuracies. `evals` holds every position from the start (None = unknown). Returns (white, black).
pub fn game_accuracy(evals: &[Option<Ev>], start: Side) -> (Option<f64>, Option<f64>) {
    let win: Vec<Option<f64>> = evals.iter().map(|e| e.map(|e| e.win() * 100.0)).collect();
    let n = win.len();
    if n < 2 { return (None, None); }
    let size = (n / 10).clamp(2, 8);
    let known: Vec<f64> = (0..n).map(|i| match win[i] { Some(x) => x, None => if i > 0 { win[i - 1].unwrap_or(50.0) } else { 50.0 } }).collect();
    let mut windows: Vec<&[f64]> = vec![];
    for _ in 0..size.min(n).saturating_sub(2) { windows.push(&known[0..size.min(n)]); }
    let mut i = 0;
    while i + size <= n { windows.push(&known[i..i + size]); i += 1; }
    let weights: Vec<f64> = windows.iter().map(|w| stdev(w).clamp(0.5, 12.0)).collect();
    let (mut pw, mut pb): (Vec<(f64, f64)>, Vec<(f64, f64)>) = (vec![], vec![]);
    for i in 0..n - 1 {
        let (Some(a), Some(b)) = (win[i], win[i + 1]) else { continue };
        let white = (i % 2 == 0) == (start == Side::W);
        let (before, after) = if white { (a, b) } else { (100.0 - a, 100.0 - b) };
        let item = (move_accuracy(before, after), weights.get(i).copied().unwrap_or(1.0));
        if white { pw.push(item) } else { pb.push(item) }
    }
    let acc = |l: &[(f64, f64)]| -> Option<f64> {
        if l.is_empty() { return None; }
        let wsum: f64 = l.iter().map(|x| x.1).sum();
        let weighted = l.iter().map(|x| x.0 * x.1).sum::<f64>() / wsum;
        let harmonic = l.len() as f64 / l.iter().map(|x| 1.0 / x.0.max(1e-9)).sum::<f64>();
        Some((weighted + harmonic) / 2.0)
    };
    (acc(&pw), acc(&pb))
}

/// The only good move ("Great move"): the best line keeps a clearly better winning chance than the second. Positions
/// that are already decided do not count.
pub fn is_only_move(best: Ev, second: Ev, mover: Side) -> bool {
    let (wb, ws) = (best.win(), second.win());
    let (b, s) = if mover == Side::W { (wb, ws) } else { (1.0 - wb, 1.0 - ws) };
    b - s >= GREAT_GAP && b > 0.1 && s < 0.9
}

// ---------------------------------------------------------------------- the story

/// One move of the main line with its evaluations (White's view)
#[derive(Clone, Debug)]
pub struct Ply { pub no: String, pub san: String, pub mover: Side, pub be: Ev, pub ae: Ev }

/// A part of a sentence; with `ply` it is a move that can be clicked
#[derive(Clone, Debug, PartialEq)]
pub struct Part { pub text: String, pub ply: Option<usize> }

/// -3 (Black winning) .. 3 (White winning). The steps are at about +0.8, +1.7 and +2.6, where the verdict line of the
/// commentary box changes its words in a middlegame, so that the report does not deny an advantage that the box names.
pub fn standing(e: Ev) -> i32 {
    if let Some(m) = e.mate { if m != 0 { return if m > 0 { 3 } else { -3 }; } }
    let w = e.win();
    if w >= 0.72 { 3 } else if w >= 0.65 { 2 } else if w >= 0.57 { 1 } else if w > 0.43 { 0 } else if w > 0.35 { -1 } else if w > 0.28 { -2 } else { -3 }
}

pub fn standing_text(s: i32) -> String {
    if s == 0 { return t("the game was level"); }
    let k = (s.unsigned_abs() - 1) as usize;
    t(if s > 0 { ["White was slightly better", "White was clearly better", "White was winning"][k] } else { ["Black was slightly better", "Black was clearly better", "Black was winning"][k] })
}

/// The words to show for the reason why a game ended, which is stored in English (PGN Termination)
pub fn reason_text(r: &str) -> String {
    match r {
        "checkmate" | "stalemate" | "insufficient material" | "50-move rule" | "threefold repetition" | "time forfeit" | "adjudicated (level)" | "engine returned no move" => t(r),
        _ => {
            if let Some(x) = r.strip_prefix("adjudicated (").and_then(|x| x.strip_suffix(')')) { return tv("adjudicated ({score})", &[("score", x)]); }
            if let Some(x) = r.strip_suffix("-move limit").filter(|x| x.chars().all(|c| c.is_ascii_digit()) && !x.is_empty()) { return tv("{n}-move limit", &[("n", x)]); }
            if let Some(x) = r.strip_suffix("-ply limit").filter(|x| x.chars().all(|c| c.is_ascii_digit()) && !x.is_empty()) { return tv("{n}-ply limit", &[("n", x)]); }
            r.to_string()
        }
    }
}

fn ply_loss(p: &Ply) -> f64 { let (b, a) = (p.be.win(), p.ae.win()); if p.mover == Side::W { b - a } else { a - b } }

fn text(s: String) -> Part { Part { text: s, ply: None } }

/// A sentence that contains a move. The translation decides where the move goes ({move}).
fn with_move(s: &str, plies: &[Ply], i: usize) -> Vec<Part> {
    let (a, b) = s.split_once("{move}").unwrap_or((s, ""));
    let mut out = vec![];
    if !a.is_empty() { out.push(text(a.to_string())); }
    out.push(Part { text: format!("{}{}", plies[i].no, plies[i].san), ply: Some(i) });
    if !b.is_empty() { out.push(text(b.to_string())); }
    out
}

/// "The game in short": a few sentences about how an analysed game went
pub fn game_story(plies: &[Ply], result: &str, termination: &str, opening: &str) -> Vec<Vec<Part>> {
    let mut out: Vec<Vec<Part>> = vec![];
    if plies.is_empty() { return out; }
    let w = |c: Side, a: &str, b: &str| t(if c == Side::W { a } else { b });
    let st: Vec<i32> = plies.iter().map(|p| standing(p.ae)).collect();
    let st0 = standing(plies[0].be);
    if !opening.is_empty() { out.push(vec![text(tv("The opening was the {opening}.", &[("opening", opening)]))]); }

    // 1. when one side first got a clear advantage, and the move that gave it
    let mut first: Option<usize> = None;
    if st0.abs() >= 2 {
        let u = tv("{standing} from the start.", &[("standing", &standing_text(st0))]);
        let mut c = u.chars();
        let u = match c.next() { Some(f) => f.to_uppercase().collect::<String>() + c.as_str(), None => u };
        out.push(vec![text(u)]);
    } else {
        first = st.iter().position(|s| s.abs() >= 2);
        match first {
            None => out.push(vec![text(t("Neither side got a clear advantage at any point."))]),
            Some(f) => {
                let gainer = if st[f] > 0 { Side::W } else { Side::B };
                let good = plies[f].mover == gainer;
                let sd = standing_text(st[f]);
                let s = if good {
                    if f > 0 { w(gainer, "The balance held until {move}, which gave White a clear advantage.", "The balance held until {move}, which gave Black a clear advantage.") }
                    else { w(gainer, "{move} gave White a clear advantage at once.", "{move} gave Black a clear advantage at once.") }
                } else if f > 0 { tv("The balance held until {move}, the first real mistake: after it {standing}.", &[("standing", &sd), ("move", "{move}")]) }
                else { tv("{move} was a mistake straight away: after it {standing}.", &[("standing", &sd), ("move", "{move}")]) };
                out.push(with_move(&s, plies, f));
            }
        }
    }

    // 2. turning points: the three biggest at most, in the order of the game
    #[derive(Clone, Copy)]
    struct Turn { i: usize, what: u8, l: f64 }
    let mut turns: Vec<Turn> = vec![];
    for i in 0..plies.len() {
        if Some(i) == first { continue; }
        let before = if i > 0 { st[i - 1] } else { st0 };
        let sign = if plies[i].mover == Side::W { 1 } else { -1 };
        let (was, now) = (before * sign, st[i] * sign);
        if now >= was || ply_loss(&plies[i]) < 0.15 { continue; }
        let what = if was >= 2 && now <= 0 { if now < 0 { 1 } else { 2 } }
            else if was >= 0 && now <= -2 { if now <= -3 { 3 } else { 4 } }
            else if was == 3 && now <= 1 { 5 } else { 0 };
        if what > 0 { turns.push(Turn { i, what, l: ply_loss(&plies[i]) }); }
    }
    turns.sort_by(|a, b| b.l.partial_cmp(&a.l).unwrap_or(std::cmp::Ordering::Equal));
    turns.truncate(3);
    turns.sort_by_key(|x| x.i);
    for tr in &turns {
        let sd = standing_text(st[tr.i]);
        let key = match tr.what {
            1 => "{move} turned the game around: after it {standing}.", 2 => "{move} let the advantage slip: after it {standing}.",
            3 => "{move} lost the game on the spot: after it {standing}.", 4 => "{move} gave away a clear advantage: after it {standing}.",
            _ => "{move} threw away a winning position: after it {standing}.",
        };
        out.push(with_move(&tv(key, &[("standing", &sd), ("move", "{move}")]), plies, tr.i));
    }

    // 3. a side that was winning and did not win
    let winner = match result { "1-0" => Some(Side::W), "0-1" => Some(Side::B), _ => None };
    let mut missed = false;
    for c in [Side::W, Side::B] {
        if winner == Some(c) || result == "*" { continue; }
        let sign = if c == Side::W { 1 } else { -1 };
        let Some(at) = st.iter().position(|s| s * sign >= 3) else { continue };
        if turns.iter().any(|tr| plies[tr.i].mover == c && tr.i > at) { continue; }
        missed = true;
        let draw = result == "1/2-1/2";
        let s = w(c, if draw { "White was winning after {move}, but the game ended in a draw." } else { "White was winning after {move}, but the game ended in a loss for White." },
            if draw { "Black was winning after {move}, but the game ended in a draw." } else { "Black was winning after {move}, but the game ended in a loss for Black." });
        out.push(with_move(&s, plies, at));
    }

    // 4. the finish
    let how = if termination.is_empty() { String::new() } else { format!(" ({})", reason_text(termination)) };
    if let Some(win) = winner {
        let sign = if win == Side::W { 1 } else { -1 };
        let mut k = plies.len();
        while k > 0 && st[k - 1] * sign >= 3 { k -= 1; }
        if k < plies.len() && plies.len() - k >= 4 && Some(k) != first && !turns.iter().any(|tr| tr.i == k) {
            let s = tv(if win == Side::W { "From {move} on White was winning and kept it to the end; White won{how}." } else { "From {move} on Black was winning and kept it to the end; Black won{how}." },
                &[("how", &how), ("move", "{move}")]);
            out.push(with_move(&s, plies, k));
        } else {
            out.push(vec![text(tv(if win == Side::W { "White won{how}." } else { "Black won{how}." }, &[("how", &how)]))]);
        }
    } else if result == "1/2-1/2" && !missed {
        out.push(vec![text(tv("The game was drawn{how}.", &[("how", &how)]))]);
    }
    out
}

// ---------------------------------------------------------------------- phases and key moments

/// Where the game changed character, as indexes into the plies given to game_story: the first move after the theory,
/// the move that took the last queen off, and the move into the ending. None when it did not happen or the game
/// started there.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Phases { pub out_of_book: Option<usize>, pub queens_off: Option<usize>, pub ending: Option<usize> }

/// An ending: the pieces of both sides together (N and B 3, R 5, Q 9, no pawns) are worth at most 26. The training
/// statistics use the same rule (trainlogic::phase_of). `board` holds the piece letters.
pub fn is_ending(board: &[u8]) -> bool {
    board.iter().map(|&p| match p.to_ascii_lowercase() { b'n' | b'b' => 3, b'r' => 5, b'q' => 9, _ => 0 }).sum::<u32>() <= 26
}

/// The phases of a game, from the position before the first ply (`start`), the position after each ply (`boards[i]`)
/// and whether each ply was a book move. A new queen from a promotion does not undo "queens off".
pub fn phases(start: &[u8], boards: &[&[u8]], book: &[bool]) -> Phases {
    let mut ph = Phases::default();
    let queens = |b: &[u8]| b.iter().any(|&p| p == b'Q' || p == b'q');
    if book.first() == Some(&true) { ph.out_of_book = book.iter().position(|&x| !x); }
    if queens(start) { ph.queens_off = boards.iter().position(|b| !queens(b)); }
    if !is_ending(start) { ph.ending = boards.iter().position(|b| is_ending(b)); }
    ph
}

/// One sentence about the phases with clickable moves: "The game left theory with 9...Nbd7; the queens came off with
/// 21.Qxd8+; the ending began with 27.Rxd7." The translation of each clause decides where its move goes.
pub fn phases_sentence(plies: &[Ply], ph: &Phases) -> Option<Vec<Part>> {
    let mut clauses: Vec<(&str, usize)> = vec![];
    if let Some(i) = ph.out_of_book { clauses.push(("the game left theory with {move}", i)); }
    match (ph.queens_off, ph.ending) {
        (Some(q), Some(e)) if q == e => clauses.push(("the queens came off and the ending began with {move}", q)),
        (q, e) => {
            if let Some(i) = q { clauses.push(("the queens came off with {move}", i)); }
            if let Some(i) = e { clauses.push(("the ending began with {move}", i)); }
        }
    }
    clauses.retain(|c| c.1 < plies.len());
    if clauses.is_empty() { return None; }
    let mut out: Vec<Part> = vec![];
    for (k, (key, i)) in clauses.iter().enumerate() {
        let mut parts = with_move(&t(key), plies, *i);
        if k == 0 {
            if let Some(first) = parts.first_mut().filter(|p| p.ply.is_none()) {
                let mut c = first.text.chars();
                first.text = c.next().map(|f| f.to_uppercase().collect::<String>() + c.as_str()).unwrap_or_default();
            }
        } else {
            out.push(text("; ".into()));
        }
        out.extend(parts);
    }
    out.push(text(crate::i18n::stop().into()));
    Some(out)
}

/// How much a mistake matters for the key moments: the loss of winning chance, weighted by how sharp the position
/// was. `gap` is how much more winning chance the best move kept than the second one (MultiPV 2, mover's view). Where
/// only one move held, the loss counts up to 1.0; where many moves were as good, it counts half. Without a second
/// line the position counts as middling (0.75).
pub fn moment_weight(loss: f64, gap: Option<f64>) -> f64 {
    loss * (0.5 + gap.unwrap_or(0.25).clamp(0.0, 0.5))
}

/// The largest number of key moments in the report; the novelty is added to them
pub const KEY_MOMENTS: usize = 5;

/// A story as plain text, for a PGN comment
pub fn story_text(story: &[Vec<Part>]) -> String {
    story.iter().map(|s| s.iter().map(|p| p.text.as_str()).collect::<String>()).collect::<Vec<_>>().join(" ")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn signs_and_only_move() {
        assert_eq!(nag_for(0.25), 4);
        assert_eq!(nag_for(0.12), 2);
        assert_eq!(nag_for(0.06), 6);
        assert_eq!(nag_for(0.01), 0);
        assert!(is_only_move(Ev::cp(150), Ev::cp(-100), Side::W));
        assert!(!is_only_move(Ev::cp(150), Ev::cp(100), Side::W));
        assert!(is_only_move(Ev::cp(-150), Ev::cp(100), Side::B));
        assert!(!is_only_move(Ev { cp: None, mate: Some(3) }, Ev::cp(900), Side::W));
    }

    /// the JS_* values come from an earlier JavaScript implementation of the same formulas
    #[test]
    fn accuracy_matches_js() {
        let cps = [20, 30, 25, -40, -35, -150, -140, -145, 60, 55, 50, 400, 380, 390];
        let ev: Vec<Option<Ev>> = cps.iter().map(|&c| Some(Ev::cp(c))).collect();
        let (w, b) = game_accuracy(&ev, Side::W);
        assert!((w.unwrap() - JS_W).abs() < 1e-6, "{w:?}");
        assert!((b.unwrap() - JS_B).abs() < 1e-6, "{b:?}");
        assert!((move_accuracy(60.0, 40.0) - JS_MOVE).abs() < 1e-9);
        let mut ev2 = ev.clone();
        ev2[5] = None;
        let (w2, b2) = game_accuracy(&ev2, Side::B);
        assert!((w2.unwrap() - JS_W2).abs() < 1e-6 && (b2.unwrap() - JS_B2).abs() < 1e-6, "{w2:?} {b2:?}");
    }
    const JS_W: f64 = 88.1322205402099;
    const JS_B: f64 = 68.08287030782765;
    const JS_MOVE: f64 = 40.016818741417126;
    const JS_W2: f64 = 98.85857035939902;
    const JS_B2: f64 = 60.05583979916332;

    #[test]
    fn story_turning_point() {
        let mk = |no: &str, san: &str, mover: Side, a: i32, b: i32| Ply { no: no.into(), san: san.into(), mover, be: Ev::cp(a), ae: Ev::cp(b) };
        let plies = vec![mk("1.", "e4", Side::W, 20, 30), mk("1...", "e5", Side::B, 30, 25), mk("2.", "Qh5", Side::W, 25, -400), mk("2...", "Nc6", Side::B, -400, -390)];
        let s = game_story(&plies, "0-1", "", "");
        assert_eq!(s[0].iter().find(|p| p.ply.is_some()).unwrap().text, "2.Qh5");
        assert!(story_text(&s).ends_with("Black won."), "{}", story_text(&s));
    }

    #[test]
    fn standing_agrees_with_the_verdict_line() {
        for (cp, s) in [(0, 0), (60, 0), (110, 1), (200, 2), (289, 3), (-200, -2), (-289, -3)] { assert_eq!(standing(Ev::cp(cp)), s, "{cp}"); }
    }

    fn board(fen: &str) -> Vec<u8> { crate::chess::position::Position::from_fen(fen, false).unwrap().board.to_vec() }

    #[test]
    fn endings_by_material() {
        assert!(!is_ending(&board(crate::chess::position::START_FEN)));
        // two rooks and a minor piece each: 26
        assert!(is_ending(&board("2rr2k1/5ppp/4b3/8/8/4N3/5PPP/2RR2K1 w - - 0 1")));
        assert!(!is_ending(&board("2rr2k1/5ppp/4bn2/8/8/4N3/5PPP/2RR2K1 w - - 0 1"))); // one knight more: 29
        assert!(is_ending(&board("3q2k1/5ppp/8/8/8/8/5PPP/3Q2K1 w - - 0 1"))); // queen against queen
        // the same rule as the training statistics
        for fen in ["2rr2k1/5ppp/4b3/8/8/4N3/5PPP/2RR2K1 w - - 0 1", "r2q1rk1/pp2bppp/2n1pn2/3p4/3P4/2N1PN2/PP2BPPP/R2Q1RK1 w - - 0 20"] {
            let pos = crate::chess::position::Position::from_fen(fen, false).unwrap();
            assert_eq!(is_ending(&pos.board), crate::trainlogic::phase_of(&pos) == "endgame", "{fen}");
        }
    }

    #[test]
    fn phases_are_found_and_said_in_one_sentence() {
        let start = board(crate::chess::position::START_FEN);
        let mid = board("r2q1rk1/pp2bppp/2n1pn2/3p4/3P4/2N1PN2/PP2BPPP/R2Q1RK1 w - - 0 10");
        let noq = board("r4rk1/pp2bppp/2n1pn2/3p4/3P4/2N1PN2/PP2BPPP/R4RK1 w - - 0 12");
        let end = board("2r3k1/5ppp/4b3/8/8/4N3/5PPP/2R3K1 w - - 0 30");
        let boards: Vec<&[u8]> = vec![&mid, &mid, &noq, &noq, &end, &end];
        let ph = phases(&start, &boards, &[true, true, false, false, false, false]);
        assert_eq!(ph, Phases { out_of_book: Some(2), queens_off: Some(2), ending: Some(4) });
        let mk = |no: &str, san: &str, mover: Side| Ply { no: no.into(), san: san.into(), mover, be: Ev::cp(0), ae: Ev::cp(0) };
        let plies = vec![mk("1.", "d4", Side::W), mk("1...", "d5", Side::B), mk("2.", "Qxd8+", Side::W), mk("2...", "Kxd8", Side::B), mk("3.", "Rxd7", Side::W), mk("3...", "Kxd7", Side::B)];
        let s = phases_sentence(&plies, &ph).unwrap();
        assert_eq!(story_text(&[s.clone()]), "The game left theory with 2.Qxd8+; the queens came off with 2.Qxd8+; the ending began with 3.Rxd7.");
        assert_eq!(s.iter().filter(|p| p.ply.is_some()).count(), 3);
        // the same move takes the queens off and starts the ending, so there is only one clause
        let ph2 = Phases { out_of_book: None, queens_off: Some(2), ending: Some(2) };
        assert_eq!(story_text(&[phases_sentence(&plies, &ph2).unwrap()]), "The queens came off and the ending began with 2.Qxd8+.");
        // nothing happened (the game starts outside the book and keeps its queens), so there is no sentence
        assert!(phases_sentence(&plies, &Phases::default()).is_none());
        assert_eq!(phases(&start, &boards, &[false; 6]).out_of_book, None);
        assert_eq!(phases(&end, &boards, &[false; 6]).ending, None);
    }

    #[test]
    fn sharp_mistakes_rank_higher() {
        // the same loss weighs more where only one move held
        assert!(moment_weight(0.12, Some(0.4)) > moment_weight(0.12, Some(0.0)));
        // a big blunder in a quiet position still outranks a small slip in a sharp one
        assert!(moment_weight(0.40, Some(0.0)) > moment_weight(0.12, Some(0.5)));
        assert!((moment_weight(0.2, None) - 0.15).abs() < 1e-12);
    }
}

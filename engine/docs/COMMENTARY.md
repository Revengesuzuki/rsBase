<p align="center"><a href="../README.md">rsengine</a> &nbsp;/&nbsp; Commentary</p>

# Commentary

How rsengine puts a move or a position into words. The app uses these commands for the box beside the board, for
game analysis and for the Explain button.

## Moves and positions (explain, describe)

rsengine writes plain-English commentary from what is on the board (`src/explain/`), used by the rsBase app for game
analysis and the "Explain" button. Each clause is built from facts it finds: captures and
recaptures, hanging pieces, forks, pins, discovered attacks, mate threats made or parried, sacrifices, the material
outcome of the engine lines, and positional changes measured with the evaluation's own terms (king safety, pawn
structure, passed pawns, activity, space). Wording varies with the position.

The position description also names piece roles and placement: an overloaded defender, the only piece that stops a
mate in one (without it the mate works), a defender pinned to its king that cannot take back, a fork the other side
threatens, a discovered check or attack on the queen ready to play, a battery aimed at a square next to the king,
rooks doubled on an open or half-open file, a weak colour complex in front of a king, the more central king in a
queenless endgame, and a rook behind a passed pawn. With `pv` it ends with the quiet plan of the engine line.
The move commentary uses the same roles: a capture that removes the only piece stopping a mate, a move that pulls
that piece away and allows the mate, and a capture whose only defender is pinned and cannot take back.
```
explain fen <FEN> played <uci> [forms 1] [prev <uci> [prevscore cp|mate N]] [was <uci>] [before cp|mate N] [after cp|mate N] [alt <uci> altscore cp|mate N]
        [best <uci>...] [reply <uci>...] [line2 <uci>... score2 cp|mate N] [line3 <uci>... score3 cp|mate N]
describe fen <FEN> [eval cp|mate N] [prev <FEN>] [keys 1] [pv <uci>...]
```
`prev` is the position before the last move: the description then says what the move changed, once ("Material is
level again.", "White's pawn on d5 is now passed.", "White's pawn on d4 is no longer isolated.", "Black no longer has
the bishop pair."), and leaves out the standing fact about the same squares. `keys 1` separates the sentences with
U+001E and puts a tab and one `key` or `key=value` per sentence after them: the key names the fact (`material`,
`term_passed_w:d5`), the value what it says now (`P+1` for the material balance; for a square fact the piece on each
named square, with `i`/`p`/`d` for an isolated, passed or doubled pawn). A plan with an end point adds its goals
after a `/`: `plan:d5=Pip/b:Kd6|xd5` is Black's plan, done when the king stands on d6 or Black captures on d5.
Goals are separated by `,`, alternatives by `|`: `Pd4` a pawn of that side on d4 (piece letters `PNBRQK`), `*e5`
any piece but a pawn on e5, `Rd` a rook on the d-file, `xd5` a capture on d5. The app keeps a memory of keys and
values over the game line, and from the goals it says when a plan is carried out or stopped.
`forms 1` sends the move text in every wording of its first clause ("recaptures the pawn on d4" and "takes back the
pawn on d4"), rsengine's own first, separated by U+001D, then a tab and one frame per wording (`1.5acfbf44.0`: clause
kind, phrase family, wording; `-` when the clause has one wording), and then a tab and `sacrifice` when the move gives
up a piece and that is sound, which the app needs for the label Brilliant in every language. The app picks the wording that no move text of
the last ten plies used, so the box does not open three moves in a row with the same verb. Without `forms 1` the
answer is the plain text, as before.
`before`/`after` are engine scores from the mover's point of view, `best` the engine line before the move, `reply` the
line after it, `alt`/`altscore` the engine's second choice (MultiPV 2) in the position before. The answer is one line:
`explanation <text>` or `description <text>`. No engine search is run; the only search is the small material search
for "why not" below.

`prevscore` is the best score before the opponent's last move (`prev`), from the mover's point of view. When the
opponent's move gave away at least 10% win chance, and the played move gives back at least 8% and at least 60% of that,
the move is a missed chance (not when the mover was already winning, 90%, before the opponent's move): "The opponent's
last move was a mistake, and 3.Nxh4 would have won the queen." It replaces the "Better was ..." sentence.

"Why not" (`src/explain/refute.cpp`): when the played move is good (the engine's choice, or under 3% lost), a capture
that wins more by the static exchange count than the played move (at least 80) is tried with a small material search.
The capturing side may answer with any legal move, the other side only with captures, checks and promotions (in a
second, shallower pass its first reply may also be quiet); both may stop when the position suits them, and a line
counts only when it ends with the other side's move. The capture is named when it ends at least 80 below the material
before it and below what the same search gives after the played move, in at most six plies: "7.fxg5 does not work:
after 7.fxg5 Qxg1, White has lost two pawns", or "... runs into mate: <line>". Not when the engine's second choice
(`alt`) is that capture and within 5% win chance. Each search stops after 30,000 nodes and then says nothing.
Beside a quiet move three more sources are asked, in this order: the engine's own choice at this side's previous turn
(`was`: "46.Re7 no longer works: after 46.Re7 Ra2+ ..."), its second and third lines when they lose material the played
move keeps and at least 10% win chance (the line itself is the reason), and a check or an attack that looks sound. All
are silent when the opponent already threatens to win something: then the threat is the reason, and most moves fail.

When a move loses ground and the reply alone does not show why, the two lines are compared: both are read at their
first quiet point after the last capture (at the same depth, so one line is not cut before a capture the other shows),
and the material is named from the piece counts ("After 8.Bg5 hxg5 9.Nxg5 White is down a piece for a pawn, while
after 8.Nd5 Be7 9.h5 Nc6 10.b4 Nxd5 11.cxd5 material is level"). With equal material, the evaluation terms of the two
end positions are compared and only what is worse for the mover is said. With `alt`, a position where the second
choice is at least 15% win chance behind the first gets one sentence: "the only good move" when it was played, "a hard
position" when it was not. Taking a loose piece or recapturing never counts as an only move.
All judgements of a score use one win-chance curve, the app's (and Lichess's) `1/(1+exp(-0.00368208*cp))`: the cost
of a move (5% for "the better move", 8% for the refutation and the evaluation sentence), and the "only move" rule.
The verdict words come from the expected score of rsengine's WDL model instead (`src/explain/score.hpp`): below 55%
balanced, up to 65% slightly better, up to 80% clearly better, above that winning. The position description does not say
who is better; the app asks for that line with `verdict fen <FEN> cp|mate N`. With `eval`, a side that has less material but is not worse gets "White is a pawn down but has
compensation: more active pieces" (the largest evaluation term in its favour, or a lead in development), only in a
quiet position.

The position description names a **key defender** (at most one): the knight or bishop without which the opponent wins
material or mates, found by taking each minor piece off the board and searching again (`key_piece`: the score must
change by two pawns more than the piece is worth). The piece must guard a square that the other side goes to in the
line found; a piece that only blocks a line is not named. In a rook ending it names a **passive rook** that has to guard a pawn,
and for a winning side a **second front**: one weak, well guarded pawn, and a pawn break of the engine's line at least
three files away. The bishop pair is not mentioned in a closed position (three or more blocked pawn pairs).

Statements about winning something are checked before they are written:
- A gain from an engine line does not count when the opponent wins it back with a capture right after the end of the
  line, or later in the same line. When the score is below 0.40 pawns for the side that would then be ahead in
  material, or three pawns below the new material balance, "White wins a pawn" is left out.
- A pawn is called takeable, threatened or saved only when a short search (depth 7, at most 40,000 nodes) agrees. The
  poisoned pawn on b2 and the pawn on c4 in the Queen's Gambit are therefore not named. "Can be taken" and
  "threatens"/"prepares" a capture are checked for pieces too: the threatened capture must gain at least a pawn against
  the position before it (half a pawn when it takes a pawn). A side that is more than six pawns ahead after the capture
  is not asked for that gain.
- "Recaptures" needs a capture on the move before. "Removes the defender" needs a captured piece that guarded the
  target, and "protects" after a capture needs a new guard.
- A queen does not pin or skewer anything against a guarded queen. A move that can be answered by an even trade of the
  moved piece is no fork. A knight for a guarded bishop is a trade, so nothing is won and the bishop is not trapped.
- "The idea is ..." names a capture only when the move made it possible or supports it.

Evaluation terms in the move commentary are weighted (king safety and passed pawns first, then the pawn structure,
activity, placement, and space last, which needs twice the change) and contrasted with the engine's best move (or its
second choice when the best move was played): a term that the other move changes the same way, by at least half as
much, is not named, and a change for the worse that the better move does not make reads "12.g4 weakens White's king
position, unlike 12.Bd6". An even trade (SEE 0: a piece for a piece of about the same value, or pawn takes pawn) is set
against the material balance: the side ahead usually wants to trade pieces, the side behind pawns; approvingly when the
move keeps the evaluation, as a warning when it costs 5% or more. The main part of a move text stays at about three
sentences: a side issue ("It also ...") of a move whose refutation is already shown is left out when it would be a
fourth.

Endgame knowledge that is exact on the board:
- King and pawn against king (`src/explain/kpk.cpp`, an exact table built in memory by retrograde analysis on first
  use, about 0.1 s): the key squares of the pawn (two ranks ahead for a pawn on its 2nd-4th rank, one and two ranks
  ahead on the 5th-6th, the two squares next to the corner for a rook's pawn). A win with the attacking king on a key
  square says so; a draw with the defending king in front of the pawn says the king cannot force its way to the key
  squares, with the opposition (direct, distant or diagonal) when the defender has it; the verdict is the exact result.
- The wrong bishop: bishop and rook's pawn(s) against a bare king, the bishop not of the promotion square's colour.
  With the defending king in the 2x2 corner box it is a draw (the corner can never be attacked); otherwise the text
  says the pawn only wins if the king is kept out of the corner.
- Bishops of opposite colours: passed pawns of one side three or more files apart "usually win"; with rooks or queens
  on, a bishop aiming at the squares around the enemy king (which the other bishop can never contest) "tends to favour
  the attacker".
- Rook and pawn against rook: the Lucena position (pawn on the 7th, its king in front, the defending king cut off by
  the rook; the bridge), the Philidor defence (rook on its third rank, pawn and king not beyond the 5th, the defending
  king in front of the pawn), and a king cut off from the pawn along a file. Lucena and Philidor are left out when the
  engine's score disagrees with their known result.

Middlegame plans: locked pawn chains (French type d4-e5 against e6-d5, King's Indian type e4-d5 against d6-e5, and
any other locked two-pawn chain) with each side's break against the base of the other chain, named only when the
pawn can get there; a knight's route to an outpost (`bring a knight to the outpost on d5 (Nc3-e2-f4-d5)`, at most three
moves over empty squares that no enemy pawn attacks and no enemy piece attacks undefended); and a knight on the rim
with at most two safe squares, with the shortest route (two moves) to a square with at least three more.

The worst piece (none while two or more minor pieces are undeveloped):
- Minor piece: the knight on the rim above, or a bishop with at most two safe squares (not on an own piece, not
  attacked by an enemy pawn) that has two own pawns in front of it on its diagonals, is not on its first rank, not
  next to its own king and not aimed at an enemy piece. The bishop needs the engine line (`pv`): the square comes
  from the line (where the bishop goes with quiet moves in its first twelve plies), it must be reachable now in two
  moves over safe squares and give at least three more safe squares. Without a line there is no bishop route: our own
  pick of the square cost about a pawn on grandmaster positions. Of a knight and a bishop, the one with fewer safe
  squares is named. `improve the bishop on d7, which has only 2 safe squares (Bd7-e6)`; with no safe square at all
  the text says `which has no safe square`.
- Rook: only when none of the side's rooks is on an open or half-open file yet, castling is no longer possible, the
  position is quiet (no side wins material with a capture now) and the rook stands with an own pawn at most two
  squares in front of it and at most five safe squares. The route (two moves at most; before the endgame along its
  first two ranks) goes to an open file, else a half-open one; fewer moves and the more central file first.
  `bring the rook on a1 to the open c-file (Ra1-c1)`. It takes the place of "use the half-open d-file for the rooks".
- The first move of the route must be legal (for the side not to move: the piece is not pinned to its king).
- Measured on grandmaster positions (side to move, rsengine depth 11, the route's first move against the best move):
  rook median 26 cp, in the top three 37 of 90; the rim knight median 51 cp.

Named structures (masks written for White, mirrored by rank for Black; at most one per position, from the
middlegame on):
- Hedgehog: a6, b6, d6, e6 without a c-pawn against c4 + e4 without a d-pawn; breaks ...b5 / ...d5.
- Maroczy bind: c4 + e4 without a d-pawn against d6 without a c-pawn; the bind controls d5; breaks ...b5 / ...f5.
- Benoni: d5 with an e-pawn and no c-pawn against c5 + d6 with no e-pawn, and only when the counts confirm the
  central majority (d- to f-files) and the queenside majority (a- to c-files); e5 and ...b5.
- Stonewall: c3, d4, e3, f4. A knight on e5 (if there is a knight and e5 is empty), e4 as a hole (no own pawn can
  ever cover it and the other side has a minor piece), the bishop on the pawns' colour.
- Open Sicilian (e4 without a d-pawn and with the c-pawn at home, against d6 without a c-pawn): d6 + e5 with no pawn
  left that can cover d5 → the d5 hole and the ...d5 break (skipped when the other side's knight already sits on d5:
  the outpost sentence says it); d6 + e6 → Scheveningen with ...d5 / ...e5; d6 + g6 with e7 and a bishop on g7 →
  Dragon. With the colours reversed the name says "reversed".
A break is named only when an own pawn stands behind its square on the same file with every square up to and
including it empty. A break the structure sentence names is not repeated in the plan list after it ("...d6-d5
break"); a piece route to the same square ("Nc3-d5") stays.

Tests: `make -f Makefile -f tests/explain-tests.mk explain-tests` (after `make`) runs `tests/test_explain.cpp` (hand-made move cases),
`tests/test_explain_compare.cpp` (line comparison and only moves on real rsengine lines, every English sentence
replayed on the board, all ten languages) and
`tests/test_explain_ref.cpp`, the **reference set** for the position description: positions of known themes (IQP,
hanging pawns, Carlsbad, Hedgehog, Maroczy, Benoni, Stonewall, Sicilian structures, outposts, bad bishop, rook and pawn endgames, the rule of the square, draws with extra
material, mates) with what the text must say and must not say, plus general checks on every text (no repeated
sentence, no piece advice in pawn endgames, no castling advice in endgames, a verdict that agrees with a mate on the
board). `test_explain_ref sweep N` runs the general checks on every position of N random games.
`tests/test_explain_claims.cpp` re-checks every checkable fact of the English text with its own code (key squares,
opposition, the wrong bishop, passed pawns files apart, Lucena/Philidor/cut-off geometry, chain breaks, knight, bishop and rook routes,
compensation and trade material), on random games and on random endgames of the kinds above. When the commentary is
changed, these must pass; a new idea gets a new case first. Keys, cuckoo tables, upcoming repetition and the fifty-move rule: `tests/test_keys.cpp`
(`g++ -std=c++20 -O2 -Isrc tests/test_keys.cpp $(ls src/*/*.cpp | grep -v main.cpp) -o test_keys -pthread`).

## A line in words (walk)

```
walk fen <FEN> [score cp|mate N] [prev <uci>] [plies N] line <uci>...
```
The engine's line, move by move, for "Explain the engine's line" in the app. The score is that of the line, from the side
to move. The answer is one line: `walkthrough `, then for each move the move, U+001F and its text, separated by
U+001E, and after a tab the text about the end. A line that breaks off on a check or in an exchange is cut before it, and
`plies` (12 if it is missing) limits its length.

A move gets the text of `explain`, without the remark that the engine agrees and without what the rest of the line wins.
When `explain` has nothing to say, the moves after it can give a reason: the piece or pawn goes on to another square
("45.Kd3 heads for b6 (Kd3-c4-b5-b6)"), one of the next three moves of the same side was not legal without it
("12...a5 makes 15...Ba6 possible") or would have lost material ("12...a6 supports 13...b5"), or a pawn takes a square
from a knight or bishop that would have attacked something there ("13.a3 keeps the knight on c6 out of b4"). Then come
facts of the board: the only legal answer to a check, a king that gets out of check, a move that connects the rooks,
and a pawn move that gives a castled king its first escape square from the back rank. Otherwise the text stays empty.
The end says what one side has won in the line, and then what `describe` says about the last position.

## Complexity (complexity)

How hard each position of a game is for the side to move (`src/explain/complexity.cpp`), for the complexity strip of
the rsBase game report. Every legal move is played and resolved with a short capture search (6 plies, losing captures
skipped) plus a check for a mate in one in reply; the values are turned into expected score (the scale of the move
labels), so giving back part of a big lead does not count. A move is good when it loses at most 4% of the expected
score against the best one, losing when it loses 15% or more. The score (0–100) grows with how few good moves there are
among how many wrong ones and with the share of losing moves, squared so that only narrow paths stand out (on rsengine's
own games about one position in five reaches 60). A forced move, a position where every move is good, and one where
every good move takes back on the square of the last move or takes a loose piece score low. No search is run; a whole
game takes a few tens of milliseconds.
```
complexity fen <FEN> [moves <uci>...]
```
The answer is one line: `complexity` and `score:good/moves` for the start position and the position after each move
(it stops at the first illegal move), then `tension` and `value@square` for the same positions: how much of the web of
attacks and defences runs through pieces that are under attack, in thousandths, and the piece with the largest share
(`-` when nothing is attacked). Tests: `tests/test_complexity.cpp`, run with the commentary tests.

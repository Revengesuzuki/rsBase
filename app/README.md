<h1 align="center">The rsBase app</h1>

<p align="center">Analysis, databases, openings and training in one window, for Windows, macOS and Linux.<br>
Written in Rust with egui. There is no browser inside.</p>

<p align="center">
  <a href="../README.md">rsBase</a> &nbsp;·&nbsp;
  <a href="#features">Features</a> &nbsp;·&nbsp;
  <a href="#security">Security</a> &nbsp;·&nbsp;
  <a href="#building">Building</a> &nbsp;·&nbsp;
  <a href="#tests">Tests</a> &nbsp;·&nbsp;
  <a href="../engine/README.md">The engine</a>
</p>

<picture>
  <source media="(prefers-color-scheme: light)" srcset="../docs/images/report-light.webp">
  <img src="../docs/images/report-dark.webp" width="100%" alt="The game report of Kasparov – Topalov, 1999">
</picture>

On start the app looks for the folder `engine` beside itself and runs rsengine in the background. Other UCI engines
(Stockfish, Lc0 and so on) are added under Settings → Engines. The internet is used only when you ask for it (to
download games from Lichess or Chess.com, to follow a broadcast, to update the titled players' games) and once a day to
look for a new version of rsBase and download it, which Settings → Your data switches off.

## Features

Open a row for the details. The same list with moving pictures is on [rsbase.studio](https://rsbase.studio/features).

<details>
<summary><b>Analysis</b> &nbsp;One or two engines on any position, with lines you can follow on the board.</summary>
<br>

- **Analysis board:** drag and drop or click-click moves, promotion choice, last-move and check highlights,
  right-click arrows and circles (Shift red, Alt blue, Ctrl yellow), board flip, board colors, dark (default) and
  light theme, or the theme of the system.
  Settings → Appearance turns off the last-move highlight, the squares a picked-up piece can go to, and the red glow
  under a king in check, each on its own.
- **Engine analysis (rsengine or any UCI engine):** infinite analysis, 1–5 lines (MultiPV), eval bar, win/draw/loss bar,
  best-move arrows (one per engine line by default, up to 5; Settings → Appearance can fix 1–5), threat display. Settings →
  Engine can stop the search at a depth. Clicking a move in an engine line adds that continuation as a variation.
- **Engine line preview**: hovering a move of an engine line shows the position after it on the board (a thin ring
  around the board; nothing is played). Side lines of the notation from the current position get thin grey arrows.
- **Second engine:** run two engines side by side on the same position, each with its own lines and arrows. The folder
  button in its row picks the engine from the list.
- **Move difficulty** (engine panel, with 2 lines or more): next to the depth, "only move" when one move is
  clearly better than the rest, or "3 close moves" when several are about as good. It needs depth 12 and is left
  out in a lost position.
- **Assisted analysis** (as in ChessBase 16): when you pick up a piece, its target squares are coloured by the engine
  (green good, yellow so-so, red bad). Settings → Appearance has a second set for colour blindness: a blue dot for good,
  a yellow ring for so-so, an orange square for bad, so the shape tells them apart as well as the colour.
- **Deep Analysis** (⋯ menu → Deep Analysis…): rsengine builds a tree of the best lines from the position on the board
  (1 min to 1 hour, or until stopped; 2–4 lines at the start) and keeps it in the notation as variations, each ending
  with its evaluation and depth ("+0.31/18"). It goes deeper every round and the lines update while it runs; the engine
  panel shows the lines at the start. The game's own moves are not changed and no line is added after the game's last
  move. A line you comment on or extend is kept as it is. Ctrl+Z removes the whole analysis. The tree is worked out in
  the engine (`go deep`, see the [engine page](../engine/README.md#deep-analysis-go-deep)); it needs rsengine as the main engine.
- **Blunder check:** with the engine panel off, rsengine looks at each move you enter for 0.3 s before and after it
  and warns when the move gives away 20% of the winning chance or more (message and a ?? mark on the board; the
  notation is not changed). Settings → Appearance turns it off. The message ends with "Press E for why": the Explain button then
  says in words what the move allows (for example "It allows 4.Qxf7#") and what was better.
- **Play out the position** (⋯ menu → Play out the position…): an engine plays the position on the board to the end
  2–20 times at 0.2–3 s per move, against itself or against a second engine of the list (colours alternate). With
  "Vary the first 3 moves" on, the first moves of each game after the first are picked among moves within 0.3 of the
  engine's best, so the games differ. A game ends early when both searches agree on +10 or more for 6 plies, or when
  the score stays within 0.15 for 16 plies after move 40. The result: White wins, draws and Black wins as one bar, the
  score of the side to move, and the games with their first moves. "Add as variations" puts them into the game at that
  position (moves they share stored once, the result after the last move; Ctrl+Z removes them); "Open games in
  database" opens them as a database. The games are played next to your game, which is not changed while they run.
- **Engine list** (Settings → Engines): add up to 32 UCI engines, rename them, set each engine's own UCI
  options (read from the engine; only changed values are kept), and pick the engine for each job: second engine, game
  analysis, Analyze games (database), play, engine match A and B. rsengine stays the main engine of the analysis screen, since the commentary,
  Deep Analysis and the blunder check need it. An engine used for one job only (for example Stockfish for game
  analysis) starts for that job and closes afterwards.

</details>

<details>
<summary><b>Notation</b> &nbsp;Variations, comments and symbols, typed moves, printing.</summary>
<br>

- **Notation:** nested variations, comments, `! ? !! ?? !? ?!` and position symbols (context menu),
  promote/delete variations, ChessBase-style new-move dialog, cut before/after, remove annotations.
- **Type a move** (Ctrl+K or /, also in a game and in training): a small box takes the move as text: SAN with the
  piece letters of your interface language or in English (`Af3` in Turkish, `Nf3`), with or without `x`, `+` and `=`,
  castling as `O-O` or `0-0`, or a move in coordinates (`e2e4`). It shows the move it will play, or the candidates
  when the text fits more than one.
- **Notation extras:** clock times from `[%clk]` (Lichess, Chess.com, broadcasts) after each move and in the player
  rows, kept when the game is saved (Settings → Appearance turns them off). Where a game has the time spent on each move
  instead (`[%emt]`, games from ChessBase), the notation shows that with a plus sign: +1:30. A diagram after a move (right-click a move →
  Diagram after this move; saved as NAG `$220`) shows a small board in the notation. Ctrl+mouse wheel over the moves
  changes the notation's text size (80–170%), also in Settings → Appearance. There you can also have the moves run on as text
  (ChessBase style) instead of one pair to a row; clock times and book marks are left out in that style.
- **Critical positions** (right-click a move): marks the move as a critical position of the opening, the middlegame or the
  endgame. It gets a blue, red or green frame in the notation, in print and in the e-book, and the search mask finds
  the games (Annotations and moves). Saved in the PGN as `[%crit opening]`; the marks of ChessBase databases come across.
- **Set up position:** piece palette, side to move, castling rights, FEN entry and validation, or paste a PGN to load a
  whole game. The reset button (first under the moves) returns to the starting position; Ctrl+Z brings the game back.
- **Chess960:** “⋯” menu in the side panel header (random or numbered start position), full castling rules (king takes rook, or drop the king
  on its castling square), Shredder-FEN, `[Variant "Chess960"]` in PGN; the engine is switched to Chess960 automatically.
- **Clipboard and files:** drop a PGN or FEN file on the window or open it with rsBase; paste FEN or PGN directly (Ctrl+V); copy FEN/PGN, or the engine lines as text.
- **Print, PDF, HTML and e-book** (Ctrl+P, or ⋯ menu → Print, PDF or HTML…): the game as a printed page: players,
  event and opening at the top, the main line in bold, variations indented, comments, and a diagram after every move
  marked for one (light grey squares, so it prints clearly). Variations, comments, diagrams and clock times can each
  be left out; diagrams can be seen from Black's side. "Print or PDF…" opens the system print dialog (pick "Save as
  PDF" or "Microsoft Print to PDF" for a PDF); "Save as HTML…" writes one self-contained `.html` file with the same
  layout (no scripts, nothing loaded from outside). "Save as EPUB…" writes an e-book with a chapter for each game and a
  table of contents; the text has the size that is set in the reader. Database → Tools prints or saves the games of the list (current
  filter and sort, up to 200), each from a new page. Repertoire → Print (or Ctrl+P there) prints a repertoire: lines
  grouped by opening, the moves they share once, with a diagram of the position they lead to.
- **ChessBase keyboard shortcuts:** Space and → go to the next move (ChessBase uses Space for the engine's move; rsBase
  keeps it for stepping), Enter plays the engine's best move, arrows/Home/End navigate, Ctrl+Y deletes a variation,
  F10/Ctrl+F10 go to the next/previous game, Alt+F2/Alt+F3 toggle the main/second engine, F1 lists every shortcut.
- **Your own shortcuts** (Settings → Your shortcuts): 45 actions (moving through the game, engine, Deep Analysis, game
  analysis, comment, diagram, save, copy, the screens…) can each get a key of your choice. They come before the
  built-in ChessBase keys, and F1 lists them first.

</details>

<details>
<summary><b>Commentary</b> &nbsp;What a move does, what it allows and what was better, in plain sentences.</summary>
<br>

- **Explanation of the position** (top of the side panel): rsengine explains the current move and the position as you step through a game
  (tactics, material, threats, structure; see [the commentary page](../engine/docs/COMMENTARY.md)), with a chess.com-style label (Brilliant, Best move,
  Excellent, Good, Inaccuracy, Mistake, Blunder). It uses the live engine lines and game-analysis results when available.
  The + button that appears over the text adds it to the game as a comment; Settings can also write it into the notation during game analysis.
  The **Explain** button (E) runs fresh searches and explains the move in a dialog.
- **Point at a sentence** of the commentary box and the board draws it: its first move in blue, the following moves in
  grey, a ring on every square it names. The engine arrows come back when the pointer leaves.
- **The motif of a winning line** is named after the line (deflection, a removed defender, a decoy, interference, an
  in-between move, a cleared square, an opened line, a skewer, a fork) and so are eight mating patterns.
- **Practical chances** (⋯ menu → Practical chances…): of the moves that are about equally good, which one is hardest
  for this opponent? Choose the Elo (1000 to 2500) and the time (5 s to 1 min). For each move that gives away at most 6
  points of a hundred against the best one, rsengine plays the opponent at its own level for that Elo
  (`UCI_Elo`), finds out which replies it chooses and how often, and checks with a full search what each of them gives
  away. The list shows the points to expect against the best replies and against this opponent ("52% → 65%"), how often
  the opponent finds a good reply, and up to three likely mistakes with their share and the score after them. A click
  plays the move. It is an estimate from rsengine's playing level, not a statistic about people. It needs rsengine as the
  main engine.
- **Why not the played move**: when a mistake has no tactical refutation in the reply, the commentary compares the
  played line with the engine's line at their quiet points: the material each leaves, or with equal material what
  gets worse (king position, pawn structure, piece activity). Worked out in rsengine (C++).
- **Explain the engine's line** (⋯ menu, or the right mouse button on a move of the line): rsengine goes through its line
  and says of each move what it does: what it attacks, protects or takes, where a piece is heading, which move it makes
  possible. At the end it says what the line has won and describes the position. The board shows the position after the
  chosen move (arrow keys or a click). A button puts the line into the game with the texts as comments. A move without
  a purpose that rsengine can prove from the board gets no sentence.
- **Why not this move?** (Shift+E, the ⋯ menu, or the right mouse button on a move in the engine lines or the opening
  tree): play any legal move on the board and read what rsengine says about it, with its score and that of the best move.
  The answer says what the move costs, and the board shows the position with the reply. The game stays as it is unless
  you add the line as a variation. Escape cancels.

</details>

<details>
<summary><b>Game report</b> &nbsp;A report on the whole game, with the moments that decided it.</summary>
<br>

- **Game analysis:** a dialog chooses the engine (rsengine or any engine of the list), the time per move
  (0.5 / 1.5 / 4 s) and a double-check. The moves are analyzed from the last one back to the first (as in ChessBase), so
  what the engine finds late in the game also informs earlier positions; every mistake is then searched again with three
  times the time, and the evaluations are made consistent (the position before a move is never worse for the mover than
  the position after it). Marks ?! ? ?? (Chess.com's expected-points steps: 5% / 10% / 20% lost winning chance; the same
  as Lichess's 0.1 / 0.2 / 0.3 on its -1..1 scale), adds the engine's line next to each, draws the evaluation graph.
- **Game report** (Report button after an analysis): accuracy per player (the formula Lichess publishes), move-label
  counts, which engine and time produced it, the key moments with the engine's best moves
  (click a move to go to it; "Retry" opens the position in Training), and "Save annotated PGN" (commentary as comments, evals as `[%eval]`).
  "Print or PDF…" opens a page in the browser with the graph, the time of each move, the table of the move quality, the
  summary, and a diagram for each key moment, seen from the side that had to move, with the engine's line.
  Above the counts, a few sentences tell how the game went: the opening, the move where one side first got a clear
  advantage, the moves that turned the game around (at most three), a winning position that was not won, and how it
  ended. The moves in it are links to the position. "Add the summary to the game" puts it before the first move as a
  comment.
- **Only moves** (after "Analyze game", with "Double-check" on): positions where the engine's second choice is at
  least 15% win chance behind its first get a short tick along the top of the evaluation graph (in the great-move
  colour when the move was found). The commentary says "the only good move" or "a hard position" and names the second
  choice, and the game report counts how many of these each side found. Positions where the move played lost ground
  are searched with MultiPV 2 as well, not only those where the engine's choice was played.
- **Novelty ("N")**: after "Analyze game" the first move that is not in the titled players' games gets the N symbol, and
  the explanation box and the report say what was played there instead ("9...h6 is a new move. The titled players' games
  went on with 9...Bb7 (5), 9...Nc6 (3)."). Worked out in the C++ core.
- **Move times** (under the evaluation graph, after an analysis, when the game has clock times): how long each move
  took, White above the line and Black below, with moves made with little time left in the mistake colour. Hover for
  the move, the time spent and the clock; click to go to the move. The base time comes from the TimeControl tag.
  Games with the time spent on each move (`[%emt]`) work too; the clock is then worked out from the TimeControl tag.
  The game report draws the same bars and says how much time each side used, where the longest thinks were, and how many
  mistakes fell on moves played too fast or with little time left. Games against the engine and engine matches write
  `[%clk]` themselves.

</details>

<details>
<summary><b>Databases</b> &nbsp;PGN, ChessBase and Scid databases, searched by player, position, structure and more.</summary>
<br>

- **Databases in three groups** (Database start page): **My analysed games** (every game analysed with "Analyze game"
  is saved automatically in the app's data folder; finished games against the engine that are not analysed yet stand
  below it in a list of their own), **Your databases** (PGN files you added; removing one from the list
  never deletes the file) and **Titled players' games** (286,060 over-the-board games from 2020 to 2026 in which both players hold a FIDE
  title, Lichess broadcast archive, CC BY-SA 4.0). "Update from Lichess" in the head of that group adds the games
  published since: the dialog says up to which month the database goes and which two addresses it will connect to,
  downloads the monthly broadcast files that are out and the tournaments that ended after them, and reports how many
  games were new, already there or left out and why. The count on the start page follows. The download goes on in the
  background; the button then shows how far it is. Tournaments where titled players hold fewer than half of the seats
  are left to the monthly file, because Lichess sends single tournaments at only about ten games a second.
  A Polyglot book built by rsengine is used when you play the engine. The opening book dialog (Analysis ⋯ →
  Opening book…) also opens ChessBase books (`.ctg`) and saves them as Polyglot books. Database → Tools → Opening book
  from these games makes a book of your own: choose how many moves deep it goes, how often a move must have been played
  and whether it holds the moves of both sides or one. It takes the games in the list, so filter first.
- **Database (C++ core):** large PGN files are indexed by rsengine's `rsdb` mode. ChessBase-style search mask
  (players, either color, event, Elo, years, ECO range, board position), sorting, virtual scrolling, player index (Ctrl+P),
  tournament index (Ctrl+T), opening index (Ctrl+E: every ECO code with games, results, average Elo and years), endgame index (Ctrl+Shift+E: which endgames the games came to), crosstables with Sonneborn-Berger, duplicate removal, player name spellings (Tools → "Player name spellings…": pick the spelling to keep per player,
  possible typing errors start switched off), missing ECO codes added from the moves (Tools → "Add missing ECO codes"), export of filtered games.
  Right-click a game: **Medals…** (best game, novelty, model opening, strategy, tactics, attack, sacrifice, defence,
  endgame, material, piece play, blunder, decided the tournament, my mark; saved in the PGN as a `[Medals]` tag, searchable in the search mask) and **Delete game**
  (Del; Ctrl+Z brings it back until you leave the database).
- **ChessBase databases:** Database → Import PGN, ChessBase or Scid (or drop the file on the window) reads `.cbh`,
  `.2cbh`, `.cbv` and, after asking for the password, `.cbz`, and opens the games as a PGN database in rsBase's data folder; a dialog lists what came across and
  what did not, and the same report is added to `<name>.import.txt` beside the PGN. Importing the same database again
  adds only the new games to that PGN. The ChessBase files are only read.
- **Packed PGN files** (`.zip`, `.gz`, `.bz2`, `.zst`) need no unpacking: open or drop the download, and its games become a
  PGN file in rsBase's data folder. A `.zip` may also hold a ChessBase or Scid database.
- **Test positions** (`.epd`, and `.fen` with one position on each line): every position becomes a game that starts from
  it, with the best moves as moves marked `!`, the moves to avoid marked `?`, and the notes, line and evaluation that are
  given. *Engine test* under Database → Tools lets an engine solve them.
- **Scid databases** are opened the same way: pick the `.si4`, `.si5` or `.si3` file, with its other two files in the same
  folder. Moves, variations, symbols, comments, arrows, tags and flags come across; games marked as deleted do not.
- **PGN from ChessBase:** `[%evp]` gives the main-line moves their evaluations, `[%mdl]` becomes the `[Medals]` tag,
  `[%tqu]` becomes a training question; unknown `[%...]` commands are kept.
- **Lichess links:** paste the link of a study on the board (Ctrl+V) or into the *Online* dialog, and its chapters open
  as a database, with variations, comments, arrows and colored squares. Chapters of other variants are left out. Private
  studies cannot be read, because rsBase has no login. *Save as…* keeps the games. The link of a single game opens it on
  the board; a game that is still being played is refused.
- **Online games:** downloads public games by Lichess or Chess.com user name (last 50–5000 games, by speed class:
  bullet/blitz/rapid/classical/correspondence). They open as a new database. No login needed. With "Keep these
  games and update them later" they go to a PGN in rsBase's data folder (`online`), and **Get new games** in the list of
  databases asks each site only for what was played since the newest game there (Chess.com: from that month on). Games
  are told apart by their address, so none comes twice, deleted ones stay deleted, and edited ones are left alone.
  Nothing is downloaded without a click. Downloaded, pasted and
  dropped games are handed to the C++ core as an in-memory database, so every search and index works on them too.
- **Saving a database** needs no button. Deleting, removing duplicates, correcting names, ECO codes, game data, medals and replaced games are
  noted in a journal at once, and the file is written when the user leaves the database: back to the list of
  databases, before another one opens, when the window closes. The C++ core writes a new file beside the old one,
  flushes it to the disk and swaps the two in one step, so a crash leaves one of them whole. After a crash the journal
  is applied when the database is opened again. Before the first change of a session the file goes to `rsBase backups`
  beside the database under a dated name (the last 5, or 2 for large files; a setting turns this off), and **Tools →
  Backups of this database…** puts one back. This holds for the titled players' games too. Lists in memory are saved
  with **Save as…**. A file that another program changed while it was open is not saved over; only when the file cannot
  be written does rsBase ask what to do.
- **Several games at once:** Ctrl+click and Shift+click pick games in the list, Ctrl+A picks all of them. Right-click:
  **Merge into a new game** or **into the game on the board** (the first game stays the main line, the others become
  variations labelled with their players and year; a transposition joins the existing moves instead of repeating them;
  one undo step), **Copy as PGN** (Ctrl+C), **Add to the clip database**, **Copy to another database** (added at the end
  of the chosen PGN file by the C++ core, or saved as a new file), **Change the game data** (one field, such as the tournament, gets the same text in all
  of them) and **Delete** (Del).
- **Clip database:** one PGN file next to "My analysed games" for games put aside from any database; it appears under
  "Your databases" once it has games.

</details>

<details>
<summary><b>Searches and reports</b> &nbsp;From the search mask and the Tools menu.</summary>
<br>

- **Search by typing** (field over the game list): plain words search names and events as before; terms such as
  `white:carlsen eco:B90-B99 year:2015-2020 elo:>2600 result:1-0` narrow the list by colour, opening, year, rating
  (`elo` for one player, `bothelo` for both, also as a range such as `elo:2400-2600`), number of moves (`moves:<25`),
  result, event, speed or medal. "?" in the field lists all terms with examples.
- **Search in all databases** (Database → Search all databases, or Ctrl+F on that page): the same search mask, for your
  analysed games, the clip database, your own files, the titled players' and the amateur games at once. The result lists
  the databases with the number of games found; a click opens one with these games. A list that has no file yet is left
  out. A second process of the C++ core reads the files, so the open database stays as it is.
- **Material and pawn structure search** (search mask, Ctrl+F, as in ChessBase): pieces per side as a number or a
  range (with quick choices such as rook endgame, bishop against knight, queens off), and a small pawn board where
  each square can require a white or black pawn or forbid one; typical structures (isolated queen's pawn, hanging
  pawns, Carlsbad, Maróczy, Stonewall, Hedgehog, closed center), exact structure, "either color", "holds for n plies".
  A game opens at the first position that matches. The search runs in the C++ core.
- **Piece search** (search mask, Pieces tab): pieces on given squares and squares that must be empty, e.g. a white
  knight on f3 and bishop on g2 against a black knight on f6. Pick a piece from the palette and click squares;
  "Copy the analysis board" fills the board with the current position to trim from. Works together with material,
  pawn structure, "either color" and "holds for n plies". The search runs in the C++ core.
- **Time control filter** (over the game list and in the search mask): classical, rapid, blitz, bullet, correspondence or
  not given. The C++ core reads the TimeControl tag, also as arbiters type it ("90'/40+30'/G+30''"), and the event name
  when the tag is missing. Classical starts at 60 minutes (base + 60 moves of increment, the FIDE count); blitz and
  bullet end where Lichess ends them. About half of the titled players' games come without a time control.
- **Strategic themes** (search mask → Annotations and moves): kingside attack, minority attack, space advantage, kings
  castled on opposite wings, for either side or one side; found without an engine from the main line in the
  middlegame; a game opens where the theme starts. In the C++ core.
- **Beauty mark** (search mask → Annotations and moves): ★ to ★★★ for decisive games won with sacrifices (the
  exchange 2 points, a piece 3, a rook 4, the queen 6; a mate on the board +3, a win in 25 moves +2, in 30 moves +1,
  against a player rated 100+ higher +2; ★ from 6 points, ★★ 9, ★★★ 12). In the titled players' games about 2% of the
  decisive games get a star. A game opens at the first sacrifice. In the C++ core.
- **Similar positions** (Database → Tools → Similar positions to the board): the games of the list whose main line
  comes closest to the pawn structure on the board (pawns on the same squares, both colours), optionally with the same
  material; from 60% to the same structure only. Best first; a game opens where it comes closest. In the C++ core.
- **Player dossier** (Database → Tools): every game of a player: results, openings (ECO) and first moves with each
  colour, score bars, weak and strong spots; click an opening to list those games. Computed in the C++ core.
- **Prepare for an opponent** (Database → Tools, Scan on the Repertoire screen, or the Player dossier): type a name and
  choose your colour. It shows the lines this player is likely to play against you, where your repertoire has no answer to
  them, and the positions in which the player scores badly or well, from all games or the last years. “Games” lists the
  games behind a number, a click on a line opens it on the board, and Print makes a page of it. With fewer than 20 games
  it says that the numbers are only a hint. For an opponent from Lichess or Chess.com, download their games first
  (Database → Online games).
- **Style report** (in the Player dossier): how the player's games tend to go next to the whole open database:
  decisive games, short draws, games decided in 30 moves, sacrifices made and faced, attacks on the king, kings on
  opposite wings, queens off by move 20, endgames reached and the score in them, average lengths; a risk index (0–100,
  50 = the database, from 20 games), game lengths and first endgames with results, and the player's wins with a beauty
  mark (click to open at the first sacrifice); Copy as text. Counts without an engine, not a verdict. In the C++ core.
- **Error report** (Database → Tools, as in ChessBase 18): analyzes a player's games and shows where the points are lost:
  by phase, when winning or losing, by opening, plus the biggest errors (click to open). **Recurring mistakes** are
  kinds of errors (missed or allowed mates, pieces that could simply be taken, tactics allowed or missed) and groups in
  which errors are more frequent than on average (a phase, pawn or rook endings, an opening with one colour, time
  trouble, moves played too fast). Each needs at least five different games and lists them. One click puts a pattern on
  the study list of the week at the top of Training, with up to ten of its positions. The result of every game is kept
  in `analysis-cache.txt` in the data folder, so the same games give the same findings and only new ones are searched.
  **"Am I getting better?"** compares the newer half of the dated games with the older half: results, accuracy, errors in
  each phase and every recurring mistake, with one click to the games. It needs at least 10 dated games in each half, and
  calls a change clear only when the averages are more than 2.5 standard errors apart.
- **Analyze games** (Database → Tools, as ChessBase's database analysis): the engine goes through the first 10–1,000
  games of the list (current filter and sort) at 0.2–2 s per position, from the last move back, and writes an
  evaluation after every move (`[%eval]`), ?! ? ?? on the mistakes with its own line as a variation, the Annotator tag
  and, if chosen, rsengine's commentary. Your own comments and symbols stay; games that already carry an engine's
  evaluations can be skipped. The games change in the open database; they are in the file when you leave the database.
- **Engine test** (Database → Tools): an engine gets the start position of every game in the list, for 0.2–30 s each,
  and has to find its first move, or one of the moves marked `!` when there are any; a move marked `?` is wrong. The result
  lists what was asked for, what the engine played, its evaluation, and how many it solved. A click opens the position.
  With a list from an `.epd` file this is a test suite, with your own studies a check of the solutions.
- **Engine conformity** (Database → Tools): for one player in the list's games, how often the move played was the
  engine's first choice and among its first three, and the average loss in centipawns, with the opponents in the same
  games counted the same way for comparison. Moves 1–8, forced moves and positions already decided (±3) are not
  counted. A statistic about the games, not a judgement of the player; nothing is written into the games.

</details>

<details>
<summary><b>Openings</b> &nbsp;Keep your own lines and review them before you forget them.</summary>
<br>

- **Opening tree:** move statistics (games, score, results, average Elo) built in the C++ core; without an open
  database it uses the titled players' games.
- **Amateur games** (the source menu of the opening tree, or the Database start page): what players of a Lichess rating
  range play, from 20,000 to 100,000 games. The app reads the file of last month's rated games on database.lichess.org
  (CC0) from its beginning, keeps the games in which both players are in the range, and stops as soon as there are
  enough, or after 2 GB. The games are therefore from the first days of that month. Lichess sends the file slowly, so
  50,000 games around the middle of the ratings take several minutes; **Keep these games** ends the download with what
  is there. Bullet, games against bots, games under five moves and games of players who are new to the speed are left
  out (new players start at 1500 whatever they play like; a rating change of more than 30 points gives them away). One
  range is kept at a time, in `databases/amateur` of the data folder.
- **Opening report** (Report button above the opening tree, or Database → Tools → Opening report for the board
  position): for the position on the board, from the open database's list (filters apply) or the titled players' games:
  a short summary on top, the moves played with share, results, score, Elo and years, the main line after each, how the
  choice changed by year, the endgames the games reached, the players who chose it with each colour and games to look
  at (strongest players, most recent, short decisive, and wins of the lower rated player by 150+ Elo). "By rating":
  the score of each of the first six moves for players below 1600, 1600–1999, 2000–2399 and 2400+, and the first game
  that played it (click to open); the summary names a move whose score differs by 15 points or more between players
  below 2000 and from 2400. "Plans": where each piece and pawn of the position stands 12 moves later (or stood when it
  was captured), the most common way there, the number of games, the side's score with the plan and in the other games,
  and a model game; castling counts as a plan too. Ways made of captures only and pieces that came back are left out. A
  score is coloured when it differs from the other games by more than two standard errors; that does not prove that the
  plan is the reason. Click a plan to draw it on the board. Click a move or a line to play it, a game to open it at the position; Copy as text.
  Transpositions count. Computed in the C++ core.
- **Repertoire** (“⋯” menu in the side panel header → Repertoire…): add the current line to your White or Black repertoire; the commentary box says when a game
  leaves your preparation or meets a reply you have not prepared.
  **Several repertoires**: the name next to “Repertoire” on the Repertoire screen opens the list, to choose, add, copy,
  rename or delete one (up to 20). The chosen one is used everywhere: the commentary, the review, the scan and printing.
  **Repertoire review** (⋯ menu → Repertoire… → Review my White/Black repertoire, or Review on the Repertoire screen):
  every position where it is your move is a card with spaced repetition (1, 3, 7, 16, 35, 80 days). A session takes
  the positions that are due, then up to ten you have not been asked yet; the moves that lead to the position are
  shown above it, and any prepared move counts. A miss comes back after ten minutes. Positions you missed twice or
  more are on the **Hard positions** list, which you can review on its own.
  **Lines from start to end** (Review on the Repertoire screen, or the target button in the row of a line): you play your
  moves of the line and the opponent answers with its moves. A session has up to ten lines, those with the most moves in
  due or new positions first. Each position is graded on its review card; a right answer counts only when the card is due
  or new. Another move you have prepared is taken back without a miss. **Play on from the end of the line** (after the
  practice, or the play button in the row of a line) starts a game against the engine from there.
  **Notes**: “Add a note” below the board writes a note on the position shown; a dot marks moves that have one. The
  commentary box and the line practice show it, and PGN files carry it as a comment.
  **Build a repertoire** (Build… on the Repertoire screen) puts a repertoire together for you: from the titled players'
  games, the amateur games you downloaded or the open database, for White or Black, from the first move or from the
  line on the board. You choose the goal (ready for every move that comes up once in 25 to 1,000 games), how many moves
  it goes, and which move it prefers: the one played most, the one that scores best or the one that leaves the least to
  learn. rsengine checks every move, and one that costs more than about 5 points in 100 of the winning chance against
  its own best move is left out; where the games have nothing sound, the engine's move is taken. The check is short, a
  fraction of a second for each position, so look at sharp lines again with the analysis board. The result is a list with games, score and
  evaluation for every move, and nothing is added before you press the button. Moves you have prepared already stay, so
  the same dialog fills the gaps of a repertoire you have. Ctrl+Z takes an added repertoire back.
  **Scan a database** (Repertoire screen) follows every game of the open database (its filtered list), of
  the titled players or of the amateur games you downloaded (the dialog switches between them) through your repertoire and lists where opponents leave it: a move you have not prepared for, or a
  prepared move with no answer after it, with games and your score. Choose a **goal**, such as being ready for every move
  that comes up once in 100 games: the list then has what is still missing for it, also where a line of yours ends, most
  frequent first. How often a move comes up is worked out as if you always play your repertoire. Click a line to open it
  on the board.
- **My games against my repertoire** (under *Scan a database*) compares your own games with the chosen repertoire: your
  Lichess and Chess.com accounts in the list of databases, *My analysed games* and the open PGN file (the last two need
  your player names in Settings → Training). One list has the positions where you played another move than the prepared
  one, the other the opponent's moves you have no answer to, each with the number of games, your score and the date of
  the last one, most frequent first. A game that is back in the repertoire within ten half-moves has not left it. Click
  a line to open it, or practise the positions of the first list, up to 20 at a time.

</details>

<details>
<summary><b>Training</b> &nbsp;Puzzles, endgames and the mistakes from your own games.</summary>
<br>

- **Puzzle set** (Training): tactics from the Lichess puzzle database (CC0). The set ships with rsBase in
  `databases\Puzzles.rspz` (3,997,749 puzzles, every one that passed the C++ core's move-by-move check), so nothing
  has to be downloaded. Choose a difficulty (five levels around your rating) and a theme (fork, pin, back rank
  mate, endgames…); the opponent's move is played first, then you find the line. Only the moves of the solution
  count, apart from any other mate. You get a Glicko-2 puzzle rating, and a missed puzzle joins your own puzzles for
  spaced repetition. The themes are shown after the puzzle, not before. Daily puzzle, Streak, Timed run and Cycle
  training use the same set.
  "Opening" limits the puzzles to one opening: 131 families with 20 puzzles or more, such as the Sicilian Defense,
  and the variations of the chosen family. Lichess names the opening only for puzzles that begin before move 20,
  839,399 of the set. After a missed puzzle, "Copy the game link" puts the address of the Lichess game on the
  clipboard, at the move where the puzzle starts. A set file made before the openings were added has none; the
  filter appears after the set is imported again.
- **Cycle training** (Training → Puzzle set): rsBase picks 60 puzzles a little below your rating and keeps them. You
  solve the whole set, then again, up to seven times; each pass shows the time of the one before and aims at half of
  it. A wrong move counts as a miss and the next puzzle comes. Unrated; the times of every pass are kept.
- **Worksheet** (Training → Puzzle set or From your games): 6 to 48 puzzles to print or save as HTML, twelve diagrams on a
  page, each seen from the side to move and with a line for the answer. The solutions follow on a page of their own, with
  the rating and the themes, or with the game and the move played there. Puzzles of the set are drawn at random with the
  chosen difficulty, themes and opening. Your rating and the dates for repetition stay as they are.
- **Hidden board** (Training → Puzzle set): the board keeps the first position, you type the moves (Ctrl+K or /) and
  follow the answers in your head. Unrated, with a level of its own.
- **Board sight** (Training → Find the square): 30 seconds; a square is named and you click it on a board without
  coordinates. F turns the board round, so Black's side can be practised too. Today's best and the best ever are kept.
- **Endgame practice** (Training, needs Syzygy tablebase files; Settings → Engine): basic mates (queen, rook, two
  bishops, bishop and knight), pawn endings, the Lucena and Philidor positions, queen against rook, or the position
  from the board (7 pieces or fewer). The tables decide at the start whether you play to win or to hold the draw, then
  answer every move with their best defence. A move that gives away the result is taken back; Hint marks the
  tablebase move. Done at mate, when a won pawn ending queens, or after holding a draw for 20 moves.
- **Training from your own mistakes:** game analysis turns the mistakes on your side (Settings → Your player names)
  into puzzles; Database → Tools → "Find my mistakes for training…" does the same for many games at once (for example
  your downloaded Lichess/Chess.com games). Only moves where the best move kept a winning position or saved a lost
  one become puzzles. Puzzles come back with spaced repetition (1, 3, 7, 16, 35, 80 days); another move is accepted
  when the engine rates it as good as the solution. Puzzles saved by versions before 1.0 are checked once with a
  short rsengine search in the background, and those from equal positions are removed.
- **Puzzles from any games:** Database → Tools → "Find puzzles in these games…" searches the first 10 to 200 games of the
  list for positions where one move wins and no other does, and adds them to your puzzles (about 6 seconds per game on
  one core). It runs in the database core; Stop ends it at once and nothing is added.
- **Replay training** (⋯ menu, or Training): the game on the board is played again and you guess the next move of
  White, Black or both. The game move scores 3 points; with the engine check on, another move scores 2 when it is as
  good as the game move and 1 when it is close; a hint costs a point. The result stays hidden until the end, and your
  other moves stay in the notation as variations.
- **Training questions in a game** (as ChessBase's training annotation): right-click a move → Training question after
  this move… (or ⋯ menu → Training question at this position…, also at the start of the game) asks for the next move,
  with a question text, 1–10 points and a time limit (none, 0:30 … 5:00). The game's next move is the answer; a
  variation marked ! or !! counts too; any other variation is a wrong answer whose comment is shown to whoever plays
  it. A question can have two hints; after a hint a right answer gives half the points. ⋯ menu → Solve the training questions plays the game up to each question and stops there: right at the first
  try gives all points, at the second half, after three wrong tries or when the time is up the answer is shown. The
  game itself is not changed. Saved in the PGN as `{[%quiz 3 60 Find the winning move] [%hint Look at f7]}`, which other
  programs skip. Questions from ChessBase bring points and feedback for single moves, saved as
  `[%answer Nf3 2 Good, but slow]`; 0 points stand for a wrong answer.

</details>

<details>
<summary><b>Playing</b> &nbsp;Against rsengine at several levels, or engine against engine.</summary>
<br>

- **Play:** timed games against rsengine (1+0, 3+2, 5+3, 10+0, 15+10, 30+0, or any minutes + increment under "Other"),
  strength in Elo (full, 2400, 2000, 1600, 1200, 800, 600; a depth limit for engines without `UCI_Elo`), from the starting
  position or the position on the board, take back, offer a draw, resign, one-click analysis when the game ends. **Opening moves of the
  opponent**: from the engine, or from the titled players' games, your amateur games or the open database. Then each move
  comes as often as the players there chose it (moves below one game in 200 are left out), the panel says how often, and
  the engine takes over when fewer than 10 games are left; the opponent's clock stands meanwhile. **Coach** (a box in the
  play dialog): after each of your moves rsengine checks it at full strength for 0.6 s while your clock stops; when the
  move gives away 20% of the winning chance or more you may take it back. The game's Annotator tag records how many moves
  were taken back. The running game is stored after each move: when rsBase was closed or crashed, "Continue the last
  game" in the play dialog goes on with it, with the clocks of the last move.
- **Pre-move:** while the opponent is thinking, drag or click your next move. Both squares turn violet and the panel names
  the move. When the opponent has moved, it is played at once if it is legal and dropped if not; it takes no time from
  your clock, and the coach checks it like any other move. The board offers every move that some answer of the opponent
  would allow: castling, en passant, a promotion (you pick the piece at once), a recapture on a square where your own
  piece still stands. A new pre-move replaces the old one; a right click or Esc takes it back. There is only one at a
  time: a second would have to be entered on a position the game does not have yet. Taking back a move, resigning or the
  end of the game clears it, and it is not stored with the game. Settings → Engine turns it off.
- **Engine match:** two engines play a series of games (time control, number of games, random ECO openings, colors alternate),
  with a live score table and Elo difference.
- **Engine tournament** (Engine match dialog → Tournament…, with 3 or more engines in the list): a round robin, every
  engine against every other with 2–10 games per pairing, the same opening twice with colours reversed. Two engines play
  at a time. The final table has points, wins / draws / losses, Sonneborn-Berger for ties and a crosstable; the games
  open as a database.
- **DGT board** (Settings → DGT board): a DGT electronic board on USB. Moves made on the board are entered in the game,
  on the analysis screen and in a game against the engine (where you also make the engine's moves on the board).
  Putting the last move back steps back one move, and setting up the starting position starts a new game. A small
  "DGT" mark in the top bar shows whether the board matches the game. The board is read by rsengine's C++ DGT mode
  (`engine/src/board/`); the app only shows the result.

</details>

<details>
<summary><b>Live tournaments</b> &nbsp;Follow official tournament broadcasts with the engine on.</summary>
<br>

- **Live analysis** (top bar): pick a tournament from the list of official Lichess broadcasts, or paste a broadcast link
  (tournament or round). Broadcasts set up by a Lichess user are not followed. The games of the round are listed, a click
  opens one on the board with the engine on, and new moves arrive every few seconds while you analyse. Online games in progress (a Lichess game, a player's current game, Lichess TV, Chess.com) are refused, in
  the UI and in the desktop side, so rsBase cannot be used for engine help during an online game.

</details>

<details>
<summary><b>The app</b> &nbsp;Ten languages, two themes, backup and settings.</summary>
<br>

- **Interface language** (Settings → Appearance → Language): English, Türkçe, Español, Deutsch, Français, Русский,
  Português (Brasil), हिन्दी, Bahasa Indonesia, Filipino, for the interface and for the commentary; the system language
  by default, applied at the next start. PGN output stays English. No native speaker has read the Hindi, Indonesian and Filipino
  texts yet. Filipino keeps the chess words its players say in English (pawn, bishop, rook, check, fork).
- **Sounds and text size:** the rsBase sound set or
  your own files in a `sounds\` folder next to rsbase.exe (Settings → Sound); text size 90–130 % (Settings → Appearance).
- **Board follows your side:** a loaded game where one of your player names (Settings → Training) had Black is shown
  from Black's side (Settings: on by default).
- **Your data** (Settings → Your data): settings, repertoire, training puzzles and their schedule, endgame and puzzle set
  progress, your shortcuts, the engine list, open tabs and the database list live in the app's storage. "Save a backup…"
  writes them to one `.json` file; "Restore a backup…" reads one back (after showing what it holds) and restarts the
  screens. "Merge a backup…" adds the backup of another computer to the data here instead: repertoires (matched by their
  names) with notes and review dates, own puzzles, the study list, endgame results, records, today's daily puzzle, the
  repeated puzzle set and the puzzle rating with more games. Nothing is removed, of two reviews of one position the later one counts, and what was deleted on only one
  computer comes back. Settings, engines and the database list stay. Only rsBase's own keys are read or
  written. PGN files, "My analysed games", "Games against the engine" and the puzzle set file are files of their own and are not in the backup.
- **Data folder** (Settings → Your data → "Move the data…"): copies everything rsBase keeps to another folder and uses it
  from the next start on; the old folder stays as a copy. A folder that already holds data of rsBase is used as it is. When
  the folder gets another path, for example a USB drive another letter, rsBase corrects the paths inside its files. When
  the folder is not there, rsBase says so and opens the standard folder. A folder named `rsBase data` next to the program
  is used before any other. Use one folder on one computer at a time.
- **Error log** (Settings → Your data): errors of the app, and rsengine or the database core closing by themselves,
  are kept on this computer (file paths cut to the file name, no games). After such an error the next start offers to
  show the log or copy a ready issue text for GitHub.
- **Updates:** once a day rsBase asks GitHub for the newest version, downloads the small package in the background,
  checks it and puts it in the place of the old version when you close rsBase, or at the next start if the computer was
  switched off before. Then it shows once what is new. Your data stays. Settings → Your data has a switch for the daily
  check, one for the download and the installation, and the button "Check for updates". With the second switch off
  rsBase asks first. Where it may not write in its own folder, it opens the download page (see the
  [README](../README.md#install)).
- **Settings:** engine file, Threads, Hash, evaluation mode (the app always searches with alpha-beta), NNUE net, Syzygy folder, Polyglot book.
- The last game is saved on exit and restored on start.
- **Extras:** recent databases, drag and drop a PGN or FEN file, board diagram (SVG file or image copied to the clipboard),
  the game as an animated GIF, four piece styles, optional Lichess tablebase lookup for endgames up to 7 pieces (off by default; sends the position).

</details>

## Security

- User data (PGN, names, comments) is only ever drawn as text; nothing in a game is run or loaded.
- Files are opened and saved through the system open/save dialog; "My analysed games" and the puzzle file are at fixed
  paths in the app's data folder.
- Engine commands cannot contain control characters (no line injection), very long engine output is cut. Saved engine
  options are checked against the engine's own option list (type, range, allowed values, printable text) before they
  are sent. The engine starts without a window and no process is left behind when the app closes.
- The app goes online only for a game download, the puzzle file ("Download puzzles"), the Syzygy tables ("Download the
  tablebases" in the settings; every file is checked by SHA-256), the updates of rsBase (the daily check and "Check for
  updates" ask api.github.com, "Update" downloads from github.com), the update of the titled
  players' games ("Update now"), the amateur games ("Download"), Live analysis (opening it loads the list of broadcasts) and the online tablebase when
  it is turned on: apart from the updates only the official Lichess and Chess.com API addresses and the broadcast, puzzle and rated games files on
  database.lichess.org, with a validated user name, an 8-character Lichess id or a checked year and month; the
  address is built by the app. The request is made with the operating system's own `curl` (bundled
  with Windows 10/11, macOS and Linux; no shell, https only, size and time limited).
- Printing writes one self-contained HTML page (every text escaped, its own CSP `default-src 'none'`) and opens it with
  the system; a hostile PGN cannot add script or load anything.
- Few dependencies on purpose: `eframe`/`egui` (window), `resvg` (pieces and icons), `serde`, `rodio` (sound), `rfd`
  (file dialogs), `png`, `ruzstd` (unpacks `.zst` downloads).

## Building

> Don't build while a heavy job such as net training is running: the first build uses several GB of RAM and every core.

### Windows
1. Install Rust 1.95 or newer: https://rustup.rs (default MSVC option). If asked, install the **Desktop development
   with C++** component from "Visual Studio Build Tools".
2. Double-click `build.bat`. It builds `native\` and copies `rsbase.exe` to the rsBase folder, next to `engine\` and
   `databases\`, where it finds the engine and the games by itself.

### Linux
```
sudo apt install build-essential pkg-config libasound2-dev libx11-dev libxcursor-dev libxrandr-dev libxi-dev libxkbcommon-dev libgl1-mesa-dev libwayland-dev
cd native && cargo build --release
```

### macOS
```
xcode-select --install
cd native && cargo build --release
```

The built program looks for `engine/` and `databases/` next to itself and in the folders above it, so
`native/target/release/rsbase` also runs from the source tree.

### Release builds (GitHub Actions)
`.github/workflows/app.yml` builds rsengine and the app on native runners: Windows
x64 (`.zip`), macOS arm64 and x64 (`rsBase.app` in a `.dmg`, free ad-hoc signature, no paid certificate), Linux x64
(`.tar.gz`). Each package has the portable layout: the app, `engine/` with the AVX2 and AVX-512 builds (macOS arm64
`armv8`, macOS x64 AVX2; the app picks the fastest the CPU supports), the net and the book, `databases/` and `tablebases/`. In
the macOS bundle these are in `Contents/Resources`. The games come from the repository; `engine/tools/fetch_data.sh`
makes the puzzle set and fetches the tables. After packing, the workflow runs the packed engine: perft, the net it
loaded, the data files. On Linux it also starts the packed app and saves a picture of the window. The files for the
Linux menu and the icons are in `native/packaging/`.

## Tests

```
cd native && cargo test
```
The Rust tests cover the chess rules (perft), PGN, the engine list, UCI parsing, the commentary, the review and
accuracy, batch analysis, search patterns, the crash log, the opening report, Live links, training puzzles and the
error report, training questions, replay grading, tournaments, playing out, time controls, the repertoire, the
tablebase line, the update of the titled players' games (which months and tournaments to fetch, the addresses) and the
filter of the amateur games. The database core has its own C++ tests in the engine: `tests/test_rsdb.cpp`; Deep Analysis's tree:
`tests/test_deep.cpp`; the practical chances: `tests/test_practical.cpp`; the puzzle set file: `tests/test_puzzles.cpp`; the titled players' database and its update:
`tests/test_titled.cpp`.

Developer hooks: `rsbase --pgn-rewrite file.pgn`; environment `RSBASE_SHOTS=a.png,...` saves screenshots (a name
can carry steps such as `-press`, `-act_KEY`, `-gm_KEY`, `-uci_e2e4`), `RSBASE_PGN`, `RSBASE_SIZE=WxH`,
`RSBASE_ENGINE_ON=1`. `RSBASE_OVERFLOW_LOG=1` logs texts that do not fit, and `RSBASE_SHOTS=tour:folder` walks through
the screens to find them (see `app/native/README.md`).

## Folder layout
```
build.bat           builds native\ and copies rsbase.exe to the rsBase folder
native/src/         the app: app.rs (window, analysis screen) and app/ (one file per feature: database, settings,
                    game analysis, deep analysis, play, matches, training, replay, quiz, playout, repertoire, live,
                    engine2, ...), chess/ (rules, game tree, PGN), engine.rs (UCI), rsdb.rs (database core client),
                    board.rs, gfx.rs, widgets.rs, theme.rs, i18n.rs, trainlogic.rs, review.rs, commentary.rs
native/assets/      fonts, sounds, logo, opening data, translations
```

## License

GPL-3.0-or-later with the terms in `NOTICE`. The piece set and the sounds in `native/assets/sounds/` were made for this project and are covered by the same
license.

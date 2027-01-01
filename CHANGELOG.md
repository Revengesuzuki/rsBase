<p align="center"><a href="README.md">rsBase</a> &nbsp;/&nbsp; Changelog</p>

# Changelog

## 3.2.0

Only fixes, no new features. Updating is recommended. This is the last planned version of rsBase.

- rsengine missed some short mates, or found them late. Where one side was far ahead, it left out quiet moves in the
  last three plies, and with them the mates that need a quiet move. It now searches them from 15 pawns on. Of 1,200
  random positions with a mate in two or three it solves 1,198 within 100,000 nodes, before it was 1,190. Of 172 mates
  from real games it solves 165 within 300,000 nodes, before it was 159. The strength stays the same: 1,559 openings
  played with both colours gave +0.7 +/- 1.9 Elo.
- A line that announces a mate now goes on to the mate. Some lines during the search ended up to three moves short.
- An update of the titled players' games that could not write its own note at the end, for example on a full disk, said
  that it had failed although the games were in the database. It now says what it added.
- The D-Bus library that the Linux app uses for screen readers is updated (zbus 5.19.3, zvariant 5.15.3), which
  fixes four reported weaknesses.

## 3.1.0

- **Build a repertoire** (Repertoire → Build…). rsBase makes a repertoire for White or Black from the titled players'
  games, the amateur games you downloaded or the open database, from the first move or from the line on the board:
  - Every reply of the opponent that comes up often enough for your goal gets one answer. The answer is the move played
    most, the one that scores best or the one that leaves the least to learn.
  - rsengine checks each move. A move that gives too much away is not taken, and where the games have nothing sound the
    engine's own move is used.
  - You see the list with games, score and evaluation before anything is added. Moves you have prepared stay as they
    are, so it also fills the gaps of an existing repertoire. Ctrl+Z takes it back.
- The database core has the command `repbuild` for it, see [DATABASE.md](engine/docs/DATABASE.md).
- A long job of the database core now ends when the app that asked for it is gone. On Windows it could go on in the
  background until it was finished.
- When GitHub refuses the question about a new version, rsBase says so. On a Mac it could say that the download had
  stopped.

## 3.0.1

A last test of whether rsBase can harm a computer or somebody's files found these faults. Updating is recommended.

- A damaged endgame table (`.rtbw`, `.rtbz`) could crash the engine and the database part of the app. Every number in a
  table is now checked before it is used, and a damaged table counts as missing. The answers from whole tables are the
  same as before.
- rsengine, started in a terminal, could load a zstd library that lay in the current folder. It now looks only in its
  own folder and in those of the system. On Windows the app and the engine also leave out the folder of the opened file
  for all other libraries and programs.
- Saving an opening book, an annotated game or a repertoire over the open database is refused, as exporting to it
  already was. It would have replaced the games.
- [SECURITY.md](SECURITY.md) now says where rsBase writes, which programs it starts and how to remove it.
- `SHA256SUMS-contents.txt` on the release page lists the hash of every file inside the packages.

## 3.0.0

Fixes for games that were lost when several programs wrote to one PGN file. There are no new features, and files,
settings and the engine protocol are those of 2.15.0.

- Two windows, or rsBase and another program, can write to the same PGN file at the same moment without losing games:
  - When several rsBase windows added games to one file at once, some of the games they reported as added were missing
    afterwards. They now wait for each other.
  - An append that failed half way, or a save, could drop the games that another program had added in the meantime. A
    save now notices this and stops, and a failed append takes back only its own games.
  - The same held for "My analysed games" and the downloaded games of an account: a deletion or an update there now
    starts again when the file has grown in between.
- A PGN file reached through a link has its safety copy and its notes next to the real file.
- rsengine can be built with Visual Studio again. Two places compiled only with GCC and Clang.
- The README has a list of [known limits](README.md#known-limits), and a new workflow runs the commands of the README
  files on Windows, macOS and Linux.

## 2.15.0

- Pre-move: in a game against an engine you can enter your next move while the engine is thinking, by dragging or by
  clicking. It is shown in violet and played as soon as the engine has moved, without using your time. If it is not legal
  then, it is dropped. A right click or Esc takes it back. It can be turned off in Settings.
- Training questions can have hints: write one or two, and whoever solves the question can ask for them. After a hint a
  right answer gives half the points.
- Training questions in PGN files from ChessBase bring their help texts as hints, and the points and the feedback of
  each answer. rsBase used to drop them. Questions with a language code in front, which stayed unread in the file, are
  read too. For `.2cbh` databases the import report now says how many questions lost such texts.
- Three more medals, so all of ChessBase's have a place: "Decided the tournament", "Material" and "Piece play".
- When a training question answers a move with a comment that has no full stop, the next sentence no longer runs into it.
- Safer saving. Each of these was found by making a write fail, or by ending the program, at every step in turn:
  - Games added to a PGN file: if rsBase is ended half way, the next start takes back only what rsBase itself had
    written. Until now it cut the file to its old length, and games that another program had added since were lost. A
    damaged note about the interrupted work could cut the whole file short.
  - Settings, repertoires and statistics that exist but cannot be read, because another program holds them or a right is
    missing, are not replaced by empty ones. rsBase says so and leaves the files alone. If one value in the file is
    damaged, the others are kept, and so is a copy of the damaged file.
  - A file marked as read-only is no longer replaced on Linux and macOS. Links and access rights stay as they were.
  - An update that reports an error in its last step is really taken back.
- A position with more than 256 legal moves, which only a made-up FEN can have, ended the engine. A PGN file with such a
  position could do the same. A game with tens of thousands of moves no longer freezes the notation.
- An answer of the database could get lost when a missing folder of endgame tables was reported at the same moment, and
  rsBase then waited for it without end.

## 2.14.0

- rsengine is stronger: against version 2.13.0 it won by 120 ± 8 Elo (4,000 games at 10+0.1). The parts, each measured
  alone at 3 seconds a game + 0.03 a move:
  - A new network, trained further in two steps on 259 and 366 million positions of games that rsengine played against
    itself: 54 ± 6 and another 41 ± 6 Elo.
  - The network's number counts more with many pieces on the board and less with few: 23 Elo in three steps. A side in
    check is no longer searched one move deeper as a rule: 14 ± 6. The margins of the search were tuned again: 11 ± 6.
  - Quiet moves are ordered by the pawn structure and by the squares under attack too, 6 ± 3 Elo, and they are scored
    only when they are needed, which makes the search about 3% faster: 5 ± 3. Two smaller changes gained 4 ± 3 together.
- Critical positions: right-click a move to mark it as a critical position of the opening, the middlegame or the endgame.
  The move gets a blue, red or green frame in the notation and in print, and the search mask finds the games. The marks
  of ChessBase databases, which the import used to leave out, now come across.
- Games from ChessBase have the time spent on each move instead of a clock. rsBase kept these times in the file but did
  not show them. Now they are in the notation (+1:30) and in print, and the time chart, the game report and the mistake
  report use them. Where the game has a time control, the clock is worked out from it.
- Complexity of a position: where none of the other moves loses much, the position now counts as easy, even if only two
  moves are best. The start position is one of these.

## 2.13.0

- rsengine is stronger: a new network. All its layers were trained further on 138 million positions from 1.5 million games
  that rsengine played against itself, with a learning rate that falls to the end, and 18 numbers of the search were tuned
  for it.
- rsengine now judges positions with the network alone. Until 2.12 it mixed in 30% of its older, handwritten evaluation;
  without it the search is about a quarter faster. The commentary still takes its words from the handwritten evaluation.
  Settings → Engine → Evaluation has the old mix. If you had chosen the classical evaluation there, it stays.
- Against version 2.12.0 it won by 97 ± 8 Elo (4,000 games at 10+0.1): 42 from the network and the tuned numbers, the
  rest from the network alone.
- Explain the engine's line (⋯ menu, or right-click on a move of the line): a sentence for each move of the line and a
  few about the position at its end, in all ten languages. The board shows the position after the chosen move, and a
  button puts the line into the game with the texts as comments.
- Commentary: rsengine names a pawn break as a plan only when its own best lines play it, and of several breaks the one
  they play most often. Checked with Stockfish on 1,500 positions from master games: before, half of the breaks came up
  in one of Stockfish's three best lines, now three out of four do.
- rsengine starts in about 50 milliseconds instead of 220 (Linux, one machine). It used to search for the same table
  constants at every start; now they are in the source.
- Fixed: when rsengine changed its mind in the last moment, the move it played was not the first move of the line it had
  shown last, so the line and the score on the screen belonged to another move. It now shows the line of the move it
  plays.

## 2.12.0

- rsengine is stronger: a new network. Its output layers were trained on 45.6 million positions from 516,000 games that
  rsengine played against itself, and it now has eight of them, one for each stage of the game by the number of pieces.
  In matches against the version before it gained 55 +/- 7 Elo at 3 seconds a game plus 0.03 a move (6,400 games) and
  46 +/- 8 Elo at 10 seconds plus 0.1 (4,000 games).
- Fixed in the commentary: a move could be said to prepare the win of a piece when the opponent had a good answer to the
  capture. rsengine now follows the capture to its end first.
- Fixed: when the connection broke off while rsBase was asking for a new version, the update stopped there and had to wait
  for the next try. rsBase now asks again at once, up to three times.

## 2.11.0

- Updates without a click: rsBase downloads a new version in the background, checks it, and puts it in place when you
  close rsBase. A game, an analysis or an engine match is never interrupted. If the computer was switched off first, the
  next start does it. After that rsBase shows once what is new. If the new version does not open its window, the old one
  comes back by itself. Settings → Your data has a switch for it; with the switch off rsBase asks first, as before. From
  2.9 or 2.10 you still click *Update* once more.
- Lichess links: paste the link of a public study or of a finished game on the board (Ctrl+V) or into Database → Online.
  The chapters of a study open as a database with their variations, comments, arrows and colored squares, a game opens on
  the board.
- Games as an e-book: "Save as EPUB…" in the print dialog (Ctrl+P, or Database → Tools → Print) writes the game, or up to
  200 games of the list, with diagrams, one chapter each and a table of contents.
- Practical chances (⋯ menu): of the moves that are about equally good, which one is this opponent most likely to answer
  badly? You choose the Elo of the opponent. rsengine lists its good moves with the points to expect against the best
  replies and against that opponent, says how often the opponent finds a good reply, and names the likely mistakes with
  what they cost. The replies come from rsengine's own playing level at that Elo, so this is an estimate and not a
  statistic about people. A click plays the move.
- Fixed: Lichess has started to write the address of a game as `lichess.org/game/…`. "Get new games" did not recognize
  games it already had by that address and added them a second time, and games played online could get into the titled
  players' database. Both forms are read now, also when you paste a link.
- The logo, the sounds and the pictures of the README no longer carry an embedded origin note. The pictures and the
  sounds themselves are the same, bit by bit.

## 2.10.0

- Position query, a new tab in the search mask (Ctrl+F in a database): a search written as text, in a part of CQL, the
  Chess Query Language. It describes positions ("an isolated pawn on d4 and a rook on the seventh"), the move that is
  played, and series of moves such as a queen given up and a check that follows. `flipcolor` finds the same with the
  colors exchanged, `shift` anywhere on the board. A mistake is shown while you type, with its place. Six examples are
  in the tab, and all words are in [Position queries](engine/docs/QUERY.md).
- Scid databases open directly: Database → Import, or drop the `.si4`, `.si5` or `.si3` file on the window. Moves,
  variations, symbols, comments, arrows, colored squares, tags and flags come across, Chess960 too, and a dialog lists
  what was read. Scid's own files are only read.
- Packed PGN files open as they were downloaded: `.zip` (as from The Week in Chess), `.gz`, `.bz2` and `.zst`. The games
  become a PGN file in rsBase's own folder. Importing a newer download under the same name adds only its new games. A
  `.zip` with a ChessBase or Scid database in it works too, and a damaged or half-loaded file is refused.
- Test positions open directly: `.epd` files such as the usual engine test suites, and `.fen` files with many positions.
  Each position becomes a game that starts from it. Best moves, moves to avoid, lines, notes and evaluations come along.
- Engine test (Database → Tools): rsengine or any engine of your list gets the start position of each game and has to
  find the best move. The result shows how many it solved, and a click opens a position on the board.
- Opening index (Database → Openings, or Ctrl+E): the ECO codes of the list with their names, games, results in percent,
  average Elo and years. It follows the filter, so it also shows what one player plays. A click lists the games.
- Endgame index (Database → Tools, or Ctrl+Shift+E): the endgames the games of the list came to, such as rook against
  rook and bishop, with games, results in percent, average Elo and years. An endgame counts from four moves on, with at
  most two pieces a side besides pawns. A click lists the games.
- Add missing ECO codes (Database → Tools): games without a code get the one of their opening, also when they came to it
  by another move order. Codes that are there stay.
- ECO codes with something behind them, as in `B90j` or `B90/08`, are found by a search for the code. The name shown for
  a code is that of its main position: B40 was called "Pin Variation" after one of its side lines.
- Opening book from these games (Database → Tools): the games in the list become a Polyglot book, for example the White
  repertoire of one player. You choose the depth and how often a move must have been played.
- Change the game data (right click in a game list): the tournament, place, date, round, a player, a rating, the ECO
  code, the time control or the annotator of all picked games at once.
- The game as an animated GIF, for chats and web pages: the picture button under the board. It shows the line you are in,
  a second for each move, in the colors and with the pieces of your board.
- A second import of the same ChessBase database adds only its new games to the first one again. Since 1.0 the app did
  not recognise its earlier import and wrote all games into a second file, "name (2).pgn".
- A long import can be stopped. It then leaves no file behind, and the games of an earlier import stay as they were. The same
  holds when the computer goes off in the middle: half an import no longer looks like a finished database.
- One search in all databases: Database → Search all databases, or Ctrl+F on the start page. It takes everything the
  search mask can ask for (players, Elo, position, material, pieces, manoeuvre, position query) and lists each database
  with the number of games found in it. A click opens the database with these games, and the button brings the list back.
  The database that is open stays open meanwhile.
- Saving changes to the titled players' or the amateur games removed the crash protection of those changes a moment too
  early, before the file was written.
- PGN files that are not UTF-8: rsBase finds out in which Windows code page they were written, from the names and
  comments in them. Turkish, Russian, Polish, Czech, Hungarian, Serbian, Croatian and Romanian letters were shown as
  other signs ("Yýlmaz" for "Yılmaz"), and a search for the right name found nothing. Quotation marks and dashes of old
  Windows programs were lost in every language. Imports of old ChessBase databases find the code page the same way; until
  now they told only Russian from the rest.
- Search for a manoeuvre: castling counts as a move of the king and of the rook, so *Ke1-g1* and *Rh1-f1-e1* are found.

## 2.9.1

- Opening report: a line of the report that was clicked during a game against the engine, or during an exercise, was
  played into that game, with the moves of both sides. It says now that the game has to end first. On the analysis board
  Ctrl+Z takes such a line back as one step.
- Player dossier and crosstable: a click that lists games kept an earlier search, such as a position or a word in the
  search field, so fewer games came up than the dossier had counted. It starts from the whole database now. The note
  under the dossier says that a weak spot takes at least 5 games; it said 3.
- Comments on a plan ("3...Nf6 stops the plan White has had since 1...e5") wrote the moves with English piece letters in
  every language, beside sentences with the letters of the language.
- Searches in a database take Cyrillic letters without regard to capitals, as they do Latin ones: "карпов" found nothing
  when the games had "Карпов".
- A large database that another program changed right after rsBase had opened it could show its former games the next
  time it was opened, from the quick-open cache.
- Copying games to the end of a UTF-16 file made them unreadable there. rsBase now refuses, as it does when opening one.
- The opening lines of a player's dossier no longer count games that begin from another position.
- The preparation for an opponent left out weak and strong spots that the games had reached after different numbers of
  moves.
- rsengine in other chess programs: "go ponder" answers only after "ponderhit" or "stop", also with a node limit and
  in the MCTS and Hybrid modes, and an empty BookFile option takes the opening book away again.
- The titled players' database is named "since 2020": with the games of 2027 the name "2020–2026" would be wrong.
- The medal for a good defence stood as its key "defence" in the list of games, not as the short form of the others.
- Check for updates: when GitHub refuses because too many requests have come from one network, the message says so. It
  named only a firewall.
- A puzzle download whose import could not start left the unpacked file of about 1 GB in the data folder.
- Comments in Turkish left out that a rook stands on the seventh rank, or that a pawn is backward, when the sentence
  before it had named the same piece.
- Game report: a game entered by hand that ends in mate or stalemate showed "*" as its result, and the summary did not
  say who won. The report takes the result from the last position now.
- A game of more than about 400 moves ended the engine as soon as it was analysed: the list of moves was longer than
  rsBase let through.
- Game against the engine: when another message took the place of the coach's question, the game stood still until it
  was resigned.
- A download that broke off could be reported as "not found" or "too many requests" when its size in bytes began with
  such a number, and the update of the titled players' games then left out that month.
- The label "Brilliant" for a sound sacrifice depended on the words of the comment: in German, French, Russian, Hindi,
  Indonesian and Filipino it never came, and in the other languages only with some of the wordings.
- An impossible move of the king onto its own rook, typed or sent by another engine (such as "e1e2" with a rook on e2),
  was played as castling.
- Opening report in German: the name of the most frequent endgame keeps its capital letter inside a sentence.
- Training: a Streak of puzzles that was left before a wrong move did not count for the best streak.
- Medals of a game without player names: the title of the dialog had the English word "game" in every language.
- Search by pieces: the line above the list said "vs" and "empty" in English in every language. In German, sacrifices,
  themes and "Weiß" lost their capital letters there and in the opening report.
- Adding the engine's line to a game (Ctrl+Space) could write the evaluation over a comment, where the line ran along the
  game first and then left it. A comment that is there stays.
- Merging games lost a training question on a move that both games have.
- A match or tournament that could not start because an engine's file is missing gave the reason in English in every
  language.
- Repertoire: a line added from the analysis board ends before a null move ("--"), as an imported one does, and *Remove
  this move from the repertoire* is offered only for a move that is in it. It was offered for any other move in a
  prepared position too, and then said that the move had been removed.
- Pasting a PGN that holds only a position (a FEN tag and no moves) opens it. The message said that it was no PGN.
- While the player or tournament index is open, Enter, Delete, Ctrl+A and Ctrl+C no longer act on the games of the list
  behind it. Delete deleted the game that was picked there.
- The number beside the heading *Databases* left out the amateur games and a list that has no file yet.
- Game analysis and batch analysis: where the move played led to a mate that the search before it had missed, the
  position before the move shows the mate one move further away. It had the same number as the position after it.
- A move that overwrites the next one (Shift, or "Overwrite" in the question) came behind the variations when the game had
  some at that place, so the first variation became the main line. The new move is the main line now.
- PGN: a comment behind a variation with an unreadable first move was moved to the next move, or lost at the end of the
  game. It stays with the move before the variation.
- PGN: a move with its sign right behind it, such as `Nf3$1`, ended the game there: the moves after it were missing on the
  board, in the opening tree and in searches.
- Player dossier and preparation: a part of a name counts as a whole word in every alphabet. "Иванов" could show the games
  of "Иванова", and "Ko" those of "Košťál", when they had more games.
- Windows: the puzzle file of an import stored a wrong number for how often a puzzle was played.
- Move comments: a capture was called a win of the piece, and a check with it a fork, when a rook, bishop or queen behind
  the capturing piece could take back.
- Training from PGN Mentor files: a download that broke off left its first part in the cache, and the next run read that
  part as the whole file.
- AlphaZero-style training: a net that was saved and loaded again answered differently, because the running statistics of
  its normalization were not in the file. Older files can still be read.
- Match tools: `match.py`, `match_sum.py` and `gauntlet.py` left games lost on time out when they read a file of finished
  games, `match.py` gave a game to the last mover when both engines claimed to be winning, and `spsa.py --status` could
  put the state of a run aside.
- Unsaved changes to a database that rsBase takes back after a crash: when the crash had cut the last one short, the
  first change after that was lost if rsBase crashed again before it was saved.
- Update of the titled players' games: when a comment in that database lacked its closing brace, the games behind it were
  not recognised and could be added a second time.
- An engine that ended just when it was sent the next position left its search waiting for ever. rsBase now says that the
  engine closed.
- Live tab: a Deep Analysis of the newest position took the next live move out of the game when its own lines had shown
  that move already, and the moves after it did not come any more.
- Live tab: rsBase crashed when the broadcast took back a move whose comment was just being written.
- Set up a position: a pasted game lost its moves when the FEN field was only clicked, for example to copy the FEN.
- Search games: closing the window after "Reset" warned about unsaved changes although nothing had been changed.
- "Merge into the game on the board" added moves to a running game, match or exercise. It now waits until that is over.
- Training: a theme with too few puzzles in the set was in use but shown as "All themes".
- A game with "e.p." or "ep" written against the move ("exd6e.p.") ended there for the database: searches, the opening tree
  and the length of the game did not see the moves behind it.
- Puzzles from your own games: a game with the one-character ellipsis against the move ("2…Nc6") was read only up to there.
- Searches for a word or a sign opened a game some moves too late when its text writes "1. ... e5" with a space.
- Player dossier: the same opening written "Bb4", "Bb4+" or "Bf8-b4" stood there as several lines. Deleting duplicates
  missed games with an own start position that differ only in this.
- Player dossier and preparation: the last rating could come from a game of which only the year is known, although a
  later one with its day was there.
- Opening report: a player whose name is spelled in two ways ("Doe, J." and "Doe,J") had two rows with a part of the
  games each. Among the latest games, one of which only the year is known no longer stands before those with a day.
- rsengine in other chess programs: with limited strength, "go ponder" answered before "ponderhit" when the position had
  no legal move.
- Comments on pawn endings: the king was said not to catch a passed pawn when it arrives in time to take the new queen.
- Comments on a position: "Any move of the king uncovers the rook" was also written when the king could step along the
  line, where it uncovers nothing.

## 2.9.0

- Updates: rsBase looks for a new version once a day and shows what is new in it. *Update* downloads the package for your
  system, checks it, puts it in place and starts rsBase again. Databases, settings, tablebases and open games stay as
  they are, and a running game, analysis or engine match is not interrupted. When the download breaks off or does not
  match its checksum, the old version goes on; a download that broke off goes on where it was. The daily check can be
  switched off under Settings > Your data, which also has the button for a check by hand. Where rsBase cannot replace
  itself, it opens the download page.
- Licence: rsBase stays under the GPL, version 3 or later. The new file `NOTICE` adds two terms under its section 7:
  copies and modified versions keep the copyright notice with the author's name and the project link, and modified
  versions are marked as changed and not presented as the original rsBase. Earlier versions stay under the licence they
  were released with. `NOTICE` is in every package, and Settings > Your data shows the copyright and the licence.
- rsengine has been measured: about 3410 on the scale of the CCRL Blitz list, give or take 50, from 4,000 games of its own
  against four engines of that list. The table is in [engine/README.md](engine/README.md).
- Opening tree of a database: a game that came back to a position and played the same move again was counted twice. It
  counts once now, and a game is no longer listed as theory for its own repetition.
- rsBase could crash when a shorter game was opened while an engine still sent lines for the one before, and with a
  longer one the lines could be taken for a position of the new game. The red arrow of a threat stayed on the board too.
- Removing duplicate games: games with the same names and moves from different start positions, as in a collection of
  mates in one, were taken for duplicates and removed. The start position counts now.
- Playing against another engine: when it answered with an illegal move or none, the game waited until its time was up.
  It is asked once more now and then loses, as in an engine match.
- Saving a game into a database: when another game came to the board before the database had answered, rsBase took that one
  for the saved game, and Ctrl+R (update the game in the database) would have written it over the other.
- Live: when one game of a broadcast round could not be read, a click on a later game opened the one after it.
- Endgame practice: when the tablebases answered late, the endgame could take the place of the game on the board after
  Training was closed, and "Start again" while a move was being checked could end the app. Answers for an endgame that is
  no longer on the board are dropped now.
- Ctrl+Z while comments were being written on every move, or during a play-out that had started after the move, could end
  the app.
- A move that was taken back left its marks to the next move that was played: "Book move", "Great move", the arrow of a
  threat. A game without names could take over book moves from the game before.
- A comment, an explanation or a verdict that rsengine was still writing when another game came to the board could be
  shown at a move of the new game.
- When the database core closed during a search for similar positions, an opening report, a preparation or a repertoire
  scan, the box "Reading the games…" stayed on the screen for good.
- Endgame practice: the first endgame could say that no tablebase files were found although they were there.
- The search for the novelty of a game went on in the next game when another one was opened meanwhile.
- An opening report or a repertoire scan of the titled players' games waited for good when new games were added to them
  meanwhile. It ends with a message now, and a repertoire scan can be cancelled.
- When a setting restarted rsengine while it was writing, the commentary stayed empty for the rest of the game, and
  an annotated PGN was never finished. The analysis of a game, a job over many games and the check of a move in Training
  stood still too, also when the download of the tablebases ended. All of them go on now.
- New threads or hash in Settings during the analysis of a game left the position being searched without a score. It
  is searched again now.
- When the database core ended during Training, the next puzzle was waited for without end, and the result of the last
  one was not written down.
- `rsdb pzimport` made a puzzle set from the first part of a .zst file that was cut off. It says now that the file could
  not be unpacked.
- When another database was opened while "Analyze games" was running, by dropping a file on the window for instance, the
  game being analysed was written over the game with the same number in the new database. A command for the games of
  one list is refused in every other one now, and a job, a report or a dialog about the old list ends.
- An update of your Lichess and Chess.com games could do the same to "Analyze games" and to open reports of that list. It
  waits for them now. It also no longer stops when a first download ends at the same time, and it ends with a message
  when changes to the open list cannot be saved, instead of trying again without end.
- Deleting or copying more than 400 selected games failed in a database with more than a million games.
- Chess960: castling was written like a step of the king ("f1g1"). In the opening report and the opening book a click on
  O-O played Kg1, O-O could not be added to a book, and a puzzle found in such a game could not be solved.
- Opening another database while thousands of games were still being copied took the rest of the copies from the new one.
  It opens when the copying is done.
- Set up position: a Chess960 position whose castling rook is not the outermost one kept the wrong rook for castling.
- Puzzles: starting a cycle while a puzzle of the last run was still being fetched could make a cycle of one puzzle.
- Databases > Tools: the answer of a job that was stopped could be shown as the result of the next one.
- Titled players: "Talbot Memorial" and other events with "bot" inside a word were taken for games of engines, so the
  titles in them were left out when the list was built.
- Texts that were English in every language are translated: some reasons for the end of a game, the depth in the second
  engine and in Deep Analysis, the list of attacking games in a player's profile, and errors of the DGT board, of
  downloads and of damaged files.
- "My games against my repertoire" counted only the first game of a Lichess study or broadcast, because all of its games
  name the same address. Every game counts now, and a study is no longer looked up as a Lichess game.
- Windows showed 2.0.0.0 as the file version of rsengine.exe in every version since 2.0.0. It is the real one now.
- For developers: the workflow "rating" plays rsengine against four engines with a known rating.
- A repertoire scan or a preparation that was cancelled before it had begun left its positions behind, and the next game
  saved into the database got them as extra lines in front of its tags.
- When rsengine ended while the puzzle file was being downloaded, the dialog went away, and the download went on unseen
  without an import at the end.
- Opening book viewer: Save, pressed while a ChessBase book was still being read, wrote the Polyglot book over the `.ctg`
  file. After the database core had closed and started again, Save could write an empty book over the open one. The
  buttons wait now until the book is read, and a dialog whose core has closed saves nothing.
- Opening book: moves with weight 0, such as those a ChessBase book marks red or with "?", were played now and then,
  although the book viewer shows 0 % for them. The engine leaves them out now.
- Picking up a piece ended a running Deep Analysis, because the coloured target squares asked the same engine. In
  "Analyze games" it cut the search for one position short. "Explain" (E) and the threat arrow (X) did the same during
  a longer analysis.
- The analysis of one game, a Deep Analysis and a job over many games could run at once and cut each other's searches
  short. Now only one of them runs at a time, and the coach in a game takes turns with a job over many games.
- DGT board: castling with the rook first, or a piece put right after the wrong square, was taken for an illegal
  position. The first move is now replaced.
- DGT board: "Connect", pressed while the list of ports was still being read, waited for ever.
- Live: a link that cannot be followed was refused without a word while a round was being followed.
- A game copied into My analysed games could disappear when another game was analysed, if its first tag was not `Event`.

## 2.8.2

- PGN: moves behind dots that stand apart from their number ("2. ... Nc6") or are one character ("2… Nc6") are read. The
  rest of such a game was missing, on the board and in the searches. Moves written as two squares ("g1f3") are read too.
- Saving an opening book on a full disk could leave an empty file in place of the book. The old book now stays, and rsBase
  says that it could not save. The same goes for exports of a repertoire, a printed page and a diagram over an older file.
- A PGN file saved as UTF-16 opened as one game without names. rsBase now says what is wrong with the file.
- Engine: "bench" during a search took away the memory that search was using. The search then gave a wrong move or the
  engine ended. It now stops the search first. The same goes for the commands for training.
- Engine on the Mac: a search thread gets a stack of 8 MB. macOS gives 512 KB, which a very deep search of an endgame can
  use up.
- For developers: the workflow "packages" downloads a release, opens it on Windows, macOS and Linux and takes pictures.

## 2.8.1

- Error report: a long opening name is shortened in the middle of the line, so "with White" and "with Black" stay
  readable.
- Repertoire scan: a line shows as many of the played moves as fit, instead of cutting the last one off.
- Deleting the only move of a game while its comment was still shown could end the app. It no longer does.
- "Cut following moves" from the menu of an earlier move left the board on a deleted move, and what was
  played from there got lost. The board now goes back to the move that was clicked.
- "Insert" for a new move keeps the variations in the moves behind it. When one of those moves is no longer possible,
  the old line stays as a variation; before, the rest of it was dropped.
- "Type a move": Enter right after the last letter was sometimes ignored.
- A game whose Result tag is not valid, such as "1/2", takes the result behind its moves, so saving no longer loses it.

## 2.8.0

- Game report: a section on time for games with clocks. It draws the time of each move under the evaluation and says how
  much each side used, where the longest thinks were, and how many mistakes fell on moves played too fast or with little
  time left.
- Game report: "Print or PDF…" makes a page of it with the graph, the time of each move, the table of the move quality,
  the summary and a diagram for each key moment, seen from the side that had to move.
- Training: "Worksheet…" prints 6 to 48 puzzles, twelve diagrams on a page with a line for each answer and the solutions
  on a page of their own. The puzzles come from the puzzle set (with the chosen difficulty, themes and opening) or from
  your own games.
- Training: when the puzzle file is damaged, the message is in the language of the interface and offers the download.
- What went wrong in a ChessBase import, with the puzzle file or while saving a database is said in the language of the
  interface. These messages were in English everywhere.
- Two spellings of one player that differ in a comma or a full stop ("Gukesh D", "Gukesh, D.") count as one player in the
  preparation for an opponent, the player report, the style report and the list of players. Of the titled players' games
  that came with 2.7.0, 639 players had games that these left out.
- Games against the engine and engine matches keep the clock after each move in the PGN file.
- In a narrow window the name of the database in the opening tree no longer covers the "Report" button.
- While a dialog is open, messages appear at the top of the window, so they do not cover the dialog's buttons.
- The times "0.5 s" in "Play out position" and the analysis of many games are written in the language of the interface.
- Repertoire scan: a line that is cut off shows its whole text under the mouse.
- Preparing training data: games with figurines are read, and games with German piece letters are left out instead of
  being misread.
- Engine: KillClear, OppWorse, IirTt, HistAge and TtAge were measured in 12,000 games each. None gained clearly, so they
  stay off.
- Engine: ten numbers of the time management were tuned: +23.7 ± 5.5 Elo in 6,400 games at 3+0.03 and +20.8 ± 7.2 in 3,200
  games at 10+0.1, with no loss on time. Four threads beat one by 91.1 ± 18.9 Elo at 10+0.1 (480 games).

## 2.7.0

- Engine: a fourth tuning run of 19 search values (+11.9 ± 5.5 Elo) and six small search ideas together (+9.8 ± 5.7 Elo),
  each measured in 6,400 games at 3+0.03.
- Play: you can offer the engine a draw. Leaving a running game with "Back to analysis" or by closing the window asks
  first.
- A running game against the engine can be continued with its clocks after rsBase was closed or crashed: "Continue the
  last game" in the dialog for a new game. Finished games are kept in a list of their own, "Games against the engine",
  until they are analysed.
- After a restart every open game shows the move that was on the board.
- Comments before a move, line breaks in comments, several signs on one move and arrows before a variation survive
  saving and reading a PGN file.
- Redo with Ctrl+Shift+Z. Move symbols and arrows are undo steps of their own.
- Backups hold the puzzle history and the list of puzzles already shown too, and merging a backup also brings saved
  searches. A backup from another computer finds the files in the rsBase folder, and its settings for threads and hash
  are limited to this computer.
- Merging a backup also brings today's daily puzzle, the hidden board and the repeated puzzle set.
- Saved searches can be renamed, and saving one under a name that is taken asks before it replaces the old one.
- Printed diagrams show arrows and coloured squares, and a set-up position without moves can be printed. The printed
  repertoire says where a line goes on after a transposition.
- The repertoire list says the same, and practising a line goes on through a transposition. Removing a move from the
  repertoire can be undone.
- Player dossier: "strong" and "weak spot" need at least five games.
- Redo can have a shortcut of your own, and the list of shortcuts names F11 and the keys of the game list.
- Skip says when no other puzzle is due.
- After T the next move becomes a variation without a question, as the shortcut list says. Ctrl+N and Ctrl+O work on
  every screen, and F10 while the list of databases is shown.
- Fixed: practising the repertoire showed another puzzle when Training was already open.
- Fixed: skipping after a wrong move did not count as a miss.
- Fixed: "Insert" lost training questions and comments on later moves.
- An opening book that cannot be read no longer replaces the book on the screen.
- Live analysis asks a finished round for changes every five minutes only.

## 2.6.0

- Databases read PGN files with figurines and with German piece letters, also in the opening tree and in all searches.
  Signs between the moves, such as `+-`, no longer end a game there. Index files are rebuilt once.
- Repertoire lines that start from a set-up position are listed, printed and practised, under "Lines from another
  position".
- A repertoire holds 100,000 positions for each side instead of 20,000. The list and the print show every line, a large
  file is imported in the background, and a message says how many moves did not fit.
- The buttons on a repertoire line react to the first click.
- Files that cannot be opened or saved now give the reason, and the board and the list of databases stay as they are. A
  file that holds no game no longer replaces the board with an empty one.
- "Copy to another database" refuses the file of the open database, which it used to empty.
- Ctrl+O opens a file with several games as a database.
- Games without a file, such as pasted games or those of an engine tournament, stay reachable in Databases. rsBase asks
  before they are lost, when another database opens or the window closes.
- A database that another program changes is noticed and read again before a wrong game opens. Changed games that were
  not saved yet go to a file of their own beside it.
- Esc no longer throws away a typed comment, repertoire note, training question or pasted game.
- Dialogs, menus and drop-down lists work with Tab, the arrow keys, Space and Enter, and show where the focus is.
- The player dossier counts one player only and offers other matching names as buttons. Rounds that are stored as events
  of their own count as one tournament.
- "Last, First" is read as one player, names in other alphabets are recognised, and the error report about a player
  leaves out other people's games.
- The time bars under the graph belong to the right move and colour, and are there without an analysis too. Move numbers
  in the graph and in replay training follow a set-up position.
- A click on a player in the crosstable lists their games.
- Searching for move symbols such as `!!` is many times faster, and the style report takes about a third less time.
- The commentary names a threat to a piece only when a short search confirms it. A "key defender" must guard a square
  that the other side needs.
- Time controls keep fractions of a second, such as 7.5 minutes + 0.05.
- Counts of one use the singular in all languages. The box for typing a move closes when the time runs out. Esc in the
  search field of a database leaves only the field.
- Printing works when several users share a computer.
- The accuracy of an analysed game stays the same when it is opened again, and live analysis no longer changes it. Games
  saved earlier keep their value until they are analysed again.
- The fields of "Game info" can be edited again.
- Percentages, decimals and evaluations on the screen follow the language. Files keep the point.
- "Tournaments" joins rounds that are stored as events of their own.
- The error report about a player says why no game could be used. An invalid ECO code in a search gets a message.
- "Find puzzles in these games" reads figurines and German piece letters.
- The current move stays visible in small windows with two engines.
- "Player names", "Search games" and the name of a repertoire ask before typed text is lost.
- Engines that crash, hang or send nonsense no longer block or crash rsBase. A tournament goes on without them, and
  a hanging engine loses on time.
- "Analyze games" uses the settings for threads and hash with other engines too, and says when an engine stopped.
- Live analysis explains connection errors in the chosen language and tries again after 20 seconds.
- rsengine searches about 3 % faster on processors with AVX2 and plays the same moves at the same depth.

## 2.5.0

- Search by the number of moves and by a range of ratings, typed (`moves:<25`, `moves:40-60`, `elo:2400-2600`,
  `bothelo:<2400`) or in the search dialog. Index files of large databases are rebuilt once.
- Endgame practice: when you have to hold a draw, the tablebases now set you problems and no longer give the pawn away.
- Training: "puzzles solved" counts only the solved ones.
- "Why not this move?" (Shift+E) says what the move costs, or that it is just as good, and shows the position and the
  reply on the board beside the answer.
- The commentary names the refutation of more blunders: it reads an exchange to its end before it counts material.
- The commentary checks gains, threats and loose pawns against the end of the line, the score and a short search, and no
  longer makes false statements such as "wins a pawn" for one that is won back. Statements about recaptures, defenders,
  pins, forks, trapped pieces and king safety were corrected as well.
- Large databases: sorting, tournaments, crosstables and searches after a change take a fraction of the time (measured
  with 1.6 million games). A new search ends the one before it, and opening a file and long reports can be cancelled.
- PGN with a broken tag, with figurines or with German piece letters is read when you paste or open a game. German
  letters also work in "Type a move".
- Play: the coach holds the opponent's reply until you decide about a mistake. Opening another game no longer ends a
  running one, and unsaved work keeps its own tab. The clocks stay right while you look at earlier moves. The dialogs
  scroll in a small window.
- Repertoire: removing a line keeps the moves that other lines need, and Ctrl+Z brings the line back.
- The board editor keeps the move number and no longer turns a castled position into a Chess960 one. Evaluations with a
  depth, such as `[%eval 0.3,20]`, are read.
- Undo covers every new move and variation. An engine comment no longer replaces yours. Ctrl+S works right after the
  start, and Ctrl+Z also brings back a database whose games were all deleted.
- Repertoire import keeps the main line first. Tournament games carry their real round.
- Lone king: when the time runs out against it in an engine match, the game is a draw.
- Crosstable: rounds stored as events of their own ("X - Round 3") are joined, and a tournament held every year is split
  into its editions.
- A blunder in an opening trap, such as 1. f3 e5 2. g4, and a mistake that titled players have made are no longer
  labelled "Book move". "Clear filter" also clears the choice of a result.
- rsengine is stronger. A third tuning run of the search margins gave +14 Elo, trying moves earlier that save a piece
  from a weaker one gave +9, and using stored scores in the capture search gave +8 (error margin 5 each). Each was
  measured alone in 12,000 fast games against the version before.
- The game list shows increments with a fraction, such as 0:10+0.1. Messages about a wrong field are no longer hidden
  behind the search dialog.

## 2.4.0

- "Am I getting better?" in the error report (Database > Tools > Error report): the newer half of your games is compared
  with the older half in results, accuracy, errors in each phase and recurring mistakes. A difference counts only when it
  is larger than chance explains; otherwise the line says "no clear change". A click on a line shows the games behind it.
- The commentary names what a line really wins: a knight for a pawn is "a piece for a pawn" and no longer "two pawns". It
  speaks of compensation only when there is something to compensate with, so no more for a bare king, in drawn endings or
  when the material comes back at once.
- The printout of the repertoire contains your notes and every opening. Printed moves use the piece letters of your
  language.
- "Find puzzles" says how many games were too short to search. A training question at the start position is shown in the
  notation. A game against the engine can no longer start from a finished position.
- The first page and Endgame practice say what the small download lacks and how to get it. "Language and engine settings"
  on the first page opens at the language.
- The search field over the game list understands terms such as `white:carlsen eco:B90-B99 year:2015-2020 elo:>2600
  result:1-0`. The "?" in the field lists all of them with examples you can click. A term that cannot be read is named in
  a message. The labels over the list say which colour a player has.
- Corrections in the database and its tools. The start page says when the titled players' file is missing instead of
  showing a number of games. The clip database is listed right after a start. A list saved with "Save as..." appears under
  "Your databases". The Escape that closes a menu no longer leaves the game list.
- Restoring a backup brings back its open games too. Engines with the same name get a number, so tables and PGN files tell
  them apart.
- rsengine is stronger: 16 pruning and reduction values were tuned in 40,000 games played by the engine against itself,
  and the new values gave +10 Elo (error margin 5) in 12,000 other fast games. Late moves may now be reduced down to the
  capture search, which gave +9 Elo (error margin 5) in another 12,000. The two were measured separately. The playing
  levels and the commentary keep the search they were measured with.
- rsengine searches about 10% more positions per second with the same result: it remembers evaluations within a search,
  checks captures for lost material only when their turn comes, and keeps the net's weights in large memory pages on
  Linux.

## 2.3.0

- Play: the Elo levels now fit their numbers. In games against Stockfish's Elo levels the old 800 played like 1480 and the
  old 1600 like 2290, so beginners had no opponent of their strength. The levels are set anew from these games, and there
  is a new level, 600. Whoever used a level will find the same number easier now.
- Many open games: their tabs take two rows, so the names of the players stay readable. Before, eight tabs all showed "…".
- Settings > Your data > "Move the data…" puts everything rsBase keeps into another folder, for example on a USB drive or a
  larger disk. A folder named `rsBase data` next to the program is used before any other, so program and data can travel
  together. When the drive gets another letter, the paths inside the data follow. When it is not connected, rsBase says so.
- "Why not this move?" (Shift+E, the ⋯ menu, or the right mouse button on a move in the engine lines or the opening tree):
  play any legal move on the board and read in words what is wrong or right with it, next to the best move and both
  scores. The game stays as it is unless you add the line as a variation. Until now rsBase explained only moves that were
  in the game.
- Repertoire: "My games against my repertoire" shows where your own games left it, by your move or by a move of the
  opponent you have no answer to, and lets you practise those positions. The scan of a database now also takes the
  amateur games you downloaded, and a line of the Black repertoire opens with Black at the bottom.
- Games could be lost, and no longer are: with Training open, clicking another game tab and then "Analysis" overwrote the
  game of that tab; closing rsBase during training lost the open game; replay training and Chess960 replaced a game with
  unsaved work; leaving a database with Escape did not save it.
- Undo could end the program when it took back the move on the board. The opening tree of a small database sometimes
  stayed at "Building the opening tree…". Opening the same file again after a restart made a second tab of the same game.
- Keyboard: after Tab the shortcuts stopped working and Enter pressed a button that could not be seen. Ctrl+C in the game
  list, Ctrl+Shift+C and Ctrl+L did nothing. The annotation keys (Shift+digit) now work on Turkish and German keyboards.
  Enter starts most dialogs.
- The novelty search never found a novelty in a game of the open database, because it counted the game itself.
- Alt+F3 without a second engine lets you choose one on the spot. "Explain" at the start position, the texts for a quiet
  move and for checkmate, and Home in the notation were wrong or empty and are corrected.
- When a site cannot be reached or refuses, a plain sentence says so. Live analysis showed the raw error text.
- Small windows (1000x660) and large text: columns, tabs and dialogs that were cut off fit now. The black pieces in the
  position setup are easier to see. With large text at least two rows of the notation stay in view while the engine runs.
  The German texts say "Sie" throughout.
- rsengine is stronger. The search window for the next depth is narrow when the position is balanced and wide when it is
  not, and a move that turns out better than expected is confirmed with a shallower search (+11 Elo, error margin 5, in
  12,000 fast games). It also searches about 7 % faster: large memory pages for the hash table on Linux, earlier loading of
  its entries, and quicker tests for checks and exchanges.

## 2.2.0

- Play: the opponent can take its opening moves from the titled players' games, the amateur games you downloaded or the
  open database. It plays each move as often as those players did, until fewer than 10 games are left. So you practise an
  opening against the replies you will meet.
- Repertoire: "Play on from the end of the line", next to each line and after practising one, starts a game against the
  engine there. A game that starts from the position on the board now keeps the moves that led to it.
- Amateur games: games of players who are new to Lichess are left out. They start at 1500 whatever they play like and
  blurred the ranges around the middle. "Keep these games" ends a long download with the games found so far.
- "Diagram after this move" shows a small board in the notation, also inside variations. Before, the diagram appeared only
  in print, PDF and HTML, although the README said otherwise. A click on it goes to the move.
- Three settings could be changed but did nothing, and now work: the notation as text (ChessBase style), the colours of
  assisted analysis for colour blindness, and the board turned to your side when you load one of your games. A test now
  fails when no code reads a setting.
- Page Up and Page Down scroll the notation, and Ctrl+mouse wheel over it changes its text size. The F1 list and the README
  already promised both.
- rsengine is stronger. Late quiet moves are pruned by the depth that is left after their reduction (+23 Elo), and quiet
  moves with check are reduced a little too (+17 Elo). Each was measured alone in 12,000 fast games against the version
  before. Together they gave +27 Elo (error margin 11) in 1,600 games with ten times as much time.
- The downloads from Lichess and Chess.com are now tested against the real sites, not only with sample files. That
  showed two errors, both corrected:
  - "Update from Lichess" for the titled players' games stopped with "error: 400" once a few weeks of tournaments had
    to be looked through, because Lichess lists only the newest ones there. The older ones now come from its calendar.
  - "Get new games" added daily games of Chess.com again each time, because their addresses are longer than rsBase
    expected. Copies that are there already can be removed with Database → Tools → Find and delete duplicate games.

## 2.1.0

- The opening report has a section "Plans": where the pieces and pawns of the position stand 12 moves later, how they
  usually get there (Nb1–d2–f1–g3), in how many games, and how the side scores with the plan and in the other games. A
  click draws the way on the board; "Model game" opens a game in which the plan won. Everything is counted from the games
  of your database, the titled players or the amateur games, without guessing.
- "Merge a backup…" in Settings → Your data joins the repertoires, notes, review dates, own puzzles and training results
  of two computers. Nothing is removed, the later review counts, and merging the same backup again changes nothing.
- Variations in the notation can be folded. A longer variation has an arrow in front of it; folded, it shows its first
  move and how many moves are hidden. The menu of a move folds one variation or all of them, and Settings → Your
  shortcuts can put it on a key. A variation opens by itself when you go to a move in it. The PGN does not change.
- A search of the game list can be saved under a name, up to 20 of them (Search → Save this search…). Picking one fills
  in the fields, so it can be changed before it runs.
- On the Mac, shortcuts are shown with Cmd and Option. Before, rsBase wrote Ctrl and Alt there too, although Cmd worked.
- The menu of a move fits into a low window.
- The Linux packages are built in an Ubuntu 22.04 container, because GitHub removes its Ubuntu 22.04 machines in April
  2027. They run on the same systems as before.

## 2.0.0

- Moves, the repertoire and training results are saved in the background. Before, the window waited for the disk after
  every move. If a save fails, rsBase tries again and keeps the change until it works.
- "Check for updates" in Settings → Your data asks GitHub for the newest version number. rsBase still never checks by itself.
- Every package also comes in a small version without the puzzles and the endgame tables. The tables for 3 to 5 pieces
  can be downloaded in Settings → Engine; each file is checked, and a stopped download goes on where it was.
- Several repertoires with names, up to 20, each with its own White and Black lines and review dates. The name next to
  “Repertoire” opens the list. The repertoire you already have stays as it is and becomes the first one.
- Export PGN writes the whole repertoire. Before, moves after the first 5,000 were left out, and so were lines that do not
  begin in the start position.
- "Scan a database" has a goal: be ready for every move that comes up once in 25 to 1,000 games. It lists what is still
  missing, also after the end of a line, and says how often each move comes up if you play your repertoire. Rare lines of
  your own count in full. Before, they were at the bottom of the list, because few games of the database play them.
- Notes on the positions of the repertoire. They are shown below the board on the Repertoire screen, in the commentary
  when a game reaches the position, and while you practise a line. PGN import and export keep them as comments.
- Review can ask whole lines from start to end, up to ten at a time, those with the most positions that are due first.
  Another move you have prepared is not counted as a mistake. One line can be practised with the button in its row.
- Prepare for an opponent (Database → Tools, the Scan button of the Repertoire screen, or the dossier of a player): what a
  player is likely to play against your colour, where your repertoire has no answer to it, and the positions in which the
  player scores badly or well. Every number opens its games, a line opens on the board, and the whole can be printed.
- The mouse wheel scrolls long dialogs, such as the player dossier and the opening report. Before, it scrolled the list
  behind them, and the dialogs moved only with their scroll bar.
- A long comment scrolls in its dialog. Before, it ran over the buttons.
- Games downloaded from Lichess or Chess.com can stay in your list of databases. "Get new games" there adds only the games
  played since. A game you deleted does not come back, and your notes in the others stay.
- The error report names recurring mistakes, such as pieces that could simply be taken, missed mates, errors in rook
  endings or in moves played too fast. Each one comes from at least five different games, which open with a click, and goes on
  the study list of the week, where the positions are solved again at the top of Training.
- A game is analysed for the error report only once. The next report reuses the result, so the same games give the same
  findings and only new ones take time.
- The opening tree can show what players of your strength play: choose a Lichess rating range, the time controls and the
  number of games, and rsBase picks them out of last month's rated games while the file downloads. The arrow next to
  “Games from” changes the source, and the opening report uses it too.
- Not tried before this release: the download of amateur games was tested with a sample file in the format of Lichess, and
  "Get new games" with sample answers, not with the real servers.

## 1.0.0

- rsengine no longer loses on time when a game comes down to king, bishop and knight against king. It built its table for
  this ending on its own clock, which took more than a second. The table is now built while the engine plays.
- On macOS, an engine, net or table that comes with rsBase and was picked in the settings is still found after the app
  was moved to another folder.
- The README has new steps for the first start on Windows with Smart App Control and on macOS, and the right library names
  for Ubuntu 24.04. On Linux, `add-to-menu.sh` names libraries that are missing.
- The packages contain the license texts of the MinGW-w64 runtime, the Rust standard library and egui's fonts.

## 1.0.0-rc.3

**Analysis**

- Two or more engine lines reach the same depth in about half the time (45–50% of the nodes on ten test positions, 3 and
  5 lines). Each further line now starts from its result at the previous depth. Play with one line, the commentary and
  the playing levels are unchanged.
- A search that is stopped halfway keeps all its lines. Before, the lines not yet reached disappeared.
- A position with a single legal move gets an evaluation in game analysis.
- Settings → Engine has a depth limit for the live analysis, so the engine can rest when it is deep enough. The default
  is no limit.
- The game menu can copy the engine lines as text: one line each, with the evaluation and the moves.
- With the Syzygy tables, every line you ask for is shown in endings of up to five pieces, best result first. Before,
  moves that gave the result away were missing, and a drawn ending could show +3. A draw is now 0.00, and a win or a
  loss from the tables is `+TB` or `−TB`.

**Your games are safer**

- Ctrl+R could write a game over a different one in the database: after switching between tabs, after a paste, and after
  opening another database. A game now keeps its own place, or none.
- A new game, a paste, a dropped file and the position editor no longer replace unsaved moves. The game on the board
  moves to a tab of its own, and that tab survives a crash.
- A game with moves that cannot be read says so. It is not written over the complete game in the database.
- A saved game no longer counts as unsaved, and "Save as PGN" keeps the old file when the disk is full.
- rsBase says when it cannot save its settings or training data. One damaged value in `settings.json` costs only that
  setting, and the old file is kept.

**Starting**

- `rsbase game.pgn`, and "Open with" on Windows and Linux, open the file in the window that is already open, if there is
  one. Two open windows could undo each other's changes to the repertoire, the puzzles and the tabs, so rsBase now opens
  only once.
- The Windows program no longer needs the Visual C++ runtime.
- If the window cannot be opened because of the graphics driver, rsBase shows a message on Windows and macOS.
- `rsengine-*.exe` shows its version under Properties, Details.
- The macOS app has an icon, and its disk image has a link to Applications. On Linux, `add-to-menu.sh` puts rsBase into
  the program menu.
- Every macOS package is started once on GitHub's Macs before it is published: the window has to open with the engine
  running. Nobody has used it by hand on a Mac yet.

**Reading games**

- `+-`, `=`, `N`, `ep` and similar words between the moves no longer end a game.
- A `]` inside a tag (`[Event "Open [rapid]"]`) no longer makes a game load without its moves, a `{` in a `;` comment no
  longer joins two games, and lines that start with `%` are skipped.
- PGN files in Latin-1 keep their accented letters when they are opened, dropped on the window or imported into the
  repertoire.
- An impossible en passant square in a FEN is ignored. It could let a pawn capture a king.
- Games downloaded from Lichess come with their clock times.

**Appearance**

- The theme can follow the system. The app changes between dark and light while it runs.

**Playing strength**

- rsengine no longer remembers a best move for positions where every move fell short, because that move was a guess.
  In 1,076 games at 1 second + 0.01 the new version scored +44.8 ± 16.8 Elo against the old one.
- The search spends less time on the first move of a position that it expects to fall short. This added +10.4 ± 7.2 Elo
  in 5,496 games at the same time control.
- Both changes together scored +41.0 ± 24.2 Elo in 400 games at 10 seconds + 0.1.
- The commentary and the levels below full strength search as before.

**rsengine (UCI)**

- `go infinite` answers only after `stop`, and `go mate N` ends when it has found the mate.
- `go searchmoves ...` reads the arguments that follow the moves, and is followed in tablebase positions too.
- Option names are not case-sensitive, and an unknown option is reported.
- An illegal move in `position ... moves` ends the list with a message. The moves after it used to be played.

## 1.0.0-rc.2

- Settings → Appearance has a switch for each mark on the board: the last move, the squares a picked-up piece can go
  to, and the red glow under a king in check. All three are on by default. With the target squares off, the colours of
  the assisted analysis are hidden too. A saved diagram follows the last-move switch.

## 1.0.0-rc.1

The first public version, a release candidate. [The feature list](app/README.md#features) says what it does.

**In short**

- Analysis with rsengine or any UCI engine, a second engine, Deep Analysis, and an explanation of every move in words
- Game report with accuracy, key moments, complexity and the first new move
- PGN databases of any size, ChessBase databases (`.cbh`, `.2cbh`, `.cbv`, `.cbz`) and ChessBase books (`.ctg`)
- 286,060 tournament games between titled players, which can be updated from Lichess
- Opening tree, opening report, repertoire with spaced repetition
- About four million puzzles, endgame practice with the Syzygy tables, puzzles from your own games
- Games against rsengine, engine matches and tournaments, Chess960, official tournament broadcasts
- Ten languages, a dark and a light theme, names for screen readers

**Known limits**

- The builds are not code-signed yet ([CODE_SIGNING_POLICY.md](CODE_SIGNING_POLICY.md)).
- The macOS builds are made by GitHub Actions. Nobody has run them on a Mac so far.
- The DGT board support was written from the protocol and has not been tried on a real board.
- The playing levels below full strength are a rough scale and have not been measured against rated players.
- No native speaker has read the Hindi, Indonesian and Filipino texts.

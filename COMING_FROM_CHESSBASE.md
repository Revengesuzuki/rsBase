<p align="center"><a href="README.md">rsBase</a> &nbsp;/&nbsp; Coming from ChessBase</p>

# Coming from ChessBase

This page says what you can bring with you, what stays behind and what works differently.

## Your databases

rsBase opens ChessBase databases directly. In **Database → Import PGN, ChessBase or Scid**, choose one of:

| File | What it is |
|---|---|
| `.cbh` | the classic database. Keep its other files (`.cbg`, `.cba`, `.cbp`, `.cbt` and the rest) in the same folder |
| `.2cbh` | the format ChessBase 17 and later write, with `.2cbg`, `.2cba` and `.2lid` beside it |
| `.cbv` | the one-file archive of either |
| `.cbz` | the same archive protected by a password, which rsBase asks for |

You can also drop the file on the window, or pick "Bring my ChessBase or Scid databases" on the first-run page.

rsBase only reads these files. It writes the games to a new PGN file in its own data folder (`imported`) and opens that.
Your ChessBase database is the same afterwards, byte for byte, and ChessBase can go on using it.

When the import ends, a dialog shows the count of everything that came across and of everything that did not. The
same report is added to a text file beside the PGN (`<name>.import.txt`). For everything that was lost it names the
first twenty games by their ChessBase game number, so you can look at them there.

### Importing the same database again

You can keep working in ChessBase and import the database again whenever you like. rsBase finds the PGN of the
earlier import and adds only the games that are new since then. The dialog says how many were added and how many
were already there.

- What you changed in the PGN inside rsBase stays. rsBase compares with what ChessBase held at the last import, not
  with the PGN.
- Correcting a player's name in ChessBase, or packing the database so that the games are renumbered, does not bring
  the games a second time. Both at once does.
- A game whose moves or notes you changed in ChessBase comes in as a new game. The copy from the earlier import stays
  beside it; delete the one you do not want.
- A game you deleted in ChessBase stays in rsBase.
- A second import is quick. rsBase reads the stored bytes of every game and skips the ones that are as they were, without
  working out their moves: 11 seconds for ten million unchanged games, where the first import took 13 minutes. After
  you packed the database, one update takes as long as the first import, and the ones after it are quick again.

**Comes across:** players, tournament, site, date, round, result, ratings, ECO, annotator, source, teams, time control;
the moves with all variations; comments before and after a move, in every language they were written in; move and
position symbols; coloured arrows and squares; critical positions of the opening, middlegame and endgame; engine evaluations; time spent on a move; medals; training questions;
set-up positions and Chess960 games; web links (as a comment); the players and event of a game quoted in a comment.

Null moves (a move passed to show a threat) are written to the PGN as `--`, and the board in rsBase plays them.

**Does not come across**, because PGN or rsBase has no place for it:

- sound, pictures, video and the database texts (the pages that are not games)
- pawn-structure and piece-path marks, variation colours
- the moves of a game quoted inside a comment (its players and event are kept)
- the text of training questions in classic `.cbh` databases. The question keeps its points and time; in `.2cbh`
  databases the text comes across too, but not the help texts and the feedback, whose order in the file is not known.
  The import report counts them
- a training question whose answer is the first move of a variation. rsBase asks a question after a move and expects
  the next move of the game, and a variation's first move is not that
- games marked as deleted (they are counted, not imported)

**Cannot be read yet:**

- the old `.cbf` format. ChessBase converts it to `.cbh` ("Convert to new format")
- games stored with the pieces numbered from h8, and losing-chess games. Such a game is imported with its header and
  without moves, and the dialog says how many there were. None turned up in the databases rsBase was tested on

**Password-protected archives (`.cbz`):** rsBase asks for the password and then reads the archive like a `.cbv`.
The password is used for this one import and is not stored. A wrong password is noticed at once and asked for again.
Checked against a real protected archive with a known password; passwords with letters outside Western European
alphabets have not been tried.

**Opening books (`.ctg`):** Analysis ⋯ → Opening book… → Open… reads a ChessBase book. rsBase follows every line of
the book from the starting position and holds the result as a Polyglot book, which "Save" writes as a `.bin` file
for the viewer and for the engine. The `.ctg` file is only read, and the `.cto` and `.ctb` files beside it are not
needed. A move's weight is its number of games. Where the book has green moves only those are played, and red moves
and moves marked "?" or "??" stay in the book with weight 0. Not carried over: the results and ratings behind each
move (the Polyglot format has no place for them), and lines that do not start from the normal starting position.
The reader was written from the published description of the format and checked against one small book and books
it wrote itself; it has not been run on a large book from ChessBase yet.

Names and comments in older databases are in a Windows code page that the file does not name. rsBase finds it from the
player names: Western European, Central European, Cyrillic or Turkish.

rsBase does not write ChessBase formats. To take games back, save them as PGN, which ChessBase opens.

### How well this is tested

The importer was run on a 1,025-game World Championship database with 16,784 variations and 18,393 comments, stored
once as `.cbh` and once as `.2cbh`. Both gave the same moves, variations, comments, symbols, arrows, evaluations and
move times, and every game replayed as legal chess. It was also run on a 6,117-game weekly `.cbv`, which took under a
second.

Ten million games, measured on 16 December 2026 on two cores of a 2.3 GHz Xeon with 7 GB of memory:

| | `.cbh` | `.2cbh` |
|---|---|---|
| Import | 13 min 25 s | 12 min 29 s |
| Memory used by the import | 71 MB | 132 MB |
| PGN file written | 8.1 GB | 8.2 GB |
| Games lost or damaged | 0 | 0 |

The database was made for the test: 286,060 over-the-board games repeated 35 times under different player names,
written in ChessBase's formats by a program of ours (`engine/tests/bench_cbimport.cpp`), with no comments or
variations. Every move, date and result of the PGN was compared with what was written. A database of that size that
ChessBase itself wrote has not been tried.

Opening that PGN in rsBase took 42 seconds for the game list and another minute for the opening tree, and rsBase
then used 3.7 GB of memory. A player search took a quarter of a second, sorting all ten million games by date 13
seconds. A database of this size needs a computer with 8 GB of memory.

If a database of yours loses games or shows wrong text, that is a bug. Please report it with the numbers from the
import dialog.

## Saving, and what happens if something goes wrong

As in ChessBase, there is no button for saving a database. Every change (deleted games, removed duplicates, corrected
names, medals, a replaced game, the notes of a batch analysis) counts at once. rsBase notes it in a small journal the
moment you make it, and writes the database file when you leave the database: on the way back to the list of databases,
before another one opens and when you close the window. Until then Ctrl+Z brings deleted games back.

- **The file cannot be left half written.** rsBase writes the new file beside the old one, has the system put it on
  the disk, and then swaps the two in one step. After a crash or a power cut the database is the old file or the new
  one.
- **A copy from before is kept.** Before the first change of a session the file goes into the folder `rsBase backups`
  beside the database, under a name with the date and time. The last five are kept (two for large files and for the
  titled players' games). **Tools → Backups of this database…** lists them and puts one back; the file you had at that
  moment becomes a backup too. Settings → Engine turns backups off.
- **A crash loses nothing you did.** The next time the database is opened, rsBase reads the journal and the changes
  are there.

rsBase asks only when the file cannot be written, for example because its folder is read-only.

If another program writes to the file while rsBase has it open, rsBase refuses to save over it and says so.

Lists that only exist in memory (downloads, pasted games) are gone when you close them, unless you save them with
**Save as…**.

## PGN files that ChessBase wrote

A PGN file saved by ChessBase carries some of its notes as commands in the comments. rsBase reads these:

| In the PGN | What rsBase does with it |
|---|---|
| `[%csl ...]`, `[%cal ...]` | coloured squares and arrows |
| `[%eval ...]`, `[%clk ...]` | the evaluation and the clock of a move |
| `[%emt ...]` | the time spent on a move. The notation shows it with a plus sign (+1:30), and the time chart, the game report and the mistake report use it |
| `[%evp ...]` | the evaluation profile of the game: every main-line move gets its evaluation |
| `[%mdl ...]` | medals. They show in the game list and the medal filter finds them |
| `[%tqu ...]` | a training question. The two help texts become its hints, and every answer keeps its points and its feedback. Moves that cannot be played in the position are left out |

Everything else in `[%...]` form is not shown and stays in the file when you save the game.

Evaluations that stand for a mate in `[%evp]` are left out, because ChessBase does not publish how it writes them.
The layout of `[%tqu]` is not published either. rsBase reads the one found in games on ChessBase's own site, with or
without a language code in front, and
leaves a question it cannot read in the file as it is.

## Keys

The keys follow ChessBase wherever rsBase has the same function: Ctrl+N, Ctrl+S, Ctrl+R, Ctrl+F to flip the board, Ctrl+A for
a comment, Alt+F2 for the engine, F10 for the next game, Ctrl+Y to delete a variation. **F1** shows the full list, and
Settings → Your shortcuts gives 44 actions a key of your own.

One key is different on purpose: **Space** steps to the next move.

## What rsBase does not have

rsBase works on the computer it runs on. It has no account, no cloud databases or sync, no cloud engines, no Let's
Check, no online database, no Playchess, no mobile app, no 3D board and no correspondence-chess administration.

It does not come with the Mega Database. It ships about 286,000 over-the-board games between titled players from 2020
on, the Lichess puzzle set and the Syzygy 3-4-5 tablebases.

Those games can be brought up to date whenever you like: Database → Titled players' games → "Update from Lichess".
rsBase then downloads the tournament games Lichess has published since (the monthly file once a month is over, and
single tournaments for the weeks after it, which takes about ten minutes in the background), keeps the over-the-board games between two titled players and adds the
ones the database does not have. It connects to database.lichess.org and lichess.org for this, only when you press
the button. There is no subscription and no weekly file to fetch by hand.

## What you get instead

rsBase is free and open source, runs on Windows, macOS and Linux, and needs no internet once it is installed. Its
engine explains positions and moves in sentences that are checked against the board, in ten languages.

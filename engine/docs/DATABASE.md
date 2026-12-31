<p align="center"><a href="../README.md">rsengine</a> &nbsp;/&nbsp; Database core</p>

# Database core

The part of rsengine that reads databases. The app starts a second rsengine process and sends it `rsdb`.

## Commands (rsdb)

When the `rsdb` command arrives in the UCI loop, the process stops being an engine and does database work over a
line-based protocol. It is described in full at the top of `src/db/rsdb.cpp`; the tests are in `tests/test_rsdb.cpp`.
Files can be of any size, and Latin-1 files are converted to UTF-8.

```
rsdb
1 open databases%2FrsBase_Titled_2020-02_2026-11.pgn
1  end  ok  286060
```

| Command | What it does |
|---|---|
| `open`, `opentext`, `dump` | Opens a PGN file, or a list in memory for downloaded and pasted games; writes the list out again. `open <path> look` is for a second process that only searches: it leaves the change journal and unfinished saves alone |
| `filter` | Every search of the app's search mask, see below |
| `tree` | The moves played in a position, with results, average rating and games. Transpositions count |
| `theory` | Where a game leaves the games of the database, and what was played there instead. The game's own copy is not counted |
| `players`, `events`, `openings`, `endings` | The player, tournament, opening and endgame indexes over the filtered list |
| `settag` | One tag of the picked games gets a new text |
| `ecofill` | An ECO tag for every game that has none, from a table of openings the caller sends |
| `mkbook` | A Polyglot opening book of the first moves of the games in the list |
| `report` | A player's dossier: openings per colour, rating and performance by year, tournaments |
| `style` | How a player's games go next to the whole database: decisive games, short draws, sacrifices made and faced, king attacks, opposite castling, early queen trades, endgames and their score, game lengths, a risk index (50 = the database) |
| `openrep` | The opening report for a position: moves with results and years, the line after each, games per year, first endgames, the players who chose it, sample games, the plans (where each piece goes within 12 moves), the score by rating band |
| `similar` | For every game, the main-line position closest to a pawn structure, best first |
| `names`, `rename`, `renameall` | Groups of names that are one player written in different ways, and the correction. `src/db/names.cpp`, `tests/test_names.cpp` |
| `repscan` | Follows every game through a repertoire and lists the moves it has no answer to, most games first, or with a goal those met at least once in N games |
| `repbuild` | Makes a repertoire from the opening tree: one move for every position that comes up at least once in N games, chosen by how often it was played, its score or how little there is to learn after it, and checked by the engine. `src/db/repbuild.cpp`, `tests/test_repbuild.cpp` |
| `prep` | Preparation for one opponent: the lines to expect against a colour, where the repertoire has no answer, and the positions where the player scores badly or well. Each number is the count of games that reach a position |
| `medals` | The game's classification, kept as a `[Medals "tactics endgame"]` tag |
| `delete`, `undelete`, `save`, `backups`, `restore`, `recover` | Changes and how they reach the file, see [Saving](#saving) |

### What filter understands

| Part | Example | Finds |
|---|---|---|
| Position | `pos=<FEN>` | games that reach it, by any move order |
| Material and pawns | | piece counts as numbers or ranges, pawns that must or must not be on a square, the exact structure, colours reversed, "holds for n plies" |
| Pieces | `pcs=` | pieces on given squares, and squares that must be empty |
| Theme | `theme=kingside`, `minority`, `space`, `oppcastle` | kingside attack, minority attack, space advantage, kings on opposite wings; `tside=w` or `b` for one side |
| Comment | `text=` | words in the comments |
| Symbols | `nag=` | moves and positions marked !!, ??, ± and so on |
| Critical positions | `crit=opening`, `middlegame`, `endgame` | moves marked as a critical position, `[%crit opening]` in the PGN |
| Manoeuvre | `man=` | a piece's route, such as Nd2-f1-g3. Castling moves the king and the rook: Ke1-g1, Rh1-f1-e1 |
| Position query | `cql=` | a description in a part of CQL, see [Position queries](QUERY.md) |
| Sacrifice | `sac=` | material given up, in pawns, by a side that did not lose. A rule of thumb, no engine |
| Beauty | `beauty=1` to `3` | games won with sacrifices: their size, a mate on the board, a short game, a stronger opponent |
| Medal | `medal=` | games with a medal |

Two names count as one player when they have the same words with other case, accents, punctuation or order, when
initials or fewer given names fit exactly one fuller spelling, or when a surname of six letters or more has one letter
wrong and the rarer spelling has at most a quarter of the games.

### Letters

A file that is not UTF-8 is in one of the Windows code pages 1252, 1250, 1251 or 1254, and nothing in it says which.
`src/db/charset.cpp` decides by its words: for each it asks which of 19 languages write a word with these letters, and
takes the code page that explains most of them. One name such as "Yılmaz" or "Petrović" is enough where its letters tell.
Every line that is valid UTF-8 stays as it is. A file in another code page, such as Greek or KOI8-R, is read as one of
the four. `tests/test_charset.cpp`

### Move text
Figurines are read as piece letters in every game. German letters (D T L S) are read when the game has no letter that
only English uses and reads from start to end in German, variations included. Signs and words between the moves (`+-`,
`N`, `e.p.`) are skipped. The app follows the same rules. A move with other letters ends the readable part of the game.

### Saving

`save` writes the new file beside the old one, flushes it to the disk and renames
it into place; with `backup <n>` the old file is kept under a dated name in `rsBase backups` and the newest n stay
(`backups` lists them, `restore` puts one back). Appends to a PGN leave a note with the old length while they run,
and the next open cuts off what an unfinished one left. Changes that are not saved yet go to a journal in the cache
folder, which `recover apply` replays after a crash (`src/db/safefile.cpp` and "change journal" in `rsdb.cpp`).
A save copies the stretches of the file between the changed games in blocks of 8 MB (`GameCopier`) and moves the game
list on to the new offsets, so the new file is not read again. Only when a pasted game's text is not plainly one game
does the list come from reading the file. Ten million games (8.1 GB): 10 s, 53 s before.

The games are read from the file by the places found when it was opened. Every command that reads or changes games
therefore compares the size and time of the file first and fails when another program has written to it. The app then
opens the file again. `rescue <path>` writes the games changed in memory to a new file before that.

### Opening tree

Databases up to 50,000 games get an
80-ply (40-move) opening tree, up to 300,000 games 40 plies, larger ones 20. The tree is kept as flat sorted tables
(about 12 bytes per position + 20 per move); 1,000,000 games peak at about 700 MB while it is built.

### Puzzles and tablebases

The same process serves Training: `pzimport` turns the Lichess puzzle file (`lichess_db_puzzle.csv`, or the `.csv.zst`
when libzstd can be loaded; never through a shell) into a `.rspz` file of fixed 104-byte records, keeping an even sample
(reservoir sampling) of the puzzles that are popular, often played and settled in rating, after checking every move with
the move generator; `pzopen`, `pzinfo` and `pzpick` load it and hand out puzzles by rating window, theme and opening in a
fixed shuffled order per seed, continuing from a cursor (`src/db/puzzles.cpp`, test `tests/test_puzzles.cpp`). The file
starts with `RSPZ2` and holds the opening names of the Lichess file (families and their variations); a record names its
opening and the Lichess game it was taken from. Files that start with `RSPZ1` (96-byte records, no openings) are still
read. `tbinit` and
`tbprobe` answer endgame practice from the Syzygy tables: the result for the side to move, the best move by DTZ (quickest
win, longest defence) and every move that keeps the result.

### Speed

After a file is opened, the opening tree is built in the background together with a **move cache** (the main
line of every game as 16-bit moves, up to 256 M moves / 512 MB); position, material and pawn-structure searches and
the duplicate check then replay games from memory, and a position search stops early in games that can no longer
reach the position (a pawn left its home square, a piece count fell below the position's). On 1,000,000 games
(2 cores): position search 41 s → 0.4 s, material 20 s → 1.6 s, duplicates 12 s → 0.9 s. SAN moves are read by a
fast decoder (`PGN::san_to_move`, ~4× faster) that falls back to the plain one (`san_to_move_reference`) for
castling and unusual notation; `tests/test_san.cpp` checks that both always agree.

Speed test on a big file: `tools/make_bigdb.cpp` writes a synthetic database (openings from a real PGN, then random
moves), `tests/bench_rsdb.cpp` times every command and checks that searches from the file and from the cache agree.

### The titled players' games

`tools/make_gmdb.cpp` builds the shipped database of titled players' games from Lichess broadcast files (see
`databases/README.md`). Its filter lives in `src/db/titled.cpp`, and the core uses the same code to bring the database
up to date: `tdstate <database>` tells up to which month it goes, and `tdupdate <database> <list> <today>` adds the
games of downloaded PGN files that pass the filter and are not in it yet. A game counts as present when the players,
the date and the moves agree; the moves are compared as SAN words, so comments or variations a user added do not
hide a game. The database is only appended to, under the same note as every append, and `<database>.rsupdate`
records the months and tournaments that are in. `tests/test_titled.cpp` covers the filter and the update;
`test_titled <database>` reads a real database twice and reports how many games the second pass would add (none
for the shipped file, 286,060 games in 1 s to learn and 18 s to filter on two cores).

## Import from ChessBase and Scid (cbimport)

`src/db/cbimport.cpp` turns a ChessBase database into a PGN file: the classic `.cbh` family, the `.2cbh` family that
ChessBase 17 and later write, the `.cbv` archive of either, and the password-protected `.cbz`, which is the same
archive enciphered with DES (`src/db/des.cpp`, written from the standard; the key rules are in `des.hpp`). In rsdb
mode the command is `cbimport <database> <new.pgn> [auto|1252|1250|1251|1254] [update|new] [password]`; it reports progress, then one row per counter (games,
variations, comments, ...), one row for each kind of annotation that PGN has no place for, and one row with the
numbers of the first games each loss happened in, as the source counts them. The source files are only read, and every move is
replayed on a position, so a damaged record shows up as an illegal move instead of as nonsense in the PGN. What is
and is not carried over is listed in `COMING_FROM_CHESSBASE.md`.

Without `update` the output must not exist yet. With it, the output is the PGN of an earlier import of the same
database, and only the games that import did not write are added. For that, every import leaves
`<new.pgn>.cbsync` beside the PGN: the path of the database, then three 64-bit hashes for every game written: one over
the game's whole text, one over its number in the source and its movetext, and one over its number and the bytes
stored for its moves and notes. A game is left out when any of them is known. The third is looked up first and needs no
decoding. The other two cover a corrected player name (the text changes, the number does not) and a packed database
(the reverse); a game found that way gets a new line in the list, so the next update finds it by its bytes.
The new games are joined to the PGN only after the whole database was read.

`tests/test_cbimport.cpp` builds small databases byte by byte, checks the PGN, and imports 1,800 damaged copies.
`test_cbimport <folder>` imports every ChessBase database under a folder and prints its report: the quickest way to try
the importer on your own files.

### Scid

The same command reads the databases of Scid: `.si4` with `.sg4` and `.sn4`, `.si5` with `.sg5` and `.sn5`, and the
older `.si3`. `src/db/scidimport.cpp` is written from the description of the layouts in the source code of Scid. Scid
stores a move as the number of a man in the list of its side and the way he goes, so the reader keeps both lists the
way Scid does, promotions and captures included. Colored squares and arrows (`[%draw]`, `[%mark]`, `[%arrow]`) become
the `[%csl]` and `[%cal]` that rsBase and other programs read. Of the flags, those with a counterpart become medals (a
tactic, an endgame), and all of them are kept in a `ScidFlags` tag. Names in one byte for a letter are converted like
those of ChessBase, `<new.pgn>.cbsync` works the same way, and a game marked as deleted stays out.

`tests/test_scidimport.cpp` holds two small databases written by Scid 5.2 and imports 3,000 damaged copies of them. On
25 December 2026 databases that Scid 5.2 had made from PGN were read back and compared: 6,300 random games with
variations, symbols and comments, and the 286,060 games of the titled players' database. No move was different. The big
one took 27 s on two cores of a 2.3 GHz Xeon.

`tests/bench_cbimport.cpp` measures the import at any size. `make` writes a ChessBase database from the games of a
PGN file, repeated under changed names until the count is reached; `run` imports it and prints the time and the most
memory held; `check` reads the PGN back and compares every move, date and result with what was written.
`bench_cbimport.bat` runs all three for ten million games in both formats. On two cores of a 2.3 GHz Xeon
(16 December 2026): `.cbh` 805 s and 71 MB, `.2cbh` 749 s and 132 MB; an update of the unchanged `.cbh` 761 s and 284 MB.
On 17 December, with the third hash, that update took 11 s and 300 MB; three million games of `.2cbh` took 2.8 s.

### Packed PGN files

`cbimport` also takes PGN files as they are downloaded: `.gz`, `.bz2`, `.zst`, and every PGN file in a `.zip`. If a `.zip`
has none but holds a ChessBase or Scid database, that one is imported. `src/db/unpack.cpp` unpacks deflate, bzip2 and
Zstandard as a stream, without a library, and compares the checksums; `src/db/pgnpack.cpp` cuts the text into games. The
games are written as they stand in the file. With `update`, only the games that differ from all earlier ones are added.

`tests/test_pgnpack.cpp` holds files packed by the usual programs and damages 4,000 copies of them.
`test_pgnpack <packed> <plain>` compares one file with its original. The three decoders were tried on 1,700 files of random
data that gzip, bzip2 and zstd had packed at all levels, and gave back every one. On one core of a 2.3 GHz Xeon 30 MB of
games take 0.3 s from `.gz` or `.zst` and 1.4 s from `.bz2`.

### Lists of positions

`.epd` and `.fen` files hold one position on each line. `src/db/epdimport.cpp` makes a game of each: `bm` gives the first
move and variations with `!`, `am` variations with `?`, `pv` the moves behind, `ce` and `dm` an evaluation, `c0` to `c9` a
comment, `id` the name in the place of White, and the number of the line becomes the round. Other fields and lines
without a legal position are counted in the report. With `update`, only positions that are not there yet are added.
`tests/test_epd.cpp` reads 20,000 damaged lines and checks that each game written starts from a legal position.

## Puzzles from your own games (pzmine)

`rsengine pzmine games.pgn puzzles.csv 100000` searches every position after move 6 with that many nodes. Where one move
wins and the best of the others does not, the position becomes a puzzle. The CSV has the columns of the Lichess puzzle
database; the app reads it with Training → "From a file…". Ratings are a guess. One thread, so a big file takes hours.
In the app: Database → Tools → "Find puzzles in these games…" (the `pzmine` command of the database core, see `rsdb.cpp`).

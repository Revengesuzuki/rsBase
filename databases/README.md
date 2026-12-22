<p align="center"><a href="../README.md">rsBase</a> &nbsp;/&nbsp; Databases</p>

# Databases that ship with rsBase

## rsBase_Titled_2020-02_2026-11.pgn

286,060 over-the-board tournament games from the Lichess broadcast files of February 2020 to November 2026 in which
**both players hold a FIDE title**: GM, IM, FM, CM, WGM, WIM, WFM or WCM (the title in the broadcast data). This is the "Titled players"
database in the app and the source of the opening tree when no other database is open. Titles in the file:
GM 194,822, IM 144,983, FM 126,384, CM 34,443, WFM 24,463, WIM 20,156, WGM 16,091, WCM 10,778 (one count per
player per game). SHA-256 `4575aae96d4934f3cfee5b6d12f36ba39bccb34ddbc9650016d22fcb9724893b`.

- **Source:** the Lichess broadcast database, <https://database.lichess.org/#broadcasts>
  (`lichess_db_broadcast_2020-02.pgn.zst` to `lichess_db_broadcast_2026-11.pgn.zst`, 82 months, 1,334,928 games
  read; built on 13 December 2026).
- **License:** the broadcast games are released by Lichess under the
  [Creative Commons Attribution-ShareAlike 4.0](https://creativecommons.org/licenses/by-sa/4.0/) license.
  This file is an adapted version and is shared under the same license (CC BY-SA 4.0).
- **Changes made:** only standard games from the normal start position with a result and at least 10 moves; both
  players with an over-the-board FIDE title (the Lichess-only LM and BOT do not count); engine / computer events
  removed; duplicate games (same players, date and moves) removed; the moves written again from the board, so
  engine evaluations, clock times, automatic annotations, comments and variations are gone; headers reduced to
  Event, Site, Date, Round, players, result, ratings, titles, ECO, opening and time control; Event is the tournament
  name from the broadcast (`BroadcastName`); dates written as YYYY.MM.DD (day-first dates turned round; a missing
  or broken date is taken from UTCDate, or else the month of the source file, as YYYY.MM.??); header text that the
  source had encoded twice or three times is repaired.
- **Left out:** 1,018,481 games without two titled players, 7,459 without a result, 6,676 variants or set-up
  positions, 6,376 under 10 moves, 1,022 duplicates, 95 unreadable, 6 from engine events, 8,753 played online
  (removed on 14 December 2026 by running the tool again on the file).
- **How it was made:** `engine/tools/make_gmdb.cpp` (C++), oldest month first:
  `make_gmdb --titled rsBase_Titled_2020-02_2026-11.pgn lichess_db_broadcast_2020-02.pgn.zst ... lichess_db_broadcast_2026-11.pgn.zst`
  To add newer months, run it again with the new month files at the end, or use the update in the app (below).
- **Names:** the players' names, titles and ratings are as the public broadcasts gave them. To have a name corrected or
  taken out of the file that rsBase ships, [open an issue](https://github.com/Revengesuzuki/rsBase/issues).
- **Size:** 259 MB. The repository holds it compressed (`.pgn.zst`, 50 MB); the release packages hold the PGN.
  `engine/tools/fetch_data.sh games` unpacks it.
- **Updating:** Database → Titled players' games → "Update from Lichess" in the app appends the games Lichess has
  published since, with the same filter (`engine/src/db/titled.cpp`). It reads the monthly files after the last
  one that is in (`https://database.lichess.org/broadcast/lichess_db_broadcast_<year>-<month>.pgn.zst`) and, for the
  weeks no monthly file covers yet, the finished official tournaments one by one
  (`https://lichess.org/api/broadcast/<id>.pgn`). Of those it takes the ones where titled players hold at least half
  of the seats (`https://lichess.org/broadcast/<id>/players`); the games of the others come with the monthly file. The file keeps its name. `<file>.rsupdate` beside it records the
  last month, the tournaments taken since, the day of the update and the number of games. After an update, or after
  games were deleted in the app, the SHA-256 above no longer applies, and the added games carry the same license.

## Puzzles.rspz

3,997,749 rated tactics puzzles for Training → Puzzle set, in rsBase's own format (104 bytes per puzzle).
The packages are built from the file Lichess offers on that day, so the number grows a little with each release.
The figures here are for the file of 16 December 2026: SHA-256 `a7a3f58f8a8d4da4c92f378aaf31c071f0105b62901f1b566e16f64d3d84455a`, 416 MB (415,822,831 bytes). The core
holds it in memory while the puzzle set is open (about 480 MB).

- **Source:** the Lichess puzzle database, <https://database.lichess.org/#puzzles> (`lichess_db_puzzle.csv.zst`,
  6,217,718 puzzles, downloaded on 16 December 2026). Released by Lichess under CC0.
- **How it was made:** the engine's own import (`rsengine`, rsdb command `pzimport <csv> Puzzles.rspz 6000000`;
  `engine/tools/fetch_data.sh puzzles`, or `engine\reimport_puzzles.bat` on Windows, does the download, the unpacking and
  the import): every puzzle is checked move by
  move. Every puzzle that passes is kept. Left out: 2,211,345 puzzles with fewer than 200 plays, popularity under
  50 or a rating deviation over 110 (their ratings have not settled, and the puzzle rating in rsBase is Glicko-2,
  which trusts the puzzle's rating), and 8,624 whose line has more than 12 moves, which is what a record holds.
- **Openings:** the file holds the 1,567 opening names of the Lichess file, 155 families and 1,412 variations.
  839,399 puzzles have one; Lichess names the opening only for puzzles that begin before move 20. Every puzzle also
  keeps the id of the Lichess game it was taken from.
- The same input gives the same file, byte for byte, so the SHA-256 above can be checked after an import.
- A set the user imports or downloads in the app goes to the app's data folder and is used instead of this one.

## The three database groups in the app

1. **My analysed games** – every game you analyse with "Analyze game" is saved here automatically (with the
   engine's annotations). The file lives in the app's data folder, not in this folder.
2. **Your databases** – PGN files you added yourself (Open PGN, downloads from Lichess / Chess.com). The app only
   keeps a list of their paths; removing one from the list never deletes the file.
3. **Titled players** – the games file above.

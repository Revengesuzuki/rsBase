<p align="center"><a href="../../README.md">rsBase</a> &nbsp;/&nbsp; Opening book</p>

# Opening book that ships with rsBase

## rsbase_book.bin

A Polyglot opening book (13,313 moves in 10,202 positions, up to move 10) built by rsengine itself from 21,113 games of
September and October 2026 where both players are rated 2000-2880 (the Lichess broadcast database).
A move needs at least 3 games to be included; moves are weighted by how often they were played and how well
they scored.

- **Source:** the Lichess broadcast database, <https://database.lichess.org/#broadcasts>,
  [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). The book is a work derived from those games
  and is shared under the same license.
- **Use:** the app loads it automatically (Settings → Engine → Polyglot opening book, when empty). rsengine
  plays book moves only in games with a clock (play mode at full strength), never during analysis, so the
  engine lines and the game analysis are always real searches.

## Rebuilding it (or a bigger one)

1. Download monthly files `lichess_db_broadcast_YYYY-MM.pgn.zst` from <https://database.lichess.org/#broadcasts>.
2. Let rsengine read them directly (it reads `.pgn.zst` itself) and write the book:

```
rsengine
ingest file C:\path\to\lichess_db_broadcast_2026-10.pgn.zst min_elo 2000 book books\rsbase_book.bin book_ply 20 min_book_games 3
quit
```

`min_elo` keeps games where both players have at least that rating; `book_ply` is the depth in half-moves.

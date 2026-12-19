<p align="center"><a href="README.md">rsBase</a> &nbsp;/&nbsp; Changelog</p>

# Changelog

## Unreleased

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

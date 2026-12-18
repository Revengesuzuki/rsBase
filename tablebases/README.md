<p align="center"><a href="../README.md">rsBase</a> &nbsp;/&nbsp; Tablebases</p>

# Endgame tablebases that ship with rsBase

## syzygy\

The Syzygy tables for every endgame with 3, 4 or 5 pieces: 145 endgames, 290 files (`.rtbw` win/draw/loss,
`.rtbz` distance to zeroing), 983,957,920 bytes in all.

rsBase uses them without any setting: the engine gets them as `SyzygyPath`, and Training → Endgame practice plays
against them. A folder chosen in Settings → Engine takes their place.

- **Source:** the standard 3-4-5 piece set as the Lichess mirror serves it
  (<https://tablebase.lichess.ovh/tables/standard/>, `3-4-5-wdl` and `3-4-5-dtz`).
- **Checking:** `SHA256SUMS` lists all 290 files. The tables are not in the repository; `engine/tools/fetch_data.sh
  tablebases` downloads and checks them, and the release packages contain them.
- **Made by:** Ronald de Man's generator (<https://github.com/syzygy1/tb>). The tables are computed results of
  exhaustive search, not written work.
- **License:** the files carry no license text of their own and are shared freely by many sites, Lichess among
  them. rsBase passes them on unchanged.
- Checked on 13 December 2026 with rsengine: all 145 tables load (`tbinit`: 145, up to 5 pieces); KBN vs K comes
  out as a win in 56, KQ vs K as a win in 15.

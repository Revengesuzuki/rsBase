# rsBase app (Rust, egui)

The rsBase window, written in Rust with egui. The engine and the database core stay C++ (`engine/`); the app talks to
rsengine over UCI and to the rsdb core over its own line protocol.

Build on Windows: `app\build.bat` (puts `rsbase.exe` in the rsBase folder). Other systems: `cargo build --release` in
this folder.

The look was taken from the earlier HTML version: its computed CSS values (colours, sizes, paddings, line heights), the
same Source Sans 3 font (static instances made from the web fonts, so outlines and metrics are identical), the same SVG
pieces, icons and arrows rasterised by resvg, and the browser's baseline rule for text.

Layout: `src/chess` (rules, game tree, PGN), `src/engine.rs` (UCI), `src/rsdb.rs` (database core), `src/board.rs`,
`src/app.rs` (window, analysis screen) and `src/app/` (one file per feature), `src/gfx.rs` + `src/widgets.rs`
(drawing), `src/theme.rs` (design tokens), `src/i18n.rs` + `assets/i18n` (the ten languages), `assets/` (fonts,
sounds, logo, opening data).

Developer checks: `cargo test`; `rsbase --pgn-rewrite file.pgn`; environment `RSBASE_SHOTS=a.png,...` saves
screenshots (step names in the file names: `-press`, `-act_KEY`, `-gm_KEY`, `-uci_e2e4`, `-analysis`, `-live`, ...),
`RSBASE_PGN`, `RSBASE_SIZE=WxH`, `RSBASE_ENGINE_ON=1`.

`python3 packaging/try_update.py <small package> <version>` installs a package, lets it update itself from a server on the
same computer and checks the result, also for a broken download and an update that was interrupted. An older package as the
third argument is installed first and updated to the other.

Texts that do not fit: `RSBASE_OVERFLOW_LOG=1` writes every text that is cut, shortened, outside its box or over another
text or icon to `overflow.log` in the data folder (any other value is the path of the file). One line per problem: language,
scale, window size, screen, kind, missing points, English key, text. `RSBASE_SHOTS=tour:folder` walks through the screens
and dialogs in `src/app/tour.rs`, saves a screenshot of each in the folder and closes the app; a new screen or dialog needs
a stop there. Use an empty data folder for it (`APPDATA` on Windows, `XDG_DATA_HOME` on Linux).

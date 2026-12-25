<p align="center"><a href="README.md">rsBase</a> &nbsp;/&nbsp; Contributing</p>

# Contributing to rsBase

Thanks for looking. rsBase has two parts that talk only over UCI: [`engine/`](engine/README.md) (rsengine, C++20) and
[`app/`](app/README.md) (the desktop app, Rust + egui). You can change one without building the other.

## Ground rules

- **C++ first.** Chess logic, search, evaluation, databases and anything that crunches numbers goes in C++ under
  `engine/`. Rust in `app/` draws the interface and talks to the engine. If something can be written well in C++, it
  is written in C++.
- **English** in code, comments, docs, file names and commit messages.
- **No outside models or data that need crediting** (no Maia nets, no Stockfish-trained nets beyond what `NETS.md`
  already declares, no code copied from AGPL projects such as lichess-puzzler). Ideas are fine; write the code
  yourself.
- **Local only.** No cloud sync, no accounts, no telemetry, no mobile app. Network access only when the user presses
  a button, through the existing download path. The daily look for a new version, which can be switched off, is the only
  exception.
- **Live analysis follows tournament broadcasts only.** Anything that would let rsBase help during an online game in
  progress is refused.

## Engine changes

A change that can affect playing strength needs an SPRT before it is merged:

```
python tools/match.py --a ./rsengine_new --b ./rsengine_old --sprt 0 5 --tc 10+0.1 --concurrency 4 --state runs/x.state
```

Run it in the `engine` folder. Put the result (Elo ± error, games, LLR) in the pull request and in
`engine/tools/sprt_results.md`. A non-functional change
(refactoring, speed-up with the same search) must keep the `bench` node count; write it in the pull request.

Before you open the pull request:

```
cd engine
make
make -f Makefile -f tests/explain-tests.mk explain-tests
```

and the test program for the area you touched (`tests/test_*.cpp`; each one builds against the engine's objects,
and `.github/workflows/ci.yml` has the command). Perft must stay 197281 at depth 4 and 4865609 at depth 5.

New nets follow the acceptance rule in `engine/NETS.md` and get a row there.

## App changes

```
cd app/native
cargo test --release
cargo clippy --release
```

Every text the user sees goes through `t()`, `tv()` or `tn()` with the English text as the key, and needs an entry in
every file in `assets/i18n/`. The test `every_ui_text_is_translated` fails otherwise. Keep layouts flexible: German
and Russian run 30–40% longer than English, and nothing may be cut off.

The look is deliberately quiet: light hairlines, few colours, no big coloured buttons, no green washes. New screens
follow the analysis screen.

## Licence

rsBase is under the GPL, version 3 or later, with the two terms in `NOTICE`. Code that is not compatible with GPL-3.0
cannot be taken in. Code by others keeps its own notices and gets an entry in `THIRD_PARTY_NOTICES.md`. A new source
file of the project starts with the same three lines as the others (copyright, SPDX identifier, "Additional terms: see
NOTICE").

## Translations

Corrections from native speakers are very welcome. Edit the language file in `app/native/assets/i18n/` and keep the
`{placeholders}` exactly as they are. For plural forms the value is a list in the order of the language's CLDR plural
categories (Russian: one, few, many).

## Reporting bugs

Use the issue templates. For a crash, Settings → Your data → Error log has a "Copy issue text" button; the text it
copies has file paths shortened to the file name.

<p align="center">
  <a href="https://rsbase.studio">
    <picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/banner-light.webp"><img width="100%" src="docs/images/art/banner-dark.webp" alt="rsBase: chess analysis on your own computer, with its own engine, games and puzzles. A chess knight with a speech bubble that says ?!."></picture>
  </a>
</p>

<p align="center">
  <a href="https://rsbase.studio"><b>Website</b></a> &nbsp;·&nbsp;
  <a href="https://github.com/Revengesuzuki/rsBase/releases"><b>Download</b></a> &nbsp;·&nbsp;
  <a href="app/README.md"><b>Features</b></a> &nbsp;·&nbsp;
  <a href="engine/README.md"><b>The engine</b></a> &nbsp;·&nbsp;
  <a href="COMING_FROM_CHESSBASE.md"><b>Coming from ChessBase</b></a>
</p>

<p align="center">
  <a href="https://github.com/Revengesuzuki/rsBase/actions/workflows/ci.yml"><img src="https://github.com/Revengesuzuki/rsBase/actions/workflows/ci.yml/badge.svg" alt="Tests"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/licence-GPL--3.0--or--later-5f8a66" alt="Licence: GPL 3.0 or later"></a>
  <img src="https://img.shields.io/badge/Windows%20·%20macOS%20·%20Linux-10150f" alt="Windows, macOS, Linux">
</p>

<br>

rsBase is a free desktop program for studying chess: an analysis board, a database, an opening repertoire and a
training room in one window. It is in the tradition of ChessBase, and it reads ChessBase files. The engine behind it,
**rsengine**, was written for this project and explains its moves in words.

There is no account and no cloud. It works offline, and your games stay on your computer.

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/how-light.webp"><img width="100%" src="docs/images/art/how-dark.webp" alt="Three steps. Open a game, from a ChessBase file too. The engine looks for the better move. You read in words what was wrong."></picture>

<picture>
  <source media="(prefers-color-scheme: light)" srcset="docs/images/analysis-light.webp">
  <img src="docs/images/analysis-dark.webp" width="100%" alt="The analysis screen: Kasparov – Topalov, 1999, after the losing move, with the explanation beside the board">
</picture>

## It tells you why

<img src="docs/images/move-24.webp" width="46%" align="right" alt="The explanation of 24…cxd4">

An evaluation says that a move was bad. rsBase also says what was wrong with it. From Kasparov – Topalov, 1999:

> **24...cxd4** allows 25.Re7+, which checks the king. Stronger was 24...Kb6, which puts pressure on the knight on a5.

The sentences are built from facts on the board: forks, pins, loose pieces, pawn breaks, outposts, known endgames. A
second program with code of its own checks them, over tens of thousands of statements, against the position. They come in
ten languages.

<br clear="right">

## What is in it

| | |
|---|---|
| **Analysis** | Up to five lines from one or two engines, Deep Analysis that grows a tree, a blunder check while you enter moves, any UCI engine |
| **Game report** | Accuracy, the moments that decided the game, a strip that shows where it was hard, the first new move |
| **Databases** | PGN (packed or not), ChessBase and Scid files, tested with ten million games. Search by position, material, pawn structure, manoeuvre or theme, or with a [query](engine/docs/QUERY.md) in a part of CQL |
| **Openings** | Tree and report for any position, from titled players or players of your strength. Builds a repertoire from the games, every move checked by the engine. Several repertoires with spaced repetition, a scan for the moves you have no answer to, preparation for an opponent |
| **Training** | About four million puzzles by level, theme and opening, endgames against perfect defence, puzzles and a weekly study list from your own mistakes |
| **Playing** | Games against rsengine from 600 to full strength, pre-move, engine matches and tournaments, Chess960 |
| **Live** | Official tournament broadcasts with the engine on. Online games in progress are refused |

Included: 286,060 tournament games between titled players, the Lichess puzzle set and the Syzygy tables for three to
five pieces. The [feature list](app/README.md) has the details.

<table>
  <tr>
    <td width="50%"><picture><source media="(prefers-color-scheme: light)" srcset="docs/images/report-light.webp"><img src="docs/images/report-dark.webp" alt="Game report"></picture></td>
    <td width="50%"><picture><source media="(prefers-color-scheme: light)" srcset="docs/images/database-light.webp"><img src="docs/images/database-dark.webp" alt="Databases"></picture></td>
  </tr>
  <tr>
    <td align="center"><sub>Game report</sub></td>
    <td align="center"><sub>Databases</sub></td>
  </tr>
  <tr>
    <td><picture><source media="(prefers-color-scheme: light)" srcset="docs/images/tree-light.webp"><img src="docs/images/tree-dark.webp" alt="Opening tree"></picture></td>
    <td><picture><source media="(prefers-color-scheme: light)" srcset="docs/images/training-light.webp"><img src="docs/images/training-dark.webp" alt="Puzzles"></picture></td>
  </tr>
  <tr>
    <td align="center"><sub>Opening tree</sub></td>
    <td align="center"><sub>Puzzles</sub></td>
  </tr>
</table>

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/divider-light.webp"><img width="100%" src="docs/images/art/divider-dark.webp" alt=""></picture>

## Install

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/install-light.webp"><img align="right" width="110" src="docs/images/art/install-dark.webp" alt=""></picture>

Take the file for your system from the [Releases page](https://github.com/Revengesuzuki/rsBase/releases), unpack it
and start `rsbase`. There is no installer and nothing else to set up.

| System | File | First start |
|---|---|---|
| Windows 10, 11 | [`rsBase-windows-x64.zip`](https://github.com/Revengesuzuki/rsBase/releases/latest/download/rsBase-windows-x64.zip) | "Windows protected your PC" → *More info* → *Run anyway* |
| macOS 11 and later | [`rsBase-macos-arm64.dmg`](https://github.com/Revengesuzuki/rsBase/releases/latest/download/rsBase-macos-arm64.dmg) (Apple Silicon), [`rsBase-macos-x64.dmg`](https://github.com/Revengesuzuki/rsBase/releases/latest/download/rsBase-macos-x64.dmg) (Intel) | see below |
| Linux, 64-bit | [`rsBase-linux-x64.tar.gz`](https://github.com/Revengesuzuki/rsBase/releases/latest/download/rsBase-linux-x64.tar.gz) | start `rsBase/rsbase`; `add-to-menu.sh` puts it into the program menu |

Each file also comes as `-small`, about a tenth of the size: without the puzzles and the endgame tables. You can download
both later from inside rsBase, under *Training* and *Settings → Engine*.

**Updates.** From version 2.11.0 on, rsBase keeps itself up to date. It looks for a new version once a day, downloads the
small package (about 100 MB) in the background and compares it with the checksums of the release. The new version takes
the place of the old one when you close rsBase, never while you work, and the next start shows what is new. Databases,
settings, puzzles, tablebases and open games stay as they are. If a download breaks off, it goes on later. If a file is
damaged or the new version does not open, the old version stays or comes back.

Under *Settings → Your data* you can switch off the installation, and rsBase then asks before it downloads anything (as
versions 2.9 and 2.10 do), or the daily check altogether. All this works on Windows, macOS and Linux as long as rsBase may
write in its own folder. Otherwise it opens the download page: for a copy built from source or in a read-only folder, and
on the Mac when you start it from the disk image or from the Downloads folder instead of Applications. Versions before
2.9.0 have to be replaced by hand once.

The builds are not signed ([code signing policy](CODE_SIGNING_POLICY.md)), so Windows and macOS may ask again for every
version you download with the browser. `SHA256SUMS-app.txt` on the release page lists the hash of every package, `SHA256SUMS-contents.txt` that of every
file in them.

**Windows.** Your browser may hold back the download; in Edge choose *Keep*, then *Show more* and *Keep anyway*. Unpack
the whole folder before you start `rsbase.exe`. Smart App Control in Windows 11 blocks unknown programs without a *Run
anyway* button and has no exception for a single program. If it is on, rsBase starts only after you switch it off under
*Windows Security → App & browser control*. That lowers the protection for all programs, so decide whether you want it.

**macOS 15 and later.** Drag rsBase to Applications and open it there. In the warning choose *Done*, not *Move to Trash*.
Within an hour go to *System Settings → Privacy & Security*, click *Open Anyway* and enter the password of an
administrator. On macOS 11 to 14, Control-click rsBase and choose *Open* twice. If *Open Anyway* is missing, run
`xattr -dr com.apple.quarantine /Applications/rsBase.app` in Terminal.

**Linux.** The build needs Ubuntu 22.04, Debian 12 or a newer system (glibc 2.35). A desktop usually has the libraries it
loads. If rsBase does not start, run `./rsbase` in a terminal to see the reason. On Ubuntu 24.04, Debian 13 and later
this installs everything (on Ubuntu 22.04 and Debian 12 the first package is called `libasound2`):

```bash
sudo apt install libasound2t64 libegl1 libgl1 libxkbcommon-x11-0 libxi6 libxcursor1 libx11-xcb1
```

| | Minimum | Recommended |
|---|---|---|
| Processor | 4 threads with **AVX2** (Intel from 2013, AMD Ryzen) or Apple Silicon | 8 threads |
| Memory | 4 GB | 8 GB; needed for a database of ten million games |
| Disk | 2 GB, plus your own databases | SSD |

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/divider-light.webp"><img width="100%" src="docs/images/art/divider-dark.webp" alt=""></picture>

## Known limits

What rsBase cannot do, and what has not been tried:

- After every release a script opens the packages on Windows, macOS (Apple Silicon and Intel) and Linux and goes through
  all screens. There was no systematic test by hand on Windows or macOS. How the two systems warn about a downloaded file
  is written here after their documentation.
- The builds are not signed, so Windows and macOS warn, and Smart App Control blocks rsBase ([Install](#install)).
- DGT boards, printers, e-book readers, screen readers and the systems' open and save dialogs were not tried with
  rsBase. Only the code up to that point has tests.
- rsengine needs a processor with AVX2, or a 64-bit ARM processor.
- ChessBase and Scid files are only read. The games go into a PGN file, and the import report says what was left out.
  Training questions were checked only with files made for the purpose.
- A PGN file that is neither UTF-8 nor UTF-16 is read with the code page that fits its text best, or as Western European
  if none stands out, so Turkish or Cyrillic names in an old file can come out with wrong letters.
- rsBase windows wait for each other when they write to one file. Other programs cannot know that: a change that one of
  them makes in the instant in which rsBase puts a saved file in place can be lost.
- A full disk, a read-only disk and a program that ends in the middle of a save were tried at every step, but only on
  Linux. A real power cut was not tried.
- The commands on these pages run on fresh machines ([`readme.yml`](.github/workflows/readme.yml)). Two were left out,
  because the machines have the tools and no mouse: `xcode-select --install`, and the double-click on `app\build.bat`,
  which was started from a command line.
- rsengine can still miss a short mate in a short search: 2 of 1,200 random mates in two or three within 100,000 nodes,
  and 7 of 172 mates in up to six moves from real games within 300,000. More time or `go mate N` finds more of them.
- The commentary puts into words what the engine finds in a short search. In quiet positions it can miss the point. The
  search for a piece's way to a better square leaves out castling.
- The rating of rsengine comes from this project's own matches against engines with a known rating. No rating list has
  tested it.

## Build it yourself

You need a C++20 compiler, `make` and Rust 1.95 or newer, and `curl` and `zstd` for the data script. On Linux install
the libraries listed in [app/README.md](app/README.md#linux) first.

```bash
git clone https://github.com/Revengesuzuki/rsBase
cd rsBase
make -C engine                        # rsengine
engine/tools/fetch_data.sh            # games, puzzles and endgame tables, 1.3 GB of download
cd app/native && cargo build --release
```

On Windows run `make` in `engine`, then double-click `app\build.bat`, which puts `rsbase.exe` in this folder. The
script for the data runs in Git Bash and needs `zstd.exe` in `engine` or on the PATH. rsBase also works without the puzzles and the tables.
More in [engine/README.md](engine/README.md#building) and [app/README.md](app/README.md#building).

## How it is put together

```
engine/       rsengine: search, evaluation, commentary and the database core, in C++20
app/          the window, in Rust with egui
databases/    the titled players' games
tablebases/   checksums of the Syzygy tables
docs/         pictures for these pages
```

The app and the engine are two programs. They talk in plain text over UCI, so rsengine runs in other chess programs
too, and another UCI engine can take its place for most jobs in rsBase.

## Taking part

Bug reports, corrections from native speakers and code are welcome; [CONTRIBUTING.md](CONTRIBUTING.md) says how. The
Hindi, Indonesian and Filipino texts have not been read by a native speaker yet, DGT boards have not been tried on a
real board, and the macOS build has only been started by a script on GitHub's Macs, where the window opens and the
engine analyses. If you can help with one of these, please do.

Security problems go [here](SECURITY.md), not into a public issue. What changed is in [CHANGELOG.md](CHANGELOG.md).

## Licence

<picture><source media="(prefers-color-scheme: light)" srcset="docs/images/art/license-light.webp"><img align="right" width="110" src="docs/images/art/license-dark.webp" alt=""></picture>

The code, the networks and the board sounds are under the [GPL, version 3 or later](LICENSE). [NOTICE](NOTICE) adds two
terms that section 7 of the GPL allows: a copy or a modified version keeps the copyright notice with the author's name
and the link to this project, and a modified version is marked as changed and not presented as the original rsBase.
They apply to what Revengesuzuki wrote, not to the work of others, such as `engine/src/tb/syzygy.cpp`, which is based on
Stockfish. Versions up to 2.8.2 stay under the licence they were released with.

The games come from the
[Lichess broadcast archive](https://database.lichess.org/#broadcasts) and are shared under CC BY-SA 4.0; the puzzles are
CC0. Everything else is listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

<sub>rsBase is not affiliated with ChessBase, Lichess, Chess.com or Stockfish.</sub>

<h1 align="center">rsengine</h1>

<p align="center">The chess engine behind <a href="../README.md">rsBase</a>, written for it in C++20.<br>
It plays, explains its moves in words and reads the databases. It also runs in any other UCI program.</p>

<p align="center">
  <a href="#building">Building</a> &nbsp;·&nbsp;
  <a href="#playing-and-analysis">Playing and analysis</a> &nbsp;·&nbsp;
  <a href="docs/COMMENTARY.md">Commentary</a> &nbsp;·&nbsp;
  <a href="docs/DATABASE.md">Database core</a> &nbsp;·&nbsp;
  <a href="docs/NNUE.md">Network and tests</a> &nbsp;·&nbsp;
  <a href="NETS.md">All nets</a>
</p>

<br>

| | |
|---|---|
| **Search** | Alpha-beta on any number of threads: principal variation search, null-move pruning, late move reductions, singular extensions. A Monte Carlo search with a residual network is there for experiments |
| **Evaluation** | An efficiently updatable network with HalfKAv2_hm inputs, 512 neurons wide, with eight output heads chosen by the number of pieces (70%), blended with a classical evaluation (30%) whose terms the commentary talks about |
| **Endgames** | Syzygy tables, an exact table for king and pawn against king, exact play with bishop and knight against king |
| **Systems** | Windows, macOS (Intel and Apple Silicon), Linux; AVX2, AVX-512 or NEON |

rsengine plays at about 3410 on the scale of the CCRL Blitz list, give or take 50. That is a measurement of its own, not a
rating by CCRL: 4,000 games at 10+0.1 on one thread against four engines from the list of 22 December 2026
([`rating.yml`](../.github/workflows/rating.yml)). It was taken before the network of version 2.12.0, which gained about 46
Elo against the one before it.

| Opponent | Its rating | Won, drawn, lost | Difference | Gives |
|---|---|---|---|---|
| Stash 35 | 3345 | 457, 356, 187 | +96 ± 17 | 3441 |
| Stash 37 | 3421 | 321, 395, 284 | +13 ± 16 | 3434 |
| Frozenight 6.0.0 | 3362 | 304, 414, 282 | +8 ± 16 | 3370 |
| BlackCore 6.0 | 3437 | 279, 375, 346 | -23 ± 16 | 3414 |

## Try it

```
$ ./rsengine
explain fen b2r3r/k4p1p/p2q1np1/NppP4/3R1Q2/P4PPB/1PP4P/1K2R3 b - - 0 24 played c5d4 before cp 69 after cp -611 best a7b6 b2b4 d6f4 d4f4 reply e1e7 a7b8 f4d4 f6d7
explanation 24...cxd4 allows 25.Re7+, which checks the king. Stronger was 24...Kb6, which puts pressure on the knight on a5.
```

## Building

### Windows (MSYS2 / MinGW)
```
make clean
make
```
Output: `rsengine.exe` (statically linked, no DLLs needed next to it).

`make` also works while the rsBase app is running: Windows cannot overwrite an exe that is in use, so the build links
to `rsengine.tmp.exe`, renames the running `rsengine.exe` to `rsengine.exe.old-<n>` and puts the new build in its
place. The app uses the new engine the next time it starts the engine (switch it off and on, or restart the app);
the `.old-*` copies are removed by the next build once nothing uses them.

### Windows (Visual Studio)
```
cmake -B build
cmake --build build --config Release
```

### Linux
```
sudo apt install g++ make zstd libzstd1 curl unzip     # Debian/Ubuntu
make clean && make
```

### macOS (Intel or Apple Silicon)
```
xcode-select --install
brew install zstd
make clean && make
```
On Apple Silicon `-mcpu=native` (NEON) is used automatically.

### Builds for other computers
**Minimum requirement:** a 64-bit x86 CPU with AVX2 (Intel 2013+, AMD Ryzen) or 64-bit ARM (Apple Silicon).
By default `make` builds for **this computer's** CPU (`ARCH=native`, the fastest). For distribution:

| `make ARCH=...` | Output | CPU |
|---|---|---|
| `x86-64-avx2` | `rsengine-x86-64-avx2` | minimum: AVX2 (most computers) |
| `x86-64-avx512` | `rsengine-x86-64-avx512` | faster on AVX-512 CPUs (Intel Ice Lake+/Xeon, AMD Zen 4+) |
| `armv8` | `rsengine-armv8` | Apple Silicon, ARM Linux |

`make release` builds this platform's variants in one go. They all search the same way; only the speed differs.
On an unsupported CPU the engine prints an error instead of crashing. The rsBase app picks a locally built
`rsengine` first, otherwise the fastest `rsengine-<arch>` this CPU supports. On GitHub every push builds and tests all
platforms, and a `v*` tag attaches the binaries to a release (`.github/workflows/engine.yml`).

`PEXT=1`: BMI2 PEXT for slider attacks (slightly faster on Intel and AMD Zen 3+, very slow on AMD Zen 1/2;
off by default). CMake / Visual Studio: `-DRS_NATIVE=OFF` builds for the minimum (AVX2).

> After changing a `.hpp` file, `make` rebuilds the affected files by itself.
> If you changed the compiler or the build settings, run `make clean` first.

## Playing and analysis

### UCI options and Chess960

- **Time:** `go movetime N` thinks for the whole N ms.
  With `Ponder`, the time spent pondering counts after `ponderhit`, as in Stockfish: after a long ponder the move comes at once.
- **WDL:** the `wdl` in `info` lines takes the game phase from the material on the board (as Stockfish does), not from the
  move number, so a position traded down early is judged as the endgame it is. Training targets still use the move number.
- **Hash:** the transposition table uses 32-byte clusters of three entries, aligned so a probe reads one cache line.
- **MultiPV:** `setoption name MultiPV value 3` shows the best 3 lines at once, in score order.
  A line starts from its result at the previous depth. When the search is stopped halfway through a depth, the lines not
  yet reached are shown with their result from the depth before.
- **Mate search:** `go mate N` ends as soon as the search has found a mate in N moves or fewer.
- **Chess960:** `setoption name UCI_Chess960 value true`. X-FEN and Shredder-FEN are read
  (`KQkq` or rook file letters, e.g. `HFhf`). In 960 mode castling is written as "king takes its own rook"
  (e.g. `g1h1`); in standard mode in the usual form (`e1g1`). Both are accepted.
- On an invalid FEN the engine does not crash; it prints `info string ERROR` and uses the start position.

### Strength limit (UCI_Elo)

`setoption name UCI_LimitStrength value true` and `setoption name UCI_Elo value 1600` (600 to 2600). The engine then
searches less deeply (1 ply at 600, up to 8 at 2600, plus a node limit), looks at 4 to 15 root lines and plays a move
close to the best one, with a random bonus that grows as the Elo goes down (`src/search/strength.cpp`). A forced
mate is never thrown away. `go infinite` (analysis) is never limited.

The scale was measured on 23 December 2026 in games against Stockfish 16 with `UCI_Elo`
([results](tools/sprt_results.md)). Until 2.2.0 the levels were far stronger than their numbers: 800 played like
Stockfish's 1480 and 1600 like its 2290. Stockfish has no level below 1320, so the levels below about 1100 rest on games
between neighbouring levels of rsengine. Ratings on chess sites are a different scale and were not measured.

### Deep Analysis (go deep)

`go deep [movetime <ms> | infinite] [lines <n>] [size <n>]` grows a tree of lines from the current position on its own
(`src/search/deep.cpp`), for the rsBase app's Deep Analysis. Every round searches the tree again 2 plies deeper (starting
at depth 10), cheapest node first: the cost of a node is the centipawns both sides gave up to reach it plus 8 per move,
so the main line goes deep and the tree branches where a second move is within 60 cp (at the start) or 35 cp (further
down). `lines` (1–5, default 3) is the number of moves kept at the start, `size` (10–200, default 60) the most positions
in the tree. Each node's score comes from the deepest search below it (negamax over the tree). The tree is reported as
```
info string deep begin round <r> depth <d> time <ms> nodes <n> size <positions>
info string deep node <id> <parent> <move> <depth> score cp <x> | mate <y> pv <moves...>
info string deep end
```
at most once a second and after each round; parents come before children, children best first, node 0 is the starting
position, scores are from the side to move in the node's position. It ends with `bestmove` on `stop` or when the time
is up. Other UCI programs never send `go deep`, so normal play is not affected. Test: `tests/test_deep.cpp` (tree shape,
negamax scores, mate in one, stalemate, stop, time limit).

### Practical chances (go practical)

`go practical [elo <n>] [movetime <ms>] [lines <n>]` looks for the move that is hardest to answer for an opponent of the
given strength (`src/search/practical.cpp`). A search with `lines` lines (1–6, default 5) takes 30% of the time (default
10 s) and keeps the moves that give away at most 0.06 points (win 1, draw 0.5, from the WDL model) against the best one.
For each of them the playing level of that Elo (600–2600, default 1600) searches the position after the move with a hash
table of its own, and its random choice is drawn 2,000 times: that gives the replies and how often they come. Replies under
2% are left out. A full search then finds the best replies and what each chosen reply gives away. The report is sent
after every finished move and at the end:
```
info string practical begin elo <n> moves <finished> of <planned>
info string practical move <move> score cp <x> | mate <y> best <n> against <n> holds <n> good <n> depth <d>
info string practical reply <move> chance <n> loss <n> score cp <x> | mate <y> pv <moves...>
info string practical end | done
```
Shares and points are in thousandths and scores from the side to move. `best` is the expectation after the best reply,
`against` adds what this opponent gives away on average, `holds` is how often it finds a reply that gives away at most
0.04, and `good` is the number of such replies (3 stands for three or more). The moves are sorted by `against`, the best
reply comes first and the others by chance. `bestmove` is the first move. Test: `tests/test_practical.cpp`.

### Opening books

`setoption name BookFile value book.bin` and `setoption name OwnBook value true`. The official 781-key Polyglot table
is used; ready-made `.bin` books (Perfect2017, Cerebellum, etc.) and books produced by rsengine itself work.

The app shows and edits these books (Analysis ⋯ → Opening book…).

ChessBase books (`.ctg`) are read by `src/book/ctg.cpp`: the rsdb command `bookopen <file.ctg>` walks every line from
the starting position and keeps the result as a Polyglot book, which `booksave` writes as `.bin`. The pages of the
file are indexed in memory, so the `.cto` and `.ctb` index files are not used. Weights: the number of games of each
move, scaled when a position has more than 65,535; with green moves only those get a weight, and red moves and moves
marked "?" or "??" get 0. `tests/test_ctg.cpp` checks the encoding against a real four-position book, writes books of
its own (castling, en passant, mirrored king positions, several pages) and reads 300 damaged copies;
`test_ctg <book.ctg>` prints what the reader finds in a book.

### Syzygy tablebases

```
setoption name SyzygyPath value C:\Syzygy345
```
Several folders: separate them with `;` on Windows and `:` on Linux/macOS. The engine prints
`info string Syzygy TB initialized (145 tables, max_pieces=5)`.
- If the root position is in the tables, only moves that keep the result are searched. If the search finds no certain
  mate, the win is converted with DTZ (within the 50-move rule); in a lost position the longest resistance is chosen.
- During search, WDL tables are probed right after a capture or pawn move.
- Files are read into memory on first use (the 3-4-5-piece set is ~1 GB; not all of it is needed at once).

### Bishop and knight against king

This mate takes up to 33 moves, and a normal search loses its way in it. The first time a search starts from
K+B+N vs K, the engine builds an exact distance-to-mate table in memory by retrograde analysis (`src/tb/kbnk.cpp`:
about 17 MB and under a second on one core, once per process; no files). The search then plays the shortest mate,
reports it as `score mate N` with the whole mating line as the PV, and defends as long as possible on the other side.
A mate that the fifty-move rule would cut off counts as a draw. Without the table (other material on the board) the
evaluation drives the lone king along the edge towards a corner of the bishop's colour.

### DGT boards (dgt)

rsengine also reads DGT electronic boards for the rsBase app (`src/board/`). When the `dgt` command arrives in the UCI
loop, the process becomes the board reader: it opens the board's serial port (USB boards appear as `COM3` on Windows,
`/dev/ttyUSB0` or `/dev/ttyACM0` on Linux, `/dev/cu.usbserial-*` on macOS; 9600 baud), follows the game the app sends
with `position`, and reports `move <uci>`, `takeback`, `newgame` and whether the board matches the game. A move counts
once the board has not changed for 300 ms and equals the position after a legal move; if the next settled board shows
a different legal move from the same position (rook first when castling, a corrected square), the move is replaced.
The board may stand either way round. `open auto` tries only USB serial ports. On Linux the user needs to be in the
`dialout` group. The line protocol is described at the top of `src/board/dgt.cpp`; tests are in `tests/test_dgt.cpp`.

## More

| Page | What is in it |
|---|---|
| [docs/COMMENTARY.md](docs/COMMENTARY.md) | `explain`, `describe` and `complexity`: how the sentences are made and checked |
| [docs/DATABASE.md](docs/DATABASE.md) | `rsdb`, the database core: search, trees, reports, saving, import from ChessBase and Scid, puzzles |
| [docs/QUERY.md](docs/QUERY.md) | Position queries, a search of the database written as text |
| [docs/NNUE.md](docs/NNUE.md) | Training the network, its data and options, match tests |
| [TRAINING.md](TRAINING.md) | The steps of training a new net, in order |
| [docs/KAGGLE_GPU_TRAINING.md](docs/KAGGLE_GPU_TRAINING.md) | The same on Kaggle's free GPUs |
| [NETS.md](NETS.md) | Every net so far, with its data and its results |
| [tools/sprt_results.md](tools/sprt_results.md) | Search changes and what they gained or lost |

## Tests

Each program in `tests/` builds against the engine's objects; `.github/workflows/ci.yml` runs them on Windows,
macOS and Linux, and the readers of PGN, ChessBase, Scid, puzzle and book files also under AddressSanitizer and UBSan. For the
commentary:

```
make
make -f Makefile -f tests/explain-tests.mk explain-tests
```

## Licence

GPL-3.0-or-later with the terms in the file `NOTICE`, like the rest of rsBase. The nets are under the same licence.

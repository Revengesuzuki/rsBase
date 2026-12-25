<p align="center"><a href="../README.md">rsengine</a> &nbsp;/&nbsp; Position queries</p>

# Position queries

A position query finds the games in which a position (or a series of positions) fits a description written as text. In the app it is the tab "Position query" of the search mask (Ctrl+F in a database); the core takes it as `filter cql=<query>`. The query is tried on every position of the main line, and the game opens at the first one that fits.

The language is a part of [CQL](http://www.gadycosteff.com/cql/), the Chess Query Language by Gady Costeff and Lewis Stiller. rsBase has its own implementation, written from the public description of the language. A word of CQL that is not listed here is refused with a message; it is never ignored.

```cql
flipcolor { isolatedpawns & Pd4  movenumber >= 12 }
```

This finds an isolated white pawn on d4 or, because of `flipcolor`, a black one on d5, from move 12 on.

## Pieces and squares

| Written | Meaning |
|---|---|
| `K Q R B N P` | White's king, queen, rook, bishop, knight, pawn |
| `k q r b n p` | Black's |
| `A` `a` | any white piece, any black piece |
| `_` `.` | an empty square, any square |
| `[RQ]` | one of several |
| `Pd4` `Ra-c7` `[Rr]a-h1` | with a square, or with ranges of files and ranks |
| `P[d4,e4]` `Kg` `p7` | with a list of squares, a file or a rank |
| `d4` `a-c2-3` `[a1,h8]` | squares alone |

These are sets of squares: `Ra-c7` is the squares of White's rooks on a7, b7 and c7. A set holds when it is not empty. The chess signs ♔ to ♟ and △ ▲ □ of newer CQL versions work too. `a` and `b` alone are pieces; as files they need a range, `a-a` or `a1-8`.

## Joining

| Written | Meaning |
|---|---|
| `x y` or `{ x y }` | both hold |
| `x and y`, `x or y`, `not x` | |
| `x & y`, `x \| y`, `~x` | squares in both, in one of them, all the others |
| `x in y`, `x == y`, `x != y` | sets: all of x in y, the same, different |
| `#x` | the number of squares |
| `< <= == >= > !=` | numbers; a set counts as its number of squares |
| `+ - * / %`, `abs x`, `max(x y)`, `min(x y)` | arithmetic |
| `( )` | brackets |

```cql
#[QRNqrn] == 0  #B == 1  #b == 1  #(light [Bb]) == 1
```

An endgame with bishops of opposite colors.

## On the board

| Written | Meaning |
|---|---|
| `x attacks y` | the pieces of x that attack a square of y |
| `y attackedby x` | the squares of y that a piece of x attacks |
| `up x`, `down`, `left`, `right`, `northeast`, `northwest`, `southeast`, `southwest` | the squares in that direction, up to the edge |
| `vertical`, `horizontal`, `orthogonal`, `diagonal`, `anydirection` | several directions |
| `up 1 x`, `diagonal 2 3 x` | only at that distance, or from 2 to 3 |
| `between(x y)` | the squares between, on a line, file, rank or diagonal |
| `ray diagonal (B n k)` | a line of sight: only empty squares between B and n, and between n and k. It stands for the last one |
| `pin from R through n to k` | pinned pieces; each part can be left out |
| `light x`, `dark x` | on light, on dark squares |
| `passedpawns`, `isolatedpawns`, `doubledpawns`, `connectedpawns` | of both sides: `P & passedpawns` for White's |
| `rank x`, `file x` | 1 to 8, when x is a single square |
| `power x` | the value of the pieces: pawn 1, knight and bishop 3, rook 5, queen 9 |
| `check`, `mate`, `stalemate`, `wtm`, `btm`, `sidetomove == white` | |

```cql
flipcolor { mate  n attacks K  anydirection 1 K in A }
```

Smothered mate: every square around the king holds a piece of its own side.

## Moves

`move` alone is the next move of the game. It can be followed by

- `from x`, `to x`, `capture x`
- `promote Q`, `promote [RBN]`, `enpassant`, `castle`, `o-o`, `o-o-o`
- `previous`: the move that led to the position; the sets are read in the position before it
- `legal`: any legal move instead of the one that was played, and `legal ... count` for their number

```cql
move promote [RBN]
```

```cql
(move legal count) == 1  not check
```

## Along the game

`line --> a --> b --> c` holds when a, b and c hold in this position and the next two. A part can repeat: `a*` any number of times, `a+` at least once, `a?` at most once, `a{3}`, `a{2,5}`, and `(a --> b)+` for a group. `line <--` goes back in the game, `line singlecolor` leaves out every other position, and `line 6 --> ...` asks for a length of at least 6. As a number, a line is its length.

`find x` holds when x holds now or later, `find <-- x` now or earlier. `find 3 x` asks for at least 3 positions, `find 2 4 x` for 2 to 4, and `find all x` is their number.

```cql
flipcolor {
  line --> move from Q capture [prbn]
       --> move capture Q
       --> move from A
       --> check
}
```

A queen is given for a smaller piece, and the next move is a check.

`square x in S (...)` goes through the squares of S, one after the other, and stands for those that fit. `square all x in S (...)` asks that all fit. `piece x in S (...)` follows a piece through the game:

```cql
piece x in Pa-h2 { find { x & [QRBN]  rank x == 1 } }
```

A pawn that promotes and later stands on the first rank.

## The game

`movenumber`, `ply` (0 at the start), `initial`, `terminal`, `year`, `elo` (the higher one), `elo white`, `elo black`, `player "tal"`, `player white "tal"`, `event "candidates"`, `site "riga"`, `eco "B9"`, `result 1-0`, `result 0-1`, `result 1/2-1/2`.

## Mirrored and moved

| Written | Also finds |
|---|---|
| `flipcolor x` | the same with White and Black exchanged |
| `flipvertical x`, `fliphorizontal x` | mirrored from left to right, from top to bottom |
| `flip x`, `rotate90 x` | all eight symmetries, the four rotations |
| `shift x`, `shifthorizontal x`, `shiftvertical x` | moved across the board, all pieces together. Whole files and ranks stay |

```cql
shift { P[a2,b2,c3]  not Pd-h }
```

## Not supported

Variations are not searched. Comments and output (`comment`, `message`, `sort`), variables and functions, `echo`, `position` and `path` are refused. `cql(...)` at the beginning is accepted, with `input` and `output` ignored. `//` and `/* */` begin a note.

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// rsdb, the database core of rsBase. The app starts a second rsengine process and sends it "rsdb".
//
// Protocol, one line per message. Requests (app -> rsdb):
//   <id> <command> <arg1> <arg2> ...    Every argument is percent-encoded (like encodeURIComponent) and has no spaces.
// Replies (rsdb -> app), fields separated by tabs:
//   <id>\t<type>\t<fields...>            lines belonging to a request
//   <id>\tend\tok|err\t<info...>         last line of a request
//   0\tprogress\t<what>\t<done>\t<total> unsolicited progress
//   0\ttree\tready\t<positions>\t<ms>    the opening tree is ready (it is built in the background)
// Commands:
//   cachedir <folder>          where index caches go (see "index cache" below); without it none are written
//   open <path> [tree|look]    index a PGN file and start building the tree in the background. The app has the database
//                              itself open in one process. Others that only read it say so: "tree" leaves its change
//                              journal alone, and "look" also what an unfinished save or append left beside the file,
//                              which may be one that is still going on
//   query <text>               can the position query be read (the key cql= below)? The error is the one of "filter"
//   filter k=v ...             end ok <games in the list> <games with a medal in the database>. Keys:
//                              q, res, white, black, any, exact, event, eventExact, y1, y2, eco1, eco2,
//                              elo, eloMax (one player with an Elo in this range; eloBoth=1: both players),
//                              moves1, moves2 (length of the main line in full moves, see count_plies),
//                              tc (speeds: bullet,blitz,rapid,classical,correspondence,unknown), pos (FEN),
//                              mat, pawns, pexact, pcs, rev, hold (material, pawn structure and piece placement, see Pattern),
//                              medal, text, nag, man, sac, theme, tside (annotation and move searches, see MoveQuery),
//                              beauty=<1-3> (games with at least this many beauty stars, see beauty_of)
//   sort <column> <1|-1>       n, White, WhiteElo, Black, BlackElo, Result, ECO, Event, Time (base, then increment; games
//                              without one last), Date (same day: the higher average Elo first), Interest (see interest_of)
//   rows <start> <count>       rows of the filtered list; the last two fields are the time control ("90+30") and the speed
//   game <game>                PGN text of a game (with a position filter, also the first ply that reaches it)
//   tree <FEN>                 opening tree moves
//   theory <label> <white> <black> <FEN> <uci...>   how long a game follows the opening tree, its first new move
//                              (novelty), the database moves at that point and a sentence about it. If the game itself is
//                              in the database (same players, same moves), it is not counted.
//   players <order> <limit>    player index over the filtered list;  events <order> <limit>: tournament index
//   openings <order> <limit>   index of the ECO codes over the filtered list: rows op, code, games, won by White, drawn,
//                              won by Black, average Elo, first and last year. Order n, eco, w, d, b or elo.
//                              end ok <codes> <games without a code>
//   endings <order> <limit>    the same for the endgames that lasted 8 plies: at most two pieces a side, no queen with
//                              another piece, no pawns counted. The code is the value of the filter "mat" (with hold=8).
//                              end ok <endgames> <games without one>
//   event <name>               the games of one tournament (for the crosstable): rows White, Black, Result, WhiteElo,
//                              BlackElo, Date. Events that differ only in a round at the end of the name ("X - Round 3")
//                              are one tournament. end ok <name>, without the round if several were joined
//   report <player>            player dossier: results, openings (ECO) and first moves by colour; per year (games, score,
//                              peak and last Elo, performance) and per tournament (score, average opponent, performance;
//                              named rounds are joined as for "event"). One player only, as for "prep", and also
//                              name\t<name>\t<games>       the names that match, the one that was read first
//   style <player>             style report: how the player's games go against the whole database (decisive games,
//                              short draws, sacrifices, attacks, endgames, length), a risk index and the player's wins
//                              with beauty stars (see cmd_style)
//   openrep <FEN>              opening report for a position (see "opening report" below)
//   similar <FEN> ...          games with a similar position (see "similar positions" below)
//   waittree <ms>              wait until the opening tree is ready
//   dups count|remove          duplicate games (remove: drops them from the list; written to disk with "save")
//   putchunk <text>  /  putend <game|-1>   add (-1) or replace a game; the text is sent in chunks
//   opentext                   open the text sent with putchunk as an in-memory database (no file)
//   dump                       every game as a row (%, tab, CR, LF percent-encoded), to save an in-memory database
//   list <n> (event)           the list <n> is open from here on. The commands that go by the numbers of games (game,
//                              putend, delete, undelete, medals, dups, rename, renameall, ecofill, settag) take "@<n>" as their first
//                              argument and are refused when that list is no longer the open one
//   delete <game,...>          mark games as deleted (they leave the list, and "save" leaves them out of the file)
//   undelete <game,...>        bring deleted games back (until the database is saved)
//   append <path> <game,...>   copy games to the end of another PGN file
//   filecount <path>           number of games in a PGN file, without opening it
//   bookopen <path> | booknew  the opening book viewer: end ok <entries> <positions>. A ChessBase book (.ctg) is
//                              converted in memory (book/ctg.hpp): progress 0\tprogress\tctg\t<positions>\t<entries in
//                              the file>, rows "ctg\t<counter>\t<value>" (entries, reached, positions, moves, unreadable,
//                              damaged, deepest, cut); booksave then writes it as a Polyglot book
//   bookmoves <fen>            move <uci> <weight>, then end ok <entries> <positions>
//   bookset <fen> <uci> <w>    sets a weight (0-65535; a new move is added), -1 takes the move out
//   booksave <path>            writes the book as it is now
//   mkbook <path> <plies> <n>  a Polyglot book of the games in the list: the first moves of their main lines, those that
//                              were played n times or more; [white|black]: only the moves of that side.
//                              end ok <entries> <positions> <games>
//   medals <game> <name,...>   set the medals of a game (stored as a [Medals "..."] tag; empty = none)
//   names [limit]              player names that are one player written in different ways (see names.hpp), over the whole
//                              database. Rows "nm\t<group>\t<kind>\t<name>\t<games>\t<first year>\t<last year>", the
//                              suggested spelling first in each group. kind is a bit mask: 1 same words, 2 shorter form,
//                              4 typing error. end ok <groups>
//   settag <game,game,...> <tag> <text>
//                              the same text in a tag of many games, an empty one takes the tag out; end ok <games>
//   rename <to> <from>...      write the White and Black tags of every game played by one of the <from> names as <to>
//                              (exact names; the changed games become overlays, written to disk with "save"); end ok <games>
//   renameall                  the same for many players in one pass over the games. The groups were sent with putchunk as
//                              lines "<to>\t<from>\t<from>..."; end ok <games>
//   ecofill                    gives an ECO tag to every game without one. The table was sent with putchunk as lines
//                              "<code>\t<moves in SAN>"; the deepest position of a game that is in it counts, also when the
//                              game came there by another move order; end ok <games>
//   repscan <w|b> [limit] [goal]
//                              repertoire scan. The repertoire of one colour was sent with putchunk as lines
//                              "<FEN>\t<uci> <uci>..." (the moves prepared in that position; in the opponent's positions the
//                              replies prepared for). Every game of the filtered list is followed from the start while it
//                              stays in the repertoire. Rows, most games first:
//                              "hole\t<kind>\t<FEN>\t<line uci...>\t<move uci>\t<games>\t<score2>\t<known>\t<move>:<games>,..."
//                              kind 1: the opponent played <move>, which is not prepared; the last field lists the replies.
//                              kind 2: the opponent's move was prepared but the repertoire has no answer; <move> is the
//                              answer played most, and the last field lists the answers played.
//                              score2 = 2 per win and 1 per draw of the repertoire side.
//                              end ok <games> <entered> <average plies in the repertoire x10> <hole games> <line
//                              ends> <own side left>
//                              With a goal of N the rows are the gaps that the user meets at least once in N games, most
//                              often first, and a last field gives how often, in millionths. It is the product of the
//                              shares of the opponent's moves on the way: the user's own moves are taken as played
//                              (several prepared ones equally often), so a rare line of the user still counts in full.
//                              kind 3, only with a goal: the line ends here, and the opponent goes on with <move>.
//   repbuild <w|b> <goal> <moves> <played|score|short> <nodes> <positions> [uci...]
//                              builds a repertoire from the opening tree, which must be ready (repbuild.hpp). It begins after
//                              the given moves from the start position and ends at move number <moves>. The repertoire that
//                              is there already was sent with putchunk as for repscan (it may be missing); its answers stay.
//                              progress\tbuild\t<positions done>\t<positions known so far>
//                              rb\t<FEN>\t<line uci...>\t<move uci>\t<games|engine|kept>\t<games>\t<score2>\t<known>
//                              \t<score>\t<best move uci>\t<its score>\t<share>
//                                                          one per answer, scores in centipawns for the user's side,
//                                                          share in millionths, see repscan
//                              end ok <positions> <positions with an answer before> <1: <positions> was reached>
//   prep <w|b> <player> [years]
//                              preparation for one opponent. <w|b> is the user's colour, whose repertoire was sent with
//                              putchunk as for repscan (it may be missing). Read are the games of the whole database in
//                              which the player has the other colour, with <years> only those of the last years before the
//                              player's newest game. One player only: the exact name, or else the matching name with the
//                              most games. Every <n> <w> <d> <l> counts the games that reach the position in the first 40
//                              plies by any move order, with the results of the player.
//                              name\t<name>\t<games>       the names that match, the one that was read first
//                              line\t<FEN>\t<line uci...>\t<share>\t<n>\t<w>\t<d>\t<l>\t<last year>
//                                                          up to 8 lines to expect; share in millionths, see repscan
//                              gap\t<kind>\t<FEN>\t<line>\t<share>\t<n>\t<w>\t<d>\t<l>\t<last year>\t<move>:<games>,...
//                                                          positions without a prepared answer, kinds as for repscan
//                              weak|strong\t<FEN>\t<line>\t<n>\t<w>\t<d>\t<l>\t<last year>\t<1: in the repertoire>
//                              end ok <name> <n> <w> <d> <l> <first year> <last year> <newest Elo> <from year or 0>
//                              <share of all gaps> <share of positions the player never had>
//   save <path> [backup <n>]   write the whole database (may be the same file) and reopen it. The file is written
//                              beside the database, flushed to the disk and then renamed over it (safefile.hpp), so
//                              a crash leaves the old file or the new one. With "backup <n>" the file that is
//                              replaced is first kept as a dated backup and only the newest n backups stay.
//                              Unchanged stretches are copied in large blocks and the game list is kept.
//                              end ok <games> <backup file name, empty without one> <1 when no game changed its
//                              number, else 0>
//   rescue <path>              write the games that were changed in memory to a new file, for when the database itself
//                              can no longer take them. Without such games no file is made. end ok <games>
//   backups [path]             the backups of a database (default: the open one), newest first:
//                              rows "bk\t<stamp>\t<bytes>\t<file name>"; end ok <count> <backup folder>
//   restore <stamp>            put a backup of the open database back and reopen it. The present file becomes a
//                              backup first, and changes that were not saved are dropped. end ok <games>
//   recover apply|drop         see "change journal" below. end ok <commands carried out again> <games>
// A command that reads or changes games fails with "Another program changed this file..." when the size or time of the
// open file is no longer that from when it was read; the client then opens it again.
//   (save and export report how far they are: 0\tprogress\tsave|export\t<games done>\t<games>)
// Changes that are not saved yet:
//   0\tchanges\t<n>            unsolicited, after every command that changed games and after open, save, restore
//                              and recover: the number of changes in memory that "save" would write
//   export <path> [max]        write only the filtered games (at most max of them, in the order of the list)
//   ping                       end ok rsdb 1
// Import from ChessBase and Scid (cbimport.hpp). Independent of the open database:
//   tdstate <database>         up to where the titled players' database goes (titled.hpp): rows "td\tmonth\t2026-11",
//                              "td\tupdated\t<day>", "td\tgames\t<n>" and "tour\t<id>\t<last day>" for every
//                              tournament an update took by itself; end ok <month>
//   tdcount <database> <games>   note the number of games after some were deleted
//   tdupdate <database> <list> <today>   add the games of downloaded PGN files to that database. <list> is a text
//                              file, one source a line: "month\t2026-12\t<file>" or "tour\t<id>\t<last day>\t<file>".
//                              Only games that pass the filter and are not in the database are appended.
//                              Progress: 0\tprogress\ttdupdate\t<bytes done>\t<bytes>. Rows "td\t<counter>\t<value>"
//                              (read, kept, untitled, noresult, variant, engine, online, unreadable, short, known,
//                              total, newest); end ok <games added>
//   utf8 <src> <dst>           write the text file <src> as UTF-8 (charset.hpp); end ok <code page it was in, or utf-8>
//   cbimport <src> <dst> [code page] [update|new] [password]   write the database <src> of ChessBase (.cbh, .2cbh, .cbv
//                              or the password-protected .cbz, which needs the fifth argument), Scid (.si4, .si5, .si3)
//                              or a packed PGN file (.zip, .gz, .bz2, .zst) as the new
//                              PGN file <dst>. The code page is auto, 1252, 1250, 1251 or 1254 and only matters for text
//                              that is not UTF-8. With "update", <dst> is the PGN of an earlier import of the same
//                              database and only the games that import did not write are added to it.
//                              Progress: 0\tprogress\tcbimport\t<records done>\t<records>, and
//                              0\tprogress\tcbunpack\t<bytes done>\t<bytes> while an archive is unpacked.
//                              Rows "cb\t<counter>\t<value>" (format, encoding, update, records, games, known,
//                              deleted, texts, damaged, unreadable, moves, variations, comments, symbols, shapes,
//                              medals, evals, times, training, critical, setups, chess960),
//                              "lost\t<what>\t<count>" for what the PGN could not take and "example\t<what>\t<numbers in the source>" with the
//                              first games behind each "lost" row and behind damaged and unreadable; end ok <games>
// Puzzle set (Training; see puzzles.hpp). Independent of the open database:
//   pzimport <src> <dst> <max> turn the Lichess puzzle file (.csv, or .csv.zst with libzstd) into <dst> (.rspz);
//                              progress: 0\tprogress\tpuzzles\t<bytes done>\t<bytes total>; end ok <kept> <good> <lines>
//   pzmine <pgn> [nodes] [max] find puzzles in the first max games of a PGN file (pzmine.hpp); progress:
//                              0\tprogress\tmine\t<games done>\t<max>; rows "puzzle\t<id>\t<FEN to solve>\t<moves, the
//                              opponent's first>\t<rating>\t<themes>\t<white>\t<black>\t<event>\t<date>\t<move number>";
//                              end ok <games> <puzzles>
//   pzopen <path>              load a .rspz file; end ok <count> <lowest rating> <highest rating>
//   pzinfo                     rows "theme\t<name>\t<count>" and "opening\t<name>\t<count>\t<family>" (the family is
//                              empty for a family; its count includes its variations); end ok <count>
//   pzpick <n> <lo> <hi> <themes,...|-> <seed> <cursor> [all] [pop:<min popularity>] [op:<opening>]
//                              rows "item\t<id>\t<FEN>\t<moves>\t<rating>\t<themes>\t<popularity>\t<plays>\t<opening>
//                              \t<Lichess game id>" (moves in UCI, the first one is the opponent's; the last two
//                              fields may be empty); end ok <next cursor>.
//                              "all": the puzzle must have every theme listed (default: any of them).
//                              "op:": only puzzles from this opening; a family includes its variations.
//                              Puzzles marked as seen (pzseen / pzmark) are left out.
//   pzseen <path>              read the seen list (puzzle ids, one per line) and keep it as the file pzmark appends to;
//                              end ok <ids matched> (a missing file is an empty list)
//   pzmark <id>                mark a puzzle as seen (and append it to the pzseen file); end ok <seen count>
//   pzglicko <rating> <rd> <vol> <puzzle rating> <puzzle rd> <score 1|0> [tau]
//                              Glicko-2 update of the player's puzzle rating (glicko2.hpp); end ok <rating> <rd> <vol>
//   pzclose                    free the puzzle set
// Endgame practice (Syzygy tablebases):
//   tbinit <folder>            load the tables; end ok <tables> <max pieces>
//   tbprobe <FEN>              end ok <win|draw|loss> <best move> <dtz> <moves keeping the result, comma separated>
//                              (from the side to move; DTZ ranking with the 50-move rule), or end ok none
//   cancel <request id>        ends a request that is waiting or running with "end err cancelled". Only the commands that
//                              go through the games can be cut short (searches, reports), and cbimport, which leaves
//                              no file behind then; a change of the database runs to its end. A cancelled filter leaves
//                              the list as it was; after a cancelled open no database is open.
//   quit
#include "db/rsdb.hpp"
#include "db/safefile.hpp"
#include "db/names.hpp"
#include "db/cbimport.hpp"
#include "db/charset.hpp"
#include "db/posquery.hpp"
#include "db/titled.hpp"
#include "db/timecontrol.hpp"
#include "db/puzzles.hpp"
#include "db/pzmine.hpp"
#include "db/repbuild.hpp"
#include "db/glicko2.hpp"
#include "tb/syzygy.hpp"
#include "book/polyglot.hpp"
#include "book/ctg.hpp"
#include "data/book_builder.hpp"

#include "core/io.hpp"
#include "core/movegen.hpp"
#include "core/movetext.hpp"
#include "core/pgn.hpp"
#include "core/position.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <condition_variable>
#include <cctype>
#include <cmath>
#include <chrono>
#include <deque>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <istream>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rs::db {

namespace {

// Is the move among those that the app wrote for this position?
bool named(const std::vector<std::string>& moves, const Position& pos, Move m) {
    return std::any_of(moves.begin(), moves.end(), [&](const std::string& s) { return pos.is_uci(m, s); });
}

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace movetext;

// Paths from the app are UTF-8. On Windows they become wide characters, so folders with non-ASCII names work.
fs::path upath(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// The file that is written when a database is saved. A symbolic link stays one: the file behind it is replaced, and
// its backups go beside that file.
fs::path real_file(const std::string& s) {
    const fs::path p = upath(s);
    std::error_code ec;
    if (!fs::is_symlink(p, ec)) return p;
    const fs::path r = fs::canonical(p, ec);
    return ec ? p : r;
}

// ------------------------------------------------------------------ text helpers

// Case folding for searches: ASCII, Latin and Cyrillic capitals to lower case, Turkish I/İ/ı to i
std::string fold(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { out += char(c >= 'A' && c <= 'Z' ? c + 32 : c); continue; }
        if (i + 1 < s.size() && (c == 0xC3 || c == 0xC4 || c == 0xC5)) {
            unsigned char d = static_cast<unsigned char>(s[i + 1]);
            unsigned cp = ((c & 0x1Fu) << 6) | (d & 0x3Fu);
            if (cp == 0x130 || cp == 0x131) { out += 'i'; ++i; continue; }                   // dotted/dotless i -> i
            if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) cp += 0x20;                             // Latin-1 capitals
            else if (cp == 0x178) cp = 0xFF;                                                    // Ÿ
            // Latin Extended-A, where the capital is the even code
            else if (((cp >= 0x100 && cp <= 0x137) || (cp >= 0x14A && cp <= 0x177)) && !(cp & 1)) cp += 1;
            // Ĺ Ł Ń Ź Ž, where the capital is the odd code
            else if (((cp >= 0x139 && cp <= 0x148) || (cp >= 0x179 && cp <= 0x17E)) && (cp & 1)) cp += 1;
            out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F));
            ++i;
            continue;
        }
        if (i + 1 < s.size() && (c == 0xD0 || c == 0xD2)) {                                     // Cyrillic capitals
            unsigned cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
            if (cp >= 0x400 && cp <= 0x40F) cp += 0x50;
            else if (cp >= 0x410 && cp <= 0x42F) cp += 0x20;
            else if (cp == 0x490) cp = 0x491;                                                   // Ukrainian Ґ
            out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F));
            ++i;
            continue;
        }
        out += char(c);
    }
    return out;
}

// The form in which two spellings of one player are the same: "Gukesh D", "Gukesh, D" and "Gukesh, D." Commas and full
// stops count as spaces. Takes a folded name.
std::string same_player(std::string_view folded) {
    std::string out;
    out.reserve(folded.size());
    for (char c : folded) {
        if (c == ',' || c == '.') c = ' ';
        if (c != ' ' || (!out.empty() && out.back() != ' ')) out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? std::string(folded) : out;
}

// Is the character that the byte at `at` belongs to a letter or digit? Outside ASCII that is everything but the signs
// that begin with the bytes C2 and E2, such as the no-break space, the apostrophe ’ and the dash –.
bool letter_at(std::string_view s, size_t at) {
    while (at && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80) --at;
    const unsigned char c = static_cast<unsigned char>(s[at]);
    return std::isalnum(c) || (c >= 0xC3 && c != 0xE2);
}

std::string clean_field(std::string_view s) {
    std::string out = to_utf8(s, Charset::Western);
    for (char& c : out) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return out;
}

int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// The reverse of pct_decode, for the change journal: everything but letters, digits and - _ . is written as %XX
std::string pct_encode(std::string_view s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() + s.size() / 4);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == ',') out += char(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}

std::string pct_decode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int a = hexval(s[i + 1]), b = hexval(s[i + 2]);
            if (a >= 0 && b >= 0) { out += char(a * 16 + b); i += 2; continue; }
        }
        out += s[i];
    }
    return out;
}

int to_int(std::string_view s, int def = 0) {
    if (s.empty()) return def;
    bool neg = false;
    size_t i = 0;
    if (s[0] == '-') { neg = true; i = 1; }
    long v = 0;
    bool any = false;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) { v = v * 10 + (s[i] - '0'); any = true; if (v > 100000000) break; }
    if (!any) return def;
    return int(neg ? -v : v);
}

// ------------------------------------------------------------------ string pool

struct Pool {
    std::vector<std::string> str{""};
    std::vector<std::string> folded{""};
    std::unordered_map<std::string, uint32_t> ids{{"", 0}};
    uint32_t id(const std::string& s) {
        auto it = ids.find(s);
        if (it != ids.end()) return it->second;
        uint32_t k = uint32_t(str.size());
        str.push_back(s);
        folded.push_back(fold(s));
        ids.emplace(s, k);
        return k;
    }
};

// ------------------------------------------------------------------ game record

enum Res : uint8_t { R_NONE = 0, R_WHITE = 1, R_BLACK = 2, R_DRAW = 3 };

constexpr uint16_t NO_PLIES = UINT16_MAX;   // not counted yet
struct Game {
    uint64_t off = 0;        // start offset in the file
    uint32_t len = 0;        // length in bytes
    int32_t  overlay = -1;   // index into the overlays (the text of an added or replaced game), -1 if it is in the file
    uint32_t n = 0;          // number in the list (from 1)
    uint32_t white = 0, black = 0, event = 0, site = 0, eco = 0, date = 0, round = 0, fen = 0;
    uint16_t welo = 0, belo = 0;
    int16_t  year = 0;
    uint8_t  result = R_NONE;
    bool     deleted = false;
    uint16_t medals = 0;     // bit i = MEDALS[i]
    uint8_t  speed = 0;      // SPEED_* from the TimeControl tag (or the Event name), 0 = unknown
    uint16_t tc_inc = 0;     // increment per move in hundredths of a second
    uint16_t tc_base = 0;    // the first period from the TimeControl tag as TimeControl::base has it, 0 = unknown
    uint16_t plies = NO_PLIES;   // length of the main line, see count_plies
};

// 0 for A00 to 499 for E99, -1 for anything else. Some programs write more behind the code, as in "B90/08" or "B90j".
int eco_code(const std::string& s) {
    const auto digit = [&](size_t i) { return s.size() > i && s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : -1; };
    const int volume = s.empty() ? -1 : (s[0] | 32) - 'a';
    return volume >= 0 && volume < 5 && digit(1) >= 0 && digit(2) >= 0 && digit(3) < 0 ? volume * 100 + digit(1) * 10 + digit(2) : -1;
}

// What the protocol calls the speed classes of timecontrol.hpp
constexpr const char* SPEEDS[] = {"unknown", "bullet", "blitz", "rapid", "classical", "correspondence"};

// "blitz,rapid" -> bit mask over SPEED_*. Unknown names are ignored.
uint8_t parse_speeds(std::string_view v) {
    uint8_t bits = 0;
    size_t i = 0;
    while (i <= v.size()) {
        size_t j = v.find(',', i);
        if (j == std::string_view::npos) j = v.size();
        std::string_view w = v.substr(i, j - i);
        for (uint8_t k = 0; k <= SPEED_CORR; ++k) if (w == SPEEDS[k]) bits |= uint8_t(1u << k);
        i = j + 1;
    }
    return bits;
}

// Medals classify a game. They are kept in the PGN as [Medals "tactics endgame"].
constexpr const char* MEDALS[] = {"best", "novelty", "opening", "strategy", "tactics", "attack", "sacrifice",
                                  "defence", "endgame", "blunder", "user", "tournament", "material", "pieceplay"};
constexpr int MEDAL_COUNT = int(sizeof(MEDALS) / sizeof(MEDALS[0]));

int medal_index(std::string_view name) {
    for (int i = 0; i < MEDAL_COUNT; ++i) if (name == MEDALS[i]) return i;
    return -1;
}
// "tactics endgame" or "tactics,endgame" -> bit mask. Unknown names are ignored.
uint16_t parse_medals(std::string_view v) {
    uint16_t bits = 0;
    size_t i = 0;
    while (i < v.size()) {
        while (i < v.size() && (v[i] == ' ' || v[i] == ',')) ++i;
        size_t j = i;
        while (j < v.size() && v[j] != ' ' && v[j] != ',') ++j;
        if (j > i) { int k = medal_index(v.substr(i, j - i)); if (k >= 0) bits |= uint16_t(1u << k); }
        i = j;
    }
    return bits;
}
// ChessBase writes a medal into the PGN as a comment command, [%mdl <value>], on the move it was set on. The value
// is a set of bits. They count for a game that has no [Medals] tag; once the tag is there it alone decides, so a
// medal taken off in rsBase stays off.
uint16_t medals_in_comments(std::string_view text) {
    uint16_t bits = 0;
    for (size_t at = text.find("[%mdl"); at != std::string_view::npos; at = text.find("[%mdl", at + 5)) {
        size_t i = at + 5;
        while (i < text.size() && text[i] == ' ') ++i;
        uint32_t v = 0;
        size_t digits = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 6) { v = v * 10 + uint32_t(text[i] - '0'); ++i; ++digits; }
        if (!digits || i >= text.size() || text[i] != ']') continue;
        for (int b = 0; b < 16; ++b) {
            if (!(v & (1u << b))) continue;
            const char* name = cb_medal_name(b);
            const int k = name ? medal_index(name) : -1;
            if (k >= 0) bits |= uint16_t(1u << k);
        }
    }
    return bits;
}
std::string medal_names(uint16_t bits, char sep) {
    std::string out;
    for (int i = 0; i < MEDAL_COUNT; ++i)
        if (bits & (1u << i)) { if (!out.empty()) out += sep; out += MEDALS[i]; }
    return out;
}

const char* res_str(uint8_t r) {
    switch (r) { case R_WHITE: return "1-0"; case R_BLACK: return "0-1"; case R_DRAW: return "1/2-1/2"; default: return "*"; }
}
uint8_t parse_res(std::string_view v) {
    if (v == "1-0") return R_WHITE;
    if (v == "0-1") return R_BLACK;
    if (v == "1/2-1/2" || v == "½-½") return R_DRAW;
    return R_NONE;
}

// ------------------------------------------------------------------ opening tree

// One move of a tree position: how often it was played and how those games ended. 20 bytes.
struct TreeMove {
    uint16_t move;
    uint16_t elo;            // average rating of the players who chose the move (0: none known)
    uint32_t n, w, d, b;     // games, white wins, draws, black wins; n also counts games without a result
};

// The opening tree as flat sorted tables. Positions are split into shards by key. In each shard the keys are sorted,
// and the moves of position i are moves[first[i] .. first[i + 1]). This takes about 12 bytes per position plus 20 per
// move, where an unordered_map with linked records took about 90 per position.
struct Tree {
    struct Shard {
        std::vector<uint64_t> keys;
        std::vector<uint32_t> first;   // keys.size() + 1 entries
        std::vector<TreeMove> moves;
    };
    std::vector<Shard> shards;

    static unsigned shard_of(uint64_t key, size_t count) { return unsigned((key >> 40) % count); }
    // the moves of a position; an empty range when the tree does not know it
    std::pair<const TreeMove*, const TreeMove*> find(uint64_t key) const {
        if (shards.empty()) return {nullptr, nullptr};
        const Shard& s = shards[shard_of(key, shards.size())];
        auto it = std::lower_bound(s.keys.begin(), s.keys.end(), key);
        if (it == s.keys.end() || *it != key) return {nullptr, nullptr};
        const size_t i = size_t(it - s.keys.begin());
        return {s.moves.data() + s.first[i], s.moves.data() + s.first[i + 1]};
    }
    size_t positions() const { size_t n = 0; for (const auto& s : shards) n += s.keys.size(); return n; }
};

// Moves in fixed chunks of 4 M. The cache grows chunk by chunk while the games are read, because growing one big
// array would double its memory during the copy.
class ChunkedMoves {
public:
    static constexpr size_t SHIFT = 22, CHUNK = size_t(1) << SHIFT, MASK = CHUNK - 1;
    uint16_t operator[](size_t i) const { return chunks_[i >> SHIFT][i & MASK]; }
    size_t size() const { return size_; }
    void append(const uint16_t* p, size_t n) {
        while (n) {
            if ((size_ & MASK) == 0 && (size_ >> SHIFT) == chunks_.size()) { chunks_.emplace_back(); chunks_.back().reserve(CHUNK); }
            auto& c = chunks_[size_ >> SHIFT];
            const size_t k = std::min(n, CHUNK - (size_ & MASK));
            c.insert(c.end(), p, p + k);
            p += k; n -= k; size_ += k;
        }
    }
private:
    std::vector<std::vector<uint16_t>> chunks_;
    size_t size_ = 0;
};

// The main line of every game as 16-bit moves, built once in the background together with the opening tree. Searches
// for positions, material and pawn structures can then replay games with do_move, without reading the file or parsing
// SAN. When a game is added or replaced only that game is read again; deleting games leaves the cache as it is.
struct MoveCache {
    std::vector<uint32_t> off;      // where the moves of each game start in mv
    std::vector<uint32_t> len;      // how many there are
    ChunkedMoves mv;
    std::vector<uint8_t> partial;   // 1: the main line contains an unreadable move, and only the part before it is cached
    size_t size() const { return off.size(); }
    uint32_t end(size_t k) const { return off[k] + len[k]; }
    // The moves of game k, a new one when k is size(). They go to the end; those of a replaced game stay unused.
    void set(size_t k, const std::vector<uint16_t>& m, bool cut) {
        if (k >= size()) { off.push_back(0); len.push_back(0); partial.push_back(0); }
        off[k] = uint32_t(mv.size()); len[k] = uint32_t(m.size()); partial[k] = cut;
        mv.append(m.data(), m.size());
    }
    // Drops the moves of the games marked in `gone`; the others move up in the list.
    template <class F> void remove(F gone) {
        size_t n = 0, live = 0;
        for (size_t k = 0; k < size(); ++k) {
            if (gone(k)) continue;
            off[n] = off[k]; len[n] = len[k]; partial[n] = partial[k];
            live += len[n++];
        }
        off.resize(n); len.resize(n); partial.resize(n);
        if (live + live / 3 >= mv.size()) return;
        ChunkedMoves packed;   // a quarter or more is unused: copy what is left
        std::vector<uint16_t> one;
        for (size_t k = 0; k < n; ++k) {
            one.clear();
            for (uint32_t i = off[k]; i < end(k); ++i) one.push_back(mv[i]);
            off[k] = uint32_t(packed.size());
            packed.append(one.data(), one.size());
        }
        mv = std::move(packed);
    }
};
uint16_t cap_plies(size_t n) { return uint16_t(std::min<size_t>(n, NO_PLIES - 1)); }
void plies_from(const MoveCache& mc, std::vector<Game>& games) {
    for (size_t k = 0; k < games.size(); ++k)
        if (games[k].plies == NO_PLIES && !games[k].deleted) games[k].plies = cap_plies(mc.len[k]);
}
constexpr size_t MOVE_CACHE_MAX = size_t(256) << 20;
// MOVE_CACHE_MAX: 256 M moves (512 MB). Searches in bigger databases read the file instead.
// Size and modification time of a file: enough to tell whether it is still the file that was read
struct FileStamp { uint64_t size = 0; int64_t mtime = 0; };
bool save_index_cache(const std::string& file, const std::string& path, const std::vector<Game>& games,
                      const std::vector<std::string>& pool, const MoveCache& mc, const FileStamp& read);

unsigned worker_count() {
    unsigned hc = std::thread::hardware_concurrency();
    if (!hc) hc = 2;
    return std::max(1u, std::min(16u, hc > 2 ? hc - 1 : hc));
}

// ------------------------------------------------------------------ material / pawn structure search
//
// Search over every position of the main line, including the start position, with these filter keys:
//   mat=<wQ>,<wR>,<wB>,<wN>,<wP>,<bQ>,<bR>,<bB>,<bN>,<bP>   each field "lo-hi", "n" or empty (any number)
//   pawns=<8 ranks from the 8th, '/' between>   P = white pawn here, p = black pawn here, X = no white pawn here,
//                                               x = no black pawn here, o = no pawn at all here,
//                                               digits = that many squares where anything goes (like a FEN)
//   pexact=1   no pawns other than the ones given (the exact pawn structure)
//   pcs=<8 ranks from the 8th, '/' between>     piece placement: K Q R B N P = that white piece on this square,
//                                               k q r b n p = that black piece, o = an empty square,
//                                               digits = that many squares where anything goes. Pawns given here
//                                               count as required pawns of the pawn structure (pexact applies).
//   rev=1      also find the pattern with colours reversed (white <-> black, board mirrored top to bottom)
//   hold=<n>   the pattern must hold for n plies in a row (1..60; default 1)
// With pos=<FEN> the exact position is searched instead, and hold does not apply.
// The ply stored for a game is the first ply of the first run that matches, so the game opens at that position.

struct Pattern {
    bool use_key = false;
    uint64_t key = 0;
    bool use_mat = false;
    uint8_t lo[2][5] = {}, hi[2][5] = {};   // [color][Q R B N P]
    bool use_pawns = false;
    Bitboard req[2] = {0, 0}, none[2] = {0, 0};   // required pawns / squares without a pawn of that colour
    bool use_pcs = false;
    Bitboard preq[2][7] = {};   // required pieces [color][piece type] (pawns go to req)
    Bitboard empty = 0;         // squares that must be empty
    bool exact = false, rev = false;
    int hold = 1;
    std::string id;   // canonical text of the pattern (cache key)
    std::string fen;  // the searched position (pos=), which lets the cached search stop early

    bool active() const { return use_key || use_mat || use_pawns || use_pcs; }

    bool side_match(const Position& p, bool swapped) const {
        static constexpr PieceType order[5] = {QUEEN, ROOK, BISHOP, KNIGHT, PAWN};
        if (use_mat) {
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 5; ++k) {
                    // swapped: the white ranges are checked against Black's pieces and vice versa
                    int n = Bitboards::popcount(p.pieces(Color(swapped ? 1 - c : c), order[k]));
                    if (n < lo[c][k] || n > hi[c][k]) return false;
                }
        }
        if (use_pawns) {
            Bitboard wp = p.pieces(WHITE, PAWN), bp = p.pieces(BLACK, PAWN);
            Bitboard rw = req[WHITE], rb = req[BLACK], nw = none[WHITE], nb = none[BLACK];
            if (swapped) { rw = flip_bb(req[BLACK]); rb = flip_bb(req[WHITE]); nw = flip_bb(none[BLACK]); nb = flip_bb(none[WHITE]); }
            if ((wp & rw) != rw || (bp & rb) != rb) return false;
            if ((wp & nw) || (bp & nb)) return false;
            if (exact && (wp != rw || bp != rb)) return false;
        }
        if (use_pcs) {
            if (p.pieces() & (swapped ? flip_bb(empty) : empty)) return false;
            for (int c = 0; c < 2; ++c)
                for (int t = KNIGHT; t <= KING; ++t) {
                    // swapped: Black's pieces are checked against White's required ones, mirrored, and vice versa
                    const Bitboard r = swapped ? flip_bb(preq[1 - c][t]) : preq[c][t];
                    if (r && (p.pieces(Color(c), PieceType(t)) & r) != r) return false;
                }
        }
        return true;
    }
    bool match(const Position& p) const {
        if (use_key && p.key() != key) return false;
        if (!use_mat && !use_pawns && !use_pcs) return true;
        return side_match(p, false) || (rev && side_match(p, true));
    }
    static Bitboard flip_bb(Bitboard b) {   // mirror top to bottom (a1 <-> a8)
        Bitboard r = 0;
        for (int rank = 0; rank < 8; ++rank) r |= ((b >> (8 * rank)) & 0xFFULL) << (8 * (7 - rank));
        return r;
    }
};

bool parse_range(std::string_view f, uint8_t& lo, uint8_t& hi) {
    lo = 0; hi = 15;
    if (f.empty()) return true;
    auto num = [](std::string_view x, uint8_t& v) {
        if (x.empty() || x.size() > 2) return false;
        int n = 0;
        for (char c : x) { if (c < '0' || c > '9') return false; n = n * 10 + (c - '0'); }
        if (n > 15) return false;
        v = uint8_t(n);
        return true;
    };
    size_t dash = f.find('-');
    if (dash == std::string_view::npos) { if (!num(f, lo)) return false; hi = lo; return true; }
    if (!num(f.substr(0, dash), lo) || !num(f.substr(dash + 1), hi)) return false;
    return lo <= hi;
}

// Builds the pattern from the filter values. Returns false with a message for malformed input.
bool parse_pattern(const std::unordered_map<std::string, std::string>& flt, Pattern& pat, std::string& err) {
    auto get = [&](const char* k) -> std::string { auto it = flt.find(k); return it == flt.end() ? std::string() : it->second; };
    pat = Pattern{};
    const std::string fen = get("pos"), mat = get("mat"), pawns = get("pawns"), pcs = get("pcs");
    if (!fen.empty()) {
        Position target;
        if (!set_normalized(target, fen)) { err = "Invalid FEN"; return false; }
        pat.use_key = true;
        pat.key = target.key();
        pat.fen = target.to_fen();
    }
    if (!mat.empty()) {
        std::vector<std::string_view> fields;
        std::string_view rest = mat;
        while (true) {
            size_t c = rest.find(',');
            fields.push_back(rest.substr(0, c));
            if (c == std::string_view::npos) break;
            rest.remove_prefix(c + 1);
        }
        if (fields.size() != 10) { err = "Invalid material pattern"; return false; }
        for (int i = 0; i < 10; ++i)
            if (!parse_range(fields[i], pat.lo[i / 5][i % 5], pat.hi[i / 5][i % 5])) { err = "Invalid material pattern"; return false; }
        for (int i = 0; i < 10; ++i) if (pat.lo[i / 5][i % 5] != 0 || pat.hi[i / 5][i % 5] != 15) pat.use_mat = true;
    }
    if (!pawns.empty()) {
        int rank = 7, file = 0;
        for (char c : pawns) {
            if (c == '/') {
                if (file != 8 || rank == 0) { err = "Invalid pawn structure"; return false; }
                --rank; file = 0;
                continue;
            }
            if (c >= '1' && c <= '8') { file += c - '0'; if (file > 8) { err = "Invalid pawn structure"; return false; } continue; }
            if (file >= 8) { err = "Invalid pawn structure"; return false; }
            Bitboard sq = 1ULL << (rank * 8 + file);
            if ((c == 'P' || c == 'p') && (rank == 0 || rank == 7)) { err = "A pawn cannot stand on the first or last rank"; return false; }
            if (c == 'P') pat.req[WHITE] |= sq;
            else if (c == 'p') pat.req[BLACK] |= sq;
            else if (c == 'X') pat.none[WHITE] |= sq;
            else if (c == 'x') pat.none[BLACK] |= sq;
            else if (c == 'o') { pat.none[WHITE] |= sq; pat.none[BLACK] |= sq; }
            else { err = "Invalid pawn structure"; return false; }
            ++file;
        }
        if (rank != 0 || file != 8) { err = "Invalid pawn structure"; return false; }
        pat.exact = get("pexact") == "1";
        pat.use_pawns = pat.req[WHITE] || pat.req[BLACK] || pat.none[WHITE] || pat.none[BLACK] || pat.exact;
    }
    if (!pcs.empty()) {
        int rank = 7, file = 0;
        Bitboard seen = pat.req[WHITE] | pat.req[BLACK];   // squares that already have a pawn from the pawn structure
        for (char c : pcs) {
            if (c == '/') {
                if (file != 8 || rank == 0) { err = "Invalid piece placement"; return false; }
                --rank; file = 0;
                continue;
            }
            if (c >= '1' && c <= '8') { file += c - '0'; if (file > 8) { err = "Invalid piece placement"; return false; } continue; }
            if (file >= 8) { err = "Invalid piece placement"; return false; }
            const Bitboard sq = 1ULL << (rank * 8 + file);
            ++file;
            if (c == 'o') { pat.empty |= sq; continue; }
            static constexpr const char* kinds = "PNBRQK";
            const char u = (c >= 'a' && c <= 'z') ? char(c - 32) : c;
            const char* k = u ? std::strchr(kinds, u) : nullptr;
            if (!k) { err = "Invalid piece placement: use K Q R B N P (lower case for Black), o or digits"; return false; }
            const Color col = (c >= 'a' && c <= 'z') ? BLACK : WHITE;
            const PieceType t = PieceType(PAWN + int(k - kinds));
            if ((seen & sq) && !(t == PAWN && (pat.req[col] & sq))) { err = "The piece placement contradicts the pawn structure"; return false; }
            if (t == PAWN) {
                if (rank == 0 || rank == 7) { err = "A pawn cannot stand on the first or last rank"; return false; }
                if (pat.none[col] & sq) { err = "The piece placement contradicts the pawn structure"; return false; }
                pat.req[col] |= sq;
                pat.use_pawns = true;
            } else {
                pat.preq[col][t] |= sq;
            }
            seen |= sq;
        }
        if (rank != 0 || file != 8) { err = "Invalid piece placement"; return false; }
        if (pat.empty & (pat.req[WHITE] | pat.req[BLACK])) { err = "The piece placement contradicts the pawn structure"; return false; }
        for (int c = 0; c < 2; ++c) {
            if (Bitboards::popcount(pat.preq[c][KING]) > 1) { err = "A side has only one king"; return false; }
            for (int t = KNIGHT; t <= KING; ++t) if (pat.preq[c][t]) pat.use_pcs = true;
        }
        if (pat.empty) pat.use_pcs = true;
    }
    pat.rev = get("rev") == "1";
    pat.hold = pat.use_key ? 1 : std::clamp(to_int(get("hold"), 1), 1, 60);
    if (pat.active())
        pat.id = fen + '|' + mat + '|' + pawns + '|' + get("pexact") + '|' + get("rev") + '|' + std::to_string(pat.hold) + '|' + pcs;
    return true;
}

// ------------------------------------------------------------------ annotation and move searches
//
//   text=<words>     every word occurs in the comments of the game, main line and variations. Commands such as
//                    [%clk ...] are not text. Letters are folded as in the quick search.
//   nag=<n,n,...>    the game has one of these annotations: move symbols $1 ! $2 ? $3 !! $4 ?? $5 !? $6 ?!, and the
//                    evaluation symbols $10 = $13 ∞ $14 ⩲ $15 ⩱ $16 ± $17 ∓ $18 +- $19 -+ (written as $n, as a suffix
//                    on the move, or as a separate sign)
//   man=<piece><sq>-<sq>[-<sq>...]   a manoeuvre: one piece visits these squares in the main line, move by move, with
//                    other moves allowed in between. Upper-case piece = White, lower-case = Black: Nd2-f1-g3,
//                    nb8-d7-f8. P / p for pawns. Castling moves the king and the rook: Ke1-g1, Rh1-f1-e1.
//   sac=<n>          a sacrifice in the main line. A side gives up at least n pawns' worth of material (2 the exchange,
//                    3 a piece, 5 a rook; P 1, N/B 3, R 5, Q 9), the opponent takes it at once, the side is still down by
//                    that much 2 to 4 moves later, and it does not lose the game. This is a rule of thumb without an
//                    engine, so an exchange lost by oversight in a drawn game counts too.
//   cql=<query>      a position query in a subset of CQL (posquery.hpp, docs/QUERY.md) that holds in a position of the
//                    main line. A query with a mistake gives the error "query <what> <character,
//                    from 1> <word>", with what = unexpected, end, unknown, unsupported, set, number, complex or empty.
// All given parts must hold. The stored ply, at which the game opens, is where the manoeuvre starts or the sacrifice
// is played, otherwise where the first comment or annotation was found or the query holds first.

// Strategic themes (filter keys "theme=<name>" and "tside=w|b"), found in the main line without an engine:
//   kingside   an attack on a king on the f-h files: the attacker has its queen and at least 3 pieces hitting the
//              king's zone, or 2 pieces and 2 pawns advanced on the f-h files, for 4 positions in a row
//   minority   the minority attack: 2 pawns against 3 on the a-c files, where the side with 2 has its b-pawn on its
//              5th rank and the other side still has a c-pawn
//   space      a space advantage: pawns on the side's 5th or 6th rank on at least 2 of the c-f files while the
//              other side has none there, for 10 positions in a row
//   oppcastle  kings on opposite wings (one on the a-c files, the other on g-h, both on their first two ranks)
//              for 4 positions in a row
// All of them count only in the middlegame: from ply 12 on, while both sides have at least 14 points of pieces
// (Q 9, R 5, B/N 3).
constexpr const char* THEME_NAMES[] = {"kingside", "minority", "space", "oppcastle"};
constexpr int THEME_COUNT = int(sizeof(THEME_NAMES) / sizeof(THEME_NAMES[0]));

// ---- sacrifices and beauty stars ----
//
// Finds sacrifices without an engine, from the material balance (White minus Black, one value per position of the
// main line; Q 9, R 5, B/N 3, P 1). The side to move gives up at least `min_size` points, the opponent takes at once,
// and the side is still down by at least that much 2 to 4 moves later. If the game ends sooner, it counts only when
// the side won (a mating attack). A side that lost the game never sacrificed. The size is the smallest deficit in
// that window, so a piece that is partly given back does not count as a full piece.
struct Sac { int ply; int size; };

void find_sacrifices(const std::vector<int>& bal, bool start_white, int side, uint8_t result, int min_size,
                     std::vector<Sac>& out, bool first_only = false) {
    out.clear();
    const int last = int(bal.size()) - 1;
    for (int i = 0; i + 2 <= last; ++i) {
        const int sgn = (i % 2 == 0) == start_white ? 1 : -1;   // sign for the side to move at position i
        const bool white = sgn > 0;
        if (side >= 0 && side != (white ? int(WHITE) : int(BLACK))) continue;
        if (result == (white ? R_BLACK : R_WHITE)) continue;     // this side lost the game
        const int b0 = sgn * bal[size_t(i)];
        if (sgn * bal[size_t(i + 2)] > b0 - min_size) continue; // the opponent did not take it at once
        int lo = i + 4, hi = std::min(i + 8, last);
        if (lo > last) {                                         // the game ended soon after, as in a mating attack
            if (result != (white ? R_WHITE : R_BLACK)) continue;
            lo = i + 2; hi = last;
        }
        int worst = -1000;   // the smallest deficit in the window, relative to b0
        bool held = true;
        for (int j = lo; j <= hi && held; ++j) {
            const int d = sgn * bal[size_t(j)] - b0;
            held = d <= -min_size;
            worst = std::max(worst, d);
        }
        if (!held) continue;
        out.push_back({i, -worst});
        if (first_only) return;
        ++i;   // the opponent's next move belongs to this sacrifice and is not one of its own
    }
}

// Beauty points of a decisive game: for each sacrifice by the winner 2 (exchange), 3 (piece), 4 (rook) or 6 (queen or
// more), plus 3 for checkmate on the board, 2 for a win within 25 moves (1 within 30), and 2 when the winner was
// rated at least 100 below the loser. A game without a sacrifice by the winner gets nothing. 6 points give ★, 9 ★★,
// 12 ★★★.
constexpr int BEAUTY_STARS[3] = {6, 9, 12};
struct Beauty { int points = 0, stars = 0, first_sac = -1, sacs = 0; };

Beauty beauty_of(const std::vector<int>& bal, bool start_white, uint8_t result, bool mate, int plies,
                 uint16_t welo, uint16_t belo) {
    Beauty b;
    if (result != R_WHITE && result != R_BLACK) return b;
    const int winner = result == R_WHITE ? int(WHITE) : int(BLACK);
    std::vector<Sac> sacs;
    find_sacrifices(bal, start_white, winner, result, 2, sacs);
    if (sacs.empty()) return b;
    b.sacs = int(sacs.size());
    b.first_sac = sacs[0].ply;
    for (const Sac& s : sacs) b.points += s.size >= 9 ? 6 : s.size >= 5 ? 4 : s.size >= 3 ? 3 : 2;
    if (mate) b.points += 3;
    if (plies <= 50) b.points += 2;
    else if (plies <= 60) b.points += 1;
    const uint16_t we = winner == int(WHITE) ? welo : belo, them = winner == int(WHITE) ? belo : welo;
    if (we && them && we + 100 <= them) b.points += 2;
    for (int k = 0; k < 3; ++k) if (b.points >= BEAUTY_STARS[k]) b.stars = k + 1;
    return b;
}

// How much there is to see in a game, 0-100, for sorting a list: the beauty points, the lead changing hands, strong
// players, a win by the lower rated side, and a reasonable length. It is a rule of thumb without an engine; it finds
// lively games and does not say who played well. Short draws get 0.
int interest_of(const std::vector<int>& bal, const Beauty& b, uint8_t result, int plies, uint16_t welo, uint16_t belo) {
    const bool won = result == R_WHITE || result == R_BLACK;
    if (plies < 16 || (!won && plies < 50)) return 0;
    int v = std::min(40, 5 * b.points);
    // a side leads when it is at least two pawns up in four positions in a row; a later lead of the other side is a
    // change
    int lead = 0, changes = 0;
    for (size_t i = 3; i < bal.size(); ++i) {
        int low = bal[i], high = bal[i];
        for (size_t j = i - 3; j < i; ++j) { low = std::min(low, bal[j]); high = std::max(high, bal[j]); }
        const int now = low >= 2 ? 1 : high <= -2 ? -1 : 0;
        if (now && lead && now != lead) ++changes;
        if (now) lead = now;
    }
    v += std::min(16, 8 * changes);
    if (won) v += 8;
    if (welo && belo) {
        v += std::clamp(((welo + belo) / 2 - 2300) / 25, 0, 20);
        const int diff = result == R_WHITE ? belo - welo : result == R_BLACK ? welo - belo : 0;
        if (diff >= 100) v += diff >= 200 ? 10 : 6;
    }
    if (plies >= 50 && plies <= 140) v += 6;
    return std::min(v, 100);
}

bool is_mate(const Position& p) {
    if (!p.in_check()) return false;
    MoveList ml;
    MoveGen::generate_legal(p, ml);
    return ml.empty();
}

struct MoveQuery {
    std::vector<std::string> words;          // folded search words
    std::vector<int> nags;
    unsigned critical = 0;          // critical positions (CRITICAL_NAMES), bit i for name i
    bool use_man = false;
    Color man_color = WHITE;
    PieceType man_piece = NO_PIECE_TYPE;
    std::vector<Square> man_sq;
    int sac = 0;
    int theme = 0;                  // strategic theme (THEME_NAMES index + 1), 0: none
    int theme_side = -1;            // the side that carries the theme out (WHITE / BLACK), -1: either
    int beauty = 0;                 // at least this many beauty stars (1-3), 0: any game
    std::shared_ptr<const PosQuery> query;   // a position query, see posquery.hpp
    std::string id;

    bool use_text() const { return !words.empty() || !nags.empty() || critical; }
    bool interest = false;          // score every game instead of searching (see interest_of)
    bool use_moves() const { return interest || use_man || sac > 0 || theme > 0 || beauty > 0 || query; }
    bool active() const { return use_text() || use_moves(); }
};

// Annotation signs written as text, and their NAG numbers
constexpr std::pair<std::string_view, int> GLYPHS[] = {
    {"!", 1}, {"?", 2}, {"!!", 3}, {"??", 4}, {"!?", 5}, {"?!", 6}, {"=", 10}, {"\xE2\x88\x9E", 13},
    {"+=", 14}, {"+/=", 14}, {"\xE2\xA9\xB2", 14}, {"=+", 15}, {"=/+", 15}, {"\xE2\xA9\xB1", 15},
    {"+/-", 16}, {"\xC2\xB1", 16}, {"-/+", 17}, {"\xE2\x88\x93", 17}, {"+-", 18}, {"-+", 19}};
int glyph_nag(std::string_view t) {
    for (const auto& [g, n] : GLYPHS) if (t == g) return n;
    return 0;
}

// Critical positions, marked with "[%crit opening]" in the comment after a move
constexpr std::string_view CRITICAL_NAMES[] = {"opening", "middlegame", "endgame"};
constexpr std::string_view CRITICAL_COMMAND = "[%crit ";
// The bits of the marks in a comment
unsigned critical_marks(std::string_view c) {
    unsigned bits = 0;
    for (size_t at = c.find(CRITICAL_COMMAND); at != std::string_view::npos; at = c.find(CRITICAL_COMMAND, at + 1)) {
        std::string_view rest = c.substr(at + CRITICAL_COMMAND.size());
        rest = rest.substr(0, rest.find(']'));
        for (size_t k = 0; k < std::size(CRITICAL_NAMES); ++k) if (rest == CRITICAL_NAMES[k]) bits |= 1u << k;
    }
    return bits;
}

bool parse_square(std::string_view s, Square& sq) {
    if (s.size() != 2 || s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8') return false;
    sq = make_square(File(s[0] - 'a'), Rank(s[1] - '1'));
    return true;
}

bool parse_move_query(const std::unordered_map<std::string, std::string>& flt, MoveQuery& q, std::string& err) {
    auto get = [&](const char* k) -> std::string { auto it = flt.find(k); return it == flt.end() ? std::string() : it->second; };
    q = MoveQuery{};
    const std::string text = get("text"), nag = get("nag"), man = get("man"), sac = get("sac");
    {
        std::istringstream ss(fold(text));
        std::string w;
        while (ss >> w) if (std::find(q.words.begin(), q.words.end(), w) == q.words.end()) q.words.push_back(w);
    }
    if (!nag.empty()) {
        std::string_view rest = nag;
        while (!rest.empty()) {
            size_t c = rest.find(',');
            std::string_view f = rest.substr(0, c);
            if (!f.empty() && f[0] == '$') f.remove_prefix(1);
            int n = to_int(f, -1);
            if (n <= 0 || n > 255) n = glyph_nag(f);
            if (n <= 0) { err = "Invalid annotation symbol"; return false; }
            q.nags.push_back(n);
            if (c == std::string_view::npos) break;
            rest.remove_prefix(c + 1);
        }
    }
    const std::string crit = get("crit");
    for (std::string_view rest = crit; !rest.empty();) {
        const size_t c = rest.find(',');
        const auto* name = std::find(std::begin(CRITICAL_NAMES), std::end(CRITICAL_NAMES), rest.substr(0, c));
        if (name == std::end(CRITICAL_NAMES)) { err = "Unknown critical position (opening, middlegame, endgame)"; return false; }
        q.critical |= 1u << (name - std::begin(CRITICAL_NAMES));
        rest.remove_prefix(c == std::string_view::npos ? rest.size() : c + 1);
    }
    if (!man.empty()) {
        static const std::string letters = "PNBRQK";
        const char pc = man[0];
        const size_t k = letters.find(char(std::toupper(static_cast<unsigned char>(pc))));
        if (k == std::string::npos) { err = "A manoeuvre starts with a piece letter (K Q R B N P; lower case for Black)"; return false; }
        q.man_piece = PieceType(PAWN + int(k));
        q.man_color = std::isupper(static_cast<unsigned char>(pc)) ? WHITE : BLACK;
        std::string_view rest = std::string_view(man).substr(1);
        while (!rest.empty()) {
            size_t c = rest.find('-');
            Square sq;
            if (!parse_square(rest.substr(0, c), sq)) { err = "Invalid manoeuvre: squares like d2-f1-g3"; return false; }
            q.man_sq.push_back(sq);
            if (c == std::string_view::npos) break;
            rest.remove_prefix(c + 1);
        }
        if (q.man_sq.size() < 2 || q.man_sq.size() > 12) { err = "A manoeuvre needs 2 to 12 squares"; return false; }
        for (size_t i = 1; i < q.man_sq.size(); ++i)
            if (q.man_sq[i] == q.man_sq[i - 1]) { err = "Invalid manoeuvre: a square repeats"; return false; }
        q.use_man = true;
    }
    if (!sac.empty()) {
        q.sac = to_int(sac, 0);
        if (q.sac < 1 || q.sac > 20) { err = "Invalid sacrifice size"; return false; }
    }
    if (const std::string th = get("theme"); !th.empty()) {
        for (int i = 0; i < THEME_COUNT; ++i) if (th == THEME_NAMES[i]) q.theme = i + 1;
        if (!q.theme) { err = "Unknown theme"; return false; }
        const std::string sd = get("tside");
        q.theme_side = sd == "w" ? int(WHITE) : sd == "b" ? int(BLACK) : -1;
    }
    if (const std::string bt = get("beauty"); !bt.empty()) {
        q.beauty = to_int(bt, 0);
        if (q.beauty < 1 || q.beauty > 3) { err = "Invalid beauty mark (1 to 3 stars)"; return false; }
    }
    const std::string cql = get("cql");
    if (!cql.empty()) {
        QueryError e;
        q.query = PosQuery::parse(cql, e, fold);
        if (!q.query) { err = e.text(); return false; }
    }
    std::string nags_txt;
    for (int n : q.nags) nags_txt += std::to_string(n) + ',';
    if (q.active()) {
        std::string w;
        for (const auto& x : q.words) w += x + ' ';
        q.id = w + '|' + nags_txt + '|' + man + '|' + std::to_string(q.sac) + '|' + std::to_string(q.theme) + '|' + std::to_string(q.theme_side) + '|' + std::to_string(q.beauty) + '|' + std::to_string(q.critical) + '|' + cql;
    }
    return true;
}

// A quick look before the text is parsed: false when none of the wanted signs can be in it, as "$3" or written out
bool may_have_nag(std::string_view text, const std::vector<int>& nags) {
    auto wanted = [&](int v) { return std::find(nags.begin(), nags.end(), v) != nags.end(); };
    for (size_t at = text.find('$'); at != std::string_view::npos; at = text.find('$', at + 1))
        if (wanted(to_int(text.substr(at + 1, 12), 0))) return true;
    for (const auto& [g, n] : GLYPHS) if (wanted(n) && text.find(g) != std::string_view::npos) return true;
    return false;
}

// Searches the comments and annotations of a game's text. Returns the ply of the first hit (for a variation, the
// position it branches from), or -1 when the game does not have everything asked for.
int scan_annotations(std::string_view text, const MoveQuery& q) {
    if (!q.words.empty() && text.find_first_of("{;") == std::string_view::npos) return -1;   // no comment, no words
    if (q.critical && text.find(CRITICAL_COMMAND) == std::string_view::npos) return -1;
    size_t i = 0, n = text.size();
    while (i < n) {
        size_t e = text.find('\n', i);
        if (e == std::string_view::npos) e = n;
        std::string_view line = text.substr(i, e - i);
        if (is_tag_line(line) || line.find_first_not_of(" \t\r") == std::string_view::npos) { i = e + 1; continue; }
        break;
    }
    if (!q.nags.empty() && !may_have_nag(text.substr(std::min(i, n)), q.nags)) return -1;
    std::vector<int> word_ply(q.words.size(), -1);
    int nag_ply = q.nags.empty() ? 0 : -1, crit_ply = q.critical ? -1 : 0;
    int depth = 0, ply = 0;
    auto here = [&]() { return depth ? std::max(0, ply - 1) : ply; };
    auto note_nag = [&](int v) {
        if (nag_ply < 0 && v > 0 && std::find(q.nags.begin(), q.nags.end(), v) != q.nags.end()) nag_ply = here();
    };
    auto comment = [&](std::string_view c) {
        if (crit_ply < 0 && (critical_marks(c) & q.critical)) crit_ply = here();
        if (q.words.empty()) return;
        std::string t;   // the comment without [%...] commands
        for (size_t k = 0; k < c.size(); ++k) {
            if (c[k] == '[' && k + 1 < c.size() && c[k + 1] == '%') { size_t e = c.find(']', k); if (e == std::string_view::npos) break; k = e; t += ' '; continue; }
            t += c[k];
        }
        const std::string f = fold(t);
        for (size_t w = 0; w < q.words.size(); ++w)
            if (word_ply[w] < 0 && f.find(q.words[w]) != std::string::npos) word_ply[w] = here();
    };
    std::string tok;
    auto flush = [&]() -> bool {
        if (tok.empty()) return true;
        std::string t;
        t.swap(tok);
        if (t[0] == '$') { note_nag(to_int(std::string_view(t).substr(1), 0)); return true; }
        if (int g = glyph_nag(t)) { note_nag(g); return true; }
        drop_number(t);
        if (t.find_first_not_of("0123456789") == std::string::npos) return true;   // also an empty rest
        if (t == "1-0" || t == "0-1" || t == "1/2-1/2" || t == "*") return depth > 0;
        size_t g = t.size();
        while (g > 0 && (t[g - 1] == '!' || t[g - 1] == '?')) --g;
        std::string suffix = t.substr(g);
        if (g == 0 || between_moves(std::string_view(t).substr(0, g))) return true;
        if (!depth) ++ply;
        if (!suffix.empty()) note_nag(glyph_nag(suffix));
        return true;
    };
    for (; i < n; ++i) {
        char c = text[i];
        if (c == '{') {
            if (!flush()) break;
            size_t e = text.find('}', i);
            if (e == std::string_view::npos) e = n;
            comment(text.substr(i + 1, e - i - 1));
            i = e;
            continue;
        }
        if (c == ';') {
            if (!flush()) break;
            size_t e = text.find('\n', i);
            if (e == std::string_view::npos) e = n;
            comment(text.substr(i + 1, e - i - 1));
            i = e;
            continue;
        }
        if (c == '(') { if (!flush()) break; ++depth; continue; }
        if (c == ')') { if (!flush()) break; if (depth) --depth; continue; }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { if (!flush()) break; continue; }
        if (c == '$' && !flush()) break;   // "Nf3$1"
        tok += c;
    }
    flush();
    if (nag_ply < 0 || crit_ply < 0) return -1;
    int first = q.nags.empty() ? -1 : nag_ply;
    if (q.critical && (first < 0 || crit_ply < first)) first = crit_ply;
    for (int w : word_ply) { if (w < 0) return -1; if (first < 0 || w < first) first = w; }
    return std::max(first, 0);
}

// Looks for a manoeuvre, a sacrifice or a theme in the main line. Fed one move at a time with the position before it.
struct MoveScan {
    const MoveQuery& q;
    uint8_t result;
    int man_at = -1, man_start = -1, man_found = -1;
    std::vector<int> bal;          // material balance (White minus Black) of every position of the main line
    explicit MoveScan(const MoveQuery& query, uint8_t res) : q(query), result(res) {}

    static int material(const Position& p, Color c) {
        return Bitboards::popcount(p.pieces(c, PAWN)) + 3 * Bitboards::popcount(p.pieces(c, KNIGHT, BISHOP))
             + 5 * Bitboards::popcount(p.pieces(c, ROOK)) + 9 * Bitboards::popcount(p.pieces(c, QUEEN));
    }
    void position(const Position& p) {
        if (q.sac || q.beauty || q.interest) bal.push_back(material(p, WHITE) - material(p, BLACK));
        if (q.theme && theme_found < 0) theme_step(p);
        ++pos_i;
    }
    // ---- strategic themes ----
    int pos_i = 0, theme_found = -1;
    int run[2] = {0, 0}, run_start[2] = {-1, -1};
    static int piece_pts(const Position& p, Color c) {
        return 9 * Bitboards::popcount(p.pieces(c, QUEEN)) + 5 * Bitboards::popcount(p.pieces(c, ROOK))
             + 3 * Bitboards::popcount(p.pieces(c, KNIGHT, BISHOP));
    }
    // On how many of the files c-f the side has a pawn on its 5th or 6th rank. A pawn further up is a passed pawn,
    // not space.
    static int space_of(const Position& p, Color c) {
        int s = 0;
        for (File f = FILE_C; f <= FILE_F; f = File(f + 1))
            for (Bitboard b = p.pieces(c, PAWN) & Bitboards::file_bb(f); b; ) {
                const Rank r = relative_rank(c, Bitboards::pop_lsb(b));
                if (r == RANK_5 || r == RANK_6) { ++s; break; }
            }
        return s;
    }
    static bool kingside_attack(const Position& p, Color us) {
        const Color them = ~us;
        const Square ksq = p.king_square(them);
        if (file_of(ksq) < FILE_F || !p.pieces(us, QUEEN)) return false;
        Bitboard zone = Bitboards::KingAttacks[ksq] | (Bitboard(1) << ksq);
        zone |= them == WHITE ? (zone << 8) : (zone >> 8);   // one more rank, towards the attacker
        int n = 0;   // pieces that attack a square of the zone
        for (Bitboard b = p.pieces(us, KNIGHT); b; ) if (Bitboards::knight_attacks_bb(Bitboards::pop_lsb(b)) & zone) ++n;
        for (Bitboard b = p.pieces(us, BISHOP, QUEEN), rq = p.pieces(us, ROOK, QUEEN), all = b | rq; all; ) {
            const Square sq = Bitboards::pop_lsb(all);
            const Bitboard one = Bitboard(1) << sq;
            if (((b & one) && (Bitboards::bishop_attacks_bb(sq, p.pieces()) & zone)) || ((rq & one) && (Bitboards::rook_attacks_bb(sq, p.pieces()) & zone))) ++n;
        }
        if (n >= 3) return true;
        if (n < 2) return false;
        int storm = 0;
        for (Bitboard b = p.pieces(us, PAWN) & (Bitboards::FileFBB | Bitboards::FileGBB | Bitboards::FileHBB); b; ) {
            const Square sq = Bitboards::pop_lsb(b);
            if (relative_rank(us, sq) >= RANK_5) ++storm;
        }
        return storm >= 2;
    }
    static bool minority_attack(const Position& p, Color us) {
        const Color them = ~us;
        const Bitboard qs = Bitboards::FileABB | Bitboards::FileBBB | Bitboards::FileCBB;
        if (Bitboards::popcount(p.pieces(us, PAWN) & qs) != 2 || Bitboards::popcount(p.pieces(them, PAWN) & qs) != 3) return false;
        if (!(p.pieces(them, PAWN) & Bitboards::FileCBB)) return false;
        for (Bitboard b = p.pieces(us, PAWN) & Bitboards::FileBBB; b; ) {
            const Square sq = Bitboards::pop_lsb(b);
            if (relative_rank(us, sq) >= RANK_5) return true;
        }
        return false;
    }
    void theme_step(const Position& p) {
        const bool middlegame = pos_i >= 12 && piece_pts(p, WHITE) >= 14 && piece_pts(p, BLACK) >= 14;
        const int need = q.theme == 1 ? 4 : q.theme == 2 ? 1 : q.theme == 3 ? 10 : 4;
        for (Color c : {WHITE, BLACK}) {
            bool on = false;
            if (middlegame && (q.theme_side < 0 || q.theme_side == int(c) || q.theme == 4)) {
                switch (q.theme) {
                    case 1: on = kingside_attack(p, c); break;
                    case 2: on = minority_attack(p, c); break;
                    case 3: on = space_of(p, c) >= 2 && space_of(p, ~c) == 0; break;
                    case 4: {
                        if (c == BLACK) break;   // opposite castling is the same for both sides, so test it once
                        const Square wk = p.king_square(WHITE), bk = p.king_square(BLACK);
                        const bool back = relative_rank(WHITE, wk) <= RANK_2 && relative_rank(BLACK, bk) <= RANK_2;
                        on = back && ((file_of(wk) <= FILE_C && file_of(bk) >= FILE_G) || (file_of(bk) <= FILE_C && file_of(wk) >= FILE_G));
                        break;
                    }
                    default: break;
                }
            }
            if (on) { if (!run[c]++) run_start[c] = pos_i; } else run[c] = 0;
            if (run[c] >= need) { theme_found = run_start[c]; return; }
        }
    }
    bool done() const { return !q.interest && !q.sac && !q.beauty && (!q.use_man || man_found >= 0) && (!q.theme || theme_found >= 0); }
    // Move m is played from p at ply `ply` (the number of plies before it).
    void move(const Position& p, Move m, int ply) {
        if (!q.use_man || man_found >= 0) return;
        const Color us = p.side_to_move();
        Square from = m.from_sq(), to = m.to_sq();
        if (m.type_of() == CASTLING && us == q.man_color) {      // written as the king taking its rook; both of them move
            const bool rook = q.man_piece == ROOK, short_side = to > from;
            if (rook) from = to;
            to = make_square(rook ? (short_side ? FILE_F : FILE_D) : (short_side ? FILE_G : FILE_C), rank_of(from));
        }
        const auto& sq = q.man_sq;
        if (man_at >= 0) {
            if (us == q.man_color && from == sq[size_t(man_at)]) {
                if (to != sq[size_t(man_at) + 1]) man_at = -1;
                else if (++man_at == int(sq.size()) - 1) { man_found = man_start; return; }
                else return;
            } else if (us != q.man_color && to == sq[size_t(man_at)] && m.type_of() != CASTLING) man_at = -1;   // the piece was captured
        }
        if (man_at < 0 && us == q.man_color && from == sq[0] && to == sq[1]) {
            const Piece pc = p.piece_on(from);
            if (pc != NO_PIECE && type_of(pc) == q.man_piece && color_of(pc) == us) {
                man_start = ply;
                man_at = 1;
                if (sq.size() == 2) man_found = ply;
            }
        }
    }
    // After the main line: the ply of the first sacrifice, or -1
    int sacrifice() const {
        std::vector<Sac> v;
        find_sacrifices(bal, start_white, -1, result, q.sac, v, true);
        return v.empty() ? -1 : v[0].ply;
    }
    bool start_white = true;
};

// ------------------------------------------------------------------ database

// Style counts for a group of games: one player, or the whole database as the baseline (see cmd_style)
struct StyleCount {
    uint32_t n = 0, w = 0, d = 0, l = 0, dec_n = 0, draw_n = 0, short_dec = 0, short_draw = 0;
    uint64_t dec_plies = 0, draw_plies = 0;
    uint32_t sac_own = 0, sac_opp = 0, opp_castle = 0, ks_own = 0, ks_opp = 0, queens_early = 0, eg_n = 0, eg_score2 = 0, eg_known = 0;
    void add(const StyleCount& o) {
        n += o.n; w += o.w; d += o.d; l += o.l; dec_n += o.dec_n; draw_n += o.draw_n; short_dec += o.short_dec;
        short_draw += o.short_draw; dec_plies += o.dec_plies; draw_plies += o.draw_plies; sac_own += o.sac_own;
        sac_opp += o.sac_opp; opp_castle += o.opp_castle; ks_own += o.ks_own; ks_opp += o.ks_opp;
        queens_early += o.queens_early; eg_n += o.eg_n; eg_score2 += o.eg_score2; eg_known += o.eg_known;
    }
    double pct(uint32_t x) const { return n ? 100.0 * x / n : 0; }
};


// Reads the texts of games that follow each other in a file. One read fetches the next 64 KB, where a stream that is
// moved to every game fetches the same parts again and again. A text is valid until the next call.
class GameReader {
public:
    explicit GameReader(const std::string& path) {
        if (path.empty()) return;
        in_.rdbuf()->pubsetbuf(nullptr, 0);
        in_.open(upath(path), std::ios::binary);
    }
    std::string_view get(uint64_t off, uint32_t len) {
        if (off < at_ || off + len > at_ + block_.size()) {
            block_.resize(std::max<size_t>(len, size_t(64) << 10));
            at_ = off;
            in_.clear();
            in_.seekg(std::streamoff(off));
            in_.read(block_.data(), std::streamsize(block_.size()));
            block_.resize(size_t(std::max<std::streamsize>(in_.gcount(), 0)));
        }
        return std::string_view(block_.data(), block_.size()).substr(size_t(off - at_), len);
    }
private:
    std::ifstream in_;
    std::vector<char> block_;
    uint64_t at_ = 0;
};

class Database {
public:
    explicit Database(std::ostream& out) : out_(out) {}
    ~Database() { stop_tree(); }

    void handle(const std::string& line);
    bool quit = false;
    void run(std::istream& in);

private:
    // output
    std::ostream& out_;
    // Set while the change journal is replayed: those commands answer nobody. Only for the thread of the commands, so that
    // the news of the tree thread still arrives.
    static inline thread_local bool mute_ = false;
    void emit(const std::string& s) {
        if (mute_) return;
        std::lock_guard<std::recursive_mutex> lk(rs::io_mutex());
        out_ << s << '\n';
        out_.flush();
        // Nobody reads the answers any more. Where that does not end the program (Windows), the work stops as by "cancel".
        if (!out_ && can_stop_) stop_ = true;
    }
    void reply(long id, const std::string& type, std::initializer_list<std::string> fields) {
        std::string s = std::to_string(id) + '\t' + type;
        for (const auto& f : fields) { s += '\t'; s += f; }
        emit(s);
    }
    void end_ok(long id, const std::string& info = "") { reply(id, "end", {"ok", info}); }
    void end_err(long id, const std::string& msg) { reply(id, "end", {"err", clean_field(msg)}); }

    // data
    std::string path_;
    Pool pool_;
    Charset charset_ = Charset::Western;   // of the text in the file that is not UTF-8
    std::vector<Game> games_;
    std::vector<std::string> overlays_;
    std::vector<uint32_t> view_;
    static constexpr int NO_HIT = INT32_MIN;
    std::vector<int32_t> pos_plies_;   // position filter: for each game the first ply that matches, or NO_HIT
    std::string pos_id_;          // the pattern for which pos_plies_ was computed
    bool pos_active_ = false;
    std::vector<int32_t> move_plies_;  // annotation / move search: for each game the ply of the hit, or NO_HIT
    std::string move_id_;
    bool move_active_ = false;
    std::string sort_col_ = "n";
    int sort_dir_ = 1;
    std::string chunk_;
    std::unordered_map<std::string, std::string> filter_;
    std::vector<uint8_t> interest_;   // interest_of for each game; empty until the list is sorted by it
    PuzzleSet puzzles_;
    Book::PolyglotBook book_;   // the opening book being viewed or edited
    void cmd_book(long id, const std::string& cmd, const std::vector<std::string>& a);
    void cmd_mkbook(long id, const std::vector<std::string>& a);
    void cmd_puzzles(long id, const std::string& cmd, const std::vector<std::string>& a);

    // tree (background)
    std::shared_ptr<Tree> tree_;
    std::mutex tree_mx_;
    std::thread tree_thread_;
    std::atomic<bool> tree_cancel_{false};
    std::atomic<bool> tree_ready_{false};
    int tree_plies_ = 30;
    std::shared_ptr<MoveCache> cache_;   // guarded by tree_mx_; it is there before the tree is
    std::atomic<bool> lines_read_{true};       // the tree thread has read the main lines, or has ended without them
    std::vector<uint32_t> replaced_;           // games whose moves may differ from the cache
    std::shared_ptr<const MoveCache> moves(size_t games_to_read);
    std::vector<uint16_t> read_line(const Game& g, bool& cut) const;

    // Requests that are read but not answered yet, see run() and "cancel"
    struct Cancelled {};
    std::mutex queue_mx_;
    std::condition_variable queue_cv_;
    std::deque<std::pair<long, std::string>> queue_;
    size_t queue_bytes_ = 0;
    std::unordered_set<long> dropped_;         // cancelled before their turn came
    long current_ = 0;
    bool input_ended_ = false;
    std::atomic<bool> can_stop_{false};        // the current request may be cut short
    std::atomic<bool> stop_{false};            // the current request was cancelled
    void read_input(std::istream& in);
    void watch(std::vector<std::thread>& th, const std::atomic<uint32_t>& done, uint32_t n, const char* what);

    // Index cache (see "index cache" below): the folder set by "cachedir", the cache file that belongs to the open
    // PGN, and whether that file is up to date
    std::string cache_dir_;
    std::string cache_file_;
    std::atomic<bool> index_written_{false};
    bool load_index_cache(const std::string& path);

    // commands
    void cmd_open(long id, const std::vector<std::string>& a);
    void cmd_filter(long id, const std::vector<std::string>& a);
    void cmd_sort(long id, const std::vector<std::string>& a);
    void cmd_rows(long id, const std::vector<std::string>& a);
    void cmd_game(long id, const std::vector<std::string>& a);
    void cmd_tree(long id, const std::vector<std::string>& a);
    void cmd_theory(long id, const std::vector<std::string>& a);
    void cmd_players(long id, const std::vector<std::string>& a);
    void cmd_report(long id, const std::vector<std::string>& a);
    void cmd_openrep(long id, const std::vector<std::string>& a);
    void cmd_similar(long id, const std::vector<std::string>& a);
    void cmd_style(long id, const std::vector<std::string>& a);
    void cmd_events(long id, const std::vector<std::string>& a);
    struct IndexRow {
        uint32_t n = 0, res[4] = {}, rated = 0;
        uint64_t elo = 0;
        int first = 0, last = 0;
        std::string code;
        void add(const Game& g) {
            ++n;
            ++res[g.result & 3];
            for (const uint16_t e : {g.welo, g.belo}) if (e) { elo += e; ++rated; }
            if (g.year) { first = first ? std::min<int>(first, g.year) : g.year; last = std::max<int>(last, g.year); }
        }
        void add(const IndexRow& o) {
            n += o.n; rated += o.rated; elo += o.elo;
            for (int i = 0; i < 4; ++i) res[i] += o.res[i];
            if (o.first) { first = first ? std::min(first, o.first) : o.first; last = std::max(last, o.last); }
        }
    };
    void index_rows(long id, std::vector<IndexRow>& found, const std::vector<std::string>& a);
    void cmd_openings(long id, const std::vector<std::string>& a);
    void cmd_endings(long id, const std::vector<std::string>& a);
    void cmd_event(long id, const std::vector<std::string>& a);
    void cmd_dups(long id, const std::vector<std::string>& a);
    void cmd_putend(long id, const std::vector<std::string>& a);
    void cmd_delete(long id, const std::vector<std::string>& a, bool del);
    void cmd_append(long id, const std::vector<std::string>& a);
    void cmd_filecount(long id, const std::vector<std::string>& a);
    void cmd_cbimport(long id, const std::vector<std::string>& a);
    void cmd_tdstate(long id, const std::vector<std::string>& a);
    void cmd_tdupdate(long id, const std::vector<std::string>& a);
    void cmd_tdcount(long id, const std::vector<std::string>& a);
    void cmd_medals(long id, const std::vector<std::string>& a);
    void cmd_names(long id, const std::vector<std::string>& a);
    using NameGroup = std::vector<std::string>;   // the spelling to write, then the spellings it replaces
    void cmd_rename(long id, const std::vector<std::string>& a);
    void cmd_renameall(long id);
    void cmd_ecofill(long id);
    void cmd_settag(long id, const std::vector<std::string>& a);
    void set_tag(Game& g, const char* key, const std::string& value, std::ifstream* f = nullptr);
    void rename_groups(long id, const std::vector<NameGroup>& groups, const std::string& op);
    void cmd_repscan(long id, const std::vector<std::string>& a);
    void cmd_repbuild(long id, const std::vector<std::string>& a);
    void cmd_prep(long id, const std::vector<std::string>& a);
    bool is_open_file(const std::string& p) const;   // also through a link
    void cmd_save(long id, const std::vector<std::string>& a, bool view_only);
    void cmd_rescue(long id, const std::vector<std::string>& a);
    void cmd_backups(long id, const std::vector<std::string>& a);
    void cmd_utf8(long id, const std::vector<std::string>& a);
    bool changed_outside() const;
    void cmd_restore(long id, const std::vector<std::string>& a);
    void cmd_recover(long id, const std::vector<std::string>& a);

    // Changes in memory that "save" would write (see "change journal" below)
    uint64_t changes_ = 0;
    FileStamp opened_;              // size and time of the file when it was indexed
    std::string journal_file_;      // the journal of the open database; empty without a cache folder or a file
    std::ofstream journal_;
    bool journal_open_ = false;     // this session has written to the journal
    uint64_t journal_pending_ = 0;  // changes an earlier session left behind and nobody has decided about yet
    Clock::time_point journal_synced_{};
    void note_change(uint64_t n, const std::string& op);
    void journal_look();
    void journal_drop();
    void no_changes();
    // The games of the open list are known by their numbers, and another list, or the same one written without its
    // deleted games, has other games under them. Each list therefore has a number of its own, which the app is told in
    // "0 list <n>". A command sent as "delete @<n> 12,13" is refused when that list is gone.
    uint64_t list_ = 0;
    void new_list() { emit("0\tlist\t" + std::to_string(++list_)); }
    bool from_old_list(std::vector<std::string>& args) const;
    bool list_fits_save() const;
    void index_after_save(const std::vector<uint64_t>& starts, uint64_t bytes);
    bool reopen_after_write(const std::string& target, std::string& err, bool indexed = false);

    // helpers
    bool index_file(const std::string& path, std::string& err);
    void index_stream(std::istream& f, uint64_t total);
    void index_text(std::string text);
    void cmd_opentext(long id);
    void cmd_dump(long id);
    bool index_headers(Game& g, std::string_view text);   // true when the game has a [Medals] tag
    std::string game_text(const Game& g, std::ifstream* f = nullptr) const;
    std::string_view text_of(const Game& g, GameReader& r) const {
        return g.overlay >= 0 ? std::string_view(overlays_[size_t(g.overlay)]) : r.get(g.off, g.len);
    }
    void rebuild_view();
    void apply_sort();
    void score_interest();
    void find_pattern(const Pattern& pat);
    void find_pattern_cached(const Pattern& pat, const MoveCache& cache);
    void count_plies();
    void find_moves(const MoveQuery& q);
    int query_game(const PosQuery& q, uint32_t k, const MoveCache* cache, const std::vector<std::string>& sans, QueryGame& line) const;
    int ply_of(uint32_t gi) const;
    static int hit_in(const std::vector<int32_t>& plies, uint32_t gi) { return gi < plies.size() ? plies[gi] : NO_HIT; }
    std::vector<char> match_names(const std::string& folded_query) const;
    // The players whose name matches a folded query, the one that is meant first
    struct NameHit { std::string key; uint32_t games = 0, pool = 0; };
    std::vector<NameHit> find_players(const std::string& folded_query) const;
    // One flag per string of the pool: a spelling of this player's name
    std::vector<char> spellings(const std::vector<NameHit>& hits) const;
    void reply_names(long id, const std::vector<NameHit>& hits);
    void start_tree();
    void stop_tree();
    // the list is about to hold other games
    void forget_moves() { interest_.clear(); replaced_.clear(); std::lock_guard<std::mutex> lk(tree_mx_); cache_.reset(); }
    // What the tree thread works on. Everything is a copy, because the games may change in the meantime; the long
    // lists are only there when it has to read the file or write the index cache.
    struct TreeJob {
        struct Brief { uint16_t welo, belo; uint8_t result; bool skip; };   // skip: deleted, or another start position
        std::vector<Brief> brief;
        std::vector<Game> games;
        std::vector<std::string> overlays, pool;
        std::unordered_map<uint32_t, std::string> fens;
        std::shared_ptr<MoveCache> cache;   // the main lines, when they are known
        std::string path, save_to;
        FileStamp read;                     // the file when it was read
        int plies = 0;
    };
    void build_tree(TreeJob& job);

    // Counts the changes of the games; every change goes through start_tree(). The style baseline, counted over the
    // whole database, stays valid for one generation, so the report of a second player reads only that player's
    // games.
    uint64_t games_gen_ = 0;
    uint64_t style_base_gen_ = UINT64_MAX;
    StyleCount style_base_;
};

// ---- indexing ----

bool Database::index_headers(Game& g, std::string_view text) {
    std::string key, val;
    bool medals_tag = false;
    size_t movetext = std::string_view::npos;
    g.white = g.black = g.event = g.site = g.eco = g.date = g.round = g.fen = 0;
    g.welo = g.belo = 0; g.year = 0; g.result = R_NONE; g.medals = 0; g.speed = SPEED_NONE; g.tc_base = 0; g.tc_inc = 0; g.plies = NO_PLIES;
    std::string tc_tag;
    size_t i = 0;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        if (e == std::string_view::npos) e = text.size();
        std::string_view line = text.substr(i, e - i);
        i = e + 1;
        if (!is_tag_line(line)) {
            if (line.find_first_not_of(" \t\r") == std::string_view::npos) continue;
            movetext = size_t(line.data() - text.data());
            break;
        }
        if (!parse_tag(line, key, val)) continue;
        if (key == "White") g.white = pool_.id(to_utf8(val, charset_));
        else if (key == "Black") g.black = pool_.id(to_utf8(val, charset_));
        else if (key == "Event") g.event = pool_.id(to_utf8(val, charset_));
        else if (key == "Site") g.site = pool_.id(to_utf8(val, charset_));
        else if (key == "ECO") g.eco = pool_.id(to_utf8(val, charset_));
        else if (key == "Round") g.round = pool_.id(to_utf8(val, charset_));
        else if (key == "FEN") g.fen = pool_.id(val);
        else if (key == "Date") { g.date = pool_.id(to_utf8(val, charset_)); int y = to_int(val, 0); g.year = int16_t(y > 0 && y < 3000 ? y : 0); }
        else if (key == "WhiteElo") g.welo = uint16_t(std::clamp(to_int(val, 0), 0, 4000));
        else if (key == "BlackElo") g.belo = uint16_t(std::clamp(to_int(val, 0), 0, 4000));
        else if (key == "Result") g.result = parse_res(val);
        else if (key == "Medals") { g.medals = parse_medals(val); medals_tag = true; }
        else if (key == "TimeControl") tc_tag = val;
    }
    if (!tc_tag.empty()) {
        const TimeControl tc = parse_time_control(tc_tag, is_online_game(pool_.str[g.site], pool_.str[g.event]));
        g.speed = tc.speed; g.tc_base = tc.base; g.tc_inc = tc.inc;
    }
    if (g.speed == SPEED_NONE && g.event) g.speed = speed_in_text(pool_.str[g.event]);
    for (uint32_t* p : {&g.white, &g.black, &g.event, &g.site, &g.round})
        if (pool_.str[*p] == "?") *p = 0;
    if (pool_.str[g.date].rfind("????", 0) == 0) g.date = 0;
    if (!medals_tag && movetext != std::string_view::npos) g.medals = medals_in_comments(text.substr(movetext));
    return medals_tag;
}

constexpr const char* UTF16_FILE = "This file is saved as UTF-16. Save it as UTF-8 in a text editor, then open it again.";

static bool starts_as_utf16(std::istream& f) {
    const int b0 = f.get(), b1 = f.get();
    return (b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF);
}

// A tag block (lines that start with "[" and a letter) after move text starts a new game. Lines inside a multi-line
// comment ({ ... }) do not count as tags.
bool Database::index_file(const std::string& path, std::string& err) {
    std::ifstream f(upath(path), std::ios::binary);
    if (!f) { err = "Could not open the file"; return false; }
    // Every second byte of such a file is zero, so it would show as one game without names.
    if (starts_as_utf16(f)) { err = UTF16_FILE; return false; }
    f.clear();
    f.seekg(0, std::ios::end);
    const uint64_t total = uint64_t(f.tellg());
    f.seekg(0);
    index_stream(f, total);
    path_ = path;
    return true;
}

// Opens a database that lives only in memory (downloaded games, a dropped or pasted PGN, an engine match). The text
// was sent with putchunk. Every game becomes an overlay, so all commands work as they do for a file, and "save
// <path>" writes it to disk.
void Database::index_text(std::string text) {
    std::istringstream in(text);
    index_stream(in, text.size());
    for (Game& g : games_) {
        overlays_.push_back(text.substr(size_t(std::min<uint64_t>(g.off, text.size())), g.len));
        g.overlay = int32_t(overlays_.size() - 1);
    }
    path_.clear();
}

void Database::index_stream(std::istream& f, uint64_t total) {
    games_.clear(); overlays_.clear(); pool_ = Pool{};
    charset_ = guess_charset(f, total);
    const size_t CH = 8 << 20;
    std::vector<char> buf(CH);
    std::string carry;
    uint64_t base = 0;              // file offset of the start of `carry`
    bool in_game = false, in_moves = false, prev_blank = true;
    int brace = 0;
    uint64_t game_start = 0;
    std::string head;               // tag text of the current game
    uint16_t comment_medals = 0;    // from [%mdl] commands in its movetext
    auto close_game = [&](uint64_t end) {
        if (!in_game) return;
        Game g;
        g.off = game_start;
        g.len = uint32_t(std::min<uint64_t>(end - game_start, 0xFFFFFFFFull));
        if (!index_headers(g, head)) g.medals = comment_medals;
        comment_medals = 0;
        g.n = uint32_t(games_.size() + 1);
        games_.push_back(g);
        in_game = in_moves = false;
        brace = 0;
        head.clear();
    };
    auto t0 = Clock::now();
    uint64_t pos = 0;
    while (true) {
        f.read(buf.data(), std::streamsize(CH));
        std::streamsize got = f.gcount();
        if (got <= 0 && carry.empty()) break;
        carry.append(buf.data(), size_t(std::max<std::streamsize>(got, 0)));
        bool eof = got <= 0 || f.eof();
        size_t i = 0;
        while (true) {
            size_t e = carry.find('\n', i);
            if (e == std::string::npos) { if (!eof) break; e = carry.size(); if (i >= e) break; }
            std::string_view line(carry.data() + i, e - i);
            uint64_t line_off = base + i;
            if (line_off == 0 && line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) {
                line.remove_prefix(3); line_off += 3;
            }
            bool blank = line.find_first_not_of(" \t\r") == std::string_view::npos;
            // A tag counts outside a comment, or right after a blank line. The second case keeps an unclosed "{" from
            // swallowing the games that follow.
            if (is_tag_line(line) && (brace == 0 || prev_blank)) {
                brace = 0;
                if (in_moves) close_game(line_off);
                if (!in_game) { in_game = true; game_start = line_off; }
                head.append(line); head += '\n';
            } else if (!blank) {
                if (!in_game) { in_game = true; game_start = line_off; }
                in_moves = true;
                if (line.find("[%mdl") != std::string_view::npos) comment_medals |= medals_in_comments(line);
                auto has = [&](char c) { return std::memchr(line.data(), c, line.size()) != nullptr; };
                if (has('{') || has('}')) for (size_t k = 0; k < line.size(); ++k) {
                    const char c = line[k];
                    if (c == ';' && brace == 0) break;           // end-of-line comment: a "{" inside it does not count
                    if (c == '{') ++brace; else if (c == '}' && brace) --brace;
                }
            }
            prev_blank = blank;
            i = e + 1;
            if (i > carry.size()) i = carry.size();
            if (e == carry.size()) break;
        }
        base += i;
        carry.erase(0, i);
        pos = base;
        if (Clock::now() - t0 > std::chrono::milliseconds(300)) {
            t0 = Clock::now();
            emit("0\tprogress\tindex\t" + std::to_string(pos) + '\t' + std::to_string(total));
        }
        if (stop_) throw Cancelled{};
        if (eof) break;
    }
    close_game(total);
}

std::string Database::game_text(const Game& g, std::ifstream* fp) const {
    if (g.overlay >= 0) return overlays_[size_t(g.overlay)];
    std::ifstream local;
    std::ifstream& f = fp ? *fp : local;
    if (!fp) local.open(upath(path_), std::ios::binary);
    if (!f) return {};
    std::string s(g.len, '\0');
    f.clear();
    f.seekg(std::streamoff(g.off));
    f.read(s.data(), std::streamsize(g.len));
    s.resize(size_t(std::max<std::streamsize>(f.gcount(), 0)));
    return s;
}

// ---- filtering / sorting ----

// Fills in the length of the main lines that are not counted yet, for the filter by the number of moves. The move cache
// of the opening tree knows it already, and so does the index cache. Before the tree is ready, and for databases
// without a move cache, the games are read here. All count the moves up to the first one that cannot be played. A last
// move by White alone counts as a full move. A changed game is counted again, the others keep their number.
void Database::count_plies() {
    std::vector<uint32_t> todo;
    for (uint32_t k = 0; k < games_.size(); ++k) if (games_[k].plies == NO_PLIES && !games_[k].deleted) todo.push_back(k);
    if (todo.empty()) return;
    if (const auto cache = moves(todo.size())) { plies_from(*cache, games_); return; }
    const uint32_t N = uint32_t(todo.size());
    std::atomic<uint32_t> next{0}, done{0};
    auto work = [&]() {
        GameReader reader(path_);
        std::vector<std::string> sans;
        Position pos;
        std::deque<StateInfo> states;
        for (uint32_t gi; (gi = next.fetch_add(64)) < N && !stop_; done.fetch_add(64))
            for (uint32_t i = gi; i < std::min(N, gi + 64); ++i) {
                Game& g = games_[todo[i]];
                g.plies = 0;
                if (!set_normalized(pos, g.fen ? pool_.str[g.fen] : std::string(Position::START_FEN))) continue;
                mainline_sans(text_of(g, reader), sans);
                states.clear();
                for (const auto& s : sans) {
                    const Move m = read_san(pos, s);
                    if (m == MOVE_NONE) break;
                    states.emplace_back();
                    pos.do_move(m, states.back());
                }
                g.plies = cap_plies(states.size());
            }
    };
    std::vector<std::thread> th;
    for (unsigned t = 0; t < std::min(worker_count(), N / 64 + 1); ++t) th.emplace_back(work);
    watch(th, done, N, "find");
}

// Stable sort by a whole number, smallest first: counting sort over 16 bits at a time, only for the bits that differ
template <class T, class F> void stable_by_number(std::vector<T>& v, F number) {
    struct Item { uint64_t key; T value; };
    std::vector<Item> a, b;
    a.reserve(v.size());
    uint64_t all = 0, common = UINT64_MAX;
    bool sorted = true;
    for (const T& x : v) {
        const uint64_t k = number(x);
        sorted = sorted && (a.empty() || a.back().key <= k);
        all |= k; common &= k;
        a.push_back({k, x});
    }
    if (sorted) return;
    if (a.size() < 20000) std::stable_sort(a.begin(), a.end(), [](const Item& x, const Item& y) { return x.key < y.key; });
    else {
        b.resize(a.size());
        std::vector<uint32_t> at(1 << 16);
        for (int shift = 0; shift < 64; shift += 16) {
            if (!((all ^ common) >> shift & 0xFFFF)) continue;
            std::fill(at.begin(), at.end(), 0);
            for (const Item& x : a) at[x.key >> shift & 0xFFFF]++;
            uint32_t sum = 0;
            for (uint32_t& n : at) { const uint32_t k = n; n = sum; sum += k; }
            for (const Item& x : a) b[at[x.key >> shift & 0xFFFF]++] = x;
            a.swap(b);
        }
    }
    for (size_t i = 0; i < v.size(); ++i) v[i] = a[i].value;
}

// Waits for the threads of a command that takes the games in turn, and shows how far they are. After a "cancel" the
// threads stop at their next game block, and the command ends here.
void Database::watch(std::vector<std::thread>& th, const std::atomic<uint32_t>& done, uint32_t n, const char* what) {
    auto t0 = Clock::now();
    for (auto pause = std::chrono::milliseconds(1); done.load() < n && !stop_; pause = std::min(pause * 2, std::chrono::milliseconds(20))) {
        std::this_thread::sleep_for(pause);
        if (Clock::now() - t0 > std::chrono::milliseconds(300)) {
            t0 = Clock::now();
            emit(std::string("0\tprogress\t") + what + '\t' + std::to_string(std::min(done.load(), n)) + '\t' + std::to_string(n));
        }
    }
    for (auto& x : th) x.join();
    if (stop_) throw Cancelled{};
}

// "Tata Steel - Round 3", "Tata Steel (rd. 3.2)" -> "Tata Steel"; any other name stays as it is
static std::string_view event_without_round(std::string_view name) {
    std::string_view s = name;
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    auto trim = [&](const char* set) { while (!s.empty() && std::strchr(set, s.back())) s.remove_suffix(1); };
    trim(" )");
    const size_t n = s.size();
    while (!s.empty() && (digit(s.back()) || (s.back() == '.' && s.size() < n && s.size() > 1 && digit(s[s.size() - 2])))) s.remove_suffix(1);
    if (s.size() == n) return name;
    trim(" .");
    size_t w = s.size();
    while (w && std::isalpha(static_cast<unsigned char>(s[w - 1]))) --w;
    const std::string word = fold(s.substr(w));
    if (word != "round" && word != "rd" && word != "r" && word != "runde" && word != "ronde") return name;
    if (!w || !std::strchr(" -:|,/(", s[w - 1])) return name;
    s = s.substr(0, w);
    trim(" -:|,/(");
    return s.empty() ? name : s;
}

// The tournament that an event belongs to. Rounds with a name of their own ("X - Round 3") are one tournament, unless there
// is also an event called just "X".
class TournamentNames {
public:
    TournamentNames(const Pool& pool, const std::vector<Game>& games) : pool_(pool), is_event_(pool.str.size(), 0) {
        for (const Game& g : games) if (!g.deleted) is_event_[g.event] = 1;
    }
    const std::string& operator()(uint32_t ev) {
        auto [it, added] = names_.try_emplace(ev);
        if (added) {
            it->second = std::string(event_without_round(pool_.str[ev]));
            const auto same = pool_.ids.find(it->second);
            if (same != pool_.ids.end() && is_event_[same->second]) it->second = pool_.str[ev];
        }
        return it->second;
    }
private:
    const Pool& pool_;
    std::vector<char> is_event_;
    std::unordered_map<uint32_t, std::string> names_;
};

void Database::rebuild_view() {
    auto get = [&](const char* k) -> std::string { auto it = filter_.find(k); return it == filter_.end() ? std::string() : it->second; };
    const bool any = get("any") != "0", exact = get("exact") == "1";
    auto name = [&](const char* k) { const std::string x = fold(get(k)); return exact ? same_player(x) : x; };
    const std::string q = fold(get("q")), white = name("white"), black = name("black"), event = get("event");
    const std::string event_f = fold(event);
    const bool event_exact = get("eventExact") == "1";
    const uint8_t res = get("res").empty() ? 255 : parse_res(get("res"));
    const int elo = to_int(get("elo")), elo_max = to_int(get("eloMax")), y1 = to_int(get("y1")), y2 = to_int(get("y2"));
    const bool elo_both = get("eloBoth") == "1";
    const int mv1 = to_int(get("moves1")), mv2 = to_int(get("moves2"));
    if (mv1 || mv2) count_plies();
    std::string eco1 = get("eco1"), eco2 = get("eco2");
    const int eco_from = eco_code(eco1), eco_to = eco_code(eco2);
    const int medal = get("medal").empty() ? -1 : medal_index(get("medal"));
    const bool any_medal = get("medal") == "any";
    const uint8_t speeds = parse_speeds(get("tc"));

    // match the strings once per pool entry instead of once per game
    const size_t P = pool_.str.size();
    auto mark = [&](const std::string& needle, bool whole) {
        std::vector<char> m(P, 0);
        for (size_t i = 0; i < P; ++i)
            m[i] = whole ? same_player(pool_.folded[i]) == needle : pool_.folded[i].find(needle) != std::string::npos;
        return m;
    };
    std::vector<char> mq, mw, mb, me;
    if (!q.empty()) mq = mark(q, false);
    if (!white.empty()) mw = mark(white, exact);
    if (!black.empty()) mb = mark(black, exact);
    if (!event.empty() && !event_exact) me = mark(event_f, false);
    if (!event.empty() && event_exact) {
        // the name itself, or the rounds of the tournament if no event has just this name
        me.assign(P, 0);
        bool found = false;
        for (const Game& g : games_) if (!g.deleted && pool_.str[g.event] == event) { me[g.event] = 1; found = true; break; }
        if (!found) for (size_t i = 0; i < P; ++i) me[i] = event_without_round(pool_.str[i]) == event;
    }

    view_.clear();
    for (uint32_t gi = 0; gi < games_.size(); ++gi) {
        const Game& g = games_[gi];
        if (g.deleted) continue;
        if (res != 255 && g.result != res) continue;
        if (any_medal ? !g.medals : (medal >= 0 && !(g.medals & (1u << medal)))) continue;
        if (speeds && !(speeds & (1u << g.speed))) continue;
        if (pos_active_ && hit_in(pos_plies_, gi) == NO_HIT) continue;
        if (move_active_ && hit_in(move_plies_, gi) == NO_HIT) continue;
        if (!white.empty() || !black.empty()) {
            bool direct = (white.empty() || mw[g.white]) && (black.empty() || mb[g.black]);
            bool swapped = any && (white.empty() || mw[g.black]) && (black.empty() || mb[g.white]);
            if (!direct && !swapped) continue;
        }
        if (!event.empty()) {
            if (!(me[g.event] || (!event_exact && me[g.site]))) continue;
        }
        if (elo || elo_max) {   // 0 is an unknown Elo and is in no range
            auto in = [&](int e) { return e && e >= elo && (!elo_max || e <= elo_max); };
            if (elo_both ? !(in(g.welo) && in(g.belo)) : !(in(g.welo) || in(g.belo))) continue;
        }
        if (mv1 || mv2) {
            const int n = (g.plies + 1) / 2;
            if (n < mv1 || (mv2 && n > mv2)) continue;
        }
        if (y1 || y2) {
            if (!g.year || (y1 && g.year < y1) || (y2 && g.year > y2)) continue;
        }
        if (!eco1.empty() || !eco2.empty()) {
            const int e = eco_code(pool_.str[g.eco]);
            if (e < 0 || (!eco1.empty() && e < eco_from) || (!eco2.empty() && e > eco_to)) continue;
        }
        if (!q.empty() && !(mq[g.white] || mq[g.black] || mq[g.event] || mq[g.site] || mq[g.eco])) continue;
        view_.push_back(gi);
    }
    apply_sort();
}

// The points of the column Interest, which take a pass over all games
void Database::score_interest() {
    if (interest_.size() == games_.size()) return;
    interest_.assign(games_.size(), 0);
    MoveQuery q;
    q.interest = true;
    try { find_moves(q); } catch (const Cancelled&) { interest_.clear(); throw; }
}

void Database::apply_sort() {
    if (sort_col_ == "Interest") score_interest();
    const std::string& c = sort_col_;
    const bool down = sort_dir_ < 0;
    // Every column becomes a whole number, smallest first. Texts become their place in the alphabet among the texts
    // of this list.
    std::vector<uint32_t> rank;
    auto field = [&](const Game& g) { return c == "White" ? g.white : c == "Black" ? g.black : c == "ECO" ? g.eco : c == "Event" ? g.event : g.date; };
    const bool text = c == "White" || c == "Black" || c == "ECO" || c == "Event" || c == "Date";
    if (text) {
        rank.assign(pool_.str.size(), 0);
        std::vector<uint32_t> used;
        for (uint32_t gi : view_) if (uint32_t& r = rank[field(games_[gi])]; !r) { r = 1; used.push_back(field(games_[gi])); }
        std::sort(used.begin(), used.end(), [&](uint32_t x, uint32_t y) { return pool_.str[x] < pool_.str[y]; });
        for (uint32_t i = 0; i < used.size(); ++i) rank[used[i]] = down ? uint32_t(used.size()) - i : i;
    }
    auto turn = [&](uint64_t v) { return down ? UINT32_MAX - v : v; };
    stable_by_number(view_, [&](uint32_t gi) -> uint64_t {
        const Game& g = games_[gi];
        if (c == "Date") return uint64_t(rank[g.date]) << 16 | (UINT16_MAX - (uint32_t(g.welo) + g.belo));
        if (text) return rank[field(g)];
        if (c == "WhiteElo") return turn(g.welo);
        if (c == "BlackElo") return turn(g.belo);
        if (c == "Result") return turn(g.result);
        if (c == "Interest") return turn(interest_[gi]);
        // Longest or shortest first. Games that have only a speed class come after those with a time control, and
        // games with neither come last.
        if (c == "Time") {
            constexpr uint64_t WITHOUT = uint64_t(1) << 40;   // above every time control
            if (!g.tc_base) return (g.speed ? 1 : 2) * WITHOUT | turn(g.speed);
            const uint64_t v = uint64_t(tc_base_hundredths(g.tc_base)) << 16 | g.tc_inc;
            return down ? WITHOUT - 1 - v : v;
        }
        return turn(g.n);
    });
}

// ---- position search ----
//
// The searches also cover deleted games, which rebuild_view leaves out: when one comes back, the hits still hold.

// Tells when a game can no longer reach the searched position. The number of pieces on each side only goes down, and
// a pawn never returns to its home rank. So the search can stop once a side has fewer pieces than the position, or
// once a pawn that the position has on its 2nd rank has left that square. This works for exact positions only.
struct Reach {
    bool on = false;
    int count[2] = {0, 0};
    Bitboard home[2] = {0, 0};
    void set(const Pattern& pat) {
        on = false;
        if (!pat.use_key || pat.fen.empty()) return;
        Position p;
        if (!p.set_fen(pat.fen)) return;
        on = true;
        for (Color c : {WHITE, BLACK}) count[c] = Bitboards::popcount(p.pieces(c));
        home[WHITE] = p.pieces(WHITE, PAWN) & Bitboards::rank_bb(RANK_2);
        home[BLACK] = p.pieces(BLACK, PAWN) & Bitboards::rank_bb(RANK_7);
    }
    // The same for material and pawn patterns (not reversed ones): pawns never multiply, pieces are added only by
    // promotion, and a required pawn on its home rank never comes back once it has left.
    const Pattern* pat_ = nullptr;
    void set_pattern(const Pattern& pat) {
        pat_ = (!pat.use_key && !pat.rev && (pat.use_mat || pat.use_pawns || pat.use_pcs)) ? &pat : nullptr;
    }
    bool pattern_possible(const Position& p) const {
        if (!pat_) return true;
        static constexpr PieceType order[5] = {QUEEN, ROOK, BISHOP, KNIGHT, PAWN};
        for (Color c : {WHITE, BLACK}) {
            const int pawns = Bitboards::popcount(p.pieces(c, PAWN));
            if (pat_->use_mat) {
                if (pawns < pat_->lo[c][4]) return false;
                for (int k = 0; k < 4; ++k)
                    if (Bitboards::popcount(p.pieces(c, order[k])) + pawns < pat_->lo[c][k]) return false;
            }
            if (pat_->use_pawns) {
                const Bitboard home_req = pat_->req[c] & Bitboards::rank_bb(c == WHITE ? RANK_2 : RANK_7);
                if ((p.pieces(c, PAWN) & home_req) != home_req) return false;
                if (pawns < Bitboards::popcount(pat_->req[c])) return false;
            }
            if (pat_->use_pcs)   // a piece type can grow only by promotion
                for (int t = KNIGHT; t <= QUEEN; ++t)
                    if (Bitboards::popcount(p.pieces(c, PieceType(t))) + pawns < Bitboards::popcount(pat_->preq[c][t])) return false;
        }
        return true;
    }
    bool possible(const Position& p) const {
        if (!pattern_possible(p)) return false;
        if (!on) return true;
        for (Color c : {WHITE, BLACK}) {
            if (Bitboards::popcount(p.pieces(c)) < count[c]) return false;
            if ((p.pieces(c, PAWN) & home[c]) != home[c]) return false;
        }
        return true;
    }
};

void Database::find_pattern(const Pattern& pat) {
    const std::shared_ptr<const MoveCache> cache = moves(games_.size());
    if (cache) { find_pattern_cached(pat, *cache); return; }
    const unsigned T = worker_count();
    std::vector<std::vector<std::pair<uint32_t, int>>> hits(T);
    std::atomic<uint32_t> next{0};
    std::atomic<uint32_t> done{0};
    const uint32_t N = uint32_t(games_.size());
    auto work = [&](unsigned t) {
        GameReader reader(path_);
        std::vector<std::string> sans;
        Position pos;
        std::deque<StateInfo> states;
        while (true) {
            uint32_t gi = next.fetch_add(64);
            if (gi >= N || stop_) break;
            for (uint32_t k = gi; k < std::min(N, gi + 64); ++k) {
                const Game& g = games_[k];
                std::string start = g.fen ? pool_.str[g.fen] : std::string(Position::START_FEN);
                if (!set_normalized(pos, start)) continue;
                int run_start = -1, run = 0;
                auto step = [&](int ply) {   // returns true when the pattern has held long enough
                    if (pat.match(pos)) { if (!run++) run_start = ply; } else run = 0;
                    return run >= pat.hold;
                };
                if (step(0)) { hits[t].push_back({k, run_start}); continue; }
                mainline_sans(text_of(g, reader), sans);
                states.clear();
                int ply = 0;
                for (const auto& s : sans) {
                    Move m = read_san(pos, s);
                    if (m == MOVE_NONE) break;
                    states.emplace_back();
                    pos.do_move(m, states.back());
                    if (step(++ply)) { hits[t].push_back({k, run_start}); break; }
                }
            }
            done.fetch_add(64);
        }
    };
    std::vector<std::thread> th;
    for (unsigned t = 0; t < T; ++t) th.emplace_back(work, t);
    watch(th, done, N, "find");
    pos_plies_.assign(N, NO_HIT);
    for (auto& v : hits) for (auto& [g, p] : v) pos_plies_[g] = p;
    pos_id_ = pat.id;
}

// The same search over the move cache, without file reads or SAN parsing. It stops early in games that can no longer
// reach the position (see Reach).
void Database::find_pattern_cached(const Pattern& pat, const MoveCache& cache) {
    const unsigned T = worker_count();
    std::vector<std::vector<std::pair<uint32_t, int>>> hits(T);
    std::atomic<uint32_t> next{0};
    std::atomic<uint32_t> done{0};
    const uint32_t N = uint32_t(games_.size());
    Reach reach;
    reach.set(pat);
    reach.set_pattern(pat);
    auto work = [&](unsigned t) {
        Position pos;
        std::vector<StateInfo> states;
        std::string start;
        while (true) {
            uint32_t gi = next.fetch_add(256);
            if (gi >= N || stop_) break;
            for (uint32_t k = gi; k < std::min(N, gi + 256); ++k) {
                const Game& g = games_[k];
                if (g.fen) { if (!set_normalized(pos, pool_.str[g.fen])) continue; }
                else pos.set_fen(Position::START_FEN);
                int run_start = -1, run = 0;
                auto step = [&](int ply) {
                    if (pat.match(pos)) { if (!run++) run_start = ply; } else run = 0;
                    return run >= pat.hold;
                };
                if (step(0)) { hits[t].push_back({k, run_start}); continue; }
                const uint32_t a = cache.off[k], b = cache.end(k);
                states.resize(b - a);
                for (uint32_t i = a; i < b; ++i) {
                    if (!reach.possible(pos)) break;
                    pos.do_move(Move(cache.mv[i]), states[i - a]);
                    if (step(int(i - a + 1))) { hits[t].push_back({k, run_start}); break; }
                }
            }
            done.fetch_add(256);
        }
    };
    std::vector<std::thread> th;
    for (unsigned t = 0; t < T; ++t) th.emplace_back(work, t);
    watch(th, done, N, "find");
    pos_plies_.assign(N, NO_HIT);
    for (auto& v : hits) for (auto& [g, p] : v) pos_plies_[g] = p;
    pos_id_ = pat.id;
}

// Annotation and move search. Comments and symbols come from the game text; manoeuvres, sacrifices and themes from
// replaying the main line, out of the move cache when it is ready and otherwise from the file.
void Database::find_moves(const MoveQuery& q) {
    const std::shared_ptr<const MoveCache> cache = moves(q.use_moves() ? games_.size() : 0);
    const unsigned T = worker_count();
    std::vector<std::vector<std::pair<uint32_t, int>>> hits(T);
    std::atomic<uint32_t> next{0}, done{0};
    const uint32_t N = uint32_t(games_.size());
    auto work = [&](unsigned t) {
        GameReader reader(path_);
        std::vector<std::string> sans;
        std::vector<StateInfo> states;
        Position pos;
        QueryGame line;
        line.stop = &stop_;
        while (true) {
            const uint32_t gi = next.fetch_add(64);
            if (gi >= N || stop_) break;
            for (uint32_t k = gi; k < std::min(N, gi + 64); ++k) {
                const Game& g = games_[k];
                std::string_view text;
                int text_ply = -1;
                const bool need_text = q.use_text() || (q.use_moves() && !cache);
                if (need_text) text = text_of(g, reader);
                if (q.use_text()) { text_ply = scan_annotations(text, q); if (text_ply < 0) continue; }
                if (!q.use_moves()) { hits[t].push_back({k, text_ply}); continue; }
                if (g.fen) { if (!set_normalized(pos, pool_.str[g.fen])) continue; }
                else pos.set_fen(Position::START_FEN);
                MoveScan scan(q, g.result);
                scan.start_white = pos.side_to_move() == WHITE;
                scan.position(pos);
                int ply = 0;
                auto play = [&](Move m) {
                    scan.move(pos, m, ply);
                    states.emplace_back();
                    pos.do_move(m, states.back());
                    ++ply;
                    scan.position(pos);
                };
                states.clear();
                if (cache) {
                    const uint32_t a = cache->off[k], b = cache->end(k);
                    states.reserve(b - a + 1);
                    for (uint32_t i = a; i < b; ++i) { play(Move(cache->mv[i])); if (scan.done()) break; }
                } else {
                    mainline_sans(text, sans);
                    states.reserve(sans.size() + 1);
                    for (const auto& s : sans) {
                        Move m = read_san(pos, s);
                        if (m == MOVE_NONE) break;
                        play(m);
                        if (scan.done()) break;
                    }
                }
                int at = -1;
                if (q.use_man) { if (scan.man_found < 0) continue; at = scan.man_found; }
                if (q.sac) { int s = scan.sacrifice(); if (s < 0) continue; if (at < 0) at = s; }
                if (q.theme) { if (scan.theme_found < 0) continue; if (at < 0) at = scan.theme_found; }
                if (q.interest) {
                    const Beauty b = beauty_of(scan.bal, scan.start_white, g.result, is_mate(pos), ply, g.welo, g.belo);
                    interest_[k] = uint8_t(interest_of(scan.bal, b, g.result, ply, g.welo, g.belo));
                    continue;
                }
                if (q.beauty) {
                    const Beauty b = beauty_of(scan.bal, scan.start_white, g.result, is_mate(pos), ply, g.welo, g.belo);
                    if (b.stars < q.beauty) continue;
                    if (at < 0) at = b.first_sac;
                }
                if (q.query) { const int p = query_game(*q.query, k, cache.get(), sans, line); if (p < 0) continue; if (at < 0) at = p; }
                hits[t].push_back({k, at});
            }
            done.fetch_add(64);
        }
    };
    std::vector<std::thread> th;
    for (unsigned t = 0; t < T; ++t) th.emplace_back(work, t);
    watch(th, done, N, "find");
    if (q.interest) return;   // scoring does not filter, so the list stays as it is
    move_plies_.assign(N, NO_HIT);
    for (auto& v : hits) for (auto& [g, p] : v) move_plies_[g] = p;
    move_id_ = q.id;
}

// The ply of the first position of game k in which the query holds, or -1. sans: the moves, needed without the cache
int Database::query_game(const PosQuery& q, uint32_t k, const MoveCache* cache, const std::vector<std::string>& sans, QueryGame& line) const {
    const Game& g = games_[k];
    Position pos;
    if (g.fen) { if (!set_normalized(pos, pool_.str[g.fen])) return -1; }
    else pos.set_fen(Position::START_FEN);
    line.tags = {fold(pool_.str[g.white]), fold(pool_.str[g.black]), fold(pool_.str[g.event]), fold(pool_.str[g.site]), fold(pool_.str[g.eco]), g.welo, g.belo, g.year, g.result};
    size_t i = 0;
    if (cache) {
        const uint32_t a = cache->off[k], n = cache->end(k) - a;
        line.begin(pos, [&, a, n](const Position&) { return i < n ? Move(cache->mv[a + i++]) : MOVE_NONE; });
    } else line.begin(pos, [&](const Position& p) { return i < sans.size() ? read_san(p, sans[i++]) : MOVE_NONE; });
    return q.find(line);
}

// The ply at which a game opens: the hit of the position or pattern search, otherwise of the annotation or move
// search
int Database::ply_of(uint32_t gi) const {
    if (pos_active_ && hit_in(pos_plies_, gi) != NO_HIT) return pos_plies_[gi];
    if (move_active_ && hit_in(move_plies_, gi) != NO_HIT) return move_plies_[gi];
    return -1;
}

// ---- opening tree ----

void Database::stop_tree() {
    tree_cancel_ = true;
    if (tree_thread_.joinable()) tree_thread_.join();
    tree_cancel_ = false;
}

// The moves for a command that is about to replay `games_to_read` games. Without the cache every one of them is read
// from the file and parsed. For more than a quarter of the database it is quicker to let the tree thread finish
// reading, which it reports as progress.
std::shared_ptr<const MoveCache> Database::moves(size_t games_to_read) {
    if (games_to_read > games_.size() / 4)
        while (!lines_read_) {
            if (stop_) throw Cancelled{};
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    std::lock_guard<std::mutex> lk(tree_mx_);
    return cache_ && cache_->size() == games_.size() ? cache_ : nullptr;
}

// The main line of one game, read from its text. cut: it has a move that cannot be played, or no usable start.
std::vector<uint16_t> Database::read_line(const Game& g, bool& cut) const {
    std::vector<uint16_t> mv;
    std::vector<std::string> sans;
    std::deque<StateInfo> states;
    Position pos;
    cut = !set_normalized(pos, g.fen ? pool_.str[g.fen] : std::string(Position::START_FEN));
    if (cut) return mv;
    mainline_sans(game_text(g), sans);
    for (const auto& x : sans) {
        const Move m = read_san(pos, x);
        if (m == MOVE_NONE) { cut = true; break; }
        mv.push_back(m.raw());
        states.emplace_back();
        pos.do_move(m, states.back());
    }
    return mv;
}

// To be called after every change of the games. Games that were added are found by their number; the replaced ones
// are in replaced_.
void Database::start_tree() {
    stop_tree();
    tree_ready_ = false;
    ++games_gen_;
    std::shared_ptr<MoveCache> own;
    { std::lock_guard<std::mutex> lk(tree_mx_); tree_.reset(); own = std::move(cache_); cache_.reset(); }
    if (own && own->size() <= games_.size()) {
        bool cut = false;
        auto read = [&](uint32_t k) { const auto mv = read_line(games_[k], cut); own->set(k, mv, cut); };
        for (uint32_t k : replaced_) if (k < own->size()) read(k);
        for (uint32_t k = uint32_t(own->size()); k < games_.size(); ++k) read(k);
        // too big to keep; searches then read the file
        if (own->mv.size() <= MOVE_CACHE_MAX) { std::lock_guard<std::mutex> lk(tree_mx_); cache_ = own; }
    } else own.reset();
    replaced_.clear();
    lines_read_ = own != nullptr;
    // Depth of the tree in plies. Up to 50,000 games the first 40 moves of every game are kept, so the tree still has
    // answers late in the opening and in the early middlegame. Measured: 26,447 games at 80 plies take 0.7 s and peak
    // at 254 MB; 300,000 games at 40 plies peak at 718 MB; 1,000,000 games at 20 plies at 706 MB. One million games
    // at 30 plies would need 1.4 GB, so the largest databases stay at 20.
    tree_plies_ = games_.size() > 300000 ? 20 : games_.size() > 50000 ? 40 : 80;
    // For an unmodified file on disk the main lines are written to the index cache
    const bool plain = !cache_file_.empty() && overlays_.empty() && !path_.empty() &&
                       std::none_of(games_.begin(), games_.end(), [](const Game& g) { return g.deleted || g.overlay >= 0; });
    if (!plain) cache_file_.clear();   // the games were changed, so the cache no longer describes them
    TreeJob job;
    job.plies = tree_plies_;
    job.path = path_;
    if (plain && !index_written_) { job.save_to = cache_file_; job.pool = pool_.str; job.read = opened_; }
    if (!own || !job.save_to.empty()) job.games = games_;
    if (!own) {
        job.overlays = overlays_;
        for (uint32_t i = 0; i < games_.size(); ++i) if (games_[i].fen) job.fens.emplace(i, pool_.str[games_[i].fen]);
    }
    job.cache = std::move(own);
    job.brief.reserve(games_.size());
    for (const Game& g : games_) job.brief.push_back({g.welo, g.belo, g.result, g.deleted || g.fen});
    tree_thread_ = std::thread([this, j = std::move(job)]() mutable { build_tree(j); lines_read_ = true; });
}

void Database::build_tree(TreeJob& job) {
    auto t0 = Clock::now();
    const unsigned T = worker_count();
    const uint32_t N = uint32_t(job.brief.size());
    const int plies = job.plies;
    std::shared_ptr<MoveCache> cache = std::move(job.cache);
    const bool read = !cache;
    // Reading the lines takes about four times as long as building the tree from them
    uint64_t steps = 0;
    const uint64_t all_steps = uint64_t(N) * (read ? 5 : 1);
    auto tp = t0;
    auto progress = [&](uint64_t now) {
        if (Clock::now() - tp < std::chrono::milliseconds(400)) return;
        tp = Clock::now();
        emit("0\tprogress\ttree\t" + std::to_string(std::min(now, all_steps)) + '\t' + std::to_string(all_steps));
    };
    if (read) {
    const std::vector<Game>& games = job.games;
    const std::vector<std::string>& overlays = job.overlays;
    const auto& fens = job.fens;

    // ---- pass 1: read every main line once, with several threads and in blocks of 64 games. A finished block is
    // appended to the move cache as soon as all blocks before it are done, which keeps the game order, and is then
    // freed.
    struct Block { std::vector<uint32_t> len; std::vector<uint16_t> mv; std::vector<uint8_t> partial; std::atomic<bool> ready{false}; };
    const size_t nblocks = (size_t(N) + 63) / 64;
    std::unique_ptr<Block[]> blocks(new Block[nblocks]);
    std::atomic<uint32_t> next{0};
    std::atomic<uint32_t> done{0};
    auto read_work = [&]() {
        GameReader reader(job.path);
        std::vector<std::string> sans;
        std::deque<StateInfo> states;
        Position pos;
        while (!tree_cancel_) {
            uint32_t gi = next.fetch_add(64);
            if (gi >= N) break;
            Block& blk = blocks[gi / 64];
            for (uint32_t k = gi; k < std::min(N, gi + 64) && !tree_cancel_; ++k) {
                const Game& g = games[k];
                const size_t mv0 = blk.mv.size();
                const std::string_view text = g.overlay >= 0 ? std::string_view(overlays[size_t(g.overlay)]) : reader.get(g.off, g.len);
                mainline_sans(text, sans);
                const auto it = g.fen ? fens.find(k) : fens.end();   // find() only reads, so several threads may call it
                const bool started = g.fen ? (it != fens.end() && set_normalized(pos, it->second)) : pos.set_fen(Position::START_FEN);
                if (!started) sans.clear();
                states.clear();
                uint8_t part = started ? 0 : 1;
                for (size_t i = 0; i < sans.size(); ++i) {
                    Move m = read_san(pos, sans[i]);
                    if (m == MOVE_NONE) { part = 1; break; }
                    blk.mv.push_back(m.raw());
                    states.emplace_back();
                    pos.do_move(m, states.back());
                }
                blk.len.push_back(uint32_t(blk.mv.size() - mv0));
                blk.partial.push_back(part);
            }
            blk.ready.store(true, std::memory_order_release);
            done.fetch_add(64);
        }
    };
    cache = std::make_shared<MoveCache>();
    cache->off.reserve(size_t(N));
    cache->len.reserve(size_t(N));
    cache->partial.reserve(size_t(N));
    size_t flushed = 0;
    auto flush = [&]() {
        while (flushed < nblocks && blocks[flushed].ready.load(std::memory_order_acquire)) {
            Block& b = blocks[flushed];
            cache->partial.insert(cache->partial.end(), b.partial.begin(), b.partial.end());
            size_t at = 0;
            for (uint32_t L : b.len) {
                cache->off.push_back(uint32_t(std::min<size_t>(cache->mv.size(), UINT32_MAX)));
                cache->len.push_back(L);
                cache->mv.append(b.mv.data() + at, L);
                at += L;
            }
            std::vector<uint32_t>().swap(b.len); std::vector<uint16_t>().swap(b.mv); std::vector<uint8_t>().swap(b.partial);
            ++flushed;
        }
    };
    {
        std::vector<std::thread> th;
        for (unsigned t = 0; t < T; ++t) th.emplace_back(read_work);
        for (auto pause = std::chrono::milliseconds(1); done.load() < N && !tree_cancel_; pause = std::min(pause * 2, std::chrono::milliseconds(20))) {
            std::this_thread::sleep_for(pause);
            flush();
            progress(uint64_t(std::min(done.load(), N)) * 4);
        }
        for (auto& x : th) x.join();
    }
    if (tree_cancel_) return;
    flush();
    blocks.reset();
    if (cache->size() != size_t(N)) return;   // only possible after a cancel
    steps = uint64_t(N) * 4;
    if (cache->mv.size() <= MOVE_CACHE_MAX) { std::lock_guard<std::mutex> lk(tree_mx_); cache_ = cache; }
    lines_read_ = true;   // searches need not wait for the tree
    }
    if (!job.save_to.empty() && save_index_cache(job.save_to, job.path, job.games, job.pool, *cache, job.read)) index_written_ = true;
    std::vector<Game>().swap(job.games);
    std::vector<std::string>().swap(job.pool);
    std::vector<std::string>().swap(job.overlays);

    // ---- pass 2: build the opening tree from the cached moves (games from the normal start, first `plies` moves).
    // Games are taken in rounds of at most ROUND positions. In each round the positions are written to one array,
    // then every shard sorts its own keys, adds up equal (position, move) pairs and merges them into its table.
    struct BMove { uint64_t elo_sum; uint32_t n, w, d, b, elo_n; uint16_t move; };
    struct BShard { std::vector<uint64_t> keys; std::vector<uint32_t> first{0}; std::vector<BMove> moves; };
    struct Raw { uint64_t key; uint16_t move, elo; uint8_t res; };
    constexpr uint8_t R_AGAIN = 255;   // in Raw::res: not counted
    struct Agg { uint64_t key; BMove m; };
    constexpr size_t ROUND = size_t(1) << 22;   // 4 M positions (64 MB) per round
    // Many more shards than threads, because only the shards being merged at a given moment need their memory twice.
    const size_t S = size_t(T) * 8;
    std::vector<BShard> bs(S);
    auto count_of = [&](uint32_t k) -> uint32_t {
        if (job.brief[k].skip) return 0;
        return std::min<uint32_t>(uint32_t(plies), cache->len[k]);
    };
    std::vector<Raw> raw, part;
    std::vector<uint32_t> roff;
    std::vector<size_t> pb(S + 1);
    for (uint32_t g0 = 0; g0 < N && !tree_cancel_; ) {
        uint32_t g1 = g0;
        size_t total = 0;
        roff.clear();
        while (g1 < N && (total < ROUND || g1 == g0)) { roff.push_back(uint32_t(total)); total += count_of(g1); ++g1; }
        roff.push_back(uint32_t(total));
        raw.resize(total);
        std::atomic<uint32_t> gnext{g0};
        auto replay = [&]() {
            Position pos;
            std::vector<StateInfo> states(size_t(std::max(plies, 1)));
            while (!tree_cancel_) {
                const uint32_t a = gnext.fetch_add(256);
                if (a >= g1) break;
                for (uint32_t k = a; k < std::min(g1, a + 256); ++k) {
                    const uint32_t cnt = count_of(k);
                    if (!cnt) continue;
                    const TreeJob::Brief& g = job.brief[k];
                    pos.set_fen(Position::START_FEN);
                    Raw* out = raw.data() + roff[k - g0];
                    const uint32_t m0 = cache->off[k];
                    for (uint32_t i = 0; i < cnt; ++i) {
                        const uint16_t mv = cache->mv[m0 + i];
                        const int elo = pos.side_to_move() == WHITE ? g.welo : g.belo;
                        // a game that comes back to a position and plays the same move again counts once
                        bool again = false;
                        for (int back = 4; back <= pos.rule50_count() && back <= int(i) && !again; back += 2)
                            again = out[i - back].key == pos.key() && out[i - back].move == mv;
                        out[i] = Raw{pos.key(), mv, uint16_t(elo), again ? R_AGAIN : g.result};
                        pos.do_move(Move(mv), states[i]);
                    }
                }
            }
        };
        auto merge_shard = [&](unsigned s) {
            Raw* const mb = part.data() + pb[s];
            Raw* const me = part.data() + pb[s + 1];
            std::sort(mb, me, [](const Raw& x, const Raw& y) { return x.key != y.key ? x.key < y.key : x.move < y.move; });
            std::vector<Agg> run;
            for (const Raw* rp = mb; rp != me; ++rp) {
                const Raw& r = *rp;
                if (run.empty() || run.back().key != r.key || run.back().m.move != r.move) run.push_back(Agg{r.key, BMove{0, 0, 0, 0, 0, 0, r.move}});
                BMove& m = run.back().m;
                m.n++;
                if (r.res == R_WHITE) m.w++; else if (r.res == R_BLACK) m.b++; else if (r.res == R_DRAW) m.d++;
                if (r.elo > 0) { m.elo_sum += r.elo; m.elo_n++; }
            }
            BShard& old = bs[s];
            BShard out;
            out.first.clear();
            out.keys.reserve(old.keys.size() + run.size());
            out.moves.reserve(old.moves.size() + run.size());
            auto start_key = [&](uint64_t key) { if (out.keys.empty() || out.keys.back() != key) { out.keys.push_back(key); out.first.push_back(uint32_t(out.moves.size())); } };
            size_t i = 0, j = 0;   // i: position in old, j: entry in run
            while (i < old.keys.size() || j < run.size()) {
                if (j >= run.size() || (i < old.keys.size() && old.keys[i] < run[j].key)) {
                    start_key(old.keys[i]);
                    for (uint32_t x = old.first[i]; x < old.first[i + 1]; ++x) out.moves.push_back(old.moves[x]);
                    ++i;
                } else if (i >= old.keys.size() || run[j].key < old.keys[i]) {
                    start_key(run[j].key);
                    out.moves.push_back(run[j].m);
                    ++j;
                } else {   // the same position in both: merge the two move lists, which are sorted by move
                    const uint64_t key = old.keys[i];
                    start_key(key);
                    uint32_t x = old.first[i];
                    const uint32_t xe = old.first[i + 1];
                    while (x < xe || (j < run.size() && run[j].key == key)) {
                        const bool take_run = j < run.size() && run[j].key == key && (x >= xe || run[j].m.move <= old.moves[x].move);
                        if (take_run && x < xe && run[j].m.move == old.moves[x].move) {
                            BMove m = old.moves[x++];
                            const BMove& r = run[j++].m;
                            m.n += r.n; m.w += r.w; m.d += r.d; m.b += r.b; m.elo_sum += r.elo_sum; m.elo_n += r.elo_n;
                            out.moves.push_back(m);
                        } else if (take_run) out.moves.push_back(run[j++].m);
                        else out.moves.push_back(old.moves[x++]);
                    }
                    ++i;
                }
            }
            out.first.push_back(uint32_t(out.moves.size()));   // start_key wrote where each position starts; this
                                                               // closes the last one
            old = std::move(out);
        };
        {
            std::vector<std::thread> th;
            for (unsigned t = 0; t < T; ++t) th.emplace_back(replay);
            for (auto& x : th) x.join();
        }
        if (tree_cancel_) return;
        // group the positions of this round by shard with a counting sort, so that each shard can sort its own slice
        // in place
        std::fill(pb.begin(), pb.end(), 0);
        for (const Raw& r : raw) if (r.res != R_AGAIN) pb[Tree::shard_of(r.key, S) + 1]++;
        for (size_t s = 0; s < S; ++s) pb[s + 1] += pb[s];
        part.resize(raw.size());
        {
            std::vector<size_t> at(pb.begin(), pb.end() - 1);
            for (const Raw& r : raw) if (r.res != R_AGAIN) part[at[Tree::shard_of(r.key, S)]++] = r;
        }
        std::vector<Raw>().swap(raw);
        {
            std::atomic<unsigned> snext{0};
            std::vector<std::thread> th;
            for (unsigned t = 0; t < T; ++t) th.emplace_back([&] { for (unsigned s; (s = snext.fetch_add(1)) < S && !tree_cancel_; ) merge_shard(s); });
            for (auto& x : th) x.join();
        }
        std::vector<Raw>().swap(part);
        g0 = g1;
        progress(steps + g0);
    }
    if (tree_cancel_) return;
    // final form: 20-byte moves with the average rating
    auto tree = std::make_shared<Tree>();
    tree->shards.resize(S);
    for (size_t s = 0; s < S; ++s) {
        BShard& b = bs[s];
        Tree::Shard& o = tree->shards[s];
        o.keys = std::move(b.keys);
        o.first = std::move(b.first);
        o.moves.reserve(b.moves.size());
        for (const BMove& m : b.moves)
            o.moves.push_back(TreeMove{m.move, uint16_t(m.elo_n ? m.elo_sum / m.elo_n : 0), m.n, m.w, m.d, m.b});
        b = BShard{};
    }
    const size_t positions = tree->positions();
    { std::lock_guard<std::mutex> lk(tree_mx_); tree_ = tree; }
    tree_ready_ = true;
    long ms = long(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
    emit("0\ttree\tready\t" + std::to_string(positions) + '\t' + std::to_string(ms));
}

// ---- index cache ----
//
// Opening a big PGN means reading the whole file for the game list and parsing every main line for the opening tree.
// For 295k games (268 MB) that took 1.5 s and 5.5 s. Both results are kept in one file in the folder given with
// "cachedir": the game records, the string pool and the main lines as 16-bit moves. The cache is used only while the
// PGN has the same size and modification time. Any change of the games (delete, append, rename) drops it. A save writes
// it again for the new file, as does the next plain open of a file that was changed in another way. Databases under 20,000 games open fast
// enough without one.

namespace {

constexpr char IDX_MAGIC[8] = {'R', 'S', 'I', 'D', 'X', '0', '0', '9'};   // 009: three more medals

bool stamp_of(const std::string& path, FileStamp& st) {
    std::error_code ec;
    const auto p = upath(path);
    st.size = uint64_t(fs::file_size(p, ec));
    if (ec) return false;
    st.mtime = int64_t(fs::last_write_time(p, ec).time_since_epoch().count());
    return !ec;
}

constexpr const char* CHANGED_OUTSIDE =
    "Another program changed this file after rsBase opened it. Open the database again; the changes made here cannot be saved.";

constexpr const char* OTHER_LIST = "Another database was opened in the meantime. Nothing was changed.";

uint64_t fnv64(std::string_view s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}

template <class T> void put(std::ostream& o, const T& v) { o.write(reinterpret_cast<const char*>(&v), sizeof(T)); }
template <class T> bool get(std::istream& i, T& v) { return bool(i.read(reinterpret_cast<char*>(&v), sizeof(T))); }

// One cache file per PGN path. The size and time stored in it tell whether it still matches the PGN.
std::string cache_name(const std::string& dir, const std::string& path) {
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)fnv64(path));
    const auto u = (fs::path(upath(dir)) / ("rsidx-" + std::string(hex) + ".bin")).u8string();
    return std::string(u.begin(), u.end());
}

}  // namespace

// Written by the tree thread after pass 1, to a temporary file that is renamed when complete, so a crash leaves no
// half-written cache. A failed write is not an error; the next open reads the PGN again.
bool save_index_cache(const std::string& file, const std::string& path, const std::vector<Game>& games,
                      const std::vector<std::string>& pool, const MoveCache& mc, const FileStamp& read) {
    // `read`: the file as it was read. When another program has written to it since, these are not its games.
    FileStamp st;
    if (file.empty() || games.size() < 20000 || !stamp_of(path, st) || st.size != read.size || st.mtime != read.mtime) return false;
    std::error_code ec;
    const fs::path target = upath(file), tmp = upath(file + ".tmp");
    fs::create_directories(target.parent_path(), ec);
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        if (!o) return false;
        o.write(IDX_MAGIC, 8);
        put(o, uint32_t(sizeof(Game)));
        put(o, st.size); put(o, st.mtime);
        put(o, uint32_t(pool.size()));
        for (const auto& x : pool) { put(o, uint32_t(x.size())); o.write(x.data(), std::streamsize(x.size())); }
        put(o, uint32_t(games.size()));
        o.write(reinterpret_cast<const char*>(games.data()), std::streamsize(games.size() * sizeof(Game)));
        // in the file the moves of the games follow each other: games + 1 offsets
        std::vector<uint32_t> at(mc.size() + 1, 0);
        for (size_t k = 0; k < mc.size(); ++k) at[k + 1] = at[k] + mc.len[k];
        o.write(reinterpret_cast<const char*>(at.data()), std::streamsize(at.size() * sizeof(uint32_t)));
        o.write(reinterpret_cast<const char*>(mc.partial.data()), std::streamsize(mc.partial.size()));
        put(o, uint64_t(at.back()));
        std::vector<uint16_t> buf;
        buf.reserve(1 << 16);
        auto out = [&]() { o.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(buf.size() * 2)); buf.clear(); };
        for (size_t k = 0; k < mc.size(); ++k)
            for (uint32_t i = mc.off[k]; i < mc.end(k); ++i) {
                buf.push_back(mc.mv[i]);
                if (buf.size() == buf.capacity()) out();
            }
        out();
        o.write(IDX_MAGIC, 8);   // the end mark: without it the file was cut off and is not used
        if (!o) { o.close(); fs::remove(tmp, ec); return false; }
    }
    fs::rename(tmp, target, ec);
    if (!ec) return true;
    fs::remove(tmp, ec);
    return false;
}

bool Database::load_index_cache(const std::string& path) {
    FileStamp st;
    if (cache_dir_.empty() || !stamp_of(path, st)) return false;
    cache_file_ = cache_name(cache_dir_, path);
    std::ifstream in(upath(cache_file_), std::ios::binary);
    if (!in) return false;
    char magic[8];
    uint32_t gsize = 0, npool = 0, ngames = 0;
    FileStamp fst;
    if (!in.read(magic, 8) || std::memcmp(magic, IDX_MAGIC, 8) || !get(in, gsize) || gsize != sizeof(Game) ||
        !get(in, fst.size) || !get(in, fst.mtime) || fst.size != st.size || fst.mtime != st.mtime || !get(in, npool) || npool == 0)
        return false;
    Pool pool;
    pool.str.clear(); pool.folded.clear(); pool.ids.clear();
    pool.str.reserve(npool); pool.folded.reserve(npool);
    std::string x;
    for (uint32_t i = 0; i < npool; ++i) {
        uint32_t n = 0;
        if (!get(in, n) || n > (1u << 20)) return false;
        x.resize(n);
        if (n && !in.read(x.data(), n)) return false;
        pool.ids.emplace(x, i);
        pool.folded.push_back(fold(x));
        pool.str.push_back(std::move(x));
        x = std::string();
    }
    if (!get(in, ngames) || ngames > (64u << 20)) return false;
    std::vector<Game> games(ngames);
    if (!in.read(reinterpret_cast<char*>(games.data()), std::streamsize(size_t(ngames) * sizeof(Game)))) return false;
    for (const Game& g : games)
        for (uint32_t s : {g.white, g.black, g.event, g.site, g.eco, g.date, g.round, g.fen})
            if (s >= npool) return false;
    auto mc = std::make_shared<MoveCache>();
    std::vector<uint32_t> at(size_t(ngames) + 1);
    mc->partial.resize(ngames);
    uint64_t nmv = 0;
    if (!in.read(reinterpret_cast<char*>(at.data()), std::streamsize(at.size() * sizeof(uint32_t))) ||
        !in.read(reinterpret_cast<char*>(mc->partial.data()), std::streamsize(ngames)) || !get(in, nmv) ||
        nmv != at.back() || nmv > (uint64_t(1) << 32) || !std::is_sorted(at.begin(), at.end()))
        return false;
    mc->len.resize(ngames);
    for (size_t k = 0; k < ngames; ++k) mc->len[k] = at[k + 1] - at[k];
    at.pop_back();
    mc->off = std::move(at);
    std::vector<uint16_t> buf(1 << 16);
    for (uint64_t done = 0; done < nmv; ) {
        const size_t k = size_t(std::min<uint64_t>(buf.size(), nmv - done));
        if (!in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(k * 2))) return false;
        mc->mv.append(buf.data(), k);
        done += k;
    }
    if (!in.read(magic, 8) || std::memcmp(magic, IDX_MAGIC, 8)) return false;
    plies_from(*mc, games);
    {
        std::ifstream f(upath(path), std::ios::binary);
        charset_ = guess_charset(f, st.size);
    }
    games_ = std::move(games);
    overlays_.clear();
    pool_ = std::move(pool);
    path_ = path;
    cache_ = std::move(mc);
    index_written_ = true;
    return true;
}

// ---- commands ----

void Database::cmd_open(long id, const std::vector<std::string>& a) {
    if (a.empty()) { end_err(id, "no path"); return; }
    const std::string how = a.size() > 1 ? a[1] : "";
    stop_tree();
    std::string err;
    pos_active_ = false; pos_plies_.clear(); move_active_ = false; move_plies_.clear(); filter_.clear(); sort_col_ = "n"; sort_dir_ = 1;
    cache_file_.clear();
    index_written_ = false;
    forget_moves();
    // Opening another database means the changes to the last one were given up: its journal goes. What an
    // interrupted save or append left beside the file is cleared before the file is read.
    journal_drop();
    if (how != "look") {
        // what stands there while another core writes is not a leftover
        const WriteLock lock(real_file(a[0]), 0);
        if (lock.held()) {
            std::error_code ec;
            fs::path tmp = real_file(a[0]);
            tmp += ".rsdb-tmp";
            fs::remove(tmp, ec);
            append_recover(upath(a[0]));
        }
    }
    // Taken before the file is read: a program that writes to it meanwhile is noticed by the next command.
    FileStamp before;
    stamp_of(a[0], before);
    try {
        if (!load_index_cache(a[0]) && !index_file(a[0], err)) { end_err(id, err); return; }
    } catch (const Cancelled&) {   // no database is open then
        games_.clear(); overlays_.clear(); view_.clear(); pool_ = Pool{}; path_.clear(); cache_file_.clear();
        no_changes();
        new_list();
        throw;
    }
    opened_ = before;
    rebuild_view();
    start_tree();
    if (how.empty()) journal_look();
    no_changes();
    new_list();
    end_ok(id, std::to_string(games_.size()) + '\t' + std::to_string(journal_pending_));
}

void Database::cmd_opentext(long id) {
    stop_tree();
    journal_drop();
    pos_active_ = false; pos_plies_.clear(); move_active_ = false; move_plies_.clear(); filter_.clear(); sort_col_ = "n"; sort_dir_ = 1;
    forget_moves();
    std::string text;
    text.swap(chunk_);
    index_text(std::move(text));
    rebuild_view();
    start_tree();
    no_changes();
    new_list();
    end_ok(id, std::to_string(games_.size()));
}

// Takes the number of the list off the arguments. True when another list has been opened since.
bool Database::from_old_list(std::vector<std::string>& args) const {
    if (args.empty() || args[0].size() < 2 || args[0][0] != '@') return false;
    const std::string n = args[0].substr(1);
    if (n.find_first_not_of("0123456789") != std::string::npos) return false;
    args.erase(args.begin());
    return n != std::to_string(list_);
}

// Sends every game (in list order, without deleted ones) as one percent-encoded row, so that the app can save an
// in-memory database
void Database::cmd_dump(long id) {
    std::ifstream f;
    if (!path_.empty()) f.open(upath(path_), std::ios::binary);
    static const char* hex = "0123456789ABCDEF";
    for (const Game& g : games_) {
        if (g.deleted) continue;
        std::string t = game_text(g, path_.empty() ? nullptr : &f), e;
        e.reserve(t.size() + t.size() / 4);
        for (unsigned char c : t) {
            if (c == '%' || c == '\t' || c == '\n' || c == '\r') { e += '%'; e += hex[c >> 4]; e += hex[c & 15]; }
            else e += char(c);
        }
        reply(id, "pgn", {e});
    }
    end_ok(id);
}

void Database::cmd_filter(long id, const std::vector<std::string>& a) {
    std::unordered_map<std::string, std::string> wanted;
    for (const auto& kv : a) {
        size_t e = kv.find('=');
        if (e == std::string::npos) continue;
        std::string v = kv.substr(e + 1);
        if (!v.empty()) wanted[kv.substr(0, e)] = v;
    }
    Pattern pat;
    MoveQuery mq;
    std::string err;
    if (!parse_pattern(wanted, pat, err) || !parse_move_query(wanted, mq, err)) { filter_ = wanted; end_err(id, err); return; }
    // A cancelled search leaves the filter and the list of the last one
    const bool new_pos = pat.active() && (!pos_active_ || pos_id_ != pat.id);
    const bool new_move = mq.active() && (!move_active_ || move_id_ != mq.id);
    if (new_pos && new_move) {
        const auto plies = pos_plies_;
        const std::string name = pos_id_;
        find_pattern(pat);
        try { find_moves(mq); } catch (const Cancelled&) { pos_plies_ = plies; pos_id_ = name; throw; }
    } else if (new_pos) find_pattern(pat);
    else if (new_move) find_moves(mq);
    if (sort_col_ == "Interest") score_interest();
    filter_ = std::move(wanted);
    pos_active_ = pat.active();
    move_active_ = mq.active();
    rebuild_view();
    size_t with_medals = 0;
    for (const Game& g : games_) with_medals += g.medals != 0 && !g.deleted;
    reply(id, "end", {"ok", std::to_string(view_.size()), std::to_string(with_medals)});
}

void Database::cmd_sort(long id, const std::vector<std::string>& a) {
    static const std::unordered_set<std::string> cols{"n", "White", "WhiteElo", "Black", "BlackElo", "Result", "ECO", "Event", "Date", "Time", "Interest"};
    if (a.size() < 2 || !cols.count(a[0])) { end_err(id, "column"); return; }
    if (a[0] == "Interest") score_interest();   // a "cancel" ends it here, before anything changed
    sort_col_ = a[0];
    sort_dir_ = to_int(a[1], 1) < 0 ? -1 : 1;
    apply_sort();
    end_ok(id, std::to_string(view_.size()));
}

void Database::cmd_rows(long id, const std::vector<std::string>& a) {
    if (sort_col_ == "Interest" && interest_.size() != games_.size()) apply_sort();
    const long start = a.size() > 0 ? std::max(0, to_int(a[0])) : 0;
    const long count = a.size() > 1 ? std::clamp(to_int(a[1]), 0, 2000) : 100;
    for (long i = start; i < std::min<long>(start + count, long(view_.size())); ++i) {
        const uint32_t gi = view_[size_t(i)];
        const Game& g = games_[gi];
        reply(id, "row", {std::to_string(i), std::to_string(gi), std::to_string(g.n),
            clean_field(pool_.str[g.white]), g.welo ? std::to_string(g.welo) : "",
            clean_field(pool_.str[g.black]), g.belo ? std::to_string(g.belo) : "",
            res_str(g.result), clean_field(pool_.str[g.eco]), clean_field(pool_.str[g.event]), clean_field(pool_.str[g.date]),
            std::to_string(ply_of(gi)), medal_names(g.medals, ','),
            time_control_str(g.tc_base, g.tc_inc), g.speed ? SPEEDS[g.speed] : "",
            interest_.size() == games_.size() ? std::to_string(interest_[gi]) : ""});
    }
    end_ok(id, std::to_string(view_.size()));
}

void Database::cmd_game(long id, const std::vector<std::string>& a) {
    const int gi = a.empty() ? -1 : to_int(a[0], -1);
    if (gi < 0 || size_t(gi) >= games_.size()) { end_err(id, "no such game"); return; }
    std::string text = to_utf8(game_text(games_[size_t(gi)]), charset_);
    size_t i = 0;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(i, e - i);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // split very long lines, because the app reads at most 64 KB per line
        // (at a space, because the app joins the parts with line breaks). A tab would end the field.
        std::replace(line.begin(), line.end(), '\t', ' ');
        for (size_t p = 0; p < line.size() || p == 0;) {
            size_t n = std::min<size_t>(30000, line.size() - p);
            if (p + n < line.size()) {
                const size_t sp = line.rfind(' ', p + n);
                if (sp != std::string::npos && sp > p) n = sp - p;
            }
            reply(id, "pgn", {line.substr(p, n)});
            p += n;
            if (p >= line.size()) break;
        }
        i = e + 1;
    }
    end_ok(id, std::to_string(ply_of(uint32_t(gi))));
}

void Database::cmd_tree(long id, const std::vector<std::string>& a) {
    if (!tree_ready_) { end_err(id, "notready"); return; }
    std::shared_ptr<Tree> tree;
    { std::lock_guard<std::mutex> lk(tree_mx_); tree = tree_; }
    Position pos;
    if (a.empty() || !tree || !set_normalized(pos, a[0])) { end_err(id, "fen"); return; }
    const auto [lo, hi] = tree->find(pos.key());
    std::vector<const TreeMove*> list;
    for (const TreeMove* x = lo; x != hi; ++x) list.push_back(x);
    std::stable_sort(list.begin(), list.end(), [](const TreeMove* x, const TreeMove* y) { return x->n > y->n; });
    for (const TreeMove* s : list) {
        Move m{s->move};
        std::string san = PGN::move_to_san(pos, m);
        while (!san.empty() && (san.back() == '+' || san.back() == '#')) san.pop_back();
        reply(id, "tm", {pos.uci_of(m), san, std::to_string(s->n), std::to_string(s->w), std::to_string(s->d),
            std::to_string(s->b), std::to_string(s->elo)});
    }
    end_ok(id, std::to_string(tree_plies_));
}

// Finds the first new move of a game by walking it through the opening tree.
// Rows:  th <ply> <games>                   database games that played the same move at each ply
//        alt <uci> <san> <games> <w> <d> <b> the database moves at the novelty position (most played first)
// End:   ok <novelty ply | -1> <state> <sentence>   state: novelty | deep (still known at the tree depth) |
//        end (the game ended inside the known moves) | none (the start position is not in the database)
void Database::cmd_theory(long id, const std::vector<std::string>& a) {
    if (!tree_ready_) { end_err(id, "notready"); return; }
    std::shared_ptr<Tree> tree;
    { std::lock_guard<std::mutex> lk(tree_mx_); tree = tree_; }
    Position pos;
    if (a.size() < 4 || !tree || !set_normalized(pos, a[3])) { end_err(id, "fen"); return; }
    const std::string label = a[0].empty() ? std::string("database") : a[0].substr(0, 60);
    const size_t first_move = 4;

    // the moves of the game, validated once, and the positions they were played in
    std::vector<uint16_t> game_moves;
    std::vector<uint64_t> game_keys;
    {
        Position p2 = pos;
        std::deque<StateInfo> st;
        for (size_t k = first_move; k < a.size() && k < first_move + 400; ++k) {
            Move m = p2.parse_uci_move(a[k]);
            if (m == MOVE_NONE) { end_err(id, "illegal move " + clean_field(a[k])); return; }
            game_moves.push_back(m.raw());
            game_keys.push_back(p2.key());
            st.emplace_back();
            p2.do_move(m, st.back());
        }
    }

    // Copies of this very game in the database (same players, same first moves) must not make its moves count as
    // known.
    std::vector<size_t> self_len;   // for each copy, the number of leading moves it shares with the game
    if (!a[1].empty() && !a[2].empty() && game_moves.size() >= 2) {
        auto wi = pool_.ids.find(clean_field(a[1])), bi = pool_.ids.find(clean_field(a[2]));
        if (wi != pool_.ids.end() && bi != pool_.ids.end()) {
            std::ifstream f;
            if (!path_.empty()) f.open(upath(path_), std::ios::binary);
            std::vector<std::string> sans;
            for (const Game& g : games_) {
                if (g.deleted || g.white != wi->second || g.black != bi->second || self_len.size() >= 32) continue;
                Position gp;
                if (!set_normalized(gp, g.fen ? pool_.str[g.fen] : std::string(Position::START_FEN)) || gp.key() != pos.key()) continue;
                mainline_sans(game_text(g, path_.empty() ? nullptr : &f), sans);
                std::deque<StateInfo> st;
                size_t same = 0;
                for (const auto& sn : sans) {
                    if (same >= game_moves.size()) break;
                    Move m = read_san(gp, sn);
                    if (m == MOVE_NONE || m.raw() != game_moves[same]) break;
                    ++same;
                    st.emplace_back();
                    gp.do_move(m, st.back());
                }
                // the same game and not one between namesakes
                if (same >= std::min({size_t(12), game_moves.size(), sans.size()})) self_len.push_back(same);
            }
        }
    }
    // copies of the game that played `move` in the position at `ply`, then or at another time they had it
    auto self_at = [&](size_t ply, uint16_t move) {
        for (size_t k = 0; k < std::min(game_moves.size(), size_t(tree_plies_)); ++k)
            if (game_moves[k] == move && game_keys[k] == game_keys[ply])
                return uint32_t(std::count_if(self_len.begin(), self_len.end(), [&](size_t len) { return len > k; }));
        return 0u;
    };

    auto move_text = [](int ply, const std::string& san) {   // ply: plies before the move, counted from the start of
                                                             // the game
        return std::to_string(ply / 2 + 1) + (ply % 2 ? "..." : ".") + san;
    };
    auto plain_san = [](const Position& p, Move m) {
        std::string san = PGN::move_to_san(p, m);
        while (!san.empty() && (san.back() == '+' || san.back() == '#')) san.pop_back();
        return san;
    };
    struct Alt { const TreeMove* s; uint32_t n; };
    std::deque<StateInfo> states;
    const int base_ply = pos.game_ply();
    std::string last_known;
    uint32_t last_n = 0;
    for (size_t ply = 0; ply < game_moves.size(); ++ply) {
        const int abs_ply = base_ply + int(ply);
        Move m{game_moves[ply]};
        std::vector<Alt> list;
        const auto [lo, hi] = tree->find(pos.key());
        for (const TreeMove* x = lo; x != hi; ++x) {
            uint32_t sub = self_at(ply, x->move);
            if (x->n > sub) list.push_back({x, x->n - sub});
        }
        std::stable_sort(list.begin(), list.end(), [](const Alt& x, const Alt& y) { return x.n > y.n; });
        if (list.empty()) {
            // not in the tree: either beyond its depth, or never played in the database
            const bool past_depth = int(ply) >= tree_plies_ && !last_known.empty();
            const std::string st = ply == 0 ? "none" : past_depth ? "deep" : "novelty";
            if (st == "novelty") {
                // all database games that reached this position ended here, or only the game's own copy went on
                std::string text = move_text(abs_ply, plain_san(pos, m)) + " is a new move (novelty): no other game of the " +
                    label + " went on from this position.";
                end_ok(id, std::to_string(ply + 1) + "\tnovelty\t" + text);
                return;
            }
            std::string text = ply == 0 ? std::string()
                : "The game follows the " + label + " up to " + last_known + " (the end of the opening tree, " +
                  std::to_string(tree_plies_) + " plies).";
            end_ok(id, "-1\t" + st + '\t' + text);
            return;
        }
        const Alt* hit = nullptr;
        for (const Alt& x : list) if (x.s->move == m.raw()) { hit = &x; break; }
        const std::string san = plain_san(pos, m);
        if (!hit) {
            uint32_t total = 0;
            for (const Alt& x : list) total += x.n;
            std::string alts;
            size_t shown = 0;
            const size_t show_n = std::min<size_t>(list.size(), 3);
            for (const Alt& x : list) {
                Move am{x.s->move};
                const std::string asan = plain_san(pos, am);
                reply(id, "alt", {pos.uci_of(am), asan, std::to_string(x.n), std::to_string(x.s->w),
                    std::to_string(x.s->d), std::to_string(x.s->b)});
                if (shown < show_n) {
                    if (shown) alts += shown + 1 == show_n ? " and " : ", ";
                    alts += move_text(abs_ply, asan) + " (" + std::to_string(x.n) + (x.n == 1 ? " game)" : " games)");
                    ++shown;
                }
            }
            if (list.size() > 3) alts += " among others";
            std::string text = move_text(abs_ply, san) + " is a new move (novelty): the " + label + " reached this position " +
                (total == 1 ? std::string("once") : std::to_string(total) + " times") + " and continued " + alts + '.';
            end_ok(id, std::to_string(ply + 1) + "\tnovelty\t" + text);
            return;
        }
        reply(id, "th", {std::to_string(ply + 1), std::to_string(hit->n)});
        last_known = move_text(abs_ply, san);
        last_n = hit->n;
        states.emplace_back();
        pos.do_move(m, states.back());
    }
    std::string text = last_known.empty() ? std::string()
        : "Every move of the game is in the " + label + " (up to " + last_known + ", " + std::to_string(last_n) +
          (last_n == 1 ? " game)." : " games).");
    end_ok(id, "-1\tend\t" + text);
}

void Database::cmd_players(long id, const std::vector<std::string>& a) {
    const std::string sort = a.size() > 0 ? a[0] : "n";
    const size_t limit = size_t(a.size() > 1 ? std::clamp(to_int(a[1]), 1, 20000) : 3000);
    struct P { uint32_t name; uint32_t n = 0, w = 0, b = 0, score2 = 0, known = 0, elo = 0; int first = 0, last = 0; };
    std::unordered_map<uint32_t, P> map;
    for (uint32_t gi : view_) {
        const Game& g = games_[gi];
        for (int side = 0; side < 2; ++side) {
            uint32_t nm = side ? g.black : g.white;
            if (!nm) continue;
            P& p = map.try_emplace(nm, P{nm}).first->second;
            p.n++; (side ? p.b : p.w)++;
            if (g.result != R_NONE) {
                p.known++;
                p.score2 += g.result == R_DRAW ? 1 : ((g.result == R_WHITE) == (side == 0)) ? 2 : 0;
            }
            p.elo = std::max<uint32_t>(p.elo, side ? g.belo : g.welo);
            if (g.year) { p.first = p.first ? std::min<int>(p.first, g.year) : g.year; p.last = std::max<int>(p.last, g.year); }
        }
    }
    // the spellings of one player become one row, under the spelling with the most games
    std::vector<P> list;
    list.reserve(map.size());
    for (auto& [k, v] : map) list.push_back(v);
    std::sort(list.begin(), list.end(), [](const P& x, const P& y) { return x.n != y.n ? x.n > y.n : x.name < y.name; });
    std::unordered_map<std::string, size_t> row;
    size_t rows = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        const P v = list[i];
        const auto [it, fresh] = row.try_emplace(same_player(pool_.folded[v.name]), rows);
        if (fresh) { list[rows++] = v; continue; }
        P& p = list[it->second];
        p.n += v.n; p.w += v.w; p.b += v.b; p.score2 += v.score2; p.known += v.known;
        p.elo = std::max(p.elo, v.elo);
        if (v.first) p.first = p.first ? std::min(p.first, v.first) : v.first;
        p.last = std::max(p.last, v.last);
    }
    list.resize(rows);
    std::sort(list.begin(), list.end(), [&](const P& x, const P& y) {
        if (sort == "name") return pool_.str[x.name] < pool_.str[y.name];
        if (sort == "elo") return x.elo != y.elo ? x.elo > y.elo : x.n > y.n;
        if (sort == "score") {
            double sx = x.known ? double(x.score2) / x.known : 0, sy = y.known ? double(y.score2) / y.known : 0;
            return sx != sy ? sx > sy : x.n > y.n;
        }
        return x.n != y.n ? x.n > y.n : pool_.str[x.name] < pool_.str[y.name];
    });
    for (size_t i = 0; i < std::min(limit, list.size()); ++i) {
        const P& p = list[i];
        reply(id, "pl", {clean_field(pool_.str[p.name]), std::to_string(p.n), std::to_string(p.w), std::to_string(p.b),
            std::to_string(p.score2), std::to_string(p.known), std::to_string(p.elo), std::to_string(p.first), std::to_string(p.last)});
    }
    end_ok(id, std::to_string(list.size()));
}

// Finds the player names that match a folded query. A name matches if it is the query or contains it as a whole word
// ("carlsen" matches "Carlsen, Magnus"). Returns one flag per string of the pool.
std::vector<char> Database::match_names(const std::string& query) const {
    std::vector<char> m(pool_.folded.size(), 0);
    const std::string q = same_player(query);
    if (q.empty()) return m;
    for (size_t i = 0; i < m.size(); ++i) {
        const std::string f = same_player(pool_.folded[i]);
        if (f == q) { m[i] = 1; continue; }
        size_t p = f.find(q);
        while (p != std::string::npos) {
            const bool l = p == 0 || !letter_at(f, p - 1);
            const bool r = p + q.size() >= f.size() || !letter_at(f, p + q.size());
            if (l && r) { m[i] = 1; break; }
            p = f.find(q, p + 1);
        }
    }
    return m;
}

// One player only: the name itself if it occurs, otherwise the matching name with the most games. The others are
// listed, because games of a namesake would make every number of a report wrong.
std::vector<Database::NameHit> Database::find_players(const std::string& query) const {
    const std::string q = same_player(query);
    const std::vector<char> mark = match_names(q);
    std::unordered_map<uint32_t, uint32_t> by;
    for (const Game& g : games_) {
        if (g.deleted) continue;
        if (mark[g.white]) ++by[g.white];
        if (mark[g.black] && g.black != g.white) ++by[g.black];
    }
    std::map<std::string, std::pair<NameHit, uint32_t>> names;   // same_player() -> the player, games of the most frequent spelling
    for (auto [nm, n] : by) {
        if (!nm) continue;
        auto& [x, top] = names[same_player(pool_.folded[nm])];
        x.games += n;
        if (n > top || (n == top && nm < x.pool)) { top = n; x.pool = nm; }
    }
    std::vector<NameHit> order;
    for (auto& [key, x] : names) { order.push_back(x.first); order.back().key = key; }
    std::stable_sort(order.begin(), order.end(), [&](const NameHit& x, const NameHit& y) {
        if ((x.key == q) != (y.key == q)) return x.key == q;
        return x.games > y.games;
    });
    return order;
}

std::vector<char> Database::spellings(const std::vector<NameHit>& hits) const {
    std::vector<char> m(pool_.folded.size(), 0);
    if (!hits.empty()) for (size_t i = 0; i < m.size(); ++i) m[i] = same_player(pool_.folded[i]) == hits[0].key;
    return m;
}

void Database::reply_names(long id, const std::vector<NameHit>& hits) {
    for (size_t i = 0; i < hits.size() && i < 12; ++i) reply(id, "name", {clean_field(pool_.str[hits[i].pool]), std::to_string(hits[i].games)});
}

// Writes the first `most` moves the way rsBase does, so that "Bb4", "Bb4+" and "Bf8-b4" are one move
static void same_notation(const std::string& fen, std::vector<std::string>& sans, size_t most) {
    Position pos;
    if (sans.empty() || !set_normalized(pos, fen)) return;
    std::deque<StateInfo> st;
    for (size_t k = 0; k < std::min(most, sans.size()); ++k) {
        const Move m = read_san(pos, sans[k]);
        if (m == MOVE_NONE) return;
        sans[k] = PGN::move_to_san(pos, m);
        pos.do_move(m, st.emplace_back());
    }
}

// A date to compare with others: what is unknown of it counts as the start of the year or month
static std::string known_date(std::string d) {
    std::replace(d.begin(), d.end(), '?', '0');
    return d;
}

// Player dossier: every game of one player in the whole database (the filter is ignored), from that player's side
void Database::cmd_report(long id, const std::vector<std::string>& a) {
    if (a.empty()) { end_err(id, "no player"); return; }
    const std::string q = fold(a[0]);
    if (q.empty()) { end_err(id, "no player"); return; }
    const std::vector<NameHit> hits = find_players(q);
    const std::vector<char> mark = spellings(hits);
    TournamentNames event_name(pool_, games_);
    auto matches = [&](uint32_t nm) { return mark[nm] != 0; };
    struct S { uint32_t n = 0, w = 0, d = 0, l = 0; };
    S tot[2];
    std::map<std::string, S> eco[2], line[2];
    std::ifstream f(upath(path_), std::ios::binary);
    std::vector<std::string> sans;
    int first = 0, last = 0;
    uint16_t elo = 0;
    // Performance. Only games against a rated opponent count; score in half points, opponents' Elo summed.
    struct Perf { uint32_t n = 0, score2 = 0, rated = 0, rated_score2 = 0; uint64_t opp = 0; };
    struct Year { Perf p; uint16_t peak = 0, last_elo = 0; std::string last_date; };
    struct Event { std::string name; int year = 0; Perf p; std::string last_date; };
    std::map<int, Year> years;
    std::map<std::pair<std::string, int>, Event> events;
    for (const Game& g : games_) {
        if (g.deleted) continue;
        int side = matches(g.white) ? 0 : matches(g.black) ? 1 : -1;
        if (side < 0) continue;
        {
            const uint16_t own = side ? g.belo : g.welo, opp = side ? g.welo : g.belo;
            const int sc = g.result == R_DRAW ? 1 : g.result == R_NONE ? -1 : (g.result == R_WHITE) == (side == 0) ? 2 : 0;
            const std::string date = known_date(pool_.str[g.date]);
            auto count = [&](Perf& p) {
                if (sc < 0) return;
                p.n++; p.score2 += uint32_t(sc);
                if (opp) { p.rated++; p.rated_score2 += uint32_t(sc); p.opp += opp; }
            };
            if (g.year) {
                Year& y = years[g.year];
                count(y.p);
                y.peak = std::max(y.peak, own);
                if (own && (y.last_date.empty() || date >= y.last_date)) { y.last_date = date; y.last_elo = own; }
            }
            if (g.event) {
                const std::string& name = event_name(g.event);
                Event& e = events[{name, g.year}];
                e.name = name; e.year = g.year;
                count(e.p);
                if (date > e.last_date) e.last_date = date;
            }
        }
        auto add = [&](S& x) {
            x.n++;
            if (g.result == R_DRAW) x.d++;
            else if (g.result == R_WHITE) (side == 0 ? x.w : x.l)++;
            else if (g.result == R_BLACK) (side == 1 ? x.w : x.l)++;
        };
        add(tot[side]);
        std::string e = pool_.str[g.eco];
        add(eco[side][e.empty() ? "?" : e.substr(0, 3)]);
        if (g.fen) sans.clear();   // the first moves from another start position are no opening
        else mainline_sans(game_text(g, &f), sans);
        same_notation(Position::START_FEN, sans, 4);
        if (sans.size() >= 2) add(line[side][sans[0] + " " + sans[1] + (sans.size() >= 4 ? " " + sans[2] + " " + sans[3] : "")]);
        else if (sans.size() == 1) add(line[side][sans[0]]);
        if (g.year) { first = first ? std::min<int>(first, g.year) : g.year; last = std::max<int>(last, g.year); }
        elo = std::max<uint16_t>(elo, side ? g.belo : g.welo);
    }
    const char* col[2] = {"w", "b"};
    for (int c = 0; c < 2; ++c) {
        reply(id, "tot", {col[c], std::to_string(tot[c].n), std::to_string(tot[c].w), std::to_string(tot[c].d), std::to_string(tot[c].l)});
        for (auto* m : {&eco[c], &line[c]}) {
            std::vector<std::pair<std::string, S>> v(m->begin(), m->end());
            std::sort(v.begin(), v.end(), [](const auto& x, const auto& y) { return x.second.n != y.second.n ? x.second.n > y.second.n : x.first < y.first; });
            if (v.size() > 15) v.resize(15);
            for (auto& [k, x] : v)
                reply(id, m == &eco[c] ? "eco" : "line", {col[c], clean_field(k), std::to_string(x.n), std::to_string(x.w), std::to_string(x.d), std::to_string(x.l)});
        }
    }
    // Performance rating: average opponent + 400 · log10(p / (1 − p)), with p capped so that 100% and 0% give ±800
    auto tpr = [](const Perf& p) -> std::string {
        if (p.rated < 3) return "";
        double sc = std::clamp(p.rated_score2 / (2.0 * p.rated), 1.0 / 101, 100.0 / 101);
        double dp = std::clamp(400.0 * std::log10(sc / (1 - sc)), -800.0, 800.0);
        return std::to_string(int(std::lround(double(p.opp) / p.rated + dp)));
    };
    auto avg = [](const Perf& p) { return p.rated ? std::to_string(int(std::lround(double(p.opp) / p.rated))) : std::string(); };
    for (auto& [yr, y] : years)
        reply(id, "year", {std::to_string(yr), std::to_string(y.p.n), std::to_string(y.p.score2),
            y.peak ? std::to_string(y.peak) : "", y.last_elo ? std::to_string(y.last_elo) : "", tpr(y.p)});
    std::vector<const Event*> ev;
    for (auto& [k, e] : events) if (e.p.n) ev.push_back(&e);
    std::sort(ev.begin(), ev.end(), [](const Event* x, const Event* y) { return x->last_date != y->last_date ? x->last_date > y->last_date : x->year > y->year; });
    if (ev.size() > 40) ev.resize(40);
    for (const Event* e : ev)
        reply(id, "event", {clean_field(e->name), e->year ? std::to_string(e->year) : "", std::to_string(e->p.n),
            std::to_string(e->p.score2), avg(e->p), tpr(e->p)});
    reply_names(id, hits);
    end_ok(id, (hits.empty() ? std::string() : clean_field(pool_.str[hits[0].pool])) + "\t" + std::to_string(first) + "\t" + std::to_string(last) + "\t" + std::to_string(elo));
}

// The rows of an opening or endgame index that have games, sorted and sent.
void Database::index_rows(long id, std::vector<IndexRow>& found, const std::vector<std::string>& a) {
    const std::string sort = a.empty() ? "n" : a[0];
    const size_t limit = size_t(a.size() > 1 ? std::clamp(to_int(a[1]), 1, 20000) : 3000);
    std::erase_if(found, [](const IndexRow& o) { return !o.n; });
    const auto value = [&](const IndexRow& o) -> double {
        const double known = std::max(1u, o.n - o.res[R_NONE]);
        if (sort == "w") return o.res[R_WHITE] / known;
        if (sort == "d") return o.res[R_DRAW] / known;
        if (sort == "b") return o.res[R_BLACK] / known;
        if (sort == "elo") return o.rated ? double(o.elo) / o.rated : 0;
        return sort == "eco" ? 0 : o.n;
    };
    std::stable_sort(found.begin(), found.end(), [&](const IndexRow& x, const IndexRow& y) { return value(x) > value(y); });
    for (size_t i = 0; i < std::min(limit, found.size()); ++i) {
        const IndexRow& o = found[i];
        reply(id, "op", {o.code, std::to_string(o.n), std::to_string(o.res[R_WHITE]), std::to_string(o.res[R_DRAW]), std::to_string(o.res[R_BLACK]),
            std::to_string(o.rated ? (o.elo + o.rated / 2) / o.rated : 0), std::to_string(o.first), std::to_string(o.last)});
    }
}

void Database::cmd_openings(long id, const std::vector<std::string>& a) {
    std::vector<IndexRow> found(500);
    std::vector<int> code_of(pool_.str.size(), -2);   // text of an ECO tag -> 0 for A00 to 499 for E99, -1 for none
    uint64_t without = 0;
    for (uint32_t gi : view_) {
        const Game& g = games_[gi];
        int& code = code_of[g.eco];
        if (code == -2) code = eco_code(pool_.str[g.eco]);
        if (code < 0) { ++without; continue; }
        found[size_t(code)].add(g);
    }
    for (int i = 0; i < 500; ++i) found[size_t(i)].code = std::string(1, char('A' + i / 100)) + char('0' + i / 10 % 10) + char('0' + i % 10);
    index_rows(id, found, a);
    end_ok(id, std::to_string(found.size()) + '\t' + std::to_string(without));
}

// The pieces a side can have in an endgame, besides king and pawns, as numbers of Q R B N
static constexpr int8_t ENDING[11][4] = {{0, 0, 0, 0}, {0, 0, 0, 1}, {0, 0, 1, 0}, {0, 1, 0, 0}, {1, 0, 0, 0}, {0, 0, 0, 2},
    {0, 0, 1, 1}, {0, 0, 2, 0}, {0, 1, 0, 1}, {0, 1, 1, 0}, {0, 2, 0, 0}};
static constexpr int ENDING_PLIES = 8;   // an endgame counts when it lasts this long

void Database::cmd_endings(long id, const std::vector<std::string>& a) {
    // the number of an endgame: 11 * White's row in the table + Black's, or -1
    static const std::vector<int8_t> row_of = [] {
        std::vector<int8_t> v(81, -1);
        for (int i = 0; i < 11; ++i) v[size_t(ENDING[i][0] * 27 + ENDING[i][1] * 9 + ENDING[i][2] * 3 + ENDING[i][3])] = int8_t(i);
        return v;
    }();
    const auto kind = [&](const Position& p) {
        int k = 0;
        for (Color c : {WHITE, BLACK}) {
            int at = 0;
            for (PieceType t : {QUEEN, ROOK, BISHOP, KNIGHT}) {
                const int n = Bitboards::popcount(p.pieces(c, t));
                if (n > 2) return -1;
                at = at * 3 + n;
            }
            if (row_of[size_t(at)] < 0) return -1;
            k = k * 11 + row_of[size_t(at)];
        }
        return k;
    };
    const std::shared_ptr<const MoveCache> cache = moves(view_.size());
    const unsigned T = worker_count();
    std::vector<std::vector<IndexRow>> part(T, std::vector<IndexRow>(121));
    std::vector<uint32_t> none(T, 0);
    std::atomic<uint32_t> next{0}, done{0};
    const uint32_t N = uint32_t(view_.size());
    std::vector<std::thread> th;
    for (unsigned t = 0; t < T; ++t) th.emplace_back([&, t] {
        Position pos;
        for (uint32_t from; (from = next.fetch_add(256)) < N && !stop_; done.fetch_add(256))
            for (uint32_t i = from; i < std::min(N, from + 256); ++i) {
                const uint32_t gi = view_[i];
                const Game& g = games_[gi];
                if (g.fen ? !set_normalized(pos, pool_.str[g.fen]) : !pos.set_fen(Position::START_FEN)) continue;
                bool cut = false;
                const std::vector<uint16_t> own = cache ? std::vector<uint16_t>{} : read_line(g, cut);
                const size_t n = cache ? cache->len[gi] : own.size();
                std::bitset<121> seen;
                int now = kind(pos), run = 1;
                for (size_t k = 0; k < n; ++k) {
                    const Move m = Move(cache ? cache->mv[cache->off[gi] + k] : own[k]);
                    const bool same = !pos.is_capture(m) && m.type_of() != PROMOTION;
                    pos.do_move_internal(m);
                    const int then = same ? now : kind(pos);
                    run = then == now ? run + 1 : 1;
                    now = then;
                    if (now >= 0 && run == ENDING_PLIES && !seen[size_t(now)]) { seen.set(size_t(now)); part[t][size_t(now)].add(g); }
                }
                none[t] += seen.none();
            }
    });
    watch(th, done, N, "find");
    std::vector<IndexRow>& all = part[0];
    for (size_t k = 0; k < 121; ++k) {
        for (unsigned t = 1; t < T; ++t) all[k].add(part[t][k]);
        // as the filter "mat" wants it: Q R B N and pawns of White, then of Black
        for (const int8_t* r : {ENDING[k / 11], ENDING[k % 11]})
            for (int i = 0; i < 5; ++i) all[k].code += (all[k].code.empty() ? "" : ",") + (i < 4 ? std::to_string(r[i]) : std::string());
    }
    index_rows(id, all, a);
    end_ok(id, std::to_string(all.size()) + '\t' + std::to_string(std::accumulate(none.begin(), none.end(), 0u)));
}

void Database::cmd_events(long id, const std::vector<std::string>& a) {
    const std::string sort = a.size() > 0 ? a[0] : "last";
    const size_t limit = size_t(a.size() > 1 ? std::clamp(to_int(a[1]), 1, 20000) : 3000);
    struct E { std::string name; uint32_t site = 0, n = 0, players = 0; int first = 0, last = 0; };
    std::vector<E> found;
    std::vector<uint32_t> slot(pool_.str.size(), UINT32_MAX);   // event name -> its place in found
    TournamentNames tournament(pool_, games_);
    std::unordered_map<std::string, uint32_t> places;           // tournament -> its place in found
    for (uint32_t gi : view_) {
        const Game& g = games_[gi];
        if (!g.event) continue;
        if (slot[g.event] == UINT32_MAX) {
            const std::string& name = tournament(g.event);
            const auto [it, added] = places.try_emplace(name, uint32_t(found.size()));
            if (added) found.emplace_back().name = name;
            slot[g.event] = it->second;
        }
        E& e = found[slot[g.event]];
        e.n++;
        if (!e.site && g.site) e.site = g.site;
        if (g.year) { e.first = e.first ? std::min<int>(e.first, g.year) : g.year; e.last = std::max<int>(e.last, g.year); }
    }
    {
        // the players of each tournament, counted once: its games side by side, and for each name the last
        // tournament it was seen in
        std::vector<uint32_t> at(found.size() + 1, 0);
        for (size_t k = 0; k < found.size(); ++k) at[k + 1] = at[k] + found[k].n;
        std::vector<uint32_t> order(at.back());
        for (uint32_t gi : view_) if (games_[gi].event) order[at[slot[games_[gi].event]]++] = gi;
        std::vector<uint32_t> seen(pool_.str.size(), UINT32_MAX);
        for (uint32_t gi : order) {
            const uint32_t k = slot[games_[gi].event];
            for (uint32_t nm : {games_[gi].white, games_[gi].black}) if (nm && seen[nm] != k) { seen[nm] = k; found[k].players++; }
        }
    }
    std::vector<const E*> list;
    list.reserve(found.size());
    for (const E& e : found) list.push_back(&e);
    std::sort(list.begin(), list.end(), [&](const E* x, const E* y) {
        if (sort == "name") return x->name < y->name;
        if (sort == "n") return x->n != y->n ? x->n > y->n : x->name < y->name;
        return x->last != y->last ? x->last > y->last : x->name < y->name;
    });
    for (size_t i = 0; i < std::min(limit, list.size()); ++i) {
        const E& e = *list[i];
        reply(id, "ev", {clean_field(e.name), clean_field(pool_.str[e.site]), std::to_string(e.first), std::to_string(e.last),
            std::to_string(e.n), std::to_string(e.players)});
    }
    end_ok(id, std::to_string(list.size()));
}

void Database::cmd_event(long id, const std::vector<std::string>& a) {
    const std::string name = a.empty() ? "" : a[0], base(event_without_round(name));
    // the list of tournaments joins rounds under a name that no event has itself
    const bool rounds = base != name || std::none_of(games_.begin(), games_.end(), [&](const Game& g) { return !g.deleted && pool_.str[g.event] == name; });
    std::vector<int8_t> known(pool_.str.size(), -1);   // event names: -1 not seen yet, 1 belongs to the tournament
    size_t joined = 0;
    for (const Game& g : games_) {
        if (g.deleted) continue;
        int8_t& k = known[g.event];
        if (k < 0) {
            const std::string& e = pool_.str[g.event];
            // the name of an event without a round stands for itself only
            k = e == name || (rounds && event_without_round(e) == base);
            joined += size_t(k);
        }
        if (!k) continue;
        reply(id, "xg", {clean_field(pool_.str[g.white]), clean_field(pool_.str[g.black]), res_str(g.result),
            std::to_string(g.welo), std::to_string(g.belo), clean_field(pool_.str[g.date])});
    }
    end_ok(id, clean_field(joined > 1 ? base : name));
}

void Database::cmd_dups(long id, const std::vector<std::string>& a) {
    const bool remove = !a.empty() && a[0] == "remove";
    std::unordered_map<std::string, uint32_t> seen;
    std::vector<uint32_t> dups;
    std::ifstream f(upath(path_), std::ios::binary);
    std::vector<std::string> sans;
    // With the move cache, games from the normal start whose whole main line was read are compared by their moves (by
    // hash, then move by move when two hashes meet). All others are compared by their text.
    const std::shared_ptr<const MoveCache> cache = moves(games_.size());
    std::unordered_map<uint64_t, uint32_t> by_hash;
    auto same = [&](uint32_t x, uint32_t y) {
        const Game& gx = games_[x]; const Game& gy = games_[y];
        if (gx.white != gy.white || gx.black != gy.black || gx.result != gy.result || gx.date != gy.date) return false;
        const uint32_t ax = cache->off[x], bx = cache->end(x), ay = cache->off[y], by = cache->end(y);
        if (bx - ax != by - ay) return false;
        for (uint32_t i = 0; i < bx - ax; ++i) if (cache->mv[ax + i] != cache->mv[ay + i]) return false;
        return true;
    };
    if (cache) by_hash.reserve(games_.size());
    auto t0 = Clock::now();
    for (uint32_t gi = 0; gi < games_.size(); ++gi) {
        if (gi % 256 == 0 && stop_) throw Cancelled{};
        if (gi % 256 == 0 && Clock::now() - t0 > std::chrono::milliseconds(300)) {
            t0 = Clock::now();
            emit("0\tprogress\tfind\t" + std::to_string(gi) + '\t' + std::to_string(games_.size()));
        }
        const Game& g = games_[gi];
        if (g.deleted) continue;
        if (cache && !g.fen && !cache->partial[gi]) {
            uint64_t h = 1469598103934665603ULL;
            auto mix = [&](uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2); };
            mix(g.white); mix(g.black); mix(g.result); mix(g.date);
            for (uint32_t i = cache->off[gi]; i < cache->end(gi); ++i) mix(cache->mv[i]);
            auto [it, fresh] = by_hash.try_emplace(h, gi);
            if (!fresh && same(it->second, gi)) { dups.push_back(gi); continue; }
            if (fresh) continue;
            // a different game with the same hash, which practically never happens: compare it by its text below
        }
        mainline_sans(game_text(g, &f), sans);
        std::string key = std::to_string(g.white) + '|' + std::to_string(g.black) + '|' + std::to_string(g.result) + '|' + std::to_string(g.date) + '|';
        // the start position too: a set of exercises has many "?" - "?" games with the same single move
        if (g.fen) {
            const std::string& fen = pool_.str[g.fen];
            size_t to = 0;
            for (int field = 0; field < 4 && to < fen.size(); ++field) to = std::min(fen.find(' ', to), fen.size() - 1) + 1;
            key.append(fen, 0, to) += '|';
        }
        same_notation(g.fen ? pool_.str[g.fen] : std::string(Position::START_FEN), sans, sans.size());
        for (const auto& s : sans) { key += s; key += ' '; }
        if (!seen.emplace(std::move(key), gi).second) dups.push_back(gi);
    }
    if (remove && !dups.empty()) {
        // the journal gets the games themselves: found again after a crash, the list could come out in another order
        std::string list;
        for (uint32_t gi : dups) { games_[gi].deleted = true; if (!list.empty()) list += ','; list += std::to_string(gi); }
        start_tree();
        rebuild_view();
        note_change(dups.size(), "delete " + list);
    }
    end_ok(id, std::to_string(dups.size()));
}

void Database::cmd_putend(long id, const std::vector<std::string>& a) {
    const int gi = a.empty() ? -1 : to_int(a[0], -1);
    std::string text;
    text.swap(chunk_);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    text += '\n';
    if (gi >= 0 && size_t(gi) < games_.size()) {
        Game& g = games_[size_t(gi)];
        if (g.overlay >= 0) overlays_[size_t(g.overlay)] = text;
        else { overlays_.push_back(text); g.overlay = int32_t(overlays_.size() - 1); }
        index_headers(g, text);
        // what was found in the old text no longer counts
        replaced_.push_back(uint32_t(gi));
        pos_id_.clear(); move_id_.clear(); interest_.clear();
        start_tree();
        rebuild_view();
        note_change(1, "put " + std::to_string(gi) + ' ' + pct_encode(text));
        end_ok(id, std::to_string(gi));
        return;
    }
    Game g;
    overlays_.push_back(text);
    g.overlay = int32_t(overlays_.size() - 1);
    g.n = uint32_t(games_.size() + 1);
    index_headers(g, text);
    games_.push_back(g);
    pos_id_.clear(); move_id_.clear(); interest_.clear();
    start_tree();
    rebuild_view();
    note_change(1, "put -1 " + pct_encode(text));
    end_ok(id, std::to_string(games_.size() - 1));
}

// delete / undelete: a comma-separated list of game indices
void Database::cmd_delete(long id, const std::vector<std::string>& a, bool del) {
    if (a.empty()) { end_err(id, "no games"); return; }
    int changed = 0;
    std::string_view list = a[0];
    size_t i = 0;
    while (i < list.size()) {
        size_t j = list.find(',', i);
        if (j == std::string_view::npos) j = list.size();
        const int gi = to_int(list.substr(i, j - i), -1);
        if (gi >= 0 && size_t(gi) < games_.size() && games_[size_t(gi)].deleted != del) { games_[size_t(gi)].deleted = del; ++changed; }
        i = j + 1;
    }
    if (changed) { rebuild_view(); start_tree(); }
    note_change(uint64_t(changed), std::string(del ? "delete " : "undelete ") + pct_encode(a[0]));
    end_ok(id, std::to_string(changed));
}

// Copies games to the end of another PGN file, which is created when missing: "append <path> <gid,gid,...>". The open
// database is not changed. Deleted games and unknown numbers are skipped. The text is written as UTF-8.
void Database::cmd_append(long id, const std::vector<std::string>& a) {
    if (a.size() < 2) { end_err(id, "usage: append <path> <games>"); return; }
    const std::string& target = a[0];
    std::error_code ec;
    const fs::path tp = upath(target);
    if (!path_.empty() && fs::exists(tp, ec) && fs::equivalent(tp, upath(path_), ec)) {
        end_err(id, "These games are already in this database"); return;
    }
    std::vector<uint32_t> pick;
    std::string_view list = a[1];
    for (size_t i = 0; i < list.size();) {
        size_t j = list.find(',', i);
        if (j == std::string_view::npos) j = list.size();
        const int gi = to_int(list.substr(i, j - i), -1);
        if (gi >= 0 && size_t(gi) < games_.size() && !games_[size_t(gi)].deleted) pick.push_back(uint32_t(gi));
        i = j + 1;
    }
    if (pick.empty()) { end_ok(id, "0"); return; }
    if (std::ifstream in(tp, std::ios::binary); in && starts_as_utf16(in)) { end_err(id, UTF16_FILE); return; }
    const WriteLock lock(tp, WRITE_WAIT_MS);
    if (!lock.held()) { end_err(id, "Could not write the file"); return; }
    append_recover(tp);
    std::ofstream o(append_text(tp), std::ios::binary | std::ios::trunc);
    if (!o) { end_err(id, "Could not write the file"); return; }
    std::ifstream f;
    if (!path_.empty()) f.open(upath(path_), std::ios::binary);
    size_t written = 0;
    for (uint32_t gi : pick) {
        std::string t = to_utf8(game_text(games_[gi], path_.empty() ? nullptr : &f), charset_);
        while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) t.pop_back();
        if (t.empty()) continue;
        if (written) o << '\n';
        o << t << '\n';
        ++written;
    }
    o.close();
    if (!o) { append_end(tp); end_err(id, "Could not write the file"); return; }
    if (written && !append_join(tp, false)) { end_err(id, "Could not write the file"); return; }
    append_end(tp);
    end_ok(id, std::to_string(written));
}

// Counts the games in a PGN file without opening it as the database: "filecount <path>" (0 when it does not exist)
void Database::cmd_filecount(long id, const std::vector<std::string>& a) {
    if (a.empty()) { end_err(id, "no path"); return; }
    std::ifstream f(upath(a[0]), std::ios::binary);
    if (!f) { end_ok(id, "0"); return; }
    // Same rule as in index_stream: a tag line outside a comment (or right after a blank line) that follows move text
    // closes the game, and any other text starts one.
    long games = 0;
    bool in_game = false, in_moves = false, prev_blank = true, first = true;
    int brace = 0;
    std::string line;
    while (std::getline(f, line)) {
        std::string_view v(line);
        if (first && v.size() >= 3 && (unsigned char)v[0] == 0xEF && (unsigned char)v[1] == 0xBB && (unsigned char)v[2] == 0xBF) v.remove_prefix(3);
        first = false;
        const bool blank = v.find_first_not_of(" \t\r") == std::string_view::npos;
        if (is_tag_line(v) && (brace == 0 || prev_blank)) {
            brace = 0;
            if (in_moves) { in_game = in_moves = false; }
            if (!in_game) { in_game = true; ++games; }
        } else if (!blank) {
            if (!in_game) { in_game = true; ++games; }
            in_moves = true;
            for (char c : v) {
                if (c == ';' && brace == 0) break;
                if (c == '{') ++brace; else if (c == '}' && brace) --brace;
            }
        }
        prev_blank = blank;
    }
    end_ok(id, std::to_string(games));
}

// Sets a tag of a game: in place of the one with this name, otherwise after the last one (Event: before the first,
// where many programs expect it). The new text becomes the game's overlay, so "save" writes it. An empty value takes
// the tag out.
void Database::set_tag(Game& g, const char* name, const std::string& value, std::ifstream* f) {
    const std::string text = game_text(g, f);
    std::string head, rest, esc;
    for (char c : value) { if (c == '"' || c == '\\') esc += '\\'; esc += c; }
    const std::string tag = std::string("[") + name + " \"" + esc + "\"]" + (text.find("]\r\n") != std::string::npos ? "\r\n" : "\n");
    bool in_tags = true, done = value.empty();
    size_t i = 0;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        std::string_view line(text.data() + i, e - i);
        if (in_tags && is_tag_line(line)) {
            std::string key, val;
            if (!(parse_tag(line, key, val) && key == name)) { head.append(line); head += '\n'; }
            else if (!done) { head += tag; done = true; }
        } else {
            in_tags = false;
            rest.append(line); rest += '\n';
        }
        i = e + 1;
    }
    // A game with ChessBase medals in its comments keeps an empty tag when the list is emptied; without the tag
    // those medals would count again.
    const std::string_view key = name;
    if (!done || (value.empty() && key == "Medals" && rest.find("[%mdl") != std::string::npos)) head.insert(key == "Event" ? 0 : head.size(), tag);
    if (!head.empty() && !rest.empty() && rest[0] != '\n' && rest[0] != '\r') head += '\n';
    std::string out = head + rest;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    out += '\n';
    if (g.overlay >= 0) overlays_[size_t(g.overlay)] = out;
    else { overlays_.push_back(out); g.overlay = int32_t(overlays_.size() - 1); }
    index_headers(g, out);
}

// Sets a game's medals, kept in its [Medals] tag
void Database::cmd_medals(long id, const std::vector<std::string>& a) {
    const int gi = a.empty() ? -1 : to_int(a[0], -1);
    if (gi < 0 || size_t(gi) >= games_.size()) { end_err(id, "no such game"); return; }
    const uint16_t bits = parse_medals(a.size() > 1 ? a[1] : "");
    Game& g = games_[size_t(gi)];
    set_tag(g, "Medals", medal_names(bits, ' '));
    rebuild_view();
    note_change(1, "medals " + std::to_string(gi) + (a.size() > 1 && !a[1].empty() ? ' ' + pct_encode(a[1]) : std::string()));
    end_ok(id, medal_names(g.medals, ','));
}

// Spellings of player names over the whole database, without deleted games
void Database::cmd_names(long id, const std::vector<std::string>& a) {
    const size_t limit = size_t(a.empty() ? 2000 : std::clamp(to_int(a[0], 2000), 1, 20000));
    std::vector<uint32_t> slot(pool_.str.size(), UINT32_MAX);
    std::vector<NameStat> stats;
    std::vector<uint32_t> pool_of;
    for (const Game& g : games_) {
        if (g.deleted) continue;
        for (uint32_t nm : {g.white, g.black}) {
            if (!nm) continue;
            if (slot[nm] == UINT32_MAX) {
                slot[nm] = uint32_t(stats.size());
                stats.push_back(NameStat{pool_.str[nm], 0, 0, 0});
                pool_of.push_back(nm);
            }
            NameStat& s = stats[slot[nm]];
            ++s.games;
            if (g.year) { s.first = s.first ? std::min<int>(s.first, g.year) : g.year; s.last = std::max<int>(s.last, g.year); }
        }
    }
    const auto groups = group_name_variants(stats);
    size_t k = 0;
    for (; k < groups.size() && k < limit; ++k)
        for (uint32_t m : groups[k].members)
            reply(id, "nm", {std::to_string(k), std::to_string(groups[k].kind), clean_field(stats[m].name), std::to_string(stats[m].games),
                             std::to_string(stats[m].first), std::to_string(stats[m].last)});
    end_ok(id, std::to_string(groups.size()));
}

// Rewrites the White and Black tags of the games of some names (exact spellings) to one spelling
void Database::cmd_rename(long id, const std::vector<std::string>& a) {
    if (a.size() < 2) { end_err(id, "usage: rename <to> <from>..."); return; }
    std::string op = "rename";
    for (const auto& name : a) { op += ' '; op += pct_encode(name); }
    rename_groups(id, {a}, op);
}

// The groups of the names dialog in one pass. One command per group read every game again for each of them: minutes
// for the 2,000 groups the titled players' games have.
void Database::cmd_renameall(long id) {
    std::string text;
    text.swap(chunk_);
    std::vector<NameGroup> groups;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        NameGroup g;
        std::istringstream fields(line);
        for (std::string name; std::getline(fields, name, '\t');) g.push_back(name);
        if (g.size() >= 2) groups.push_back(std::move(g));
    }
    if (groups.empty()) { end_err(id, "no names"); return; }
    rename_groups(id, groups, "renameall " + pct_encode(text));
}

// `op` is the line for the change journal
void Database::rename_groups(long id, const std::vector<NameGroup>& groups, const std::string& op) {
    std::vector<std::string> tag_value;             // the new spelling of each group, escaped for a PGN tag
    std::vector<int32_t> group_of(pool_.str.size(), -1);   // name -> its group; -1 = this name stays
    bool any = false;
    for (const NameGroup& a : groups) {
        const std::string to = to_utf8(a[0], Charset::Western);
        if (to.empty() || to.size() > 200 || to.find_first_of("\t\r\n") != std::string::npos || to == "?") { end_err(id, "bad name"); return; }
        for (size_t i = 1; i < a.size(); ++i) {
            auto it = pool_.ids.find(to_utf8(a[i], Charset::Western));
            if (it != pool_.ids.end() && it->second && pool_.str[it->second] != to) { group_of[it->second] = int32_t(tag_value.size()); any = true; }
        }
        std::string esc;
        for (char c : to) { if (c == '"' || c == '\\') esc += '\\'; esc += c; }
        tag_value.push_back(std::move(esc));
    }
    if (!any) { end_ok(id, "0"); return; }
    std::ifstream f;
    if (!path_.empty()) f.open(upath(path_), std::ios::binary);
    size_t changed = 0;
    for (Game& g : games_) {
        auto marked = [&](uint32_t k) { return k < group_of.size() && group_of[k] >= 0; };
        if (g.deleted || !(marked(g.white) || marked(g.black))) continue;
        const std::string text = game_text(g, path_.empty() ? nullptr : &f);
        std::string out;
        out.reserve(text.size() + 32);
        bool in_tags = true;
        size_t i = 0;
        while (i < text.size()) {
            size_t e = text.find('\n', i);
            const size_t stop = e == std::string::npos ? text.size() : e;
            std::string_view line(text.data() + i, stop - i);
            std::string key, val;
            if (in_tags && is_tag_line(line)) {
                if (parse_tag(line, key, val) && (key == "White" || key == "Black")) {
                    auto it = pool_.ids.find(to_utf8(val, charset_));
                    if (it != pool_.ids.end() && marked(it->second)) {
                        const bool cr = !line.empty() && line.back() == '\r';
                        out += "[" + key + " \"" + tag_value[size_t(group_of[it->second])] + "\"]";
                        if (cr) out += '\r';
                        if (e != std::string::npos) out += '\n';
                        i = stop + 1;
                        continue;
                    }
                }
            } else if (line.find_first_not_of(" \t\r") != std::string_view::npos) in_tags = false;
            out.append(line);
            if (e != std::string::npos) out += '\n';
            i = stop + 1;
        }
        if (g.overlay >= 0) overlays_[size_t(g.overlay)] = out;
        else { overlays_.push_back(out); g.overlay = int32_t(overlays_.size() - 1); }
        index_headers(g, out);
        ++changed;
    }
    if (changed) { rebuild_view(); start_tree(); }
    if (changed) note_change(uint64_t(changed), op);
    end_ok(id, std::to_string(changed));
}

void Database::cmd_settag(long id, const std::vector<std::string>& a) {
    static const std::unordered_set<std::string> plain{"Event", "Site", "Date", "Round", "White", "Black", "WhiteElo", "BlackElo", "ECO", "TimeControl", "Annotator"};
    if (a.size() < 2 || !plain.count(a[1])) { end_err(id, "usage: settag <games> <tag> <text>"); return; }
    std::string value = a.size() > 2 ? to_utf8(a[2], Charset::Western) : std::string();
    std::erase_if(value, [](unsigned char c) { return c < 32 || c == 127; });
    // these seven are in every game of a PGN file, with a question mark for what is not known
    if (value.empty()) value = a[1] == "Date" ? "????.??.??" : a[1] == "Event" || a[1] == "Site" || a[1] == "Round" || a[1] == "White" || a[1] == "Black" ? "?" : "";
    std::ifstream f;
    if (!path_.empty()) f.open(upath(path_), std::ios::binary);
    size_t changed = 0;
    std::istringstream list(a[0]);
    for (std::string n; std::getline(list, n, ',');) {
        const int gi = to_int(n, -1);
        if (gi < 0 || size_t(gi) >= games_.size() || games_[size_t(gi)].deleted) continue;
        set_tag(games_[size_t(gi)], a[1].c_str(), value, path_.empty() ? nullptr : &f);
        ++changed;
    }
    if (changed) { rebuild_view(); start_tree(); note_change(uint64_t(changed), "settag " + pct_encode(a[0]) + ' ' + a[1] + (value.empty() ? "" : ' ' + pct_encode(value))); }
    end_ok(id, std::to_string(changed));
}

void Database::cmd_ecofill(long id) {
    constexpr size_t MAX_PLY = 40;    // as in the app, which names the opening on the board
    std::string text;
    text.swap(chunk_);
    struct Line { std::string code; size_t plies; };
    std::unordered_map<Key, Line> table;
    Position pos;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream words(line);
        std::string code, san;
        if (!(words >> code) || eco_code(code) < 0 || !pos.set_fen(Position::START_FEN)) continue;
        size_t n = 0;
        while (words >> san) {
            const Move m = read_san(pos, san);
            if (m == MOVE_NONE) { n = 0; break; }
            pos.do_move_internal(m);
            ++n;
        }
        if (!n) continue;
        Line& l = table.try_emplace(pos.key(), Line{code, 0}).first->second;
        if (l.plies < n) l = {code, n};
    }
    if (table.empty()) { end_err(id, "no openings"); return; }
    const std::shared_ptr<const MoveCache> cache = moves(games_.size());
    std::ifstream f;
    if (!path_.empty()) f.open(upath(path_), std::ios::binary);
    size_t changed = 0;
    auto last = Clock::now();
    for (size_t gi = 0; gi < games_.size(); ++gi) {
        if (gi % 256 == 0 && Clock::now() - last > std::chrono::milliseconds(250)) {
            last = Clock::now();
            emit("0\tprogress\tecofill\t" + std::to_string(gi) + '\t' + std::to_string(games_.size()));
        }
        Game& g = games_[gi];
        const std::string& now = pool_.str[g.eco];
        if (g.deleted || !(now.empty() || now == "?" || now == "-")) continue;
        if (g.fen ? !set_normalized(pos, pool_.str[g.fen]) : !pos.set_fen(Position::START_FEN)) continue;
        bool cut = false;
        const std::vector<uint16_t> own = cache ? std::vector<uint16_t>{} : read_line(g, cut);
        const size_t n = std::min<size_t>(cache ? cache->len[gi] : own.size(), MAX_PLY);
        const Line* found = nullptr;
        for (size_t k = 0; k < n; ++k) {
            pos.do_move_internal(Move(cache ? cache->mv[cache->off[gi] + k] : own[k]));
            if (const auto it = table.find(pos.key()); it != table.end()) found = &it->second;
        }
        if (!found) continue;
        set_tag(g, "ECO", found->code, path_.empty() ? nullptr : &f);
        ++changed;
    }
    if (changed) { rebuild_view(); start_tree(); note_change(uint64_t(changed), "ecofill " + pct_encode(text)); }
    end_ok(id, std::to_string(changed));
}

// The repertoire of one colour as the app sends it, lines "<FEN>\t<uci> <uci>...": position key -> the prepared moves
// (UCI), and the FEN to show
struct RepNode { std::vector<std::string> moves; std::string fen; };
using Repertoire = std::unordered_map<Key, RepNode>;
Repertoire read_repertoire(const std::string& text) {
    Repertoire rep;
    size_t i = 0;
    Position p;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        if (e == std::string::npos) e = text.size();
        std::string_view line(text.data() + i, e - i);
        i = e + 1;
        const size_t tab = line.find('\t');
        const std::string fen(line.substr(0, tab));
        if (fen.empty() || !set_normalized(p, fen)) continue;
        RepNode& n = rep[p.key()];
        n.fen = fen;
        if (tab == std::string_view::npos) continue;
        std::string_view mv = line.substr(tab + 1);
        size_t j = 0;
        while (j < mv.size()) {
            while (j < mv.size() && (mv[j] == ' ' || mv[j] == '\r')) ++j;
            size_t k = j;
            while (k < mv.size() && mv[k] != ' ' && mv[k] != '\r') ++k;
            if (k > j) n.moves.emplace_back(mv.substr(j, k - j));
            j = k;
        }
    }
    return rep;
}

// Preparation for one opponent: the games in which this player has the other colour, position by position (see the
// protocol at the top). Every number counts the games that reach a position in any move order, so that the filter
// "player, colour, position" lists exactly these games.
void Database::cmd_prep(long id, const std::vector<std::string>& a) {
    std::string text;
    text.swap(chunk_);
    const std::string q = a.size() > 1 ? fold(a[1]) : std::string();
    if (q.empty() || (a[0] != "w" && a[0] != "b")) { end_err(id, "usage: prep <w|b> <player> [years]"); return; }
    const Color me = a[0] == "w" ? WHITE : BLACK;
    const int years = a.size() > 2 ? std::clamp(to_int(a[2], 0), 0, 200) : 0;
    const Repertoire rep = read_repertoire(text);
    constexpr size_t MAX_PLY = 40;

    const std::vector<NameHit> order = find_players(q);
    if (order.empty()) { end_ok(id, "\t0\t0\t0\t0\t0\t0\t0\t0\t0"); return; }
    const std::vector<char> who = spellings(order);
    auto is_opp = [&](const Game& g) { return who[me == WHITE ? g.black : g.white] != 0; };

    const std::shared_ptr<const MoveCache> cache = moves(0);

    int first = 0, last = 0, elo = 0;
    std::string elo_date;
    for (const Game& g : games_) if (!g.deleted && is_opp(g)) last = std::max<int>(last, g.year);
    const int since = years && last ? last - years + 1 : 0;

    struct Stat {
        uint32_t n = 0, w = 0, d = 0, l = 0;    // results of the opponent
        int year = 0;
        int ply = 0;
        Key from = 0;                           // the first way here: the position before, and the move
        uint16_t by = 0;
        std::map<uint16_t, uint32_t> moves;
        uint32_t known() const { return w + d + l; }
        double pct() const { return known() ? (w + d * 0.5) / known() : 0; }
    };
    std::unordered_map<Key, Stat> stats;
    Stat tot;
    std::ifstream f;
    if (!cache && !path_.empty()) f.open(upath(path_), std::ios::binary);
    std::vector<std::string> sans;
    std::vector<Key> seen;
    for (uint32_t gi = 0; gi < games_.size(); ++gi) {
        const Game& g = games_[gi];
        if (g.deleted || !is_opp(g) || (since && g.year < since)) continue;
        const int sc = g.result == R_DRAW ? 1 : g.result == R_NONE ? -1 : ((g.result == R_WHITE) == (me == BLACK)) ? 2 : 0;
        auto add = [&](Stat& s) { ++s.n; s.w += sc == 2; s.d += sc == 1; s.l += sc == 0; s.year = std::max<int>(s.year, g.year); };
        add(tot);
        if (g.year) first = first ? std::min<int>(first, g.year) : g.year;
        if (const int e = me == WHITE ? g.belo : g.welo; e && known_date(pool_.str[g.date]) >= elo_date) { elo = e; elo_date = known_date(pool_.str[g.date]); }
        Position pos;
        if (g.fen) { if (!set_normalized(pos, pool_.str[g.fen])) continue; }
        else pos.set_fen(Position::START_FEN);
        size_t nm;
        if (cache) nm = cache->len[gi];
        else { mainline_sans(game_text(g, path_.empty() ? nullptr : &f), sans); nm = sans.size(); }
        std::deque<StateInfo> states;
        seen.clear();
        Key from = 0;
        uint16_t by = 0;
        for (size_t k = 0;; ++k) {
            const Key key = pos.key();
            Stat& s = stats[key];
            if (std::find(seen.begin(), seen.end(), key) == seen.end()) {
                if (!s.n) { s.from = from; s.by = by; s.ply = int(k); }
                add(s);
                seen.push_back(key);
            }
            if (k >= nm || k >= MAX_PLY) break;
            const Move m = cache ? Move(cache->mv[cache->off[gi] + k]) : read_san(pos, sans[k]);
            if (m == MOVE_NONE) break;
            ++s.moves[m.raw()];
            from = key;
            by = m.raw();
            states.emplace_back();
            pos.do_move(m, states.back());
        }
    }

    auto num = [](auto x) { return std::to_string(x); };
    auto uci_line = [](const std::vector<uint16_t>& v) {
        std::string s;
        for (uint16_t m : v) { if (!s.empty()) s += ' '; s += move_to_uci(Move(m), false); }
        return s;
    };
    auto millionths = [](double x) { return std::to_string(std::lround(x * 1e6)); };
    auto stat_of = [&](Key k) -> const Stat* { auto it = stats.find(k); return it == stats.end() ? nullptr : &it->second; };
    // the moves expected in a position, with their shares: the opponent's by how often they were played; the user's
    // evenly among the prepared ones, or without any by how often the opponent has met them
    auto expected = [&](const Position& at, bool& prepared) {
        std::vector<std::pair<uint16_t, double>> out;
        prepared = false;
        if (at.side_to_move() == me) {
            if (auto it = rep.find(at.key()); it != rep.end() && !it->second.moves.empty()) {
                MoveList legal;
                Position p2 = at;
                MoveGen::generate_legal(p2, legal);
                const auto& pm = it->second.moves;
                for (Move m : legal) if (named(pm, p2, m)) out.emplace_back(m.raw(), 1.0);
                for (auto& x : out) x.second /= double(out.size());
                prepared = !out.empty();
                if (prepared) return out;
            }
        }
        if (const Stat* s = stat_of(at.key())) {
            double total = 0;
            for (auto [m, n] : s->moves) total += n;
            for (auto [m, n] : s->moves) out.emplace_back(m, n / total);
        }
        return out;
    };
    Position start;
    start.set_fen(Position::START_FEN);

    reply_names(id, order);

    // ---- the lines to expect: always goes on with the likeliest line, until there are eight that matter
    struct Line { Position pos; std::vector<uint16_t> path; double share = 1; bool open = true; };
    const uint32_t least = tot.n < 30 ? 2 : 3;
    if (tot.n) {
        std::deque<StateInfo> states;           // a position keeps a pointer to the state of its last move
        std::vector<Line> lines{Line{start, {}, 1.0, true}};
        while (true) {
            size_t shown = 0, best = SIZE_MAX;
            for (size_t i = 0; i < lines.size(); ++i) {
                shown += lines[i].share >= 0.04;
                if (lines[i].open && (best == SIZE_MAX || lines[i].share > lines[best].share)) best = i;
            }
            if (best == SIZE_MAX || shown >= 8 || lines[best].share < 0.02) break;
            const Stat* s = stat_of(lines[best].pos.key());
            if (!s || s->n < least || lines[best].path.size() >= 20) { lines[best].open = false; continue; }
            bool prepared;
            const auto next = expected(lines[best].pos, prepared);
            if (next.empty()) { lines[best].open = false; continue; }
            const Line at = lines[best];
            lines.erase(lines.begin() + std::ptrdiff_t(best));
            for (auto [m, share] : next) {
                Line l = at;
                l.pos.do_move(Move(m), states.emplace_back());
                l.path.push_back(m);
                l.share *= share;
                lines.push_back(std::move(l));
            }
        }
        std::stable_sort(lines.begin(), lines.end(), [](const Line& x, const Line& y) { return x.share > y.share; });
        for (size_t i = 0; i < lines.size() && i < 8; ++i) {
            const Stat* s = stat_of(lines[i].pos.key());
            const Stat none, &r = s ? *s : none;
            if (lines[i].path.empty() || lines[i].share < 0.02) continue;
            reply(id, "line", {lines[i].pos.to_fen(), uci_line(lines[i].path), millionths(lines[i].share), num(r.n), num(r.w), num(r.d), num(r.l), num(r.year)});
        }
    }

    // ---- where the repertoire has no answer to what the opponent plays
    struct Gap { int kind = 0; std::string fen; std::vector<uint16_t> path; Key key = 0; double reach = 0, top = 0; };
    std::map<Key, Gap> gaps;
    std::unordered_set<Key> mine;               // the positions that the repertoire allows and the opponent reaches
    double unseen = 0;                          // the share in which the opponent has no game from here on
    if (!rep.empty() && tot.n) {
        std::vector<uint16_t> path;
        auto gap = [&](int kind, const Position& at, double share) {
            mine.insert(at.key());
            Gap& x = gaps[at.key()];
            x.reach += share;
            if (share > x.top) { x.top = share; x.kind = kind; x.fen = at.to_fen(); x.path = path; x.key = at.key(); }
        };
        auto walk = [&](auto&& self, const Position& at, double share, bool known) -> void {
            if (share < 1e-4 || path.size() >= MAX_PLY) return;
            const Key key = at.key();
            const Stat* s = stat_of(key);
            if (!s) { unseen += share; return; }
            mine.insert(key);
            bool prepared;
            const bool my_turn = at.side_to_move() == me;
            const auto next = expected(at, prepared);
            if (my_turn && !prepared) { gap(known ? 2 : 1, at, share); return; }
            const auto it = rep.find(key);
            const bool has = it != rep.end() && !it->second.moves.empty();
            for (auto [m, part] : next) {
                Position p2 = at;
                StateInfo st;
                p2.do_move(Move(m), st);
                path.push_back(m);
                bool in_book = true;
                if (!my_turn && has) in_book = named(it->second.moves, at, Move(m));
                // a move after the end of a line, or one that is not prepared; an answer that is known from another
                // move order counts as prepared
                const auto r2 = rep.find(p2.key());
                const bool answered = r2 != rep.end() && !r2->second.moves.empty();
                if (!my_turn && !answered && (!has || !in_book)) gap(has ? 1 : 3, p2, share * part);
                else self(self, p2, share * part, true);
                path.pop_back();
            }
        };
        if (auto it = rep.find(start.key()); it != rep.end() && !it->second.moves.empty()) walk(walk, start, 1.0, false);
    }
    double all_gaps = 0;
    {
        std::vector<const Gap*> v;
        for (auto& [k, x] : gaps) { all_gaps += x.reach; if (x.reach >= 0.005) v.push_back(&x); }
        std::sort(v.begin(), v.end(), [](const Gap* x, const Gap* y) { return x->reach != y->reach ? x->reach > y->reach : x->path < y->path; });
        for (size_t i = 0; i < v.size() && i < 40; ++i) {
            const Stat& r = stats[v[i]->key];
            std::vector<std::pair<uint32_t, uint16_t>> by;
            for (auto [m, n] : r.moves) by.emplace_back(n, m);
            std::sort(by.begin(), by.end(), [](auto x, auto y) { return x.first != y.first ? x.first > y.first : x.second < y.second; });
            std::string answers;
            for (size_t j = 0; j < by.size() && j < 3; ++j) answers += (j ? "," : "") + move_to_uci(Move(by[j].second), false) + ':' + num(by[j].first);
            reply(id, "gap", {num(v[i]->kind), v[i]->fen, uci_line(v[i]->path), millionths(v[i]->reach), num(r.n), num(r.w), num(r.d), num(r.l), num(r.year), answers});
        }
    }

    // ---- positions in which the opponent scores clearly worse or better than usual with this colour: at least five
    // games, 40% or less (65% or more), and ten points away from the average. Of positions on one line, only the
    // clearest is listed.
    for (const bool weak : {true, false}) {
        struct Spot { Key key; const Stat* s; double gain; std::vector<uint16_t> path; };
        std::vector<Spot> v;
        for (auto& [k, s] : stats) {
            if (s.known() < 5 || s.ply < 1 || s.ply > 16) continue;
            const double diff = weak ? tot.pct() - s.pct() : s.pct() - tot.pct();
            if (diff < 0.1 || (weak ? s.pct() > 0.4 : s.pct() < 0.65)) continue;
            v.push_back({k, &s, diff * s.known(), {}});
        }
        for (Spot& x : v) {
            Key k = x.key;
            // not counted by plies: games can come to the same position after more or fewer moves
            while (k != start.key()) {
                const Stat& s = stats[k];
                if (!s.from) break;
                x.path.push_back(s.by);
                k = s.from;
            }
            std::reverse(x.path.begin(), x.path.end());
            if (k != start.key()) x.path.clear();   // from another start position
        }
        std::sort(v.begin(), v.end(), [](const Spot& x, const Spot& y) {
            if (x.gain != y.gain) return x.gain > y.gain;
            return x.path.size() != y.path.size() ? x.path.size() > y.path.size() : x.path < y.path;
        });
        std::vector<const Spot*> kept;
        for (const Spot& x : v) {
            if (x.path.empty()) continue;
            bool same = false;
            for (const Spot* y : kept) {
                const auto& [s, l] = x.path.size() < y->path.size() ? std::tie(x.path, y->path) : std::tie(y->path, x.path);
                same |= std::equal(s.begin(), s.end(), l.begin());
            }
            if (same) continue;
            kept.push_back(&x);
            Position p = start;
            std::deque<StateInfo> states;
            for (uint16_t m : x.path) p.do_move(Move(m), states.emplace_back());
            reply(id, weak ? "weak" : "strong", {p.to_fen(), uci_line(x.path), num(x.s->n), num(x.s->w), num(x.s->d), num(x.s->l), num(x.s->year), mine.count(x.key) ? "1" : "0"});
            if (kept.size() == 5) break;
        }
    }
    end_ok(id, clean_field(pool_.str[order[0].pool]) + '\t' + num(tot.n) + '\t' + num(tot.w) + '\t' + num(tot.d) + '\t' + num(tot.l) + '\t' + num(first) + '\t' + num(last)
        + '\t' + num(elo) + '\t' + num(since) + '\t' + millionths(all_gaps) + '\t' + millionths(unseen));
}

// Repertoire scan: where the games of the list leave the repertoire (see the protocol at the top)
void Database::cmd_repscan(long id, const std::vector<std::string>& a) {
    std::string text;
    text.swap(chunk_);
    if (a.empty() || (a[0] != "w" && a[0] != "b")) { end_err(id, "usage: repscan <w|b> [limit] [goal]"); return; }
    const Color me = a[0] == "w" ? WHITE : BLACK;
    const size_t limit = size_t(a.size() > 1 ? std::clamp(to_int(a[1], 100), 1, 2000) : 100);
    const int goal = a.size() > 2 ? std::clamp(to_int(a[2], 0), 0, 10000) : 0;
    const Repertoire rep = read_repertoire(text);
    if (rep.empty()) { end_err(id, "empty repertoire"); return; }

    const std::shared_ptr<const MoveCache> cache = moves(view_.size());

    struct Hole {
        uint8_t kind = 0;
        Key pos = 0;
        uint16_t move = 0;          // kinds 1 and 3: the opponent's unprepared move
        uint32_t games = 0, score2 = 0, known = 0;
        uint32_t game = 0;          // one game that reached it, used to show the line
        int ply = 0;
        std::map<uint16_t, uint32_t> answers;   // kind 2: the answers that were played
        double reach = 0;           // with a goal: the share of the user's games that come here
    };
    auto hole_key = [](uint8_t kind, Key k, uint16_t mv) {
        return k ^ (uint64_t(kind == 2 ? 0 : mv) * 0x9E3779B97F4A7C15ULL) ^ (uint64_t(kind) << 61);
    };
    struct Part {
        std::unordered_map<Key, std::map<uint16_t, uint32_t>> replies;   // with a goal: what the opponents played
        std::unordered_map<uint64_t, Hole> holes;
        uint64_t games = 0, entered = 0, plies = 0, hole_games = 0, line_ends = 0, own = 0;
    };
    const std::vector<uint32_t> list = view_;
    const uint32_t N = uint32_t(list.size());
    const unsigned T = worker_count();
    std::vector<Part> parts(T);
    std::atomic<uint32_t> next{0};
    auto work = [&](unsigned t) {
        Part& out = parts[t];
        std::ifstream f;
        if (!cache && !path_.empty()) f.open(upath(path_), std::ios::binary);
        std::vector<std::string> sans;
        std::vector<uint16_t> moves;
        std::deque<StateInfo> states;
        Position pos;
        while (true) {
            const uint32_t i0 = next.fetch_add(64);
            if (i0 >= N || stop_) break;
            for (uint32_t i = i0; i < std::min(N, i0 + 64); ++i) {
                const uint32_t gi = list[i];
                const Game& g = games_[gi];
                if (g.deleted || g.fen) continue;   // skip games from another start position
                ++out.games;
                pos.set_fen(Position::START_FEN);
                if (!rep.count(pos.key())) continue;
                size_t nm = 0, base = 0;
                if (cache) { base = cache->off[gi]; nm = cache->len[gi]; }
                else {
                    moves.clear();
                    mainline_sans(game_text(g, path_.empty() ? nullptr : &f), sans);
                    Position p2 = pos;
                    std::deque<StateInfo> st;
                    for (const auto& s : sans) {
                        if (moves.size() >= 80) break;   // no repertoire is that long
                        Move m = read_san(p2, s);
                        if (m == MOVE_NONE) break;
                        moves.push_back(m.raw());
                        st.emplace_back();
                        p2.do_move(m, st.back());
                    }
                    nm = moves.size();
                }
                auto mv_at = [&](size_t j) -> uint16_t { return cache ? cache->mv[base + j] : moves[j]; };
                const int sc = g.result == R_DRAW ? 1 : g.result == R_NONE ? -1 : ((g.result == R_WHITE) == (me == WHITE)) ? 2 : 0;
                auto add = [&](uint8_t kind, Key k, uint16_t mv, size_t ply, uint16_t answer) {
                    Hole& h = out.holes[hole_key(kind, k, mv)];
                    if (!h.games) { h.kind = kind; h.pos = k; h.move = kind == 2 ? 0 : mv; h.game = gi; h.ply = int(ply); }
                    ++h.games;
                    if (sc >= 0) { ++h.known; h.score2 += uint32_t(sc); }
                    if (answer) ++h.answers[answer];
                    if (kind != 3) ++out.hole_games;
                };
                states.clear();
                size_t k = 0;
                bool last_was_prepared_reply = false;
                while (true) {
                    auto it = rep.find(pos.key());
                    const bool my_turn = pos.side_to_move() == me;
                    const bool has = it != rep.end() && !it->second.moves.empty();
                    if (k >= nm) break;   // the game ends inside the repertoire
                    const Move m(mv_at(k));
                    if (goal && !my_turn) ++out.replies[pos.key()][m.raw()];
                    if (!has) {
                        // the opponent's move was prepared, but there is no answer to it
                        if (my_turn && last_was_prepared_reply) add(2, pos.key(), 0, k, m.raw());
                        else {
                            ++out.line_ends;
                            if (goal && !my_turn) add(3, pos.key(), m.raw(), k, k + 1 < nm ? mv_at(k + 1) : 0);
                        }
                        break;
                    }
                    if (!named(it->second.moves, pos, m)) {
                        if (my_turn) ++out.own;
                        else add(1, pos.key(), m.raw(), k, k + 1 < nm ? mv_at(k + 1) : 0);   // and how the games went on
                        break;
                    }
                    last_was_prepared_reply = !my_turn;
                    states.emplace_back();
                    pos.do_move(m, states.back());
                    ++k;
                }
                if (k > 0) { ++out.entered; out.plies += k; }
            }
        }
    };
    {
        std::vector<std::thread> th;
        for (unsigned t = 1; t < T; ++t) th.emplace_back(work, t);
        work(0);
        for (auto& x : th) x.join();
    }
    Part all;
    for (Part& pt : parts) {
        all.games += pt.games; all.entered += pt.entered; all.plies += pt.plies;
        all.hole_games += pt.hole_games; all.line_ends += pt.line_ends; all.own += pt.own;
        for (auto& [k, by] : pt.replies) for (auto [mv, n] : by) all.replies[k][mv] += n;
        for (auto& [k, h] : pt.holes) {
            auto [it, fresh] = all.holes.try_emplace(k, h);
            if (fresh) continue;
            Hole& d = it->second;
            d.games += h.games; d.score2 += h.score2; d.known += h.known;
            if (h.game < d.game) { d.game = h.game; d.ply = h.ply; }   // makes the line independent of the thread order
            for (auto [mv, n] : h.answers) d.answers[mv] += n;
        }
    }
    if (goal) {
        // walks the repertoire from the start and multiplies the shares of the opponent's moves. Lines that are met
        // less than once in 100,000 games are not followed, which also ends lines that repeat a position.
        auto walk = [&](auto&& self, const Position& at, double share, int ply) -> void {
            if (share < 1e-5 || ply > 80) return;
            const Key key = at.key();
            const auto it = rep.find(key);
            const bool has = it != rep.end() && !it->second.moves.empty();
            auto on = [&](Move m, double q) {
                Position p2 = at;
                StateInfo st;
                p2.do_move(m, st);
                self(self, p2, q, ply + 1);
            };
            auto gap = [&](uint8_t kind, uint16_t mv, double q) {
                auto h = all.holes.find(hole_key(kind, key, mv));
                if (h != all.holes.end()) h->second.reach += q;
            };
            if (at.side_to_move() == me) {
                if (!has) { gap(2, 0, share); return; }
                std::vector<Move> mine;
                MoveList legal;
                Position p2 = at;
                MoveGen::generate_legal(p2, legal);
                for (Move m : legal) if (named(it->second.moves, p2, m)) mine.push_back(m);
                for (Move m : mine) on(m, share / double(mine.size()));
                return;
            }
            const auto by = all.replies.find(key);
            if (by == all.replies.end()) return;   // no game came here
            double total = 0;
            for (auto [mv, n] : by->second) total += n;
            for (auto [mv, n] : by->second) {
                const Move m(mv);
                const double q = share * n / total;
                if (has && named(it->second.moves, at, m)) on(m, q);
                else gap(has ? 1 : 3, mv, q);
            }
        };
        Position start;
        start.set_fen(Position::START_FEN);
        walk(walk, start, 1.0, 0);
    }
    std::vector<const Hole*> order;
    for (auto& [k, h] : all.holes) if (!goal || h.reach * goal >= 1 - 1e-9) order.push_back(&h);
    std::sort(order.begin(), order.end(), [](const Hole* x, const Hole* y) {
        if (x->reach != y->reach) return x->reach > y->reach;   // 0 for all without a goal
        if (x->games != y->games) return x->games > y->games;
        if (x->ply != y->ply) return x->ply < y->ply;
        return x->game < y->game;
    });
    std::ifstream f;
    if (!cache && !path_.empty()) f.open(upath(path_), std::ios::binary);
    std::vector<std::string> sans;
    for (size_t r = 0; r < order.size() && r < limit; ++r) {
        const Hole& h = *order[r];
        // the line shown is the first plies of the game that reached the hole
        Position p;
        p.set_fen(Position::START_FEN);
        std::deque<StateInfo> st;
        std::string line;
        std::vector<uint16_t> mv;
        if (cache) { for (uint32_t j = cache->off[h.game]; j < cache->end(h.game) && int(mv.size()) < h.ply; ++j) mv.push_back(cache->mv[j]); }
        else {
            mainline_sans(game_text(games_[h.game], path_.empty() ? nullptr : &f), sans);
            Position p2 = p;
            std::deque<StateInfo> s2;
            for (const auto& s : sans) {
                if (int(mv.size()) >= h.ply) break;
                Move m = read_san(p2, s);
                if (m == MOVE_NONE) break;
                mv.push_back(m.raw());
                s2.emplace_back();
                p2.do_move(m, s2.back());
            }
        }
        for (uint16_t x : mv) {
            const Move m(x);
            if (!line.empty()) line += ' ';
            line += p.uci_of(m);
            st.emplace_back();
            p.do_move(m, st.back());
        }
        if (p.key() != h.pos) continue;   // should not happen
        uint16_t shown = h.move;
        std::string answers;
        {
            std::vector<std::pair<uint32_t, uint16_t>> by;
            for (auto [m, n] : h.answers) by.emplace_back(n, m);
            std::sort(by.begin(), by.end(), [](auto x, auto y) { return x.first != y.first ? x.first > y.first : x.second < y.second; });
            if (h.kind == 2 && !by.empty()) shown = by[0].second;
            for (size_t j = 0; j < by.size() && j < 5; ++j) {
                if (j) answers += ',';
                answers += move_to_uci(Move(by[j].second), false) + ':' + std::to_string(by[j].first);
            }
        }
        const std::string kind = std::to_string(h.kind), move = shown ? move_to_uci(Move(shown), false) : std::string("-");
        const std::string games = std::to_string(h.games), score2 = std::to_string(h.score2), known = std::to_string(h.known);
        if (goal) reply(id, "hole", {kind, p.to_fen(), line, move, games, score2, known, answers, std::to_string(std::llround(h.reach * 1e6))});
        else reply(id, "hole", {kind, p.to_fen(), line, move, games, score2, known, answers});
    }
    const uint64_t avg10 = all.entered ? (all.plies * 10 + all.entered / 2) / all.entered : 0;
    end_ok(id, std::to_string(all.games) + '\t' + std::to_string(all.entered) + '\t' + std::to_string(avg10) + '\t' +
               std::to_string(all.hole_games) + '\t' + std::to_string(all.line_ends) + '\t' + std::to_string(all.own));
}

// Builds a repertoire from the opening tree (see the protocol at the top)
void Database::cmd_repbuild(long id, const std::vector<std::string>& a) {
    std::string text;
    text.swap(chunk_);
    if (a.size() < 6 || (a[0] != "w" && a[0] != "b") || (a[3] != "played" && a[3] != "score" && a[3] != "short")) { end_err(id, "usage: repbuild <w|b> <goal> <moves> <played|score|short> <nodes> <positions> [uci...]"); return; }
    if (!tree_ready_) { end_err(id, "notready"); return; }
    std::shared_ptr<Tree> tree;
    { std::lock_guard<std::mutex> lk(tree_mx_); tree = tree_; }
    if (!tree) { end_err(id, "notready"); return; }
    BuildOptions opt;
    opt.side = a[0] == "w" ? WHITE : BLACK;
    opt.goal = std::clamp(to_int(a[1], 100), 1, 10000);
    opt.own_moves = std::clamp(to_int(a[2], 10), 1, 20);
    opt.style = a[3] == "score" ? BuildStyle::Score : a[3] == "short" ? BuildStyle::Short : BuildStyle::Played;
    opt.nodes = uint64_t(std::clamp(to_int(a[4], 150000), 1000, 20000000));
    opt.max_positions = std::clamp(to_int(a[5], 1000), 1, 20000);
    opt.threads = worker_count();
    opt.stop = &stop_;
    Position start;
    start.set_fen(Position::START_FEN);
    std::string first;
    for (size_t i = 6; i < a.size(); ++i) {
        const Move m = start.parse_uci_move(a[i]);
        if (m == MOVE_NONE) { end_err(id, "illegal move " + clean_field(a[i])); return; }
        if (start.side_to_move() == opt.side) --opt.own_moves;
        first += (first.empty() ? "" : " ") + start.uci_of(m);
        start.do_move_internal(m);
    }
    if (tree->find(start.key()).first == tree->find(start.key()).second) { end_err(id, "No game of this database has this position"); return; }
    if (opt.own_moves < 1) { end_err(id, "The line is already as long as the repertoire should be"); return; }
    for (const auto& [key, node] : read_repertoire(text)) {
        Position p;
        if (!set_normalized(p, node.fen) || p.side_to_move() != opt.side) continue;
        MoveList legal;
        MoveGen::generate_legal(p, legal);
        for (Move m : legal) if (named(node.moves, p, m)) opt.prepared[key].push_back(m.raw());
    }
    const auto played = [&](Key key) {
        std::vector<PlayedMove> v;
        const auto [lo, hi] = tree->find(key);
        for (const TreeMove* x = lo; x != hi; ++x) v.push_back({x->move, x->n, x->w, x->d, x->b});
        return v;
    };
    BuildStats st;
    auto last = Clock::now() - std::chrono::seconds(1);
    const bool all = build_repertoire(start, opt, played, [&](const BuiltMove& b) {
        Position p = start;
        std::string line = first;
        for (uint16_t m : b.line) { line += (line.empty() ? "" : " ") + p.uci_of(Move(m)); p.do_move_internal(Move(m)); }
        reply(id, "rb", {b.fen, line, p.uci_of(Move(b.move)), b.source == BuiltMove::Games ? "games" : b.source == BuiltMove::Kept ? "kept" : "engine",
            std::to_string(b.n), std::to_string(b.score2), std::to_string(b.known), std::to_string(b.cp), p.uci_of(Move(b.best)), std::to_string(b.best_cp),
            std::to_string(std::llround(b.reach * 1e6))});
    }, [&](uint32_t done, uint32_t known) {
        if (Clock::now() - last < std::chrono::milliseconds(250)) return;
        last = Clock::now();
        emit("0\tprogress\tbuild\t" + std::to_string(done) + '\t' + std::to_string(known));
    }, st);
    if (!all) throw Cancelled{};
    end_ok(id, std::to_string(st.positions) + '\t' + std::to_string(st.kept) + '\t' + (st.cut ? "1" : "0"));
}

// True when index_stream, reading this text between two empty lines, would find exactly one game that starts at its
// first byte and has tags and moves. Only then does the text leave the games around it alone.
bool is_one_game(std::string_view text) {
    if (!is_tag_line(text.substr(0, text.find('\n')))) return false;
    bool in_moves = false, prev_blank = true;
    int brace = 0;
    for (size_t i = 0; i < text.size();) {
        const size_t e = std::min(text.find('\n', i), text.size());
        const std::string_view line = text.substr(i, e - i);
        const bool blank = line.find_first_not_of(" \t\r") == std::string_view::npos;
        if (is_tag_line(line) && (brace == 0 || prev_blank)) {
            if (in_moves) return false;
            brace = 0;
        } else if (!blank) {
            in_moves = true;
            for (char c : line) {
                if (c == ';' && brace == 0) break;
                if (c == '{') ++brace; else if (c == '}' && brace) --brace;
            }
        }
        prev_blank = blank;
        i = e + 1;
    }
    return in_moves;
}

// Whether the game list will fit the file that "save" writes. It does not when a game's text is not plainly one game
// (a pasted text can hold two, or none); the new file then has to be read to see what is in it. To be asked before
// the file is replaced, because the text of a game may come from it.
bool Database::list_fits_save() const {
    const Game* last = nullptr;   // the last game that comes from the file: the only one there that may lack moves
    for (const Game& g : games_) {
        if (g.deleted) continue;
        if (g.overlay < 0) last = &g;
        else if (!is_one_game(overlays_[size_t(g.overlay)])) return false;
    }
    return !last || last->off + last->len != opened_.size || is_one_game(game_text(*last));
}

// Turns the game list into the one of the file just saved, without reading that file: the games that stayed keep what
// is known about them and get their new places.
void Database::index_after_save(const std::vector<uint64_t>& starts, uint64_t bytes) {
    if (cache_ && cache_->size() == games_.size()) cache_->remove([&](size_t k) { return games_[k].deleted; });
    else cache_.reset();
    size_t k = 0;
    for (const Game& g : games_) {
        if (g.deleted) continue;
        Game& to = games_[k];
        if (&to != &g) to = g;
        to.off = starts[k];
        to.len = uint32_t(std::min<uint64_t>((k + 1 < starts.size() ? starts[k + 1] : bytes) - starts[k], 0xFFFFFFFFull));
        to.overlay = -1;
        to.n = uint32_t(++k);
    }
    games_.resize(k);
    overlays_.clear();
}

// After the file behind the open database was replaced: every offset has changed, so it is read again unless the game
// list already describes the new file
bool Database::reopen_after_write(const std::string& target, std::string& err, bool indexed) {
    journal_drop();
    auto keep_filter = filter_;
    FileStamp before;
    stamp_of(target, before);
    if (indexed) path_ = target;
    else { forget_moves(); if (!index_file(target, err)) return false; }
    interest_.clear();
    index_written_ = false;
    // the file as it is now may go into the index cache again, so the next open is quick
    cache_file_ = cache_dir_.empty() ? std::string() : cache_name(cache_dir_, target);
    filter_ = keep_filter;
    pos_active_ = false; pos_plies_.clear(); move_active_ = false; move_plies_.clear();
    for (const char* k : {"pos", "mat", "pawns", "pexact", "rev", "hold", "text", "nag", "crit", "man", "sac", "theme", "tside", "beauty", "cql"}) filter_.erase(k);
    opened_ = before;
    rebuild_view();
    start_tree();
    journal_look();
    no_changes();
    return true;
}

// Copies games into a new PGN file. The result is the one that copying them one by one gives: every game without the
// blanks at its end, and an empty line between two games. The source is read in large blocks, and games that follow
// each other there with one empty line between them go out in a single write. In a database that rsBase or the
// importer wrote, that is everything except the changed games.
class GameCopier {
public:
    GameCopier(const fs::path& from, std::ostream& out) : out_(out) {
        if (from.empty()) return;
        in_.rdbuf()->pubsetbuf(nullptr, 0);
        in_.open(from, std::ios::binary);
    }

    // Both return where the game starts in the new file.
    uint64_t from_file(uint64_t off, uint32_t len) {
        if (off < at_ || off + len > at_ + block_.size()) load(off, len);
        const size_t a = size_t(off - at_);
        if (a + len > block_.size()) { failed_ = true; return done_; }
        const size_t b = a + trimmed(std::string_view(block_.data() + a, len));
        const bool follows = b > a && run_end_ > run_ && a == run_end_ + 2 && block_[a - 1] == '\n' && block_[a - 2] == '\n';
        if (!follows) { flush(); gap(); run_ = a; }
        else done_ += 2;
        const uint64_t start = done_;
        done_ += b - a;
        run_end_ = b;
        ++games_;
        return start;
    }
    uint64_t from_text(const std::string& text) {
        flush();
        gap();
        const uint64_t start = done_;
        const size_t n = trimmed(text);
        out_.write(text.data(), std::streamsize(n));
        done_ += n;
        ++games_;
        return start;
    }
    // Ends the file; the number of bytes written.
    uint64_t finish() { flush(); out_ << '\n'; return ++done_; }
    size_t games() const { return games_; }
    bool failed() const { return failed_; }   // the source did not hold what its index says

private:
    static constexpr size_t BLOCK = size_t(8) << 20, SMALL = size_t(64) << 10, NEAR = size_t(1) << 20;
    static size_t trimmed(std::string_view t) {
        size_t n = t.size();
        while (n && (t[n - 1] == '\n' || t[n - 1] == '\r' || t[n - 1] == ' ')) --n;
        return n;
    }
    void gap() { if (games_) { out_ << "\n\n"; done_ += 2; } }
    void flush() {
        if (run_end_ > run_) out_.write(block_.data() + run_, std::streamsize(run_end_ - run_));
        run_ = run_end_ = 0;
    }
    // A large block while the games come in file order, a small one for a list in any other order
    void load(uint64_t off, size_t len) {
        flush();
        const bool onward = off >= at_ && off <= at_ + block_.size() + NEAR;
        block_.resize(std::max(len, onward ? BLOCK : SMALL));
        at_ = off;
        in_.clear();
        in_.seekg(std::streamoff(off));
        in_.read(block_.data(), std::streamsize(block_.size()));
        block_.resize(size_t(std::max<std::streamsize>(in_.gcount(), 0)));
    }

    std::ifstream in_;
    std::ostream& out_;
    std::vector<char> block_;
    uint64_t at_ = 0;                // where block_ starts in the source
    size_t run_ = 0, run_end_ = 0;   // the part of block_ that waits to be written
    uint64_t done_ = 0;              // bytes of the new file so far, the waiting part included
    size_t games_ = 0;
    bool failed_ = false;
};

bool Database::is_open_file(const std::string& p) const {
    std::error_code ec;
    return !path_.empty() && fs::equivalent(upath(p), upath(path_), ec);
}

void Database::cmd_save(long id, const std::vector<std::string>& a, bool view_only) {
    if (a.empty()) { end_err(id, "no path"); return; }
    const std::string target = a[0];
    std::error_code ec;
    if (view_only && is_open_file(target)) { end_err(id, "Cannot export over the open database; choose another file"); return; }
    // The games are read from the file by the offsets found when it was opened. If another program has written to
    // the file since, those offsets point anywhere, and what would be written is not the database.
    if (changed_outside()) { end_err(id, CHANGED_OUTSIDE); return; }
    // save <path> backup <n>
    const int keep = !view_only && a.size() > 2 && a[1] == "backup" ? std::clamp(to_int(a[2], 0), 0, 99) : 0;
    fs::path tp = real_file(target);
    std::optional<WriteLock> lock(std::in_place, tp, WRITE_WAIT_MS);
    if (!lock->held()) { end_err(id, "Could not write the file"); return; }
    if (changed_outside()) { end_err(id, CHANGED_OUTSIDE); return; }   // by the one that had the lock
    fs::path tmp = tp;
    tmp += ".rsdb-tmp";
    size_t written = 0;
    uint64_t bytes = 0;
    std::vector<uint64_t> starts;   // save: where each game that stays begins in the new file
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        if (!o) { end_err(id, "Could not write the file"); return; }
        GameCopier copy(upath(path_), o);
        size_t looked = 0;
        const size_t all = view_only ? view_.size() : games_.size();
        auto t0 = Clock::now();
        auto step = [&]() {
            if (++looked % 1024 || Clock::now() - t0 < std::chrono::milliseconds(300)) return;
            t0 = Clock::now();
            emit((view_only ? "0\tprogress\texport\t" : "0\tprogress\tsave\t") + std::to_string(looked) + '\t' + std::to_string(all));
        };
        auto write_game = [&](const Game& g) { step(); return g.overlay >= 0 ? copy.from_text(overlays_[size_t(g.overlay)]) : copy.from_file(g.off, g.len); };
        // export <path> [max games]
        const size_t most = view_only && a.size() > 1 ? size_t(std::max(1, to_int(a[1], 1))) : SIZE_MAX;
        if (view_only) { for (uint32_t gi : view_) { if (copy.games() >= most) break; write_game(games_[gi]); } }
        else {
            starts.reserve(games_.size());
            for (const Game& g : games_) if (!g.deleted) starts.push_back(write_game(g));
        }
        bytes = copy.finish();
        written = copy.games();
        o.flush();
        if (!o) { o.close(); fs::remove(tmp, ec); end_err(id, "Could not write the file (is the disk full?)"); return; }
        if (copy.failed()) { o.close(); fs::remove(tmp, ec); end_err(id, CHANGED_OUTSIDE); return; }
    }
    // The new file must be on the disk, with every byte, before it takes the place of the old one.
    const auto on_disk = fs::file_size(tmp, ec);
    if (ec || uint64_t(on_disk) != bytes || !sync_file(tmp)) {
        fs::remove(tmp, ec);
        end_err(id, "Could not write the file (is the disk full?)");
        return;
    }
    const bool fits = !view_only && list_fits_save();
    // Writing a large file takes a while. Games that another program has added meanwhile are not in the new one.
    if (!view_only && changed_outside()) { fs::remove(tmp, ec); end_err(id, CHANGED_OUTSIDE); return; }
    std::string why;
    fs::path backup;
    if (keep > 0 && fs::is_regular_file(tp, ec) && !make_backup(tp, backup_stamp(std::time(nullptr)), false, backup, why)) {
        fs::remove(tmp, ec);
        end_err(id, "Could not make the backup, so the file was not changed: " + why);
        return;
    }
    stop_tree();
    if (!replace_file(tmp, tp, why)) {
        // the old file is untouched; the backup would only be a second copy of it
        fs::remove(tmp, ec);
        if (!backup.empty()) fs::remove(backup, ec);
        start_tree();
        end_err(id, "Could not replace the file: " + why);
        return;
    }
    if (keep > 0) prune_backups(tp, keep);
    // without deleted games every game keeps its number
    const bool same_numbers = written == games_.size();
    if (!view_only) {
        std::string err;
        if (fits) index_after_save(starts, bytes);
        lock.reset();
        // already written to again? Then the file is read, or the next save would leave those games out
        FileStamp now;
        if (!reopen_after_write(target, err, fits && stamp_of(target, now) && now.size == bytes)) { end_err(id, err); return; }
        if (!same_numbers) new_list();
    } else if (!tree_ready_) start_tree();
    const auto name = backup.filename().u8string();
    end_ok(id, std::to_string(written) + '\t' + std::string(name.begin(), name.end()) + '\t' + (same_numbers ? "1" : "0"));
}

// Has another program written to the open file since it was read? A file that cannot be reached, for example on a drive
// that is away, does not count: its games cannot be read, and the same file may come back.
bool Database::changed_outside() const {
    FileStamp now;
    return !path_.empty() && stamp_of(path_, now) && (now.size != opened_.size || now.mtime != opened_.mtime);
}

// The games that were changed in memory, for when the file can no longer take them: they go into a new file.
void Database::cmd_rescue(long id, const std::vector<std::string>& a) {
    if (a.empty()) { end_err(id, "no path"); return; }
    std::error_code ec;
    const fs::path tp = upath(a[0]);
    if (fs::exists(tp, ec)) { end_err(id, "Could not write the file"); return; }
    size_t n = 0;
    std::ofstream o;
    for (const Game& g : games_) {
        if (g.deleted || g.overlay < 0) continue;
        if (!n) o.open(tp, std::ios::binary);
        o << (n++ ? "\n" : "") << overlays_[size_t(g.overlay)];
        if (overlays_[size_t(g.overlay)].empty() || overlays_[size_t(g.overlay)].back() != '\n') o << '\n';
    }
    if (n) {
        o.close();
        if (!o || !sync_file(tp)) { fs::remove(tp, ec); end_err(id, "Could not write the file (is the disk full?)"); return; }
    }
    end_ok(id, std::to_string(n));
}

void Database::cmd_utf8(long id, const std::vector<std::string>& a) {
    if (a.size() < 2) { end_err(id, "usage: utf8 <file> <new file>"); return; }
    std::ifstream in(upath(a[0]), std::ios::binary);
    if (!in) { end_err(id, "Could not open the file"); return; }
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const bool utf8 = valid_utf8(text);
    in.clear();
    const Charset cs = guess_charset(in, text.size());
    // Line by line, as in a database: a game that was added in UTF-8 stays readable beside the old ones
    std::ofstream out(upath(a[1]), std::ios::binary | std::ios::trunc);
    for (size_t i = 0; i < text.size();) {
        const size_t e = std::min(text.find('\n', i), text.size() - 1) + 1;
        out << to_utf8(std::string_view(text).substr(i, e - i), cs);
        i = e;
    }
    out.close();
    if (!out) { end_err(id, "Could not write the file"); return; }
    end_ok(id, utf8 ? "utf-8" : charset_name(cs));
}

void Database::cmd_backups(long id, const std::vector<std::string>& a) {
    const std::string& of = a.empty() ? path_ : a[0];
    if (of.empty()) { end_ok(id, "0"); return; }
    const auto list = list_backups(real_file(of));
    for (const auto& b : list) {
        const auto name = b.file.filename().u8string();
        reply(id, "bk", {b.stamp, std::to_string(b.size), clean_field(std::string(name.begin(), name.end()))});
    }
    const auto dir = backup_folder(real_file(of)).u8string();
    end_ok(id, std::to_string(list.size()) + '\t' + clean_field(std::string(dir.begin(), dir.end())));
}

// Puts a backup back. The present file is kept as a backup first, so a restore can itself be undone.
void Database::cmd_restore(long id, const std::vector<std::string>& a) {
    if (a.empty()) { end_err(id, "usage: restore <stamp>"); return; }
    if (path_.empty()) { end_err(id, "No database file is open"); return; }
    const fs::path tp = real_file(path_);
    const WriteLock lock(tp, WRITE_WAIT_MS);
    if (!lock.held()) { end_err(id, "Could not write the file"); return; }
    fs::path from;
    for (const auto& b : list_backups(tp)) if (b.stamp == a[0]) from = b.file;
    if (from.empty()) { end_err(id, "This backup is no longer there"); return; }
    std::error_code ec;
    fs::path tmp = tp;
    tmp += ".rsdb-tmp";
    fs::copy_file(from, tmp, fs::copy_options::overwrite_existing, ec);
    if (ec || !sync_file(tmp)) {
        const std::string why = ec ? ec.message() : "is the disk full?";
        fs::remove(tmp, ec);
        end_err(id, "Could not copy the backup: " + why);
        return;
    }
    std::string why;
    fs::path made;
    if (fs::is_regular_file(tp, ec) && !make_backup(tp, backup_stamp(std::time(nullptr)), false, made, why)) {
        fs::remove(tmp, ec);
        end_err(id, "Could not make the backup, so the file was not changed: " + why);
        return;
    }
    stop_tree();
    if (!replace_file(tmp, tp, why)) {
        fs::remove(tmp, ec);
        if (!made.empty()) fs::remove(made, ec);
        start_tree();
        end_err(id, "Could not replace the file: " + why);
        return;
    }
    const std::string target = path_;
    std::string err;
    if (!reopen_after_write(target, err)) { end_err(id, err); return; }
    new_list();
    end_ok(id, std::to_string(games_.size()));
}

// ---- change journal ----
//
// Deleting games, removing duplicates, correcting names, setting medals and replacing a game all change the database
// in memory; the file changes with "save". So that a crash between the two does not lose that work, every such
// change is also written as one line to a journal in the cache folder (rsjournal-<hash of the path>.log):
//
//   rsbase-journal 1 <size of the PGN> <its modification time>
//   delete 3,5 .
//   put 12 %5BEvent%20%22... .
//
// The lines are the commands themselves, percent-encoded like the protocol, and end with " ." so that a line cut
// short by the crash is recognised and left out. "save", opening another database and "quit" remove the journal.
// If it is still there when the same, unchanged file is opened, "open" reports the number of lines as its second
// field. "recover apply" then carries the commands out again; "recover drop", or any new change, discards them.

void Database::no_changes() {
    changes_ = 0;
    emit("0\tchanges\t0");
}

void Database::journal_drop() {
    if (journal_open_) journal_.close();
    journal_open_ = false;
    journal_pending_ = 0;
    if (!journal_file_.empty()) { std::error_code ec; fs::remove(upath(journal_file_), ec); }
    journal_file_.clear();
}

namespace {

std::string journal_header(const FileStamp& st) {
    return "rsbase-journal 1 " + std::to_string(st.size) + ' ' + std::to_string(st.mtime);
}

// The complete lines of a journal that belongs to the file as it is now
std::vector<std::string> journal_lines(const std::string& file, const FileStamp& st) {
    std::vector<std::string> out;
    std::ifstream in(upath(file), std::ios::binary);
    std::string line;
    if (!in || !std::getline(in, line) || line != journal_header(st)) return out;
    while (std::getline(in, line)) {
        if (line.size() < 3 || line.compare(line.size() - 2, 2, " .") != 0) break;
        line.resize(line.size() - 2);
        out.push_back(std::move(line));
    }
    return out;
}

}  // namespace

// Called after a file was opened: is there a journal for it?
void Database::journal_look() {
    journal_open_ = false;
    journal_pending_ = 0;
    journal_file_.clear();
    FileStamp st;
    if (cache_dir_.empty() || path_.empty() || !stamp_of(path_, st)) return;
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)fnv64(path_));
    const auto u = (fs::path(upath(cache_dir_)) / ("rsjournal-" + std::string(hex) + ".log")).u8string();
    journal_file_.assign(u.begin(), u.end());
    journal_pending_ = journal_lines(journal_file_, st).size();
    // a journal for an older state of the file, or an empty one, is of no use
    if (!journal_pending_) { std::error_code ec; fs::remove(upath(journal_file_), ec); }
}

void Database::note_change(uint64_t n, const std::string& op) {
    if (!n) return;
    changes_ += n;
    if (mute_) return;   // a replay: the line is in the journal already
    if (!journal_file_.empty()) {
        if (!journal_open_) {
            // the first change of this session; changes of an earlier one that nobody took back end here
            FileStamp st;
            std::error_code ec;
            fs::create_directories(upath(cache_dir_), ec);
            if (stamp_of(path_, st)) journal_.open(upath(journal_file_), std::ios::binary | std::ios::trunc);
            if (journal_.is_open() && journal_) { journal_ << journal_header(st) << '\n'; journal_open_ = true; }
            else { journal_.close(); journal_.clear(); journal_file_.clear(); }
            journal_pending_ = 0;
        }
        if (journal_open_) {
            journal_ << op << " .\n";
            journal_.flush();
            // Flushing hands the line to the system, which is enough when rsBase crashes. Against a power cut the
            // file is also forced to the disk, at most every two seconds so that a job over thousands of games
            // does not wait for the disk after each one.
            if (Clock::now() - journal_synced_ > std::chrono::seconds(2)) { sync_file(upath(journal_file_)); journal_synced_ = Clock::now(); }
        }
    }
    emit("0\tchanges\t" + std::to_string(changes_));
}

void Database::cmd_recover(long id, const std::vector<std::string>& a) {
    const bool apply = !a.empty() && a[0] == "apply";
    if (!apply && (a.empty() || a[0] != "drop")) { end_err(id, "usage: recover apply|drop"); return; }
    FileStamp st;
    if (!journal_pending_ || journal_open_ || journal_file_.empty() || !stamp_of(path_, st)) { end_ok(id, "0"); return; }
    if (!apply) {
        std::error_code ec;
        fs::remove(upath(journal_file_), ec);
        journal_pending_ = 0;
        end_ok(id, "0");
        return;
    }
    const auto lines = journal_lines(journal_file_, st);
    mute_ = true;
    for (const std::string& line : lines) {
        std::istringstream ss(line);
        std::string cmd, tok;
        std::vector<std::string> args;
        ss >> cmd;
        while (ss >> tok) args.push_back(pct_decode(tok));
        try {
            if (cmd == "put" && args.size() == 2) { chunk_ = args[1]; cmd_putend(0, {args[0]}); }
            else if (cmd == "delete") cmd_delete(0, args, true);
            else if (cmd == "undelete") cmd_delete(0, args, false);
            else if (cmd == "medals") cmd_medals(0, args);
            else if (cmd == "rename") cmd_rename(0, args);
            else if (cmd == "renameall" && args.size() == 1) { chunk_ = args[0]; cmd_renameall(0); }
            else if (cmd == "settag") cmd_settag(0, args);
            else if (cmd == "ecofill" && args.size() == 1) { chunk_ = args[0]; cmd_ecofill(0); }
        } catch (const std::exception&) {}
    }
    mute_ = false;
    // the journal stays and takes the changes that follow, but not behind a line that the crash cut short
    uint64_t whole = journal_header(st).size() + 1;
    for (const std::string& line : lines) whole += line.size() + 3;
    std::error_code ec;
    fs::resize_file(upath(journal_file_), whole, ec);
    journal_.open(upath(journal_file_), std::ios::binary | std::ios::app);
    journal_open_ = journal_.is_open() && bool(journal_);
    if (!journal_open_) { journal_.close(); journal_.clear(); journal_file_.clear(); }
    journal_pending_ = 0;
    emit("0\tchanges\t" + std::to_string(changes_));
    const auto left = std::count_if(games_.begin(), games_.end(), [](const Game& g) { return !g.deleted; });
    end_ok(id, std::to_string(lines.size()) + '\t' + std::to_string(left));
}

// Writes a book next to the old one and puts it in its place; "" or what went wrong
static std::string write_book(const std::string& path, const std::vector<Book::PolyglotEntry>& entries) {
    const std::string tmp = path + ".tmp";
    std::error_code ec;
    std::string why;
    if (!Book::PolyglotBook::save(upath(tmp), entries) || !sync_file(upath(tmp))) why = "Could not write the book";
    else if (replace_file(upath(tmp), upath(path), why)) return "";
    else why = "Could not write the book: " + why;
    std::filesystem::remove(upath(tmp), ec);
    return why;
}

void Database::cmd_mkbook(long id, const std::vector<std::string>& a) {
    if (a.size() < 3) { end_err(id, "usage: mkbook <path> <plies> <games> [white|black]"); return; }
    if (is_open_file(a[0])) { end_err(id, "Cannot export over the open database; choose another file"); return; }
    Data::BookBuilderConfig cfg;
    cfg.max_ply = std::clamp(to_int(a[1], 24), 1, 200);
    cfg.min_games = uint32_t(std::max(1, to_int(a[2], 1)));
    cfg.min_score = 0;   // a move that scores badly gets a low weight, but it was played
    cfg.max_entries = 8'000'000;
    const int side = a.size() < 4 ? -1 : a[3] == "white" ? WHITE : a[3] == "black" ? BLACK : -1;
    Data::BookBuilder book(cfg);
    const std::shared_ptr<const MoveCache> cache = moves(view_.size());
    Position pos;
    uint64_t games = 0;
    auto last = Clock::now();
    for (size_t i = 0; i < view_.size(); ++i) {
        if (stop_) throw Cancelled{};
        if (i % 256 == 0 && Clock::now() - last > std::chrono::milliseconds(250)) {
            last = Clock::now();
            emit("0\tprogress\tmkbook\t" + std::to_string(i) + '\t' + std::to_string(view_.size()));
        }
        const uint32_t gi = view_[i];
        const Game& g = games_[gi];
        if (g.fen ? !set_normalized(pos, pool_.str[g.fen]) : !pos.set_fen(Position::START_FEN)) continue;
        bool cut = false;
        const std::vector<uint16_t> own = cache ? std::vector<uint16_t>{} : read_line(g, cut);
        const size_t n = std::min<size_t>(cache ? cache->len[gi] : own.size(), size_t(cfg.max_ply));
        const int result = g.result == R_WHITE ? 1 : g.result == R_BLACK ? -1 : 0;
        for (size_t k = 0; k < n; ++k) {
            const Move m = Move(cache ? cache->mv[cache->off[gi] + k] : own[k]);
            if (side < 0 || pos.side_to_move() == side) book.add_move(pos, m, result);
            pos.do_move_internal(m);
        }
        games += n > 0;
    }
    const std::vector<Book::PolyglotEntry> entries = book.build_entries();
    if (entries.empty()) { end_err(id, "No move was played often enough for a book"); return; }
    size_t positions = 1;
    for (size_t i = 1; i < entries.size(); ++i) positions += entries[i].key != entries[i - 1].key;
    if (const std::string why = write_book(a[0], entries); !why.empty()) { end_err(id, why); return; }
    end_ok(id, std::to_string(entries.size()) + '\t' + std::to_string(positions) + '\t' + std::to_string(games));
}

// The opening book viewer and editor (Polyglot .bin). The whole book is read into memory. Nothing is written before
// booksave, which writes a new file first and then puts it in place.
void Database::cmd_book(long id, const std::string& cmd, const std::vector<std::string>& a) {
    auto info = [&] { return std::to_string(book_.size()) + '\t' + std::to_string(book_.positions()); };
    if (cmd == "bookopen") {
        if (a.empty()) { end_err(id, "usage: bookopen <path>"); return; }
        // A ChessBase book is walked from the start position and held as a Polyglot book from then on; booksave
        // writes it as one. The .ctg file is only read.
        if (Book::is_ctg(a[0])) {
            Book::CtgBook ctg;
            std::string err;
            if (!ctg.open(upath(a[0]), err)) { end_err(id, err); return; }
            std::vector<Book::PolyglotEntry> entries;
            Book::CtgReport r;
            auto last = Clock::now();
            ctg.to_polyglot(entries, r, [&](uint64_t done) {
                if (Clock::now() - last < std::chrono::milliseconds(250)) return;
                last = Clock::now();
                emit("0\tprogress\tctg\t" + std::to_string(done) + '\t' + std::to_string(ctg.entries()));
            });
            if (entries.empty()) { end_err(id, "This book has no moves from the starting position"); return; }
            Book::PolyglotBook b;
            b.adopt(std::move(entries));
            book_ = std::move(b);
            const std::pair<const char*, uint64_t> counters[] = {
                {"entries", r.entries}, {"reached", r.reached}, {"positions", r.positions}, {"moves", r.moves}, {"unreadable", r.unreadable},
                {"damaged", r.damaged}, {"deepest", uint64_t(r.deepest)}, {"cut", r.cut ? 1 : 0}};
            for (const auto& [name, value] : counters) reply(id, "ctg", {name, std::to_string(value)});
            end_ok(id, info());
            return;
        }
        std::error_code ec;
        const auto size = std::filesystem::file_size(upath(a[0]), ec);
        if (ec) { end_err(id, "Could not open the book"); return; }
        if (size % 16 != 0 || size > (512ull << 20)) { end_err(id, "This is not a Polyglot opening book"); return; }
        Book::PolyglotBook b;
        if (size > 0 && !b.load(upath(a[0]))) { end_err(id, "Could not open the book"); return; }
        // A Polyglot file is sorted by the first eight bytes of each 16-byte entry. Other files practically never
        // are.
        if (!b.sorted_file()) { end_err(id, "This is not a Polyglot opening book"); return; }
        book_ = std::move(b);
        end_ok(id, info());
        return;
    }
    if (cmd == "booknew") { book_.clear(); end_ok(id, info()); return; }
    if (cmd == "booksave") {
        if (a.empty()) { end_err(id, "usage: booksave <path>"); return; }
        if (is_open_file(a[0])) { end_err(id, "Cannot export over the open database; choose another file"); return; }
        if (const std::string why = write_book(a[0], book_.entries()); !why.empty()) { end_err(id, why); return; }
        end_ok(id, info());
        return;
    }
    Position pos;
    if (a.empty() || !pos.set_fen(a[0])) { end_err(id, "Invalid position (FEN)"); return; }
    if (cmd == "bookmoves") {
        for (const auto& [m, w] : book_.probe_all(pos)) reply(id, "move", {pos.uci_of(m), std::to_string(w)});
        end_ok(id, info());
        return;
    }
    if (cmd == "bookset") {   // bookset <fen> <uci> <weight 0-65535 | -1 = take the move out>
        if (a.size() < 3) { end_err(id, "usage: bookset <fen> <uci> <weight>"); return; }
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        Move mv = MOVE_NONE;
        for (Move m : ml) if (pos.is_uci(m, a[1])) mv = m;
        const int w = to_int(a[2], 0);
        if (mv == MOVE_NONE || !(w < 0 ? book_.remove_move(pos, mv) : book_.set_move(pos, mv, uint16_t(std::min(w, 65535))))) { end_err(id, "No such move in this position"); return; }
        end_ok(id, info());
        return;
    }
    end_err(id, "Unknown command: " + cmd);
}

void Database::cmd_cbimport(long id, const std::vector<std::string>& a) {
    if (a.size() < 2) { end_err(id, "usage: cbimport <database> <new.pgn> [code page] [update|new] [password]"); return; }
    CbOptions opt;
    if (a.size() > 2) opt.encoding = a[2];
    opt.update = a.size() > 3 && a[3] == "update";
    if (a.size() > 4) opt.password = a[4];
    CbReport r;
    std::string err;
    auto last = Clock::now();
    auto progress = [&](uint64_t done, uint64_t total, bool unpacking) {
        if (stop_) throw Cancelled{};
        if (Clock::now() - last < std::chrono::milliseconds(250) && done < total) return;
        last = Clock::now();
        emit(std::string("0\tprogress\t") + (unpacking ? "cbunpack" : "cbimport") + '\t' + std::to_string(done) + '\t' + std::to_string(total));
    };
    if (!cb_import(a[0], a[1], opt, r, err, progress)) { end_err(id, err); return; }
    reply(id, "cb", {"format", r.format});
    reply(id, "cb", {"encoding", r.encoding});
    const std::pair<const char*, uint64_t> counters[] = {
        {"update", r.update ? 1 : 0}, {"records", r.records}, {"games", r.games}, {"known", r.known},
        {"deleted", r.deleted}, {"texts", r.texts}, {"damaged", r.damaged},
        {"unreadable", r.unreadable}, {"moves", r.moves}, {"variations", r.variations}, {"comments", r.comments},
        {"symbols", r.symbols}, {"shapes", r.shapes}, {"medals", r.medals}, {"evals", r.evals}, {"times", r.times},
        {"training", r.training}, {"critical", r.critical}, {"setups", r.setups}, {"chess960", r.chess960}};
    for (const auto& [name, value] : counters) reply(id, "cb", {name, std::to_string(value)});
    for (const auto& [what, count] : r.lost) reply(id, "lost", {clean_field(what), std::to_string(count)});
    for (const auto& [what, games] : r.examples) {
        std::string list;
        for (uint64_t g : games) list += (list.empty() ? "" : " ") + std::to_string(g);
        reply(id, "example", {clean_field(what), list});
    }
    end_ok(id, std::to_string(r.games));
}

// "tdstate <database>": up to where the titled players' database goes and which tournaments an update has already
// taken, so that the app knows what to download.
void Database::cmd_tdstate(long id, const std::vector<std::string>& a) {
    if (a.empty()) { end_err(id, "usage: tdstate <database>"); return; }
    TitledState st;
    if (!titled_state(upath(a[0]), st)) { end_err(id, "This database cannot be updated"); return; }
    reply(id, "td", {"month", st.month});
    reply(id, "td", {"updated", st.updated});
    reply(id, "td", {"games", std::to_string(st.games)});
    for (const auto& [tour, day] : st.tours) reply(id, "tour", {clean_field(tour), clean_field(day)});
    end_ok(id, st.month);
}

// "tdupdate <database> <list> <today>": adds the games of downloaded files to the titled players' database. The
// list is a text file with one source a line, tab-separated: "month <2026-12> <file>" for a monthly file of Lichess
// and "tour <id> <last day> <file>" for one tournament. The files are plain PGN.
void Database::cmd_tdupdate(long id, const std::vector<std::string>& a) {
    if (a.size() < 3) { end_err(id, "usage: tdupdate <database> <list> <today>"); return; }
    const fs::path db = upath(a[0]);
    std::error_code ec;
    if (!path_.empty() && changes_ > 0 && fs::exists(db, ec) && fs::equivalent(db, upath(path_), ec)) {
        end_err(id, "Save the changes to this database first"); return;
    }
    std::vector<TitledSource> sources;
    {
        std::ifstream list(upath(a[1]), std::ios::binary);
        if (!list) { end_err(id, "The list of downloaded files could not be read"); return; }
        for (std::string line; std::getline(list, line); ) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::vector<std::string> f;
            for (size_t i = 0; i <= line.size(); ) {
                size_t j = line.find('\t', i);
                if (j == std::string::npos) j = line.size();
                f.push_back(line.substr(i, j - i));
                i = j + 1;
            }
            if (f.size() == 3 && f[0] == "month") sources.push_back({true, f[1], "", f[2]});
            else if (f.size() == 4 && f[0] == "tour") sources.push_back({false, f[1], f[2], f[3]});
        }
    }
    TitledUpdate r;
    std::string err;
    auto last = Clock::now();
    auto progress = [&](uint64_t done, uint64_t total) {
        if (Clock::now() - last < std::chrono::milliseconds(250) && done < total) return;
        last = Clock::now();
        emit("0\tprogress\ttdupdate\t" + std::to_string(done) + '\t' + std::to_string(total));
    };
    if (!titled_update(db, sources, a[2], r, err, progress)) { end_err(id, err); return; }
    const std::pair<const char*, uint64_t> counters[] = {
        {"read", r.stats.read}, {"kept", r.stats.kept}, {"untitled", r.stats.untitled}, {"noresult", r.stats.no_result},
        {"variant", r.stats.variant}, {"engine", r.stats.engine}, {"online", r.stats.online},
        {"unreadable", r.stats.unreadable}, {"short", r.stats.short_game}, {"known", r.stats.dup}, {"total", r.total}};
    for (const auto& [name, value] : counters) reply(id, "td", {name, std::to_string(value)});
    reply(id, "td", {"newest", r.newest});
    end_ok(id, std::to_string(r.stats.kept));
}

// "tdcount <database> <games>": the app deleted games from the titled players' database and saved it
void Database::cmd_tdcount(long id, const std::vector<std::string>& a) {
    if (a.size() < 2) { end_err(id, "usage: tdcount <database> <games>"); return; }
    std::string err;
    if (!titled_count(upath(a[0]), uint64_t(std::max(0, to_int(a[1], 0))), err)) { end_err(id, err); return; }
    end_ok(id, a[1]);
}

void Database::cmd_puzzles(long id, const std::string& cmd, const std::vector<std::string>& a) {
    std::string err;
    if (cmd == "pzimport") {
        if (a.size() < 2) { end_err(id, "usage: pzimport <src> <dst> [max]"); return; }
        const long max = a.size() > 2 ? std::clamp<long>(to_int(a[2], 500000), 1000, 6000000) : 500000;
        PuzzleImportStats st;
        auto last = Clock::now();
        auto progress = [&](uint64_t done, uint64_t total) {
            if (Clock::now() - last < std::chrono::milliseconds(250) && done < total) return;
            last = Clock::now();
            emit("0\tprogress\tpuzzles\t" + std::to_string(done) + '\t' + std::to_string(total));
        };
        puzzles_.close();
        if (!PuzzleSet::import(a[0], a[1], uint32_t(max), st, err, progress)) { end_err(id, err); return; }
        end_ok(id, std::to_string(st.kept) + '\t' + std::to_string(st.good) + '\t' + std::to_string(st.lines));
    } else if (cmd == "pzmine") {
        if (a.empty()) { end_err(id, "usage: pzmine <games.pgn> [nodes] [max games]"); return; }
        MineOptions opt;
        opt.nodes = uint64_t(std::clamp<long>(a.size() > 1 ? to_int(a[1], 60000) : 60000, 1000, 5000000));
        opt.max_games = uint64_t(std::clamp<long>(a.size() > 2 ? to_int(a[2], 0) : 0, 0, 100000));
        MineStats st;
        const bool ok = mine_puzzles(a[0], opt, [&](const MinedPuzzle& z) {
            std::string mv;
            for (const std::string& m : z.moves) mv += (mv.empty() ? "" : " ") + m;
            reply(id, "puzzle", {z.id, z.fen, mv, std::to_string(z.rating), z.themes, clean_field(z.white), clean_field(z.black), clean_field(z.event), clean_field(z.date), std::to_string(z.move_no)});
        }, [&](uint64_t games) { emit("0\tprogress\tmine\t" + std::to_string(games) + '\t' + std::to_string(opt.max_games)); }, st, err);
        if (!ok) { end_err(id, err); return; }
        end_ok(id, std::to_string(st.games) + '\t' + std::to_string(st.puzzles) + '\t' + std::to_string(st.too_short));
    } else if (cmd == "pzopen") {
        if (a.empty()) { end_err(id, "usage: pzopen <path>"); return; }
        if (!puzzles_.open(a[0], err)) { end_err(id, err); return; }
        int lo, hi;
        puzzles_.rating_range(lo, hi);
        end_ok(id, std::to_string(puzzles_.size()) + '\t' + std::to_string(lo) + '\t' + std::to_string(hi));
    } else if (cmd == "pzinfo") {
        if (!puzzles_.is_open()) { end_err(id, "No puzzle set is open"); return; }
        auto counts = puzzles_.theme_counts();
        for (size_t i = 0; i < counts.size(); ++i) reply(id, "theme", {puzzles_.themes()[i], std::to_string(counts[i])});
        const auto& ops = puzzles_.openings();
        const auto opc = puzzles_.opening_counts();
        for (size_t i = 0; i < ops.size(); ++i)
            if (opc[i]) reply(id, "opening", {ops[i].name, std::to_string(opc[i]), ops[i].parent == NO_OPENING ? std::string() : ops[ops[i].parent].name});
        end_ok(id, std::to_string(puzzles_.size()));
    } else if (cmd == "pzpick") {
        if (!puzzles_.is_open()) { end_err(id, "No puzzle set is open"); return; }
        if (a.size() < 6) { end_err(id, "usage: pzpick <n> <lo> <hi> <themes> <seed> <cursor>"); return; }
        PuzzleQuery q;
        q.count = int(std::clamp<long>(to_int(a[0], 10), 1, 200));
        q.rating_lo = int(to_int(a[1], 0));
        q.rating_hi = int(to_int(a[2], 4000));
        if (a[3] != "-") {
            std::stringstream ts(a[3]);
            std::string t;
            while (std::getline(ts, t, ',') && q.themes.size() < 64) if (!t.empty()) q.themes.push_back(t);
        }
        q.seed = uint32_t(std::max<long>(0, to_int(a[4], 1)));
        q.cursor = uint64_t(std::max<long>(0, to_int(a[5], 0)));
        for (size_t i = 6; i < a.size(); ++i) {
            if (a[i] == "all") q.all_themes = true;
            else if (a[i].rfind("pop:", 0) == 0) q.min_popularity = int(std::clamp<long>(to_int(a[i].substr(4), -100), -100, 100));
            else if (a[i].rfind("op:", 0) == 0) q.opening = a[i].substr(3);
        }
        std::vector<PuzzleItem> items;
        const uint64_t next = puzzles_.pick(q, items);
        for (const auto& it : items)
            reply(id, "item", {it.id, it.fen, it.moves, std::to_string(it.rating), it.themes, std::to_string(it.popularity), std::to_string(it.plays), it.opening, it.game});
        end_ok(id, std::to_string(next));
    } else if (cmd == "pzseen") {
        if (!puzzles_.is_open()) { end_err(id, "No puzzle set is open"); return; }
        if (a.empty()) { end_err(id, "usage: pzseen <path>"); return; }
        const size_t n = puzzles_.load_seen(a[0], err);
        end_ok(id, std::to_string(n));
    } else if (cmd == "pzmark") {
        if (!puzzles_.is_open()) { end_err(id, "No puzzle set is open"); return; }
        if (a.empty()) { end_err(id, "usage: pzmark <id>"); return; }
        if (!puzzles_.mark_seen(a[0], err)) { end_err(id, err); return; }
        end_ok(id, std::to_string(puzzles_.seen_count()));
    } else if (cmd == "pzglicko") {
        if (a.size() < 6) { end_err(id, "usage: pzglicko <rating> <rd> <vol> <puzzle rating> <puzzle rd> <score> [tau]"); return; }
        auto num = [](const std::string& x, double d) { char* e = nullptr; const double v = std::strtod(x.c_str(), &e); return e && *e == 0 && std::isfinite(v) ? v : d; };
        Glicko p{std::clamp(num(a[0], 1500), 100.0, 4000.0), std::clamp(num(a[1], 350), GLICKO_RD_MIN, GLICKO_RD_MAX),
                 std::clamp(num(a[2], 0.06), 0.01, 0.2)};
        const GlickoResult r{std::clamp(num(a[3], 1500), 100.0, 4000.0), std::clamp(num(a[4], 80), 30.0, 500.0), num(a[5], 0) > 0.5 ? 1.0 : 0.0};
        const double tau = a.size() > 6 ? std::clamp(num(a[6], 0.75), 0.2, 1.5) : 0.75;
        const Glicko n = glicko2_update(p, {r}, tau);
        char buf[96];
        std::snprintf(buf, sizeof buf, "%.2f\t%.2f\t%.6f", n.rating, n.rd, n.vol);
        end_ok(id, buf);
    } else if (cmd == "tbinit") {
        const int n = Syzygy::global_tb().init(a.empty() ? std::string() : a[0]);
        end_ok(id, std::to_string(n) + '\t' + std::to_string(Syzygy::global_tb().max_cardinality()));
    } else if (cmd == "tbprobe") {
        Position p;
        std::vector<Syzygy::RootMoveRank> ranks;
        if (a.empty() || a[0].size() > 120 || !p.set_fen(a[0]) || p.piece_count() > Syzygy::global_tb().max_cardinality() ||
            !Syzygy::global_tb().rank_root_moves(p, ranks)) { end_ok(id, "none"); return; }
        auto best = ranks.front();
        for (const auto& r : ranks) {
            if (r.rank > best.rank) best = r;
            else if (r.rank == best.rank && r.dtz != 0 && r.dtz < best.dtz) best = r;   // quickest win or longest defence
        }
        // Apply the 50-move rule as the practice game does. A win whose next capture or pawn move comes after the
        // counter reaches 100 is a draw, and so is a loss that the defender can stretch past it. Otherwise a drawn
        // move would be reported as a win, and the player who followed the suggestion would be told that the win had
        // slipped.
        const int cnt50 = p.rule50_count();
        const auto sign = [cnt50](const Syzygy::RootMoveRank& r) {
            if (r.dtz > 0) return r.dtz + cnt50 <= 100 ? 1 : 0;
            if (r.dtz < 0) return -r.dtz + cnt50 <= 100 ? -1 : 0;
            return 0;
        };
        std::string keep;
        for (const auto& r : ranks) {
            if (sign(r) != sign(best)) continue;
            if (!keep.empty()) keep += ',';
            keep += move_to_uci(r.move, false);
        }
        end_ok(id, std::string(sign(best) > 0 ? "win" : sign(best) < 0 ? "loss" : "draw") + '\t' +
                   move_to_uci(best.move, false) + '\t' + std::to_string(best.dtz) + '\t' + keep);
    } else if (cmd == "pzclose") {
        puzzles_.close();
        end_ok(id);
    } else end_err(id, "unknown command");
}

// ---- opening report ----
//
// openrep <FEN>: what the games of the current list did from a position. Transpositions are included; a game counts
// from the first ply at which it reaches the position. Rows:
//   mv <uci> <san> <games> <w> <d> <b> <avg Elo of the mover> <first year> <last year>   the next moves, most played first
//   ln <uci> <games> <san ...>              the most common continuation after each of the first 5 moves (up to 8 plies)
//   yr <year> <games> <w> <d> <b>           games per year
//   ym <year> <uci> <games>                 games per year for each of the first 6 moves
//   eg <type> <games> <w> <d> <b>           the endgame the games reached first (type "none": no endgame)
//   pl <w|b> <name> <games> <score in half points> <avg own Elo>   the players who reached it most often, per colour
//   gm <top|recent|short|upset> <game> <White> <Black> <WElo> <BElo> <result> <date> <event> <ply> <length>
//                                           upset: the lower rated player won against one rated 150+ higher
//   eb <band> <uci> <games> <w> <d> <b>     the first 6 moves split by the mover's own Elo:
//                                           band 0 below 1600, 1 1600-1999, 2 2000-2399, 3 2400 and up
//   fp <uci> <game> <White> <Black> <date> <event>   the earliest game (by date) that played each of the first 6 moves
//   pn <w|b> <piece> <squares> <games> <w> <d> <b> <avg moves> <route games> <game> <ply>
//                                           plans: where the pieces and pawns of the position stand 12 moves later (or
//                                           stood when they were captured), at most 8 per colour, most frequent first.
//                                           piece: a letter PNBRQK, or OO / OOO for castling (squares: "-").
//                                           squares: the most common way there, with x before a square where it
//                                           captured ("b1 d2 xe4"). route games: how many games took that way. game: a
//                                           model game of the highest rated players, won by the side if there is one.
//                                           Ways made of captures only are left out, and a piece that came back too.
// End: ok <games> <w> <d> <b> <avg Elo> <first year> <last year> <avg ply> <side to move w|b>
//
// The endgame starts at the first position, held for two plies, in which both sides have at most 13 points of pieces
// (queen 9, rook 5, bishop and knight 3). Its type is read from the pieces left on the board.

namespace {

constexpr int OR_NEXT = 8;   // plies kept after the position, for the main lines

struct OrHit {
    uint32_t gi = 0;
    uint16_t ply = 0, len = 0;
    int8_t eg = -1;
    uint8_t nnext = 0;
    uint16_t next[OR_NEXT] = {};
};

enum EgType : int8_t { EG_PAWN, EG_ROOK, EG_QUEEN, EG_BISHOPS_OPP, EG_BISHOPS, EG_KNIGHTS, EG_BISHOP_KNIGHT, EG_MINOR,
                       EG_ROOK_MINOR, EG_ROOK_VS_MINOR, EG_QUEEN_OTHER, EG_PIECE_VS_PAWNS, EG_OTHER, EG_COUNT };
constexpr const char* EG_NAMES[EG_COUNT] = {"pawn", "rook", "queen", "bishops-opposite", "bishops", "knights",
    "bishop-knight", "minor", "rook-minor", "rook-vs-minor", "queen-other", "piece-vs-pawns", "other"};

int piece_points(const Position& p, Color c) {
    return 9 * Bitboards::popcount(p.pieces(c, QUEEN)) + 5 * Bitboards::popcount(p.pieces(c, ROOK)) +
           3 * Bitboards::popcount(p.pieces(c, BISHOP, KNIGHT));
}
// ---- plans of an opening report: what became of each piece within PLAN_PLIES plies

constexpr int PLAN_PLIES = 24;
constexpr int PLAN_SQUARES = 7;   // longer ways are not counted

struct PlanStat {
    uint32_t n = 0, w = 0, d = 0, b = 0;
    uint64_t moves = 0;                             // the sum of the move numbers, from the position, of the last step
    std::unordered_map<uint64_t, uint32_t> ways;    // squares (7 bits each: square and capture), games
    uint32_t game = UINT32_MAX;
    int game_rank = -1;                             // twice the average Elo, and more for a win of the side
    uint16_t ply = 0;

    void merge(const PlanStat& o) {
        n += o.n; w += o.w; d += o.d; b += o.b; moves += o.moves;
        for (const auto& [k, c] : o.ways) ways[k] += c;
        if (o.game_rank > game_rank || (o.game_rank == game_rank && o.game < game)) { game = o.game; game_rank = o.game_rank; ply = o.ply; }
    }
};
// colour << 15 | piece type << 12 | first square << 6 | last square; castling has type 0 and the squares 0, 0 (short)
// or 0, 1 (long)
using PlanMap = std::unordered_map<uint32_t, PlanStat>;

struct PlanFound { uint32_t key; uint64_t way; int ply; };

// Follows the pieces of a position through the next moves and lists the ones that went somewhere.
void follow_pieces(const Position& from, const uint16_t* mv, int count, std::vector<PlanFound>& out) {
    struct Track { Piece pc = NO_PIECE; uint8_t sq[PLAN_SQUARES + 1] = {}; int8_t n = 0; int ply = 0; bool lost = false; };
    Track tr[64];                       // sq: the square, and 64 more for a capture
    int8_t at[64];                      // which track stands on a square, -1 for none
    std::fill(std::begin(at), std::end(at), int8_t(-1));
    int cnt = 0;
    out.clear();
    for (int s = 0; s < 64; ++s) {
        if (from.piece_on(Square(s)) == NO_PIECE) continue;
        tr[cnt].pc = from.piece_on(Square(s));
        tr[cnt].sq[0] = uint8_t(s);
        tr[cnt].n = 1;
        at[s] = int8_t(cnt++);
    }
    Color us = from.side_to_move();
    for (int k = 0; k < count; ++k, us = ~us) {
        const Move m{mv[k]};
        const int f = m.from_sq(), t = m.to_sq();
        if (at[f] < 0) return;
        if (m.type_of() == CASTLING) {  // the king goes to the square of the rook here; both start again behind it
            const bool right = t > f;
            out.push_back({uint32_t(us) << 15 | (right ? 0u : 1u), 0, k + 1});
            const int8_t ki = at[f], ri = at[t];
            at[f] = at[t] = -1;
            const int rank = f & 56;
            auto put = [&](int8_t i, int sq) { if (i >= 0) { tr[i].sq[0] = uint8_t(sq); tr[i].n = 1; at[sq] = i; } };
            put(ki, rank + (right ? 6 : 2));
            put(ri, rank + (right ? 5 : 3));
            continue;
        }
        const int8_t me = at[f];
        const bool takes = at[t] >= 0 || m.type_of() == EN_PASSANT;
        if (m.type_of() == EN_PASSANT) at[t + (us == WHITE ? -8 : 8)] = -1;
        at[f] = -1;
        at[t] = me;
        Track& x = tr[me];
        if (m.type_of() == PROMOTION) x.lost = true;
        if (x.lost) continue;
        // a piece that comes back to a square has gone no further than there
        int seen = 0;
        while (seen < x.n && (x.sq[seen] & 63) != t) ++seen;
        if (seen < x.n) { x.n = int8_t(seen + 1); x.ply = k + 1; continue; }
        if (x.n > PLAN_SQUARES - 1) { x.lost = true; continue; }
        x.sq[x.n++] = uint8_t(t | (takes ? 64 : 0));
        x.ply = k + 1;
    }
    for (int i = 0; i < cnt; ++i) {
        const Track& x = tr[i];
        if (x.lost || x.n < 2) continue;
        bool quiet = false;
        uint64_t way = 0;
        for (int j = 0; j < x.n; ++j) { way = way << 7 | x.sq[j]; if (j && !(x.sq[j] & 64)) quiet = true; }
        if (!quiet) continue;
        way |= uint64_t(x.n) << 56;
        out.push_back({uint32_t(color_of(x.pc)) << 15 | uint32_t(type_of(x.pc)) << 12 | uint32_t(x.sq[0]) << 6 | uint32_t(x.sq[x.n - 1] & 63), way, x.ply});
    }
}

bool endgame_material(const Position& p) { return piece_points(p, WHITE) <= 13 && piece_points(p, BLACK) <= 13; }

int8_t endgame_type(const Position& p) {
    int q[2], r[2], b[2], n[2];
    for (Color c : {WHITE, BLACK}) {
        q[c] = Bitboards::popcount(p.pieces(c, QUEEN));
        r[c] = Bitboards::popcount(p.pieces(c, ROOK));
        b[c] = Bitboards::popcount(p.pieces(c, BISHOP));
        n[c] = Bitboards::popcount(p.pieces(c, KNIGHT));
    }
    const int pcs[2] = {q[0] + r[0] + b[0] + n[0], q[1] + r[1] + b[1] + n[1]};
    if (!pcs[0] && !pcs[1]) return EG_PAWN;
    if (!pcs[0] || !pcs[1]) return EG_PIECE_VS_PAWNS;
    if (q[0] || q[1]) return (q[0] == pcs[0] && q[1] == pcs[1]) ? EG_QUEEN : EG_QUEEN_OTHER;
    const bool minors_only = !r[0] && !r[1];
    if (minors_only) {
        if (!n[0] && !n[1]) {
            if (b[0] == 1 && b[1] == 1) {
                constexpr Bitboard LIGHT = 0x55AA55AA55AA55AAULL;
                const bool wl = (p.pieces(WHITE, BISHOP) & LIGHT) != 0, bl = (p.pieces(BLACK, BISHOP) & LIGHT) != 0;
                if (wl != bl) return EG_BISHOPS_OPP;
            }
            return EG_BISHOPS;
        }
        if (!b[0] && !b[1]) return EG_KNIGHTS;
        if ((!n[0] && !b[1]) || (!b[0] && !n[1])) return EG_BISHOP_KNIGHT;
        return EG_MINOR;
    }
    if (r[0] == pcs[0] && r[1] == pcs[1]) return EG_ROOK;
    if (r[0] && r[1]) return EG_ROOK_MINOR;
    if (r[0] || r[1]) return EG_ROOK_VS_MINOR;
    return EG_OTHER;
}

}  // namespace

void Database::cmd_openrep(long id, const std::vector<std::string>& a) {
    Position target;
    if (a.empty() || !set_normalized(target, a[0])) { end_err(id, "fen"); return; }
    const Key key = target.key();
    const Color mover = target.side_to_move();
    // skip games that can no longer reach the position: fewer pieces than it has, or a pawn gone from its home rank
    int tcount[2];
    Bitboard thome[2];
    for (Color c : {WHITE, BLACK}) tcount[c] = Bitboards::popcount(target.pieces(c));
    thome[WHITE] = target.pieces(WHITE, PAWN) & Bitboards::rank_bb(RANK_2);
    thome[BLACK] = target.pieces(BLACK, PAWN) & Bitboards::rank_bb(RANK_7);
    auto possible = [&](const Position& p) {
        for (Color c : {WHITE, BLACK}) {
            if (Bitboards::popcount(p.pieces(c)) < tcount[c]) return false;
            if ((p.pieces(c, PAWN) & thome[c]) != thome[c]) return false;
        }
        return true;
    };

    const std::shared_ptr<const MoveCache> cache = moves(view_.size());

    const std::vector<uint32_t> list = view_;
    const uint32_t N = uint32_t(list.size());
    const unsigned T = worker_count();
    std::vector<std::vector<OrHit>> hits(T);
    std::vector<PlanMap> plan_maps(T);
    std::vector<uint32_t> plan_games(T, 0);
    std::atomic<uint32_t> next{0}, done{0};
    auto work = [&](unsigned t) {
        std::ifstream f;
        if (!cache && !path_.empty()) f.open(upath(path_), std::ios::binary);
        std::vector<std::string> sans;
        std::vector<uint16_t> moves;
        std::vector<StateInfo> states;
        std::vector<PlanFound> found;
        Position pos;
        while (true) {
            const uint32_t i0 = next.fetch_add(64);
            if (i0 >= N || stop_) break;
            for (uint32_t i = i0; i < std::min(N, i0 + 64); ++i) {
                const uint32_t gi = list[i];
                const Game& g = games_[gi];
                if (g.deleted) continue;
                if (g.fen) { if (!set_normalized(pos, pool_.str[g.fen])) continue; }
                else pos.set_fen(Position::START_FEN);
                // the main line as moves (from the move cache, or read from the game text)
                size_t nm = 0, base = 0;
                if (cache) {
                    base = cache->off[gi];
                    nm = cache->len[gi];
                } else {
                    if (pos.key() != key && !possible(pos)) continue;
                    moves.clear();
                    mainline_sans(game_text(g, path_.empty() ? nullptr : &f), sans);
                    Position p2 = pos;
                    std::deque<StateInfo> st;
                    for (const auto& s : sans) {
                        Move m = read_san(p2, s);
                        if (m == MOVE_NONE) break;
                        moves.push_back(m.raw());
                        st.emplace_back();
                        p2.do_move(m, st.back());
                    }
                    nm = moves.size();
                }
                auto mv_at = [&](size_t j) -> uint16_t { return cache ? cache->mv[base + j] : moves[j]; };
                states.resize(nm);
                int hit_ply = -1;
                size_t k = 0;
                if (pos.key() == key) hit_ply = 0;
                while (hit_ply < 0 && k < nm) {
                    if (!possible(pos)) break;
                    pos.do_move(Move(mv_at(k)), states[k]);
                    ++k;
                    if (pos.key() == key) hit_ply = int(k);
                }
                if (hit_ply < 0) continue;
                OrHit h;
                h.gi = gi;
                h.ply = uint16_t(std::min(hit_ply, 65535));
                h.len = uint16_t(std::min<size_t>(nm, 65535));
                for (size_t j = k; j < nm && h.nnext < OR_NEXT; ++j) h.next[h.nnext++] = mv_at(j);
                if (k < nm) {
                    uint16_t after[PLAN_PLIES];
                    int na = 0;
                    for (size_t j = k; j < nm && na < PLAN_PLIES; ++j) after[na++] = mv_at(j);
                    plan_games[t]++;
                    follow_pieces(target, after, na, found);
                    const int elo2 = g.welo && g.belo ? g.welo + g.belo : 0;
                    for (const PlanFound& x : found) {
                        PlanStat& s = plan_maps[t][x.key];
                        s.n++;
                        if (g.result == R_WHITE) s.w++; else if (g.result == R_BLACK) s.b++; else if (g.result == R_DRAW) s.d++;
                        s.moves += uint64_t(x.ply + 1) / 2;
                        s.ways[x.way]++;
                        const bool won = g.result == (x.key >> 15 ? R_BLACK : R_WHITE);
                        const int rank = elo2 + (won ? 100000 : 0);
                        if (rank > s.game_rank) { s.game_rank = rank; s.game = gi; s.ply = uint16_t(std::min(hit_ply, 65535)); }
                    }
                }
                // play on to the endgame, the first of two positions in a row that qualify
                bool prev = endgame_material(pos);
                int8_t prev_type = prev ? endgame_type(pos) : -1;
                for (; k < nm && h.eg < 0; ++k) {
                    pos.do_move(Move(mv_at(k)), states[k]);
                    const bool now = endgame_material(pos);
                    if (now && prev) h.eg = prev_type;
                    prev = now;
                    prev_type = now ? endgame_type(pos) : -1;
                }
                hits[t].push_back(h);
            }
            done.fetch_add(64);
        }
    };
    std::vector<std::thread> th;
    for (unsigned t = 0; t < T; ++t) th.emplace_back(work, t);
    watch(th, done, N, "openrep");
    std::vector<OrHit> all;
    for (auto& v : hits) { all.insert(all.end(), v.begin(), v.end()); v.clear(); v.shrink_to_fit(); }
    stable_by_number(all, [](const OrHit& h) -> uint64_t { return h.gi; });

    struct S { uint32_t n = 0, w = 0, d = 0, b = 0; };
    auto add = [](S& s, uint8_t r) { s.n++; if (r == R_WHITE) s.w++; else if (r == R_BLACK) s.b++; else if (r == R_DRAW) s.d++; };
    S tot;
    uint64_t elo_sum = 0, ply_sum = 0;
    uint32_t elo_n = 0;
    int y1 = 0, y2 = 0;
    struct Mv { uint16_t move = 0; S s; uint64_t elo = 0; uint32_t elo_n = 0; int y1 = 0, y2 = 0; };
    std::vector<Mv> mvs;
    std::map<int, S> years;
    S eg[EG_COUNT], eg_none;
    struct Pl { uint32_t n = 0, score2 = 0, elo_n = 0; uint64_t elo = 0; };
    std::vector<Pl> players[2];   // by name
    for (auto& p : players) p.resize(pool_.str.size());
    for (const OrHit& h : all) {
        const Game& g = games_[h.gi];
        add(tot, g.result);
        if (g.welo) { elo_sum += g.welo; elo_n++; }
        if (g.belo) { elo_sum += g.belo; elo_n++; }
        ply_sum += h.ply;
        if (g.year > 0) { y1 = y1 ? std::min<int>(y1, g.year) : g.year; y2 = std::max<int>(y2, g.year); add(years[g.year], g.result); }
        if (h.nnext) {
            auto it = std::find_if(mvs.begin(), mvs.end(), [&](const Mv& m) { return m.move == h.next[0]; });
            if (it == mvs.end()) { mvs.push_back({}); it = mvs.end() - 1; it->move = h.next[0]; }
            add(it->s, g.result);
            const uint16_t me = mover == WHITE ? g.welo : g.belo;
            if (me) { it->elo += me; it->elo_n++; }
            if (g.year > 0) { it->y1 = it->y1 ? std::min<int>(it->y1, g.year) : g.year; it->y2 = std::max<int>(it->y2, g.year); }
        }
        add(h.eg >= 0 ? eg[h.eg] : eg_none, g.result);
        for (int c = 0; c < 2; ++c) {
            Pl& p = players[c][c == 0 ? g.white : g.black];
            p.n++;
            if (g.result == R_DRAW) p.score2 += 1;
            else if (g.result == (c == 0 ? R_WHITE : R_BLACK)) p.score2 += 2;
            const uint16_t own = c == 0 ? g.welo : g.belo;
            if (own) { p.elo += own; p.elo_n++; }
        }
    }
    std::stable_sort(mvs.begin(), mvs.end(), [](const Mv& x, const Mv& y) { return x.s.n > y.s.n; });

    auto san_of = [](const Position& p, Move m) {
        std::string s = PGN::move_to_san(p, m);
        while (!s.empty() && (s.back() == '+' || s.back() == '#')) s.pop_back();
        return s;
    };
    for (const Mv& m : mvs) {
        const Move mv{m.move};
        if (!target.is_pseudo_legal(mv) || !target.is_legal(mv)) continue;
        reply(id, "mv", {target.uci_of(mv), san_of(target, mv), std::to_string(m.s.n), std::to_string(m.s.w),
            std::to_string(m.s.d), std::to_string(m.s.b), std::to_string(m.elo_n ? m.elo / m.elo_n : 0),
            std::to_string(m.y1), std::to_string(m.y2)});
    }
    // main lines: from each of the first 5 moves, follow the most played next move while at least 2 games go on
    for (size_t mi = 0; mi < std::min<size_t>(5, mvs.size()); ++mi) {
        std::vector<const OrHit*> group;
        for (const OrHit& h : all) if (h.nnext && h.next[0] == mvs[mi].move) group.push_back(&h);
        std::vector<uint16_t> line{mvs[mi].move};
        for (int k = 1; k < OR_NEXT; ++k) {
            std::vector<std::pair<uint16_t, uint32_t>> cnt;
            for (const OrHit* h : group) {
                if (h->nnext <= k) continue;
                auto it = std::find_if(cnt.begin(), cnt.end(), [&](const auto& x) { return x.first == h->next[k]; });
                if (it == cnt.end()) cnt.push_back({h->next[k], 1}); else it->second++;
            }
            if (cnt.empty()) break;
            auto best = std::max_element(cnt.begin(), cnt.end(), [](const auto& x, const auto& y) { return x.second < y.second; });
            if (best->second < 2) break;
            const uint16_t mv = best->first;
            std::vector<const OrHit*> keep;
            for (const OrHit* h : group) if (h->nnext > k && h->next[k] == mv) keep.push_back(h);
            group.swap(keep);
            line.push_back(mv);
        }
        Position p = target;
        std::deque<StateInfo> st;
        std::vector<std::string> fields{target.uci_of(Move{line[0]}), std::to_string(group.size())};
        for (uint16_t raw : line) {
            const Move m{raw};
            if (!p.is_pseudo_legal(m) || !p.is_legal(m)) break;
            fields.push_back(PGN::move_to_san(p, m));
            st.emplace_back();
            p.do_move(m, st.back());
        }
        std::string s = std::to_string(id) + "\tln";
        for (const auto& x : fields) { s += '\t'; s += x; }
        emit(s);
    }
    for (const auto& [y, s] : years)
        reply(id, "yr", {std::to_string(y), std::to_string(s.n), std::to_string(s.w), std::to_string(s.d), std::to_string(s.b)});
    {
        const size_t top = std::min<size_t>(6, mvs.size());
        std::map<std::pair<int, uint16_t>, uint32_t> ym;
        for (const OrHit& h : all) {
            const Game& g = games_[h.gi];
            if (g.year <= 0 || !h.nnext) continue;
            for (size_t i = 0; i < top; ++i) if (mvs[i].move == h.next[0]) { ym[{g.year, h.next[0]}]++; break; }
        }
        for (const auto& [k, n] : ym) reply(id, "ym", {std::to_string(k.first), target.uci_of(Move{k.second}), std::to_string(n)});
    }
    {
        // the first 6 moves by Elo band of the mover, and who played each of them first
        const size_t top = std::min<size_t>(6, mvs.size());
        S band[6][4];
        int first_idx[6];
        std::fill(std::begin(first_idx), std::end(first_idx), -1);
        auto earlier = [&](uint32_t a, uint32_t b) {   // game a before game b (year, then the date text)
            const Game& x = games_[a]; const Game& y = games_[b];
            if (x.year != y.year) return x.year < y.year;
            return pool_.str[x.date] < pool_.str[y.date];
        };
        for (size_t hi = 0; hi < all.size(); ++hi) {
            const OrHit& h = all[hi];
            if (!h.nnext) continue;
            size_t i = 0;
            while (i < top && mvs[i].move != h.next[0]) ++i;
            if (i == top) continue;
            const Game& g = games_[h.gi];
            const uint16_t me = mover == WHITE ? g.welo : g.belo;
            if (me) add(band[i][me < 1600 ? 0 : me < 2000 ? 1 : me < 2400 ? 2 : 3], g.result);
            if (g.year > 0 && (first_idx[i] < 0 || earlier(h.gi, all[size_t(first_idx[i])].gi))) first_idx[i] = int(hi);
        }
        for (size_t i = 0; i < top; ++i) {
            const std::string u = target.uci_of(Move{mvs[i].move});
            for (int b = 0; b < 4; ++b)
                if (band[i][b].n) reply(id, "eb", {std::to_string(b), u, std::to_string(band[i][b].n), std::to_string(band[i][b].w),
                                                   std::to_string(band[i][b].d), std::to_string(band[i][b].b)});
            if (first_idx[i] >= 0) {
                const Game& g = games_[all[size_t(first_idx[i])].gi];
                reply(id, "fp", {u, std::to_string(all[size_t(first_idx[i])].gi), clean_field(pool_.str[g.white]), clean_field(pool_.str[g.black]),
                                 clean_field(pool_.str[g.date]), clean_field(pool_.str[g.event])});
            }
        }
    }
    {
        PlanMap plans;
        uint32_t games = 0;
        for (unsigned t = 0; t < T; ++t) {
            for (const auto& [k, v] : plan_maps[t]) plans[k].merge(v);
            games += plan_games[t];
            PlanMap().swap(plan_maps[t]);
        }
        // at least two games and one in fifty, and at most two squares for one piece
        const uint32_t least = std::max<uint32_t>(2, games / 50);
        for (uint32_t c = 0; c < 2; ++c) {
            std::vector<std::pair<uint32_t, const PlanStat*>> v;
            for (const auto& [k, s] : plans) if (k >> 15 == c && s.n >= least) v.push_back({k, &s});
            std::sort(v.begin(), v.end(), [](const auto& x, const auto& y) { return x.second->n != y.second->n ? x.second->n > y.second->n : x.first < y.first; });
            std::unordered_map<uint32_t, int> per_piece;
            int shown = 0;
            for (const auto& [k, s] : v) {
                if (shown == 8) break;
                const uint32_t type = k >> 12 & 7;
                if (type && ++per_piece[k >> 6] > 2) continue;
                std::string piece, squares = "-";
                uint32_t way_games = s->n;
                if (!type) piece = k & 1 ? "OOO" : "OO";
                else {
                    piece = std::string(1, " PNBRQK"[type]);
                    uint64_t way = 0;
                    way_games = 0;
                    for (const auto& [w, cnt] : s->ways) if (cnt > way_games || (cnt == way_games && w < way)) { way_games = cnt; way = w; }
                    const int n = int(way >> 56);
                    squares.clear();
                    for (int j = n - 1; j >= 0; --j) {
                        const int x = int(way >> (7 * j) & 127);
                        if (!squares.empty()) squares += ' ';
                        if (x & 64) squares += 'x';
                        squares += char('a' + (x & 7));
                        squares += char('1' + (x >> 3 & 7));
                    }
                }
                reply(id, "pn", {c ? "b" : "w", piece, squares, std::to_string(s->n), std::to_string(s->w), std::to_string(s->d), std::to_string(s->b),
                    std::to_string((s->moves + s->n / 2) / s->n), std::to_string(way_games), std::to_string(s->game), std::to_string(s->ply)});
                ++shown;
            }
        }
    }
    for (int t = 0; t < EG_COUNT; ++t)
        if (eg[t].n) reply(id, "eg", {EG_NAMES[t], std::to_string(eg[t].n), std::to_string(eg[t].w), std::to_string(eg[t].d), std::to_string(eg[t].b)});
    if (eg_none.n) reply(id, "eg", {"none", std::to_string(eg_none.n), std::to_string(eg_none.w), std::to_string(eg_none.d), std::to_string(eg_none.b)});
    for (int c = 0; c < 2; ++c) {
        std::vector<std::pair<uint32_t, Pl*>> v;
        for (uint32_t nm = 1; nm < players[c].size(); ++nm) if (players[c][nm].n && !pool_.str[nm].empty() && pool_.str[nm] != "?") v.push_back({nm, &players[c][nm]});
        const auto more = [&](const auto& x, const auto& y) {
            return x.second->n != y.second->n ? x.second->n > y.second->n : pool_.str[x.first] < pool_.str[y.first]; };
        std::sort(v.begin(), v.end(), more);
        // the spellings of one player are one row, as in the list of players
        std::unordered_map<std::string, Pl*> row;
        std::erase_if(v, [&](const auto& x) {
            const auto [it, fresh] = row.try_emplace(same_player(pool_.folded[x.first]), x.second);
            if (fresh) return false;
            Pl& p = *it->second;
            p.n += x.second->n; p.score2 += x.second->score2; p.elo += x.second->elo; p.elo_n += x.second->elo_n;
            return true;
        });
        std::sort(v.begin(), v.end(), more);
        for (size_t i = 0; i < std::min<size_t>(8, v.size()); ++i) {
            const Pl& p = *v[i].second;
            reply(id, "pl", {c == 0 ? "w" : "b", clean_field(pool_.str[v[i].first]), std::to_string(p.n), std::to_string(p.score2),
                std::to_string(p.elo_n ? p.elo / p.elo_n : 0)});
        }
    }
    // sample games
    auto game_row = [&](const char* kind, const OrHit& h) {
        const Game& g = games_[h.gi];
        reply(id, "gm", {kind, std::to_string(h.gi), clean_field(pool_.str[g.white]), clean_field(pool_.str[g.black]),
            g.welo ? std::to_string(g.welo) : "", g.belo ? std::to_string(g.belo) : "", res_str(g.result),
            clean_field(pool_.str[g.date]), clean_field(pool_.str[g.event]), std::to_string(h.ply), std::to_string(h.len)});
    };
    {
        std::vector<const OrHit*> v;
        for (const OrHit& h : all) v.push_back(&h);
        auto avg = [&](const OrHit* h) {
            const Game& g = games_[h->gi];
            return g.welo && g.belo ? (g.welo + g.belo) / 2 : 0;
        };
        std::vector<uint32_t> shown;
        auto pick = [&](const char* kind, std::vector<const OrHit*> c, size_t max) {
            size_t k = 0;
            for (const OrHit* h : c) {
                if (k >= max) break;
                if (std::find(shown.begin(), shown.end(), h->gi) != shown.end()) continue;
                shown.push_back(h->gi);
                game_row(kind, *h);
                ++k;
            }
        };
        auto top = v;
        top.erase(std::remove_if(top.begin(), top.end(), [&](const OrHit* h) { return !avg(h); }), top.end());
        stable_by_number(top, [&](const OrHit* h) -> uint64_t { return uint64_t(UINT16_MAX - avg(h)); });
        pick("top", top, 8);
        auto recent = v;
        recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const OrHit* h) { return games_[h->gi].year <= 0; }), recent.end());
        // the date texts of these games, latest first
        std::vector<uint32_t> rank(pool_.str.size(), 0), used;
        for (const OrHit* h : recent) if (uint32_t& r = rank[games_[h->gi].date]; !r) { r = 1; used.push_back(games_[h->gi].date); }
        std::sort(used.begin(), used.end(), [&](uint32_t x, uint32_t y) { return known_date(pool_.str[x]) > known_date(pool_.str[y]); });
        for (uint32_t i = 0; i < used.size(); ++i) rank[used[i]] = i;
        stable_by_number(recent, [&](const OrHit* h) -> uint64_t {
            const Game& g = games_[h->gi];
            return uint64_t(UINT16_MAX - g.year) << 32 | rank[g.date];
        });
        pick("recent", recent, 5);
        std::vector<const OrHit*> shortv;
        for (const OrHit* h : v) {
            const Game& g = games_[h->gi];
            if ((g.result == R_WHITE || g.result == R_BLACK) && h->len > h->ply && h->len <= 60) shortv.push_back(h);
        }
        stable_by_number(shortv, [&](const OrHit* h) -> uint64_t { return uint64_t(h->len) << 16 | uint64_t(UINT16_MAX - avg(h)); });
        pick("short", shortv, 5);
        // upsets: the lower rated player beat one rated at least 150 higher, biggest gap first
        std::vector<const OrHit*> upset;
        auto gap = [&](const OrHit* h) {
            const Game& g = games_[h->gi];
            if (!g.welo || !g.belo) return 0;
            if (g.result == R_WHITE) return int(g.belo) - int(g.welo);
            if (g.result == R_BLACK) return int(g.welo) - int(g.belo);
            return 0;
        };
        for (const OrHit* h : v) if (gap(h) >= 150) upset.push_back(h);
        stable_by_number(upset, [&](const OrHit* h) -> uint64_t { return uint64_t(UINT16_MAX - gap(h)); });
        // repeated here even if listed above
        for (size_t k = 0; k < std::min<size_t>(5, upset.size()); ++k) game_row("upset", *upset[k]);
    }
    end_ok(id, std::to_string(tot.n) + '\t' + std::to_string(tot.w) + '\t' + std::to_string(tot.d) + '\t' + std::to_string(tot.b) + '\t' +
        std::to_string(elo_n ? elo_sum / elo_n : 0) + '\t' + std::to_string(y1) + '\t' + std::to_string(y2) + '\t' +
        std::to_string(tot.n ? ply_sum / tot.n : 0) + '\t' + (mover == WHITE ? "w" : "b"));
}

// ---- similar positions ----
//
// similar <FEN> [min percent, default 70] [material 0|1, default 1] [max rows, default 100] For every game of the
// list, finds the position of its main line that is most like the given one. The pawns of both sides are compared
// square by square (squares with the same pawn divided by squares with a pawn on either board). With material=1,
// every piece more or less than in the given position (queen, rook, bishop, knight; both sides) costs 15 points. The
// given position itself is a 100% match.
// Rows: sm <game> <ply> <percent> <White> <Black> <WElo> <BElo> <result> <date> <event>   best first
// End:  ok <games found> <games read>
void Database::cmd_similar(long id, const std::vector<std::string>& a) {
    Position target;
    if (a.empty() || !set_normalized(target, a[0])) { end_err(id, "fen"); return; }
    const int minpct = a.size() > 1 ? std::clamp(to_int(a[1], 70), 30, 100) : 70;
    const bool use_mat = a.size() > 2 ? to_int(a[2], 1) != 0 : true;
    const int maxrows = a.size() > 3 ? std::clamp(to_int(a[3], 100), 1, 1000) : 100;
    const Bitboard tp[2] = {target.pieces(WHITE, PAWN), target.pieces(BLACK, PAWN)};
    const int tn = Bitboards::popcount(tp[0]) + Bitboards::popcount(tp[1]);
    static constexpr PieceType KINDS[4] = {QUEEN, ROOK, BISHOP, KNIGHT};
    int tcnt[2][4];
    for (Color c : {WHITE, BLACK}) for (int k = 0; k < 4; ++k) tcnt[c][k] = Bitboards::popcount(target.pieces(c, KINDS[k]));
    // score in tenths of a percent
    auto score = [&](const Position& p) {
        int pawns = 1000;
        if (tn) {
            int inter = 0, uni = 0;
            for (Color c : {WHITE, BLACK}) {
                inter += Bitboards::popcount(p.pieces(c, PAWN) & tp[c]);
                uni += Bitboards::popcount(p.pieces(c, PAWN) | tp[c]);
            }
            pawns = uni ? inter * 1000 / uni : 1000;
        } else if (p.pieces(PAWN)) pawns = 0;
        if (!use_mat) return pawns;
        int diff = 0;
        for (Color c : {WHITE, BLACK}) for (int k = 0; k < 4; ++k) diff += std::abs(Bitboards::popcount(p.pieces(c, KINDS[k])) - tcnt[c][k]);
        return std::max(0, pawns * std::max(0, 100 - 15 * diff) / 100);
    };
    // an upper bound on what the game can still score, since pawns never come back
    auto bound = [&](const Position& p) {
        if (!tn) return 1000;
        int inter = 0;
        for (Color c : {WHITE, BLACK}) inter += std::min(Bitboards::popcount(p.pieces(c, PAWN)), Bitboards::popcount(tp[c]));
        return inter * 1000 / tn;
    };
    const int min10 = minpct * 10;

    const std::shared_ptr<const MoveCache> cache = moves(view_.size());
    const std::vector<uint32_t> list = view_;
    const uint32_t N = uint32_t(list.size());
    const unsigned T = worker_count();
    struct Hit { uint32_t gi; int ply; int sc; };
    std::vector<std::vector<Hit>> hits(T);
    std::atomic<uint32_t> next{0}, done{0};
    auto work = [&](unsigned t) {
        std::ifstream f;
        if (!cache && !path_.empty()) f.open(upath(path_), std::ios::binary);
        std::vector<std::string> sans;
        std::vector<StateInfo> states;
        Position pos;
        while (true) {
            const uint32_t i0 = next.fetch_add(64);
            if (i0 >= N || stop_) break;
            for (uint32_t i = i0; i < std::min(N, i0 + 64); ++i) {
                const uint32_t gi = list[i];
                const Game& g = games_[gi];
                if (g.deleted) continue;
                if (g.fen) { if (!set_normalized(pos, pool_.str[g.fen])) continue; }
                else pos.set_fen(Position::START_FEN);
                int best = -1, best_ply = 0;
                auto look = [&](int ply) {
                    const int sc = pos.key() == target.key() ? 1000 : score(pos);
                    if (sc > best) { best = sc; best_ply = ply; }
                };
                look(0);
                int ply = 0;
                if (cache) {
                    const uint32_t s0 = cache->off[gi], s1 = cache->end(gi);
                    states.resize(s1 - s0);
                    for (uint32_t k = s0; k < s1 && best < 1000; ++k) {
                        { const int bd = bound(pos); if (bd < min10 || bd <= best) break; }
                        pos.do_move(Move(cache->mv[k]), states[k - s0]);
                        look(++ply);
                    }
                } else {
                    if (bound(pos) < min10) continue;
                    mainline_sans(game_text(g, path_.empty() ? nullptr : &f), sans);
                    states.resize(sans.size());
                    for (const auto& s : sans) {
                        if (best >= 1000) break;
                        { const int bd = bound(pos); if (bd < min10 || bd <= best) break; }
                        Move m = read_san(pos, s);
                        if (m == MOVE_NONE) break;
                        pos.do_move(m, states[size_t(ply)]);
                        look(++ply);
                    }
                }
                if (best >= min10) hits[t].push_back({gi, best_ply, best});
            }
            done.fetch_add(64);
        }
    };
    std::vector<std::thread> th;
    for (unsigned t = 0; t < T; ++t) th.emplace_back(work, t);
    watch(th, done, N, "similar");
    std::vector<Hit> all;
    for (auto& v : hits) all.insert(all.end(), v.begin(), v.end());
    auto avg = [&](const Hit& h) { const Game& g = games_[h.gi]; return (int(g.welo) + int(g.belo)) / 2; };
    std::sort(all.begin(), all.end(), [&](const Hit& x, const Hit& y) {
        if (x.sc != y.sc) return x.sc > y.sc;
        if (avg(x) != avg(y)) return avg(x) > avg(y);
        return x.gi < y.gi;
    });
    for (size_t i = 0; i < std::min<size_t>(all.size(), size_t(maxrows)); ++i) {
        const Hit& h = all[i];
        const Game& g = games_[h.gi];
        reply(id, "sm", {std::to_string(h.gi), std::to_string(h.ply), std::to_string((h.sc + 5) / 10),
            clean_field(pool_.str[g.white]), clean_field(pool_.str[g.black]), g.welo ? std::to_string(g.welo) : "",
            g.belo ? std::to_string(g.belo) : "", res_str(g.result), clean_field(pool_.str[g.date]), clean_field(pool_.str[g.event])});
    }
    end_ok(id, std::to_string(all.size()) + '\t' + std::to_string(N));
}

// ---- style report ----
//
// style <player>
// How a player's games tend to go, compared with the whole open database, where every game counts once from each
// side. It is read from the main lines without an engine, and every number is a count and not a verdict:
//   decisive / short draws (25 moves or less) / short decisive games (30 moves or less), average length
//   sacrifices (see find_sacrifices, the exchange or more) by the player and by the opponents
//   kings on opposite wings, a kingside attack by the player or by the opponent (the strategic themes above)
//   queens off by move 20, the first endgame reached (as in the opening report) and the score in it
// The risk index (0-100, 50 = like the database) adds up how far the player differs from the database in the things
// that make games sharper (decisive games, sacrifices, opposite castling, kingside attacks) and calmer (short draws,
// an early queen trade). It needs at least 20 games of the player.
// Rows:
//   sg  <group all|w|b|base> n w d l decPlies decN drawPlies drawN shortDec shortDraw sacOwn sacOpp oppCastle
//       ksOwn ksOpp queensEarly egN egScore2 egKnown           (w d l from the player's / the side's view)
//   rk  <risk index or "">
//   seg <endgame type|none> n w d l                             (the player's games)
//   sl  <up to this many moves: 30 40 50 60 80 999> n w d l
//   sb  <game> <stars> <points> <ply of the first sacrifice> <White> <Black> <WElo> <BElo> <result> <date> <event>
//       the player's wins with beauty stars, best first (at most 12)
// End: ok <name as most often written> <games>

namespace {

// what one game shows, seen from both sides
struct GameStyle {
    int plies = 0;
    bool sac[2] = {false, false}, ks[2] = {false, false};
    bool opp_castle = false, queens_early = false, mate = false;
    int8_t eg = -1;
    Beauty beauty;
};

// adds one side's view of a game to a count
void count_side(StyleCount& c, const GameStyle& gs, uint8_t result, int side) {
    c.n++;
    const bool known = result != R_NONE;
    const bool draw = result == R_DRAW, win = result == (side == int(WHITE) ? R_WHITE : R_BLACK);
    if (draw) c.d++; else if (win) c.w++; else if (known) c.l++;
    if (known && !draw) { c.dec_n++; c.dec_plies += uint64_t(gs.plies); if (gs.plies <= 60) c.short_dec++; }
    if (draw) { c.draw_n++; c.draw_plies += uint64_t(gs.plies); if (gs.plies <= 50) c.short_draw++; }
    c.sac_own += gs.sac[side]; c.sac_opp += gs.sac[1 - side];
    c.ks_own += gs.ks[side]; c.ks_opp += gs.ks[1 - side];
    c.opp_castle += gs.opp_castle; c.queens_early += gs.queens_early;
    if (gs.eg >= 0) {
        c.eg_n++;
        if (known) { c.eg_known++; c.eg_score2 += draw ? 1 : win ? 2 : 0; }
    }
}

// The risk index: weighted differences from the database in percentage points (see the comment above)
int risk_index(const StyleCount& p, const StyleCount& b) {
    auto d = [&](uint32_t StyleCount::*f) { return p.pct(p.*f) - b.pct(b.*f); };
    const double decisive = (p.n ? 100.0 * p.dec_n / p.n : 0) - (b.n ? 100.0 * b.dec_n / b.n : 0);
    const double x = 0.5 * decisive - 0.8 * d(&StyleCount::short_draw) + 1.2 * d(&StyleCount::sac_own)
                   + 0.5 * d(&StyleCount::opp_castle) + 0.6 * d(&StyleCount::ks_own) - 0.4 * d(&StyleCount::queens_early);
    return int(std::lround(std::clamp(50.0 + 1.4 * x, 0.0, 100.0)));
}

}  // namespace

void Database::cmd_style(long id, const std::vector<std::string>& a) {
    if (a.empty()) { end_err(id, "no player"); return; }
    const std::string q = fold(a[0]);
    if (q.empty()) { end_err(id, "no player"); return; }
    const std::vector<char> mark = spellings(find_players(q));
    // the baseline is counted once per generation of the games (see games_gen_)
    const bool have_base = style_base_gen_ == games_gen_;

    const std::shared_ptr<const MoveCache> cache = moves(style_base_gen_ == games_gen_ ? 0 : games_.size());
    const uint32_t N = uint32_t(games_.size());
    const unsigned T = worker_count();
    struct Mine { uint32_t gi; int side; GameStyle gs; };
    struct Part { StyleCount base; std::vector<Mine> mine; };
    std::vector<Part> parts(T);
    std::atomic<uint32_t> next{0}, done{0};
    auto work = [&](unsigned t) {
        std::ifstream f;
        if (!cache && !path_.empty()) f.open(upath(path_), std::ios::binary);
        std::vector<std::string> sans;
        std::vector<StateInfo> states;
        std::vector<Move> played;
        std::vector<int> bal;
        std::vector<Sac> sacs;
        Position pos, first;
        first.set_fen(Position::START_FEN);
        while (true) {
            const uint32_t i0 = next.fetch_add(64);
            if (i0 >= N || stop_) break;
            for (uint32_t gi = i0; gi < std::min(N, i0 + 64); ++gi) {
                const Game& g = games_[gi];
                if (g.deleted) continue;
                if (have_base && !mark[g.white] && !mark[g.black]) continue;
                if (g.fen) { if (!set_normalized(pos, pool_.str[g.fen])) continue; }
                else pos = first;
                GameStyle gs;
                bal.clear();
                played.clear();
                int ks_run[2] = {0, 0}, oc_run = 0, ply = 0;
                bool eg_prev = false;
                int8_t eg_prev_type = -1;
                const bool start_white = pos.side_to_move() == WHITE;
                int balance = 0;
                bool enough = false, small = false;   // the material only changes with a capture or a promotion
                auto pieces_left = [&]() { return MoveScan::piece_pts(pos, WHITE) >= 14 && MoveScan::piece_pts(pos, BLACK) >= 14; };
                auto look = [&](bool material_changed) {
                    if (material_changed) {
                        balance = MoveScan::material(pos, WHITE) - MoveScan::material(pos, BLACK);
                        enough = pieces_left();
                        small = endgame_material(pos);
                    }
                    bal.push_back(balance);
                    const bool middlegame = ply >= 12 && enough;
                    // An attack has to last for four positions, so every fourth one is looked at. When it has the attack,
                    // the positions before it are counted, and then the following ones.
                    for (Color c : {WHITE, BLACK}) {
                        if (gs.ks[c] || (!ks_run[c] && ply % 4 != 3)) continue;
                        if (!middlegame || !MoveScan::kingside_attack(pos, c)) { ks_run[c] = 0; continue; }
                        if (!ks_run[c]++) {
                            int back = ply;
                            while (ks_run[c] < 4 && back > 12) {
                                pos.undo_move(played[size_t(--back)]);
                                if (!pieces_left() || !MoveScan::kingside_attack(pos, c)) break;   // a promotion adds a piece
                                ++ks_run[c];
                            }
                            for (; back < ply; ++back) pos.do_move(played[size_t(back)], states[size_t(back)]);
                        }
                        gs.ks[c] = ks_run[c] >= 4;
                    }
                    if (!gs.opp_castle) {
                        const Square wk = pos.king_square(WHITE), bk = pos.king_square(BLACK);
                        const bool back = relative_rank(WHITE, wk) <= RANK_2 && relative_rank(BLACK, bk) <= RANK_2;
                        const bool on = middlegame && back && ((file_of(wk) <= FILE_C && file_of(bk) >= FILE_G) || (file_of(bk) <= FILE_C && file_of(wk) >= FILE_G));
                        if (on) { if (++oc_run >= 4) gs.opp_castle = true; } else oc_run = 0;
                    }
                    if (ply <= 40 && !gs.queens_early && !pos.pieces(QUEEN)) gs.queens_early = true;
                    if (gs.eg < 0) {
                        if (small && eg_prev) gs.eg = eg_prev_type;
                        eg_prev = small;
                        eg_prev_type = small ? endgame_type(pos) : -1;
                    }
                };
                auto play = [&](Move m) {
                    StateInfo& st = states[size_t(ply++)];
                    pos.do_move(m, st);
                    played.push_back(m);
                    const bool changed = st.captured_piece != NO_PIECE || m.type_of() == PROMOTION;
                    look(changed);
                };
                look(true);
                if (cache) {
                    const uint32_t s0 = cache->off[gi], s1 = cache->end(gi);
                    states.resize(s1 - s0);
                    for (uint32_t k = s0; k < s1; ++k) play(Move(cache->mv[k]));
                } else {
                    mainline_sans(game_text(g, path_.empty() ? nullptr : &f), sans);
                    states.resize(sans.size());
                    for (const auto& s : sans) {
                        const Move m = read_san(pos, s);
                        if (m == MOVE_NONE) break;
                        play(m);
                    }
                }
                gs.plies = ply;
                gs.mate = is_mate(pos);
                for (Color c : {WHITE, BLACK}) {
                    find_sacrifices(bal, start_white, int(c), g.result, 2, sacs, true);
                    gs.sac[c] = !sacs.empty();
                }
                Part& P = parts[t];
                if (!have_base) {
                    count_side(P.base, gs, g.result, int(WHITE));
                    count_side(P.base, gs, g.result, int(BLACK));
                }
                const int side = mark[g.white] ? int(WHITE) : mark[g.black] ? int(BLACK) : -1;
                if (side >= 0) {
                    if (g.result == (side == int(WHITE) ? R_WHITE : R_BLACK))
                        gs.beauty = beauty_of(bal, start_white, g.result, gs.mate, ply, g.welo, g.belo);
                    P.mine.push_back({gi, side, gs});
                }
            }
            done.fetch_add(64);
        }
    };
    std::vector<std::thread> th;
    for (unsigned t = 0; t < T; ++t) th.emplace_back(work, t);
    watch(th, done, N, "style");

    StyleCount base, all, side_c[2];
    std::vector<Mine> mine;
    for (Part& P : parts) { base.add(P.base); mine.insert(mine.end(), P.mine.begin(), P.mine.end()); }
    if (have_base) base = style_base_;
    else { style_base_ = base; style_base_gen_ = games_gen_; }
    std::sort(mine.begin(), mine.end(), [](const Mine& x, const Mine& y) { return x.gi < y.gi; });
    struct WDL { uint32_t n = 0, w = 0, d = 0, l = 0; };
    WDL eg[EG_COUNT], eg_none;
    static constexpr int BUCKETS[6] = {30, 40, 50, 60, 80, 999};
    WDL len[6];
    std::unordered_map<uint32_t, uint32_t> names;
    for (const Mine& m : mine) {
        const Game& g = games_[m.gi];
        count_side(all, m.gs, g.result, m.side);
        count_side(side_c[m.side], m.gs, g.result, m.side);
        names[m.side == int(WHITE) ? g.white : g.black]++;
        auto add = [&](WDL& x) {
            x.n++;
            if (g.result == R_DRAW) x.d++;
            else if (g.result == (m.side == int(WHITE) ? R_WHITE : R_BLACK)) x.w++;
            else if (g.result != R_NONE) x.l++;
        };
        add(m.gs.eg >= 0 ? eg[m.gs.eg] : eg_none);
        const int moves = (m.gs.plies + 1) / 2;
        for (int b = 0; b < 6; ++b) if (moves <= BUCKETS[b]) { add(len[b]); break; }
    }
    auto sg = [&](const char* grp, const StyleCount& c) {
        reply(id, "sg", {grp, std::to_string(c.n), std::to_string(c.w), std::to_string(c.d), std::to_string(c.l),
            std::to_string(c.dec_plies), std::to_string(c.dec_n), std::to_string(c.draw_plies), std::to_string(c.draw_n),
            std::to_string(c.short_dec), std::to_string(c.short_draw), std::to_string(c.sac_own), std::to_string(c.sac_opp),
            std::to_string(c.opp_castle), std::to_string(c.ks_own), std::to_string(c.ks_opp), std::to_string(c.queens_early),
            std::to_string(c.eg_n), std::to_string(c.eg_score2), std::to_string(c.eg_known)});
    };
    sg("all", all);
    sg("w", side_c[WHITE]);
    sg("b", side_c[BLACK]);
    sg("base", base);
    reply(id, "rk", {all.n >= 20 ? std::to_string(risk_index(all, base)) : ""});
    for (int t = 0; t < EG_COUNT; ++t)
        if (eg[t].n) reply(id, "seg", {EG_NAMES[t], std::to_string(eg[t].n), std::to_string(eg[t].w), std::to_string(eg[t].d), std::to_string(eg[t].l)});
    if (eg_none.n) reply(id, "seg", {"none", std::to_string(eg_none.n), std::to_string(eg_none.w), std::to_string(eg_none.d), std::to_string(eg_none.l)});
    for (int b = 0; b < 6; ++b)
        if (len[b].n) reply(id, "sl", {std::to_string(BUCKETS[b]), std::to_string(len[b].n), std::to_string(len[b].w), std::to_string(len[b].d), std::to_string(len[b].l)});
    std::vector<const Mine*> pretty;
    for (const Mine& m : mine) if (m.gs.beauty.stars > 0) pretty.push_back(&m);
    std::stable_sort(pretty.begin(), pretty.end(), [&](const Mine* x, const Mine* y) {
        if (x->gs.beauty.points != y->gs.beauty.points) return x->gs.beauty.points > y->gs.beauty.points;
        return games_[x->gi].year > games_[y->gi].year;
    });
    for (size_t i = 0; i < std::min<size_t>(12, pretty.size()); ++i) {
        const Mine& m = *pretty[i];
        const Game& g = games_[m.gi];
        reply(id, "sb", {std::to_string(m.gi), std::to_string(m.gs.beauty.stars), std::to_string(m.gs.beauty.points),
            std::to_string(m.gs.beauty.first_sac), clean_field(pool_.str[g.white]), clean_field(pool_.str[g.black]),
            g.welo ? std::to_string(g.welo) : "", g.belo ? std::to_string(g.belo) : "", res_str(g.result),
            clean_field(pool_.str[g.date]), clean_field(pool_.str[g.event])});
    }
    uint32_t best = 0, bn = 0;
    for (auto& [nm, k] : names) if (k > bn) { bn = k; best = nm; }
    end_ok(id, clean_field(pool_.str[best]) + '\t' + std::to_string(all.n));
}

void Database::handle(const std::string& raw) {
    std::string line = raw;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    std::istringstream ss(line);
    std::string idtok, cmd, tok;
    ss >> idtok;
    // "quit" is the app closing in the normal way: whatever was not saved was given up, so the journal goes. When
    // the app crashes instead, the input just ends and the journal stays for the next start.
    if (idtok == "quit") { journal_drop(); quit = true; return; }
    ss >> cmd;
    const long id = to_int(idtok, -1);
    if (id <= 0) return;
    {
        std::lock_guard<std::mutex> lk(queue_mx_);
        static const std::unordered_set<std::string> reading{"open", "filter", "sort", "rows", "players", "events", "openings", "endings", "event", "dups", "names", "report",
            "openrep", "similar", "style", "mkbook", "repscan", "repbuild", "prep", "theory", "waittree", "cbimport"};
        // what changes the games is not cut short: the change journal must get the whole change
        can_stop_ = reading.count(cmd) && !(cmd == "dups" && line.find(" remove") != std::string::npos);
        if (id != current_) stop_ = false;
        current_ = id;
    }
    std::vector<std::string> args;
    while (ss >> tok) args.push_back(pct_decode(tok));
    try {
        if (stop_) throw Cancelled{};
        // These read games from the file by the places found when it was opened, or change games by their numbers.
        // Both are wrong once another program has written to the file.
        static const std::unordered_set<std::string> of_file{"filter", "sort", "rows", "game", "tree", "theory", "players", "report", "openrep",
            "similar", "style", "mkbook", "events", "openings", "endings", "event", "dups", "putend", "delete", "undelete", "append", "medals", "names", "rename", "renameall", "ecofill", "settag",
            "repscan", "repbuild", "prep", "dump", "save", "export", "recover"};
        static const std::unordered_set<std::string> by_number{"game", "putend", "delete", "undelete", "medals", "dups", "rename", "renameall", "ecofill", "settag"};
        if (by_number.count(cmd) && from_old_list(args)) { chunk_.clear(); end_err(id, OTHER_LIST); return; }
        if (of_file.count(cmd) && changed_outside()) { chunk_.clear(); end_err(id, CHANGED_OUTSIDE); return; }
        if (cmd == "open") cmd_open(id, args);
        else if (cmd == "filter") cmd_filter(id, args);
        else if (cmd == "sort") cmd_sort(id, args);
        else if (cmd == "rows") cmd_rows(id, args);
        else if (cmd == "game") cmd_game(id, args);
        else if (cmd == "tree") cmd_tree(id, args);
        else if (cmd == "theory") cmd_theory(id, args);
        else if (cmd == "players") cmd_players(id, args);
        else if (cmd == "report") cmd_report(id, args);
        else if (cmd == "openrep") cmd_openrep(id, args);
        else if (cmd == "similar") cmd_similar(id, args);
        else if (cmd == "style") cmd_style(id, args);
        else if (cmd == "events") cmd_events(id, args);
        else if (cmd == "openings") cmd_openings(id, args);
        else if (cmd == "endings") cmd_endings(id, args);
        else if (cmd == "event") cmd_event(id, args);
        else if (cmd == "dups") cmd_dups(id, args);
        else if (cmd == "putchunk") { if (!args.empty() && chunk_.size() < (64u << 20)) chunk_ += args[0]; end_ok(id); }
        else if (cmd == "putend") cmd_putend(id, args);
        else if (cmd == "delete") cmd_delete(id, args, true);
        else if (cmd == "undelete") cmd_delete(id, args, false);
        else if (cmd == "append") cmd_append(id, args);
        else if (cmd == "filecount") cmd_filecount(id, args);
        else if (cmd == "medals") cmd_medals(id, args);
        else if (cmd == "names") cmd_names(id, args);
        else if (cmd == "rename") cmd_rename(id, args);
        else if (cmd == "renameall") cmd_renameall(id);
        else if (cmd == "ecofill") cmd_ecofill(id);
        else if (cmd == "settag") cmd_settag(id, args);
        else if (cmd == "repscan") cmd_repscan(id, args);
        else if (cmd == "repbuild") cmd_repbuild(id, args);
        else if (cmd == "prep") cmd_prep(id, args);
        else if (cmd == "opentext") cmd_opentext(id);
        else if (cmd == "dump") cmd_dump(id);
        else if (cmd == "save") cmd_save(id, args, false);
        else if (cmd == "export") cmd_save(id, args, true);
        else if (cmd == "rescue") cmd_rescue(id, args);
        else if (cmd == "backups") cmd_backups(id, args);
        else if (cmd == "restore") cmd_restore(id, args);
        else if (cmd == "recover") cmd_recover(id, args);
        else if (cmd == "ping") end_ok(id, "rsdb 1");
        else if (cmd == "cachedir") { cache_dir_ = args.empty() ? std::string() : args[0]; end_ok(id); }
        else if (cmd == "utf8") cmd_utf8(id, args);
        else if (cmd == "query") {
            QueryError e;
            if (args.empty() || PosQuery::parse(args[0], e, fold)) end_ok(id); else end_err(id, e.text());
        }
        else if (cmd == "cbimport") cmd_cbimport(id, args);
        else if (cmd == "tdstate") cmd_tdstate(id, args);
        else if (cmd == "tdupdate") cmd_tdupdate(id, args);
        else if (cmd == "tdcount") cmd_tdcount(id, args);
        else if (cmd == "mkbook") cmd_mkbook(id, args);
        else if (cmd.rfind("book", 0) == 0) cmd_book(id, cmd, args);
        else if (cmd.rfind("pz", 0) == 0 || cmd.rfind("tb", 0) == 0) cmd_puzzles(id, cmd, args);
        else if (cmd == "waittree") {
            // waits until the tree is ready, at most the given ms; for tests and batch jobs
            const int ms = args.empty() ? 30000 : std::clamp(to_int(args[0], 30000), 0, 600000);
            auto t0 = Clock::now();
            while (!tree_ready_ && !stop_ && Clock::now() - t0 < std::chrono::milliseconds(ms)) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (stop_) throw Cancelled{};
            if (tree_ready_) end_ok(id); else end_err(id, "notready");
        }
        else if (cmd == "quit") { journal_drop(); quit = true; }
        else if (cmd == "cancel") end_ok(id);   // read_input has carried it out already
        else end_err(id, "unknown command");
    } catch (const Cancelled&) {
        end_err(id, "cancelled");
    } catch (const std::exception& e) {
        end_err(id, std::string("internal error: ") + e.what());
    }
    // a command that was cancelled before it took its text leaves none for the next one
    static const std::unordered_set<std::string> with_text{"putend", "opentext", "renameall", "ecofill", "repscan", "repbuild", "prep"};
    if (with_text.count(cmd)) chunk_.clear();
}

// Reads the requests while another one is worked on, so that a "cancel" is seen at once
void Database::read_input(std::istream& in) {
    for (std::string line; std::getline(in, line);) {
        std::istringstream ss(line);
        std::string idtok, cmd;
        ss >> idtok >> cmd;
        const bool last = idtok == "quit" || cmd == "quit";
        std::unique_lock<std::mutex> lk(queue_mx_);
        long target = 0;
        if (cmd == "cancel" && ss >> target) {
            if (target == current_) stop_ = can_stop_.load();
            else if (std::any_of(queue_.begin(), queue_.end(), [&](const auto& q) { return q.first == target; })) dropped_.insert(target);
        }
        queue_cv_.wait(lk, [&] { return queue_bytes_ < (size_t(16) << 20); });
        queue_bytes_ += line.size();
        queue_.emplace_back(to_int(idtok, -1), std::move(line));
        queue_cv_.notify_all();
        if (last) return;
    }
    std::lock_guard<std::mutex> lk(queue_mx_);
    input_ended_ = true;
    queue_cv_.notify_all();
}

void Database::run(std::istream& in) {
    std::thread reader([&] { read_input(in); });
    while (!quit) {
        std::string line;
        {
            std::unique_lock<std::mutex> lk(queue_mx_);
            current_ = 0;
            queue_cv_.wait(lk, [&] { return !queue_.empty() || input_ended_; });
            if (queue_.empty()) break;
            line = std::move(queue_.front().second);
            // the request keeps a "cancel" from missing it between here and handle()
            current_ = queue_.front().first;
            can_stop_ = true;   // nothing has been done yet
            stop_ = dropped_.erase(current_) != 0;
            queue_.pop_front();
            queue_bytes_ -= line.size();
        }
        queue_cv_.notify_all();
        handle(line);
    }
    reader.join();
}

} // namespace

void run(std::istream& in, std::ostream& out) {
    Database db(out);
    { std::lock_guard<std::recursive_mutex> lk(rs::io_mutex()); out << "rsdb ready 1" << std::endl; }
    db.run(in);
}

} // namespace rs::db

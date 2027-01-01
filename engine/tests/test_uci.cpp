// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
// The UCI commands (src/uci/uci.cpp) and the MultiPV search behind them, through the text a chess program sees.
// Build and run (from engine\, after `make`):
//   g++ -std=c++20 -O2 -Isrc tests/test_uci.cpp $(ls src/*/*.o | grep -v main) -o test_uci -pthread
//   ./test_uci
// It uses the built-in net, so it does not depend on rsengine.rsnnue.
#include "../src/book/polyglot.hpp"
#include "../src/core/movegen.hpp"
#include "../src/core/bitboard.hpp"
#include "../src/core/io.hpp"
#include "../src/core/thread.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/db/rsdb.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/search/strength.hpp"
#include "../src/tb/syzygy.hpp"
#include "../src/uci/uci.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace rs;

static int g_pass = 0, g_fail = 0;
static std::ostringstream g_log;   // everything the engine prints

static std::string printed() {
    std::lock_guard<std::recursive_mutex> lock(io_mutex());
    return g_log.str();
}

static void check(bool ok, const std::string& what) {
    if (ok) { ++g_pass; return; }
    ++g_fail;
    std::cerr << "FAIL: " << what << "\n--- output\n" << printed() << "---\n";
}

static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

static void send(UCI::Interface& uci, const std::vector<std::string>& lines) {
    { std::lock_guard<std::recursive_mutex> lock(io_mutex()); g_log.str(""); }
    for (const auto& l : lines) uci.process_line(l);
}

static bool wait_for(const std::string& part, int ms) {
    for (int waited = 0; waited < ms; waited += 5) {
        if (has(printed(), part)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return has(printed(), part);
}

// Uses kb KB of the stack, 4 at a time as the search does.
static int use_stack(int kb) {
    volatile char frame[4096];
    for (size_t i = 0; i < sizeof(frame); i += 512) frame[i] = char(kb);
    return kb <= 4 ? frame[0] : use_stack(kb - 4) + frame[512];
}

// the last info line of each MultiPV line
static std::vector<std::string> last_lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream is(text);
    for (std::string line; std::getline(is, line); ) {
        const size_t p = line.find(" multipv ");
        if (p == std::string::npos) continue;
        const size_t k = std::stoul(line.substr(p + 9));
        if (k == 1) out.clear();
        if (k == out.size() + 1) out.push_back(line);
    }
    return out;
}

static std::string first_move(const std::string& line) {
    std::istringstream is(line.substr(line.find(" pv ") + 4));
    std::string m;
    is >> m;
    return m;
}

int main() {
    Bitboards::init();
    Zobrist::init();
    NNUE::global_network().init_default_weights();
    std::streambuf* const console = std::cout.rdbuf(g_log.rdbuf());
    {
        UCI::Interface uci;
        uci.process_line("setoption name OwnBook value false");
        const std::string mate1 = "position fen 6k1/5ppp/8/8/8/8/8/R5K1 w - - 0 1";
        const std::string forced = "position fen 7k/8/8/8/8/8/6q1/7K w - - 0 1";   // Kxg2 is the only move
        const std::string mated = "position fen 7k/5KQ1/8/8/8/8/8/8 b - - 0 1";

        // "go infinite" answers only after "stop"
        for (const std::string& pos : {mated, std::string("position fen 8/8/8/8/8/k7/8/K7 w - - 0 1")}) {
            send(uci, {pos, "go infinite"});
            check(!wait_for("bestmove", 400), "go infinite ended without stop: " + pos);
            uci.process_line("stop");
            check(has(printed(), "bestmove"), "no bestmove after stop: " + pos);
        }

        // "go ponder" answers only after "ponderhit" or "stop", in every mode and also when the nodes are used up
        for (const char* mode : {"MCTS", "AlphaBeta"})
            for (const char* end : {"ponderhit", "stop"}) {
                send(uci, {std::string("setoption name SearchMode value ") + mode, "position startpos", "go ponder nodes 50"});
                check(!wait_for("bestmove", 400), std::string("go ponder ended without ") + end + ": " + mode);
                uci.process_line(end);
                check(wait_for("bestmove", 20000), std::string("no bestmove after ") + end + ": " + mode);
            }

        // the same with limited strength, where a position without a move has nothing to search
        send(uci, {"setoption name UCI_LimitStrength value true", mated, "go ponder wtime 60000 btime 60000"});
        check(!wait_for("bestmove", 400), "go ponder with limited strength ended without ponderhit");
        uci.process_line("ponderhit");
        check(wait_for("bestmove", 20000), "no bestmove after ponderhit with limited strength");
        send(uci, {"setoption name UCI_LimitStrength value false"});

        {   // More legal moves than a move list holds. The list was written past its end, and the program ended.
            Position crowded;
            check(crowded.set_fen("QQQQQQnk/Q4Q1p/Q5QQ/Q6Q/Q6Q/Q6Q/Q6Q/KQQQQQQQ w - - 0 1"), "a board full of queens");
            MoveList list;
            MoveGen::generate_legal(crowded, list);
            check(list.size() == MAX_MOVES, "a full move list ends at its last place");
        }

        // Every line waits for the one lock of the output. The line about a missing tables folder and the answers of
        // the database core did not, so an answer from another thread could be lost, and rsBase waited for it.
        {
            std::istringstream core("1 ping\nquit\n");
            std::thread tables, database;
            {
                std::lock_guard<std::recursive_mutex> lock(io_mutex());
                g_log.str("");
                tables = std::thread([] { Syzygy::global_tb().init("/no such folder"); });
                database = std::thread([&] { db::run(core, std::cout); });
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                check(g_log.str().empty(), "output without the lock");
            }
            tables.join();
            database.join();
            check(has(printed(), "not a directory") && has(printed(), "1\tend\tok"), "both lines come after it");
        }

        // an empty BookFile takes the book away again
        {
            Position start;
            start.set_fen(Position::START_FEN);
            Book::PolyglotBook book;
            const auto file = std::filesystem::temp_directory_path() / "rsengine_test_uci.bin";
            check(book.set_move(start, start.parse_uci_move("a2a3"), 1) && Book::PolyglotBook::save(file, book.entries()), "a small book");
            send(uci, {"setoption name BookFile value " + file.string()});
            check(Book::global_book().is_loaded(), "BookFile loads the book");
            for (const char* none : {"setoption name BookFile value <empty>", "setoption name BookFile value"}) {
                check(Book::global_book().load(file), "loaded again");
                send(uci, {none});
                check(!Book::global_book().is_loaded(), none);
            }
            std::filesystem::remove(file);
        }

        // "bench" uses the memory of a running search, so that search has to end first, with a move of its own position
        send(uci, {"position startpos moves e2e4", "go infinite"});
        check(wait_for("info depth 5 ", 20000), "go infinite searches");
        uci.process_line("bench 3");
        {
            const std::string t = printed();
            const size_t move = t.find("bestmove "), bench = t.find("Bench [");
            check(move < bench && bench != std::string::npos, "bench waits for the end of the search");
            Position p;
            p.set_fen("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1");
            const std::string m = move == std::string::npos ? "" : t.substr(move + 9, 4);
            check(p.parse_uci_move(m) != MOVE_NONE, "the search answers for its own position, not with " + m);
        }

        // macOS gives a thread 512 KB by default, less than a line of MAX_PLY moves can need
        {
#if defined(_WIN32)
            const int kb = 1024;
#else
            const int kb = 4096;
#endif
            int sum = -1;
            SearchThread t([&] { sum = use_stack(kb); });
            t.join();
            check(sum != -1, "a search thread has a large stack");
        }

        // a forced move: no thinking in a game, but a score in a search by nodes
        send(uci, {forced, "go nodes 2000"});
        check(wait_for("bestmove h1g2", 20000) && has(printed(), " score "), "go nodes gives a score for a forced move");
        send(uci, {forced, "go wtime 60000 btime 60000"});
        check(wait_for("bestmove h1g2", 1000), "a forced move is played at once");

        // go mate
        send(uci, {mate1, "go mate 1"});
        check(wait_for("bestmove a1a8", 10000) && has(printed(), "score mate 1"), "go mate 1 ends with the mate");

        // short mates whose first or last move is quiet, while the side is far ahead: versions up to 3.1.0 needed many times the nodes
        struct { const char* fen; int moves; } quiet[] = {
            {"K7/7n/8/4N3/8/6R1/1P6/7k w - - 0 1", 2},
            {"5k2/8/5PK1/Pp6/6p1/2B1B3/1Q5b/7q w - - 0 1", 3},
            {"4r1k1/1p3ppp/pB6/P2P1q2/5n2/8/5PPP/1N1Q2K1 b - - 0 35", 4}};
        for (const auto& q : quiet) {
            send(uci, {"ucinewgame", std::string("position fen ") + q.fen, "go nodes 130000"});
            check(wait_for("bestmove", 60000) && has(printed(), "score mate " + std::to_string(q.moves) + " "), std::string("the mate is found: ") + q.fen);
        }

        // a line with a mate goes on to the mate
        for (const char* fen : {"k7/5RQQ/4P3/6R1/Kn5B/3r3b/1R3r2/8 w - - 0 1", "b7/2R1R3/8/4K1R1/8/5q1k/2B5/8 w - - 0 1", "Q3r3/1K1Q4/3P3k/7N/8/4nR2/r3b1N1/6b1 w - - 0 1"}) {
            send(uci, {"ucinewgame", std::string("position fen ") + fen, "go nodes 30000"});
            check(wait_for("bestmove", 60000), "a move for a mate");
            std::istringstream lines(printed());
            int mates = 0, cut = 0;
            for (std::string line; std::getline(lines, line); ) {
                const size_t at = line.find("score mate "), pv = line.find(" pv ");
                if (at == std::string::npos || pv == std::string::npos) continue;
                const int n = std::atoi(line.c_str() + at + 11);
                std::istringstream words(line.substr(pv + 4));
                int moves = 0;
                for (std::string w; words >> w; ) ++moves;
                ++mates;
                cut += moves != (n > 0 ? 2 * n - 1 : -2 * n);
            }
            check(mates > 0 && cut == 0, std::string("every line with a mate shows all its moves: ") + fen);
        }

        // king, bishop and knight against king: the table must not be built on the engine's own clock
        {
            const auto t0 = std::chrono::steady_clock::now();
            send(uci, {"position fen 8/8/8/4k3/8/8/8/2B1K1N1 w - - 0 1", "go wtime 1000 btime 1000 winc 100 binc 100"});
            check(wait_for("bestmove", 20000), "KBNK with a clock: a move");
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            check(ms < 1000, "KBNK with a clock: the move comes in time (" + std::to_string(ms) + " ms)");
            send(uci, {"position fen 8/8/8/4k3/8/8/8/2B1K1N1 w - - 0 1", "go depth 2"});
            check(wait_for("bestmove", 20000) && has(printed(), "score mate"), "KBNK in analysis waits for the table");
        }

        // the commands after searchmoves are read
        send(uci, {"position startpos", "go searchmoves e2e4 d2d4 depth 3"});
        check(wait_for("bestmove", 20000), "go searchmoves ... depth 3 ends");
        check(has(printed(), "bestmove e2e4") || has(printed(), "bestmove d2d4"), "searchmoves restricts the root");
        check(!has(printed(), "info depth 4 "), "the depth after searchmoves counts");

        // an illegal move ends the list
        send(uci, {"position startpos moves e2e4 e2e4 e7e5", "gamestate"});
        check(has(printed(), "illegal move e2e4") && has(printed(), "stm b"), "moves after an illegal one are ignored");

        // options: any case, and a message for unknown names
        send(uci, {"setoption name multipv value 3", "position startpos", "go depth 5"});
        check(wait_for("bestmove", 20000) && last_lines(printed()).size() == 3, "option names are not case-sensitive");
        send(uci, {"setoption name NoSuchOption value 1"});
        check(has(printed(), "Unknown option: NoSuchOption"), "an unknown option is reported");

        // MultiPV: all lines, different first moves, best first; also when the search is cut short
        for (const char* go : {"go depth 8", "go nodes 3000", "go nodes 9000", "go nodes 20000", "go nodes 41000"}) {
            send(uci, {"ucinewgame", "setoption name MultiPV value 4",
                       "position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", go});
            check(wait_for("bestmove", 60000), std::string(go) + " ends");
            const auto lines = last_lines(printed());
            check(lines.size() == 4, std::string(go) + ": four lines at the end");
            for (size_t i = 0; i < lines.size(); ++i)
                for (size_t j = i + 1; j < lines.size(); ++j)
                    check(first_move(lines[i]) != first_move(lines[j]), std::string(go) + ": the lines differ");
            if (!lines.empty())
                check(has(printed(), "bestmove " + first_move(lines[0])), std::string(go) + ": line 1 is the best move");
        }
        // One line: the move played is the first of the last line shown, also when the limit cuts an iteration short or
        // the threads vote for another move.
        for (int threads : {1, 3}) {
            send(uci, {"ucinewgame", "setoption name MultiPV value 1", "setoption name Threads value " + std::to_string(threads)});
            for (int nodes = 2000; nodes <= 40000; nodes += 1000) {
                const std::string go = "go nodes " + std::to_string(nodes);
                send(uci, {"position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", go});
                check(wait_for("bestmove ", 60000), go + " ends");
                const std::string text = printed();
                const size_t pv = text.rfind(" pv "), best = text.rfind("bestmove ");
                check(pv != std::string::npos && text.substr(pv + 4, 4) == text.substr(best + 9, 4),
                      go + ", threads " + std::to_string(threads) + ": the last line begins with the move played");
            }
        }
        send(uci, {"setoption name Threads value 1"});

        // limited strength: the settings get stronger with the Elo, and each level plays a legal move
        {
            std::mt19937_64 rng(1);
            double depth_before = 0;
            Search::StrengthPlan before{};
            for (int elo = Search::ELO_MIN; elo <= Search::ELO_MAX; elo += 100) {
                Search::StrengthPlan p{};
                double depth = 0;
                for (int i = 0; i < 400; ++i) { p = Search::plan_for_elo(elo, rng); depth += p.depth / 400.0; }
                if (elo > Search::ELO_MIN)
                    check(depth >= depth_before - 0.1 && p.nodes >= before.nodes && p.window_cp <= before.window_cp &&
                          p.noise_cp <= before.noise_cp && p.multi_pv <= before.multi_pv,
                          "level " + std::to_string(elo) + " is not weaker than the one below");
                before = p;
                depth_before = depth;
            }
        }
        for (const char* elo : {"600", "1200", "2600"}) {
            send(uci, {"setoption name MultiPV value 1", "setoption name UCI_LimitStrength value true",
                       std::string("setoption name UCI_Elo value ") + elo, "position startpos moves e2e4", "go wtime 60000 btime 60000"});
            check(wait_for("bestmove", 20000) && !has(printed(), "bestmove 0000"), std::string("level ") + elo + " moves");
        }
        send(uci, {"setoption name UCI_LimitStrength value false"});
        send(uci, {"setoption name MultiPV value 10", forced, "go depth 6"});
        check(wait_for("bestmove h1g2", 20000) && last_lines(printed()).size() == 1, "MultiPV 10 with one legal move");
    }
    std::cout.rdbuf(console);
    std::cout << g_pass << " passed, " << g_fail << " failed\n";
    return g_fail != 0;
}

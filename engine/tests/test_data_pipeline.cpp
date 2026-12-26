// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "../src/core/bitboard.hpp"
#include "../src/core/zobrist.hpp"
#include "../src/core/position.hpp"
#include "../src/core/movegen.hpp"
#include "../src/eval/eval.hpp"
#include "../src/eval/nnue.hpp"
#include "../src/book/polyglot.hpp"
#include "../src/data/zstd_stream.hpp"
#include "../src/data/dataset.hpp"
#include "../src/data/stream_parser.hpp"
#include "../src/data/book_builder.hpp"
#include "../src/data/nnue_trainer.hpp"
#include "../src/data/pipeline.hpp"
#include "../src/az/trainer.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace rs;
using namespace rs::Data;

static int g_passed = 0;
static int g_failed = 0;

#define CHECK(cond, msg) do { \
    if (cond) { \
        g_passed++; \
    } else { \
        g_failed++; \
        std::cerr << "[FAIL] " << msg << " (line " << __LINE__ << ")\n"; \
    } \
} while (0)

// A line reader over a string, so the tests need no files
class StringLineReader : public ILineReader {
public:
    explicit StringLineReader(const std::string& text) : ss_(text) {}
    bool next_line(std::string& line) override {
        if (!std::getline(ss_, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        bytes_ += line.size() + 1;
        return true;
    }
    uint64_t bytes_read() const override { return bytes_; }
    bool is_open() const override { return true; }
private:
    std::istringstream ss_;
    uint64_t bytes_ = 0;
};

static void test_polyglot_roundtrip() {
    // 1. castling and normal moves, there and back
    Position pos;
    pos.set_fen("r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1");
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    int castling_checked = 0;
    for (int i = 0; i < ml.size(); ++i) {
        Move m = ml[i];
        uint16_t pg = Book::PolyglotBook::encode_polyglot_move(pos, m);
        Book::PolyglotEntry e{Book::PolyglotBook::polyglot_key(pos), pg, 100, 1};
        std::vector<Book::PolyglotEntry> vec{e};
        const std::string tmp = "test_pg_rt.bin";
        if (m.type_of() == CASTLING) {
            CHECK(Book::PolyglotBook::save(tmp, vec), "Polyglot save castling");
            Book::PolyglotBook b;
            CHECK(b.load(tmp), "Polyglot load castling");
            Move dec = b.probe(pos, true);
            CHECK(dec == m, "Polyglot castling round-trip matches original move");
            castling_checked++;
            std::remove(tmp.c_str());
        }
    }
    CHECK(castling_checked == 2, "Checked both White O-O and O-O-O");

    // 2. all four promotions, there and back
    pos.set_fen("8/P6k/8/8/8/8/8/4K3 w - - 0 1");
    MoveList ml2;
    MoveGen::generate_legal(pos, ml2);
    int promo_checked = 0;
    for (int i = 0; i < ml2.size(); ++i) {
        Move m = ml2[i];
        if (m.type_of() != PROMOTION) continue;
        uint16_t pg = Book::PolyglotBook::encode_polyglot_move(pos, m);
        const std::string tmp = "test_pg_promo.bin";
        CHECK(Book::PolyglotBook::save(tmp, {{Book::PolyglotBook::polyglot_key(pos), pg, 50, 1}}), "Polyglot save promo");
        Book::PolyglotBook b;
        CHECK(b.load(tmp), "Polyglot load promo");
        CHECK(b.probe(pos, true) == m, "Polyglot promo round-trip matches");
        promo_checked++;
        std::remove(tmp.c_str());
    }
    CHECK(promo_checked == 4, "Checked all 4 promotion types");
}

static void test_pgnmentor_html_parser() {
    const std::string html = R"(
        <html><body>
        <a href="players/Carlsen.zip">Carlsen</a>
        <a href="players/Carlsen.zip">Download</a>
        <a href="openings/SicilianNajdorf.zip">Najdorf</a>
        <a href="events/WCh2021.zip">WCh</a>
        <a href="players/Carlsen/">View</a>
        </body></html>
    )";
    auto all = parse_pgnmentor_html(html);
    CHECK(all.size() == 3, "PGN Mentor HTML deduplicates and extracts 3 .zip links");
    CHECK(all[0].category == "players" && all[0].url_or_path == "https://www.pgnmentor.com/players/Carlsen.zip",
          "PGN Mentor player URL resolved");
    CHECK(all[1].category == "openings", "PGN Mentor opening category");
    CHECK(all[2].category == "events", "PGN Mentor event category");

    auto filtered = parse_pgnmentor_html(html, "najdorf");
    CHECK(filtered.size() == 1 && filtered[0].name == "SicilianNajdorf.zip", "PGN Mentor case-insensitive filter");
}

static void test_streaming_pgn_parser() {
    const std::string pgn = R"(
[Event "Rated Blitz game"]
[White "PlayerA"]
[Black "PlayerB"]
[WhiteElo "2350"]
[BlackElo "2410"]
[Result "1-0"]

1. e4 { [%eval 0.25] [%clk 0:03:00] } 1... e5 { [%eval 0.20] }
2. Nf3 (2. f4 exf4 (2... d5 3. exd5)) Nc6 3. Bb5 a6 $1 4. Ba4 Nf6
5. O-O Be7 6. Re1 b5 7. Bb3 d6 { [%eval 0.42] } 8. c3 O-O 1-0

[Event "Low Elo game"]
[WhiteElo "1400"]
[BlackElo "1450"]
[Result "0-1"]

1. d4 d5 2. c4 e6 3. Nc3 Nf6 4. Bg5 Be7 5. e3 O-O 6. Nf3 h6 7. Bh4 b6 0-1

[Event "Short aborted"]
[WhiteElo "2500"]
[BlackElo "2500"]
[Result "1-0"]

1. e4 e5 1-0

[Event "Mate Eval Game"]
[WhiteElo "2600"]
[BlackElo "2580"]
[Result "0-1"]

1. f3 e5 2. g4 { [%eval #-1] } Qh4# 0-1
)";

    StringLineReader reader(pgn);
    PGNFilterConfig fcfg;
    fcfg.min_elo = 2000;
    fcfg.allow_missing_elo = false;
    fcfg.min_plies = 4;
    fcfg.sample_min_ply = 2;
    fcfg.sample_stride = 1;
    fcfg.skip_captures = false;
    fcfg.skip_in_check = false;

    StreamStats stats;
    std::vector<StreamedGame> accepted;
    std::vector<TrainingSampleCompact> positions;

    stream_pgn(reader, fcfg, stats, [&](const StreamedGame& g) {
        accepted.push_back(g);
        extract_positions_from_game(g, fcfg, positions);
        return true;
    });

    CHECK(stats.games_seen == 4, "Saw all 4 games");
    CHECK(stats.games_accepted == 2, "Accepted 2 games (high elo + >=4 plies)");
    CHECK(stats.games_skipped_elo == 1, "Skipped 1 low-Elo game");
    CHECK(stats.games_skipped_short == 1, "Skipped 1 short game");
    CHECK(stats.eval_annotations == 4, "Parsed 4 [%eval ...] annotations");
    CHECK(accepted[0].moves.size() == 16, "Game 1 has 16 plies (ignoring RAV variations)");
    CHECK(accepted[0].has_eval_after[0] && accepted[0].eval_white_after[0] == 25, "Game 1 move 0 eval +25cp");
    CHECK(accepted[1].has_eval_after[2] && accepted[1].eval_white_after[2] == -3000, "Mate #-1 parsed as -3000cp");
    CHECK(!positions.empty(), "Extracted training positions from streamed games");

    // an empty and a malformed PGN
    StringLineReader empty_reader("");
    StreamStats empty_stats;
    stream_pgn(empty_reader, fcfg, empty_stats, [](const StreamedGame&) { return true; });
    CHECK(empty_stats.games_seen == 0 && empty_stats.parse_errors == 0, "Empty PGN handled cleanly");
}

static void test_lichess_eval_and_puzzle_parsers() {
    // 1. Lichess cloud evaluation, Black to move. Of the two evals the deeper one (depth 42) must be used.
    const std::string eval_line =
        R"({"fen":"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq -","evals":[{"pvs":[{"cp":15,"line":"c7c5"}],"knodes":1000,"depth":20},{"pvs":[{"cp":30,"line":"e7e5 g1f3"}],"knodes":50000,"depth":42}]})";
    TrainingSampleCompact ev;
    CHECK(parse_lichess_eval_line(eval_line, ev, 18), "Parsed Lichess Cloud Eval line");
    CHECK(ev.has_eval && ev.eval_cp == -30, "Black-to-move flips White +30cp to STM -30cp");
    CHECK(move_to_uci(ev.best_move) == "e7e5", "Parsed best UCI move e7e5 from deepest PV");

    // a mate score (White to move, mate in 3)
    const std::string mate_line =
        R"({"fen":"6k1/5ppp/8/8/8/8/5PPP/4R1K1 w - -","evals":[{"pvs":[{"mate":1,"line":"e1e8"}],"knodes":500,"depth":30}]})";
    TrainingSampleCompact mev;
    CHECK(parse_lichess_eval_line(mate_line, mev, 18), "Parsed Lichess mate eval line");
    CHECK(mev.eval_cp == 3000 && move_to_uci(mev.best_move) == "e1e8", "Mate score & move parsed");

    // a malformed line
    TrainingSampleCompact bad;
    CHECK(!parse_lichess_eval_line("not json", bad, 18), "Malformed eval line rejected");

    // 2. Lichess puzzles
    const std::string header = "PuzzleId,FEN,Moves,Rating,RatingDeviation,Popularity,NbPlays,Themes,GameUrl,OpeningTags";
    std::vector<TrainingSampleCompact> puz_out;
    CHECK(parse_lichess_puzzle_line(header, puz_out, 1200) == 0, "Puzzle CSV header skipped");

    // a back-rank mate: Black blunders with a7a6 and White mates with e1e8
    const std::string puz_row = "00001,6k1/p4ppp/8/8/8/8/5PPP/4R1K1 b - - 0 1,a7a6 e1e8,1800,75,95,500,backRankMate,https://lichess.org/abc,";
    size_t n = parse_lichess_puzzle_line(puz_row, puz_out, 1200);
    CHECK(n == 1 && puz_out.size() == 1, "Extracted 1 tactical puzzle position");
    CHECK(move_to_uci(puz_out[0].best_move) == "e1e8", "Puzzle solution move is e1e8");
    CHECK(puz_out[0].result_stm == 1.0f && puz_out[0].eval_cp == 450, "Puzzle target is winning for STM");
}

static void test_book_builder() {
    BookBuilderConfig bcfg;
    bcfg.max_ply = 10;
    bcfg.min_games = 3;
    bcfg.min_score = 0.40f;
    BookBuilder bb(bcfg);

    // six games: 4x 1.e4 e5 (White wins 3, draws 1) and 2x 1.d4 d5, which is below min_games=3
    Position start;
    Move e4 = start.parse_uci_move("e2e4");
    Position p1 = start; p1.do_move_internal(e4);
    Move e5 = p1.parse_uci_move("e7e5");

    Move d4 = start.parse_uci_move("d2d4");
    Position p2 = start; p2.do_move_internal(d4);
    Move d5 = p2.parse_uci_move("d7d5");

    for (int i = 0; i < 3; ++i) bb.add_game(start, {e4, e5}, 1);
    bb.add_game(start, {e4, e5}, 0);
    for (int i = 0; i < 2; ++i) bb.add_game(start, {d4, d5}, 1);

    const std::string book_path = "test_built_book.bin";
    size_t count = 0;
    CHECK(bb.save(book_path, &count), "BookBuilder saved .bin book");
    CHECK(count == 1, "Only e4 qualified (d4 had <3 games, e5 had 12.5% score < 40%)");

    Book::PolyglotBook loaded;
    CHECK(loaded.load(book_path), "PolyglotBook loaded built book");
    CHECK(loaded.probe(start, true) == e4, "PolyglotBook probed e4 from startpos");
    std::remove(book_path.c_str());
}

static void test_nnue_trainer() {
    // 1. the float forward pass must be close to the integer Network::evaluate
    NNUE::Network net;
    NNUETrainer trainer;
    trainer.load_from_network(net, false);

    const std::vector<std::string> check_fens = {
        Position::START_FEN,
        "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/5pk1/6p1/3P4/8/6P1/5PK1/8 b - - 0 40"
    };
    for (const auto& f : check_fens) {
        Position p;
        p.set_fen(f);
        Value iv = net.evaluate(p);
        float fv = trainer.forward_float(p);
        CHECK(std::abs(float(iv) - fv) <= 3.0f, "NNUETrainer float forward matches integer NNUE::Network::evaluate");
    }

    // 2. Train on a small made-up data set with clear material differences. Both the training loss and the validation
    //    loss must fall.
    std::vector<TrainingSampleCompact> samples;
    const std::vector<std::pair<std::string, int16_t>> labeled = {
        {"4k3/8/8/8/8/8/3Q4/4K3 w - - 0 1", 1100},
        {"4k3/4q3/8/8/8/8/8/4K3 w - - 0 1", -1100},
        {"4k3/8/8/8/8/8/3R4/4K3 w - - 0 1", 600},
        {"4k3/4r3/8/8/8/8/8/4K3 w - - 0 1", -600},
        {"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1", -25},
        {"rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2", 30},
        {"r1bqkbnr/pppp1ppp/2n5/4p3/2B1P3/5N2/PPPP1PPP/RNBQK2R b KQkq - 3 3", -40},
        {"rnbqkbnr/ppp1pppp/8/3p4/3PP3/8/PPP2PPP/RNBQKBNR b KQkq - 0 2", -15},
        {"4k3/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQ - 0 1", 1800},
        {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/4K3 w kq - 0 1", -1800}
    };

    // repeat the positions with small variations, for 120 samples in total
    for (int rep = 0; rep < 12; ++rep) {
        for (const auto& [fen, cp] : labeled) {
            TrainingSampleCompact s;
            s.fen = fen;
            s.has_eval = true;
            s.eval_cp = cp;
            s.result_stm = (cp > 100) ? 1.0f : (cp < -100 ? 0.0f : 0.5f);
            samples.push_back(s);
        }
    }

    NNUETrainer scratch;
    scratch.init_random(123);
    NNUETrainConfig tcfg;
    tcfg.epochs = 12;
    tcfg.batch_size = 16;
    tcfg.learning_rate = 0.25f;
    tcfg.eval_lambda = 1.0f;
    tcfg.val_split = 0.15f;

    auto sum = scratch.train(samples, tcfg, false);
    CHECK(sum.train_samples > 0 && sum.val_samples > 0, "Train/val split created");
    CHECK(sum.final_train_loss < sum.initial_train_loss * 0.5f, "NNUE training loss decreased by >50%");
    CHECK(sum.final_val_loss < sum.initial_val_loss * 0.5f, "NNUE validation loss decreased by >50%");

    // with a rate that falls to almost nothing the net learns as well and ends elsewhere
    NNUETrainer falling;
    falling.init_random(123);
    tcfg.lr_end = 0.001f;
    auto fsum = falling.train(samples, tcfg, false);
    CHECK(fsum.final_val_loss < fsum.initial_val_loss * 0.5f, "NNUE validation loss decreased by >50% with lr_end");
    CHECK(fsum.final_train_loss != sum.final_train_loss, "lr_end changes the training");

    // 3. export, save, reload: the evaluation must stay the same
    NNUE::Network exported;
    scratch.export_to_network(exported);
    CHECK(exported.is_external(), "Exported network marked as external");

    const std::string nnue_path = "test_trained.rsnnue";
    CHECK(exported.save(nnue_path), "Saved trained .rsnnue");
    NNUE::Network reloaded;
    CHECK(reloaded.load(nnue_path), "Reloaded trained .rsnnue");

    Position pwin, ploss;
    pwin.set_fen("4k3/8/8/8/8/8/3Q4/4K3 w - - 0 1");
    ploss.set_fen("4k3/4q3/8/8/8/8/8/4K3 w - - 0 1");
    CHECK(exported.evaluate(pwin) == reloaded.evaluate(pwin), "Reloaded .rsnnue eval matches exported");
    CHECK(reloaded.evaluate(pwin) > 200 && reloaded.evaluate(ploss) < -200,
          "Trained NNUE learned winning (+Q) vs losing (-Q) positions from scratch");
    std::remove(nnue_path.c_str());
}

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static void test_zstd_stream_flush_and_multiframe() {
    if (!ZstdLineReader::is_libzstd_available()) {
        std::cout << "  [SKIP] libzstd unavailable for zstd flush/multiframe test\n";
        return;
    }
#ifdef _WIN32
    using FnCompress = size_t (*)(void*, size_t, const void*, size_t, int);
    using FnCompressBound = size_t (*)(size_t);
    HMODULE h = GetModuleHandleA("libzstd.dll");
    if (!h) h = LoadLibraryA("C:\\Program Files\\Git\\ucrt64\\bin\\libzstd.dll");
    if (!h) return;
    auto fn_compress = reinterpret_cast<FnCompress>(reinterpret_cast<void*>(GetProcAddress(h, "ZSTD_compress")));
    auto fn_bound    = reinterpret_cast<FnCompressBound>(reinterpret_cast<void*>(GetProcAddress(h, "ZSTD_compressBound")));
    if (!fn_compress || !fn_bound) return;

    // 5000 lines, about 400 KB, which is more than three times ZSTD_DStreamOutSize
    std::string payload;
    for (int i = 0; i < 5000; ++i) {
        payload += "LINE_" + std::to_string(i) + "_0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\n";
    }
    std::vector<uint8_t> comp(fn_bound(payload.size()));
    size_t csz = fn_compress(comp.data(), comp.size(), payload.data(), payload.size(), 3);
    CHECK(csz > 0 && csz < 10000, "Compressed 400KB test payload to <10KB");

    const std::string zst_path = "test_flush.zst";
    {
        std::ofstream out(zst_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(comp.data()), static_cast<std::streamsize>(csz));
    }

    auto reader = open_local_reader(zst_path);
    CHECK(reader && reader->is_open(), "Opened test_flush.zst");
    int count = 0;
    std::string line, last_line;
    while (reader && reader->next_line(line)) {
        count++;
        last_line = line;
    }
    reader.reset();
    std::remove(zst_path.c_str());
    CHECK(count == 5000, "ZstdLineReader read all 5000 lines without EOF truncation");
    CHECK(last_line.rfind("LINE_4999_", 0) == 0, "ZstdLineReader preserved final line 4999");

    // a .zst file made of two frames
    const std::string mf_path = "test_multiframe.zst";
    {
        std::ofstream out(mf_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(comp.data()), static_cast<std::streamsize>(csz));
        out.write(reinterpret_cast<const char*>(comp.data()), static_cast<std::streamsize>(csz));
    }
    auto mf_reader = open_local_reader(mf_path);
    int mf_count = 0;
    while (mf_reader && mf_reader->next_line(line)) mf_count++;
    mf_reader.reset();
    std::remove(mf_path.c_str());
    CHECK(mf_count == 10000, "ZstdLineReader read all 10000 lines across 2 concatenated zstd frames");
#endif
}

static void test_adversarial_parsers_and_security() {
    // 1. the PGN Mentor page: .pgn links to events, and HREF in capitals
    const std::string html = R"(
        <a HREF="players/Tal.zip">Tal</a>
        <a href="events/WijkaanZee2024.pgn">Wijk</a>
        <a href='openings/French.zip'>French</a>
    )";
    auto entries = parse_pgnmentor_html(html);
    CHECK(entries.size() == 3, "PGN Mentor HTML parses uppercase HREF= and events/*.pgn");
    bool found_event_pgn = false;
    for (const auto& e : entries) {
        if (e.name == "WijkaanZee2024.pgn" && e.category == "events" && !e.is_zip)
            found_event_pgn = true;
    }
    CHECK(found_event_pgn, "PGN Mentor discovers events/*.pgn with is_zip=false");

    // 2. a cloud evaluation with "depth" before "pvs" and no "line" in the first PV
    const std::string reordered =
        R"({"fen":"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq -","evals":[{"depth":20,"knodes":1000,"pvs":[{"cp":15,"line":"c7c5"}]},{"depth":42,"knodes":50000,"pvs":[{"cp":30,"line":"e7e5 g1f3"}]}]})";
    TrainingSampleCompact ev;
    CHECK(parse_lichess_eval_line(reordered, ev, 18), "Parsed eval JSONL with depth before pvs");
    CHECK(ev.eval_cp == -30 && move_to_uci(ev.best_move) == "e7e5",
          "Reordered eval JSONL picks depth=42 cp=-30 best=e7e5");

    const std::string no_line_first =
        R"({"fen":"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -","evals":[{"depth":30,"pvs":[{"cp":25},{"cp":10,"line":"d2d4"}]}]})";
    TrainingSampleCompact ev2;
    CHECK(parse_lichess_eval_line(no_line_first, ev2, 18), "Parsed eval JSONL without line in first PV");
    CHECK(ev2.eval_cp == 25 && ev2.best_move == MOVE_NONE,
          "Does not steal 'line' from second PV when first PV omits it");

    // 3. awkward PGN input: byte order mark, indented tag, castling written with zeros, an eval that is not a number
    const std::string pgn_edge =
        "\xEF\xBB\xBF[Event \"BOM Game\"]\n"
        "  [White \"A\"]\n"
        "[Black \"B\"]\n"
        "[Variant \"Standard\"]\n"
        "[Result \"1-0\"]\n\n"
        "1. e4 { [%eval NaN] } e5 2. Nf3 Nc6 3. Bc4 Bc5 4. 0-0+ Nf6 1-0\n\n"
        "[Event \"Variant Game\"]\n"
        "[Variant \"Chess960\"]\n"
        "[Result \"1-0\"]\n\n"
        "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 1-0\n";

    // the same with a set-up position in which the castling move gives check
    const std::string pgn_edge2 =
        "\xEF\xBB\xBF[Event \"BOM + 0-0+ Game\"]\n"
        "  [FEN \"4k2r/8/8/8/8/8/8/R3K2R w KQk - 0 1\"]\n"
        "[Variant \"Standard\"]\n"
        "[Result \"1-0\"]\n\n"
        "1. 0-0-0+ { [%eval NaN] } Ke7 2. Rhe1+ Kf6 1-0\n\n"
        "[Event \"Chess960 Game\"]\n"
        "[Variant \"Chess960\"]\n"
        "[Result \"1-0\"]\n\n"
        "1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 1-0\n";
    (void)pgn_edge;

    StringLineReader r_edge(pgn_edge2);
    PGNFilterConfig fcfg;
    fcfg.min_plies = 2;
    StreamStats estats;
    std::vector<StreamedGame> eacc;
    stream_pgn(r_edge, fcfg, estats, [&](const StreamedGame& g) {
        eacc.push_back(g);
        return true;
    });
    CHECK(estats.games_accepted == 1 && estats.parse_errors == 0,
          "BOM + leading space + 0-0-0+ parsed and Chess960 skipped");
    CHECK(eacc.size() == 1 && !eacc[0].has_eval_after[0],
          "NaN eval comment rejected cleanly");

    // figurines are read, and a game with German letters is left out ("Sf3" must not become f3)
    StringLineReader r_letters(
        "[Event \"Figurines\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. \u2658f3 \u265Ec6 3. \u2657b5 a6 1-0\n\n"
        "[Event \"German\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Sf3 Sc6 3. Lb5 a6 1-0\n");
    StreamStats lstats;
    std::vector<StreamedGame> lacc;
    stream_pgn(r_letters, fcfg, lstats, [&](const StreamedGame& g) { lacc.push_back(g); return true; });
    CHECK(lacc.size() == 1 && lacc[0].moves.size() == 6 && lstats.parse_errors == 1, "figurines read, German letters not misread");

    // 4. URLs with quotes or control characters are rejected
    CHECK(open_url_reader("https://example.com/a\" & echo pwned", false) == nullptr,
          "open_url_reader rejects URL containing double quote");
    CHECK(open_url_reader("file:///etc/passwd", false) == nullptr,
          "open_url_reader rejects non-http(s) scheme");

    // 5. reaching max_games in a PGN must not skip the JSONL files that follow
    const std::string dir = "test_pipe_mixed";
    std::filesystem::create_directories(dir);
    {
        std::ofstream p1(dir + "/01_games.pgn");
        p1 << "[Event \"G1\"]\n[Result \"1-0\"]\n\n1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O Be7 6. Re1 b5 1-0\n\n"
           << "[Event \"G2\"]\n[Result \"0-1\"]\n\n1. d4 d5 2. c4 e6 3. Nc3 Nf6 4. Bg5 Be7 5. e3 O-O 6. Nf3 h6 0-1\n";
        std::ofstream p2(dir + "/02_more.pgn");
        p2 << "[Event \"G3\"]\n[Result \"1-0\"]\n\n1. c4 e5 2. Nc3 Nf6 3. g3 d5 4. cxd5 Nxd5 5. Bg2 Nb6 6. Nf3 Nc6 1-0\n";
        std::ofstream j1(dir + "/03_evals.jsonl");
        j1 << R"({"fen":"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq -","evals":[{"depth":30,"pvs":[{"cp":20,"line":"e7e5"}]}]})" << "\n";
    }
    IngestConfig pcfg;
    pcfg.source = SourceSelector::LOCAL_PATH;
    pcfg.local_path = dir;
    pcfg.max_games = 1;
    pcfg.max_positions = 100;
    pcfg.pgn_filter.min_plies = 4;
    pcfg.pgn_filter.sample_min_ply = 2;
    pcfg.nnue_out = dir + "/tmp.rsnnue";
    pcfg.nnue_cfg.epochs = 1;
    auto rep = DataPipeline::run(pcfg, nullptr, false);
    CHECK(rep.pgn_stats.games_accepted == 1, "Pipeline respected max_games=1 across PGN files");
    CHECK(rep.eval_lines_accepted == 1, "Pipeline still processed JSONL eval file after max_games hit");
    CHECK(rep.files_processed == 2, "Pipeline skipped 02_more.pgn without opening it once max_games hit");
    std::filesystem::remove_all(dir);
}

// A trained ResNet gives the same answers after saving and loading, and a truncated file changes nothing.
static void test_resnet_save_load() {
    AZ::ResNet a(1, 16), b(1, 16);
    AZ::ReplayBuffer buf(32);
    Position pos;
    for (int i = 0; i < 16; ++i) {
        AZ::TrainingSample s;
        s.state = AZ::ResNet::encode_position(pos);
        s.policy_target.emplace_back(i, 1.0f);
        s.wdl_target = {1.0f, 0.0f, 0.0f};
        buf.push(std::move(s));
    }
    AZ::TrainerConfig cfg;
    cfg.batch_size = 16;
    AZ::Trainer trainer(a, buf, cfg);
    for (int i = 0; i < 10; ++i) trainer.train_step();
    const std::string path = (std::filesystem::temp_directory_path() / "rs_test_resnet.rsaz").string();
    CHECK(a.save(path) && b.load(path), "ResNet save and load");
    const float win = a.evaluate(pos).wdl.win;
    CHECK(std::abs(win - b.evaluate(pos).wdl.win) < 1e-6f, "a loaded ResNet answers like the saved one");
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 4);
    AZ::ResNet c(1, 16);
    const float fresh = c.evaluate(pos).wdl.win;
    CHECK(!c.load(path) && c.evaluate(pos).wdl.win == fresh, "a truncated ResNet file is refused");
    std::filesystem::remove(path);
}

int main() {
    Bitboards::init();
    Zobrist::init();
    Eval::init();

    std::cout << "Running Data Pipeline & Training Unit Tests...\n";
    std::cout << "Zstd backend: " << ZstdLineReader::backend_info() << "\n";

    test_polyglot_roundtrip();
    test_pgnmentor_html_parser();
    test_streaming_pgn_parser();
    test_lichess_eval_and_puzzle_parsers();
    test_book_builder();
    test_nnue_trainer();
    test_zstd_stream_flush_and_multiframe();
    test_adversarial_parsers_and_security();
    test_resnet_save_load();

    std::cout << "Results: " << g_passed << " passed, " << g_failed << " failed.\n";
    return (g_failed == 0) ? 0 : 1;
}

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "pipeline.hpp"
#include "../gpu/gpu_bridge.hpp"
#include "../book/polyglot.hpp"
#include "../eval/nnue.hpp"
#include "../eval/eval.hpp"
#include "../az/resnet.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>
#include <fstream>
#include <string>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#elif defined(__APPLE__)
#  include <sys/sysctl.h>
#  include <sys/types.h>
#endif

namespace fs = std::filesystem;

namespace rs::Data {

namespace {

WDL sample_to_wdl(const TrainingSampleCompact& s) {
    if (s.has_eval) {
        return Eval::score_to_wdl(Value(s.eval_cp), s.ply);
    }
    if (s.result_stm > 0.75f) return WDL{1.0f, 0.0f, 0.0f};
    if (s.result_stm < 0.25f) return WDL{0.0f, 0.0f, 1.0f};
    return WDL{0.0f, 1.0f, 0.0f};
}

EvalLineOptions eval_line_options(const IngestConfig& cfg) {
    EvalLineOptions o;
    o.min_depth = cfg.min_eval_depth;
    o.pv_plies  = std::max(0, cfg.pv_plies);
    o.pv_lines  = std::clamp(cfg.pv_lines, 1, 5);
    o.pv_keep   = std::clamp(cfg.pv_keep, 0.0, 1.0);
    return o;
}

// Reads Lichess evaluations (JSONL) with several threads. One thread reads the lines, which includes decompression
// and download, and the workers parse and pack chunks of them. The results are appended strictly in input order, so
// positions, counters and the place where max_positions cuts off are the same as with a single thread.
void parallel_eval_ingest(ILineReader& reader, int workers, const IngestConfig& cfg, size_t max_positions, bool pack_now,
                          std::vector<PackedSample>& packed,
                          std::vector<TrainingSampleCompact>& samples,
                          IngestReport& report) {
    constexpr size_t CHUNK = 8192;
    const EvalLineOptions eval_opt = eval_line_options(cfg);
    struct Chunk { uint64_t seq = 0; std::vector<std::string> lines; };
    struct Item  { uint32_t line = 0; uint32_t n = 0; uint32_t n_pos = 0; };   // one accepted line
    struct Result {
        size_t n_lines = 0;
        std::vector<Item> items;
        std::vector<PackedSample> packs;            // with pack_now: `n` per item (the positions that could be packed)
        std::vector<TrainingSampleCompact> raws;    // without pack_now: `n` per item
    };

    std::mutex m;
    std::condition_variable cv_queue, cv_space, cv_result;
    std::deque<Chunk> queue;
    std::map<uint64_t, Result> results;
    bool reader_done = false, stop = false;
    const size_t max_queue = size_t(workers) * 2;
    const size_t max_ahead = size_t(workers) * 4;   // limits the chunks that are finished but not consumed yet
    uint64_t consumed_seq = 0;
    int workers_alive = workers;

    std::thread rd([&] {
        uint64_t seq = 0;
        for (;;) {
            Chunk c;
            c.seq = seq++;
            c.lines.reserve(CHUNK);
            std::string line;
            while (c.lines.size() < CHUNK && reader.next_line(line)) c.lines.push_back(std::move(line));
            const bool eof = c.lines.size() < CHUNK;
            std::unique_lock<std::mutex> lk(m);
            cv_space.wait(lk, [&] { return stop || queue.size() < max_queue; });
            if (stop) break;
            if (!c.lines.empty()) queue.push_back(std::move(c));
            if (eof) break;
            lk.unlock();
            cv_queue.notify_one();
        }
        std::lock_guard<std::mutex> lk(m);
        reader_done = true;
        cv_queue.notify_all();
    });

    std::vector<std::thread> pool;
    for (int w = 0; w < workers; ++w) {
        pool.emplace_back([&] {
            struct Exit {   // tells the consumer when the last worker is gone
                std::mutex& m; int& alive; std::condition_variable& cv;
                ~Exit() { { std::lock_guard<std::mutex> lk(m); --alive; } cv.notify_all(); }
            } on_exit{m, workers_alive, cv_result};
            Position pos;
            for (;;) {
                Chunk c;
                {
                    std::unique_lock<std::mutex> lk(m);
                    cv_queue.wait(lk, [&] {
                        return stop || (!queue.empty() && queue.front().seq < consumed_seq + max_ahead)
                            || (reader_done && queue.empty());
                    });
                    if (stop || queue.empty()) return;
                    c = std::move(queue.front());
                    queue.pop_front();
                }
                cv_space.notify_one();
                Result r;
                r.n_lines = c.lines.size();
                std::vector<TrainingSampleCompact> line_samples;
                PackedSample ps;
                for (size_t i = 0; i < c.lines.size(); ++i) {
                    line_samples.clear();
                    const size_t got = parse_lichess_eval_line_multi(c.lines[i], line_samples, eval_opt);
                    if (got == 0) continue;
                    Item it;
                    it.line = uint32_t(i);
                    it.n_pos = uint32_t(got);
                    for (auto& s : line_samples) {
                        if (pack_now) {
                            if (pos.set_fen(s.fen) && pack_sample(pos, s, cfg.nnue_cfg, ps)) {
                                r.packs.push_back(ps);
                                ++it.n;
                            }
                        } else {
                            r.raws.push_back(std::move(s));
                            ++it.n;
                        }
                    }
                    r.items.push_back(it);
                }
                {
                    std::lock_guard<std::mutex> lk(m);
                    results.emplace(c.seq, std::move(r));
                }
                cv_result.notify_one();
            }
        });
    }

    // consume the results in order
    for (;;) {
        Result r;
        {
            std::unique_lock<std::mutex> lk(m);
            cv_result.wait(lk, [&] { return results.count(consumed_seq) > 0 || workers_alive == 0; });
            auto it = results.find(consumed_seq);
            if (it == results.end()) break;   // all workers have finished and the input is exhausted
            r = std::move(it->second);
            results.erase(it);
            ++consumed_seq;
        }
        cv_queue.notify_all();   // workers may be waiting because they were too far ahead

        bool cap_hit = false;
        size_t p = 0;
        for (size_t k = 0; k < r.items.size() && !cap_hit; ++k) {
            const Item& it = r.items[k];
            report.eval_lines_accepted++;
            report.eval_positions += it.n_pos;
            for (uint32_t j = 0; j < it.n; ++j, ++p) {
                if (pack_now) packed.push_back(r.packs[p]);
                else          samples.push_back(std::move(r.raws[p]));
                const size_t count = pack_now ? packed.size() : samples.size();
                if (max_positions > 0 && count >= max_positions) {
                    report.eval_lines_read += it.line + 1;
                    cap_hit = true;
                    break;
                }
            }
        }
        if (cap_hit) break;
        report.eval_lines_read += r.n_lines;
    }

    {
        std::lock_guard<std::mutex> lk(m);
        stop = true;
    }
    cv_queue.notify_all();
    cv_space.notify_all();
    for (auto& t : pool) if (t.joinable()) t.join();
    rd.join();
}

// Memory that can be used without swapping, in bytes (0 = unknown)
uint64_t available_memory_bytes() {
#if defined(_WIN32)
    MEMORYSTATUSEX st;
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st)) return uint64_t(st.ullAvailPhys);
    return 0;
#elif defined(__APPLE__)
    // macOS has no simple "available" figure, so use half of the installed memory
    uint64_t total = 0;
    size_t len = sizeof(total);
    if (sysctlbyname("hw.memsize", &total, &len, nullptr, 0) == 0) return total / 2;
    return 0;
#else
    std::ifstream in("/proc/meminfo");
    std::string key;
    uint64_t kb = 0;
    std::string unit;
    while (in >> key >> kb >> unit)
        if (key == "MemAvailable:") return kb * 1024;
    return 0;
#endif
}

} // anonymous namespace

IngestReport DataPipeline::run(const IngestConfig& cfg,
                               AZ::ReplayBuffer* az_buffer,
                               bool verbose) {
    IngestReport report;

    // 1. find the input files
    std::vector<DatasetEntry> entries;
    auto append = [&](std::vector<DatasetEntry> v, size_t cap) {
        if (cap > 0 && v.size() > cap) v.resize(cap);
        for (auto& e : v) entries.push_back(std::move(e));
    };

    switch (cfg.source) {
        case SourceSelector::PGNMENTOR:
            append(discover_pgnmentor(cfg.filter), cfg.max_files);
            break;
        case SourceSelector::LICHESS_STANDARD:
            append(discover_lichess_standard(cfg.filter), cfg.max_files);
            break;
        case SourceSelector::LICHESS_BROADCAST:
            append(discover_lichess_broadcast(cfg.filter), cfg.max_files);
            break;
        case SourceSelector::LICHESS_EVAL:
            entries.push_back(lichess_eval_entry());
            break;
        case SourceSelector::LICHESS_PUZZLE:
            entries.push_back(lichess_puzzle_entry());
            break;
        case SourceSelector::LOCAL_PATH:
            append(discover_local(cfg.local_path), cfg.max_files);
            break;
        case SourceSelector::ALL: {
            size_t per_src = (cfg.max_files > 0) ? cfg.max_files : 0;
            append(discover_pgnmentor(cfg.filter), per_src);
            append(discover_lichess_broadcast(cfg.filter), per_src);
            append(discover_lichess_standard(cfg.filter), per_src);
            entries.push_back(lichess_eval_entry());
            entries.push_back(lichess_puzzle_entry());
            break;
        }
    }

    report.files_discovered = entries.size();
    if (verbose) {
        std::cout << "info string DataPipeline: discovered " << entries.size()
                  << " dataset source(s) [zstd=" << ZstdLineReader::backend_info() << "]" << std::endl;
    }

    if (entries.empty()) return report;

    const bool want_book = !cfg.book_out.empty();
    const bool want_nnue = !cfg.nnue_out.empty();
    const bool want_az   = !cfg.az_out.empty();
    const bool want_pos  = want_nnue || want_az;

    BookBuilder book_builder(cfg.book_cfg);
    std::vector<TrainingSampleCompact> samples;

    // When only a net is trained, every position is packed into 32 bytes as soon as it is read, so no FEN strings
    // pile up (80M positions take about 2.5 GB instead of 24 GB). Training the ResNet needs FENs and best moves, so
    // it keeps the unpacked samples.
    const bool pack_now = want_nnue && !want_az;

    // Never ask for more positions than fit in the free memory. A packed sample takes 32 bytes; about 30% of the free
    // memory is left for the trainer and the rest of the system.
    size_t max_positions = cfg.max_positions;
    if (pack_now) {
        const uint64_t avail = available_memory_bytes();
        if (avail > 0) {
            const uint64_t reserve = 1024ull * 1024 * 1024;   // for the trainer's weights and buffers and the system
            const uint64_t usable = avail > reserve ? (avail - reserve) * 7 / 10 : 0;
            const size_t fit = size_t(usable / sizeof(PackedSample));
            if (max_positions == 0 || max_positions > fit) {
                if (verbose)
                    std::cout << "info string Free memory " << (avail >> 20) << " MB: limiting max_positions to "
                              << fit << (max_positions ? " (asked " + std::to_string(max_positions) + ")" : std::string(" (unlimited asked)"))
                              << std::endl;
                max_positions = std::max<size_t>(fit, 1000);
            }
        }
    }
    std::vector<PackedSample> packed;
    if (pack_now) {
        // Reserve only what the user asked for. A limit derived from the free memory can be far larger than the data
        // file, and reserving it would commit gigabytes for nothing.
        if (cfg.max_positions > 0 && max_positions <= 2000000000ull)
            packed.reserve(std::min(cfg.max_positions, max_positions));
    } else if (want_pos && max_positions > 0) {
        samples.reserve(std::min<size_t>(max_positions, 200000));
    }
    Position pack_pos;
    PackedSample pack_tmp;
    auto pos_count = [&]() -> size_t { return pack_now ? packed.size() : samples.size(); };
    // moves the samples [from, end) into the packed store
    auto pack_tail = [&](size_t from) {
        if (!pack_now) return;
        for (size_t i = from; i < samples.size(); ++i) {
            if (max_positions > 0 && packed.size() >= max_positions) break;
            if (pack_pos.set_fen(samples[i].fen) &&
                pack_sample(pack_pos, samples[i], cfg.nnue_cfg, pack_tmp))
                packed.push_back(pack_tmp);
        }
        samples.resize(from);
    };

    std::error_code ec;
    bool created_cache = false;

    // 2. read the files
    for (size_t idx = 0; idx < entries.size(); ++idx) {
        const auto& e = entries[idx];
        const bool is_eval_or_puzzle = (e.kind == DatasetKind::LICHESS_CLOUD_EVAL ||
                                        e.kind == DatasetKind::LOCAL_EVAL_JSONL ||
                                        e.kind == DatasetKind::LICHESS_PUZZLE_CSV ||
                                        e.kind == DatasetKind::LOCAL_PUZZLE_CSV);
        const bool games_full = (cfg.max_games > 0 && report.pgn_stats.games_accepted >= cfg.max_games);
        const bool pos_full   = (!want_pos || (max_positions > 0 && pos_count() >= max_positions));

        // skip files whose limits are already reached, without opening a download
        if (is_eval_or_puzzle) {
            if (pos_full) continue;
        } else {
            if (games_full) continue;
            if (!want_book && pos_full) continue;
        }

        if (verbose) {
            std::cout << "info string [" << (idx + 1) << "/" << entries.size() << "] Processing "
                      << e.name << " (" << e.category << ")..." << std::endl;
        }

        std::unique_ptr<ILineReader> reader;
        std::string temp_zip_path;

        if (!e.is_remote) {
            reader = open_local_reader(e.url_or_path);
        } else if (e.is_zip) {
            if (!fs::exists(cfg.cache_dir, ec)) {
                fs::create_directories(cfg.cache_dir, ec);
                created_cache = true;
            }
            temp_zip_path = (fs::path(cfg.cache_dir) / e.name).string();
            if (!fs::exists(temp_zip_path, ec) || fs::file_size(temp_zip_path, ec) == 0) {
                if (!http_download_file(e.url_or_path, temp_zip_path)) {
                    report.files_failed++;
                    if (verbose)
                        std::cout << "info string Failed to download " << e.url_or_path << std::endl;
                    continue;
                }
            }
            reader = open_local_reader(temp_zip_path);
        } else {
            reader = open_url_reader(e.url_or_path, e.is_zst);
        }

        if (!reader || !reader->is_open()) {
            report.files_failed++;
            if (verbose)
                std::cout << "info string Failed to open stream for " << e.name << std::endl;
            continue;
        }

        report.files_processed++;

        if (e.kind == DatasetKind::LICHESS_CLOUD_EVAL || e.kind == DatasetKind::LOCAL_EVAL_JSONL) {
            const int ingest_threads = want_pos ? nnue_thread_count(cfg.nnue_cfg.threads) : 1;
            if (ingest_threads > 1) {
                parallel_eval_ingest(*reader, ingest_threads, cfg, max_positions, pack_now, packed, samples, report);
            } else {
                std::string line;
                const EvalLineOptions eval_opt = eval_line_options(cfg);
                while (reader->next_line(line)) {
                    report.eval_lines_read++;
                    const size_t before = samples.size();
                    const size_t got = parse_lichess_eval_line_multi(line, samples, eval_opt);
                    if (got > 0) {
                        report.eval_lines_accepted++;
                        report.eval_positions += got;
                        if (!want_pos) {
                            samples.resize(before);
                        } else if (pack_now) {
                            pack_tail(before);
                            if (max_positions > 0 && packed.size() >= max_positions) break;
                        } else if (max_positions > 0 && samples.size() >= max_positions) {
                            samples.resize(max_positions);
                            break;
                        }
                    }
                }
            }
        } else if (e.kind == DatasetKind::LICHESS_PUZZLE_CSV || e.kind == DatasetKind::LOCAL_PUZZLE_CSV) {
            std::string line;
            while (reader->next_line(line)) {
                size_t before = samples.size();
                size_t n = parse_lichess_puzzle_line(line, samples, cfg.min_puzzle_rating);
                if (n > 0) {
                    report.puzzle_lines_accepted++;
                    if (!want_pos) {
                        samples.resize(before);
                    } else if (pack_now) {
                        pack_tail(before);
                        if (max_positions > 0 && packed.size() >= max_positions) break;
                    } else if (max_positions > 0 && samples.size() >= max_positions) {
                        samples.resize(max_positions);
                        break;
                    }
                }
            }
        } else {
            // PGN from PGN Mentor, Lichess or a local file
            PGNFilterConfig local_filter = cfg.pgn_filter;
            if (cfg.max_games > 0) {
                local_filter.max_games = cfg.max_games - report.pgn_stats.games_accepted;
            }
            // games from PGN Mentor often have no Elo tags
            if (e.kind == DatasetKind::PGNMENTOR_ZIP || e.kind == DatasetKind::PGNMENTOR_PGN) {
                local_filter.allow_missing_elo = true;
            }

            StreamStats file_stats;
            stream_pgn(*reader, local_filter, file_stats, [&](const StreamedGame& g) -> bool {
                if (want_book) {
                    book_builder.add_game(g);
                }
                if (want_pos) {
                    if (max_positions == 0 || pos_count() < max_positions) {
                        size_t before = samples.size();
                        size_t cap = max_positions;
                        if (pack_now && cap > 0) cap = cap - packed.size();   // `samples` is empty in this case
                        size_t added = extract_positions_from_game(g, local_filter, samples, cap);
                        report.pgn_stats.positions_extracted += added;
                        pack_tail(before);
                    }
                }
                if (max_positions > 0 && pos_count() >= max_positions && !want_book)
                    return false;
                return true;
            });

            report.pgn_stats.games_seen          += file_stats.games_seen;
            report.pgn_stats.games_accepted      += file_stats.games_accepted;
            report.pgn_stats.games_skipped_elo   += file_stats.games_skipped_elo;
            report.pgn_stats.games_skipped_short += file_stats.games_skipped_short;
            report.pgn_stats.eval_annotations    += file_stats.eval_annotations;
            report.pgn_stats.parse_errors        += file_stats.parse_errors;
        }

        reader.reset();
        if (!temp_zip_path.empty() && !cfg.keep_cache) {
            fs::remove(temp_zip_path, ec);
        }
    }

    if (created_cache && !cfg.keep_cache) {
        fs::remove(cfg.cache_dir, ec);
    }

    report.total_positions = pos_count();
    if (verbose) {
        std::cout << "info string Ingestion complete: games_accepted=" << report.pgn_stats.games_accepted
                  << " eval_lines=" << report.eval_lines_accepted
                  << " eval_lines_read=" << report.eval_lines_read
                  << " eval_positions=" << report.eval_positions
                  << " puzzle_lines=" << report.puzzle_lines_accepted
                  << " positions=" << report.total_positions;
        if (pack_now)
            std::cout << " packed_mb=" << (packed.size() * sizeof(PackedSample)) / (1024 * 1024);
        std::cout << std::endl;
    }

    // 3. build and save the opening book
    if (want_book) {
        size_t count = 0;
        if (book_builder.save(cfg.book_out, &count)) {
            report.book_saved = true;
            report.book_entries_saved = count;
            Book::global_book().load(cfg.book_out);
            if (verbose) {
                std::cout << "info string Saved & loaded Polyglot book: " << cfg.book_out
                          << " (" << count << " entries from " << book_builder.games_added()
                          << " games)" << std::endl;
            }
        } else if (verbose) {
            std::cout << "info string Book builder produced 0 qualifying entries (try lowering min_book_games)"
                      << std::endl;
        }
    }

    // 4. train and export the NNUE
    if (want_nnue && pos_count() > 0) {
        NNUETrainer trainer;
        const int want_dim = cfg.nnue_cfg.ft_dim;
        if (cfg.nnue_cfg.warm_start) {
            // sort the neurons that use threat inputs most to the front, so the limit keeps them (the output does not
            // change)
            if (cfg.nnue_cfg.threat_cols > 0) NNUE::global_network().sort_neurons_by_threats();
            trainer.load_from_network(NNUE::global_network(), true, cfg.nnue_cfg.seed);
            if (want_dim > trainer.ft_dim()) {
                trainer.widen_to(want_dim, cfg.nnue_cfg.seed);
                if (verbose)
                    std::cout << "info string NNUE widened to ft_dim=" << trainer.ft_dim()
                              << " (starting network kept unchanged)" << std::endl;
            } else if (want_dim > 0 && want_dim < trainer.ft_dim() && verbose) {
                std::cout << "info string NNUE ft_dim " << want_dim << " is smaller than the starting network ("
                          << trainer.ft_dim() << "); keeping " << trainer.ft_dim() << ". Use scratch to train a narrower net."
                          << std::endl;
            }
        } else {
            if (want_dim > 0) trainer.set_ft_dim(want_dim);
            trainer.init_random(cfg.nnue_cfg.seed);
        }
        if (cfg.nnue_cfg.threats && !trainer.has_threats()) {
            trainer.enable_threats();
            if (verbose)
                std::cout << "info string NNUE threat inputs added (" << NNUE::THREAT_DIM << " rows, start at 0)" << std::endl;
        }
        if (cfg.nnue_cfg.threat_cols > 0 && trainer.has_threats()) {
            trainer.limit_threat_cols(cfg.nnue_cfg.threat_cols);
            if (verbose && trainer.threat_cols())
                std::cout << "info string NNUE threat rows limited to the first " << trainer.threat_cols() << " neurons" << std::endl;
        }
        if (cfg.nnue_cfg.out_buckets && trainer.heads() == 1) {
            trainer.enable_buckets();
            if (verbose)
                std::cout << "info string NNUE output buckets added (" << NNUE::OUT_BUCKETS << " heads, copies of the current one)" << std::endl;
        }
        if (cfg.nnue_cfg.squares) trainer.enable_squares();
        if (verbose)
            std::cout << "info string NNUE ft_dim=" << trainer.ft_dim() << (trainer.has_threats() ? " +threats" : "")
                      << (trainer.has_squares() ? " +squares" : "")
                      << (trainer.heads() > 1 ? " +buckets" : "") << (cfg.nnue_cfg.freeze_ft ? " (heads only)" : "") << std::endl;

        if (!cfg.pack_out.empty()) {   // for the GPU trainer: write the positions and train nothing here
            if (!pack_now) {
                std::cout << "info string pack_out needs a run that only trains NNUE (no az)" << std::endl;
                return report;
            }
            const size_t n = packed.size();
            const bool ok = GPU::write_pack(cfg.pack_out, packed, cfg.nnue_cfg.seed);
            std::cout << "info string pack_out " << (ok ? "wrote " : "FAILED ") << n << " positions to " << cfg.pack_out
                      << " (" << (n * sizeof(PackedSample) >> 20) << " MB)" << std::endl;
            return report;
        }
        NNUETrainConfig tcfg = cfg.nnue_cfg;
        tcfg.release_samples = !want_az;   // the ResNet training below still needs the FENs
        report.nnue_summary = pack_now ? trainer.train_packed(packed, tcfg, verbose)
                                       : trainer.train(samples, tcfg, verbose);
        std::vector<PackedSample>().swap(packed);
        trainer.export_to_network(NNUE::global_network());

        if (NNUE::global_network().save(cfg.nnue_out)) {
            report.nnue_saved = true;
            if (verbose) {
                std::cout << "info string Saved & activated trained NNUE: " << cfg.nnue_out
                          << " (val_loss " << report.nnue_summary.initial_val_loss
                          << " -> " << report.nnue_summary.final_val_loss << ")" << std::endl;
            }
        }
    }

    // 5. supervised training of the ResNet
    if (want_az && !samples.empty()) {
        AZ::ReplayBuffer local_buf(std::max<size_t>(samples.size(), 1024));
        AZ::ReplayBuffer& buf = az_buffer ? *az_buffer : local_buf;

        Position pos;
        size_t pushed = 0;
        for (const auto& s : samples) {
            if (s.best_move == MOVE_NONE) continue;
            if (!pos.set_fen(s.fen)) continue;

            AZ::TrainingSample ts;
            ts.state = AZ::ResNet::encode_position(pos);
            int action = AZ::ResNet::move_to_action_index(s.best_move, pos.side_to_move());
            ts.policy_target.emplace_back(action, 1.0f);
            ts.wdl_target = sample_to_wdl(s);
            buf.push(std::move(ts));
            pushed++;
        }

        if (pushed > 0) {
            AZ::TrainerConfig tcfg;
            tcfg.optimizer     = AZ::OptimizerType::ADAM;
            tcfg.learning_rate = cfg.az_lr;
            tcfg.batch_size    = cfg.az_batch_size;
            AZ::Trainer az_trainer(AZ::global_resnet(), buf, tcfg);

            for (int step = 1; step <= cfg.az_steps; ++step) {
                auto loss = az_trainer.train_step();
                if (step == 1) report.az_initial_loss = loss.total_loss;
                report.az_final_loss = loss.total_loss;
                if (verbose && (step == 1 || step == cfg.az_steps || step % 5 == 0)) {
                    std::cout << "info string AZ Supervised step " << step << "/" << cfg.az_steps
                              << " total=" << loss.total_loss
                              << " policy=" << loss.policy_loss
                              << " value=" << loss.value_loss << std::endl;
                }
            }

            if (AZ::global_resnet().save(cfg.az_out)) {
                report.az_saved = true;
                if (verbose) {
                    std::cout << "info string Saved trained AlphaZero ResNet: " << cfg.az_out << std::endl;
                }
            }
        }
    }

    return report;
}

} // namespace rs::Data

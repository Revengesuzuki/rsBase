// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once

#include "../core/types.hpp"
#include "../core/position.hpp"
#include "nnue_threats.hpp"
#include "../core/tt.hpp"

#include <cstring>
#include <array>
#include <vector>
#include <filesystem>
#include <string>
#include <cstdint>

namespace rs::Data {
class NNUETrainer;
}

namespace rs::NNUE {

// Dimensions of the HalfKAv2_hm net
constexpr int KING_BUCKETS = 32;            // 8 ranks x files a-d, because the board is mirrored
constexpr int PIECE_PLANES = 11;            // 5 own pieces + 5 enemy pieces + the enemy king (the own king is in the
                                            // bucket)
constexpr int INPUT_DIM    = KING_BUCKETS * 64 * PIECE_PLANES; // 22528 features
constexpr int FT_DIM       = 256;           // default width of the feature transformer (built-in net and v1 files)
constexpr int MAX_FT_DIM   = 1024;          // widest feature transformer supported; the width is read from the file
constexpr int L1_DIM       = 32;            // first hidden layer
constexpr int L2_DIM       = 32;            // second hidden layer
constexpr int PSQT_BUCKETS = 8;             // PSQT buckets by material
constexpr int OUT_BUCKETS  = 8;             // output heads, selected by the same buckets as the PSQT

struct alignas(64) Accumulator {
    int16_t accumulation[COLOR_NB][MAX_FT_DIM];
    int32_t psqt[COLOR_NB][PSQT_BUCKETS];
    bool    computed[COLOR_NB] = {false, false};
    bool    threats_included = false;   // the threat inputs are already added in (done by AccumulatorStack)
    // Set by AccumulatorStack::top() for threat nets. Instead of writing base + threats into `accumulation` it points
    // to the two parts, and evaluate() adds them while reading (the first thr_cols neurons; the rest is base only).
    // psqt holds the sum. nullptr means that `accumulation` is used.
    const int16_t* split_base[COLOR_NB] = {nullptr, nullptr};
    const int16_t* split_thr[COLOR_NB]  = {nullptr, nullptr};
    int            split_cols = 0;
};

// The threat part of one ply (only for nets with threat inputs): the sum of the active threat rows per side, and what
// every piece attacks or defends (att[s] = the attacks of the piece on s & occupied squares). To get to another ply,
// only the attacker/target pairs that differ are added or removed: those of squares whose piece changed, and those
// that appeared or disappeared because a line opened or closed. A full list of pairs is never built.
struct alignas(64) ThreatAccumulator {
    int16_t  acc[COLOR_NB][MAX_FT_DIM];
    int32_t  psqt[COLOR_NB][PSQT_BUCKETS];
    Bitboard att[SQUARE_NB];           // 0 for empty squares
    Bitboard by_color[COLOR_NB];
    Bitboard by_type[PIECE_TYPE_NB];   // together with by_color: gives the squares whose piece differs between two plies
    uint8_t  pc[SQUARE_NB];            // the piece on every square
    int      n = 0;                    // number of attacker/target pairs, of which only the first MAX_THREAT_FEATS count
    bool     mirrored[COLOR_NB] = {false, false};   // king on files e-h, which decides the orientation of the inputs
    bool     valid = false;
};

class Network;

// A "Finny table": for each thread and king square, the accumulator computed last and the pieces it was computed for.
// A refresh (after the king changed its bucket or side) then applies only the pieces that differ from that position.
// The sums are integers, so the result is identical to a full refresh.
struct AccumulatorCacheEntry {
    alignas(64) int16_t acc[MAX_FT_DIM];
    int32_t  psqt[PSQT_BUCKETS];
    Bitboard by_piece[PIECE_NB];
    bool     valid = false;
};
struct AccumulatorCache {
    AccumulatorCacheEntry entry[COLOR_NB][SQUARE_NB];
    uint32_t generation = 0;   // generation of the network weights that this cache belongs to
};

class Network {
public:
    Network();

    void init_default_weights();
    bool load(const std::filesystem::path& path);   // not a string: Windows opens those in the ANSI code page
    bool save(const std::string& path) const;
    bool is_external() const { return external_loaded_; }

    // Width of the feature transformer of the loaded net (256 for the built-in net and v1 files)
    int  ft_dim() const { return ft_dim_; }
    static bool valid_ft_dim(int d) { return d >= 64 && d <= MAX_FT_DIM && d % 64 == 0; }
    // Switches to an all-zero network of width d without threat inputs. The trainer does this before exporting.
    void reset_to_dim(int d);
    // Nets trained with threat inputs (nnue_threats.hpp) carry THREAT_DIM extra rows in the feature transformer.
    bool has_threats() const { return !threat_weights_.empty(); }
    // Output buckets: true when the net has OUT_BUCKETS separate heads. enable_buckets() copies the single head to
    // every bucket, which does not change the output, so that a trainer can then let the heads specialize.
    bool has_buckets() const { return buckets_; }
    void enable_buckets();
    // Squares: layer 2 gets, next to the clipped layer 1 outputs c, the inputs t * t / 128, where t is the layer 1 sum
    // / 64 within +-127. That lets it tell a sum far below zero from one just below, where the clipped output is 0.
    bool has_squares() const { return squares_; }
    // Threat rows reach only the neurons [0, threat_cols()), see prepare_threats().
    int threat_cols() const { return threat_cols_; }
    void sort_neurons_by_threats();
    // Copies base to comb for the neurons that the threat rows do not reach.
    void copy_tail(const Accumulator& base, Accumulator& comb, Color c) const {
        if (threat_cols_ < ft_dim_)
            std::memcpy(comb.accumulation[c] + threat_cols_, base.accumulation[c] + threat_cols_,
                        sizeof(int16_t) * size_t(ft_dim_ - threat_cols_));
    }
    void enable_threats();   // adds threat rows of zeros, so the output does not change

    // Index of a HalfKAv2_hm feature, with horizontal mirroring
    static int make_index(Color perspective, Square ksq, Square sq, Piece pc);
    static bool needs_refresh(Color perspective, Square old_ksq, Square new_ksq);

    // Computes one perspective from scratch.
    void refresh_accumulator(const Position& pos, Accumulator& acc, Color perspective) const;
    // The same through the per-thread cache: an identical result with much less work after the first visit
    void refresh_accumulator(const Position& pos, Accumulator& acc, Color perspective, AccumulatorCache& cache) const;

    template<class W>
    void apply_update_rows(const W* rows, Square ksq, const Accumulator& prev, Accumulator& next, const DirtyPiece& dp,
                           Color perspective) const;
    template<class W>
    void refresh_cached(const W* rows, const Position& pos, AccumulatorCacheEntry& e, Color perspective, Square ksq) const;
    // Incremental update from the DirtyPiece in Position's StateInfo
    void update_accumulator(const Position& pos, const Accumulator& prev, Accumulator& next,
                            const DirtyPiece& dp, Color perspective, AccumulatorCache* cache = nullptr) const;
    // The same without the refresh check. ksq is the king square of this perspective after the move, and the caller
    // knows that the move needs no refresh (used by the lazy AccumulatorStack).
    void apply_update(Square ksq, const Accumulator& prev, Accumulator& next, const DirtyPiece& dp, Color perspective) const;
    // True when the move changes the king bucket or the mirroring of this perspective, so the accumulator must be
    // rebuilt.
    static bool move_needs_refresh(const DirtyPiece& dp, Color perspective);

    // Evaluates an accumulator, in centipawns
    Value evaluate(const Position& pos, const Accumulator& acc) const;

    // The threat part of a position, computed from scratch or from the state of another ply by adding and removing
    // the inputs that differ. The integer sums are exact either way. comb (optional) receives base + the threat part
    // in the same pass, which is the accumulator the evaluation uses.
    void threat_refresh(const Position& pos, ThreatAccumulator& ta, const Accumulator* base = nullptr,
                        Accumulator* comb = nullptr) const;
    void threat_update(const Position& pos, const ThreatAccumulator& from, ThreatAccumulator& to,
                       const Accumulator* base = nullptr, Accumulator* comb = nullptr) const;

    // Convenience version that computes both perspectives from scratch
    Value evaluate(const Position& pos) const;
    // Rebuilds the input-major copy of the L1 weights for the sparse L1 pass and the int8 copy of the feature
    // transformer. Must be called after the weights change (load, default weights, reset, trainer export); until then the dense pass is used.
    void prepare_sparse();

private:
    friend class ::rs::Data::NNUETrainer;

    // Feature transformer: INPUT_DIM -> ft_dim_, plus PSQT_BUCKETS
    // In large pages like the transposition table: an update reads rows from all over these 23 MB (at width 512).
    std::vector<int16_t, TableAllocator<int16_t>> ft_weights_; // [INPUT_DIM * ft_dim_]
    // The same rows as int8 when every weight fits (all nets so far), because an update then reads half the memory.
    // Empty otherwise. Rebuilt by prepare_sparse().
    std::vector<int8_t, TableAllocator<int8_t>> ft_w8_;
    alignas(64) int16_t  ft_biases_[MAX_FT_DIM];
    std::vector<int32_t> psqt_weights_; // [INPUT_DIM * PSQT_BUCKETS]
    // Threat input rows; empty for nets without threat inputs
    std::vector<int16_t> threat_weights_; // [THREAT_DIM * ft_dim_], each within +-THREAT_WEIGHT_MAX
    std::vector<int32_t> threat_psqt_;    // [THREAT_DIM * PSQT_BUCKETS]
    // The same rows as int8 (|w| <= 127, so they fit). The engine uses these because an update reads half the memory.
    // Rebuilt by prepare_sparse() and enable_threats() whenever threat_weights_ changes.
    std::vector<int8_t>  threat_w8_;      // [THREAT_DIM * threat_cols_], only the columns that the rows reach
    int                  threat_cols_ = 0;   // see threat_cols()
    void prepare_threats();
    void threat_rebuild_side(const Position& pos, ThreatAccumulator& ta, Color c, const Accumulator* base,
                             Accumulator* comb) const;
    const int8_t* threat_row(int f) const { return threat_w8_.data() + size_t(f) * size_t(threat_cols_); }

    // Output buckets ("layer stacks"): one L1 -> L2 -> output head per material bucket, selected by the same piece
    // count as the PSQT bucket, (pieces - 1) / 4. A net without them has one head, which is copied to all OUT_BUCKETS
    // slots.
    struct alignas(64) Head {
        // Layer 1: 2 * ft_dim_ -> L1_DIM
        alignas(64) int8_t   l1_weights_[L1_DIM][2 * MAX_FT_DIM];   // row r uses the columns [0, 2*ft_dim_)
        alignas(64) int32_t  l1_biases_[L1_DIM];
        // The same weights in input-major order, in groups of 4 inputs: l1_sparse_[g][o*4 + k] = l1_weights_[o][4g +
        // k]. Most clipped-ReLU outputs are 0, so L1 visits only the groups that are not all zero. The integer sums
        // are exact, so the result equals that of the dense pass.
        alignas(64) int8_t   l1_sparse_[2 * MAX_FT_DIM / 4][L1_DIM * 4];

        // Layer 2: L1_DIM -> L2_DIM
        alignas(64) int8_t   l2_weights_[L2_DIM][L1_DIM];
        alignas(64) int32_t  l2_biases_[L2_DIM];
        // The same weights in input-major order, like l1_sparse_, so that L2 is one pass over its 32 inputs instead
        // of 32 separate dot products. Filled by prepare_sparse(); the integer result is identical.
        alignas(64) int8_t   l2_t_[L1_DIM / 4][L2_DIM * 4];
        // Nets with squares: layer 2 also sees the square of each layer 1 sum, so it has L1_DIM more inputs.
        alignas(64) int8_t   sq_weights_[L2_DIM][L1_DIM];
        alignas(64) int8_t   sq_t_[L1_DIM / 4][L2_DIM * 4];

        // Output layer: L2_DIM -> 1
        alignas(64) int8_t   out_weights_[L2_DIM];
        int32_t              out_bias_ = 0;
    };
    Head heads_[OUT_BUCKETS];
    bool squares_ = false;   // sq_weights_ are used, see has_squares()
    bool buckets_ = false;   // the heads differ, and the file stores OUT_BUCKETS of them
    bool                 sparse_ready_ = false;
    bool                 l1_batch4_ = false;   // the L1 pass may add 4 groups as int16, set by prepare_sparse()
    bool l1_sums_fit_int16(int groups) const;
    uint32_t             generation_ = 1;   // incremented whenever the weights change, which invalidates AccumulatorCache
    void copy_head0_to_all();
    bool                 external_loaded_ = false;
    int                  ft_dim_ = FT_DIM;
};

// The network that all threads share
Network& global_network();

// Accumulators along the current search line, one stack per thread. It is lazy: push() only records the move, and the
// accumulator of a ply is computed when top(pos) asks for it, from the nearest computed ply below or from the
// position when a king move in between needs a refresh. Plies that are never evaluated (TT cutoffs, stored evals)
// cost nothing. The sums are integers, so the result is the same as with eager updates.
struct AccumulatorStack {
    static constexpr int SIZE = MAX_PLY + 8;
    std::array<Accumulator, SIZE> stack;
    std::array<DirtyPiece, SIZE> dirty;                 // the move that led to stack[i]
    std::array<std::array<Square, COLOR_NB>, SIZE> ksq; // the two king squares after that move
    std::array<std::array<bool, COLOR_NB>, SIZE> refresh;
    int ply = 0;
    AccumulatorCache cache;
    // threat part (only for nets with threat inputs)
    std::array<ThreatAccumulator, SIZE> threat;
    Accumulator combined;   // stack[ply] + threat[ply], returned by top() for nets with threat inputs

    void reset(const Position& pos);
    void push(const Position& pos, const DirtyPiece& dp);
    void pop() { if (ply > 0) ply--; }
    // The accumulator of the current ply, computed now if needed. pos is the current position.
    const Accumulator& top(const Position& pos);
private:
    void compute(const Position& pos, Color c);
};

} // namespace rs::NNUE

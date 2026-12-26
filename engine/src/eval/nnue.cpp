// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include <memory>
#include "nnue.hpp"
#include "simd.hpp"
#include <fstream>
#include <cstring>
#include <cmath>
#include <algorithm>

namespace rs::NNUE {

namespace {

constexpr uint32_t NNUE_MAGIC   = 0x52534E4E; // "RSNN"
constexpr uint32_t NNUE_VERSION_V1 = 1;   // fixed width of 256
constexpr uint32_t NNUE_VERSION    = 2;   // the header carries the feature transformer width
constexpr uint32_t NNUE_VERSION_V3 = 3;   // width and flags; flag 1: threat input rows follow the v2 blocks
constexpr uint32_t NNUE_FLAG_THREATS = 1;
constexpr uint32_t NNUE_FLAG_BUCKETS = 2;   // OUT_BUCKETS heads follow instead of a single one
constexpr uint32_t NNUE_FLAG_SQUARES = 4;   // each head has a second block of layer 2 weights, for the squares

// Squares as one side sees them: flipped for Black, and mirrored when its king is on files e-h
inline Square orient(Color perspective, Square ksq, Square s) {
    bool mirror = file_of(ksq) >= FILE_E;
    int sq = int(s);
    if (perspective == BLACK) sq ^= 56;
    if (mirror) sq ^= 7;
    return Square(sq);
}

inline int king_bucket(Color perspective, Square ksq) {
    Square osq = orient(perspective, ksq, ksq);
    // after the mirroring the file is 0..3, which gives 32 buckets
    return rank_of(osq) * 4 + file_of(osq);
}

// Piece-square tables from which the built-in net is initialized
constexpr int MG_PST[PIECE_TYPE_NB][64] = {
    {},
    // PAWN
    {  0,  0,  0,  0,  0,  0,  0,  0,
       5, 10, 10,-20,-20, 10, 10,  5,
       5, -5,-10,  0,  0,-10, -5,  5,
       0,  0,  0, 20, 20,  0,  0,  0,
       5,  5, 10, 25, 25, 10,  5,  5,
      10, 10, 20, 30, 30, 20, 10, 10,
      50, 50, 50, 50, 50, 50, 50, 50,
       0,  0,  0,  0,  0,  0,  0,  0 },
    // KNIGHT
    {-50,-40,-30,-30,-30,-30,-40,-50,
     -40,-20,  0,  5,  5,  0,-20,-40,
     -30,  5, 10, 15, 15, 10,  5,-30,
     -30,  0, 15, 20, 20, 15,  0,-30,
     -30,  5, 15, 20, 20, 15,  5,-30,
     -30,  0, 10, 15, 15, 10,  0,-30,
     -40,-20,  0,  0,  0,  0,-20,-40,
     -50,-40,-30,-30,-30,-30,-40,-50 },
    // BISHOP
    {-20,-10,-10,-10,-10,-10,-10,-20,
     -10,  5,  0,  0,  0,  0,  5,-10,
     -10, 10, 10, 10, 10, 10, 10,-10,
     -10,  0, 10, 10, 10, 10,  0,-10,
     -10,  5,  5, 10, 10,  5,  5,-10,
     -10,  0,  5, 10, 10,  5,  0,-10,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -20,-10,-10,-10,-10,-10,-10,-20 },
    // ROOK
    {  0,  0,  0,  5,  5,  0,  0,  0,
      -5,  0,  0,  0,  0,  0,  0, -5,
      -5,  0,  0,  0,  0,  0,  0, -5,
      -5,  0,  0,  0,  0,  0,  0, -5,
      -5,  0,  0,  0,  0,  0,  0, -5,
      -5,  0,  0,  0,  0,  0,  0, -5,
       5, 10, 10, 10, 10, 10, 10,  5,
       0,  0,  0,  0,  0,  0,  0,  0 },
    // QUEEN
    {-20,-10,-10, -5, -5,-10,-10,-20,
     -10,  0,  5,  0,  0,  0,  0,-10,
     -10,  5,  5,  5,  5,  5,  0,-10,
       0,  0,  5,  5,  5,  5,  0, -5,
      -5,  0,  5,  5,  5,  5,  0, -5,
     -10,  0,  5,  5,  5,  5,  0,-10,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -20,-10,-10, -5, -5,-10,-10,-20 },
    // KING
    { 20, 30, 10,  0,  0, 10, 30, 20,
      20, 20,  0,  0,  0,  0, 20, 20,
     -10,-20,-20,-20,-20,-20,-20,-10,
     -20,-30,-30,-40,-40,-30,-30,-20,
     -30,-40,-40,-50,-50,-40,-40,-30,
     -30,-40,-40,-50,-50,-40,-40,-30,
     -30,-40,-40,-50,-50,-40,-40,-30,
     -30,-40,-40,-50,-50,-40,-40,-30 }
};

constexpr int EG_PST[PIECE_TYPE_NB][64] = {
    {},
    // PAWN
    {  0,  0,  0,  0,  0,  0,  0,  0,
       5,  5,  5,  5,  5,  5,  5,  5,
      10, 10, 10, 10, 10, 10, 10, 10,
      20, 20, 20, 20, 20, 20, 20, 20,
      35, 35, 35, 35, 35, 35, 35, 35,
      55, 55, 55, 55, 55, 55, 55, 55,
      85, 85, 85, 85, 85, 85, 85, 85,
       0,  0,  0,  0,  0,  0,  0,  0 },
    // KNIGHT
    {-40,-30,-20,-20,-20,-20,-30,-40,
     -30,-10,  0,  0,  0,  0,-10,-30,
     -20,  0, 10, 15, 15, 10,  0,-20,
     -20,  0, 15, 20, 20, 15,  0,-20,
     -20,  0, 15, 20, 20, 15,  0,-20,
     -20,  0, 10, 15, 15, 10,  0,-20,
     -30,-10,  0,  0,  0,  0,-10,-30,
     -40,-30,-20,-20,-20,-20,-30,-40 },
    // BISHOP
    {-20,-10,-10,-10,-10,-10,-10,-20,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -10,  0,  5, 10, 10,  5,  0,-10,
     -10,  5,  5, 10, 10,  5,  5,-10,
     -10,  0, 10, 10, 10, 10,  0,-10,
     -10, 10, 10, 10, 10, 10, 10,-10,
     -10,  5,  0,  0,  0,  0,  5,-10,
     -20,-10,-10,-10,-10,-10,-10,-20 },
    // ROOK
    {  0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0,
       5,  5,  5,  5,  5,  5,  5,  5,
       5,  5,  5,  5,  5,  5,  5,  5,
      10, 10, 10, 10, 10, 10, 10, 10,
       5,  5,  5,  5,  5,  5,  5,  5 },
    // QUEEN
    {-20,-10,-10, -5, -5,-10,-10,-20,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -10,  0,  5,  5,  5,  5,  0,-10,
      -5,  0,  5,  5,  5,  5,  0, -5,
      -5,  0,  5,  5,  5,  5,  0, -5,
     -10,  0,  5,  5,  5,  5,  0,-10,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -20,-10,-10, -5, -5,-10,-10,-20 },
    // KING (endgame)
    {-50,-30,-30,-30,-30,-30,-30,-50,
     -30,-10,  0,  0,  0,  0,-10,-30,
     -30,  0, 15, 20, 20, 15,  0,-30,
     -30,  0, 20, 30, 30, 20,  0,-30,
     -30,  0, 20, 30, 30, 20,  0,-30,
     -30,  0, 15, 20, 20, 15,  0,-30,
     -30,-10,  0,  0,  0,  0,-10,-30,
     -50,-30,-30,-30,-30,-30,-30,-50 }
};

constexpr int MATERIAL_MG[PIECE_TYPE_NB] = {0, 100, 320, 335, 500, 950, 0};
constexpr int MATERIAL_EG[PIECE_TYPE_NB] = {0, 120, 310, 340, 530, 980, 0};

} // anonymous namespace

Network::Network() {
    psqt_weights_.resize(size_t(INPUT_DIM) * PSQT_BUCKETS, 0);
    init_default_weights();
}

void Network::reset_to_dim(int d) {
    if (!valid_ft_dim(d)) d = FT_DIM;
    ft_dim_ = d;
    ft_weights_.assign(size_t(INPUT_DIM) * size_t(d), int16_t(0));
    std::fill(psqt_weights_.begin(), psqt_weights_.end(), int32_t(0));
    std::memset(ft_biases_, 0, sizeof(ft_biases_));
    std::memset(static_cast<void*>(heads_), 0, sizeof(heads_));   // plain integer arrays only
    buckets_ = false;
    squares_ = false;
    threat_weights_.clear();
    threat_psqt_.clear();
    prepare_sparse();
}

void Network::enable_threats() {
    threat_weights_.assign(size_t(THREAT_DIM) * size_t(ft_dim_), int16_t(0));
    threat_psqt_.assign(size_t(THREAT_DIM) * PSQT_BUCKETS, int32_t(0));
    prepare_threats();
}

void Network::copy_head0_to_all() {
    for (int b = 1; b < OUT_BUCKETS; ++b) std::memcpy(static_cast<void*>(&heads_[b]), &heads_[0], sizeof(Head));
}

void Network::enable_buckets() {
    if (!buckets_) copy_head0_to_all();
    buckets_ = true;
    prepare_sparse();
}

void Network::init_default_weights() {
    external_loaded_ = false;
    ft_dim_ = FT_DIM;
    ft_weights_.assign(size_t(INPUT_DIM) * FT_DIM, int16_t(0));
    std::fill(psqt_weights_.begin(), psqt_weights_.end(), int32_t(0));
    std::memset(ft_biases_, 0, sizeof(ft_biases_));
    std::memset(static_cast<void*>(heads_), 0, sizeof(heads_));   // plain integer arrays only
    buckets_ = false;

    // Fills the net with hand-made weights derived from chess knowledge, so that NNUE mode gives a sensible
    // evaluation even when no trained net is loaded.
    for (int kb = 0; kb < KING_BUCKETS; ++kb) {
        int kr = kb / 4;
        int kf = kb % 4;
        Square ksq_o = make_square(File(kf), Rank(kr));

        for (int plane = 0; plane < PIECE_PLANES; ++plane) {
            bool is_own = (plane < 5);
            PieceType pt = is_own ? PieceType(plane + 1)
                         : (plane < 10 ? PieceType(plane - 4) : KING);
            int sign = is_own ? 1 : -1;

            for (int sq = 0; sq < 64; ++sq) {
                int feat = (kb * PIECE_PLANES + plane) * 64 + sq;
                int pst_sq = is_own ? sq : (sq ^ 56);

                // friendly pawns near our king and enemy pieces near our king
                int dist = Bitboards::distance(ksq_o, Square(sq));
                int king_safety_mg = 0;
                if (is_own && pt == PAWN && kr <= 1 && dist <= 2 && rank_of(Square(sq)) >= kr)
                    king_safety_mg = 12;
                if (!is_own && (pt == QUEEN || pt == ROOK || pt == BISHOP || pt == KNIGHT) && dist <= 3)
                    king_safety_mg = -(4 - dist) * (pt == QUEEN ? 10 : 4);

                int mg_val = sign * (MATERIAL_MG[pt] + MG_PST[pt][pst_sq]) + king_safety_mg;
                int eg_val = sign * (MATERIAL_EG[pt] + EG_PST[pt][pst_sq]);

                // eight PSQT buckets, interpolated from the endgame (bucket 0) to the middlegame (bucket 7)
                for (int b = 0; b < PSQT_BUCKETS; ++b) {
                    int blended = (eg_val * (PSQT_BUCKETS - 1 - b) + mg_val * b) / (PSQT_BUCKETS - 1);
                    psqt_weights_[size_t(feat) * PSQT_BUCKETS + b] = blended * 16;
                }

                // a few feature transformer channels for small non-linear terms
                int16_t* row = &ft_weights_[size_t(feat) * ft_dim_];
                // channels 0 to 3: centre control, pawn advancement and bishops
                int f = sq & 7, r = sq >> 3;
                int center = (3 - std::abs(2 * f - 7) / 2) + (3 - std::abs(2 * r - 7) / 2);
                row[0] = static_cast<int16_t>(is_own ? center * 3 : -center * 2);
                row[1] = static_cast<int16_t>(is_own && pt == PAWN ? r * 4 : 0);
                row[2] = static_cast<int16_t>(!is_own && pt == PAWN ? (7 - r) * 4 : 0);
                row[3] = static_cast<int16_t>(is_own && pt == BISHOP ? 18 : 0); // for the bishop pair
            }
        }
    }

    // wires those channels through L1 and L2 to the output
    ft_biases_[0] = 16;
    ft_biases_[1] = 8;
    ft_biases_[2] = 8;
    ft_biases_[3] = -20; // the bias keeps the channel off unless there are two bishops

    Head& h0 = heads_[0];
    h0.l1_weights_[0][0] = 12;
    h0.l1_weights_[0][ft_dim_ + 0] = -12;
    h0.l1_weights_[1][1] = 10;
    h0.l1_weights_[1][ft_dim_ + 1] = -10;
    h0.l1_weights_[2][3] = 24;
    h0.l1_weights_[2][ft_dim_ + 3] = -24;

    h0.l2_weights_[0][0] = 16;
    h0.l2_weights_[0][1] = 12;
    h0.l2_weights_[0][2] = 20;

    h0.out_weights_[0] = 8;
    copy_head0_to_all();
    prepare_sparse();
}

bool Network::load(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    uint32_t magic = 0, ver = 0, dim = FT_DIM, flags = 0;
    in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    in.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    if (!in || magic != NNUE_MAGIC) return false;
    if (ver == NNUE_VERSION || ver == NNUE_VERSION_V3) {
        in.read(reinterpret_cast<char*>(&dim), sizeof(dim));
        if (!in || !valid_ft_dim(int(dim))) return false;
        if (ver == NNUE_VERSION_V3) {
            in.read(reinterpret_cast<char*>(&flags), sizeof(flags));
            // a newer format that this build cannot read
            if (!in || (flags & ~(NNUE_FLAG_THREATS | NNUE_FLAG_BUCKETS | NNUE_FLAG_SQUARES))) return false;
        }
    } else if (ver != NNUE_VERSION_V1) {
        return false;
    }

    // Read into a temporary network first, so that a damaged or truncated file leaves the current one untouched.
    auto tmp = std::make_unique<Network>();
    tmp->reset_to_dim(int(dim));
    const size_t d = dim;
    in.read(reinterpret_cast<char*>(tmp->ft_weights_.data()), tmp->ft_weights_.size() * sizeof(int16_t));
    in.read(reinterpret_cast<char*>(tmp->ft_biases_), d * sizeof(int16_t));
    in.read(reinterpret_cast<char*>(tmp->psqt_weights_.data()), tmp->psqt_weights_.size() * sizeof(int32_t));
    const int n_heads = (flags & NNUE_FLAG_BUCKETS) ? OUT_BUCKETS : 1;
    for (int b = 0; b < n_heads; ++b) {
        Head& h = tmp->heads_[b];
        for (int r = 0; r < L1_DIM; ++r)
            in.read(reinterpret_cast<char*>(h.l1_weights_[r]), 2 * d);
        in.read(reinterpret_cast<char*>(h.l1_biases_), sizeof(h.l1_biases_));
        in.read(reinterpret_cast<char*>(h.l2_weights_), sizeof(h.l2_weights_));
        if (flags & NNUE_FLAG_SQUARES) in.read(reinterpret_cast<char*>(h.sq_weights_), sizeof(h.sq_weights_));
        in.read(reinterpret_cast<char*>(h.l2_biases_), sizeof(h.l2_biases_));
        in.read(reinterpret_cast<char*>(h.out_weights_), sizeof(h.out_weights_));
        in.read(reinterpret_cast<char*>(&h.out_bias_), sizeof(h.out_bias_));
    }
    if (n_heads == 1) tmp->copy_head0_to_all();
    if (flags & NNUE_FLAG_THREATS) {
        tmp->enable_threats();
        in.read(reinterpret_cast<char*>(tmp->threat_weights_.data()), tmp->threat_weights_.size() * sizeof(int16_t));
        in.read(reinterpret_cast<char*>(tmp->threat_psqt_.data()), tmp->threat_psqt_.size() * sizeof(int32_t));
        for (int16_t w : tmp->threat_weights_) if (w > THREAT_WEIGHT_MAX || w < -THREAT_WEIGHT_MAX) return false;
    }
    if (!in.good()) return false;   // the file is cut short: keep the current network

    ft_dim_ = tmp->ft_dim_;
    ft_weights_ = std::move(tmp->ft_weights_);
    psqt_weights_ = std::move(tmp->psqt_weights_);
    threat_weights_ = std::move(tmp->threat_weights_);
    threat_psqt_ = std::move(tmp->threat_psqt_);
    std::memcpy(ft_biases_, tmp->ft_biases_, sizeof(ft_biases_));
    std::memcpy(static_cast<void*>(heads_), tmp->heads_, sizeof(heads_));
    buckets_ = n_heads > 1;
    squares_ = (flags & NNUE_FLAG_SQUARES) != 0;
    external_loaded_ = true;
    prepare_sparse();
    return true;
}

// Plain nets of width 256 are written as v1, so older builds can still read them.
bool Network::save(const std::string& path) const {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    uint32_t magic = NNUE_MAGIC;
    uint32_t ver = (has_threats() || buckets_ || squares_) ? NNUE_VERSION_V3 : (ft_dim_ == FT_DIM) ? NNUE_VERSION_V1 : NNUE_VERSION;
    uint32_t dim = uint32_t(ft_dim_);
    uint32_t flags = (has_threats() ? NNUE_FLAG_THREATS : 0) | (buckets_ ? NNUE_FLAG_BUCKETS : 0)
                         | (squares_ ? NNUE_FLAG_SQUARES : 0);
    out.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    out.write(reinterpret_cast<const char*>(&ver), sizeof(ver));
    if (ver != NNUE_VERSION_V1) out.write(reinterpret_cast<const char*>(&dim), sizeof(dim));
    if (ver == NNUE_VERSION_V3) out.write(reinterpret_cast<const char*>(&flags), sizeof(flags));
    const size_t d = size_t(ft_dim_);
    out.write(reinterpret_cast<const char*>(ft_weights_.data()), ft_weights_.size() * sizeof(int16_t));
    out.write(reinterpret_cast<const char*>(ft_biases_), d * sizeof(int16_t));
    out.write(reinterpret_cast<const char*>(psqt_weights_.data()), psqt_weights_.size() * sizeof(int32_t));
    for (int b = 0; b < (buckets_ ? OUT_BUCKETS : 1); ++b) {
        const Head& h = heads_[b];
        for (int r = 0; r < L1_DIM; ++r)
            out.write(reinterpret_cast<const char*>(h.l1_weights_[r]), 2 * d);
        out.write(reinterpret_cast<const char*>(h.l1_biases_), sizeof(h.l1_biases_));
        out.write(reinterpret_cast<const char*>(h.l2_weights_), sizeof(h.l2_weights_));
        if (squares_) out.write(reinterpret_cast<const char*>(h.sq_weights_), sizeof(h.sq_weights_));
        out.write(reinterpret_cast<const char*>(h.l2_biases_), sizeof(h.l2_biases_));
        out.write(reinterpret_cast<const char*>(h.out_weights_), sizeof(h.out_weights_));
        out.write(reinterpret_cast<const char*>(&h.out_bias_), sizeof(h.out_bias_));
    }
    if (has_threats()) {
        out.write(reinterpret_cast<const char*>(threat_weights_.data()), threat_weights_.size() * sizeof(int16_t));
        out.write(reinterpret_cast<const char*>(threat_psqt_.data()), threat_psqt_.size() * sizeof(int32_t));
    }
    return out.good();
}

int Network::make_index(Color perspective, Square ksq, Square sq, Piece pc) {
    PieceType pt = type_of(pc);
    Color c = color_of(pc);
    if (pt == KING && c == perspective) return -1; // the own king is part of the king bucket

    int plane = (c == perspective) ? (pt - 1) : (pt == KING ? 10 : (5 + pt - 1));
    int kb = king_bucket(perspective, ksq);
    Square osq = orient(perspective, ksq, sq);
    return (kb * PIECE_PLANES + plane) * 64 + int(osq);
}

bool Network::needs_refresh(Color perspective, Square old_ksq, Square new_ksq) {
    // The accumulator has to be rebuilt when the king bucket changes, and also when the mirroring flips. Ke2-d2 keeps
    // the bucket (e2 mirrors onto d2), but every feature index changes because the other pieces are then seen
    // unmirrored.
    bool old_mirror = file_of(old_ksq) >= FILE_E;
    bool new_mirror = file_of(new_ksq) >= FILE_E;
    return old_mirror != new_mirror
        || king_bucket(perspective, old_ksq) != king_bucket(perspective, new_ksq);
}

void Network::refresh_accumulator(const Position& pos, Accumulator& acc, Color perspective) const {
    std::memcpy(acc.accumulation[perspective], ft_biases_, size_t(ft_dim_) * sizeof(int16_t));
    std::memset(acc.psqt[perspective], 0, sizeof(acc.psqt[perspective]));

    Square ksq = pos.king_square(perspective);
    Bitboard occ = pos.pieces();
    while (occ) {
        Square s = Bitboards::pop_lsb(occ);
        Piece pc = pos.piece_on(s);
        int idx = make_index(perspective, ksq, s, pc);
        if (idx < 0) continue;

        simd::vec_add_i16(acc.accumulation[perspective], &ft_weights_[size_t(idx) * ft_dim_], ft_dim_);
        const int32_t* pw = &psqt_weights_[size_t(idx) * PSQT_BUCKETS];
        for (int b = 0; b < PSQT_BUCKETS; ++b)
            acc.psqt[perspective][b] += pw[b];
    }
    acc.computed[perspective] = true;
}

// Brings a cache entry to the pieces of pos
template<class W>
void Network::refresh_cached(const W* rows, const Position& pos, AccumulatorCacheEntry& e, Color perspective, Square ksq) const {
    for (Color c : {WHITE, BLACK})
        for (PieceType pt = PAWN; pt <= KING; pt = PieceType(pt + 1)) {
            const Piece pc = make_piece(c, pt);
            const Bitboard now = pos.pieces(c, pt), old = e.by_piece[pc];
            if (now == old) continue;
            for (Bitboard b = old & ~now; b; ) {
                const int idx = make_index(perspective, ksq, Bitboards::pop_lsb(b), pc);
                if (idx < 0) continue;
                simd::vec_sub_i16(e.acc, rows + size_t(idx) * ft_dim_, ft_dim_);
                const int32_t* pw = &psqt_weights_[size_t(idx) * PSQT_BUCKETS];
                for (int k = 0; k < PSQT_BUCKETS; ++k) e.psqt[k] -= pw[k];
            }
            for (Bitboard b = now & ~old; b; ) {
                const int idx = make_index(perspective, ksq, Bitboards::pop_lsb(b), pc);
                if (idx < 0) continue;
                simd::vec_add_i16(e.acc, rows + size_t(idx) * ft_dim_, ft_dim_);
                const int32_t* pw = &psqt_weights_[size_t(idx) * PSQT_BUCKETS];
                for (int k = 0; k < PSQT_BUCKETS; ++k) e.psqt[k] += pw[k];
            }
            e.by_piece[pc] = now;
        }
}

void Network::refresh_accumulator(const Position& pos, Accumulator& acc, Color perspective, AccumulatorCache& cache) const {
    if (cache.generation != generation_) {
        for (auto& side : cache.entry) for (auto& e : side) e.valid = false;
        cache.generation = generation_;
    }
    const Square ksq = pos.king_square(perspective);
    AccumulatorCacheEntry& e = cache.entry[perspective][ksq];
    if (!e.valid) {
        std::memcpy(e.acc, ft_biases_, size_t(ft_dim_) * sizeof(int16_t));
        std::memset(e.psqt, 0, sizeof(e.psqt));
        std::memset(e.by_piece, 0, sizeof(e.by_piece));
        e.valid = true;
    }
    if (!ft_w8_.empty()) refresh_cached(ft_w8_.data(), pos, e, perspective, ksq);
    else refresh_cached(ft_weights_.data(), pos, e, perspective, ksq);
    std::memcpy(acc.accumulation[perspective], e.acc, size_t(ft_dim_) * sizeof(int16_t));
    std::memcpy(acc.psqt[perspective], e.psqt, sizeof(e.psqt));
    acc.computed[perspective] = true;
}

bool Network::move_needs_refresh(const DirtyPiece& dp, Color perspective) {
    for (int i = 0; i < dp.dirty_num; ++i)
        if (dp.piece[i] == make_piece(perspective, KING) && needs_refresh(perspective, dp.from[i], dp.to[i]))
            return true;
    return false;
}

void Network::update_accumulator(const Position& pos, const Accumulator& prev, Accumulator& next,
                                 const DirtyPiece& dp, Color perspective, AccumulatorCache* cache) const {
    if (move_needs_refresh(dp, perspective)) {
        if (cache) refresh_accumulator(pos, next, perspective, *cache);
        else refresh_accumulator(pos, next, perspective);
        return;
    }
    apply_update(pos.king_square(perspective), prev, next, dp, perspective);
}

void Network::apply_update(Square ksq, const Accumulator& prev, Accumulator& next, const DirtyPiece& dp,
                           Color perspective) const {
    if (!ft_w8_.empty()) apply_update_rows(ft_w8_.data(), ksq, prev, next, dp, perspective);
    else apply_update_rows(ft_weights_.data(), ksq, prev, next, dp, perspective);
}

template<class W>
void Network::apply_update_rows(const W* rows, Square ksq, const Accumulator& prev, Accumulator& next, const DirtyPiece& dp,
                                Color perspective) const {
    // one pass over the accumulator: the previous values plus the added features minus the removed ones
    const W* add[3];
    const W* sub[3];
    int na = 0, ns = 0;
    std::memcpy(next.psqt[perspective], prev.psqt[perspective], sizeof(next.psqt[perspective]));
    for (int i = 0; i < dp.dirty_num; ++i) {
        if (dp.from[i] != SQ_NONE) {
            int idx = make_index(perspective, ksq, dp.from[i], dp.piece[i]);
            if (idx >= 0) {
                sub[ns++] = rows + size_t(idx) * ft_dim_;
                const int32_t* pw = &psqt_weights_[size_t(idx) * PSQT_BUCKETS];
                for (int b = 0; b < PSQT_BUCKETS; ++b)
                    next.psqt[perspective][b] -= pw[b];
            }
        }
        if (dp.to[i] != SQ_NONE) {
            int idx = make_index(perspective, ksq, dp.to[i], dp.piece[i]);
            if (idx >= 0) {
                add[na++] = rows + size_t(idx) * ft_dim_;
                const int32_t* pw = &psqt_weights_[size_t(idx) * PSQT_BUCKETS];
                for (int b = 0; b < PSQT_BUCKETS; ++b)
                    next.psqt[perspective][b] += pw[b];
            }
        }
    }
    simd::vec_copy_update_i16(next.accumulation[perspective], prev.accumulation[perspective], add, na, sub, ns, size_t(ft_dim_));
    next.computed[perspective] = true;
}

// The first step of the L1 pass multiplies each group of 4 inputs (0..127) by its weights and adds the products in pairs,
// as int16. True when the sum of any 4 groups still fits, so that l1_sparse_sums() may add 4 groups before it widens
// them to int32: for every output and pair, the 4 largest weight sums of one sign are at most 32767 / 127 together.
bool Network::l1_sums_fit_int16(int groups) const {
    for (const Head& h : heads_)
        for (int o = 0; o < L1_DIM; ++o)
            for (int k : {0, 2})
                for (int sign : {1, -1}) {
                    int top[4] = {0, 0, 0, 0};   // the 4 largest sums, the smallest first
                    for (int g = 0; g < groups; ++g) {
                        const int8_t* w = h.l1_weights_[o] + 4 * g + k;
                        const int s = std::max(0, sign * w[0]) + std::max(0, sign * w[1]);
                        if (s <= top[0]) continue;
                        top[0] = s;
                        std::sort(top, top + 4);
                    }
                    if ((top[0] + top[1] + top[2] + top[3]) * 127 > 32767) return false;
                }
    return true;
}

void Network::prepare_sparse() {
    const int groups = 2 * ft_dim_ / 4;
    for (Head& h : heads_) {
        for (int g = 0; g < groups; ++g)
            for (int o = 0; o < L1_DIM; ++o)
                for (int k = 0; k < 4; ++k)
                    h.l1_sparse_[g][o * 4 + k] = h.l1_weights_[o][4 * g + k];
        for (int g = 0; g < L1_DIM / 4; ++g)
            for (int o = 0; o < L2_DIM; ++o)
                for (int k = 0; k < 4; ++k) {
                    h.l2_t_[g][o * 4 + k] = h.l2_weights_[o][4 * g + k];
                    h.sq_t_[g][o * 4 + k] = h.sq_weights_[o][4 * g + k];
                }
    }
    l1_batch4_ = l1_sums_fit_int16(groups);
    ft_w8_.clear();
    int outside = 0;   // without an early exit the compiler makes this a vector loop
    for (int16_t w : ft_weights_) outside |= (w + 128) & ~255;
    if (!outside) ft_w8_.assign(ft_weights_.begin(), ft_weights_.end());
    sparse_ready_ = true;
    prepare_threats();
    ++generation_;
}

// Computes the L1 sums from the non-zero groups of 4 inputs only (AVX2 / AVX-512). Returns false when the dense pass
// has to be used. SIMD compares first collect the indices of the non-zero groups. About half of the groups are zero,
// so a branch per group would often be mispredicted. The arithmetic per group is that of the dense pass, and the
// result is identical. AVX-512 builds use the same 256-bit code, because a 512-bit version with compress-store
// measured no faster.
#if defined(RS_SIMD_AVX2) || defined(RS_SIMD_AVX512)
namespace {
// For every 8-bit mask, the positions of its set bits as 16-bit numbers (a table idea also used by Stockfish)
struct NnzTable {
    alignas(16) uint16_t idx[256][8];
    constexpr NnzTable() : idx{} {
        for (int m = 0; m < 256; ++m) {
            int k = 0;
            for (int b = 0; b < 8; ++b)
                if (m & (1 << b)) idx[m][k++] = uint16_t(b);
        }
    }
};
constexpr NnzTable kNnz{};
} // namespace
#endif

static inline bool l1_sparse_sums(const uint8_t* in, int groups, const int8_t (*w)[L1_DIM * 4], bool batch4,
                                  int32_t* sums) {
#if defined(RS_SIMD_AVX2) || defined(RS_SIMD_AVX512)
    alignas(32) uint16_t nnz[2 * MAX_FT_DIM / 4 + 8];
    int count = 0;
    {
        const __m256i zero = _mm256_setzero_si256();
        const __m128i step = _mm_set1_epi16(8);
        __m128i base = _mm_setzero_si128();
        for (int g = 0; g < groups; g += 8) {
            const __m256i v = _mm256_load_si256(reinterpret_cast<const __m256i*>(in + 4 * g));
            const unsigned m = unsigned(~_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(v, zero)))) & 0xFFu;
            const __m128i ix = _mm_load_si128(reinterpret_cast<const __m128i*>(kNnz.idx[m]));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(nnz + count), _mm_add_epi16(base, ix));
            count += __builtin_popcount(m);
            base = _mm_add_epi16(base, step);
        }
    }
    __m256i a0 = _mm256_setzero_si256(), a1 = a0, a2 = a0, a3 = a0;
    const __m256i ones = _mm256_set1_epi16(1);
    const uint32_t* in32 = reinterpret_cast<const uint32_t*>(in);
    int j = 0;
    // 4 groups at a time, added as int16 and widened once (see l1_sums_fit_int16)
    for (; batch4 && j + 4 <= count; j += 4) {
        const __m256i b0 = _mm256_set1_epi32(int(in32[nnz[j]])), b1 = _mm256_set1_epi32(int(in32[nnz[j + 1]]));
        const __m256i b2 = _mm256_set1_epi32(int(in32[nnz[j + 2]])), b3 = _mm256_set1_epi32(int(in32[nnz[j + 3]]));
        const __m256i* w0 = reinterpret_cast<const __m256i*>(w[nnz[j]]);
        const __m256i* w1 = reinterpret_cast<const __m256i*>(w[nnz[j + 1]]);
        const __m256i* w2 = reinterpret_cast<const __m256i*>(w[nnz[j + 2]]);
        const __m256i* w3 = reinterpret_cast<const __m256i*>(w[nnz[j + 3]]);
        const auto sum = [&](int v) {
            const __m256i lo = _mm256_add_epi16(_mm256_maddubs_epi16(b0, _mm256_load_si256(w0 + v)),
                                                _mm256_maddubs_epi16(b1, _mm256_load_si256(w1 + v)));
            const __m256i hi = _mm256_add_epi16(_mm256_maddubs_epi16(b2, _mm256_load_si256(w2 + v)),
                                                _mm256_maddubs_epi16(b3, _mm256_load_si256(w3 + v)));
            return _mm256_madd_epi16(_mm256_add_epi16(lo, hi), ones);
        };
        a0 = _mm256_add_epi32(a0, sum(0));
        a1 = _mm256_add_epi32(a1, sum(1));
        a2 = _mm256_add_epi32(a2, sum(2));
        a3 = _mm256_add_epi32(a3, sum(3));
    }
    for (; j < count; ++j) {
        const int g = nnz[j];
        const __m256i b = _mm256_set1_epi32(int(in32[g]));
        const __m256i* wg = reinterpret_cast<const __m256i*>(w[g]);
        a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(_mm256_maddubs_epi16(b, _mm256_load_si256(wg + 0)), ones));
        a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(_mm256_maddubs_epi16(b, _mm256_load_si256(wg + 1)), ones));
        a2 = _mm256_add_epi32(a2, _mm256_madd_epi16(_mm256_maddubs_epi16(b, _mm256_load_si256(wg + 2)), ones));
        a3 = _mm256_add_epi32(a3, _mm256_madd_epi16(_mm256_maddubs_epi16(b, _mm256_load_si256(wg + 3)), ones));
    }
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(sums), a0);
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(sums + 8), a1);
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(sums + 16), a2);
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(sums + 24), a3);
    return true;
#else
    (void)in; (void)groups; (void)w; (void)batch4; (void)sums;
    return false;
#endif
}

Value Network::evaluate(const Position& pos, const Accumulator& acc) const {
    Color stm = pos.side_to_move();
    Color opp = ~stm;

    // 0. Threat inputs, for nets that have them, are added to the piece-square accumulator. They are computed here
    //    unless the accumulator already contains them (from the search's AccumulatorStack).
    const int16_t* acc_side[COLOR_NB] = {acc.accumulation[WHITE], acc.accumulation[BLACK]};
    int32_t psqt_side[COLOR_NB][PSQT_BUCKETS];
    std::memcpy(psqt_side, acc.psqt, sizeof(psqt_side));
    alignas(64) int16_t thr[COLOR_NB][MAX_FT_DIM];
    if (has_threats() && !acc.threats_included) {
        uint16_t feats[MAX_THREAT_FEATS];
        for (Color c : {WHITE, BLACK}) {
            const int n = threat_features(pos.board(), pos.pieces(), c, pos.king_square(c), feats);
            const int8_t* rows[MAX_THREAT_FEATS];
            for (int i = 0; i < n; ++i) {
                rows[i] = threat_row(feats[i]);
                const int32_t* pw = &threat_psqt_[size_t(feats[i]) * PSQT_BUCKETS];
                for (int b = 0; b < PSQT_BUCKETS; ++b) psqt_side[c][b] += pw[b];
            }
            simd::vec_threat_update(thr[c], acc.accumulation[c], rows, n, nullptr, 0, nullptr, nullptr, size_t(threat_cols_));
            if (threat_cols_ < ft_dim_)
                std::memcpy(thr[c] + threat_cols_, acc.accumulation[c] + threat_cols_, sizeof(int16_t) * size_t(ft_dim_ - threat_cols_));
            acc_side[c] = thr[c];
        }
    }

    // 1. Clipped ReLU on both perspectives, the side to move first
    alignas(64) uint8_t ft_out[2 * MAX_FT_DIM];
    if (acc.split_base[WHITE]) {   // a threat net from AccumulatorStack::top(): base and threats are added here
        const size_t t = size_t(acc.split_cols), d = size_t(ft_dim_);
        int k = 0;
        for (Color c : {stm, opp}) {
            uint8_t* out = ft_out + k++ * d;
            simd::crelu_pair_i16_to_u8(acc.split_base[c], acc.split_thr[c], out, t);
            if (t < d) simd::crelu_i16_to_u8(acc.split_base[c] + t, out + t, d - t);
        }
    } else {
        simd::crelu_i16_to_u8(acc_side[stm], ft_out, ft_dim_);
        simd::crelu_i16_to_u8(acc_side[opp], ft_out + ft_dim_, ft_dim_);
    }

    // the material bucket selects the output head and the PSQT column
    const int bucket = std::clamp((pos.piece_count() - 1) / 4, 0, PSQT_BUCKETS - 1);
    const Head& h = heads_[bucket];

    // 2. Layer 1: 2 * ft_dim_ -> 32
    alignas(64) uint8_t l1_out[L1_DIM], l1_sq[L1_DIM];
    alignas(64) int32_t l1_sum[L1_DIM];
    if (!sparse_ready_ || !l1_sparse_sums(ft_out, 2 * ft_dim_ / 4, h.l1_sparse_, l1_batch4_, l1_sum))
        for (int i = 0; i < L1_DIM; ++i) l1_sum[i] = simd::dot_u8_i8(ft_out, h.l1_weights_[i], 2 * size_t(ft_dim_));
    for (int i = 0; i < L1_DIM; ++i) l1_sum[i] = (h.l1_biases_[i] + l1_sum[i]) >> 6;
    for (int i = 0; i < L1_DIM; ++i) l1_out[i] = static_cast<uint8_t>(std::clamp(l1_sum[i], 0, 127));
    if (squares_)
        for (int i = 0; i < L1_DIM; ++i) {
            const int32_t t = std::clamp(l1_sum[i], -127, 127);
            l1_sq[i] = static_cast<uint8_t>((t * t) >> 7);
        }

    // 3. Layer 2: 32 (64 with squares) -> 32
    alignas(64) uint8_t l2_out[L2_DIM];
#if defined(RS_SIMD_AVX2) || defined(RS_SIMD_AVX512)
    if (sparse_ready_) {
        // all 32 outputs at once: broadcast each group of 4 inputs and multiply it by the input-major weights
        static_assert(L1_DIM % 4 == 0 && L2_DIM == 32, "L2 SIMD pass assumes 32 outputs");
        __m256i a0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(h.l2_biases_));
        __m256i a1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(h.l2_biases_ + 8));
        __m256i a2 = _mm256_load_si256(reinterpret_cast<const __m256i*>(h.l2_biases_ + 16));
        __m256i a3 = _mm256_load_si256(reinterpret_cast<const __m256i*>(h.l2_biases_ + 24));
        const __m256i ones = _mm256_set1_epi16(1);
        auto add_inputs = [&](const uint8_t* in, const int8_t (*weights)[L2_DIM * 4]) {
            const uint32_t* in32 = reinterpret_cast<const uint32_t*>(in);
            for (int g = 0; g < L1_DIM / 4; ++g) {
                const __m256i b = _mm256_set1_epi32(int(in32[g]));
                const __m256i* wg = reinterpret_cast<const __m256i*>(weights[g]);
                a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(_mm256_maddubs_epi16(b, _mm256_load_si256(wg + 0)), ones));
                a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(_mm256_maddubs_epi16(b, _mm256_load_si256(wg + 1)), ones));
                a2 = _mm256_add_epi32(a2, _mm256_madd_epi16(_mm256_maddubs_epi16(b, _mm256_load_si256(wg + 2)), ones));
                a3 = _mm256_add_epi32(a3, _mm256_madd_epi16(_mm256_maddubs_epi16(b, _mm256_load_si256(wg + 3)), ones));
            }
        };
        add_inputs(l1_out, h.l2_t_);
        if (squares_) add_inputs(l1_sq, h.sq_t_);
        // >> 6, clamp to 0..127 and pack to bytes, like the scalar code below
        const __m256i zero = _mm256_setzero_si256(), top = _mm256_set1_epi32(127);
        auto fin = [&](__m256i v) { return _mm256_min_epi32(_mm256_max_epi32(_mm256_srai_epi32(v, 6), zero), top); };
        __m256i p01 = _mm256_packs_epi32(fin(a0), fin(a1));   // 16-bit, lanes interleaved
        __m256i p23 = _mm256_packs_epi32(fin(a2), fin(a3));
        __m256i p = _mm256_packus_epi16(p01, p23);              // 8-bit, order 0-3,8-11,16-19,24-27,4-7,...
        p = _mm256_permutevar8x32_epi32(p, _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7));
        _mm256_store_si256(reinterpret_cast<__m256i*>(l2_out), p);
    } else
#endif
    for (int i = 0; i < L2_DIM; ++i) {
        int32_t sum = h.l2_biases_[i] + simd::dot_u8_i8(l1_out, h.l2_weights_[i], L1_DIM);
        if (squares_) sum += simd::dot_u8_i8(l1_sq, h.sq_weights_[i], L1_DIM);
        l2_out[i] = static_cast<uint8_t>(std::clamp(sum >> 6, 0, 127));
    }

    // 4. Output layer: 32 -> 1
    int32_t positional = h.out_bias_ + simd::dot_u8_i8(l2_out, h.out_weights_, L2_DIM);
    positional /= 16;

    // 5. PSQT value of the same bucket
    int32_t psqt = (psqt_side[stm][bucket] - psqt_side[opp][bucket]) / 32;

    // tempo bonus
    int32_t total = psqt + positional + 12;
    return std::clamp<Value>(total, -VALUE_TB_WIN + 100, VALUE_TB_WIN - 100);
}

Value Network::evaluate(const Position& pos) const {
    Accumulator acc;
    refresh_accumulator(pos, acc, WHITE);
    refresh_accumulator(pos, acc, BLACK);
    return evaluate(pos, acc);
}

Network& global_network() {
    static Network net;
    return net;
}

// ---- Threat inputs, incremental ----
// The threat state of a ply is what the piece on every square attacks or defends (att[] and pieces). Two states
// differ only in the pairs that involve a square whose piece changed, and in the pairs that a moved piece opened or
// closed. The update walks through the attack sets square by square and touches only those pairs.
// The order of the inputs does not matter as long as a position has at most MAX_THREAT_FEATS pairs, which is almost
// always the case. Above that only the first MAX_THREAT_FEATS in threat_features() order count, so such states are
// rebuilt.
namespace {

// A pair packed as attacker piece << 10 | target piece << 6 | target square, independent of the perspective
inline uint16_t pack_pair(int pa, int pt, int t) { return uint16_t(pa << 10 | pt << 6 | t); }

struct ThreatSide {
    int cls[PIECE_NB];   // threat_class of every piece, seen from this side
    int flip;            // orientation of the squares: ^56 for Black, ^7 when the king is on files e-h
    ThreatSide(Color c, bool mirrored) {
        for (int p = 0; p < PIECE_NB; ++p) cls[p] = 0;
        for (Color pc_c : {WHITE, BLACK})
            for (int pt = PAWN; pt <= KING; ++pt) cls[make_piece(pc_c, PieceType(pt))] = threat_class(make_piece(pc_c, PieceType(pt)), c);
        flip = (c == BLACK ? 56 : 0) ^ (mirrored ? 7 : 0);
    }
    int index(uint16_t pr) const { return (cls[pr >> 10] * THREAT_CLASSES + cls[(pr >> 6) & 15]) * 64 + ((pr & 63) ^ flip); }
};

// Fills ta's attack sets and pieces from pos and returns the number of attacker/target pairs.
int threat_scan(const Position& pos, ThreatAccumulator& ta) {
    const Bitboard occ = pos.pieces();
    const Piece* board = pos.board();
    std::memset(ta.att, 0, sizeof(ta.att));
    for (int s = 0; s < SQUARE_NB; ++s) ta.pc[s] = uint8_t(board[s]);
    ta.by_color[WHITE] = pos.pieces(WHITE);
    ta.by_color[BLACK] = pos.pieces(BLACK);
    ta.by_type[0] = 0;
    for (int pt = PAWN; pt <= KING; ++pt) ta.by_type[pt] = pos.pieces(PieceType(pt));
    int n = 0;
    Bitboard from = occ;
    while (from) {
        const Square s = Bitboards::pop_lsb(from);
        const Piece pc = board[s];
        const PieceType pt = type_of(pc);
        const Bitboard att = (pt == PAWN ? Bitboards::pawn_attacks_bb(color_of(pc), s) : Bitboards::attacks_bb(pt, s, occ)) & occ;
        ta.att[s] = att;
        n += Bitboards::popcount(att);
    }
    return n;
}

// PSQT sums of threat rows: dst = base + rows in add - rows in sub (8 buckets; one vector on AVX2 and AVX-512)
static_assert(PSQT_BUCKETS == 8, "psqt_sum assumes 8 buckets");
inline void psqt_sum(int32_t* dst, const int32_t* base, const int32_t* psqt, const uint16_t* add, int na,
                     const uint16_t* sub, int ns) {
#if defined(RS_SIMD_AVX512) || defined(RS_SIMD_AVX2)
    __m256i v = base ? _mm256_loadu_si256(reinterpret_cast<const __m256i*>(base)) : _mm256_setzero_si256();
    for (int k = 0; k < na; ++k)
        v = _mm256_add_epi32(v, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(psqt + size_t(add[k]) * 8)));
    for (int k = 0; k < ns; ++k)
        v = _mm256_sub_epi32(v, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(psqt + size_t(sub[k]) * 8)));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst), v);
#else
    int32_t v[8];
    for (int b = 0; b < 8; ++b) v[b] = base ? base[b] : 0;
    for (int k = 0; k < na; ++k) { const int32_t* pw = psqt + size_t(add[k]) * 8; for (int b = 0; b < 8; ++b) v[b] += pw[b]; }
    for (int k = 0; k < ns; ++k) { const int32_t* pw = psqt + size_t(sub[k]) * 8; for (int b = 0; b < 8; ++b) v[b] -= pw[b]; }
    for (int b = 0; b < 8; ++b) dst[b] = v[b];
#endif
}

// The pieces of either colour that attack square x with occupancy occ, read from ta's piece sets
inline Bitboard threat_attackers(const ThreatAccumulator& ta, Square x, Bitboard occ) {
    const Bitboard pawns = ta.by_type[PAWN];
    return (Bitboards::pawn_attacks_bb(BLACK, x) & pawns & ta.by_color[WHITE])
         | (Bitboards::pawn_attacks_bb(WHITE, x) & pawns & ta.by_color[BLACK])
         | (Bitboards::knight_attacks_bb(x) & ta.by_type[KNIGHT])
         | (Bitboards::king_attacks_bb(x) & ta.by_type[KING])
         | (Bitboards::attacks_bb(BISHOP, x, occ) & (ta.by_type[BISHOP] | ta.by_type[QUEEN]))
         | (Bitboards::attacks_bb(ROOK, x, occ) & (ta.by_type[ROOK] | ta.by_type[QUEEN]));
}

// threat_scan() for a position reached from `from`, any number of plies earlier. Only the attack sets that can differ
// are computed again. The set of a square changes only if its piece changed (a square in chg), or if it attacks,
// before or after, a square whose piece or occupancy changed: it then gains or loses that target, or a slider's ray
// is blocked or opened there. Returns the number of pairs. *visit receives every square whose pairs can differ
// between the two states, that is, chg and all those attackers.
int threat_scan_from(const Position& pos, const ThreatAccumulator& from, ThreatAccumulator& ta, Bitboard* visit,
                     Bitboard* chg_out) {
    const Bitboard occ = pos.pieces();
    const Piece* board = pos.board();
    ta.by_color[WHITE] = pos.pieces(WHITE);
    ta.by_color[BLACK] = pos.pieces(BLACK);
    ta.by_type[0] = 0;
    for (int pt = PAWN; pt <= KING; ++pt) ta.by_type[pt] = pos.pieces(PieceType(pt));
    Bitboard chg = (from.by_color[WHITE] ^ ta.by_color[WHITE]) | (from.by_color[BLACK] ^ ta.by_color[BLACK]);
    for (int pt = PAWN; pt <= KING; ++pt) chg |= from.by_type[pt] ^ ta.by_type[pt];
    const Bitboard occ_old = from.by_color[WHITE] | from.by_color[BLACK];

    std::memcpy(ta.att, from.att, sizeof(ta.att));
    std::memcpy(ta.pc, from.pc, sizeof(ta.pc));
    Bitboard redo = chg;
    for (Bitboard c = chg; c; ) {
        const Square x = Bitboards::pop_lsb(c);
        ta.pc[x] = uint8_t(board[x]);
        redo |= threat_attackers(ta, x, occ) | threat_attackers(ta, x, occ_old);
    }
    int n = from.n;
    for (Bitboard r = redo; r; ) {
        const Square s = Bitboards::pop_lsb(r);
        const Piece pc = board[s];
        Bitboard att = 0;
        if (pc != NO_PIECE) {
            const PieceType pt = type_of(pc);
            att = (pt == PAWN ? Bitboards::pawn_attacks_bb(color_of(pc), s) : Bitboards::attacks_bb(pt, s, occ)) & occ;
        }
        n += Bitboards::popcount(att) - Bitboards::popcount(ta.att[s]);
        ta.att[s] = att;
    }
    *visit = redo;
    *chg_out = chg;
    return n;
}

} // namespace

void Network::prepare_threats() {
    // Threat rows only reach the neurons below threat_cols_; all other columns are zero in every row. The updates
    // therefore read only that part of each row. It is rounded up to 64 so that every SIMD width divides it.
    int last = -1;
    const size_t d = size_t(ft_dim_);
    for (size_t f = 0; f < size_t(THREAT_DIM) && !threat_weights_.empty(); ++f) {
        const int16_t* row = &threat_weights_[f * d];
        for (int c = int(d) - 1; c > last; --c)
            if (row[c]) { last = c; break; }
    }
    threat_cols_ = threat_weights_.empty() ? 0 : std::min(ft_dim_, ((last + 1) + 63) / 64 * 64);
    // an int8 copy with threat_cols_ bytes per row and nothing else, so the rows the search reads lie close together
    const size_t t = size_t(threat_cols_);
    threat_w8_.assign(size_t(THREAT_DIM) * t, int8_t(0));
    for (size_t f = 0; f < size_t(THREAT_DIM) && t; ++f)
        for (size_t c = 0; c < t; ++c) threat_w8_[f * t + c] = int8_t(threat_weights_[f * d + c]);
}

// Reorders the neurons of the feature transformer so that those with the most threat weight come first. The output
// stays exactly the same for every position. A trainer that afterwards limits the threat rows to the first neurons
// keeps the ones that use threats most.
void Network::sort_neurons_by_threats() {
    if (!has_threats()) return;
    const int d = ft_dim_;
    std::vector<double> mass(static_cast<size_t>(d), 0.0);
    for (size_t f = 0; f < size_t(THREAT_DIM); ++f)
        for (int c = 0; c < d; ++c) mass[size_t(c)] += std::abs(int(threat_weights_[f * size_t(d) + size_t(c)]));
    std::vector<int> p(static_cast<size_t>(d));
    for (int i = 0; i < d; ++i) p[size_t(i)] = i;
    std::stable_sort(p.begin(), p.end(), [&](int a, int b) { return mass[size_t(a)] > mass[size_t(b)]; });
    std::vector<int16_t> tmp(static_cast<size_t>(d));
    auto permute_rows = [&](auto& w) {
        for (size_t r = 0; r < w.size() / size_t(d); ++r) {
            int16_t* row = &w[r * size_t(d)];
            for (int i = 0; i < d; ++i) tmp[size_t(i)] = row[p[size_t(i)]];
            std::copy(tmp.begin(), tmp.end(), row);
        }
    };
    permute_rows(ft_weights_);
    permute_rows(threat_weights_);
    for (int i = 0; i < d; ++i) tmp[size_t(i)] = ft_biases_[p[size_t(i)]];
    std::copy(tmp.begin(), tmp.end(), ft_biases_);
    std::vector<int8_t> l1(static_cast<size_t>(2 * d));
    for (Head& h : heads_)
        for (int o = 0; o < L1_DIM; ++o) {
            std::copy(h.l1_weights_[o], h.l1_weights_[o] + 2 * d, l1.begin());
            for (int i = 0; i < d; ++i) {
                h.l1_weights_[o][i] = l1[size_t(p[size_t(i)])];
                h.l1_weights_[o][d + i] = l1[size_t(d + p[size_t(i)])];
            }
        }
    ++generation_;
    sparse_ready_ = false;
    prepare_sparse();
}

// Rebuilds one side's threat sums from all the pairs in ta, and optionally writes comb = base + threats.
void Network::threat_rebuild_side(const Position& pos, ThreatAccumulator& ta, Color c, const Accumulator* base,
                                  Accumulator* comb) const {
    const int8_t* rows[MAX_THREAT_FEATS];
    uint16_t feats[MAX_THREAT_FEATS];
    int k = 0;
    if (ta.n <= MAX_THREAT_FEATS) {
        const ThreatSide side(c, ta.mirrored[c]);
        for (int s = 0; s < SQUARE_NB; ++s) {
            Bitboard att = ta.att[s];
            while (att) {
                const Square t = Bitboards::pop_lsb(att);
                feats[k++] = uint16_t(side.index(pack_pair(ta.pc[s], ta.pc[t], t)));
            }
        }
    } else {   // more pairs than inputs: only the first MAX_THREAT_FEATS in threat_features() order count
        k = threat_features(pos.board(), pos.pieces(), c, pos.king_square(c), feats);
    }
    for (int i = 0; i < k; ++i) rows[i] = threat_row(feats[i]);
    psqt_sum(ta.psqt[c], nullptr, threat_psqt_.data(), feats, k, nullptr, 0);
    simd::vec_threat_update(ta.acc[c], nullptr, rows, k, nullptr, 0, base ? base->accumulation[c] : nullptr,
                            comb ? comb->accumulation[c] : nullptr, size_t(threat_cols_));
    if (comb) {
        copy_tail(*base, *comb, c);
        for (int b = 0; b < PSQT_BUCKETS; ++b) comb->psqt[c][b] = base->psqt[c][b] + ta.psqt[c][b];
    }
}

void Network::threat_refresh(const Position& pos, ThreatAccumulator& ta, const Accumulator* base, Accumulator* comb) const {
    ta.n = threat_scan(pos, ta);
    for (Color c : {WHITE, BLACK}) {
        ta.mirrored[c] = file_of(pos.king_square(c)) >= FILE_E;
        threat_rebuild_side(pos, ta, c, base, comb);
    }
    ta.valid = true;
}

void Network::threat_update(const Position& pos, const ThreatAccumulator& from, ThreatAccumulator& to,
                            const Accumulator* base, Accumulator* comb) const {
    Bitboard visit = 0, chg = 0;
    to.n = threat_scan_from(pos, from, to, &visit, &chg);
    for (Color c : {WHITE, BLACK}) to.mirrored[c] = file_of(pos.king_square(c)) >= FILE_E;
    to.valid = true;
    if (from.n > MAX_THREAT_FEATS || to.n > MAX_THREAT_FEATS) {   // some inputs were dropped, so the order matters:
                                                                  // rebuild
        for (Color c : {WHITE, BLACK}) threat_rebuild_side(pos, to, c, base, comb);
        return;
    }
    // Collects the pairs that differ. A square whose piece changed loses all its old pairs and gets all its new ones.
    // For the other squares a pair changes when the target enters or leaves the attack set, or when the piece on the
    // target square changed. Only the squares in `visit` can have such pairs (see threat_scan_from). Squares whose
    // piece changed go first, because a pair that is removed and added again comes from a moved piece.
    uint16_t add[MAX_THREAT_FEATS], sub[MAX_THREAT_FEATS];
    int na = 0, ns = 0;
    for (Bitboard sq = visit & chg; sq; ) {
        const Square s = Bitboards::pop_lsb(sq);
        Bitboard rem = from.att[s], ins = to.att[s];
        while (rem) { const Square t = Bitboards::pop_lsb(rem); sub[ns++] = pack_pair(from.pc[s], from.pc[t], t); }
        while (ins) { const Square t = Bitboards::pop_lsb(ins); add[na++] = pack_pair(to.pc[s], to.pc[t], t); }
    }
    // A pair that is removed and added again is the same row in both lists, so drop both. This happens when a slider
    // moves along a line and still attacks the same piece, since the input does not depend on the attacker's square.
    // Only the pairs of moved pieces are compared; a rare duplicate elsewhere costs one extra row read and does not
    // change the sum.
    for (int x = 0; x < na; ++x)
        for (int y = 0; y < ns; ++y)
            if (add[x] == sub[y]) { add[x--] = add[--na]; sub[y] = sub[--ns]; break; }
    for (Bitboard sq = visit & ~chg; sq; ) {
        const Square s = Bitboards::pop_lsb(sq);
        const Bitboard a0 = from.att[s], a1 = to.att[s];
        const Bitboard common = a0 & a1 & chg;
        Bitboard rem = (a0 & ~a1) | common;
        Bitboard ins = (a1 & ~a0) | common;
        while (rem) { const Square t = Bitboards::pop_lsb(rem); sub[ns++] = pack_pair(from.pc[s], from.pc[t], t); }
        while (ins) { const Square t = Bitboards::pop_lsb(ins); add[na++] = pack_pair(to.pc[s], to.pc[t], t); }
    }
    for (Color c : {WHITE, BLACK}) {
        if (to.mirrored[c] != from.mirrored[c] || na + ns > to.n) {
            // rebuild this side when the king crossed the d/e line, which moves every input, or when most pairs
            // changed
            threat_rebuild_side(pos, to, c, base, comb);
            continue;
        }
        const ThreatSide side(c, to.mirrored[c]);
        const int8_t* ra[MAX_THREAT_FEATS];
        const int8_t* rs_[MAX_THREAT_FEATS];
        uint16_t fa[MAX_THREAT_FEATS], fs[MAX_THREAT_FEATS];
        for (int k = 0; k < na; ++k) { fa[k] = uint16_t(side.index(add[k])); ra[k] = threat_row(fa[k]); }
        for (int k = 0; k < ns; ++k) { fs[k] = uint16_t(side.index(sub[k])); rs_[k] = threat_row(fs[k]); }
        psqt_sum(to.psqt[c], from.psqt[c], threat_psqt_.data(), fa, na, fs, ns);
        simd::vec_threat_update(to.acc[c], from.acc[c], ra, na, rs_, ns, base ? base->accumulation[c] : nullptr,
                                comb ? comb->accumulation[c] : nullptr, size_t(threat_cols_));
        if (comb) {
            copy_tail(*base, *comb, c);
            for (int b = 0; b < PSQT_BUCKETS; ++b) comb->psqt[c][b] = base->psqt[c][b] + to.psqt[c][b];
        }
    }
}

void AccumulatorStack::reset(const Position& pos) {
    ply = 0;
    threat[0].valid = false;
    global_network().refresh_accumulator(pos, stack[0], WHITE, cache);
    global_network().refresh_accumulator(pos, stack[0], BLACK, cache);
}

void AccumulatorStack::push(const Position& pos, const DirtyPiece& dp) {
    if (ply + 1 >= SIZE) return;
    ply++;
    dirty[ply] = dp;
    threat[ply].valid = false;
    for (Color c : {WHITE, BLACK}) {
        ksq[ply][c] = pos.king_square(c);
        refresh[ply][c] = Network::move_needs_refresh(dp, c);
        stack[ply].computed[c] = false;
    }
}

void AccumulatorStack::compute(const Position& pos, Color c) {
    const Network& net = global_network();
    // Walk down to the nearest computed ply. If a refresh is needed on the way, rebuild from the current position.
    int k = ply;
    while (!stack[k].computed[c]) {
        if (refresh[k][c] || k == 0) {
            net.refresh_accumulator(pos, stack[ply], c, cache);
            // Fill the plies k .. ply-1 backwards by undoing their moves. There is no refresh in between, so the king
            // bucket is the same. Siblings that are searched later can then start from ply k instead of refreshing
            // again.
            for (int i = ply; i > k; --i) {
                if (stack[i - 1].computed[c]) break;
                DirtyPiece inv = dirty[i];
                for (int j = 0; j < inv.dirty_num; ++j) std::swap(inv.from[j], inv.to[j]);
                if (inv.dirty_num == 0) {
                    std::memcpy(stack[i - 1].accumulation[c], stack[i].accumulation[c], sizeof(int16_t) * size_t(net.ft_dim()));
                    std::memcpy(stack[i - 1].psqt[c], stack[i].psqt[c], sizeof(stack[i].psqt[c]));
                    stack[i - 1].computed[c] = true;
                } else {
                    net.apply_update(ksq[i][c], stack[i], stack[i - 1], inv, c);
                }
            }
            return;
        }
        --k;
    }
    // apply the moves k+1 .. ply in order
    for (int i = k + 1; i <= ply; ++i) {
        if (dirty[i].dirty_num == 0) {   // null move: the features stay the same
            std::memcpy(stack[i].accumulation[c], stack[i - 1].accumulation[c], sizeof(int16_t) * size_t(net.ft_dim()));
            std::memcpy(stack[i].psqt[c], stack[i - 1].psqt[c], sizeof(stack[i].psqt[c]));
            stack[i].computed[c] = true;
        } else {
            net.apply_update(ksq[i][c], stack[i - 1], stack[i], dirty[i], c);
        }
    }
}

const Accumulator& AccumulatorStack::top(const Position& pos) {
    if (!stack[ply].computed[WHITE]) compute(pos, WHITE);
    if (!stack[ply].computed[BLACK]) compute(pos, BLACK);
    const Network& net = global_network();
    if (!net.has_threats()) return stack[ply];
    // the threat part starts from the nearest ply below that has one; the update needs only that ply's state, not its
    // position
    ThreatAccumulator& ta = threat[ply];
    if (!ta.valid) {
        int k = ply - 1;
        while (k >= 0 && !threat[k].valid) --k;
        if (k >= 0) net.threat_update(pos, threat[k], ta, nullptr, nullptr);
        else net.threat_refresh(pos, ta, nullptr, nullptr);
    }
    // evaluate() adds the two parts while reading them (Accumulator::split_*), so no combined copy is made
    for (Color c : {WHITE, BLACK}) {
        combined.split_base[c] = stack[ply].accumulation[c];
        combined.split_thr[c] = ta.acc[c];
        for (int b = 0; b < PSQT_BUCKETS; ++b) combined.psqt[c][b] = stack[ply].psqt[c][b] + ta.psqt[c][b];
    }
    combined.split_cols = net.threat_cols();
    combined.computed[WHITE] = combined.computed[BLACK] = true;
    combined.threats_included = true;
    return combined;
}

} // namespace rs::NNUE

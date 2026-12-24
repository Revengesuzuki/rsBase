// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "score.hpp"
#include "explain.hpp"
#include "../core/bitboard.hpp"
#include "../eval/eval.hpp"
#include "../tb/syzygy.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace rs::Explain {

namespace {

constexpr double EDGES[4] = {0.55, 0.65, 0.80, 0.95};
constexpr double HYSTERESIS = 0.03;

int raw_band(double e) {
    const double s = e >= 0.5 ? e : 1.0 - e;
    int b = 0;
    for (double t : EDGES) if (s >= t) ++b;
    return e >= 0.5 ? b : -b;
}

enum Lang { EN, TR, ES, DE, FR, RU, PT, HI, ID, FIL };
Lang lang() {
    const std::string& c = language();
    return c == "tr" ? TR : c == "es" ? ES : c == "de" ? DE : c == "fr" ? FR : c == "ru" ? RU : c == "pt-BR" ? PT : c == "hi" ? HI : c == "id" ? ID : c == "fil" ? FIL : EN;
}

// Russian plural forms: "1 ход", "3 хода", "5 ходов"
std::string ru_moves(int n) {
    const int m10 = n % 10, m100 = n % 100;
    const char* w = (m10 == 1 && m100 != 11) ? " ход" : (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) ? " хода" : " ходов";
    return std::to_string(n) + w;
}

// The verdict without the number. white: White is the better side.
std::string words(int band, bool white) {
    const int b = std::abs(band);
    switch (lang()) {
    case TR: {
        if (b == 0) return "Denge";
        const std::string s = white ? "Beyaz" : "Siyah";
        return s + (b == 1 ? " biraz daha iyi" : b == 2 ? " açıkça daha iyi" : b == 3 ? " kazanmaya yakın" : " kazanıyor");
    }
    case ES: {
        if (b == 0) return "Igualdad";
        const std::string s = white ? "Las blancas" : "Las negras";
        return s + (b == 1 ? " están algo mejor" : b == 2 ? " están claramente mejor" : b == 3 ? " tienen ventaja decisiva" : " están ganando");
    }
    case DE: {
        if (b == 0) return "Ausgeglichen";
        const std::string s = white ? "Weiß" : "Schwarz";
        return s + (b == 1 ? " steht etwas besser" : b == 2 ? " steht klar besser" : b == 3 ? " steht auf Gewinn" : " gewinnt");
    }
    case FR: {
        if (b == 0) return "Égalité";
        const std::string s = white ? "Les Blancs" : "Les Noirs";
        return s + (b == 1 ? " sont légèrement mieux" : b == 2 ? " sont nettement mieux" : b == 3 ? " ont un avantage décisif" : " gagnent");
    }
    case RU: {
        if (b == 0) return "Равенство";
        if (b == 4) return white ? "Белые выигрывают" : "Чёрные выигрывают";
        const std::string s = white ? "У белых" : "У чёрных";
        return s + (b == 1 ? " небольшой перевес" : b == 2 ? " явный перевес" : " решающий перевес");
    }
    case PT: {
        if (b == 0) return "Igualdade";
        const std::string s = white ? "As brancas" : "As pretas";
        return s + (b == 1 ? " estão um pouco melhor" : b == 2 ? " estão claramente melhor" : b == 3 ? " têm vantagem decisiva" : " estão ganhando");
    }
    case HI: {
        if (b == 0) return "बराबर";
        const std::string s = white ? "सफ़ेद" : "काला";
        return s + (b == 1 ? " थोड़ा बेहतर है" : b == 2 ? " साफ़ तौर पर बेहतर है" : b == 3 ? " जीत के क़रीब है" : " जीत रहा है");
    }
    case ID: {
        if (b == 0) return "Seimbang";
        const std::string s = white ? "Putih" : "Hitam";
        return s + (b == 1 ? " sedikit lebih baik" : b == 2 ? " jelas lebih baik" : b == 3 ? " unggul menentukan" : " menang");
    }
    case FIL: {
        if (b == 0) return "Pantay";
        return std::string(b == 1 ? "Bahagyang lamang ang " : b == 2 ? "Malinaw na lamang ang " : b == 3 ? "Halos panalo na ang " : "Panalo na ang ") + (white ? "Puti" : "Itim");
    }
    default: {
        if (b == 0) return "Equal";
        const std::string s = white ? "White" : "Black";
        return s + (b == 1 ? " is slightly better" : b == 2 ? " is clearly better" : b == 3 ? " has a winning advantage" : " is winning");
    }
    }
}

std::string mate_words(int n, bool white) {
    const std::string k = std::to_string(n);
    switch (lang()) {
    case TR: return std::string(white ? "Beyaz " : "Siyah ") + k + " hamlede mat ediyor";
    case ES: return std::string(white ? "Las blancas" : "Las negras") + " dan mate en " + k;
    case DE: return std::string(white ? "Weiß" : "Schwarz") + " setzt in " + k + (n == 1 ? " Zug" : " Zügen") + " matt";
    case FR: return std::string(white ? "Les Blancs" : "Les Noirs") + " matent en " + k;
    case RU: return std::string(white ? "Белые" : "Чёрные") + " ставят мат в " + ru_moves(n);
    case PT: return std::string(white ? "As brancas" : "As pretas") + " dão mate em " + k;
    case HI: return std::string(white ? "सफ़ेद " : "काला ") + k + (n == 1 ? " चाल" : " चालों") + " में मात देता है";
    case ID: return std::string(white ? "Putih" : "Hitam") + " memberi mat dalam " + k;
    case FIL: return std::string("Magma-mate ang ") + (white ? "Puti" : "Itim") + " sa loob ng " + k + " tira";
    default: return std::string(white ? "White" : "Black") + " mates in " + k;
    }
}

std::string tb_words(int tb) {
    const bool draw = tb == 2, white = tb == 1;
    switch (lang()) {
    case TR: return draw ? "Oyun sonu tablosuna göre beraberlik" : std::string("Oyun sonu tablosuna göre ") + (white ? "Beyaz" : "Siyah") + " kazanıyor";
    case ES: return draw ? "Según las tablas de finales, es tablas" : std::string("Según las tablas de finales, ganan las ") + (white ? "blancas" : "negras");
    case DE: return draw ? "Laut Endspieldatenbank remis" : std::string("Laut Endspieldatenbank gewinnt ") + (white ? "Weiß" : "Schwarz");
    case FR: return draw ? "Selon les tables de finales, c'est nulle" : std::string("Selon les tables de finales, les ") + (white ? "Blancs" : "Noirs") + " gagnent";
    case RU: return draw ? "По таблицам эндшпиля ничья" : std::string("По таблицам эндшпиля ") + (white ? "белые" : "чёрные") + " выигрывают";
    case PT: return draw ? "Pelas tabelas de finais, é empate" : std::string("Pelas tabelas de finais, as ") + (white ? "brancas" : "pretas") + " ganham";
    case HI: return draw ? "टेबलबेस के अनुसार ड्रॉ" : std::string("टेबलबेस के अनुसार ") + (white ? "सफ़ेद" : "काला") + " जीतता है";
    case ID: return draw ? "Menurut tablebase, remis" : std::string("Menurut tablebase, ") + (white ? "Putih" : "Hitam") + " menang";
    case FIL: return draw ? "Ayon sa tablebase, tabla" : std::string("Ayon sa tablebase, panalo ang ") + (white ? "Puti" : "Itim");
    default: return draw ? "Tablebase: draw" : std::string("Tablebase: ") + (white ? "White" : "Black") + " wins";
    }
}

} // namespace

ScoreReport make_report(const Position& pos, int cp, int mate, bool probe_tb) {
    ScoreReport r;
    r.known = true;
    r.mate = mate;
    r.cp = mate ? 0 : cp;
    // the search found this score in the tablebases (VALUE_TB_WIN minus the distance)
    if (!mate && std::abs(cp) >= VALUE_TB_WIN - 256 && std::abs(cp) < VALUE_MATE_IN_MAX_PLY) r.tb = cp > 0 ? 1 : -1;
    if (probe_tb && !mate) {
        auto& tb = Syzygy::global_tb();
        const int men = Bitboards::popcount(pos.pieces());
        if (tb.max_cardinality() >= men && men <= 7 && !pos.castling_rights()) {
            Position p = pos;
            const Syzygy::WDLResult w = tb.probe_wdl(p);
            if (w != Syzygy::TB_FAILED) {
                // cursed wins and blessed losses are draws under the 50-move rule
                const int stm = w == Syzygy::TB_WIN ? 1 : w == Syzygy::TB_LOSS ? -1 : 0;
                const int white = pos.side_to_move() == WHITE ? stm : -stm;
                r.tb = white == 0 ? 2 : white;
            }
        }
    }
    if (r.mate) { r.w = r.mate > 0 ? 1.f : 0.f; r.d = 0.f; r.l = 1.f - r.w; }
    else if (r.tb) { r.w = r.tb == 1 ? 1.f : 0.f; r.l = r.tb == -1 ? 1.f : 0.f; r.d = r.tb == 2 ? 1.f : 0.f; }
    else {
        const WDL x = Eval::score_to_wdl(Value(cp), pos);
        r.w = x.win; r.d = x.draw; r.l = x.loss;
    }
    return r;
}

double expected(const ScoreReport& r) { return double(r.w) + double(r.d) / 2.0; }

int band_of(const ScoreReport& r, int prev) {
    if (!r.known) return 0;
    if (r.mate) return r.mate > 0 ? 4 : -4;
    if (r.tb) return r.tb == 2 ? 0 : r.tb > 0 ? 4 : -4;
    const double e = expected(r);
    const int b = raw_band(e);
    if (prev == BAND_NONE || prev == b || prev < -4 || prev > 4) return b;
    // keep the previous band until E is past the edge by the hysteresis margin
    const double moved = e + (b > prev ? -HYSTERESIS : HYSTERESIS);
    return raw_band(moved) == prev ? prev : b;
}

std::string format_score(const ScoreReport& r) {
    if (r.mate) return r.mate > 0 ? "#" + std::to_string(r.mate) : "#-" + std::to_string(-r.mate);
    if (r.tb) return "";
    char buf[24];
    std::snprintf(buf, sizeof buf, "%.2f", std::abs(r.cp) / 100.0);
    if (r.cp > 0) return std::string("+") + buf;
    if (r.cp < 0) return std::string("\xE2\x88\x92") + buf;   // U+2212 minus sign
    return buf;
}

std::string verdict_sentence(const ScoreReport& r, int band) {
    if (!r.known) return "";
    if (r.mate) return mate_words(std::abs(r.mate), r.mate > 0) + ".";
    if (r.tb) return tb_words(r.tb) + ".";
    return words(band, band > 0) + " (" + format_score(r) + ").";
}

std::string verdict_change_sentence(const ScoreReport& r, int band, int from_cp, int from_mate) {
    // mates and tablebase results have no number to compare
    if (!r.known || r.mate || r.tb) return verdict_sentence(r, band);
    ScoreReport f;
    f.known = true;
    f.mate = from_mate;
    f.cp = from_mate ? 0 : from_cp;
    if (!from_mate && std::abs(from_cp) >= VALUE_TB_WIN - 256) return verdict_sentence(r, band);
    return words(band, band > 0) + " (" + format_score(f) + " \xE2\x86\x92 " + format_score(r) + ").";   // U+2192
}

std::string verdict_command(const std::string& args) {
    std::istringstream is(args);
    std::vector<std::string> t;
    for (std::string x; is >> x && t.size() < 16; ) t.push_back(x);
    const std::string head = "verdict";
    if (t.empty() || t[0] != "fen") return head;
    size_t i = 1;
    std::string fen;
    for (; i < t.size() && i <= 6 && t[i] != "cp" && t[i] != "mate"; ++i) fen += (fen.empty() ? "" : " ") + t[i];
    int cp = 0, mate = 0, prev = BAND_NONE, from_cp = 0, from_mate = 0;
    bool have = false, from = false, after_from = false;
    for (; i + 1 < t.size(); ++i) {
        // "from cp M" is the score before the last move, for the "before → after" form
        int& c = after_from ? from_cp : cp;
        int& m = after_from ? from_mate : mate;
        if (t[i] == "cp") { c = std::atoi(t[i + 1].c_str()); (after_from ? from : have) = true; ++i; }
        else if (t[i] == "mate") { m = std::atoi(t[i + 1].c_str()); (after_from ? from : have) = m != 0; ++i; }
        else if (t[i] == "prev") { prev = std::atoi(t[i + 1].c_str()); ++i; after_from = false; }
        else if (t[i] == "from") after_from = true;
    }
    Position pos;
    if (!have || !pos.set_fen(fen)) return head;
    const ScoreReport r = make_report(pos, cp, mate);
    const int band = band_of(r, prev);
    std::string out = head + " " + std::to_string(band) + " " + verdict_sentence(r, band);
    if (from) out += "\x1E" + verdict_change_sentence(r, band, from_cp, from_mate);
    return out;
}

} // namespace rs::Explain

// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "explain.hpp"
#include "score.hpp"

#include "../core/movegen.hpp"
#include "../core/pgn.hpp"
#include "../core/position.hpp"
#include "../eval/eval.hpp"
#include "kpk.hpp"
#include "motif.hpp"
#include "refute.hpp"
#include "facts.hpp"
#include "../search/search.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <sstream>
#include <unordered_map>

namespace rs::Explain {

// Defined with the position description further down; the move commentary uses them too.
Square mate_guard(const Position& q, Move& mate);
Square false_guard(const Position& pos, Color def, Square& guard, Square& pinner);
std::string strip_check(std::string s);

namespace {

using namespace Bitboards;

// ---------------------------------------------------------------- small helpers

constexpr int VAL[PIECE_TYPE_NB] = {0, 100, 320, 330, 500, 900, 0};

// ---------------------------------------------------------------- language
// The commentary language (UCI option Language): en, tr, es, de, fr, ru, pt-BR, hi, id, fil. Any other value gives
// English.
// Turkish needs case endings on piece names, squares and sides. Spanish, Portuguese and French fuse the article with
// a preposition (del, ao, au). German and Russian decline the noun. Hindi puts the verb last and changes a noun before
// a postposition (घोड़ा, घोड़े को). Translating word by word cannot handle that, so every sentence is written out per
// language with the helpers below. Indonesian has no cases, articles or plural endings; its sentences need no helper
// beyond the word lists. Filipino marks the role of a noun with ang, ng or sa in front of it, which the sentence
// writes itself, and joins an adjective to its noun with na or -ng (fk). A Filipino sentence normally begins with the
// verb; the commentary names the move first and joins the rest with "ay" (lead), so that a list of clauses can follow
// one subject. Pawn, bishop, rook and the names of motifs stay English, as Filipino players say them.
enum Lang { EN, TR, ES, DE, FR, RU, PT, HI, ID, FIL };
Lang g_l = EN;
bool g_tr = false;
std::string g_lang = "en";
// A text without variable parts in every language. A call that lacks a language does not compile.
inline const char* L(const char* en, const char* tr, const char* es, const char* de, const char* fr, const char* ru, const char* pt,
                     const char* hi, const char* id, const char* fil) {
    switch (g_l) {
        case TR: return tr; case ES: return es; case DE: return de; case FR: return fr; case RU: return ru; case PT: return pt;
        case HI: return hi; case ID: return id; case FIL: return fil;
        default: return en;
    }
}
// Goes in front of an English/Turkish choice: X8(es, de, fr, ru, pt, hi, id, fil) g_tr ? tr : en. Only the chosen branch is
// evaluated. Like L, a call that lacks a language does not compile.
#define X8(es, de, fr, ru, pt, hi, id, fil) g_l == ES ? (es) : g_l == DE ? (de) : g_l == FR ? (fr) : g_l == RU ? (ru) : g_l == PT ? (pt) : g_l == HI ? (hi) : g_l == ID ? (id) : g_l == FIL ? (fil) :

// Grammatical cases. Turkish uses all of them, German NOM ACC DAT GEN, Russian NOM ACC DAT LOC (prepositional) GEN
// INS. Spanish, Portuguese and French use NOM/ACC (plain article), DAT (a + article), GEN (de + article) and
// INS (con/com/avec + article).
enum Case { NOM, ACC, DAT, LOC, ABL, GEN, INS, POSS };   // INS "fille", POSS "Beyazın fili": piece names only

const char* piece_name(PieceType pt) {
    static const char* n[10][7] = {
        {"", "pawn", "knight", "bishop", "rook", "queen", "king"},
        {"", "piyon", "at", "fil", "kale", "vezir", "şah"},
        {"", "peón", "caballo", "alfil", "torre", "dama", "rey"},
        {"", "Bauer", "Springer", "Läufer", "Turm", "Dame", "König"},
        {"", "pion", "cavalier", "fou", "tour", "dame", "roi"},
        {"", "пешка", "конь", "слон", "ладья", "ферзь", "король"},
        {"", "peão", "cavalo", "bispo", "torre", "dama", "rei"},
        {"", "प्यादा", "घोड़ा", "ऊँट", "हाथी", "वज़ीर", "राजा"},
        {"", "bidak", "kuda", "gajah", "benteng", "menteri", "raja"},
        {"", "pawn", "kabayo", "bishop", "rook", "reyna", "hari"},
    };
    return n[g_l][pt];
}
bool fem(PieceType pt) {   // grammatical gender of the piece names in es, de, fr, ru, pt
    if (g_l == RU) return pt == PAWN || pt == ROOK;
    return pt == QUEEN || ((g_l == ES || g_l == FR || g_l == PT) && pt == ROOK);
}

// Hindi piece names. All six are masculine, so a verb or का/के never has to change with the piece. Forms: 0 singular,
// 1 singular before a postposition (घोड़े को), 2 plural, 3 plural before a postposition (घोड़ों को).
const char* hn(PieceType pt, int form = 0) {
    static const char* t[7][4] = {
        {"", "", "", ""},
        {"प्यादा", "प्यादे", "प्यादे", "प्यादों"},
        {"घोड़ा", "घोड़े", "घोड़े", "घोड़ों"},
        {"ऊँट", "ऊँट", "ऊँट", "ऊँटों"},
        {"हाथी", "हाथी", "हाथी", "हाथियों"},
        {"वज़ीर", "वज़ीर", "वज़ीर", "वज़ीरों"},
        {"राजा", "राजा", "राजा", "राजाओं"},
    };
    return t[pt][form];
}
// Hindi: the side before a postposition, "सफ़ेद का", "काले को"
const char* hs(Color c) { return c == WHITE ? "सफ़ेद" : "काले"; }
// Hindi colour adjective. Forms: 0 masculine singular (काला राजा), 1 masculine plural or before a postposition
// (काले प्यादे, काले राजा को), 2 feminine (काली फ़ाइल)
const char* hc(Color c, int form = 0) {
    static const char* b[] = {"काला", "काले", "काली"};
    return c == WHITE ? "सफ़ेद" : b[form];
}
// Filipino colour adjective with its linker, ready for the noun: "puting hari", "itim na hari"
const char* fk(Color c) { return c == WHITE ? "puting " : "itim na "; }
// "5 चालों" / "1 चाल": the number with "moves" before a postposition
std::string hi_moves(const std::string& n) { return n + (n == "1" ? " चाल" : " चालों"); }

// Russian noun forms: nom, acc, gen, dat, ins, prep (singular), gen plural
const char* ru_noun(PieceType pt, int form) {
    static const char* t[7][7] = {
        {"", "", "", "", "", "", ""},
        {"пешка", "пешку", "пешки", "пешке", "пешкой", "пешке", "пешек"},
        {"конь", "коня", "коня", "коню", "конём", "коне", "коней"},
        {"слон", "слона", "слона", "слону", "слоном", "слоне", "слонов"},
        {"ладья", "ладью", "ладьи", "ладье", "ладьёй", "ладье", "ладей"},
        {"ферзь", "ферзя", "ферзя", "ферзю", "ферзём", "ферзе", "ферзей"},
        {"король", "короля", "короля", "королю", "королём", "короле", "королей"},
    };
    return t[pt][form];
}
int ru_form(Case k) { return k == ACC ? 1 : k == GEN ? 2 : k == DAT ? 3 : k == INS ? 4 : k == LOC ? 5 : 0; }
// "2 пешки", "5 пешек", "пешка" (nominative after a number)
std::string ru_count(PieceType pt, int a) {
    if (a == 1) return ru_noun(pt, 0);
    const int m10 = a % 10, m100 = a % 100;
    const int f = (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) ? 2 : 6;
    return std::to_string(a) + " " + ru_noun(pt, f);
}
// "3 хода", "5 ходов"
std::string ru_moves(int n) {
    const int m10 = n % 10, m100 = n % 100;
    const char* w = (m10 == 1 && m100 != 11) ? "ход" : (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) ? "хода" : "ходов";
    return std::to_string(n) + " " + w;
}

// The piece name with its article (es, de, fr, pt) or in its case (ru), with the preposition already fused in:
// es "al caballo", fr "du fou", pt "à torre", de "dem Turm", ru "ладьёй". English: the plain name.
std::string art(PieceType pt, Case k = NOM) {
    const char* n = piece_name(pt);
    const bool f = fem(pt);
    switch (g_l) {
        case ES: return std::string(k == DAT ? (f ? "a la " : "al ") : k == GEN ? (f ? "de la " : "del ") : k == INS ? (f ? "con la " : "con el ") : (f ? "la " : "el ")) + n;
        case PT: return std::string(k == DAT ? (f ? "à " : "ao ") : k == GEN ? (f ? "da " : "do ") : k == INS ? (f ? "com a " : "com o ") : (f ? "a " : "o ")) + n;
        case FR: return std::string(k == DAT ? (f ? "à la " : "au ") : k == GEN ? (f ? "de la " : "du ") : k == INS ? (f ? "avec la " : "avec le ") : (f ? "la " : "le ")) + n;
        case DE: {
            if (f) return std::string(k == DAT || k == GEN ? "der " : k == INS ? "mit der " : "die ") + n;
            const bool weak = pt == PAWN;   // der Bauer, den Bauern
            if (k == NOM) return std::string("der ") + n;
            if (k == ACC) return std::string("den ") + n + (weak ? "n" : "");
            if (k == DAT || k == INS) return std::string(k == INS ? "mit dem " : "dem ") + n + (weak ? "n" : "");
            return std::string("des ") + n + (weak ? "n" : pt == ROOK ? "s" : "s");
        }
        case RU: return ru_noun(pt, ru_form(k));
        default: return n;
    }
}

// A Turkish piece name with a case ending. For the other languages see art().
std::string pn(PieceType pt, Case c = NOM) {
    if (!g_tr) return g_l == EN ? std::string(piece_name(pt)) : art(pt, c);
    static const char* t[PIECE_TYPE_NB][8] = {
        {"", "", "", "", "", "", "", ""},
        {"piyon", "piyonu", "piyona", "piyonda", "piyondan", "piyonun", "piyonla", "piyonu"},
        {"at", "atı", "ata", "atta", "attan", "atın", "atla", "atı"},
        {"fil", "fili", "file", "filde", "filden", "filin", "fille", "fili"},
        {"kale", "kaleyi", "kaleye", "kalede", "kaleden", "kalenin", "kaleyle", "kalesi"},
        {"vezir", "veziri", "vezire", "vezirde", "vezirden", "vezirin", "vezirle", "veziri"},
        {"şah", "şahı", "şaha", "şahta", "şahtan", "şahın", "şahla", "şahı"},
    };
    return t[pt][c];
}

const char* side_name(Color c) { return c == WHITE ? L("White", "Beyaz", "las blancas", "Weiß", "les Blancs", "белые", "as brancas", "सफ़ेद", "Putih", "Puti")
                                                   : L("Black", "Siyah", "las negras", "Schwarz", "les Noirs", "чёрные", "as pretas", "काला", "Hitam", "Itim"); }

// The side name in a case: Turkish "Beyazın, Siyaha"; es "a las blancas, de las negras"; fr "aux Blancs";
// pt "às brancas"; de "von Weiß"; ru "белых, чёрным". English: the plain name. It is lower case in es, fr, pt and ru;
// use SIDE() at the start of a sentence.
std::string side(Color c, Case k = NOM) {
    const bool w = c == WHITE;
    switch (g_l) {
        case TR: {
            static const char* tw[] = {"Beyaz", "Beyazı", "Beyaza", "Beyazda", "Beyazdan", "Beyazın", "Beyazla"};
            static const char* tb[] = {"Siyah", "Siyahı", "Siyaha", "Siyahta", "Siyahtan", "Siyahın", "Siyahla"};
            return w ? tw[k] : tb[k];
        }
        case ES: return std::string(k == ACC || k == DAT ? "a las " : k == GEN ? "de las " : k == INS ? "con las " : "las ") + (w ? "blancas" : "negras");
        case PT: return std::string(k == ACC ? "as " : k == DAT ? "às " : k == GEN ? "das " : k == INS ? "com as " : "as ") + (w ? "brancas" : "pretas");
        case FR: return std::string(k == DAT ? "aux " : k == GEN ? "des " : k == INS ? "avec les " : "les ") + (w ? "Blancs" : "Noirs");
        case DE: return std::string(k == GEN ? "von " : k == INS ? "mit " : "") + (w ? "Weiß" : "Schwarz");
        case RU: {
            static const char* rw[] = {"белые", "белых", "белым", "белых", "белых", "белых", "белыми"};
            static const char* rb[] = {"чёрные", "чёрных", "чёрным", "чёрных", "чёрных", "чёрных", "чёрными"};
            return w ? rw[k] : rb[k];
        }
        case HI: return k == NOM ? side_name(c) : hs(c);   // the postposition is written in the sentence
        case FIL: return std::string(k == GEN ? "ng " : k == DAT || k == LOC ? "sa " : "ang ") + side_name(c);
        default: return side_name(c);
    }
}
std::string capitalize(std::string s);
std::string SIDE(Color c, Case k = NOM) { return capitalize(side(c, k)); }
// "White's" / "Beyazın" (before the noun). In es, fr, pt, de, ru, id and fil it follows the noun: "de las blancas",
// "des Blancs", "von Weiß", "белых", "Putih", "ng Puti". Hindi sentences write hs(c) and का, के or की themselves.
std::string sides(Color c) {
    if (g_l == EN) return std::string(side_name(c)) + "'s";
    return side(c, GEN);
}
// lower-case colour adjective, masculine singular: "white" / "beyaz" / "blanco" / "weiß" / "blanc" / "белый" / "branco"
const char* colour(Color c) { return c == WHITE ? L("white", "beyaz", "blanco", "weiß", "blanc", "белый", "branco", "सफ़ेद", "putih", "puti")
                                                : L("black", "siyah", "negro", "schwarz", "noir", "чёрный", "preto", "काला", "hitam", "itim"); }
// Russian: the colour adjective together with "king" in a case ("белого короля", "белому королю")
std::string ru_king(Color c, Case k) {
    static const char* w[] = {"белый король", "белого короля", "белому королю", "белом короле", "", "белого короля", "белым королём"};
    static const char* b[] = {"чёрный король", "чёрного короля", "чёрному королю", "чёрном короле", "", "чёрного короля", "чёрным королём"};
    return c == WHITE ? w[k] : b[k];
}

std::string sq(Square s) { return square_to_str(s); }

// The case ending of a square in Turkish. It follows the spoken form, letter plus number word (e4 = "e dört"), which
// gives e4'ü, e4'te.
std::string sqc(Square s, Case k) {
    if (!g_tr) return sq(s);
    // per rank 1..8: bir iki üç dört beş altı yedi sekiz
    static const char* t[8][7] = {
        {"", "'i", "'e", "'de", "'den", "'in", "'le"},     {"", "'yi", "'ye", "'de", "'den", "'nin", "'yle"},
        {"", "'ü", "'e", "'te", "'ten", "'ün", "'le"},     {"", "'ü", "'e", "'te", "'ten", "'ün", "'le"},
        {"", "'i", "'e", "'te", "'ten", "'in", "'le"},     {"", "'yı", "'ya", "'da", "'dan", "'nın", "'yla"},
        {"", "'yi", "'ye", "'de", "'den", "'nin", "'yle"}, {"", "'i", "'e", "'de", "'den", "'in", "'le"},
    };
    return sq(s) + t[rank_of(s)][k];
}

// "the knight on e4" / "e4'teki at" / "el caballo de e4" / "der Springer auf e4" / "le cavalier en e4" /
// "конь на e4" / "o cavalo de e4" / "e4 का घोड़ा" / "kuda di e4" / "kabayo sa e4", with the noun in the given case. Hindi has two
// forms: NOM "e4 का घोड़ा", any other case "e4 के घोड़े", to which the sentence adds its postposition.
std::string piece_on_sq(const Position& pos, Square s, Case k = NOM) {
    PieceType pt = type_of(pos.piece_on(s));
    switch (g_l) {
        case TR: return sqc(s, LOC) + "ki " + pn(pt, k);
        case ES: case PT: return art(pt, k) + " de " + sq(s);
        case FR: return art(pt, k) + " en " + sq(s);
        case DE: return art(pt, k) + " auf " + sq(s);
        case RU: return art(pt, k) + " на " + sq(s);
        case HI: return sq(s) + (k == NOM ? " का " : " के ") + hn(pt, k == NOM ? 0 : 1);
        case ID: return std::string(piece_name(pt)) + " di " + sq(s);
        case FIL: return std::string(piece_name(pt)) + " sa " + sq(s);   // the sentence writes ang, ng or sa before it
        default: return std::string("the ") + piece_name(pt) + " on " + sq(s);
    }
}
// the same without the English article: "knight on e4"
std::string piece_on_sq_bare(const Position& pos, Square s, Case k = NOM) {
    if (g_l != EN) return piece_on_sq(pos, s, k);
    return std::string(piece_name(type_of(pos.piece_on(s)))) + " on " + sq(s);
}

// A file in words: "b-file" / "b hattı" / "la columna b" / "die b-Linie" / "la colonne b" / "вертикаль b" /
// "a coluna b" / "b-फ़ाइल" / "lajur b", in the given case
std::string file_word(int f, Case k = NOM) {
    std::string l(1, char('a' + f));
    switch (g_l) {
        case TR: {
            static const char* e[] = {"hattı", "hattını", "hattına", "hattında", "hattından", "hattının", "hattıyla"};
            return l + " " + e[k];
        }
        case ES: return std::string(k == DAT ? "a la" : k == GEN ? "de la" : "la") + " columna " + l;
        case PT: return std::string(k == DAT ? "à" : k == GEN ? "da" : "a") + " coluna " + l;
        case FR: return std::string(k == DAT ? "à la" : k == GEN ? "de la" : "la") + " colonne " + l;
        case DE: return std::string(k == DAT || k == GEN ? "der " : "die ") + l + "-Linie";
        case RU: return std::string(k == INS ? "вертикалью " : (k == GEN || k == DAT || k == LOC) ? "вертикали " : "вертикаль ") + l;
        case HI: return l + "-फ़ाइल";
        case ID: return "lajur " + l;
        default: return l + "-file";
    }
}

// SAN with the piece letters of the commentary language. For display only; PGN output keeps K Q R B N. Hindi,
// Indonesian and Filipino use the English letters, as the app does in its move list.
std::string loc_san(std::string s) {
    if (g_l == EN || g_l == HI || g_l == ID || g_l == FIL) return s;
    // king, queen, rook, bishop, knight
    static const char* letters[7][5] = {
        {"K", "Q", "R", "B", "N"}, {"Ş", "V", "K", "F", "A"}, {"R", "D", "T", "A", "C"}, {"K", "D", "T", "L", "S"},
        {"R", "D", "T", "F", "C"}, {"Кр", "Ф", "Л", "С", "К"}, {"R", "D", "T", "B", "C"},
    };
    const char* const* l = letters[g_l];
    std::string out;
    for (char ch : s) {
        switch (ch) {
            case 'K': out += l[0]; break;
            case 'Q': out += l[1]; break;
            case 'R': out += l[2]; break;
            case 'B': out += l[3]; break;
            case 'N': out += l[4]; break;
            default: out += ch;
        }
    }
    return out;
}
std::string san(const Position& pos, Move m) { return loc_san(PGN::move_to_san(pos, m)); }

// A move in running text: "Nf3" / "Af3 hamlesi". In Turkish the case ending goes on "hamle", never on the SAN itself.
std::string move_word(const std::string& s, Case k = NOM) {
    if (!g_tr) return s;
    static const char* e[] = {"hamlesi", "hamlesini", "hamlesine", "hamlesinde", "hamlesinden", "hamlesinin", "hamlesiyle"};
    return s + " " + e[k];
}

// Picks between phrasings deterministically. The choice depends on the position and the fact, so the same kind of
// fact is not always worded the same way, but a given position always gives the same text. Every call of pick and
// vary is counted in `calls`. A caller can force the choice of one call (force_at = its number) to get the same text
// in another wording; explain_move_forms uses this for the first clause. `log` keeps, per call, a hash of its
// options, how many there are and which one was taken.
struct Phrases {
    uint64_t seed;
    int used = 0;
    int calls = 0;
    int force_at = 0, force_to = 0;
    struct Call { uint32_t hash; int n; int chosen; };
    std::vector<Call> log{};
    size_t choose(std::initializer_list<const char*> opts, size_t natural) {
        ++calls;
        size_t i = natural;
        if (calls == force_at) i = size_t(force_to) % opts.size();
        uint32_t h = 2166136261u;
        for (const char* o : opts) { for (const char* c = o; *c; ++c) h = (h ^ uint8_t(*c)) * 16777619u; h = (h ^ 0xFF) * 16777619u; }
        log.push_back({h, int(opts.size()), int(i)});
        return i;
    }
    const char* pick(std::initializer_list<const char*> opts) {
        uint64_t x = seed + 0x9E3779B97F4A7C15ULL * uint64_t(++used);
        x ^= x >> 31; x *= 0xBF58476D1CE4E5B9ULL; x ^= x >> 29;
        return *(opts.begin() + choose(opts, x % opts.size()));
    }
    // Another wording of a fixed phrase: the first option unless forced. It does not affect later picks, so adding a
    // vary() leaves every other text unchanged.
    const char* vary(std::initializer_list<const char*> opts) { return *(opts.begin() + choose(opts, 0)); }
};

// steps from the nearest edge of the board: 0 on the edge, 3 in the center
int edge_dist(Square s) {
    const int f = int(file_of(s)), r = int(rank_of(s));
    return std::min({f, 7 - f, r, 7 - r});
}

std::string join_list(const std::vector<std::string>& v) {
    if (v.empty()) return "";
    if (v.size() == 1) return v[0];
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) {
        // "threatens bxc4, winning a pawn, and piles up on ...": the inserted part is closed with a comma
        if (i && i + 1 == v.size() && v[i - 1].find(", ") != std::string::npos) s += ",";
        if (i) s += (i + 1 == v.size()) ? L(" and ", " ve ", " y ", " und ", " et ", " и ", " e ", " और ", " dan ", " at ") : ", ";
        s += v[i];
    }
    return s;
}

std::string capitalize(std::string s) {
    // Devanagari has no capitals, and a Hindi sentence may begin with a file letter ("g-फ़ाइल"), which stays small
    if (g_l == HI) return s;
    // square names stay lower case ("d5 is ...", "e5'teki ...")
    if (s.size() >= 2 && s[0] >= 'a' && s[0] <= 'h' && s[1] >= '1' && s[1] <= '8') return s;
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') { s[0] = char(s[0] - 'a' + 'A'); return s; }
    // two-byte UTF-8: Latin-1 letters (é -> É) and Cyrillic (б -> Б, ё -> Ё)
    if (s.size() >= 2 && (unsigned char)(s[0]) >= 0xC3 && (unsigned char)(s[0]) <= 0xD1) {
        unsigned cp = ((unsigned char)(s[0]) & 0x1F) << 6 | ((unsigned char)(s[1]) & 0x3F);
        if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) cp -= 0x20;
        else if (cp >= 0x430 && cp <= 0x44F) cp -= 0x20;
        else if (cp >= 0x450 && cp <= 0x45F) cp -= 0x50;
        else return s;
        s[0] = char(0xC0 | (cp >> 6)); s[1] = char(0x80 | (cp & 0x3F));
    }
    return s;
}

int fullmove_of(const std::string& fen) {
    std::istringstream is(fen);
    std::string f[6];
    for (auto& x : f) is >> x;
    int n = std::atoi(f[5].c_str());
    return n > 0 ? n : 1;
}

Move parse(const Position& pos, const std::string& uci) {
    if (uci.size() < 4) return Move();
    Move m = pos.parse_uci_move(uci);
    if (!m.is_ok() || !pos.is_pseudo_legal(m) || !pos.is_legal(m)) return Move();
    return m;
}

bool no_legal_moves(const Position& pos) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    return ml.empty();
}

int material(const Position& pos, Color c) {
    int v = 0;
    for (int pt = PAWN; pt <= QUEEN; ++pt) v += popcount(pos.pieces(c, PieceType(pt))) * VAL[pt];
    return v;
}

// A move with its number, "12.Nf3" or "12...Nf6", played in `pos` at fullmove `fm`
std::string numbered(const Position& pos, Move m, int fm, bool force_number) {
    std::string s = san(pos, m);
    if (pos.side_to_move() == WHITE) return std::to_string(fm) + "." + s;
    return force_number ? std::to_string(fm) + "..." + s : s;
}

// A line of moves in SAN with move numbers, at most `maxp` plies
std::string line_san(const Position& start, int fm, const std::vector<Move>& line, size_t maxp) {
    Position p = start;
    std::string out;
    std::deque<StateInfo> st;
    for (size_t i = 0; i < line.size() && i < maxp; ++i) {
        if (!out.empty()) out += ' ';
        out += numbered(p, line[i], fm, i == 0);
        if (p.side_to_move() == BLACK) ++fm;
        st.emplace_back();
        p.do_move(line[i], st.back());
    }
    return out;
}

std::vector<Move> parse_line(const Position& start, const std::vector<std::string>& uci) {
    std::vector<Move> out;
    Position p = start;
    std::deque<StateInfo> st;
    for (const auto& u : uci) {
        Move m = parse(p, u);
        if (!m.is_ok()) break;
        out.push_back(m);
        st.emplace_back();
        p.do_move(m, st.back());
    }
    return out;
}

using Motif::LineMaterial;
using Motif::line_material;

// "a piece" given for one or two pawns: "a piece for a pawn". Empty for any other number.
std::string amount_for_pawns(const std::string& what, int k) {
    if (k < 1 || k > 2) return "";
    const bool one = k == 1;
    switch (g_l) {
        case TR: return std::string(one ? "bir piyona" : "iki piyona") + " karşılık " + what;
        case ES: return what + (one ? " por un peón" : " por dos peones");
        case DE: return what + (one ? " für einen Bauern" : " für zwei Bauern");
        case FR: return what + (one ? " contre un pion" : " contre deux pions");
        case RU: return what + (one ? " за пешку" : " за две пешки");
        case PT: return what + (one ? " por um peão" : " por dois peões");
        case HI: return (one ? "एक प्यादे के बदले " : "दो प्यादों के बदले ") + what;
        case ID: return what + (one ? " untuk satu bidak" : " untuk dua bidak");
        case FIL: return what + (one ? " kapalit ng isang pawn" : " kapalit ng dalawang pawn");
        default: return what + (one ? " for a pawn" : " for two pawns");
    }
}

// The material one side is ahead by, from the piece counts: "a piece", "the exchange", "a rook for a pawn". Empty
// when the mix has no short name; the comparison is then not put into words.
std::string amount_words(const int net_in[PIECE_TYPE_NB], int sign) {
    int P = sign * net_in[PAWN], M = sign * (net_in[KNIGHT] + net_in[BISHOP]), R = sign * net_in[ROOK], Q = sign * net_in[QUEEN];
    auto pawns = [](int k) -> std::string {
        if (k == 1) return L("a pawn", "bir piyon", "un peón", "einen Bauern", "un pion", "пешку", "um peão", "एक प्यादा", "satu bidak", "isang pawn");
        if (k == 2) return L("two pawns", "iki piyon", "dos peones", "zwei Bauern", "deux pions", "две пешки", "dois peões", "दो प्यादे", "dua bidak", "dalawang pawn");
        if (k == 3) return L("three pawns", "üç piyon", "tres peones", "drei Bauern", "trois pions", "три пешки", "três peões", "तीन प्यादे", "tiga bidak", "tatlong pawn");
        return "";
    };
    const std::string piece = L("a piece", "bir taş", "una pieza", "eine Figur", "une pièce", "фигуру", "uma peça", "एक मोहरा", "satu perwira", "isang piyesa");
    const std::string rook = L("a rook", "bir kale", "una torre", "einen Turm", "une tour", "ладью", "uma torre", "एक हाथी", "satu benteng", "isang rook");
    const std::string queen = L("a queen", "bir vezir", "una dama", "eine Dame", "une dame", "ферзя", "uma dama", "वज़ीर", "menteri", "reyna");
    const std::string exch = L("the exchange", "kalite", "una calidad", "eine Qualität", "une qualité", "качество", "uma qualidade", "एक्सचेंज", "kualitas", "exchange");
    if (!M && !R && !Q) return P > 0 ? pawns(P) : "";
    if (Q == 1 && !R && !M) return P >= 0 ? (P == 0 ? queen : "") : amount_for_pawns(queen, -P);
    if (R == 1 && M == -1 && !Q) return P == 0 ? exch : "";
    if (R == 1 && !M && !Q) return P == 0 ? rook : amount_for_pawns(rook, -P);
    if (M == 1 && !R && !Q) return P == 0 ? piece : amount_for_pawns(piece, -P);
    return "";
}

// What a side has won, from the change of the piece counts: "a piece for a pawn", "the exchange and a pawn", "the
// queen for a rook". `promos`: pawns the side promoted on the way. A mix without a short name is "material".
std::string net_words(const int net[PIECE_TYPE_NB], int promos) {
    const int M = net[KNIGHT] + net[BISHOP], R = net[ROOK], Q = net[QUEEN];
    const bool new_queen = promos > 0 && Q == 1;
    const int P = net[PAWN] + (new_queen ? promos : 0);   // the pawn that became the queen was not given up
    const std::string any = L("material", "materyal", "material", "Material", "du matériel", "материал", "material", "मटीरियल", "materi", "materyal");
    if (!P && !M && !R && !Q) return any;
    if (!P) {
        if (Q == 1 && !new_queen && R == -1 && !M) return L("the queen for a rook", "bir kaleye karşılık vezir", "la dama por una torre", "die Dame für einen Turm", "la dame contre une tour", "ферзя за ладью", "a dama por uma torre", "एक हाथी के बदले वज़ीर", "menteri untuk satu benteng", "reyna kapalit ng isang rook");
        if (Q == 1 && !new_queen && !R && M == -1) return L("the queen for a piece", "bir taşa karşılık vezir", "la dama por una pieza", "die Dame für eine Figur", "la dame contre une pièce", "ферзя за фигуру", "a dama por uma peça", "एक मोहरे के बदले वज़ीर", "menteri untuk satu perwira", "reyna kapalit ng isang piyesa");
        if (M == 2 && R == -1 && !Q) return L("two pieces for a rook", "bir kaleye karşılık iki taş", "dos piezas por una torre", "zwei Figuren für einen Turm", "deux pièces contre une tour", "две фигуры за ладью", "duas peças por uma torre", "एक हाथी के बदले दो मोहरे", "dua perwira untuk satu benteng", "dalawang piyesa kapalit ng isang rook");
        if (M == 2 && !R && !Q) return L("two pieces", "iki taş", "dos piezas", "zwei Figuren", "deux pièces", "две фигуры", "duas peças", "दो मोहरे", "dua perwira", "dalawang piyesa");
    }
    std::string what;
    if (Q == 1 && !R && !M) {
        const int one[PIECE_TYPE_NB] = {0, 0, 0, 0, 0, 1};
        what = new_queen ? amount_words(one, 1) : std::string(L("the queen", "vezir", "la dama", "die Dame", "la dame", "ферзя", "a dama", "वज़ीर", "menteri", "reyna"));
    } else if (!Q && R == 1 && !M) what = L("a rook", "kale", "una torre", "einen Turm", "une tour", "ладью", "uma torre", "एक हाथी", "satu benteng", "isang rook");
    else if (!Q && !R && M == 1) what = L("a piece", "bir taş", "una pieza", "eine Figur", "une pièce", "фигуру", "uma peça", "एक मोहरा", "satu perwira", "isang piyesa");
    else if (!Q && R == 1 && M == -1) what = L("the exchange", "kalite", "la calidad", "die Qualität", "la qualité", "качество", "a qualidade", "एक्सचेंज", "kualitas", "exchange");
    else if (Q || R || M) return any;
    if (P == 0) return what;
    if (P < 0) {
        const std::string t = what.empty() ? what : amount_for_pawns(what, -P);
        return t.empty() ? any : t;
    }
    const int pawns_only[PIECE_TYPE_NB] = {0, P};
    const std::string pw = amount_words(pawns_only, 1);
    if (pw.empty()) return any;
    return what.empty() ? pw : join_list({what, pw});
}

// The words for a gain of `cp` by `side` along `line`, played from `start`. The piece counts are read at the first
// ply from `from` on where the balance has changed by `cp`. The value alone does not say what was won: a knight for a
// pawn is worth about two pawns.
std::string gain_words(const Position& start, const std::vector<Move>& line, Color side, int cp, size_t from = 0) {
    if (cp < 80) return "";
    Position p = start;
    std::deque<StateInfo> st;
    int c0[PIECE_TYPE_NB] = {}, net[PIECE_TYPE_NB] = {}, promos = 0;
    auto count = [&](int out[PIECE_TYPE_NB]) {
        for (int pt = PAWN; pt <= QUEEN; ++pt) out[pt] = popcount(p.pieces(side, PieceType(pt))) - popcount(p.pieces(~side, PieceType(pt)));
    };
    count(c0);
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i].type_of() == PROMOTION && p.side_to_move() == side) ++promos;
        st.emplace_back();
        p.do_move(line[i], st.back());
        if (i + 1 < from) continue;
        int now[PIECE_TYPE_NB] = {}, v = 0;
        count(now);
        for (int pt = PAWN; pt <= QUEEN; ++pt) { net[pt] = now[pt] - c0[pt]; v += net[pt] * VAL[pt]; }
        if (v == cp) return net_words(net, promos);
    }
    std::fill(std::begin(net), std::end(net), 0);
    return net_words(net, 0);
}

// The exchange that starts with the capture `m`: each side takes back on the same square with its cheapest piece as
// long as that does not lose material
std::vector<Move> exchange_line(const Position& pos, Move m) {
    std::vector<Move> line{m};
    Position p = pos;
    std::deque<StateInfo> st;
    st.emplace_back();
    p.do_move(m, st.back());
    for (;;) {
        MoveList ml;
        MoveGen::generate_legal(p, ml, true);
        Move next;
        for (Move x : ml)
            if (x.to_sq() == m.to_sq() && p.see(x) >= 0 &&
                (!next.is_ok() || VAL[type_of(p.piece_on(x.from_sq()))] < VAL[type_of(p.piece_on(next.from_sq()))])) next = x;
        if (!next.is_ok()) return line;
        line.push_back(next);
        st.emplace_back();
        p.do_move(next, st.back());
    }
}

// What the capture `m` wins by the exchanges on its square. Taking and being taken back can end in several ways, so
// the words name the balance at the end of the exchange.
std::string capture_words(const Position& pos, Move m) {
    const std::vector<Move> line = exchange_line(pos, m);
    const Color us = pos.side_to_move();
    Position p = pos;
    std::deque<StateInfo> st;
    for (Move x : line) { st.emplace_back(); p.do_move(x, st.back()); }
    int v = 0;
    for (int pt = PAWN; pt <= QUEEN; ++pt)
        v += VAL[pt] * (popcount(p.pieces(us, PieceType(pt))) - popcount(p.pieces(~us, PieceType(pt))) -
                        popcount(pos.pieces(us, PieceType(pt))) + popcount(pos.pieces(~us, PieceType(pt))));
    const std::string w = gain_words(pos, line, us, v, line.size());
    const int none[PIECE_TYPE_NB] = {};
    return w.empty() ? net_words(none, 0) : w;
}

// ---------------------------------------------------------------- board facts

Bitboard attacks_of(const Position& pos, Square s, Bitboard occ) {
    Piece pc = pos.piece_on(s);
    if (pc == NO_PIECE) return 0;
    PieceType pt = type_of(pc);
    if (pt == PAWN) return pawn_attacks_bb(color_of(pc), s);
    return attacks_bb(pt, s, occ);
}

// Value of the cheapest `c` piece attacking s (0 if none)
int lowest_attacker(const Position& pos, Square s, Color c) {
    Bitboard a = pos.attackers_to(s) & pos.pieces(c);
    int best = 0;
    while (a) {
        Square f = pop_lsb(a);
        PieceType pt = type_of(pos.piece_on(f));
        int v = pt == KING ? 10000 : VAL[pt];
        if (!best || v < best) best = v;
    }
    return best;
}

// Pieces of `c` (except the king) that can be won: attacked and undefended, or attacked by a cheaper piece
std::vector<Square> loose_pieces(const Position& pos, Color c) {
    std::vector<Square> out;
    Bitboard b = pos.pieces(c) & ~pos.pieces(KING);
    while (b) {
        Square s = pop_lsb(b);
        int la = lowest_attacker(pos, s, ~c);
        if (!la) continue;
        int v = VAL[type_of(pos.piece_on(s))];
        bool defended = (pos.attackers_to(s) & pos.pieces(c)) != 0;
        // an undefended piece next to the enemy king is loose too: the king can take it
        if (!defended || la < v) out.push_back(s);
    }
    std::sort(out.begin(), out.end(), [&](Square a, Square b2) {
        return VAL[type_of(pos.piece_on(a))] > VAL[type_of(pos.piece_on(b2))];
    });
    return out;
}

bool is_loose(const std::vector<Square>& v, Square s) { return std::find(v.begin(), v.end(), s) != v.end(); }

// Finds an overloaded defender of `c`: a piece (not the king) that is the only guard of two or more attacked pieces
// of its own side. Each of those holds only because of the guard, since its cheapest attacker is worth at least as
// much as the piece itself. If the guard moves or is lured away, one of them falls. Returns the defender or SQ_NONE;
// `duties` gets the guarded pieces, most valuable first.
Square overloaded_defender(const Position& pos, Color c, std::vector<Square>& duties) {
    const auto loose = loose_pieces(pos, c);
    Bitboard d = pos.pieces(c) & ~pos.pieces(KING);
    Square best = SQ_NONE;
    int best_value = 0;
    while (d) {
        const Square g = pop_lsb(d);
        if (is_loose(loose, g)) continue;   // a guard that is itself en prise gets its own sentence
        std::vector<Square> mine;
        Bitboard t = pos.pieces(c) & ~pos.pieces(KING) & ~square_bb(g);
        while (t) {
            const Square s = pop_lsb(t);
            const int la = lowest_attacker(pos, s, ~c);
            if (!la || is_loose(loose, s)) continue;
            if (la < VAL[type_of(pos.piece_on(s))]) continue;
            if ((pos.attackers_to(s) & pos.pieces(c)) != square_bb(g)) continue;
            mine.push_back(s);
        }
        if (mine.size() < 2) continue;
        std::sort(mine.begin(), mine.end(), [&](Square a, Square b2) {
            return VAL[type_of(pos.piece_on(a))] > VAL[type_of(pos.piece_on(b2))];
        });
        const int value = VAL[type_of(pos.piece_on(mine[0]))] + VAL[type_of(pos.piece_on(mine[1]))];
        if (value > best_value) { best_value = value; best = g; duties.assign(mine.begin(), mine.begin() + 2); }
    }
    return best;
}

// The targets that the piece on `s` attacks and that are worth attacking: the king, undefended pieces, or pieces
// worth more than the attacker
std::vector<Square> real_targets(const Position& pos, Square s) {
    std::vector<Square> out;
    Piece pc = pos.piece_on(s);
    if (pc == NO_PIECE) return out;
    Color c = color_of(pc);
    int own = type_of(pc) == KING ? 10000 : VAL[type_of(pc)];
    Bitboard t = attacks_of(pos, s, pos.pieces()) & pos.pieces(~c);
    while (t) {
        Square x = pop_lsb(t);
        PieceType pt = type_of(pos.piece_on(x));
        if (pt == KING) { out.push_back(x); continue; }
        if (pt == PAWN) continue;
        bool defended = (pos.attackers_to(x) & pos.pieces(~c)) != 0;
        if (!defended || VAL[pt] > own) out.push_back(x);
    }
    return out;
}

struct Pin { Square pinner, pinned, behind; };

// Pins and skewers by `c`'s sliders against the enemy king or queen. Pinned pawns are ignored.
std::vector<Pin> pins_by(const Position& pos, Color c) {
    std::vector<Pin> out;
    Bitboard sliders = pos.pieces(c, BISHOP, QUEEN) | pos.pieces(c, ROOK);
    while (sliders) {
        Square s = pop_lsb(sliders);
        PieceType pt = type_of(pos.piece_on(s));
        Bitboard targets = pos.pieces(~c, KING) | pos.pieces(~c, QUEEN);
        while (targets) {
            Square t = pop_lsb(targets);
            if (t == s) continue;
            bool diag = file_of(s) != file_of(t) && rank_of(s) != rank_of(t);
            if (!line_bb(s, t)) continue;
            if (diag && pt == ROOK) continue;
            if (!diag && pt == BISHOP) continue;
            Bitboard between = between_bb(s, t) & pos.pieces();
            if (popcount(between) != 1) continue;
            Square mid = lsb(between);
            if (color_of(pos.piece_on(mid)) != ~c) continue;
            PieceType mt = type_of(pos.piece_on(mid));
            if (mt == PAWN || mt == KING || (mt == QUEEN && type_of(pos.piece_on(t)) == QUEEN)) continue;
            if (VAL[mt] >= VAL[type_of(pos.piece_on(t))] && type_of(pos.piece_on(t)) != KING) continue;
            // a queen does not pin anything to a guarded queen: when the piece in between moves, the queens are traded
            if (pt == QUEEN && type_of(pos.piece_on(t)) == QUEEN && (pos.attackers_to(t) & pos.pieces(~c) & ~square_bb(mid))) continue;
            out.push_back({s, mid, t});
        }
    }
    return out;
}

bool has_pin(const std::vector<Pin>& v, const Pin& p) {
    for (auto& x : v) if (x.pinner == p.pinner && x.pinned == p.pinned && x.behind == p.behind) return true;
    return false;
}

// Mate in one for the side to move: the mating move, or Move() if there is none
Move mate_in_one(const Position& pos) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (Move m : ml) {
        if (!pos.gives_check(m)) continue;
        Position p = pos;
        StateInfo st;
        p.do_move(m, st);
        if (no_legal_moves(p)) return m;
    }
    return Move();
}

// The mate threatened by the side that just moved: let the opponent pass, then look for mate in one
Move threatened_mate(const Position& after_move) {
    if (after_move.in_check()) return Move();
    Position p = after_move;
    StateInfo st;
    p.do_null_move(st);
    Move m = mate_in_one(p);
    return m;
}

// The capture that wins the most material by static exchange for the side to move (Move() if none)
Move best_winning_capture(const Position& pos, int* gain = nullptr) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml, true);
    Move best; int bv = 0;
    for (Move x : ml) {
        int v = pos.see(x);
        if (v > bv) { bv = v; best = x; }
    }
    if (gain) *gain = bv;
    return bv >= 100 ? best : Move();
}

// Checks that a threatened capture `t` really wins material. `q` is the position after the opponent's pass, with the
// threatening side to move. After `t` the material search (Refute::outcome: every defence, 3-4 plies) must leave the
// capturing side at least `min_gain` better off than before. Static exchange alone gets pins and overloaded
// defenders wrong.
bool threat_holds(const Position& q, Move t, int min_gain = 100) {
    const Color c = q.side_to_move();
    const int before = material(q, c) - material(q, ~c);
    Position p = q;
    StateInfo st;
    p.do_move(t, st);
    bool ok = true;
    const int after = Refute::outcome(p, ok, 20000);
    return !ok || after - before >= min_gain;
}

// A side with only its king and pawns cannot sensibly be asked to pass. In such endings passing is often the one
// thing it cannot afford (zugzwang), so "if it were its turn again" proves nothing.
bool pass_meaningful(const Position& passer) {
    const Color c = passer.side_to_move();
    return !passer.in_check() && (passer.pieces(c) & ~passer.pieces(c, PAWN, KING));
}

// The threat created by the side that just moved: what it could win if it were its turn again
// A pawn that the exchange count wins may be poisoned (...Qxb2 and the queen is caught) or easily won back (...dxc4 in
// the Queen's Gambit), so a pawn is called takeable, threatened or saved only when a short search agrees. `p` has the
// side to move that takes on `s`. With `passed`, the position before the opponent's pass, the capture must gain about
// four fifths of a pawn against it, and a threat to a piece must also win more than a pawn in the line that the search
// expects. Without `passed`, the capture must be about as good as the best move.
bool capture_holds(const Position& p, Square s, const Position* passed);
Move material_threat(const Position& after_move, int* gain) {
    if (after_move.in_check() || !pass_meaningful(after_move)) return Move();
    Position p = after_move;
    StateInfo st;
    p.do_null_move(st);
    const Move t = best_winning_capture(p, gain);
    return t.is_ok() && threat_holds(p, t) && capture_holds(p, t.to_sq(), &after_move) ? t : Move();
}

// A non-pawn piece of `c` that is attacked by something cheaper, or undefended, and has no safe square to go to
bool trapped(const Position& pos, Square s) {
    Piece pc = pos.piece_on(s);
    if (pc == NO_PIECE) return false;
    PieceType pt = type_of(pc);
    if (pt == PAWN || pt == KING) return false;
    Color c = color_of(pc);
    int la = lowest_attacker(pos, s, ~c);
    bool defended = (pos.attackers_to(s) & pos.pieces(c)) != 0;
    // a knight that attacks a guarded bishop only offers an even trade
    if (!la || (defended && la + 50 >= VAL[pt])) return false;
    Bitboard to = attacks_of(pos, s, pos.pieces()) & ~pos.pieces(c);
    while (to) {
        Square t = pop_lsb(to);
        Piece cap = pos.piece_on(t);
        if (cap != NO_PIECE && VAL[type_of(cap)] + 50 >= VAL[pt]) return false;   // can trade itself off
        int a = lowest_attacker(pos, t, ~c);
        if (!a) return false;
        if (a + 50 >= VAL[pt] && (pos.attackers_to(t) & pos.pieces(c) & ~square_bb(s))) return false;
    }
    return true;
}

// Back-rank weakness: the king on its first rank without an escape square, and an enemy rook or queen on an open file
bool weak_back_rank(const Position& pos, Color c) {
    Square k = pos.king_square(c);
    if (relative_rank(c, k) != RANK_1) return false;
    Bitboard esc = king_attacks_bb(k) & ~pos.pieces(c);
    Bitboard front = c == WHITE ? Rank2BB : Rank7BB;
    while (esc) {
        Square e = pop_lsb(esc);
        if ((square_bb(e) & front) && !(pos.attackers_to(e) & pos.pieces(~c))) return false;
    }
    Bitboard heavy = pos.pieces(~c, ROOK, QUEEN);
    while (heavy) {
        Square h = pop_lsb(heavy);
        if (!(file_bb(file_of(h)) & pos.pieces(PAWN))) return true;
    }
    return false;
}

// ---------------------------------------------------------------- pawn structure

Bitboard adjacent_files(File f) {
    Bitboard b = 0;
    if (f > FILE_A) b |= file_bb(File(f - 1));
    if (f < FILE_H) b |= file_bb(File(f + 1));
    return b;
}

Bitboard forward_span(Color c, Square s) {
    Bitboard b = 0;
    for (int r = rank_of(s) + (c == WHITE ? 1 : -1); r >= 0 && r < 8; r += (c == WHITE ? 1 : -1))
        b |= rank_bb(Rank(r));
    return b;
}

bool is_passed(const Position& pos, Color c, Square s) {
    Bitboard zone = (file_bb(file_of(s)) | adjacent_files(file_of(s))) & forward_span(c, s);
    return !(zone & pos.pieces(~c, PAWN));
}

Bitboard passed_pawns(const Position& pos, Color c) {
    Bitboard b = pos.pieces(c, PAWN), out = 0;
    while (b) { Square s = pop_lsb(b); if (is_passed(pos, c, s)) out |= square_bb(s); }
    return out;
}

Bitboard isolated_pawns(const Position& pos, Color c) {
    Bitboard b = pos.pieces(c, PAWN), out = 0;
    while (b) { Square s = pop_lsb(b); if (!(adjacent_files(file_of(s)) & pos.pieces(c, PAWN))) out |= square_bb(s); }
    return out;
}

bool no_pieces(const Position& pos, Color c) { return !(pos.pieces(c) & ~pos.pieces(PAWN) & ~pos.pieces(KING)); }
bool bare_king(const Position& pos, Color c) { return popcount(pos.pieces(c)) == 1; }

// Side c has more material and still little chance to win: no pawns and less than a rook more in pieces (rook and
// knight against rook, rook against bishop), a lone minor piece or two knights, or a wrong bishop with its rook's
// pawns. An even score then comes from the kind of ending and is no compensation for the other side.
bool cannot_use_lead(const Position& pos, Color c) {
    const Bitboard minors = pos.pieces(c) & (pos.pieces(KNIGHT) | pos.pieces(BISHOP)), pw = pos.pieces(c, PAWN);
    if (pos.pieces(c, ROOK) || pos.pieces(c, QUEEN)) {
        int lead = 0;
        for (int pt = KNIGHT; pt <= QUEEN; ++pt) lead += VAL[pt] * (popcount(pos.pieces(c, PieceType(pt))) - popcount(pos.pieces(~c, PieceType(pt))));
        return !pw && lead < 400;
    }
    if (!pw) return popcount(minors) <= 1 || !pos.pieces(c, BISHOP) || material(pos, c) - material(pos, ~c) + VAL[PAWN] * popcount(pos.pieces(~c, PAWN)) < 400;
    if (popcount(minors) != 1 || !pos.pieces(c, BISHOP)) return false;
    // the bishop does not control the corner where all pawns promote
    const bool a = !(pw & ~FileABB), h = !(pw & ~FileHBB);
    if (!a && !h) return false;
    const Square promo = make_square(a ? FILE_A : FILE_H, c == WHITE ? RANK_8 : RANK_1), b = lsb(pos.pieces(c, BISHOP));
    return ((int(file_of(b)) + int(rank_of(b))) & 1) != ((int(file_of(promo)) + int(rank_of(promo))) & 1);
}

// Rule of the square: can the defending king stop the passed pawn on s without help, by reaching the promotion square
// or taking the pawn in time? The double step of a pawn on its second rank is taken into account.
bool king_catches(const Position& pos, Square s) {
    const Color att = color_of(pos.piece_on(s)), def = ~att;
    const Square promo = make_square(file_of(s), att == WHITE ? RANK_8 : RANK_1);
    int steps = 7 - int(relative_rank(att, s));
    if (relative_rank(att, s) == RANK_2) --steps;
    const int d = distance(pos.king_square(def), promo);
    return pos.side_to_move() == def ? d <= steps + 1 : d <= steps;   // it may also take the new queen
}

// With only the kings and the pawn on s left, does the pawn promote? Its own king may help it.
bool promotes_alone(const Position& pos, Square s) {
    std::string fen;
    for (int r = 7; r >= 0; --r) {
        for (int f = 0; f < 8; ++f) {
            const Square x = make_square(File(f), Rank(r));
            const Piece pc = pos.piece_on(x);
            fen += x == s ? (color_of(pc) == WHITE ? 'P' : 'p') : pc == W_KING ? 'K' : pc == B_KING ? 'k' : '1';
        }
        if (r) fen += '/';
    }
    Position alone;
    bool win = false;
    return alone.set_fen(fen + (pos.side_to_move() == WHITE ? " w - - 0 1" : " b - - 0 1")) && KPK::probe(alone, win) && win;
}

// A passed pawn of side c that is at least three files away from every other pawn
Square outside_passer(const Position& pos, Color c, Bitboard passed) {
    for (Bitboard b = passed; b; ) {
        const Square s = pop_lsb(b);
        Bitboard others = pos.pieces(PAWN) & ~square_bb(s);
        if (!others) continue;
        bool far = true;
        while (others) { if (std::abs(int(file_of(pop_lsb(others))) - int(file_of(s))) < 3) { far = false; break; } }
        if (far) return s;
    }
    return SQ_NONE;
}

// Why the position is a draw although one side has more material: the fifty-move rule, or a lone king against pieces
// that cannot force mate. Empty when neither applies.
std::string draw_reason(const Position& pos) {
    if (pos.rule50_count() >= 100) return L("fifty moves without a capture or a pawn move allow a draw claim",
                                            "elli hamledir taş alınmadı ve piyon sürülmedi, beraberlik istenebilir", "cincuenta jugadas sin capturas ni movimientos de peón permiten reclamar tablas", "fünfzig Züge ohne Schlagen und ohne Bauernzug erlauben, Remis zu reklamieren", "cinquante coups sans prise ni coup de pion permettent de réclamer la nulle", "пятьдесят ходов без взятий и ходов пешками дают право потребовать ничью", "cinquenta lances sem captura nem lance de peão permitem reivindicar o empate", "बिना किसी मार या प्यादे की चाल के पचास चालें हो चुकी हैं और ड्रॉ का दावा किया जा सकता है", "lima puluh langkah tanpa pemukulan atau langkah bidak memungkinkan klaim remis", "puwede nang mag-claim ng tabla pagkatapos ng limampung tira nang walang kain o tira ng pawn");
    for (Color c : {WHITE, BLACK}) {
        if (!bare_king(pos, ~c) || pos.pieces(c, PAWN) || pos.pieces(c, ROOK) || pos.pieces(c, QUEEN)) continue;
        const Bitboard n = pos.pieces(c, KNIGHT), b = pos.pieces(c, BISHOP);
        const bool light_b = (b & 0x55AA55AA55AA55AAULL) != 0, dark_b = (b & ~0x55AA55AA55AA55AAULL) != 0;
        if (!n && !b) return "";
        if (popcount(n | b) == 1) return X8(std::string(n ? "un caballo solo" : "un alfil solo") + " no puede dar mate", std::string(n ? "ein einzelner Springer" : "ein einzelner Läufer") + " kann nicht mattsetzen", std::string(n ? "un cavalier seul" : "un fou seul") + " ne peut pas mater", std::string(n ? "один конь" : "один слон") + " не может поставить мат", std::string(n ? "um cavalo sozinho" : "um bispo sozinho") + " não pode dar mate",
                        std::string("अकेला ") + (n ? "घोड़ा" : "ऊँट") + " मात नहीं दे सकता",
                        std::string(n ? "kuda" : "gajah") + " sendirian tidak bisa memberi mat",
                        std::string("hindi makaka-mate ang nag-iisang ") + (n ? "kabayo" : "bishop")) g_tr ? std::string("tek bir ") + (n ? "at" : "fil") + " mat edemez"
                                              : std::string("a lone ") + (n ? "knight" : "bishop") + " cannot mate";
        if (!b && popcount(n) == 2) return L("two knights cannot force mate", "iki at zorla mat edemez", "dos caballos no pueden forzar el mate", "zwei Springer können nicht zwingend mattsetzen", "deux cavaliers ne peuvent pas forcer le mat", "два коня не могут форсировать мат", "dois cavalos não conseguem forçar o mate", "दो घोड़े ज़बरदस्ती मात नहीं दे सकते", "dua kuda tidak bisa memaksakan mat", "hindi kayang ipilit ng dalawang kabayo ang mate");
        if (!n && !(light_b && dark_b)) return L("bishops that all run on the same colour cannot mate", "hepsi aynı renkte giden filler mat edemez", "alfiles que van todos por el mismo color no pueden dar mate", "Läufer, die alle auf derselben Farbe laufen, können nicht mattsetzen", "des fous qui vont tous sur la même couleur ne peuvent pas mater", "слоны одного цвета не могут поставить мат", "bispos que andam todos na mesma cor não podem dar mate", "एक ही रंग के खानों पर चलने वाले ऊँट मात नहीं दे सकते", "gajah-gajah yang semuanya berjalan di petak sewarna tidak bisa memberi mat", "hindi makaka-mate ang mga bishop na pare-parehong nasa iisang kulay ng square");
    }
    return "";
}

// ---------------------------------------------------------------- the wrong bishop
// King, one bishop and pawns, all on one rook file, against a bare king, where the bishop does not control the
// promotion square. The bishop can never drive the king out of the corner. Once the defending king is in the 2x2 box
// at the corner the draw is certain: nothing can attack the corner square (not the bishop, not a rook's pawn, and the
// attacking king would have to stand next to the defending one), so the king never has to leave and is never mated,
// and a pawn that promotes in the corner is taken.
// `draw` gets this reason. If the king is not in the box yet, `note` gets the condition for the win instead.
void wrong_bishop(const Position& pos, std::string& draw, std::string& note) {
    for (Color c : {WHITE, BLACK}) {
        const Bitboard pw = pos.pieces(c, PAWN);
        if (!bare_king(pos, ~c) || popcount(pos.pieces(c, BISHOP)) != 1 || !pw || pos.pieces(c, KNIGHT) || pos.pieces(c, ROOK) || pos.pieces(c, QUEEN)) continue;
        const bool a = !(pw & ~FileABB), h = !(pw & ~FileHBB);
        if (!a && !h) continue;
        const Square promo = make_square(a ? FILE_A : FILE_H, c == WHITE ? RANK_8 : RANK_1);
        const Square b = lsb(pos.pieces(c, BISHOP));
        const bool dark = [](Square x) { return ((int(file_of(x)) + int(rank_of(x))) & 1) == 0; }(promo);
        // this bishop does control the promotion square
        if ((((int(file_of(b)) + int(rank_of(b))) & 1) == 0) == dark) return;
        const Square dk = pos.king_square(~c);
        const bool in_box = distance(dk, promo) <= 1;
        const std::string pf(1, a ? 'a' : 'h');
        if (in_box) {
            switch (g_l) {
                case TR: draw = sides(c) + " fili, " + pf + " piyonunun terfi edeceği " + sq(promo) + " karesini kontrol edemez ve " + sides(~c) + " şahı o köşeyi tutuyor"; break;
                case ES: draw = "el alfil " + sides(c) + " no puede controlar " + sq(promo) + ", la casilla de coronación del peón " + pf + ", y el rey " + sides(~c) + " ocupa esa esquina"; break;
                case DE: draw = std::string("der ") + (c == WHITE ? "weiße" : "schwarze") + " Läufer kann " + sq(promo) + ", das Umwandlungsfeld des " + pf + "-Bauern, nicht kontrollieren, und der " + (c == WHITE ? "schwarze" : "weiße") + " König hält diese Ecke"; break;
                case FR: draw = "le fou " + sides(c) + " ne peut pas contrôler " + sq(promo) + ", la case de promotion du pion " + pf + ", et le roi " + sides(~c) + " tient ce coin"; break;
                case RU: draw = std::string(c == WHITE ? "белый" : "чёрный") + " слон не может контролировать " + sq(promo) + ", поле превращения пешки " + pf + ", а " + (c == WHITE ? "чёрный" : "белый") + " король удерживает этот угол"; break;
                case PT: draw = "o bispo " + sides(c) + " não pode controlar " + sq(promo) + ", a casa de promoção do peão " + pf + ", e o rei " + sides(~c) + " segura esse canto"; break;
                case HI: draw = std::string(hs(c)) + " का ऊँट " + sq(promo) + " को नहीं ढक सकता, जहाँ " + pf + "-प्यादा प्रमोट होता है, और " + hs(~c) + " का राजा उस कोने को थामे है"; break;
                case ID: draw = "gajah " + sides(c) + " tidak bisa menguasai " + sq(promo) + ", tempat bidak " + pf + " berpromosi, dan raja " + sides(~c) + " menjaga sudut itu"; break;
                case FIL: draw = "hindi kayang kontrolin ng bishop " + sides(c) + " ang " + sq(promo) + ", kung saan magpo-promote ang " + pf + "-pawn, at binabantayan ng hari " + sides(~c) + " ang sulok na iyon"; break;
                default: draw = sides(c) + " bishop cannot control " + sq(promo) + ", where the " + pf + "-pawn promotes, and " + sides(~c) + " king holds that corner";
            }
        } else {
            switch (g_l) {
                case TR: note = sides(c) + " fili " + sqc(promo, ACC) + " kontrol edemediği için " + pf + " piyonu ancak " + sides(~c) + " şahı " + sq(promo) + " köşesinden uzak tutulursa kazanır."; break;
                case ES: note = "Como el alfil " + sides(c) + " no controla " + sq(promo) + ", el peón " + pf + " solo gana si el rey " + sides(~c) + " queda lejos de la esquina " + sq(promo) + "."; break;
                case DE: note = std::string("Da der ") + (c == WHITE ? "weiße" : "schwarze") + " Läufer " + sq(promo) + " nicht kontrolliert, gewinnt der " + pf + "-Bauer nur, wenn der " + (c == WHITE ? "schwarze" : "weiße") + " König von der Ecke " + sq(promo) + " ferngehalten wird."; break;
                case FR: note = "Comme le fou " + sides(c) + " ne contrôle pas " + sq(promo) + ", le pion " + pf + " ne gagne que si le roi " + sides(~c) + " est tenu loin du coin " + sq(promo) + "."; break;
                case RU: note = std::string("Слон ") + sides(c) + " не контролирует " + sq(promo) + ", поэтому пешка " + pf + " выигрывает, только если " + ru_king(~c, ACC) + " не пустить в угол " + sq(promo) + "."; break;
                case PT: note = "Como o bispo " + sides(c) + " não controla " + sq(promo) + ", o peão " + pf + " só vence se o rei " + sides(~c) + " ficar longe do canto " + sq(promo) + "."; break;
                case HI: note = "चूँकि " + std::string(hs(c)) + " का ऊँट " + sq(promo) + " को नहीं ढकता, " + pf + "-प्यादा तभी जीतता है जब " + hs(~c) + " के राजा को " + sq(promo) + " के कोने से दूर रखा जाए."; break;
                case ID: note = "Karena gajah " + sides(c) + " tidak menguasai " + sq(promo) + ", bidak " + pf + " hanya menang jika raja " + sides(~c) + " dijauhkan dari sudut " + sq(promo) + "."; break;
                case FIL: note = "Dahil hindi kontrolado ng bishop " + sides(c) + " ang " + sq(promo) + ", mananalo lang ang " + pf + "-pawn kung mailalayo ang hari " + sides(~c) + " sa sulok na " + sq(promo) + "."; break;
                default: note = "As " + sides(c) + " bishop does not control " + sq(promo) + ", the " + pf + "-pawn only wins if " + sides(~c) + " king is kept out of the " + sq(promo) + " corner.";
            }
        }
        return;
    }
}

// ---------------------------------------------------------------- king and pawn against king (exact)

// The key squares of a pawn of side c: if the attacking king stands on one of them and the pawn is safe, the pawn
// promotes. For a pawn on its 2nd to 4th rank these are the three squares two ranks ahead; on the 5th or 6th rank the
// three squares one rank ahead and the three squares two ranks ahead; for a rook's pawn the two squares on the
// neighbouring file next to the promotion square. A pawn on the 7th rank has none (0).
Bitboard key_squares(Color c, Square p) {
    const int f = int(file_of(p)), rr = int(relative_rank(c, p));
    Bitboard out = 0;
    auto add = [&](int file, int rel) {
        if (file < 0 || file > 7 || rel < 0 || rel > 7) return;
        out |= square_bb(make_square(File(file), relative_rank(c, Rank(rel))));
    };
    if (f == 0 || f == 7) { add(f == 0 ? 1 : 6, 6); add(f == 0 ? 1 : 6, 7); return out; }
    if (rr >= 1 && rr <= 3) for (int x = f - 1; x <= f + 1; ++x) add(x, rr + 2);
    else if (rr == 4 || rr == 5) for (int x = f - 1; x <= f + 1; ++x) { add(x, rr + 1); add(x, rr + 2); }
    return out;
}

// Opposition: the kings stand on one file, rank or diagonal with an odd number of squares between them, and the side
// that is NOT to move "has" it. Returns 0 for none, 1 for direct (one square between, on a file or rank), 2 for
// distant (three or five squares), 3 for diagonal.
int opposition(Square a, Square b) {
    const int df = std::abs(int(file_of(a)) - int(file_of(b))), dr = std::abs(int(rank_of(a)) - int(rank_of(b)));
    if (df == 0 || dr == 0) {
        const int d = df + dr;
        return d == 2 ? 1 : (d == 4 || d == 6) ? 2 : 0;
    }
    return (df == dr && df % 2 == 0) ? 3 : 0;
}

// Words for the exact K+P vs K result.
// `fact` (a win): the attacking king stands on a key square.
// `why_draw` (a draw): the defending king takes the pawn, or it stands in front of the pawn and the attacking king
// cannot force its way to the key squares; the opposition is mentioned when the defender has it. Empty when there is
// nothing exact to say.
// `zugzwang`: the result depends on who is to move, and the side to move would rather pass.
struct KpkNote { bool is = false; bool win = false; bool opp = false; std::string fact, why_draw, zugzwang; };
KpkNote kpk_note(const Position& pos) {
    KpkNote n;
    if (!KPK::probe(pos, n.win)) return n;
    n.is = true;
    const Square p = lsb(pos.pieces(PAWN));
    const Color att = color_of(pos.piece_on(p)), def = ~att;
    const Square ak = pos.king_square(att), dk = pos.king_square(def);
    // Look up the same position with the other side to move. There is no such position when the side to move is in
    // check. It is zugzwang only for a side that would like to pass; when the winner is to move, having the move is a
    // gain.
    if (!pos.in_check() && (pos.side_to_move() == def) == n.win) {
        Position q = pos;
        StateInfo st;
        q.do_null_move(st);
        bool other = n.win;
        if (KPK::probe(q, other) && other != n.win) {
            const Color z = pos.side_to_move();   // in a win the defender has to give way, in a draw the attacker
            switch (g_l) {
                case TR: n.zugzwang = SIDE(z) + " zugzwangda: hamle sırası " + side(~z, LOC) + " olsaydı " + (n.win ? "oyun berabere biterdi." : "piyon terfi ederdi."); break;
                case ES: n.zugzwang = SIDE(z) + " están en zugzwang: si tocara mover a " + side(~z) + ", " + (n.win ? "sería tablas." : "el peón coronaría."); break;
                case DE: n.zugzwang = SIDE(z) + " ist im Zugzwang: Wäre " + side(~z) + " am Zug, " + (n.win ? "wäre es remis." : "käme der Bauer zur Umwandlung."); break;
                case FR: n.zugzwang = SIDE(z) + " sont en zugzwang : si c'était aux " + (~z == WHITE ? "Blancs" : "Noirs") + " de jouer, " + (n.win ? "ce serait nulle." : "le pion irait à dame."); break;
                case RU: n.zugzwang = SIDE(z) + " в цугцванге: при ходе " + (~z == WHITE ? "белых" : "чёрных") + (n.win ? " была бы ничья." : " пешка прошла бы в ферзи."); break;
                case PT: n.zugzwang = SIDE(z) + " estão em zugzwang: se fosse a vez das " + (~z == WHITE ? "brancas" : "pretas") + ", " + (n.win ? "seria empate." : "o peão seria promovido."); break;
                case HI: n.zugzwang = std::string(side_name(z)) + " ज़ुगज़्वांग में है: अगर चाल " + hs(~z) + " की होती तो " + (n.win ? "बाज़ी ड्रॉ होती." : "प्यादा प्रमोट हो जाता."); break;
                case ID: n.zugzwang = std::string(side_name(z)) + " terkena zugzwang: seandainya " + side_name(~z) + " yang melangkah, " + (n.win ? "hasilnya remis." : "bidaknya akan berpromosi."); break;
                case FIL: n.zugzwang = "Nasa zugzwang ang " + std::string(side_name(z)) + ": kung ang " + side_name(~z) + " ang titira, " + (n.win ? "tabla sana." : "magpo-promote sana ang pawn."); break;
                default: n.zugzwang = std::string(side_name(z)) + " is in zugzwang: with " + side_name(~z) + " to move " + (n.win ? "it would be a draw." : "the pawn would promote.");
            }
        }
    }
    const Bitboard keys = key_squares(att, p);
    std::vector<std::string> ks;
    for (Bitboard b = keys; b; ) ks.push_back(sq(pop_lsb(b)));
    const std::string list = join_list(ks);
    if (n.win) {
        if (!(keys & square_bb(ak))) return n;
        switch (g_l) {
            case TR: n.fact = sides(att) + " " + sqc(ak, LOC) + "ki şahı " + sqc(p, LOC) + "ki piyonun anahtar karelerinden birinde (" + list + "), bu yüzden piyon terfi edecek."; break;
            case ES: n.fact = "El rey " + sides(att) + " en " + sq(ak) + " ocupa una casilla clave del peón de " + sq(p) + " (" + list + "), así que el peón coronará."; break;
            case DE: n.fact = std::string("Der ") + (att == WHITE ? "weiße" : "schwarze") + " König auf " + sq(ak) + " steht auf einem Schlüsselfeld des Bauern auf " + sq(p) + " (" + list + "), daher kommt der Bauer zur Umwandlung."; break;
            case FR: n.fact = "Le roi " + sides(att) + " en " + sq(ak) + " occupe une case clé du pion en " + sq(p) + " (" + list + ") : le pion ira à dame."; break;
            case RU: n.fact = "Король " + sides(att) + " на " + sq(ak) + " стоит на ключевом поле пешки " + sq(p) + " (" + list + "), поэтому пешка пройдёт в ферзи."; break;
            case PT: n.fact = "O rei " + sides(att) + " em " + sq(ak) + " ocupa uma casa-chave do peão de " + sq(p) + " (" + list + "), então o peão vai promover."; break;
            case HI: n.fact = sq(ak) + " पर " + hs(att) + " का राजा " + sq(p) + " के प्यादे के एक अहम खाने (" + list + ") पर है, इसलिए प्यादा प्रमोट होगा."; break;
            case ID: n.fact = "Raja " + sides(att) + " di " + sq(ak) + " berdiri di petak kunci bidak di " + sq(p) + " (" + list + "), jadi bidak itu akan berpromosi."; break;
            case FIL: n.fact = "Ang hari " + sides(att) + " sa " + sq(ak) + " ay nasa key square ng pawn sa " + sq(p) + " (" + list + "), kaya magpo-promote ang pawn."; break;
            default: n.fact = sides(att) + " king on " + sq(ak) + " stands on a key square of the pawn on " + sq(p) + " (" + list + "), so the pawn will promote.";
        }
        return n;
    }
    // the defending king takes the pawn at once
    if (pos.side_to_move() == def && distance(dk, p) == 1 && distance(ak, p) > 1) {
        n.why_draw = X8("el rey " + sides(def) + " captura el peón de " + sq(p), std::string("der ") + (def == WHITE ? "weiße" : "schwarze") + " König schlägt den Bauern auf " + sq(p),
                        "le roi " + sides(def) + " prend le pion en " + sq(p), "король " + sides(def) + " забирает пешку " + sq(p), "o rei " + sides(def) + " captura o peão de " + sq(p),
                        std::string(hs(def)) + " का राजा " + sq(p) + " का प्यादा ले लेता है",
                        "raja " + sides(def) + " memukul bidak di " + sq(p),
                        "kakainin ng hari " + sides(def) + " ang pawn sa " + sq(p))
                     g_tr ? sides(def) + " şahı " + sqc(p, LOC) + "ki piyonu alır" : sides(def) + " king takes the pawn on " + sq(p);
        return n;
    }
    // The textbook draw: the defending king is in front of the pawn (on its file or a neighbouring one) and the
    // attacking king is not on a key square. Draws in which the pawn is simply lost do not count.
    if (!keys || (keys & square_bb(ak)) || std::abs(int(file_of(dk)) - int(file_of(p))) > 1 || relative_rank(att, dk) <= relative_rank(att, p)) return n;
    n.opp = pos.side_to_move() == att && opposition(ak, dk) != 0;
    switch (g_l) {
        case TR: n.why_draw = sides(att) + " şahı " + sqc(p, LOC) + "ki piyonun anahtar karelerine (" + list + ") zorla giremez" + (n.opp ? std::string(" ve opozisyon ") + side(def, LOC) : std::string()); break;
        case ES: n.why_draw = "el rey " + sides(att) + " no puede forzar el paso a las casillas clave del peón de " + sq(p) + " (" + list + ")" + (n.opp ? ", y " + side(def) + " tienen la oposición" : std::string()); break;
        case DE: n.why_draw = std::string("der ") + (att == WHITE ? "weiße" : "schwarze") + " König kann sich den Weg zu den Schlüsselfeldern des Bauern auf " + sq(p) + " (" + list + ") nicht erzwingen" + (n.opp ? ", und " + side(def) + " hat die Opposition" : std::string()); break;
        case FR: n.why_draw = "le roi " + sides(att) + " ne peut pas forcer l'accès aux cases clés du pion en " + sq(p) + " (" + list + ")" + (n.opp ? ", et " + side(def) + " ont l'opposition" : std::string()); break;
        case RU: n.why_draw = std::string(att == WHITE ? "белый" : "чёрный") + " король не может пробиться на ключевые поля пешки " + sq(p) + " (" + list + ")" + (n.opp ? ", и оппозиция у " + side(def, GEN) : std::string()); break;
        case PT: n.why_draw = "o rei " + sides(att) + " não consegue forçar a entrada nas casas-chave do peão de " + sq(p) + " (" + list + ")" + (n.opp ? ", e " + side(def) + " têm a oposição" : std::string()); break;
        case HI: n.why_draw = std::string(hs(att)) + " का राजा " + sq(p) + " के प्यादे के अहम खानों (" + list + ") तक ज़बरदस्ती नहीं पहुँच सकता" + (n.opp ? std::string(", और ऑपोज़िशन ") + hs(def) + " के पास है" : std::string()); break;
        case ID: n.why_draw = "raja " + sides(att) + " tidak bisa memaksakan jalan ke petak-petak kunci bidak di " + sq(p) + " (" + list + ")" + (n.opp ? ", dan " + std::string(side_name(def)) + " memegang oposisi" : std::string()); break;
        case FIL: n.why_draw = "hindi maipipilit ng hari " + sides(att) + " ang daan papunta sa mga key square ng pawn sa " + sq(p) + " (" + list + ")" + (n.opp ? ", at hawak ng " + std::string(side_name(def)) + " ang opposition" : std::string()); break;
        default: n.why_draw = sides(att) + " king cannot force its way to the key squares of the pawn on " + sq(p) + " (" + list + ")" + (n.opp ? ", and " + std::string(side_name(def)) + " has the opposition" : std::string());
    }
    return n;
}

int doubled_files(const Position& pos, Color c, std::vector<char>* files = nullptr) {
    int n = 0;
    for (int f = 0; f < 8; ++f)
        if (popcount(pos.pieces(c, PAWN) & file_bb(File(f))) >= 2) { ++n; if (files) files->push_back(char('a' + f)); }
    return n;
}

// Pawns in front of the king, on its file and the two beside it, up to two ranks ahead
Bitboard shield(const Position& pos, Color c) {
    Square k = pos.king_square(c);
    Bitboard files = file_bb(file_of(k)) | adjacent_files(file_of(k));
    Bitboard ranks = 0;
    for (int d = 1; d <= 2; ++d) {
        int r = rank_of(k) + (c == WHITE ? d : -d);
        if (r >= 0 && r < 8) ranks |= rank_bb(Rank(r));
    }
    return pos.pieces(c, PAWN) & files & ranks;
}

bool castled_or_safe(const Position& pos, Color c) {
    Square k = pos.king_square(c);
    return relative_rank(c, k) == RANK_1 && (file_of(k) >= FILE_F || file_of(k) <= FILE_C);
}

int opening_phase(const Position& pos) {
    int np = popcount(pos.pieces(KNIGHT, BISHOP)) + 2 * popcount(pos.pieces(ROOK)) + 4 * popcount(pos.pieces(QUEEN));
    return np;   // 24 in the starting position
}

int undeveloped(const Position& pos, Color c) {
    Bitboard back = c == WHITE ? Rank1BB : Rank8BB;
    return popcount(pos.pieces(c, KNIGHT, BISHOP) & back);
}

bool open_file(const Position& pos, File f) { return !(pos.pieces(PAWN) & file_bb(f)); }
bool half_open_for(const Position& pos, Color c, File f) { return !(pos.pieces(c, PAWN) & file_bb(f)) && (pos.pieces(~c, PAWN) & file_bb(f)); }

// ---------------------------------------------------------------- further structure notes

// Defined with the route finders further down
bool rook_reaches_pawn(const Position& pos, Color a, Square s);
int pressure_on(const Position& pos, Color side, Square s);
bool can_take_file(const Position& pos, Color c, File f);

// A backward pawn: no neighbouring pawn can protect it any more (they are all further forward or gone), its stop
// square is covered by an enemy pawn, and no enemy pawn stands in front of it on its file, so enemy rooks can attack
// it there.
Square backward_pawn(const Position& pos, Color c) {
    Bitboard b = pos.pieces(c, PAWN);
    while (b) {
        Square s = pop_lsb(b);
        Rank rr = relative_rank(c, s);
        if (rr < RANK_2 || rr > RANK_4) continue;
        Bitboard behind_or_level = 0;
        for (int r = 0; r < 8; ++r)
            if ((c == WHITE && r <= rank_of(s)) || (c == BLACK && r >= rank_of(s))) behind_or_level |= rank_bb(Rank(r));
        // a neighbour can still support it
        if (adjacent_files(file_of(s)) & behind_or_level & pos.pieces(c, PAWN)) continue;
        if (!(adjacent_files(file_of(s)) & pos.pieces(c, PAWN))) continue;         // isolated, which has its own sentence
        Square stop = Square(int(s) + (c == WHITE ? 8 : -8));
        if (!(pawn_attacks_bb(c, stop) & pos.pieces(~c, PAWN))) continue;          // no enemy pawn covers the stop square
        if (file_bb(file_of(s)) & forward_span(c, s) & pos.pieces(~c, PAWN)) continue;    // an enemy pawn closes the file
        return s;
    }
    return SQ_NONE;
}

// Facts about the structure that the evaluation terms do not name: a rook on the seventh rank, a backward pawn, a
// pawn majority on one wing. At most two, the most concrete first.
std::vector<std::string> structure_notes(const Position& pos) {
    std::vector<std::string> out;
    for (Color c : {WHITE, BLACK}) {
        Bitboard r7 = pos.pieces(c, ROOK) & rank_bb(c == WHITE ? RANK_7 : RANK_2);
        if (!r7) continue;
        Square k = pos.king_square(~c);
        bool bite = relative_rank(c, k) == RANK_8 || (pos.pieces(~c, PAWN) & rank_bb(c == WHITE ? RANK_7 : RANK_2));
        if (bite) {
            out.push_back(X8(art(ROOK) + " " + sides(c) + " en " + sq(lsb(r7)) + " está en la séptima fila", std::string("der ") + (c == WHITE ? "weiße" : "schwarze") + " Turm auf " + sq(lsb(r7)) + " steht auf der siebten Reihe", art(ROOK) + " " + sides(c) + " en " + sq(lsb(r7)) + " est sur la septième rangée", "ладья " + sides(c) + " на " + sq(lsb(r7)) + " стоит на седьмой горизонтали", art(ROOK) + " " + sides(c) + " em " + sq(lsb(r7)) + " está na sétima fileira",
                        sq(lsb(r7)) + " पर " + hs(c) + " का हाथी सातवीं पंक्ति पर है",
                        "benteng " + sides(c) + " di " + sq(lsb(r7)) + " berada di baris ketujuh",
                        "ang rook " + sides(c) + " sa " + sq(lsb(r7)) + " ay nasa ikapitong rank") g_tr ? sides(c) + " " + sqc(lsb(r7), LOC) + "ki kalesi yedinci yatayda"
                               : sides(c) + " rook on " + sq(lsb(r7)) + " is on the seventh rank");
            break;
        }
    }
    for (Color c : {WHITE, BLACK}) {
        Square s = backward_pawn(pos, c);
        if (s == SQ_NONE) continue;
        // Rooks are mentioned only if the opponent can use the file: one of their rooks or queens must be able to
        // reach it within two safe moves, with a clear view of the pawn.
        bool rooks = rook_reaches_pawn(pos, ~c, s);
        if (g_l == HI) out.push_back(sq(s) + " पर " + hs(c) + " का प्यादा पिछड़ा है; अब कोई प्यादा उसका बचाव नहीं कर सकता" +
                                      (rooks ? std::string(", और विरोधी के हाथी फ़ाइल के सहारे उस पर हमला कर सकते हैं") : std::string()));
        else if (g_l == ID) out.push_back("bidak " + sides(c) + " di " + sq(s) + " terbelakang; tidak ada lagi bidak yang bisa membelanya" +
                                          (rooks ? std::string(", dan benteng lawan bisa menyerangnya lewat lajur itu") : std::string()));
        else if (g_l == FIL) out.push_back("ang pawn " + sides(c) + " sa " + sq(s) + " ay backward; wala nang pawn na makakapagtanggol dito" +
                                           (rooks ? std::string(", at maaatake ito ng mga rook ng kalaban sa file na iyon") : std::string()));
        else if (g_l == ES) out.push_back("el peón " + sides(c) + " en " + sq(s) + " está retrasado; ya ningún peón puede defenderlo" +
                                      (rooks ? std::string(", y las torres rivales pueden atacarlo por la columna") : std::string()));
        else if (g_l == DE) out.push_back(std::string("der ") + (c == WHITE ? "weiße" : "schwarze") + " Bauer auf " + sq(s) + " ist rückständig; kein Bauer kann ihn mehr decken" +
                                          (rooks ? std::string(", und die gegnerischen Türme können ihn über die Linie angreifen") : std::string()));
        else if (g_l == FR) out.push_back("le pion " + sides(c) + " en " + sq(s) + " est arriéré ; plus aucun pion ne peut le défendre" +
                                          (rooks ? std::string(", et les tours adverses peuvent l'attaquer sur la colonne") : std::string()));
        else if (g_l == RU) out.push_back("пешка " + sides(c) + " на " + sq(s) + " отстала; её уже не может защитить другая пешка" +
                                          (rooks ? std::string(", и ладьи соперника могут атаковать её по вертикали") : std::string()));
        else if (g_l == PT) out.push_back("o peão " + sides(c) + " em " + sq(s) + " está atrasado; nenhum peão pode mais defendê-lo" +
                                          (rooks ? std::string(", e as torres adversárias podem atacá-lo pela coluna") : std::string()));
        else if (g_tr)
            out.push_back(sides(c) + " " + sqc(s, LOC) + "ki piyonu geri kalmış; onu artık bir piyon koruyamaz" +
                          (rooks ? std::string(" ve rakip kaleler bu hattan ona baskı yapabilir") : std::string()));
        else
            out.push_back(sides(c) + " pawn on " + sq(s) + " is backward; no pawn can defend it any more" +
                          (rooks ? std::string(", and the opponent's rooks can attack it along the file") : std::string()));
        break;
    }
    if (opening_phase(pos) <= 14) {
        Bitboard qs = FileABB | FileBBB | FileCBB, ks = FileFBB | FileGBB | FileHBB;
        int wq = popcount(pos.pieces(WHITE, PAWN) & qs), bq = popcount(pos.pieces(BLACK, PAWN) & qs);
        int wk = popcount(pos.pieces(WHITE, PAWN) & ks), bk = popcount(pos.pieces(BLACK, PAWN) & ks);
        int wt = popcount(pos.pieces(WHITE, PAWN)), bt = popcount(pos.pieces(BLACK, PAWN));
        if (wt == bt) {
            auto majority = [&](Color c, bool queenside, int a, int b) {
                const std::string n = std::to_string(a) + L(" against ", "-", " contra ", " gegen ", " contre ", " против ", " contra ", " बनाम ", " lawan ", " laban sa ") + std::to_string(b);
                if (g_l == HI) return std::string(hs(c)) + " के पास " + (queenside ? "क्वीनसाइड" : "किंगसाइड") + " पर प्यादों का बहुमत है (" + n + ")" +
                                      (queenside ? std::string(" और वह वहाँ पास्ड प्यादा बना सकता है") : std::string());
                if (g_l == ID) return side(c) + (queenside ? " punya mayoritas bidak di sayap menteri (" : " punya mayoritas bidak di sayap raja (") + n + ")" +
                                      (queenside ? std::string(" dan bisa membuat bidak bebas di sana") : std::string());
                if (g_l == FIL) return side(c) + (queenside ? " ay may majority ng pawn sa queenside (" : " ay may majority ng pawn sa kingside (") + n + ")" +
                                       (queenside ? std::string(" at makakagawa ito ng passed pawn doon") : std::string());
                if (g_l == ES) return side(c) + (queenside ? " tienen mayoría de peones en el flanco de dama (" : " tienen mayoría de peones en el flanco de rey (") + n + ")" +
                                      (queenside ? std::string(" y pueden crear allí un peón pasado") : std::string());
                if (g_l == DE) return side(c) + (queenside ? " hat am Damenflügel eine Bauernmehrheit (" : " hat am Königsflügel eine Bauernmehrheit (") + n + ")" +
                                      (queenside ? std::string(" und kann dort einen Freibauern bilden") : std::string());
                if (g_l == FR) return side(c) + (queenside ? " ont la majorité de pions à l'aile dame (" : " ont la majorité de pions à l'aile roi (") + n + ")" +
                                      (queenside ? std::string(" et peuvent y créer un pion passé") : std::string());
                if (g_l == RU) return side(c) + (queenside ? " имеют пешечное большинство на ферзевом фланге (" : " имеют пешечное большинство на королевском фланге (") + n + ")" +
                                      (queenside ? std::string(" и могут создать там проходную") : std::string());
                if (g_l == PT) return side(c) + (queenside ? " têm maioria de peões na ala da dama (" : " têm maioria de peões na ala do rei (") + n + ")" +
                                      (queenside ? std::string(" e podem criar ali um peão passado") : std::string());
                if (g_tr)
                    return side(c) + (queenside ? " vezir kanadında piyon çoğunluğuna sahip (" : " şah kanadında piyon çoğunluğuna sahip (") + n + ")" +
                           (queenside ? std::string(" ve orada geçer piyon yapabilir") : std::string());
                return std::string(side_name(c)) + (queenside ? " has a queenside pawn majority (" : " has a kingside pawn majority (") + n + ")" +
                       (queenside ? std::string(" and can make a passed pawn there") : std::string());
            };
            if (wq > bq && bk >= wk && wq >= 2) out.push_back(majority(WHITE, true, wq, bq));
            else if (bq > wq && wk >= bk && bq >= 2) out.push_back(majority(BLACK, true, bq, wq));
            else if (wk > bk && bq >= wq && wk >= 2 && popcount(pos.pieces(QUEEN)) == 0) out.push_back(majority(WHITE, false, wk, bk));
            else if (bk > wk && wq >= bq && bk >= 2 && popcount(pos.pieces(QUEEN)) == 0) out.push_back(majority(BLACK, false, bk, wk));
        }
    }
    if (out.size() > 2) out.resize(2);
    return out;
}

// An evaluation term blended by game phase (White's point of view)
int term(const Eval::EvalTerm& t, int phase) { return (t.mg * phase + t.eg * (24 - phase)) / 24; }

// ---------------------------------------------------------------- plans from the structure

// Typical themes of a position: pawn structures, king placement, outposts, files, endgame themes. Each text names the
// squares or files it is about; advice that would fit any position is left out.
enum ThemeId { TH_IQP, TH_HANGING, TH_CARLSBAD, TH_OPP_KINGS, TH_OUTPOST_KNIGHT, TH_OUTPOST_SQUARE, TH_OPEN_FILE,
               TH_OCB, TH_ROOK_ENDGAME, TH_OPPOSITION, TH_OUTSIDE_PASSER, TH_BAD_BISHOP, TH_LUCENA, TH_PHILIDOR, TH_CUT_OFF, TH_CHAIN,
               TH_HEDGEHOG, TH_MAROCZY, TH_BENONI, TH_STONEWALL, TH_SICILIAN };
// `breaks`: the pawn breaks named in the text (side, target square), so that the plans do not repeat them
struct Theme { ThemeId id; Color c; std::string text; std::vector<std::pair<Color, std::string>> breaks = {}; };

// Known setups in rook and pawn against rook (one pawn, no other pieces). Each has its own exact conditions and is
// named only in a quiet position, with nobody in check and no winning capture for the side to move:
//  Lucena: the pawn (not a rook's pawn) on its 7th rank, its king on the promotion square, the defending king cut
//          off by at least one file by the attacking rook. A known win: build a bridge.
//  Philidor: the pawn and the attacking king not beyond the 5th rank, the defending king in front of the pawn on its
//          file or a neighbouring one, the defending rook on its own 3rd rank with nothing else on that rank.
//          A known draw.
//  cut off: the attacking rook on a file between the pawn and the defending king, alone on that file, where the king
//          cannot take it.
// `out` gets at most one of them.
bool rook_cuts_off(const Position& pos, Color att, Square p, Square& rook) {
    const Square dk = pos.king_square(~att);
    const int pf = int(file_of(p)), kf = int(file_of(dk));
    for (Bitboard r = pos.pieces(att, ROOK); r; ) {
        const Square x = pop_lsb(r);
        const int rf = int(file_of(x));
        if (!((pf < rf && rf < kf) || (kf < rf && rf < pf))) continue;
        if (popcount(file_bb(file_of(x)) & pos.pieces()) != 1) continue;   // the rook must be alone on its file
        if (distance(dk, x) <= 1 && !(pos.attackers_to(x) & pos.pieces(att))) continue;   // the king can take it
        rook = x;
        return true;
    }
    return false;
}

void rook_setups(const Position& pos, std::vector<Theme>& out) {
    if (popcount(pos.pieces(PAWN)) != 1 || popcount(pos.pieces(WHITE, ROOK)) != 1 || popcount(pos.pieces(BLACK, ROOK)) != 1 ||
        pos.pieces(KNIGHT, BISHOP) || pos.pieces(QUEEN) || pos.in_check() || best_winning_capture(pos).is_ok()) return;
    const Square p = lsb(pos.pieces(PAWN));
    const Color att = color_of(pos.piece_on(p)), def = ~att;
    const Square ak = pos.king_square(att), dk = pos.king_square(def), dr = lsb(pos.pieces(def, ROOK));
    const int pf = int(file_of(p));
    const Rank pr = relative_rank(att, p);
    Square cut = SQ_NONE;
    const bool cuts = rook_cuts_off(pos, att, p, cut);
    if (pr == RANK_7 && pf != 0 && pf != 7 && ak == Square(p + pawn_push(att)) && cuts) {
        std::string t;
        switch (g_l) {
            case TR: t = "Bu bir Lucena pozisyonu: " + sides(def) + " şahı " + sqc(cut, LOC) + "ki kaleyle piyondan kesilmiş; bilinen kazanç yolu köprü kurmak, kale dördüncü yataya gelip şahı şahlardan korur"; break;
            case ES: t = "Es la posición de Lucena: la torre de " + sq(cut) + " separa al rey " + sides(def) + " del peón; la victoria conocida es construir un puente, con la torre en la cuarta fila para cubrir al rey de los jaques"; break;
            case DE: t = std::string("Das ist die Lucena-Stellung: Der Turm auf ") + sq(cut) + " schneidet den " + (def == WHITE ? "weißen" : "schwarzen") + " König vom Bauern ab; der bekannte Gewinnweg ist der Brückenbau, mit dem Turm auf der vierten Reihe gegen die Schachs"; break;
            case FR: t = "C'est la position de Lucena : la tour en " + sq(cut) + " coupe le roi " + sides(def) + " du pion ; le gain connu consiste à construire un pont, la tour sur la quatrième rangée abritant le roi des échecs"; break;
            case RU: t = "Это позиция Лусены: ладья на " + sq(cut) + " отрезает " + ru_king(def, ACC) + " от пешки; известный путь к выигрышу — построить мост, ладья на четвёртой горизонтали укроет короля от шахов"; break;
            case PT: t = "É a posição de Lucena: a torre de " + sq(cut) + " separa o rei " + sides(def) + " do peão; a vitória conhecida é construir uma ponte, com a torre na quarta fileira protegendo o rei dos xeques"; break;
            case HI: t = "यह Lucena स्थिति है: " + sq(cut) + " का हाथी " + hs(def) + " के राजा को प्यादे से काटे हुए है; जीत का जाना-माना तरीक़ा पुल बनाना है, जिसमें हाथी चौथी पंक्ति पर आकर राजा को शहों से बचाता है"; break;
            case ID: t = "Ini posisi Lucena: benteng di " + sq(cut) + " memotong raja " + sides(def) + " dari bidak; cara menang yang dikenal adalah membangun jembatan, dengan benteng di baris keempat untuk melindungi raja dari skak"; break;
            case FIL: t = "Ito ang posisyong Lucena: pinuputol ng rook sa " + sq(cut) + " ang hari " + sides(def) + " mula sa pawn; ang kilalang paraan ng panalo ay ang pagtatayo ng tulay, kung saan nasa ikaapat na rank ang rook para ikubli ang hari sa mga check"; break;
            default: t = "This is the Lucena position: the rook on " + sq(cut) + " cuts " + sides(def) + " king off from the pawn; the known win is to build a bridge, with the rook on the fourth rank to shield the king from checks";
        }
        out.push_back({TH_LUCENA, att, t});
        return;
    }
    const Rank third = relative_rank(att, RANK_6);   // the defender's third rank
    if (pr <= RANK_5 && relative_rank(att, ak) <= RANK_5 && rank_of(dr) == third && popcount(rank_bb(third) & pos.pieces()) == 1 &&
        std::abs(int(file_of(dk)) - pf) <= 1 && relative_rank(att, dk) >= RANK_7) {
        std::string t;
        switch (g_l) {
            case TR: t = side(def) + " Philidor savunmasını kurmuş: " + sqc(dr, LOC) + "ki kale " + sides(att) + " şahını geride tutuyor, piyon altıncı yataya gelince arkadan şah çekecek; bu bilinen bir beraberlik düzeni"; break;
            case ES: t = SIDE(def) + " tienen la defensa Philidor: la torre de " + sq(dr) + " frena al rey " + sides(att) + ", y cuando el peón llegue a la sexta fila dará jaques por detrás; es un esquema de tablas conocido"; break;
            case DE: t = SIDE(def) + " hat die Philidor-Verteidigung: Der Turm auf " + sq(dr) + " hält den " + (att == WHITE ? "weißen" : "schwarzen") + " König zurück und gibt von hinten Schach, sobald der Bauer die sechste Reihe erreicht; eine bekannte Remisstellung"; break;
            case FR: t = SIDE(def) + " ont la défense Philidor : la tour en " + sq(dr) + " retient le roi " + sides(att) + " et donnera des échecs par derrière dès que le pion atteindra la sixième rangée ; une position de nulle connue"; break;
            case RU: t = "У " + side(def, GEN) + " защита Филидора: ладья на " + sq(dr) + " не пускает " + ru_king(att, ACC) + " вперёд, а когда пешка дойдёт до шестой горизонтали, будет шаховать сзади; это известная ничейная позиция"; break;
            case PT: t = SIDE(def) + " têm a defesa Philidor: a torre de " + sq(dr) + " segura o rei " + sides(att) + " e dará xeques por trás quando o peão chegar à sexta fileira; é uma posição de empate conhecida"; break;
            case HI: t = std::string(hs(def)) + " के पास Philidor बचाव है: " + sq(dr) + " का हाथी " + hs(att) + " के राजा को पीछे रोके है और प्यादे के छठी पंक्ति पर पहुँचते ही पीछे से शह देगा; यह ड्रॉ की जानी-मानी जमावट है"; break;
            case ID: t = std::string(side_name(def)) + " punya pertahanan Philidor: benteng di " + sq(dr) + " menahan raja " + sides(att) + " dan akan menskak dari belakang begitu bidak mencapai baris keenam; susunan remis yang sudah dikenal"; break;
            case FIL: t = "Hawak ng " + std::string(side_name(def)) + " ang depensang Philidor: pinipigilan ng rook sa " + sq(dr) + " ang hari " + sides(att) + " at magche-check ito mula sa likod kapag umabot ang pawn sa ikaanim na rank; kilalang ayos ito na tabla"; break;
            default: t = std::string(side_name(def)) + " has the Philidor defence: the rook on " + sq(dr) + " keeps " + sides(att) + " king back and will check from behind once the pawn reaches the sixth rank; a known drawing setup";
        }
        out.push_back({TH_PHILIDOR, def, t});
        return;
    }
    // Two more known setups. Their conditions were checked against the Syzygy table KRPvKR: every position that meets
    // them has the result the text claims.
    const int side_up = pf <= 3 ? 1 : -1;                              // towards the long side of the pawn
    const int kgap = (int(file_of(dk)) - pf) * side_up;                // the defending king, in files from the pawn
    const int rgap = (int(file_of(dr)) - pf) * side_up;
    const Rank kr = relative_rank(att, dk), akr = relative_rank(att, ak);
    const bool near = std::abs(int(file_of(ak)) - pf) <= 1;
    const Square ar = lsb(pos.pieces(att, ROOK));
    const bool quiet = !(pos.attackers_to(dr) & pos.pieces(att)) && !(pos.attackers_to(ar) & pos.pieces(def)) && !(pos.attackers_to(p) & pos.pieces(def));
    // Short-side defence: the king beside the pawn on its short side, the rook checking from the long side
    if (pos.side_to_move() == def && quiet && pr == RANK_5 && pf >= 2 && pf <= 5 && near && akr >= RANK_6 && kr == RANK_7 &&
        (kgap == -1 || kgap == -2) && rgap >= (kgap == -1 ? 3 : 4)) {
        const std::string d = sq(dr), k = sq(dk);
        std::string t;
        switch (g_l) {
            case TR: t = side(def) + " kısa kenar savunmasını kurmuş: şah " + sqc(dk, LOC) + " piyonun kısa tarafında duruyor, " + sqc(dr, LOC) + "ki kale uzun taraftan şah çekiyor; bu bilinen bir beraberlik"; break;
            case ES: t = side(def) + " tienen la defensa del lado corto: el rey en " + k + " está en el lado corto del peón y la torre de " + d + " da jaques desde el lado largo; son tablas conocidas"; break;
            case DE: t = side(def) + " hat die Verteidigung von der kurzen Seite: Der König auf " + k + " steht auf der kurzen Seite des Bauern, der Turm auf " + d + " gibt von der langen Seite Schach; das ist ein bekanntes Remis"; break;
            case FR: t = side(def) + " ont la défense du petit côté : le roi en " + k + " est du petit côté du pion et la tour en " + d + " donne des échecs depuis le grand côté ; c'est une nulle connue"; break;
            case RU: t = "у " + side(def, GEN) + " защита с короткой стороны: король на " + k + " стоит с короткой стороны от пешки, а ладья на " + d + " даёт шахи с длинной; это известная ничья"; break;
            case PT: t = side(def) + " têm a defesa do lado curto: o rei em " + k + " está no lado curto do peão e a torre de " + d + " dá xeques pelo lado longo; é um empate conhecido"; break;
            case HI: t = std::string(hs(def)) + " के पास छोटी तरफ़ का बचाव है: " + k + " का राजा प्यादे की छोटी तरफ़ है और " + d + " का हाथी लंबी तरफ़ से शह देता है; यह जाना-माना ड्रॉ है"; break;
            case ID: t = std::string(side_name(def)) + " punya pertahanan sisi pendek: raja di " + k + " berdiri di sisi pendek bidak dan benteng di " + d + " menskak dari sisi panjang; ini remis yang sudah dikenal"; break;
            case FIL: t = "Hawak ng " + std::string(side_name(def)) + " ang short-side defence: nasa maikling panig ng pawn ang hari sa " + k + " at nagche-check mula sa mahabang panig ang rook sa " + d + "; kilalang tabla ito"; break;
            default: t = std::string(side_name(def)) + " has the short-side defence: the king on " + k + " stands on the short side of the pawn and the rook on " + d + " checks from the long side; this is a known draw";
        }
        out.push_back({TH_PHILIDOR, def, t});
        return;
    }
    // Rule of five against the frontal defence: the pawn's rank plus the number of files that cut the king off must
    // exceed five. The condition below is stricter and asks for at least seven.
    const int cut_files = (int(file_of(ar)) - pf) * side_up;
    if (cuts && quiet && pos.side_to_move() == att && pf >= 1 && pf <= 6 && pr >= RANK_3 && pr <= RANK_5 && relative_rank(att, dr) == RANK_8 &&
        std::abs(int(file_of(dr)) - pf) <= 1 && cut_files >= 1 && kgap > cut_files && std::abs(int(file_of(ak)) - pf) == 1 &&
        (akr == pr || int(akr) == int(pr) - 1) && std::abs(int(kr) - int(pr)) <= 2 && int(pr) + 1 + cut_files >= 7) {
        const std::string rank = std::to_string(int(pr) + 1), files = std::to_string(cut_files);
        std::string t;
        switch (g_l) {
            case TR: t = "beş kuralına göre " + side(att) + " kazanıyor: piyonun yatay sırası (" + rank + ") ile şahın kesildiği hat sayısının (" + files + ") toplamı beşten büyük"; break;
            case ES: t = "según la regla del cinco, " + side(att) + " ganan: la fila del peón (" + rank + ") más las columnas que separan al rey (" + files + ") suman más de cinco"; break;
            case DE: t = "nach der Fünferregel gewinnt " + side(att) + ": Die Reihe des Bauern (" + rank + ") und die Linien, um die der König abgeschnitten ist (" + files + "), ergeben mehr als fünf"; break;
            case FR: t = "selon la règle de cinq, " + side(att) + " gagnent : la rangée du pion (" + rank + ") plus le nombre de colonnes qui coupent le roi (" + files + ") dépasse cinq"; break;
            case RU: t = "по правилу пяти " + side(att) + " выигрывают: номер горизонтали пешки (" + rank + ") плюс число вертикалей, на которые отрезан король (" + files + "), больше пяти"; break;
            case PT: t = "pela regra dos cinco, " + side(att) + " ganham: a fileira do peão (" + rank + ") mais as colunas que isolam o rei (" + files + ") somam mais de cinco"; break;
            case HI: t = std::string("पाँच के नियम से ") + side_name(att) + " जीतता है: प्यादे की पंक्ति (" + rank + ") और राजा जितनी फ़ाइलों से कटा है (" + files + ") का जोड़ पाँच से ज़्यादा है"; break;
            case ID: t = std::string("menurut aturan lima ") + side_name(att) + " menang: baris bidak (" + rank + ") ditambah jumlah lajur yang memisahkan raja (" + files + ") lebih dari lima"; break;
            case FIL: t = std::string("ayon sa rule of five, panalo ang ") + side_name(att) + ": ang rank ng pawn (" + rank + ") at ang bilang ng file na naghihiwalay sa hari (" + files + ") ay higit sa lima kapag pinagsama"; break;
            default: t = std::string("by the rule of five ") + side_name(att) + " wins: the pawn's rank (" + rank + ") plus the files the king is cut off by (" + files + ") is more than five";
        }
        out.push_back({TH_LUCENA, att, t});
        return;
    }
    if (cuts) {
        std::string t;
        switch (g_l) {
            case TR: t = sides(att) + " " + sqc(cut, LOC) + "ki kalesi " + sides(def) + " şahını " + file_word(file_of(cut)) + " boyunca " + sqc(p, LOC) + "ki piyondan kesiyor"; break;
            case ES: t = "la torre " + sides(att) + " en " + sq(cut) + " separa al rey " + sides(def) + " del peón de " + sq(p) + " a lo largo de " + file_word(file_of(cut)); break;
            case DE: t = std::string("der ") + (att == WHITE ? "weiße" : "schwarze") + " Turm auf " + sq(cut) + " schneidet den " + (def == WHITE ? "weißen" : "schwarzen") + " König entlang " + file_word(file_of(cut), GEN) + " vom Bauern auf " + sq(p) + " ab"; break;
            case FR: t = "la tour " + sides(att) + " en " + sq(cut) + " coupe le roi " + sides(def) + " du pion en " + sq(p) + " le long de " + file_word(file_of(cut)); break;
            case RU: t = std::string(att == WHITE ? "белая" : "чёрная") + " ладья на " + sq(cut) + " отрезает " + ru_king(def, ACC) + " от пешки " + sq(p) + " по " + file_word(file_of(cut), DAT); break;
            case PT: t = "a torre " + sides(att) + " em " + sq(cut) + " separa o rei " + sides(def) + " do peão de " + sq(p) + " ao longo d" + file_word(file_of(cut)); break;
            case HI: t = sq(cut) + " पर " + hs(att) + " का हाथी " + file_word(file_of(cut)) + " के सहारे " + hs(def) + " के राजा को " + sq(p) + " के प्यादे से काटे हुए है"; break;
            case ID: t = "benteng " + sides(att) + " di " + sq(cut) + " memotong raja " + sides(def) + " dari bidak di " + sq(p) + " sepanjang " + file_word(file_of(cut)); break;
            case FIL: t = "pinuputol ng rook " + sides(att) + " sa " + sq(cut) + " ang hari " + sides(def) + " mula sa pawn sa " + sq(p) + " sa kahabaan ng " + file_word(file_of(cut)); break;
            default: t = sides(att) + " rook on " + sq(cut) + " cuts " + sides(def) + " king off from the pawn on " + sq(p) + " along the " + file_word(file_of(cut));
        }
        out.push_back({TH_CUT_OFF, att, t});
    }
}

int slider_safe_squares(const Position& pos, Color c, PieceType pt, Square from, Square s);   // defined below

std::vector<Theme> plans(const Position& pos) {
    std::vector<Theme> out;
    const int phase = opening_phase(pos);
    auto has = [&](Color c, Square s) { return (pos.pieces(c, PAWN) & square_bb(s)) != 0; };
    auto file_pawns = [&](Color c, int f) { return popcount(pos.pieces(c, PAWN) & file_bb(File(f))); };

    // isolated queen's pawn
    for (int c = 0; c < 2 && out.size() < 2; ++c) {
        Color us = Color(c), them = ~us;
        Square d = us == WHITE ? SQ_D4 : SQ_D5;
        Square blk = us == WHITE ? SQ_D5 : SQ_D4;
        // It must be the side's only d-pawn (doubled isolated d-pawns are a different weakness), and the enemy d-pawn
        // must be gone, otherwise the pawn is merely blocked.
        if (has(us, d) && file_pawns(us, 3) == 1 && !file_pawns(us, 2) && !file_pawns(us, 4) && !file_pawns(them, 3) && phase >= 10) {
            if (g_l == HI)
                out.push_back({TH_IQP, us, std::string(hs(us)) + " के पास " + sq(d) + " पर अकेला वज़ीर-प्यादा है, जो उसके मोहरों को खुली लाइनें और हमले के मौक़े देता है; " +
                                           side_name(them) + " " + sq(blk) + " को रोककर मोहरे बदलना चाहता है"});
            else if (g_l == ID)
                out.push_back({TH_IQP, us, side(us) + " punya bidak menteri terisolasi di " + sq(d) + ", yang memberi buah-buahnya garis terbuka dan peluang menyerang; " +
                                           side(them) + " ingin memblokade " + sq(blk) + " dan menukar buah"});
            else if (g_l == FIL)
                out.push_back({TH_IQP, us, side(us) + " ay may isolated queen's pawn sa " + sq(d) + ", na nagbibigay sa mga piyesa nito ng mga bukas na linya at pagkakataong umatake; gusto ng " +
                                           side_name(them) + " na harangan ang " + sq(blk) + " at magpalit ng mga piyesa"});
            else if (g_l == ES)
                out.push_back({TH_IQP, us, side(us) + " tienen un peón de dama aislado en " + sq(d) + ", que da a sus piezas líneas abiertas y opciones de ataque; " +
                                           side(them) + " quieren bloquear " + sq(blk) + " y cambiar piezas"});
            else if (g_l == DE)
                out.push_back({TH_IQP, us, side(us) + " hat einen isolierten Damenbauern auf " + sq(d) + ", der den eigenen Figuren offene Linien und Angriffschancen gibt; " +
                                           side(them) + " will " + sq(blk) + " blockieren und Figuren tauschen"});
            else if (g_l == FR)
                out.push_back({TH_IQP, us, side(us) + " ont un pion dame isolé en " + sq(d) + ", qui donne à leurs pièces des lignes ouvertes et des chances d'attaque ; " +
                                           side(them) + " veulent bloquer " + sq(blk) + " et échanger des pièces"});
            else if (g_l == RU)
                out.push_back({TH_IQP, us, "у " + side(us, GEN) + " изолированная пешка на " + sq(d) + ": она даёт их фигурам открытые линии и шансы на атаку, а " +
                                           side(them) + " хотят блокировать поле " + sq(blk) + " и разменивать фигуры"});
            else if (g_l == PT)
                out.push_back({TH_IQP, us, side(us) + " têm um peão isolado da dama em " + sq(d) + ", que dá às suas peças linhas abertas e chances de ataque; " +
                                           side(them) + " querem bloquear " + sq(blk) + " e trocar peças"});
            else if (g_tr)
                out.push_back({TH_IQP, us, sides(us) + " " + sqc(d, LOC) + " izole vezir piyonu var. Bu piyon " + sides(us) +
                                           " taşlarına açık hatlar ve saldırı şansı veriyor; " + side(them) + " ise " + sqc(blk, ACC) +
                                           " abluka altına alıp taş değişmek ister"});
            else
                out.push_back({TH_IQP, us, std::string(side_name(us)) + " has an isolated queen's pawn on " + sq(d) + ", which gives " +
                                           sides(us) + " pieces open lines and attacking chances; " + side_name(them) +
                                           " wants to blockade " + sq(blk) + " and trade pieces"});
            break;
        }
    }
    // hanging pawns c+d without b- and e-pawns
    for (int c = 0; c < 2 && out.size() < 2; ++c) {
        Color us = Color(c);
        if (file_pawns(us, 2) && file_pawns(us, 3) && !file_pawns(us, 1) && !file_pawns(us, 4) && phase >= 10 &&
            !file_pawns(~us, 2) && !file_pawns(~us, 3)) {
            out.push_back({TH_HANGING, us, X8("los peones colgantes " + sides(us) + " en las columnas c y d son fuertes uno al lado del otro y se vuelven un blanco en cuanto uno avanza", "die hängenden Bauern " + sides(us) + " auf der c- und d-Linie sind nebeneinander stark und werden zum Ziel, sobald einer vorrückt", "les pions pendants " + sides(us) + " sur les colonnes c et d sont forts côte à côte et deviennent une cible dès que l'un avance", "висячие пешки " + sides(us) + " на вертикалях c и d сильны, пока стоят рядом, и становятся мишенью, как только одна из них продвинется", "os peões pendentes " + sides(us) + " nas colunas c e d são fortes lado a lado e viram alvo assim que um deles avança",
                        std::string("c- और d-फ़ाइल पर ") + hs(us) + " के लटकते प्यादे साथ-साथ रहने पर मज़बूत हैं और किसी एक के आगे बढ़ते ही निशाना बन जाते हैं",
                        "bidak gantung " + sides(us) + " di lajur c dan d kuat selama berdampingan dan menjadi sasaran begitu salah satunya maju",
                        "ang mga hanging pawn " + sides(us) + " sa c-file at d-file ay malakas habang magkatabi at nagiging target kapag sumulong ang isa") g_tr ? sides(us) + " c ve d hatlarındaki asılı piyonları yan yana durdukça güçlü, biri ilerlerse hedef olur"
                                                : sides(us) + " hanging pawns on the c- and d-files are strong side by side and become a target once one of them advances"});
            break;
        }
    }
    // minority attack (Carlsbad structure)
    {
        bool carls_w = has(WHITE, SQ_A2) && has(WHITE, SQ_B2) && !file_pawns(WHITE, 2) && has(WHITE, SQ_D4) &&
                       has(BLACK, SQ_A7) && has(BLACK, SQ_B7) && has(BLACK, SQ_C6) && has(BLACK, SQ_D5) && !file_pawns(BLACK, 4) && file_pawns(WHITE, 4);
        bool carls_b = has(BLACK, SQ_A7) && has(BLACK, SQ_B7) && !file_pawns(BLACK, 2) && has(BLACK, SQ_D5) &&
                       has(WHITE, SQ_A2) && has(WHITE, SQ_B2) && has(WHITE, SQ_C3) && has(WHITE, SQ_D4) && !file_pawns(WHITE, 4) && file_pawns(BLACK, 4);
        if ((carls_w || carls_b) && out.size() < 2) {
            const Color c = carls_w ? WHITE : BLACK;
            const Square weak = carls_w ? SQ_C6 : SQ_C3;
            const std::string mv = carls_w ? "b4-b5" : "...b5-b4";
            out.push_back({TH_CARLSBAD, c, X8("En esta estructura Carlsbad " + side(c) + " pueden jugar el ataque de minorías " + mv + " para dejar un peón débil en " + sq(weak), "In dieser Karlsbader Struktur kann " + side(c) + " mit " + mv + " den Minoritätsangriff spielen und einen schwachen Bauern auf " + sq(weak) + " hinterlassen", "Dans cette structure Carlsbad, " + side(c) + " peuvent jouer l'attaque de minorité " + mv + " pour laisser un pion faible en " + sq(weak), "В этой карлсбадской структуре " + side(c) + " могут провести атаку меньшинства " + mv + " и оставить слабую пешку на " + sq(weak), "Nesta estrutura Carlsbad, " + side(c) + " podem jogar o ataque de minoria " + mv + " para deixar um peão fraco em " + sq(weak),
                        "इस Carlsbad संरचना में " + std::string(side_name(c)) + " " + mv + " से अल्पसंख्यक हमला करके " + sq(weak) + " पर एक कमज़ोर प्यादा छोड़ सकता है",
                        "Dalam struktur Carlsbad ini " + std::string(side_name(c)) + " bisa melancarkan serangan minoritas " + mv + " untuk meninggalkan bidak lemah di " + sq(weak),
                        "Sa istrukturang Carlsbad na ito, puwedeng laruin ng " + std::string(side_name(c)) + " ang minority attack na " + mv + " para mag-iwan ng mahinang pawn sa " + sq(weak)) g_tr ? "Bu Carlsbad yapısında " + side(c) + " " + mv + " azınlık saldırısıyla " + sqc(weak, LOC) + " zayıf bir piyon bırakabilir"
                                                : "In this Carlsbad structure " + std::string(side_name(c)) + " can play the minority attack " + mv +
                                                  " to leave a weak pawn on " + sq(weak)});
        }
    }
    // Named pawn structures with a standard plan for each side: Hedgehog, Maroczy bind, Benoni, Stonewall and the
    // open Sicilian (Boleslavsky hole, Scheveningen, Dragon). The squares are written for White and mirrored for
    // Black. A pawn break is named only when an own pawn stands behind it on the same file and can walk there over
    // empty squares. At most one of these structures is reported per position.
    if (phase >= 10 && out.size() < 2) {
        // the pawn of c on the file of `to` that can walk there over empty squares
        auto reach = [&](Color c, Square to) {
            const Bitboard own = pos.pieces(c, PAWN) & file_bb(file_of(to));
            Square from = SQ_NONE;
            for (Bitboard x = own; x; ) {
                const Square y = pop_lsb(x);
                if (relative_rank(c, y) < relative_rank(c, to) && (from == SQ_NONE || relative_rank(c, y) > relative_rank(c, from))) from = y;
            }
            if (from == SQ_NONE) return false;
            for (Square y = Square(from + pawn_push(c)); ; y = Square(y + pawn_push(c))) {
                if (pos.piece_on(y) != NO_PIECE) return false;
                if (y == to) return true;
            }
        };
        auto mvs = [&](Color c, Square to) { return std::string(c == BLACK ? "..." : "") + sq(to); };
        auto join_or = [&](const std::vector<std::string>& v) {
            std::string s;
            for (size_t i = 0; i < v.size(); ++i) {
                if (i) s += (i + 1 == v.size()) ? L(" or ", " veya ", " o ", " oder ", " ou ", " или ", " ou ", " या ", " atau ", " o ") : ", ";
                s += v[i];
            }
            return s;
        };
        // "weißen" / "schwarzen" for German noun phrases with an article
        auto de_adj = [&](Color c) { return std::string(c == WHITE ? "weißen" : "schwarzen"); };
        auto count_files = [&](Color c, int f0, int f1) {
            int n = 0;
            for (int f = f0; f <= f1; ++f) n += popcount(pos.pieces(c, PAWN) & file_bb(File(f)));
            return n;
        };
        bool done = false;
        for (int ci = 0; ci < 2 && !done; ++ci) {
            const Color a = Color(ci), b = ~a;   // a: the side whose pawns are on its 4th and 5th ranks, White as the
                                                 // squares are written
            auto R = [&](Square s) { return relative_square(a, s); };
            auto pa = [&](Square s) { return has(a, R(s)); };
            auto pb = [&](Square s) { return has(b, R(s)); };
            const bool a_no_d = !file_pawns(a, 3), b_no_c = !file_pawns(b, 2);
            std::vector<std::pair<Color, std::string>> bk;

            // Hedgehog: b has pawns on a6, b6, d6, e6 and no c-pawn; a has pawns on c4 and e4 and no d-pawn
            if (pa(SQ_C4) && pa(SQ_E4) && a_no_d && b_no_c && pb(SQ_A6) && pb(SQ_B6) && pb(SQ_D6) && pb(SQ_E6)) {
                std::vector<std::string> br;
                if (reach(b, R(SQ_B5))) { br.push_back(mvs(b, R(SQ_B5))); bk.push_back({b, sq(R(SQ_B5))}); }
                if (reach(b, R(SQ_D5))) { br.push_back(mvs(b, R(SQ_D5))); bk.push_back({b, sq(R(SQ_D5))}); }
                const std::string set = sq(R(SQ_A6)) + ", " + sq(R(SQ_B6)) + ", " + sq(R(SQ_D6)) + ", " + sq(R(SQ_E6));
                const std::string c4 = sq(R(SQ_C4)), e4 = sq(R(SQ_E4)), d6 = sq(R(SQ_D6)), w = join_or(br);
                std::string t;
                switch (g_l) {
                    case TR: t = sides(b) + " Kirpi düzeni var (" + set + "), karşısında " + sides(a) + " " + c4 + " ve " + e4 + " piyonları duruyor: " + side(a) + " fazla alanıyla " + sqc(R(SQ_D6), DAT) + " baskı yapar, " + side(b) + " piyonlarının arkasında " + (br.empty() ? std::string("bir kırılma anını") : w + " kırılmasını") + " bekler"; break;
                    case ES: t = SIDE(b) + " tienen un erizo (" + set + ") frente a los peones de " + c4 + " y " + e4 + " " + sides(a) + ": " + side(a) + " tienen más espacio y presionan " + d6 + ", y " + side(b) + " esperan tras sus peones " + (br.empty() ? std::string("el momento de una ruptura") : "la ruptura " + w); break;
                    case DE: t = SIDE(b) + " hat einen Igel (" + set + ") gegen die " + de_adj(a) + " Bauern auf " + c4 + " und " + e4 + ": " + SIDE(a) + " hat mehr Raum und drückt auf " + d6 + ", " + side(b) + " wartet hinter den Bauern auf " + (br.empty() ? std::string("den richtigen Moment für einen Hebel") : w); break;
                    case FR: t = SIDE(b) + " ont un hérisson (" + set + ") face aux pions " + c4 + " et " + e4 + " " + sides(a) + " : " + side(a) + " ont plus d'espace et pressent " + d6 + ", " + side(b) + " attendent derrière leurs pions " + (br.empty() ? std::string("le moment d'une rupture") : "la rupture " + w); break;
                    case RU: t = "У " + side(b, GEN) + " построение «ёж» (" + set + ") против пешек " + side(a, GEN) + " " + c4 + " и " + e4 + ": у " + side(a, GEN) + " больше пространства и давление на " + d6 + ", а " + side(b) + " ждут за пешками " + (br.empty() ? std::string("момента для подрыва") : "подрыва " + w); break;
                    case PT: t = SIDE(b) + " têm um ouriço (" + set + ") contra os peões de " + c4 + " e " + e4 + " " + sides(a) + ": " + side(a) + " têm mais espaço e pressionam " + d6 + ", e " + side(b) + " esperam atrás dos peões " + (br.empty() ? std::string("o momento de uma ruptura") : "a ruptura " + w); break;
                    case HI: t = std::string(hs(b)) + " की Hedgehog जमावट (" + set + ") " + c4 + " और " + e4 + " पर " + hs(a) + " के प्यादों के सामने है: " + hs(a) + " के पास ज़्यादा जगह है और वह " + d6 + " पर दबाव डालता है, जबकि " + side_name(b) + " प्यादों के पीछे " + (br.empty() ? std::string("ब्रेक के सही मौक़े") : w) + " का इंतज़ार करता है"; break;
                    case ID: t = std::string(side_name(b)) + " memakai susunan Hedgehog (" + set + ") melawan bidak " + sides(a) + " di " + c4 + " dan " + e4 + ": " + side_name(a) + " punya ruang lebih luas dan menekan " + d6 + ", sedangkan " + side_name(b) + " menunggu di belakang bidak-bidaknya untuk " + (br.empty() ? std::string("saat yang tepat mendobrak") : w); break;
                    case FIL: t = "Gamit ng " + std::string(side_name(b)) + " ang ayos na Hedgehog (" + set + ") laban sa mga pawn " + sides(a) + " sa " + c4 + " at " + e4 + ": mas maraming espasyo ang " + side_name(a) + " at dumidiin ito sa " + d6 + ", habang naghihintay ang " + side_name(b) + " sa likod ng mga pawn nito para sa " + (br.empty() ? std::string("tamang sandali ng break") : w); break;
                    default: t = std::string(side_name(b)) + " has a Hedgehog setup (" + set + ") against " + sides(a) + " pawns on " + c4 + " and " + e4 + ": " + std::string(side_name(a)) + " has more space and presses " + d6 + ", and " + side_name(b) + " waits behind the pawns for " + (br.empty() ? std::string("the right moment to break") : w);
                }
                out.push_back({TH_HEDGEHOG, b, t, bk});
                done = true;
                break;
            }
            // Maroczy bind: a has pawns on c4 and e4 and no d-pawn; b has a pawn on d6 and no c-pawn
            if (pa(SQ_C4) && pa(SQ_E4) && a_no_d && b_no_c && pb(SQ_D6)) {
                std::vector<std::string> br;
                if (reach(b, R(SQ_B5))) { br.push_back(mvs(b, R(SQ_B5))); bk.push_back({b, sq(R(SQ_B5))}); }
                if (reach(b, R(SQ_F5))) { br.push_back(mvs(b, R(SQ_F5))); bk.push_back({b, sq(R(SQ_F5))}); }
                const std::string c4 = sq(R(SQ_C4)), e4 = sq(R(SQ_E4)), d5 = sq(R(SQ_D5)), d6 = sq(R(SQ_D6)), w = join_or(br);
                std::string t;
                switch (g_l) {
                    case TR: t = sides(a) + " Maroczy kıskacı var: " + c4 + " ve " + sqc(R(SQ_E4), LOC) + "ki piyonlar " + sides(b) + " " + d6 + " piyonuna karşı " + sqc(R(SQ_D5), ACC) + " tutuyor" + (br.empty() ? std::string() : ", " + side(b) + " karşı oyunu " + w + " ile arar"); break;
                    case ES: t = SIDE(a) + " tienen un cerco Maroczy: los peones de " + c4 + " y " + e4 + " dominan " + d5 + " frente al peón de " + d6 + " " + sides(b) + (br.empty() ? std::string() : "; " + side(b) + " buscan contrajuego con " + w); break;
                    case DE: t = SIDE(a) + " hat einen Maroczy-Bind: Die Bauern auf " + c4 + " und " + e4 + " beherrschen " + d5 + " gegen den " + de_adj(b) + " Bauern auf " + d6 + (br.empty() ? std::string() : "; " + side(b) + " sucht Gegenspiel mit " + w); break;
                    case FR: t = SIDE(a) + " ont un étau de Maroczy : les pions " + c4 + " et " + e4 + " contrôlent " + d5 + " face au pion " + d6 + " " + sides(b) + (br.empty() ? std::string() : " ; " + side(b) + " cherchent du contre-jeu avec " + w); break;
                    case RU: t = "У " + side(a, GEN) + " клещи Мароци: пешки " + c4 + " и " + e4 + " контролируют " + d5 + " против пешки " + side(b, GEN) + " на " + d6 + (br.empty() ? std::string() : "; " + side(b) + " ищут контригру ходами " + w); break;
                    case PT: t = SIDE(a) + " têm o cerco Maroczy: os peões de " + c4 + " e " + e4 + " controlam " + d5 + " contra o peão de " + d6 + " " + sides(b) + (br.empty() ? std::string() : "; " + side(b) + " buscam contrajogo com " + w); break;
                    case HI: t = std::string(hs(a)) + " की Maroczy जकड़ है: " + c4 + " और " + e4 + " के प्यादे " + d6 + " पर " + hs(b) + " के प्यादे के सामने " + d5 + " को क़ाबू में रखते हैं" + (br.empty() ? std::string() : ", और " + std::string(side_name(b)) + " " + w + " से जवाबी खेल ढूँढता है"); break;
                    case ID: t = std::string(side_name(a)) + " memasang ikatan Maroczy: bidak di " + c4 + " dan " + e4 + " menguasai " + d5 + " melawan bidak " + sides(b) + " di " + d6 + (br.empty() ? std::string() : ", dan " + std::string(side_name(b)) + " mencari permainan balasan dengan " + w); break;
                    case FIL: t = "Nakalatag ang Maroczy bind ng " + std::string(side_name(a)) + ": kontrolado ng mga pawn sa " + c4 + " at " + e4 + " ang " + d5 + " laban sa pawn " + sides(b) + " sa " + d6 + (br.empty() ? std::string() : ", at naghahanap ang " + std::string(side_name(b)) + " ng counterplay gamit ang " + w); break;
                    default: t = std::string(side_name(a)) + " has a Maroczy bind: the pawns on " + c4 + " and " + e4 + " control " + d5 + " against " + sides(b) + " pawn on " + d6 + (br.empty() ? std::string() : ", and " + std::string(side_name(b)) + " looks for counterplay with " + w);
                }
                out.push_back({TH_MAROCZY, a, t, bk});
                done = true;
                break;
            }
            // Benoni: a has a pawn on d5, an e-pawn and no c-pawn; b has pawns on c5 and d6 and no e-pawn. That gives
            // a the majority in the centre (d- to f-files) and b the one on the queenside (a- to c-files).
            if (pa(SQ_D5) && pb(SQ_C5) && pb(SQ_D6) && !file_pawns(a, 2) && !file_pawns(b, 4) && file_pawns(a, 4) &&
                count_files(a, 3, 5) > count_files(b, 3, 5) && count_files(b, 0, 2) > count_files(a, 0, 2)) {
                const bool ae = reach(a, R(SQ_E5)), bb5 = reach(b, R(SQ_B5));
                if (ae) bk.push_back({a, sq(R(SQ_E5))});
                if (bb5) bk.push_back({b, sq(R(SQ_B5))});
                const std::string d5 = sq(R(SQ_D5)), c5 = sq(R(SQ_C5)), d6 = sq(R(SQ_D6)), e5 = mvs(a, R(SQ_E5)), b5 = mvs(b, R(SQ_B5));
                std::string t;
                switch (g_l) {
                    case TR: t = "Bu bir Benoni yapısı, " + sides(a) + " " + d5 + " piyonuna karşı " + sides(b) + " " + c5 + " ve " + d6 + " piyonları: " + (ae ? side(a) + " merkezdeki piyon çoğunluğuyla " + e5 + " ilerleyişini hazırlar" : sides(a) + " merkezde piyon çoğunluğu var") + ", " + (bb5 ? side(b) + " vezir kanadındaki çoğunluğuyla " + b5 + " ilerleyişini hazırlar" : sides(b) + " vezir kanadında çoğunluğu var"); break;
                    case ES: t = "Es una estructura Benoni, el peón de " + d5 + " " + sides(a) + " frente a " + c5 + " y " + d6 + " " + sides(b) + ": " + side(a) + " tienen la mayoría central" + (ae ? " y buscan " + e5 : std::string()) + ", " + side(b) + " tienen la mayoría en el flanco de dama" + (bb5 ? " y buscan " + b5 : std::string()); break;
                    case DE: t = "Das ist eine Benoni-Struktur, der " + std::string(a == WHITE ? "weiße" : "schwarze") + " Bauer " + d5 + " gegen die " + de_adj(b) + " Bauern " + c5 + " und " + d6 + ": " + SIDE(a) + " hat die Mehrheit im Zentrum" + (ae ? " und strebt " + e5 + " an" : std::string()) + ", " + side(b) + " hat die Mehrheit am Damenflügel" + (bb5 ? " und strebt " + b5 + " an" : std::string()); break;
                    case FR: t = "C'est une structure Benoni, le pion " + d5 + " " + sides(a) + " contre " + c5 + " et " + d6 + " " + sides(b) + " : " + side(a) + " ont la majorité au centre" + (ae ? " et visent " + e5 : std::string()) + ", " + side(b) + " ont la majorité à l'aile dame" + (bb5 ? " et visent " + b5 : std::string()); break;
                    case RU: t = "Это структура Бенони: пешка " + side(a, GEN) + " на " + d5 + " против " + c5 + " и " + d6 + " у " + side(b, GEN) + "; у " + side(a, GEN) + " пешечное большинство в центре" + (ae ? ", они готовят " + e5 : std::string()) + ", у " + side(b, GEN) + " большинство на ферзевом фланге" + (bb5 ? ", они готовят " + b5 : std::string()); break;
                    case PT: t = "É uma estrutura Benoni, o peão de " + d5 + " " + sides(a) + " contra " + c5 + " e " + d6 + " " + sides(b) + ": " + side(a) + " têm a maioria central" + (ae ? " e buscam " + e5 : std::string()) + ", " + side(b) + " têm a maioria na ala da dama" + (bb5 ? " e buscam " + b5 : std::string()); break;
                    case HI: t = "यह Benoni संरचना है, " + d5 + " पर " + hs(a) + " का प्यादा " + c5 + " और " + d6 + " पर " + hs(b) + " के प्यादों के सामने: केंद्र में बहुमत " + hs(a) + " का है" + (ae ? " और उसका लक्ष्य " + e5 + " है" : std::string()) + ", क्वीनसाइड पर बहुमत " + hs(b) + " का है" + (bb5 ? " और उसका लक्ष्य " + b5 + " है" : std::string()); break;
                    case ID: t = "Ini struktur Benoni, bidak " + sides(a) + " di " + d5 + " melawan bidak " + sides(b) + " di " + c5 + " dan " + d6 + ": " + side_name(a) + " punya mayoritas di pusat" + (ae ? " dan mengincar " + e5 : std::string()) + ", " + side_name(b) + " punya mayoritas di sayap menteri" + (bb5 ? " dan mengincar " + b5 : std::string()); break;
                    case FIL: t = "Istrukturang Benoni ito, pawn " + sides(a) + " sa " + d5 + " laban sa mga pawn " + sides(b) + " sa " + c5 + " at " + d6 + ": nasa " + side_name(a) + " ang majority sa gitna" + (ae ? " at puntirya nito ang " + e5 : std::string()) + ", nasa " + side_name(b) + " ang majority sa queenside" + (bb5 ? " at puntirya nito ang " + b5 : std::string()); break;
                    default: t = "This is a Benoni structure, " + sides(a) + " pawn on " + d5 + " against " + sides(b) + " pawns on " + c5 + " and " + d6 + ": " + std::string(side_name(a)) + " has the central majority" + (ae ? " and aims for " + e5 : std::string()) + ", " + side_name(b) + " has the queenside majority" + (bb5 ? " and aims for " + b5 : std::string());
                }
                out.push_back({TH_BENONI, a, t, bk});
                done = true;
                break;
            }
            // Stonewall: a has pawns on c3, d4, e3, f4. Its pawns can never cover e4, a knight wants to go to e5, and
            // the bishop on the colour of the pawns is hemmed in.
            if (pa(SQ_C3) && pa(SQ_D4) && pa(SQ_E3) && pa(SQ_F4)) {
                const Square e4 = R(SQ_E4), e5 = R(SQ_E5);
                // a pawn of a on the d- or f-file behind its 4th rank could still cover e4
                bool hole = true;
                for (Bitboard x = pos.pieces(a, PAWN) & (file_bb(FILE_D) | file_bb(FILE_F)); x; ) {
                    const Square y = pop_lsb(x);
                    if (relative_rank(a, y) < RANK_4) hole = false;
                }
                hole = hole && pos.pieces(b, KNIGHT, BISHOP);
                const bool knight = pos.pieces(a, KNIGHT) && pos.piece_on(e5) == NO_PIECE;
                const Square d4 = R(SQ_D4);
                const bool dark = ((int(file_of(d4)) + int(rank_of(d4))) & 1) == 0;
                // 0x55AA... = the light squares
                const Bitboard same = dark ? ~Bitboard(0x55AA55AA55AA55AAULL) : Bitboard(0x55AA55AA55AA55AAULL);
                const bool bishop = (pos.pieces(a, BISHOP) & same) != 0;
                std::vector<std::string> parts;
                const std::string se5 = sq(e5), se4 = sq(e4);
                if (knight) parts.push_back(X8("llevar un caballo a " + se5 + " es el objetivo habitual", "ein Springer auf " + se5 + " ist das übliche Ziel",
                                               "un cavalier en " + se5 + " est l'objectif habituel", "обычная цель — конь на " + se5,
                                               "um cavalo em " + se5 + " é o objetivo habitual",
                        se5 + " पर घोड़ा बैठाना आम लक्ष्य है",
                        "kuda di " + se5 + " adalah sasaran yang lazim",
                        "karaniwang layunin ang kabayo sa " + se5) g_tr ? "atı " + sqc(e5, DAT) + " getirmek olağan hedef"
                                                                                                   : "a knight on " + se5 + " is the usual aim");
                if (hole) parts.push_back(X8(se4 + " es una casilla débil para las piezas " + sides(b), se4 + " ist ein Loch für die " + de_adj(b) + " Figuren",
                                             se4 + " est une case faible pour les pièces " + sides(b), se4 + " — слабое поле для фигур " + side(b, GEN),
                                             se4 + " é uma casa fraca para as peças " + sides(b),
                        se4 + " " + hs(b) + " के मोहरों के लिए एक छेद है",
                        se4 + " adalah lubang bagi buah " + sides(b),
                        se4 + " ay butas para sa mga piyesa " + sides(b)) g_tr ? se4 + " " + sides(b) + " taşları için bir delik"
                                                                                                      : se4 + " is a hole for " + sides(b) + " pieces");
                if (bishop) {
                    std::string bt;
                    switch (g_l) {
                        case TR: bt = sides(a) + (dark ? " siyah" : " beyaz") + " kareli fili kendi piyonlarının arkasında kalıyor"; break;
                        case ES: bt = std::string("el alfil de casillas ") + (dark ? "oscuras " : "claras ") + sides(a) + " queda encerrado tras sus peones"; break;
                        case DE: bt = std::string("der ") + (dark ? "schwarzfeldrige " : "weißfeldrige ") + (a == WHITE ? "weiße" : "schwarze") + " Läufer steht hinter den eigenen Bauern"; break;
                        case FR: bt = std::string("le fou de cases ") + (dark ? "noires " : "blanches ") + sides(a) + " est enfermé derrière ses pions"; break;
                        case RU: bt = std::string(dark ? "чернопольный" : "белопольный") + " слон " + side(a, GEN) + " заперт собственными пешками"; break;
                        case PT: bt = std::string("o bispo de casas ") + (dark ? "escuras " : "claras ") + sides(a) + " fica preso atrás dos próprios peões"; break;
                        case HI: bt = std::string(hs(a)) + " का " + (dark ? "गहरे" : "हल्के") + " खानों का ऊँट अपने ही प्यादों के पीछे बंद है"; break;
                        case ID: bt = "gajah petak " + std::string(dark ? "gelap " : "terang ") + sides(a) + " terkurung oleh bidak-bidaknya sendiri"; break;
                        case FIL: bt = "ang bishop " + sides(a) + " sa mga " + std::string(dark ? "madilim" : "maliwanag") + " na square ay nakakulong sa likod ng sarili nitong mga pawn"; break;
                        default: bt = sides(a) + (dark ? " dark-squared" : " light-squared") + " bishop is hemmed in by its own pawns";
                    }
                    parts.push_back(bt);
                }
                if (!parts.empty()) {
                    std::string list = join_list(parts);
                    if (g_l == DE) list = capitalize(list);
                    const std::string set = sq(R(SQ_C3)) + ", " + sq(R(SQ_D4)) + ", " + sq(R(SQ_E3)) + ", " + sq(R(SQ_F4));
                    std::string t;
                    switch (g_l) {
                        case TR: t = sides(a) + " Stonewall yapısı var (" + set + "): " + list; break;
                        case ES: t = SIDE(a) + " tienen un Stonewall (" + set + "): " + list; break;
                        case DE: t = SIDE(a) + " hat einen Stonewall (" + set + "): " + list; break;
                        case FR: t = SIDE(a) + " ont un Stonewall (" + set + ") : " + list; break;
                        case RU: t = "У " + side(a, GEN) + " структура «стонволл» (" + set + "): " + list; break;
                        case PT: t = SIDE(a) + " têm um Stonewall (" + set + "): " + list; break;
                        case HI: t = std::string(hs(a)) + " की Stonewall जमावट है (" + set + "): " + list; break;
                        case ID: t = std::string(side_name(a)) + " memakai Stonewall (" + set + "): " + list; break;
                        case FIL: t = "Gamit ng " + std::string(side_name(a)) + " ang Stonewall (" + set + "): " + list; break;
                        default: t = std::string(side_name(a)) + " has a Stonewall (" + set + "): " + list;
                    }
                    out.push_back({TH_STONEWALL, a, t, bk});
                    done = true;
                    break;
                }
            }
            // Open Sicilian: a has a pawn on e4, no d-pawn and its c-pawn at home on c2 or c3 (otherwise it is a
            // Maroczy bind); b has a pawn on d6 and no c-pawn
            bool a_c_home = false;
            for (Bitboard x = pos.pieces(a, PAWN) & file_bb(FILE_C); x; ) if (relative_rank(a, pop_lsb(x)) <= RANK_3) a_c_home = true;
            if (pa(SQ_E4) && a_no_d && b_no_c && a_c_home && pb(SQ_D6) && phase >= 14) {
                const std::string d6 = sq(R(SQ_D6));
                const bool rev = b == WHITE;   // White is the Sicilian side: a reversed Sicilian (English Opening)
                std::string t;
                // Boleslavsky hole: b has played ...e5 and no pawn of b on c6, c7, e6 or e7 is left to cover d5. Once
                // a knight of a stands there, the outpost sentence covers it.
                if (pb(SQ_E5) && !pb(SQ_C6) && !pb(SQ_C7) && !pb(SQ_E6) && !pb(SQ_E7) && pos.piece_on(R(SQ_D5)) != make_piece(a, KNIGHT)) {
                    // no piece of a there yet
                    const bool want = pos.piece_on(R(SQ_D5)) == NO_PIECE || color_of(pos.piece_on(R(SQ_D5))) != a;
                    const bool d5 = reach(b, R(SQ_D5));
                    if (d5) bk.push_back({b, sq(R(SQ_D5))});
                    const std::string e5 = sq(R(SQ_E5)), sd5 = sq(R(SQ_D5)), m = mvs(b, R(SQ_D5));
                    switch (g_l) {
                        case TR: t = std::string(rev ? "Bu tersine Sicilya yapısında " : "Bu Sicilya yapısında ") + sides(b) + " " + d6 + " ve " + e5 + " piyonları " + sqc(R(SQ_D5), LOC) + " bir delik bırakıyor" + (want ? ": " + side(a) + " oraya bir taş yerleştirmek ister" : std::string()) + (d5 ? ", " + side(b) + " ise " + m + " kırılmasıyla rahatlamak ister" : std::string()); break;
                        case ES: t = std::string(rev ? "En esta estructura siciliana invertida los peones" : "En esta estructura siciliana los peones") + " de " + d6 + " y " + e5 + " " + sides(b) + " dejan un agujero en " + sd5 + (want ? ": " + side(a) + " quieren poner una pieza allí" : std::string()) + (d5 ? ", y la ruptura liberadora " + sides(b) + " es " + m : std::string()); break;
                        case DE: t = std::string(rev ? "In dieser umgekehrten sizilianischen Struktur lassen" : "In dieser sizilianischen Struktur lassen") + " die " + de_adj(b) + " Bauern auf " + d6 + " und " + e5 + " ein Loch auf " + sd5 + (want ? ": " + SIDE(a) + " will dort eine Figur postieren" : std::string()) + (d5 ? ", und " + side(b) + " befreit sich mit " + m : std::string()); break;
                        case FR: t = std::string(rev ? "Dans cette structure sicilienne inversée, les pions" : "Dans cette structure sicilienne, les pions") + " " + d6 + " et " + e5 + " " + sides(b) + " laissent un trou en " + sd5 + (want ? " : " + side(a) + " veulent y installer une pièce" : std::string()) + (d5 ? ", et la poussée libératrice " + sides(b) + " est " + m : std::string()); break;
                        case RU: t = std::string(rev ? "В этой сицилианской структуре с переменой цветов пешки" : "В этой сицилианской структуре пешки") + " " + side(b, GEN) + " на " + d6 + " и " + e5 + " оставляют дыру на " + sd5 + (want ? ": " + side(a) + " хотят поставить туда фигуру" : std::string()) + (d5 ? ", а освобождающий удар " + side(b, GEN) + " — " + m : std::string()); break;
                        case PT: t = std::string(rev ? "Nesta estrutura siciliana invertida, os peões" : "Nesta estrutura siciliana, os peões") + " de " + d6 + " e " + e5 + " " + sides(b) + " deixam um buraco em " + sd5 + (want ? ": " + side(a) + " querem colocar uma peça ali" : std::string()) + (d5 ? ", e a ruptura libertadora " + sides(b) + " é " + m : std::string()); break;
                        case HI: t = std::string(rev ? "इस उलटी Sicilian संरचना में " : "इस Sicilian संरचना में ") + d6 + " और " + e5 + " पर " + hs(b) + " के प्यादे " + sd5 + " पर छेद छोड़ते हैं" + (want ? std::string(": ") + side_name(a) + " वहाँ मोहरा बैठाना चाहता है" : std::string()) + (d5 ? std::string(", और ") + hs(b) + " का आज़ाद करने वाला ब्रेक " + m + " है" : std::string()); break;
                        case ID: t = std::string(rev ? "Dalam struktur Sisilia terbalik ini " : "Dalam struktur Sisilia ini ") + "bidak " + sides(b) + " di " + d6 + " dan " + e5 + " meninggalkan lubang di " + sd5 + (want ? ": " + std::string(side_name(a)) + " ingin menaruh buah di sana" : std::string()) + (d5 ? ", dan dobrakan pembebas " + sides(b) + " adalah " + m : std::string()); break;
                        case FIL: t = std::string(rev ? "Sa baligtad na istrukturang Sicilian na ito, " : "Sa istrukturang Sicilian na ito, ") + "nag-iiwan ng butas sa " + sd5 + " ang mga pawn " + sides(b) + " sa " + d6 + " at " + e5 + (want ? ": gusto ng " + std::string(side_name(a)) + " na maglagay ng piyesa roon" : std::string()) + (d5 ? ", at ang break na magpapalaya sa " + std::string(side_name(b)) + " ay " + m : std::string()); break;
                        default: t = std::string(rev ? "In this reversed Sicilian structure " : "In this Sicilian structure ") + sides(b) + " pawns on " + d6 + " and " + e5 + " leave a hole on " + sd5 + (want ? ": " + std::string(side_name(a)) + " wants a piece there" : std::string()) + (d5 ? ", and " + sides(b) + " freeing break is " + m : std::string());
                    }
                }
                // Scheveningen: b has the small centre, d6 and e6
                else if (pb(SQ_E6)) {
                    std::vector<std::string> br;
                    if (reach(b, R(SQ_D5))) { br.push_back(mvs(b, R(SQ_D5))); bk.push_back({b, sq(R(SQ_D5))}); }
                    if (reach(b, R(SQ_E5))) { br.push_back(mvs(b, R(SQ_E5))); bk.push_back({b, sq(R(SQ_E5))}); }
                    const std::string e6 = sq(R(SQ_E6)), w = join_or(br);
                    switch (g_l) {
                        case TR: t = std::string(rev ? "Bu bir tersine Scheveningen yapısı: " : "Bu bir Scheveningen yapısı: ") + sides(b) + " " + d6 + " ve " + e6 + " piyonları merkezi koruyor" + (br.empty() ? std::string() : ", " + side(b) + " uygun anda " + w + " ile merkezi açar"); break;
                        case ES: t = std::string(rev ? "Es una estructura de Scheveningen invertido:" : "Es una estructura Scheveningen:") + " los peones de " + d6 + " y " + e6 + " " + sides(b) + " protegen el centro" + (br.empty() ? std::string() : ", y " + side(b) + " lo abren en el momento justo con " + w); break;
                        case DE: t = std::string(rev ? "Das ist eine umgekehrte Scheveninger Struktur:" : "Das ist eine Scheveninger Struktur:") + " Die " + de_adj(b) + " Bauern auf " + d6 + " und " + e6 + " decken das Zentrum" + (br.empty() ? std::string() : ", und " + side(b) + " öffnet es im richtigen Moment mit " + w); break;
                        case FR: t = std::string(rev ? "C'est une structure Scheveningue inversée :" : "C'est une structure Scheveningue :") + " les pions " + d6 + " et " + e6 + " " + sides(b) + " gardent le centre" + (br.empty() ? std::string() : ", et " + side(b) + " l'ouvrent au bon moment par " + w); break;
                        case RU: t = std::string(rev ? "Это структура Шевенинген с переменой цветов:" : "Это структура Шевенинген:") + " пешки " + side(b, GEN) + " на " + d6 + " и " + e6 + " прикрывают центр" + (br.empty() ? std::string() : ", и в нужный момент " + side(b) + " вскрывают его ходом " + w); break;
                        case PT: t = std::string(rev ? "É uma estrutura de Scheveningen invertido:" : "É uma estrutura Scheveningen:") + " os peões de " + d6 + " e " + e6 + " " + sides(b) + " protegem o centro" + (br.empty() ? std::string() : ", e " + side(b) + " o abrem no momento certo com " + w); break;
                        case HI: t = std::string(rev ? "यह उलटी Scheveningen संरचना है: " : "यह Scheveningen संरचना है: ") + d6 + " और " + e6 + " पर " + hs(b) + " के प्यादे केंद्र की रखवाली करते हैं" + (br.empty() ? std::string() : ", और " + std::string(side_name(b)) + " सही मौक़े पर " + w + " से उसे खोलता है"); break;
                        case ID: t = std::string(rev ? "Ini struktur Scheveningen terbalik: " : "Ini struktur Scheveningen: ") + "bidak " + sides(b) + " di " + d6 + " dan " + e6 + " menjaga pusat" + (br.empty() ? std::string() : ", dan " + std::string(side_name(b)) + " membukanya pada saat yang tepat dengan " + w); break;
                        case FIL: t = std::string(rev ? "Baligtad na istrukturang Scheveningen ito: " : "Istrukturang Scheveningen ito: ") + "binabantayan ng mga pawn " + sides(b) + " sa " + d6 + " at " + e6 + " ang gitna" + (br.empty() ? std::string() : ", at binubuksan ito ng " + std::string(side_name(b)) + " sa tamang sandali gamit ang " + w); break;
                        default: t = std::string(rev ? "This is a reversed Scheveningen structure: " : "This is a Scheveningen structure: ") + sides(b) + " pawns on " + d6 + " and " + e6 + " guard the center" + (br.empty() ? std::string() : ", and " + std::string(side_name(b)) + " opens it at the right moment with " + w);
                    }
                }
                // Dragon: b has pawns on d6 and g6, the e-pawn at home and the bishop on g7
                else if (pb(SQ_G6) && pb(SQ_E7) && pos.piece_on(R(SQ_G7)) == make_piece(b, BISHOP)) {
                    const std::string g6 = sq(R(SQ_G6)), g7 = sq(R(SQ_G7));
                    switch (g_l) {
                        case TR: t = std::string(rev ? "Bu bir tersine Ejderha yapısı (" : "Bu bir Ejderha yapısı (") + sides(b) + " " + d6 + " ve " + g6 + " piyonları): " + sqc(R(SQ_G7), LOC) + "ki fil uzun çaprazda " + sides(b) + " en önemli taşı"; break;
                        case ES: t = std::string(rev ? "Es una estructura de Dragón invertido" : "Es una estructura Dragón") + " (peones de " + d6 + " y " + g6 + " " + sides(b) + "): el alfil de " + g7 + " es la pieza clave " + sides(b) + " en la gran diagonal"; break;
                        case DE: t = std::string(rev ? "Das ist eine umgekehrte Drachen-Struktur (" : "Das ist eine Drachen-Struktur (") + std::string(b == WHITE ? "weiße" : "schwarze") + " Bauern auf " + d6 + " und " + g6 + "): Der Läufer auf " + g7 + " ist die wichtigste Figur " + side(b, GEN) + " auf der langen Diagonale"; break;
                        case FR: t = std::string(rev ? "C'est une structure de Dragon inversé" : "C'est une structure Dragon") + " (pions " + d6 + " et " + g6 + " " + sides(b) + ") : le fou en " + g7 + " est la pièce clé " + sides(b) + " sur la grande diagonale"; break;
                        case RU: t = std::string(rev ? "Это структура «Дракон» с переменой цветов" : "Это структура «Дракон»") + " (пешки " + side(b, GEN) + " на " + d6 + " и " + g6 + "): слон на " + g7 + " — главная фигура " + side(b, GEN) + " на большой диагонали"; break;
                        case PT: t = std::string(rev ? "É uma estrutura de Dragão invertido" : "É uma estrutura Dragão") + " (peões de " + d6 + " e " + g6 + " " + sides(b) + "): o bispo de " + g7 + " é a peça-chave " + sides(b) + " na grande diagonal"; break;
                        case HI: t = std::string(rev ? "यह उलटी Dragon संरचना है (" : "यह Dragon संरचना है (") + d6 + " और " + g6 + " पर " + hs(b) + " के प्यादे): " + g7 + " का ऊँट लंबे विकर्ण पर " + hs(b) + " का सबसे अहम मोहरा है"; break;
                        case ID: t = std::string(rev ? "Ini struktur Naga terbalik (" : "Ini struktur Naga (") + "bidak " + sides(b) + " di " + d6 + " dan " + g6 + "): gajah di " + g7 + " adalah buah kunci " + sides(b) + " di diagonal panjang"; break;
                        case FIL: t = std::string(rev ? "Baligtad na istrukturang Dragon ito (" : "Istrukturang Dragon ito (") + "mga pawn " + sides(b) + " sa " + d6 + " at " + g6 + "): ang bishop sa " + g7 + " ang pangunahing piyesa " + sides(b) + " sa mahabang diagonal"; break;
                        default: t = std::string(rev ? "This is a reversed Dragon structure (" : "This is a Dragon structure (") + sides(b) + " pawns on " + d6 + " and " + g6 + "): the bishop on " + g7 + " is " + sides(b) + " key piece on the long diagonal";
                    }
                }
                if (!t.empty()) {
                    out.push_back({TH_SICILIAN, b, t, bk});
                    done = true;
                    break;
                }
            }
        }
    }
    // Locked pawn chains: side A has a base pawn on its 4th rank and the head beside it on its 5th, each blocked by
    // an enemy pawn (French: d4-e5 against e6-d5; King's Indian: e4-d5 against d6-e5). Each side usually strikes at
    // the base of the other's chain, A with the pawn beyond its head, B with the pawn beyond A's base. A break is
    // named only when that pawn exists behind its target square and no pawn is in its way.
    for (int ci = 0; ci < 2 && out.size() < 2 && phase >= 10; ++ci) {
        const Color a = Color(ci), b = ~a;
        bool found = false;
        for (int fb = 1; fb <= 6 && !found; ++fb)
            for (int dir : {-1, 1}) {
                const int fh = fb + dir, fx = fh + dir, fy = fb - dir;
                if (fh < 0 || fh > 7) continue;
                const Square base = make_square(File(fb), relative_rank(a, RANK_4)), head = make_square(File(fh), relative_rank(a, RANK_5));
                const Square bb = make_square(File(fb), relative_rank(a, RANK_5)), bh = make_square(File(fh), relative_rank(a, RANK_6));
                if (!has(a, base) || !has(a, head) || !has(b, bb) || !has(b, bh)) continue;
                // A's pawn goes from file fx to its 5th rank and hits bh; B's pawn goes from file fy to A's 5th rank
                // and hits the base
                auto pawn_to = [&](Color c, int f, Square to) -> std::string {
                    if (f < 0 || f > 7) return "";
                    Square from = SQ_NONE;
                    for (Bitboard x = pos.pieces(c, PAWN) & file_bb(File(f)); x; ) {
                        const Square y = pop_lsb(x);
                        if (relative_rank(c, y) < relative_rank(c, to) && (from == SQ_NONE || relative_rank(c, y) > relative_rank(c, from))) from = y;
                    }
                    if (from == SQ_NONE) return "";
                    for (Square y = Square(from + pawn_push(c)); ; y = Square(y + pawn_push(c))) {
                        if (pos.pieces(PAWN) & square_bb(y)) return "";
                        if (y == to) break;
                    }
                    return std::string(c == BLACK ? "..." : "") + sq(to);
                };
                const std::string ba = pawn_to(a, fx, make_square(File(std::clamp(fx, 0, 7)), relative_rank(a, RANK_5)));
                const std::string bb2 = pawn_to(b, fy, make_square(File(std::clamp(fy, 0, 7)), relative_rank(a, RANK_5)));
                if (ba.empty() && bb2.empty()) continue;
                const std::string ca = sq(base) + "-" + sq(head), cb = sq(bh) + "-" + sq(bb);
                const bool french = a == WHITE && base == SQ_D4 && head == SQ_E5, kid = a == WHITE && base == SQ_E4 && head == SQ_D5;
                std::vector<std::string> br;
                auto brk = [&](Color c, const std::string& mv, Square target) {
                    switch (g_l) {
                        case TR: return side(c) + " " + mv + " ile " + sqc(target, DAT);
                        case ES: return side(c) + " con " + mv + " contra " + sq(target);
                        case DE: return side(c) + " mit " + mv + " gegen " + sq(target);
                        case FR: return side(c) + " avec " + mv + " contre " + sq(target);
                        case RU: return side(c) + " ходом " + mv + " против " + sq(target);
                        case PT: return side(c) + " com " + mv + " contra " + sq(target);
                        case HI: return std::string(side_name(c)) + " " + mv + " से " + sq(target) + " पर";
                        case ID: return std::string(side_name(c)) + " dengan " + mv + " terhadap " + sq(target);
                        case FIL: return side(c) + " gamit ang " + mv + " laban sa " + sq(target);
                        default: return std::string(side_name(c)) + " with " + mv + " against " + sq(target);
                    }
                };
                if (!ba.empty()) br.push_back(brk(a, ba, bh));
                if (!bb2.empty()) br.push_back(brk(b, bb2, base));
                const std::string what = join_list(br);
                std::string name;
                if (french) name = L("French-type", "Fransız tipi", "de tipo francés", "französischen Typs", "de type française", "французского типа", "do tipo francês", "फ़्रेंच जैसी", "tipe Prancis", "tipong French");
                if (kid) name = L("King's Indian-type", "Şah Hint tipi", "de tipo india de rey", "königsindischen Typs", "de type est-indienne", "староиндийского типа", "do tipo índia do rei", "किंग्स इंडियन जैसी", "tipe India Raja", "tipong King's Indian");
                std::string t;
                switch (g_l) {
                    case TR: t = std::string(name.empty() ? "" : name + " ") + "kilitli piyon zincirleri (" + sides(a) + " " + ca + ", " + sides(b) + " " + cb + "): taraflar genellikle rakip zincirin tabanına vurur, " + what; break;
                    case ES: t = "Las cadenas de peones están bloqueadas" + (name.empty() ? std::string() : " (estructura " + name + ")") + ": " + ca + " " + sides(a) + " contra " + cb + " " + sides(b) + "; cada bando suele atacar la base de la cadena rival: " + what; break;
                    case DE: t = "Die Bauernketten sind blockiert" + (name.empty() ? std::string() : " (Struktur " + name + ")") + ": " + ca + " von " + side(a) + " gegen " + cb + " von " + side(b) + "; meist greift jede Seite die Basis der gegnerischen Kette an: " + what; break;
                    case FR: t = "Les chaînes de pions sont bloquées" + (name.empty() ? std::string() : " (structure " + name + ")") + " : " + ca + " " + sides(a) + " contre " + cb + " " + sides(b) + " ; chaque camp attaque en général la base de la chaîne adverse : " + what; break;
                    case RU: t = "Пешечные цепи заблокированы" + (name.empty() ? std::string() : " (структура " + name + ")") + ": " + ca + " у " + side(a, GEN) + " против " + cb + " у " + side(b, GEN) + "; обычно каждая сторона подрывает основание чужой цепи: " + what; break;
                    case PT: t = "As cadeias de peões estão travadas" + (name.empty() ? std::string() : " (estrutura " + name + ")") + ": " + ca + " " + sides(a) + " contra " + cb + " " + sides(b) + "; cada lado costuma atacar a base da cadeia adversária: " + what; break;
                    case HI: t = "प्यादों की ज़ंजीरें आपस में फँसी हैं" + (name.empty() ? std::string() : " (" + name + " संरचना)") + ": " + hs(a) + " की " + ca + " बनाम " + hs(b) + " की " + cb + "; हर पक्ष आम तौर पर दूसरे की ज़ंजीर की जड़ पर चोट करता है, " + what; break;
                    case ID: t = "Rantai bidak saling mengunci" + (name.empty() ? std::string() : " (struktur " + name + ")") + ": " + ca + " milik " + side_name(a) + " melawan " + cb + " milik " + side_name(b) + "; tiap pihak biasanya memukul pangkal rantai lawannya, " + what; break;
                    case FIL: t = "Nakakandado ang mga pawn chain" + (name.empty() ? std::string() : " (istrukturang " + name + ")") + ": " + ca + " ng " + side_name(a) + " laban sa " + cb + " ng " + side_name(b) + "; karaniwang tinitira ng bawat panig ang paanan ng chain ng kalaban, " + what; break;
                    default: t = "The pawn chains are locked" + (name.empty() ? std::string() : " (a " + name + " structure)") + ": " + sides(a) + " " + ca + " against " + sides(b) + " " + cb + "; each side usually strikes at the base of the other's chain, " + what;
                }
                out.push_back({TH_CHAIN, a, t});
                found = true;
                break;
            }
        if (found) break;
    }
    // kings on opposite wings
    if (phase >= 12 && out.size() < 2) {
        File kw = file_of(pos.king_square(WHITE)), kb = file_of(pos.king_square(BLACK));
        if ((kw >= FILE_F && kb <= FILE_C) || (kw <= FILE_C && kb >= FILE_F))
            out.push_back({TH_OPP_KINGS, WHITE, L("The kings are on opposite wings, so both sides can storm the enemy king with their pawns",
                                                  "Şahlar karşı kanatlarda, iki taraf da piyonlarıyla rakip şaha yüklenebilir", "Los reyes están en flancos opuestos, así que ambos bandos pueden lanzar sus peones contra el rey rival", "Die Könige stehen auf verschiedenen Flügeln, also können beide Seiten mit den Bauern gegen den feindlichen König stürmen", "Les rois sont sur des ailes opposées, donc les deux camps peuvent lancer leurs pions contre le roi adverse", "Короли на разных флангах, и обе стороны могут начать пешечный штурм", "Os reis estão em alas opostas, então os dois lados podem lançar seus peões contra o rei adversário", "दोनों राजा विपरीत ओर हैं, इसलिए दोनों पक्ष अपने प्यादों से सामने वाले राजा पर धावा बोल सकते हैं", "Kedua raja berada di sayap berlawanan, jadi kedua pihak bisa menyerbu raja lawan dengan bidak-bidaknya", "Nasa magkabilang pakpak ang mga hari, kaya puwedeng sugurin ng bawat panig ang hari ng kalaban gamit ang mga pawn nito")});
    }
    // outposts: squares in the enemy half that an own pawn supports and no enemy pawn can attack
    for (int c = 0; c < 2 && out.size() < 2; ++c) {
        Color us = Color(c), them = ~us;
        // a knight that already stands on such a square is worth more words than an empty one
        Square placed = SQ_NONE;
        for (Bitboard n = pos.pieces(us, KNIGHT); n && placed == SQ_NONE; ) {
            const Square s2 = pop_lsb(n);
            const Rank rr = relative_rank(us, s2);
            if (rr < RANK_5 || rr > RANK_6 || file_of(s2) < FILE_C || file_of(s2) > FILE_F) continue;
            const bool support = (pawn_attacks_bb(them, s2) & pos.pieces(us, PAWN)) != 0;
            const bool safe = !(adjacent_files(file_of(s2)) & forward_span(us, s2) & pos.pieces(them, PAWN));
            if (support && safe) placed = s2;
        }
        if (placed != SQ_NONE) {
            out.push_back({TH_OUTPOST_KNIGHT, us, X8("el caballo " + sides(us) + " en " + sq(placed) + " ocupa un puesto avanzado que ningún peón " + colour(them) + " puede atacar", std::string("der ") + (us == WHITE ? "weiße" : "schwarze") + " Springer auf " + sq(placed) + " steht auf einem Vorposten, den kein " + (them == WHITE ? "weißer" : "schwarzer") + " Bauer angreifen kann", "le cavalier " + sides(us) + " en " + sq(placed) + " occupe un avant-poste qu'aucun pion " + colour(them) + " ne peut attaquer", "конь " + sides(us) + " на " + sq(placed) + " стоит на форпосте, который не может атаковать ни одна " + (them == WHITE ? "белая" : "чёрная") + " пешка", "o cavalo " + sides(us) + " em " + sq(placed) + " ocupa um posto avançado que nenhum peão " + colour(them) + " pode atacar",
                        sq(placed) + " पर " + hs(us) + " का घोड़ा ऐसे आउटपोस्ट पर है जिस पर कोई " + hc(them) + " प्यादा हमला नहीं कर सकता",
                        "kuda " + sides(us) + " di " + sq(placed) + " berdiri di pos depan yang tidak bisa diserang bidak " + colour(them) + " mana pun",
                        "ang kabayo " + sides(us) + " sa " + sq(placed) + " ay nasa outpost na hindi maaatake ng alinmang " + fk(them) + "pawn") g_tr ? sides(us) + " " + sqc(placed, LOC) + "ki atını hiçbir " + colour(them) + " piyon kovalayamaz"
                                                       : sides(us) + " knight on " + sq(placed) + " stands on an outpost that no " + colour(them) + " pawn can attack"});
            continue;
        }
        Square best = SQ_NONE;
        for (int f = 2; f <= 5 && best == SQ_NONE; ++f)
            for (Rank r : {RANK_5, RANK_6}) {
                Square s2 = make_square(File(f), relative_rank(us, r));
                if (pos.piece_on(s2) != NO_PIECE && color_of(pos.piece_on(s2)) == us && type_of(pos.piece_on(s2)) == PAWN) continue;
                bool support = (pawn_attacks_bb(them, s2) & pos.pieces(us, PAWN)) != 0;
                // no enemy pawn on the neighbouring files, ahead of the square, could ever attack it
                bool safe = !(adjacent_files(File(f)) & forward_span(us, s2) & pos.pieces(them, PAWN));
                if (support && safe && pos.pieces(us, KNIGHT)) { best = s2; break; }
            }
        if (best != SQ_NONE)
            out.push_back({TH_OUTPOST_SQUARE, us, X8("La casilla " + sq(best) + " es un puesto avanzado para un caballo " + colour(us), "Das Feld " + sq(best) + " ist ein Vorposten für einen " + (us == WHITE ? "weißen" : "schwarzen") + " Springer", "La case " + sq(best) + " est un avant-poste pour un cavalier " + colour(us), "Поле " + sq(best) + " — форпост для " + (us == WHITE ? "белого" : "чёрного") + " коня", "A casa " + sq(best) + " é um posto avançado para um cavalo " + colour(us),
                        sq(best) + " खाना " + hc(us, 1) + " घोड़े के लिए आउटपोस्ट है",
                        "Petak " + sq(best) + " adalah pos depan bagi kuda " + colour(us),
                        "Ang square na " + sq(best) + " ay outpost para sa " + fk(us) + "kabayo") g_tr ? sq(best) + " karesi " + colour(us) + " bir at için ileri karakol"
                                                       : "The " + sq(best) + " square is an outpost for a " + colour(us) + " knight"});
    }
    if (out.size() < 2 && phase >= 8) {
        for (int f = 0; f < 8; ++f) {
            if (!open_file(pos, File(f)) || !pos.pieces(ROOK)) continue;
            // Only when exactly one side can occupy the file now, with a rook or queen on it or one safe move away.
            // If both can, or neither, the open file says nothing about this position.
            const bool w = can_take_file(pos, WHITE, File(f)), bl = can_take_file(pos, BLACK, File(f));
            if (w == bl) continue;
            {
                out.push_back({TH_OPEN_FILE, w ? WHITE : BLACK, X8(capitalize(file_word(f)) + " está abierta para las torres", capitalize(file_word(f)) + " ist offen für die Türme", capitalize(file_word(f)) + " est ouverte aux tours", capitalize(file_word(f)) + " открыта для ладей", capitalize(file_word(f)) + " está aberta para as torres",
                        file_word(f) + " हाथियों के लिए खुली है",
                        capitalize(file_word(f)) + " terbuka bagi benteng",
                        "Bukas ang " + file_word(f) + " para sa mga rook") g_tr ? "Kaleler için " + file_word(f) + " açık" : "The " + file_word(f) + " is open for the rooks"});
                break;
            }
        }
    }
    // Opposite-coloured bishops with rooks or queens on the board: one side's bishop aims at squares round the enemy
    // king that the other bishop can never contest
    if (out.size() < 2 && popcount(pos.pieces(WHITE, BISHOP)) == 1 && popcount(pos.pieces(BLACK, BISHOP)) == 1 && !pos.pieces(KNIGHT) &&
        pos.pieces(ROOK, QUEEN)) {
        const Square wb = lsb(pos.pieces(WHITE, BISHOP)), bb = lsb(pos.pieces(BLACK, BISHOP));
        if (((int(file_of(wb)) + int(rank_of(wb)) + int(file_of(bb)) + int(rank_of(bb))) & 1) != 0) {
            auto aims = [&](Color c) {
                const Square ek = pos.king_square(~c);
                return pos.pieces(c, ROOK, QUEEN) && (attacks_of(pos, lsb(pos.pieces(c, BISHOP)), pos.pieces()) & (king_attacks_bb(ek) | square_bb(ek))) != 0;
            };
            const bool w = aims(WHITE), b = aims(BLACK);
            if (w != b) {
                const Color c = w ? WHITE : BLACK;
                const Square bs = lsb(pos.pieces(c, BISHOP)), ek = pos.king_square(~c);
                std::string t;
                switch (g_l) {
                    case TR: t = sides(c) + " " + sqc(bs, LOC) + "ki fili " + sqc(ek, LOC) + "ki " + colour(~c) + " şahın çevresine bakıyor, " + sides(~c) + " fili ise diğer renkte; ağır taşlar varken zıt renkli filler genellikle saldırana yarar"; break;
                    case ES: t = "el alfil " + sides(c) + " en " + sq(bs) + " apunta a las casillas alrededor del rey " + colour(~c) + " en " + sq(ek) + " y el alfil " + sides(~c) + " va por el otro color; con piezas pesadas, los alfiles de distinto color suelen favorecer al atacante"; break;
                    case DE: t = std::string("der ") + (c == WHITE ? "weiße" : "schwarze") + " Läufer auf " + sq(bs) + " zielt auf die Felder um den " + (c == WHITE ? "schwarzen" : "weißen") + " König auf " + sq(ek) + ", der " + (c == WHITE ? "schwarze" : "weiße") + " Läufer läuft auf der anderen Farbe; mit Schwerfiguren begünstigen ungleichfarbige Läufer meist den Angreifer"; break;
                    case FR: t = "le fou " + sides(c) + " en " + sq(bs) + " vise les cases autour du roi " + colour(~c) + " en " + sq(ek) + " et le fou " + sides(~c) + " va sur l'autre couleur ; avec des pièces lourdes, les fous de couleurs opposées favorisent en général l'attaquant"; break;
                    case RU: t = std::string(c == WHITE ? "белый" : "чёрный") + " слон на " + sq(bs) + " нацелен на поля вокруг " + ru_king(~c, GEN) + " на " + sq(ek) + ", а " + (c == WHITE ? "чёрный" : "белый") + " слон ходит по полям другого цвета; при тяжёлых фигурах разноцветные слоны обычно помогают атакующему"; break;
                    case PT: t = "o bispo " + sides(c) + " em " + sq(bs) + " mira as casas ao redor do rei " + colour(~c) + " em " + sq(ek) + " e o bispo " + sides(~c) + " anda na outra cor; com peças pesadas, os bispos de cores opostas costumam favorecer o atacante"; break;
                    case HI: t = sq(bs) + " पर " + hs(c) + " का ऊँट " + sq(ek) + " पर " + hc(~c, 1) + " राजा के आसपास के खानों पर निशाना साधे है, और " + hs(~c) + " का ऊँट दूसरे रंग पर चलता है; भारी मोहरे बोर्ड पर हों तो विपरीत रंग के ऊँट अक्सर हमलावर के काम आते हैं"; break;
                    case ID: t = "gajah " + sides(c) + " di " + sq(bs) + " mengincar petak-petak di sekitar raja " + colour(~c) + " di " + sq(ek) + ", dan gajah " + sides(~c) + " berjalan di warna lain; selama perwira berat masih ada, gajah berlainan warna cenderung menguntungkan penyerang"; break;
                    case FIL: t = "nakatutok ang bishop " + sides(c) + " sa " + sq(bs) + " sa mga square sa paligid ng " + fk(~c) + "hari sa " + sq(ek) + ", at nasa kabilang kulay ang bishop " + sides(~c) + "; habang may mabibigat na piyesa pa, karaniwang pabor sa umaatake ang mga bishop na magkaiba ang kulay"; break;
                    default: t = sides(c) + " bishop on " + sq(bs) + " aims at the squares around the " + colour(~c) + " king on " + sq(ek) + ", and " + sides(~c) + " bishop runs on the other colour; with heavy pieces on, opposite-coloured bishops tend to favour the attacker";
                }
                out.push_back({TH_OCB, c, t});
            }
        }
    }
    // endgame themes
    if (phase <= 6 && out.size() < 2) {
        bool rooks_only = pos.pieces(ROOK) && !pos.pieces(KNIGHT, BISHOP) && !pos.pieces(QUEEN);
        bool pawns_only = !pos.pieces(KNIGHT, BISHOP) && !pos.pieces(ROOK) && !pos.pieces(QUEEN);
        bool ocb = popcount(pos.pieces(WHITE, BISHOP)) == 1 && popcount(pos.pieces(BLACK, BISHOP)) == 1 && !pos.pieces(KNIGHT) &&
                   !pos.pieces(ROOK) && !pos.pieces(QUEEN) &&
                   ((((int(file_of(lsb(pos.pieces(WHITE, BISHOP)))) + int(rank_of(lsb(pos.pieces(WHITE, BISHOP))))) ^
                      (int(file_of(lsb(pos.pieces(BLACK, BISHOP)))) + int(rank_of(lsb(pos.pieces(BLACK, BISHOP)))))) & 1) != 0);
        const Bitboard passers = passed_pawns(pos, WHITE) | passed_pawns(pos, BLACK);
        // With opposite-coloured bishops, passed pawns of one side at least three files apart usually win, because
        // one bishop cannot stop both. Otherwise even a pawn or two up is often a draw.
        Square far_a = SQ_NONE, far_b = SQ_NONE;
        Color far_c = WHITE;
        int far_n = 0;
        if (ocb)
            for (Color c : {WHITE, BLACK}) {
                Square lo = SQ_NONE, hi = SQ_NONE;
                for (Bitboard b = passed_pawns(pos, c); b; ) {
                    const Square x = pop_lsb(b);
                    if (lo == SQ_NONE || file_of(x) < file_of(lo)) lo = x;
                    if (hi == SQ_NONE || file_of(x) > file_of(hi)) hi = x;
                }
                if (lo == SQ_NONE || int(file_of(hi)) - int(file_of(lo)) < 3) continue;
                far_n++, far_a = lo, far_b = hi, far_c = c;
            }
        if (ocb && far_n == 1) {
            const int d = int(file_of(far_b)) - int(file_of(far_a));
            const char* nw = d == 3 ? L("three", "üç", "tres", "drei", "trois", "трёх", "três", "तीन", "tiga", "tatlong") : d == 4 ? L("four", "dört", "cuatro", "vier", "quatre", "четырёх", "quatro", "चार", "empat", "apat na")
                           : d == 5 ? L("five", "beş", "cinco", "fünf", "cinq", "пяти", "cinco", "पाँच", "lima", "limang") : d == 6 ? L("six", "altı", "seis", "sechs", "six", "шести", "seis", "छह", "enam", "anim na") : L("seven", "yedi", "siete", "sieben", "sept", "семи", "sete", "सात", "tujuh", "pitong");
            const std::string two = sq(far_a) + L(" and ", " ve ", " y ", " und ", " et ", " и ", " e ", " और ", " dan ", " at ") + sq(far_b);
            std::string t;
            switch (g_l) {
                case TR: t = "Zıt renkli fillere rağmen " + sides(far_c) + " " + two + " karelerindeki geçer piyonları arasında " + nw + " hatlık mesafe var; bu kadar uzak geçer piyonlar genellikle kazanır, çünkü tek fil ikisini birden durduramaz"; break;
                case ES: t = "Con alfiles de distinto color, los peones pasados " + sides(far_c) + " en " + two + " están a " + nw + " columnas; peones pasados tan separados suelen ganar, porque un alfil no puede parar ambos"; break;
                case DE: t = "Trotz ungleichfarbiger Läufer stehen die Freibauern von " + side(far_c) + " auf " + two + " " + nw + " Linien auseinander; so weit getrennte Freibauern gewinnen meist, da ein Läufer nicht beide aufhalten kann"; break;
                case FR: t = "Avec des fous de couleurs opposées, les pions passés " + sides(far_c) + " en " + two + " sont à " + nw + " colonnes l'un de l'autre ; des pions passés aussi éloignés gagnent en général, car un fou ne peut pas arrêter les deux"; break;
                case RU: t = "При разноцветных слонах проходные " + sides(far_c) + " на " + two + " находятся в " + nw + " вертикалях друг от друга; такие далёкие проходные обычно выигрывают, ведь один слон не остановит обе"; break;
                case PT: t = "Com bispos de cores opostas, os peões passados " + sides(far_c) + " em " + two + " estão a " + nw + " colunas de distância; peões passados tão separados costumam vencer, pois um bispo não para os dois"; break;
                case HI: t = "विपरीत रंग के ऊँटों के साथ " + two + " पर " + hs(far_c) + " के पास्ड प्यादों के बीच " + nw + " फ़ाइलों का फ़ासला है; इतनी दूर के पास्ड प्यादे आम तौर पर जीतते हैं, क्योंकि एक ऊँट दोनों को नहीं रोक सकता"; break;
                case ID: t = "Dengan gajah berlainan warna, bidak-bidak bebas " + sides(far_c) + " di " + two + " terpisah " + nw + " lajur; bidak bebas sejauh itu biasanya menang, karena satu gajah tidak bisa menahan keduanya"; break;
                case FIL: t = "Sa mga bishop na magkaiba ang kulay, ang mga passed pawn " + sides(far_c) + " sa " + two + " ay " + nw + " file ang layo sa isa't isa; karaniwang panalo ang mga passed pawn na ganoon kalayo, dahil hindi kayang pigilan ng iisang bishop ang dalawa"; break;
                default: t = "With bishops of opposite colours, " + sides(far_c) + " passed pawns on " + two + " are " + nw + " files apart; passed pawns that far apart usually win, as one bishop cannot stop both";
            }
            out.push_back({TH_OCB, far_c, t});
        }
        else if (ocb) out.push_back({TH_OCB, WHITE, L("With bishops of opposite colours even a pawn or two up is often only a draw",
                                                 "Zıt renkli fillerle bir iki piyon fazlası bile çoğu zaman ancak beraberlik getirir", "Con alfiles de distinto color, incluso uno o dos peones de más suelen dar solo tablas", "Mit ungleichfarbigen Läufern reichen oft selbst ein oder zwei Mehrbauern nur zum Remis", "Avec des fous de couleurs opposées, même un ou deux pions de plus ne donnent souvent que la nulle", "С разноцветными слонами даже лишние одна-две пешки часто дают лишь ничью", "Com bispos de cores opostas, até um ou dois peões a mais costumam dar apenas empate", "विपरीत रंग के ऊँटों के साथ एक-दो प्यादे ज़्यादा होने पर भी बाज़ी अक्सर ड्रॉ ही रहती है", "Dengan gajah berlainan warna, unggul satu atau dua bidak pun sering hanya remis", "Sa mga bishop na magkaiba ang kulay, kahit lamang ng isa o dalawang pawn ay madalas tabla lang")});
        else if (rooks_only && passers) {
            // a named setup (Lucena, Philidor) is more useful than the general rule; a cut-off king is mentioned
            // along with the rule
            const size_t n0 = out.size();
            rook_setups(pos, out);
            const bool named = out.size() > n0 && (out.back().id == TH_LUCENA || out.back().id == TH_PHILIDOR);
            // the rooks play around the most advanced passed pawn
            Square far = lsb(passers);
            for (Bitboard b = passers; b; ) {
                const Square x = pop_lsb(b);
                if (relative_rank(color_of(pos.piece_on(x)), x) > relative_rank(color_of(pos.piece_on(far)), far)) far = x;
            }
            if (!named) out.push_back({TH_ROOK_ENDGAME, color_of(pos.piece_on(far)),
                           X8("En este final de torres, el lugar de las torres es detrás del peón pasado de " + sq(far), "In diesem Turmendspiel gehören die Türme hinter den Freibauern auf " + sq(far), "Dans cette finale de tours, la place des tours est derrière le pion passé en " + sq(far), "В этом ладейном эндшпиле место ладей — позади проходной пешки на " + sq(far), "Neste final de torres, o lugar das torres é atrás do peão passado de " + sq(far),
                        "इस हाथी एंडगेम में हाथियों की जगह " + sq(far) + " के पास्ड प्यादे के पीछे है",
                        "Dalam babak akhir benteng ini, tempat benteng adalah di belakang bidak bebas di " + sq(far),
                        "Sa rook endgame na ito, ang lugar ng mga rook ay sa likod ng passed pawn sa " + sq(far)) g_tr ? "Bu kale oyunsonunda kalelerin yeri " + sqc(far, LOC) + "ki geçer piyonun arkası"
                                : "In this rook endgame the rooks belong behind the passed pawn on " + sq(far)});
        } else if (pawns_only) {
            Square kw = pos.king_square(WHITE), kb = pos.king_square(BLACK);
            Square ow = outside_passer(pos, WHITE, passed_pawns(pos, WHITE)), ob = outside_passer(pos, BLACK, passed_pawns(pos, BLACK));
            if (file_of(kw) == file_of(kb) && std::abs(rank_of(kw) - rank_of(kb)) == 2) {
                const Color c = ~pos.side_to_move();
                out.push_back({TH_OPPOSITION, c, X8("Los reyes están frente a frente y " + side(c) + " tienen la oposición", "Die Könige stehen sich gegenüber, und " + side(c) + " hat die Opposition", "Les rois sont face à face et " + side(c) + " ont l'opposition", "Короли стоят друг против друга, и оппозиция у " + side(c, GEN), "Os reis estão frente a frente e " + side(c) + " têm a oposição",
                        std::string("दोनों राजा आमने-सामने हैं और ऑपोज़िशन ") + hs(c) + " के पास है",
                        "Kedua raja berhadapan dan " + std::string(side_name(c)) + " memegang oposisi",
                        "Magkaharap ang mga hari at hawak ng " + std::string(side_name(c)) + " ang opposition") g_tr ? "Şahlar karşı karşıya ve opozisyon " + side(c, LOC)
                                                      : "The kings face each other and " + std::string(side_name(c)) + " has the opposition"});
            } else if ((ow != SQ_NONE) != (ob != SQ_NONE)) {
                const Color c = ow != SQ_NONE ? WHITE : BLACK;
                const Square s2 = ow != SQ_NONE ? ow : ob;
                out.push_back({TH_OUTSIDE_PASSER, c, X8("el peón pasado alejado " + sides(c) + " en " + sq(s2) + " alejará al rey " + colour(~c) + " de los demás peones", "der entfernte Freibauer von " + side(c) + " auf " + sq(s2) + " wird den " + (~c == WHITE ? "weißen" : "schwarzen") + " König von den anderen Bauern weglocken", "le pion passé éloigné " + sides(c) + " en " + sq(s2) + " va éloigner le roi " + colour(~c) + " des autres pions", "отдалённая проходная " + sides(c) + " на " + sq(s2) + " отвлечёт " + ru_king(~c, ACC) + " от остальных пешек", "o peão passado distante " + sides(c) + " em " + sq(s2) + " vai afastar o rei " + colour(~c) + " dos outros peões",
                        sq(s2) + " पर " + hs(c) + " का बाहरी पास्ड प्यादा " + hc(~c, 1) + " राजा को बाक़ी प्यादों से दूर खींच ले जाएगा",
                        "bidak bebas jauh " + sides(c) + " di " + sq(s2) + " akan menarik raja " + colour(~c) + " menjauh dari bidak-bidak lain",
                        "ang malayong passed pawn " + sides(c) + " sa " + sq(s2) + " ay maglalayo sa " + fk(~c) + "hari mula sa ibang mga pawn") g_tr ? sides(c) + " " + sqc(s2, LOC) + "ki dış geçer piyonu " + colour(~c) + " şahı diğer piyonlardan uzaklaştıracak"
                                                          : sides(c) + " outside passed pawn on " + sq(s2) + " will pull the " + colour(~c) +
                                                            " king away from the other pawns"});
            }
        }
    }
    // Bad bishop: most own pawns stand on its colour and are blocked in the centre. A third theme is allowed here,
    // because the description drops themes that the plans already cover and this one would often lose its place in
    // endgames.
    for (int c = 0; c < 2 && out.size() < 3; ++c) {
        Color us = Color(c);
        if (popcount(pos.pieces(us, BISHOP)) != 1) continue;
        Square b = lsb(pos.pieces(us, BISHOP));
        bool dark = ((int(file_of(b)) + int(rank_of(b))) & 1) == 0;
        int same = 0, total = 0;
        for (Bitboard x = pos.pieces(us, PAWN); x; ) { Square ps = pop_lsb(x); ++total; if ((((int(file_of(ps)) + int(rank_of(ps))) & 1) == 0) == dark) ++same; }
        // "Hemmed in" has to be true on the board: few squares for the bishop, and at least one own pawn of its
        // colour blocked on the c- to f-files. A bishop roaming in the enemy camp is not bad.
        const int squares = popcount(attacks_of(pos, b, pos.pieces()) & ~pos.pieces(us));
        int blocked = 0;
        for (Bitboard x = pos.pieces(us, PAWN); x; ) {
            Square ps = pop_lsb(x);
            const int f = int(file_of(ps));
            if (f < 2 || f > 5 || ((((f + int(rank_of(ps))) & 1) == 0) != dark)) continue;
            const int r = int(rank_of(ps)) + (us == WHITE ? 1 : -1);
            if (r >= 0 && r <= 7 && pos.piece_on(make_square(File(f), Rank(r))) != NO_PIECE) ++blocked;
        }
        // Three more conditions, all required. They rule out cases like the bishop on b3 in the Scheveningen, whose
        // own pawns are on light squares while its diagonal to e6 and f7 is open:
        //  - at least two own pawns of its colour stand in its way on its diagonals;
        //  - few safe squares now (not covered by enemy pawns or cheaper pieces);
        //  - no diagonal of three or more squares within reach. An enemy piece at the end of the diagonal counts as a
        //    square, since the bishop attacks it; an own piece does not.
        const int in_way = popcount(bishop_attacks_bb(b, pos.pieces(us, PAWN)) & pos.pieces(us, PAWN));
        const int safe = slider_safe_squares(pos, us, BISHOP, b, b);
        bool long_diagonal = false;
        for (int d : {9, 7, -7, -9}) {
            int run = 0;
            for (int x = int(b); ; ) {
                const int f0 = x & 7;
                x += d;
                if (x < 0 || x > 63 || std::abs((x & 7) - f0) != 1) break;
                if (pos.pieces(us) & square_bb(Square(x))) break;
                ++run;
                if (pos.pieces() & square_bb(Square(x))) break;   // an enemy piece
            }
            if (run >= 3) long_diagonal = true;
        }
        if (total >= 5 && same * 3 >= total * 2 && squares <= 4 && blocked >= 1 && in_way >= 2 && safe <= 3 && !long_diagonal)
            out.push_back({TH_BAD_BISHOP, us, X8("el alfil " + sides(us) + " en " + sq(b) + " está encerrado por sus propios peones en casillas " + (dark ? "oscuras" : "claras"), std::string("der ") + (us == WHITE ? "weiße" : "schwarze") + " Läufer auf " + sq(b) + " ist von den eigenen Bauern auf den " + (dark ? "dunklen" : "hellen") + " Feldern eingesperrt", "le fou " + sides(us) + " en " + sq(b) + " est enfermé par ses propres pions sur les cases " + (dark ? "noires" : "blanches"), "слон " + sides(us) + " на " + sq(b) + " заперт собственными пешками на " + (dark ? "тёмных" : "светлых") + " полях", "o bispo " + sides(us) + " em " + sq(b) + " está preso pelos próprios peões nas casas " + (dark ? "escuras" : "claras"),
                        sq(b) + " पर " + hs(us) + " का ऊँट " + (dark ? "गहरे" : "हल्के") + " खानों पर खड़े अपने ही प्यादों के पीछे बंद है",
                        "gajah " + sides(us) + " di " + sq(b) + " terkurung oleh bidak-bidaknya sendiri di petak " + (dark ? "gelap" : "terang"),
                        "ang bishop " + sides(us) + " sa " + sq(b) + " ay nakakulong sa likod ng sarili nitong mga pawn sa mga " + (dark ? "madilim" : "maliwanag") + " na square") g_tr ? sides(us) + " " + sqc(b, LOC) + "ki fili " + (dark ? "siyah" : "beyaz") + " karelerdeki kendi piyonlarının arkasında sıkışmış"
                                                   : sides(us) + " bishop on " + sq(b) + " is hemmed in by its own pawns on the " + (dark ? "dark" : "light") + " squares"});
    }
    return out;
}

// ---------------------------------------------------------------- knight routes

// Safe squares for a knight of side c: not occupied by its own pieces and not attacked by an enemy pawn
int knight_safe_squares(const Position& pos, Color c, Square s) {
    Bitboard pawn_hits = 0;
    for (Bitboard b = pos.pieces(~c, PAWN); b; ) pawn_hits |= pawn_attacks_bb(~c, pop_lsb(b));
    return popcount(knight_attacks_bb(s) & ~pos.pieces(c) & ~pawn_hits);
}

// What side `c` wins by starting an exchange on `y`, where a piece worth `victim` stands. `att` holds the pieces of
// both sides that attack `y` (x-rays and pins are ignored). Each side takes with its cheapest piece and may stop.
int exchange_gain(const Position& pos, Color c, Square y, int victim, Bitboard att) {
    auto cheapest = [&](Color side, Bitboard& left) -> int {
        int best = 0; Square bs = SQ_NONE;
        for (Bitboard b = left & pos.pieces(side); b; ) {
            const Square s = pop_lsb(b);
            const PieceType pt = type_of(pos.piece_on(s));
            const int v = pt == KING ? 20000 : VAL[pt];
            if (bs == SQ_NONE || v < best) { best = v; bs = s; }
        }
        if (bs == SQ_NONE) return -1;
        left &= ~square_bb(bs);
        return best;
    };
    int gain[34], d = 0;
    Bitboard left = att;
    int on_square = victim;
    Color side = c;
    gain[0] = 0;
    while (d < 32) {
        const int v = cheapest(side, left);
        if (v < 0) break;
        ++d;
        gain[d] = on_square - gain[d - 1];   // what `side` has gained after taking, from its own point of view
        on_square = v;
        side = ~side;
    }
    while (d > 1) { gain[d - 1] = -std::max(-gain[d - 1], gain[d]); --d; }
    return d >= 1 ? gain[1] : 0;
}

// Builds the position with the piece on `from` moved to the empty square `to` and `stm` to move (with from == to only
// the side to move changes). Castling rights and the en passant square are dropped. Returns false when the result is
// not legal: the side not to move in check, or a pawn on its first or last rank.
bool moved_piece_position(const Position& pos, Square from, Square to, Color stm, Position& out) {
    const std::string fen = pos.to_fen();
    const size_t sp = fen.find(' ');
    if (sp == std::string::npos) return false;
    std::string cells;
    for (char ch : fen.substr(0, sp)) {
        if (ch == '/') continue;
        if (ch >= '1' && ch <= '8') cells.append(size_t(ch - '0'), '.');
        else cells += ch;
    }
    if (cells.size() != 64) return false;
    auto at = [](Square s) { return size_t((7 - int(rank_of(s))) * 8 + int(file_of(s))); };
    if (from != to) {
        if (cells[at(to)] != '.') return false;
        cells[at(to)] = cells[at(from)];
        cells[at(from)] = '.';
        if ((cells[at(to)] == 'P' || cells[at(to)] == 'p') && (rank_of(to) == RANK_1 || rank_of(to) == RANK_8)) return false;
    }
    std::string board;
    for (int r = 0; r < 8; ++r) {
        int e = 0;
        for (int f = 0; f < 8; ++f) {
            const char ch = cells[size_t(r * 8 + f)];
            if (ch == '.') { ++e; continue; }
            if (e) board += char('0' + e);
            e = 0;
            board += ch;
        }
        if (e) board += char('0' + e);
        if (r < 7) board += '/';
    }
    if (!out.set_fen(board + (stm == WHITE ? " w" : " b") + " - - 0 1")) return false;
    return !(out.attackers_to(out.king_square(~stm)) & out.pieces(stm));
}

// A short engine search that the checks on routes and threats use: fixed depth, one thread, no book, no tablebases,
// at most 40,000 nodes, and a small hash that is cleared before every call so the answer is always the same. The
// score is in centipawns for the side to move, with mates and tablebase wins capped at +-3000. Each thread creates
// its engine on first use.
constexpr int GATE_DEPTH = 7;
// Results are cached per thread by position key and depth. That is safe because the hash is cleared before each
// search, and it saves time because the route checks search the same starting position once per candidate.
Search::SearchResult gate_run(const Position& p, int depth) {
    thread_local std::unordered_map<Key, Search::SearchResult> memo;
    const Key k = p.key() ^ (Key(depth) * 0x9E3779B97F4A7C15ULL) ^ Key(p.rule50_count());
    if (auto it = memo.find(k); it != memo.end()) return it->second;
    if (memo.size() >= 512) memo.clear();
    thread_local std::unique_ptr<Search::Engine> eng;
    if (!eng) { eng = std::make_unique<Search::Engine>(); eng->set_hash_mb(2); }
    eng->clear_hash();
    SearchLimits lim;
    lim.depth = depth;
    lim.nodes = 40000;   // a cap for sharp positions; with one thread the result is still the same on every run
    Search::SearchOptions o;
    o.threads = 1; o.hash_mb = 2; o.multi_pv = 1; o.use_book = false; o.independent_lines = true; o.use_syzygy = false; o.show_wdl = false;
    return memo[k] = eng->search(p, lim, o, true);
}
int gate_search(const Position& p, int depth) { return std::clamp(int(gate_run(p, depth).score), -3000, 3000); }

// Checks that a route can end where it ends. With the piece of side us on `last` and the opponent to move, the
// material search (Refute::outcome: captures, checks and one quiet first reply, every defence, 3-4 plies) may leave
// us at most `max_loss` worse than with the piece still on `from`. This keeps a route from ending on a square where
// the piece, or something it used to guard, is lost. The squares on the way have already passed the exchange test of
// the route finders. Returns true when the check cannot be made (we are in check, or the search gave up).
bool route_end_holds(const Position& pos, Color us, Square from, Square last, int max_loss = 50) {
    if (pos.side_to_move() == us && pos.in_check()) return true;
    Position home, there;
    if (!moved_piece_position(pos, from, from, ~us, home)) return true;
    if (!moved_piece_position(pos, from, last, ~us, there)) return false;   // the move would leave our king in check
    bool ok1 = true, ok2 = true;
    const int base = Refute::outcome(home, ok1, 20000);
    const int after = Refute::outcome(there, ok2, 20000);
    if (!ok1 || !ok2 || after >= base - max_loss) return true;
    // The material search counts a pawn as lost even when the engine sees it come back or sees enough for it, such as
    // Nc3-d5 in an Open Sicilian, where ...Nxe4 is met by Nxe7+ and a pin. A loss it finds is therefore checked with
    // a short engine search of both positions, and only a loss confirmed there rejects the route.
    const int s_home = -gate_search(home, GATE_DEPTH), s_there = -gate_search(there, GATE_DEPTH);
    return s_there >= s_home - max_loss;
}

// The shortest route for a knight of side c from `from`, in at most `maxd` moves. The goal is `to`, or with SQ_NONE
// the square that gives the knight the most safe squares, at least `min_gain` more than now. Every square on the way
// and the last one must be empty, not attacked by an enemy pawn, and safe in the exchange sense. Returns the squares
// after `from`, or nothing if there is no such route.
std::vector<Square> knight_route(const Position& pos, Color c, Square from, Square to, int maxd, int min_gain = 3) {
    Bitboard pawn_hits = 0;
    for (Bitboard b = pos.pieces(~c, PAWN); b; ) pawn_hits |= pawn_attacks_bb(~c, pop_lsb(b));
    // A square is allowed when it is empty, no enemy pawn attacks it, and the exchange the opponent can start there
    // wins nothing. The knight's old square counts as empty. Asking only "do we defend it" would accept a square with
    // two attackers against one defender.
    Bitboard ok = 0;
    const Bitboard occ = pos.pieces() & ~square_bb(from);
    for (Bitboard e = ~pos.pieces() & ~pawn_hits; e; ) {
        const Square y = pop_lsb(e);
        const Bitboard att = pos.attackers_to(y, occ);
        if (!(att & pos.pieces(~c)) || exchange_gain(pos, ~c, y, 320, att & ~square_bb(from)) <= 0) ok |= square_bb(y);
    }
    Square parent[SQUARE_NB];
    int depth[SQUARE_NB];
    for (int i = 0; i < SQUARE_NB; ++i) { parent[i] = SQ_NONE; depth[i] = -1; }
    depth[from] = 0;
    std::vector<Square> q{from};
    for (size_t i = 0; i < q.size(); ++i) {
        const Square x = q[i];
        if (depth[x] >= maxd) continue;
        for (Bitboard n = knight_attacks_bb(x) & ok; n; ) {
            const Square y = pop_lsb(n);
            if (depth[y] >= 0) continue;
            depth[y] = depth[x] + 1;
            parent[y] = x;
            q.push_back(y);
        }
    }
    Square goal = to;
    if (to == SQ_NONE) {
        // The safe squares of the goal are counted as if the knight had already left `from`. Goals are tried from
        // best to worst, and the first one that passes route_end_holds wins.
        const int floor = knight_safe_squares(pos, c, from) + min_gain - 1;
        std::vector<std::pair<int, Square>> cand;
        for (Square y : q)
            if (y != from) { const int v = knight_safe_squares(pos, c, y); if (v > floor) cand.push_back({v, y}); }
        std::stable_sort(cand.begin(), cand.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (const auto& [v, y] : cand)
            if (route_end_holds(pos, c, from, y)) { goal = y; break; }
    } else if (depth[goal] > 0 && !route_end_holds(pos, c, from, goal)) return {};
    if (goal == SQ_NONE || depth[goal] <= 0) return {};
    std::vector<Square> r;
    for (Square y = goal; y != from; y = parent[y]) r.push_back(y);
    std::reverse(r.begin(), r.end());
    return r;
}

// "Nc3-e2-f4-d5" with the knight letter of the commentary language
std::string route_text(Square from, const std::vector<Square>& r) {
    std::string t = loc_san("N") + sq(from);
    for (Square y : r) t += "-" + sq(y);
    return t;
}

// ---------------------------------------------------------------- bishop and rook routes

Bitboard pawn_hits_of(const Position& pos, Color c) {   // squares the pawns of side c attack
    Bitboard b = 0;
    for (Bitboard p = pos.pieces(c, PAWN); p; ) b |= pawn_attacks_bb(c, pop_lsb(p));
    return b;
}

// Safe squares a bishop or rook of side c would have on s after leaving `from`: not occupied by an own piece and not
// attacked by an enemy pawn. With s == from this is its current count.
int slider_safe_squares(const Position& pos, Color c, PieceType pt, Square from, Square s) {
    const Bitboard occ = (pos.pieces() & ~square_bb(from)) | square_bb(s);
    const Bitboard own = pos.pieces(c) & ~square_bb(from);
    return popcount(attacks_bb(pt, s, occ) & ~own & ~pawn_hits_of(pos, ~c));
}

// Every square a bishop or rook of side c can reach from `from` in at most `maxd` moves. It may stop only on squares
// that are empty, not attacked by a cheaper enemy piece, and not losing in an exchange. depth[] is -1 for squares out
// of reach.
struct PieceBfs { Square parent[SQUARE_NB]; int depth[SQUARE_NB]; std::vector<Square> order; };
PieceBfs slider_bfs(const Position& pos, Color c, PieceType pt, Square from, int maxd) {
    PieceBfs r;
    for (int i = 0; i < SQUARE_NB; ++i) { r.parent[i] = SQ_NONE; r.depth[i] = -1; }
    Bitboard cheaper = pos.pieces(~c, PAWN);
    if (pt == ROOK) cheaper |= pos.pieces(~c, KNIGHT) | pos.pieces(~c, BISHOP);
    Bitboard ok = 0;
    for (Bitboard e = ~pos.pieces(); e; ) {
        const Square y = pop_lsb(e);
        const Bitboard att = pos.attackers_to(y);
        if (att & cheaper) continue;
        // as for the knight: the exchange the opponent can start there must win nothing
        if (!(att & pos.pieces(~c)) || exchange_gain(pos, ~c, y, VAL[pt], att & ~square_bb(from)) <= 0) ok |= square_bb(y);
    }
    const Bitboard occ = pos.pieces() & ~square_bb(from);
    r.depth[from] = 0;
    r.order.push_back(from);
    for (size_t i = 0; i < r.order.size(); ++i) {
        const Square x = r.order[i];
        if (r.depth[x] >= maxd) continue;
        for (Bitboard n = attacks_bb(pt, x, occ) & ok; n; ) {
            const Square y = pop_lsb(n);
            if (r.depth[y] >= 0) continue;
            r.depth[y] = r.depth[x] + 1;
            r.parent[y] = x;
            r.order.push_back(y);
        }
    }
    return r;
}

std::vector<Square> bfs_path(const PieceBfs& b, Square from, Square goal) {
    std::vector<Square> r;
    for (Square y = goal; y != from && y != SQ_NONE; y = b.parent[y]) r.push_back(y);
    std::reverse(r.begin(), r.end());
    return r;
}

// Can a rook or queen of side a stand on the file of the pawn on s with a clear view of it, now or within two safe
// moves? (For "safe" see slider_bfs.)
bool rook_reaches_pawn(const Position& pos, Color a, Square s) {
    for (Bitboard r = pos.pieces(a, ROOK, QUEEN); r; ) {
        const Square x = pop_lsb(r);
        const Bitboard occ = pos.pieces() & ~square_bb(x);
        if (file_of(x) == file_of(s) && (rook_attacks_bb(x, occ) & square_bb(s))) return true;
        const PieceBfs b = slider_bfs(pos, a, ROOK, x, 2);
        for (Square y : b.order)
            if (y != x && file_of(y) == file_of(s) && (rook_attacks_bb(y, occ) & square_bb(s))) return true;
    }
    return false;
}

// How much `side` can bring to bear on s in one move: the number of its pieces (no king, no pawns) that attack s now
// or after one safe move, plus the pawns that attack s already.
int pressure_on(const Position& pos, Color side, Square s) {
    int n = popcount(pawn_attacks_bb(~side, s) & pos.pieces(side, PAWN));
    const Bitboard occ0 = pos.pieces();
    for (Bitboard b = pos.pieces(side) & ~pos.pieces(side, PAWN, KING); b; ) {
        const Square x = pop_lsb(b);
        const PieceType pt = type_of(pos.piece_on(x));
        const Bitboard occ = occ0 & ~square_bb(x);
        auto hits = [&](Square y) { return (attacks_bb(pt, y, occ | square_bb(y)) & square_bb(s)) != 0; };
        if (attacks_bb(pt, x, occ0) & square_bb(s)) { ++n; continue; }
        bool found = false;
        for (Bitboard m = attacks_bb(pt, x, occ0) & ~pos.pieces(); m && !found; ) {
            const Square y = pop_lsb(m);
            if (!hits(y)) continue;
            const Bitboard att = pos.attackers_to(y, occ);
            if (!(att & pos.pieces(~side)) || exchange_gain(pos, ~side, y, VAL[pt], att) <= 0) found = true;
        }
        if (found) ++n;
    }
    return n;
}

// Can side c put a rook or queen on file f? True if one stands there, or if one gets there in one move onto an empty
// square that no cheaper enemy piece attacks and where the exchange does not lose.
bool can_take_file(const Position& pos, Color c, File f) {
    for (Bitboard r = pos.pieces(c, ROOK, QUEEN); r; ) {
        const Square x = pop_lsb(r);
        if (file_of(x) == f) return true;
        const PieceBfs b = slider_bfs(pos, c, ROOK, x, 1);
        for (Square y : b.order)
            if (y != x && file_of(y) == f) return true;
    }
    return false;
}

// Does the engine's line support a route? When the app sends a line, a route is offered as a plan only if, within the
// first twelve plies, the piece on `from` lands on one of the route's squares, in whatever order. A line that leaves
// the piece alone, moves it elsewhere first or lets it be captured does not count.
bool line_backs_route(const Position& pos, Color us, const std::vector<Move>& line, Square from, const std::vector<Square>& route) {
    if (line.empty() || route.empty()) return true;
    Position p = pos;
    std::deque<StateInfo> st;
    Square at = from;
    for (size_t i = 0; i < line.size() && i < 12; ++i) {
        const Move m = line[i];
        if (!p.is_pseudo_legal(m) || !p.is_legal(m)) return false;
        if (p.side_to_move() != us && m.to_sq() == at) return false;          // taken
        if (p.side_to_move() == us && m.from_sq() == at) {
            at = m.to_sq();
            return std::find(route.begin(), route.end(), at) != route.end();
        }
        st.emplace_back();
        p.do_move(m, st.back());
    }
    return false;
}

// Plays the route out on the board. The route moves of side us are made one by one, and the opponent answers with the
// best move of a short search (depth ROUTE_REPLY_DEPTH), moving first if it is their turn.
//  - A reply can make a threat that the next route move would ignore (...Na5 against a bishop, after Nh3-g5). If our
//    best move beats the route move by more than ROUTE_DETOUR_LOSS of win chance, it is played first. This is allowed
//    twice, and never with the routed piece or onto a square of the route.
//  - A reply can give check. The best way out is then played, at most four times, without using up a detour.
// The route fails when a route move is no longer legal (blocked or pinned), when a reply takes the piece, or when the
// search after the last route move (depth GATE_DEPTH) shows a loss of more than `max_loss` of win chance compared
// with the starting position. Win chance is used instead of centipawns because 2554 -> 2369 in a won ending is no
// loss. `max_loss` is 10 points, about a pawn in a level position. A tighter limit such as 30 cp drowns in noise at
// depth 7: Nc3-d5 in a typical Sicilian scores 68 cp below the best move there and 16 cp below it at depth 14. So the
// check shows that the route works against real replies, and not that it is the best plan. An empty route passes.
double win_chance_cp(int cp);
constexpr int ROUTE_REPLY_DEPTH = 4;
constexpr double ROUTE_DETOUR_LOSS = 0.05;
bool route_played_holds(const Position& pos, Color us, Square from, const std::vector<Square>& route, double max_loss = 0.10) {
    if (route.empty()) return true;
    Position p = pos;
    std::deque<StateInfo> st;
    auto play = [&](Move m) { st.emplace_back(); p.do_move(m, st.back()); };
    const int s0 = gate_search(pos, GATE_DEPTH);
    const int base = pos.side_to_move() == us ? s0 : -s0;
    Square at = from;
    auto reply = [&]() -> bool {   // false when the reply takes the piece
        const Move r = gate_run(p, ROUTE_REPLY_DEPTH).best_move;
        // no move (mate or stalemate); the final search takes care of it
        if (!r.is_ok() || !p.is_pseudo_legal(r) || !p.is_legal(r)) return true;
        if (r.to_sq() == at) return false;
        play(r);
        return true;
    };
    if (p.side_to_move() != us && !reply()) return false;
    int detours = 0, evasions = 0;
    for (size_t i = 0; i < route.size(); ) {
        if (p.side_to_move() != us) return false;   // the opponent had no move
        const Move m = parse(p, sq(at) + sq(route[i]));
        if (!m.is_ok()) {
            // in check the way out is forced, so it does not count as a detour
            if (!p.in_check() || ++evasions > 4) return false;
            const Move bm = gate_run(p, ROUTE_REPLY_DEPTH).best_move;
            if (!bm.is_ok() || bm.from_sq() == at || !p.is_pseudo_legal(bm) || !p.is_legal(bm)) return false;
            play(bm);
            if (!reply()) return false;
            continue;
        }
        if (detours < 2) {
            const Search::SearchResult b = gate_run(p, ROUTE_REPLY_DEPTH);
            const Move bm = b.best_move;
            const bool on_route = std::find(route.begin() + long(i), route.end(), bm.to_sq()) != route.end();
            if (bm.is_ok() && bm != m && bm.from_sq() != at && !on_route && p.is_pseudo_legal(bm) && p.is_legal(bm)) {
                const int best = std::clamp(int(b.score), -3000, 3000);
                play(m);
                const int with_route = -gate_search(p, ROUTE_REPLY_DEPTH);
                p.undo_move(m);
                st.pop_back();
                if (win_chance_cp(with_route) < win_chance_cp(best) - ROUTE_DETOUR_LOSS) {
                    play(bm);
                    ++detours;
                    if (!reply()) return false;
                    continue;
                }
            }
        }
        play(m);
        at = route[i++];
        if (i < route.size() && !reply()) return false;
    }
    const int end = -gate_search(p, GATE_DEPTH);
    return win_chance_cp(end) >= win_chance_cp(base) - max_loss;
}

// The last check for a route before it becomes a plan. With an engine line, the line decides, since it is a deeper
// search than the one in route_played_holds; at depth 4 that one can drift far away from it (in a test position it
// ended 10 pawns down after missing ...Nxh3+ gxh3). Without a line, the route is played out against the short search.
bool route_backed(const Position& pos, Color us, const std::vector<Move>& line, Square from, const std::vector<Square>& route) {
    return line.empty() ? route_played_holds(pos, us, from, route) : line_backs_route(pos, us, line, from, route);
}

// Does the engine's line go after the pawn on t? Within its first twelve plies side us must take on t, or have at
// least two pawns or pieces (not the king) attacking t after one of its moves. The check ends when the pawn on t
// moves or is gone.
bool line_hits_target(const Position& pos, Color us, const std::vector<Move>& line, Square t) {
    if (line.empty()) return false;
    const Piece target = pos.piece_on(t);
    if (target == NO_PIECE || type_of(target) != PAWN || color_of(target) == us) return false;
    Position p = pos;
    std::deque<StateInfo> st;
    for (size_t i = 0; i < line.size() && i < 12; ++i) {
        const Move m = line[i];
        if (!p.is_pseudo_legal(m) || !p.is_legal(m)) return false;
        const bool ours = p.side_to_move() == us;
        if (ours && m.to_sq() == t) return true;
        st.emplace_back();
        p.do_move(m, st.back());
        if (p.piece_on(t) != target) return false;
        if (ours && popcount(p.attackers_to(t) & p.pieces(us) & ~p.pieces(us, KING)) >= 2) return true;
    }
    return false;
}

// Is the first move of a route legal? With us to move it is tested as a move. Otherwise the piece must not be pinned
// to its king, unless it stays on the line of the pin.
bool first_move_ok(const Position& pos, Color us, Square from, Square to) {
    if (pos.side_to_move() == us) return parse(pos, sq(from) + sq(to)).is_ok();
    const Square k = pos.king_square(us);
    const Bitboard occ = (pos.pieces() & ~square_bb(from)) | square_bb(to);
    const Bitboard diag = pos.pieces(~us, BISHOP) | pos.pieces(~us, QUEEN), orth = pos.pieces(~us, ROOK) | pos.pieces(~us, QUEEN);
    return !((bishop_attacks_bb(k, occ) & diag) | (rook_attacks_bb(k, occ) & orth));
}

// "Bc8-d7-e8" / "Ra1-d1" with the piece letter of the commentary language
std::string piece_route_text(PieceType pt, Square from, const std::vector<Square>& r) {
    std::string t = loc_san(pt == BISHOP ? "B" : pt == ROOK ? "R" : "N") + sq(from);
    for (Square y : r) t += "-" + sq(y);
    return t;
}

// The passive minor piece of side us, a knight on the rim or a bishop with at most two safe squares, and the shortest
// way (two moves at most) to a square with at least three more safe squares. The piece with fewer safe squares is
// chosen, the knight on a tie. It must not be under attack and the first move must be legal. A bishop also needs
// `line`, the engine's line from this position, to move it.
struct PieceRoute { PieceType pt = NO_PIECE_TYPE; Square from = SQ_NONE; int now = 0; std::vector<Square> route; File file = FILE_A; bool open = false; };
PieceRoute worst_minor(const Position& pos, Color us, const std::vector<Move>& line) {
    PieceRoute best;
    auto legal_first = [&](Square from, Square to) { return first_move_ok(pos, us, from, to); };
    for (Bitboard n = pos.pieces(us, KNIGHT); n; ) {
        const Square k = pop_lsb(n);
        // on the a- or h-file, or stuck on the enemy back rank
        const bool rim = file_of(k) == FILE_A || file_of(k) == FILE_H || relative_rank(us, k) == RANK_8;
        const int now = knight_safe_squares(pos, us, k);
        if (!rim || now > 2 || (pos.attackers_to(k) & pos.pieces(~us))) continue;
        auto route = knight_route(pos, us, k, SQ_NONE, 2);
        if (route.empty() || !legal_first(k, route[0])) continue;
        if (best.pt == NO_PIECE_TYPE || now < best.now) best = {KNIGHT, k, now, route};
    }
    for (Bitboard n = pos.pieces(us, BISHOP); n; ) {
        const Square b = pop_lsb(n);
        const int now = slider_safe_squares(pos, us, BISHOP, b, b);
        if (now > 2 || (pos.attackers_to(b) & pos.pieces(~us))) continue;
        // The bishop's destination comes from the engine: where it goes with quiet moves in the first twelve plies of
        // the line. Picking the square with the most mobility instead cost about a pawn in a test on grandmaster
        // games, so without a line there is no bishop route.
        Square dest = SQ_NONE;
        {
            Position p = pos;
            std::vector<StateInfo> st(line.size());
            Square at = b;
            for (size_t i = 0; i < line.size() && i < 12 && at != SQ_NONE; ++i) {
                const Move m = line[i];
                if (p.side_to_move() != us && m.to_sq() == at) at = SQ_NONE;   // taken
                else if (p.side_to_move() == us && m.from_sq() == at) {
                    if (p.is_capture(m)) break;
                    at = m.to_sq();
                    dest = at;
                }
                p.do_move(m, st[i]);
            }
            if (at == SQ_NONE) dest = SQ_NONE;
        }
        if (dest == SQ_NONE) continue;
        // Shut in by two of its own pawns in front of it on its diagonals, and not attacking anything. A bishop on
        // its first rank is undeveloped and one next to its own king guards the king; neither counts as the worst
        // piece.
        if (relative_rank(us, b) == RANK_1 || distance(b, pos.king_square(us)) <= 1) continue;
        const Bitboard reach = bishop_attacks_bb(b, pos.pieces());
        if (popcount(reach & forward_span(us, b) & pos.pieces(us, PAWN)) < 2 || (reach & pos.pieces(~us) & ~pos.pieces(~us, PAWN))) continue;
        // the engine's square must be reachable in two moves over safe squares and offer at least three more safe
        // squares
        const PieceBfs bfs = slider_bfs(pos, us, BISHOP, b, 2);
        const Square goal = bfs.depth[dest] >= 1 && slider_safe_squares(pos, us, BISHOP, b, dest) >= now + 3 ? dest : SQ_NONE;
        if (goal == SQ_NONE || !route_end_holds(pos, us, b, goal)) continue;
        auto route = bfs_path(bfs, b, goal);
        if (route.empty() || !legal_first(b, route[0])) continue;
        if (best.pt == NO_PIECE_TYPE || now < best.now) best = {BISHOP, b, now, route};
    }
    return best;
}

// A rook of side us on a file closed by its own pawn, and the shortest way (two moves at most) to an open file, or to
// a half-open one if no open file is in reach. Ties go to the shorter way, then to the more central file. Nothing is
// returned while castling is still possible (the rook will move with the king), while the rook is attacked, or when
// the first move is illegal. Of two such rooks the one with fewer safe squares is chosen.
PieceRoute worst_rook(const Position& pos, Color us) {
    PieceRoute best;
    if (pos.castling_rights() & (us == WHITE ? WHITE_CASTLING : BLACK_CASTLING)) return best;
    // Only in a quiet position where neither side can win material by a capture. On 90 grandmaster positions the
    // first move of the route cost a median of 55 cp at depth 11 without this rule and 26 cp with it.
    if (pos.in_check() || best_winning_capture(pos).is_ok()) return best;
    {
        Position q = pos;
        StateInfo st;
        q.do_null_move(st);
        if (best_winning_capture(q).is_ok()) return best;
    }
    // if one rook already has an open or half-open file, no rook is called the worst piece
    for (Bitboard n = pos.pieces(us, ROOK); n; ) {
        const File f = file_of(pop_lsb(n));
        if (open_file(pos, f) || half_open_for(pos, us, f)) return best;
    }
    int best_key = 1 << 30;
    for (Bitboard n = pos.pieces(us, ROOK); n; ) {
        const Square r = pop_lsb(n);
        if (pos.attackers_to(r) & pos.pieces(~us)) continue;
        // shut in: an own pawn at most two squares ahead on the file, and few safe squares overall
        Bitboard near = 0;
        for (int d = 1; d <= 2; ++d) {
            const int y = int(r) + d * pawn_push(us);
            if (y >= 0 && y < 64) near |= square_bb(Square(y));
        }
        if (!(near & pos.pieces(us, PAWN))) continue;
        const int now = slider_safe_squares(pos, us, ROOK, r, r);
        if (now > 5) continue;
        PieceBfs bfs = slider_bfs(pos, us, ROOK, r, 2);
        // before the endgame the rook stays on its first two ranks; a rook lift in front of the pawns is a different
        // plan
        if (opening_phase(pos) > 6)
            for (Square y : bfs.order)
                if (relative_rank(us, y) > RANK_2) bfs.depth[y] = -1;
        static const int central[] = {3, 3, 2, 1, 0, 0, 1, 2};   // d/e first, then c/f, b/g, a/h
        Square goal = SQ_NONE;
        int key = 1 << 30;
        bool open = false;
        for (Square y : bfs.order) {
            if (y == r || bfs.depth[y] < 0 || (bfs.parent[y] != r && bfs.depth[bfs.parent[y]] < 0)) continue;
            const File f = file_of(y);
            if (f == file_of(r)) continue;
            // A half-open file is worth going to only with a target on it, an enemy pawn that no other enemy pawn
            // defends (d6 in the Scheveningen).
            bool target = false;
            for (Bitboard x = pos.pieces(~us, PAWN) & file_bb(f); x; ) {
                const Square p = pop_lsb(x);
                // a pawn on its second rank never has a pawn defending it, so that is not a weakness yet
                if (relative_rank(~us, p) >= RANK_3 && !(pawn_attacks_bb(us, p) & pos.pieces(~us, PAWN))) target = true;
            }
            const bool o = open_file(pos, f), h = half_open_for(pos, us, f) && target;
            if (!o && !h) continue;
            const int k = (o ? 0 : 1000) + bfs.depth[y] * 100 + central[f] * 10 + (relative_rank(us, y) == RANK_1 ? 0 : 1);
            if (k < key && route_end_holds(pos, us, r, y)) { key = k; goal = y; open = o; }
        }
        if (goal == SQ_NONE) continue;
        auto route = bfs_path(bfs, r, goal);
        if (route.empty() || !first_move_ok(pos, us, r, route[0])) continue;
        const int k2 = key * 64 + now;
        if (k2 < best_key) { best_key = k2; best = {ROOK, r, now, route, file_of(goal), open}; }
    }
    return best;
}

// "which has only 2 safe squares" / "which has no safe square" for a knight or bishop, with its route
std::string say_worst_minor(const PieceRoute& w) {
    const std::string rt = w.pt == KNIGHT ? route_text(w.from, w.route) : piece_route_text(w.pt, w.from, w.route);
    const std::string n2 = std::to_string(w.now), s = sq(w.from);
    const bool kn = w.pt == KNIGHT, one = w.now == 1, none = w.now == 0;
    switch (g_l) {
        case TR: return (none ? std::string("hiç güvenli karesi olmayan ") : "yalnızca " + n2 + " güvenli karesi olan ") + sqc(w.from, LOC) + (kn ? "ki atı" : "ki fili") + " oyuna sokmak (" + rt + ")";
        case ES: return std::string("mejorar ") + (kn ? "el caballo" : "el alfil") + " de " + s + (none ? ", que no tiene ninguna casilla segura" : ", que solo tiene " + n2 + (one ? " casilla segura" : " casillas seguras")) + " (" + rt + ")";
        case DE: return std::string("den ") + (kn ? "Springer" : "Läufer") + " auf " + s + " verbessern, der " + (none ? std::string("kein sicheres Feld hat") : "nur " + n2 + (one ? " sicheres Feld hat" : " sichere Felder hat")) + " (" + rt + ")";
        case FR: return std::string("améliorer ") + (kn ? "le cavalier" : "le fou") + " en " + s + (none ? ", qui n'a aucune case sûre" : ", qui n'a que " + n2 + (one ? " case sûre" : " cases sûres")) + " (" + rt + ")";
        case RU: return std::string("улучшить ") + (kn ? "коня" : "слона") + " на " + s + (none ? ", у которого нет ни одного безопасного поля" : ", у которого всего " + n2 + (one ? " безопасное поле" : " безопасных поля")) + " (" + rt + ")";
        case PT: return std::string("melhorar ") + (kn ? "o cavalo" : "o bispo") + " de " + s + (none ? ", que não tem nenhuma casa segura" : ", que tem só " + n2 + (one ? " casa segura" : " casas seguras")) + " (" + rt + ")";
        case HI: return s + " के " + (kn ? "घोड़े" : "ऊँट") + " को बेहतर जगह देना, जिसके पास " + (none ? std::string("कोई सुरक्षित खाना नहीं है") : "सिर्फ़ " + n2 + (one ? " सुरक्षित खाना है" : " सुरक्षित खाने हैं")) + " (" + rt + ")";
        case ID: return std::string("memperbaiki ") + (kn ? "kuda" : "gajah") + " di " + s + (none ? std::string(", yang tidak punya petak aman") : ", yang hanya punya " + n2 + " petak aman") + " (" + rt + ")";
        case FIL: return std::string("pagandahin ang puwesto ng ") + (kn ? "kabayo" : "bishop") + " sa " + s + (none ? std::string(", na walang ligtas na square") : ", na " + n2 + " lang ang ligtas na square") + " (" + rt + ")";
        default: return std::string("improve the ") + (kn ? "knight" : "bishop") + " on " + s + (none ? ", which has no safe square" : ", which has only " + n2 + (one ? " safe square" : " safe squares")) + " (" + rt + ")";
    }
}

// "bring the rook on a1 to the open d-file (Ra1-d1)"
std::string say_worst_rook(const PieceRoute& w) {
    const std::string rt = piece_route_text(ROOK, w.from, w.route), s = sq(w.from), l(1, char('a' + w.file));
    const int f = int(w.file);
    switch (g_l) {
        case TR: return sqc(w.from, LOC) + "ki kaleyi " + (w.open ? "açık " : "yarı açık ") + file_word(f, DAT) + " getirmek (" + rt + ")";
        case ES: return "llevar la torre de " + s + " " + file_word(f, DAT) + (w.open ? " abierta" : " semiabierta") + " (" + rt + ")";
        case DE: return "den Turm von " + s + " auf die " + (w.open ? "offene " : "halboffene ") + l + "-Linie bringen (" + rt + ")";
        case FR: return "amener la tour en " + s + " sur " + file_word(f) + (w.open ? " ouverte" : " semi-ouverte") + " (" + rt + ")";
        case RU: return "перевести ладью с " + s + " на " + (w.open ? "открытую " : "полуоткрытую ") + file_word(f, ACC) + " (" + rt + ")";
        case PT: return "levar a torre de " + s + " " + file_word(f, DAT) + (w.open ? " aberta" : " semiaberta") + " (" + rt + ")";
        case HI: return s + " के हाथी को " + (w.open ? "खुली " : "आधी खुली ") + file_word(f) + " पर लाना (" + rt + ")";
        case ID: return "membawa benteng di " + s + " ke " + file_word(f) + (w.open ? " yang terbuka" : " yang setengah terbuka") + " (" + rt + ")";
        case FIL: return "dalhin ang rook sa " + s + " papunta sa " + (w.open ? "bukas na " : "half-open na ") + file_word(f) + " (" + rt + ")";
        default: return "bring the rook on " + s + " to the " + (w.open ? "open " : "half-open ") + file_word(f) + " (" + rt + ")";
    }
}

// ---------------------------------------------------------------- plans for each side

// Castling soon is a plan of its own in the opening, while the king is still on the e-file and may castle. The
// description then leaves out "X has not castled yet".
bool castle_plan(const Position& pos, Color us) {
    const bool can_castle = (pos.castling_rights() & (us == WHITE ? WHITE_CASTLING : BLACK_CASTLING)) != 0;
    return opening_phase(pos) >= 18 && pos.game_ply() < 30 && pos.game_ply() >= 10 && can_castle && file_of(pos.king_square(us)) == FILE_E;
}

// ---------------------------------------------------------------- does the engine play the plan? A plan is written
// only when the engine plays it. Each plan in side_plans comes with a test that tells whether a line carries it out
// (a piece reaches the square, the break is played, the king heads for the centre). The plan passes when the test
// holds in at least two of the three best lines of a short MultiPV search at depth PLAN_DEPTH, in at least one at
// PLAN_DEPTH - 2, so that it does not hang on a single depth, and, for the side to move, in two of the opponent's
// three best replies to the first move. Only the first PLAN_MAX_PLIES plies count, because a plan is a concrete
// operation of a few moves.
using PlanTest = std::function<bool(const Position& start, const std::vector<Move>& line)>;
constexpr int PLAN_DEPTH = 7;
constexpr int PLAN_MAX_PLIES = 10;
constexpr int PLAN_MIN_PLIES = 10;    // a line cut short by the hash is extended with the reply search
constexpr int PLAN_NODES = 60000;     // per search; with one thread the result is always the same
constexpr int PLAN_NEED = 2;           // lines out of three at PLAN_DEPTH, and replies out of three
// One line of three is enough at PLAN_DEPTH - 2, because depth-5 lines are noisy: in one test position all three
// depth-7 lines put a rook on the half-open d-file and none of the depth-5 lines does. The check still drops a plan
// that disappears completely two plies shallower.
constexpr int PLAN_NEED_SHALLOW = 1;

// The three best lines from p, each PLAN_MIN_PLIES..PLAN_MAX_PLIES plies long (fewer lines if there are fewer legal
// moves)
std::vector<std::vector<Move>> plan_lines(const Position& p, int depth) {
    thread_local std::unordered_map<Key, std::vector<std::vector<Move>>> memo;
    const Key k = p.key() ^ (Key(depth + 100) * 0x9E3779B97F4A7C15ULL) ^ Key(p.rule50_count());
    if (auto it = memo.find(k); it != memo.end()) return it->second;
    if (memo.size() >= 256) memo.clear();
    thread_local std::unique_ptr<Search::Engine> eng;
    if (!eng) { eng = std::make_unique<Search::Engine>(); eng->set_hash_mb(4); }
    eng->clear_hash();
    SearchLimits lim;
    lim.depth = depth;
    lim.nodes = PLAN_NODES;
    Search::SearchOptions o;
    o.threads = 1; o.hash_mb = 4; o.multi_pv = 3; o.independent_lines = true; o.use_book = false; o.use_syzygy = false; o.show_wdl = false;
    const Search::SearchResult r = eng->search(p, lim, o, true);
    std::vector<std::vector<Move>> raw = r.line_pvs;
    if (raw.empty() && r.pv.length > 0) raw.emplace_back(r.pv.moves, r.pv.moves + r.pv.length);
    std::vector<std::vector<Move>> out;
    for (const auto& l : raw) {
        std::vector<Move> line;
        Position q = p;
        std::deque<StateInfo> st;
        auto play = [&](Move m) {
            if (!m.is_ok() || !q.is_pseudo_legal(m) || !q.is_legal(m)) return false;
            line.push_back(m);
            st.emplace_back();
            q.do_move(m, st.back());
            return true;
        };
        for (Move m : l) if (int(line.size()) >= PLAN_MAX_PLIES || !play(m)) break;
        if (line.empty()) continue;
        while (int(line.size()) < PLAN_MIN_PLIES && play(gate_run(q, ROUTE_REPLY_DEPTH).best_move)) {}
        out.push_back(std::move(line));
    }
    return memo[k] = out;
}

// Plays `line` from `start` and calls on_move(position before the move, move) for every move, then at_end(last
// position). Stops at an illegal move. Returns true as soon as either callback does.
template <class OnMove, class AtEnd>
bool walk_line(const Position& start, const std::vector<Move>& line, OnMove&& on_move, AtEnd&& at_end) {
    Position q = start;
    std::deque<StateInfo> st;
    for (size_t i = 0; i < line.size() && int(i) < PLAN_MAX_PLIES; ++i) {
        const Move m = line[i];
        if (!m.is_ok() || !q.is_pseudo_legal(m) || !q.is_legal(m)) break;
        if (on_move(q, m)) return true;
        st.emplace_back();
        q.do_move(m, st.back());
    }
    return at_end(q);
}
auto no_end = [](const Position&) { return false; };

// "describe ... plangate 0" switches the check off for one answer, for tests and debugging
thread_local bool g_plan_gate = true;

bool capture_holds(const Position& p, Square s, const Position* passed) {
    if (!g_plan_gate || p.piece_on(s) == NO_PIECE) return true;
    const bool pawn = type_of(p.piece_on(s)) == PAWN;
    if (passed && passed->in_check()) return true;
    MoveList ml;
    MoveGen::generate_legal(p, ml, true);
    int best = -100000;
    std::vector<Move> line;   // the best capture on `s` and what the search expects after it
    for (Move x : ml) {
        if (x.to_sq() != s || p.see(x) <= 0) continue;
        Position a = p;
        StateInfo st;
        a.do_move(x, st);
        const bool end = no_legal_moves(a);
        const int v = end ? (a.in_check() ? 3000 : 0) : -gate_search(a, GATE_DEPTH);
        if (v <= best) continue;
        best = v;
        line = {x};
        if (end) continue;
        const Search::SearchResult r = gate_run(a, GATE_DEPTH);
        line.insert(line.end(), r.pv.moves, r.pv.moves + r.pv.length);
    }
    if (best == -100000) return true;
    if (best > 600) return true;   // winning anyway: the size of the gain means little there
    // The score alone also counts tempi. A threat to a piece has to leave more than a pawn on the board: after 10.Qa4,
    // 11.Nxc6 Qe8 12.Nxe7+ Qxe7 wins no piece.
    if (passed && !pawn && line.size() > 2) {
        const LineMaterial lm = line_material(p, line, p.side_to_move(), 6);
        if (!lm.mate && lm.delta < 150) return false;
    }
    return passed ? best + gate_search(*passed, GATE_DEPTH) >= (pawn ? 80 : 50) : best >= gate_search(p, GATE_DEPTH) - (pawn ? 60 : 150);
}

bool plan_holds(const Position& pos, Color us, const PlanTest& test) {
    if (!test || !g_plan_gate) return true;
    auto hits = [&](const std::vector<std::vector<Move>>& lines, const std::vector<Move>& pre) {
        int n = 0;
        for (const auto& l : lines) {
            std::vector<Move> full = pre;
            full.insert(full.end(), l.begin(), l.end());
            if (int(full.size()) > PLAN_MAX_PLIES) full.resize(PLAN_MAX_PLIES);
            if (test(pos, full)) ++n;
        }
        return n;
    };
    auto need = [](size_t n, int k) { return int(std::min<size_t>(size_t(k), n)); };
    const auto d = plan_lines(pos, PLAN_DEPTH);
    if (d.empty() || hits(d, {}) < need(d.size(), PLAN_NEED)) return false;
    const auto d2 = plan_lines(pos, PLAN_DEPTH - 2);
    if (d2.empty() || hits(d2, {}) < need(d2.size(), PLAN_NEED_SHALLOW)) return false;
    if (pos.side_to_move() == us) {
        // the opponent's three best replies to our first move
        const Move m1 = d[0][0];
        Position q = pos;
        StateInfo si;
        q.do_move(m1, si);
        const auto r = plan_lines(q, PLAN_DEPTH - 1);
        if (!r.empty() && hits(r, {m1}) < need(r.size(), PLAN_NEED)) return false;
    }
    return true;
}

// The tests for the plans. `us` is the side with the plan; only its moves can carry it out.
PlanTest plan_castles(Color us) {
    return [us](const Position& s, const std::vector<Move>& l) {
        return walk_line(s, l, [&](const Position& q, Move m) { return q.side_to_move() == us && m.type_of() == CASTLING; }, no_end);
    };
}
PlanTest plan_develops(Color us) {
    return [us](const Position& s, const std::vector<Move>& l) {
        const int before = undeveloped(s, us);
        return walk_line(s, l, [&](const Position& q, Move m) { return q.side_to_move() == us && m.type_of() == CASTLING; },
                         [&](const Position& e) { return undeveloped(e, us) < before; });
    };
}
// a piece of ours lands on `to`; `types` is a bitmask of 1 << PieceType
PlanTest plan_lands(Color us, Square to, int types) {
    return [=](const Position& s, const std::vector<Move>& l) {
        return walk_line(s, l, [&](const Position& q, Move m) {
            const Piece pc = q.piece_on(m.from_sq());
            return q.side_to_move() == us && m.to_sq() == to && pc != NO_PIECE && ((types >> type_of(pc)) & 1);
        }, no_end);
    };
}
// somebody captures on `target`, so the pawn there is gone, or `inner` holds
PlanTest plan_or_takes(Square target, PlanTest inner) {
    return [=](const Position& s, const std::vector<Move>& l) {
        if (walk_line(s, l, [&](const Position& q, Move m) { return m.to_sq() == target && q.piece_on(target) != NO_PIECE; }, no_end)) return true;
        return inner && inner(s, l);
    };
}
PlanTest plan_pawn_moves(Color us, Square from) {
    return [=](const Position& s, const std::vector<Move>& l) {
        return walk_line(s, l, [&](const Position& q, Move m) {
            return q.side_to_move() == us && m.from_sq() == from && type_of(q.piece_on(from)) == PAWN;
        }, no_end);
    };
}
// The break from -> to is played or prepared: our pawn from that file reaches `to`, a piece of ours in its way steps
// aside (the knight on f6 before ...f7-f5), or more of our pieces cover `to` than now
PlanTest plan_break(Color us, Square from, Square to) {
    return [=](const Position& s, const std::vector<Move>& l) {
        const Bitboard way = between_bb(from, to);
        auto cover = [&](const Position& q) { return popcount(q.attackers_to(to) & q.pieces(us)); };
        const int before = cover(s);
        return walk_line(s, l, [&](const Position& q, Move m) {
            if (q.side_to_move() == us) {
                const Piece pc = q.piece_on(m.from_sq());
                if (pc != NO_PIECE && type_of(pc) == PAWN && file_of(m.from_sq()) == file_of(from) && m.to_sq() == to) return true;
                if (pc != NO_PIECE && type_of(pc) != PAWN && (way & square_bb(m.from_sq()))) return true;
                return false;
            }
            return cover(q) > before;   // after our move, before the reply
        }, [&](const Position& e) { return cover(e) > before; });
    };
}
// In how many of the best lines, at PLAN_DEPTH and at PLAN_DEPTH - 2, does the pawn go to `to`? plan_break is content with
// one more piece behind the break square, and that alone happens by chance: only half of the breaks it let through came
// up in the lines of a much deeper search. With two lines that play the break it is three out of four.
// The line of the engine on the board, when there is one, is deeper and is enough on its own.
constexpr int BREAK_NEED = 2;
int break_played(const Position& pos, Color us, Square from, Square to, const std::vector<Move>& engine_line) {
    auto plays = [&](const std::vector<Move>& l) {
        return walk_line(pos, l, [&](const Position& q, Move m) {
            return q.side_to_move() == us && m.to_sq() == to && file_of(m.from_sq()) == file_of(from) && type_of(q.piece_on(m.from_sq())) == PAWN;
        }, no_end);
    };
    int n = plays(engine_line) ? BREAK_NEED : 0;
    for (int d : {PLAN_DEPTH, PLAN_DEPTH - 2}) for (const auto& l : plan_lines(pos, d)) n += plays(l);
    return n;
}
// our king gets closer to `target` (Chebyshev distance)
PlanTest plan_king_toward(Color us, Square target) {
    return [=](const Position& s, const std::vector<Move>& l) {
        return walk_line(s, l, [&](const Position& q, Move m) {
            if (q.side_to_move() != us || m.from_sq() != q.king_square(us) || m.type_of() == CASTLING) return false;
            auto dist = [&](Square a) { return std::max(std::abs(int(file_of(a)) - int(file_of(target))), std::abs(int(rank_of(a)) - int(rank_of(target)))); };
            return dist(m.to_sq()) < dist(m.from_sq());
        }, no_end);
    };
}
PlanTest plan_king_center(Color us) {
    return [=](const Position& s, const std::vector<Move>& l) {
        auto cd = [](Square k) { return std::max(std::abs(int(file_of(k)) * 2 - 7), std::abs(int(rank_of(k)) * 2 - 7)); };
        const int before = cd(s.king_square(us));
        return walk_line(s, l, [&](const Position& q, Move m) {
            return q.side_to_move() == us && m.from_sq() == q.king_square(us) && m.type_of() != CASTLING && cd(m.to_sq()) < before;
        }, no_end);
    };
}
// a piece of ours still holds the stop square at the end, or the pawn is gone
PlanTest plan_keeps(Color us, Square stop, Square pawn) {
    return [=](const Position& s, const std::vector<Move>& l) {
        return walk_line(s, l, [&](const Position& q, Move m) { return m.to_sq() == pawn && q.piece_on(pawn) != NO_PIECE; },
                         [&](const Position& e) { const Piece pc = e.piece_on(stop); return pc != NO_PIECE && color_of(pc) == us; });
    };
}
// at some point of the line our pieces attack more squares around the enemy king than now, or we give check
int king_zone_hits(const Position& p, Color us) {
    const Square k = p.king_square(~us);
    int n = 0;
    Bitboard seen = 0;
    for (Bitboard z = king_attacks_bb(k) | square_bb(k); z; ) {
        const Square x = pop_lsb(z);
        seen |= p.attackers_to(x) & p.pieces(us) & ~p.pieces(us, PAWN) & ~p.pieces(us, KING);
    }
    n = popcount(seen);
    return n;
}
PlanTest plan_king_attack(Color us) {
    return [=](const Position& s, const std::vector<Move>& l) {
        const int before = king_zone_hits(s, us);
        return walk_line(s, l, [&](const Position& q, Move) {
            return q.side_to_move() != us && (q.in_check() || king_zone_hits(q, us) > before);
        }, [&](const Position& e) { return e.side_to_move() != us && (e.in_check() || king_zone_hits(e, us) > before); });
    };
}
// at some point there is more pressure on one of the squares than now, or a pawn on one of them moves or is taken
PlanTest plan_pressure(Color us, std::vector<Square> targets) {
    return [=](const Position& s, const std::vector<Move>& l) {
        std::vector<int> before;
        for (Square t : targets) before.push_back(pressure_on(s, us, t));
        auto more = [&](const Position& q) {
            for (size_t i = 0; i < targets.size(); ++i) {
                const Piece pc = q.piece_on(targets[i]);
                if (pc == NO_PIECE || color_of(pc) == us) return true;   // the pawn moved or was taken
                if (pressure_on(q, us, targets[i]) > before[i]) return true;
            }
            return false;
        };
        return walk_line(s, l, [&](const Position& q, Move) { return q.side_to_move() != us && more(q); }, more);
    };
}
PlanTest plan_route(Color us, Square from, std::vector<Square> route) {
    return [=](const Position& s, const std::vector<Move>& l) { return line_backs_route(s, us, l, from, route); };
}
PlanTest plan_target(Color us, Square t) {
    return [=](const Position& s, const std::vector<Move>& l) {
        return line_hits_target(s, us, l, t) ||
               walk_line(s, l, [&](const Position& q, Move m) { return q.side_to_move() == us && m.to_sq() == t && q.piece_on(t) != NO_PIECE; }, no_end);
    };
}
// a rook or queen of ours goes to file f, or one that is there stays
PlanTest plan_file(Color us, File f) {
    return [=](const Position& s, const std::vector<Move>& l) {
        const bool already = (s.pieces(us, ROOK) | s.pieces(us, QUEEN)) & file_bb(f);
        return walk_line(s, l, [&](const Position& q, Move m) {
            const Piece pc = q.piece_on(m.from_sq());
            return q.side_to_move() == us && pc != NO_PIECE && (type_of(pc) == ROOK || type_of(pc) == QUEEN) && file_of(m.to_sq()) == f && file_of(m.from_sq()) != f;
        }, [&](const Position& e) { return already && ((e.pieces(us, ROOK) | e.pieces(us, QUEEN)) & file_bb(f)); });
    };
}

// Concrete ideas for side `us`, most important first: what to push, what to attack, where the pieces go. Every idea
// names squares, so the text is about this position and not about chess in general. `drawn` marks a known draw (exact
// K+P vs K result, wrong bishop, Philidor defence), where pushing the passed pawn is no plan.
//
// With `goals`, every plan whose goal the app can check on the board gets one, keyed by the text of the plan. A goal
// is one or more alternatives separated by '|', each about the side that makes the plan: "Pd4" a pawn on d4, "Nd5" a
// knight on d5 (piece letters P N B R Q K), "*e5" any piece but a pawn on e5, "Rd" a rook on the d-file, "xd5" a
// capture on d5. Plans without an end point (development, pressure, an attack on the king, keeping a blockade,
// bringing the king to the centre) have none.
std::string goal_sq(Square s) { return std::string(1, char('a' + file_of(s))) + char('1' + rank_of(s)); }
std::vector<std::string> side_plans(const Position& pos, Color us, bool drawn = false, const std::vector<Move>& line = {}, bool gate = false,
                                    std::map<std::string, std::string>* goals = nullptr) {
    std::vector<std::string> out;
    const Color them = ~us;
    const int phase = opening_phase(pos);
    const bool white = us == WHITE;
    auto mv = [&](Square a, Square b) { return std::string(white ? "" : "...") + sq(a) + "-" + sq(b); };
    // with `gate`, plans the engine does not play are skipped and the next idea can take the place
    auto add = [&](const std::string& x, const PlanTest& test = {}, const std::string& goal = {}) {
        if (out.size() >= 3 || std::find(out.begin(), out.end(), x) != out.end()) return false;
        if (gate && !plan_holds(pos, us, test)) return false;
        out.push_back(x);
        if (goals && !goal.empty()) (*goals)[x] = goal;
        return true;
    };
    static const char* goal_letter = " PNBRQK";

    // 1. development and king safety come first in the opening
    if (phase >= 18 && pos.game_ply() < 30) {
        if (undeveloped(pos, us) >= 2) add(L("finish developing the pieces", "gelişimini tamamlamak", "completar el desarrollo", "die Entwicklung abschließen", "terminer le développement", "завершить развитие", "completar o desenvolvimento", "मोहरों का विकास पूरा करना", "menyelesaikan pengembangan buah", "tapusin ang development ng mga piyesa"), plan_develops(us));
        if (castle_plan(pos, us)) add(L("castle soon", "bir an önce rok yapmak", "enrocar pronto", "bald rochieren", "roquer rapidement", "поскорее рокироваться", "rocar logo", "जल्दी किलेबंदी करना", "segera melakukan rokade", "mag-castle agad"), plan_castles(us), white ? "Kg1|Kc1" : "Kg8|Kc8");
    }
    // 2. a passed pawn: own one goes forward, the opponent's must be stopped
    {
        Bitboard pp = passed_pawns(pos, us);
        Square best = SQ_NONE;
        for (Bitboard b = pp; b; ) { Square x = pop_lsb(b); if (best == SQ_NONE || relative_rank(us, x) > relative_rank(us, best)) best = x; }
        if (best != SQ_NONE && !drawn && (relative_rank(us, best) >= RANK_5 || phase <= 10))
            add(X8("empujar el peón pasado de " + sq(best), "den Freibauern auf " + sq(best) + " vorschieben", "pousser le pion passé en " + sq(best), "продвигать проходную на " + sq(best), "avançar o peão passado de " + sq(best),
                        sq(best) + " के पास्ड प्यादे को आगे बढ़ाना",
                        "memajukan bidak bebas di " + sq(best),
                        "isulong ang passed pawn sa " + sq(best)) g_tr ? sqc(best, LOC) + "ki geçer piyonu sürmek" : "push the passed pawn on " + sq(best), plan_pawn_moves(us, best), "P" + goal_sq(Square(best + pawn_push(us))));
        Bitboard op = passed_pawns(pos, them);
        Square worst = SQ_NONE;
        for (Bitboard b = op; b; ) { Square x = pop_lsb(b); if (worst == SQ_NONE || relative_rank(them, x) > relative_rank(them, worst)) worst = x; }
        if (worst != SQ_NONE && relative_rank(them, worst) >= RANK_5) {
            const Square stop = Square(worst + pawn_push(them));
            if (no_pieces(pos, us)) {
                // only the king can stop it; when it is too far away there is nothing to plan, and the description
                // says so
                if (king_catches(pos, worst)) add(X8("detener con el rey el peón pasado de " + sq(worst), "den Freibauern auf " + sq(worst) + " mit dem König aufhalten", "arrêter avec le roi le pion passé en " + sq(worst), "остановить королём проходную на " + sq(worst), "parar com o rei o peão passado de " + sq(worst),
                        sq(worst) + " के पास्ड प्यादे को राजा से रोकना",
                        "menghentikan bidak bebas di " + sq(worst) + " dengan raja",
                        "pigilan ng hari ang passed pawn sa " + sq(worst)) g_tr ? sqc(worst, LOC) + "ki geçer piyonu şahla durdurmak" : "stop the passed pawn on " + sq(worst) + " with the king", plan_or_takes(worst, plan_king_toward(us, make_square(file_of(worst), relative_rank(them, RANK_8)))), (pos.king_square(us) == stop ? std::string() : "K" + goal_sq(stop) + "|") + "x" + goal_sq(worst));
            } else if (pos.piece_on(stop) == NO_PIECE)
                add(X8("bloquear el peón pasado de " + sq(worst) + " con una pieza en " + sq(stop), "den Freibauern auf " + sq(worst) + " mit einer Figur auf " + sq(stop) + " blockieren", "bloquer le pion passé en " + sq(worst) + " avec une pièce en " + sq(stop), "блокировать проходную на " + sq(worst) + " фигурой на " + sq(stop), "bloquear o peão passado de " + sq(worst) + " com uma peça em " + sq(stop),
                        sq(stop) + " पर मोहरा रखकर " + sq(worst) + " के पास्ड प्यादे को रोकना",
                        "memblokade bidak bebas di " + sq(worst) + " dengan buah di " + sq(stop),
                        "harangan ang passed pawn sa " + sq(worst) + " gamit ang piyesa sa " + sq(stop)) g_tr ? sqc(stop, DAT) + " bir taş koyup " + sqc(worst, LOC) + "ki geçer piyonu durdurmak"
                         : "blockade the passed pawn on " + sq(worst) + " with a piece on " + sq(stop), plan_or_takes(worst, plan_lands(us, stop, (1 << KNIGHT) | (1 << BISHOP) | (1 << ROOK) | (1 << QUEEN) | (1 << KING))), "*" + goal_sq(stop) + "|x" + goal_sq(worst));
            else
                add(X8("mantener bloqueado el peón pasado de " + sq(worst), "den Freibauern auf " + sq(worst) + " blockiert halten", "maintenir le blocage du pion passé en " + sq(worst), "держать блокаду проходной на " + sq(worst), "manter bloqueado o peão passado de " + sq(worst),
                        sq(worst) + " के पास्ड प्यादे को रोके रखना",
                        "menjaga blokade atas bidak bebas di " + sq(worst),
                        "panatilihing nakaharang ang passed pawn sa " + sq(worst)) g_tr ? sqc(worst, LOC) + "ki geçer piyonu abluka altında tutmak" : "keep the passed pawn on " + sq(worst) + " blockaded", plan_keeps(us, stop, worst));
        }
    }
    // 2b. a decisive material lead against a bare king: the plan is the mate
    if (bare_king(pos, them) && (pos.pieces(us, QUEEN) || pos.pieces(us, ROOK)))
        add(X8(std::string("llevar al rey ") + colour(them) + " al borde del tablero con ayuda del rey " + colour(us) + " y darle mate", std::string("den ") + (them == WHITE ? "weißen" : "schwarzen") + " König mit Hilfe des " + (us == WHITE ? "weißen" : "schwarzen") + " Königs an den Rand treiben und mattsetzen", std::string("repousser le roi ") + colour(them) + " au bord de l'échiquier avec l'aide du roi " + colour(us) + " et le mater", "оттеснить " + ru_king(them, ACC) + " на край доски с помощью " + (us == WHITE ? "белого" : "чёрного") + " короля и поставить мат", std::string("levar o rei ") + colour(them) + " para a borda do tabuleiro com a ajuda do rei " + colour(us) + " e dar mate",
                        std::string(hc(us, 1)) + " राजा की मदद से " + hc(them, 1) + " राजा को बोर्ड के किनारे धकेलकर मात देना",
                        std::string("menggiring raja ") + colour(them) + " ke tepi papan dengan bantuan raja " + colour(us) + ", lalu memberi mat",
                        std::string("itaboy ang ") + fk(them) + "hari sa gilid ng board sa tulong ng " + fk(us) + "hari, saka i-mate") g_tr ? std::string(colour(us)) + " şahın yardımıyla " + colour(them) + " şahı tahtanın kenarına sürüp mat etmek"
                 : std::string("drive the ") + colour(them) + " king to the edge of the board with the help of the " + colour(us) + " king, and mate it");
    // 3. attack a weak king when the queen is still on the board
    if (phase >= 12 && pos.pieces(us, QUEEN)) {
        const Square ek = pos.king_square(them);
        const bool them_can_castle = (pos.castling_rights() & (them == WHITE ? WHITE_CASTLING : BLACK_CASTLING)) != 0;
        if (!them_can_castle && popcount(shield(pos, them)) <= 1 && relative_rank(them, ek) <= RANK_2)
            add(X8("atacar al rey expuesto en " + sq(ek), "den ungeschützten König auf " + sq(ek) + " angreifen", "attaquer le roi exposé en " + sq(ek), "атаковать незащищённого короля на " + sq(ek), "atacar o rei exposto em " + sq(ek),
                        sq(ek) + " के असुरक्षित राजा पर हमला करना",
                        "menyerang raja yang terbuka di " + sq(ek),
                        "atakihin ang lantad na hari sa " + sq(ek)) g_tr ? sqc(ek, LOC) + "ki korumasız şaha saldırmak" : "attack the exposed king on " + sq(ek), plan_king_attack(us));
    }
    // 4. pawn breaks: a pawn step that hits an enemy pawn, central and c/f files first. A pawn on its second rank may
    //    use its double step; ...f7-f5 against e4 is the typical break in many closed centres. Of several breaks the one
    //    that the search plays most often is named.
    if (phase >= 8 && out.size() < 3) {
        static const int order[] = {3, 4, 2, 5, 1, 6, 0, 7};
        Square best_from = SQ_NONE, best_to = SQ_NONE;
        int most = 0;
        auto break_to = [&](Square from, Square to) {
            if (to < SQ_A1 || to > SQ_H8 || pos.piece_on(to) != NO_PIECE) return false;
            if (!(pawn_attacks_bb(us, to) & pos.pieces(them, PAWN))) return false;
            // no break into a square that two enemy pawns control and no pawn of ours supports
            if (popcount(pawn_attacks_bb(us, to) & pos.pieces(them, PAWN)) >= 2 && !(pawn_attacks_bb(them, to) & pos.pieces(us, PAWN))) return false;
            // The pawn must be able to stay on the break square: with the opponent to move, at most half a pawn may
            // be lost there (material search first, then a short engine search if that finds a loss).
            if (!route_end_holds(pos, us, from, to)) return false;
            int n = 1;
            if (gate && g_plan_gate && (!plan_holds(pos, us, plan_break(us, from, to)) || (n = break_played(pos, us, from, to, line)) < BREAK_NEED)) return false;
            if (n > most) { most = n; best_from = from; best_to = to; }
            return true;
        };
        for (int f : order) {
            bool found = false;
            for (Bitboard b = pos.pieces(us, PAWN) & file_bb(File(f)); b && !found; ) {
                const Square from = pop_lsb(b);
                const Square one = Square(from + pawn_push(us));
                found = break_to(from, one);
                // The double step. An own piece in between is fine, because "prepare" then means moving it first,
                // like the knight on f6 before ...f7-f5. A pawn in between is not.
                const Piece mid = pos.piece_on(one);
                // early in the game a double step is development and not a break
                if (!found && pos.game_ply() >= 14 && relative_rank(us, from) == RANK_2 && (mid == NO_PIECE || (color_of(mid) == us && type_of(mid) != PAWN)))
                    found = break_to(from, Square(from + 2 * pawn_push(us)));
            }
        }
        if (most) add(X8("preparar la ruptura " + mv(best_from, best_to), "den Hebel " + mv(best_from, best_to) + " vorbereiten", "préparer la poussée " + mv(best_from, best_to), "подготовить подрыв " + mv(best_from, best_to), "preparar a ruptura " + mv(best_from, best_to),
                        mv(best_from, best_to) + " ब्रेक की तैयारी करना",
                        "menyiapkan dobrakan " + mv(best_from, best_to),
                        "ihanda ang break na " + mv(best_from, best_to)) g_tr ? mv(best_from, best_to) + " kırılmasını hazırlamak" : "prepare the " + mv(best_from, best_to) + " break", {}, "P" + goal_sq(best_to));
    }
    // 4b. the opponent's hanging pawns: under pressure one of them has to advance, and then the other is weak
    if (phase >= 10) {
        const Bitboard c = pos.pieces(them, PAWN) & FileCBB, d = pos.pieces(them, PAWN) & FileDBB;
        if (c && d && !(pos.pieces(them, PAWN) & (FileBBB | FileEBB)) && !(pos.pieces(us, PAWN) & (FileCBB | FileDBB)))
            add(X8("presionar los peones colgantes de " + sq(lsb(c)) + " y " + sq(lsb(d)), "Druck auf die hängenden Bauern auf " + sq(lsb(c)) + " und " + sq(lsb(d)) + " machen", "faire pression sur les pions pendants en " + sq(lsb(c)) + " et " + sq(lsb(d)), "давить на висячие пешки " + sq(lsb(c)) + " и " + sq(lsb(d)), "pressionar os peões pendentes de " + sq(lsb(c)) + " e " + sq(lsb(d)),
                        sq(lsb(c)) + " और " + sq(lsb(d)) + " के लटकते प्यादों पर दबाव डालना",
                        "menekan bidak gantung di " + sq(lsb(c)) + " dan " + sq(lsb(d)),
                        "diinan ang mga hanging pawn sa " + sq(lsb(c)) + " at " + sq(lsb(d))) g_tr ? sq(lsb(c)) + " ve " + sqc(lsb(d), LOC) + "ki asılı piyonlara baskı yapmak" : "put pressure on the hanging pawns on " + sq(lsb(c)) + " and " + sq(lsb(d)), plan_pressure(us, {lsb(c), lsb(d)}));
    }
    // 5. targets: isolated enemy pawns that are not passed
    {
        Bitboard iso = isolated_pawns(pos, them) & ~passed_pawns(pos, them);
        // an isolated rook's pawn is rarely the target while many pieces are on the board
        if (phase >= 10) iso &= ~(FileABB | FileHBB);
        if (iso && phase >= 6) {
            Square t = lsb(iso);
            for (Bitboard b = iso; b; ) { Square x = pop_lsb(b); if (std::abs(int(file_of(x)) - 3) < std::abs(int(file_of(t)) - 3)) t = x; }
            // A pawn is a target when at least two of our pieces attack it now or after one safe move, or when the
            // engine's line takes it or brings two attackers against it. Requiring more attackers than defenders does
            // not work: against an isolated queen's pawn the defender can always match the attackers within one move,
            // yet the pawn is the textbook target.
            if (pressure_on(pos, us, t) >= 2 || line_hits_target(pos, us, line, t)) add(X8("cargar sobre el peón aislado de " + sq(t), "den isolierten Bauern auf " + sq(t) + " belagern", "s'acharner sur le pion isolé en " + sq(t), "нацелиться на изолированную пешку " + sq(t), "pressionar o peão isolado de " + sq(t),
                        sq(t) + " के अकेले प्यादे पर दबाव बढ़ाना",
                        "mengeroyok bidak terisolasi di " + sq(t),
                        "pagtulungan ang isolated pawn sa " + sq(t)) g_tr ? sqc(t, LOC) + "ki izole piyona yüklenmek" : "pile up on the isolated pawn on " + sq(t), plan_target(us, t), "x" + goal_sq(t));
        }
    }
    // 6. files for the rooks: a rook stuck behind its own pawn goes to an open or half-open file, with its route;
    //    otherwise the half-open file toward enemy pawns is named
    const bool settled = undeveloped(pos, us) < 2;   // development comes before improving the worst piece
    const PieceRoute rook = settled && phase >= 4 ? worst_rook(pos, us) : PieceRoute{};
    if (rook.pt == ROOK && route_backed(pos, us, line, rook.from, rook.route)) add(say_worst_rook(rook), plan_file(us, rook.file), std::string("R") + char('a' + rook.file));
    else if (pos.pieces(us, ROOK) && phase >= 8) {
        static const int order[] = {3, 4, 2, 5, 1, 6, 0, 7};
        for (int f : order)
            // with a rook already there the plan has no end point
            if (half_open_for(pos, us, File(f))) { add(X8("usar " + file_word(f) + " semiabierta para las torres", std::string("die halboffene ") + char('a' + f) + "-Linie für die Türme nutzen", "utiliser " + file_word(f) + " semi-ouverte pour les tours", "использовать полуоткрытую " + file_word(f, ACC) + " для ладей", "usar " + file_word(f) + " semiaberta para as torres",
                        "आधी खुली " + file_word(f) + " का हाथियों के लिए इस्तेमाल करना",
                        "memakai " + file_word(f) + " yang setengah terbuka untuk benteng",
                        "gamitin ang half-open na " + file_word(f) + " para sa mga rook") g_tr ? "kaleler için yarı açık " + file_word(f, ACC) + " kullanmak" : "use the half-open " + file_word(f) + " for the rooks", plan_file(us, File(f)), (pos.pieces(us, ROOK) & file_bb(File(f))) ? std::string() : std::string("R") + char('a' + f)); break; }
    }
    // 7. a knight outpost: a square in the enemy half that an own pawn supports and no enemy pawn can ever attack,
    //    with the shortest safe route of a knight to it (three moves at most)
    if (pos.pieces(us, KNIGHT)) {
        for (int f = 2; f <= 5; ++f) {
            bool done = false;
            for (Rank r : {RANK_5, RANK_6}) {
                const Square s2 = make_square(File(f), relative_rank(us, r));
                if (pos.piece_on(s2) != NO_PIECE && color_of(pos.piece_on(s2)) == us) continue;
                const bool support = (pawn_attacks_bb(them, s2) & pos.pieces(us, PAWN)) != 0;
                const bool safe = !(adjacent_files(File(f)) & forward_span(us, s2) & pos.pieces(them, PAWN));
                std::vector<Square> route;
                Square from = SQ_NONE;
                if (support && safe && pos.piece_on(s2) == NO_PIECE)
                    for (Bitboard n = pos.pieces(us, KNIGHT); n; ) {
                        const Square k = pop_lsb(n);
                        auto rt = knight_route(pos, us, k, s2, 3);
                        if (!rt.empty() && (route.empty() || rt.size() < route.size()) && !route_backed(pos, us, line, k, rt)) rt.clear();
                        if (!rt.empty() && (route.empty() || rt.size() < route.size())) { route = rt; from = k; }
                    }
                if (support && safe && !route.empty()) {
                    const std::string rt = route_text(from, route);
                    if (!add(X8("llevar un caballo al puesto avanzado de " + sq(s2) + " (" + rt + ")", "einen Springer auf den Vorposten " + sq(s2) + " bringen (" + rt + ")", "amener un cavalier à l'avant-poste " + sq(s2) + " (" + rt + ")", "поставить коня на форпост " + sq(s2) + " (" + rt + ")", "levar um cavalo ao posto avançado de " + sq(s2) + " (" + rt + ")",
                        "घोड़े को " + sq(s2) + " के आउटपोस्ट पर लाना (" + rt + ")",
                        "membawa kuda ke pos depan di " + sq(s2) + " (" + rt + ")",
                        "dalhin ang kabayo sa outpost sa " + sq(s2) + " (" + rt + ")") g_tr ? "bir atı " + sqc(s2, LOC) + "ki ileri karakola getirmek (" + rt + ")" : "bring a knight to the outpost on " + sq(s2) + " (" + rt + ")", plan_route(us, from, route), "N" + goal_sq(s2))) continue;
                    done = true;
                    break;
                }
                // without a safe route within three moves the outpost is out of reach and not a plan
            }
            if (done) break;
        }
    }
    // 7b. the worst minor piece, a knight on the rim or a bishop with at most two safe squares, and its way out
    if (settled && phase >= 6) {
        const PieceRoute w = worst_minor(pos, us, line);
        if (w.pt != NO_PIECE_TYPE && route_backed(pos, us, line, w.from, w.route)) add(say_worst_minor(w), plan_route(us, w.from, w.route), goal_letter[w.pt] + goal_sq(w.route.back()));
    }
    // 8. endgame: bring the king into the game
    if (phase <= 6 && !bare_king(pos, them)) {   // against a bare king the mating plan above already uses the king
        const Square k = pos.king_square(us);
        const int center_dist = std::max(std::abs(int(file_of(k)) * 2 - 7), std::abs(int(rank_of(k)) * 2 - 7)) / 2;
        // a king next to its own passed pawn is where it belongs
        bool escort = false;
        for (Bitboard b = passed_pawns(pos, us); b; ) if (Bitboards::distance(k, pop_lsb(b)) <= 2) escort = true;
        if (center_dist >= 2 && !escort) add(L("bring the king toward the center", "şahı merkeze getirmek", "acercar el rey al centro", "den König zum Zentrum führen", "rapprocher le roi du centre", "привести короля в центр", "levar o rei para o centro", "राजा को केंद्र की ओर लाना", "membawa raja ke pusat", "dalhin ang hari sa gitna"), plan_king_center(us));
    }
    return out;
}

// ---------------------------------------------------------------- what a move does

// What a clause is about, so that later steps can choose clauses without parsing translated text
enum Kind { K_MATE, K_RECAPTURE, K_WIN, K_TAKE, K_PROMO, K_CASTLE, K_FORK, K_CHECK, K_DISC_CHECK, K_ATTACK,
            K_DISC_ATTACK, K_PIN, K_MATE_THREAT, K_THREAT, K_REMOVE_DEF, K_SKEWER, K_PARRY, K_PILE_PINNED,
            K_RESCUE, K_PROTECT, K_PRESSURE, K_QUIET };

struct Effects {
    std::vector<std::string> good;    // clauses about what the move achieves
    std::vector<Kind> good_kind;      // the kind of each good clause
    std::vector<Square> good_sq;      // the square each good clause is about (SQ_NONE if none)
    std::vector<std::string> bad;     // clauses about what it gives away
    std::vector<Square> bad_sq;       // the square each bad clause is about (SQ_NONE if none)
    std::string level;                // the words ", and material is level again" at the end of a recapture clause
    bool mate = false;
    bool capture = false;
    int  see = 0;
    // the phrase calls made for the first good clause are (lead_from, lead_to] in Phrases::calls
    const Phrases* ph = nullptr;
    int mark = 0, lead_from = 0, lead_to = 0;
    void add(Kind k, Square s, std::string text) {
        if (good.empty() && ph) { lead_from = mark; lead_to = ph->calls; }
        if (ph) mark = ph->calls;
        good.push_back(std::move(text)); good_kind.push_back(k); good_sq.push_back(s);
    }
    void add_bad(Square s, std::string text) { if (ph) mark = ph->calls; bad.push_back(std::move(text)); bad_sq.push_back(s); }
};

// Effects of move m, played by the side to move in `pos`. `after` is the position after it.
Effects raw_effects(const Position& pos, Move m, const Position& after, Phrases& ph, Square recapture_sq) {
    Effects e;
    e.ph = &ph;
    e.mark = ph.calls;
    Color us = pos.side_to_move(), them = ~us;
    Square from = m.from_sq(), to = m.to_sq();
    PieceType pt = type_of(pos.piece_on(from));
    Square land = (m.type_of() == CASTLING) ? castling_king_to(from, to) : to;
    PieceType now = m.type_of() == PROMOTION ? m.promotion_type() : pt;

    if (after.in_check() && no_legal_moves(after)) { e.mate = true; e.add(K_MATE, land, L("delivers checkmate", "mat eder", "da jaque mate", "setzt matt", "fait échec et mat", "ставит мат", "dá xeque-mate", "शह-मात देता है", "memberi skakmat", "nagbibigay ng checkmate")); return e; }

    if (pos.is_capture(m)) {
        e.capture = true;
        e.see = pos.see(m);
        PieceType victim = m.type_of() == EN_PASSANT ? PAWN : type_of(pos.piece_on(to));
        const Square vs = m.type_of() == EN_PASSANT ? Square(to - pawn_push(us)) : to;
        // "knight on e5" / "e5'teki atı"
        const std::string what = X8(art(victim) + " de " + sq(vs), art(victim, ACC) + " auf " + sq(vs), art(victim) + " en " + sq(vs), art(victim, ACC) + " на " + sq(vs), art(victim) + " de " + sq(vs),
                        sq(vs) + " का " + piece_name(victim),
                        std::string(piece_name(victim)) + " di " + sq(vs),
                        std::string(piece_name(victim)) + " sa " + sq(vs)) g_tr ? sqc(vs, LOC) + "ki " + pn(victim, ACC) : std::string(piece_name(victim)) + " on " + sq(vs);
        // A knight for a guarded bishop is a trade. The guards are counted after the capture, because a rook behind the
        // capturing piece guards the square too.
        bool free_piece = !(after.attackers_to(to) & after.pieces(them)) || VAL[victim] > VAL[pt] + 50;
        if (to == recapture_sq) {
            // Name the recaptured piece, and say so when the trade leaves material level: "recaptures the bishop on
            // c5, and material is level again".
            const int bal = material(after, us) - material(after, them);
            const bool level = std::abs(bal) < 50;
            const int v = ph.vary({"0", "1", "2"})[0] - '0';
            if (level) e.level = L(", and material is level again", ", materyal yeniden eşit", ", y el material vuelve a estar igualado", ", das Material ist wieder ausgeglichen", ", et le matériel est de nouveau égal",
                                   ", материал снова равный", ", e o material volta a ficar igual", ", और मटीरियल फिर बराबर हो जाता है", ", dan materi kembali seimbang", ", at pantay na ulit ang materyal");
            e.add(K_RECAPTURE, to, X8((v == 2 ? "responde tomando " : v ? "recupera " : "recaptura ") + what + (level ? ", y el material vuelve a estar igualado" : ""),
                                      (v == 2 ? "nimmt im Gegenzug " + what : v ? "holt sich " + what + " zurück" : "schlägt " + what + " zurück") + (level ? ", das Material ist wieder ausgeglichen" : ""),
                                      (v == 2 ? "répond en prenant " : v ? "récupère " : "reprend ") + what + (level ? ", et le matériel est de nouveau égal" : ""),
                                      (v == 2 ? "в ответ берёт " : v ? "отыгрывает " : "забирает обратно ") + what + (level ? ", материал снова равный" : ""),
                                      (v == 2 ? "responde tomando " : v ? "recupera " : "retoma ") + what + (level ? ", e o material volta a ficar igual" : ""),
                        what + (v == 2 ? " लेकर जवाब देता है" : v ? " वापस लेता है" : " वापस मार लेता है") + (level ? ", और मटीरियल फिर बराबर हो जाता है" : ""),
                        (v == 2 ? "membalas dengan memukul " : v ? "mengambil kembali " : "memukul balik ") + what + (level ? ", dan materi kembali seimbang" : ""),
                        (v == 2 ? "sumasagot ng kain sa " : v ? "bumabawi ng kain sa " : "kumakain pabalik sa ") + what + (level ? ", at pantay na ulit ang materyal" : ""))
                                   g_tr ? (v == 2 ? "karşılık olarak " + what + " alır" : what + (v ? " alarak karşılık verir" : " geri alır")) + (level ? ", materyal yeniden eşit" : "")
                                        : (v == 2 ? "replies by taking the " : v ? "takes back the " : "recaptures the ") + what + (level ? ", and material is level again" : ""));
        }
        else if (free_piece && victim != PAWN)
            e.add(K_WIN, vs, X8(std::string(ph.pick({"gana ", "se lleva ", "captura gratis "})) + what, std::string(ph.pick({"gewinnt ", "erobert ", "schnappt sich "})) + what, std::string(ph.pick({"gagne ", "ramasse ", "empoche "})) + what, std::string(ph.pick({"выигрывает ", "забирает ", "берёт даром "})) + what, std::string(ph.pick({"ganha ", "leva ", "captura de graça "})) + what,
                        what + ph.pick({" जीतता है", " उठा लेता है", " बटोर लेता है"}),
                        std::string(ph.pick({"memenangkan ", "memungut ", "mengantongi "})) + what,
                        std::string(ph.pick({"nananalo ng ", "pumupulot ng ", "nag-uuwi ng "})) + what) g_tr ? what + ph.pick({" kazanır", " bedavaya alır", " kazanır"}) : std::string(ph.pick({"wins the ", "picks up the ", "collects the "})) + what);
        else if (free_piece)
            e.add(K_WIN, vs, X8(std::string(ph.pick({"gana ", "se lleva "})) + what, std::string(ph.pick({"gewinnt ", "schnappt sich "})) + what, std::string(ph.pick({"gagne ", "ramasse "})) + what, std::string(ph.pick({"выигрывает ", "забирает "})) + what, std::string(ph.pick({"ganha ", "leva "})) + what,
                        what + ph.pick({" जीतता है", " झपट लेता है"}),
                        std::string(ph.pick({"memenangkan ", "menyambar "})) + what,
                        std::string(ph.pick({"nananalo ng ", "dumadagit ng "})) + what) g_tr ? what + ph.pick({" kazanır", " bedavaya alır"}) : std::string(ph.pick({"wins the ", "grabs the "})) + what);
        else {
            const bool v = ph.vary({"0", "1"})[0] == '1';
            e.add(K_TAKE, vs, X8((v ? "toma " : "captura ") + what, (v ? "nimmt " : "schlägt ") + what, (v ? "capture " : "prend ") + what, (v ? "забирает " : "берёт ") + what, (v ? "toma " : "captura ") + what,
                        what + (v ? " मार लेता है" : " लेता है"),
                        (v ? "mengambil " : "memukul ") + what,
                        (v ? "kumukuha ng " : "kumakain ng ") + what) g_tr ? what + (v ? " ele geçirir" : " alır") : (v ? "captures the " : "takes the ") + what);
        }
    }

    if (m.type_of() == PROMOTION)
        e.add(K_PROMO, land, X8(std::string("corona ") + piece_name(m.promotion_type()), std::string("wandelt sich in ") + (fem(m.promotion_type()) ? "eine " : "einen ") + piece_name(m.promotion_type()) + " um", std::string("promeut en ") + piece_name(m.promotion_type()), std::string("превращается в ") + ru_noun(m.promotion_type(), 1), std::string("promove a ") + piece_name(m.promotion_type()),
                        std::string("प्रमोशन से ") + piece_name(m.promotion_type()) + " बनाता है",
                        std::string("promosi menjadi ") + piece_name(m.promotion_type()),
                        std::string("nagpo-promote bilang ") + piece_name(m.promotion_type())) g_tr ? pn(m.promotion_type(), DAT) + " terfi eder" : std::string("promotes to a ") + piece_name(m.promotion_type()));

    if (m.type_of() == CASTLING) {
        // the second text says that the rooks are connected, so nothing may stand between them
        const Bitboard rooks = after.pieces(us, ROOK) & (us == WHITE ? 0xFFULL : 0xFFULL << 56);
        const bool joined = popcount(rooks) == 2 && !(between_bb(lsb(rooks), msb(rooks)) & after.pieces());
        auto say = [&](const char* safe, const char* connects, const char* leaves) {
            return joined ? ph.pick({safe, connects, leaves}) : ph.pick({safe, leaves});
        };
        e.add(K_CASTLE, land, X8(say("enroca y pone al rey a salvo", "enroca y conecta las torres", "enroca y saca al rey del centro"), say("rochiert und bringt den König in Sicherheit", "rochiert und verbindet die Türme", "bringt den König mit der Rochade aus dem Zentrum"), say("roque et met le roi à l'abri", "roque et relie les tours", "roque et sort le roi du centre"), say("рокируется и уводит короля в безопасное место", "рокируется и связывает ладьи", "рокировкой уводит короля из центра"), say("roca e põe o rei em segurança", "roca e conecta as torres", "roca e tira o rei do centro"),
                        say("किलेबंदी करके राजा को सुरक्षित करता है", "किलेबंदी करता है और हाथियों को जोड़ता है", "किलेबंदी से राजा को केंद्र से हटाता है"),
                        say("rokade dan mengamankan raja", "rokade sambil menghubungkan kedua benteng", "mengeluarkan raja dari pusat dengan rokade"),
                        say("nagka-castle at naglalagay sa hari sa ligtas na lugar", "nagka-castle at nagdudugtong sa mga rook", "naglalabas ng hari mula sa gitna sa pamamagitan ng castling")) g_tr ? say("rok yapıp şahı güvenceye alır", "rok yapar ve kaleleri birleştirir", "rok yaparak şahı merkezden çıkarır")
                                   : say("castles and brings the king to safety", "castles, connecting the rooks", "castles and gets the king out of the center"));
    }

    // forks and new targets of the moved piece
    std::vector<Square> tg = real_targets(after, land);
    std::vector<Square> tg_before;
    if (pos.piece_on(from) != NO_PIECE && m.type_of() != CASTLING) {
        Bitboard prev = attacks_of(pos, from, pos.pieces()) & pos.pieces(them);
        while (prev) tg_before.push_back(pop_lsb(prev));
    }
    bool check = after.in_check();
    // no fork when the forking piece is simply taken: 10.Nxg6 fxg6 is a trade, although g6 attacks f8 and h8
    if (tg.size() >= 2) {
        MoveList rl;
        MoveGen::generate_legal(after, rl, true);
        for (Move x : rl) if (x.to_sq() == land && after.see(x) >= -20) { tg.clear(); break; }
    }
    if (tg.size() >= 2 && now != KING) {
        bool king = false;
        std::vector<Square> sqs;
        for (Square x : tg) { if (type_of(after.piece_on(x)) == KING) king = true; else sqs.push_back(x); }
        auto names = [&](Case k) {
            std::vector<std::string> v;
            for (Square x : sqs) v.push_back(piece_on_sq_bare(after, x, k));
            return join_list(v);
        };
        const Square obj = sqs.empty() ? SQ_NONE : sqs[0];
        if (g_l != EN && g_l != TR) {
            const int i = int(ph.pick({"0", "1", "2"})[0] - '0');
            std::string t;
            if (king) switch (g_l) {
                case ES: t = i == 0 ? "da jaque y ataca además " + names(DAT) : i == 1 ? "da jaque y a la vez ataca " + names(DAT) : "hace una horquilla al rey y " + names(DAT); break;
                case DE: t = i == 0 ? "gibt Schach und greift " + names(ACC) + " an" : i == 1 ? "gibt Schach und trifft zugleich " + names(ACC) : "gabelt den König und " + names(ACC); break;
                case FR: t = i == 0 ? "fait échec et attaque " + names(NOM) : i == 1 ? "donne échec tout en attaquant " + names(NOM) : "fourchette le roi et " + names(NOM); break;
                case RU: t = i == 0 ? "объявляет шах и нападает на " + names(ACC) : i == 1 ? "даёт шах и одновременно атакует " + names(ACC) : "делает вилку королю и " + names(DAT); break;
                case HI: t = i == 0 ? "शह देता है और " + names(ACC) + " पर हमला करता है" : i == 1 ? "शह देते हुए " + names(ACC) + " पर भी हमला करता है" : "राजा और " + names(ACC) + " पर फ़ोर्क लगाता है"; break;
                case ID: t = i == 0 ? "memberi skak dan menyerang " + names(NOM) : i == 1 ? "memberi skak sekaligus menyerang " + names(NOM) : "menggarpu raja dan " + names(NOM); break;
                case FIL: t = i == 0 ? "nagbibigay ng check at umaatake sa " + names(NOM) : i == 1 ? "nagbibigay ng check at sabay na umaatake sa " + names(NOM) : "nagfo-fork sa hari at sa " + names(NOM); break;
                default: t = i == 0 ? "dá xeque e ataca " + names(NOM) : i == 1 ? "dá xeque e ao mesmo tempo ataca " + names(NOM) : "faz um garfo entre o rei e " + names(NOM); break;
            } else switch (g_l) {
                case ES: t = i == 0 ? "hace una horquilla " + names(DAT) : i == 1 ? "ataca a la vez " + names(DAT) : "amenaza a la vez " + names(DAT); break;
                case DE: t = i == 0 ? "gabelt " + names(ACC) : i == 1 ? "greift gleichzeitig " + names(ACC) + " an" : "bedroht zugleich " + names(ACC); break;
                case FR: t = i == 0 ? "fait une fourchette sur " + names(NOM) : i == 1 ? "attaque à la fois " + names(NOM) : "menace en même temps " + names(NOM); break;
                case RU: t = i == 0 ? "делает вилку " + names(DAT) : i == 1 ? "одновременно атакует " + names(ACC) : "нападает сразу на " + names(ACC); break;
                case HI: t = i == 0 ? names(ACC) + " पर फ़ोर्क लगाता है" : i == 1 ? names(ACC) + " पर एक साथ हमला करता है" : names(ACC) + " को एक साथ धमकाता है"; break;
                case ID: t = i == 0 ? "menggarpu " + names(NOM) : i == 1 ? "menyerang sekaligus " + names(NOM) : "mengancam sekaligus " + names(NOM); break;
                case FIL: t = i == 0 ? "nagfo-fork sa " + names(NOM) : i == 1 ? "sabay na umaatake sa " + names(NOM) : "sabay na nagbabanta sa " + names(NOM); break;
                default: t = i == 0 ? "faz um garfo entre " + names(NOM) : i == 1 ? "ataca ao mesmo tempo " + names(NOM) : "ameaça de uma vez " + names(NOM); break;
            }
            e.add(K_FORK, obj, t);
        } else if (g_tr) {
            // the verbs take different cases, so the phrase is picked first and the names are inflected to fit it
            const int i = int(ph.pick({"0", "1", "2"})[0] - '0');
            if (king) e.add(K_FORK, obj, i == 0 ? "şah çeker ve " + names(ACC) + " de tehdit eder"
                                         : i == 1 ? "şah çekerken " + names(DAT) + " da saldırır"
                                                  : "şahla birlikte " + names(ACC) + " çatallar");
            else e.add(K_FORK, obj, i == 0 ? names(ACC) + " çatallar"
                                     : i == 1 ? "aynı anda " + names(DAT) + " saldırır"
                                              : names(ACC) + " birlikte tehdit eder");
        } else if (king)
            e.add(K_FORK, obj, std::string(ph.pick({"gives check and attacks the ", "checks the king while hitting the ", "forks the king and the "})) + names(NOM));
        else
            e.add(K_FORK, obj, std::string(ph.pick({"forks the ", "attacks two pieces at once, the ", "hits both the "})) + names(NOM));
    } else if (check) {
        Bitboard checkers = after.checkers();
        if (checkers & ~square_bb(land)) {
            const Square c = lsb(checkers & ~square_bb(land));
            e.add(K_DISC_CHECK, c, X8("da jaque a la descubierta con " + piece_on_sq(after, c), "gibt Abzugsschach mit " + piece_on_sq(after, c, DAT), "donne un échec à la découverte avec " + piece_on_sq(after, c), "объявляет вскрытый шах " + piece_on_sq(after, c, INS), "dá xeque descoberto com " + piece_on_sq(after, c),
                        piece_on_sq(after, c, ACC) + " से खुली शह देता है",
                        "memberi skak terbuka dengan " + piece_on_sq(after, c),
                        "nagbibigay ng discovered check mula sa " + piece_on_sq(after, c)) g_tr ? piece_on_sq(after, c, INS) + " açarak şah çeker" : "gives a discovered check with " + piece_on_sq(after, c));
        } else
            e.add(K_CHECK, SQ_NONE, X8(ph.pick({"da jaque", "jaquea al rey"}), ph.pick({"gibt Schach", "bietet Schach"}), ph.pick({"donne échec", "met le roi en échec"}), ph.pick({"объявляет шах", "даёт шах"}), ph.pick({"dá xeque", "põe o rei em xeque"}),
                        ph.pick({"शह देता है", "राजा को शह देता है"}),
                        ph.pick({"memberi skak", "menskak raja"}),
                        ph.pick({"nagbibigay ng check", "nagche-check sa hari"})) g_tr ? ph.pick({"şah çeker", "şah çeker"}) : ph.pick({"gives check", "checks the king"}));
    } else if (tg.size() == 1 && std::find(tg_before.begin(), tg_before.end(), tg[0]) == tg_before.end()) {
        if (g_l != EN && g_l != TR) {
            const int i = int(ph.pick({"0", "1", "2"})[0] - '0');
            auto p = [&](Case k) { return piece_on_sq(after, tg[0], k); };
            std::string t;
            switch (g_l) {
                case ES: t = i == 0 ? "ataca " + p(DAT) : i == 1 ? "va a por " + p(NOM) : "presiona " + p(DAT); break;
                case DE: t = i == 0 ? "greift " + p(ACC) + " an" : i == 1 ? "nimmt " + p(ACC) + " ins Visier" : "setzt " + p(ACC) + " unter Druck"; break;
                case FR: t = i == 0 ? "attaque " + p(NOM) : i == 1 ? "s'en prend " + p(DAT) : "met la pression sur " + p(NOM); break;
                case RU: t = i == 0 ? "нападает на " + p(ACC) : i == 1 ? "атакует " + p(ACC) : "давит на " + p(ACC); break;
                case HI: t = i == 0 ? p(ACC) + " पर हमला करता है" : i == 1 ? p(ACC) + " के पीछे पड़ता है" : p(ACC) + " पर दबाव डालता है"; break;
                case ID: t = i == 0 ? "menyerang " + p(NOM) : i == 1 ? "mengincar " + p(NOM) : "menekan " + p(NOM); break;
                case FIL: t = i == 0 ? "umaatake sa " + p(NOM) : i == 1 ? "pumupuntirya sa " + p(NOM) : "dumidiin sa " + p(NOM); break;
                default: t = i == 0 ? "ataca " + p(NOM) : i == 1 ? "vai atrás " + p(GEN) : "pressiona " + p(NOM); break;
            }
            e.add(K_ATTACK, tg[0], t);
        } else if (g_tr) {
            const int i = int(ph.pick({"0", "1", "2"})[0] - '0');
            e.add(K_ATTACK, tg[0], i == 0 ? piece_on_sq(after, tg[0], DAT) + " saldırır"
                                 : i == 1 ? piece_on_sq(after, tg[0], ACC) + " hedef alır"
                                          : piece_on_sq(after, tg[0], DAT) + " baskı yapar");
        } else
            e.add(K_ATTACK, tg[0], std::string(ph.pick({"attacks ", "goes after ", "puts pressure on "})) + piece_on_sq(after, tg[0]));
    }

    // discovered attacks: another piece of ours now attacks something worth taking
    if (!check && m.type_of() != CASTLING) {
        Bitboard ours = after.pieces(us, BISHOP, QUEEN) | after.pieces(us, ROOK);
        ours &= ~square_bb(land);
        while (ours) {
            Square s = pop_lsb(ours);
            Bitboard before_att = attacks_of(pos, s, pos.pieces());
            Bitboard after_att = attacks_of(after, s, after.pieces());
            Bitboard gained = after_att & ~before_att & after.pieces(them);
            while (gained) {
                Square x = pop_lsb(gained);
                PieceType xt = type_of(after.piece_on(x));
                if (xt == PAWN) continue;
                bool defended = (after.attackers_to(x) & after.pieces(them)) != 0;
                if (xt == KING || !defended || VAL[xt] > VAL[type_of(after.piece_on(s))]) {
                    e.add(K_DISC_ATTACK, x, X8("descubre un ataque " + piece_on_sq(after, s, GEN) + " sobre " + piece_on_sq(after, x), "öffnet " + piece_on_sq(after, s, DAT) + " den Weg zu " + piece_on_sq(after, x, DAT), "découvre une attaque " + piece_on_sq(after, s, GEN) + " sur " + piece_on_sq(after, x), "открывает линию: " + piece_on_sq(after, s) + " нападает на " + piece_on_sq(after, x, ACC), "descobre um ataque " + piece_on_sq(after, s, GEN) + " sobre " + piece_on_sq(after, x),
                        piece_on_sq(after, s, ACC) + " का " + piece_on_sq(after, x, ACC) + " पर हमला खोलता है",
                        "membuka serangan " + piece_on_sq(after, s) + " terhadap " + piece_on_sq(after, x),
                        "nagbubukas ng atake ng " + piece_on_sq(after, s) + " sa " + piece_on_sq(after, x)) g_tr ? piece_on_sq(after, s, GEN) + " " + piece_on_sq(after, x, DAT) + " saldırmasının önünü açar"
                                                 : "uncovers an attack by " + piece_on_sq(after, s) + " on " + piece_on_sq(after, x));
                    goto done_disc;
                }
            }
        }
    }
done_disc:

    // new pins
    {
        auto before_pins = pins_by(pos, us);
        for (auto& p : pins_by(after, us)) {
            if (has_pin(before_pins, p)) continue;
            const PieceType bt = type_of(after.piece_on(p.behind));
            e.add(K_PIN, p.pinned, X8("clava " + piece_on_sq(after, p.pinned, DAT) + " contra " + art(bt), "fesselt " + piece_on_sq(after, p.pinned, ACC) + " an " + art(bt, ACC), "cloue " + piece_on_sq(after, p.pinned) + " devant " + art(bt), "связывает " + piece_on_sq(after, p.pinned, ACC) + (fem(type_of(after.piece_on(p.pinned))) ? ", за ней " : ", за ним ") + art(bt), "crava " + piece_on_sq(after, p.pinned) + " contra " + art(bt),
                        piece_on_sq(after, p.pinned, ACC) + " को " + hn(bt, 1) + " के आगे पिन करता है",
                        "mengikat " + piece_on_sq(after, p.pinned) + " ke " + piece_name(bt),
                        "nagpi-pin sa " + piece_on_sq(after, p.pinned) + " laban sa " + piece_name(bt)) g_tr ? piece_on_sq(after, p.pinned, ACC) + " " + pn(bt, DAT) + " bağlar"
                                        : "pins " + piece_on_sq(after, p.pinned) + " to the " + piece_name(bt));
            break;
        }
    }

    // a mate threat, but only a new one: not if there was a mate in one before the move
    if (!check && !mate_in_one(pos).is_ok()) {
        Move mt = threatened_mate(after);
        if (mt.is_ok()) {
            Position p = after; StateInfo st; p.do_null_move(st);
            const std::string ms = san(p, mt);
            e.add(K_MATE_THREAT, mt.to_sq(), X8(std::string(ph.pick({"amenaza mate con ", "prepara la amenaza de mate "})) + ms, std::string(ph.pick({"droht Matt mit ", "droht Matt durch "})) + ms, std::string(ph.pick({"menace de mater par ", "menace mat avec "})) + ms, std::string(ph.pick({"угрожает матом ", "создаёт угрозу мата "})) + ms, std::string(ph.pick({"ameaça mate com ", "prepara a ameaça de mate "})) + ms,
                        ms + ph.pick({" से मात की धमकी देता है", " से मात की धमकी खड़ी करता है"}),
                        std::string(ph.pick({"mengancam mat dengan ", "menyiapkan ancaman mat "})) + ms,
                        std::string(ph.pick({"nagbabanta ng mate sa ", "naghahanda ng bantang mate na "})) + ms) g_tr ? ms + ph.pick({" ile mat tehdit eder", " ile mat tehdidi kurar"})
                                                  : std::string(ph.pick({"threatens mate with ", "sets up the mating threat "})) + ms);
        }
    }

    // a new material threat: not one that existed before the move, and not a mate threat already reported
    if (!check && !e.capture) {
        int g0 = 0, g1 = 0, gr = 0;
        // A capture that was already possible before the move is no new threat (17.Re2 does not "prepare cxd3" when
        // 17.cxd3 could have been played at once).
        Move before_t = pos.in_check() ? Move() : best_winning_capture(pos, &g0);
        Move t = material_threat(after, &g1);
        // The opponent moves first. If they have a capture worth about as much, for instance because the threatened
        // bishop can take the rook that just came to e2, the threat is beside the point.
        const Move reply_t = best_winning_capture(after, &gr);
        const bool answered = reply_t.is_ok() && gr + 100 > g1;
        const bool old_capture = before_t.is_ok() && t.is_ok() && before_t.to_sq() == t.to_sq() && g1 <= g0 + 50;
        if (t.is_ok() && !answered && !old_capture && (!before_t.is_ok() || g1 > g0 + 50) && after.piece_on(t.to_sq()) != NO_PIECE) {
            Position q = after; StateInfo s2; q.do_null_move(s2);
            bool dup = false;
            for (Square gs : e.good_sq) if (gs == t.to_sq()) dup = true;
            for (auto& c : e.good) if (c.find(sq(t.to_sq())) != std::string::npos) dup = true;
            const std::string mw = capture_words(q, t);
            if (!dup)
                e.add(K_THREAT, t.to_sq(), X8(std::string(ph.pick({"amenaza ", "prepara "})) + san(q, t) + ", que gana " + mw, std::string(ph.pick({"droht ", "plant "})) + san(q, t) + ", was " + mw + " gewinnt", std::string(ph.pick({"menace ", "prépare "})) + san(q, t) + ", qui gagne " + mw, std::string(ph.pick({"угрожает ходом ", "готовит "})) + san(q, t) + ", выигрывая " + mw, std::string(ph.pick({"ameaça ", "prepara "})) + san(q, t) + ", que ganha " + mw,
                        mw + " जीतने के लिए " + san(q, t) + ph.pick({" की धमकी देता है", " की तैयारी करता है"}),
                        std::string(ph.pick({"mengancam ", "menyiapkan "})) + san(q, t) + ", yang memenangkan " + mw,
                        std::string(ph.pick({"nagbabanta ng ", "naghahanda ng "})) + san(q, t) + ", na mananalo ng " + mw) g_tr ? san(q, t) + " ile " + mw + ph.pick({" kazanmayı tehdit eder", " kazanmaya hazırlanır"})
                                                : std::string(ph.pick({"threatens ", "prepares "})) + san(q, t) + ", winning " + mw);
        }
    }

    // removing the defender: the captured piece was protecting something that is now loose
    if (e.capture && m.type_of() != EN_PASSANT) {
        auto loose_b = loose_pieces(pos, them), loose_a = loose_pieces(after, them);
        const Bitboard guarded = attacks_of(pos, to, pos.pieces());   // what the captured piece protected
        for (Square s2 : loose_a)
            if (!is_loose(loose_b, s2) && (guarded & square_bb(s2)) && !(after.attackers_to(s2) & after.pieces(them)) && VAL[type_of(after.piece_on(s2))] >= 300) {
                e.add(K_REMOVE_DEF, s2, X8("elimina al defensor " + piece_on_sq(after, s2, GEN), "beseitigt den Verteidiger " + piece_on_sq(after, s2, GEN), "élimine le défenseur " + piece_on_sq(after, s2, GEN), "уничтожает защитника " + piece_on_sq(after, s2, GEN), "elimina o defensor " + piece_on_sq(after, s2, GEN),
                        piece_on_sq(after, s2, ACC) + " के रक्षक को हटा देता है",
                        "menyingkirkan pelindung " + piece_on_sq(after, s2),
                        "nag-aalis sa tagapagtanggol ng " + piece_on_sq(after, s2)) g_tr ? piece_on_sq(after, s2, GEN) + " savunucusunu ortadan kaldırır" : "removes the defender of " + piece_on_sq(after, s2));
                break;
            }
    }

    // The captured piece was the only guard against a mate, and that mate is now threatened
    if (e.capture && m.type_of() != EN_PASSANT && !check && !pos.in_check()) {
        Move gm;
        if (mate_guard(pos, gm) == to) {
            Position q = after; StateInfo s2; q.do_null_move(s2);
            const Move mt = mate_in_one(q);
            if (mt.is_ok() && mt.to_sq() == gm.to_sq()) {
                const std::string ms = strip_check(san(q, mt));
                // drop "threatens mate with Qxh7", which says the same thing less precisely
                for (size_t i = 0; i < e.good.size(); )
                    if (e.good_kind[i] == K_MATE_THREAT) { e.good.erase(e.good.begin() + long(i)); e.good_kind.erase(e.good_kind.begin() + long(i)); e.good_sq.erase(e.good_sq.begin() + long(i)); }
                    else ++i;
                e.add(K_REMOVE_DEF, mt.to_sq(), X8("elimina la única pieza que impedía " + ms + " mate", "beseitigt den einzigen Schutz vor dem Matt durch " + ms,
                                                   "élimine la seule pièce qui empêchait " + ms + " mat", "уничтожает единственную защиту от мата ходом " + ms,
                                                   "elimina a única peça que impedia " + ms + " mate",
                        ms + " की मात रोकने वाले इकलौते मोहरे को हटा देता है",
                        "menyingkirkan satu-satunya buah yang mencegah mat " + ms,
                        "nag-aalis sa tanging piyesang pumipigil sa mate na " + ms)
                                                g_tr ? ms + " matını önleyen tek taşı ortadan kaldırır" : "removes the only piece stopping " + ms + " mate");
            }
        }
    }
    // the captured piece's only defender is pinned to its king and cannot take back
    if (e.capture && m.type_of() != EN_PASSANT) {
        Square g = SQ_NONE, pin = SQ_NONE;
        if (false_guard(pos, them, g, pin) == to) {
            bool retake = false;
            MoveList ml;
            MoveGen::generate_legal(after, ml);
            for (Move x : ml) if (x.from_sq() == g && x.to_sq() == to) retake = true;
            if (!retake) {
                const PieceType gt = type_of(pos.piece_on(g));
                const bool fg = fem(gt);
                e.add(K_PIN, g, X8("aprovecha la clavada que impide " + art(gt, DAT) + " de " + sq(g) + " recapturar",
                                   "nutzt die Fesselung " + art(gt, GEN) + " auf " + sq(g) + " aus (" + (fg ? "sie" : "er") + " kann nicht zurückschlagen)",
                                   "profite du clouage qui empêche " + art(gt) + " en " + sq(g) + " de reprendre",
                                   "пользуется связкой " + art(gt, GEN) + " на " + sq(g) + " (" + (fg ? "она" : "он") + " не может взять обратно)",
                                   "aproveita a cravada que impede " + art(gt) + " de " + sq(g) + " de retomar",
                        "उस पिन का फ़ायदा उठाता है जिसके कारण " + sq(g) + " का " + piece_name(gt) + " वापस नहीं मार सकता",
                        "memanfaatkan ikatan yang mencegah " + std::string(piece_name(gt)) + " di " + sq(g) + " memukul balik",
                        "nagsasamantala sa pin na pumipigil sa " + std::string(piece_name(gt)) + " sa " + sq(g) + " na kumain pabalik")
                                g_tr ? piece_on_sq(pos, g, GEN) + " bağlı olup geri alamamasından yararlanır"
                                     : "exploits the pin that stops the " + std::string(piece_name(gt)) + " on " + sq(g) + " from taking back");
            }
        }
    }

    // skewer: a slider attacks a king or queen with a less valuable piece behind it on the same line
    if (m.type_of() == NORMAL && (now == BISHOP || now == ROOK || now == QUEEN)) {
        Bitboard att = attacks_of(after, land, after.pieces()) & after.pieces(them, KING, QUEEN);
        while (att) {
            Square front = pop_lsb(att);
            Bitboard ray = attacks_bb(now, land, after.pieces() ^ square_bb(front)) & line_bb(land, front) & ~between_bb(land, front);
            Bitboard behind = ray & after.pieces(them) & ~square_bb(front);
            if (!behind) continue;
            Square b = Bitboards::distance(land, lsb(behind)) < Bitboards::distance(land, msb(behind)) ? lsb(behind) : msb(behind);
            if (!(between_bb(land, b) & square_bb(front))) continue;
            if (now == QUEEN && type_of(after.piece_on(front)) == QUEEN) continue;   // the queens can be traded
            PieceType bt = type_of(after.piece_on(b));
            if (bt == PAWN || (VAL[bt] >= VAL[type_of(after.piece_on(front))] && type_of(after.piece_on(front)) != KING)) continue;
            e.add(K_SKEWER, b, X8("ensarta " + piece_on_sq(after, front, DAT) + " y " + piece_on_sq(after, b, DAT), "spießt " + piece_on_sq(after, front, ACC) + " und " + piece_on_sq(after, b, ACC) + " auf", "embroche " + piece_on_sq(after, front) + " et " + piece_on_sq(after, b), "наносит линейный удар по " + piece_on_sq(after, front, DAT) + " и " + piece_on_sq(after, b, DAT), "espeta " + piece_on_sq(after, front) + " e " + piece_on_sq(after, b),
                        piece_on_sq(after, front, ACC) + " और उसके पीछे " + piece_on_sq(after, b, ACC) + " को स्क्यूअर करता है",
                        "menusuk " + piece_on_sq(after, front) + " dan " + piece_on_sq(after, b),
                        "nag-i-skewer sa " + piece_on_sq(after, front) + " at sa " + piece_on_sq(after, b)) g_tr ? piece_on_sq(after, front, ACC) + " ve arkasındaki " + piece_on_sq(after, b, ACC) + " şişe alır"
                                    : "skewers " + piece_on_sq(after, front) + " and the " + piece_on_sq_bare(after, b));
            break;
        }
    }

    // the opponent's mate threat: parried or ignored
    if (!pos.in_check()) {
        Position q = pos; StateInfo sq_; q.do_null_move(sq_);
        Move threat = mate_in_one(q);
        if (threat.is_ok()) {
            std::string ts = san(q, threat);
            if (!mate_in_one(after).is_ok())
                e.add(K_PARRY, threat.to_sq(), X8(std::string(ph.pick({"para la amenaza de ", "detiene la amenaza de mate "})) + ts, std::string(ph.pick({"pariert die Drohung ", "verhindert die Mattdrohung "})) + ts, std::string(ph.pick({"pare la menace ", "empêche la menace de mat "})) + ts, std::string(ph.pick({"отражает угрозу ", "предотвращает угрозу мата "})) + ts, std::string(ph.pick({"defende a ameaça de ", "impede a ameaça de mate "})) + ts,
                        ts + ph.pick({" की धमकी को टालता है", " की मात की धमकी रोकता है"}),
                        std::string(ph.pick({"menangkis ancaman ", "menghentikan ancaman mat "})) + ts,
                        std::string(ph.pick({"sumasangga sa bantang ", "pumipigil sa bantang mate na "})) + ts) g_tr ? ts + ph.pick({" tehdidini savuşturur", " mat tehdidini önler"})
                                                    : std::string(ph.pick({"parries the threat of ", "stops the mate threat "})) + ts);
            else {
                // Name the mate as it is played now, because the move can change its form: after 5.h4 the threat
                // ...Qh4# becomes ...Qxh4, and after 6.g4 ...Qxg3# no longer exists.
                const Move left = mate_in_one(after);
                ts = san(after, left);
                e.add_bad(left.to_sq(), X8("ignora la amenaza de mate " + ts, "übersieht die Mattdrohung " + ts, "ignore la menace de mat " + ts, "не замечает угрозы мата " + ts, "ignora a ameaça de mate " + ts,
                        ts + " की मात की धमकी को अनदेखा करता है",
                        "mengabaikan ancaman mat " + ts,
                        "hindi pumapansin sa bantang mate na " + ts) g_tr ? ts + " mat tehdidini görmezden gelir" : "ignores the mate threat " + ts);
            }
        }
    }

    // attacking a pinned piece
    if (m.type_of() != CASTLING) {
        for (auto& p : pins_by(after, us)) {
            if (p.pinner == land) continue;
            // already said: "exploits the pin on the bishop on c6"
            if (std::find(e.good_sq.begin(), e.good_sq.end(), p.pinned) != e.good_sq.end()) break;
            if (attacks_of(after, land, after.pieces()) & square_bb(p.pinned)) {
                const PieceType xt = type_of(after.piece_on(p.pinned));
                e.add(K_PILE_PINNED, p.pinned, X8(std::string("presiona ") + (fem(xt) ? "la " : "el ") + piece_name(xt) + (fem(xt) ? " clavada de " : " clavado de ") + sq(p.pinned), std::string("greift ") + (fem(xt) ? "die gefesselte " : "den gefesselten ") + piece_name(xt) + " auf " + sq(p.pinned) + " an", std::string("attaque ") + (fem(xt) ? "la " : "le ") + piece_name(xt) + (fem(xt) ? " clouée en " : " cloué en ") + sq(p.pinned), std::string("усиливает давление на связанн") + (fem(xt) ? "ую " : "ого ") + ru_noun(xt, 1) + " на " + sq(p.pinned), std::string("pressiona ") + (fem(xt) ? "a " : "o ") + piece_name(xt) + (fem(xt) ? " cravada em " : " cravado em ") + sq(p.pinned),
                        sq(p.pinned) + " के पिन हुए " + hn(xt, 1) + " पर दबाव बढ़ाता है",
                        std::string("mengeroyok ") + piece_name(xt) + " yang terikat di " + sq(p.pinned),
                        std::string("dumadagdag ng atake sa naka-pin na ") + piece_name(xt) + " sa " + sq(p.pinned)) g_tr ? sqc(p.pinned, LOC) + "ki bağlı " + pn(xt, DAT) + " yüklenir"
                                                    : std::string("piles up on the pinned ") + piece_name(xt) + " on " + sq(p.pinned));
                break;
            }
        }
    }

    // the moved piece was the only guard against a mate, and the mate is now there
    if (!pos.in_check() && m.type_of() != CASTLING && pt != KING) {
        Position q = pos; StateInfo s2; q.do_null_move(s2);
        Move gm;
        if (mate_guard(q, gm) == from) {
            const Move left = mate_in_one(after);
            if (left.is_ok() && left.to_sq() == gm.to_sq()) {
                const std::string ms = strip_check(san(after, left));
                e.add_bad(from, X8("aparta " + art(pt) + " que impedía por sí solo " + ms + " mate",
                                           "gibt mit " + art(pt, DAT) + " den einzigen Schutz vor dem Matt durch " + ms + " auf",
                                           "écarte " + art(pt) + " qui empêchait seul " + ms + " mat",
                                           "уводит " + art(pt, ACC) + " с поста единственного защитника от мата ходом " + ms,
                                           "afasta " + art(pt) + " que impedia sozinho " + ms + " mate",
                        std::string("उस ") + hn(pt, 1) + " को हटा देता है जो अकेला " + ms + " की मात रोक रहा था",
                        std::string("menarik pergi ") + piece_name(pt) + " yang sendirian mencegah mat " + ms,
                        std::string("humihila palayo sa ") + piece_name(pt) + " na mag-isang pumipigil sa mate na " + ms)
                                        g_tr ? ms + " matını tek başına önleyen " + pn(pt, ACC) + " görevinden ayırır"
                                             : "pulls away the " + std::string(piece_name(pt)) + " that alone stopped " + ms + " mate");
            }
        }
    }

    // rescuing or defending a piece
    {
        auto loose_before = loose_pieces(pos, us);
        auto loose_after = loose_pieces(after, us);
        if (is_loose(loose_before, from) && !is_loose(loose_after, land) && !e.capture && pt != PAWN)
        {
            const bool v = ph.vary({"0", "1"})[0] == '1';
            e.add(K_RESCUE, land, X8(v ? "saca " + art(pt) + " del peligro" : "pone a salvo " + art(pt), v ? "zieht " + art(pt, ACC) + " aus der Gefahr" : "bringt " + art(pt, ACC) + " in Sicherheit", v ? "sort " + art(pt) + " du danger" : "met " + art(pt) + " à l'abri", v ? "спасает " + art(pt, ACC) : "уводит " + art(pt, ACC) + " из-под удара", v ? "põe " + art(pt) + " a salvo" : "tira " + art(pt) + " do perigo",
                        std::string(hn(pt, 1)) + " को ख़तरे से " + (v ? "निकाल लेता है" : "हटा लेता है"),
                        std::string(v ? "menyelamatkan " : "memindahkan ") + piece_name(pt) + " dari bahaya",
                        std::string(v ? "nagliligtas sa " : "naglalayo sa ") + piece_name(pt) + " mula sa panganib") g_tr ? pn(pt, ACC) + (v ? " tehlikeden uzaklaştırır" : " tehlikeden kurtarır") : std::string(v ? "gets the " : "moves the ") + piece_name(pt) + " out of danger");
        }
        for (Square s : loose_before)
            if (s != from && after.piece_on(s) == pos.piece_on(s) && !is_loose(loose_after, s)) {
                // a capture that only takes the attacker does not protect the piece: it must gain a guard
                if (e.capture && popcount(after.attackers_to(s) & after.pieces(us)) <= popcount(pos.attackers_to(s) & pos.pieces(us))) continue;
                const bool v = ph.vary({"0", "1"})[0] == '1';
                e.add(K_PROTECT, s, X8((v ? "defiende " : "protege ") + piece_on_sq(after, s, DAT), (v ? "schützt " : "deckt ") + piece_on_sq(after, s, ACC), (v ? "défend " : "protège ") + piece_on_sq(after, s), (v ? "прикрывает " : "защищает ") + piece_on_sq(after, s, ACC), (v ? "defende " : "protege ") + piece_on_sq(after, s),
                        piece_on_sq(after, s, ACC) + (v ? " का बचाव करता है" : " की रक्षा करता है"),
                        (v ? "membela " : "melindungi ") + piece_on_sq(after, s),
                        (v ? "nagtatanggol sa " : "nagbabantay sa ") + piece_on_sq(after, s)) g_tr ? piece_on_sq(after, s, ACC) + (v ? " savunur" : " korur") : (v ? "defends " : "protects ") + piece_on_sq(after, s));
                break;
            }
        // problems: the moved piece or another piece now hangs
        int victim_val = e.capture ? (m.type_of() == EN_PASSANT ? 100 : VAL[type_of(pos.piece_on(to))]) : 0;
        bool trade = e.capture && victim_val >= VAL[now] - 50;   // it took something about as valuable, so this is an
                                                                 // exchange and not a blunder
        if (is_loose(loose_after, land) && !e.mate && !trade)
            e.add_bad(land, X8("deja " + art(now) + " de " + sq(land) + " " + ph.pick({"sin protección", "sin defensa", "al alcance del rival"}), "lässt " + art(now, ACC) + " auf " + sq(land) + " " + ph.pick({"ungedeckt", "hängen", "schutzlos"}), "laisse " + art(now) + " en " + sq(land) + " " + ph.pick({"en prise", "sans protection", "sans défense"}), "оставляет " + art(now, ACC) + " на " + sq(land) + " " + ph.pick({"без защиты", "под боем", "без прикрытия"}), "deixa " + art(now) + " de " + sq(land) + " " + ph.pick({"sem proteção", "sem defesa", "à mercê do adversário"}),
                        sq(land) + " के " + hn(now, 1) + " को " + ph.pick({"मार के लिए खुला", "लटकता", "बिना बचाव के"}) + " छोड़ देता है",
                        std::string("membiarkan ") + piece_name(now) + " di " + sq(land) + " " + ph.pick({"bisa dipukul", "tergantung", "tanpa perlindungan"}),
                        std::string("nag-iiwan sa ") + piece_name(now) + " sa " + sq(land) + " " + ph.pick({"na puwedeng kainin", "nang nakabitin", "nang walang bantay"})) g_tr ? sqc(land, LOC) + "ki " + pn(now, ACC) + ph.pick({" korumasız bırakır", " savunmasız bırakır", " alınabilir durumda bırakır"})
                                 : std::string("leaves the ") + piece_name(now) + " on " + sq(land) + " " + ph.pick({"en prise", "hanging", "unprotected"}));
        for (Square s : loose_after)
            if (s != land && !is_loose(loose_before, s) && VAL[type_of(after.piece_on(s))] >= 300) {
                e.add_bad(s, X8("deja de proteger " + piece_on_sq(after, s, DAT), "gibt die Deckung " + piece_on_sq(after, s, GEN) + " auf", "cesse de protéger " + piece_on_sq(after, s), "снимает защиту " + piece_on_sq(after, s, GEN), "deixa de proteger " + piece_on_sq(after, s),
                        piece_on_sq(after, s, ACC) + " का बचाव छोड़ देता है",
                        "melepas perlindungan atas " + piece_on_sq(after, s),
                        "bumibitaw sa bantay sa " + piece_on_sq(after, s)) g_tr ? piece_on_sq(after, s, GEN) + " korumasını bırakır" : "drops the protection of " + piece_on_sq(after, s));
                break;
            }
        for (Square s : loose_after)
            if (s != land && is_loose(loose_before, s) && VAL[type_of(after.piece_on(s))] >= 300) {
                e.add_bad(s, X8("deja " + piece_on_sq(after, s) + " bajo ataque", "lässt " + piece_on_sq(after, s, ACC) + " unter Angriff stehen", "laisse " + piece_on_sq(after, s) + " sous le feu", "оставляет под ударом " + piece_on_sq(after, s, ACC), "deixa " + piece_on_sq(after, s) + " sob ataque",
                        piece_on_sq(after, s, ACC) + " को हमले में छोड़ देता है",
                        "membiarkan " + piece_on_sq(after, s) + " terserang",
                        "nag-iiwan sa " + piece_on_sq(after, s) + " na inaatake") g_tr ? piece_on_sq(after, s, ACC) + " saldırı altında bırakır" : "leaves " + piece_on_sq(after, s) + " under attack");
                break;
            }
    }

    // pressure on a pawn: the move adds an attacker, and the pawn is now attacked more often than it is defended
    if (!e.capture && m.type_of() != CASTLING) {
        Bitboard t = attacks_of(after, land, after.pieces()) & after.pieces(them, PAWN);
        while (t) {
            Square x = pop_lsb(t);
            int att = popcount(after.attackers_to(x) & after.pieces(us));
            int def = popcount(after.attackers_to(x) & after.pieces(them));
            int att0 = popcount(pos.attackers_to(x) & pos.pieces(us));
            if (att > def && att > att0 && att >= 2) {
                const int i = int(ph.pick({"0", "1", "2"})[0] - '0');
                if (g_l != EN && g_l != TR) {
                    const std::string px = sq(x);
                    e.add(K_PRESSURE, x, X8(i == 0 ? "carga sobre el peón de " + px : i == 1 ? "ataca por segunda vez el peón de " + px : "aumenta la presión sobre " + px,
                                            i == 0 ? "belagert den Bauern auf " + px : i == 1 ? "greift den Bauern auf " + px + " ein zweites Mal an" : "verstärkt den Druck auf " + px,
                                            i == 0 ? "s'acharne sur le pion " + px : i == 1 ? "attaque une deuxième fois le pion " + px : "accentue la pression sur " + px,
                                            i == 0 ? "наседает на пешку " + px : i == 1 ? "второй раз атакует пешку " + px : "усиливает давление на " + px,
                                            i == 0 ? "pressiona o peão de " + px : i == 1 ? "ataca pela segunda vez o peão de " + px : "aumenta a pressão sobre " + px,
                        i == 0 ? px + " के प्यादे पर दबाव बढ़ाता है" : i == 1 ? px + " के प्यादे पर दूसरा हमला जोड़ता है" : px + " पर दबाव और बढ़ाता है",
                        i == 0 ? "mengeroyok bidak di " + px : i == 1 ? "menambah penyerang kedua atas bidak di " + px : "menambah tekanan pada " + px,
                        i == 0 ? "dumidiin sa pawn sa " + px : i == 1 ? "nagdadagdag ng pangalawang umaatake sa pawn sa " + px : "nagdadagdag ng diin sa " + px) std::string());
                } else if (g_tr) e.add(K_PRESSURE, x, i == 0 ? sqc(x, LOC) + "ki piyona yüklenir" : i == 1 ? sqc(x, LOC) + "ki piyona ikinci kez saldırır"
                                                                                       : sqc(x, DAT) + " baskıyı artırır");
                else e.add(K_PRESSURE, x, (i == 0 ? "piles up on the pawn on " : i == 1 ? "adds a second attacker to the pawn on " : "increases the pressure on ") + sq(x));
                break;
            }
        }
    }

    // quiet piece play: development, centralisation, files, passed pawns
    int phase = opening_phase(pos);
    if (e.good.size() < 2 && m.type_of() == NORMAL && !e.capture) {
        Bitboard center = square_bb(SQ_D4) | square_bb(SQ_E4) | square_bb(SQ_D5) | square_bb(SQ_E5);
        Bitboard ext = center | square_bb(SQ_C3) | square_bb(SQ_F3) | square_bb(SQ_C6) | square_bb(SQ_F6) |
                       square_bb(SQ_C4) | square_bb(SQ_F4) | square_bb(SQ_C5) | square_bb(SQ_F5);
        bool from_back = relative_rank(us, from) == RANK_1;
        if ((pt == KNIGHT || pt == BISHOP) && from_back && phase >= 18) {
            const bool central = (square_bb(land) & ext) != 0;
            if (g_l != EN && g_l != TR) {
                const char* v = X8(ph.pick({"desarrolla ", "saca ", "activa "}), ph.pick({"entwickelt ", "bringt ", "aktiviert "}), ph.pick({"développe ", "sort ", "active "}),
                                   ph.pick({"развивает ", "вводит в игру ", "активирует "}), ph.pick({"desenvolve ", "tira ", "ativa "}),
                        ph.pick({" का विकास करता है", " को बाहर निकालता है", " को सक्रिय करता है"}),
                        ph.pick({"mengembangkan ", "mengeluarkan ", "mengaktifkan "}),
                        ph.pick({"nagde-develop ng ", "naglalabas ng ", "nagpapaaktibo ng "})) "";
                const std::string obj = art(pt, ACC);
                if (central)
                    e.add(K_QUIET, land, X8("desarrolla " + obj + " a una buena casilla central", "entwickelt " + obj + " auf ein gutes Zentrumsfeld",
                                            "développe " + obj + " sur une bonne case centrale", "развивает " + obj + " на хорошее центральное поле",
                                            "desenvolve " + obj + " para uma boa casa central",
                        std::string(hn(pt, 1)) + " को केंद्र के एक अच्छे खाने पर विकसित करता है",
                        "mengembangkan " + obj + " ke petak pusat yang bagus",
                        "nagde-develop ng " + obj + " sa magandang square sa gitna") std::string());
                else if (g_l == HI) e.add(K_QUIET, land, std::string(hn(pt, 1)) + v);   // the verb comes last
                else e.add(K_QUIET, land, v + obj + (g_l == DE && std::string(v) == "bringt " ? " ins Spiel" : ""));
            } else if (g_tr) {
                const char* v = ph.pick({" geliştirir", " oyuna sokar", " harekete geçirir"});
                e.add(K_QUIET, land, pn(pt, ACC) + (central ? std::string(" merkezde iyi bir kareye geliştirir") : std::string(v)));
            }
            else e.add(K_QUIET, land, std::string(ph.pick({"develops the ", "brings out the ", "activates the "})) + piece_name(pt) + (central ? " to a good central square" : ""));
        } else if (pt == ROOK && (open_file(after, file_of(land)) || half_open_for(after, us, file_of(land))) &&
                 file_of(land) != file_of(from)) {
            const bool open = open_file(after, file_of(land));
            const bool v = ph.vary({"0", "1"})[0] == '1';
            e.add(K_QUIET, land, X8(std::string(v ? "lleva la torre a " : "coloca la torre en ") + file_word(file_of(land)) + (open ? " abierta" : " semiabierta"), std::string(v ? "bringt den Turm auf die " : "stellt den Turm auf die ") + (open ? "offene " : "halboffene ") + char('a' + file_of(land)) + "-Linie", std::string(v ? "amène la tour sur " : "place la tour sur ") + file_word(file_of(land)) + (open ? " ouverte" : " semi-ouverte"), std::string(v ? "переводит ладью на " : "ставит ладью на ") + (open ? "открытую " : "полуоткрытую ") + file_word(file_of(land), ACC), std::string(v ? "leva a torre para " : "coloca a torre n") + file_word(file_of(land)) + (open ? " aberta" : " semiaberta"),
                        std::string("हाथी को ") + (open ? "खुली " : "आधी खुली ") + file_word(file_of(land)) + (v ? " पर लाता है" : " पर रखता है"),
                        std::string(v ? "membawa benteng ke " : "menaruh benteng di ") + file_word(file_of(land)) + (open ? " yang terbuka" : " yang setengah terbuka"),
                        std::string(v ? "nagdadala ng rook sa " : "naglalagay ng rook sa ") + (open ? "bukas na " : "half-open na ") + file_word(file_of(land))) g_tr ? std::string("kaleyi ") + (open ? "açık " : "yarı açık ") + file_word(file_of(land), DAT) + (v ? " getirir" : " yerleştirir")
                                      : std::string(v ? "brings the rook to the " : "puts the rook on the ") + (open ? "open " : "half-open ") + file_word(file_of(land)));
        } else if (pt == ROOK && relative_rank(us, land) == RANK_7)
            e.add(K_QUIET, land, L("puts the rook on the seventh rank", "kaleyi yedinci yataya çıkarır", "lleva la torre a la séptima fila", "stellt den Turm auf die siebte Reihe", "place la tour sur la septième rangée", "ставит ладью на седьмую горизонталь", "leva a torre à sétima fileira", "हाथी को सातवीं पंक्ति पर रखता है", "menaruh benteng di baris ketujuh", "naglalagay ng rook sa ikapitong rank"));
        else if (pt == PAWN && is_passed(after, us, land) && relative_rank(us, land) >= RANK_5)
            e.add(K_QUIET, land, X8("avanza el peón pasado a " + sq(land), "schiebt den Freibauern nach " + sq(land), "pousse le pion passé en " + sq(land), "продвигает проходную на " + sq(land), "avança o peão passado para " + sq(land),
                        "पास्ड प्यादे को " + sq(land) + " तक बढ़ाता है",
                        "memajukan bidak bebas ke " + sq(land),
                        "nagsusulong ng passed pawn sa " + sq(land)) g_tr ? "geçer piyonu " + sqc(land, DAT) + " sürer" : "pushes the passed pawn to " + sq(land));
        else if (pt == PAWN && (square_bb(land) & center))
            e.add(K_QUIET, land, X8(ph.pick({"gana espacio en el centro", "ocupa el centro", "se asienta en el centro"}), ph.pick({"gewinnt Raum im Zentrum", "besetzt das Zentrum", "fasst im Zentrum Fuß"}), ph.pick({"gagne de l'espace au centre", "occupe le centre", "prend pied au centre"}), ph.pick({"захватывает пространство в центре", "занимает центр", "укрепляется в центре"}), ph.pick({"ganha espaço no centro", "ocupa o centro", "se instala no centro"}),
                        ph.pick({"केंद्र में जगह लेता है", "केंद्र पर क़ब्ज़ा करता है", "केंद्र में जगह बढ़ाता है"}),
                        ph.pick({"mengambil ruang di pusat", "menduduki pusat", "merebut ruang di pusat"}),
                        ph.pick({"kumukuha ng espasyo sa gitna", "umookupa sa gitna", "nakakakuha ng espasyo sa gitna"})) g_tr ? ph.pick({"merkezde alan kazanır", "merkeze yerleşir", "merkezde yer tutar"})
                                      : ph.pick({"takes space in the center", "occupies the center", "gains space in the center"}));
        else if ((pt == KNIGHT || pt == BISHOP) && relative_rank(us, land) >= RANK_4 &&
                 !((adjacent_files(file_of(land)) & forward_span(us, land)) & pos.pieces(them, PAWN)) &&
                 (pawn_attacks_bb(them, land) & after.pieces(us, PAWN)))
            e.add(K_QUIET, land, X8("coloca " + art(pt) + " en " + sq(land) + ", donde ningún peón puede expulsarlo", "stellt " + art(pt, ACC) + " nach " + sq(land) + ", wo ihn kein Bauer vertreiben kann", "place " + art(pt) + " en " + sq(land) + ", où aucun pion ne peut le chasser", "ставит " + art(pt, ACC) + " на " + sq(land) + ", откуда его не прогнать пешкой", "coloca " + art(pt) + " em " + sq(land) + ", onde nenhum peão pode expulsá-lo",
                        std::string(hn(pt, 1)) + " को " + sq(land) + " पर रखता है, जहाँ से कोई प्यादा उसे भगा नहीं सकता",
                        std::string("menaruh ") + piece_name(pt) + " di " + sq(land) + ", tempat yang tidak bisa diusir bidak mana pun",
                        std::string("naglalagay ng ") + piece_name(pt) + " sa " + sq(land) + ", kung saan walang pawn na makakapagtaboy rito") g_tr ? pn(pt, ACC) + " hiçbir piyonun kovalayamayacağı " + sq(land) + " karesine yerleştirir"
                                      : std::string("puts the ") + piece_name(pt) + " on " + sq(land) + ", where no pawn can chase it away");
        else if (pt == KNIGHT && (square_bb(land) & ext) && !(square_bb(from) & ext))
            e.add(K_QUIET, land, L("centralizes the knight", "atı merkeze getirir", "centraliza el caballo", "zentralisiert den Springer", "centralise le cavalier", "централизует коня", "centraliza o cavalo", "घोड़े को केंद्र में लाता है", "membawa kuda ke pusat", "nagdadala ng kabayo sa gitna"));
        // a king that steps back to the edge or into a corner (44...Kh8) is not activated
        else if (pt == KING && phase <= 10 && (relative_rank(us, land) > relative_rank(us, from) || edge_dist(land) > edge_dist(from)))
            e.add(K_QUIET, land, X8(ph.pick({"activa el rey", "mete al rey en juego"}), ph.pick({"aktiviert den König", "bringt den König ins Spiel"}), ph.pick({"active le roi", "met le roi en jeu"}), ph.pick({"активизирует короля", "вводит короля в игру"}), ph.pick({"ativa o rei", "coloca o rei em jogo"}),
                        ph.pick({"राजा को सक्रिय करता है", "राजा को खेल में लाता है"}),
                        ph.pick({"mengaktifkan raja", "membawa raja masuk ke permainan"}),
                        ph.pick({"nagpapaaktibo sa hari", "nagpapasok sa hari sa laro"})) g_tr ? ph.pick({"şahı aktifleştirir", "şahı oyuna sokar"}) : ph.pick({"activates the king", "brings the king into play"}));
        else if (pt == QUEEN && phase >= 20 && relative_rank(us, land) >= RANK_4 && !check && !e.capture)
            e.add_bad(SQ_NONE, L("brings the queen out early, where it can be chased", "veziri erkenden çıkarır ve kovalanmaya açık bırakır", "saca la dama pronto, donde puede ser hostigada", "bringt die Dame früh heraus, wo sie gejagt werden kann", "sort la dame tôt, où elle peut être pourchassée", "рано выводит ферзя, и его можно гонять", "tira a dama cedo, onde ela pode ser perseguida", "वज़ीर को जल्दी बाहर निकालता है, जहाँ उसे खदेड़ा जा सकता है", "mengeluarkan menteri terlalu dini, sehingga bisa dikejar-kejar", "naglalabas ng reyna nang maaga, kaya puwede itong habulin"));
    }

    // pawn moves that weaken the king or the structure
    if (pt == PAWN && m.type_of() != PROMOTION) {
        Bitboard sh_before = shield(pos, us), sh_after = shield(after, us);
        if (castled_or_safe(pos, us) && popcount(sh_after) < popcount(sh_before) && phase >= 10)
            e.add_bad(SQ_NONE, X8(std::string("debilita los peones delante del rey ") + colour(us), std::string("lockert die Bauern vor dem ") + (us == WHITE ? "weißen" : "schwarzen") + " König", std::string("affaiblit les pions devant le roi ") + colour(us), std::string("ослабляет пешечное прикрытие ") + (us == WHITE ? "белого" : "чёрного") + " короля", std::string("enfraquece os peões na frente do rei ") + colour(us),
                        std::string(hc(us, 1)) + " राजा के सामने के प्यादों को ढीला करता है",
                        std::string("melonggarkan bidak-bidak di depan raja ") + colour(us),
                        std::string("nagpapaluwag sa mga pawn sa harap ng ") + fk(us) + "hari") g_tr ? std::string(colour(us)) + " şahın önündeki piyonları gevşetir" : std::string("loosens the pawns in front of the ") + colour(us) + " king");
        else if (castled_or_safe(pos, us) && (square_bb(from) & sh_before) && relative_rank(us, land) == RANK_4 && phase >= 10)
            e.add_bad(SQ_NONE, L("advances a pawn from the king's shelter", "şahın önündeki bir piyonu ilerletir", "adelanta un peón del refugio del rey", "zieht einen Bauern aus der Königsstellung vor", "avance un pion de l'abri du roi", "двигает пешку из королевского прикрытия", "avança um peão do abrigo do rei", "राजा की ढाल का एक प्यादा आगे बढ़ाता है", "memajukan bidak pelindung raja", "nagsusulong ng pawn mula sa silungan ng hari"));
        Bitboard iso_new = isolated_pawns(after, us) & ~isolated_pawns(pos, us);
        if (popcount(isolated_pawns(after, us)) <= popcount(isolated_pawns(pos, us))) iso_new = 0;
        if (iso_new && e.capture == false)
            e.add_bad(SQ_NONE, X8("deja un peón aislado en " + sq(lsb(iso_new)), "hinterlässt einen isolierten Bauern auf " + sq(lsb(iso_new)), "laisse un pion isolé en " + sq(lsb(iso_new)), "оставляет изолированную пешку на " + sq(lsb(iso_new)), "deixa um peão isolado em " + sq(lsb(iso_new)),
                        sq(lsb(iso_new)) + " पर एक अकेला प्यादा छोड़ देता है",
                        "meninggalkan bidak terisolasi di " + sq(lsb(iso_new)),
                        "nag-iiwan ng isolated pawn sa " + sq(lsb(iso_new))) g_tr ? sqc(lsb(iso_new), LOC) + " izole bir piyon bırakır" : "leaves an isolated pawn on " + sq(lsb(iso_new)));
        Bitboard passed_them_new = passed_pawns(after, them) & ~passed_pawns(pos, them);
        if (passed_them_new)
            e.add_bad(SQ_NONE, X8("concede " + side(them, DAT) + " un peón pasado en " + sq(lsb(passed_them_new)), std::string("gibt ") + (them == WHITE ? "Weiß" : "Schwarz") + " einen Freibauern auf " + sq(lsb(passed_them_new)), "offre " + side(them, DAT) + " un pion passé en " + sq(lsb(passed_them_new)), "даёт " + side(them, DAT) + " проходную на " + sq(lsb(passed_them_new)), "concede " + side(them, DAT) + " um peão passado em " + sq(lsb(passed_them_new)),
                        std::string(hs(them)) + " को " + sq(lsb(passed_them_new)) + " पर पास्ड प्यादा दे देता है",
                        std::string("memberi ") + side_name(them) + " bidak bebas di " + sq(lsb(passed_them_new)),
                        std::string("nagbibigay sa ") + side_name(them) + " ng passed pawn sa " + sq(lsb(passed_them_new))) g_tr ? side(them, DAT) + " " + sqc(lsb(passed_them_new), LOC) + " geçer piyon verir"
                                    : std::string("gives ") + side_name(them) + " a passed pawn on " + sq(lsb(passed_them_new)));
    }
    return e;
}

// With other clauses after it, "and material is level again" would break the list, so it goes into brackets:
// "recaptures the queen on b7 (material is level again) and protects the bishop on d7".
Effects move_effects(const Position& pos, Move m, const Position& after, Phrases& ph, Square recapture_sq = SQ_NONE) {
    Effects e = raw_effects(pos, m, after, ph, recapture_sq);
    if (e.level.empty() || e.good.size() < 2) return e;
    std::string& g = e.good[0];
    if (g.size() < e.level.size() || g.compare(g.size() - e.level.size(), e.level.size(), e.level) != 0) return e;
    std::string in = e.level.substr(2);
    for (const std::string a : {"and ", "y ", "et ", "e ", "और ", "dan ", "at "}) if (in.rfind(a, 0) == 0) { in = in.substr(a.size()); break; }
    g = g.substr(0, g.size() - e.level.size()) + " (" + in + ")";
    return e;
}

// ---------------------------------------------------------------- one win-chance curve The app's win-chance curve,
// the same one Lichess uses. The cost of a move, the "only move" rule and the checks on routes are measured with it,
// so a move that the app marks "?!" or "!" and the sentence about it agree.
double win_chance_cp(int cp) { return 1.0 / (1.0 + std::exp(-0.00368208 * cp)); }
double win_chance(const Score& s) {
    if (s.mate) return s.v > 0 ? 1.0 : 0.0;
    return win_chance_cp(s.v);
}
// Verdict bands for the side that is better: 0 equal, 1 slightly better, 2 clearly better, 3 winning (bands 3 and 4
// of score.cpp together). They come from the same WDL model as the verdict line, so a sentence never praises a side
// that the verdict line calls worse.
int verdict_band(int cp, const Position& pos) {
    return std::min(3, std::abs(band_of(make_report(pos, cp, 0, false))));
}

std::string score_words(const Score& s, Color pov, const Position& pos) {
    // pov: the side whose point of view the score is from
    if (!s.known) return "";
    if (s.mate) {
        int n = std::abs(s.v);
        Color who = s.v > 0 ? pov : ~pov;
        return X8(side(who) + " dan mate en " + std::to_string(n), side(who) + " hat Matt in " + std::to_string(n), side(who) + " matent en " + std::to_string(n), side(who) + " ставят мат в " + ru_moves(n), side(who) + " dão mate em " + std::to_string(n),
                        std::string(hs(who)) + " के पास " + hi_moves(std::to_string(n)) + " में मात है",
                        std::string(side_name(who)) + " punya mat dalam " + std::to_string(n),
                        side(who) + " ay may mate sa loob ng " + std::to_string(n)) g_tr ? side(who) + " " + std::to_string(n) + " hamlede mat ediyor" : std::string(side_name(who)) + " has mate in " + std::to_string(n);
    }
    int v = s.v;
    Color better = v >= 0 ? pov : ~pov;
    const int band = verdict_band(v, pos);
    if (band == 0) return L("the position is balanced", "pozisyon dengede", "la posición está equilibrada", "die Stellung ist ausgeglichen", "la position est équilibrée", "позиция равна", "a posição está equilibrada", "स्थिति बराबर है", "posisi seimbang", "balanse ang posisyon");
    if (band == 1) return side(better) + L(" is slightly better", " biraz daha iyi", " están algo mejor", " steht etwas besser", " sont légèrement mieux", " стоят немного лучше", " estão um pouco melhor", " थोड़ा बेहतर है", " sedikit lebih baik", " ay bahagyang lamang");
    if (band == 2) return side(better) + L(" is clearly better", " açıkça daha iyi", " están claramente mejor", " steht klar besser", " sont nettement mieux", " стоят явно лучше", " estão claramente melhor", " साफ़ तौर पर बेहतर है", " jelas lebih baik", " ay malinaw na lamang");
    return side(better) + L(" is winning", " kazanıyor", " están ganando", " steht auf Gewinn", " gagnent", " выигрывают", " estão ganhando", " जीत रहा है", " menang", " ay panalo na");
}

// Positional consequences of a quiet move, read from the evaluation's own terms (mover's point of view). A term is
// mentioned from a change of 25 (space: 50) and ranked by weight times change: king safety and passed pawns first,
// then pawn structure, piece activity, piece placement and finally space.
//
// `other` is the position after a different move from `pos`: the engine's best move, or its second choice when the
// played move is the best. A term that changes the same way there, by at least half as much, does not tell the two
// moves apart and is left out. `contrast` marks a change that the other move does not make at all.
struct Change { std::string text; bool negative; bool king; bool contrast = false; };
std::vector<Change> positional_changes(const Position& pos, const Position& after, Color us, Phrases& ph, const Position* other = nullptr) {
    std::vector<Change> out;
    auto a = Eval::evaluate_trace(pos), b = Eval::evaluate_trace(after);
    int phase = a.phase;
    int sgn = us == WHITE ? 1 : -1;
    struct D { const char* key; int d; int w; int od; };   // w: weight in percent; od: the change after the other move
    D ds[] = {
        {"king", sgn * (term(b.king_safety, phase) - term(a.king_safety, phase)), 100, 0},
        {"passed", sgn * (term(b.passed, phase) - term(a.passed, phase)), 100, 0},
        {"pawns", sgn * (term(b.pawns, phase) - term(a.pawns, phase)), 90, 0},
        {"mobility", sgn * (term(b.mobility, phase) - term(a.mobility, phase)), 80, 0},
        {"pieces", sgn * (term(b.pieces, phase) - term(a.pieces, phase)), 70, 0},
        {"space", sgn * (term(b.space, phase) - term(a.space, phase)), 50, 0},
    };
    if (other) {
        const auto o = Eval::evaluate_trace(*other);
        const int od[] = {term(o.king_safety, phase) - term(a.king_safety, phase), term(o.passed, phase) - term(a.passed, phase),
                          term(o.pawns, phase) - term(a.pawns, phase), term(o.mobility, phase) - term(a.mobility, phase),
                          term(o.pieces, phase) - term(a.pieces, phase), term(o.space, phase) - term(a.space, phase)};
        for (int i = 0; i < 6; ++i) ds[i].od = sgn * od[i];
    }
    std::stable_sort(std::begin(ds), std::end(ds), [](const D& x, const D& y) { return std::abs(x.d) * x.w > std::abs(y.d) * y.w; });
    for (const D& d : ds) {
        if (out.size() >= 2) break;
        if (std::abs(d.d) < (d.w <= 50 ? 50 : 25)) continue;   // space needs twice the change
        // does not set the move apart
        if (other && (d.od > 0) == (d.d > 0) && d.od != 0 && 2 * std::abs(d.od) >= std::abs(d.d)) continue;
        const bool contrast = other && (d.d > 0 ? d.od <= 5 : d.od >= -5);
        std::string k = d.key;
        bool up = d.d > 0;
        // too little left to attack a king with
        if (k == "king" && !after.pieces(~us, QUEEN) && opening_phase(after) <= 10) continue;
        // "Makes the pieces more active", "improves the piece placement" and "gains space" name no piece, square or
        // file and fit almost any quiet move, so they are dropped. The placement notes, routes and plans give the
        // concrete part.
        if (k == "mobility" || k == "pieces" || k == "space") continue;
        // before castling the term moves with any developing move, which says nothing about the king
        if (k == "king" && up && phase >= 16 && !castled_or_safe(after, us)) continue;
        if (k == "king" && up) {
            // the king-safety term covers both kings, so a gain can mean a safer king of ours or more pressure on
            // theirs
            auto pressure = [&](const Position& p) {
                const Square ek = p.king_square(~us);
                const Bitboard zone = king_attacks_bb(ek) | square_bb(ek);
                int n = 0;
                for (Bitboard b = p.pieces(us) & ~p.pieces(KING) & ~p.pieces(PAWN); b; ) n += popcount(attacks_of(p, pop_lsb(b), p.pieces()) & zone);
                return n;
            };
            if (pressure(after) > pressure(pos)) {
                out.push_back({X8(std::string("aumenta la presión sobre el rey ") + colour(~us), std::string("erhöht den Druck auf den ") + (~us == WHITE ? "weißen" : "schwarzen") + " König", std::string("accentue la pression sur le roi ") + colour(~us), "усиливает давление на " + ru_king(~us, ACC), std::string("aumenta a pressão sobre o rei ") + colour(~us),
                        std::string(hc(~us, 1)) + " राजा पर दबाव बढ़ाता है",
                        std::string("menambah tekanan pada raja ") + colour(~us),
                        std::string("nagdadagdag ng diin sa ") + fk(~us) + "hari") g_tr ? std::string(colour(~us)) + " şaha baskıyı artırır" : std::string("adds pressure on the ") + colour(~us) + " king", false, false, contrast});
                continue;
            }
        }
        // the term covers the passed pawns of both sides, so a blockade of theirs would read as a gain of ours
        if (k == "passed" && !passed_pawns(after, up ? us : ~us)) continue;
        if (k == "king") {
            // the clause is about our king, so something must have changed around it: the king itself, its pawns, or the
            // number of attacks on the squares next to it (18...Qg5 does not make the black king safer)
            auto own = [&](const Position& p) {
                const Square ok = p.king_square(us);
                const Bitboard zone = king_attacks_bb(ok) | square_bb(ok);
                int n = 2 * popcount(shield(p, us));
                for (Bitboard b = p.pieces(~us) & ~p.pieces(KING) & ~p.pieces(PAWN); b; ) n -= popcount(attacks_of(p, pop_lsb(b), p.pieces()) & zone);
                return n;
            };
            const int n0 = own(pos), n1 = own(after);
            if (pos.king_square(us) == after.king_square(us) && (up ? n1 <= n0 : n1 >= n0)) continue;
        }
        const size_t n0 = out.size();
        if (k == "king") out.push_back({up ? (X8("mejora la seguridad de su rey", "verbessert die Sicherheit des eigenen Königs", "améliore la sécurité de son roi", "укрепляет позицию своего короля", "melhora a segurança do próprio rei",
                        std::string(hs(us)) + " के राजा की सुरक्षा बेहतर करता है",
                        "memperbaiki keamanan raja " + sides(us),
                        "nagpapatibay sa kaligtasan ng hari " + sides(us)) g_tr ? sides(us) + " şah güvenliğini artırır" : "improves " + sides(us) + " king safety")
                                           : (X8("debilita la posición de su rey", "schwächt die eigene Königsstellung", "affaiblit la position de son roi", "ослабляет позицию своего короля", "enfraquece a posição do próprio rei",
                        std::string(hs(us)) + " के राजा की स्थिति कमज़ोर करता है",
                        "melemahkan posisi raja " + sides(us),
                        "nagpapahina sa posisyon ng hari " + sides(us)) g_tr ? sides(us) + " şah konumunu zayıflatır" : "weakens " + sides(us) + " king position"), !up, true});
        else if (k == "pawns") out.push_back({up ? L("improves the pawn structure", "piyon yapısını iyileştirir", "mejora la estructura de peones", "verbessert die Bauernstruktur", "améliore la structure de pions", "улучшает пешечную структуру", "melhora a estrutura de peões", "प्यादों की संरचना सुधारता है", "memperbaiki struktur bidak", "nagpapaganda ng istruktura ng pawn") : L("damages the pawn structure", "piyon yapısını bozar", "estropea la estructura de peones", "beschädigt die Bauernstruktur", "abîme la structure de pions", "портит пешечную структуру", "estraga a estrutura de peões", "प्यादों की संरचना बिगाड़ता है", "merusak struktur bidak", "sumisira sa istruktura ng pawn"), !up, false});
        else if (k == "passed") out.push_back({up ? L("strengthens the passed pawns", "geçer piyonları güçlendirir", "refuerza los peones pasados", "stärkt die Freibauern", "renforce les pions passés", "усиливает проходные пешки", "reforça os peões passados", "पास्ड प्यादों को मज़बूत करता है", "memperkuat bidak bebas", "nagpapalakas sa mga passed pawn")
                                                  : L("lets the opponent's passed pawn grow stronger", "rakibin geçer piyonunu güçlendirir", "deja que el peón pasado rival gane fuerza", "lässt den gegnerischen Freibauern stärker werden", "laisse le pion passé adverse se renforcer", "позволяет проходной соперника стать опаснее", "deixa o peão passado adversário ficar mais forte", "विरोधी के पास्ड प्यादे को और मज़बूत होने देता है", "membiarkan bidak bebas lawan makin kuat", "nagbibigay-daan sa paglakas ng passed pawn ng kalaban"), !up, false});
        else if (k == "mobility") {
            const int i = int(ph.pick({"0", "1"})[0] - '0');
            out.push_back({up ? (i == 0 ? L("gives the pieces more scope", "taşlara daha çok hareket alanı açar", "da más radio de acción a las piezas", "gibt den Figuren mehr Spielraum", "donne plus de champ aux pièces", "даёт фигурам больше простора", "dá mais espaço às peças", "मोहरों को ज़्यादा जगह देता है", "memberi buah lebih banyak ruang gerak", "nagbibigay ng mas malawak na galaw sa mga piyesa") : L("makes the pieces more active", "taşları daha aktif hale getirir", "activa las piezas", "macht die Figuren aktiver", "rend les pièces plus actives", "делает фигуры активнее", "deixa as peças mais ativas", "मोहरों को ज़्यादा सक्रिय करता है", "membuat buah lebih aktif", "nagpapaaktibo sa mga piyesa"))
                              : (i == 0 ? L("leaves the pieces passive", "taşları pasif bırakır", "deja las piezas pasivas", "lässt die Figuren passiv", "laisse les pièces passives", "оставляет фигуры пассивными", "deixa as peças passivas", "मोहरों को निष्क्रिय छोड़ देता है", "membiarkan buah tetap pasif", "nag-iiwan sa mga piyesa na pasibo") : L("hems in its own pieces", "kendi taşlarının hareketini kısıtlar", "limita las propias piezas", "schränkt die eigenen Figuren ein", "gêne ses propres pièces", "стесняет свои фигуры", "restringe as próprias peças", "अपने ही मोहरों को बंद कर देता है", "mengurung buahnya sendiri", "kumukulong sa sarili nitong mga piyesa")), !up, false});
        }
        else if (k == "pieces") out.push_back({up ? L("improves the piece placement", "taşların yerleşimini iyileştirir", "mejora la colocación de las piezas", "verbessert die Figurenstellung", "améliore le placement des pièces", "улучшает расстановку фигур", "melhora a colocação das peças", "मोहरों की जगह बेहतर करता है", "memperbaiki penempatan buah", "nagpapaganda ng puwesto ng mga piyesa") : L("worsens the piece placement", "taşların yerleşimini kötüleştirir", "empeora la colocación de las piezas", "verschlechtert die Figurenstellung", "dégrade le placement des pièces", "ухудшает расстановку фигур", "piora a colocação das peças", "मोहरों की जगह ख़राब करता है", "memperburuk penempatan buah", "nagpapasama ng puwesto ng mga piyesa"), !up, false});
        else if (k == "space") out.push_back({up ? L("gains space", "alan kazanır", "gana espacio", "gewinnt Raum", "gagne de l'espace", "выигрывает пространство", "ganha espaço", "जगह हासिल करता है", "merebut ruang", "nakakakuha ng espasyo") : L("gives up space", "alan kaybeder", "cede espacio", "gibt Raum auf", "cède de l'espace", "уступает пространство", "cede espaço", "जगह छोड़ देता है", "melepas ruang", "nagbibigay ng espasyo sa kalaban"), !up, false});
        if (out.size() > n0) out.back().contrast = contrast;
    }
    return out;
}

// The move as the subject of the clauses that follow: "12.Nf3 " and, in Filipino, "12.Nf3 ay "
std::string lead(const std::string& move) { return move + (g_l == FIL ? " ay " : " "); }

std::string sentence(const std::string& subject, const std::vector<std::string>& clauses) {
    if (clauses.empty()) return "";
    return lead(subject) + join_list(clauses) + ".";
}

} // namespace

// ---------------------------------------------------------------- move commentary

// ---------------------------------------------------------------- why not the played move? Follows the played line
// (the move and the engine's reply) and the engine's best line to their last quiet point and compares them, first by
// material and then, if that is equal, by evaluation terms. The result is one sentence that names both lines and
// shows what the played move gives away.

// Where a line can be judged: the last ply after which the next move of the line is not a capture or promotion, the
// side to move is not in check and, at the end of the line, no capture that wins material is left
struct QuietEnd { bool ok = false; size_t plies = 0; int delta = 0; int net[PIECE_TYPE_NB] = {}; };

// Q_MATERIAL: the first quiet point after the last capture within maxp plies, where the material is settled.
// Q_SHAPE: the first quiet point from `min_plies` on (or the last one before it), for comparing two positions.
enum QuietMode { Q_MATERIAL, Q_SHAPE };
QuietEnd quiet_end(const Position& start, const std::vector<Move>& line, Color side, size_t maxp, QuietMode mode, size_t min_plies = 2) {
    QuietEnd r;
    const size_t n = std::min(line.size(), maxp);
    if (!n) return r;
    Position p = start;
    std::deque<StateInfo> st;
    auto count = [&](const Position& q, int out[PIECE_TYPE_NB]) {
        for (int pt = PAWN; pt <= QUEEN; ++pt) out[pt] = popcount(q.pieces(side, PieceType(pt))) - popcount(q.pieces(~side, PieceType(pt)));
    };
    int c0[PIECE_TYPE_NB] = {};
    count(p, c0);
    const int m0 = material(p, side) - material(p, ~side);
    struct Q { size_t plies; int delta; int net[PIECE_TYPE_NB]; };
    std::vector<Q> quiet;
    size_t last_cap = 0;   // plies up to and including the last capture or promotion
    for (size_t i = 0; i < n; ++i) {
        if (p.is_capture_or_promo(line[i])) last_cap = i + 1;
        st.emplace_back();
        p.do_move(line[i], st.back());
        if (p.in_check()) { if (no_legal_moves(p)) return QuietEnd(); continue; }
        bool q;
        if (i + 1 < line.size()) q = !p.is_capture_or_promo(line[i + 1]);
        else {
            q = true;
            MoveList ml;
            MoveGen::generate_legal(p, ml, true);
            for (Move x : ml) if (p.see(x) > 0) { q = false; break; }
        }
        if (!q || i == 0) continue;
        Q e{i + 1, material(p, side) - material(p, ~side) - m0, {}};
        int ci[PIECE_TYPE_NB] = {};
        count(p, ci);
        for (int pt = PAWN; pt <= QUEEN; ++pt) e.net[pt] = ci[pt] - c0[pt];
        quiet.push_back(e);
    }
    if (quiet.empty()) return r;
    const Q* pick = &quiet.back();
    for (const Q& e : quiet)
        if (mode == Q_MATERIAL ? e.plies >= std::max<size_t>(last_cap, 2) : e.plies >= min_plies) { pick = &e; break; }
    if (mode == Q_MATERIAL && pick->plies < last_cap) return r;   // the line breaks off in the middle of an exchange
    r.ok = true;
    r.plies = pick->plies;
    r.delta = pick->delta;
    std::copy(std::begin(pick->net), std::end(pick->net), std::begin(r.net));
    return r;
}

// "White is down a piece" / "material is level", as the main clause after "After <line>"
std::string material_state(Color us, const QuietEnd& q, bool only) {
    const bool level = std::abs(q.delta) < 80;
    const int sign = q.delta > 0 ? 1 : -1;
    const std::string a = level ? std::string() : amount_words(q.net, sign);
    if (!level && a.empty()) return "";
    const bool up = q.delta > 0;
    const std::string S = side(us);
    switch (g_l) {
        case TR: return level ? std::string("materyal eşittir") : up ? side(us, GEN) + (only ? " yalnızca " : " ") + a + " fazlası vardır" : S + (only ? " yalnızca " : " ") + a + " eksiktir";
        case ES: return level ? std::string("el material está igualado") : S + " tienen " + (only ? "solo " : "") + a + (up ? " de más" : " de menos");
        case DE: return level ? std::string("ist das Material ausgeglichen") : "hat " + S + (only ? " nur " : " ") + a + (up ? " mehr" : " weniger");
        case FR: return level ? std::string("le matériel est égal") : S + " ont " + (only ? "seulement " : "") + a + (up ? " de plus" : " de moins");
        case RU: return level ? std::string("материал равный") : "у " + side(us, GEN) + (only ? " лишь" : "") + " на " + a + (up ? " больше" : " меньше");
        case PT: return level ? std::string("o material está igual") : S + " ficam com " + (only ? "apenas " : "") + a + (up ? " a mais" : " a menos");
        case HI: return level ? std::string("मटीरियल बराबर है") : S + (only ? " सिर्फ़ " : " ") + a + (up ? " आगे है" : " पीछे है");
        case ID: return level ? std::string("materi seimbang") : S + (only ? " hanya " : " ") + (up ? "unggul " : "tertinggal ") + a;
        case FIL: return level ? std::string("pantay ang materyal") : S + " ay " + (up ? "lamang " : "kulang ") + (only ? "lang ng " : "ng ") + a;
        default: return level ? std::string("material is level") : S + " is " + (only ? "only " : "") + (up ? "up " : "down ") + a;
    }
}

// How many times the pieces of the side opposing `us` (no pawns) attack the squares on and around the king of `us`
int king_pressure(const Position& p, Color us) {
    const Square k = p.king_square(us);
    const Bitboard zone = king_attacks_bb(k) | square_bb(k);
    int n = 0;
    for (Bitboard b = p.pieces(~us) & ~p.pieces(KING) & ~p.pieces(PAWN); b; ) n += popcount(attacks_of(p, pop_lsb(b), p.pieces()) & zone);
    return n;
}

static bool bishop_pair_only(const Position& pos, Color c);
std::string compare_lines(const Position& pos, Move m, const std::vector<Move>& reply, const std::vector<Move>& best, int fm, Color us, Phrases& ph) {
    std::vector<Move> played{m};
    played.insert(played.end(), reply.begin(), reply.end());
    const QuietEnd mp = quiet_end(pos, played, us, 8, Q_MATERIAL), mb = quiet_end(pos, best, us, 8, Q_MATERIAL);
    if (!mp.ok || !mb.ok) return "";
    // read both lines to the same depth, so that one does not stop before a capture the other shows
    const size_t h = std::max(mp.plies, mb.plies);
    const QuietEnd qp = quiet_end(pos, played, us, h + 2, Q_SHAPE, h), qb = quiet_end(pos, best, us, h + 2, Q_SHAPE, h);
    if (!qp.ok || !qb.ok || qp.plies + 1 < h || qb.plies + 1 < h) return "";
    const std::string pl = line_san(pos, fm, played, qp.plies), bl = line_san(pos, fm, best, qb.plies);

    // 1) material
    if (qb.delta - qp.delta >= 150 || (qb.delta - qp.delta >= 80 && std::abs(qb.delta) < 80 && qp.delta <= -80)) {
        const bool only_p = qp.delta >= 80, only_b = qb.delta <= -80;
        const std::string sp = material_state(us, qp, only_p), sb = material_state(us, qb, only_b);
        if (sp.empty() || sb.empty() || sp == sb) return "";
        switch (g_l) {
            case TR: return pl + " sonrasında " + sp + "; " + bl + " ile ise " + sb + ".";
            case ES: return "Tras " + pl + ", " + sp + ", mientras que tras " + bl + ", " + sb + ".";
            case DE: return "Nach " + pl + " " + sp + "; nach " + bl + " " + sb + ".";
            case FR: return "Après " + pl + ", " + sp + ", alors qu'après " + bl + ", " + sb + ".";
            case RU: return "После " + pl + " " + sp + ", а после " + bl + " " + sb + ".";
            case PT: return "Depois de " + pl + ", " + sp + ", enquanto depois de " + bl + ", " + sb + ".";
            case HI: return pl + " के बाद " + sp + ", जबकि " + bl + " के बाद " + sb + ".";
            case ID: return "Setelah " + pl + " " + sp + ", sedangkan setelah " + bl + " " + sb + ".";
            case FIL: return "Pagkatapos ng " + pl + ", " + sp + "; pagkatapos naman ng " + bl + ", " + sb + ".";
            default: return "After " + pl + " " + sp + ", while after " + bl + " " + sb + ".";
        }
    }
    if (std::abs(qb.delta - qp.delta) >= 80) return "";

    // 2) same material: compare the evaluation terms of the two end positions and keep only what is worse for us
    const QuietEnd sp = quiet_end(pos, played, us, 6, Q_SHAPE, 4), sb = quiet_end(pos, best, us, 6, Q_SHAPE, 4);
    if (!sp.ok || !sb.ok || std::abs(sp.delta - sb.delta) >= 80) return "";
    const std::string spl = line_san(pos, fm, played, sp.plies), sbl = line_san(pos, fm, best, sb.plies);
    Position pb = pos, pp = pos;
    std::deque<StateInfo> st;
    for (size_t i = 0; i < sb.plies; ++i) { st.emplace_back(); pb.do_move(best[i], st.back()); }
    for (size_t i = 0; i < sp.plies; ++i) { st.emplace_back(); pp.do_move(played[i], st.back()); }
    auto pc = positional_changes(pb, pp, us, ph);
    pc.erase(std::remove_if(pc.begin(), pc.end(), [&](const Change& c) {
        return !c.negative || (c.king && king_pressure(pp, us) <= king_pressure(pb, us));
    }), pc.end());
    // the played line gives up the bishop pair, the better line keeps it
    if (bishop_pair_only(pb, us) && !bishop_pair_only(pp, us))
        pc.push_back({L("gives up the bishop pair", "fil çiftini bırakır", "cede la pareja de alfiles", "gibt das Läuferpaar ab",
                        "cède la paire de fous", "отдаёт преимущество двух слонов", "cede o par de bispos", "ऊँटों की जोड़ी छोड़ देता है", "melepas sepasang gajah", "bumibitaw sa bishop pair"), true, false, true});
    if (pc.empty()) return "";
    std::vector<std::string> txt;
    for (auto& c : pc) txt.push_back(c.text);
    const std::string cl = join_list(txt);
    switch (g_l) {
        case TR: return sbl + " devamıyla karşılaştırıldığında " + spl + " devamı " + cl + ".";
        case ES: return "Frente a " + sbl + ", la línea " + spl + " " + cl + ".";
        case DE: return "Die Folge " + spl + " " + cl + ", verglichen mit " + sbl + ".";
        case FR: return "Par rapport à " + sbl + ", la suite " + spl + " " + cl + ".";
        case RU: return "По сравнению с " + sbl + " продолжение " + spl + " " + cl + ".";
        case PT: return "Comparada com " + sbl + ", a linha " + spl + " " + cl + ".";
        case HI: return sbl + " की तुलना में " + spl + " " + cl + ".";
        case ID: return "Dibandingkan dengan " + sbl + ", varian " + spl + " " + cl + ".";
        case FIL: return "Kumpara sa " + sbl + ", ang linyang " + spl + " ay " + cl + ".";
        default: return "Compared with " + sbl + ", the line " + spl + " " + cl + ".";
    }
}

// The motif of a winning line as a separate clause ("14...Bxf3 takes the knight, which guarded h4."), empty when
// there is none. `win` is the index of the move that wins the material or mates. `first_said`: the text already says
// what the first move of the line attacks.
std::string motif_words(const Position& start, int fm, const std::vector<Move>& line, size_t win, bool mate, bool first_said = false) {
    const Motif::Found f = Motif::find(start, line, win, mate);
    if (f.id == Motif::NONE) return "";
    // the first move of the line already has its own clause ("forks the king and the rook")
    if (first_said && f.ply <= 1 && (f.id == Motif::FORK || f.id == Motif::DISCOVERY || f.id == Motif::SKEWER)) return "";
    switch (f.id) {
        case Motif::MATE_SMOTHERED: return L("The line ends in a smothered mate.", "Varyant boğmaca matla biter.", "La línea acaba en mate de la coz.", "Am Ende steht ein ersticktes Matt.", "La ligne finit par un mat étouffé.", "Вариант заканчивается спёртым матом.", "A linha termina em mate sufocado.", "यह लाइन दमघोंटू मात पर ख़त्म होती है.", "Varian ini berakhir dengan mat tercekik.", "Nagtatapos ang linya sa smothered mate.");
        case Motif::MATE_BACK_RANK: return L("The line ends in a back-rank mate.", "Varyant arka yatay matıyla biter.", "La línea acaba en mate del pasillo.", "Am Ende steht ein Grundreihenmatt.", "La ligne finit par un mat du couloir.", "Вариант заканчивается матом на последней горизонтали.", "A linha termina em mate do corredor.", "यह लाइन पिछली पंक्ति की मात पर ख़त्म होती है.", "Varian ini berakhir dengan mat baris belakang.", "Nagtatapos ang linya sa back-rank mate.");
        case Motif::MATE_ANASTASIA: return L("The line ends in Anastasia's mate.", "Varyant Anastasia matıyla biter.", "La línea acaba en mate de Anastasia.", "Am Ende steht Anastasias Matt.", "La ligne finit par le mat d'Anastasie.", "Вариант заканчивается матом Анастасии.", "A linha termina em mate de Anastasia.", "यह लाइन अनास्तासिया की मात पर ख़त्म होती है.", "Varian ini berakhir dengan mat Anastasia.", "Nagtatapos ang linya sa mate ni Anastasia.");
        case Motif::MATE_ARABIAN: return L("The line ends in an Arabian mate.", "Varyant Arap matıyla biter.", "La línea acaba en mate árabe.", "Am Ende steht ein Arabisches Matt.", "La ligne finit par un mat arabe.", "Вариант заканчивается арабским матом.", "A linha termina em mate árabe.", "यह लाइन अरबी मात पर ख़त्म होती है.", "Varian ini berakhir dengan mat Arab.", "Nagtatapos ang linya sa Arabian mate.");
        case Motif::MATE_HOOK: return L("The line ends in a hook mate.", "Varyant kanca matıyla biter.", "La línea acaba en mate del gancho.", "Am Ende steht ein Hakenmatt.", "La ligne finit par un mat du crochet.", "Вариант заканчивается матом крюком.", "A linha termina em mate do gancho.", "यह लाइन हुक मात पर ख़त्म होती है.", "Varian ini berakhir dengan mat kait.", "Nagtatapos ang linya sa hook mate.");
        case Motif::MATE_BODEN: return L("The line ends in Boden's mate.", "Varyant Boden matıyla biter.", "La línea acaba en mate de Boden.", "Am Ende steht Bodens Matt.", "La ligne finit par le mat de Boden.", "Вариант заканчивается матом Бодена.", "A linha termina em mate de Boden.", "यह लाइन बोडेन की मात पर ख़त्म होती है.", "Varian ini berakhir dengan mat Boden.", "Nagtatapos ang linya sa mate ni Boden.");
        case Motif::MATE_DOUBLE_BISHOP: return L("The line ends in mate by the two bishops.", "Varyant iki filin verdiği matla biter.", "La línea acaba en mate de los dos alfiles.", "Am Ende setzen die beiden Läufer matt.", "La ligne finit par un mat des deux fous.", "Вариант заканчивается матом двумя слонами.", "A linha termina em mate dos dois bispos.", "यह लाइन दो ऊँटों की मात पर ख़त्म होती है.", "Varian ini berakhir dengan mat dua gajah.", "Nagtatapos ang linya sa mate ng dalawang bishop.");
        case Motif::MATE_DOVETAIL: return L("The line ends in a dovetail mate.", "Varyant kırlangıç kuyruğu matıyla biter.", "La línea acaba en mate cola de milano.", "Am Ende steht ein Schwalbenschwanzmatt.", "La ligne finit par un mat en queue d'aronde.", "Вариант заканчивается матом «ласточкин хвост».", "A linha termina em mate rabo de andorinha.", "यह लाइन डवटेल मात पर ख़त्म होती है.", "Varian ini berakhir dengan mat ekor merpati.", "Nagtatapos ang linya sa dovetail mate.");
        default: break;
    }
    std::string m, next;
    {
        Position p = start;
        std::deque<StateInfo> st;
        for (size_t i = 0; i <= f.next; ++i) {
            if (i == f.ply) m = strip_check(numbered(p, line[i], fm, true));
            if (i == f.next) next = numbered(p, line[i], fm, true);
            if (p.side_to_move() == BLACK) ++fm;
            st.emplace_back();
            p.do_move(line[i], st.back());
        }
    }
    const std::string y = sq(f.target), x = f.square == SQ_NONE ? std::string() : sq(f.square);
    const PieceType d = f.piece, d2 = f.piece2;
    switch (f.id) {
        case Motif::REMOVE_DEFENDER: switch (g_l) {
            case TR: return m + ", " + y + " karesini koruyan " + pn(d, ACC) + " alır.";
            case ES: return m + " captura " + art(d) + ", que defendía " + y + ".";
            case DE: return m + " schlägt " + art(d, ACC) + (fem(d) ? ", die " : ", der ") + y + " deckte.";
            case FR: return m + " prend " + art(d) + ", qui défendait " + y + ".";
            case RU: return m + " забирает " + art(d, ACC) + (fem(d) ? ", которая" : ", который") + " защищал" + (fem(d) ? "а " : " ") + y + ".";
            case PT: return m + " captura " + art(d) + ", que defendia " + y + ".";
            case HI: return m + " उस " + hn(d, 1) + " को ले लेता है जो " + y + " की रक्षा कर रहा था.";
            case ID: return m + " memukul " + piece_name(d) + ", yang menjaga " + y + ".";
            case FIL: return m + " ay kumakain ng " + piece_name(d) + ", na nagbabantay sa " + y + ".";
            default: return m + " takes the " + piece_name(d) + ", which guarded " + y + ".";
        }
        case Motif::DEFLECTION: switch (g_l) {
            case TR: return m + ", " + pn(d, ACC) + " " + y + " savunmasından uzaklaştırır.";
            case ES: return m + " aparta " + art(d) + " de la defensa de " + y + ".";
            case DE: return m + " lenkt " + art(d, ACC) + " von der Deckung von " + y + " ab.";
            case FR: return m + " détourne " + art(d) + " de la défense de " + y + ".";
            case RU: return m + " отвлекает " + art(d, ACC) + " от защиты " + y + ".";
            case PT: return m + " desvia " + art(d) + " da defesa de " + y + ".";
            case HI: return m + " " + hn(d, 1) + " को " + y + " की रक्षा से दूर खींच लेता है.";
            case ID: return m + " menarik " + piece_name(d) + " menjauh dari pertahanan " + y + ".";
            case FIL: return m + " ay humihila sa " + piece_name(d) + " palayo sa depensa ng " + y + ".";
            default: return m + " draws the " + piece_name(d) + " away from the defence of " + y + ".";
        }
        case Motif::ATTRACTION: switch (g_l) {
            case TR: return m + ", " + next + " için " + pn(d, ACC) + " " + x + " karesine çeker.";
            case ES: return m + " atrae " + (d == KING ? std::string("al rey") : art(d)) + " a " + x + " para " + next + ".";
            case DE: return m + " lockt " + art(d, ACC) + " nach " + x + ", dann folgt " + next + ".";
            case FR: return m + " attire " + art(d) + " en " + x + " pour " + next + ".";
            case RU: return m + " заманивает " + art(d, ACC) + " на " + x + ", и следует " + next + ".";
            case PT: return m + " atrai " + art(d) + " para " + x + ", e segue " + next + ".";
            case HI: return m + " " + hn(d, 1) + " को " + x + " पर खींच लाता है, ताकि " + next + " हो सके.";
            case ID: return m + " memancing " + piece_name(d) + " ke " + x + " untuk " + next + ".";
            case FIL: return m + " ay umaakit sa " + piece_name(d) + " papunta sa " + x + " para sa " + next + ".";
            default: return m + " draws the " + piece_name(d) + " to " + x + " for " + next + ".";
        }
        case Motif::INTERFERENCE: switch (g_l) {
            case TR: return m + ", " + x + " karesindeki " + pn(d, GEN) + " " + y + " ile bağlantısını keser.";
            case ES: return m + " corta la línea entre " + art(d) + " de " + x + " y " + y + ".";
            case DE: return m + " unterbricht die Linie zwischen " + art(d, DAT) + " auf " + x + " und " + y + ".";
            case FR: return m + " coupe la ligne entre " + art(d) + " en " + x + " et " + y + ".";
            case RU: return m + " перекрывает линию между " + art(d, INS) + " на " + x + " и " + y + ".";
            case PT: return m + " corta a linha entre " + art(d) + " em " + x + " e " + y + ".";
            case HI: return m + " " + x + " के " + hn(d, 1) + " का " + y + " से रास्ता काट देता है.";
            case ID: return m + " memotong " + piece_name(d) + " di " + x + " dari " + y + ".";
            case FIL: return m + " ay pumuputol sa " + piece_name(d) + " sa " + x + " mula sa " + y + ".";
            default: return m + " cuts the " + piece_name(d) + " on " + x + " off from " + y + ".";
        }
        case Motif::INTERMEZZO: switch (g_l) {
            case TR: return m + " bir ara hamledir; " + y + " karesindeki alış ondan sonra gelir.";
            case ES: return m + " es una jugada intermedia; la captura en " + y + " llega después.";
            case DE: return m + " ist ein Zwischenzug, erst danach wird auf " + y + " geschlagen.";
            case FR: return m + " est un coup intermédiaire ; la prise en " + y + " vient ensuite.";
            case RU: return m + " — промежуточный ход, взятие на " + y + " следует потом.";
            case PT: return m + " é um lance intermediário; a captura em " + y + " vem depois.";
            case HI: return m + " बीच की चाल है; " + y + " पर मार उसके बाद होती है.";
            case ID: return m + " adalah langkah sela; pemukulan di " + y + " menyusul sesudahnya.";
            case FIL: return m + " ay in-between move; susunod pa lang ang kain sa " + y + ".";
            default: return m + " is an in-between move; the capture on " + y + " comes after it.";
        }
        case Motif::DISCOVERY: switch (g_l) {
            case TR: return m + ", " + x + " karesindeki " + pn(d, GEN) + " " + y + " yolunu açar.";
            case ES: return m + " abre la línea " + art(d, GEN) + " de " + x + " hacia " + y + ".";
            case DE: return m + " öffnet " + art(d, DAT) + " auf " + x + " die Linie nach " + y + ".";
            case FR: return m + " ouvre la ligne " + art(d, GEN) + " en " + x + " vers " + y + ".";
            case RU: return m + " открывает линию " + art(d, GEN) + " с " + x + " на " + y + ".";
            case PT: return m + " abre a linha " + art(d, GEN) + " em " + x + " até " + y + ".";
            case HI: return m + " " + x + " के " + hn(d, 1) + " के लिए " + y + " तक का रास्ता खोल देता है.";
            case ID: return m + " membuka garis " + piece_name(d) + " di " + x + " menuju " + y + ".";
            case FIL: return m + " ay nagbubukas ng linya ng " + piece_name(d) + " sa " + x + " papunta sa " + y + ".";
            default: return m + " opens the line of the " + piece_name(d) + " on " + x + " to " + y + ".";
        }
        case Motif::CLEARANCE: switch (g_l) {
            case TR: return m + ", " + next + " için " + x + " karesini boşaltır.";
            case ES: return m + " despeja " + x + " para " + next + ".";
            case DE: return m + " räumt " + x + " für " + next + ".";
            case FR: return m + " libère " + x + " pour " + next + ".";
            case RU: return m + " освобождает " + x + " для " + next + ".";
            case PT: return m + " libera " + x + " para " + next + ".";
            case HI: return m + " " + next + " के लिए " + x + " ख़ाली करता है.";
            case ID: return m + " mengosongkan " + x + " untuk " + next + ".";
            case FIL: return m + " ay nagbabakante ng " + x + " para sa " + next + ".";
            default: return m + " clears " + x + " for " + next + ".";
        }
        case Motif::SKEWER: switch (g_l) {
            case TR: return m + " " + pn(d, DAT) + " saldırır, arkasında " + pn(d2) + " vardır.";
            case ES: return m + " ataca " + art(d, DAT) + ", con " + art(d2) + " detrás.";
            case DE: return m + " greift " + art(d, ACC) + " an, dahinter steht " + art(d2) + ".";
            case FR: return m + " attaque " + art(d) + ", avec " + art(d2) + " derrière.";
            case RU: return m + " нападает на " + art(d, ACC) + ", а за " + (fem(d) ? "ней" : "ним") + " стоит " + art(d2) + ".";
            case PT: return m + " ataca " + art(d) + ", com " + art(d2) + " atrás.";
            case HI: return m + " " + hn(d, 1) + " पर हमला करता है, जिसके पीछे " + hn(d2, 0) + " है.";
            case ID: return m + " menyerang " + piece_name(d) + " dengan " + piece_name(d2) + " di belakangnya.";
            case FIL: return m + " ay umaatake sa " + piece_name(d) + " na may " + piece_name(d2) + " sa likod nito.";
            default: return m + " attacks the " + piece_name(d) + " with the " + piece_name(d2) + " behind it.";
        }
        case Motif::FORK: switch (g_l) {
            case TR: return m + " aynı anda " + pn(d, DAT) + " ve " + pn(d2, DAT) + " saldırır.";
            case ES: return m + " ataca a la vez " + art(d, DAT) + " y " + art(d2, DAT) + ".";
            case DE: return m + " greift gleichzeitig " + art(d, ACC) + " und " + art(d2, ACC) + " an.";
            case FR: return m + " attaque à la fois " + art(d) + " et " + art(d2) + ".";
            case RU: return m + " нападает одновременно на " + art(d, ACC) + " и " + art(d2, ACC) + ".";
            case PT: return m + " ataca ao mesmo tempo " + art(d) + " e " + art(d2) + ".";
            case HI: return m + " " + hn(d, 1) + " और " + hn(d2, 1) + " पर फ़ोर्क लगाता है.";
            case ID: return m + " menggarpu " + piece_name(d) + " dan " + piece_name(d2) + ".";
            case FIL: return m + " ay nagfo-fork sa " + piece_name(d) + " at " + piece_name(d2) + ".";
            default: return m + " forks the " + piece_name(d) + " and the " + piece_name(d2) + ".";
        }
        default: return "";
    }
}

// The same clause, ready to be joined to the sentence `said` that shows the line ("..., and White wins a rook; 19.Bb5
// opens ..."). `said` loses its full stop. Empty when the result would be too long for the app's text box.
std::string motif_after(const std::string& said, const Position& start, int fm, const std::vector<Move>& line, const LineMaterial& lm, bool first_said = false) {
    if (!lm.settle || lm.settle > line.size()) return "";
    std::string w = motif_words(start, fm, line, lm.settle - 1, lm.mate, first_said);
    if (w.empty() || said.empty() || said.back() != '.') return "";
    size_t n = 1;
    for (unsigned char c : said + w) n += (c & 0xC0) != 0x80;
    if (n > 230) return "";
    // lower-case the first word ("The line ..." -> "the line ...", "Вариант ..." -> "вариант ..."); the other clauses
    // start with a move number
    if (static_cast<unsigned char>(w[0]) < 0x80) w[0] = char(std::tolower(static_cast<unsigned char>(w[0])));
    else if (w.rfind("В", 0) == 0) w = "в" + w.substr(std::string("В").size());
    return (g_l == FR ? " ; " : "; ") + w;
}

// The tempting capture. The played move is good, but a capture that wins material by static exchange was there too.
// It is mentioned only when the material search (Refute) refutes it and, if it is also the engine's second choice,
// when its score is at least 5% of win chance worse.
// "7.fxg5 does not work: after ..., White has lost a pawn." / "... runs into mate: ...". `full` is the move followed
// by the refutation `r`. Empty when the loss has no short name. `was`: rsengine wanted the move a turn earlier, so
// "does not work" becomes "no longer works".
std::string say_why_not(const Position& pos, Move c, const std::vector<Move>& full, const Refute::Result& r, int fm, Color us, bool was = false) {
    const std::string cs = numbered(pos, c, fm, true), line = line_san(pos, fm, full, full.size());
    if (r.mate) {
        switch (g_l) {
            case TR: return cs + " mata gider: " + line + ".";
            case ES: return cs + " lleva al mate: " + line + ".";
            case DE: return cs + " führt ins Matt: " + line + ".";
            case FR: return cs + " mène au mat : " + line + ".";
            case RU: return cs + " ведёт к мату: " + line + ".";
            case PT: return cs + " leva ao mate: " + line + ".";
            case HI: return cs + " पर मात मिलती है: " + line + ".";
            case ID: return cs + " berujung mat: " + line + ".";
            case FIL: return cs + " ay nauuwi sa mate: " + line + ".";
            default: return cs + " runs into mate: " + line + ".";
        }
    }
    const std::string mw = gain_words(pos, full, ~us, r.loss, full.size());
    if (mw.empty()) return "";
    if (was)
        switch (g_l) {
            case TR: return cs + " artık olmaz: " + line + " sonrasında " + side(us) + " " + mw + " kaybetmiş olur.";
            case ES: return cs + " ya no funciona: tras " + line + ", " + side(us) + " han perdido " + mw + ".";
            case DE: return cs + " funktioniert nicht mehr: Nach " + line + " hat " + side(us) + " " + mw + " verloren.";
            case FR: return cs + " ne marche plus : après " + line + ", " + side(us) + " ont perdu " + mw + ".";
            case RU: return cs + " больше не проходит: после " + line + " " + side(us) + " теряют " + mw + ".";
            case PT: return cs + " não funciona mais: depois de " + line + ", " + side(us) + " perderam " + mw + ".";
            case HI: return cs + " अब काम नहीं करता: " + line + " के बाद " + side_name(us) + " " + mw + " गँवा चुका है.";
            case ID: return cs + " tidak lagi berhasil: setelah " + line + ", " + side_name(us) + " kehilangan " + mw + ".";
            case FIL: return cs + " ay hindi na gumagana: pagkatapos ng " + line + ", nawalan ang " + side_name(us) + " ng " + mw + ".";
            default: return cs + " no longer works: after " + line + ", " + side_name(us) + " has lost " + mw + ".";
        }
    switch (g_l) {
        case TR: return cs + " olmaz: " + line + " sonrasında " + side(us) + " " + mw + " kaybetmiş olur.";
        case ES: return cs + " no funciona: tras " + line + ", " + side(us) + " han perdido " + mw + ".";
        case DE: return cs + " funktioniert nicht: Nach " + line + " hat " + side(us) + " " + mw + " verloren.";
        case FR: return cs + " ne marche pas : après " + line + ", " + side(us) + " ont perdu " + mw + ".";
        case RU: return cs + " не проходит: после " + line + " " + side(us) + " теряют " + mw + ".";
        case PT: return cs + " não funciona: depois de " + line + ", " + side(us) + " perderam " + mw + ".";
        case HI: return cs + " काम नहीं करता: " + line + " के बाद " + side_name(us) + " " + mw + " गँवा चुका है.";
        case ID: return cs + " tidak berhasil: setelah " + line + ", " + side_name(us) + " kehilangan " + mw + ".";
        case FIL: return cs + " ay hindi gumagana: pagkatapos ng " + line + ", nawalan ang " + side_name(us) + " ng " + mw + ".";
        default: return cs + " does not work: after " + line + ", " + side_name(us) + " has lost " + mw + ".";
    }
}

std::string why_not_capture(const Position& pos, Move m, const std::vector<Move>& best, const MoveInput& inp, int fm, Color us) {
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    std::vector<std::pair<int, Move>> cand;
    const int played_see = pos.is_capture(m) ? std::max(0, pos.see(m)) : 0;
    for (int i = 0; i < ml.size(); ++i) {
        const Move c = ml[i];
        if (c == m || (!best.empty() && c == best[0]) || !pos.is_capture(c) || c.type_of() == PROMOTION) continue;
        // tempting means that it wins more by static exchange than the played move
        const int g = pos.see(c);
        if (g >= 80 && g > played_see) cand.push_back({g, c});
    }
    std::sort(cand.begin(), cand.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (cand.empty()) return "";
    const int before_diff = material(pos, us) - material(pos, ~us);
    // what the played move keeps, measured with the same search
    Position pm = pos;
    StateInfo sm;
    pm.do_move(m, sm);
    bool ok = false;
    const int baseline = Refute::outcome(pm, ok);
    if (!ok) return "";
    for (size_t k = 0; k < cand.size() && k < 2; ++k) {
        const Move c = cand[k].second;
        if (!inp.alt.empty() && parse(pos, inp.alt) == c) {
            if (!inp.before.known || !inp.alt_score.known || win_chance(inp.before) - win_chance(inp.alt_score) < 0.05) continue;
        }
        Position pc = pos;
        StateInfo sc;
        pc.do_move(c, sc);
        const Refute::Result r = Refute::refute(pc, before_diff, baseline);
        if (!r.found) continue;
        std::vector<Move> full{c};
        full.insert(full.end(), r.line.begin(), r.line.end());
        if (full.size() > 6) continue;   // too long to be a short reason
        const std::string t = say_why_not(pos, c, full, r, fm, us);
        if (!t.empty()) return t;
    }
    return "";
}

// The same question for a tempting move that takes nothing: a check, or an attack on a piece that is unguarded or
// worth more than the attacker. The move must look sound (the exchange on its square loses nothing) and must lose at
// least two pawns to a forced line. The loss must also come from the move itself. When the opponent already threatens
// to win material, every move that ignores the threat fails, and in the middle of an exchange any quiet move loses a
// piece; naming one says nothing in either case.
std::string why_not_quiet(const Position& pos, Move m, const std::vector<Move>& best, const MoveInput& inp, int fm, Color us) {
    if (pos.in_check() || pos.is_capture(m)) return "";
    const Color them = ~us;
    // what could the opponent take if this side passed? The material search gives up in open positions, so the
    // exchange count is used as well
    {
        Position q = pos;
        StateInfo sn;
        q.do_null_move(sn);
        if (best_winning_capture(q).is_ok()) return "";
    }
    std::vector<std::pair<int, Move>> cand;
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (int i = 0; i < ml.size(); ++i) {
        const Move c = ml[i];
        if (c == m || (!best.empty() && c == best[0]) || pos.is_capture(c) || c.type_of() == PROMOTION || c.type_of() == CASTLING) continue;
        // the same square reached by a different piece, or the engine's second choice, is no contrast
        if (c.to_sq() == m.to_sq() || (!inp.alt.empty() && parse(pos, inp.alt) == c)) continue;
        if (pos.see(c) < 0) continue;
        Position p = pos;
        StateInfo st;
        p.do_move(c, st);
        int v = p.in_check() ? 2000 : 0;
        const PieceType pt = type_of(p.piece_on(c.to_sq()));
        const Bitboard now = attacks_of(p, c.to_sq(), p.pieces()) & p.pieces(them) & ~p.pieces(PAWN) & ~p.pieces(KING);
        const Bitboard old = attacks_of(pos, c.from_sq(), pos.pieces());
        for (Bitboard b = now & ~old; b; ) {
            const Square s = pop_lsb(b);
            const int val = VAL[type_of(p.piece_on(s))];
            if (val >= VAL[pt] + 100 || !(p.attackers_to(s) & p.pieces(them))) v = std::max(v, val + (p.in_check() ? 2000 : 0));
        }
        if (v) cand.push_back({v, c});
    }
    if (cand.empty()) return "";
    const Facts::Threat t = Facts::threat_of(pos, them);
    if (t.found) return "";
    std::stable_sort(cand.begin(), cand.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const int before_diff = material(pos, us) - material(pos, them);
    Position pm = pos;
    StateInfo sm;
    pm.do_move(m, sm);
    bool ok = false;
    const int baseline = Refute::outcome(pm, ok);
    if (!ok) return "";
    for (size_t k = 0; k < cand.size() && k < 2; ++k) {
        const Move c = cand[k].second;
        Position pc = pos;
        StateInfo sc;
        pc.do_move(c, sc);
        const Refute::Result r = Refute::refute(pc, before_diff, baseline, 200);
        if (!r.found) continue;
        std::vector<Move> full{c};
        full.insert(full.end(), r.line.begin(), r.line.end());
        if (full.size() > 6) continue;
        const std::string s = say_why_not(pos, c, full, r, fm, us);
        if (!s.empty()) return s;
    }
    return "";
}

// Does the opponent already threaten to win something (by the exchange count, or by the material search after a
// pass)? Then every move that ignores the threat fails, and naming one of them says nothing about that move.
bool under_threat(const Position& pos) {
    if (pos.in_check()) return true;
    Position q = pos;
    StateInfo sn;
    q.do_null_move(sn);
    return best_winning_capture(q).is_ok() || Facts::threat_of(pos, ~pos.side_to_move()).found;
}

// "Why not" for the engine's own second and third lines, where the line itself shows what goes wrong. It must lose
// material (or get mated) that the played move does not lose, and cost at least 10% of win chance.
std::string why_not_line(const Position& pos, Move m, const std::vector<Move>& played_line, const std::vector<Move>& best, const MoveInput& inp, int fm, Color us) {
    if (!inp.before.known || inp.more.empty() || pos.is_capture(m) || under_threat(pos)) return "";
    const LineMaterial mine = line_material(pos, played_line, ~us, 8);
    if (mine.mate || mine.delta > 0) return "";
    for (size_t k = 0; k < inp.more.size() && k < inp.more_scores.size(); ++k) {
        const Score& sc = inp.more_scores[k];
        const std::vector<Move> line = parse_line(pos, inp.more[k]);
        if (!sc.known || line.size() < 2 || line[0] == m || (!best.empty() && line[0] == best[0])) continue;
        if (win_chance(inp.before) - win_chance(sc) < 0.10) continue;
        if (pos.see(line[0]) < 0) continue;   // it gives a piece away on the spot; nobody needs that explained
        const bool mated = sc.mate && sc.v < 0;
        const LineMaterial lm = line_material(pos, line, ~us, mated ? 2 * size_t(-sc.v) : 6);
        if (mated ? !lm.mate : lm.delta < 80) continue;
        if (!lm.settle || lm.settle > line.size() || lm.settle > 6) continue;
        Refute::Result r;
        r.found = true; r.mate = mated; r.loss = lm.delta;
        const std::string t = say_why_not(pos, line[0], std::vector<Move>(line.begin(), line.begin() + long(lm.settle)), r, fm, us);
        if (!t.empty()) return t;
    }
    return "";
}

// "Why not" for the move rsengine wanted a turn earlier (MoveInput::was): still legal, no longer its choice, and
// refuted by the material search. Silent when the opponent threatens to win something anyway, because the threat is
// then the reason.
std::string why_not_was(const Position& pos, Move m, const std::vector<Move>& best, const MoveInput& inp, int fm, Color us) {
    if (inp.was.empty() || pos.is_capture(m)) return "";   // in the middle of an exchange any other move loses a piece
    const Move c = parse(pos, inp.was);
    if (!c.is_ok() || c == m || (!best.empty() && c == best[0]) || c.to_sq() == m.to_sq() || c.type_of() == PROMOTION || c.type_of() == CASTLING) return "";
    if (pos.see(c) < 0 || under_threat(pos)) return "";   // a move that gives a piece away on the spot needs no
                                                          // explanation
    Position pm = pos, pc = pos;
    StateInfo sm, sc;
    pm.do_move(m, sm);
    bool ok = false;
    const int baseline = Refute::outcome(pm, ok);
    if (!ok) return "";
    pc.do_move(c, sc);
    const Refute::Result r = Refute::refute(pc, material(pos, us) - material(pos, ~us), baseline);
    if (!r.found) return "";
    std::vector<Move> full{c};
    full.insert(full.end(), r.line.begin(), r.line.end());
    return full.size() > 6 ? std::string() : say_why_not(pos, c, full, r, fm, us, true);
}

static int purpose_prio(const Effects& e);
// A material gain in a line that the engine's score does not confirm: the side would be ahead in material after it, but
// the score is near zero or below, or three pawns below that balance. The material does not stay, or the other side
// has full compensation.
static bool hollow_gain(const Position& pos, Color us, const Score& s, int delta) {
    const int ahead = material(pos, us) - material(pos, ~us) + delta;
    return delta >= 80 && s.known && !s.mate && ((s.v < 40 && ahead >= 80) || s.v < ahead - 300);
}

static constexpr int PRIO_SACRIFICE = 85;   // the weight of the sentence about a sound sacrifice
static std::string explain_move_impl(const MoveInput& in, std::vector<std::pair<std::string, std::string>>* forms, bool* sacrifice = nullptr);
std::string explain_move(const MoveInput& in) { return explain_move_impl(in, nullptr); }

// The comment with every wording of its first clause, the default one first, as (frame, text) pairs. The frame
// encodes the kind of clause, the phrase family and the wording, so the app can tell when two texts open the same
// way. A text with only one wording comes back alone with frame "-".
std::vector<std::pair<std::string, std::string>> explain_move_forms(const MoveInput& in, bool* sacrifice) {
    std::vector<std::pair<std::string, std::string>> f;
    const std::string t = explain_move_impl(in, &f, sacrifice);
    if (f.empty()) f.push_back({"-", t});
    return f;
}

static std::string explain_move_impl(const MoveInput& in, std::vector<std::pair<std::string, std::string>>* forms, bool* sacrifice) {
    Position pos;
    if (!pos.set_fen(in.fen)) return "";
    Move m = parse(pos, in.played);
    if (!m.is_ok()) return "";
    Color us = pos.side_to_move(), them = ~us;
    int fm = fullmove_of(in.fen);
    Phrases ph{pos.key() ^ (uint64_t(m.raw()) << 17)};

    Position after = pos;
    StateInfo st;
    after.do_move(m, st);
    std::string played = numbered(pos, m, fm, true);
    int fm_after = us == BLACK ? fm + 1 : fm;

    std::vector<Move> best = parse_line(pos, in.best);
    std::vector<Move> reply = parse_line(after, in.reply);
    if (reply.empty() && !(after.in_check() && no_legal_moves(after))) {
        // engines print no line when there is only one legal reply: fill in the forced move, and a mate that follows
        // it
        MoveList ml;
        MoveGen::generate_legal(after, ml);
        if (ml.size() == 1) {
            reply.push_back(ml[0]);
            Position p2 = after; StateInfo s2; p2.do_move(ml[0], s2);
            Move mt = mate_in_one(p2);
            if (mt.is_ok()) reply.push_back(mt);
        }
    }
    bool is_best = !best.empty() && best[0] == m;

    Square recap = SQ_NONE;
    if (!in.prev.empty() && in.prev.size() >= 4) {
        Square ps = str_to_square(in.prev.substr(2, 2));
        // The last move must have been a capture: a pawn that changed its file, or a piece that set the fifty-move
        // counter back to zero. 22...Nhf4 23.Bxf4 takes a knight, it does not take it back.
        const Square pf = str_to_square(in.prev.substr(0, 2));
        const bool read = ps != SQ_NONE && pf != SQ_NONE;
        const bool pawn = read && (in.prev.size() > 4 || type_of(pos.piece_on(ps)) == PAWN);
        const bool took = pawn ? file_of(pf) != file_of(ps) : pos.rule50_count() == 0;
        if (read && took && pos.is_capture(m) && m.to_sq() == ps) recap = ps;
    }
    Effects eff = move_effects(pos, m, after, ph, recap);
    // The other wordings of the first clause: run move_effects again with the clause's first phrase call forced to
    // each option. The calls before it are unchanged, so the rest of the text stays the same.
    std::vector<std::pair<std::string, std::string>> lead_alts;   // frame, clause
    if (forms && !eff.good.empty() && eff.lead_to > eff.lead_from && size_t(eff.lead_from) < ph.log.size()) {
        const int at = eff.lead_from + 1;
        const Phrases::Call c = ph.log[size_t(at - 1)];
        for (int k = 0; k < c.n && c.n > 1; ++k) {
            const int j = k == 0 ? c.chosen : (k <= c.chosen ? k - 1 : k);
            Phrases p2{ph.seed};
            p2.force_at = at; p2.force_to = j;
            const Effects e2 = move_effects(pos, m, after, p2, recap);
            if (e2.good.empty() || e2.good_kind[0] != eff.good_kind[0]) continue;
            bool dup = false;
            for (auto& a : lead_alts) if (a.second == e2.good[0]) dup = true;
            if (dup) continue;
            char fr[40];
            std::snprintf(fr, sizeof fr, "%d.%08x.%d", int(eff.good_kind[0]), c.hash, j);
            lead_alts.push_back({fr, e2.good[0]});
        }
        if (lead_alts.size() < 2 || lead_alts[0].second != eff.good[0]) lead_alts.clear();
    }
    // a part of the text that has several wordings, as (frame, text) pairs with the written one first
    struct Slot { std::vector<std::pair<std::string, std::string>> alts; };
    std::vector<Slot> slots;
    if (!lead_alts.empty()) {
        Slot sl;
        for (auto& [fr, clause] : lead_alts) sl.alts.push_back({fr, lead(played) + clause});
        slots.push_back(sl);
    }
    // the sentence just written depends on one phrase call of ph: collect its other wordings by running f again with
    // that call forced
    auto add_slot = [&](const std::string& said, const std::function<std::string(Phrases&)>& f, const char* tag) {
        if (!forms || ph.log.empty()) return;
        const Phrases::Call c = ph.log.back();
        auto frame = [&](int j) { char b[40]; std::snprintf(b, sizeof b, "%s.%08x.%d", tag, c.hash, j); return std::string(b); };
        Slot sl;
        sl.alts.push_back({frame(c.chosen), said});
        for (int j = 0; j < c.n; ++j) {
            if (j == c.chosen) continue;
            Phrases q{ph.seed};
            q.force_at = 1; q.force_to = j;
            const std::string t = f(q);
            bool dup = false;
            for (auto& a : sl.alts) if (a.second == t) dup = true;
            if (!dup && !t.empty()) sl.alts.push_back({frame(j), t});
        }
        if (sl.alts.size() > 1) slots.push_back(sl);
    };
    std::vector<std::string> out;
    std::vector<std::string> motifs;   // the motifs added to the lines above, so that they can be removed again
    auto add_motif = [&](std::string& said, const Position& start, int n, const std::vector<Move>& line, const LineMaterial& lm, bool first_said = false) {
        const std::string w = motif_after(said, start, n, line, lm, first_said);
        if (w.empty()) return;
        said.pop_back();
        said += w;
        motifs.push_back(w);
    };
    // Each sentence gets an importance as it is written, with P() right after the push, and the text keeps the most
    // important ones. If the push did not happen, the importance of the sentence before it stays as it was.
    std::unordered_map<std::string, int> prio_of;
    auto P = [&](int p) { if (!out.empty() && !prio_of.count(out.back())) prio_of[out.back()] = p; };

    if (eff.mate) return played + " " + (X8(ph.pick({"es jaque mate.", "termina la partida con mate."}), ph.pick({"setzt matt.", "beendet die Partie mit Matt."}), ph.pick({"est échec et mat.", "termine la partie par un mat."}), ph.pick({"мат.", "заканчивает партию матом."}), ph.pick({"é xeque-mate.", "encerra a partida com mate."}),
                        ph.pick({"शह-मात है.", "मात के साथ बाज़ी ख़त्म करता है."}),
                        ph.pick({"adalah skakmat.", "mengakhiri partai dengan mat."}),
                        ph.pick({"ay checkmate.", "ay tumatapos sa laro sa mate."})) g_tr ? ph.pick({"mat.", "oyunu matla bitirir."}) : ph.pick({"is checkmate.", "ends the game with mate."}));
    const bool stalemate = !after.in_check() && no_legal_moves(after);
    MoveInput fixed = in;
    if (stalemate) {
        fixed.after = Score{true, false, 0};
        { out.push_back(X8(played + " deja al rey " + colour(them) + " ahogado y la partida termina en tablas.", played + " setzt den " + (them == WHITE ? "weißen" : "schwarzen") + " König patt, die Partie ist remis.", played + " pate le roi " + colour(them) + ", et la partie est nulle.", played + " — пат " + ru_king(them, DAT) + ", ничья.", played + " afoga o rei " + colour(them) + " e a partida termina empatada.",
                        played + " से " + hc(them, 1) + " राजा को स्टेलमेट हो जाता है और बाज़ी ड्रॉ है.",
                        played + " membuat raja " + colour(them) + " pat, dan partai berakhir remis.",
                        played + " ay nag-i-stalemate sa " + fk(them) + "hari, at tabla ang laro.") g_tr ? played + " " + colour(them) + " şahı pat eder, oyun berabere."
                           : played + " stalemates the " + colour(them) + " king, and the game is drawn."); P(100); }
    }
    const MoveInput& inp = fixed;

    // How much the move cost: the drop in the mover's expected score E = W + D/2 of rsengine's WDL model. The app
    // derives its move label from the same number (loss_between in commentary.rs), so a move marked ?! always gets a
    // better-move sentence. Mates have no WDL, so they use the win-chance curve, as in the app.
    double loss = 0;
    if (inp.before.known && inp.after.known) {
        if (!inp.before.mate && !inp.after.mate) {
            auto e_of = [&](const Position& p, const Score& s) {
                const ScoreReport r = make_report(p, us == WHITE ? s.v : -s.v, 0, false);
                const double e = expected(r);
                return us == WHITE ? e : 1.0 - e;
            };
            loss = e_of(pos, inp.before) - e_of(after, inp.after);
        } else loss = win_chance(inp.before) - win_chance(inp.after);
    }

    // Only one good move: the engine's second choice is far behind its first. Same rule as the app's "!", 15% of win
    // chance between the two in a position that is not already decided.
    Move alt = inp.alt.empty() ? Move() : parse(pos, inp.alt);
    bool critical = false;
    if (alt.is_ok() && !best.empty() && alt != best[0] && inp.before.known && inp.alt_score.known) {
        // the app's "!" uses the same curve, so the sentence and the notation agree
        const double wb = win_chance(inp.before), wa = win_chance(inp.alt_score);
        critical = wb - wa >= 0.15 && wb > 0.1 && wa < 0.9;
        // taking a loose piece or recapturing is easy to find, even when everything else loses
        const Move b0 = best[0];
        Square prev_to = in.prev.size() >= 4 ? str_to_square(in.prev.substr(2, 2)) : SQ_NONE;
        if (pos.is_capture(b0) && (pos.see(b0) > 0 || b0.to_sq() == prev_to)) critical = false;
    }

    // A missed chance: the opponent's last move gave away at least 10% of win chance, and the played move gives back
    // at least 8% and at least 60% of that gift. It does not apply when the mover was already winning (90%) before
    // the opponent's mistake.
    bool missed = false;
    if (!in.prev.empty() && inp.prev_best.known && inp.before.known && inp.after.known && !is_best && !best.empty() && !stalemate) {
        const double wp = win_chance(inp.prev_best), wb = win_chance(inp.before), wa = win_chance(inp.after);
        missed = wp < 0.9 && wb >= 0.3 && wb - wp >= 0.10 && wb - wa >= 0.08 && wb - wa >= 0.6 * (wb - wp);
    }

    // 1) What the move does. When the move costs 5 points or more, a quiet merit such as "brings the knight to the
    //    centre" would be praise without the price, so it is dropped and the better move and what the move allows
    //    carry the text. A tactical clause (an attack, a capture, a parry) is a fact on the board and stays.
    if (!eff.good.empty() && !stalemate && (loss < 0.05 || purpose_prio(eff) >= 75)) { out.push_back(sentence(played, eff.good)); P(loss >= 0.05 ? std::min(purpose_prio(eff), 45) : purpose_prio(eff)); }

    // 1b) Prevention: before the move the opponent threatened to win material (the null-move material search finds it
    //     against every defence) and afterwards the threat is gone. Left out when the move takes the threatening
    //     piece or moves or covers the threatened one, since the first sentence already says so, and when the side
    //     was in check. Also left out for a move that loses ground.
    if (!stalemate && !pos.in_check() && inp.before.known && inp.after.known && loss < 0.05) {
        const Facts::Threat tb = Facts::threat_of(pos, them);
        if (tb.valid && tb.found && !tb.mate && !tb.line.empty()) {
            const Facts::Threat ta = Facts::threat_of(after, them);
            const Move t0 = tb.line[0];
            bool covered = m.to_sq() == t0.from_sq() || m.from_sq() == t0.to_sq();
            for (size_t i = 0; i < eff.good.size(); ++i)
                if (eff.good_sq[i] == t0.to_sq() || eff.good_kind[i] == K_PARRY || eff.good_kind[i] == K_RESCUE) covered = true;
            // a move with a threat of its own may only gain a tempo: the opponent's threat could still be there after
            // the answer, so "stops" would be too strong
            for (Kind k : eff.good_kind)
                if (k == K_ATTACK || k == K_THREAT || k == K_MATE_THREAT || k == K_FORK || k == K_CHECK || k == K_DISC_CHECK ||
                    k == K_DISC_ATTACK || k == K_PIN || k == K_SKEWER || k == K_PROMO) covered = true;
            Position pass_pos = pos;
            StateInfo pass_st;
            if (pos.side_to_move() == us) pass_pos.do_null_move(pass_st);
            const std::string mw = gain_words(pass_pos, tb.line, them, tb.gain, tb.line.size());
            // The move itself has to answer the threat. A check only puts it off by one move, and a threatened
            // capture counts as stopped only when it is gone or no longer wins by the exchange count. A
            // counter-threat elsewhere does not stop it.
            bool answered = !after.in_check();
            if (answered) {
                MoveList ml;
                MoveGen::generate_legal(after, ml);
                bool legal = false;
                for (int i = 0; i < ml.size(); ++i) if (Move(ml[i]) == t0) legal = true;
                if (legal && after.is_capture(t0) && after.see(t0) > 0) answered = false;
            }
            if (answered && ta.valid && !ta.found && !covered && !mw.empty() && tb.gain < 150 && pos.is_capture(t0)) {
                // 4...Nf6 in the Ruy Lopez does not stop 5.Bxc6 from winning a pawn: ...Qd4 wins it back
                Position a = pass_pos;
                StateInfo sa;
                a.do_move(t0, sa);
                if (!no_legal_moves(a) && -gate_search(a, GATE_DEPTH) + gate_search(pos, GATE_DEPTH) < 50) answered = false;
            }
            if (answered && ta.valid && !ta.found && !covered && !mw.empty()) {
                Position q = pos; StateInfo sq_; q.do_null_move(sq_);
                const std::string ts = numbered(q, t0, fm_after, true);
                const bool first = out.empty();
                std::string t;
                switch (g_l) {
                    case TR: t = (first ? played : std::string("Bu hamle")) + " " + ts + " ile " + mw + " kazanma tehdidini önler."; break;
                    case ES: t = (first ? played : std::string("La jugada")) + " impide " + ts + ", que habría ganado " + mw + "."; break;
                    case DE: t = (first ? played : std::string("Der Zug")) + " verhindert " + ts + ", das " + mw + " gewonnen hätte."; break;
                    case FR: t = (first ? played : std::string("Le coup")) + " empêche " + ts + ", qui aurait gagné " + mw + "."; break;
                    case RU: t = (first ? played : std::string("Ход")) + " предотвращает " + ts + ", который выигрывал " + mw + "."; break;
                    case PT: t = (first ? played : std::string("O lance")) + " impede " + ts + ", que teria ganhado " + mw + "."; break;
                    case HI: t = (first ? played : std::string("यह")) + " " + ts + " को रोकता है, जो " + mw + " जीत लेता."; break;
                    case ID: t = (first ? played : std::string("Langkah ini")) + " menghentikan " + ts + ", yang tadinya akan memenangkan " + mw + "."; break;
                    case FIL: t = (first ? played : std::string("Ito")) + " ay pumipigil sa " + ts + ", na mananalo sana ng " + mw + "."; break;
                    default: t = (first ? played : std::string("It")) + " stops " + ts + ", which would have won " + mw + ".";
                }
                { out.push_back(t); P(70); }
            }
        }
    }

    // 2) What it allows: the opponent's best reply and the material it wins
    bool explained_problem = false;
    Square captured_sq = SQ_NONE;
    if (!reply.empty() && loss >= 0.08) {
        if (after.is_capture(reply[0])) captured_sq = reply[0].to_sq();
        Move r = reply[0];
        Position after2 = after;
        StateInfo st2;
        after2.do_move(r, st2);
        Phrases ph2{ph.seed ^ 0x51ED};
        Effects re = move_effects(after, r, after2, ph2);
        std::vector<Move> full{m};
        full.insert(full.end(), reply.begin(), reply.end());
        LineMaterial lm = line_material(pos, full, them, 7);
        const LineMaterial whole = lm;
        const std::string won_words = gain_words(pos, full, them, lm.delta, lm.settle);
        if (lm.settle) lm.settle -= 1;   // plies of the reply line to show
        std::string rs = numbered(after, r, fm_after, true);
        std::string what;
        bool line_shown = false, fork_said = false;
        if (inp.after.known && inp.after.mate && inp.after.v < 0) {
            const std::string line = line_san(after, fm_after, reply, std::min<size_t>(reply.size(), 2 * size_t(-inp.after.v)));
            const std::string n = std::to_string(-inp.after.v);
            what = X8(side(them) + " dan mate en " + n + ": " + line, side(them) + " hat Matt in " + n + ": " + line, side(them) + " matent en " + n + " : " + line, side(them) + " ставят мат в " + ru_moves(-inp.after.v) + ": " + line, side(them) + " dão mate em " + n + ": " + line,
                        std::string(side_name(them)) + " " + hi_moves(n) + " में मात देता है: " + line,
                        std::string(side_name(them)) + " memberi mat dalam " + n + ": " + line,
                        side(them) + " ay magma-mate sa loob ng " + n + ": " + line) g_tr ? side(them) + " " + line + " ile " + n + " hamlede mat eder"
                        : std::string(side_name(them)) + " mates in " + n + ": " + line;
        } else if (lm.delta >= 80 && lm.settle >= 1) {
            const std::string& mw = won_words;
            std::string line = line_san(after, fm_after, reply, std::max<size_t>(1, lm.settle));
            const bool fork = !re.good_kind.empty() && re.good_kind[0] == K_FORK;
            line_shown = true;
            fork_said = fork;
            const char* v1 = ph.pick({"it allows ", "it runs into "});
            ph.pick({"wins ", "nets "});
            what = X8("permite " + line + ", y " + side(them) + " ganan " + mw + (fork ? " con una horquilla" : ""), "erlaubt " + line + ", und " + side(them) + " gewinnt " + mw + (fork ? " mit einer Gabel" : ""), "permet " + line + ", et " + side(them) + " gagnent " + mw + (fork ? " grâce à une fourchette" : ""), "позволяет " + line + ", и " + side(them) + " выигрывают " + mw + (fork ? " благодаря вилке" : ""), "permite " + line + ", e " + side(them) + " ganham " + mw + (fork ? " com um garfo" : ""),
                        "यह " + line + " का मौक़ा देता है, और " + side_name(them) + (fork ? " फ़ोर्क से " : " ") + mw + " जीतता है",
                        "Langkah ini membiarkan " + line + ", dan " + side_name(them) + " memenangkan " + mw + (fork ? " dengan garpu" : ""),
                        "Ito ay nagbibigay-daan sa " + line + ", at nananalo ang " + side_name(them) + " ng " + mw + (fork ? " sa pamamagitan ng fork" : "")) g_tr ? side(them) + " " + line + " ile " + mw + (fork ? " kazanır, çatal sayesinde" : " kazanır")
                        : std::string(v1) + line + ", and " + side_name(them) + " wins " + mw + (fork ? " with a fork" : "");
        } else {
            // mention only real threats of the reply, not a plain recapture
            std::vector<std::string> keep;
            bool recapture = after.is_capture(r) && r.to_sq() == (m.type_of() == CASTLING ? castling_king_to(m.from_sq(), m.to_sq()) : m.to_sq());
            for (size_t i = 0; i < re.good.size(); ++i) {
                const Kind k = re.good_kind[i];
                bool tactical = k == K_FORK || k == K_CHECK || k == K_DISC_CHECK || k == K_PIN || k == K_PILE_PINNED ||
                                k == K_MATE_THREAT || k == K_THREAT || k == K_PARRY || k == K_DISC_ATTACK ||
                                ((k == K_ATTACK || k == K_WIN) && !recapture);
                if (tactical && keep.size() < 2) keep.push_back(re.good[i]);
            }
            if (!keep.empty())
                what = X8("permite " + rs + ", que " + join_list(keep), "erlaubt " + rs + "; dieser Zug " + join_list(keep), "permet " + rs + ", qui " + join_list(keep), "позволяет " + rs + ", и этот ход " + join_list(keep), "permite " + rs + ", que " + join_list(keep),
                        "यह " + rs + " का मौक़ा देता है, जो " + join_list(keep),
                        "Langkah ini membiarkan " + rs + ", yang " + join_list(keep),
                        "Ito ay nagbibigay-daan sa " + rs + ", na " + join_list(keep)) g_tr ? side(them) + " " + rs + " oynayabilir ve bu hamle " + join_list(keep)
                            : "it allows " + rs + ", which " + join_list(keep);
        }
        // the first sentence names the move; without one, "it allows ..." would have nothing to refer to
        const bool mate_line = inp.after.known && inp.after.mate && inp.after.v < 0;
        if (!what.empty() && out.empty() && !mate_line && g_l != TR) {
            if (g_l == EN) { if (what.rfind("it ", 0) == 0) what = played + " " + what.substr(3); }
            else if (g_l == HI || g_l == ID || g_l == FIL) {
                // these three start the clause with "this move", like English
                const std::string it = g_l == HI ? "यह " : g_l == ID ? "Langkah ini " : "Ito ay ";
                if (what.rfind(it, 0) == 0) what = lead(played) + what.substr(it.size());
            }
            else what = played + " " + what;
        }
        if (!what.empty()) {
            what = capitalize(what) + ".";
            if (mate_line) add_motif(what, pos, fm, full, line_material(pos, full, them, 2 * size_t(-inp.after.v) + 1));
            else if (line_shown) add_motif(what, pos, fm, full, whole, fork_said);
            out.push_back(what); P(90);
            explained_problem = true;
        }
    }
    // 2b) the reply alone shows no concrete refutation: compare the played line with the best line
    bool compared = false;
    if (!explained_problem && !is_best && loss >= 0.08 && !best.empty() && !reply.empty() &&
        !(inp.before.known && inp.before.mate) && !(inp.after.known && inp.after.mate)) {
        Phrases phc{ph.seed ^ 0xC2C2};
        const std::string c = compare_lines(pos, m, reply, best, fm, us, phc);
        if (!c.empty()) { { out.push_back(capitalize(c)); P(70); } explained_problem = true; compared = true; }
    }
    while (eff.bad_sq.size() < eff.bad.size()) eff.bad_sq.push_back(SQ_NONE);
    bool line_mates = false;
    {
        std::vector<Move> full{m};
        full.insert(full.end(), reply.begin(), reply.end());
        LineMaterial lmm = line_material(pos, full, us, 12);
        line_mates = lmm.mate && (lmm.settle % 2 == 1);   // the mate falls on one of our moves
    }
    bool sound = (inp.before.known && inp.after.known && loss < 0.05) || (inp.after.known && inp.after.mate && inp.after.v > 0) || line_mates;
    if (sound) {
        // a sound move that gives up material in the engine's line is a sacrifice and not a mistake
        std::vector<Move> full{m};
        full.insert(full.end(), reply.begin(), reply.end());
        LineMaterial lm = line_material(pos, full, them, 8);
        Square land = m.type_of() == CASTLING ? castling_king_to(m.from_sq(), m.to_sq()) : m.to_sq();
        PieceType mv = type_of(after.piece_on(land));
        bool hangs = false;
        for (size_t i = 0; i < eff.bad.size(); ++i) if (eff.bad_sq[i] == land) hangs = true;
        eff.bad.clear(); eff.bad_sq.clear();
        const bool lost = inp.after.known && !inp.after.mate && win_chance(inp.after) < 0.25;   // giving up more is no sacrifice
        if (hangs && mv != PAWN && ((lm.delta >= 150 && !lost) || (inp.after.mate && inp.after.v > 0) || line_mates)) {
            if ((inp.after.known && inp.after.mate && inp.after.v > 0) || line_mates) {
                const int i = int(ph.pick({"0", "1"})[0] - '0');
                { out.push_back(X8(capitalize(art(mv)) + (i == 0 ? " se entrega para forzar el mate." : " se sacrifica para un ataque de mate."), capitalize(art(mv)) + (i == 0 ? " wird geopfert, um Matt zu erzwingen." : " wird für einen Mattangriff geopfert."), capitalize(art(mv)) + (fem(mv) ? (i == 0 ? " est offerte pour forcer le mat." : " est sacrifiée pour une attaque de mat.") : (i == 0 ? " est offert pour forcer le mat." : " est sacrifié pour une attaque de mat.")), capitalize(art(mv)) + (i == 0 ? " отдаётся ради мата." : " жертвуется ради матовой атаки."), capitalize(art(mv)) + (fem(mv) ? (i == 0 ? " é entregue para forçar o mate." : " é sacrificada para um ataque de mate.") : (i == 0 ? " é entregue para forçar o mate." : " é sacrificado para um ataque de mate.")),
                        std::string(piece_name(mv)) + (i == 0 ? " मात निकालने के लिए दे दिया जाता है." : " का मात वाले हमले के लिए बलिदान किया जाता है."),
                        capitalize(std::string(piece_name(mv))) + (i == 0 ? " ditawarkan untuk memaksakan mat." : " dikorbankan demi serangan mat."),
                        "Ang " + std::string(piece_name(mv)) + (i == 0 ? " ay inaalok para ipilit ang mate." : " ay isinasakripisyo para sa atakeng mate.")) g_tr ? capitalize(pn(mv)) + (i == 0 ? " mat için feda ediliyor." : " matlı saldırı için feda ediliyor.")
                                   : std::string("The ") + piece_name(mv) + (i == 0 ? " is offered to force mate." : " is sacrificed for a mating attack.")); P(PRIO_SACRIFICE); }
            } else {
                const int i = int(ph.pick({"0", "1"})[0] - '0');
                const int j = int(ph.pick({"0", "1"})[0] - '0');
                if (g_l != EN && g_l != TR) {
                    const std::string pc = art(mv, ACC) + std::string(X8(" de ", " auf ", " en ", " на ", " de ",
                        " ",
                        " di ",
                        " sa ") "") + sq(land);
                    { out.push_back(X8((i == 0 ? "Sacrifica " : "Entrega ") + pc + (j == 0 ? ", y según el motor compensa." : ", y el motor lo respalda."),
                                     (i == 0 ? "Dieser Zug opfert " + pc : "Dieser Zug bietet " + pc + " an") + (j == 0 ? ", und laut Engine lohnt sich das." : ", und die Engine hält das für richtig."),
                                     (i == 0 ? "Le coup sacrifie " : "Le coup offre ") + pc + (j == 0 ? ", et selon le moteur cela paie." : ", et le moteur l'approuve."),
                                     (i == 0 ? "Ход жертвует " : "Ход отдаёт ") + pc + (j == 0 ? ", и, по оценке движка, жертва оправдана." : ", и движок одобряет эту жертву."),
                                     (i == 0 ? "Sacrifica " : "Entrega ") + pc + (j == 0 ? ", e segundo o motor isso compensa." : ", e o motor aprova."),
                        "यह चाल " + sq(land) + " पर " + hn(mv, 1) + (i == 0 ? " का बलिदान करती है" : " को दे देती है") + (j == 0 ? ", और इंजन के अनुसार यह फ़ायदेमंद है." : ", और इंजन इसे सही मानता है."),
                        (i == 0 ? "Langkah ini mengorbankan " : "Langkah ini menyerahkan ") + pc + (j == 0 ? ", dan menurut engine itu sepadan." : ", dan engine menyetujuinya."),
                        (i == 0 ? "Isinasakripisyo ng tirang ito ang " : "Ibinibigay ng tirang ito ang ") + pc + (j == 0 ? ", at ayon sa engine ay sulit ito." : ", at sang-ayon ang engine.")) std::string()); P(PRIO_SACRIFICE); }
                } else if (g_tr)
                    { out.push_back("Bu hamle " + sqc(land, LOC) + "ki " + pn(mv, ACC) + (i == 0 ? " feda eder" : " ortaya koyar") +
                                  (j == 0 ? "; motora göre bu karşılığını veriyor." : "; motor bu fedayı doğru buluyor.")); P(PRIO_SACRIFICE); }
                else
                    { out.push_back(std::string(i == 0 ? "It sacrifices the " : "It offers the ") + piece_name(mv) + " on " + sq(land) +
                                  (j == 0 ? ", and the engine says it pays off." : ", and the engine backs it.")); P(PRIO_SACRIFICE); }
            }
        }
    }
    std::vector<std::string> bad;
    for (size_t i = 0; i < eff.bad.size() && bad.size() < 2; ++i)
        if (!(captured_sq != SQ_NONE && eff.bad_sq[i] == captured_sq)) bad.push_back(eff.bad[i]);
    // side issues of a move whose main problem is already explained; they go first when the text gets longer than
    // three sentences
    std::vector<std::string> droppable;
    if (!bad.empty() && (loss >= 0.05 || !explained_problem)) {
        const bool side_issue = !out.empty() && explained_problem;
        { out.push_back(capitalize((out.empty() ? lead(played) : std::string(L("It also ", "Ayrıca ", "Además, ", "Dieser Zug ", "En plus, le coup ", "Кроме того, ход ", "Além disso, ", "यह साथ ही ", "Langkah ini juga ", "Ito rin ay "))) + join_list(bad)) + "."); P((side_issue ? 30 : 65)); }
        if (side_issue) droppable.push_back(out.back());
        explained_problem = true;
    }

    // 3) Positional consequences of a quiet move without tactics
    bool said_unlike = false;   // step 3 already named the better move ("..., unlike 12.Bd6")
    if (!explained_problem && !eff.capture && out.size() <= 1 && !stalemate) {
        // Only what sets the move apart from the engine's best move, or from its second choice when the played move
        // is the best.
        Move other = Move();
        if (!best.empty() && best[0] != m) other = best[0];
        else if (is_best && alt.is_ok() && alt != m) other = alt;
        Position po = pos;
        StateInfo sto;
        if (other.is_ok()) po.do_move(other, sto);
        auto pc = positional_changes(pos, after, us, ph, other.is_ok() ? &po : nullptr);
        if (loss < 0.03) pc.erase(std::remove_if(pc.begin(), pc.end(), [](const Change& c) { return c.negative; }), pc.end());
        // The reverse holds too: a move that costs 5 points or more is not advertised by what it improves. A term is
        // a reason only when it points the same way as the score.
        if (inp.before.known && inp.after.known && loss >= 0.05)
            pc.erase(std::remove_if(pc.begin(), pc.end(), [](const Change& c) { return !c.negative; }), pc.end());
        if (m.type_of() == CASTLING)
            pc.erase(std::remove_if(pc.begin(), pc.end(), [](const Change& c) { return c.king; }), pc.end());
        std::vector<std::string> txt;
        // Drawbacks that the better move does not have get ", unlike 12.Bd6". Only when every clause is such a
        // drawback, so that the contrast cannot be read as applying to a gain.
        bool unlike = other.is_ok() && !is_best && !pc.empty();
        for (auto& c : pc) { txt.push_back(c.text); unlike = unlike && c.negative && c.contrast; }
        if (!txt.empty()) {
            std::string sn = (out.empty() ? lead(played) : std::string(L("It ", "Bu hamle ", "La jugada ", "Der Zug ", "Le coup ", "Ход ", "O lance ", "यह ", "Langkah ini ", "Ito ay "))) + join_list(txt);
            if (unlike) {
                said_unlike = true;
                const std::string bs = numbered(pos, other, fm, true);
                sn += X8(", a diferencia de " + bs, ", anders als " + bs, ", contrairement à " + bs, ", в отличие от " + bs, ", ao contrário de " + bs,
                        ", " + bs + " के उलट",
                        ", tidak seperti " + bs,
                        ", di tulad ng " + bs)
                      g_tr ? "; " + move_word(bs) + " bunu yapmazdı" : ", unlike " + bs;
            }
            { out.push_back(capitalize(sn) + "."); P(35); }
        }
    }

    // 3b) Exchanges and the material balance: the side with more material usually wants to trade pieces and not
    //     pawns, the side with less the other way round. Said when the move starts an even trade (it captures
    //     something of about the same value and can be taken back, SEE 0): as approval when the move keeps the
    //     evaluation, as a warning only when it costs at least 5% of win chance.
    if (!explained_problem && !stalemate && out.size() <= 2 && pos.is_capture(m) && m.type_of() == NORMAL && pos.see(m) == 0) {
        const PieceType mover = type_of(pos.piece_on(m.from_sq())), taken = type_of(pos.piece_on(m.to_sq()));
        const bool piece_trade = mover != PAWN && mover != KING && taken != PAWN && std::abs(VAL[mover] - VAL[taken]) <= 30;
        const bool pawn_trade = mover == PAWN && taken == PAWN;
        const int lead = material(pos, us) - material(pos, them);
        int net[PIECE_TYPE_NB] = {};
        for (int pt = PAWN; pt <= QUEEN; ++pt) net[pt] = popcount(pos.pieces(us, PieceType(pt))) - popcount(pos.pieces(them, PieceType(pt)));
        const std::string amount = std::abs(lead) >= 100 ? amount_words(net, lead > 0 ? 1 : -1) : std::string();
        const bool known = inp.before.known && inp.after.known;
        const bool good = known && loss < 0.03, bad = known && loss >= 0.05;
        // ahead: trading pieces is good and trading pawns bad; behind: the opposite
        int verdict = 0;   // 1 = approve, -1 = warn
        if (!amount.empty() && (piece_trade || pawn_trade)) {
            const bool helps = (lead > 0) == piece_trade;
            verdict = helps && good ? 1 : !helps && bad ? -1 : 0;
        }
        if (verdict) {
            const bool up = lead > 0;
            std::string head;   // "White is a pawn up" as a clause
            switch (g_l) {
                case TR: head = side(us) + " " + amount + (up ? " önde" : " geride"); break;
                case ES: head = SIDE(us) + " tienen " + amount + (up ? " de más" : " de menos"); break;
                case DE: head = SIDE(us) + " hat " + amount + (up ? " mehr" : " weniger"); break;
                case FR: head = SIDE(us) + " ont " + amount + (up ? " de plus" : " de moins"); break;
                case RU: head = "У " + side(us, GEN) + " на " + amount + (up ? " больше" : " меньше"); break;
                case PT: head = SIDE(us) + " têm " + amount + (up ? " a mais" : " a menos"); break;
                case HI: head = std::string(side_name(us)) + " " + amount + (up ? " आगे है" : " पीछे है"); break;
                case ID: head = std::string(side_name(us)) + (up ? " unggul " : " tertinggal ") + amount; break;
                case FIL: head = side(us) + (up ? " ay lamang ng " : " ay kulang ng ") + amount; break;
                default: head = std::string(side_name(us)) + " is " + amount + (up ? " up" : " down");
            }
            // the rule about this kind of trade
            std::string rule;
            if (piece_trade)
                rule = L("trading pieces usually helps the side with more material", "taş değişimi genellikle materyal üstünlüğü olan tarafa yarar",
                         "cambiar piezas suele favorecer al bando con más material", "Figurentausch hilft meist der Seite mit mehr Material",
                         "échanger des pièces aide en général le camp qui a plus de matériel", "размен фигур обычно выгоден стороне с лишним материалом",
                         "trocar peças costuma favorecer o lado com mais material", "मोहरों की अदला-बदली आम तौर पर ज़्यादा मटीरियल वाले पक्ष के काम आती है", "menukar buah biasanya menguntungkan pihak yang unggul materi", "karaniwang pabor sa panig na lamang sa materyal ang pagpapalit ng mga piyesa");
            else
                rule = L("trading pawns usually helps the side with less material", "piyon değişimi genellikle materyalce geride olan tarafa yarar",
                         "cambiar peones suele favorecer al bando con menos material", "Bauerntausch hilft meist der Seite mit weniger Material",
                         "échanger des pions aide en général le camp qui a moins de matériel", "размен пешек обычно выгоден стороне, у которой меньше материала",
                         "trocar peões costuma favorecer o lado com menos material", "प्यादों की अदला-बदली आम तौर पर कम मटीरियल वाले पक्ष के काम आती है", "menukar bidak biasanya menguntungkan pihak yang kalah materi", "karaniwang pabor sa panig na kulang sa materyal ang pagpapalit ng mga pawn");
            const std::string join = verdict > 0 ? std::string(L(", and ", " ve ", ", y ", ", und ", ", et ", ", а ", ", e ", ", और ", ", dan ", ", at ")) : std::string(L(", but ", " ama ", ", pero ", ", aber ", ", mais ", ", но ", ", mas ", ", लेकिन ", ", tetapi ", ", pero "));
            // approval: "White is a pawn up, and trading pieces usually helps ..."; warning: "Black is a pawn down;
            // ..."
            // the warning explains why the trade was a mistake
            { out.push_back(capitalize(head + (verdict > 0 ? join : std::string(g_l == FR ? " ; " : "; ")) + rule) + "."); P(verdict > 0 ? 30 : 65); }
        }
    }

    // 4a) The missed chance: the move that would have punished the opponent's mistake, with the mate or the material
    //     it wins in the engine's line when there is any. It names the better move, so step 4 is skipped.
    if (missed) {
        const Move b = best[0];
        const std::string bs = numbered(pos, b, fm, true);
        LineMaterial lm = line_material(pos, best, us, 7);
        if (!lm.mate && hollow_gain(pos, us, inp.before, lm.delta)) lm = LineMaterial{};
        const std::string mw = lm.delta >= 80 && lm.settle >= 1 ? gain_words(pos, best, us, lm.delta, lm.settle) : std::string();
        const std::string head = L("The opponent's last move was a mistake, and ", "Rakibin son hamlesi bir hataydı ve ",
                                   "La última jugada del rival fue un error, y ", "Der letzte Zug des Gegners war ein Fehler, und ",
                                   "Le dernier coup adverse était une erreur, et ", "Последний ход соперника был ошибкой, и ",
                                   "O último lance do adversário foi um erro, e ", "विरोधी की पिछली चाल ग़लती थी, और ", "Langkah terakhir lawan adalah kesalahan, dan ", "Pagkakamali ang huling tira ng kalaban, at ");
        std::string tail;
        if (inp.before.mate && inp.before.v > 0) {
            const std::string line = line_san(pos, fm, best, std::min<size_t>(best.size(), 2 * size_t(inp.before.v) - 1)), n = std::to_string(inp.before.v);
            switch (g_l) {
                case TR: tail = bs + " bunu cezalandırırdı: " + line + " ile " + n + " hamlede mat vardı."; break;
                case ES: tail = bs + " lo habría castigado con mate en " + n + ": " + line + "."; break;
                case DE: tail = bs + " hätte ihn mit Matt in " + n + " bestraft: " + line + "."; break;
                case FR: tail = bs + " l'aurait puni par un mat en " + n + " : " + line + "."; break;
                case RU: tail = bs + " наказал бы за неё матом в " + ru_moves(inp.before.v) + ": " + line + "."; break;
                case PT: tail = bs + " o teria punido com mate em " + n + ": " + line + "."; break;
                case HI: tail = bs + " इसकी सज़ा " + hi_moves(n) + " में मात से देता: " + line + "."; break;
                case ID: tail = bs + " akan menghukumnya dengan mat dalam " + n + ": " + line + "."; break;
                case FIL: tail = "mapaparusahan sana ito ng " + bs + ", mate sa loob ng " + n + ": " + line + "."; break;
                default: tail = bs + " would have punished it with mate in " + n + ": " + line + ".";
            }
        } else if (!mw.empty() && lm.settle <= 1) {
            // the gain is the move itself, so there is no line to show
            switch (g_l) {
                case TR: tail = bs + " ile " + side(us) + " " + mw + " kazanırdı."; break;
                case ES: tail = bs + " habría ganado " + mw + "."; break;
                case DE: tail = "mit " + bs + " hätte " + side(us) + " " + mw + " gewonnen."; break;
                case FR: tail = bs + " aurait gagné " + mw + "."; break;
                case RU: tail = bs + " выигрывал " + mw + "."; break;
                case PT: tail = bs + " teria ganhado " + mw + "."; break;
                case HI: tail = bs + " " + mw + " जीत लेता."; break;
                case ID: tail = bs + " akan memenangkan " + mw + "."; break;
                case FIL: tail = "nanalo sana ang " + bs + " ng " + mw + "."; break;
                default: tail = bs + " would have won " + mw + ".";
            }
        } else if (!mw.empty()) {
            const std::string line = line_san(pos, fm, best, lm.settle);
            switch (g_l) {
                case TR: tail = bs + " bunu cezalandırırdı: " + line + " ile " + side(us) + " " + mw + " kazanırdı."; break;
                case ES: tail = bs + " lo habría castigado, ganando " + mw + " tras " + line + "."; break;
                case DE: tail = bs + " hätte ihn bestraft: Nach " + line + " hätte " + side(us) + " " + mw + " gewonnen."; break;
                case FR: tail = bs + " l'aurait puni, en gagnant " + mw + " après " + line + "."; break;
                case RU: tail = bs + " наказал бы за неё: после " + line + " " + side(us) + " выиграли бы " + mw + "."; break;
                case PT: tail = bs + " o teria punido, ganhando " + mw + " depois de " + line + "."; break;
                case HI: tail = bs + " इसकी सज़ा देता और " + line + " के बाद " + mw + " जीत लेता."; break;
                case ID: tail = bs + " akan menghukumnya, memenangkan " + mw + " setelah " + line + "."; break;
                case FIL: tail = "mapaparusahan sana ito ng " + bs + ", na mananalo ng " + mw + " pagkatapos ng " + line + "."; break;
                default: tail = bs + " would have punished it, winning " + mw + " after " + line + ".";
            }
        } else {
            tail = bs + L(" would have punished it.", " bunu cezalandırırdı.", " lo habría castigado.", " hätte ihn bestraft.",
                          " l'aurait puni.", " наказал бы за неё.", " o teria punido.", " इसकी सज़ा दे देता.", " akan menghukumnya.", " sana ang parusa rito.");
        }
        std::string t = head + tail;
        const bool mates = inp.before.mate && inp.before.v > 0;
        const LineMaterial lw = mates ? line_material(pos, best, us, 2 * size_t(inp.before.v)) : lm;
        if (mates ? lw.mate && inp.before.v > 1 : lw.delta >= 80 && lw.settle > 1) add_motif(t, pos, fm, best, lw);
        { out.push_back(t); P(88); }
    }

    bool hard_said = false;   // the alternative sentence already says that only the better move was good enough
    // 4) The better alternative, from the loss at which the app labels a move an inaccuracy (?!), so that a move
    //    marked ?! is never explained with praise alone
    if (!compared && !missed && !is_best && !best.empty() && loss >= 0.05) {
        Move b = best[0];
        Position pb = pos;
        StateInfo stb;
        pb.do_move(b, stb);
        Phrases ph3{ph.seed ^ 0xB357};
        Effects be = move_effects(pos, b, pb, ph3);
        LineMaterial lm = line_material(pos, best, us, 7);
        if (!lm.mate && hollow_gain(pos, us, inp.before, lm.delta)) lm = LineMaterial{};
        std::string bs = numbered(pos, b, fm, true);
        const int pick = int(ph.pick({"0", "1", "2"})[0] - '0');
        std::string s = X8((pick == 0 ? "Era mejor " + bs : pick == 1 ? "Más fuerte era " + bs : "El motor prefiere " + bs), (pick == 0 ? "Besser war " + bs : pick == 1 ? "Stärker war " + bs : "Die Engine bevorzugt " + bs), (pick == 0 ? "Mieux valait " + bs : pick == 1 ? "Plus fort était " + bs : "Le moteur préfère " + bs), (pick == 0 ? "Лучше было " + bs : pick == 1 ? "Сильнее было " + bs : "Движок предпочитает " + bs), (pick == 0 ? "Melhor era " + bs : pick == 1 ? "Mais forte era " + bs : "O motor prefere " + bs),
                        std::string(pick == 0 ? "इससे बेहतर था " : pick == 1 ? "इससे मज़बूत था " : "इंजन को पसंद है ") + bs,
                        std::string(pick == 0 ? "Lebih baik " : pick == 1 ? "Lebih kuat " : "Engine lebih memilih ") + bs,
                        std::string(pick == 0 ? "Mas maganda ang " : pick == 1 ? "Mas malakas ang " : "Mas gusto ng engine ang ") + bs) g_tr ? (pick == 0 ? "Daha iyisi " + bs + " idi" : pick == 1 ? "Daha güçlüsü " + bs + " idi" : "Motor " + move_word(bs, ACC) + " tercih ediyor")
                             : std::string(pick == 0 ? "Better was " : pick == 1 ? "Stronger was " : "The engine prefers ") + bs;
        if (inp.before.known && inp.before.mate && inp.before.v == 1) {
            const int i = int(ph.pick({"0", "1"})[0] - '0');
            s = bs + (X8((i == 0 ? " habría sido mate" : " era mate inmediato"), (i == 0 ? " wäre matt gewesen" : " war sofort matt"), (i == 0 ? " aurait été mat" : " matait sur-le-champ"), (i == 0 ? " давал мат" : " сразу ставил мат"), (i == 0 ? " teria sido mate" : " era mate imediato"),
                        (i == 0 ? " से शह-मात हो जाती" : " से तुरंत मात थी"),
                        (i == 0 ? " akan menjadi skakmat" : " langsung mat"),
                        (i == 0 ? " sana ay checkmate" : " ay mate na sana agad")) g_tr ? (i == 0 ? " mat olurdu" : " hemen mattı") : (i == 0 ? " would have been checkmate" : " was mate on the spot"));
        } else if (inp.before.known && inp.before.mate && inp.before.v > 0) {
            const std::string line = line_san(pos, fm, best, 2 * size_t(inp.before.v) - 1), n = std::to_string(inp.before.v);
            s += X8(", con mate en " + n + ": " + line, ", mit Matt in " + n + ": " + line, ", avec mat en " + n + " : " + line, ", с матом в " + ru_moves(inp.before.v) + ": " + line, ", com mate em " + n + ": " + line,
                        ", " + hi_moves(n) + " में मात के साथ: " + line,
                        ", dengan mat dalam " + n + ": " + line,
                        ", na may mate sa loob ng " + n + ": " + line) g_tr ? "; " + line + " ile " + n + " hamlede mat vardı" : ", with mate in " + n + ": " + line;
        } else if (lm.delta >= 80 && lm.settle > 1) {
            bool behind = material(pos, us) < material(pos, them) - 50;
            const std::string mw = gain_words(pos, best, us, lm.delta, lm.settle);
            const std::string line = line_san(pos, fm, best, lm.settle);
            s += X8(std::string(behind ? ", que recuperaba " : ", que ganaba ") + mw + " tras " + line, std::string(", was nach ") + line + " " + mw + (behind ? " zurückgewann" : " gewann"), std::string(behind ? ", qui regagnait " : ", qui gagnait ") + mw + " après " + line, std::string(behind ? ", отыгрывая " : ", выигрывая ") + mw + " после " + line, std::string(behind ? ", que recuperava " : ", que ganhava ") + mw + " depois de " + line,
                        ", " + line + " के बाद " + mw + (behind ? " वापस जीतते हुए" : " जीतते हुए"),
                        std::string(behind ? ", yang merebut kembali " : ", yang memenangkan ") + mw + " setelah " + line,
                        std::string(behind ? ", na babawi ng " : ", na mananalo ng ") + mw + " pagkatapos ng " + line) g_tr ? "; " + line + " ile " + mw + (behind ? " geri kazanılıyordu" : " kazanılıyordu")
                      : std::string(behind ? ", winning back " : ", winning ") + mw + " after " + line;
        }
        else {
            std::vector<std::string> own;
            // skip what the played move achieved as well (the same kind of clause about the same square)
            for (size_t i = 0; i < be.good.size(); ++i) {
                bool dup = false;
                for (size_t k = 0; k < eff.good.size(); ++k)
                    if ((eff.good_sq[k] != SQ_NONE && eff.good_sq[k] == be.good_sq[i]) ||
                        (eff.good_sq[k] == SQ_NONE && be.good_sq[i] == SQ_NONE && eff.good_kind[k] == be.good_kind[i])) dup = true;
                if (!dup && own.size() < 2) own.push_back(be.good[i]);
            }
            if (!own.empty()) s += X8(", que " + join_list(own), "; dieser Zug " + join_list(own), ", qui " + join_list(own), "; этот ход " + join_list(own), ", que " + join_list(own),
                        ", जो " + join_list(own),
                        ", yang " + join_list(own),
                        ", na " + join_list(own)) g_tr ? "; bu hamle " + join_list(own) : ", which " + join_list(own);
            else if (said_unlike) s.clear();   // the better move is already named, together with what sets it apart
            else if (best.size() >= 2) s += std::string(" (") + line_san(pos, fm, best, 4) + ")";
        }
        // In a hard position the better move was the only one that kept the evaluation. This is said right after the
        // move, since the text has room for only two sentences.
        if (!s.empty() && critical && !stalemate && b == best[0] && s.find(bs) != std::string::npos) {
            size_t at = s.find(bs) + bs.size();
            // keep a Turkish suffix attached to the move
            while (at < s.size() && s[at] != ' ' && s[at] != ',' && s[at] != ';') ++at;
            s.insert(at, std::string(" (") + L("the only move that kept the evaluation", "değerlendirmeyi koruyan tek hamle",
                                              "la única jugada que mantenía la evaluación", "der einzige Zug, der die Bewertung hielt",
                                              "le seul coup qui maintenait l'évaluation", "единственный ход, сохранявший оценку",
                                              "o único lance que mantinha a avaliação", "इकलौती चाल जिससे मूल्यांकन बना रहता", "satu-satunya langkah yang mempertahankan evaluasi", "ang tanging tirang nagpanatili ng ebalwasyon") + ")");
            hard_said = true;
            // drop the line in brackets after it, because two brackets in a row read badly
            const size_t lp = s.rfind(" (");
            if (s.back() == ')' && lp != std::string::npos && s.compare(lp + 2, bs.size(), bs) == 0) s.erase(lp);
        }
        if (!s.empty()) {
            s += ".";
            const bool mates = inp.before.known && inp.before.mate && inp.before.v > 0;
            if (b == best[0]) {
                const LineMaterial lw = line_material(pos, best, us, mates ? 2 * size_t(inp.before.v) : 7);
                if (mates ? lw.mate && inp.before.v > 1 : lw.delta >= 80 && lw.settle > 1) add_motif(s, pos, fm, best, lw);
            }
            out.push_back(s); P(60);
        }
    }

    // 4b) A hard position: only one move kept the evaluation and it was not played. No numbers here; the verdict line
    //     and the label follow the live search, so a number written into the text would go out of date.
    if (critical && !is_best && loss >= 0.05 && !stalemate && !hard_said) {
        if (alt == m)
            { out.push_back(X8("Era una posición difícil: solo una jugada mantenía la evaluación, y esta era la siguiente mejor.",
                             "Die Stellung war schwierig: Nur ein Zug hielt die Bewertung, und dieser war der nächstbeste.",
                             "La position était difficile : un seul coup maintenait l'évaluation, et celui-ci était le suivant.",
                             "Позиция была трудной: только один ход сохранял оценку, а этот был вторым по силе.",
                             "Era uma posição difícil: só um lance mantinha a avaliação, e este era o próximo melhor.",
                        "स्थिति कठिन थी: सिर्फ़ एक चाल मूल्यांकन बनाए रखती थी, और यह उसके बाद सबसे अच्छी थी.",
                        "Posisinya sulit: hanya satu langkah yang mempertahankan evaluasi, dan ini yang terbaik berikutnya.",
                        "Mahirap ang posisyon: iisang tira lang ang nagpapanatili ng ebalwasyon, at ito ang sumunod na pinakamaganda.")
                         g_tr ? "Zor bir pozisyondu: değerlendirmeyi yalnızca tek bir hamle koruyordu; oynanan hamle ikinci en iyisiydi."
                              : "It was a hard position: only one move kept the evaluation, and this was the next best."); P(50); }
        else {
            const std::string as = numbered(pos, alt, fm, true);
            Position pa = pos; StateInfo sa; pa.do_move(alt, sa);
            const std::string w = score_words(inp.alt_score, us, pa);
            { out.push_back(X8("Era una posición difícil: solo una jugada mantenía la evaluación; incluso tras la siguiente mejor, " + as + ", " + w + ".",
                             "Die Stellung war schwierig: Nur ein Zug hielt die Bewertung; schon nach dem nächstbesten, " + as + ", gilt: " + w + ".",
                             "La position était difficile : un seul coup maintenait l'évaluation ; même après le suivant, " + as + ", " + w + ".",
                             "Позиция была трудной: только один ход сохранял оценку; даже после следующего по силе, " + as + ", " + w + ".",
                             "Era uma posição difícil: só um lance mantinha a avaliação; mesmo depois do próximo melhor, " + as + ", " + w + ".",
                        "स्थिति कठिन थी: सिर्फ़ एक चाल मूल्यांकन बनाए रखती थी; उसके बाद की सबसे अच्छी चाल " + as + " के बाद भी " + w + ".",
                        "Posisinya sulit: hanya satu langkah yang mempertahankan evaluasi; bahkan setelah yang terbaik berikutnya, " + as + ", " + w + ".",
                        "Mahirap ang posisyon: iisang tira lang ang nagpapanatili ng ebalwasyon; kahit pagkatapos ng sumunod na pinakamaganda, " + as + ", " + w + ".")
                         g_tr ? "Zor bir pozisyondu: değerlendirmeyi yalnızca tek bir hamle koruyordu; sıradaki en iyi seçenek " + as + " sonrasında bile " + w + "."
                              : "It was a hard position: only one move kept the evaluation; even after the next best, " + as + ", " + w + "."); P(50); }
        }
    }

    // drop side issues while the text is longer than three sentences
    for (const std::string& d : droppable) {
        if (out.size() <= 3) break;
        auto it = std::find(out.begin(), out.end(), d);
        if (it != out.end()) out.erase(it);
    }

    if (is_best && critical) {
        // the only good move: say in words how the next best move would have left the position
        const std::string as = numbered(pos, alt, fm, true);
            Position pa = pos; StateInfo sa; pa.do_move(alt, sa);
            const std::string w = score_words(inp.alt_score, us, pa);
        if (out.empty()) out.push_back(X8(played + " es la única jugada buena: tras la siguiente mejor, " + as + ", " + w + ".",
                                          played + " ist der einzige gute Zug: Nach dem nächstbesten, " + as + ", gilt: " + w + ".",
                                          played + " est le seul bon coup : après le suivant, " + as + ", " + w + ".",
                                          played + " — единственный хороший ход: после следующего по силе, " + as + ", " + w + ".",
                                          played + " é o único lance bom: depois do próximo melhor, " + as + ", " + w + ".",
                        played + " इकलौती अच्छी चाल है: उसके बाद की सबसे अच्छी चाल " + as + " के बाद " + w + ".",
                        played + " adalah satu-satunya langkah bagus: setelah yang terbaik berikutnya, " + as + ", " + w + ".",
                        played + " ang tanging magandang tira: pagkatapos ng sumunod na pinakamaganda, " + as + ", " + w + ".")
                                      g_tr ? "Tek iyi hamle " + played + ": sıradaki en iyi seçenek " + as + " sonrasında " + w + "."
                                           : played + " is the only good move: after the next best, " + as + ", " + w + ".");
        else { out.push_back(X8("Es la única jugada buena: tras la siguiente mejor, " + as + ", " + w + ".",
                         "Das ist der einzige gute Zug: Nach dem nächstbesten, " + as + ", gilt: " + w + ".",
                         "C'est le seul bon coup : après le suivant, " + as + ", " + w + ".",
                         "Это единственный хороший ход: после следующего по силе, " + as + ", " + w + ".",
                         "É o único lance bom: depois do próximo melhor, " + as + ", " + w + ".",
                        "यह इकलौती अच्छी चाल है: उसके बाद की सबसे अच्छी चाल " + as + " के बाद " + w + ".",
                        "Ini satu-satunya langkah bagus: setelah yang terbaik berikutnya, " + as + ", " + w + ".",
                        "Ito ang tanging magandang tira: pagkatapos ng sumunod na pinakamaganda, " + as + ", " + w + ".")
                     g_tr ? "Tek iyi hamle bu: sıradaki en iyi seçenek " + as + " sonrasında " + w + "."
                          : "It is the only good move: after the next best, " + as + ", " + w + "."); P(80); }
    }

    // 5) Why a good move is good. The evaluation itself is not repeated, because the verdict line under the text
    //    shows the score of this position from the same search and the label shows the cost of the move.
    if ((is_best || (inp.before.known && inp.after.known && loss < 0.03)) && !stalemate && !explained_problem) {
        // the reason, from the engine's line after the move: a forced mate, material won later in the line (more than
        // the capture already on the board), or the follow-up that the move prepares
        std::string why;
        bool won_line = false;
        if (inp.no_gain) {
            // the walk through a line says it once, at the end
        } else if (inp.after.known && inp.after.mate && inp.after.v >= 1 && !reply.empty()) {
            // "mate in N" after the move means N more moves of ours, so counting the move itself it is mate in N + 1
            const std::string line = line_san(after, fm_after, reply, std::min<size_t>(reply.size(), 2 * size_t(inp.after.v)));
            const std::string n = std::to_string(inp.after.v + 1);
            why = X8("Fuerza mate en " + n + ": " + line + ".", "Der Zug erzwingt Matt in " + n + ": " + line + ".", "Le coup force le mat en " + n + " : " + line + ".", "Ход форсирует мат в " + ru_moves(inp.after.v + 1) + ": " + line + ".", "Força mate em " + n + ": " + line + ".",
                        "यह " + hi_moves(n) + " में ज़बरदस्ती मात देता है: " + line + ".",
                        "Langkah ini memaksakan mat dalam " + n + ": " + line + ".",
                        "Ito ay nagpipilit ng mate sa loob ng " + n + ": " + line + ".") g_tr ? "Bu hamle " + n + " hamlede zorla mat eder: " + line + "." : "It forces mate in " + n + ": " + line + ".";
        } else if (!reply.empty()) {
            std::vector<Move> full{m};
            full.insert(full.end(), reply.begin(), reply.end());
            LineMaterial won = line_material(pos, full, us, 9, true);
            LineMaterial now = line_material(pos, {m}, us, 1);
            std::string mw = gain_words(pos, full, us, won.delta, won.settle);
            // The capture itself is named already and may only take back what was lost, so the line after it counts
            // from the position after the move: 18.Nxc5 (the queens are off) wins a pawn, not "the queen and a pawn".
            if (eff.capture && won.settle >= 2) {
                const int own = material(after, us) - material(after, them) - material(pos, us) + material(pos, them);
                const std::string w2 = gain_words(after, reply, us, won.delta - own, won.settle - 1);
                if (!w2.empty() || recap != SQ_NONE) mw = w2;   // after a recapture and nothing more there is no gain
            }
            const bool hollow = hollow_gain(pos, us, inp.after, won.delta);
            if (won.settle >= 3 && won.delta >= now.delta + 80 && !mw.empty() && !hollow && m.type_of() != PROMOTION) {
                // the gain comes after the opponent's reply: show the line up to the move that wins it
                const std::string line = line_san(after, fm_after, reply, won.settle - 1);
                ph.pick({"wins ", "comes out with "});
                won_line = true;
                why = X8("Tras " + line + ", " + side(us) + " ganan " + mw + ".", "Nach " + line + " gewinnt " + side(us) + " " + mw + ".", "Après " + line + ", " + side(us) + " gagnent " + mw + ".", "После " + line + " " + side(us) + " выигрывают " + mw + ".", "Depois de " + line + ", " + side(us) + " ganham " + mw + ".",
                        line + " के बाद " + side_name(us) + " " + mw + " जीतता है.",
                        "Setelah " + line + ", " + side_name(us) + " memenangkan " + mw + ".",
                        "Pagkatapos ng " + line + ", nananalo ang " + side_name(us) + " ng " + mw + ".") g_tr ? line + " sonrasında " + side(us) + " " + mw + " kazanır."
                           : "After " + line + ", " + side_name(us) + " wins " + mw + ".";
            } else if (reply.size() >= 2) {
                // the follow-up is our next move in the line, if it is a capture or a check (a quiet move says
                // little)
                Position p2 = after; StateInfo s2; p2.do_move(reply[0], s2);
                Move nxt = reply[1];
                // Taking back what the reply just took is not an idea ("After 13...Bxd2+ comes 14.Qxd2"). Over 30
                // grandmaster games most of the idea sentences that appeared on two plies in a row were of this kind.
                const bool takes_back = after.is_capture(reply[0]) && nxt.to_sq() == reply[0].to_sq() && !p2.gives_check(nxt);
                // The follow-up must come from the move: no capture of a piece that has just moved to its square (the
                // opponent offered the trade), none that was possible before the move, unless the moved piece now helps
                // it (15.Ne5 and 16.Bxc6), and no second check in a row.
                const Square at = m.type_of() == CASTLING ? castling_king_to(m.from_sq(), m.to_sq()) : m.to_sq();
                const bool quiet_capture = p2.is_capture(nxt) && !p2.gives_check(nxt);
                const bool offered = quiet_capture && nxt.to_sq() == reply[0].to_sq();
                const bool old = quiet_capture && nxt.from_sq() != at && !(attacks_of(after, at, after.pieces()) & square_bb(nxt.to_sq())) && pos.piece_on(nxt.to_sq()) == p2.piece_on(nxt.to_sq()) &&
                                 pos.is_pseudo_legal(nxt) && pos.is_legal(nxt);
                const bool chase = after.in_check() && p2.gives_check(nxt) && !p2.is_capture(nxt);
                if (!takes_back && !offered && !old && !chase && (p2.is_capture(nxt) || p2.gives_check(nxt))) {
                    const std::string a = numbered(p2, nxt, fm + 1, true), b = numbered(after, reply[0], fm_after, true);
                    // the first wording is the one written; the app uses the others ("forms 1") so that it does not
                    // say "The idea is ..." on every other move
                    auto idea = [&](Phrases& q) -> std::string {
                        switch (g_l) {
                            case TR: return b + " gelirse sırada " + move_word(a) + " var.";
                            case ES: return q.vary({"0", "1"})[0] == '0' ? "La idea es " + a + " tras " + b + "." : "Tras " + b + " llega " + a + ".";
                            case DE: return q.vary({"0", "1"})[0] == '0' ? "Die Idee ist " + a + " nach " + b + "." : "Nach " + b + " folgt " + a + ".";
                            case FR: return q.vary({"0", "1"})[0] == '0' ? "L'idée est " + a + " après " + b + "." : "Après " + b + " vient " + a + ".";
                            case RU: return q.vary({"0", "1"})[0] == '0' ? "Идея — " + a + " после " + b + "." : "После " + b + " следует " + a + ".";
                            case PT: return q.vary({"0", "1"})[0] == '0' ? "A ideia é " + a + " depois de " + b + "." : "Depois de " + b + " vem " + a + ".";
                            case HI: { const char v = q.vary({"0", "1", "2"})[0]; return v == '0' ? "विचार यह है कि " + b + " के बाद " + a + " आए." : v == '1' ? b + " के बाद " + a + " आता है." : "मक़सद " + b + " के बाद " + a + " है."; }
                            case ID: { const char v = q.vary({"0", "1", "2"})[0]; return v == '0' ? "Idenya adalah " + a + " setelah " + b + "." : v == '1' ? "Setelah " + b + " menyusul " + a + "." : "Maksudnya adalah " + a + " setelah " + b + "."; }
                            case FIL: { const char v = q.vary({"0", "1", "2"})[0]; return v == '0' ? "Ang ideya ay " + a + " pagkatapos ng " + b + "." : v == '1' ? "Pagkatapos ng " + b + ", kasunod ang " + a + "." : "Ang layunin ay " + a + " pagkatapos ng " + b + "."; }
                            default: {
                                const char v = q.vary({"0", "1", "2"})[0];
                                return v == '0' ? "The idea is " + a + " after " + b + "." : v == '1' ? "After " + b + " comes " + a + "." : "The point is " + a + " after " + b + ".";
                            }
                        }
                    };
                    why = idea(ph);
                    if (g_l != TR) add_slot(why, idea, "i");
                }
            }
        }
        if (!why.empty()) {
            const bool mates = inp.after.known && inp.after.mate && inp.after.v >= 1;
            if (mates || won_line) {
                std::vector<Move> full{m};
                full.insert(full.end(), reply.begin(), reply.end());
                const LineMaterial lw = mates ? line_material(pos, full, us, 2 * size_t(inp.after.v) + 1) : line_material(pos, full, us, 9, true);
                bool named = false;
                for (Kind k : eff.good_kind) if (k == K_FORK || k == K_DISC_ATTACK || k == K_DISC_CHECK || k == K_SKEWER) named = true;
                if (mates == lw.mate) add_motif(why, pos, fm, full, lw, named);
            }
        }
        if (!why.empty()) { out.push_back(why); P((inp.after.known && inp.after.mate ? 95 : 55)); }
        // "Why not X": a capture that wins material by static exchange but loses it to a forced line (Refute tries
        // every defence of the capturing side)
        bool said_why_not = false;
        if (out.size() <= 2) {
            std::string w = why_not_capture(pos, m, best, inp, fm, us);
            if (w.empty() && loss < 0.05 && recap == SQ_NONE) w = why_not_was(pos, m, best, inp, fm, us);
            if (w.empty() && loss < 0.05 && recap == SQ_NONE) {
                std::vector<Move> full{m};
                full.insert(full.end(), reply.begin(), reply.end());
                w = why_not_line(pos, m, full, best, inp, fm, us);
            }
            if (w.empty() && loss < 0.05) w = why_not_quiet(pos, m, best, inp, fm, us);
            if (!w.empty()) { { out.push_back(w); P(45); } said_why_not = true; }
        }
        if (why.empty() && !said_why_not && is_best && !critical && out.size() == 1 && !inp.in_line)
        {
            auto agree = [](Phrases& q) -> std::string {
                return X8(q.pick({"Es la primera opción del motor.", "El motor está de acuerdo.", "El motor juega lo mismo."}), q.pick({"Das ist auch die erste Wahl der Engine.", "Die Engine stimmt zu.", "Die Engine spielt denselben Zug."}), q.pick({"C'est aussi le premier choix du moteur.", "Le moteur est d'accord.", "Le moteur joue le même coup."}), q.pick({"Это и первый выбор движка.", "Движок согласен.", "Движок играет так же."}), q.pick({"É também a primeira escolha do motor.", "O motor concorda.", "O motor joga o mesmo lance."}),
                        q.pick({"यह इंजन की पहली पसंद है.", "इंजन भी यही सोचता है.", "इंजन भी यही चाल खेलता है."}),
                        q.pick({"Ini pilihan utama engine.", "Engine sependapat.", "Engine memainkan langkah yang sama."}),
                        q.pick({"Ito ang unang pili ng engine.", "Sang-ayon ang engine.", "Ito rin ang tira ng engine."})) g_tr ? q.pick({"Motorun ilk tercihi de bu.", "Motor da bu hamleyi oynuyor.", "Motor da aynı hamleyi seçiyor."})
                                   : q.pick({"This is the engine's top choice.", "The engine agrees.", "The engine plays the same move."});
            };
            out.push_back(agree(ph)); P(10);
            add_slot(out.back(), agree, "a");
            // frame "a.-" is the text without this sentence, for when the app said a few plies ago that the engine
            // agrees
            if (forms && !slots.empty() && slots.back().alts[0].second == out.back()) slots.back().alts.push_back({"a.-", ""});
        }
    }

    // At most two sentences, about 200 characters. The two most important ones are kept, in the order they were
    // written. The order of importance is mate and the refutation of a mistake, a missed chance, a sacrifice, the
    // tactics of the move, the only good move, the comparison of the lines, the better move, and last the positional
    // and trading notes. If two sentences exceed 240 characters, only the more important one stays.
    out.erase(std::remove(out.begin(), out.end(), std::string()), out.end());
    // A move the app marks ? or ?? (10 points or more) never gets an empty text. When no reason was found, the better
    // move and its line are given without inventing one.
    if (out.empty() && !stalemate && loss >= 0.10 && !best.empty() && best[0] != m) {
        const std::string bs = numbered(pos, best[0], fm, true);
        std::string s = std::string(L("Better was ", "Daha iyisi ", "Era mejor ", "Besser war ", "Mieux valait ", "Лучше было ", "Melhor era ", "इससे बेहतर था ", "Lebih baik ", "Mas maganda ang ")) + bs;
        if (g_tr) s += " idi";
        if (best.size() >= 2) s += " (" + line_san(pos, fm, best, 4) + ")";
        out.push_back(s + ".");
    }
    // Before anything is left out, because the length of the sentences depends on the language
    if (sacrifice) *sacrifice = std::any_of(prio_of.begin(), prio_of.end(), [](const auto& x) { return x.second == PRIO_SACRIFICE; });
    if (out.size() >= 2) {
        std::vector<size_t> idx(out.size());
        for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
        auto pr = [&](size_t i) { auto it = prio_of.find(out[i]); return it == prio_of.end() ? 20 : it->second; };
        std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return pr(a) > pr(b); });
        if (idx.size() > 2) idx.resize(2);
        auto chars = [](const std::string& x) { size_t n = 0; for (unsigned char c : x) n += (c & 0xC0) != 0x80; return n; };
        // too long together: drop the motif before dropping a whole sentence
        if (idx.size() == 2 && chars(out[idx[0]]) + chars(out[idx[1]]) > 240)
            for (size_t i : idx)
                for (const std::string& w : motifs)
                    if (out[i].size() > w.size() && out[i].compare(out[i].size() - w.size(), w.size(), w) == 0) {
                        const int keep = pr(i);
                        out[i].erase(out[i].size() - w.size());
                        out[i] += '.';
                        prio_of[out[i]] = keep;
                        break;
                    }
        if (idx.size() == 2 && chars(out[idx[0]]) + chars(out[idx[1]]) > 240) idx.resize(1);
        std::sort(idx.begin(), idx.end());
        std::vector<std::string> kept;
        for (size_t i : idx) kept.push_back(out[i]);
        // The first sentence names the move and a later one says "It ..." or "It also ...". When the first is
        // dropped, the next one has to name the move.
        if (idx[0] != 0 && out[0].rfind(played, 0) == 0) {
            for (const char* pre : {L("It also ", "Ayrıca ", "Además, ", "Dieser Zug ", "En plus, le coup ", "Кроме того, ход ", "Além disso, ", "यह साथ ही ", "Langkah ini juga ", "Ito rin ay "),
                                    L("It ", "Bu hamle ", "La jugada ", "Der Zug ", "Le coup ", "Ход ", "O lance ", "यह ", "Langkah ini ", "Ito ay ")}) {
                const std::string ps(pre);
                if (kept[0].rfind(ps, 0) == 0) { kept[0] = lead(played) + kept[0].substr(ps.size()); break; }
            }
        }
        out = kept;
    }
    std::string text;
    for (auto& s : out) { if (s.empty()) continue; if (!text.empty()) text += ' '; text += s; }
    if (forms) {
        // every combination of the remaining wordings (at most 12), the written text first. The frame of a
        // combination joins the frames of its parts with '+'.
        std::vector<const Slot*> live;
        for (auto& sl : slots) if (text.find(sl.alts[0].second) != std::string::npos) live.push_back(&sl);
        std::vector<size_t> k(live.size(), 0);
        while (!live.empty() && forms->size() < 12) {
            std::string t = text, fr;
            for (size_t i = 0; i < live.size(); ++i) {
                const auto& orig = live[i]->alts[0].second;
                const auto& [f, w] = live[i]->alts[k[i]];
                const size_t at = t.find(orig);
                if (at == std::string::npos) continue;
                // an empty wording removes the sentence and the space before it
                if (w.empty() && at > 0 && t[at - 1] == ' ') t.erase(at - 1, orig.size() + 1);
                else t.replace(at, orig.size(), w);
                fr += (fr.empty() ? "" : "+") + f;
            }
            forms->push_back({fr, t});
            size_t i = live.size();
            while (i > 0 && ++k[i - 1] == live[i - 1]->alts.size()) { k[i - 1] = 0; --i; }
            if (i == 0) break;
        }
    }
    return text;
}

// How much the "what the move does" sentence weighs: tactics count more than quiet effects
static int purpose_prio(const Effects& e) {
    for (Kind k : e.good_kind)
        if (k == K_MATE || k == K_WIN || k == K_PROMO || k == K_FORK || k == K_CHECK || k == K_DISC_CHECK || k == K_ATTACK ||
            k == K_DISC_ATTACK || k == K_PIN || k == K_MATE_THREAT || k == K_THREAT || k == K_SKEWER || k == K_PARRY ||
            k == K_PILE_PINNED || k == K_REMOVE_DEF || k == K_RESCUE)
            return 75;
    return 40;
}

// ---------------------------------------------------------------- piece roles, batteries, weak squares More facts
// for the position description, all measured on the board and checked by test_explain_claims: the only guard of a
// mating square, a defender pinned to its king, a fork threat, a discovered attack ready to go, a battery against the
// king, doubled rooks on a file, a weak colour complex round the king, the more active king in an endgame, a rook
// behind a passed pawn.

// The position without the piece on `s`, same side to move, castling rights and en passant square dropped. Returns
// false when the result is not legal (the side not to move would be in check).
bool without_piece(const Position& pos, Square s, Position& out) {
    const std::string fen = pos.to_fen();
    const size_t sp = fen.find(' ');
    if (sp == std::string::npos) return false;
    std::string cells;
    for (char ch : fen.substr(0, sp)) {
        if (ch == '/') continue;
        if (ch >= '1' && ch <= '8') cells.append(size_t(ch - '0'), '.');
        else cells += ch;
    }
    if (cells.size() != 64) return false;
    cells[size_t((7 - int(rank_of(s))) * 8 + int(file_of(s)))] = '.';
    std::string board;
    for (int r = 0; r < 8; ++r) {
        int e = 0;
        for (int f = 0; f < 8; ++f) {
            const char ch = cells[size_t(r * 8 + f)];
            if (ch == '.') { ++e; continue; }
            if (e) board += char('0' + e);
            e = 0;
            board += ch;
        }
        if (e) board += char('0' + e);
        if (r < 7) board += '/';
    }
    std::istringstream is(fen.substr(sp + 1));
    std::string stm, cas, ep, h = "0", f = "1";
    is >> stm >> cas >> ep >> h >> f;
    if (!out.set_fen(board + " " + stm + " - - " + h + " " + f)) return false;
    const Color mover = out.side_to_move();
    return !(out.attackers_to(out.king_square(~mover)) & out.pieces(mover));
}

// The enemy slider that pins the piece on `s` to its own king, or SQ_NONE
Square pinned_by(const Position& pos, Square s) {
    const Piece pc = pos.piece_on(s);
    if (pc == NO_PIECE || type_of(pc) == KING) return SQ_NONE;
    const Color c = color_of(pc);
    const Square k = pos.king_square(c);
    if (!line_bb(k, s)) return SQ_NONE;
    const bool diag = file_of(k) != file_of(s) && rank_of(k) != rank_of(s);
    Bitboard sl = diag ? pos.pieces(~c, BISHOP, QUEEN) : pos.pieces(~c, ROOK, QUEEN);
    while (sl) {
        const Square p = pop_lsb(sl);
        if (!aligned(k, s, p)) continue;
        if (!(between_bb(k, p) & square_bb(s))) continue;          // s must lie between the king and the slider
        if ((between_bb(k, p) & pos.pieces()) == square_bb(s)) return p;
    }
    return SQ_NONE;
}

// The only guard against a mate in one. `q` has the attacking side to move. A piece is the guard when the attacker
// mates in one without it. It must also attack the mating square and be able to capture there after the move, which
// rules out a piece that merely blocked a line. Among several guards the one whose loss allows mate by the cheapest
// piece is chosen, then the least valuable guard. Returns the guard (SQ_NONE if none) and the mating move in `q`.
Square mate_guard(const Position& q, Move& mate) {
    if (q.in_check() || mate_in_one(q).is_ok()) return SQ_NONE;
    const Color def = ~q.side_to_move();
    Square best = SQ_NONE;
    int best_v = 1 << 20;
    for (Bitboard b = q.pieces(def) & ~q.pieces(KING); b; ) {
        const Square g = pop_lsb(b);
        Position w;
        if (!without_piece(q, g, w)) continue;
        const Move mw = mate_in_one(w);
        if (!mw.is_ok()) continue;
        const Move m = parse(q, move_to_uci(mw));
        if (!m.is_ok() || !(attacks_of(q, g, q.pieces()) & square_bb(m.to_sq()))) continue;
        Position a = q;
        StateInfo st;
        a.do_move(m, st);
        MoveList ml;
        MoveGen::generate_legal(a, ml);
        bool retakes = false;
        for (Move x : ml) if (x.from_sq() == g && x.to_sq() == m.to_sq()) retakes = true;
        if (!retakes) continue;
        const int v = VAL[type_of(q.piece_on(g))];
        if (v < best_v) { best_v = v; best = g; mate = m; }
    }
    return best;
}

// A piece of `def` (not the king) that is attacked and whose only defender is pinned to its king and so cannot take
// back. The piece looks defended and is not; plainly loose pieces have their own sentence. Returns the most valuable
// such piece, with the defender in `guard` and the pinning piece in `pinner`.
Square false_guard(const Position& pos, Color def, Square& guard, Square& pinner) {
    const auto loose = loose_pieces(pos, def);
    Square best = SQ_NONE;
    int best_v = 0;
    for (Bitboard b = pos.pieces(def) & ~pos.pieces(KING); b; ) {
        const Square x = pop_lsb(b);
        if (is_loose(loose, x) || !lowest_attacker(pos, x, ~def)) continue;
        const Bitboard d = pos.attackers_to(x) & pos.pieces(def);
        if (popcount(d) != 1) continue;
        const Square g = lsb(d);
        if (type_of(pos.piece_on(g)) == KING) continue;
        const Square p = pinned_by(pos, g);
        if (p == SQ_NONE || aligned(pos.king_square(def), g, x)) continue;   // a recapture along the pin line is legal
        if (p == x) continue;                                                 // taking the pinner is allowed
        const int v = VAL[type_of(pos.piece_on(x))];
        if (v > best_v) { best_v = v; best = x; guard = g; pinner = p; }
    }
    return best;
}

// A fork that the side to move in `q` threatens: after the move the piece attacks two real targets (the king, an
// undefended piece, or a piece worth more) and is not lost on its new square (static exchange >= 0). The most
// valuable pair is chosen. Returns the move, with the more valuable target in `t1` and the other in `t2`.
Move fork_threat(const Position& q, Square& t1, Square& t2) {
    if (q.in_check()) return Move();
    MoveList ml;
    MoveGen::generate_legal(q, ml);
    Move best;
    int best_v = 0;
    for (Move m : ml) {
        const PieceType pt = type_of(q.piece_on(m.from_sq()));
        if (pt == KING || m.type_of() == CASTLING || m.type_of() == PROMOTION) continue;
        if (!q.see_ge(m, 0)) continue;
        Position a = q;
        StateInfo st;
        a.do_move(m, st);
        auto tg = real_targets(a, m.to_sq());
        if (tg.size() < 2) continue;
        // a fork that ends in a trade of the forking piece is no threat
        bool taken = false;
        MoveList rl;
        MoveGen::generate_legal(a, rl, true);
        for (Move x : rl) if (x.to_sq() == m.to_sq() && a.see(x) >= -20) { taken = true; break; }
        if (taken) continue;
        auto val = [&](Square s) { const PieceType t = type_of(a.piece_on(s)); return t == KING ? 2000 : VAL[t]; };
        std::sort(tg.begin(), tg.end(), [&](Square x, Square y) { return val(x) > val(y); });
        // The more valuable target must be worth at least a rook. real_targets has already made sure that both are
        // undefended, worth more than the forking piece, or the king.
        if (val(tg[0]) < VAL[ROOK]) continue;
        const int v = val(tg[0]) + val(tg[1]) - VAL[pt];
        if (v > best_v) { best_v = v; best = m; t1 = tg[0]; t2 = tg[1]; }
    }
    return best;
}

// A discovered attack ready for `c`: one of its pieces (not a pawn) stands alone between its slider and the enemy
// king or queen and can move, and every legal move of it leaves the line. With `c` to move this can be played at once.
// Returns the slider, with the piece in between in `mid` and the king or queen in `target`.
Square discovery_ready(const Position& pos, Color c, Square& mid, Square& target) {
    if (pos.side_to_move() != c || pos.in_check()) return SQ_NONE;
    MoveList ml;
    MoveGen::generate_legal(pos, ml);
    for (PieceType tt : {KING, QUEEN}) {
        for (Bitboard tb = pos.pieces(~c, tt); tb; ) {
            const Square t = pop_lsb(tb);
            for (Bitboard sl = pos.pieces(c, BISHOP, QUEEN) | pos.pieces(c, ROOK); sl; ) {
                const Square s = pop_lsb(sl);
                const PieceType st = type_of(pos.piece_on(s));
                if (tt == QUEEN && st == QUEEN) continue;
                if (!line_bb(s, t)) continue;
                const bool diag = file_of(s) != file_of(t) && rank_of(s) != rank_of(t);
                if ((diag && st == ROOK) || (!diag && st == BISHOP)) continue;
                const Bitboard btw = between_bb(s, t) & pos.pieces();
                if (popcount(btw) != 1) continue;
                const Square m = lsb(btw);
                if (color_of(pos.piece_on(m)) != c || type_of(pos.piece_on(m)) == PAWN) continue;
                bool off = false, on = false;   // "any move" is not true of a king or rook that can stay on the line
                for (Move x : ml) if (x.from_sq() == m) ((line_bb(s, t) & square_bb(x.to_sq())) ? on : off) = true;
                if (!off || on) continue;
                mid = m; target = t;
                return s;
            }
        }
    }
    return SQ_NONE;
}

// A battery of `c` against the enemy king: two line pieces on one line with nothing between them (queen and bishop on
// a diagonal, queen and rook or two rooks on a file or rank), the front one attacking a square next to the king.
// Returns that square (SQ_NONE if none), with the two pieces in `front` and `rear`.
Square battery(const Position& pos, Color c, Square& front, Square& rear) {
    if (!pos.pieces(c, QUEEN) || opening_phase(pos) < 6) return SQ_NONE;   // a mating attack needs the queen and some
                                                                           // other piece
    // the squares next to the enemy king that are empty or hold one of its pawns
    const Bitboard ring = king_attacks_bb(pos.king_square(~c)) & ~pos.pieces(c) & ~(pos.pieces(~c) & ~pos.pieces(~c, PAWN));
    const Bitboard lines = pos.pieces(c, BISHOP, QUEEN) | pos.pieces(c, ROOK);
    for (Bitboard a = lines; a; ) {
        const Square s1 = pop_lsb(a);
        for (Bitboard b2 = a; b2; ) {
            const Square s2 = pop_lsb(b2);
            const PieceType p1 = type_of(pos.piece_on(s1)), p2 = type_of(pos.piece_on(s2));
            if (p1 != QUEEN && p2 != QUEEN) continue;
            if (!line_bb(s1, s2) || (between_bb(s1, s2) & pos.pieces())) continue;
            const bool diag = file_of(s1) != file_of(s2) && rank_of(s1) != rank_of(s2);
            const PieceType other = p1 == QUEEN ? p2 : p1;
            if ((diag && other == ROOK) || (!diag && other == BISHOP)) continue;
            for (int k = 0; k < 2; ++k) {
                const Square f = k ? s2 : s1, r = k ? s1 : s2;
                // the squares the front piece attacks further along the line, away from the rear piece
                Bitboard hit = attacks_of(pos, f, pos.pieces()) & line_bb(f, r) & ~between_bb(f, r) & ~square_bb(r) & ring;
                for (Bitboard h = hit; h; ) {
                    const Square t = pop_lsb(h);
                    if (between_bb(r, t) & square_bb(f)) { front = f; rear = r; return t; }
                }
            }
        }
    }
    return SQ_NONE;
}

// Two rooks of `c` on one open or half-open file with nothing between them. Returns the file or -1; `open` tells
// which kind.
int doubled_rooks(const Position& pos, Color c, bool& open) {
    const Bitboard r = pos.pieces(c, ROOK);
    if (popcount(r) < 2) return -1;
    for (Bitboard a = r; a; ) {
        const Square s1 = pop_lsb(a);
        for (Bitboard b = a; b; ) {
            const Square s2 = pop_lsb(b);
            if (file_of(s1) != file_of(s2) || (between_bb(s1, s2) & pos.pieces())) continue;
            const File f = file_of(s1);
            if (pos.pieces(c, PAWN) & file_bb(f)) continue;
            open = !(pos.pieces(~c, PAWN) & file_bb(f));
            return int(f);
        }
    }
    return -1;
}

// A weak colour complex in front of the king of `c`: at least two squares of one colour, one or two ranks ahead on
// the king's file or a neighbouring one, that no pawn of `c` covers or occupies. The other side must already attack
// one of them and still have its queen and the bishop of that colour, while `c` has lost its own. Returns the squares
// (0 if none); `dark` tells the colour.
Bitboard weak_colour(const Position& pos, Color c, bool& dark) {
    constexpr Bitboard Dark = 0xAA55AA55AA55AA55ULL;
    if (!pos.pieces(~c, QUEEN) || opening_phase(pos) < 8) return 0;
    const Square k = pos.king_square(c);
    if (relative_rank(c, k) > RANK_2) return 0;
    Bitboard cover = 0;
    for (Bitboard p = pos.pieces(c, PAWN); p; ) cover |= pawn_attacks_bb(c, pop_lsb(p));
    // the king's file and the two next to it, one and two ranks ahead
    Bitboard front = 0;
    for (int df = -1; df <= 1; ++df)
        for (int dr = 1; dr <= 2; ++dr) {
            const int f = int(file_of(k)) + df, r = int(rank_of(k)) + (c == WHITE ? dr : -dr);
            if (f >= 0 && f < 8 && r >= 0 && r < 8) front |= square_bb(make_square(File(f), Rank(r)));
        }
    const Bitboard zone = front & ~cover & ~pos.pieces(c, PAWN);
    for (int d = 1; d >= 0; --d) {
        const Bitboard colour_bb = d ? Dark : ~Dark;
        if (pos.pieces(c, BISHOP) & colour_bb) continue;
        if (!(pos.pieces(~c, BISHOP) & colour_bb)) continue;
        const Bitboard keep = zone & colour_bb;
        if (popcount(keep) < 2) continue;
        bool hit = false;   // the other side already attacks at least one of them
        for (Bitboard x = keep; x; ) hit |= (pos.attackers_to(pop_lsb(x)) & pos.pieces(~c)) != 0;
        if (hit) { dark = d != 0; return keep; }
    }
    return 0;
}

// Distance of a square from the four centre squares (0 on d4, e4, d5, e5; 3 in a corner)
int centre_distance(Square s) {
    const int f = int(file_of(s)), r = int(rank_of(s));
    return std::max(f < 4 ? 3 - f : f - 4, r < 4 ? 3 - r : r - 4);
}

// In an endgame without queens, the side whose king is at least two steps closer to the centre, or -1
int active_king(const Position& pos) {
    if (pos.pieces(QUEEN) || opening_phase(pos) > 8) return -1;
    const int dw = centre_distance(pos.king_square(WHITE)), db = centre_distance(pos.king_square(BLACK));
    if (dw + 2 <= db) return WHITE;
    if (db + 2 <= dw) return BLACK;
    return -1;
}

// A rook behind a passed pawn on its file with nothing between them, the pawn at least on its 4th rank. Returns the
// rook and sets `pawn`. The rook may belong to either side: it supports its own pawn or attacks the enemy's.
Square rook_behind_passer(const Position& pos, Square& pawn) {
    if (pos.pieces(QUEEN) || !pos.pieces(ROOK)) return SQ_NONE;
    for (Color c : {WHITE, BLACK})
        for (Bitboard pp = passed_pawns(pos, c); pp; ) {
            const Square p = pop_lsb(pp);
            if (relative_rank(c, p) < RANK_4) continue;
            for (Bitboard r = pos.pieces(ROOK) & file_bb(file_of(p)); r; ) {
                const Square s = pop_lsb(r);
                const bool behind = c == WHITE ? rank_of(s) < rank_of(p) : rank_of(s) > rank_of(p);
                if (!behind || (between_bb(s, p) & pos.pieces())) continue;
                pawn = p;
                return s;
            }
        }
    return SQ_NONE;
}

// Colour adjectives beyond colour(): feminine singular, plural, and declined German.
const char* colour_f(Color c) {   // la torre blanca, la tour blanche, белая ладья, a torre branca
    return c == WHITE ? L("white", "beyaz", "blanca", "weiße", "blanche", "белая", "branca", "सफ़ेद", "putih", "puti") : L("black", "siyah", "negra", "schwarze", "noire", "чёрная", "preta", "काली", "hitam", "itim");
}
const char* colour_pl(Color c) {  // las torres blancas, die weißen Türme, les tours blanches, белые ладьи, as torres brancas
    return c == WHITE ? L("white", "beyaz", "blancas", "weißen", "blanches", "белые", "brancas", "सफ़ेद", "putih", "puti") : L("black", "siyah", "negras", "schwarzen", "noires", "чёрные", "pretas", "काले", "hitam", "itim");
}
std::string de_king(Color c, Case k) {   // der weiße König / dem schwarzen König
    const std::string a = c == WHITE ? "weiß" : "schwarz";
    return k == DAT ? "dem " + a + "en König" : k == ACC ? "den " + a + "en König" : "der " + a + "e König";
}
std::string de_von(const std::string& dat) {   // "dem Läufer auf c6" -> "vom Läufer auf c6", "der Dame" -> "von der Dame"
    return dat.rfind("dem ", 0) == 0 ? "vom " + dat.substr(4) : "von " + dat;
}
std::string strip_check(std::string s) {
    while (!s.empty() && (s.back() == '+' || s.back() == '#')) s.pop_back();
    return s;
}

// ---- the sentences

std::string say_mate_guard(const Position& pos, Square g, const std::string& m) {
    const Color c = color_of(pos.piece_on(g));
    const PieceType pt = type_of(pos.piece_on(g));
    const std::string P = capitalize(piece_on_sq(pos, g));
    return X8(P + " es la única pieza que impide " + m + " mate.", "Nur " + piece_on_sq(pos, g) + " verhindert " + m + " matt.",
              P + " est la seule pièce qui empêche " + m + " mat.", "Только " + art(pt) + " на " + sq(g) + " не даёт поставить мат ходом " + m + ".",
              P + " é a única peça que impede " + m + " mate.",
                        P + " इकलौता मोहरा है जो " + m + " की मात रोक रहा है.",
                        P + " adalah satu-satunya buah yang mencegah mat " + m + ".",
                        "Ang " + piece_on_sq(pos, g) + " ang tanging piyesang pumipigil sa mate na " + m + ".")
           g_tr ? sides(c) + " " + piece_on_sq(pos, g, POSS) + ", " + m + " matını önleyen tek taş."
                : P + " is the only piece stopping " + m + " mate.";
}

std::string say_false_guard(const Position& pos, Square x, Square g) {
    const Color c = color_of(pos.piece_on(x));
    const PieceType xt = type_of(pos.piece_on(x)), gt = type_of(pos.piece_on(g));
    const bool fx = fem(xt), fg = fem(gt);
    return X8(capitalize(piece_on_sq(pos, x, DAT)) + " solo " + (fx ? "la" : "lo") + " defiende " + piece_on_sq(pos, g) + ", que está " + (fg ? "clavada" : "clavado") + " al rey.",
              capitalize(piece_on_sq(pos, x)) + " wird nur " + de_von(piece_on_sq(pos, g, DAT)) + " gedeckt, und " + (fg ? "die" : "der") + " ist an den König gefesselt.",
              capitalize(piece_on_sq(pos, x)) + " n'est " + (fx ? "défendue" : "défendu") + " que par " + piece_on_sq(pos, g) + ", " + (fg ? "clouée" : "cloué") + " au roi.",
              capitalize(art(xt, ACC)) + " на " + sq(x) + " защищает только " + art(gt) + " на " + sq(g) + ", а " + (fg ? "она связана" : "он связан") + " с королём.",
              capitalize(piece_on_sq(pos, x)) + " só é " + (fx ? "defendida" : "defendido") + (fg ? " pela " : " pelo ") + piece_name(gt) + " de " + sq(g) + ", que está " + (fg ? "cravada" : "cravado") + " no rei.",
                        piece_on_sq(pos, x, ACC) + " का बचाव सिर्फ़ " + piece_on_sq(pos, g) + " कर रहा है, जो राजा के आगे पिन है.",
                        capitalize(piece_on_sq(pos, x)) + " hanya dibela oleh " + piece_on_sq(pos, g) + ", yang terikat ke raja.",
                        "Ang " + piece_on_sq(pos, x) + " ay ipinagtatanggol lang ng " + piece_on_sq(pos, g) + ", na naka-pin sa hari.")
           g_tr ? sqc(x, LOC) + "ki " + colour(c) + " " + pn(xt, ACC) + " yalnızca " + piece_on_sq(pos, g) + " koruyor, o da şaha bağlı."
                : capitalize(piece_on_sq(pos, x)) + " is defended only by " + piece_on_sq(pos, g) + ", which is pinned to the king.";
}

std::string say_fork(const Position& q, Move m, Square t1, Square t2) {
    const Color c = q.side_to_move();
    const std::string s = san(q, m);
    auto two = [&](Case k, const char* conj) { return piece_on_sq(q, t1, k) + conj + piece_on_sq(q, t2, k); };
    return X8(SIDE(c) + " amenazan " + s + ", con ataque doble " + two(DAT, " y ") + ".",
              SIDE(c) + " droht " + s + " mit einer Gabel gegen " + two(ACC, " und ") + ".",
              SIDE(c) + " menacent " + s + ", une fourchette sur " + two(NOM, " et ") + ".",
              SIDE(c) + " угрожают ходом " + s + ", который нападает сразу на " + two(ACC, " и ") + ".",
              SIDE(c) + " ameaçam " + s + ", atacando ao mesmo tempo " + two(NOM, " e ") + ".",
                        std::string(side_name(c)) + " " + s + " की धमकी दे रहा है, जिससे " + two(ACC, " और ") + " पर एक साथ हमला होगा.",
                        std::string(side_name(c)) + " mengancam " + s + ", yang menggarpu " + two(NOM, " dan ") + ".",
                        "Nagbabanta ang " + std::string(side_name(c)) + " ng " + s + ", na fork sa " + two(NOM, " at sa ") + ".")
           g_tr ? side(c) + ", " + move_word(s, INS) + " " + two(ACC, " ve ") + " çatallamayı tehdit ediyor."
                : std::string(side_name(c)) + " threatens " + s + ", forking " + two(NOM, " and ") + ".";
}

std::string say_discovery(const Position& pos, Square s, Square m, Square t) {
    const bool king = type_of(pos.piece_on(t)) == KING;
    const Color c = color_of(pos.piece_on(m));
    const PieceType mt = type_of(pos.piece_on(m));
    return X8("Si " + piece_on_sq(pos, m) + " se mueve, " + piece_on_sq(pos, s) + " ataca " + piece_on_sq(pos, t, DAT) + (king ? " (jaque a la descubierta)." : "."),
              "Zieht " + piece_on_sq(pos, m) + ", greift " + piece_on_sq(pos, s) + " " + piece_on_sq(pos, t, ACC) + " an" + (king ? " (Abzugsschach)." : "."),
              "Si " + piece_on_sq(pos, m) + " bouge, " + piece_on_sq(pos, s) + " attaque " + piece_on_sq(pos, t) + (king ? " (échec à la découverte)." : "."),
              "Если " + art(mt) + " на " + sq(m) + " уйдёт" + ", " + piece_on_sq(pos, s) + " нападёт на " + piece_on_sq(pos, t, ACC) + (king ? " (вскрытый шах)." : "."),
              "Se " + piece_on_sq(pos, m) + " se mover, " + piece_on_sq(pos, s) + " ataca " + piece_on_sq(pos, t) + (king ? " (xeque descoberto)." : "."),
                        piece_on_sq(pos, m, ACC) + " की कोई भी चाल " + piece_on_sq(pos, s, ACC) + " का " + piece_on_sq(pos, t, ACC) + " पर हमला खोल देगी" + (king ? ": खुली शह." : "."),
                        "Langkah apa pun dari " + piece_on_sq(pos, m) + " membuka serangan " + piece_on_sq(pos, s) + " terhadap " + piece_on_sq(pos, t) + (king ? ", sebuah skak terbuka." : "."),
                        "Anumang tira ng " + piece_on_sq(pos, m) + " ay magbubukas ng atake ng " + piece_on_sq(pos, s) + " sa " + piece_on_sq(pos, t) + (king ? ", isang discovered check." : "."))
           g_tr ? sides(c) + " " + piece_on_sq(pos, m, POSS) + " çekildiğinde " + piece_on_sq(pos, s) + " " + piece_on_sq(pos, t, ACC) + " görür" + (king ? "; bu açarak şah olur." : ".")
                : "Any move of " + piece_on_sq(pos, m) + " uncovers " + piece_on_sq(pos, s) + " against " + piece_on_sq(pos, t) + (king ? ", a discovered check." : ".");
}

std::string say_battery(const Position& pos, Color c, Square f, Square r, Square t) {
    const PieceType a = type_of(pos.piece_on(r)), b = type_of(pos.piece_on(f));
    return X8("Por parte de " + side(c) + ", " + art(a) + " de " + sq(r) + " y " + art(b) + " de " + sq(f) + " apuntan juntos a " + sq(t) + ", al lado del rey " + colour(~c) + ".",
              "Bei " + side(c) + " zielen " + art(a) + " auf " + sq(r) + " und " + art(b) + " auf " + sq(f) + " gemeinsam auf " + sq(t) + " neben " + de_king(~c, DAT) + ".",
              "Chez " + side(c) + ", " + art(a) + " en " + sq(r) + " et " + art(b) + " en " + sq(f) + " visent ensemble " + sq(t) + ", près du roi " + colour(~c) + ".",
              "У " + side(c, GEN) + " " + art(a) + " на " + sq(r) + " и " + art(b) + " на " + sq(f) + " вместе бьют по " + sq(t) + " рядом с " + ru_king(~c, INS) + ".",
              "Do lado " + side(c, GEN) + ", " + art(a) + " de " + sq(r) + " e " + art(b) + " de " + sq(f) + " miram juntos " + sq(t) + ", ao lado do rei " + colour(~c) + ".",
                        sq(r) + " पर " + hs(c) + " का " + piece_name(a) + " और " + sq(f) + " का " + piece_name(b) + " मिलकर " + sq(t) + " पर निशाना साधे हैं, जो " + hs(~c) + " के राजा के बग़ल में है.",
                        capitalize(std::string(piece_name(a))) + " " + sides(c) + " di " + sq(r) + " dan " + piece_name(b) + " di " + sq(f) + " berbaris mengincar " + sq(t) + ", di sebelah raja " + sides(~c) + ".",
                        "Ang " + std::string(piece_name(a)) + " " + sides(c) + " sa " + sq(r) + " at ang " + piece_name(b) + " sa " + sq(f) + " ay nakahanay patungo sa " + sq(t) + ", katabi ng hari " + sides(~c) + ".")
           g_tr ? sides(c) + " " + sqc(r, LOC) + "ki " + pn(a, POSS) + " ve " + sqc(f, LOC) + "ki " + pn(b, POSS) + ", " + side(~c) + " şahın yanındaki " + sqc(t, DAT) + " karşı aynı çizgide dizilmiş."
                : sides(c) + " " + piece_name(a) + " on " + sq(r) + " and " + piece_name(b) + " on " + sq(f) + " line up against " + sq(t) + ", next to " + sides(~c) + " king.";
}

std::string say_doubled(Color c, int f, bool open) {
    const std::string l(1, char('a' + f));
    return X8(std::string("Las torres ") + colour_pl(c) + (open ? " están dobladas en la columna abierta " : " están dobladas en la columna semiabierta ") + l + ".",
              std::string("Die ") + colour_pl(c) + (open ? " Türme sind auf der offenen " : " Türme sind auf der halboffenen ") + l + "-Linie verdoppelt.",
              std::string("Les tours ") + colour_pl(c) + (open ? " sont doublées sur la colonne ouverte " : " sont doublées sur la colonne semi-ouverte ") + l + ".",
              capitalize(colour_pl(c)) + std::string(open ? " ладьи сдвоены по открытой вертикали " : " ладьи сдвоены по полуоткрытой вертикали ") + l + ".",
              std::string("As torres ") + colour_pl(c) + (open ? " estão dobradas na coluna aberta " : " estão dobradas na coluna semiaberta ") + l + ".",
                        std::string(hs(c)) + " के हाथी " + (open ? "खुली " : "आधी खुली ") + l + "-फ़ाइल पर दोहरे हैं.",
                        "Kedua benteng " + sides(c) + " berganda di lajur " + l + (open ? " yang terbuka." : " yang setengah terbuka."),
                        "Doble ang mga rook " + sides(c) + " sa " + (open ? "bukas na " : "half-open na ") + l + "-file.")
           g_tr ? sides(c) + " kaleleri " + (open ? "açık " : "yarı açık ") + l + " hattında katlanmış."
                : sides(c) + " rooks are doubled on the " + (open ? "open " : "half-open ") + l + "-file.";
}

std::string say_weak_colour(Color c, Bitboard w, bool dark) {
    std::vector<Square> ss;
    for (Bitboard b = w; b; ) ss.push_back(pop_lsb(b));
    std::sort(ss.begin(), ss.end(), [](Square x, Square y) { return file_of(x) != file_of(y) ? file_of(x) < file_of(y) : rank_of(x) < rank_of(y); });
    std::vector<std::string> v;
    for (Square x : ss) v.push_back(sq(x));
    const std::string l = join_list(v);
    return X8(std::string("Ningún peón ") + colour(c) + " cubre las casillas " + (dark ? "oscuras " : "claras ") + l + " delante del rey " + colour(c) + ", y " + side(c) + " no tienen alfil de casillas " + (dark ? "oscuras." : "claras."),
              std::string("Kein ") + (c == WHITE ? "weißer" : "schwarzer") + " Bauer deckt die " + (dark ? "dunklen" : "hellen") + " Felder " + l + " vor " + de_king(c, DAT) + ", und " + side(c) + " hat keinen " + (dark ? "schwarzfeldrigen" : "weißfeldrigen") + " Läufer.",
              std::string("Aucun pion ") + colour(c) + " ne couvre les cases " + (dark ? "noires " : "blanches ") + l + " devant le roi " + colour(c) + ", et " + side(c) + " n'ont pas de fou de cases " + (dark ? "noires." : "blanches."),
              std::string("Ни одна ") + colour_f(c) + " пешка не защищает " + (dark ? "тёмные" : "светлые") + " поля " + l + " перед " + ru_king(c, INS) + ", а " + (dark ? "чернопольного" : "белопольного") + " слона у " + side(c, GEN) + " нет.",
              std::string("Nenhum peão ") + colour(c) + " cobre as casas " + (dark ? "escuras " : "claras ") + l + " à frente do rei " + colour(c) + ", e " + side(c) + " não têm bispo de casas " + (dark ? "escuras." : "claras."),
                        std::string(hs(c)) + " के राजा के सामने के " + (dark ? "गहरे" : "हल्के") + " खानों " + l + " को कोई " + hc(c) + " प्यादा नहीं ढकता, और " + hs(c) + " के पास " + (dark ? "गहरे" : "हल्के") + " खानों का ऊँट नहीं है.",
                        std::string("Tidak ada bidak ") + colour(c) + " yang menjaga petak " + (dark ? "gelap " : "terang ") + l + " di depan raja " + sides(c) + ", dan " + side_name(c) + " tidak punya gajah petak " + (dark ? "gelap" : "terang") + ".",
                        std::string("Walang ") + fk(c) + "pawn na nagbabantay sa mga " + (dark ? "madilim" : "maliwanag") + " na square na " + l + " sa harap ng hari " + sides(c) + ", at walang bishop ang " + side_name(c) + " sa mga " + (dark ? "madilim" : "maliwanag") + " na square.")
           g_tr ? side(c) + " şahın önündeki " + (dark ? "siyah" : "beyaz") + " " + l + " karelerini hiçbir " + colour(c) + " piyon korumuyor ve " + sides(c) + " " + (dark ? "siyah" : "beyaz") + " kareli fili yok."
                : std::string("No ") + colour(c) + " pawn covers the " + (dark ? "dark" : "light") + " squares " + l + " in front of " + sides(c) + " king, and " + side_name(c) + " has no " + (dark ? "dark" : "light") + "-squared bishop.";
}

std::string say_active_king(const Position& pos, Color c) {
    const Square a = pos.king_square(c), b = pos.king_square(~c);
    return X8("El rey " + std::string(colour(c)) + " de " + sq(a) + " está mucho más cerca del centro que el rey " + colour(~c) + " de " + sq(b) + ".",
              capitalize(de_king(c, NOM)) + " auf " + sq(a) + " steht viel näher am Zentrum als " + de_king(~c, NOM) + " auf " + sq(b) + ".",
              "Le roi " + std::string(colour(c)) + " en " + sq(a) + " est bien plus près du centre que le roi " + colour(~c) + " en " + sq(b) + ".",
              capitalize(ru_king(c, NOM)) + " на " + sq(a) + " стоит гораздо ближе к центру, чем " + ru_king(~c, NOM) + " на " + sq(b) + ".",
              "O rei " + std::string(colour(c)) + " de " + sq(a) + " está muito mais perto do centro que o rei " + colour(~c) + " de " + sq(b) + ".",
                        sq(a) + " पर " + hs(c) + " का राजा " + sq(b) + " पर " + hs(~c) + " के राजा से केंद्र के कहीं ज़्यादा क़रीब है.",
                        "Raja " + sides(c) + " di " + sq(a) + " jauh lebih dekat ke pusat daripada raja " + sides(~c) + " di " + sq(b) + ".",
                        "Ang hari " + sides(c) + " sa " + sq(a) + " ay di-hamak na mas malapit sa gitna kaysa sa hari " + sides(~c) + " sa " + sq(b) + ".")
           g_tr ? sides(c) + " " + sqc(a, LOC) + "ki şahı, " + sides(~c) + " " + sqc(b, LOC) + "ki şahından çok daha merkezde."
                : sides(c) + " king on " + sq(a) + " is much closer to the centre than " + sides(~c) + " king on " + sq(b) + ".";
}

std::string say_rook_behind(const Position& pos, Square r, Square p) {
    const Color rc = color_of(pos.piece_on(r)), pc = color_of(pos.piece_on(p));
    if (rc == pc)
        return X8("La torre " + std::string(colour_f(rc)) + " de " + sq(r) + " está detrás de su peón pasado de " + sq(p) + " y apoya su avance.",
                  capitalize(std::string(rc == WHITE ? "der weiße" : "der schwarze")) + " Turm auf " + sq(r) + " steht hinter seinem Freibauern auf " + sq(p) + " und unterstützt seinen Vormarsch.",
                  "La tour " + std::string(colour_f(rc)) + " en " + sq(r) + " se tient derrière son pion passé en " + sq(p) + " et soutient son avance.",
                  capitalize(colour_f(rc)) + std::string(" ладья на ") + sq(r) + " стоит позади своей проходной на " + sq(p) + " и поддерживает её продвижение.",
                  "A torre " + std::string(colour_f(rc)) + " de " + sq(r) + " está atrás do seu peão passado de " + sq(p) + " e apoia o avanço.",
                        sq(r) + " पर " + hs(rc) + " का हाथी " + sq(p) + " के अपने पास्ड प्यादे के पीछे है और उसे आगे बढ़ने में मदद देता है.",
                        "Benteng " + sides(rc) + " di " + sq(r) + " berdiri di belakang bidak bebasnya di " + sq(p) + " dan mendukung majunya.",
                        "Ang rook " + sides(rc) + " sa " + sq(r) + " ay nasa likod ng sarili nitong passed pawn sa " + sq(p) + " at sumusuporta sa pagsulong nito.")
               g_tr ? sides(rc) + " " + sqc(r, LOC) + "ki kalesi " + sqc(p, LOC) + "ki geçer piyonunun arkasında duruyor ve ilerleyişini destekliyor."
                    : sides(rc) + " rook on " + sq(r) + " stands behind its passed pawn on " + sq(p) + " and supports its advance.";
    return X8("La torre " + std::string(colour_f(rc)) + " de " + sq(r) + " ataca por detrás al peón pasado " + colour(pc) + " de " + sq(p) + ".",
              capitalize(std::string(rc == WHITE ? "der weiße" : "der schwarze")) + " Turm auf " + sq(r) + " greift den " + (pc == WHITE ? "weißen" : "schwarzen") + " Freibauern auf " + sq(p) + " von hinten an.",
              "La tour " + std::string(colour_f(rc)) + " en " + sq(r) + " attaque par derrière le pion passé " + colour(pc) + " en " + sq(p) + ".",
              capitalize(colour_f(rc)) + std::string(" ладья на ") + sq(r) + " атакует проходную " + side(pc, GEN) + " на " + sq(p) + " сзади.",
              "A torre " + std::string(colour_f(rc)) + " de " + sq(r) + " ataca por trás o peão passado " + colour(pc) + " de " + sq(p) + ".",
                        sq(r) + " पर " + hs(rc) + " का हाथी " + sq(p) + " पर " + hs(pc) + " के पास्ड प्यादे पर पीछे से हमला कर रहा है.",
                        "Benteng " + sides(rc) + " di " + sq(r) + " menyerang bidak bebas " + sides(pc) + " di " + sq(p) + " dari belakang.",
                        "Ang rook " + sides(rc) + " sa " + sq(r) + " ay umaatake mula sa likod sa passed pawn " + sides(pc) + " sa " + sq(p) + ".")
           g_tr ? sides(rc) + " " + sqc(r, LOC) + "ki kalesi, " + sides(pc) + " " + sqc(p, LOC) + "ki geçer piyonuna arkadan saldırıyor."
                : sides(rc) + " rook on " + sq(r) + " attacks " + sides(pc) + " passed pawn on " + sq(p) + " from behind.";
}

// ---------------------------------------------------------------- position description

// side c has bishops on both colours and the other side does not
static bool bishop_pair_only(const Position& pos, Color c) {
    constexpr Bitboard Dark = 0xAA55AA55AA55AA55ULL;
    auto pair = [&](Color x) { const Bitboard b = pos.pieces(x, BISHOP); return (b & Dark) && (b & ~Dark); };
    return pair(c) && !pair(~c);
}

// The key defender: the knight or bishop that its side can spare least. Each minor piece is taken off the board in
// turn and the position is searched with the opponent to move, first with a cheap search and then, for the one that
// stands out, at GATE_DEPTH. It counts when the score drops by at least two pawns more than the piece is worth and
// clearly more than for any other minor piece of its side, and when the search shows what happens: mate, or a gain of
// at least the exchange within five plies, on squares that the piece guards (guards_line). Only positions that are roughly in balance qualify. `line` is the line
// found, starting from `q`, the position without the piece and with the opponent to move.
struct KeyPiece { Square s = SQ_NONE; Position q; std::vector<Move> line; int gain = 0; bool mate = false; };

// Does the piece defend against the line, by guarding a square that the other side goes to in it? A piece
// that only stands in the way does not: a move that goes through its square and ends where it guards nothing is
// possible only because the piece is gone.
bool guards_line(PieceType pt, const KeyPiece& k) {
    Position q = k.q;
    std::deque<StateInfo> st;
    bool guards = false;
    for (size_t i = 0; i < k.line.size(); ++i) {
        const Move m = k.line[i];
        if (i % 2 == 0 && m.type_of() != CASTLING) {
            const bool hit = attacks_bb(pt, k.s, q.pieces()) & square_bb(m.to_sq());
            if (!hit && (between_bb(m.from_sq(), m.to_sq()) & square_bb(k.s))) return false;
            guards |= hit;
        }
        st.emplace_back();
        q.do_move(m, st.back());
    }
    return guards;
}

bool key_piece(const Position& pos, KeyPiece& out) {
    if (pos.in_check() || opening_phase(pos) < 8) return false;
    int best = 0;
    for (Color def : {WHITE, BLACK}) {
        Position p = pos;
        if (pos.side_to_move() == def) {
            StateInfo st;
            Position x = pos;
            x.do_null_move(st);
            if (!p.set_fen(x.to_fen())) continue;
        }
        // one side is already winning, or the side to move wins something at once
        const int quick = gate_search(p, 3);
        if (std::abs(quick) > 350) return false;
        int top = 0, second = 0;
        KeyPiece k;
        for (Bitboard b = pos.pieces(def) & (pos.pieces(KNIGHT) | pos.pieces(BISHOP)); b; ) {
            const Square s = pop_lsb(b);
            Position q;
            if (!without_piece(p, s, q)) continue;
            const int d = gate_search(q, 3) - quick - VAL[type_of(pos.piece_on(s))];
            if (d <= top) { second = std::max(second, d); continue; }
            second = top;
            top = d;
            k.s = s; k.q = q;
        }
        if (top < 150 || top < second + 100) continue;
        const int now = gate_search(p, GATE_DEPTH);
        if (std::abs(now) > 300) return false;
        const Search::SearchResult r = gate_run(k.q, GATE_DEPTH);
        top = std::clamp(int(r.score), -3000, 3000) - now - VAL[type_of(pos.piece_on(k.s))];
        if (top < 200 || top <= best) continue;
        k.line.assign(r.pv.moves, r.pv.moves + r.pv.length);
        const LineMaterial lm = line_material(k.q, k.line, ~def, 5);
        if (!lm.settle || lm.settle > k.line.size() || (!lm.mate && lm.delta < 150)) continue;
        k.line.resize(lm.settle);
        if (!guards_line(type_of(pos.piece_on(k.s)), k)) continue;
        k.gain = lm.delta; k.mate = lm.mate;
        best = top;
        out = k;
    }
    return best > 0;
}

// "Black's knight on f6 is the key defender: without it, 14.Qg4 g6 15.Bxf8 wins the exchange."
std::string say_key_piece(const Position& pos, const KeyPiece& k, int fm) {
    const Color def = color_of(pos.piece_on(k.s));
    const PieceType pt = type_of(pos.piece_on(k.s));
    const std::string line = line_san(k.q, fm, k.line, k.line.size()), mw = gain_words(k.q, k.line, ~def, k.gain, k.line.size()), p = piece_on_sq(pos, k.s);
    switch (g_l) {
        case TR: return "Kilit savunmacı " + sides(def) + " " + sqc(k.s, LOC) + "ki " + pn(pt, POSS) + ": o olmasa " + line + (k.mate ? " mat ederdi." : " ile " + side(~def) + " " + mw + " kazanırdı.");
        case ES: return capitalize(p) + " es el defensor clave " + sides(def) + ": sin él, " + line + (k.mate ? " sería mate." : " ganaría " + mw + ".");
        case DE: return capitalize(p) + " ist der wichtigste Verteidiger von " + side(def) + ": Ohne ihn " + (k.mate ? "folgt Matt mit " + line + "." : "gewinnt " + line + " " + mw + ".");
        case FR: return capitalize(p) + " est le défenseur clé " + sides(def) + " : sans lui, " + line + (k.mate ? " ferait mat." : " gagnerait " + mw + ".");
        case RU: return capitalize(p) + " — ключевой защитник " + sides(def) + ": без него " + line + (k.mate ? " ставит мат." : " выигрывает " + mw + ".");
        case PT: return capitalize(p) + " é o defensor-chave " + sides(def) + ": sem ele, " + line + (k.mate ? " daria mate." : " ganharia " + mw + ".");
        case HI: return sq(k.s) + " पर " + hs(def) + " का " + hn(pt) + " सबसे अहम रक्षक है: उसके बिना " + line + (k.mate ? " मात है." : " " + mw + " जीत लेता है.");
        case ID: return capitalize(std::string(piece_name(pt))) + " " + sides(def) + " di " + sq(k.s) + " adalah pelindung kunci: tanpanya, " + line + (k.mate ? " berujung mat." : " memenangkan " + mw + ".");
        case FIL: return "Ang " + std::string(piece_name(pt)) + " " + sides(def) + " sa " + sq(k.s) + " ang pangunahing tagapagtanggol: kung wala ito, " + line + (k.mate ? " ay mate." : " ay mananalo ng " + mw + ".");
        default: return sides(def) + " " + piece_on_sq_bare(pos, k.s) + " is the key defender: without it, " + line + (k.mate ? " is mate." : " wins " + mw + ".");
    }
}

// A passive rook in a rook ending: on its first two ranks, the only guard of a pawn that the other rook attacks.
// Returns that rook, with the pawn in `pawn` and the other rook in `active`.
Square passive_rook(const Position& pos, Square& pawn, Square& active) {
    if (pos.pieces(QUEEN) || pos.pieces(KNIGHT, BISHOP) || pos.in_check()) return SQ_NONE;
    for (Color c : {WHITE, BLACK}) if (popcount(pos.pieces(c, ROOK)) != 1) return SQ_NONE;
    Square found = SQ_NONE;
    for (Color c : {WHITE, BLACK}) {
        const Square r = lsb(pos.pieces(c, ROOK)), o = lsb(pos.pieces(~c, ROOK));
        if (relative_rank(c, r) > RANK_2 || relative_rank(~c, o) <= RANK_2) continue;
        for (Bitboard b = pos.pieces(c, PAWN) & attacks_of(pos, o, pos.pieces()); b; ) {
            const Square p = pop_lsb(b);
            if ((pos.attackers_to(p) & pos.pieces(c)) != square_bb(r)) continue;
            if (found != SQ_NONE && found != r) return SQ_NONE;   // both rooks are tied down
            found = r; pawn = p; active = o;
            break;
        }
    }
    return found;
}

std::string say_passive_rook(const Position& pos, Square r, Square p, Square o) {
    const Color c = color_of(pos.piece_on(r));
    switch (g_l) {
        case TR: return sides(c) + " " + sqc(r, LOC) + "ki kalesi pasif: " + sqc(o, LOC) + "ki kaleye karşı " + sqc(p, LOC) + "ki piyonu korumak zorunda.";
        case ES: return "La torre " + std::string(colour_f(c)) + " de " + sq(r) + " está pasiva: tiene que defender el peón de " + sq(p) + " contra la torre de " + sq(o) + ".";
        case DE: return std::string("Der ") + (c == WHITE ? "weiße" : "schwarze") + " Turm auf " + sq(r) + " steht passiv: Er muss den Bauern auf " + sq(p) + " gegen den Turm auf " + sq(o) + " decken.";
        case FR: return "La tour " + std::string(colour_f(c)) + " en " + sq(r) + " est passive : elle doit défendre le pion en " + sq(p) + " contre la tour en " + sq(o) + ".";
        case RU: return capitalize(colour_f(c)) + " ладья на " + sq(r) + " пассивна: она вынуждена защищать пешку " + sq(p) + " от ладьи на " + sq(o) + ".";
        case PT: return "A torre " + std::string(colour_f(c)) + " de " + sq(r) + " está passiva: tem de defender o peão de " + sq(p) + " contra a torre de " + sq(o) + ".";
        case HI: return sq(r) + " पर " + hs(c) + " का हाथी निष्क्रिय है: उसे " + sq(o) + " के हाथी से " + sq(p) + " के प्यादे की रक्षा करनी पड़ती है.";
        case ID: return "Benteng " + sides(c) + " di " + sq(r) + " pasif: ia harus menjaga bidak di " + sq(p) + " dari benteng di " + sq(o) + ".";
        case FIL: return "Pasibo ang rook " + sides(c) + " sa " + sq(r) + ": kailangan nitong bantayan ang pawn sa " + sq(p) + " laban sa rook sa " + sq(o) + ".";
        default: return sides(c) + " rook on " + sq(r) + " is passive: it has to guard the pawn on " + sq(p) + " against the rook on " + sq(o) + ".";
    }
}

// How open the position is, for judging the bishop pair: 1 = open (at most ten pawns, at most two of them on the d-
// and e-files, at most one pair blocking each other), -1 = closed (three or more pairs block each other), 0 = in
// between
int openness(const Position& pos) {
    const Bitboard w = pos.pieces(WHITE, PAWN), b = pos.pieces(BLACK, PAWN);
    const int rams = popcount((w << 8) & b);
    if (rams >= 3) return -1;
    return rams <= 1 && popcount(w | b) <= 10 && popcount((w | b) & (file_bb(FILE_D) | file_bb(FILE_E))) <= 2 ? 1 : 0;
}

// A second weakness. The opponent has one weak pawn (isolated or backward) that is guarded at least as often as it is
// attacked, the engine's line wins nothing by force in its first six plies, and it plays a pawn break of ours at
// least three files away from that pawn. The caller makes sure that `us` is winning. Returns the break (from, to) and
// the weak pawn.
bool second_weakness(const Position& pos, Color us, const std::vector<Move>& line, Square& weak, Square& from, Square& to) {
    Bitboard w = isolated_pawns(pos, ~us);
    if (const Square b = backward_pawn(pos, ~us); b != SQ_NONE) w |= square_bb(b);
    if (popcount(w) != 1 || line.size() < 4 || opening_phase(pos) < 4) return false;
    weak = lsb(w);
    const int att = popcount(pos.attackers_to(weak) & pos.pieces(us)), def = popcount(pos.attackers_to(weak) & pos.pieces(~us));
    if (!def || def < att) return false;
    const LineMaterial lm = line_material(pos, line, us, 6);
    if (lm.mate || lm.delta >= 80) return false;
    Position p = pos;
    std::deque<StateInfo> st;
    for (size_t i = 0; i < line.size() && i < 8; ++i) {
        const Move m = line[i];
        const bool ours = p.side_to_move() == us;
        if (ours && type_of(p.piece_on(m.from_sq())) == PAWN && !p.is_capture(m) && m.type_of() == NORMAL &&
            std::abs(int(file_of(m.from_sq())) - int(file_of(weak))) >= 3 &&
            (pawn_attacks_bb(us, m.to_sq()) & p.pieces(~us, PAWN))) {
            from = m.from_sq(); to = m.to_sq();
            return true;
        }
        st.emplace_back();
        p.do_move(m, st.back());
    }
    return false;
}

std::string say_second_weakness(Color us, Square weak, Square from, Square to) {
    const std::string w = sq(weak), b = std::string(us == WHITE ? "" : "...") + sq(from) + "-" + sq(to);
    const bool king = file_of(to) >= FILE_E;
    switch (g_l) {
        case TR: return sqc(weak, LOC) + "ki piyon zayıf ama yeterince korunuyor; " + side(us) + " " + b + " ile " + (king ? "şah" : "vezir") + " kanadında ikinci bir hedef açabilir.";
        case ES: return "El peón de " + w + " es débil, pero está bien defendido; con " + b + " " + side(us) + " pueden abrir un segundo frente en el flanco de " + (king ? "rey" : "dama") + ".";
        case DE: return "Der Bauer auf " + w + " ist schwach, aber ausreichend gedeckt; mit " + b + " kann " + side(us) + " am " + (king ? "Königsflügel" : "Damenflügel") + " eine zweite Front eröffnen.";
        case FR: return "Le pion en " + w + " est faible mais bien défendu ; avec " + b + ", " + side(us) + " peuvent ouvrir un second front à l'aile " + (king ? "roi" : "dame") + ".";
        case RU: return "Пешка на " + w + " слаба, но надёжно защищена; ходом " + b + " " + side(us) + " могут открыть второй фронт на " + (king ? "королевском" : "ферзевом") + " фланге.";
        case PT: return "O peão de " + w + " é fraco, mas está bem defendido; com " + b + ", " + side(us) + " podem abrir uma segunda frente na ala " + (king ? "do rei" : "da dama") + ".";
        case HI: return w + " का प्यादा कमज़ोर है पर अच्छी तरह सुरक्षित है; " + b + " से " + side_name(us) + (king ? " किंगसाइड" : " क्वीनसाइड") + " पर दूसरा मोर्चा खोल सकता है.";
        case ID: return "Bidak di " + w + " lemah tetapi terjaga baik; dengan " + b + " " + side_name(us) + " bisa membuka front kedua di sayap " + (king ? "raja" : "menteri") + ".";
        case FIL: return "Mahina pero bantay-sarado ang pawn sa " + w + "; sa " + b + ", makakapagbukas ang " + side_name(us) + " ng pangalawang front sa " + (king ? "kingside" : "queenside") + ".";
        default: return "The pawn on " + w + " is weak but well guarded; with " + b + " " + side_name(us) + " can open a second front on the " + (king ? "kingside" : "queenside") + ".";
    }
}

static std::string describe_impl(const std::string& fen, const Score& eval_white, const std::vector<std::string>& pv, bool with_verdict,
                                 bool full, std::vector<std::string>* keys_out, const std::string& prev_fen = "") {
    Position pos;
    if (!pos.set_fen(fen)) return "";
    // The position before the last move ("prev <fen>" in the command). With it the text can say what changed and not
    // only what still holds.
    Position before;
    const bool has_before = !prev_fen.empty() && before.set_fen(prev_fen);
    Phrases ph{pos.key()};
    std::vector<std::string> out;
    // Every sentence gets an importance, a kind and a fact class as it is written, and the text is put together from
    // them at the end. kind: 0 fact, 1 tactic, 2 plan, 3 draw, -1 left out (it holds for both sides alike, or says
    // nothing). goal: plans only, see side_plans.
    // ident: for a plan that names no square, what its key is made of: its side and ideas, without the verb, which
    // varies from position to position.
    // ideas: plans only, one id per idea (a hash of side and idea).
    // tail: the other forms of a plan, sent after its sentence in the keyed text: each idea alone (after '\x1f') and
    // the plan with the other two verbs (after '\x1d').
    // verbs: the verb of each group, the chosen one first ("102").
    struct PMeta { int prio; int kind; std::string cat; std::string goal{}; std::string ident{}; std::vector<std::string> ideas{}; std::string tail{}; std::string verbs{}; };
    std::vector<PMeta> meta;
    auto sync = [&](int prio, int kind, const std::string& cat) { while (meta.size() < out.size()) meta.push_back({prio, kind, cat, {}}); };
    Color stm = pos.side_to_move();
    const int fm_of_fen = fullmove_of(fen);

    if (no_legal_moves(pos)) {
        if (g_l != EN && g_l != TR)
            return pos.in_check() ? (X8(SIDE(stm) + " están en jaque mate.", SIDE(stm) + " ist matt.", SIDE(stm) + " sont mat.", capitalize(side(stm, DAT)) + " мат.",
                                        SIDE(stm) + " levaram xeque-mate.",
                        std::string(hs(stm)) + " को शह-मात हो गई.",
                        SIDE(stm) + " terkena skakmat.",
                        SIDE(stm) + " ay na-checkmate.") std::string())
                                  : (X8(SIDE(stm) + " están ahogadas: tablas.", SIDE(stm) + " ist patt: remis.", SIDE(stm) + " sont pat : partie nulle.",
                                        capitalize(side(stm, DAT)) + " пат: ничья.", SIDE(stm) + " estão afogadas: empate.",
                        std::string(hs(stm)) + " को स्टेलमेट हो गया: ड्रॉ.",
                        SIDE(stm) + " terkena pat: remis.",
                        SIDE(stm) + " ay na-stalemate: tabla.") std::string());
        if (g_tr) return pos.in_check() ? side(stm) + " mat oldu." : side(stm) + " pat oldu, oyun berabere.";
        return pos.in_check() ? std::string(side_name(stm)) + " is checkmated." : std::string(side_name(stm)) + " is stalemated: draw.";
    }

    // An exchange in progress: the last move took something and the side to move can take it back. The balance the
    // move left is not a fact of the position yet ("Black is up a pawn" after 5...cxd4, with 6.exd4 to come), and
    // taking the capturing piece back is no tactic ("The knight on e4 can be taken" after 11...Nxe4).
    // `regain`: how much of its gain the side that just moved can keep, according to the material search. In an
    // exchange it keeps none of it; 50 cp of slack covers the different values of bishop and knight.
    const Color mover = ~stm;
    const int bal_before = has_before ? material(before, mover) - material(before, stm) : 0;
    bool exchange = false;
    if (has_before && material(pos, WHITE) + material(pos, BLACK) < material(before, WHITE) + material(before, BLACK)) {
        // The gain of the last move comes back with a single capture that holds by static exchange. Needed because
        // the material search gives up in open positions, where it tries every move of the side that moved.
        const int gained = material(pos, mover) - material(pos, stm) - bal_before;
        MoveList ml;
        MoveGen::generate_legal(pos, ml, true);
        for (Move m : ml) if (gained > 0 && pos.see(m) >= gained - 50) { exchange = true; break; }
    }

    int cnt[COLOR_NB][PIECE_TYPE_NB] = {};
    for (int c = 0; c < 2; ++c) for (int pt = PAWN; pt <= QUEEN; ++pt) cnt[c][pt] = popcount(pos.pieces(Color(c), PieceType(pt)));
    int mw = material(pos, WHITE), mb = material(pos, BLACK);
    {
        // English "a knight", "2 pawns"; Turkish "bir at", "2 piyon" (no plural after a number). Form 1 is the
        // possessive ("bir atı") for "Beyazın ... var", form 2 the dative of the last item ("2 piyona karşı").
        auto words = [&](int pt, int a, int form) {   // 0 plain, 1 possessive, 2 dative
            static const char* plural[] = {"", "pawns", "knights", "bishops", "rooks", "queens"};
            static const char* poss[] = {"", "piyonu", "atı", "fili", "kalesi", "veziri"};
            static const char* dat[] = {"", "piyona", "ata", "file", "kaleye", "vezire"};
            if (g_l != EN && g_l != TR) {
                const PieceType p = PieceType(pt);
                // Hindi form 2: before a postposition ("एक घोड़े के बदले")
                if (g_l == HI) return a > 1 ? std::to_string(a) + " " + hn(p, form == 2 ? 3 : 2) : std::string("एक ") + hn(p, form == 2 ? 1 : 0);
                if (g_l == ID) return (a > 1 ? std::to_string(a) + " " : std::string("satu ")) + piece_name(p);
                if (g_l == FIL) return (a > 1 ? std::to_string(a) + " " : std::string("isang ")) + piece_name(p);
                // form 2: after "за"
                if (g_l == RU) return form == 2 && a == 1 ? std::string(ru_noun(p, 1)) : ru_count(p, a);
                if (g_l == DE) {
                    static const char* pl[] = {"", "Bauern", "Springer", "Läufer", "Türme", "Damen"};
                    if (a > 1) return std::to_string(a) + " " + pl[pt];
                    if (form == 3) return std::string(piece_name(p));   // "Turm gegen Läufer"
                    return std::string(fem(p) ? "eine " : "einen ") + piece_name(p) + (p == PAWN ? "n" : "");
                }
                static const char* pl_es[] = {"", "peones", "caballos", "alfiles", "torres", "damas"};
                static const char* pl_fr[] = {"", "pions", "cavaliers", "fous", "tours", "dames"};
                static const char* pl_pt[] = {"", "peões", "cavalos", "bispos", "torres", "damas"};
                if (a > 1) return std::to_string(a) + " " + (g_l == ES ? pl_es : g_l == FR ? pl_fr : pl_pt)[pt];
                const bool f = fem(p);
                return std::string(g_l == ES ? (f ? "una " : "un ") : g_l == FR ? (f ? "une " : "un ") : (f ? "uma " : "um ")) + piece_name(p);
            }
            if (g_tr) {
                const std::string n = a == 1 ? "bir " : std::to_string(a) + " ";
                return n + (form == 1 ? poss[pt] : form == 2 ? dat[pt] : pn(PieceType(pt)).c_str());
            }
            return a == 1 ? std::string("a ") + piece_name(PieceType(pt)) : std::to_string(a) + " " + plural[pt];
        };
        struct Item { int pt, a; };
        std::vector<Item> wplus, bplus;
        for (int pt = QUEEN; pt >= PAWN; --pt) {
            int d = cnt[WHITE][pt] - cnt[BLACK][pt];
            if (d) (d > 0 ? wplus : bplus).push_back({pt, std::abs(d)});
        }
        auto list = [&](const std::vector<Item>& v, int last_form, int form) {
            std::vector<std::string> s;
            for (size_t i = 0; i < v.size(); ++i) s.push_back(words(v[i].pt, v[i].a, i + 1 == v.size() ? last_form : form));
            return join_list(s);
        };
        if (wplus.empty() && bplus.empty()) out.push_back(L("Material is level.", "Materyal eşit.", "El material está igualado.", "Das Material ist ausgeglichen.", "Le matériel est égal.", "Материал равный.", "O material está igual.", "मटीरियल बराबर है.", "Materi seimbang.", "Pantay ang materyal."));
        else if (bplus.empty() || wplus.empty()) {
            const Color c = bplus.empty() ? WHITE : BLACK;
            const auto& v = bplus.empty() ? wplus : bplus;
            out.push_back(X8(SIDE(c) + " tienen " + list(v, 0, 0) + " de más.", SIDE(c) + " hat " + list(v, 0, 0) + " mehr.", SIDE(c) + " ont " + list(v, 0, 0) + " de plus.", "Материальный перевес у " + side(c, GEN) + ": " + list(v, 0, 0) + ".", SIDE(c) + " têm " + list(v, 0, 0) + " a mais.",
                        std::string(side_name(c)) + " " + list(v, 0, 0) + " आगे है.",
                        std::string(side_name(c)) + " unggul " + list(v, 0, 0) + ".",
                        SIDE(c) + " ay lamang ng " + list(v, 0, 0) + ".") g_tr ? sides(c) + " " + list(v, 0, 0) + " fazlası var." : std::string(side_name(c)) + " is up " + list(v, 0, 0) + ".");
        } else {
            // the side with more material is named first
            const Color c = mw >= mb ? WHITE : BLACK;
            const auto& mine = c == WHITE ? wplus : bplus;
            const auto& other = c == WHITE ? bplus : wplus;
            if (g_l != EN && g_l != TR) {
                const bool eq = std::abs(mw - mb) < 80;
                out.push_back(X8(SIDE(c) + " tienen " + list(mine, 0, 0) + " por " + list(other, 0, 0) + (eq ? ", material más o menos igualado." : "."),
                                 SIDE(c) + " hat " + list(mine, 3, 3) + " gegen " + list(other, 3, 3) + (eq ? ", das Material ist etwa gleich." : "."),
                                 SIDE(c) + " ont " + list(mine, 0, 0) + " contre " + list(other, 0, 0) + (eq ? ", le matériel est à peu près égal." : "."),
                                 "У " + side(c, GEN) + " " + list(mine, 0, 0) + " за " + list(other, 2, 2) + (eq ? ", материал примерно равный." : "."),
                                 SIDE(c) + " têm " + list(mine, 0, 0) + " por " + list(other, 0, 0) + (eq ? ", material mais ou menos igual." : "."),
                        std::string(hs(c)) + " के पास " + list(other, 2, 2) + " के बदले " + list(mine, 0, 0) + (mine.size() > 1 || mine[0].a > 1 ? " हैं" : " है") + (eq ? ", मटीरियल लगभग बराबर है." : "."),
                        SIDE(c) + " punya " + list(mine, 0, 0) + " untuk " + list(other, 0, 0) + (eq ? ", materi kurang lebih seimbang." : "."),
                        SIDE(c) + " ay may " + list(mine, 0, 0) + " kapalit ng " + list(other, 0, 0) + (eq ? ", halos pantay ang materyal." : ".")) std::string());
            } else if (g_tr) out.push_back(sides(c) + " " + list(other, 2, 0) + " karşı " + list(mine, 1, 1) + " var" +
                                    (std::abs(mw - mb) < 80 ? ", materyal aşağı yukarı eşit." : "."));
            else out.push_back(std::string(side_name(c)) + " has " + list(mine, 0, 0) + " for " + list(other, 0, 0) +
                               (std::abs(mw - mb) < 80 ? ", roughly equal material." : "."));
        }
    }
    sync(65, 0, "material");
    if (exchange) for (size_t i = 0; i < out.size(); ++i) if (meta[i].cat == "material") out[i].clear();
    const std::string level_text = L("Material is level.", "Materyal eşit.", "El material está igualado.", "Das Material ist ausgeglichen.",
                                     "Le matériel est égal.", "Материал равный.", "O material está igual.", "मटीरियल बराबर है.", "Materi seimbang.", "Pantay ang materyal.");
    // the same for both sides, so it says nothing
    for (size_t i = 0; i < out.size(); ++i) if (out[i] == level_text) meta[i].kind = -1;

    // What the last move changed, said once, on the ply of the change. Repeating a fact that still holds is up to the
    // app's repeat rule.
    if (has_before) {
        // material is level again after an imbalance
        bool was_uneven = false, now_even = true;
        for (int pt = PAWN; pt <= QUEEN; ++pt) {
            const int b = popcount(before.pieces(WHITE, PieceType(pt))) - popcount(before.pieces(BLACK, PieceType(pt)));
            if (b) was_uneven = true;
            if (cnt[WHITE][pt] != cnt[BLACK][pt]) now_even = false;
        }
        if (was_uneven && now_even)
            out.push_back(L("Material is level again.", "Materyal yeniden eşit.", "El material vuelve a estar igualado.", "Das Material ist wieder ausgeglichen.",
                            "Le matériel est de nouveau égal.", "Материал снова равный.", "O material voltou a ficar igual.", "मटीरियल फिर बराबर है.", "Materi kembali seimbang.", "Pantay na ulit ang materyal."));
        // This sentence has its own key, the same in every language. The app drops it when the imbalance lasted a
        // single ply, as in the recapture of an exchange; only the app sees the whole game, rsengine gets just the
        // previous position.
        sync(70, 0, "level");
        // the bishop pair is gone; it was an advantage only if the other side had none
        for (Color c : {WHITE, BLACK})
            if (bishop_pair_only(before, c) && !bishop_pair_only(pos, c) && popcount(pos.pieces(c, BISHOP)) < popcount(before.pieces(c, BISHOP)))
                out.push_back(X8(SIDE(c) + " ya no tienen la pareja de alfiles.", SIDE(c) + " hat das Läuferpaar nicht mehr.",
                                 SIDE(c) + " n'ont plus la paire de fous.", "У " + side(c, GEN) + " больше нет двух слонов.",
                                 SIDE(c) + " já não têm o par de bispos.",
                        std::string(hs(c)) + " के पास अब ऊँटों की जोड़ी नहीं रही.",
                        std::string(side_name(c)) + " tidak lagi punya sepasang gajah.",
                        "Wala na sa " + std::string(side_name(c)) + " ang bishop pair.") g_tr ? sides(c) + " artık fil çifti yok."
                                 : std::string(side_name(c)) + " no longer has the bishop pair.");
        // a pawn that did not move became passed or stopped being isolated, because a blocker or a neighbour changed
        int pawn_events = 0;
        for (Color c : {WHITE, BLACK}) {
            const Bitboard stay = pos.pieces(c, PAWN) & before.pieces(c, PAWN);
            const bool w = c == WHITE;
            for (Bitboard b = stay & passed_pawns(pos, c) & ~passed_pawns(before, c); b && pawn_events < 2; ++pawn_events) {
                const Square s = pop_lsb(b);
                out.push_back(X8(std::string("El peón ") + colour(c) + " de " + sq(s) + " ahora es pasado.",
                                 std::string(w ? "Der weiße" : "Der schwarze") + " Bauer auf " + sq(s) + " ist jetzt ein Freibauer.",
                                 std::string("Le pion ") + colour(c) + " en " + sq(s) + " est désormais passé.",
                                 std::string(w ? "Белая" : "Чёрная") + " пешка на " + sq(s) + " теперь проходная.",
                                 std::string("O peão ") + colour(c) + " de " + sq(s) + " agora é passado.",
                        sq(s) + " पर " + hs(c) + " का प्यादा अब पास्ड है.",
                        "Bidak " + sides(c) + " di " + sq(s) + " kini bebas.",
                        "Ang pawn " + sides(c) + " sa " + sq(s) + " ay passed pawn na.")
                                 g_tr ? sides(c) + " " + sqc(s, LOC) + "ki piyonu artık geçer piyon."
                                 : sides(c) + " pawn on " + sq(s) + " is now passed.");
            }
            for (Bitboard b = stay & isolated_pawns(before, c) & ~isolated_pawns(pos, c); b && pawn_events < 2; ++pawn_events) {
                const Square s = pop_lsb(b);
                out.push_back(X8(std::string("El peón ") + colour(c) + " de " + sq(s) + " ya no está aislado.",
                                 std::string(w ? "Der weiße" : "Der schwarze") + " Bauer auf " + sq(s) + " ist nicht mehr isoliert.",
                                 std::string("Le pion ") + colour(c) + " en " + sq(s) + " n'est plus isolé.",
                                 std::string(w ? "Белая" : "Чёрная") + " пешка на " + sq(s) + " больше не изолирована.",
                                 std::string("O peão ") + colour(c) + " de " + sq(s) + " já não está isolado.",
                        sq(s) + " पर " + hs(c) + " का प्यादा अब अकेला नहीं रहा.",
                        "Bidak " + sides(c) + " di " + sq(s) + " tidak lagi terisolasi.",
                        "Ang pawn " + sides(c) + " sa " + sq(s) + " ay hindi na isolated.")
                                 g_tr ? sides(c) + " " + sqc(s, LOC) + "ki piyonu artık izole değil."
                                 : sides(c) + " pawn on " + sq(s) + " is no longer isolated.");
            }
        }
        sync(70, 0, "event");
    }
    // an imbalance of about equal value ("a bishop for a knight") is not where an advantage comes from
    if (std::abs(mw - mb) < 80) for (auto& m : meta) if (m.kind == 0) m.prio = 30;

    // immediate tactics
    if (pos.in_check()) out.push_back(X8(SIDE(stm) + " están en jaque.", SIDE(stm) + " steht im Schach.", SIDE(stm) + " sont en échec.", SIDE(stm) + " под шахом.", SIDE(stm) + " estão em xeque.",
                        std::string(hs(stm)) + " को शह है.",
                        std::string(side_name(stm)) + " sedang diskak.",
                        SIDE(stm) + " ay naka-check.") g_tr ? side(stm) + " şah altında." : std::string(side_name(stm)) + " is in check.");
    Move mate = mate_in_one(pos);
    if (mate.is_ok()) {
        // with a mate on the board nothing else matters (structure, plans, evaluation)
        out.push_back(X8(SIDE(stm) + " pueden dar mate con " + san(pos, mate) + ".", SIDE(stm) + " kann mit " + san(pos, mate) + " mattsetzen.", SIDE(stm) + " peuvent mater avec " + san(pos, mate) + ".", SIDE(stm) + " могут поставить мат ходом " + san(pos, mate) + ".", SIDE(stm) + " podem dar mate com " + san(pos, mate) + ".",
                        std::string(side_name(stm)) + " " + san(pos, mate) + " से मात दे सकता है.",
                        std::string(side_name(stm)) + " bisa memberi mat dengan " + san(pos, mate) + ".",
                        "Puwedeng mag-mate ang " + std::string(side_name(stm)) + " sa " + san(pos, mate) + ".") g_tr ? side(stm) + " " + san(pos, mate) + " ile mat edebilir." : std::string(side_name(stm)) + " can mate with " + san(pos, mate) + ".");
        out.push_back(X8(SIDE(stm) + " ganan de inmediato.", SIDE(stm) + " gewinnt sofort.", SIDE(stm) + " gagnent immédiatement.", SIDE(stm) + " сразу выигрывают.", SIDE(stm) + " ganham imediatamente.",
                        std::string(side_name(stm)) + " तुरंत जीत जाता है.",
                        std::string(side_name(stm)) + " langsung menang.",
                        "Panalo agad ang " + std::string(side_name(stm)) + ".") g_tr ? side(stm) + " hemen kazanır." : std::string(side_name(stm)) + " wins at once.");
        std::string text;
        for (auto& s : out) {
            if (s.empty() || (s == level_text && !full)) continue;
            if (!text.empty()) text += keys_out ? '\x1e' : ' ';
            text += s;
            if (keys_out) keys_out->push_back("mate:" + sq(mate.to_sq()));
        }
        return text;
    }
    sync(100, 1, "check");
    auto loose_stm = loose_pieces(pos, stm), loose_opp = loose_pieces(pos, ~stm);
    // Loose pieces are mentioned only when there is a real loss. A pawn in the centre that can be taken and retaken
    // is the ordinary tension of the opening. Without this check, "can be taken" and "must look after" appeared on
    // 26% of the plies of 30 grandmaster games, more than any other sentence. A piece stays in the list only when
    // capturing it holds against every defence (threat_holds): for the side to move as it stands, for the other side
    // as if the side to move passed. In check passing is illegal, and the list is kept as it is.
    {
        auto wins_on = [](const Position& p, Square s, int min_gain) {
            MoveList ml;
            MoveGen::generate_legal(p, ml, true);
            // Static exchange first, because the material search gives up in open positions and would then let
            // everything through. The search then sees the pins and overloaded defenders that the exchange misses.
            for (Move m : ml) if (m.to_sq() == s && p.see(m) >= min_gain && threat_holds(p, m, min_gain)) return true;
            return false;
        };
        // after a capture the gain counts from the balance before it, since taking the piece back only restores that
        const int down = has_before ? std::max(0, (material(before, stm) - material(before, ~stm)) - (material(pos, stm) - material(pos, ~stm))) : 0;
        std::erase_if(loose_opp, [&](Square s) { return !wins_on(pos, s, 100 + down); });
        if (!pos.in_check() && pass_meaningful(pos)) {
            Position q = pos;
            StateInfo sn;
            q.do_null_move(sn);
            std::erase_if(loose_stm, [&](Square s) { return !wins_on(q, s, 100); });
        }
    }
    std::erase_if(loose_opp, [&](Square s) { return !capture_holds(pos, s, nullptr); });
    if (!loose_stm.empty() && !pos.in_check() && type_of(pos.piece_on(loose_stm[0])) == PAWN) {   // sorted by value
        Position q = pos; StateInfo sq_; q.do_null_move(sq_);
        std::erase_if(loose_stm, [&](Square s) { return !capture_holds(q, s, &pos); });
    }
    if (!loose_opp.empty()) {
        const bool more = loose_opp.size() > 1;
        out.push_back(X8("Se puede capturar " + piece_on_sq(pos, loose_opp[0]) + (more ? ", y no es la única pieza sin defensa." : "."), capitalize(piece_on_sq(pos, loose_opp[0])) + " kann geschlagen werden" + (more ? ", und es gibt noch weitere ungedeckte Figuren." : "."), "On peut prendre " + piece_on_sq(pos, loose_opp[0]) + (more ? ", et ce n'est pas la seule pièce non protégée." : "."), capitalize(piece_on_sq(pos, loose_opp[0], ACC)) + " можно забрать" + (more ? ", и это не единственная незащищённая фигура." : "."), "É possível capturar " + piece_on_sq(pos, loose_opp[0]) + (more ? ", e não é a única peça desprotegida." : "."),
                        piece_on_sq(pos, loose_opp[0]) + " मारा जा सकता है" + (more ? ", और वह अकेला असुरक्षित मोहरा नहीं है." : "."),
                        capitalize(piece_on_sq(pos, loose_opp[0])) + " bisa dipukul" + (more ? ", dan itu bukan satu-satunya buah tak terlindung." : "."),
                        "Puwedeng kainin ang " + piece_on_sq(pos, loose_opp[0]) + (more ? ", at hindi lang ito ang piyesang walang bantay." : ".")) g_tr ? sides(~stm) + " " + piece_on_sq(pos, loose_opp[0], POSS) + " alınabilir" + (more ? " ve korumasız tek taşı o değil." : ".")
                           : capitalize(piece_on_sq(pos, loose_opp[0])) + " can be taken" + (more ? ", and it is not the only loose piece." : "."));
    }
    // A loose piece of the side to move that can itself take something at least as valuable (a bishop that takes the
    // rook attacking it) needs no looking after; that capture was named above.
    bool stm_answers = false;
    if (!loose_stm.empty() && !pos.in_check()) {
        int gb = 0;
        const Move bw = best_winning_capture(pos, &gb);
        stm_answers = bw.is_ok() && (bw.from_sq() == loose_stm[0] || gb >= VAL[type_of(pos.piece_on(loose_stm[0]))]);
    }
    if (!loose_stm.empty() && !stm_answers)
        out.push_back(X8(SIDE(stm) + " deben proteger " + piece_on_sq(pos, loose_stm[0], DAT) + ", que está bajo ataque.", capitalize(piece_on_sq(pos, loose_stm[0])) + " von " + side(stm) + " wird angegriffen und muss gedeckt werden.", SIDE(stm) + " doivent protéger " + piece_on_sq(pos, loose_stm[0]) + ", qui est sous le feu.", capitalize(art(type_of(pos.piece_on(loose_stm[0])))) + " " + sides(stm) + " на " + sq(loose_stm[0]) + " под ударом и нуждается в защите.", SIDE(stm) + " precisam proteger " + piece_on_sq(pos, loose_stm[0]) + ", que está sob ataque.",
                        std::string(hs(stm)) + " को " + piece_on_sq(pos, loose_stm[0], ACC) + " का ध्यान रखना होगा, जिस पर हमला है.",
                        std::string(side_name(stm)) + " harus menjaga " + piece_on_sq(pos, loose_stm[0]) + ", yang sedang diserang.",
                        "Dapat bantayan ng " + std::string(side_name(stm)) + " ang " + piece_on_sq(pos, loose_stm[0]) + ", na inaatake.") g_tr ? sides(stm) + " " + piece_on_sq(pos, loose_stm[0], POSS) + " saldırı altında ve korunması gerekiyor."
                           : std::string(side_name(stm)) + " must look after " + piece_on_sq(pos, loose_stm[0]) + ", which is under attack.");
    for (int c = 0; c < 2; ++c)
        for (auto& p : pins_by(pos, Color(c))) {
            const PieceType bt = type_of(pos.piece_on(p.behind));
            out.push_back(X8("Hay una clavada: " + piece_on_sq(pos, p.pinner) + " clava " + piece_on_sq(pos, p.pinned, DAT) + " contra " + art(bt) + ".", capitalize(piece_on_sq(pos, p.pinner)) + " fesselt " + piece_on_sq(pos, p.pinned, ACC) + " an " + art(bt, ACC) + ".", capitalize(piece_on_sq(pos, p.pinner)) + " cloue " + piece_on_sq(pos, p.pinned) + " devant " + art(bt) + ".", capitalize(piece_on_sq(pos, p.pinner)) + " связывает " + piece_on_sq(pos, p.pinned, ACC) + (fem(type_of(pos.piece_on(p.pinned))) ? ", за ней " : ", за ним ") + art(bt) + ".", capitalize(piece_on_sq(pos, p.pinner)) + " crava " + piece_on_sq(pos, p.pinned) + " contra " + art(bt) + ".",
                        piece_on_sq(pos, p.pinned, ACC) + " को " + piece_on_sq(pos, p.pinner, ACC) + " ने " + hn(bt, 1) + " के आगे पिन कर रखा है.",
                        capitalize(piece_on_sq(pos, p.pinned)) + " terikat ke " + piece_name(bt) + " oleh " + piece_on_sq(pos, p.pinner) + ".",
                        "Ang " + piece_on_sq(pos, p.pinned) + " ay naka-pin sa " + piece_name(bt) + " dahil sa " + piece_on_sq(pos, p.pinner) + ".") g_tr ? sides(~Color(c)) + " " + piece_on_sq(pos, p.pinned, POSS) + ", " + piece_on_sq(pos, p.pinner) + " yüzünden " + pn(bt, DAT) + " bağlı."
                               : capitalize(piece_on_sq(pos, p.pinned)) + " is pinned to the " + piece_name(bt) + " by " + piece_on_sq(pos, p.pinner) + ".");
            goto pins_done;
        }
pins_done:
    // a defence that does not work: the only guard of an attacked piece is pinned to its king. The side to move's
    // chance comes first.
    if (!pos.in_check())
        for (Color c : {~stm, stm}) {
            Square g = SQ_NONE, pinner = SQ_NONE;
            const Square x = false_guard(pos, c, g, pinner);
            if (x == SQ_NONE) continue;
            out.push_back(say_false_guard(pos, x, g));
            break;
        }
    // a discovered check, or a discovered attack on the queen, that the side to move can play now
    {
        Square mid = SQ_NONE, target = SQ_NONE;
        const Square s = discovery_ready(pos, stm, mid, target);
        if (s != SQ_NONE) out.push_back(say_discovery(pos, s, mid, target));
    }

    // what the side that just moved threatens, trapped pieces, back ranks
    if (!pos.in_check()) {
        Position q = pos; StateInfo s3; q.do_null_move(s3);
        Move mt = mate_in_one(q);
        int g = 0;
        Move wt = best_winning_capture(q, &g);
        // the material threat must hold against every defence, and the side to move must be able to pass sensibly
        bool gated = false;
        if (wt.is_ok() && (!pass_meaningful(pos) || !threat_holds(q, wt) || !capture_holds(q, wt.to_sq(), &pos))) { wt = Move(); gated = true; }
        if (mt.is_ok()) out.push_back(X8(SIDE(~stm) + " amenazan mate con " + san(q, mt) + ".", SIDE(~stm) + " droht Matt mit " + san(q, mt) + ".", SIDE(~stm) + " menacent de mater par " + san(q, mt) + ".", SIDE(~stm) + " угрожают матом " + san(q, mt) + ".", SIDE(~stm) + " ameaçam mate com " + san(q, mt) + ".",
                        std::string(side_name(~stm)) + " " + san(q, mt) + " से मात की धमकी दे रहा है.",
                        std::string(side_name(~stm)) + " mengancam mat dengan " + san(q, mt) + ".",
                        "Nagbabanta ang " + std::string(side_name(~stm)) + " ng mate sa " + san(q, mt) + ".") g_tr ? side(~stm) + " " + san(q, mt) + " ile mat tehdit ediyor." : std::string(side_name(~stm)) + " threatens mate with " + san(q, mt) + ".");
        else if (wt.is_ok() && (loose_stm.empty() || loose_stm[0] != wt.to_sq()))
            out.push_back(X8(SIDE(~stm) + " amenazan " + san(q, wt) + ".", SIDE(~stm) + " droht " + san(q, wt) + ".", SIDE(~stm) + " menacent " + san(q, wt) + ".", SIDE(~stm) + " угрожают ходом " + san(q, wt) + ".", SIDE(~stm) + " ameaçam " + san(q, wt) + ".",
                        std::string(side_name(~stm)) + " " + san(q, wt) + " की धमकी दे रहा है.",
                        std::string(side_name(~stm)) + " mengancam " + san(q, wt) + ".",
                        "Nagbabanta ang " + std::string(side_name(~stm)) + " ng " + san(q, wt) + ".") g_tr ? sides(~stm) + " " + san(q, wt) + " tehdidi var." : std::string(side_name(~stm)) + " threatens " + san(q, wt) + ".");
        else if (!wt.is_ok() && !gated && pass_meaningful(pos)) {
            // no capture to threaten: the threat is a fork on the next move
            Square t1 = SQ_NONE, t2 = SQ_NONE;
            const Move f = fork_threat(q, t1, t2);
            if (f.is_ok()) out.push_back(say_fork(q, f, t1, t2));
        }
    }
    for (int c = 0; c < 2; ++c) {
        Bitboard b = pos.pieces(Color(c)) & ~pos.pieces(PAWN) & ~pos.pieces(KING);
        while (b) {
            Square s4 = pop_lsb(b);
            if (trapped(pos, s4)) {
                out.push_back(X8(capitalize(piece_on_sq(pos, s4)) + " no tiene escapatoria.", capitalize(piece_on_sq(pos, s4)) + " ist gefangen.", capitalize(piece_on_sq(pos, s4)) + " n'a plus aucune case de fuite.", capitalize(piece_on_sq(pos, s4)) + " в ловушке.", capitalize(piece_on_sq(pos, s4)) + " não tem para onde fugir.",
                        piece_on_sq(pos, s4) + " फँस गया है.",
                        capitalize(piece_on_sq(pos, s4)) + " terperangkap.",
                        "Nakulong ang " + piece_on_sq(pos, s4) + ".") g_tr ? sides(Color(c)) + " " + piece_on_sq(pos, s4, POSS) + " kapana kısılmış."
                                   : capitalize(piece_on_sq(pos, s4)) + " is trapped.");
                c = 2; break;
            }
        }
    }
    // an overloaded defender, first the one the side to move can exploit
    for (Color c : {~stm, stm}) {
        std::vector<Square> duty;
        const Square g = overloaded_defender(pos, c, duty);
        if (g == SQ_NONE) continue;
        const bool f = fem(type_of(pos.piece_on(g)));
        const std::string G = capitalize(piece_on_sq(pos, g));
        auto two = [&](Case k, const char* conj) { return piece_on_sq(pos, duty[0], k) + conj + piece_on_sq(pos, duty[1], k); };
        out.push_back(X8(G + (f ? " está sobrecargada: es la única defensa " : " está sobrecargado: es la única defensa ") + two(GEN, " y ") + ".",
                         G + " ist überlastet: " + (f ? "Sie" : "Er") + " allein deckt " + two(ACC, " und ") + ".",
                         G + (f ? " est surchargée : elle protège seule " : " est surchargé : il protège seul ") + two(NOM, " et ") + ".",
                         G + (f ? " перегружена: она одна защищает " : " перегружен: он один защищает ") + two(ACC, " и ") + ".",
                         G + (f ? " está sobrecarregada: é a única defesa " : " está sobrecarregado: é a única defesa ") + two(GEN, " e ") + ".",
                        piece_on_sq(pos, g, ACC) + " पर बोझ ज़्यादा है: वह अकेला " + two(ACC, " और ") + " की रक्षा कर रहा है.",
                        G + " kelebihan beban: ia sendirian menjaga " + two(NOM, " dan ") + ".",
                        "Ang " + piece_on_sq(pos, g) + " ay sobra ang pasan: mag-isa nitong binabantayan ang " + two(NOM, " at ang ") + ".")
                         g_tr ? sides(c) + " " + piece_on_sq(pos, g, POSS) + " aşırı yüklü: " + two(ACC, " ve ") + " tek başına koruyor."
                              : G + " is overloaded: it alone guards " + two(NOM, " and ") + ".");
        break;
    }
    // the only piece that stops a mate in one, first the one the side to move can remove
    Square mate_target = SQ_NONE;   // the mate square named there; a battery against the same square would repeat the
                                    // fact
    if (!pos.in_check())
        for (Color a : {stm, ~stm}) {
            Position q = pos;
            StateInfo sn;
            if (a != stm) q.do_null_move(sn);
            Move m;
            const Square g = mate_guard(q, m);
            if (g == SQ_NONE) continue;
            mate_target = m.to_sq();
            out.push_back(say_mate_guard(pos, g, strip_check(san(q, m))));
            break;
        }
    sync(85, 1, "tactic");
    {
        // one sentence when both back ranks are weak, because two nearly identical ones read like a list
        bool weak[2];
        // a king that can still castle is not stuck on the back rank
        for (int c = 0; c < 2; ++c) weak[c] = weak_back_rank(pos, Color(c)) && popcount(pos.pieces(~Color(c), ROOK, QUEEN)) &&
                                          !(pos.castling_rights() & (c == WHITE ? WHITE_CASTLING : BLACK_CASTLING));
        if (weak[WHITE] && weak[BLACK]) out.push_back(L("Neither king has an escape square from the back rank.", "İki şahın da arka yatayda kaçış karesi yok.", "Ningún rey tiene casilla de escape en la última fila.", "Keiner der Könige hat ein Fluchtfeld auf der Grundreihe.", "Aucun des deux rois n'a de case de fuite sur la dernière rangée.", "Ни у одного короля нет форточки на последней горизонтали.", "Nenhum dos reis tem casa de fuga na última fileira.", "पिछली पंक्ति पर किसी भी राजा के पास निकलने का खाना नहीं है.", "Kedua raja tidak punya petak pelarian dari baris belakang.", "Walang matatakbuhang square mula sa back rank ang alinmang hari."));
        else for (int c = 0; c < 2; ++c)
            if (weak[c]) out.push_back(X8("El rey " + sides(Color(c)) + " no tiene casilla de escape en la última fila.", std::string("Der ") + (c == WHITE ? "weiße" : "schwarze") + " König hat kein Fluchtfeld auf der Grundreihe.", "Le roi " + sides(Color(c)) + " n'a pas de case de fuite sur la dernière rangée.", std::string("У ") + (c == WHITE ? "белого" : "чёрного") + " короля нет форточки на последней горизонтали.", "O rei " + sides(Color(c)) + " não tem casa de fuga na última fileira.",
                        std::string(hs(Color(c))) + " के राजा के पास पिछली पंक्ति से निकलने का खाना नहीं है.",
                        "Raja " + sides(Color(c)) + " tidak punya petak pelarian dari baris belakang.",
                        "Walang matatakbuhang square mula sa back rank ang hari " + sides(Color(c)) + ".") g_tr ? sides(Color(c)) + " şahının arka yatayda kaçış karesi yok."
                                            : sides(Color(c)) + " king has no escape square from the back rank.");
    }

    sync(60, 0, "backrank");
    for (size_t i = 0; i < out.size(); ++i)
        if (out[i] == L("Neither king has an escape square from the back rank.", "İki şahın da arka yatayda kaçış karesi yok.", "Ningún rey tiene casilla de escape en la última fila.", "Keiner der Könige hat ein Fluchtfeld auf der Grundreihe.", "Aucun des deux rois n'a de case de fuite sur la dernière rangée.", "Ни у одного короля нет форточки на последней горизонтали.", "Nenhum dos reis tem casa de fuga na última fileira.", "पिछली पंक्ति पर किसी भी राजा के पास निकलने का खाना नहीं है.", "Kedua raja tidak punya petak pelarian dari baris belakang.", "Walang matatakbuhang square mula sa back rank ang alinmang hari."))
            meta[i].kind = -1;   // the same for both sides
    // why one side is better, from the evaluation terms
    auto tr = Eval::evaluate_trace(pos);
    int phase = tr.phase;
    const auto themes = plans(pos);
    auto has_theme = [&](ThemeId id, int c = -1) {
        for (auto& x : themes) if (x.id == id && (c < 0 || x.c == Color(c))) return true;
        return false;
    };
    // The static evaluation plus what the side to move wins at once by a capture. In the middle of an exchange the
    // static count is off by a piece (1...Kxg7 restores the balance).
    int v = tr.total_white;
    // Net of what the opponent threatens in return: taking a pawn while one's own queen hangs gains nothing.
    if (!pos.in_check()) {
        int g = 0, t = 0;
        if (best_winning_capture(pos, &g).is_ok()) {
            Position q = pos; StateInfo s5; q.do_null_move(s5);
            best_winning_capture(q, &t);
            const int net = std::max(0, g - t);
            v += stm == WHITE ? net : -net;
        }
    } else {
        int g = 0;
        if (best_winning_capture(pos, &g).is_ok()) v += stm == WHITE ? g : -g;
    }
    // Who is really better: the engine's score when the app sent one, otherwise the static value above. With a clear
    // lead (1.5 pawns or more) the terms that favour the other side are left out. "White's pieces are better placed"
    // next to a winning score for Black reads as a contradiction, and usually is one, because the static terms do not
    // see that the side to move takes a rook.
    const int lead_cp = !eval_white.known ? v : eval_white.mate ? (eval_white.v > 0 ? 100000 : -100000) : eval_white.v;
    const bool clear_lead = std::abs(lead_cp) >= 150;
    const Color leader = lead_cp > 0 ? WHITE : BLACK;
    // when the side to move can win material at once, the other side's "threats" do not come first
    const bool stm_wins_now = !pos.in_check() && best_winning_capture(pos).is_ok();
    // Compensation: the engine's score says that a side with less material is not worse (a gambit, an exchange
    // sacrifice). Only with an engine score and in a quiet position, where neither side can win material by a
    // capture. The reason given is the largest evaluation term in its favour, or a lead in development in the
    // opening.
    std::string compensation;
    const char* comp_key = "";
    const std::string known_draw = draw_reason(pos);
    if (eval_white.known && !eval_white.mate && !pos.in_check() && !stm_wins_now && known_draw.empty()) {
        Position q = pos; StateInfo sq0; q.do_null_move(sq0);
        const bool quiet = !best_winning_capture(q).is_ok();
        for (Color c : {WHITE, BLACK}) {
            if (!quiet || material(pos, c) - material(pos, ~c) > -80) continue;
            if (bare_king(pos, c) || cannot_use_lead(pos, ~c)) continue;
            // the material comes back at once, through a tactic or in the engine's line
            if (c == stm && Facts::threat_of(pos, c).found) continue;
            if (const QuietEnd qe = quiet_end(pos, parse_line(pos, pv), c, 8, Q_MATERIAL); qe.ok && qe.delta >= 80) continue;
            const int score = c == WHITE ? eval_white.v : -eval_white.v;
            if (score < 0 && verdict_band(score, pos) > 0) continue;
            int net[PIECE_TYPE_NB] = {};
            for (int pt = PAWN; pt <= QUEEN; ++pt) net[pt] = cnt[c][pt] - cnt[~c][pt];
            const std::string amount = amount_words(net, -1);
            if (amount.empty()) continue;
            std::string why;
            if (opening_phase(pos) >= 20 && undeveloped(pos, ~c) - undeveloped(pos, c) >= 2) {
                why = L("a lead in development", "gelişim üstünlüğü", "ventaja en desarrollo", "Entwicklungsvorsprung", "une avance de développement", "опережение в развитии", "vantagem de desenvolvimento", "विकास में बढ़त", "keunggulan pengembangan", "lamang sa development");
                comp_key = "development";
            } else {
                const int sgn = c == WHITE ? 1 : -1;
                struct CT { const char* k; int v; };
                CT ct[] = {{"king", sgn * term(tr.king_safety, phase)}, {"passed", sgn * term(tr.passed, phase)}, {"threats", sgn * term(tr.threats, phase)},
                           {"mobility", sgn * term(tr.mobility, phase)}, {"pieces", sgn * term(tr.pieces, phase)}, {"space", sgn * term(tr.space, phase)}};
                const CT* top = nullptr;
                for (const CT& x : ct) {
                    if (x.v < 30) continue;
                    const std::string k = x.k;
                    if (k == "king" && (opening_phase(pos) < 10 || no_pieces(pos, c))) continue;
                    if ((k == "mobility" || k == "pieces") && no_pieces(pos, c)) continue;
                    if (k == "passed") {   // a passed pawn that is still on its own half is no compensation yet
                        bool far = false;
                        for (Bitboard b = passed_pawns(pos, c); b; ) far |= relative_rank(c, pop_lsb(b)) >= RANK_5;
                        if (!far) continue;
                    }
                    if (!top || x.v > top->v) top = &x;
                }
                if (top) {
                    const std::string k = top->k;
                    comp_key = top->k;
                    if (k == "king")
                        why = X8(std::string("el rey ") + colour(~c) + " más expuesto", std::string("der offenere ") + (~c == WHITE ? "weiße" : "schwarze") + " König",
                                 std::string("le roi ") + colour(~c) + " plus exposé", std::string("более уязвимый ") + colour(~c) + " король",
                                 std::string("o rei ") + colour(~c) + " mais exposto",
                        std::string(hc(~c, 1)) + " राजा का ज़्यादा असुरक्षित होना",
                        std::string("raja ") + colour(~c) + " yang lebih terbuka",
                        "mas lantad na hari " + sides(~c)) g_tr ? std::string(colour(~c)) + " şahın daha açıkta olması" : std::string("the more exposed ") + colour(~c) + " king";
                    else if (k == "passed") {
                        Square b = SQ_NONE;
                        for (Bitboard x = passed_pawns(pos, c); x; ) { const Square y = pop_lsb(x); if (b == SQ_NONE || relative_rank(c, y) > relative_rank(c, b)) b = y; }
                        why = X8("el peón pasado de " + sq(b), "der Freibauer auf " + sq(b), "le pion passé en " + sq(b), "проходная на " + sq(b), "o peão passado de " + sq(b),
                        sq(b) + " का पास्ड प्यादा",
                        "bidak bebas di " + sq(b),
                        "passed pawn sa " + sq(b))
                              g_tr ? sqc(b, LOC) + "ki geçer piyon" : "the passed pawn on " + sq(b);
                    } else if (k == "threats")
                        why = L("stronger threats", "daha güçlü tehditler", "amenazas más fuertes", "stärkere Drohungen", "des menaces plus fortes", "более сильные угрозы", "ameaças mais fortes", "ज़्यादा तगड़ी धमकियाँ", "ancaman yang lebih kuat", "mas malalakas na banta");
                    else if (k == "mobility")
                        why = L("more active pieces", "daha aktif taşlar", "piezas más activas", "aktivere Figuren", "des pièces plus actives", "более активные фигуры", "peças mais ativas", "ज़्यादा सक्रिय मोहरे", "buah yang lebih aktif", "mas aktibong mga piyesa");
                    else if (k == "pieces") {
                        constexpr Bitboard Dark = 0xAA55AA55AA55AA55ULL;
                        auto pair = [&](Color x) { const Bitboard b = pos.pieces(x, BISHOP); return (b & Dark) && (b & ~Dark); };
                        why = pair(c) && !pair(~c) ? L("the bishop pair", "fil çifti", "la pareja de alfiles", "das Läuferpaar", "la paire de fous", "два слона", "o par de bispos", "ऊँटों की जोड़ी", "sepasang gajah", "bishop pair")
                                                   : L("better placed pieces", "daha iyi yerleşmiş taşlar", "piezas mejor colocadas", "besser stehende Figuren", "des pièces mieux placées", "лучше расставленные фигуры", "peças mais bem colocadas", "बेहतर जगह पर खड़े मोहरे", "buah yang lebih baik posisinya", "mas magandang puwesto ng mga piyesa");
                    } else
                        why = L("more space", "daha fazla alan", "más espacio", "mehr Raum", "plus d'espace", "больше пространства", "mais espaço", "ज़्यादा जगह", "ruang yang lebih luas", "mas maraming espasyo");
                }
            }
            // With few pieces left an even score without such a reason means that the ending is drawn, for instance by
            // a fortress. The side with less material has nothing for it.
            if (why.empty() && opening_phase(pos) < 14) continue;
            const std::string tail = why.empty() ? std::string(L(" for it", "", "", "", "", "", "", "", "", "")) : std::string(g_l == FR ? " : " : ": ") + why;
            switch (g_l) {
                case TR: compensation = side(c) + " " + amount + " eksik ama karşılığı var" + tail + "."; break;
                case ES: compensation = SIDE(c) + " tienen " + amount + " de menos, pero tienen compensación" + tail + "."; break;
                case DE: compensation = SIDE(c) + " hat " + amount + " weniger, aber Kompensation" + tail + "."; break;
                case FR: compensation = SIDE(c) + " ont " + amount + " de moins, mais ont une compensation" + tail + "."; break;
                case RU: compensation = "У " + side(c, GEN) + " на " + amount + " меньше, но есть компенсация" + tail + "."; break;
                case PT: compensation = SIDE(c) + " têm " + amount + " a menos, mas têm compensação" + tail + "."; break;
                case HI: compensation = std::string(side_name(c)) + " " + amount + " पीछे है, लेकिन उसके पास इसका मुआवज़ा है" + tail + "."; break;
                case ID: compensation = std::string(side_name(c)) + " tertinggal " + amount + " tetapi punya kompensasi" + tail + "."; break;
                case FIL: compensation = SIDE(c) + " ay kulang ng " + amount + " pero may kapalit" + tail + "."; break;
                default: compensation = std::string(side_name(c)) + " is " + amount + " down but has compensation" + tail + ".";
            }
            break;
        }
    }
    struct T { const char* k; int v; };
    T ts[] = {{"king", term(tr.king_safety, phase)}, {"pawns", term(tr.pawns, phase)}, {"passed", term(tr.passed, phase)},
              {"mobility", term(tr.mobility, phase)}, {"pieces", term(tr.pieces, phase)}, {"space", term(tr.space, phase)},
              {"threats", term(tr.threats, phase)}};
    std::sort(std::begin(ts), std::end(ts), [](const T& a, const T& b) { return std::abs(a.v) > std::abs(b.v); });
    int said = 0;
    std::vector<std::string> reasons;   // the sentences taken from the evaluation terms
    bool king_said[COLOR_NB] = {false, false};   // "X's king is the more exposed one" was said, which covers X's
                                                 // missing castling
    for (const T& t : ts) {
        if (std::abs(t.v) < 30 || said >= 2) break;
        Color fav = t.v > 0 ? WHITE : BLACK, other = ~fav;
        if (clear_lead && fav != leader) continue;
        if (std::string(t.k) == "threats" && fav != stm && stm_wins_now) continue;
        if (!compensation.empty() && std::string(t.k) == comp_key) continue;   // already named as the compensation
        std::string k = t.k, s;
        if (k == "king") {
            // king safety is a middlegame idea; with few pieces left, or a bare king, it is not the reason
            if (opening_phase(pos) < 10 || no_pieces(pos, fav)) continue;
            Bitboard sh = shield(pos, other);
            Square ks = pos.king_square(other);
            // An exposed king needs attackers. Either two pieces of `fav` aim at the king's zone, or one does and the
            // pawn cover is broken (one shield pawn or none) or the king has not castled. A difference in the
            // evaluation term alone is not enough.
            {
                const Bitboard zone = king_attacks_bb(ks) | square_bb(ks);
                int att = 0;
                for (Bitboard b = pos.pieces(fav) & ~pos.pieces(PAWN) & ~pos.pieces(KING); b; )
                    att += (attacks_of(pos, pop_lsb(b), pos.pieces()) & zone) != 0;
                const bool broken = popcount(sh) <= 1 || !castled_or_safe(pos, other);
                // an uncastled king in the centre in the opening needs no attacker yet: "still in the center" is the
                // point
                const int f0 = int(file_of(ks));
                const bool centre = !castled_or_safe(pos, other) && opening_phase(pos) >= 16 && f0 >= 3 && f0 <= 4;
                if (!centre && att < 2 && !(att >= 1 && broken)) continue;
                if (!broken && popcount(sh) >= 3) continue;   // a castled king behind three pawns is not exposed
            }
            s = X8("El rey " + sides(other) + " en " + sq(ks) + " es el más expuesto", std::string("Der ") + (other == WHITE ? "weiße" : "schwarze") + " König auf " + sq(ks) + " steht offener", "Le roi " + sides(other) + " en " + sq(ks) + " est le plus exposé", "Король " + sides(other) + " на " + sq(ks) + " более уязвим", "O rei " + sides(other) + " em " + sq(ks) + " é o mais exposto",
                        sq(ks) + " पर " + hs(other) + " का राजा ज़्यादा असुरक्षित है",
                        "Raja " + sides(other) + " di " + sq(ks) + " adalah yang lebih terbuka",
                        "Ang hari " + sides(other) + " sa " + sq(ks) + " ang mas lantad") g_tr ? sides(other) + " " + sqc(ks, LOC) + "ki şahı daha açıkta" : sides(other) + " king on " + sq(ks) + " is the more exposed one";
            // In the opening an uncastled king is described as "still in the center", because its pawns are still at
            // home. This is true only on the d- or e-file; a king on g7 or c2 has left the centre.
            const int kf = int(file_of(ks));
            king_said[other] = true;
            if (!castled_or_safe(pos, other) && opening_phase(pos) >= 16 && kf >= 3 && kf <= 4) s += L(", still in the center", ", hâlâ merkezde", ", todavía en el centro", ", noch im Zentrum", ", encore au centre", ", всё ещё в центре", ", ainda no centro", ", वह अब भी केंद्र में है", ", masih di tengah", ", nasa gitna pa rin");
            else if (popcount(sh | (king_attacks_bb(ks) & pos.pieces(other, PAWN))) <= 1) s += L(", with almost no pawn cover", ", önünde neredeyse hiç piyon yok", ", casi sin protección de peones", ", fast ohne Bauernschutz", ", presque sans couverture de pions", ", почти без пешечного прикрытия", ", quase sem cobertura de peões", ", उसके सामने लगभग कोई प्यादा नहीं है", ", nyaris tanpa perlindungan bidak", ", halos walang takip na pawn");
        } else if (k == "passed") {
            Bitboard pp = passed_pawns(pos, fav);
            if (!pp) continue;
            Square best = lsb(pp);
            for (Bitboard b = pp; b; ) { Square x = pop_lsb(b); if (relative_rank(fav, x) > relative_rank(fav, best)) best = x; }
            const bool prot = (pawn_attacks_bb(other, best) & pos.pieces(fav, PAWN)) != 0;   // a protected passed pawn
            s = X8(SIDE(fav) + " tienen un peón pasado " + (prot ? "protegido " : "") + "en " + sq(best), SIDE(fav) + " hat einen " + (prot ? "gedeckten " : "") + "Freibauern auf " + sq(best), SIDE(fav) + " ont un pion passé " + (prot ? "protégé " : "") + "en " + sq(best), "У " + side(fav, GEN) + (prot ? " защищённая" : "") + " проходная пешка на " + sq(best), SIDE(fav) + " têm um peão passado " + (prot ? "protegido " : "") + "em " + sq(best),
                        std::string(hs(fav)) + " के पास " + sq(best) + " पर " + (prot ? "सुरक्षित " : "") + "पास्ड प्यादा है",
                        std::string(side_name(fav)) + " punya bidak bebas " + (prot ? "yang terlindung " : "") + "di " + sq(best),
                        std::string("May ") + (prot ? "protektadong " : "") + "passed pawn ang " + side_name(fav) + " sa " + sq(best)) g_tr ? sides(fav) + " " + sqc(best, LOC) + (prot ? " korunan bir" : "") + " geçer piyonu var" : std::string(side_name(fav)) + " has a " + (prot ? "protected " : "") + "passed pawn on " + sq(best);
            const int steps = 7 - int(relative_rank(fav, best));
            if (steps <= 2) s += X8(std::string(steps == 1 ? ", a una casilla" : ", a dos casillas") + " de coronar", std::string(steps == 1 ? ", ein Feld" : ", zwei Felder") + " vor der Umwandlung", std::string(steps == 1 ? ", à une case" : ", à deux cases") + " de la promotion", std::string(steps == 1 ? ", в одном шаге" : ", в двух шагах") + " от превращения", std::string(steps == 1 ? ", a uma casa" : ", a duas casas") + " da promoção",
                        std::string(", प्रमोशन से ") + (steps == 1 ? "एक खाना" : "दो खाने") + " दूर",
                        std::string(", ") + (steps == 1 ? "satu petak" : "dua petak") + " lagi menuju promosi",
                        std::string(", ") + (steps == 1 ? "isang square" : "dalawang square") + " na lang bago mag-promote") g_tr ? std::string(", terfiye ") + (steps == 1 ? "bir" : "iki") + " kare kaldı"
                                      : std::string(", ") + (steps == 1 ? "one square" : "two squares") + " from promotion";
        } else if (k == "pawns") {
            Bitboard iso = isolated_pawns(pos, other);
            // The isolated queen's pawn has its own sentence below, with what it means for both sides. With more than
            // four isolated pawns the sentence gives a count instead, which must include it.
            if (has_theme(TH_IQP, other) && popcount(iso) <= 4) iso &= ~square_bb(other == WHITE ? SQ_D4 : SQ_D5);
            if (g_l != EN && g_l != TR) {
                std::vector<std::string> w;   // clauses with the side as subject (Russian: "у чёрных ...")
                if (iso) {
                    std::vector<std::string> isq;
                    for (Bitboard b = iso; b; ) isq.push_back(sq(pop_lsb(b)));
                    const int n = popcount(iso);
                    const std::string l = n > 3 ? isq[0] + ", " + isq[1] + ", " + isq[2] : join_list(isq), more = std::to_string(n - 3);
                    switch (g_l) {
                        case ES: w.push_back(n == 1 ? "tienen un peón aislado en " + l : "tienen peones aislados en " + l + (n > 3 ? " y " + more + " más" : "")); break;
                        case DE: w.push_back(n == 1 ? "hat einen isolierten Bauern auf " + l : "hat isolierte Bauern auf " + l + (n > 3 ? " und " + more + " weiteren Feldern" : "")); break;
                        case FR: w.push_back(n == 1 ? "ont un pion isolé en " + l : "ont des pions isolés en " + l + (n > 3 ? " et " + more + " autres" : "")); break;
                        case RU: w.push_back(n == 1 ? "изолированная пешка на " + l : "изолированные пешки на " + l + (n > 3 ? " и ещё " + more : "")); break;
                        case HI: w.push_back(n == 1 ? l + " पर अकेला प्यादा है" : n > 3 ? l + " पर और " + more + " दूसरी जगह अकेले प्यादे हैं" : l + " पर अकेले प्यादे हैं"); break;
                        case ID: w.push_back(n == 1 ? "punya bidak terisolasi di " + l : "punya bidak-bidak terisolasi di " + l + (n > 3 ? " dan " + more + " lagi" : "")); break;
                        case FIL: w.push_back(n == 1 ? "ay may isolated pawn sa " + l : "ay may mga isolated pawn sa " + l + (n > 3 ? " at " + more + " pa" : "")); break;
                        default: w.push_back(n == 1 ? "têm um peão isolado em " + l : "têm peões isolados em " + l + (n > 3 ? " e mais " + more : "")); break;
                    }
                }
                std::vector<char> files;
                if (doubled_files(pos, other, &files)) {
                    const int f = files[0] - 'a';
                    const bool first = w.empty();
                    switch (g_l) {
                        case ES: w.push_back(std::string(first ? "tienen " : "") + "peones doblados en " + file_word(f)); break;
                        case DE: w.push_back(std::string(first ? "hat " : "") + "Doppelbauern auf " + file_word(f, DAT)); break;
                        case FR: w.push_back(std::string(first ? "ont " : "") + "des pions doublés sur " + file_word(f)); break;
                        case RU: w.push_back("сдвоенные пешки на " + file_word(f, LOC)); break;
                        case HI: w.push_back(file_word(f) + " पर दोहरे प्यादे हैं"); break;
                        case ID: w.push_back(std::string(first ? "punya " : "") + "bidak ganda di " + file_word(f)); break;
                        case FIL: w.push_back(std::string(first ? "ay may " : "") + "dobleng pawn sa " + file_word(f)); break;
                        default: w.push_back(std::string(first ? "têm " : "") + "peões dobrados n" + file_word(f)); break;
                    }
                }
                if (w.empty() && has_theme(TH_IQP)) continue;
                if (w.empty())
                    s = X8("La estructura de peones " + sides(fav) + " es la más sana", "Die Bauernstruktur von " + side(fav) + " ist gesünder",
                           "La structure de pions " + sides(fav) + " est la plus saine", "Пешечная структура " + sides(fav) + " здоровее",
                           "A estrutura de peões " + sides(fav) + " é a mais saudável",
                        std::string(hs(fav)) + " के प्यादों की संरचना ज़्यादा स्वस्थ है",
                        "Struktur bidak " + sides(fav) + " lebih sehat",
                        "Mas malusog ang istruktura ng pawn " + sides(fav)) std::string();
                else s = (g_l == RU ? "У " + side(other, GEN) + " " : g_l == HI ? std::string(hs(other)) + " के पास " : SIDE(other) + " ") + join_list(w);
            } else {
            std::vector<std::string> w;
            if (iso) {   // up to three squares by name, never a vague "and elsewhere"
                std::vector<std::string> isq;
                for (Bitboard b = iso; b && isq.size() < 3; ) isq.push_back(sq(pop_lsb(b)));
                const int n = popcount(iso);
                if (n > 3) {
                    const std::string l3 = isq[0] + ", " + isq[1] + ", " + isq[2];
                    w.push_back(g_tr ? std::to_string(n) + " izole piyonu var (" + l3 + " ve " + std::to_string(n - 3) + " tane daha)"
                                     : "has " + std::to_string(n) + " isolated pawns (" + l3 + " and " + std::to_string(n - 3) + " more)");
                } else if (g_tr) {
                    // in Turkish only the last square takes the ending: "h3 ve c5'teki piyonları"
                    Bitboard b = iso; Square last = SQ_NONE; std::vector<std::string> v;
                    while (b) { last = pop_lsb(b); v.push_back(sq(last)); }
                    v.back() = sqc(last, LOC) + "ki";
                    w.push_back(join_list(v) + (n > 1 ? " piyonları izole" : " piyonu izole"));
                } else
                    w.push_back(std::string(n > 1 ? "pawns on " : "pawn on ") + join_list(isq) + (n > 1 ? " are isolated" : " is isolated"));
            }
            std::vector<char> files;
            if (doubled_files(pos, other, &files)) {
                const std::string f(1, files[0]);
                w.push_back(g_tr ? f + " hattında çift piyonu var" : (w.empty() ? std::string("has doubled pawns on the ") : std::string("it has doubled pawns on the ")) + f + "-file");
            }
            if (w.empty() && has_theme(TH_IQP)) continue;
            if (w.empty()) s = g_tr ? sides(fav) + " piyon yapısı daha sağlam" : sides(fav) + " pawn structure is the healthier one";
            else if (g_tr) s = sides(other) + " " + join_list(w);
            else {
                // "Black's pawns on h3 and c5 are isolated, and it has doubled pawns on the c-file" / "Black has doubled pawns ..."
                const bool poss = w[0].rfind("pawn", 0) == 0;
                s = (poss ? sides(other) + " " : std::string(side_name(other)) + " ") + w[0] + (w.size() > 1 ? ", and " + w[1] : "");
            }
            }
        } else if ((k == "mobility" || k == "pieces") && no_pieces(pos, fav)) {
            continue;   // only kings and pawns: no pieces to be active or well placed
        } else if (k == "mobility" || k == "space" || (k == "pieces" && !bishop_pair_only(pos, fav))) {
            // "White's pieces are more active" and "has more space" name no piece and no square; the placement notes,
            // plans and routes give the concrete part. The bishop pair is a concrete fact and stays.
            continue;
        } else if (k == "mobility") {
            const int i = int(ph.pick({"0", "1", "2"})[0] - '0');
            if (g_l != EN && g_l != TR)
                s = X8(i == 0 ? "Las piezas " + sides(fav) + " son más activas" : i == 1 ? SIDE(fav) + " tienen más libertad para las piezas" : "Las piezas " + sides(fav) + " tienen más radio de acción",
                       i == 0 ? "Die Figuren von " + side(fav) + " sind aktiver" : i == 1 ? SIDE(fav) + " hat mehr Freiheit für die Figuren" : "Die Figuren von " + side(fav) + " haben mehr Spielraum",
                       i == 0 ? "Les pièces " + sides(fav) + " sont plus actives" : i == 1 ? SIDE(fav) + " ont plus de liberté pour leurs pièces" : "Les pièces " + sides(fav) + " ont plus de champ",
                       i == 0 ? "Фигуры " + sides(fav) + " активнее" : i == 1 ? "У " + side(fav, GEN) + " больше свободы для фигур" : "У фигур " + sides(fav) + " больше простора",
                       i == 0 ? "As peças " + sides(fav) + " estão mais ativas" : i == 1 ? SIDE(fav) + " têm mais liberdade para as peças" : "As peças " + sides(fav) + " têm mais espaço",
                        i == 0 ? std::string(hs(fav)) + " के मोहरे ज़्यादा सक्रिय हैं" : i == 1 ? std::string(hs(fav)) + " के मोहरों को ज़्यादा आज़ादी है" : std::string(hs(fav)) + " के मोहरों के पास ज़्यादा जगह है",
                        i == 0 ? "Buah " + sides(fav) + " lebih aktif" : i == 1 ? SIDE(fav) + " punya lebih banyak kebebasan untuk buahnya" : "Buah " + sides(fav) + " punya ruang gerak lebih luas",
                        i == 0 ? "Mas aktibo ang mga piyesa " + sides(fav) : i == 1 ? "Mas malaya ang mga piyesa " + sides(fav) : "Mas malawak ang galaw ng mga piyesa " + sides(fav)) std::string();
            else if (g_tr) s = sides(fav) + (i == 0 ? " taşları daha aktif" : i == 1 ? " taşlarının hareket alanı daha geniş" : " taşları daha serbest");
            else s = std::string(side_name(fav)) + (i == 0 ? "'s pieces are more active" : i == 1 ? " has more freedom for the pieces" : "'s pieces have more scope");
        } else if (k == "pieces") {
            // the bishop pair needs bishops on both colours; two bishops of one colour after a promotion do not count
            constexpr Bitboard Dark = 0xAA55AA55AA55AA55ULL;
            auto pair = [&](Color c) { const Bitboard b = pos.pieces(c, BISHOP); return (b & Dark) && (b & ~Dark); };
            const int open = openness(pos);
            if (open < 0) continue;   // in a closed position the pair is no advantage
            if (pair(fav) && !pair(other) && open > 0)
                s = X8(SIDE(fav) + " tienen la pareja de alfiles en una posición abierta", SIDE(fav) + " hat das Läuferpaar in offener Stellung", SIDE(fav) + " ont la paire de fous dans une position ouverte", "У " + side(fav, GEN) + " два слона в открытой позиции", SIDE(fav) + " têm o par de bispos numa posição aberta",
                        std::string(hs(fav)) + " के पास खुली स्थिति में ऊँटों की जोड़ी है",
                        std::string(side_name(fav)) + " punya sepasang gajah dalam posisi terbuka",
                        "Hawak ng " + std::string(side_name(fav)) + " ang bishop pair sa bukas na posisyon") g_tr ? "Konum açık ve " + sides(fav) + " fil çifti var" : std::string(side_name(fav)) + " has the bishop pair in an open position";
            else if (pair(fav) && !pair(other)) s = X8(SIDE(fav) + " tienen la pareja de alfiles", SIDE(fav) + " hat das Läuferpaar", SIDE(fav) + " ont la paire de fous", "У " + side(fav, GEN) + " два слона", SIDE(fav) + " têm o par de bispos",
                        std::string(hs(fav)) + " के पास ऊँटों की जोड़ी है",
                        std::string(side_name(fav)) + " punya sepasang gajah",
                        "Hawak ng " + std::string(side_name(fav)) + " ang bishop pair") g_tr ? sides(fav) + " fil çifti var" : std::string(side_name(fav)) + " has the bishop pair";
            else s = X8("Las piezas " + sides(fav) + " están mejor colocadas", "Die Figuren von " + side(fav) + " stehen besser", "Les pièces " + sides(fav) + " sont mieux placées", "Фигуры " + sides(fav) + " расставлены лучше", "As peças " + sides(fav) + " estão mais bem colocadas",
                        std::string(hs(fav)) + " के मोहरे बेहतर जगह पर हैं",
                        std::string(side_name(fav)) + " punya buah yang lebih baik posisinya",
                        "Mas maganda ang puwesto ng mga piyesa " + sides(fav)) g_tr ? sides(fav) + " taşları daha iyi yerleşmiş" : std::string(side_name(fav)) + " has the better placed pieces";
        } else if (k == "space") {
            s = X8(SIDE(fav) + " tienen más espacio", SIDE(fav) + " hat mehr Raum", SIDE(fav) + " ont plus d'espace", "У " + side(fav, GEN) + " больше пространства", SIDE(fav) + " têm mais espaço",
                        std::string(hs(fav)) + " के पास ज़्यादा जगह है",
                        std::string(side_name(fav)) + " punya ruang lebih luas",
                        "Mas maraming espasyo ang " + std::string(side_name(fav))) g_tr ? sides(fav) + " daha fazla alanı var" : std::string(side_name(fav)) + " has more space";
        } else if (k == "threats") {
            continue;   // "White has the more dangerous threats" names no threat; the threat sentences do
        }
        if (!s.empty()) { out.push_back(s + "."); reasons.push_back(s + "."); ++said; sync(50, 0, std::string("term_") + k + (fav == WHITE ? "_w" : "_b")); }
    }

    // sentences that may go, in this order, when the text gets too long
    std::vector<std::string> notes_said, structure_said, development_said;
    // structure details that the evaluation terms do not name (a rook on the 7th, a backward pawn, a majority)
    for (auto& n : structure_notes(pos)) {
        out.push_back(capitalize(n) + ".");
        structure_said.push_back(out.back());
    }
    sync(45, 0, "structure");

    // Piece placement that the evaluation terms only hint at: a battery against the king, doubled rooks, a weak
    // colour complex round a king, the more active king in an endgame, a rook behind a passed pawn. At most two, and
    // no praise for a side that is clearly losing. A rook behind the very pawn that the rook-endgame theme is about
    // is mentioned in that theme's sentence.
    Square rook_on_theme = SQ_NONE;
    {
        struct Note { Color fav; std::string text; };
        std::vector<Note> notes;
        for (Color c : {stm, ~stm}) {
            Square f = SQ_NONE, r = SQ_NONE;
            const Square t = battery(pos, c, f, r);
            if (t != SQ_NONE && t != mate_target) { notes.push_back({c, say_battery(pos, c, f, r, t)}); break; }
        }
        for (Color c : {WHITE, BLACK}) {
            bool dark = false;
            const Bitboard w = weak_colour(pos, c, dark);
            if (w) { notes.push_back({~c, say_weak_colour(c, w, dark)}); break; }
        }
        for (Color c : {stm, ~stm}) {
            bool open = false;
            const int f = doubled_rooks(pos, c, open);
            if (f >= 0) { notes.push_back({c, say_doubled(c, f, open)}); break; }
        }
        {
            Square p = SQ_NONE;
            const Square r = rook_behind_passer(pos, p);
            bool theme_pawn = false;
            for (auto& th : themes)
                if (th.id == TH_ROOK_ENDGAME && r != SQ_NONE && th.text.find(sq(p)) != std::string::npos) theme_pawn = true;
            if (r != SQ_NONE && theme_pawn && color_of(pos.piece_on(r)) == color_of(pos.piece_on(p))) rook_on_theme = r;
            else if (r != SQ_NONE) notes.push_back({color_of(pos.piece_on(r)), say_rook_behind(pos, r, p)});
        }
        {
            Square p = SQ_NONE, o = SQ_NONE;
            if (const Square r = passive_rook(pos, p, o); r != SQ_NONE) notes.push_back({~color_of(pos.piece_on(r)), say_passive_rook(pos, r, p, o)});
        }
        if (const int k = active_king(pos); k >= 0) notes.push_back({Color(k), say_active_king(pos, Color(k))});
        int added = 0;
        for (auto& n : notes) {
            if (added >= 2) break;
            if (clear_lead && n.fav != leader) continue;
            out.push_back(n.text);
            notes_said.push_back(n.text);
            ++added;
        }
    }
    sync(40, 0, "placement");

    // the key defender and the second weakness: only in a quiet position, when there is no tactic above
    {
        bool tactic = false;
        for (const auto& x : meta) if (x.kind == 1) tactic = true;
        KeyPiece k;
        if (!tactic && !exchange && key_piece(pos, k)) out.push_back(say_key_piece(pos, k, stm == BLACK && color_of(pos.piece_on(k.s)) == BLACK ? fm_of_fen + 1 : fm_of_fen));
        sync(52, 0, "holder");
        if (!tactic && eval_white.known && !eval_white.mate && std::abs(eval_white.v) >= 150) {
            const Color us = eval_white.v > 0 ? WHITE : BLACK;
            Square w = SQ_NONE, a = SQ_NONE, b = SQ_NONE;
            if (second_weakness(pos, us, parse_line(pos, pv), w, a, b)) out.push_back(say_second_weakness(us, w, a, b));
        }
        sync(53, 0, "second");
    }

    if (opening_phase(pos) >= 20 && pos.game_ply() < 30) {
        int uw = undeveloped(pos, WHITE), ub = undeveloped(pos, BLACK);
        if (std::abs(uw - ub) >= 2) development_said.push_back(X8(SIDE(uw < ub ? WHITE : BLACK) + " van por delante en desarrollo.", SIDE(uw < ub ? WHITE : BLACK) + " ist in der Entwicklung voraus.", SIDE(uw < ub ? WHITE : BLACK) + " ont de l'avance au développement.", SIDE(uw < ub ? WHITE : BLACK) + " опережают в развитии.", SIDE(uw < ub ? WHITE : BLACK) + " estão à frente no desenvolvimento.",
                        side(uw < ub ? WHITE : BLACK) + " विकास में आगे है.",
                        side(uw < ub ? WHITE : BLACK) + " unggul dalam pengembangan.",
                        SIDE(uw < ub ? WHITE : BLACK) + " ay lamang sa development.") g_tr ? side(uw < ub ? WHITE : BLACK) + " gelişimde önde." : side(uw < ub ? WHITE : BLACK) + " is ahead in development.");
        // "Has not castled yet" is left out for a side whose exposed king was named above. If it applies to both
        // sides it is said once, and only with an open centre. With the centre closed neither king is in danger yet,
        // and two uncastled kings are simply the opening.
        bool uncastled[COLOR_NB];
        for (int c = 0; c < 2; ++c)
            uncastled[c] = !castled_or_safe(pos, Color(c)) && pos.game_ply() >= 16 && file_of(pos.king_square(Color(c))) >= FILE_D &&
                           file_of(pos.king_square(Color(c))) <= FILE_E;
        const bool open_center = popcount(pos.pieces(PAWN) & (file_bb(FILE_D) | file_bb(FILE_E))) <= 2;
        // "castle soon" among the plans below covers it, unless the plans are left out (in check)
        const bool plans_shown = !pos.in_check() && (loose_stm.empty() || type_of(pos.piece_on(loose_stm[0])) < ROOK);
        for (int c = 0; c < 2; ++c)
            if (plans_shown && !bare_king(pos, Color(c)) && castle_plan(pos, Color(c))) uncastled[c] = false;
        if (uncastled[WHITE] && uncastled[BLACK] && !open_center) uncastled[WHITE] = uncastled[BLACK] = false;
        if (uncastled[WHITE] && uncastled[BLACK] && !king_said[WHITE] && !king_said[BLACK]) {
            development_said.push_back(L("Neither side has castled yet.", "İki taraf da henüz rok yapmadı.", "Ningún bando ha enrocado todavía.",
                                             "Keine Seite hat bisher rochiert.", "Aucun des deux camps n'a encore roqué.",
                                             "Ни одна из сторон ещё не рокировалась.", "Nenhum dos lados rocou ainda.", "अभी किसी पक्ष ने किलेबंदी नहीं की है.", "Kedua pihak belum rokade.", "Wala pang panig na nag-castle."));
            uncastled[WHITE] = uncastled[BLACK] = false;
        }
        for (int c = 0; c < 2; ++c)
            if (uncastled[c] && !king_said[c])
                development_said.push_back(X8(SIDE(Color(c)) + " aún no han enrocado.", SIDE(Color(c)) + " hat noch nicht rochiert.", SIDE(Color(c)) + " n'ont pas encore roqué.", SIDE(Color(c)) + " ещё не рокировались.", SIDE(Color(c)) + " ainda não rocaram.",
                        std::string(hs(Color(c))) + " ने अभी किलेबंदी नहीं की है.",
                        side(Color(c)) + " belum rokade.",
                        SIDE(Color(c)) + " ay hindi pa nag-castle.") g_tr ? side(Color(c)) + " henüz rok yapmadı." : side(Color(c)) + " has not castled yet.");
        for (auto& d : development_said) out.push_back(d);
    }
    sync(35, 0, "development");
    for (size_t i = 0; i < out.size(); ++i)
        if (out[i] == L("Neither side has castled yet.", "İki taraf da henüz rok yapmadı.", "Ningún bando ha enrocado todavía.",
                        "Keine Seite hat bisher rochiert.", "Aucun des deux camps n'a encore roqué.",
                        "Ни одна из сторон ещё не рокировалась.", "Nenhum dos lados rocou ainda.", "अभी किसी पक्ष ने किलेबंदी नहीं की है.", "Kedua pihak belum rokade.", "Wala pang panig na nag-castle."))
            meta[i].kind = -1;   // the same for both sides


    std::string why_draw = draw_reason(pos);
    // the exact result for king and pawn against king
    const KpkNote kpk = kpk_note(pos);
    std::string wrong_note;   // the wrong bishop, the king not yet in the corner
    bool wb_draw = false;     // the wrong bishop, the king in the corner: a draw
    {
        std::string wb;
        wrong_bishop(pos, wb, wrong_note);
        if (why_draw.empty() && !wb.empty()) { why_draw = wb; wb_draw = true; }
    }
    // in a known draw neither side gets the plan "push the passed pawn"
    bool drawn = (kpk.is && !kpk.win) || wb_draw;
    for (const auto& th : themes) if (th.id == TH_PHILIDOR) drawn = true;
    if (kpk.is) {
        if (!kpk.win && why_draw.empty()) why_draw = kpk.why_draw;
    }
    // A draw with its reason is a fact about the position and stays. Who is better is not said here; the verdict line
    // (score.cpp) says it once for the whole screen.
    out.push_back(std::string());   // the draw sentence or an empty one; the plans go before it
    if (!why_draw.empty()) out.back() = X8("Es tablas, porque " + why_draw + ".", "Das ist remis, denn " + why_draw + ".", "C'est nulle, car " + why_draw + ".", "Это ничья: " + why_draw + ".", "É empate, porque " + why_draw + ".",
                        "यह ड्रॉ है, क्योंकि " + why_draw + ".",
                        "Ini remis, karena " + why_draw + ".",
                        "Tabla ito, dahil " + why_draw + ".") g_tr ? "Pozisyon berabere, çünkü " + why_draw + "." : "This is a draw, because " + why_draw + ".";

    // the typical theme of this structure and a concrete plan for each side, the side to move first. `verdict` holds
    // the draw sentence taken off above.
    {
        std::string verdict = out.back();
        out.pop_back();
        // No plans for a side with a bare king, and none at all while the side to move is in check or has to save a
        // rook or the queen. The next move is then forced or nearly so, and long-term plans would bury the point.
        const bool urgent = pos.in_check() || (!loose_stm.empty() && type_of(pos.piece_on(loose_stm[0])) >= ROOK);
        const std::vector<Move> pv_line = parse_line(pos, pv);
        std::map<std::string, std::string> goal_mine, goal_theirs;
        auto mine = (urgent || bare_king(pos, stm)) ? std::vector<std::string>{} : side_plans(pos, stm, drawn, pv_line, true, &goal_mine);
        auto theirs = (urgent || bare_king(pos, ~stm)) ? std::vector<std::string>{} : side_plans(pos, ~stm, drawn, pv_line, true, &goal_theirs);
        // a lone king racing a passed pawn: who wins the race is the most concrete fact of the position
        for (Color c : {WHITE, BLACK}) {
            if (!no_pieces(pos, WHITE) || !no_pieces(pos, BLACK)) break;   // pawn endings only
            Square far = SQ_NONE;
            for (Bitboard b = passed_pawns(pos, c); b; ) { Square x = pop_lsb(b); if (far == SQ_NONE || relative_rank(c, x) > relative_rank(c, far)) far = x; }
            if (far == SQ_NONE || relative_rank(c, far) < RANK_4) continue;
            const Square dk = pos.king_square(~c);
            const bool catches = king_catches(pos, far);
            if (catches == (kpk.is ? kpk.win : promotes_alone(pos, far))) break;   // the race alone does not decide it
            out.push_back(X8("El rey " + sides(~c) + " en " + sq(dk) + (catches ? " puede alcanzar" : " no puede alcanzar") + " el peón pasado de " + sq(far) + ".", std::string("Der ") + (~c == WHITE ? "weiße" : "schwarze") + " König auf " + sq(dk) + " holt den Freibauern auf " + sq(far) + (catches ? " ein." : " nicht mehr ein."), "Le roi " + sides(~c) + " en " + sq(dk) + (catches ? " peut rattraper" : " ne peut pas rattraper") + " le pion passé en " + sq(far) + ".", "Король " + sides(~c) + " на " + sq(dk) + (catches ? " успевает" : " не успевает") + " догнать проходную на " + sq(far) + ".", "O rei " + sides(~c) + " em " + sq(dk) + (catches ? " consegue alcançar" : " não consegue alcançar") + " o peão passado de " + sq(far) + ".",
                        sq(dk) + " पर " + hs(~c) + " का राजा " + sq(far) + " के पास्ड प्यादे को " + (catches ? "पकड़ सकता है." : "नहीं पकड़ सकता."),
                        "Raja " + sides(~c) + " di " + sq(dk) + (catches ? " bisa mengejar bidak bebas di " : " tidak bisa mengejar bidak bebas di ") + sq(far) + ".",
                        "Ang hari " + sides(~c) + " sa " + sq(dk) + (catches ? " ay makakahabol sa passed pawn sa " : " ay hindi makakahabol sa passed pawn sa ") + sq(far) + ".") g_tr ? sides(~c) + " " + sqc(dk, LOC) + "ki şahı " + sqc(far, LOC) + "ki geçer piyonu " + (catches ? "yakalayabilir." : "yakalayamaz.")
                               : sides(~c) + " king on " + sq(dk) + (catches ? " can catch the passed pawn on " : " cannot catch the passed pawn on ") + sq(far) + ".");
            break;
        }
        if (!kpk.fact.empty()) out.push_back(kpk.fact);
        if (!kpk.zugzwang.empty()) out.push_back(kpk.zugzwang);
        if (!wrong_note.empty()) out.push_back(wrong_note);
        // up to two themes; an outpost square that the plans already name is left out
        sync(88, 0, "ending");
        int themes_said = 0;
        std::vector<std::pair<Color, std::string>> breaks_said;
        for (const auto& th : themes) {
            if (themes_said >= (out.size() <= 4 ? 2 : 1)) break;
            if (th.id == TH_OUTPOST_SQUARE) continue;
            if (th.id == TH_OPPOSITION && kpk.opp) continue;   // already said with the key squares
            // a named rook-endgame setup is left out when the engine's score disagrees with its known result
            if (eval_white.known && (th.id == TH_LUCENA || th.id == TH_PHILIDOR)) {
                const Color att = th.id == TH_LUCENA ? th.c : ~th.c;
                const int sc = eval_white.mate ? (eval_white.v > 0 ? 100000 : -100000) : eval_white.v;
                const int for_att = att == WHITE ? sc : -sc;
                if (th.id == TH_LUCENA ? (for_att <= 0 || verdict_band(for_att, pos) < 2) : (for_att > 0 && verdict_band(for_att, pos) >= 3)) continue;
            }
            if (th.id == TH_ROOK_ENDGAME && rook_on_theme != SQ_NONE) {
                const Color rc = color_of(pos.piece_on(rook_on_theme));
                const std::string r = sq(rook_on_theme);
                out.push_back(capitalize(th.text) + (X8(", y la torre " + std::string(colour_f(rc)) + " de " + r + " ya está allí.",
                                                       ", und " + std::string(rc == WHITE ? "der weiße" : "der schwarze") + " Turm auf " + r + " steht schon dort.",
                                                       ", et la tour " + std::string(colour_f(rc)) + " en " + r + " y est déjà.",
                                                       ", и " + std::string(colour_f(rc)) + " ладья на " + r + " уже там.",
                                                       ", e a torre " + std::string(colour_f(rc)) + " de " + r + " já está lá.",
                        ", और " + r + " पर " + hs(rc) + " का हाथी पहले से वहाँ है.",
                        ", dan benteng " + sides(rc) + " di " + r + " sudah berada di sana.",
                        ", at naroon na ang rook " + sides(rc) + " sa " + r + ".")
                                                    g_tr ? "; " + sides(rc) + " " + sqc(rook_on_theme, LOC) + "ki kalesi zaten orada."
                                                         : ", and " + sides(rc) + " rook on " + r + " is already there."));
                ++themes_said;
                continue;
            }
            out.push_back(capitalize(th.text) + ".");
            breaks_said.insert(breaks_said.end(), th.breaks.begin(), th.breaks.end());
            ++themes_said;
        }
        sync(55, 0, "theme");
        // A pawn break that the structure sentence already named ("...d6-d5" after "...d5") is not repeated in the
        // plans. A piece route to the same square ("Nc3-d5") is a different idea and stays.
        for (auto& [c, to] : breaks_said) {
            auto& ideas = c == stm ? mine : theirs;
            ideas.erase(std::remove_if(ideas.begin(), ideas.end(), [&](const std::string& s) {
                for (size_t p = s.find("-" + to); p != std::string::npos; p = s.find("-" + to, p + 1))
                    if (p >= 2 && s[p - 2] >= 'a' && s[p - 2] <= 'h' && s[p - 1] >= '1' && s[p - 1] <= '8' &&
                        (p < 3 || !std::isalpha(static_cast<unsigned char>(s[p - 3]))))
                        return true;
                return false;
            }), ideas.end());
        }
        // At most two ideas per side. When trimming three, an idea that names no square goes first ("use the
        // half-open d-file for the rooks", "castle soon"). After that the first idea, the most important one, stays
        // together with the last piece route, since a route says which piece goes where. Without a route the first
        // two stay.
        for (auto* ideas : {&mine, &theirs}) {
            auto& v = *ideas;
            if (v.size() <= 2) continue;
            auto vague = std::find_if(v.rbegin(), v.rend(), [](const std::string& x) {
                return std::none_of(x.begin(), x.end(), [](char ch) { return ch >= '1' && ch <= '8'; });
            });
            if (vague != v.rend()) { v.erase(std::next(vague).base()); if (v.size() <= 2) continue; }
            auto route = std::find_if(v.rbegin(), v.rend() - 1, [](const std::string& x) { return x.find('(') != std::string::npos; });
            if (route != v.rend() - 1) v = {v.front(), *route};
            else v.resize(2);
        }
        if (!mine.empty() && mine == theirs) {
            // the same ideas for both sides, typically "finish developing" in the opening: one sentence instead of
            // two
            const int i = int(ph.pick({"0", "1"})[0] - '0');
            out.push_back(X8(std::string(i == 0 ? "Ambos bandos deberían " : "Ambos bandos quieren ") + join_list(mine) + ".", std::string(i == 0 ? "Beide Seiten sollten " : "Beide Seiten wollen ") + join_list(mine) + ".", std::string(i == 0 ? "Les deux camps devraient " : "Les deux camps veulent ") + join_list(mine) + ".", std::string(i == 0 ? "Обеим сторонам стоит " : "Обе стороны хотят ") + join_list(mine) + ".", std::string(i == 0 ? "Os dois lados devem " : "Os dois lados querem ") + join_list(mine) + ".",
                        "दोनों पक्ष " + join_list(mine) + (i == 0 ? " चाहेंगे." : " चाहते हैं."),
                        std::string(i == 0 ? "Kedua pihak sebaiknya " : "Kedua pihak ingin ") + join_list(mine) + ".",
                        std::string(i == 0 ? "Ang dapat gawin ng parehong panig ay " : "Gusto ng parehong panig na ") + join_list(mine) + ".") g_tr ? "İki taraf da " + join_list(mine) + " istiyor."
                               : std::string(i == 0 ? "Both sides should " : "Both sides want to ") + join_list(mine) + ".");
            sync(0, -1, "plan_both");   // the same plan for both sides says nothing about who stands better
        } else {
            // the two sides never get the same sentence frame ("White wants to ... Black wants to ...")
            int prev = -1;
            std::vector<std::pair<size_t, std::string>> goal_at;   // index of the plan sentence, and its goals
                                                                   // ("w:Pd4,Nf3")
            std::vector<std::pair<size_t, std::string>> ident_at;  // index of the plan sentence, and its side and ideas
            // ids, other forms, verbs
            std::vector<std::pair<size_t, std::pair<std::vector<std::string>, std::pair<std::string, std::string>>>> ideas_at;
            for (Color c : {stm, ~stm}) {
                const auto& ideas = c == stm ? mine : theirs;
                if (ideas.empty()) continue;
                {
                    const auto& gm = c == stm ? goal_mine : goal_theirs;
                    std::string g;
                    for (const auto& idea : ideas)
                        if (auto it = gm.find(idea); it != gm.end()) g += (g.empty() ? "" : ",") + it->second;
                    if (!g.empty()) goal_at.push_back({out.size(), std::string(c == WHITE ? "w:" : "b:") + g});
                }
                ident_at.push_back({out.size(), std::string(c == WHITE ? "w:" : "b:") + join_list(ideas)});
                int i = int(ph.pick({"0", "1", "2"})[0] - '0');
                if (i == prev) i = (i + 1) % 3;
                prev = i;
                // the sentence frame of this side, for the whole plan or for a single idea; i selects the verb
                auto frame = [&](const std::string& is, int i) -> std::string {
                    if (g_l != EN && g_l != TR)
                        return X8(SIDE(c) + (i == 0 ? " deberían " : i == 1 ? " quieren " : " pretenden ") + is + ".",
                                     SIDE(c) + (i == 0 ? " sollte " : i == 1 ? " will " : " möchte ") + is + ".",
                                     SIDE(c) + (i == 0 ? " devraient " : i == 1 ? " veulent " : " cherchent à ") + is + ".",
                                     (i == 0 ? capitalize(side(c, DAT)) + " стоит " : SIDE(c) + (i == 1 ? " хотят " : " стремятся ")) + is + ".",
                                     SIDE(c) + (i == 0 ? " devem " : i == 1 ? " querem " : " pretendem ") + is + ".",
                        i == 0 ? std::string(hs(c)) + " को " + is + " चाहिए." : i == 1 ? std::string(hs(c)) + " का लक्ष्य " + is + " है." : std::string(hs(c)) + " का इरादा " + is + " है.",
                        SIDE(c) + (i == 0 ? " sebaiknya " : i == 1 ? " ingin " : " berencana ") + is + ".",
                        (i == 0 ? "Ang dapat gawin ng " : i == 1 ? "Gusto ng " : "Ang plano ng ") + std::string(side_name(c)) + (i == 1 ? " na " : " ay ") + is + ".") std::string();
                    if (g_tr) return i == 1 ? sides(c) + " amacı " + is + "." : side(c) + " " + is + " istiyor.";
                    return std::string(side_name(c)) + (i == 0 ? " should " : i == 1 ? " wants to " : " aims to ") + is + ".";
                };
                out.push_back(frame(join_list(ideas), i));
                std::vector<std::string> ids;
                for (const auto& idea : ideas) {
                    uint64_t h = 1469598103934665603ull;
                    for (unsigned char ch : std::string(c == WHITE ? "w:" : "b:") + idea) { h ^= ch; h *= 1099511628211ull; }
                    char buf[24]; std::snprintf(buf, sizeof buf, "%c%08llx", c == WHITE ? 'w' : 'b', static_cast<unsigned long long>(h & 0xffffffffull));
                    ids.push_back(buf);
                }
                // The plan with each of the three verbs, the chosen one first, each followed by its ideas alone after
                // a '\x1f'. The verbs follow '~' in the value. The app takes a verb that the previous plan sentence
                // did not use, because the same frame twice in a row reads like a form.
                std::string tail, verbs;
                std::vector<int> order{i};
                for (int v = 0; v < 3; ++v) if (v != i) order.push_back(v);
                std::vector<std::string> fulls;   // a language with fewer frames (Turkish has two) sends each once
                for (size_t k = 0; k < order.size(); ++k) {
                    const int v = order[k];
                    const std::string f = frame(join_list(ideas), v);
                    if (std::find(fulls.begin(), fulls.end(), f) != fulls.end()) continue;
                    fulls.push_back(f);
                    if (k > 0) tail += "\x1d" + f;
                    if (ideas.size() > 1) for (const auto& idea : ideas) tail += "\x1f" + frame(idea, v);
                    // the verb as the reader sees it: the first one with the same words (Turkish verbs 0 and 2 are
                    // identical)
                    int seen = v;
                    for (int w = 0; w < v; ++w) if (frame(join_list(ideas), w) == f) { seen = w; break; }
                    verbs += char('0' + seen);
                }
                ideas_at.push_back({out.size() - 1, {ids, {tail, verbs}}});
            }
            sync(0, 2, "plan");
            for (auto& [i, g] : goal_at) if (i < meta.size()) meta[i].goal = g;
            for (auto& [i, g] : ident_at) if (i < meta.size()) meta[i].ident = g;
            for (auto& [i, g] : ideas_at) if (i < meta.size()) { meta[i].ideas = g.first; meta[i].tail = g.second.first; meta[i].verbs = g.second.second; }
        }
        sync(0, 2, "plan");
        if (!compensation.empty()) {
            out.push_back(compensation);
            sync(66, 0, "compensation");
            // "Black is a pawn down but has compensation" already gives the material count
            for (size_t i = 0; i + 1 < out.size(); ++i) if (meta[i].cat == "material") meta[i].kind = -1;
        }
        if (!verdict.empty()) { out.push_back(verdict); sync(95, 3, "draw"); }
    }

    // Putting the text together: at most three sentences, so that with the verdict line the app's text box holds at
    // most four. These are the two most important facts (tactics, then the draw, the material, the structure; ties
    // keep the order in which they were written) and one plan, the side to move's first. In a tactical position the
    // concrete threat takes the plan's place: up to three facts and no plan. With fewer facts there is room for the
    // other side's plan. `full` keeps everything, for tests and debugging.
    std::vector<size_t> facts, plans;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i].empty() || meta[i].kind < 0) continue;
        (meta[i].kind == 2 ? plans : facts).push_back(i);
    }
    std::vector<size_t> keep;
    if (full) {
        // including those marked as left out
        for (size_t i = 0; i < out.size(); ++i) if (!out[i].empty()) keep.push_back(i);
    } else {
        std::vector<size_t> ranked = facts;
        // "White's pawn on d5 is now passed" is news; the standing fact "White has a passed pawn on d5" would repeat
        // it, so it is dropped
        auto squares_of = [&](size_t i) {
            std::string r;
            const std::string& t = out[i];
            for (size_t p = 0; p + 1 < t.size(); ++p)
                if (t[p] >= 'a' && t[p] <= 'h' && t[p + 1] >= '1' && t[p + 1] <= '8' &&
                    (p == 0 || !std::isalnum(static_cast<unsigned char>(t[p - 1]))) &&
                    (p + 2 >= t.size() || !std::isalnum(static_cast<unsigned char>(t[p + 2]))))
                    r += t.substr(p, 2);
            return r;
        };
        std::vector<std::string> event_squares;
        for (size_t i : ranked) if (meta[i].cat == "event") { const std::string q = squares_of(i); if (!q.empty()) event_squares.push_back(q); }
        if (!event_squares.empty())
            ranked.erase(std::remove_if(ranked.begin(), ranked.end(), [&](size_t i) {
                if (meta[i].cat == "event" || meta[i].kind != 0) return false;
                const std::string q = squares_of(i);
                return !q.empty() && std::find(event_squares.begin(), event_squares.end(), q) != event_squares.end();
            }), ranked.end());
        std::stable_sort(ranked.begin(), ranked.end(), [&](size_t a, size_t b) { return meta[a].prio > meta[b].prio; });
        bool tactical = false;
        for (size_t j = 0; j < ranked.size() && j < 2; ++j) if (meta[ranked[j]].kind == 1) tactical = true;
        const size_t nf = std::min(ranked.size(), size_t(tactical ? 3 : 2));
        std::vector<size_t> chosen(ranked.begin(), ranked.begin() + nf);
        std::sort(chosen.begin(), chosen.end());   // the order in which they were written
        size_t room = tactical ? 0 : std::min<size_t>(3 - nf, nf >= 2 ? 1 : 2);
        for (size_t i : plans) {
            if (room == 0) break;
            chosen.push_back(i);
            --room;
        }
        keep = chosen;
    }
    // The key of each sentence is its class and the squares it names, or its words when it names no square. The app's
    // repeat rule compares keys, so the same fact in other words counts as a repeat.
    auto key_of = [&](size_t i) {
        std::string sqs;
        const std::string& t = out[i];
        for (size_t p = 0; p + 1 < t.size(); ++p)
            if (t[p] >= 'a' && t[p] <= 'h' && t[p + 1] >= '1' && t[p + 1] <= '8' &&
                (p == 0 || !std::isalnum(static_cast<unsigned char>(t[p - 1]))) &&
                (p + 2 >= t.size() || !std::isalnum(static_cast<unsigned char>(t[p + 2]))))
                sqs += t.substr(p, 2);
        std::string k = meta[i].cat + ":";
        if (meta[i].cat == "level") return std::string("event:level");
        if (!sqs.empty()) k += sqs;
        else {
            // A plan is identified by its side and ideas. "White should finish developing" and "White wants to finish
            // developing" are one fact; otherwise the repeat rule would let the second through on the next move.
            uint64_t h = 1469598103934665603ull;
            for (unsigned char ch : meta[i].ident.empty() ? t : meta[i].ident) { h ^= ch; h *= 1099511628211ull; }
            char buf[20]; std::snprintf(buf, sizeof buf, "t%llx", static_cast<unsigned long long>(h & 0xffffffffffull));
            k += buf;
        }
        return k;
    };
    // The value of a fact is what it says about the things it names. It lets the app tell "said before and still the
    // same" from "the same subject, changed". The material count is one fact whose value is the balance per piece
    // type. Any other fact names squares, and its value is what stands on them (the piece letter, and for a pawn: i
    // isolated, p passed, d doubled). A fact that names no square has no value, since its key already holds its
    // words.
    auto value_of = [&](size_t i) -> std::string {
        if (meta[i].cat == "material") {
            std::string v;
            static const char* letter = ".PNBRQ";
            for (int pt = QUEEN; pt >= PAWN; --pt) {
                const int d = cnt[WHITE][pt] - cnt[BLACK][pt];
                if (d) v += std::string(1, letter[pt]) + (d > 0 ? "+" : "") + std::to_string(d);
            }
            return v.empty() ? "0" : v;
        }
        std::string v;
        const std::string& t = out[i];
        for (size_t p = 0; p + 1 < t.size(); ++p) {
            if (!(t[p] >= 'a' && t[p] <= 'h' && t[p + 1] >= '1' && t[p + 1] <= '8') ||
                (p > 0 && std::isalnum(static_cast<unsigned char>(t[p - 1]))) ||
                (p + 2 < t.size() && std::isalnum(static_cast<unsigned char>(t[p + 2])))) continue;
            const Square s = make_square(File(t[p] - 'a'), Rank(t[p + 1] - '1'));
            const Piece pc = pos.piece_on(s);
            if (pc == NO_PIECE) { v += '.'; continue; }
            const Color c = color_of(pc);
            static const char* letters = " PNBRQK";
            char l = letters[type_of(pc)];
            if (c == BLACK) l = char(l - 'A' + 'a');
            v += l;
            if (type_of(pc) == PAWN) {
                if (isolated_pawns(pos, c) & square_bb(s)) v += 'i';
                if (passed_pawns(pos, c) & square_bb(s)) v += 'p';
                if (popcount(pos.pieces(c, PAWN) & file_bb(file_of(s))) > 1) v += 'd';
            }
        }
        return v;
    };
    std::string text;
    for (size_t i : keep) {
        if (!text.empty()) text += keys_out ? '\x1e' : ' ';
        text += out[i];
        if (keys_out) {
            // "key=value". The material count always has the same key, and the balance is its value.
            std::string k = meta[i].cat == "material" ? std::string("material") : key_of(i);
            // The goals of a plan follow its value after a '/' ("plan:d4=./w:Pd4"). The app checks them on the board
            // later to say when the plan was carried out or stopped.
            std::string v = value_of(i);
            if (!meta[i].goal.empty()) v += "/" + meta[i].goal;
            // The ideas of a plan follow after '#' and its verbs after '~'
            // ("plan:e7e5=p./b:Pe5#b1c2d3e4f,b5a6b7c8d~102"), and the text carries its other forms (see PMeta::tail).
            // When one of two ideas was said a moment ago, the app shows the other alone, and it picks the verb.
            if (!meta[i].ideas.empty()) {
                v += "#";
                for (size_t j = 0; j < meta[i].ideas.size(); ++j) v += (j ? "," : "") + meta[i].ideas[j];
                v += "~" + meta[i].verbs;
                text += meta[i].tail;
            }
            keys_out->push_back(v.empty() ? k : k + "=" + v);
        }
    }
    return text;
}

std::string describe_position(const std::string& fen, const Score& eval_white, const std::vector<std::string>& pv, bool with_verdict, bool full,
                              const std::string& prev_fen) {
    return describe_impl(fen, eval_white, pv, with_verdict, full, nullptr, prev_fen);
}

// ---------------------------------------------------------------- UCI front end

void set_language(const std::string& code) {
    static const char* codes[] = {"en", "tr", "es", "de", "fr", "ru", "pt-BR", "hi", "id", "fil"};
    g_l = EN;
    for (int i = 0; i < 10; ++i) if (code == codes[i]) g_l = Lang(i);
    if (code == "pt" || code == "pt-br") g_l = PT;
    if (code == "tl") g_l = FIL;   // the older code for Tagalog
    g_lang = codes[g_l];
    g_tr = g_l == TR;
}
const std::string& language() { return g_lang; }

bool parse_move_input(const std::string& args, MoveInput& in) {
    std::istringstream is(args);
    std::vector<std::string> t;
    for (std::string x; is >> x && t.size() < 200; ) t.push_back(x);
    if (t.empty() || t[0] != "fen") return false;
    auto keyword = [](const std::string& x) { return x == "played" || x == "prev" || x == "before" || x == "after" || x == "best" || x == "reply" || x == "alt" || x == "altscore" || x == "prevscore" || x == "line2" || x == "line3" || x == "score2" || x == "score3" || x == "forms" || x == "was"; };
    size_t i = 1;
    std::string fen;
    for (; i < t.size() && i <= 6 && !keyword(t[i]); ++i) fen += (fen.empty() ? "" : " ") + t[i];
    in = MoveInput();
    in.fen = fen;
    in.more.resize(2);
    in.more_scores.resize(2);
    std::vector<std::string>* list = nullptr;
    auto score = [&](Score& s) {
        if (i + 2 < t.size() && (t[i + 1] == "cp" || t[i + 1] == "mate")) {
            s.known = true; s.mate = t[i + 1] == "mate"; s.v = std::atoi(t[i + 2].c_str()); i += 2;
            if (s.mate && s.v == 0) s.known = false;   // "mate 0" carries no information here
        }
    };
    for (; i < t.size(); ++i) {
        const std::string& x = t[i];
        if (x == "played") { if (i + 1 < t.size()) in.played = t[++i]; list = nullptr; }
        else if (x == "prev") { if (i + 1 < t.size()) in.prev = t[++i]; list = nullptr; }
        else if (x == "was") { if (i + 1 < t.size()) in.was = t[++i]; list = nullptr; }
        else if (x == "before") { score(in.before); list = nullptr; }
        else if (x == "after") { score(in.after); list = nullptr; }
        else if (x == "alt") { if (i + 1 < t.size()) in.alt = t[++i]; list = nullptr; }
        else if (x == "altscore") { score(in.alt_score); list = nullptr; }
        else if (x == "prevscore") { score(in.prev_best); list = nullptr; }
        else if (x == "score2") { score(in.more_scores[0]); list = nullptr; }
        else if (x == "score3") { score(in.more_scores[1]); list = nullptr; }
        else if (x == "forms") { if (i + 1 < t.size()) in.forms = t[++i] == "1"; list = nullptr; }
        else if (x == "best") list = &in.best;
        else if (x == "reply") list = &in.reply;
        else if (x == "line2") list = &in.more[0];
        else if (x == "line3") list = &in.more[1];
        else if (list && list->size() < 24) list->push_back(x);
    }
    // the engine's second line stands in for "alt" when the caller sent only the lines
    if (in.alt.empty() && !in.more[0].empty() && in.more_scores[0].known) { in.alt = in.more[0][0]; in.alt_score = in.more_scores[0]; }
    if (in.more[1].empty()) { in.more.pop_back(); in.more_scores.pop_back(); }
    if (in.more.size() == 1 && in.more[0].empty()) { in.more.clear(); in.more_scores.clear(); }
    return !fen.empty();
}

// ---------------------------------------------------------------- an engine line in words

namespace {

// The same position with the piece on `to` back on `from`, which is empty
std::string fen_moved_back(const Position& pos, Square to, Square from) {
    const std::string f = pos.to_fen();
    std::vector<std::string> row(8);
    size_t r = 0;
    for (char c : f.substr(0, f.find(' '))) {
        if (c == '/') ++r;
        else if (c >= '1' && c <= '8') row[r] += std::string(size_t(c - '0'), '.');
        else row[r] += c;
    }
    auto cell = [&](Square s) -> char& { return row[size_t(7 - int(rank_of(s)))][size_t(file_of(s))]; };
    std::swap(cell(to), cell(from));
    std::string back;
    for (size_t k = 0; k < 8; ++k) {
        int gap = 0;
        for (char c : row[k]) {
            if (c == '.') { ++gap; continue; }
            if (gap) back += char('0' + gap);
            gap = 0;
            back += c;
        }
        if (gap) back += char('0' + gap);
        if (k < 7) back += '/';
    }
    return back + f.substr(f.find(' '));
}

// What a quiet move is for, read from the line it belongs to. Each clause is a fact about the board: the piece goes on
// to another square, a later move was not possible without this one or would lose material, an enemy piece can no
// longer use a square. `pos` is the position before line[i]; empty when none of them holds.
std::string purpose_in_line(const Position& pos, const std::vector<Move>& line, size_t i, int fm) {
    const Move m = line[i];
    const Color us = pos.side_to_move();
    if (m.type_of() != NORMAL || pos.is_capture(m)) return "";
    const std::string mv = numbered(pos, m, fm, true);
    std::deque<StateInfo> st;
    Position p = pos;
    st.emplace_back();
    p.do_move(m, st.back());
    const Square to = m.to_sq();
    const PieceType pt = type_of(pos.piece_on(m.from_sq()));

    // the piece goes on: follow it through the line until it captures, is attacked by something cheaper or is taken
    {
        Position q = p;
        std::vector<Square> way{to};
        for (size_t k = i + 1; k < line.size(); ++k) {
            if (q.side_to_move() != us) {
                if (line[k].to_sq() == way.back()) break;
            } else if (line[k].from_sq() == way.back()) {
                Position x = q;
                StateInfo sx;
                bool chased = q.in_check();
                if (!chased) {
                    x.do_null_move(sx);
                    MoveList ml;
                    MoveGen::generate_legal(x, ml);
                    for (const Move r : ml) if (r.to_sq() == way.back() && x.see_ge(r, 1)) { chased = true; break; }
                }
                if (chased || q.is_capture(line[k]) || line[k].type_of() != NORMAL) break;
                way.push_back(line[k].to_sq());
            }
            st.emplace_back();
            q.do_move(line[k], st.back());
        }
        // not when the piece could have gone there at once
        const bool direct = pt == PAWN ? std::abs(int(rank_of(way.back())) - int(rank_of(m.from_sq()))) == 2 && relative_rank(us, m.from_sq()) == RANK_2
                                       : bool(attacks_bb(pt, m.from_sq(), pos.pieces()) & square_bb(way.back()));
        if (way.size() > 1 && way.back() != m.from_sq() && way.back() != to && !direct) {
            std::string r = (pt == PAWN ? "" : loc_san(std::string(1, " PNBRQK"[pt]))) + sq(to);
            for (size_t k = 1; k < way.size(); ++k) r += "-" + sq(way[k]);
            const std::string e = sq(way.back());
            r = " (" + r + ").";
            return X8(mv + " se dirige a " + e + r, mv + " steuert " + e + " an" + r, mv + " se dirige vers " + e + r, "Ход " + mv + " ведёт на " + e + r,
                      mv + " segue para " + e + r, mv + " " + e + " की ओर जाता है" + r, mv + " menuju " + e + r, mv + " ay papunta sa " + e + r)
                   g_tr ? mv + ", " + sqc(way.back(), DAT) + " gidiyor" + r : mv + " heads for " + e + r;
        }
    }

    // the next moves of the same side: is one impossible or losing with this piece still on its old square?
    Position q = p;
    for (size_t k = i + 1; k < line.size() && k <= i + 6 && line[k].to_sq() != to && line[k].from_sq() != to; ++k) {
        const Move next = line[k];
        if ((k - i) % 2 == 0 && q.piece_on(m.from_sq()) == NO_PIECE && next.type_of() != PROMOTION) {
            const std::string nx = numbered(q, next, fm + int(k - i) / 2, true);
            Position old;
            // not when the piece on its old square would leave the king in check: then every move is impossible there
            if (old.set_fen(fen_moved_back(q, to, m.from_sq())) && (q.in_check() || !old.in_check())) {
                MoveList ml;
                MoveGen::generate_legal(old, ml);
                Move same = MOVE_NONE;
                for (const Move x : ml) if (x.from_sq() == next.from_sq() && x.to_sq() == next.to_sq()) { same = x; break; }
                const bool castles = next.type_of() == CASTLING;
                if (!same.is_ok())
                    return X8(mv + " hace posible " + nx + ".", mv + " ermöglicht " + nx + ".", mv + " rend possible " + nx + ".", "Ход " + mv + " делает возможным " + nx + ".",
                              mv + " torna possível " + nx + ".", mv + " से " + nx + " संभव होता है.", mv + " memungkinkan " + nx + ".", "Dahil sa " + mv + ", nagiging posible ang " + nx + ".")
                           g_tr ? mv + ", " + nx + " hamlesini mümkün kılar." : mv + " makes " + nx + " possible.";
                if (!castles && q.see_ge(next, 0) && !old.see_ge(same, 0))
                    return X8(mv + " apoya " + nx + ".", mv + " unterstützt " + nx + ".", mv + " soutient " + nx + ".", "Ход " + mv + " поддерживает " + nx + ".",
                              mv + " apoia " + nx + ".", mv + " " + nx + " का समर्थन करता है.", mv + " mendukung " + nx + ".", "Sinusuportahan ng " + mv + " ang " + nx + ".")
                           g_tr ? mv + ", " + nx + " hamlesini destekler." : mv + " supports " + nx + ".";
            }
        }
        st.emplace_back();
        q.do_move(next, st.back());
    }

    // a pawn takes a square from a knight or bishop that could have attacked something from there
    if (pt == PAWN && !pos.in_check()) {
        Position before = pos;
        StateInfo sb;
        before.do_null_move(sb);
        MoveList ml;
        MoveGen::generate_legal(before, ml);
        for (const Move x : ml) {
            const PieceType xp = type_of(before.piece_on(x.from_sq()));
            if ((xp != KNIGHT && xp != BISHOP) || before.is_capture(x) || !(pawn_attacks_bb(us, to) & square_bb(x.to_sq()))) continue;
            if (!before.see_ge(x, 0) || !p.is_pseudo_legal(x) || !p.is_legal(x) || p.see_ge(x, 0)) continue;
            const Bitboard hits = attacks_bb(xp, x.to_sq(), before.pieces()) & before.pieces(us) & ~before.pieces(PAWN);
            if (!hits) continue;
            const Square a = x.from_sq();
            const std::string e = sq(x.to_sq());
            return X8(mv + " impide que " + piece_on_sq(pos, a) + " vaya a " + e + ".", mv + " nimmt " + piece_on_sq(pos, a, DAT) + " das Feld " + e + ".",
                      mv + " interdit " + e + " " + piece_on_sq(pos, a, DAT) + ".", "Ход " + mv + " отнимает поле " + e + " у " + piece_on_sq(pos, a, GEN) + ".",
                      mv + " impede que " + piece_on_sq(pos, a) + " vá para " + e + ".", mv + " " + piece_on_sq(pos, a, DAT) + " को " + e + " पर आने से रोकता है.",
                      mv + " mencegah " + piece_on_sq(pos, a) + " masuk ke " + e + ".", "Pinipigilan ng " + mv + " ang " + piece_on_sq(pos, a) + " na pumunta sa " + e + ".")
                   g_tr ? mv + ", " + piece_on_sq(pos, a, DAT) + " " + sqc(x.to_sq(), ACC) + " kapatır." : mv + " keeps " + piece_on_sq(pos, a) + " out of " + e + ".";
        }
    }
    // an answer to a check
    if (pos.in_check()) {
        MoveList ml;
        MoveGen::generate_legal(pos, ml);
        if (ml.size() == 1)
            return X8(mv + " es la única jugada legal.", mv + " ist der einzige legale Zug.", mv + " est le seul coup légal.", mv + " — единственный возможный ход.",
                      mv + " é o único lance legal.", mv + " एकमात्र वैध चाल है.", mv + " adalah satu-satunya langkah legal.", "Ang " + mv + " ang tanging legal na tira.")
                   g_tr ? mv + " kurala uygun tek hamle." : mv + " is the only legal move.";
        if (pt == KING)
            return X8(mv + " saca al rey del jaque.", mv + " bringt den König aus dem Schach.", mv + " sort le roi de l'échec.", "Ход " + mv + " уводит короля из-под шаха.",
                      mv + " tira o rei do xeque.", mv + " राजा को शह से निकालता है.", mv + " mengeluarkan raja dari skak.", "Inilalabas ng " + mv + " ang hari sa check.")
                   g_tr ? mv + " şahı şahtan çıkarır." : mv + " gets the king out of check.";
        return "";
    }

    // the last piece between the rooks goes away
    const Bitboard rooks = pos.pieces(us, ROOK);
    if (pt != ROOK && popcount(rooks) == 2 && rank_of(lsb(rooks)) == rank_of(msb(rooks))) {
        const Bitboard between = between_bb(lsb(rooks), msb(rooks));
        if ((between & pos.pieces()) && !(between & p.pieces()))
            return X8(mv + " conecta las torres.", mv + " verbindet die Türme.", mv + " relie les tours.", "Ход " + mv + " соединяет ладьи.",
                      mv + " liga as torres.", mv + " हाथियों को जोड़ता है.", mv + " menghubungkan kedua benteng.", "Pinagdudugtong ng " + mv + " ang mga rook.")
                   g_tr ? mv + ", kaleleri birbirine bağlar." : mv + " connects the rooks.";
    }

    // a pawn opens the first square off the back rank for a king that has left the center
    const Square ks = pos.king_square(us);
    if (pt == PAWN && relative_rank(us, ks) == RANK_1 && file_of(ks) != FILE_D && file_of(ks) != FILE_E && pos.pieces(~us, ROOK, QUEEN)) {
        auto ways_out = [&](const Position& x) {
            Bitboard out = 0;
            for (Bitboard b = king_attacks_bb(ks) & ~rank_bb(rank_of(ks)) & ~x.pieces(us); b; ) {
                const Square s = pop_lsb(b);
                if (!(x.attackers_to(s, x.pieces() ^ square_bb(ks)) & x.pieces(~us))) out |= square_bb(s);
            }
            return out;
        };
        const Bitboard now = ways_out(p);
        if (now && !ways_out(pos)) {
            const std::string e = sq(lsb(now));
            return X8(mv + " da al rey la casilla de escape " + e + ".", mv + " gibt dem König das Fluchtfeld " + e + ".", mv + " donne au roi la case de fuite " + e + ".",
                      "Ход " + mv + " делает королю форточку на " + e + ".", mv + " dá ao rei a casa de fuga " + e + ".", mv + " राजा को निकलने के लिए " + e + " खाना देता है.",
                      mv + " memberi raja petak pelarian " + e + ".", "Binibigyan ng " + mv + " ang hari ng matatakbuhang square sa " + e + ".")
                   g_tr ? mv + ", şaha " + sqc(lsb(now), LOC) + " bir kaçış karesi açar." : mv + " gives the king an escape square on " + e + ".";
        }
    }
    return "";
}

} // namespace

std::string walk_line(const std::string& args) {
    std::istringstream is(args);
    std::string x, fen, prev;
    std::vector<std::string> ucis;
    Score score;
    size_t plies = 12;
    if (!(is >> x) || x != "fen") return "walkthrough";
    for (int k = 0; k < 6 && is >> x; ++k) fen += (k ? " " : "") + x;
    while (is >> x) {
        if (x == "prev") is >> prev;
        else if (x == "plies") { int n = 0; is >> n; plies = size_t(std::clamp(n, 1, 24)); }
        else if (x == "score") { is >> x; score.mate = x == "mate"; score.known = bool(is >> score.v) && !(score.mate && score.v == 0); }
        else if (x == "line") while (is >> x && ucis.size() < 24) ucis.push_back(x);
    }
    Position pos;
    if (!pos.set_fen(fen)) return "walkthrough";
    std::vector<Move> line = parse_line(pos, ucis);
    if (line.size() > plies) line.resize(plies);

    // the positions along the line; a line that breaks off in an exchange or on a check is cut before it
    std::deque<StateInfo> st;
    std::vector<Position> at{pos};
    for (const Move m : line) {
        at.push_back(at.back());
        st.emplace_back();
        at.back().do_move(m, st.back());
    }
    for (int k = 0; k < 3 && line.size() > 1 && !no_legal_moves(at.back()); ++k) {
        MoveList ml;
        MoveGen::generate_legal(at.back(), ml);
        bool back = at.back().in_check();
        if (!back && !at[line.size() - 1].is_capture(line.back())) break;
        for (const Move r : ml) back |= r.to_sq() == line.back().to_sq() && at.back().see_ge(r, 1);
        if (!back) break;
        line.pop_back();
        at.pop_back();
    }

    auto flat = [](std::string s) { for (char& c : s) if (static_cast<unsigned char>(c) < 0x20) c = ' '; return s; };
    std::string out = "walkthrough ";
    bool gain_said = false;
    int fm = std::max(1, std::atoi(fen.substr(fen.rfind(' ') + 1).c_str()));
    for (size_t i = 0; i < line.size(); ++i) {
        MoveInput in;
        in.fen = at[i].to_fen();
        in.played = move_to_uci(line[i]);
        in.prev = i ? move_to_uci(line[i - 1]) : prev;
        in.in_line = true;
        for (size_t k = i; k < line.size(); ++k) in.best.push_back(move_to_uci(line[k]));
        in.reply.assign(in.best.begin() + 1, in.best.end());
        if (score.known) {
            // the score of the line for the side to move here; a mate comes one move nearer with every move of the winner
            const bool own = i % 2 == 0;
            Score s = score;
            if (!score.mate) s.v = own ? score.v : -score.v;
            else {
                const int n = std::abs(score.v);
                const bool winner = (score.v > 0) == own;
                const int done = int(score.v > 0 ? (i + 1) / 2 : i / 2), left = n - done;
                s.known = left > 0;
                s.v = winner ? left : -left;
                in.after = s;
                if (winner) { in.after.v = left - 1; in.after.known = left > 1; }
            }
            in.before = s;
            if (!score.mate) in.after = s;
        }
        // What the line wins is said about the first move that has no other reason, and at the end. A mate is said at
        // once, with its moves.
        in.no_gain = i > 0 || !(score.known && score.mate && score.v > 0);
        std::string text = explain_move(in);
        if (text.empty()) text = purpose_in_line(at[i], line, i, fm);
        if (text.empty() && in.no_gain && !gain_said) {
            in.no_gain = false;
            text = explain_move(in);
            gain_said = !text.empty();
        }
        out += (i ? "\x1e" : "") + in.played + "\x1f" + flat(text);
        if (at[i].side_to_move() == BLACK) ++fm;
    }

    // the end: what the line has won, and what stands on the board there
    std::string end;
    const Position& last = at.back();
    if (!line.empty() && !(last.in_check() && no_legal_moves(last))) {
        Score ev;
        if (score.known && !score.mate) { ev = score; if (pos.side_to_move() == BLACK) ev.v = -ev.v; }
        std::vector<std::string> keys;
        const std::string about = describe_impl(last.to_fen(), ev, {}, true, false, &keys, "");
        for (const Color c : {WHITE, BLACK}) {
            const LineMaterial lm = line_material(pos, line, c, line.size());
            const std::string mw = lm.delta >= 80 ? gain_words(pos, line, c, lm.delta, lm.settle) : "";
            if (mw.empty()) continue;
            const std::string s = side(c);
            end = X8("En esta línea " + s + " ganan " + mw + ".", "In dieser Variante gewinnt " + s + " " + mw + ".", "Dans cette variante, " + s + " gagnent " + mw + ".",
                     "В этом варианте " + s + " выигрывают " + mw + ".", "Nesta variante, " + s + " ganham " + mw + ".", "इस वेरिएशन में " + s + " " + mw + " जीतता है.",
                     "Dalam variasi ini " + s + " memenangkan " + mw + ".", "Sa linyang ito, nananalo " + s + " ng " + mw + ".")
                  g_tr ? "Bu varyantta " + s + " " + mw + " kazanır." : "In this line " + s + " wins " + mw + ".";
            break;
        }
        size_t k = 0;
        std::istringstream parts(about);
        for (std::string s; std::getline(parts, s, '\x1e'); ++k) {
            s.resize(std::min(s.size(), s.find_first_of("\x1c\x1d\x1f")));   // the first of several wordings
            if (s.empty() || (!end.empty() && k < keys.size() && keys[k].rfind("material", 0) == 0)) continue;
            end += (end.empty() ? "" : " ") + s;
        }
    }
    return out + "\t" + flat(end);
}

std::string handle_command(const std::string& cmd, const std::string& args) {
    std::istringstream is(args);
    std::vector<std::string> t;
    for (std::string x; is >> x && t.size() < 200; ) t.push_back(x);
    const std::string head = cmd == "explain" ? "explanation" : "description";
    if (t.empty() || t[0] != "fen") return head;
    auto keyword = [](const std::string& x) { return x == "played" || x == "prev" || x == "before" || x == "after" || x == "best" || x == "reply" || x == "eval" || x == "alt" || x == "altscore" || x == "prevscore" || x == "pv" || x == "verdict" || x == "keys" || x == "full" || x == "plangate" || x == "line2" || x == "line3" || x == "score2" || x == "score3" || x == "forms"; };
    size_t i = 1;
    std::string fen;
    for (; i < t.size() && i <= 6 && !keyword(t[i]); ++i) fen += (fen.empty() ? "" : " ") + t[i];
    if (cmd == "describe") {
        Score ev;   // optional: "eval cp <n>" / "eval mate <n>", White's point of view
        if (i + 2 < t.size() && t[i] == "eval" && (t[i + 1] == "cp" || t[i + 1] == "mate")) {
            ev.known = true; ev.mate = t[i + 1] == "mate"; ev.v = std::atoi(t[i + 2].c_str());
            if (ev.mate && ev.v == 0) ev.known = false;
        }
        // optional: "pv <uci>...", the engine's line from this position, used to check routes and plans
        // optional: "verdict 0", accepted and ignored, see describe_position
        std::vector<std::string> pv;
        // optional: "keys 1", the sentences separated by U+001E, then a tab and their fact keys (for the app's repeat
        // rule); "full 1", every sentence without the length limit (debugging); "plangate 0", plans without the
        // engine check (tests). optional: "prev <fen>", the position before the last move, for sentences about what
        // it changed ("the pawn on d5 is now passed"). All of these come before "pv".
        bool with_verdict = true, keys = false, full = false, gate = true;
        std::string prev_fen;
        for (size_t j = i; j < t.size(); ++j) {
            if (t[j] == "prev") {
                for (size_t k = j + 1; k < t.size() && k <= j + 6 && !keyword(t[k]) && t[k] != "keys" && t[k] != "full" && t[k] != "plangate" && t[k] != "verdict"; ++k)
                    prev_fen += (prev_fen.empty() ? "" : " ") + t[k];
            }
            if (t[j] == "verdict" && j + 1 < t.size()) with_verdict = t[j + 1] != "0";
            if (t[j] == "keys" && j + 1 < t.size()) keys = t[j + 1] == "1";
            if (t[j] == "full" && j + 1 < t.size()) full = t[j + 1] == "1";
            if (t[j] == "plangate" && j + 1 < t.size()) gate = t[j + 1] != "0";
            if (t[j] == "pv") { for (size_t k = j + 1; k < t.size() && pv.size() < 24; ++k) pv.push_back(t[k]); break; }
        }
        struct GateFlag { bool old; explicit GateFlag(bool on) : old(g_plan_gate) { g_plan_gate = on; } ~GateFlag() { g_plan_gate = old; } } flag(gate);
        if (!keys) return head + " " + describe_position(fen, ev, pv, with_verdict, full, prev_fen);
        std::vector<std::string> ks;
        std::string text = describe_impl(fen, ev, pv, with_verdict, full, &ks, prev_fen);
        std::string k;
        for (auto& x : ks) k += (k.empty() ? "" : " ") + x;
        return head + " " + text + "\t" + k;
    }

    MoveInput in;
    if (!parse_move_input(args, in)) return head;
    auto flat = [](std::string x) { for (char& c : x) if (c == '\n' || c == '\r' || c == '\t' || c == '\x1d') c = ' '; return x; };
    if (in.forms) {
        // "forms 1": every wording of the first clause, U+001D between them, then a tab and their frames, and a tab
        // and "sacrifice" when the move gives up a piece and that is sound
        std::string text, fr;
        bool sacrifice = false;
        for (auto& [f, t] : explain_move_forms(in, &sacrifice)) {
            if (!fr.empty()) { text += '\x1d'; fr += ' '; }
            text += flat(t); fr += f;
        }
        return head + " " + text + "\t" + fr + (sacrifice ? "\tsacrifice" : "");
    }
    return head + " " + flat(explain_move(in));
}

} // namespace rs::Explain

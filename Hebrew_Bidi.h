#pragma once
// =========================================================================
// Hebrew_Bidi.h - lightweight right-to-left text support for LovyanGFX
//
// LovyanGFX draws UTF-8 strictly left-to-right. To show Hebrew correctly we
// keep text in *logical* order (as it arrives from the feed), wrap it into
// lines, and then convert each finished line to *visual* order with a
// simplified Unicode Bidirectional Algorithm (UAX #9) for an RTL paragraph:
//   - Hebrew runs are reversed, Latin words and numbers keep their order
//   - "20:30", "3.5%", "1,000", "03-1234567" stay together as one number
//   - punctuation between runs (": " , "- " , quotes) lands on the right side
//   - brackets are mirrored inside RTL text
//
// Also provides helpers to decode HTML entities and to map characters the
// font does not contain (dashes, curly quotes, NBSP, niqqud...) to ones it does.
//
// No Arduino dependencies: plain C/C++ so it can be unit-tested on a PC.
// =========================================================================

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

namespace HebBidi {

static const int MAX_CP = 256;   // max code points per converted line

enum BType : uint8_t { T_L, T_R, T_EN, T_ES, T_ET, T_CS, T_WS, T_ON };

// ---------- UTF-8 helpers ------------------------------------------------

// Decodes one code point; returns number of bytes consumed (>=1).
static inline int utf8Decode(const char* s, uint32_t* cp) {
    const uint8_t c = (uint8_t)s[0];
    if (c < 0x80) { *cp = c; return 1; }
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(c & 0x1F) << 6) | (s[1] & 0x3F);
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
              ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        return 4;
    }
    *cp = 0xFFFD;   // invalid / truncated sequence
    return 1;
}

static inline int utf8Encode(uint32_t cp, char* out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// If a buffer was cut in the middle of a multi-byte character, drop the
// partial character so the font never sees a broken sequence.
static inline void utf8TrimPartialTail(char* s) {
    size_t len = strlen(s);
    if (len == 0) return;
    size_t i = len;
    int back = 0;
    while (i > 0 && back < 4 && (((uint8_t)s[i - 1]) & 0xC0) == 0x80) { i--; back++; }
    if (i == 0) { s[0] = '\0'; return; }
    uint8_t lead = (uint8_t)s[i - 1];
    int need = 1;
    if ((lead & 0xE0) == 0xC0) need = 2;
    else if ((lead & 0xF0) == 0xE0) need = 3;
    else if ((lead & 0xF8) == 0xF0) need = 4;
    if (need > 1 && back + 1 < need) s[i - 1] = '\0';
}

// ---------- character classes --------------------------------------------

static inline bool isHebrewMark(uint32_t c) {
    // niqqud / cantillation (combining marks); maqaf 05BE, paseq 05C0,
    // sof pasuq 05C3 and nun hafukha 05C6 are visible and are kept.
    return (c >= 0x0591 && c <= 0x05C7) &&
           c != 0x05BE && c != 0x05C0 && c != 0x05C3 && c != 0x05C6;
}

static inline BType classify(uint32_t c) {
    if (c >= '0' && c <= '9') return T_EN;
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return T_L;
    if (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7) return T_L;
    if (c >= 0x0590 && c <= 0x05FF) return T_R;           // letters, maqaf, geresh, gershayim
    if (c >= 0xFB1D && c <= 0xFB4F) return T_R;           // Hebrew presentation forms
    if (c == '+' || c == '-') return T_ES;
    if (c == '%' || c == '$' || c == '#' || c == 0x00B0 || c == 0x20AA || c == 0x20AC) return T_ET;
    if (c == ',' || c == '.' || c == ':' || c == '/') return T_CS;
    if (c == ' ' || c == '\t') return T_WS;
    return T_ON;
}

static inline uint32_t mirrorChar(uint32_t c) {
    switch (c) {
        case '(': return ')';
        case ')': return '(';
        case '[': return ']';
        case ']': return '[';
        case '{': return '}';
        case '}': return '{';
        case '<': return '>';
        case '>': return '<';
        case 0x00AB: return 0x00BB;
        case 0x00BB: return 0x00AB;
        default: return c;
    }
}

static inline void reverseRange(uint16_t* a, int from, int to) {   // inclusive
    while (from < to) {
        uint16_t t = a[from]; a[from] = a[to]; a[to] = t;
        from++; to--;
    }
}

// ---------- logical -> visual ---------------------------------------------

// Converts ONE display line from logical order into visual left-to-right
// order for drawString(). rtlParagraph=true for Hebrew sources (draw with a
// right datum); false for English sources (left datum) - Hebrew words inside
// English text are still reversed correctly.
static void toVisual(const char* in, char* out, size_t outSize, bool rtlParagraph = true) {
    const uint8_t paraDir = rtlParagraph ? T_R : T_L;
    static uint32_t cps[MAX_CP];
    static uint8_t  types[MAX_CP];
    static uint8_t  levels[MAX_CP];
    static uint16_t order[MAX_CP];

    if (!out || outSize == 0) return;
    out[0] = '\0';
    if (!in) return;

    // 1. decode (marks were stripped by normalizeForFont; skip any leftovers)
    int n = 0;
    for (const char* p = in; *p && n < MAX_CP;) {
        uint32_t cp;
        p += utf8Decode(p, &cp);
        if (isHebrewMark(cp)) continue;
        cps[n] = cp;
        types[n] = classify(cp);
        n++;
    }
    if (n == 0) return;

    // W4: a single separator between two digits joins the number (1,000 / 20:30 / 03-123)
    for (int i = 1; i + 1 < n; i++) {
        if (types[i - 1] == T_EN && types[i + 1] == T_EN) {
            if (types[i] == T_CS || types[i] == T_ES) types[i] = T_EN;
        }
    }
    // W5: terminators next to numbers become part of them (50%, 30$)
    for (int i = 0; i < n;) {
        if (types[i] != T_ET) { i++; continue; }
        int j = i;
        while (j < n && types[j] == T_ET) j++;
        bool touchesNumber = (i > 0 && types[i - 1] == T_EN) || (j < n && types[j] == T_EN);
        if (touchesNumber) for (int k = i; k < j; k++) types[k] = T_EN;
        i = j;
    }
    // W6: remaining separators / terminators are neutral
    for (int i = 0; i < n; i++) {
        if (types[i] == T_ES || types[i] == T_ET || types[i] == T_CS) types[i] = T_ON;
    }
    // W7: numbers following Latin text behave as Latin
    {
        uint8_t lastStrong = paraDir;
        for (int i = 0; i < n; i++) {
            if (types[i] == T_L || types[i] == T_R) lastStrong = types[i];
            else if (types[i] == T_EN && lastStrong == T_L) types[i] = T_L;
        }
    }
    // N1/N2: neutrals take the direction of their neighbours if both agree,
    // otherwise the paragraph direction. Numbers count as RTL here (W7 already
    // turned numbers after Latin text into L).
    for (int i = 0; i < n;) {
        if (types[i] != T_WS && types[i] != T_ON) { i++; continue; }
        int j = i;
        while (j < n && (types[j] == T_WS || types[j] == T_ON)) j++;
        uint8_t before = (i == 0) ? paraDir : (types[i - 1] == T_L ? T_L : T_R);
        uint8_t after  = (j >= n) ? paraDir : (types[j] == T_L ? T_L : T_R);
        uint8_t res = (before == after) ? before : paraDir;
        for (int k = i; k < j; k++) types[k] = res;
        i = j;
    }
    // I1/I2: embedding levels. RTL paragraph = level 1, LTR paragraph = level 0.
    for (int i = 0; i < n; i++) {
        if (rtlParagraph) levels[i] = (types[i] == T_R) ? 1 : 2;              // L, EN -> 2
        else              levels[i] = (types[i] == T_R) ? 1 : (types[i] == T_EN ? 2 : 0);
        order[i] = (uint16_t)i;
    }
    // L2: from the highest level down to 1, reverse every run at or above it
    for (int lvl = 2; lvl >= 1; lvl--) {
        for (int i = 0; i < n;) {
            if (levels[i] < lvl) { i++; continue; }
            int j = i;
            while (j < n && levels[j] >= lvl) j++;
            reverseRange(order, i, j - 1);
            i = j;
        }
    }

    // L4 + encode
    size_t pos = 0;
    for (int k = 0; k < n; k++) {
        int i = order[k];
        uint32_t cp = cps[i];
        if (levels[i] & 1) cp = mirrorChar(cp);
        char buf[4];
        int bl = utf8Encode(cp, buf);
        if (pos + (size_t)bl + 1 > outSize) break;
        memcpy(out + pos, buf, (size_t)bl);
        pos += (size_t)bl;
    }
    out[pos] = '\0';
}

// ---------- feed text cleanup ---------------------------------------------

// Decodes &quot; &amp; &#1488; &#x27; &nbsp; &ndash; ... in place.
static void decodeHtmlEntities(char* s) {
    struct Ent { const char* name; uint32_t cp; };
    static const Ent ents[] = {
        { "quot", '"' }, { "apos", '\'' }, { "amp", '&' }, { "lt", '<' }, { "gt", '>' },
        { "nbsp", 0x00A0 }, { "ndash", 0x2013 }, { "mdash", 0x2014 }, { "hellip", 0x2026 },
        { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "ldquo", 0x201C }, { "rdquo", 0x201D },
        { "bdquo", 0x201E }, { "laquo", 0x00AB }, { "raquo", 0x00BB }, { "shy", 0x00AD },
        { "lrm", 0x200E }, { "rlm", 0x200F }, { "deg", 0x00B0 }
    };
    char* r = s;
    char* w = s;
    while (*r) {
        if (*r == '&') {
            const char* semi = strchr(r, ';');
            if (semi && semi - r <= 10) {
                uint32_t cp = 0;
                bool ok = false;
                if (r[1] == '#') {
                    char* end = nullptr;
                    if (r[2] == 'x' || r[2] == 'X') cp = (uint32_t)strtoul(r + 3, &end, 16);
                    else cp = (uint32_t)strtoul(r + 2, &end, 10);
                    ok = (end == semi && cp > 0 && cp < 0x110000);
                } else {
                    size_t nl = (size_t)(semi - r - 1);
                    for (size_t e = 0; e < sizeof(ents) / sizeof(ents[0]); e++) {
                        if (strlen(ents[e].name) == nl && strncmp(r + 1, ents[e].name, nl) == 0) {
                            cp = ents[e].cp;
                            ok = true;
                            break;
                        }
                    }
                }
                if (ok) {
                    char buf[4];
                    int bl = utf8Encode(cp, buf);   // never longer than the entity text
                    memcpy(w, buf, (size_t)bl);
                    w += bl;
                    r = (char*)semi + 1;
                    continue;
                }
            }
        }
        *w++ = *r++;
    }
    *w = '\0';
}

// Maps characters that the 1bpp Hebrew font lacks (it has ASCII + U+0590..05FF)
// to close equivalents, strips niqqud and invisible bidi controls, and
// collapses whitespace. Works in place; result is never longer than outSize-1.
static void normalizeForFont(char* s, size_t bufSize) {
    static char tmp[512];
    size_t w = 0;
    bool lastSpace = true;   // also trims leading spaces
    for (const char* p = s; *p;) {
        uint32_t c;
        p += utf8Decode(p, &c);
        const char* rep = nullptr;
        char one[5];

        if (c == '\t' || c == '\n' || c == '\r' || c == 0x00A0 ||
            (c >= 0x2000 && c <= 0x200A) || c == 0x202F || c == 0x205F || c == 0x3000) {
            rep = " ";
        } else if (c == 0x2010 || c == 0x2011 || c == 0x2012 || c == 0x2013 ||
                   c == 0x2014 || c == 0x2015 || c == 0x2212) {
            rep = "-";
        } else if (c == 0x201C || c == 0x201D || c == 0x201E || c == 0x201F ||
                   c == 0x00AB || c == 0x00BB || c == 0x2033) {
            rep = "\"";
        } else if (c == 0x2018 || c == 0x2019 || c == 0x201A || c == 0x201B ||
                   c == 0x2032 || c == 0x00B4 || c == 0x0060) {
            rep = "'";
        } else if (c == 0x2026) {
            rep = "...";
        } else if (c == 0x20AA) {
            rep = "\xD7\xA9\"\xD7\x97";                         // ש"ח
        } else if (c == 0x00AD || (c >= 0x200B && c <= 0x200F) ||
                   (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) ||
                   c == 0xFEFF || isHebrewMark(c)) {
            rep = "";                                           // invisible / combining
        } else if (c < 0x20 || c == 0x7F) {
            rep = "";
        } else if (c >= 0x00C0 && c <= 0x00FF) {
            // accented Latin-1 letters -> plain ASCII (é->e, ñ->n, ü->u, ×->x, ß->s)
            static const char latin1[] =
                "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs"
                "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
            one[0] = latin1[c - 0x00C0];
            one[1] = '\0';
            rep = one;
        } else if ((c >= 0x20 && c < 0x7F) || (c >= 0x0590 && c <= 0x05FF)) {
            int bl = utf8Encode(c, one);
            one[bl] = '\0';
            rep = one;
        } else {
            rep = "";                                           // no glyph in font
        }

        for (const char* q = rep; *q; q++) {
            if (*q == ' ') {
                if (lastSpace) continue;
                lastSpace = true;
            } else {
                lastSpace = false;
            }
            if (w + 1 < sizeof(tmp)) tmp[w++] = *q;
        }
    }
    while (w > 0 && tmp[w - 1] == ' ') w--;
    tmp[w] = '\0';
    if (bufSize == 0) return;
    strncpy(s, tmp, bufSize - 1);
    s[bufSize - 1] = '\0';
    utf8TrimPartialTail(s);
}

} // namespace HebBidi

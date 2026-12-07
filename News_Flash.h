#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <esp_heap_caps.h>
#include <FFat.h>      // headline cache (the 9 MB FAT partition of the app3M_fat9M_16MB scheme)
#include "Hebrew_Condensed_Regular_24.h"
#include "Hebrew_Bidi.h"
#include "Source_Logos.h"

#define HAARETZ_RSS_URL "https://www.haaretz.co.il/srv/rss---feedly"
#define YNET_RSS_URL    "https://www.ynet.co.il/Integration/StoryRss1854.xml"
#define WALLA_RSS_URL   "https://www.walla.co.il/rss/feed/news/breaking-news"
#define MAARIV_RSS_URL  "https://www.maariv.co.il/rss/rsschadashot"
#define NYT_RSS_URL     "https://rss.nytimes.com/services/xml/rss/nyt/HomePage.xml"
#define BBC_RSS_URL     "https://feeds.bbci.co.uk/news/world/rss.xml"
#define TECHCRUNCH_AI_RSS_URL "https://techcrunch.com/category/artificial-intelligence/feed/"

#define CREATIVEBLOQ_RSS_URL      "https://www.creativebloq.com/feeds.xml"
#define WEBDESIGNERDEPOT_RSS_URL  "https://webdesignerdepot.com/feed/"
#define GEEKTIME_AI_RSS_URL       "https://www.geektime.co.il/tag/ai/feed/"

#define MUZLI_RSS_URL "https://medium.muz.li/feed"
static const int NUM_SOURCES = 11;
static_assert(NUM_SOURCES == NEWS_SRC_TOTAL, "source list here and checkbox labels in WiFi_Setup.h must match");
static const int HEADLINES_PER_SOURCE = 6;
static const int DISPLAY_BULLETS = 3;
static const uint32_t NEWS_FETCH_INTERVAL_MS = 20UL * 60UL * 1000UL;
static const uint32_t NEWS_RETRY_INTERVAL_MS = 2UL * 60UL * 1000UL;
static const uint32_t NEWS_FLASH_DURATION_MS = 32000UL;

static const int MAX_SCROLL_LINES = 36;
static const int SCROLL_LINE_H = 30;
static const uint32_t SCROLL_STEP_MS = 45UL;
static const float SCROLL_STEP_PX = 1.5f;

struct NewsSource {
    const char* url;
    const char* header;         // shown next to the logo (logical order)
    const char* logName;
    bool rtl;                   // true = Hebrew (right-aligned), false = English (left-aligned)
    uint16_t brandColor;        // RGB565 brand color: accent line, bullets, frame
    const SourceLogo* logo;     // from Source_Logos.h, or nullptr
    int count;                  // headlines in the cache file (0 = nothing cached yet)
    uint32_t lastFetchMs;       // millis() of the last successful download this boot (0 = not yet)
};

// Headlines of ONE source: only the source being fetched / shown is held in RAM,
// the rest lives in per-source cache files on the FAT partition.
struct NewsTitles {
    char t[HEADLINES_PER_SOURCE][220];
    int count;
};

// Brand colors taken from each site's icon / brand:
//   Haaretz #0B68FF -> 0x0B5F   Ynet  #CC0000 -> 0xC800   Walla #066BED -> 0x035D
//   Maariv  #EF0027 -> 0xE804   NYT   off-white -> 0xDEFB  BBC News #BB1919 -> 0xB8C3
//   TechCrunch green #28BE64 -> 0x2DEC   (Creative Bloq / Webdesigner Depot / Geektime: monogram logos)
static NewsSource newsSources[NUM_SOURCES] = {
  { HAARETZ_RSS_URL, "הארץ - מבזקים",   "Haaretz", true,  0x0B5F, &LOGO_HAARETZ, 0, 0 },
  { YNET_RSS_URL,    "Ynet - מבזקים",   "Ynet",    true,  0xC800, &LOGO_YNET,    0, 0 },
  { WALLA_RSS_URL,   "וואלה! - מבזקים", "Walla",   true,  0x035D, &LOGO_WALLA,   0, 0 },
  { MAARIV_RSS_URL,  "מעריב - חדשות",   "Maariv",  true,  0xE804, &LOGO_MAARIV,  0, 0 },
  { NYT_RSS_URL,     "The New York Times", "NYT",  false, 0xDEFB, &LOGO_NYT,     0, 0 },
  { BBC_RSS_URL,     "BBC News - World", "BBC",    false, 0xB8C3, &LOGO_BBC,     0, 0 },
  { TECHCRUNCH_AI_RSS_URL, "TechCrunch - AI", "TechCrunch", false, 0x2DEC, &LOGO_TECHCRUNCH, 0, 0 },
  { CREATIVEBLOQ_RSS_URL, "Creative Bloq", "CreativeBloq", false, 0xE14B, &LOGO_CREATIVEBLOQ, 0, 0 },
  { WEBDESIGNERDEPOT_RSS_URL, "Webdesigner Depot", "WebDesignerDepot", false, 0xF3C3, &LOGO_WEBDESIGNERDEPOT, 0, 0 },
  { GEEKTIME_AI_RSS_URL, "גיקטיים - AI", "Geektime", true, 0x1CCD, &LOGO_GEEKTIME, 0, 0 },
  { MUZLI_RSS_URL, "Muzli - Design", "Muzli", false, 0x3AFF, &LOGO_MUZLI, 0, 0 }
};

// News-flash screen layout (480x320 landscape)
static const int NEWS_HEADER_X = 10;
static const int NEWS_HEADER_Y = 10;
static const int NEWS_HEADER_H = 44;
static const int NEWS_ACCENT_Y = NEWS_HEADER_Y + NEWS_HEADER_H + 3;   // brand-colored rule
static const int NEWS_VIEW_X = 16;
static const int NEWS_VIEW_Y = NEWS_ACCENT_Y + 6;
static const int NEWS_BULLET_R = 4;
static const int NEWS_TEXT_RIGHT_INSET = 22;   // room for the bullet dot on the right
static const uint16_t NEWS_TEXT_COLOR = 0xE73C;
static const uint16_t NEWS_HEADER_BG = 0x1082;  // logos are pre-blended onto this color

static inline uint16_t dim565(uint16_t c) { return (c >> 1) & 0x7BEF; }   // ~50% brightness

static bool newsFlashActive = false;
static uint32_t newsFlashEndMs = 0;
static uint32_t newsNextCycleMs = 15000UL;

// Pause between news flashes, from the setup page (WiFi_Setup.h): one choice for
// the day, one for the night (g_nightMode, 00:00-07:00) where "Off" is allowed.
static const uint32_t NEWS_OFF = 0xFFFFFFFFUL;
static uint32_t newsGapMs(void) {
    if (g_nightMode) {
        uint16_t sec = NEWS_NIGHT_GAP_S[g_newsNightIdx];
        return sec ? sec * 1000UL : NEWS_OFF;
    }
    return NEWS_DAY_GAP_S[g_newsDayIdx] * 1000UL;
}

// Scroll state for all 6 headlines
static char s_scrollLines[MAX_SCROLL_LINES][160];
static bool s_scrollLineIsFirst[MAX_SCROLL_LINES];   // first line of a headline gets a bullet dot
static uint16_t s_newsBrandColor = 0xFD20;
static bool s_newsRtl = true;                         // direction of the source being shown
static int s_scrollLineCount = 0;
static float s_scrollOffsetPx = 0.0f;
static uint32_t s_lastScrollStepMs = 0;
static TFT_eSprite s_scrollSprite(&tft);
static bool s_scrollSpriteReady = false;

// Static scratch buffers to keep loopTask stack usage minimal
static const int MAX_HEADLINE_WORDS = 48;
static char s_newsCopy[224];
static const char* s_newsWordPtrs[MAX_HEADLINE_WORDS];
static char s_newsLineBuf[160];
static char s_newsHeaderRtl[64];

static void* allocNewsBuf(size_t bytes) {
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > bytes + 8192) {
        void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p) return p;
    }
    return heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
}

// =========================================================================
// Minimal self-contained DEFLATE/GZIP decompressor
// =========================================================================
namespace TinyInflate {

    struct BitReader {
        const uint8_t* data;
        size_t size;
        size_t bytePos;
        uint32_t bitBuf;
        int bitCount;
        bool error;
    };

    static inline void brInit(BitReader& br, const uint8_t* data, size_t size) {
        br.data = data;
        br.size = size;
        br.bytePos = 0;
        br.bitBuf = 0;
        br.bitCount = 0;
        br.error = false;
    }

    static inline void brFill(BitReader& br) {
        while (br.bitCount <= 24 && br.bytePos < br.size) {
            br.bitBuf |= (uint32_t)br.data[br.bytePos++] << br.bitCount;
            br.bitCount += 8;
        }
    }

    static inline uint32_t brPeek(BitReader& br, int n) {
        brFill(br);
        if (br.bitCount < n) {
            br.error = true;
            return 0;
        }
        return br.bitBuf & ((1UL << n) - 1UL);
    }

    static inline void brDrop(BitReader& br, int n) {
        if (br.bitCount < n) {
            br.error = true;
            br.bitCount = 0;
            br.bitBuf = 0;
            return;
        }
        br.bitBuf >>= n;
        br.bitCount -= n;
    }

    static inline uint32_t brRead(BitReader& br, int n) {
        uint32_t v = brPeek(br, n);
        brDrop(br, n);
        return v;
    }

    static inline void brAlignByte(BitReader& br) {
        int rem = br.bitCount & 7;
        if (rem) brDrop(br, rem);
    }

    static inline uint16_t brReadU16Aligned(BitReader& br) {
        brAlignByte(br);
        if (br.bitCount >= 16) {
            uint16_t v = (uint16_t)(br.bitBuf & 0xFFFF);
            brDrop(br, 16);
            return v;
        }
        if (br.bytePos + 2 > br.size) {
            br.error = true;
            return 0;
        }
        uint16_t v = (uint16_t)br.data[br.bytePos] | ((uint16_t)br.data[br.bytePos + 1] << 8);
        br.bytePos += 2;
        return v;
    }

    struct HuffTable {
        static const int MAX_BITS = 15;
        static const int MAX_SYMS = 288;
        int counts[MAX_BITS + 1];
        int symbols[MAX_SYMS];
    };

    static bool buildHuffTable(HuffTable& ht, const int* lengths, int numSyms) {
        memset(ht.counts, 0, sizeof(ht.counts));
        for (int i = 0; i < numSyms; i++) {
            int l = lengths[i];
            if (l < 0 || l > HuffTable::MAX_BITS) return false;
            ht.counts[l]++;
        }
        ht.counts[0] = 0;

        // offsets[len] = index in `symbols` where codes of this length start
        // (symbols are stored sorted by code length, then by symbol value).
        int offsets[HuffTable::MAX_BITS + 2];
        offsets[1] = 0;
        for (int bits = 1; bits <= HuffTable::MAX_BITS; bits++) {
            offsets[bits + 1] = offsets[bits] + ht.counts[bits];
        }

        for (int sym = 0; sym < numSyms; sym++) {
            int len = lengths[sym];
            if (len != 0) {
                int idx = offsets[len]++;
                if (idx < 0 || idx >= HuffTable::MAX_SYMS) return false;
                ht.symbols[idx] = sym;
            }
        }
        return true;
    }

    static int decodeHuff(BitReader& br, const HuffTable& ht) {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= HuffTable::MAX_BITS; len++) {
            code |= (int)brRead(br, 1);
            if (br.error) return -1;
            int count = ht.counts[len];
            if (code - count < first) {
                int pos = index + (code - first);
                if (pos < 0 || pos >= HuffTable::MAX_SYMS) return -1;
                return ht.symbols[pos];
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }

    static size_t inflateDeflate(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstCap,
        bool* outErr = nullptr) {
        if (outErr) *outErr = false;
        if (!src || !dst || dstCap == 0) return 0;

        BitReader br;
        brInit(br, src, srcLen);
        size_t outPos = 0;

        static const int lenBase[29] = {
          3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
          35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
        };
        static const int lenExtra[29] = {
          0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
          3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
        };
        static const int distBase[30] = {
          1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
          257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
        };
        static const int distExtra[30] = {
          0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
          7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
        };
        static const int clOrder[19] = {
          16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
        };

        bool bfinal = false;
        while (!bfinal && !br.error) {
            bfinal = (brRead(br, 1) != 0);
            uint32_t btype = brRead(br, 2);
            if (br.error) break;

            if (btype == 0) {
                uint16_t len = brReadU16Aligned(br);
                (void)brReadU16Aligned(br);
                if (br.error) break;
                for (uint16_t i = 0; i < len; i++) {
                    uint8_t b = 0;
                    if (br.bitCount >= 8) {
                        b = (uint8_t)brRead(br, 8);
                    }
                    else {
                        if (br.bytePos >= br.size) { br.error = true; break; }
                        b = br.data[br.bytePos++];
                    }
                    if (outPos >= dstCap - 1) { dst[outPos] = '\0'; return outPos; }
                    dst[outPos++] = b;
                }
            }
            else if (btype == 1 || btype == 2) {
                HuffTable litTable, distTable;

                if (btype == 1) {
                    int litLens[288];
                    for (int i = 0; i <= 143; i++) litLens[i] = 8;
                    for (int i = 144; i <= 255; i++) litLens[i] = 9;
                    for (int i = 256; i <= 279; i++) litLens[i] = 7;
                    for (int i = 280; i <= 287; i++) litLens[i] = 8;
                    if (!buildHuffTable(litTable, litLens, 288)) { br.error = true; break; }

                    int distLens[32];
                    for (int i = 0; i < 32; i++) distLens[i] = 5;
                    if (!buildHuffTable(distTable, distLens, 32)) { br.error = true; break; }
                }
                else {
                    int hlit = (int)brRead(br, 5) + 257;
                    int hdist = (int)brRead(br, 5) + 1;
                    int hclen = (int)brRead(br, 4) + 4;
                    if (br.error || hlit > 286 || hdist > 30) { br.error = true; break; }

                    int clLens[19] = { 0 };
                    for (int i = 0; i < hclen; i++) {
                        clLens[clOrder[i]] = (int)brRead(br, 3);
                    }
                    HuffTable clTable;
                    if (!buildHuffTable(clTable, clLens, 19)) { br.error = true; break; }

                    int totalSyms = hlit + hdist;
                    int codeLens[320] = { 0 };
                    int idx = 0;
                    while (idx < totalSyms && !br.error) {
                        int sym = decodeHuff(br, clTable);
                        if (sym < 0) { br.error = true; break; }
                        if (sym < 16) {
                            codeLens[idx++] = sym;
                        }
                        else if (sym == 16) {
                            int rep = (int)brRead(br, 2) + 3;
                            int prev = (idx > 0) ? codeLens[idx - 1] : 0;
                            while (rep-- > 0 && idx < totalSyms) codeLens[idx++] = prev;
                        }
                        else if (sym == 17) {
                            int rep = (int)brRead(br, 3) + 3;
                            while (rep-- > 0 && idx < totalSyms) codeLens[idx++] = 0;
                        }
                        else if (sym == 18) {
                            int rep = (int)brRead(br, 7) + 11;
                            while (rep-- > 0 && idx < totalSyms) codeLens[idx++] = 0;
                        }
                    }
                    if (br.error || idx != totalSyms) { br.error = true; break; }

                    if (!buildHuffTable(litTable, codeLens, hlit)) { br.error = true; break; }
                    if (!buildHuffTable(distTable, codeLens + hlit, hdist)) { br.error = true; break; }
                }

                while (!br.error) {
                    int sym = decodeHuff(br, litTable);
                    if (sym < 0 || br.error) { br.error = true; break; }
                    if (sym < 256) {
                        if (outPos >= dstCap - 1) { dst[outPos] = '\0'; return outPos; }
                        dst[outPos++] = (uint8_t)sym;
                    }
                    else if (sym == 256) {
                        break;
                    }
                    else {
                        int lenIdx = sym - 257;
                        if (lenIdx < 0 || lenIdx >= 29) { br.error = true; break; }
                        int length = lenBase[lenIdx] + (int)brRead(br, lenExtra[lenIdx]);

                        int dSym = decodeHuff(br, distTable);
                        if (dSym < 0 || dSym >= 30 || br.error) { br.error = true; break; }
                        int distance = distBase[dSym] + (int)brRead(br, distExtra[dSym]);
                        if (distance <= 0 || (size_t)distance > outPos) { br.error = true; break; }

                        for (int k = 0; k < length; k++) {
                            if (outPos >= dstCap - 1) { dst[outPos] = '\0'; return outPos; }
                            dst[outPos] = dst[outPos - (size_t)distance];
                            outPos++;
                        }
                    }
                }
            }
            else {
                br.error = true;
                break;
            }
        }

        if (outErr) *outErr = (br.error && outPos == 0);
        dst[outPos] = '\0';
        return outPos;
    }

    static size_t gunzipBuffer(const uint8_t* gz, size_t gzLen, uint8_t* dst, size_t dstCap,
        bool* outErr = nullptr) {
        if (outErr) *outErr = false;
        if (!gz || gzLen < 12 || gz[0] != 0x1F || gz[1] != 0x8B || gz[2] != 8) {
            if (outErr) *outErr = true;
            return 0;
        }

        uint8_t flg = gz[3];
        size_t pos = 10;
        if (flg & 0x04) {
            if (pos + 2 > gzLen) { if (outErr) *outErr = true; return 0; }
            uint16_t xlen = (uint16_t)gz[pos] | ((uint16_t)gz[pos + 1] << 8);
            pos += 2 + xlen;
        }
        if (flg & 0x08) {
            while (pos < gzLen && gz[pos] != 0) pos++;
            if (pos < gzLen) pos++;
        }
        if (flg & 0x10) {
            while (pos < gzLen && gz[pos] != 0) pos++;
            if (pos < gzLen) pos++;
        }
        if (flg & 0x02) {
            pos += 2;
        }
        if (pos >= gzLen) {
            if (outErr) *outErr = true;
            return 0;
        }

        size_t defLen = (gzLen > pos + 8) ? (gzLen - pos - 8) : (gzLen - pos);
        return inflateDeflate(gz + pos, defLen, dst, dstCap, outErr);
    }

} // namespace TinyInflate

static bool isTrimChar(char c) {
    return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

static void trimSpacesAndCrlf(char* s) {
    if (!s) return;
    size_t len = strlen(s);
    size_t start = 0;
    while (start < len && isTrimChar(s[start])) {
        start++;
    }
    if (start > 0) {
        memmove(s, s + start, len - start + 1);
        len -= start;
    }
    while (len > 0 && isTrimChar(s[len - 1])) {
        s[--len] = '\0';
    }
}

// Turns raw <title> content into clean, font-safe UTF-8 (still logical order).
static void cleanHeadlineText(char* s, size_t bufSize) {
    if (!s) return;
    trimSpacesAndCrlf(s);
    HebBidi::utf8TrimPartialTail(s);        // title may have been cut at buffer end
    HebBidi::decodeHtmlEntities(s);         // &quot; &#x27; &#1488; &nbsp; ...
    HebBidi::normalizeForFont(s, bufSize);  // dashes, curly quotes, niqqud, NBSP, ...
}

static bool equalsIgnoreCaseAscii(const char* a, const char* b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int parseTitlesFromBuffer(const char* xml, size_t len, NewsTitles& out) {
    if (!xml || len == 0) return 0;

    bool inItem = false;
    bool inTitle = false;
    bool inCdata = false;

    char tagBuf[32];
    size_t tagPos = 0;
    bool readingTag = false;

    char titleBuf[sizeof(out.t[0])];
    size_t titlePos = 0;
    int found = 0;

    const char* cdataStart = "<![CDATA[";
    const char* cdataEnd = "]]>";
    const size_t cdataStartLen = strlen(cdataStart);
    const size_t cdataEndLen = strlen(cdataEnd);

    for (size_t idx = 0; idx < len && found < HEADLINES_PER_SOURCE; idx++) {
        char ch = xml[idx];

        if (inItem && inTitle) {
            if (!inCdata) {
                if (ch == '<') {
                    // Look ahead: "<![CDATA[" opens a CDATA section (Ynet, Walla);
                    // any other '<' is the closing </title> tag.
                    if (idx + cdataStartLen <= len &&
                        strncmp(xml + idx, cdataStart, cdataStartLen) == 0) {
                        inCdata = true;
                        idx += cdataStartLen - 1;
                        continue;
                    }
                    titleBuf[titlePos] = '\0';
                    inTitle = false;
                    cleanHeadlineText(titleBuf, sizeof(titleBuf));
                    if (titleBuf[0] != '\0') {
                        strlcpy(out.t[found], titleBuf, sizeof(out.t[found]));
                        HebBidi::utf8TrimPartialTail(out.t[found]);
                        found++;
                    }
                    readingTag = true;
                    tagPos = 0;
                }
                else if (titlePos < sizeof(titleBuf) - 1) {
                    titleBuf[titlePos++] = ch;
                }
            }
            else {
                if (ch == ']' && idx + cdataEndLen <= len &&
                    strncmp(xml + idx, cdataEnd, cdataEndLen) == 0) {
                    inCdata = false;
                    idx += cdataEndLen - 1;
                    continue;
                }
                if (titlePos < sizeof(titleBuf) - 1) {
                    titleBuf[titlePos++] = ch;
                }
            }
            continue;
        }

        if (ch == '<') {
            readingTag = true;
            tagPos = 0;
            continue;
        }

        if (readingTag) {
            if (ch == '>') {
                tagBuf[tagPos] = '\0';
                readingTag = false;

                char tagName[24];
                size_t n = 0;
                while (tagBuf[n] && tagBuf[n] != ' ' && tagBuf[n] != '/' && n < sizeof(tagName) - 1) {
                    tagName[n] = tagBuf[n];
                    n++;
                }
                tagName[n] = '\0';

                if (equalsIgnoreCaseAscii(tagName, "item")) {
                    inItem = true;
                    inTitle = false;
                    inCdata = false;
                    titlePos = 0;
                }
                else if (tagBuf[0] == '/' && equalsIgnoreCaseAscii(tagBuf + 1, "item")) {
                    inItem = false;
                    inTitle = false;
                    inCdata = false;
                }
                else if (inItem && equalsIgnoreCaseAscii(tagName, "title")) {
                    inTitle = true;
                    inCdata = false;
                    titlePos = 0;
                }
            }
            else if (tagPos < sizeof(tagBuf) - 1) {
                tagBuf[tagPos++] = ch;
            }
        }
    }

    return found;
}

static bool fetchSingleRssSourceOnce(const NewsSource& src, NewsTitles& out) {
    if (WiFi.status() != WL_CONNECTED) return false;

    uint32_t t0 = millis();
    Serial.printf("[NEWS] %s: connecting... (free heap %u, largest block %u)\n", src.logName,
        (unsigned)ESP.getFreeHeap(), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    NetworkClientSecure client;
    client.setInsecure();
    client.setHandshakeTimeout(15);   // seconds; TLS on the ESP32 can take several seconds

    HTTPClient http;
    http.setConnectTimeout(10000);
    http.setTimeout(15000);           // ms to wait for response headers / data
    http.useHTTP10(true);             // server closes the socket when done: no keep-alive wait, no chunking
    http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
    http.setUserAgent("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36");

    const char* headerKeys[] = { "Content-Encoding", "Content-Type" };
    http.collectHeaders(headerKeys, 2);

    if (!http.begin(client, src.url)) {
        Serial.printf("[NEWS] %s: http.begin failed\n", src.logName);
        return false;
    }

    int httpCode = http.GET();
    Serial.printf("[NEWS] %s: GET -> %d (%s) after %u ms\n", src.logName, httpCode,
        httpCode < 0 ? http.errorToString(httpCode).c_str() : "HTTP", (unsigned)(millis() - t0));
    if (httpCode != HTTP_CODE_OK) {
        http.end();
        return false;
    }
    int contentLen = http.getSize();   // -1 if the server did not send Content-Length

    String encoding = http.header("Content-Encoding");
    WiFiClient* stream = http.getStreamPtr();

    const size_t rawCap = 65536;   // Muzli / Creative Bloq items are ~10 KB each
    uint8_t* rawBuf = (uint8_t*)allocNewsBuf(rawCap);
    if (!rawBuf) {
        Serial.printf("[NEWS] %s: alloc failed\n", src.logName);
        http.end();
        return false;
    }

    size_t rawLen = 0;
    uint32_t lastByteMs = millis();
    uint32_t startMs = millis();

    while (rawLen < rawCap - 1 && (millis() - startMs) < 10000UL) {
        if (contentLen > 0 && rawLen >= (size_t)contentLen) break;   // whole body received
        int avail = stream->available();
        if (avail > 0) {
            lastByteMs = millis();
            int toRead = min(avail, (int)(rawCap - 1 - rawLen));
            int n = stream->readBytes((char*)(rawBuf + rawLen), toRead);
            if (n > 0) {
                rawLen += (size_t)n;
            }
        }
        else {
            if (!http.connected() || (millis() - lastByteMs) > 5000UL) {
                break;
            }
            delay(2);
        }
    }
    rawBuf[rawLen] = '\0';
    http.end();

    bool isGzip = (encoding.indexOf("gzip") >= 0) ||
        (rawLen >= 2 && rawBuf[0] == 0x1F && rawBuf[1] == 0x8B);

    int found = 0;
    size_t infLen = 0;
    bool infErr = false;

    if (isGzip) {
        const size_t outCap = 49152;
        uint8_t* outBuf = (uint8_t*)allocNewsBuf(outCap);
        if (outBuf) {
            infLen = TinyInflate::gunzipBuffer(rawBuf, rawLen, outBuf, outCap, &infErr);
            if (infLen > 0) {
                found = parseTitlesFromBuffer((const char*)outBuf, infLen, out);
            }
            heap_caps_free(outBuf);
        }
    }
    else {
        found = parseTitlesFromBuffer((const char*)rawBuf, rawLen, out);
    }

    if (found > 0) {
        out.count = found;
        heap_caps_free(rawBuf);
        Serial.printf("[NEWS] %s: loaded %d headlines (%u bytes, %u ms total)\n", src.logName,
            found, (unsigned)rawLen, (unsigned)(millis() - t0));
        return true;
    }

    bool hasItemTag = (!isGzip && rawLen > 0 && strstr((const char*)rawBuf, "<item") != nullptr);
    bool hasTitleTag = (!isGzip && rawLen > 0 && strstr((const char*)rawBuf, "<title") != nullptr);
    Serial.printf("[NEWS] %s: 0 headlines (raw=%u, inf=%u, gzip=%d, infErr=%d, hasItem=%d, hasTitle=%d)\n",
        src.logName, (unsigned)rawLen, (unsigned)infLen,
        isGzip ? 1 : 0, infErr ? 1 : 0, hasItemTag ? 1 : 0, hasTitleTag ? 1 : 0);

    heap_caps_free(rawBuf);
    return false;
}

// =========================================================================
// Background fetching
//
// All network work runs in its own FreeRTOS task on core 0 (next to the WiFi
// stack), so the clock, weather panel and scrolling on core 1 never freeze.
// The task downloads each feed into a private staging copy and only then
// swaps the headlines into newsSources[] while holding s_newsMutex. The
// display side holds the same mutex while it reads the headlines.
// The fetch task never touches the display.
// =========================================================================
static SemaphoreHandle_t s_newsMutex = nullptr;   // guards the cache files (rename / read)
static TaskHandle_t s_newsTask = nullptr;
static NewsTitles s_newsStage;               // used only by the fetch task
static NewsTitles s_showTitles;              // used only by the display (core 1)
static bool s_ffatOk = false;

static const uint32_t NEWS_TASK_STACK = 12288;   // measured peak ~6.3 KB
static const UBaseType_t NEWS_TASK_PRIORITY = 1;
static const BaseType_t NEWS_TASK_CORE = 0;
static const uint32_t NEWS_CACHE_MAX_AGE_S = 24UL * 3600UL;   // older cache files are ignored

// ---- per-source cache files: "/news_<name>.txt" = "<count> <utc epoch>\n" + one title per line
static void cachePath(const NewsSource& s, char* out, size_t n, bool tmp) {
    snprintf(out, n, "/news_%s%s.txt", s.logName, tmp ? ".tmp" : "");
}

static bool cacheSave(const NewsSource& s, const NewsTitles& nt) {
    if (!s_ffatOk) return false;
    char tp[56], fp[56];
    cachePath(s, tp, sizeof(tp), true);
    cachePath(s, fp, sizeof(fp), false);
    File f = FFat.open(tp, FILE_WRITE);
    if (!f) return false;
    f.printf("%d %lu\n", nt.count, (unsigned long)(timeValid ? (uint32_t)now() : 0));
    for (int i = 0; i < nt.count; i++) { f.print(nt.t[i]); f.print('\n'); }
    f.close();
    xSemaphoreTake(s_newsMutex, portMAX_DELAY);
    FFat.remove(fp);
    bool ok = FFat.rename(tp, fp);
    xSemaphoreGive(s_newsMutex);
    return ok;
}

// Returns the number of headlines loaded (0 = missing, corrupt or too old)
static int cacheLoad(const NewsSource& s, NewsTitles& nt) {
    nt.count = 0;
    if (!s_ffatOk) return 0;
    char fp[56];
    cachePath(s, fp, sizeof(fp), false);
    xSemaphoreTake(s_newsMutex, portMAX_DELAY);
    File f = FFat.open(fp, FILE_READ);
    if (f) {
        char head[40];
        int n = f.readBytesUntil('\n', head, sizeof(head) - 1);
        head[n > 0 ? n : 0] = '\0';
        int cnt = 0;
        unsigned long epoch = 0;
        sscanf(head, "%d %lu", &cnt, &epoch);
        bool tooOld = (epoch > 0 && timeValid && (uint32_t)now() > epoch + NEWS_CACHE_MAX_AGE_S);
        if (cnt > 0 && cnt <= HEADLINES_PER_SOURCE && !tooOld) {
            for (int i = 0; i < cnt; i++) {
                int len = f.readBytesUntil('\n', nt.t[i], sizeof(nt.t[i]) - 1);
                if (len <= 0) break;
                nt.t[i][len] = '\0';
                nt.count++;
            }
        }
        f.close();
    }
    xSemaphoreGive(s_newsMutex);
    return nt.count;
}

// Downloads one source and stores its headlines in the cache file
static bool fetchSingleRssSource(int idx) {
    NewsSource& dst = newsSources[idx];
    s_newsStage.count = 0;

    bool ok = fetchSingleRssSourceOnce(dst, s_newsStage);
    if (!ok) {
        Serial.printf("[NEWS] %s: retrying once...\n", dst.logName);
        vTaskDelay(pdMS_TO_TICKS(500));
        ok = fetchSingleRssSourceOnce(dst, s_newsStage);
    }
    if (!ok) return false;   // keep the previous cache file for this source
    if (!cacheSave(dst, s_newsStage)) {
        Serial.printf("[NEWS] %s: cache write failed\n", dst.logName);
        return false;
    }
    dst.count = s_newsStage.count;
    dst.lastFetchMs = millis() | 1;
    return true;
}

static int nextEnabledSource(int startIdx) {
    for (int off = 0; off < NUM_SOURCES; off++) {
        int idx = (startIdx + off) % NUM_SOURCES;
        if (newsSrcEnabled(idx)) return idx;
    }
    return -1;
}

static bool sourceIsStale(int idx) {
    const NewsSource& s = newsSources[idx];
    return s.count == 0 || s.lastFetchMs == 0 || (millis() - s.lastFetchMs) > NEWS_FETCH_INTERVAL_MS;
}

static int activeSourceIdx = 0;   // next source to show (advanced by the display)

// Just-in-time fetching: only the source that comes next, plus a backup (the one
// after it) if the next one fails or has nothing cached at all.
static bool fetchUpcomingSources(void) {
    int first = nextEnabledSource(activeSourceIdx);
    if (first < 0) return true;
    int second = nextEnabledSource((first + 1) % NUM_SOURCES);
    if (second == first) second = -1;

    bool ok = true;
    if (sourceIsStale(first)) ok = fetchSingleRssSource(first);
    if (second >= 0 && (!ok || newsSources[second].count == 0) && sourceIsStale(second)) {
        ok = fetchSingleRssSource(second) || ok;
    }
    return ok || newsSources[first].count > 0;
}

static void newsFetchTask(void*) {
    // Mount the cache partition (formats it on first use), then load what is cached
    s_ffatOk = FFat.begin(true, "/ffat", 10);
    Serial.printf("[NEWS] FAT cache %s\n", s_ffatOk ? "mounted" : "NOT available (no news flashes)");
    if (s_ffatOk) {
        for (int i = 0; i < NUM_SOURCES; i++) {
            if (!newsSrcEnabled(i)) continue;
            newsSources[i].count = cacheLoad(newsSources[i], s_newsStage);
            if (newsSources[i].count > 0)
                Serial.printf("[NEWS] %s: %d cached headlines (warm start)\n", newsSources[i].logName, newsSources[i].count);
        }
    }

    bool loggedWaiting = false;
    for (;;) {
        if (WiFi.status() != WL_CONNECTED) {
            if (!loggedWaiting) {
                loggedWaiting = true;
                Serial.println("[NEWS] Waiting for WiFi connection...");
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        loggedWaiting = false;

        bool ok = s_ffatOk ? fetchUpcomingSources() : false;
        // Woken early (notification) when the display moves on to the next source
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ok ? 5UL * 60UL * 1000UL : NEWS_RETRY_INTERVAL_MS));
    }
}

static void startNewsFetchTaskOnce(void) {
    if (s_newsTask != nullptr) return;
    if (s_newsMutex == nullptr) s_newsMutex = xSemaphoreCreateMutex();
    BaseType_t rc = xTaskCreatePinnedToCore(newsFetchTask, "newsFetch", NEWS_TASK_STACK,
        nullptr, NEWS_TASK_PRIORITY, &s_newsTask, NEWS_TASK_CORE);
    if (rc != pdPASS) {
        s_newsTask = nullptr;
        Serial.println("[NEWS] ERROR: could not start fetch task");
    }
}

// Next source that is enabled and has cached headlines
static int findNextPopulatedSource(int startIdx) {
    for (int offset = 0; offset < NUM_SOURCES; offset++) {
        int idx = (startIdx + offset) % NUM_SOURCES;
        if (newsSrcEnabled(idx) && newsSources[idx].count > 0) {   // aligned int: safe to read without the lock
            return idx;
        }
    }
    return -1;
}

// Joins words [startWord, endWord) in logical (reading) order; bullet lines start with "- "
static void buildLogicalLine(const char* const words[], int startWord, int endWord,
    char* outLine, size_t outSize) {
    outLine[0] = '\0';
    for (int w = startWord; w < endWord; w++) {
        if (w > startWord) strlcat(outLine, " ", outSize);
        strlcat(outLine, words[w], outSize);
    }
    HebBidi::utf8TrimPartialTail(outLine);
}

// Appends one finished line to the scroll list, converted to visual order
static void emitScrollLine(const char* const words[], int startWord, int endWord, bool firstLine) {
    buildLogicalLine(words, startWord, endWord, s_newsLineBuf, sizeof(s_newsLineBuf));
    HebBidi::toVisual(s_newsLineBuf, s_scrollLines[s_scrollLineCount], sizeof(s_scrollLines[0]), s_newsRtl);
    s_scrollLineIsFirst[s_scrollLineCount] = firstLine;
    s_scrollLineCount++;
}

// Hebrew sources use the Hebrew font; English sources use a smooth (anti-aliased)
// DejaVu font, which is much easier to read than the 1-bit Hebrew font's Latin glyphs.
template <typename GFX>
static void newsSetFont(GFX& gfx, bool rtl) {
    if (rtl) gfx.setFont(&Hebrew_Condensed_Regular_24);
    else     gfx.setFont(&fonts::DejaVu18);
}

// Pre-wraps all downloaded headlines for `src` into display lines for smooth scrolling
static void buildScrollLinesForSource(const NewsTitles& src, int maxLineW) {
    s_scrollLineCount = 0;
    newsSetFont(tft, s_newsRtl);
    tft.setTextSize(1);

    int itemsToShow = min(HEADLINES_PER_SOURCE, src.count);
    for (int b = 0; b < itemsToShow && s_scrollLineCount < MAX_SCROLL_LINES; b++) {
        strlcpy(s_newsCopy, src.t[b], sizeof(s_newsCopy));

        // Split into words (pointers into s_newsCopy), keeping logical order
        int wordCount = 0;
        char* tok = strtok(s_newsCopy, " ");
        while (tok != nullptr && wordCount < MAX_HEADLINE_WORDS) {
            s_newsWordPtrs[wordCount++] = tok;
            tok = strtok(nullptr, " ");
        }

        // Greedy wrap in logical order. Text width does not depend on order,
        // so we measure the logical line and convert to visual order only
        // once the line is final.
        int lineStart = 0;
        bool firstLine = true;
        int i = 0;
        while (i < wordCount && s_scrollLineCount < MAX_SCROLL_LINES) {
            buildLogicalLine(s_newsWordPtrs, lineStart, i + 1, s_newsLineBuf, sizeof(s_newsLineBuf));
            bool tooWide = tft.textWidth(s_newsLineBuf) > maxLineW;
            if (tooWide && i > lineStart) {
                emitScrollLine(s_newsWordPtrs, lineStart, i, firstLine);
                lineStart = i;
                firstLine = false;
                continue;   // re-measure word i at the start of the new line
            }
            i++;
        }

        if (lineStart < wordCount && s_scrollLineCount < MAX_SCROLL_LINES) {
            emitScrollLine(s_newsWordPtrs, lineStart, wordCount, firstLine);
        }
    }

    tft.setFont(nullptr);
}

static int newsViewW(void) { return tft.width() - 2 * NEWS_VIEW_X; }
static int newsViewH(void) { return tft.height() - NEWS_VIEW_Y - 14; }

// Draws all visible lines into `gfx` with the viewport's top-left at (ox, oy)
template <typename GFX>
static void drawScrollLines(GFX& gfx, int ox, int oy, int viewW, int viewH) {
    newsSetFont(gfx, s_newsRtl);
    gfx.setTextSize(1);
    gfx.setTextDatum(s_newsRtl ? TR_DATUM : TL_DATUM);
    gfx.setTextColor(NEWS_TEXT_COLOR, TFT_BLACK);

    // Hebrew: text right-aligned, bullet on the right. English: mirrored.
    const int textX = s_newsRtl ? ox + viewW - NEWS_TEXT_RIGHT_INSET : ox + NEWS_TEXT_RIGHT_INSET;
    const int bulletX = s_newsRtl ? ox + viewW - NEWS_BULLET_R - 6 : ox + NEWS_BULLET_R + 6;
    for (int i = 0; i < s_scrollLineCount; i++) {
        int ly = (int)roundf((float)(i * SCROLL_LINE_H) - s_scrollOffsetPx);
        if (ly + SCROLL_LINE_H < 0 || ly > viewH) continue;
        gfx.drawString(s_scrollLines[i], textX, oy + ly);
        if (s_scrollLineIsFirst[i]) {
            gfx.fillSmoothCircle(bulletX, oy + ly + 12, NEWS_BULLET_R, s_newsBrandColor);
        }
    }
    gfx.setFont(nullptr);
}

static void renderScrollFrame(void) {
    const int viewW = newsViewW();
    const int viewH = newsViewH();
    if (!s_scrollSpriteReady) {
        if (s_scrollSprite.createSprite(viewW, viewH)) {
            s_scrollSpriteReady = true;
        }
    }

    if (s_scrollSpriteReady) {
        s_scrollSprite.fillSprite(TFT_BLACK);
        drawScrollLines(s_scrollSprite, 0, 0, viewW, viewH);
        s_scrollSprite.pushSprite(NEWS_VIEW_X, NEWS_VIEW_Y);
    }
    else {
        tft.fillRect(NEWS_VIEW_X, NEWS_VIEW_Y, viewW, viewH, TFT_BLACK);
        tft.setClipRect(NEWS_VIEW_X, NEWS_VIEW_Y, viewW, viewH);
        drawScrollLines(tft, NEWS_VIEW_X, NEWS_VIEW_Y, viewW, viewH);
        tft.clearClipRect();
    }
}

// Header card: dark band with the source logo and name, brand-colored rule below
static void drawNewsHeader(const NewsSource& src) {
    const int w = tft.width();
    const int bandW = w - 2 * NEWS_HEADER_X;

    tft.fillRoundRect(NEWS_HEADER_X, NEWS_HEADER_Y, bandW, NEWS_HEADER_H, 10, NEWS_HEADER_BG);

    // Hebrew sources: logo on the right, text to its left (right-aligned).
    // English sources: logo on the left, text to its right (left-aligned).
    const int bandLeft = NEWS_HEADER_X + 10;
    const int bandRight = NEWS_HEADER_X + bandW - 10;
    int textX = src.rtl ? bandRight : bandLeft;
    if (src.logo) {
        const int lw = src.logo->w;
        const int lh = src.logo->h;
        const int logoX = src.rtl ? bandRight - lw : bandLeft;
        const int logoY = NEWS_HEADER_Y + (NEWS_HEADER_H - lh) / 2;
        tft.pushImage(logoX, logoY, lw, lh, reinterpret_cast<const lgfx::rgb565_t*>(src.logo->data));
        textX = src.rtl ? logoX - 10 : logoX + lw + 10;
    }

    newsSetFont(tft, src.rtl);
    tft.setTextSize(1);
    tft.setTextDatum(src.rtl ? MR_DATUM : ML_DATUM);
    tft.setTextColor(TFT_WHITE, NEWS_HEADER_BG);
    HebBidi::toVisual(src.header, s_newsHeaderRtl, sizeof(s_newsHeaderRtl), src.rtl);
    tft.drawString(s_newsHeaderRtl, textX, NEWS_HEADER_Y + NEWS_HEADER_H / 2);
    tft.setFont(nullptr);

    tft.fillRect(NEWS_HEADER_X + 12, NEWS_ACCENT_Y, bandW - 24, 3, src.brandColor);
}

static void startNewsFlashScreen(void) {
    // Load the next source's headlines from its cache file (one source in RAM at a time)
    int srcIdx = -1;
    for (int tries = 0; tries < NUM_SOURCES; tries++) {
        int cand = findNextPopulatedSource(activeSourceIdx);
        if (cand < 0) break;
        if (cacheLoad(newsSources[cand], s_showTitles) > 0) { srcIdx = cand; break; }
        newsSources[cand].count = 0;                       // file missing or unreadable
        activeSourceIdx = (cand + 1) % NUM_SOURCES;
    }
    if (srcIdx < 0) {
        newsFlashActive = false;
        return;
    }
    activeSourceIdx = srcIdx;
    NewsSource& src = newsSources[activeSourceIdx];
    s_newsBrandColor = src.brandColor;
    s_newsRtl = src.rtl;

    tft.fillScreen(TFT_BLACK);
    tft.drawRoundRect(4, 4, tft.width() - 8, tft.height() - 8, 14, dim565(src.brandColor));
    drawNewsHeader(src);

    buildScrollLinesForSource(s_showTitles, newsViewW() - NEWS_TEXT_RIGHT_INSET - 6);

    // Start just below the bottom of the viewport so headlines scroll up smoothly
    s_scrollOffsetPx = -(float)newsViewH();
    s_lastScrollStepMs = millis();
    renderScrollFrame();
}

static void stepNewsFlashScroll(uint32_t now) {
    if ((uint32_t)(now - s_lastScrollStepMs) < SCROLL_STEP_MS) return;
    s_lastScrollStepMs = now;

    s_scrollOffsetPx += SCROLL_STEP_PX;
    float totalContentH = (float)(s_scrollLineCount * SCROLL_LINE_H);

    // Finish once the last line scrolls past the top of the viewport
    if (s_scrollOffsetPx >= totalContentH) {
        newsFlashEndMs = now;
        return;
    }

    renderScrollFrame();
}

static void advanceAfterFlash(void) {
    activeSourceIdx = (activeSourceIdx + 1) % NUM_SOURCES;
    if (s_newsTask) xTaskNotifyGive(s_newsTask);   // fetch the one that comes next, right away
}

static void updateNewsFlashNonBlocking(void) {
    uint32_t now = millis();

    // Downloads happen in the background task; this function only displays.
    startNewsFetchTaskOnce();

    if (!newsFlashActive) {
        if (newsGapMs() != NEWS_OFF && findNextPopulatedSource(activeSourceIdx) >= 0 &&
            (int32_t)(now - newsNextCycleMs) >= 0) {
            newsFlashActive = true;
            newsFlashEndMs = now + NEWS_FLASH_DURATION_MS;
            startNewsFlashScreen();
        }
    }
    else {
        stepNewsFlashScroll(now);
        if ((int32_t)(now - newsFlashEndMs) >= 0) {
            newsFlashActive = false;
            { uint32_t gap = newsGapMs(); newsNextCycleMs = now + (gap == NEWS_OFF ? 45000UL : gap); }
            advanceAfterFlash();
            advanceRightPanel();   // hourly -> (stocks) -> daily -> (stocks) ... see .ino

            tft.fillScreen(TFT_BLACK);
            renderWeatherPanel();
            renderFace(time_secs);
        }
    }
}
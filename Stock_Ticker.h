#pragma once
// =========================================================================
// Stock_Ticker.h - PTC + peers + major indexes, shown in the right-hand panel
// during US regular trading hours (rotation: hourly -> stocks -> daily -> stocks).
//
// Data: Yahoo Finance "spark" endpoint - one HTTPS request returns all symbols
// (price, previous close, day range, intraday 5-minute closes and today's
// trading session). No API key. It is an unofficial endpoint, so if Yahoo
// changes it the panel simply stays on weather.
//
// Market hours come from the session times Yahoo returns, so US daylight
// saving and market holidays are handled without a calendar on the device.
//
// Threading: same pattern as news/weather. A background task on core 0
// fetches into a private copy and swaps it in under s_stockMutex; all
// drawing happens on the main loop (core 1).
// =========================================================================

#include <Arduino.h>
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

// ---------- what to show ----------------------------------------------------
struct StockDef { const char* symbol; const char* label; };

// Main stock (top of the panel): the symbol from the setup page (g_stockSymbol
// in WiFi_Setup.h); PTC when empty or when Yahoo does not know the symbol.
static const char* STOCK_MAIN_DEFAULT = "PTC";

static const StockDef STOCK_LIST[] = {                         // scrolling list
    { "^IXIC", "Nasdaq" },   // labels stay <= ~50 px wide in NotoSansBold15
    { "^GSPC", "S&P500" },
    { "^DJI",  "Dow"    },
    { "MSFT",  "MSFT"   },
    { "NVDA",  "NVDA"   },
    { "ADSK",  "ADSK"   },
    { "DASTY", "DASTY"  },   // Dassault Systemes ADR
    { "SNPS",  "SNPS"   },
    { "CDNS",  "CDNS"   },
    { "SIEGY", "SIEGY"  },   // Siemens ADR
    { "SBGSY", "SBGSY"  },   // Schneider Electric ADR
};
static const int STOCK_LIST_COUNT = sizeof(STOCK_LIST) / sizeof(STOCK_LIST[0]);
static const int STOCK_TOTAL = STOCK_LIST_COUNT + 1;           // index 0 = main stock

// ---------- timing / layout -------------------------------------------------
static const uint32_t STOCK_FETCH_OPEN_MS   = 60UL * 1000UL;        // during the session
static const uint32_t STOCK_FETCH_CLOSED_MS = 15UL * 60UL * 1000UL; // otherwise
static const uint32_t STOCK_TASK_STACK = 10240;
static const int      STOCK_SPARK_MAX = 96;                         // 78 x 5-min bars per session

static const int      STOCK_ROW_H = 24;
static const uint32_t STOCK_SCROLL_STEP_MS = 50;

#define STOCK_UP_FG    0x4ECC    // #4CD964 green
#define STOCK_DOWN_FG  0xFACB    // #FF5A5A red

// ---------- shared state ----------------------------------------------------
struct StockQuote {
    float price, prevClose, dayHigh, dayLow;
    uint32_t marketTime;    // UTC of last trade
    bool valid;
};

struct StockState {
    StockQuote q[STOCK_TOTAL];
    float spark[STOCK_SPARK_MAX];   // intraday closes of the main stock
    char mainSymbol[12];             // main stock actually shown
    char exchange[12];               // its exchange, e.g. NASDAQ / NYSE
    int sparkCount;
    uint32_t sessionStart, sessionEnd;   // today's regular session (UTC)
};

static StockState s_stocks;       // shared, guarded by s_stockMutex
static StockState s_stockStage;   // fetch task only
static StockState s_stockView;    // main loop only (snapshot for drawing)
static SemaphoreHandle_t s_stockMutex = nullptr;
static TaskHandle_t s_stockTask = nullptr;
static volatile bool stocksDataUpdated = false;

static bool s_stocksShown = false;              // right panel currently shows stocks
static TFT_eSprite s_stockListSprite(&tft);
static bool s_stockListReady = false;
static float s_stockScrollPx = 0.0f;
static uint32_t s_stockLastStepMs = 0;

static void stockLock(void) {
    if (s_stockMutex == nullptr) s_stockMutex = xSemaphoreCreateMutex();
    xSemaphoreTake(s_stockMutex, portMAX_DELAY);
}
static void stockUnlock(void) { xSemaphoreGive(s_stockMutex); }

static char s_fetchMain[12] = "PTC";     // fetch task only
static bool s_mainUnknown = false;        // configured symbol not found -> PTC

static const char* stockSymbolAt(int i) { return i == 0 ? s_fetchMain : STOCK_LIST[i - 1].symbol; }

// "NasdaqGS" -> "NASDAQ", "NYSE" -> "NYSE", ...
static void shortExchangeName(const char* full, char* out, size_t n) {
    if (strncasecmp(full, "Nasdaq", 6) == 0) { strlcpy(out, "NASDAQ", n); return; }
    if (strncasecmp(full, "NYSE", 4) == 0)   { strlcpy(out, "NYSE", n); return; }
    strlcpy(out, full, n);
    for (char* p = out; *p; p++) *p = (char)toupper((unsigned char)*p);
}

// Stocks are shown from 15 min before the opening bell until 45 min after
// the close (before the open the card shows the last session's numbers).
static const uint32_t STOCK_SHOW_BEFORE_OPEN_S = 15UL * 60UL;
static const uint32_t STOCK_SHOW_AFTER_CLOSE_S = 45UL * 60UL;

static inline uint32_t stockWindowStart(const StockState& s) { return s.sessionStart - STOCK_SHOW_BEFORE_OPEN_S; }
static inline uint32_t stockWindowEnd(const StockState& s)   { return s.sessionEnd + STOCK_SHOW_AFTER_CLOSE_S; }

// True while inside the display window. Holiday guard: Yahoo still reports a
// session window on market holidays, so if there has been no trade 30 min
// after the scheduled open, the market is treated as closed today.
static bool stockMarketOpenAt(const StockState& s, uint32_t nowUtc) {
    if (nowUtc < 1600000000UL || s.sessionStart == 0) return false;
    const StockQuote& m = s.q[0];
    if (!m.valid) return false;
    if (nowUtc < stockWindowStart(s) || nowUtc >= stockWindowEnd(s)) return false;
    if (nowUtc >= s.sessionStart + 30UL * 60UL && m.marketTime < s.sessionStart) return false;
    return true;
}

static bool stocksMarketOpenNow(void) {
    uint32_t now = s_wxNowUtc;   // UTC from the main loop (Weather_Fetch.h)
    stockLock();
    bool open = stockMarketOpenAt(s_stocks, now);
    stockUnlock();
    return open;
}

// ---------- fetch -------------------------------------------------------------
static bool fetchStocksOnce(StockState& out) {
    if (WiFi.status() != WL_CONNECTED) return false;
    memset(&out, 0, sizeof(out));
    strlcpy(s_fetchMain, (g_stockSymbol[0] && !s_mainUnknown) ? g_stockSymbol : STOCK_MAIN_DEFAULT,
            sizeof(s_fetchMain));
    strlcpy(out.mainSymbol, s_fetchMain, sizeof(out.mainSymbol));

    String url = "https://query1.finance.yahoo.com/v7/finance/spark?symbols=";
    for (int i = 0; i < STOCK_TOTAL; i++) {
        if (i > 0 && strcasecmp(stockSymbolAt(i), s_fetchMain) == 0) continue;   // main stock is already in
        if (i) url += ',';
        for (const char* p = stockSymbolAt(i); *p; p++) {
            if (*p == '^') url += "%5E"; else url += *p;
        }
    }
    url += "&range=1d&interval=5m";

    NetworkClientSecure client;
    client.setInsecure();
    client.setHandshakeTimeout(15);
    HTTPClient http;
    http.setConnectTimeout(10000);
    http.setTimeout(15000);
    http.setUserAgent("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36");
    if (!http.begin(client, url)) {
        Serial.println("[STOCK] http.begin failed");
        return false;
    }
    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[STOCK] GET -> %d (%s)\n", code,
            code < 0 ? http.errorToString(code).c_str() : "HTTP");
        http.end();
        return false;
    }

    JsonDocument filter;
    JsonObject fr = filter["spark"]["result"].add<JsonObject>();
    fr["symbol"] = true;
    JsonObject fresp = fr["response"].add<JsonObject>();
    JsonObject fm = fresp["meta"].to<JsonObject>();
    fm["regularMarketPrice"] = true;
    fm["fullExchangeName"] = true;
    fm["chartPreviousClose"] = true;
    fm["regularMarketDayHigh"] = true;
    fm["regularMarketDayLow"] = true;
    fm["regularMarketTime"] = true;
    fm["currentTradingPeriod"]["regular"]["start"] = true;
    fm["currentTradingPeriod"]["regular"]["end"] = true;
    fresp["indicators"]["quote"].add<JsonObject>()["close"] = true;

    // Download the whole reply (~31 KB) before parsing. Parsing straight from
    // the TLS stream failed with IncompleteInput when the socket paused longer
    // than the stream timeout. getString() also handles chunked replies.
    // Large allocations go to PSRAM automatically.
    String body = http.getString();
    int expected = http.getSize();
    http.end();
    if (body.length() == 0 || (expected > 0 && (int)body.length() < expected)) {
        Serial.printf("[STOCK] short read: %u of %d bytes\n", (unsigned)body.length(), expected);
        return false;
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
    if (err) {
        Serial.printf("[STOCK] JSON parse failed: %s (%u bytes)\n", err.c_str(), (unsigned)body.length());
        return false;
    }
    body = String();   // free the buffer before building the snapshot

    int found = 0;
    for (JsonVariantConst r : doc["spark"]["result"].as<JsonArrayConst>()) {
        const char* sym = r["symbol"] | "";
        int idx = -1;
        for (int i = 0; i < STOCK_TOTAL; i++) {
            if (strcmp(sym, stockSymbolAt(i)) == 0) { idx = i; break; }
        }
        if (idx < 0) continue;

        JsonVariantConst resp = r["response"][0];
        JsonVariantConst meta = resp["meta"];
        StockQuote& q = out.q[idx];
        q.price = meta["regularMarketPrice"] | 0.0f;
        q.prevClose = meta["chartPreviousClose"] | 0.0f;
        q.dayHigh = meta["regularMarketDayHigh"] | q.price;
        q.dayLow = meta["regularMarketDayLow"] | q.price;
        q.marketTime = meta["regularMarketTime"] | 0UL;
        q.valid = q.price > 0.0f && q.prevClose > 0.0f;
        if (q.valid) found++;

        if (idx == 0) {
            shortExchangeName(meta["fullExchangeName"] | "", out.exchange, sizeof(out.exchange));
            out.sessionStart = meta["currentTradingPeriod"]["regular"]["start"] | 0UL;
            out.sessionEnd = meta["currentTradingPeriod"]["regular"]["end"] | 0UL;
            for (JsonVariantConst v : resp["indicators"]["quote"][0]["close"].as<JsonArrayConst>()) {
                if (v.isNull() || out.sparkCount >= STOCK_SPARK_MAX) continue;
                out.spark[out.sparkCount++] = v.as<float>();
            }
        }
    }
    // Configured symbol unknown to Yahoo (no valid quote while the others are fine):
    // fall back to PTC from now on (until the setting is changed and the clock restarts)
    if (!out.q[0].valid && found > 0 && strcmp(s_fetchMain, STOCK_MAIN_DEFAULT) != 0) {
        Serial.printf("[STOCK] Symbol '%s' not found - using %s\n", s_fetchMain, STOCK_MAIN_DEFAULT);
        s_mainUnknown = true;
    }
    return out.q[0].valid && found > 0;
}

static void stockFetchTask(void*) {
    for (;;) {
        if (WiFi.status() != WL_CONNECTED) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        uint32_t t0 = millis();
        bool ok = fetchStocksOnce(s_stockStage);
        if (!ok && s_mainUnknown && strcmp(s_fetchMain, STOCK_MAIN_DEFAULT) != 0) {
            ok = fetchStocksOnce(s_stockStage);   // retry right away with PTC
        }
        if (ok) {
            stockLock();
            s_stocks = s_stockStage;
            stockUnlock();
            stocksDataUpdated = true;
            const StockQuote& m = s_stockStage.q[0];
            Serial.printf("[STOCK] %s %.2f (%+.2f%%), %d spark pts, display window %s | %u ms, stack left %u\n",
                s_stockStage.mainSymbol, m.price, (m.price - m.prevClose) / m.prevClose * 100.0f,
                s_stockStage.sparkCount,
                stockMarketOpenAt(s_stockStage, s_wxNowUtc) ? "ON" : "off",
                (unsigned)(millis() - t0), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
        }

        // Next fetch: every minute inside the display window, otherwise every
        // 15 min (or as soon as the next window starts, whichever comes first).
        uint32_t now = s_wxNowUtc;
        uint32_t waitMs;
        if (!ok || now < 1600000000UL || s_stockStage.sessionStart == 0) {
            waitMs = 60UL * 1000UL;
        } else if (now >= stockWindowStart(s_stockStage) && now < stockWindowEnd(s_stockStage)) {
            waitMs = STOCK_FETCH_OPEN_MS;
        } else {
            waitMs = STOCK_FETCH_CLOSED_MS;
            if (stockWindowStart(s_stockStage) > now) {
                uint32_t untilWindowMs = (stockWindowStart(s_stockStage) - now + 5UL) * 1000UL;
                if (untilWindowMs < waitMs) waitMs = untilWindowMs;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(waitMs));
    }
}

// ---------- drawing -----------------------------------------------------------
static void stocksPanelGeom(int& x, int& y, int& w, int& h) {
    x = CLOCK_X_OFF + FACE_W + 10;   // same card as the weather panel
    y = 16;
    w = tft.width() - x - 12;
    h = tft.height() - 32;
}

// 196.52 / 24479 (no thousands separator: keeps index rows narrow)
static void formatStockPrice(float p, char* buf, size_t n) {
    if (p >= 1000.0f) snprintf(buf, n, "%ld", lroundf(p));
    else              snprintf(buf, n, "%.2f", p);
}

static void formatStockPct(float pct, char* buf, size_t n) {
    if (fabsf(pct) >= 10.0f) snprintf(buf, n, "%+.1f%%", pct);
    else                     snprintf(buf, n, "%+.2f%%", pct);
}

static void drawChangeTriangle(int x, int cy, bool up, uint16_t col) {
    if (up) tft.fillTriangle(x, cy + 4, x + 8, cy + 4, x + 4, cy - 4, col);
    else    tft.fillTriangle(x, cy - 4, x + 8, cy - 4, x + 4, cy + 4, col);
}

// Intraday line of the main stock with a dotted previous-close baseline
static void drawSparkline(const StockState& s, int x, int y, int w, int h, uint16_t col) {
    if (s.sparkCount < 2) return;
    float lo = s.q[0].prevClose, hi = s.q[0].prevClose;
    for (int i = 0; i < s.sparkCount; i++) {
        if (s.spark[i] < lo) lo = s.spark[i];
        if (s.spark[i] > hi) hi = s.spark[i];
    }
    if (hi - lo < 0.01f) { hi += 0.5f; lo -= 0.5f; }
    auto yOf = [&](float v) { return y + h - 1 - (int)roundf((v - lo) / (hi - lo) * (h - 1)); };

    int by = yOf(s.q[0].prevClose);
    for (int px = x; px < x + w; px += 4) tft.drawFastHLine(px, by, 2, 0x4208);   // dim grey dots

    // A full session has 78 five-minute bars: draw progress across the width
    const int fullBars = 78;
    int prevX = x, prevY = yOf(s.spark[0]);
    for (int i = 1; i < s.sparkCount; i++) {
        int px = x + (int)((long)i * (w - 1) / (fullBars - 1));
        if (px > x + w - 1) px = x + w - 1;
        int py = yOf(s.spark[i]);
        tft.drawLine(prevX, prevY, px, py, col);
        prevX = px;
        prevY = py;
    }
    tft.fillCircle(prevX, prevY, 2, col);
}

static void drawStocksTop(void) {
    int x, y, w, h;
    stocksPanelGeom(x, y, w, h);
    const StockState& s = s_stockView;
    const StockQuote& q = s.q[0];
    const float chg = q.price - q.prevClose;
    const float pct = q.prevClose > 0 ? chg / q.prevClose * 100.0f : 0.0f;
    const uint16_t col = chg >= 0 ? STOCK_UP_FG : STOCK_DOWN_FG;

    tft.fillRect(x + 6, y + 6, w - 12, 144, PANEL_BG);

    // Symbol + exchange
    tft.loadFont(NotoSansBold15);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(CLOCK_FG, PANEL_BG);
    tft.drawString(s.mainSymbol, x + 14, y + 20);
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(CLOCK_DIM, PANEL_BG);
    tft.drawString(s.exchange, x + w - 14, y + 20);
    tft.unloadFont();

    // Price (large)
    char buf[24];
    formatStockPrice(q.price, buf, sizeof(buf));
    tft.setTextSize(3);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(CLOCK_FG, PANEL_BG);
    tft.drawString(buf, x + 14, y + 50);
    tft.setTextSize(1);

    // Change: triangle, $ and %
    drawChangeTriangle(x + 14, y + 78, chg >= 0, col);
    tft.loadFont(NotoSansBold15);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(col, PANEL_BG);
    snprintf(buf, sizeof(buf), "%+.2f", chg);
    tft.drawString(buf, x + 28, y + 78);
    char pbuf[12];
    formatStockPct(pct, pbuf, sizeof(pbuf));
    tft.setTextDatum(MR_DATUM);
    tft.drawString(pbuf, x + w - 14, y + 78);
    tft.unloadFont();

    // Intraday sparkline
    drawSparkline(s, x + 14, y + 92, w - 28, 34, col);

    // Day range
    char lo[12], hi[12];
    formatStockPrice(q.dayLow, lo, sizeof(lo));
    formatStockPrice(q.dayHigh, hi, sizeof(hi));
    tft.setTextSize(1);
    tft.setTextColor(CLOCK_DIM, PANEL_BG);
    tft.setTextDatum(ML_DATUM);
    snprintf(buf, sizeof(buf), "L %s", lo);
    tft.drawString(buf, x + 14, y + 136);
    tft.setTextDatum(MR_DATUM);
    snprintf(buf, sizeof(buf), "H %s", hi);
    tft.drawString(buf, x + w - 14, y + 136);
    tft.setTextDatum(ML_DATUM);
}

static void listGeom(int& lx, int& ly, int& lw, int& lh) {
    int x, y, w, h;
    stocksPanelGeom(x, y, w, h);
    lx = x + 10;
    ly = y + 156;
    lw = w - 20;
    lh = h - 156 - 10;
}

// Scrolling list of peers / indexes (wraps around continuously)
static void drawStocksList(void) {
    int lx, ly, lw, lh;
    listGeom(lx, ly, lw, lh);
    if (!s_stockListReady) {
        s_stockListSprite.setPsram(true);
        if (!s_stockListSprite.createSprite(lw, lh)) return;
        s_stockListSprite.loadFont(NotoSansBold15);
        s_stockListReady = true;
    }

    TFT_eSprite& sp = s_stockListSprite;
    sp.fillSprite(PANEL_BG);
    // rows to scroll: every list entry except the main stock (shown at the top)
    int rowsIdx[STOCK_LIST_COUNT];
    int rowCount = 0;
    for (int i = 0; i < STOCK_LIST_COUNT; i++) {
        if (strcasecmp(STOCK_LIST[i].symbol, s_stockView.mainSymbol) != 0) rowsIdx[rowCount++] = i;
    }
    if (rowCount == 0) { sp.pushSprite(lx, ly); return; }
    const int total = rowCount * STOCK_ROW_H;
    const int off = ((int)s_stockScrollPx) % total;
    const int priceRight = lw - 60;

    for (int pass = 0; pass < 2; pass++) {
        for (int r = 0; r < rowCount; r++) {
            const int i = rowsIdx[r];
            int ry = r * STOCK_ROW_H + pass * total - off;
            if (ry + STOCK_ROW_H < 0 || ry > lh) continue;
            const StockQuote& q = s_stockView.q[i + 1];
            int cy = ry + STOCK_ROW_H / 2;

            sp.setTextDatum(ML_DATUM);
            sp.setTextColor(CLOCK_FG, PANEL_BG);
            sp.drawString(STOCK_LIST[i].label, 2, cy);
            if (!q.valid) continue;

            char buf[16];
            formatStockPrice(q.price, buf, sizeof(buf));
            sp.setTextDatum(MR_DATUM);
            sp.setTextColor(CLOCK_DIM, PANEL_BG);
            sp.drawString(buf, priceRight, cy);

            float pct = (q.price - q.prevClose) / q.prevClose * 100.0f;
            formatStockPct(pct, buf, sizeof(buf));
            sp.setTextColor(pct >= 0 ? STOCK_UP_FG : STOCK_DOWN_FG, PANEL_BG);
            sp.drawString(buf, lw - 2, cy);

            sp.drawFastHLine(0, ry + STOCK_ROW_H - 1, lw, PANEL_BORDER);
        }
    }
    sp.pushSprite(lx, ly);
}

static void takeStockSnapshot(void) {
    stockLock();
    s_stockView = s_stocks;
    stockUnlock();
}

// Full stocks card (called from renderWeatherPanel when it is the stocks turn)
static void renderStocksPanel(void) {
    int x, y, w, h;
    stocksPanelGeom(x, y, w, h);
    takeStockSnapshot();

    tft.fillRoundRect(x, y, w, h, 12, PANEL_BG);
    tft.drawRoundRect(x, y, w, h, 12, PANEL_BORDER);
    tft.drawFastHLine(x + 12, y + 150, w - 24, PANEL_BORDER);

    drawStocksTop();
    s_stockScrollPx = 0.0f;
    s_stockLastStepMs = millis();
    drawStocksList();
    s_stocksShown = true;
}

// ---------- main-loop hook -----------------------------------------------------
// Starts the fetch task once; while the stocks card is visible it refreshes
// the numbers and scrolls the list. Falls back to weather when the market closes.
static void updateStocksNonBlocking(void) {
    if (s_stockTask == nullptr) {
        stockLock(); stockUnlock();   // create the mutex before the task runs
        if (xTaskCreatePinnedToCore(stockFetchTask, "stockFetch", STOCK_TASK_STACK, nullptr,
                1, &s_stockTask, 0) != pdPASS) {
            s_stockTask = nullptr;
            Serial.println("[STOCK] ERROR: could not start stock task");
        }
    }

    if (!s_stocksShown || newsFlashActive) return;

    if (!stocksMarketOpenNow()) {           // session ended while on screen
        s_stocksShown = false;
        renderWeatherPanel();
        return;
    }

    if (stocksDataUpdated) {
        stocksDataUpdated = false;
        takeStockSnapshot();
        drawStocksTop();
    }

    uint32_t now = millis();
    if ((uint32_t)(now - s_stockLastStepMs) >= STOCK_SCROLL_STEP_MS) {
        s_stockLastStepMs = now;
        s_stockScrollPx += 1.0f;
        drawStocksList();
    }
}

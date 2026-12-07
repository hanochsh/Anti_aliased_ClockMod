// Sketch to draw a Garmin-inspired analogue clock + right-side weather panel
// on a 3.5" ST7796 (480x320 in landscape) via LGFX_TFT_eSPI, with periodic
// Haaretz RSS news flash overlays.

// WiFi credentials are no longer in the code: they are entered once through a
// setup page on your phone and kept in flash. See WiFi_Setup.h.

#include <Arduino.h>
#include <TimeLib.h>
#include "LGFX_Setup.h"
#include <SPI.h>

#include "NotoSansBold15.h"
#include "BarlowCondensed_Thin_24.h"
#include "Hebrew_Condensed_Regular_24.h"

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite face = TFT_eSprite(&tft);

#define CLOCK_FG     0xE73C       // Crisp off-white / light grey
#define CLOCK_DIM    0x7BEF       // Muted grey for outer minute labels/dots
#define CLOCK_BG     TFT_BLACK
#define SECCOND_FG   TFT_ORANGE
#define ACCENT_FG    0xFD20       // Warm amber/orange accent
#define RAIN_FG      0x6E1F       // Light sky blue for rain/drizzle & precipitation % (readable on the dark panel)
#define PANEL_DIM_FG 0xB596       // Secondary text on the weather panel (brighter than CLOCK_DIM)
#define CLOUD_FG     0xBDF7       // Soft light grey for clouds
#define PANEL_BG     0x1082       // Dark slate card background
#define PANEL_BORDER 0x2945       // Subtle card border

// Dial sized and offset to the left so the right side can host weather
#define CLOCK_R       132.0f      // 265x265 sprite
#define CLOCK_X_OFF   14          // Left margin offset in pixels
#define H_HAND_LENGTH (CLOCK_R * 0.48f)
#define M_HAND_LENGTH (CLOCK_R * 0.72f)
#define S_HAND_LENGTH (CLOCK_R * 0.84f)

#define FACE_W ((int)(CLOCK_R * 2) + 1)
#define FACE_H ((int)(CLOCK_R * 2) + 1)

#define SECOND_ANGLE (360.0f / 60.0f)
#define MINUTE_ANGLE (SECOND_ANGLE / 60.0f)
#define HOUR_ANGLE   (MINUTE_ANGLE / 12.0f)

#define DEG2RAD 0.0174532925f

// Time h:m:s
uint8_t h = 0, m = 0, s = 0;
float time_secs = h * 3600 + m * 60 + s;

// Weather state (updated non-blockingly by Weather_Fetch.h)
struct ForecastSlot {
  char label[8];    // "16:00" (hourly) or "Tue" (daily)
  int tempC;        // hourly: temperature, daily: high
  int popPct;       // chance of rain
  int condCode;     // OpenWeatherMap condition id
  bool isNight;
  int lowC;         // daily: low (unused for hourly)
};

static const int FORECAST_ROWS = 4;

int weatherTempC     = 21;
int weatherHighC     = 23;
int weatherLowC      = 15;
int weatherPopPct    = 0;
int weatherCondCode  = 800;
bool weatherIsNight  = false;
char weatherCondition[24] = "Clear Sky";
char weatherTown[24] = "Locating...";   // set from the forecast reply
bool weatherFromIms = false;             // Israel: data from the Israel Meteorological Service
volatile uint32_t g_sunriseUtc = 0, g_sunsetUtc = 0;   // weather city, UTC (daylight ring)
bool g_nightMode = false;                 // 00:00-07:00: dim backlight + amber face
ForecastSlot forecastSlots[FORECAST_ROWS] = {   // hourly: +2h, +4h, +6h, +8h
  {"16:00", 22, 10, 800, false, 22},
  {"18:00", 20, 20, 802, false, 20},
  {"20:00", 18, 15, 801, true,  18},
  {"22:00", 17, 10, 800, true,  17}
};
ForecastSlot dailySlots[FORECAST_ROWS] = {      // daily: next 4 days
  {"Mon", 23, 10, 800, false, 15},
  {"Tue", 22, 40, 500, false, 16},
  {"Wed", 21, 20, 802, false, 15},
  {"Thu", 24,  0, 800, false, 16}
};
int dailySlotCount = FORECAST_ROWS;
bool forecastShowDaily = false;   // derived from rightPanelStep

// Right-hand panel rotation, advanced after every news flash:
//   US market open:   hourly -> stocks -> daily -> stocks -> ...
//   otherwise:        hourly -> daily -> ...
enum RightPanelStep : uint8_t { RP_HOURLY = 0, RP_STOCKS_A, RP_DAILY, RP_STOCKS_B };
uint8_t rightPanelStep = RP_HOURLY;
static void advanceRightPanel(void);

uint32_t targetTime = 0;
bool initialDateRedrawn = false;

void getCoord(float cx, float cy, float *xp, float *yp, float r, float angleDeg);
static void renderFace(float t);
static void renderWeatherPanel(void);
static void drawCelsius(int x, int y, int tempC, uint8_t textSize,
                        uint8_t datum, uint16_t color, uint16_t bg);
static void drawWeatherIcon(int cx, int cy, int size, int code, bool isNight);
static void drawOutlinedHand(float cx, float cy, float angleDeg, float length,
                             float backLength, float outerWidth, float innerWidth);

// Load after globals and forward declarations so headers can call back safely
#include "WiFi_Setup.h"
#include "NTP_Time.h"
#include "Weather_Fetch.h"
#include "News_Flash.h"
#include "Stock_Ticker.h"

// Backlight: half brightness at night (local time of the clock's city)
static const uint8_t BACKLIGHT_DAY   = 127;   // LovyanGFX default = what the screen always used
static const uint8_t BACKLIGHT_NIGHT = 30;    // half 64
static const int     NIGHT_FROM_HOUR = 0;     // 00:00 ...
static const int     NIGHT_TO_HOUR   = 7;     // ... 07:00

static void updateBacklight(void) {
  static int applied = -1;
  static uint32_t lastCheckMs = 0;
  if (applied >= 0 && millis() - lastCheckMs < 20000UL) return;   // check every 20 s
  lastCheckMs = millis();
  if (!timeValid) return;
  int hr = hour(getLocalTime());
  bool night = (hr >= NIGHT_FROM_HOUR && hr < NIGHT_TO_HOUR);
  int level = night ? BACKLIGHT_NIGHT : BACKLIGHT_DAY;
  g_nightMode = night;                 // amber clock-face theme (see faceFg())
  if (level != applied) {
    tft.setBrightness(level);
    applied = level;
    Serial.printf("[LIGHT] Backlight %s (%d)\n", night ? "dimmed for the night" : "normal", level);
  }
}

// With the news flashes switched off at night, nothing advances the right panel
// any more: alternate hourly / daily weather on a timer instead.
static void rotateRightPanelWhileNewsOff(void) {
  static uint32_t lastMs = 0;
  if (newsFlashActive || newsGapMs() != NEWS_OFF) { lastMs = millis(); return; }
  if (millis() - lastMs < 45000UL) return;
  lastMs = millis();
  advanceRightPanel();
  renderWeatherPanel();
}

static void advanceRightPanel(void) {
  if (stocksMarketOpenNow()) {
    rightPanelStep = (rightPanelStep + 1) % 4;
  } else {
    // skip the stock steps: after hourly (or the stocks that followed it) show daily
    rightPanelStep = (rightPanelStep == RP_HOURLY || rightPanelStep == RP_STOCKS_A) ? RP_DAILY : RP_HOURLY;
  }
  forecastShowDaily = (rightPanelStep == RP_DAILY ||
                       rightPanelStep == RP_STOCKS_B);   // weather fallback for a stocks step
}

static bool rightPanelWantsStocks(void) {
  return (rightPanelStep == RP_STOCKS_A || rightPanelStep == RP_STOCKS_B) && stocksMarketOpenNow();
}

// =========================================================================
// Setup
// =========================================================================
void setup() {
  Serial.begin(115200);
  Serial.println("Booting...");

  tft.init();
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);

  setupWiFi();   // saved network, or the phone setup page on first use

  face.createSprite(FACE_W, FACE_H);

  renderWeatherPanel();
  renderFace(time_secs);
  targetTime = millis() + 100;
}

// =========================================================================
// Loop
// =========================================================================
void loop() {
  if (targetTime < millis()) {
    targetTime = millis() + 100;
    time_secs += 0.100f;
    if (time_secs >= 86400.0f) time_secs = 0.0f;

    if (!newsFlashActive) {
      renderFace(time_secs);
    }
    syncTime();

    if (!initialDateRedrawn && timeValid) {
      initialDateRedrawn = true;
    }
  }

  updateWeatherNonBlocking();
  updateNewsFlashNonBlocking();
  updateStocksNonBlocking();
  checkWiFiSetupButton();   // hold BOOT 5 s -> WiFi setup page
  updateBacklight();        // half brightness 00:00-07:00
  rotateRightPanelWhileNewsOff();
}

// ---- clock-face colours: normal, and a dim amber theme between 00:00 and 07:00
static inline uint16_t faceFg(void)     { return g_nightMode ? 0xFB80 : CLOCK_FG; }     // #FF7000
static inline uint16_t faceDim(void)    { return g_nightMode ? 0x81C0 : CLOCK_DIM; }    // #803800
static inline uint16_t faceAccent(void) { return g_nightMode ? 0xC980 : ACCENT_FG; }
static inline uint16_t faceSecond(void) { return g_nightMode ? 0xE000 : SECCOND_FG; }   // red at night
static inline uint16_t faceBorder(void) { return g_nightMode ? 0x4100 : PANEL_BORDER; }

// Daylight ring on the dial edge: for every point of the 12-hour dial, the next
// time the hour hand reaches it (within the coming 12 h) is day (gold) or night
// (dark blue), from the weather city's sunrise / sunset.
#define RING_DAY_FG    0xC4A0   // dark gold
#define RING_NIGHT_FG  0x1928   // dark blue
static bool isDaylightUtc(uint32_t t) {
  uint32_t sr = g_sunriseUtc, ss = g_sunsetUtc;
  if (!sr || !ss) return true;
  for (int k = -2; k <= 2; k++) {                  // approximate other days by +-24 h
    int64_t a = (int64_t)sr + k * 86400LL, b = (int64_t)ss + k * 86400LL;
    if ((int64_t)t >= a && (int64_t)t < b) return true;
  }
  return false;
}

static void drawDaylightRing(int cx, int cy) {
  const int r1 = (int)CLOCK_R, r0 = (int)CLOCK_R - 2;
  if (!g_ringEnabled || !timeValid || !g_sunriseUtc || !g_sunsetUtc) {   // ring is optional (setup page)
    face.drawCircle(cx, cy, (int)CLOCK_R - 2, faceBorder());
    return;
  }
  const uint32_t utcNow = (uint32_t)now();
  const time_t local = getLocalTime();
  const int32_t dialNow = (hour(local) % 12) * 3600 + minute(local) * 60 + second(local);
  const int STEP = 5;                               // degrees per segment (10 minutes)
  int runStart = 0;
  bool runDay = true;
  for (int a = 0; a <= 360; a += STEP) {
    bool day = runDay;
    if (a < 360) {
      int32_t dialSec = (a + STEP / 2) * 120;       // 360 deg = 43200 s
      int32_t dt = ((dialSec - dialNow) % 43200 + 43200) % 43200;
      day = isDaylightUtc(utcNow + dt);
    }
    if (a == 0) { runDay = day; continue; }
    if (day != runDay || a == 360) {                // close the run [runStart, a)
      uint16_t col = runDay ? RING_DAY_FG : RING_NIGHT_FG;
      if (g_nightMode) col = runDay ? 0x6200 : 0x0884;
      face.fillArc(cx, cy, r0, r1, runStart - 90, a - 90, col);   // 0 deg = 3 o'clock in LGFX
      runStart = a;
      runDay = day;
    }
  }
}

// =========================================================================
// Draw the watch face in the sprite (offset to the left)
// =========================================================================
static void renderFace(float t) {
  float h_angle = t * HOUR_ANGLE;
  float m_angle = t * MINUTE_ANGLE;
  float s_angle = t * SECOND_ANGLE;

  const int cx = (int)CLOCK_R;
  const int cy = (int)CLOCK_R;
  const uint16_t fg = faceFg(), dim = faceDim();

  face.fillSprite(CLOCK_BG);
  face.fillSmoothCircle(cx, cy, (int)CLOCK_R, CLOCK_BG);
  drawDaylightRing(cx, cy);

  float xp = 0.0f, yp = 0.0f;
  const float dotRadius  = CLOCK_R - 16.0f;
  const float minNumR    = CLOCK_R - 7.5f;
  const float hourNumR   = CLOCK_R - 31.0f;

  face.loadFont(NotoSansBold15);

  face.setTextDatum(MC_DATUM);
  face.setTextSize(1);
  for (int i = 0; i < 60; i++) {
    float a = i * 6.0f;
    getCoord(CLOCK_R, CLOCK_R, &xp, &yp, dotRadius, a);
    bool isMajor = (i % 5 == 0);
    face.fillSmoothCircle((int)roundf(xp), (int)roundf(yp), isMajor ? 2 : 1, isMajor ? fg : dim);

    if (isMajor) {
      getCoord(CLOCK_R, CLOCK_R, &xp, &yp, minNumR, a);
      char minBuf[3];
      snprintf(minBuf, sizeof(minBuf), "%02d", i == 0 ? 60 : i);
      face.setTextColor(dim, CLOCK_BG);
      face.drawString(minBuf, (int)roundf(xp), (int)roundf(yp));
    }
  }

  face.unloadFont();
  face.setFont(&BarlowCondensed_Thin_24);
  face.setTextSize(1);
  face.setTextColor(fg, CLOCK_BG);
  for (int hr = 1; hr <= 12; hr++) {
    if (hr == 3) continue;                           // the date window sits at 3 o'clock
    getCoord(CLOCK_R, CLOCK_R, &xp, &yp, hourNumR, hr * 30.0f);
    face.drawNumber(hr, (int)roundf(xp), (int)roundf(yp));
  }

  face.setFont(nullptr);
  face.loadFont(NotoSansBold15);

  face.setTextDatum(MC_DATUM);
  face.setTextColor(fg, CLOCK_BG);
  face.drawString(g_faceText[0] ? g_faceText : "GARMIN", cx, cy - 52);   // set on the setup page

  // Date window at 3 o'clock (replaces the numeral 3)
  time_t localNow = timeValid ? getLocalTime() : 0;
  char dateBuf[12];
  if (timeValid && year(localNow) > 2020) {
    snprintf(dateBuf, sizeof(dateBuf), "%s %d", dayShortStr(weekday(localNow)), day(localNow));
  } else {
    snprintf(dateBuf, sizeof(dateBuf), "--");
  }
  const int winW = 56, winH = 22, winCx = cx + (int)hourNumR - 22;
  face.fillRoundRect(winCx - winW / 2, cy - winH / 2, winW, winH, 5, g_nightMode ? 0x1000 : 0x10A2);
  face.drawRoundRect(winCx - winW / 2, cy - winH / 2, winW, winH, 5, dim);
  face.setTextDatum(MC_DATUM);
  face.setTextColor(fg, g_nightMode ? 0x1000 : 0x10A2);
  face.drawString(dateBuf, winCx, cy + 1);

  face.unloadFont();

  drawOutlinedHand(CLOCK_R, CLOCK_R, h_angle, H_HAND_LENGTH, 9.0f, 7.5f, 3.4f);
  drawOutlinedHand(CLOCK_R, CLOCK_R, m_angle, M_HAND_LENGTH, 11.0f, 6.5f, 2.8f);

  float sxEnd = 0.0f, syEnd = 0.0f, sxTail = 0.0f, syTail = 0.0f;
  getCoord(CLOCK_R, CLOCK_R, &sxEnd, &syEnd, S_HAND_LENGTH, s_angle);
  getCoord(CLOCK_R, CLOCK_R, &sxTail, &syTail, -14.0f, s_angle);
  face.drawWedgeLine((int)roundf(sxTail), (int)roundf(syTail),
                     (int)roundf(sxEnd), (int)roundf(syEnd),
                     1.4f, 1.0f, faceSecond());

  face.fillSmoothCircle(cx, cy, 6, faceAccent());
  face.fillSmoothCircle(cx, cy, 2, CLOCK_BG);

  int32_t yPos = (tft.height() - FACE_H) / 2;
  face.pushSprite(CLOCK_X_OFF, yPos, TFT_TRANSPARENT);
}

// =========================================================================
// Helper to draw "<temp>°C" with a clean degree ring + 'C'
// =========================================================================
static void drawCelsius(int x, int y, int tempC, uint8_t textSize,
                        uint8_t datum, uint16_t color, uint16_t bg) {
  char numBuf[10];
  snprintf(numBuf, sizeof(numBuf), "%d", tempC);

  tft.setTextSize(textSize);
  tft.setTextColor(color, bg);

  const int charW = 6 * textSize;
  const int charH = 8 * textSize;
  const int gapW  = 1 * textSize;
  const int degR  = (textSize >= 3) ? 3 : 2;
  const int degD  = degR * 2 + 1;
  const int totalW = (int)strlen(numBuf) * charW + gapW + degD + gapW + charW;

  int leftX = x;
  if (datum == MC_DATUM || datum == TC_DATUM || datum == BC_DATUM) {
    leftX = x - totalW / 2;
  } else if (datum == MR_DATUM || datum == TR_DATUM || datum == BR_DATUM) {
    leftX = x - totalW;
  }

  int topY = y;
  if (datum == ML_DATUM || datum == MC_DATUM || datum == MR_DATUM) {
    topY = y - charH / 2;
  } else if (datum == BL_DATUM || datum == BC_DATUM || datum == BR_DATUM) {
    topY = y - charH;
  }

  tft.setTextDatum(TL_DATUM);
  tft.drawString(numBuf, leftX, topY);

  int degCx = leftX + (int)strlen(numBuf) * charW + gapW + degR;
  int degCy = topY + degR + ((textSize >= 3) ? 1 : 0);
  tft.drawCircle(degCx, degCy, degR, color);

  int cX = degCx + degR + gapW + 1;
  tft.drawString("C", cX, topY);
  tft.setTextDatum(datum);
}

// =========================================================================
// Draw right-side weather status & 2-hour forecast panel
// =========================================================================
// Small filled arrow (5 px wide, 6 px tall) centred vertically on y
static void drawTempArrow(int x, int y, bool up, uint16_t color) {
  if (up) tft.fillTriangle(x, y + 3, x + 4, y + 3, x + 2, y - 2, color);
  else    tft.fillTriangle(x, y - 2, x + 4, y - 2, x + 2, y + 3, color);
}

// "▲24° ▼15°" right-aligned at rightX in the loaded smooth font:
// orange up-arrow + bright high, blue down-arrow + grey low
static void drawHiLo(int rightX, int y, int hi, int lo) {
  // No degree signs here: the column is only ~55 px wide next to "100%"
  char hb[8], lb[8];
  snprintf(hb, sizeof(hb), "%d", hi);
  snprintf(lb, sizeof(lb), "%d", lo);
  const int arrowW = 5, gap = 5;
  int w = arrowW + 2 + tft.textWidth(hb) + gap + arrowW + 2 + tft.textWidth(lb);
  int x = rightX - w;
  tft.setTextDatum(ML_DATUM);
  drawTempArrow(x, y, true, ACCENT_FG);
  x += arrowW + 2;
  tft.setTextColor(CLOCK_FG, PANEL_BG);
  tft.drawString(hb, x, y);
  x += tft.textWidth(hb) + gap;
  drawTempArrow(x, y, false, RAIN_FG);
  x += arrowW + 2;
  tft.setTextColor(PANEL_DIM_FG, PANEL_BG);
  tft.drawString(lb, x, y);
}

static void renderWeatherPanel(void) {
  if (newsFlashActive) return;
  if (rightPanelWantsStocks()) {   // stocks turn during US trading hours
    renderStocksPanel();
    return;
  }
  s_stocksShown = false;
  wxLock();   // weather task may be updating the data on the other core

  const int panelX = CLOCK_X_OFF + FACE_W + 10;
  const int panelY = 16;
  const int panelW = tft.width() - panelX - 12;
  const int panelH = tft.height() - 32;
  char buf[24];

  tft.fillRoundRect(panelX, panelY, panelW, panelH, 12, PANEL_BG);
  tft.drawRoundRect(panelX, panelY, panelW, panelH, 12, PANEL_BORDER);

  // Header: condition icon, town, data-source credit
  drawWeatherIcon(panelX + 24, panelY + 26, 11, weatherCondCode, weatherIsNight);
  tft.loadFont(NotoSansBold15);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(CLOCK_FG, PANEL_BG);
  tft.drawString(weatherTown, panelX + 44, panelY + 26);
  if (weatherFromIms) {
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(PANEL_DIM_FG, PANEL_BG);
    tft.drawString("IMS", panelX + panelW - 12, panelY + 26);
  }
  tft.unloadFont();

  // Current temperature: large smooth digits + degree ring + C
  tft.setFont(&fonts::FreeSansBold24pt7b);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(CLOCK_FG, PANEL_BG);
  snprintf(buf, sizeof(buf), "%d", weatherTempC);
  int tx = panelX + 16, ty = panelY + 66;
  tft.drawString(buf, tx, ty);
  tx += tft.textWidth(buf) + 3;
  tft.drawCircle(tx + 4, ty - 12, 4, CLOCK_FG);
  tft.drawCircle(tx + 4, ty - 12, 3, CLOCK_FG);
  tft.setFont(&fonts::FreeSansBold18pt7b);
  tft.drawString("C", tx + 11, ty + 1);
  tft.setFont(nullptr);

  tft.loadFont(NotoSansBold15);
  tft.setTextDatum(ML_DATUM);

  // Condition text
  tft.setTextColor(PANEL_DIM_FG, PANEL_BG);
  tft.drawString(weatherCondition, panelX + 16, panelY + 100);

  // 24 h high / low and rain chance
  int curX = panelX + 16;
  const int metaY = panelY + 121;
  tft.setTextColor(ACCENT_FG, PANEL_BG);
  snprintf(buf, sizeof(buf), "H %d\xC2\xB0", weatherHighC);
  tft.drawString(buf, curX, metaY);
  curX += tft.textWidth(buf) + 10;
  snprintf(buf, sizeof(buf), "L %d\xC2\xB0", weatherLowC);
  tft.drawString(buf, curX, metaY);
  curX += tft.textWidth(buf) + 10;
  snprintf(buf, sizeof(buf), "%d%%", weatherPopPct);
  tft.setTextColor(RAIN_FG, PANEL_BG);
  tft.drawString(buf, curX, metaY);

  // Divider line before the forecast rows: hourly and daily views alternate
  // after every news flash (see News_Flash.h)
  const int divY = panelY + 138;
  tft.drawFastHLine(panelX + 12, divY, panelW - 24, PANEL_BORDER);

  // 4 rows:  hourly = time | icon | rain % | temp
  //          daily  = day  | icon | rain % | ▲high ▼low
  const ForecastSlot* rows = forecastShowDaily ? dailySlots : forecastSlots;
  const int rowCount = forecastShowDaily ? dailySlotCount : FORECAST_ROWS;
  for (int i = 0; i < rowCount && i < FORECAST_ROWS; i++) {
    const int rowY = divY + 20 + (i * 32);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(PANEL_DIM_FG, PANEL_BG);
    tft.drawString(rows[i].label, panelX + 12, rowY);

    // Daily rows have short labels ("Thu") and a wider high/low block on the right,
    // so the icon and rain % move left to keep "100%" clear of the arrows.
    const int iconX = forecastShowDaily ? 50 : 62;
    const int popX  = forecastShowDaily ? 62 : 75;
    drawWeatherIcon(panelX + iconX, rowY, 7, rows[i].condCode, rows[i].isNight);

    snprintf(buf, sizeof(buf), "%d%%", rows[i].popPct);
    tft.setTextColor(RAIN_FG, PANEL_BG);
    tft.drawString(buf, panelX + popX, rowY);

    if (forecastShowDaily) {
      drawHiLo(panelX + panelW - 10, rowY, rows[i].tempC, rows[i].lowC);
    } else {
      snprintf(buf, sizeof(buf), "%d\xC2\xB0", rows[i].tempC);
      tft.setTextDatum(MR_DATUM);
      tft.setTextColor(CLOCK_FG, PANEL_BG);
      tft.drawString(buf, panelX + panelW - 12, rowY);
    }
  }
  tft.unloadFont();
  tft.setTextDatum(TL_DATUM);

  wxUnlock();
}

// =========================================================================
// Vector weather condition icons mapped from OpenWeatherMap condition IDs
// =========================================================================
static void drawCloudShape(int cx, int cy, int r, uint16_t color) {
  tft.fillCircle(cx - r / 2, cy + 1, r / 2, color);
  tft.fillCircle(cx + r / 6, cy - r / 4, (r * 3) / 5, color);
  tft.fillCircle(cx + (r * 3) / 5, cy + 1, r / 2, color);
  tft.fillRoundRect(cx - r, cy, r * 2, (r * 3) / 5 + 1, 3, color);
}

static void drawSunShape(int cx, int cy, int r, uint16_t color) {
  tft.fillCircle(cx, cy, r / 2 + 1, color);
  for (int i = 0; i < 8; i++) {
    float a = i * 45.0f * DEG2RAD;
    int x1 = cx + (int)roundf(cosf(a) * (r - 2));
    int y1 = cy + (int)roundf(sinf(a) * (r - 2));
    int x2 = cx + (int)roundf(cosf(a) * (r + 2));
    int y2 = cy + (int)roundf(sinf(a) * (r + 2));
    tft.drawLine(x1, y1, x2, y2, color);
  }
}

static void drawMoonShape(int cx, int cy, int r, uint16_t color, uint16_t bg) {
  tft.fillCircle(cx, cy, (r * 3) / 4, color);
  tft.fillCircle(cx + r / 3, cy - r / 4, (r * 3) / 5, bg);
}

// ---- icon building blocks -------------------------------------------------
#define DARK_CLOUD_FG 0x7BEF     // storm / heavy-rain cloud
#define FAR_CLOUD_FG  0x6B4D     // cloud drawn behind another cloud
#define BOLT_FG       0xFFE0     // lightning yellow
#define DUST_FG       0xCC27     // sand / dust tan
#define SNOW_FG       0xFFFF

// Slanted rain streaks under a cloud; `count` 2..4
static void drawRainStreaks(int cx, int cy, int size, int count, uint16_t color) {
  int spacing = max(2, size / 2);
  int startX = cx - ((count - 1) * spacing) / 2;
  for (int i = 0; i < count; i++) {
    int rx = startX + i * spacing + 1;
    tft.drawLine(rx, cy + size / 3, rx - 2, cy + size - 1, color);
  }
}

// Short drizzle dashes (lighter than rain)
static void drawDrizzleDots(int cx, int cy, int size) {
  for (int d = -1; d <= 1; d++) {
    int x = cx + d * (size / 2);
    tft.drawPixel(x, cy + size / 2, RAIN_FG);
    tft.drawPixel(x - 1, cy + size - 1, RAIN_FG);
  }
}

// Tiny snowflakes: a "+" with a centre dot
static void drawSnowFlake(int x, int y, uint16_t color) {
  tft.drawFastHLine(x - 1, y, 3, color);
  tft.drawFastVLine(x, y - 1, 3, color);
}
static void drawSnowFlakes(int cx, int cy, int size, int count) {
  static const int8_t pos[5][2] = { {-1, 0}, {0, 1}, {1, 0}, {-1, 1}, {1, 1} };
  for (int i = 0; i < count && i < 5; i++) {
    int x = cx + pos[i][0] * (size / 2);
    int y = cy + size / 3 + pos[i][1] * (size / 3) + 1;
    drawSnowFlake(x, y, SNOW_FG);
  }
}

static void drawBolt(int cx, int cy, int size) {
  int top = cy + 1, mid = cy + size / 2, bot = cy + size + 1;
  tft.fillTriangle(cx + 2, top, cx - 2, mid + 1, cx + 1, mid + 1, BOLT_FG);
  tft.fillTriangle(cx - 1, mid, cx + 2, mid, cx - 2, bot, BOLT_FG);
}

// Horizontal haze bars, alternating lengths
static void drawFogBars(int cx, int cy, int size, int rows, uint16_t color) {
  for (int r = 0; r < rows; r++) {
    int ly = cy - size / 2 + r * max(2, (size * 2) / (rows + 1)) + 1;
    int inset = (r & 1) ? size / 3 : 0;
    tft.drawFastHLine(cx - size + inset, ly, size * 2 - inset - (r & 1 ? 0 : size / 3), color);
  }
}

static void drawStars(int cx, int cy, int size) {
  tft.drawPixel(cx + size - 1, cy - size + 2, CLOCK_FG);
  tft.drawPixel(cx + size / 2, cy - size + 1, CLOCK_DIM);
  tft.drawPixel(cx + size, cy - 1, CLOCK_DIM);
}

static void drawSunOrMoonSmall(int cx, int cy, int size, bool isNight) {
  if (isNight) drawMoonShape(cx - size / 3, cy - size / 4, (size * 3) / 4, ACCENT_FG, PANEL_BG);
  else         drawSunShape(cx - size / 3, cy - size / 4, (size * 3) / 4, ACCENT_FG);
}

// ---- vector weather icons mapped from OpenWeatherMap condition ids -------
// https://openweathermap.org/weather-conditions
static void drawWeatherIcon(int cx, int cy, int size, int code, bool isNight) {
  const int cloudR = (size * 3) / 4;

  if (code == 800) {                                   // clear
    if (isNight) { drawMoonShape(cx, cy, size, ACCENT_FG, PANEL_BG); drawStars(cx, cy, size); }
    else         drawSunShape(cx, cy, size, ACCENT_FG);

  } else if (code == 801) {                            // few clouds: mostly sun
    if (isNight) drawMoonShape(cx - 1, cy - 1, size - 1, ACCENT_FG, PANEL_BG);
    else         drawSunShape(cx - 1, cy - 1, size - 1, ACCENT_FG);
    drawCloudShape(cx + size / 2, cy + size / 2, size / 2, CLOUD_FG);

  } else if (code == 802) {                            // scattered: sun behind cloud
    drawSunOrMoonSmall(cx, cy, size, isNight);
    drawCloudShape(cx + 1, cy + 2, cloudR, CLOUD_FG);

  } else if (code == 803) {                            // broken: two clouds
    drawCloudShape(cx + size / 3, cy - size / 3, cloudR - 1, FAR_CLOUD_FG);
    drawCloudShape(cx - 1, cy + 1, cloudR, CLOUD_FG);

  } else if (code == 804) {                            // overcast: two grey clouds
    drawCloudShape(cx + size / 3, cy - size / 3, cloudR - 1, FAR_CLOUD_FG);
    drawCloudShape(cx - 1, cy + 1, cloudR, DARK_CLOUD_FG);

  } else if (code >= 200 && code < 300) {              // thunderstorm
    drawCloudShape(cx, cy - 2, cloudR, DARK_CLOUD_FG);
    bool withRain = (code <= 202) || (code >= 230);
    if (withRain) {
      tft.drawLine(cx - size / 2 - 1, cy + size / 3, cx - size / 2 - 3, cy + size - 1, RAIN_FG);
      tft.drawLine(cx + size / 2 + 2, cy + size / 3, cx + size / 2, cy + size - 1, RAIN_FG);
    }
    drawBolt(cx, cy, size);

  } else if (code >= 300 && code < 400) {              // drizzle
    drawCloudShape(cx, cy - 2, cloudR, CLOUD_FG);
    drawDrizzleDots(cx, cy, size);

  } else if (code == 511 || (code >= 611 && code <= 616)) {   // freezing rain / sleet
    drawCloudShape(cx, cy - 2, cloudR, CLOUD_FG);
    tft.drawLine(cx - size / 2 + 1, cy + size / 3, cx - size / 2 - 1, cy + size - 1, RAIN_FG);
    drawSnowFlake(cx, cy + size / 2 + 1, SNOW_FG);
    tft.drawLine(cx + size / 2 + 1, cy + size / 3, cx + size / 2 - 1, cy + size - 1, RAIN_FG);

  } else if (code >= 520 && code < 600) {              // showers: sun/moon + rain cloud
    drawSunOrMoonSmall(cx, cy - 1, size, isNight);
    drawCloudShape(cx + 1, cy, cloudR, CLOUD_FG);
    drawRainStreaks(cx + 1, cy, size, 2, RAIN_FG);

  } else if (code >= 500 && code < 520) {              // rain: light / moderate / heavy
    bool heavy = code >= 502;
    drawCloudShape(cx, cy - 2, cloudR, heavy ? DARK_CLOUD_FG : CLOUD_FG);
    drawRainStreaks(cx, cy, size, code == 500 ? 2 : (heavy ? 4 : 3), RAIN_FG);

  } else if (code >= 600 && code < 700) {              // snow: light / moderate / heavy
    drawCloudShape(cx, cy - 2, cloudR, CLOUD_FG);
    int flakes = (code == 600 || code == 620) ? 2 : ((code == 602 || code == 622) ? 5 : 3);
    drawSnowFlakes(cx, cy, size, flakes);

  } else if (code == 781) {                            // tornado: narrowing funnel
    for (int r = 0; r < 5; r++) {
      int w = size * 2 - r * (size / 3 + 1);
      tft.drawFastHLine(cx - w / 2 + r / 2, cy - size + 2 + r * (size / 2), max(w, 2), CLOCK_DIM);
    }

  } else if (code == 771) {                            // squalls: wind lines with curls
    tft.drawFastHLine(cx - size, cy - size / 3, size + 2, CLOCK_FG);
    tft.drawCircle(cx + 3, cy - size / 3 - 2, 2, CLOCK_FG);
    tft.drawFastHLine(cx - size, cy + 1, size * 2 - 2, CLOCK_DIM);
    tft.drawFastHLine(cx - size + 2, cy + size / 2 + 1, size, CLOCK_FG);
    tft.drawCircle(cx + 1, cy + size / 2 + 3, 2, CLOCK_FG);

  } else if (code == 721) {                            // haze: dim sun over bars
    drawSunShape(cx, cy - size / 3, (size * 2) / 3, ACCENT_FG);
    drawFogBars(cx, cy + size / 2, size, 2, CLOCK_DIM);

  } else if (code == 731 || code == 751 || code == 761 || code == 762) {   // dust / sand / ash
    drawFogBars(cx, cy, size, 3, DUST_FG);
    tft.drawPixel(cx - size / 2, cy - size / 2, DUST_FG);
    tft.drawPixel(cx + size / 2, cy + 1, DUST_FG);
    tft.drawPixel(cx, cy + size - 1, DUST_FG);

  } else {                                             // mist / smoke / fog / unknown
    drawFogBars(cx, cy, size, 3, CLOCK_DIM);
  }
}

// =========================================================================
// Draw an outlined (hollow-core) watch hand
// =========================================================================
static void drawOutlinedHand(float cx, float cy, float angleDeg, float length,
                             float backLength, float outerWidth, float innerWidth) {
  float xTip = 0.0f, yTip = 0.0f, xBack = 0.0f, yBack = 0.0f;
  getCoord(cx, cy, &xTip, &yTip, length, angleDeg);
  getCoord(cx, cy, &xBack, &yBack, -backLength, angleDeg);

  face.drawWideLine((int)roundf(xBack), (int)roundf(yBack),
                    (int)roundf(xTip), (int)roundf(yTip),
                    outerWidth, faceFg());
  face.drawWideLine((int)roundf(xBack), (int)roundf(yBack),
                    (int)roundf(xTip), (int)roundf(yTip),
                    innerWidth, CLOCK_BG);
}

// =========================================================================
// Polar-to-Cartesian coordinate helper (0 deg = 12 o'clock)
// =========================================================================
void getCoord(float cx, float cy, float *xp, float *yp, float r, float angleDeg) {
  float rad = (angleDeg - 90.0f) * DEG2RAD;
  *xp = cosf(rad) * r + cx;
  *yp = sinf(rad) * r + cy;
}
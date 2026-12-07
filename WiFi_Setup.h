#pragma once
// =========================================================================
// WiFi_Setup.h - WiFi without hard-coded credentials (WiFiManager library)
//
// At boot the clock joins the network saved in flash (NVS). If there is no
// saved network, or it cannot be reached, the clock starts its own access
// point and shows instructions on the screen:
//   1. On a phone, join WiFi "NewsClock-Setup" (password on screen)
//   2. A setup page opens (or browse to http://192.168.4.1)
//   3. Pick your network, enter its password, Save
// The credentials are stored in flash and used on every later boot.
//
// To open the setup page even when a network is saved (e.g. new router):
//   - press BOOT during the 3 s "Press BOOT now" prompt right after a reset, or
//   - hold BOOT for 5 s at any time while the clock is running.
// (BOOT must NOT be held while pressing RST: BOOT is GPIO0, a strapping pin,
//  and holding it during reset starts the chip's USB download mode instead.)
//
// If nobody completes the setup within 3 minutes the clock restarts and tries
// the saved network again (covers a router that boots slower than the clock).
// =========================================================================

#include <WiFi.h>
#include <WiFiManager.h>   // "WiFiManager" by tzapu, installed via Library Manager
#include <Preferences.h>

// Weather city entered on the setup page ("" = Tel Aviv). Stored in flash;
// read by Weather_Fetch.h.
static char g_weatherCity[40] = "";
static WiFiManagerParameter* s_cityParam = nullptr;

// Main stock symbol ("" = PTC) and clock-face text ("" = GARMIN), also set on
// the setup page. Read by Stock_Ticker.h and renderFace().
static char g_stockSymbol[12] = "";
static char g_faceText[13] = "";
static WiFiManagerParameter* s_stockParam = nullptr;
static WiFiManagerParameter* s_faceParam = nullptr;

// Display options (setup page): daylight ring on/off, and the pause between
// news flashes by day and by night (night 00:00-07:00 may be switched off).
static bool    g_ringEnabled = true;
static uint8_t g_newsDayIdx = 0;     // index into NEWS_DAY_GAP_S   (default 45 s = as before)
static uint8_t g_newsNightIdx = 1;   // index into NEWS_NIGHT_GAP_S (default 5 min)
static const uint16_t NEWS_DAY_GAP_S[]   = { 45, 120, 300, 600 };
static const char* const NEWS_DAY_LABEL[] = { "45 sec", "2 min", "5 min", "10 min" };
static const uint16_t NEWS_NIGHT_GAP_S[] = { 0, 300, 600, 1800 };       // 0 = off
static const char* const NEWS_NIGHT_LABEL[] = { "Off", "5 min", "10 min", "30 min" };
static const int NEWS_DAY_OPTIONS = 4, NEWS_NIGHT_OPTIONS = 4;
static WiFiManager* s_wm = nullptr;                // valid while the setup portal runs
// News sources shown in the flashes (same order as newsSources[] in News_Flash.h);
// one bit per source, set = enabled.
#define NEWS_SRC_TOTAL 11
static const char* const NEWS_SRC_LABEL[NEWS_SRC_TOTAL] = {
  "Haaretz (HE)", "Ynet (HE)", "Walla (HE)", "Maariv (HE)", "New York Times", "BBC News World",
  "TechCrunch AI", "Creative Bloq (design)", "Webdesigner Depot", "Geektime AI (HE)", "Muzli (design)" };
static uint16_t g_newsSrcMask = (1u << NEWS_SRC_TOTAL) - 1;
static inline bool newsSrcEnabled(int i) { return (g_newsSrcMask >> i) & 1u; }
static char s_optionsHtml[3200];
static WiFiManagerParameter* s_optionsParam = nullptr;

// Raw HTML for the options block: one checkbox and two radio groups
static void buildOptionsHtml(void) {
  char* o = s_optionsHtml;
  size_t n = sizeof(s_optionsHtml);
  int w = snprintf(o, n,
    "<br/><div style='text-align:left'>"
    "<label><input type='checkbox' name='ring' value='1'%s> Daylight ring on the clock face</label><br/><br/>",
    g_ringEnabled ? " checked" : "");
  auto group = [&](const char* title, const char* name, const char* const* labels, int count, int sel) {
    w += snprintf(o + w, n - w, "<b>%s</b><br/>", title);
    for (int i = 0; i < count && w < (int)n - 120; i++) {
      w += snprintf(o + w, n - w,
        "<label style='display:inline-block;margin:3px 12px 3px 0'>"
        "<input type='radio' name='%s' value='%d'%s> %s</label>",
        name, i, i == sel ? " checked" : "", labels[i]);
    }
    w += snprintf(o + w, n - w, "<br/><br/>");
  };
  group("Pause between news flashes - day", "dayint", NEWS_DAY_LABEL, NEWS_DAY_OPTIONS, g_newsDayIdx);
  group("Pause between news flashes - night (00:00-07:00)", "nightint", NEWS_NIGHT_LABEL, NEWS_NIGHT_OPTIONS, g_newsNightIdx);
  w += snprintf(o + w, n - w, "<b>News sources</b><br/>");
  for (int i = 0; i < NEWS_SRC_TOTAL && w < (int)n - 200; i++) {
    w += snprintf(o + w, n - w,
      "<label style='display:block;margin:3px 0'><input type='checkbox' name='src%d' value='1'%s> %s</label>",
      i, newsSrcEnabled(i) ? " checked" : "", NEWS_SRC_LABEL[i]);
  }
  snprintf(o + w, n - w, "</div>");
}

static void trimSpaces(char* s) {
  while (s[0] == ' ') memmove(s, s + 1, strlen(s));
  for (int n = strlen(s); n > 0 && s[n - 1] == ' '; n--) s[n - 1] = '\0';
}

// Clock time zone = UTC offset of the weather city, as reported by the weather
// service (includes daylight saving). Saved so the right time shows right
// after a restart. Until the first weather reply ever, Israel time is used.
static int32_t g_tzOffsetSec = 0;
static bool g_tzValid = false;

static void loadSettings(void) {
  Preferences prefs;
  prefs.begin("newsclock", true);
  prefs.getString("city", g_weatherCity, sizeof(g_weatherCity));
  prefs.getString("stock", g_stockSymbol, sizeof(g_stockSymbol));
  prefs.getString("face", g_faceText, sizeof(g_faceText));
  g_ringEnabled = prefs.getBool("ring", true);
  g_newsDayIdx = prefs.getUChar("newsd", 0);
  g_newsNightIdx = prefs.getUChar("newsn", 1);
  if (g_newsDayIdx >= NEWS_DAY_OPTIONS) g_newsDayIdx = 0;
  if (g_newsNightIdx >= NEWS_NIGHT_OPTIONS) g_newsNightIdx = 1;
  g_newsSrcMask = prefs.getUShort("srcmask", (1u << NEWS_SRC_TOTAL) - 1) & ((1u << NEWS_SRC_TOTAL) - 1);
  g_tzValid = prefs.isKey("tzoff");
  g_tzOffsetSec = prefs.getInt("tzoff", 0);
  prefs.end();
}

static void saveTimeZoneOffset(int32_t offsetSec) {
  Preferences prefs;
  prefs.begin("newsclock", false);
  prefs.putInt("tzoff", offsetSec);
  prefs.end();
}

static void onSetupParamsSaved(void) {
  if (!s_cityParam || !s_stockParam || !s_faceParam) return;
  strlcpy(g_weatherCity, s_cityParam->getValue(), sizeof(g_weatherCity));
  trimSpaces(g_weatherCity);

  // stock symbol: upper case, letters/digits/.^-= only (e.g. AAPL, BRK-B, ^GSPC, TEVA.TA)
  char sym[sizeof(g_stockSymbol)];
  size_t o = 0;
  for (const char* p = s_stockParam->getValue(); *p && o + 1 < sizeof(sym); p++) {
    char c = (char)toupper((unsigned char)*p);
    if (isalnum((unsigned char)c) || c == '.' || c == '^' || c == '-' || c == '=') sym[o++] = c;
  }
  sym[o] = '\0';
  strlcpy(g_stockSymbol, sym, sizeof(g_stockSymbol));

  // clock-face text: printable ASCII only (the face font has no Hebrew)
  o = 0;
  for (const char* p = s_faceParam->getValue(); *p && o + 1 < sizeof(g_faceText); p++) {
    if (*p >= 0x20 && *p < 0x7F) g_faceText[o++] = *p;
  }
  g_faceText[o] = '\0';
  trimSpaces(g_faceText);

  // checkbox + radio groups (read straight from the submitted form)
  if (s_wm && s_wm->server) {
    g_ringEnabled = s_wm->server->hasArg("ring");     // unchecked boxes are not sent
    uint16_t m = 0;
    for (int i = 0; i < NEWS_SRC_TOTAL; i++) {
      char nm[8];
      snprintf(nm, sizeof(nm), "src%d", i);
      if (s_wm->server->hasArg(nm)) m |= (1u << i);
    }
    g_newsSrcMask = m;
    if (s_wm->server->hasArg("dayint")) {
      int v = s_wm->server->arg("dayint").toInt();
      if (v >= 0 && v < NEWS_DAY_OPTIONS) g_newsDayIdx = (uint8_t)v;
    }
    if (s_wm->server->hasArg("nightint")) {
      int v = s_wm->server->arg("nightint").toInt();
      if (v >= 0 && v < NEWS_NIGHT_OPTIONS) g_newsNightIdx = (uint8_t)v;
    }
  }

  Preferences prefs;
  prefs.begin("newsclock", false);
  prefs.putBool("ring", g_ringEnabled);
  prefs.putUChar("newsd", g_newsDayIdx);
  prefs.putUChar("newsn", g_newsNightIdx);
  prefs.putUShort("srcmask", g_newsSrcMask);
  prefs.putString("city", g_weatherCity);
  prefs.putString("stock", g_stockSymbol);
  prefs.putString("face", g_faceText);
  prefs.end();
  Serial.printf("[WIFI] Saved: city '%s', stock '%s', face text '%s'\n",
                g_weatherCity[0] ? g_weatherCity : "(Tel Aviv)",
                g_stockSymbol[0] ? g_stockSymbol : "(PTC)",
                g_faceText[0] ? g_faceText : "(GARMIN)");
  Serial.printf("[WIFI] Saved: news sources mask 0x%03X\n", g_newsSrcMask);
  Serial.printf("[WIFI] Saved: daylight ring %s, news pause day %s, night %s\n",
                g_ringEnabled ? "on" : "off", NEWS_DAY_LABEL[g_newsDayIdx], NEWS_NIGHT_LABEL[g_newsNightIdx]);
}

#define WIFI_SETUP_AP_NAME      "NewsClock-Setup"
#define WIFI_SETUP_AP_PASSWORD  "newsclock"     // >= 8 chars; shown on screen
#define WIFI_HOSTNAME           "newsclock"
#define WIFI_SETUP_BUTTON_PIN   0               // BOOT button on ESP32-S3 boards

static const uint16_t WIFI_CONNECT_TIMEOUT_S = 20;    // per attempt to join saved network
static const uint16_t WIFI_PORTAL_TIMEOUT_S  = 180;   // then restart and retry
static const uint32_t WIFI_BOOT_PROMPT_MS    = 3000;  // "press BOOT now" window after start
static const uint32_t WIFI_LONG_PRESS_MS     = 5000;  // hold BOOT this long while running

// Survives ESP.restart() (not a power cycle): asks the next start to open the portal
static RTC_NOINIT_ATTR uint32_t s_wifiPortalRequest;
static const uint32_t WIFI_PORTAL_MAGIC = 0x5E7A9C01;

static void drawWiFiStatusScreen(const char* title, const char* line1, const char* line2,
                                 const char* line3, const char* line4) {
  tft.fillScreen(TFT_BLACK);
  tft.drawRoundRect(10, 10, tft.width() - 20, tft.height() - 20, 12, PANEL_BORDER);
  tft.setTextDatum(TL_DATUM);
  tft.setTextSize(2);
  tft.setTextColor(ACCENT_FG, TFT_BLACK);
  tft.drawString(title, 30, 30);
  tft.setTextColor(CLOCK_FG, TFT_BLACK);
  const char* lines[4] = { line1, line2, line3, line4 };
  for (int i = 0; i < 4; i++) {
    if (lines[i] && lines[i][0]) tft.drawString(lines[i], 30, 80 + i * 40);
  }
  tft.setTextSize(1);
}

// Called by WiFiManager when it opens the setup access point:
// step-by-step instructions on the left, two QR codes on the right:
//   QR 1 joins the clock's setup WiFi, QR 2 opens the setup page.
static void onWiFiPortalStarted(WiFiManager*) {
  const String ip = WiFi.softAPIP().toString();
  Serial.printf("[WIFI] Setup portal started: join '%s' (password '%s'), then open http://%s\n",
                WIFI_SETUP_AP_NAME, WIFI_SETUP_AP_PASSWORD, ip.c_str());

  tft.fillScreen(TFT_BLACK);
  tft.drawRoundRect(6, 6, tft.width() - 12, tft.height() - 12, 12, PANEL_BORDER);

  // Two QR codes stacked on the right, each on a white card with a number badge
  char qrJoin[96], qrUrl[48];
  snprintf(qrJoin, sizeof(qrJoin), "WIFI:T:WPA;S:%s;P:%s;;", WIFI_SETUP_AP_NAME, WIFI_SETUP_AP_PASSWORD);
  snprintf(qrUrl, sizeof(qrUrl), "http://%s/", ip.c_str());
  const int qrSize = 116, qrX = tft.width() - qrSize - 22;
  const int qrY[2] = { 24, 24 + qrSize + 34 };
  const char* qrText[2] = { qrJoin, qrUrl };
  for (int i = 0; i < 2; i++) {
    tft.fillRoundRect(qrX - 6, qrY[i] - 6, qrSize + 12, qrSize + 12, 6, TFT_WHITE);
    tft.qrcode(qrText[i], qrX, qrY[i], qrSize, 3);
    tft.fillCircle(qrX - 16, qrY[i] + 10, 11, ACCENT_FG);              // number badge
    tft.setTextSize(2);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_BLACK, ACCENT_FG);
    tft.drawString(i == 0 ? "1" : "2", qrX - 15, qrY[i] + 11);
    tft.setTextSize(1);
  }

  tft.loadFont(NotoSansBold15);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(ACCENT_FG, TFT_BLACK);
  tft.drawString("WiFi setup", 22, 18);

  struct Line { const char* text; uint16_t color; int gapAfter; };
  char netLine[48], pwLine[48], ipLine[48];
  snprintf(netLine, sizeof(netLine), "    Network:   %s", WIFI_SETUP_AP_NAME);
  snprintf(pwLine, sizeof(pwLine),   "    Password:  %s", WIFI_SETUP_AP_PASSWORD);
  snprintf(ipLine, sizeof(ipLine),   "    (or browse to http://%s)", ip.c_str());
  const Line lines[] = {
    { "1. Scan QR 1 with the phone",  CLOCK_FG,  22 },
    { "    camera to join, or join:",   CLOCK_FG,  22 },
    { netLine,                          TFT_WHITE, 22 },
    { pwLine,                           TFT_WHITE, 30 },
    { "2. Scan QR 2 to open the",       CLOCK_FG,  22 },
    { "    setup page",                 CLOCK_FG,  22 },
    { ipLine,                           CLOCK_DIM, 30 },
    { "3. Choose your home WiFi,",      CLOCK_FG,  22 },
    { "    enter its password, Save",   CLOCK_FG,  30 },
    { "Weather city: empty = Tel Aviv", CLOCK_DIM, 22 },
  };
  int y = 50;
  for (const Line& l : lines) {
    tft.setTextColor(l.color, TFT_BLACK);
    tft.drawString(l.text, 22, y);
    y += l.gapAfter;
  }
  tft.unloadFont();
}

// Connects to WiFi, opening the setup portal when needed. Blocks until
// connected (or restarts the board after the portal timeout).
static void setupWiFi(void) {
  pinMode(WIFI_SETUP_BUTTON_PIN, INPUT_PULLUP);

  // Portal requested by a long press before the last restart?
  bool forcePortal = (s_wifiPortalRequest == WIFI_PORTAL_MAGIC);
  s_wifiPortalRequest = 0;

  // Short window after start: press BOOT now to open the setup page
  if (!forcePortal) {
    drawWiFiStatusScreen("Starting...", "", "Press BOOT now", "for WiFi setup", "");
    uint32_t t0 = millis();
    while (millis() - t0 < WIFI_BOOT_PROMPT_MS) {
      if (digitalRead(WIFI_SETUP_BUTTON_PIN) == LOW) {
        forcePortal = true;
        break;
      }
      delay(20);
    }
  }

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(WIFI_HOSTNAME);
  WiFi.setAutoReconnect(true);   // rejoin by itself after router restarts

  WiFiManager wm;
  wm.setDebugOutput(false);
  wm.setConnectTimeout(WIFI_CONNECT_TIMEOUT_S);
  wm.setConfigPortalTimeout(WIFI_PORTAL_TIMEOUT_S);
  wm.setAPCallback(onWiFiPortalStarted);
  wm.setTitle("News Clock");

  // Main menu: replace the library's "Configure WiFi" button with a clearer
  // one that opens the same page (WiFi + city + stock + clock text).
  static const char* menu[] = { "custom", "info", "exit" };
  wm.setMenu(menu, 3);
  wm.setCustomMenuHTML(
    "<form action='/wifi' method='get'><button>Clock settings</button></form>"
    "<div style='text-align:center;font-size:0.85em;color:#888;margin:4px 0 14px'>"
    "WiFi, weather city, stock, clock text</div>");

  // Extra field on the setup page: weather city (empty = Tel Aviv)
  loadSettings();
  static WiFiManagerParameter cityParam("city", "Weather city, e.g. Haifa,IL (empty = Tel Aviv)",
                                        g_weatherCity, sizeof(g_weatherCity) - 1);
  s_cityParam = &cityParam;
  wm.addParameter(&cityParam);
  static WiFiManagerParameter stockParam("stock", "Main stock symbol, e.g. AAPL (empty = PTC)",
                                         g_stockSymbol, sizeof(g_stockSymbol) - 1);
  s_stockParam = &stockParam;
  wm.addParameter(&stockParam);
  static WiFiManagerParameter faceParam("face", "Clock face text, max 12 letters (empty = GARMIN)",
                                        g_faceText, sizeof(g_faceText) - 1);
  s_faceParam = &faceParam;
  wm.addParameter(&faceParam);
  buildOptionsHtml();
  static WiFiManagerParameter optionsParam(s_optionsHtml);   // raw HTML: checkbox + radio groups
  s_optionsParam = &optionsParam;
  wm.addParameter(&optionsParam);
  s_wm = &wm;
  wm.setSaveParamsCallback(onSetupParamsSaved);

  drawWiFiStatusScreen("Connecting to WiFi...", "", "To change the network:", "hold BOOT for 5 seconds", "");

  bool ok;
  if (forcePortal) {
    Serial.println("[WIFI] BOOT button pressed: opening setup portal");
    ok = wm.startConfigPortal(WIFI_SETUP_AP_NAME, WIFI_SETUP_AP_PASSWORD);
  } else {
    ok = wm.autoConnect(WIFI_SETUP_AP_NAME, WIFI_SETUP_AP_PASSWORD);   // saved network, else portal
  }

  if (!ok) {
    Serial.println("[WIFI] Not configured / not reachable - restarting to try again");
    drawWiFiStatusScreen("WiFi not connected", "Restarting...", "", "", "");
    delay(2000);
    ESP.restart();
  }

  Serial.printf("[WIFI] Connected to '%s', IP %s\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
  tft.fillScreen(TFT_BLACK);
}

// Call from loop(): holding BOOT for 5 s restarts the clock into the setup page.
static void checkWiFiSetupButton(void) {
  static uint32_t pressedSince = 0;
  if (digitalRead(WIFI_SETUP_BUTTON_PIN) == LOW) {
    if (pressedSince == 0) pressedSince = millis();
    if (millis() - pressedSince >= WIFI_LONG_PRESS_MS) {
      Serial.println("[WIFI] BOOT held 5 s: restarting into setup portal");
      drawWiFiStatusScreen("WiFi setup", "", "Release BOOT -", "restarting into setup...", "");
      while (digitalRead(WIFI_SETUP_BUTTON_PIN) == LOW) delay(20);   // never restart with GPIO0 low
      s_wifiPortalRequest = WIFI_PORTAL_MAGIC;
      delay(300);
      ESP.restart();
    }
  } else {
    pressedSince = 0;
  }
}

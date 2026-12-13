// LabDeck v3 — homelab desk panel  —  RockBase NM-CYD-C5 (ESP32-C5 + 8MB PSRAM, ST7789 320x240, XPT2046)
// Full-colour 16-bit frame buffer in PSRAM, anti-aliased Noto Sans fonts, rounded cards.
// Data: cyd-feed JSON (server :8898/cyd) every 5 s. HA toggles: POST <feed>/ha/toggle?e=<entity>.
//
// Touch: Overview tiles open pages. On a page: header = back, left third = prev, right third = next.
//        Pages with buttons (Services, Home): use the bottom strip for prev/next.
//        Long-press 1.5 s = backlight off/on. Idle 2 min = back to overview.
// HTTP :80  /screen.bmp  /info  /touch  /cal?run=1 (recalibrate)  /cal?page=N

#include <WiFi.h>
#include <WiFiManager.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <time.h>
#include "config.h"   // your settings - copy config.h.example to config.h
// ---- defaults for anything config.h leaves out ----
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASS
#define WIFI_PASS ""
#endif
#ifndef OTA_TOKEN
#define OTA_TOKEN ""      // empty = Wi-Fi self-update disabled
#endif
#ifndef FEED_URL
#define FEED_URL ""       // empty = set it in the Wi-Fi setup portal
#endif
#ifndef LAB_NAME
#define LAB_NAME "Homelab"
#endif
#ifndef GPU_BOX_NAME
#define GPU_BOX_NAME "GPU box"
#endif
#ifndef TZ_INFO
#define TZ_INFO "UTC0"
#endif
#ifndef WAN_UP_CAP
#define WAN_UP_CAP 20.0f  // your internet upload speed in Mbps
#endif
#ifndef NIGHT_BL
#define NIGHT_BL 120      // night backlight 0-255 (day = 255)
#endif
#include <Update.h>
#include <esp_partition.h>
#define FW_NAME "LabDeck"
#define FW_VER "3.1"
#include "font_reg13.h"
#include "font_b13.h"
#include "font_b18.h"
#include "font_b26.h"
#include "font_b44.h"

#define PIN_BL 25
#define POLL_MS 5000
#define IDLE_HOME_MS 120000
#define NIGHT_START 23
#define NIGHT_END 7
#define NH 30

TFT_eSPI tft;
TFT_eSprite spr(&tft);
Preferences prefs;
WebServer web(80);
String feedUrl = FEED_URL;

// ---------------- colours ----------------
constexpr uint16_t RGB(uint8_t r, uint8_t g, uint8_t b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }
const uint16_t BG = RGB(9, 12, 19), CARD = RGB(22, 28, 40), CARD2 = RGB(32, 40, 56), TRACK = RGB(42, 50, 68);
const uint16_t TXT = RGB(236, 240, 246), DIM = RGB(138, 148, 166), FAINT = RGB(80, 90, 110);
const uint16_t GREEN = RGB(61, 220, 132), RED = RGB(255, 90, 95), AMBER = RGB(255, 181, 71), BLUE = RGB(77, 163, 255),
               PURPLE = RGB(167, 123, 255), TEAL = RGB(45, 212, 191), PINK = RGB(244, 63, 94), CYAN = RGB(34, 211, 238),
               ORANGE = RGB(251, 146, 60), LIME = RGB(163, 230, 53), SKY = RGB(125, 211, 252), YELLOW = RGB(250, 204, 21);
uint16_t dimmed(uint16_t c, uint8_t a) { return spr.alphaBlend(a, c, BG); }  // a/255 of colour over BG

// ---------------- pages ----------------
const uint16_t MAGENTA = RGB(232, 121, 249);
enum { P_OVER, P_SVC, P_SRV, P_STO, P_MS, P_MS2, P_NET, P_PH, P_TOR, P_MED, P_HOME, P_DOM, P_ALR, P_WX, NPAGES };
const char* PNAME[NPAGES] = {LAB_NAME, "Services", "Server", "Storage", GPU_BOX_NAME, GPU_BOX_NAME " \u00B7 System", "Network", "Pi-hole", "Torrents",
                             "Jellyfin", "Home", "Domains", "Alerts", "Weather"};
const uint16_t PACC[NPAGES] = {TXT, TEAL, BLUE, BLUE, MAGENTA, MAGENTA, CYAN, PINK, GREEN, PURPLE, AMBER, LIME, ORANGE, SKY};
int page = P_OVER, svcCat = -1;

// ---------------- data ----------------
struct Session { char u[17], t[41], c[17], why[21]; bool tc, p; float pr, br; };
struct Group { char n[15]; char s[24]; };
struct Named { char n[36]; float v; float v2; };
struct Recent { long t; int p; char title[46]; };
struct Hour { int h, t, c, p; };
struct Data {
  bool ok = false;
  float cpu = NAN, load = NAN, mem = NAN, memgb = NAN, memtot = NAN, swap = NAN, ctemp = NAN, ntemp = NAN, btemp = NAN, pool = NAN,
        vault = NAN, vaultfree = NAN, root = NAN, arc = NAN, archit = NAN, dread = NAN, dwrite = NAN, up = NAN,
        wtx = NAN, wrx = NAN, ttx = NAN, trx = NAN, dtx = NAN, drx = NAN, dns = NAN, web = NAN, w5xx = NAN, wp95 = NAN, wday = NAN, ctr = NAN;
  float h[7][NH]; int hN[7] = {0};
  // kuma
  bool kOk = false; int kTotal = 0, kUp = 0, kDown = 0, kPend = 0;
  Group g[6]; int gN = 0;
  // ntfy
  bool aOk = false; int aN = 0, aHi = 0, aP = 3; long aT = 0;
  char aId[24] = "", aTitle[64] = "", aMsg[224] = "";
  Recent r[5]; int rN = 0;
  // jellyfin
  bool jOk = false; char jErr[16] = ""; Session s[4]; int sN = 0;
  int jMov = 0, jSer = 0, jEp = 0, jSong = 0, jUsers = 0; Named jLat[3]; int jLatN = 0; long jLatT[3];
  // pihole
  bool pOk = false; char pErr[16] = ""; long pQ = 0, pB = 0, pGrav = 0; float pPct = 0; int pCl = 0, pGage = 0;
  int pKnown = 0, pOn = 0, pNew = 0; Named pTb[3], pTc[3], pNewl[3]; int pTbN = 0, pTcN = 0, pNewlN = 0;
  // qbit
  bool qOk = false; char qErr[16] = ""; float qUl = 0, qDl = 0, qRatio = NAN, qTul = 0, qSul = 0; char qConn[16] = "";
  int qN = 0, qSeed = 0, qUp = 0, qDlN = 0, qStall = 0, qErrN = 0, qPause = 0; Named qA[3]; int qAN = 0;
  // ha
  bool haOk = false; char haErr[16] = ""; int haLon = 0, haLn = 0, haUpd = 0, haUnav = 0, haAuto = 0;
  struct Tog { char e[40], n[20]; bool on; int br; } tog[4]; int togN = 0;
  Named pins[4]; char pinV[4][12]; int pinN = 0;
  // domains
  bool dOk = false; Named dH[8]; int dHN = 0; int dN = 0; Named certs[3]; int certN = 0;
  // traffic
  Named trTx[3]; int trTxN = 0;
  // disks
  Named dk[6]; int dkN = 0;
  // weather
  bool wOk = false; int wT = 0, wFeel = 0, wC = 0, wDay = 1, wWind = 0, wHum = 0, wHi = 0, wLo = 0, wPop = 0, wTmHi = 0, wTmLo = 0, wTmC = 0;
  char wRise[6] = "", wSet[6] = ""; Hour hrs[5]; int hrsN = 0;
  // mothership
  bool msUp = false; float msUpt = NAN, msGb = NAN, msVu = NAN, msVt = NAN, msW = NAN, msGt = NAN, msGj = NAN, msFan = NAN, msClk = NAN,
        msCpu = NAN, msCt = NAN, msLoad = NAN, msRam = NAN, msRamt = NAN, msNvme = NAN, msRp = NAN, msRf = NAN, msTps = NAN, msLtps = NAN;
  char msSteam[16] = "", msLm[26] = ""; long msLt = 0; int msRuns = 0, msNmod = 0; long msTok = 0;
  Named msMod[2]; int msModN = 0; float msHdd[4]; int msHddN = 0;
  char msTop[24] = ""; int msTopPct = 0; bool msGame = false; float msRx = NAN, msTx = NAN, msSwap = NAN; int msCores = 0;
  float msH[6][NH]; int msHN[6] = {0};
} D;
enum { MH_CPU, MH_GB, MH_GT, MH_W, MH_RX, MH_TX };
const char* MH_KEYS[6] = {"cpu", "gb", "gt", "w", "rx", "tx"};
enum { H_CPU, H_CTEMP, H_MEM, H_WTX, H_WRX, H_TTX, H_WEB };
const char* H_KEYS[7] = {"cpu", "ctemp", "mem", "wtx", "wrx", "ttx", "web"};

int failCount = 0;
unsigned long lastPoll = 0, lastDraw = 0, lastTouchMs = 0;
bool blOn = true; uint8_t blLevel = 255;
bool alarmOn = false; int lastDown = 0; bool lastPoolOk = true; char seenHiId[24] = ""; bool firstPoll = true;

// touch calibration
bool calSwap = false, calOk = false, calRequest = false;
int calAx0 = 200, calAx1 = 3800, calAy0 = 300, calAy1 = 3700;
struct RawTap { uint16_t rx, ry; int x, y; } taps[8]; int tapN = 0;

// tap targets for current frame
struct Target { int x, y, w, h, id; } tgt[16]; int tgtN = 0;
void addTarget(int x, int y, int w, int h, int id) { if (tgtN < 16) tgt[tgtN++] = {x, y, w, h, id}; }

// ---------------- helpers ----------------
float jf(JsonVariant v) { return v.isNull() ? NAN : v.as<float>(); }
bool poolOk() { return isnan(D.pool) || D.pool >= 1; }
uint16_t lvl(float v, float warn, float crit) { return isnan(v) ? DIM : v >= crit ? RED : v >= warn ? AMBER : GREEN; }
uint16_t prioCol(int p) { return p >= 5 ? RED : p == 4 ? AMBER : p == 3 ? BLUE : DIM; }
void fmtAgo(long t, char* o, size_t n) {
  time_t now = time(nullptr);
  if (now < 100000 || t == 0) { snprintf(o, n, "--"); return; }
  long d = now - t;
  if (d < 60) snprintf(o, n, "now"); else if (d < 3600) snprintf(o, n, "%ldm", d / 60);
  else if (d < 86400) snprintf(o, n, "%ldh", d / 3600); else snprintf(o, n, "%ldd", d / 86400);
}
void fmtBig(double v, char* o, size_t n) {  // 42118 -> 42.1k
  if (v >= 1e6) snprintf(o, n, "%.2fM", v / 1e6); else if (v >= 1e4) snprintf(o, n, "%.1fk", v / 1e3);
  else snprintf(o, n, "%.0f", v);
}
void fmtUp(float s, char* o, size_t n) { if (isnan(s)) { snprintf(o, n, "--"); return; } long t = s; snprintf(o, n, "%ldd %ldh", t / 86400, (t % 86400) / 3600); }

// ---------------- fonts / text ----------------
const uint8_t* curFont = nullptr;
enum { F13, F13B, F18, F26, F44 };
void useFont(int f) {
  const uint8_t* a = f == F13 ? F_REG13 : f == F13B ? F_B13 : f == F18 ? F_B18 : f == F26 ? F_B26 : F_B44;
  if (a == curFont) return;
  if (curFont) spr.unloadFont();
  spr.loadFont(a); curFont = a;
}
int tw(int f, const char* s) { useFont(f); return spr.textWidth(s); }
void text(int f, const char* s, int x, int y, uint16_t col, uint16_t bg, uint8_t datum = TL_DATUM) {
  useFont(f); spr.setTextDatum(datum); spr.setTextColor(col, bg, true); spr.drawString(s, x, y);
}
void fitText(int f, char* s, int w) {
  if (tw(f, s) <= w) return;
  int n = strlen(s);
  while (n > 1) { s[--n] = 0; char t[64]; snprintf(t, sizeof t, "%s..", s); if (spr.textWidth(t) <= w) { strcpy(s, t); return; } }
}

// ---------------- shapes ----------------
void card(int x, int y, int w, int h, uint16_t c = CARD, int r = 10) { spr.fillSmoothRoundRect(x, y, w, h, r, c, BG); }
void pill(int x, int y, int w, int h, uint16_t c, uint16_t under) { spr.fillSmoothRoundRect(x, y, w, h, h / 2, c, under); }
void bar(int x, int y, int w, int h, float f, uint16_t col, uint16_t under) {
  pill(x, y, w, h, TRACK, under);
  if (isnan(f)) return;
  f = constrain(f, 0.0f, 1.0f);
  int fw = max((int)(w * f), f > 0 ? h : 0);
  if (fw > 0) pill(x, y, fw, h, col, TRACK);
}
void ring(int cx, int cy, int r, int th, float f, uint16_t col, uint16_t under) {  // 270° gauge
  spr.drawSmoothArc(cx, cy, r, r - th, 45, 315, TRACK, under, true);
  if (!isnan(f) && f > 0.005) spr.drawSmoothArc(cx, cy, r, r - th, 45, 45 + (int)(270 * constrain(f, 0.0f, 1.0f)), col, under, true);
}
void dot(int x, int y, int r, uint16_t c, uint16_t under) { spr.fillSmoothCircle(x, y, r, c, under); }
void spark(int x, int y, int w, int h, const float* v, int n, float maxv, uint16_t line, uint16_t fill, float minv = 0) {
  if (n < 2) return;
  float span = max(0.001f, maxv - minv), step = (float)(w - 1) / (NH - 1);
  int off = NH - n, px = -1, py = -1;
  for (int i = 0; i < n; i++) {
    if (v[i] < 0) { px = -1; continue; }
    int xx = x + (int)((off + i) * step);
    int yy = y + h - 1 - (int)((h - 1) * constrain((v[i] - minv) / span, 0.0f, 1.0f));
    if (fill && px >= 0) for (int fx = px + 1; fx <= xx; fx++) { int fy = py + (yy - py) * (fx - px) / max(1, xx - px); spr.drawFastVLine(fx, fy, y + h - fy, fill); }
    if (px >= 0) spr.drawWideLine(px, py, xx, yy, 2, line, fill ? fill : CARD);
    px = xx; py = yy;
  }
}
float smax(const float* v, int n, float fl) { float m = fl; for (int i = 0; i < n; i++) m = max(m, v[i]); return m; }

// ---------------- weather icons (WMO codes) ----------------
const char* wxText(int c) {
  if (c == 0) return "Clear"; if (c <= 2) return "Partly cloudy"; if (c == 3) return "Overcast";
  if (c == 45 || c == 48) return "Fog"; if (c >= 51 && c <= 57) return "Drizzle"; if (c >= 61 && c <= 67) return "Rain";
  if (c >= 71 && c <= 77) return "Snow"; if (c >= 80 && c <= 82) return "Showers"; if (c >= 85 && c <= 86) return "Snow showers";
  if (c >= 95) return "Thunderstorm"; return "?";
}
const char* wxShort(int c) {
  if (c == 0) return "clear"; if (c <= 2) return "partly"; if (c == 3) return "cloudy"; if (c == 45 || c == 48) return "fog";
  if (c >= 51 && c <= 67) return "rain"; if (c >= 71 && c <= 77) return "snow"; if (c >= 80 && c <= 82) return "showers";
  if (c >= 85 && c <= 86) return "snow"; if (c >= 95) return "storm"; return "";
}
void arrow(int x, int y, bool up, uint16_t c, uint16_t under) {
  if (up) spr.fillTriangle(x + 4, y + 1, x, y + 8, x + 8, y + 8, c); else spr.fillTriangle(x, y + 1, x + 8, y + 1, x + 4, y + 8, c);
}
void cloud(int x, int y, int s, uint16_t c, uint16_t under) {  // centred at x,y, size s
  dot(x - s / 3, y + s / 10, s / 4, c, under); dot(x + s / 6, y - s / 8, s / 3, c, under);
  dot(x + s / 2.6, y + s / 8, s / 4.5, c, under);
  spr.fillSmoothRoundRect(x - s / 2, y + s / 10, s, s / 4 + 1, s / 8, c, under);
}
void wxIcon(int x, int y, int s, int code, bool day, uint16_t under) {
  bool sunish = code <= 2;
  if (sunish) {
    int ox = code == 0 ? 0 : -s / 5, oy = code == 0 ? 0 : -s / 6;
    if (day) {
      for (int a = 0; a < 360; a += 45) { float r = a * DEG_TO_RAD; spr.drawWideLine(x + ox + cos(r) * s * .32, y + oy + sin(r) * s * .32, x + ox + cos(r) * s * .46, y + oy + sin(r) * s * .46, 2, YELLOW, under); }
      dot(x + ox, y + oy, s / 4, YELLOW, under);
    } else { dot(x + ox, y + oy, s / 4, RGB(230, 230, 200), under); dot(x + ox + s / 8, y + oy - s / 10, s / 4.5, under, RGB(230, 230, 200)); }
    if (code > 0) cloud(x + s / 8, y + s / 8, s * 0.75, RGB(200, 210, 225), under);
    return;
  }
  uint16_t cc = code >= 95 ? RGB(120, 130, 150) : RGB(190, 200, 215);
  if (code == 45 || code == 48) { for (int i = 0; i < 3; i++) pill(x - s / 2, y - s / 5 + i * s / 5, s, 3, DIM, under); return; }
  cloud(x, y - s / 8, s, cc, under);
  int by = y + s / 4;
  if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) for (int i = -1; i <= 1; i++) spr.drawWideLine(x + i * s / 4, by, x + i * s / 4 - 3, by + s / 5, 2, BLUE, under);
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) for (int i = -1; i <= 1; i++) dot(x + i * s / 4, by + s / 10, 2, TXT, under);
  if (code >= 95) { spr.drawWideLine(x, by - 2, x - 4, by + 6, 2, YELLOW, under); spr.drawWideLine(x - 4, by + 6, x + 2, by + 6, 2, YELLOW, under); spr.drawWideLine(x + 2, by + 6, x - 2, by + 14, 2, YELLOW, under); }
}
void bulb(int x, int y, bool on, uint16_t under) {
  uint16_t c = on ? YELLOW : FAINT;
  dot(x, y, 10, c, under);
  spr.fillSmoothRoundRect(x - 5, y + 7, 10, 8, 2, on ? RGB(200, 160, 40) : RGB(60, 68, 84), under);
}

// ---------------- fetch ----------------
void poll() {
  if (WiFi.status() != WL_CONNECTED) { if (++failCount >= 3) D.ok = false; return; }
  HTTPClient http; http.setTimeout(7000); http.begin(feedUrl);
  int code = http.GET();
  if (code != 200) { http.end(); if (++failCount >= 3) D.ok = false; return; }
  String body = http.getString(); http.end();
  DynamicJsonDocument doc(49152);
  if (deserializeJson(doc, body)) { failCount++; return; }
  failCount = 0; D.ok = true;
  long fts = doc["ts"] | 0L;
  if (fts > 1700000000 && labs((long)time(nullptr) - fts) > 30) { struct timeval tv = {fts, 0}; settimeofday(&tv, nullptr); }

  JsonObject m = doc["m"];
#define MF(k) D.k = jf(m[#k])
  MF(cpu); MF(load); MF(mem); MF(memgb); MF(memtot); MF(swap); MF(ctemp); MF(ntemp); MF(btemp); MF(pool); MF(vault); MF(vaultfree);
  MF(root); MF(arc); MF(archit); MF(dread); MF(dwrite); MF(up); MF(wtx); MF(wrx); MF(ttx); MF(trx); MF(dtx); MF(drx); MF(dns); MF(web);
  MF(w5xx); MF(wp95); MF(wday); MF(ctr);
  JsonObject h = doc["h"];
  for (int i = 0; i < 7; i++) { D.hN[i] = 0; for (JsonVariant v : h[H_KEYS[i]].as<JsonArray>()) { if (D.hN[i] >= NH) break; D.h[i][D.hN[i]++] = v.as<float>(); } }

  JsonObject k = doc["k"];
  D.kOk = k.containsKey("total");
  if (D.kOk) {
    D.kTotal = k["total"]; D.kUp = k["up"]; D.kDown = k["down"]; D.kPend = k["pend"]; D.gN = 0;
    for (JsonObject g : k["g"].as<JsonArray>()) { if (D.gN >= 6) break; strlcpy(D.g[D.gN].n, g["n"] | "?", 15); strlcpy(D.g[D.gN].s, g["s"] | "", 24); D.gN++; }
  }
  // service names per group come from a second tiny field: k.names (optional) - fetched on demand below

  JsonObject a = doc["a"];
  D.aOk = a.containsKey("n");
  if (D.aOk) {
    D.aN = a["n"]; D.aHi = a["hi"] | 0; D.aP = a["p"] | 3; D.aT = a["t"] | 0L;
    strlcpy(D.aId, a["id"] | "", 24); strlcpy(D.aTitle, a["title"] | "", 64); strlcpy(D.aMsg, a["msg"] | "", 224);
    D.rN = 0;
    for (JsonObject r : a["r"].as<JsonArray>()) { if (D.rN >= 5) break; D.r[D.rN].t = r["t"] | 0L; D.r[D.rN].p = r["p"] | 3; strlcpy(D.r[D.rN].title, r["title"] | "", 46); D.rN++; }
  }

  JsonObject j = doc["j"];
  D.jOk = !j.containsKey("err"); strlcpy(D.jErr, j["err"] | "", 16); D.sN = 0;
  if (D.jOk) {
    for (JsonObject s : j["s"].as<JsonArray>()) {
      if (D.sN >= 4) break;
      Session& x = D.s[D.sN++];
      strlcpy(x.u, s["u"] | "?", 17); strlcpy(x.t, s["t"] | "?", 41); strlcpy(x.c, s["c"] | "", 17); strlcpy(x.why, s["why"] | "", 21);
      x.tc = (s["tc"] | 0) == 1; x.p = (s["p"] | 0) == 1; x.pr = s["pr"] | 0.0f; x.br = s["br"] | 0.0f;
    }
    JsonObject st = j["st"];
    D.jMov = st["mov"] | 0; D.jSer = st["ser"] | 0; D.jEp = st["ep"] | 0; D.jSong = st["song"] | 0; D.jUsers = st["users"] | 0; D.jLatN = 0;
    for (JsonObject l : st["lat"].as<JsonArray>()) { if (D.jLatN >= 3) break; strlcpy(D.jLat[D.jLatN].n, l["n"] | "?", 36); D.jLatT[D.jLatN] = l["t"] | 0L; D.jLatN++; }
  }

  JsonObject p = doc["p"];
  D.pOk = !p.containsKey("err"); strlcpy(D.pErr, p["err"] | "", 16);
  if (D.pOk) {
    D.pQ = p["q"] | 0L; D.pB = p["b"] | 0L; D.pPct = p["pct"] | 0.0f; D.pCl = p["cl"] | 0; D.pGrav = p["grav"] | 0L; D.pGage = p["gage"] | 0;
    D.pTbN = 0; for (JsonObject t : p["tb"].as<JsonArray>()) { if (D.pTbN >= 3) break; strlcpy(D.pTb[D.pTbN].n, t["n"] | "?", 36); D.pTb[D.pTbN++].v = t["c"] | 0; }
    D.pTcN = 0; for (JsonObject t : p["tc"].as<JsonArray>()) { if (D.pTcN >= 3) break; strlcpy(D.pTc[D.pTcN].n, t["n"] | "?", 36); D.pTc[D.pTcN++].v = t["c"] | 0; }
    JsonObject dv = p["dev"];
    D.pKnown = dv["known"] | 0; D.pOn = dv["on"] | 0; D.pNew = dv["new"] | 0; D.pNewlN = 0;
    for (JsonObject t : dv["newl"].as<JsonArray>()) { if (D.pNewlN >= 3) break; snprintf(D.pNewl[D.pNewlN++].n, 36, "%s %s", (const char*)(t["n"] | "?"), (const char*)(t["v"] | "")); }
  }

  JsonObject q = doc["q"];
  D.qOk = !q.containsKey("err"); strlcpy(D.qErr, q["err"] | "", 16);
  if (D.qOk) {
    D.qUl = q["ul"] | 0.0f; D.qDl = q["dl"] | 0.0f; D.qRatio = jf(q["ratio"]); D.qTul = q["tul"] | 0.0f; D.qSul = q["sul"] | 0.0f;
    strlcpy(D.qConn, q["conn"] | "?", 16); D.qN = q["n"] | 0;
    JsonObject st = q["st"];
    D.qSeed = (st["seed"] | 0) + (st["up"] | 0); D.qUp = st["up"] | 0; D.qDlN = st["dl"] | 0; D.qStall = st["stall"] | 0; D.qErrN = st["err"] | 0; D.qPause = st["pause"] | 0;
    D.qAN = 0; for (JsonObject t : q["a"].as<JsonArray>()) { if (D.qAN >= 3) break; strlcpy(D.qA[D.qAN].n, t["n"] | "?", 36); D.qA[D.qAN].v = t["u"] | 0.0f; D.qA[D.qAN++].v2 = t["d"] | 0.0f; }
  }

  JsonObject ha = doc["ha"];
  D.haOk = !ha.containsKey("err"); strlcpy(D.haErr, ha["err"] | "", 16);
  if (D.haOk) {
    D.haLon = ha["lon"] | 0; D.haLn = ha["ln"] | 0; D.haUpd = ha["upd"] | 0; D.haUnav = ha["unav"] | 0; D.haAuto = ha["auto"] | 0;
    D.togN = 0; for (JsonObject t : ha["tog"].as<JsonArray>()) { if (D.togN >= 4) break; auto& x = D.tog[D.togN++]; strlcpy(x.e, t["e"] | "", 40); strlcpy(x.n, t["n"] | "?", 20); x.on = (t["on"] | 0) == 1; x.br = t["br"] | 0; }
    D.pinN = 0; for (JsonObject t : ha["pins"].as<JsonArray>()) { if (D.pinN >= 4) break; strlcpy(D.pins[D.pinN].n, t["n"] | "?", 36); snprintf(D.pinV[D.pinN], 12, "%s%s", (const char*)(t["v"] | ""), (const char*)(t["u"] | "")); D.pinN++; }
  }

  JsonObject dm = doc["dm"];
  D.dOk = dm.containsKey("hosts");
  if (D.dOk) {
    D.dN = dm["n"] | 0; D.dHN = 0;
    for (JsonObject t : dm["hosts"].as<JsonArray>()) { if (D.dHN >= 8) break; strlcpy(D.dH[D.dHN].n, t["h"] | "?", 36); D.dH[D.dHN].v = t["d"] | 0.0f; D.dH[D.dHN++].v2 = t["e"] | 0.0f; }
    D.certN = 0; for (JsonObject t : dm["certs"].as<JsonArray>()) { if (D.certN >= 3) break; strlcpy(D.certs[D.certN].n, t["h"] | "?", 36); D.certs[D.certN++].v = jf(t["d"]); }
  }
  D.trTxN = 0;
  for (JsonObject t : doc["tr"]["tx"].as<JsonArray>()) { if (D.trTxN >= 3) break; strlcpy(D.trTx[D.trTxN].n, t["n"] | "?", 36); D.trTx[D.trTxN++].v = t["v"] | 0.0f; }
  D.dkN = 0;
  for (JsonObject t : doc["dk"]["d"].as<JsonArray>()) { if (D.dkN >= 6) break; snprintf(D.dk[D.dkN].n, 36, "%s  %s", (const char*)(t["n"] | "?"), (const char*)(t["m"] | "")); D.dk[D.dkN].v = jf(t["t"]); D.dk[D.dkN++].v2 = t["c"] | 0.0f; }

  JsonObject w = doc["wx"];
  D.wOk = w.containsKey("t");
  if (D.wOk) {
    D.wT = w["t"]; D.wFeel = w["feel"]; D.wC = w["c"]; D.wDay = w["day"] | 1; D.wWind = w["wind"]; D.wHum = w["hum"];
    D.wHi = w["hi"]; D.wLo = w["lo"]; D.wPop = w["pop"]; D.wTmHi = w["tmhi"]; D.wTmLo = w["tmlo"]; D.wTmC = w["tmc"];
    strlcpy(D.wRise, w["rise"] | "", 6); strlcpy(D.wSet, w["set"] | "", 6);
    D.hrsN = 0; for (JsonObject t : w["hrs"].as<JsonArray>()) { if (D.hrsN >= 5) break; D.hrs[D.hrsN++] = {t["h"] | 0, t["t"] | 0, t["c"] | 0, t["p"] | 0}; }
  }

  JsonObject ms = doc["ms"];
  D.msUp = (ms["up"] | 0) == 1;
  if (D.msUp) {
    D.msUpt = jf(ms["upt"]); D.msGb = jf(ms["gb"]); D.msVu = jf(ms["vu"]); D.msVt = jf(ms["vt"]); D.msW = jf(ms["w"]); D.msGt = jf(ms["gt"]);
    D.msGj = jf(ms["gj"]); D.msFan = jf(ms["fan"]); D.msClk = jf(ms["clk"]); D.msCpu = jf(ms["cpu"]); D.msCt = jf(ms["ct"]); D.msLoad = jf(ms["load"]);
    D.msRam = jf(ms["ram"]); D.msRamt = jf(ms["ramt"]); D.msNvme = jf(ms["nvme"]); D.msRp = jf(ms["rp"]); D.msRf = jf(ms["rf"]);
    D.msTps = jf(ms["tps"]); D.msLtps = jf(ms["ltps"]);
    strlcpy(D.msSteam, ms["steam"] | "", 16); strlcpy(D.msLm, ms["lm"] | "", 26); D.msLt = ms["lt"] | 0L;
    D.msRuns = ms["runs"] | 0; D.msNmod = ms["nmod"] | 0; D.msTok = ms["tok"] | 0L;
    D.msModN = 0; for (JsonObject m2 : ms["models"].as<JsonArray>()) { if (D.msModN >= 2) break; strlcpy(D.msMod[D.msModN].n, m2["n"] | "?", 36); D.msMod[D.msModN++].v = m2["v"] | 0.0f; }
    D.msHddN = 0; for (JsonVariant v : ms["hdd"].as<JsonArray>()) { if (D.msHddN >= 4) break; D.msHdd[D.msHddN++] = v.as<float>(); }
    JsonObject tp = ms["top"];
    if (tp.isNull()) { D.msTop[0] = 0; D.msTopPct = 0; D.msGame = false; }
    else { strlcpy(D.msTop, tp["n"] | "", 24); D.msTopPct = tp["pct"] | 0; D.msGame = tp["game"] | false; }
    D.msRx = jf(ms["rx"]); D.msTx = jf(ms["tx"]); D.msSwap = jf(ms["swap"]); D.msCores = ms["cores"] | 0;
    JsonObject mh = ms["hist"];
    for (int i = 0; i < 6; i++) { D.msHN[i] = 0; for (JsonVariant v : mh[MH_KEYS[i]].as<JsonArray>()) { if (D.msHN[i] >= NH) break; D.msH[i][D.msHN[i]++] = v.as<float>(); } }
  }

  // alarm edges
  bool pk = poolOk();
  if (D.kOk && D.kDown > lastDown) { alarmOn = true; page = P_SVC; svcCat = -1; }
  if (!pk && lastPoolOk) { alarmOn = true; page = P_STO; }
  if (D.aOk && D.aP >= 4 && strcmp(D.aId, seenHiId) != 0) {
    time_t now = time(nullptr);
    if (!firstPoll || now < 100000 || (now - D.aT) < 600) { alarmOn = true; page = P_ALR; }
    strlcpy(seenHiId, D.aId, 24);
  }
  if (D.kOk) lastDown = D.kDown;
  lastPoolOk = pk; firstPoll = false;
}

// service names for the Services detail view (fetched on demand from the feed)
char svcNames[24][24]; char svcSt[24]; int svcN = 0;
void fetchGroupNames(int gi) {
  svcN = 0;
  HTTPClient http; http.setTimeout(5000);
  String u = feedUrl; u.replace("/cyd", "/kuma/group?i=" + String(gi));
  http.begin(u);
  if (http.GET() == 200) {
    DynamicJsonDocument d(8192);
    if (!deserializeJson(d, http.getString()))
      for (JsonObject m : d["m"].as<JsonArray>()) { if (svcN >= 24) break; strlcpy(svcNames[svcN], m["n"] | "?", 24); svcSt[svcN++] = m["s"] | 2; }
  }
  http.end();
}

// ---------------- header ----------------
void header() {
  uint16_t acc = PACC[page];
  spr.fillRect(0, 0, 320, 27, alarmOn ? RGB(70, 16, 22) : BG);
  uint16_t hb = alarmOn ? RGB(70, 16, 22) : BG;
  int x = 8;
  if (page != P_OVER) { text(F18, "<", x, 4, DIM, hb); x += 14; }
  dot(x + 4, 14, 4, page == P_OVER ? TEAL : acc, hb);
  char t[28]; snprintf(t, sizeof t, "%s", page == P_SVC && svcCat >= 0 ? D.g[svcCat].n : PNAME[page]);
  text(F18, t, x + 14, 4, TXT, hb);
  // status pill
  const char* st; uint16_t sc;
  char b[16];
  if (!D.ok) { st = failCount ? "OFFLINE" : "..."; sc = AMBER; }
  else if (D.kOk && D.kDown) { snprintf(b, 16, "%d DOWN", D.kDown); st = b; sc = RED; }
  else if (!poolOk()) { st = "POOL"; sc = RED; }
  else if (alarmOn) { st = "ALERT"; sc = AMBER; }
  else { st = "OK"; sc = GREEN; }
  int pw = tw(F13B, st) + 18;
  pill(312 - pw, 5, pw, 18, dimmed(sc, 60), hb);
  dot(312 - pw + 8, 14, 3, sc, dimmed(sc, 60));
  text(F13B, st, 312 - pw + 14, 7, sc, dimmed(sc, 60));
  // clock
  struct tm ti; int cx = 312 - pw - 8;
  if (getLocalTime(&ti, 0)) { char c[8]; strftime(c, 8, "%H:%M", &ti); text(F13B, c, cx, 7, DIM, hb, TR_DATUM); cx -= tw(F13B, c) + 10; }
  // weather on overview
  if (page == P_OVER && D.wOk) {
    char w[8]; snprintf(w, 8, "%d°", D.wT);
    text(F13B, w, cx, 7, TXT, hb, TR_DATUM);
    wxIcon(cx - tw(F13B, w) - 17, 13, 18, D.wC, D.wDay, hb);
  }
  // page dots
  for (int i = 1; i < NPAGES; i++) {
    int dx = 160 - (NPAGES - 2) * 5 + (i - 1) * 10;
    dot(dx, 234, i == page ? 3 : 2, i == page ? acc : FAINT, BG);
  }
}

// ---------------- OVERVIEW (3x4 tiles) ----------------
void tile(int i, int pg, const char* lab, const char* val, uint16_t vcol, const char* sec, uint16_t scol, uint16_t acc,
          const float* hist = nullptr, int hn = 0, float hmax = 100, float barF = NAN) {
  int x = 6 + (i % 3) * 104, y = 30 + (i / 3) * 50, w = 100, h = 47;
  card(x, y, w, h, CARD, 9);
  if (hist && hn > 1) spark(x + 6, y + h - 16, w - 12, 12, hist, hn, hmax, dimmed(acc, 110), dimmed(acc, 40));
  dot(x + 10, y + 11, 3, acc, CARD);
  text(F13, lab, x + 18, y + 4, DIM, CARD);
  if (sec && sec[0] && 18 + tw(F13, lab) + 6 + tw(F13, sec) <= w - 7) text(F13, sec, x + w - 7, y + 4, scol, CARD, TR_DATUM);
  char v[24]; strlcpy(v, val, 24);
  int f = tw(F26, v) <= w - 16 ? F26 : F18;
  text(f, v, x + 9, f == F26 ? y + 16 : y + 21, vcol, CARD);
  if (!isnan(barF)) bar(x + 9, y + h - 5, w - 18, 3, barF, vcol, CARD);
  addTarget(x, y, w, h, pg);
}
void pageOverview() {
  char v[24], s[24];
  // row 1
  uint16_t sc = !D.kOk ? DIM : D.kDown ? RED : D.kPend ? AMBER : GREEN;
  if (D.kOk) snprintf(v, 24, "%d/%d", D.kUp, D.kTotal); else strcpy(v, "--");
  tile(0, P_SVC, "Services", v, sc, D.kDown ? "down!" : "", RED, TEAL);
  if (D.pOk) { snprintf(v, 24, "%.0f%%", D.pPct); snprintf(s, 24, "%d dev", D.pOn); } else { strcpy(v, "--"); strcpy(s, ""); }
  tile(1, P_PH, "Pi-hole", v, D.pOk ? TXT : DIM, D.pNew ? "new!" : s, D.pNew ? AMBER : DIM, PINK);
  if (D.wOk) { snprintf(v, 24, "%d°", D.wT); snprintf(s, 24, "%d/%d", D.wHi, D.wLo); } else { strcpy(v, "--"); strcpy(s, ""); }
  tile(2, P_WX, "Weather", v, TXT, D.wOk ? wxShort(D.wC) : "", DIM, SKY);
  // row 2
  if (isnan(D.cpu)) strcpy(v, "--"); else snprintf(v, 24, "%.0f%%", D.cpu);
  if (isnan(D.ctemp)) strcpy(s, ""); else snprintf(s, 24, "%.0f°C", D.ctemp);
  uint16_t cc = lvl(D.cpu, 70, 90);
  tile(3, P_SRV, "CPU", v, cc == GREEN ? TXT : cc, s, lvl(D.ctemp, 70, 85) == GREEN ? DIM : lvl(D.ctemp, 70, 85), BLUE, D.h[H_CPU], D.hN[H_CPU], 100);
  bool pk = poolOk();
  if (isnan(D.vault)) strcpy(v, "--"); else snprintf(v, 24, "%.0f%%", D.vault);
  tile(4, P_STO, "Vault", v, TXT, isnan(D.pool) ? "" : pk ? "online" : "DEGRADED", pk ? GREEN : RED, BLUE, nullptr, 0, 0, isnan(D.vault) ? NAN : D.vault / 100);
  if (isnan(D.wtx)) strcpy(v, "--"); else snprintf(v, 24, "%.1f", D.wtx);
  uint16_t wc = lvl(isnan(D.wtx) ? NAN : D.wtx / WAN_UP_CAP * 100, 60, 85);
  tile(5, P_NET, "Upload Mb", v, wc == GREEN ? TXT : wc, "", DIM, CYAN, D.h[H_WTX], D.hN[H_WTX], WAN_UP_CAP);
  // row 3
  if (D.qOk) { snprintf(v, 24, "%.1f", D.qUl); snprintf(s, 24, "%d seed", D.qSeed); } else { strcpy(v, "--"); strcpy(s, ""); }
  tile(6, P_TOR, "Torrents", v, D.qOk ? TXT : DIM, s, DIM, GREEN, D.h[H_TTX], D.hN[H_TTX], WAN_UP_CAP);
  int ntc = 0; for (int i = 0; i < D.sN; i++) ntc += D.s[i].tc;
  if (D.jOk) snprintf(v, 24, "%d", D.sN); else strcpy(v, "--");
  tile(7, P_MED, "Streams", v, D.sN ? PURPLE : TXT, ntc ? "tc!" : "", AMBER, PURPLE);
  if (D.haOk) { snprintf(v, 24, "%d on", D.haLon); snprintf(s, 24, "/%d", D.haLn); } else { strcpy(v, "--"); strcpy(s, ""); }
  tile(8, P_HOME, "Lights", v, D.haLon ? YELLOW : TXT, s, DIM, AMBER);
  // row 4
  if (isnan(D.wday)) strcpy(v, "--"); else fmtBig(D.wday, v, 24);
  tile(9, P_DOM, "Web today", v, TXT, (!isnan(D.w5xx) && D.w5xx > 0.5) ? "errors" : "", RED, LIME, D.h[H_WEB], D.hN[H_WEB], smax(D.h[H_WEB], D.hN[H_WEB], 10));
  if (!D.aOk || D.aN == 0) { strcpy(v, "quiet"); strcpy(s, ""); } else { fmtAgo(D.aT, v, 24); if (strcmp(v, "now")) strcat(v, " ago"); snprintf(s, 24, "%d", D.aN); }
  tile(10, P_ALR, "Last alert", v, (!D.aOk || !D.aN) ? GREEN : D.aP >= 4 ? prioCol(D.aP) : TXT, s, DIM, ORANGE);
  if (!D.msUp) tile(11, P_MS, GPU_BOX_NAME, "asleep", DIM, "", DIM, MAGENTA);
  else {
    if (isnan(D.msGb)) strcpy(v, "on"); else snprintf(v, 24, "%.0f%%", D.msGb);
    if (isnan(D.msGt)) strcpy(s, ""); else snprintf(s, 24, "%.0f°", D.msGt);
    tile(11, P_MS, "GPU", v, D.msGb >= 50 ? MAGENTA : TXT, s, DIM, MAGENTA, nullptr, 0, 0, isnan(D.msGb) ? NAN : D.msGb / 100);
  }
}

// ---------------- SERVICES ----------------
void pageServices() {
  if (!D.kOk) { text(F18, "Uptime Kuma unavailable", 160, 120, DIM, BG, MC_DATUM); return; }
  if (svcCat >= 0) {  // detail list
    int y = 32;
    for (int i = 0; i < svcN; i++) {
      int col = i % 2, row = i / 2;
      int x = 6 + col * 156, yy = y + row * 24;
      if (yy > 206) break;
      card(x, yy, 152, 21, CARD, 7);
      uint16_t c = svcSt[i] == 1 ? GREEN : svcSt[i] == 0 ? RED : svcSt[i] == 3 ? BLUE : AMBER;
      dot(x + 11, yy + 10, 4, c, CARD);
      char n[24]; strlcpy(n, svcNames[i], 24); fitText(F13, n, 128);
      text(F13, n, x + 20, yy + 3, svcSt[i] == 1 ? TXT : c, CARD);
    }
    if (svcN == 0) text(F18, "loading...", 160, 120, DIM, BG, MC_DATUM);
    return;
  }
  const uint16_t gc[4] = {TEAL, PURPLE, BLUE, ORANGE};
  for (int gi = 0; gi < min(D.gN, 4); gi++) {
    Group& g = D.g[gi];
    int x = 6 + (gi % 2) * 156, y = 30 + (gi / 2) * 92, w = 152, h = 88;
    int n = strlen(g.s), ok = 0; for (int i = 0; i < n; i++) ok += g.s[i] == '1';
    bool bad = ok < n;
    card(x, y, w, h, bad ? RGB(60, 20, 26) : CARD, 12);
    uint16_t cb = bad ? RGB(60, 20, 26) : CARD;
    pill(x + 10, y + 10, 4, 16, gc[gi], cb);
    text(F18, g.n, x + 20, y + 8, TXT, cb);
    char b[12]; snprintf(b, 12, "%d/%d", ok, n);
    text(F26, b, x + 12, y + 34, bad ? RED : GREEN, cb);
    text(F13, bad ? "need attention" : "all up", x + w - 10, y + 42, bad ? RED : DIM, cb, TR_DATUM);
    // status dots
    for (int i = 0; i < n && i < 14; i++) dot(x + 15 + i * 10, y + h - 12, 3, g.s[i] == '1' ? dimmed(GREEN, 170) : g.s[i] == '0' ? RED : AMBER, cb);
    addTarget(x, y, w, h, 100 + gi);
  }
}

// ---------------- SERVER ----------------
void graphCard(int x, int y, int w, int h, const char* lab, float cur, const char* unit, const float* v, int n, float maxv, float minv, uint16_t col) {
  card(x, y, w, h);
  text(F13, lab, x + 10, y + 6, DIM, CARD);
  char b[16]; if (isnan(cur)) strcpy(b, "--"); else snprintf(b, 16, "%.0f%s", cur, unit);
  text(F26, b, x + w - 10, y + 2, col, CARD, TR_DATUM);
  spark(x + 8, y + 34, w - 16, h - 42, v, n, maxv, col, dimmed(col, 55), minv);
}
void metricRow(int y, const char* lab, float v, float maxv, const char* unit, float warn, float crit, uint16_t under) {
  text(F13, lab, 16, y, DIM, under);
  char b[16]; if (isnan(v)) strcpy(b, "--"); else snprintf(b, 16, "%.0f%s", v, unit);
  text(F13B, b, 304, y, TXT, under, TR_DATUM);
  bar(92, y + 5, 168, 7, isnan(v) ? NAN : v / maxv, lvl(v, warn, crit), under);
}
void pageServer() {
  graphCard(6, 30, 152, 84, "CPU  1h", D.cpu, "%", D.h[H_CPU], D.hN[H_CPU], 100, 0, lvl(D.cpu, 70, 90) == GREEN ? BLUE : lvl(D.cpu, 70, 90));
  float tmax = smax(D.h[H_CTEMP], D.hN[H_CTEMP], 60);
  graphCard(162, 30, 152, 84, "CPU temp  1h", D.ctemp, "°", D.h[H_CTEMP], D.hN[H_CTEMP], tmax, 20, lvl(D.ctemp, 70, 85) == GREEN ? CYAN : lvl(D.ctemp, 70, 85));
  card(6, 118, 308, 82);
  int y = 124;
  char memlab[16]; snprintf(memlab, 16, "Memory");
  metricRow(y, memlab, D.mem, 100, "%", 85, 95, CARD); y += 18;
  metricRow(y, "Swap", D.swap, 100, "%", 80, 95, CARD); y += 18;
  metricRow(y, "NVMe temp", D.ntemp, 80, "°", 55, 70, CARD); y += 18;
  metricRow(y, "Board temp", D.btemp, 80, "°", 55, 70, CARD);
  char up[16], l[12], c[8];
  fmtUp(D.up, up, 16);
  if (isnan(D.load)) strcpy(l, "--"); else snprintf(l, 12, "%.2f", D.load);
  if (isnan(D.ctr)) strcpy(c, "--"); else snprintf(c, 8, "%.0f", D.ctr);
  const char* k[3] = {"Load", "Up", "Containers"}; const char* v[3] = {l, up, c};
  for (int i = 0; i < 3; i++) {
    int x = 6 + i * 104;
    card(x, 204, 100, 24, CARD, 8);
    text(F13, k[i], x + 8, 208, DIM, CARD);
    text(F13B, v[i], x + 93, 208, TXT, CARD, TR_DATUM);
  }
}

// ---------------- STORAGE ----------------
void pageStorage() {
  bool pk = poolOk();
  card(6, 30, 150, 118);
  ring(81, 92, 46, 10, isnan(D.vault) ? NAN : D.vault / 100, lvl(D.vault, 80, 90) == GREEN ? BLUE : lvl(D.vault, 80, 90), CARD);
  char b[24];
  if (isnan(D.vault)) strcpy(b, "--"); else snprintf(b, 24, "%.0f%%", D.vault);
  text(F26, b, 81, 80, TXT, CARD, TC_DATUM);
  text(F13, "vault used", 81, 108, DIM, CARD, TC_DATUM);
  if (!isnan(D.vaultfree)) { snprintf(b, 24, "%.1f TB free", D.vaultfree); text(F13B, b, 81, 128, DIM, CARD, TC_DATUM); }

  card(160, 30, 154, 56);
  text(F13, "ZFS pool", 170, 36, DIM, CARD);
  text(F26, isnan(D.pool) ? "--" : pk ? "Online" : "DEGRADED", 170, 50, pk ? GREEN : RED, CARD);
  card(160, 90, 154, 58);
  text(F13, "ARC cache", 170, 96, DIM, CARD);
  if (!isnan(D.arc)) { snprintf(b, 24, "%.1f GB", D.arc); text(F18, b, 170, 114, TXT, CARD); }
  if (!isnan(D.archit)) { snprintf(b, 24, "%.0f%% hit", D.archit); text(F13B, b, 304, 118, lvl(100 - D.archit, 20, 40) == GREEN ? GREEN : AMBER, CARD, TR_DATUM); }

  card(6, 152, 308, 76);
  text(F13, "Drives", 16, 156, DIM, CARD);
  snprintf(b, 24, "read %.0f  write %.0f MB/s", isnan(D.dread) ? 0 : D.dread, isnan(D.dwrite) ? 0 : D.dwrite);
  text(F13, b, 304, 156, DIM, CARD, TR_DATUM);
  for (int i = 0; i < D.dkN && i < 6; i++) {
    int col = i % 2, row = i / 2;
    int x = 16 + col * 150, y = 176 + row * 17;
    char n[36]; strlcpy(n, D.dk[i].n, 36); fitText(F13, n, 100);
    text(F13, n, x, y, TXT, CARD);
    if (isnan(D.dk[i].v)) strcpy(b, "--"); else snprintf(b, 24, "%.0f°", D.dk[i].v);
    text(F13B, b, x + 138, y, lvl(D.dk[i].v, 45, 55) == GREEN ? GREEN : lvl(D.dk[i].v, 45, 55), CARD, TR_DATUM);
  }
}

// ---------------- MOTHERSHIP ----------------
void pageMothership() {
  char b[40];
  if (!D.msUp) {
    card(20, 60, 280, 120);
    dot(160, 92, 16, RGB(230, 230, 200), CARD); dot(167, 86, 14, CARD, RGB(230, 230, 200));
    text(F26, "Asleep", 160, 116, TXT, CARD, TC_DATUM);
    text(F13, "not answering on the network", 160, 150, DIM, CARD, TC_DATUM);
    return;
  }
  // GPU ring
  card(6, 30, 150, 112);
  uint16_t gc = isnan(D.msGb) ? DIM : D.msGb >= 90 ? MAGENTA : D.msGb >= 30 ? PURPLE : TEAL;
  ring(81, 84, 42, 9, isnan(D.msGb) ? NAN : D.msGb / 100, gc, CARD);
  if (isnan(D.msGb)) strcpy(b, "--"); else snprintf(b, 40, "%.0f%%", D.msGb);
  text(F26, b, 81, 68, TXT, CARD, TC_DATUM);
  text(F13, "GPU busy", 81, 96, DIM, CARD, TC_DATUM);
  snprintf(b, 40, "%.0f W  ·  %.0f MHz", isnan(D.msW) ? 0 : D.msW, isnan(D.msClk) ? 0 : D.msClk);
  text(F13B, b, 81, 122, DIM, CARD, TC_DATUM);
  // VRAM
  card(160, 30, 154, 54);
  text(F13, "VRAM", 170, 35, DIM, CARD);
  if (!isnan(D.msVu)) { snprintf(b, 40, "%.1f / %.0f GB", D.msVu, isnan(D.msVt) ? 0 : D.msVt); text(F18, b, 170, 51, TXT, CARD); }
  bar(170, 75, 134, 5, (isnan(D.msVu) || isnan(D.msVt) || D.msVt == 0) ? NAN : D.msVu / D.msVt, MAGENTA, CARD);
  // temps
  card(160, 88, 154, 54);
  text(F13, "Temp", 170, 93, DIM, CARD);
  if (!isnan(D.msGt)) { snprintf(b, 40, "%.0f°", D.msGt); text(F18, b, 170, 109, lvl(D.msGt, 75, 90) == GREEN ? TXT : lvl(D.msGt, 75, 90), CARD); }
  if (!isnan(D.msGj)) { snprintf(b, 40, "hotspot %.0f°", D.msGj); text(F13, b, 304, 98, lvl(D.msGj, 90, 105) == GREEN ? DIM : lvl(D.msGj, 90, 105), CARD, TR_DATUM); }
  if (!isnan(D.msFan)) { snprintf(b, 40, "fan %.0f", D.msFan); text(F13, b, 304, 118, DIM, CARD, TR_DATUM); }
  // CPU / RAM
  card(6, 146, 150, 40);
  text(F13, "CPU", 16, 151, DIM, CARD);
  if (isnan(D.msCpu)) text(F13, "no stats yet", 146, 151, FAINT, CARD, TR_DATUM);
  else { snprintf(b, 40, "%.0f%%", D.msCpu); text(F18, b, 16, 164, TXT, CARD);
         if (!isnan(D.msCt)) { snprintf(b, 40, "%.0f°", D.msCt); text(F13B, b, 146, 151, lvl(D.msCt, 80, 90) == GREEN ? DIM : lvl(D.msCt, 80, 90), CARD, TR_DATUM); }
         bar(70, 172, 76, 5, D.msCpu / 100, lvl(D.msCpu, 80, 95) == GREEN ? BLUE : lvl(D.msCpu, 80, 95), CARD); }
  card(160, 146, 154, 40);
  text(F13, "RAM", 170, 151, DIM, CARD);
  if (!isnan(D.msRam)) { snprintf(b, 40, "%.0f / %.0f GB", D.msRam, D.msRamt); text(F13B, b, 304, 151, TXT, CARD, TR_DATUM);
                          bar(170, 172, 134, 5, D.msRamt > 0 ? D.msRam / D.msRamt : NAN, lvl(D.msRam / D.msRamt * 100, 85, 95) == GREEN ? BLUE : AMBER, CARD); }
  // now running
  bool gaming = D.msGame || (strcmp(D.msSteam, "closed") && D.msSteam[0]);
  uint16_t nb = gaming ? RGB(18, 52, 34) : CARD;
  card(6, 190, 308, 38, nb, 9);
  text(F13, "Now running", 16, 194, DIM, nb);
  char up[16]; fmtUp(D.msUpt, up, 16); snprintf(b, 40, "up %s", up); text(F13, b, 304, 194, DIM, nb, TR_DATUM);
  char n[40];
  if (D.msTop[0]) {
    snprintf(n, 40, "%s%s", gaming ? "Game: " : "", D.msTop); fitText(F13B, n, 220);
    text(F13B, n, 16, 210, gaming ? GREEN : TXT, nb);
    snprintf(b, 40, "%d%% of GPU", D.msTopPct); text(F13, b, 304, 210, DIM, nb, TR_DATUM);
  } else if (D.msModN) {
    snprintf(n, 40, "AI: %s", D.msMod[0].n); fitText(F13B, n, 220); text(F13B, n, 16, 210, MAGENTA, nb);
    snprintf(b, 40, "%.1f GB", D.msMod[0].v); text(F13, b, 304, 210, DIM, nb, TR_DATUM);
  } else { snprintf(b, 40, "Idle  \u00B7  %d AI models ready", D.msNmod); text(F13B, b, 16, 210, DIM, nb); }
}

void pageMothership2() {
  char b[40];
  if (!D.msUp) { pageMothership(); return; }
  graphCard(6, 30, 152, 80, "CPU  1h", D.msCpu, "%", D.msH[MH_CPU], D.msHN[MH_CPU], 100, 0, lvl(D.msCpu, 80, 95) == GREEN ? BLUE : lvl(D.msCpu, 80, 95));
  graphCard(162, 30, 152, 80, "GPU  1h", D.msGb, "%", D.msH[MH_GB], D.msHN[MH_GB], 100, 0, MAGENTA);
  card(6, 114, 308, 72);
  int y = 119;
  metricRow(y, "RAM", (isnan(D.msRam) || isnan(D.msRamt) || D.msRamt == 0) ? NAN : D.msRam / D.msRamt * 100, 100, "%", 85, 95, CARD);
  y += 17; metricRow(y, "CPU temp", D.msCt, 100, "\u00B0", 80, 90, CARD);
  y += 17; metricRow(y, "NVMe temp", D.msNvme, 80, "\u00B0", 60, 70, CARD);
  y += 17; metricRow(y, "Swap", D.msSwap, (isnan(D.msRamt) || D.msRamt < 1) ? 32 : D.msRamt, "G", 8, 16, CARD);
  card(6, 190, 150, 38, CARD, 9);
  arrow(14, 197, false, BLUE, CARD); snprintf(b, 40, "%.1f", isnan(D.msRx) ? 0 : D.msRx); text(F13B, b, 26, 194, TXT, CARD);
  arrow(80, 197, true, AMBER, CARD); snprintf(b, 40, "%.1f", isnan(D.msTx) ? 0 : D.msTx); text(F13B, b, 92, 194, TXT, CARD);
  snprintf(b, 40, "Mbps  \u00B7  load %.1f", isnan(D.msLoad) ? 0 : D.msLoad); text(F13, b, 14, 210, DIM, CARD);
  card(160, 190, 154, 38, CARD, 9);
  text(F13, "Backup RAID", 170, 194, DIM, CARD);
  if (!isnan(D.msRp)) { snprintf(b, 40, "%.0f%%", D.msRp); text(F13B, b, 304, 194, lvl(D.msRp, 85, 95) == GREEN ? TXT : lvl(D.msRp, 85, 95), CARD, TR_DATUM);
                        snprintf(b, 40, "%.2f TB free", isnan(D.msRf) ? 0 : D.msRf); text(F13, b, 170, 210, DIM, CARD); }
  if (D.msHddN) { snprintf(b, 40, "%.0f\u00B0 %.0f\u00B0", D.msHdd[0], D.msHddN > 1 ? D.msHdd[1] : 0); text(F13B, b, 304, 210, DIM, CARD, TR_DATUM); }
}

// ---------------- NETWORK (plain English) ----------------
void pageNetwork() {
  char b[32];
  card(6, 30, 308, 98);
  text(F13, "Internet right now", 16, 36, DIM, CARD);
  uint16_t uc = lvl(isnan(D.wtx) ? NAN : D.wtx / WAN_UP_CAP * 100, 60, 85);
  arrow(16, 61, true, AMBER, CARD); text(F13B, "Upload", 30, 58, AMBER, CARD);
  if (isnan(D.wtx)) strcpy(b, "--"); else snprintf(b, 32, "%.1f Mbps", D.wtx);
  text(F26, b, 16, 74, TXT, CARD);
  snprintf(b, 32, "%.0f%% of your %.0f", isnan(D.wtx) ? 0 : D.wtx / WAN_UP_CAP * 100, WAN_UP_CAP);
  text(F13, b, 16, 104, uc == GREEN ? DIM : uc, CARD);
  arrow(166, 61, false, BLUE, CARD); text(F13B, "Download", 180, 58, BLUE, CARD);
  if (isnan(D.wrx)) strcpy(b, "--"); else snprintf(b, 32, "%.1f Mbps", D.wrx);
  text(F26, b, 166, 74, TXT, CARD);
  spark(166, 104, 138, 18, D.h[H_WTX], D.hN[H_WTX], max(WAN_UP_CAP, smax(D.h[H_WTX], D.hN[H_WTX], 1)), AMBER, dimmed(AMBER, 50));

  card(6, 132, 150, 96);
  text(F13, "Used today", 16, 138, DIM, CARD);
  if (!isnan(D.dtx)) { snprintf(b, 32, "%.1f GB", D.dtx); text(F18, b, 16, 158, TXT, CARD); text(F13, "sent", 146, 162, AMBER, CARD, TR_DATUM); }
  if (!isnan(D.drx)) { snprintf(b, 32, "%.1f GB", D.drx); text(F18, b, 16, 184, TXT, CARD); text(F13, "received", 146, 188, BLUE, CARD, TR_DATUM); }
  if (!isnan(D.dns)) { snprintf(b, 32, "DNS %.1f lookups/s", D.dns); text(F13, b, 16, 208, DIM, CARD); }

  card(160, 132, 154, 96);
  text(F13, "Sending the most", 170, 138, DIM, CARD);
  int y = 160;
  if (!isnan(D.ttx) && D.ttx > 0.05) { text(F13B, "torrents", 170, y, GREEN, CARD); snprintf(b, 32, "%.1f", D.ttx); text(F13B, b, 304, y, TXT, CARD, TR_DATUM); y += 20; }
  for (int i = 0; i < D.trTxN && y < 216; i++) {
    if (!strcmp(D.trTx[i].n, "gluetun")) continue;
    char n[20]; strlcpy(n, D.trTx[i].n, 20); fitText(F13, n, 96);
    text(F13, n, 170, y, TXT, CARD);
    snprintf(b, 32, "%.2f", D.trTx[i].v); text(F13B, b, 304, y, DIM, CARD, TR_DATUM); y += 20;
  }
}

// ---------------- PI-HOLE ----------------
void needCred(const char* what) {
  card(20, 70, 280, 100);
  text(F18, "Not connected yet", 160, 92, TXT, CARD, TC_DATUM);
  text(F13, what, 160, 124, DIM, CARD, TC_DATUM);
}
void pagePihole() {
  if (!D.pOk) { needCred(strcmp(D.pErr, "no password") == 0 ? "add PIHOLE_PW to cyd-feed .env" : "Pi-hole API error"); return; }
  char b[32];
  card(6, 30, 150, 112);
  ring(81, 90, 44, 9, D.pPct / 100, PINK, CARD);
  snprintf(b, 32, "%.0f%%", D.pPct); text(F26, b, 81, 76, TXT, CARD, TC_DATUM);
  text(F13, "blocked", 81, 104, DIM, CARD, TC_DATUM);
  fmtBig(D.pB, b, 32); strcat(b, " ads/trackers"); text(F13, b, 81, 124, DIM, CARD, TC_DATUM);

  card(160, 30, 154, 54);
  text(F13, "Queries today", 170, 36, DIM, CARD);
  fmtBig(D.pQ, b, 32); text(F26, b, 170, 50, TXT, CARD);
  card(160, 88, 154, 54, D.pNew ? RGB(64, 46, 14) : CARD);
  uint16_t cb = D.pNew ? RGB(64, 46, 14) : CARD;
  text(F13, "Devices active (1h)", 170, 94, DIM, cb);
  snprintf(b, 32, "%d", D.pOn); text(F26, b, 170, 108, TXT, cb);
  snprintf(b, 32, "of %d known", D.pKnown); text(F13, b, 304, 116, DIM, cb, TR_DATUM);

  card(6, 146, 308, 82);
  int y = 152;
  if (D.pNew) {
    snprintf(b, 32, "%d new device%s today", D.pNew, D.pNew > 1 ? "s" : "");
    text(F13B, b, 16, y, AMBER, CARD); y += 18;
    for (int i = 0; i < D.pNewlN && i < 1; i++) { char n[36]; strlcpy(n, D.pNewl[i].n, 36); fitText(F13, n, 280); text(F13, n, 28, y, TXT, CARD); y += 18; }
  }
  if (D.pTbN) { char n[36]; strlcpy(n, D.pTb[0].n, 36); fitText(F13B, n, 190); text(F13, "Top blocked", 16, y, DIM, CARD); text(F13B, n, 304, y, PINK, CARD, TR_DATUM); y += 18; }
  if (D.pTcN && y < 210) { char n[36]; strlcpy(n, D.pTc[0].n, 36); fitText(F13B, n, 190); text(F13, "Busiest device", 16, y, DIM, CARD); text(F13B, n, 304, y, TXT, CARD, TR_DATUM); y += 18; }
  if (y < 210) { fmtBig(D.pGrav, b, 32); char l[40]; snprintf(l, 40, "%s domains, updated %dh ago", b, D.pGage); text(F13, "Blocklist", 16, y, DIM, CARD); text(F13, l, 304, y, D.pGage > 192 ? AMBER : DIM, CARD, TR_DATUM); }
}

// ---------------- TORRENTS ----------------
void pageTorrents() {
  if (!D.qOk) { needCred(strcmp(D.qErr, "no login") == 0 ? "add QBIT_USER / QBIT_PASS to .env" : "qBittorrent API error"); return; }
  char b[32];
  card(6, 30, 150, 70);
  arrow(16, 39, true, GREEN, CARD); text(F13B, "Uploading", 30, 36, GREEN, CARD);
  snprintf(b, 32, "%.1f", D.qUl); text(F26, b, 16, 54, TXT, CARD); text(F13, "Mbps", 146, 64, DIM, CARD, TR_DATUM);
  card(160, 30, 154, 70);
  arrow(170, 39, false, BLUE, CARD); text(F13B, "Downloading", 184, 36, BLUE, CARD);
  snprintf(b, 32, "%.1f", D.qDl); text(F26, b, 170, 54, TXT, CARD); text(F13, "Mbps", 304, 64, DIM, CARD, TR_DATUM);

  const char* lab[4] = {"Seeding", "Downloads", "Stalled", "Errors"};
  int val[4] = {D.qSeed, D.qDlN, D.qStall, D.qErrN};
  uint16_t col[4] = {GREEN, BLUE, AMBER, RED};
  for (int i = 0; i < 4; i++) {
    int x = 6 + i * 78;
    card(x, 104, 74, 46, CARD, 9);
    snprintf(b, 32, "%d", val[i]); text(F18, b, x + 37, 108, val[i] ? col[i] : FAINT, CARD, TC_DATUM);
    text(F13, lab[i], x + 37, 130, DIM, CARD, TC_DATUM);
  }
  card(6, 154, 308, 74);
  bool vpnOk = strcmp(D.qConn, "connected") == 0;
  text(F13, "VPN port", 16, 160, DIM, CARD); text(F13B, vpnOk ? "open" : D.qConn, 100, 160, vpnOk ? GREEN : AMBER, CARD);
  if (!isnan(D.qRatio)) { snprintf(b, 32, "ratio %.2f  ·  %.1f TB up", D.qRatio, D.qTul); text(F13, b, 304, 160, DIM, CARD, TR_DATUM); }
  int y = 182;
  if (D.qAN == 0) text(F13, "nothing active right now", 16, y, FAINT, CARD);
  for (int i = 0; i < D.qAN && i < 2; i++) {
    char n[36]; strlcpy(n, D.qA[i].n, 36); fitText(F13, n, 210);
    text(F13, n, 16, y, TXT, CARD);
    bool upd = D.qA[i].v >= D.qA[i].v2;
    snprintf(b, 32, "%.1f", max(D.qA[i].v, D.qA[i].v2));
    text(F13B, b, 304, y, upd ? GREEN : BLUE, CARD, TR_DATUM); arrow(292 - tw(F13B, b), y + 3, upd, upd ? GREEN : BLUE, CARD); y += 20;
  }
}

// ---------------- JELLYFIN ----------------
void pageMedia() {
  if (!D.jOk) { needCred("Jellyfin API error"); return; }
  char b[40];
  int y = 30;
  if (D.sN == 0) {
    card(6, y, 308, 40);
    text(F18, "Nothing playing", 16, y + 10, DIM, CARD);
    y += 44;
  }
  for (int i = 0; i < D.sN && i < 2; i++) {
    Session& s = D.s[i];
    uint16_t ac = s.tc ? AMBER : GREEN;
    card(6, y, 308, 62);
    pill(14, y + 10, 4, 42, PURPLE, CARD);
    char t[44]; strlcpy(t, s.t, 44); fitText(F18, t, 200);
    text(F18, t, 26, y + 6, TXT, CARD);
    snprintf(b, 40, "%s%s", s.u, s.p ? "  · paused" : ""); text(F13, b, 26, y + 28, DIM, CARD);
    const char* st = s.tc ? "TRANSCODE" : "DIRECT";
    int pw = tw(F13B, st) + 14; pill(304 - pw, y + 8, pw, 18, dimmed(ac, 70), CARD); text(F13B, st, 304 - pw / 2, y + 10, ac, dimmed(ac, 70), TC_DATUM);
    if (s.tc) { snprintf(b, 40, "%s %.0fM", s.why[0] ? s.why : "", s.br); char bb[40]; strlcpy(bb, b, 40); fitText(F13, bb, 100); text(F13, bb, 304, y + 28, AMBER, CARD, TR_DATUM); }
    bar(26, y + 48, 278, 5, s.pr, PURPLE, CARD);
    y += 66;
  }
  // library
  int lh = 226 - y;
  if (lh < 40) return;
  card(6, y, 308, lh);
  const char* k[4] = {"Movies", "Shows", "Episodes", "Songs"}; int v[4] = {D.jMov, D.jSer, D.jEp, D.jSong};
  for (int i = 0; i < 4; i++) {
    int x = 16 + i * 74;
    fmtBig(v[i], b, 40); text(F18, b, x, y + 6, TXT, CARD); text(F13, k[i], x, y + 28, DIM, CARD);
  }
  int yy = y + 50;
  if (yy + 18 < 226) text(F13, "Recently added", 16, yy, DIM, CARD), yy += 18;
  for (int i = 0; i < D.jLatN && yy + 16 < 228; i++) {
    char n[36]; strlcpy(n, D.jLat[i].n, 36); fitText(F13B, n, 230); text(F13B, n, 16, yy, TXT, CARD);
    fmtAgo(D.jLatT[i], b, 40); text(F13, b, 304, yy, DIM, CARD, TR_DATUM); yy += 18;
  }
}

// ---------------- HOME ASSISTANT ----------------
void pageHome() {
  if (!D.haOk) { needCred(strcmp(D.haErr, "no token") == 0 ? "add HA_TOKEN to cyd-feed .env" : "Home Assistant API error"); return; }
  char b[32];
  int n = D.togN;
  for (int i = 0; i < n && i < 4; i++) {
    auto& t = D.tog[i];
    int w = n == 1 ? 308 : 152, x = 6 + (i % 2) * 156, y = 30 + (i / 2) * 84;
    uint16_t cb = t.on ? RGB(72, 56, 16) : CARD;
    card(x, y, w, 80, cb, 12);
    bulb(x + 26, y + 28, t.on, cb);
    char nm[20]; strlcpy(nm, t.n, 20);
    int nf = tw(F18, nm) <= w - 56 ? F18 : F13B; fitText(nf, nm, w - 56);
    text(nf, nm, x + 46, nf == F18 ? y + 12 : y + 15, TXT, cb);
    text(F13B, t.on ? "ON" : "off", x + 46, y + 36, t.on ? YELLOW : DIM, cb);
    if (t.on && t.br) { snprintf(b, 32, "%d%%", t.br); text(F13, b, x + w - 12, y + 36, DIM, cb, TR_DATUM); bar(x + 14, y + 62, w - 28, 5, t.br / 100.0, YELLOW, cb); }
    else text(F13, "tap to toggle", x + 14, y + 58, FAINT, cb);
    addTarget(x, y, w, 80, 200 + i);
  }
  int y = 30 + ((n + 1) / 2) * 84;
  if (y > 200) return;
  card(6, y, 308, 226 - y);
  struct { const char* k; int v; uint16_t c; } f[4] = {{"Lights on", D.haLon, YELLOW}, {"Updates", D.haUpd, D.haUpd ? AMBER : DIM},
                                                        {"Offline", D.haUnav, D.haUnav ? AMBER : DIM}, {"Autos", D.haAuto, DIM}};
  for (int i = 0; i < 4; i++) {
    int x = 16 + i * 74;
    snprintf(b, 32, "%d", f[i].v); text(F18, b, x, y + 8, f[i].c == DIM ? TXT : f[i].c, CARD); text(F13, f[i].k, x, y + 30, DIM, CARD);
  }
  int yy = y + 52;
  for (int i = 0; i < D.pinN && yy + 16 < 228; i++) { text(F13, D.pins[i].n, 16, yy, DIM, CARD); text(F13B, D.pinV[i], 304, yy, TXT, CARD, TR_DATUM); yy += 18; }
}

// ---------------- DOMAINS ----------------
void pageDomains() {
  if (!D.dOk) { needCred("Caddy metrics unavailable"); return; }
  char b[32];
  card(6, 30, 308, 44);
  fmtBig(isnan(D.wday) ? 0 : D.wday, b, 32); text(F26, b, 16, 36, TXT, CARD);
  text(F13, "requests today", 16 + tw(F26, b) + 8, 48, DIM, CARD);
  bool err = !isnan(D.w5xx) && D.w5xx > 0.5;
  snprintf(b, 32, err ? "%.0f errors/min" : "no errors", D.w5xx); text(F13B, b, 304, 40, err ? RED : GREEN, CARD, TR_DATUM);
  if (!isnan(D.wp95)) { snprintf(b, 32, "p95 %.0f ms", D.wp95); text(F13, b, 304, 56, DIM, CARD, TR_DATUM); }

  card(6, 78, 308, 120);
  float mx = 1; for (int i = 0; i < D.dHN; i++) mx = max(mx, D.dH[i].v);
  for (int i = 0; i < D.dHN && i < 6; i++) {
    int y = 84 + i * 19;
    char n[20]; strlcpy(n, D.dH[i].n, 20); fitText(F13, n, 92);
    text(F13, n, 16, y, TXT, CARD);
    bar(112, y + 5, 130, 6, D.dH[i].v / mx, D.dH[i].v2 > 0.1 ? RED : LIME, CARD);
    fmtBig(D.dH[i].v, b, 32); text(F13B, b, 304, y, DIM, CARD, TR_DATUM);
  }
  card(6, 202, 308, 26, CARD, 8);
  text(F13, "Certs", 16, 207, DIM, CARD);
  int x = 62;
  for (int i = 0; i < D.certN; i++) {
    char n[36]; if (isnan(D.certs[i].v)) snprintf(n, 36, "%s ?", D.certs[i].n); else snprintf(n, 36, "%s %.0fd", D.certs[i].n, D.certs[i].v);
    uint16_t c = isnan(D.certs[i].v) ? DIM : D.certs[i].v < 10 ? RED : D.certs[i].v < 21 ? AMBER : GREEN;
    text(F13B, n, x, 207, c, CARD); x += tw(F13B, n) + 12;
  }
}

// ---------------- ALERTS ----------------
void wrap(const char* txt, int f, int x, int y, int w, int maxLines, uint16_t col, uint16_t bg, int lh) {
  char line[96] = "", word[64]; const char* p = txt; int lines = 0;
  useFont(f);
  while (*p && lines < maxLines) {
    int wl = 0; bool nl = false;
    while (*p == ' ') p++;
    while (*p && *p != ' ' && *p != '\n' && wl < 63) word[wl++] = *p++;
    word[wl] = 0; if (*p == '\n') { nl = true; p++; }
    char trial[160]; snprintf(trial, 160, "%s%s%s", line, line[0] ? " " : "", word);
    if (tw(f, trial) > w && line[0]) { text(f, line, x, y, col, bg); y += lh; lines++; strlcpy(line, word, 96); }
    else strlcpy(line, trial, 96);
    if (nl && lines < maxLines) { text(f, line, x, y, col, bg); y += lh; lines++; line[0] = 0; }
  }
  if (line[0] && lines < maxLines) text(f, line, x, y, col, bg);
}
void pageAlerts() {
  if (!D.aOk) { needCred("ntfy unavailable"); return; }
  if (D.aN == 0) { card(20, 80, 280, 80); text(F18, "All quiet", 160, 100, GREEN, CARD, TC_DATUM); text(F13, "no alerts in the last 24 hours", 160, 128, DIM, CARD, TC_DATUM); return; }
  char b[40], ago[12];
  uint16_t pc = D.aP >= 4 ? prioCol(D.aP) : ORANGE;
  card(6, 30, 308, 108);
  pill(14, 40, 4, 88, pc, CARD);
  char t[64]; strlcpy(t, D.aTitle[0] ? D.aTitle : "(no title)", 64); fitText(F18, t, 236);
  text(F18, t, 26, 36, TXT, CARD);
  fmtAgo(D.aT, ago, 12); text(F13B, ago, 304, 40, pc, CARD, TR_DATUM);
  wrap(D.aMsg, F13, 26, 62, 278, 4, DIM, CARD, 17);
  snprintf(b, 40, "Earlier  ·  %d today, %d important", D.aN, D.aHi);
  text(F13, b, 10, 142, DIM, BG);
  int y = 160;
  for (int i = 1; i < D.rN && y < 222; i++) {
    card(6, y, 308, 21, CARD, 7);
    dot(16, y + 10, 3, prioCol(D.r[i].p) == DIM ? FAINT : prioCol(D.r[i].p), CARD);
    char tt[46]; strlcpy(tt, D.r[i].title, 46); fitText(F13, tt, 240);
    text(F13, tt, 26, y + 3, TXT, CARD);
    fmtAgo(D.r[i].t, ago, 12); text(F13, ago, 304, y + 3, DIM, CARD, TR_DATUM);
    y += 23;
  }
}

// ---------------- WEATHER ----------------
void pageWeather() {
  if (!D.wOk) { needCred("weather unavailable"); return; }
  char b[32];
  card(6, 30, 308, 104);
  wxIcon(52, 80, 64, D.wC, D.wDay, CARD);
  snprintf(b, 32, "%d°", D.wT); text(F44, b, 100, 40, TXT, CARD);
  text(F18, wxText(D.wC), 100, 92, TXT, CARD);
  snprintf(b, 32, "feels %d°", D.wFeel); text(F13, b, 100, 114, DIM, CARD);
  snprintf(b, 32, "H %d°  L %d°", D.wHi, D.wLo); text(F13B, b, 304, 40, TXT, CARD, TR_DATUM);
  snprintf(b, 32, "rain %d%%", D.wPop); text(F13, b, 304, 60, D.wPop >= 50 ? BLUE : DIM, CARD, TR_DATUM);
  snprintf(b, 32, "wind %d mph", D.wWind); text(F13, b, 304, 78, DIM, CARD, TR_DATUM);
  snprintf(b, 32, "humidity %d%%", D.wHum); text(F13, b, 304, 96, DIM, CARD, TR_DATUM);
  snprintf(b, 32, "sun %s - %s", D.wRise, D.wSet); text(F13, b, 304, 114, DIM, CARD, TR_DATUM);

  card(6, 138, 308, 62);
  for (int i = 0; i < D.hrsN; i++) {
    int x = 37 + i * 62;
    int h12 = D.hrs[i].h % 12 == 0 ? 12 : D.hrs[i].h % 12;
    if (D.hrs[i].p >= 30) snprintf(b, 32, "%d%s %d%%", h12, D.hrs[i].h < 12 ? "a" : "p", D.hrs[i].p); else snprintf(b, 32, "%d%s", h12, D.hrs[i].h < 12 ? "a" : "p");
    text(F13, b, x, 142, D.hrs[i].p >= 30 ? BLUE : DIM, CARD, TC_DATUM);
    wxIcon(x, 166, 20, D.hrs[i].c, D.hrs[i].h >= 7 && D.hrs[i].h < 17, CARD);
    snprintf(b, 32, "%d°", D.hrs[i].t); text(F13B, b, x, 180, TXT, CARD, TC_DATUM);
  }
  card(6, 204, 308, 24, CARD, 8);
  text(F13, "Tomorrow", 16, 208, DIM, CARD);
  snprintf(b, 32, "%s  %d° / %d°", wxText(D.wTmC), D.wTmHi, D.wTmLo); text(F13B, b, 304, 208, TXT, CARD, TR_DATUM);
}

void render() {
  tgtN = 0;
  spr.fillSprite(BG);
  switch (page) {
    case P_OVER: pageOverview(); break; case P_SVC: pageServices(); break; case P_SRV: pageServer(); break;
    case P_STO: pageStorage(); break; case P_MS: pageMothership(); break; case P_MS2: pageMothership2(); break; case P_NET: pageNetwork(); break; case P_PH: pagePihole(); break;
    case P_TOR: pageTorrents(); break; case P_MED: pageMedia(); break; case P_HOME: pageHome(); break;
    case P_DOM: pageDomains(); break; case P_ALR: pageAlerts(); break; case P_WX: pageWeather(); break;
  }
  header();
  spr.pushSprite(0, 0);
}

// ---------------- HA toggle ----------------
void haToggle(int i) {
  if (i >= D.togN) return;
  D.tog[i].on = !D.tog[i].on;  // optimistic
  render();
  HTTPClient http; http.setTimeout(5000);
  String u = feedUrl; u.replace("/cyd", "/ha/toggle?e=" + String(D.tog[i].e));
  http.begin(u); http.POST(""); http.end();
  delay(400); poll(); render();
}

// ---------------- touch ----------------
bool rawTouch(uint16_t& rx, uint16_t& ry) {
  if (tft.getTouchRawZ() < 400) return false;
  tft.getTouchRaw(&rx, &ry);
  return true;
}
bool readTouch(int& x, int& y) {
  uint16_t rx, ry;
  if (!rawTouch(rx, ry)) return false;
  int a = calSwap ? ry : rx, b = calSwap ? rx : ry;
  if (calOk) { x = constrain(20 + (long)(a - calAx0) * 280 / (calAx1 - calAx0), 0, 319); y = constrain(20 + (long)(b - calAy0) * 200 / (calAy1 - calAy0), 0, 239); }
  else { x = map(constrain(a, 200, 3800), 200, 3800, 0, 320); y = map(constrain(b, 300, 3700), 300, 3700, 0, 240); }
  static unsigned long lastRec = 0;
  if (millis() - lastRec > 300) { lastRec = millis(); if (tapN == 8) { memmove(taps, taps + 1, sizeof(RawTap) * 7); tapN--; } taps[tapN++] = {rx, ry, x, y}; }
  return true;
}
bool calPoint(int sx, int sy, const char* step, long& ox, long& oy) {
  tft.fillScreen(TFT_BLACK); tft.setTextDatum(MC_DATUM); tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Touch calibration", 160, 100, 4); tft.setTextColor(0x8410, TFT_BLACK);
  tft.drawString(step, 160, 132, 2); tft.drawString("tap the centre of the cross", 160, 150, 2);
  tft.drawFastHLine(sx - 12, sy, 25, TFT_YELLOW); tft.drawFastVLine(sx, sy - 12, 25, TFT_YELLOW); tft.drawCircle(sx, sy, 6, TFT_YELLOW);
  uint16_t rx, ry; unsigned long t0 = millis();
  while (rawTouch(rx, ry)) { delay(10); if (millis() - t0 > 20000) return false; }
  delay(150);
  while (!rawTouch(rx, ry)) { delay(10); if (millis() - t0 > 60000) return false; }
  long sxs = 0, sys = 0; int n = 0; unsigned long p0 = millis();
  while (millis() - p0 < 400) { if (rawTouch(rx, ry)) { sxs += rx; sys += ry; n++; } delay(10); }
  while (rawTouch(rx, ry)) delay(10);
  if (n < 5) return false;
  ox = sxs / n; oy = sys / n; tft.fillCircle(sx, sy, 8, TFT_GREEN); delay(300); return true;
}
void runCalibration() {
  long x1, y1, x2, y2, x3, y3;
  if (!calPoint(20, 20, "1 of 3: top left", x1, y1) || !calPoint(300, 20, "2 of 3: top right", x2, y2) || !calPoint(20, 220, "3 of 3: bottom left", x3, y3)) {
    tft.fillScreen(TFT_BLACK); tft.drawString("Calibration cancelled", 160, 120, 4); delay(1500); return;
  }
  bool swap = labs(y2 - y1) > labs(x2 - x1);
  long ax0 = swap ? y1 : x1, ax1 = swap ? y2 : x2, ay0 = swap ? x1 : y1, ay1 = swap ? x3 : y3;
  if (labs(ax1 - ax0) < 500 || labs(ay1 - ay0) < 500) { tft.fillScreen(TFT_BLACK); tft.drawString("Calibration failed - retry", 160, 120, 4); delay(2000); return; }
  calSwap = swap; calAx0 = ax0; calAx1 = ax1; calAy0 = ay0; calAy1 = ay1; calOk = true;
  prefs.putBool("swap", calSwap); prefs.putBool("calok", true);
  prefs.putInt("ax0", calAx0); prefs.putInt("ax1", calAx1); prefs.putInt("ay0", calAy0); prefs.putInt("ay1", calAy1);
  tft.fillScreen(TFT_BLACK); tft.setTextColor(TFT_GREEN, TFT_BLACK); tft.drawString("Calibrated", 160, 120, 4); delay(1000);
}

bool touchDown = false, longFired = false; unsigned long touchStart = 0; int touchX = 0, touchY = 0;
void goPage(int p) { page = (p + NPAGES) % NPAGES; if (page == P_OVER) page = 0; svcCat = -1; }
void onTap(int x, int y) {
  // header: back (services detail -> services, otherwise -> overview)
  if (y < 28 && page != P_OVER) { if (page == P_SVC && svcCat >= 0) svcCat = -1; else page = P_OVER; return; }
  for (int i = 0; i < tgtN; i++) {
    Target& t = tgt[i];
    if (x >= t.x && x < t.x + t.w && y >= t.y && y < t.y + t.h) {
      if (t.id < 100) { page = t.id; svcCat = -1; }
      else if (t.id < 200) { svcCat = t.id - 100; svcN = 0; render(); fetchGroupNames(svcCat); }
      else haToggle(t.id - 200);
      return;
    }
  }
  if (page == P_OVER) return;
  bool hasButtons = tgtN > 0;
  if (hasButtons && y < 212) return;  // pages with buttons: only bottom strip pages
  int nx = x < (hasButtons ? 160 : 107) ? -1 : x > (hasButtons ? 160 : 213) ? 1 : 0;
  if (nx == 0) { page = P_OVER; return; }
  int p = page + nx; if (p < 1) p = NPAGES - 1; if (p >= NPAGES) p = 1;
  page = p; svcCat = -1;
}
void handleTouch() {
  int tx, ty;
  if (readTouch(tx, ty)) {
    if (!touchDown) { touchDown = true; touchStart = millis(); longFired = false; touchX = tx; touchY = ty; }
    if (!longFired && millis() - touchStart > 1500) { longFired = true; blOn = !blOn; ledcWrite(PIN_BL, blOn ? blLevel : 0); }
    return;
  }
  if (!touchDown) return;
  touchDown = false; lastTouchMs = millis();
  if (longFired || millis() - touchStart < 40) return;
  if (!blOn) { blOn = true; ledcWrite(PIN_BL, blLevel); return; }
  if (alarmOn) { alarmOn = false; render(); return; }
  onTap(touchX, touchY);
  render();
}

void updateBacklight() {
  struct tm ti; uint8_t l = 255;
  if (getLocalTime(&ti, 0)) l = (ti.tm_hour >= NIGHT_START || ti.tm_hour < NIGHT_END) ? NIGHT_BL : 255;
  if (alarmOn) { l = 255; blOn = true; }
  if (l != blLevel || alarmOn) { blLevel = l; if (blOn) ledcWrite(PIN_BL, blLevel); }
}

// ---------------- web ----------------
void handleScreen() {
  const int W = 320, H = 240, rb = W * 3;
  const uint32_t off = 54, size = off + rb * H;
  uint8_t hdr[54] = {0};
  auto le32 = [&](int o, uint32_t v) { hdr[o] = v; hdr[o + 1] = v >> 8; hdr[o + 2] = v >> 16; hdr[o + 3] = v >> 24; };
  hdr[0] = 'B'; hdr[1] = 'M'; le32(2, size); le32(10, off); le32(14, 40); le32(18, W); le32(22, H); hdr[26] = 1; hdr[28] = 24; le32(34, rb * H);
  web.setContentLength(size); web.send(200, "image/bmp", ""); web.sendContent((const char*)hdr, 54);
  static uint8_t buf[960 * 4];
  for (int y0 = H - 1; y0 >= 0; y0 -= 4) {
    int n = 0;
    for (int y = y0; y > y0 - 4 && y >= 0; y--)
      for (int x = 0; x < W; x++) { uint16_t c = spr.readPixel(x, y); buf[n++] = (c & 0x1F) << 3; buf[n++] = ((c >> 5) & 0x3F) << 2; buf[n++] = (c >> 11) << 3; }
    web.sendContent((const char*)buf, n);
  }
}
void handleInfo() {
  char b[300];
  snprintf(b, sizeof b, FW_NAME " v" FW_VER " launcher=%d\nuptime_s=%lu\nreset_reason=%d\nfree_heap=%u\nmin_free_heap=%u\nfree_psram=%u\nrssi=%d\nfeed_fail=%d\npage=%d\n",
           (int)underLauncher(), millis() / 1000, (int)esp_reset_reason(), ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getFreePsram(), WiFi.RSSI(), failCount, page);
  web.send(200, "text/plain", b);
}
void handleTouchLog() {
  String s = "calok=" + String(calOk) + " swap=" + String(calSwap) + " ax=" + String(calAx0) + ".." + String(calAx1) + " ay=" + String(calAy0) + ".." + String(calAy1) + "\n";
  for (int i = 0; i < tapN; i++) s += "raw " + String(taps[i].rx) + "," + String(taps[i].ry) + " -> " + String(taps[i].x) + "," + String(taps[i].y) + "\n";
  web.send(200, "text/plain", s);
}
void handleCal() {
  if (web.hasArg("run")) calRequest = true;
  if (web.hasArg("page")) { page = constrain(web.arg("page").toInt(), 0, NPAGES - 1); svcCat = web.hasArg("cat") ? web.arg("cat").toInt() : -1; if (svcCat >= 0) fetchGroupNames(svcCat); lastTouchMs = millis(); render(); }
  handleTouchLog();
}

// ---------------- OTA (POST /update, header X-Token) ----------------
bool otaAuthed = false, otaOk = false;
// Under bmorcelli Launcher (Launcher lives in a "test" app partition), the next OTA slot may hold another
// installed firmware (e.g. Marauder) - never self-update there; update through Launcher's WebUI instead.
bool underLauncher() { return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_TEST, NULL) != NULL; }
void otaUpload() {
  HTTPUpload& up = web.upload();
  if (up.status == UPLOAD_FILE_START) {
    otaAuthed = strlen(OTA_TOKEN) > 0 && web.header("X-Token") == OTA_TOKEN && !underLauncher(); otaOk = false;
    if (!otaAuthed) return;
    splash("Updating...", "do not unplug");
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) otaAuthed = false;
  } else if (up.status == UPLOAD_FILE_WRITE && otaAuthed) {
    if (Update.write(up.buf, up.currentSize) != up.currentSize) otaAuthed = false;
  } else if (up.status == UPLOAD_FILE_END && otaAuthed) {
    otaOk = Update.end(true);
  } else if (up.status == UPLOAD_FILE_ABORTED) { Update.abort(); otaAuthed = false; }
}
void otaDone() {
  if (underLauncher()) { web.send(409, "text/plain", "running under Launcher: install via Launcher WebUI\n"); return; }
  if (!otaAuthed) { web.send(403, "text/plain", "denied\n"); return; }
  web.send(otaOk ? 200 : 500, "text/plain", otaOk ? "ok, rebooting\n" : "update failed\n");
  if (otaOk) { delay(300); ESP.restart(); } else render();
}

// ---------------- setup / loop ----------------
void splash(const char* l1, const char* l2) {
  tft.fillScreen(TFT_BLACK); tft.setTextDatum(MC_DATUM); tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(l1, 160, 100, 4); tft.setTextColor(0x8410, TFT_BLACK); tft.drawString(l2, 160, 135, 2);
}
void setup() {
  Serial.begin(115200);
  ledcAttach(PIN_BL, 5000, 8); ledcWrite(PIN_BL, 255);
  tft.init(); tft.setRotation(1); tft.fillScreen(TFT_BLACK);
  spr.setColorDepth(16);
  if (!spr.createSprite(320, 240)) { splash("Frame buffer alloc failed", ""); while (1) delay(1000); }

  prefs.begin("cyd", false);
  feedUrl = prefs.getString("feed", feedUrl);
  calSwap = prefs.getBool("swap", false); calOk = prefs.getBool("calok", false);
  calAx0 = prefs.getInt("ax0", 200); calAx1 = prefs.getInt("ax1", 3800); calAy0 = prefs.getInt("ay0", 300); calAy1 = prefs.getInt("ay1", 3700);

  splash(FW_NAME, "v" FW_VER "  -  hold screen for Wi-Fi setup");
  bool forcePortal = false; unsigned long t0 = millis(); int dx, dy;
  while (millis() - t0 < 1500) { if (readTouch(dx, dy)) { forcePortal = true; break; } delay(20); }
  tapN = 0;
  if (feedUrl.length() < 8) forcePortal = true;  // no feed configured yet

  WiFiManager wm;
  char urlBuf[96]; strlcpy(urlBuf, feedUrl.c_str(), 96);
  WiFiManagerParameter pUrl("feed", "Feed URL", urlBuf, 95);
  wm.addParameter(&pUrl); wm.setConfigPortalTimeout(300); wm.setConnectTimeout(20);
  bool saved = false;
  wm.setSaveParamsCallback([&]() { saved = true; }); wm.setSaveConfigCallback([&]() { saved = true; });
  wm.setAPCallback([](WiFiManager*) { splash("Join Wi-Fi: LabDeck", "then open 192.168.4.1"); });
  bool ok = false;
  if (!forcePortal && strlen(WIFI_SSID) > 0) {
    splash("Connecting...", WIFI_SSID);
    WiFi.mode(WIFI_STA); WiFi.setHostname("labdeck"); WiFi.begin(WIFI_SSID, WIFI_PASS);
    unsigned long w0 = millis(); while (WiFi.status() != WL_CONNECTED && millis() - w0 < 30000) delay(250);
    ok = WiFi.status() == WL_CONNECTED;
  }
  if (!ok) { if (forcePortal) ok = wm.startConfigPortal("LabDeck"); else { splash("Connecting...", ""); ok = wm.autoConnect("LabDeck"); } }
  if (saved && strlen(pUrl.getValue()) > 8) { feedUrl = pUrl.getValue(); prefs.putString("feed", feedUrl); }
  if (!ok) { splash("Wi-Fi failed", "restarting"); delay(3000); ESP.restart(); }
  WiFi.setSleep(false);

  web.on("/screen.bmp", handleScreen); web.on("/touch", handleTouchLog); web.on("/cal", handleCal); web.on("/info", handleInfo);
  const char* hk[] = {"X-Token"}; web.collectHeaders(hk, 1);
  web.on("/update", HTTP_POST, otaDone, otaUpload);
  web.begin();
  configTzTime(TZ_INFO, "pool.ntp.org", "time.google.com");
  splash("Connected", WiFi.localIP().toString().c_str()); delay(500);
  if (!calOk) runCalibration();
  poll(); lastPoll = millis(); render();
}
void loop() {
  web.handleClient();
  if (calRequest) { calRequest = false; runCalibration(); render(); }
  handleTouch();
  unsigned long now = millis();
  if (page != P_OVER && !alarmOn && lastTouchMs && now - lastTouchMs > IDLE_HOME_MS) { page = P_OVER; svcCat = -1; lastTouchMs = 0; render(); }
  if (now - lastPoll >= POLL_MS) { lastPoll = now; poll(); updateBacklight(); if (!touchDown) render(); lastDraw = now; }
  if (now - lastDraw >= 30000) { render(); lastDraw = now; }
  static unsigned long lastRecon = 0;
  if (WiFi.status() != WL_CONNECTED && now - lastRecon > 30000) { lastRecon = now; WiFi.reconnect(); }
  delay(10);
}

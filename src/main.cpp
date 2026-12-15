// Mac Monitor: shows live stats from a Mac on the board's screen.
// Board: JC3248W535 (ESP32-S3, 3.5" 320x480 AXS15231B QSPI + capacitive touch)
// Data: the Mac Buddy app (app/) or mac/mac_monitor.py sends one JSON line per second over the USB cable.
// No Wi-Fi is used. The screen dims when the Mac stops sending; tap it to wake.
// Tap a card (CPU / GPU / Memory / Network) for its detail page; tap a detail page to go back.
// Swipe left/right to move between the main pages chosen in the Mac app's Settings.
// On the Weather page, tap another city at the bottom to show it. On Stocks, tap a symbol for its chart.
// On Now Playing, the buttons control Apple Music / Spotify on the Mac.
// Tap the Mac name at the top for "About This Mac".

#include <Arduino.h>
#include <WiFi.h>
#include <Wire.h>
#include <time.h>
#include <U8g2lib.h>  // fonts (must come before Arduino_GFX)
#include <Arduino_GFX_Library.h>
#include "mac.h"
#include "ble.h"


// ---- Pins (JC3248W535) ----
#define LCD_CS   45
#define LCD_SCK  47
#define LCD_D0   21
#define LCD_D1   48
#define LCD_D2   40
#define LCD_D3   39
#define LCD_BL   1
#define TP_SDA   4
#define TP_SCL   8
#define TP_ADDR  0x3B

#define W 320
#define H 480

#define DIM       8   // % when the Mac has been silent a while
#define DIM_AFTER 60000UL
#define WAKE_FOR  30000UL

Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCK, LCD_D0, LCD_D1, LCD_D2, LCD_D3);
Arduino_GFX *panel = new Arduino_AXS15231B(bus, GFX_NOT_DEFINED, 0, false, W, H);
Arduino_Canvas *gfx = new Arduino_Canvas(W, H, panel, 0, 0, 0);

// ---- Theme ----
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
const uint16_t BG     = rgb(10, 14, 28);
const uint16_t CARD   = rgb(26, 34, 60);
const uint16_t GRID   = rgb(44, 56, 92);
const uint16_t TXT    = rgb(240, 244, 255);
const uint16_t MUTED  = rgb(140, 152, 185);
const uint16_t ACCENT = rgb(90, 170, 255);
const uint16_t C_UP   = rgb(255, 200, 40);  // upload, warnings
const uint16_t C_BAD  = rgb(240, 50, 50);
const uint16_t CPUC   = rgb(80, 210, 130);
const uint16_t RAMC   = rgb(175, 125, 255);
const uint16_t GPUC   = rgb(255, 140, 60);
const uint16_t CLAUDEC = rgb(217, 119, 87);
const uint16_t SUNC   = rgb(255, 196, 50);
const uint16_t CLOUDC = rgb(205, 214, 235);
const uint16_t CLOUDK = rgb(125, 138, 170);  // dark cloud
const uint16_t MOONC  = rgb(235, 232, 200);
const uint16_t RAINBAR = rgb(30, 62, 115);
const uint16_t UPC    = rgb(60, 200, 110);  // price up
const uint16_t DOWNC  = rgb(240, 80, 80);   // price down

const uint16_t LEVEL_COLOR[] = {CPUC, C_UP, C_BAD};
const uint16_t LEVEL_FILL[] = {rgb(24, 70, 50), rgb(90, 70, 20), rgb(90, 24, 24)};
static const char *LEVEL_NAME[] = {"NORMAL", "WARNING", "CRITICAL"};

// ---- Pages ----
enum Page { PG_OVERVIEW, PG_CPU, PG_GPU, PG_MEM, PG_NET, PG_CLAUDE, PG_INFO, PG_WEATHER, PG_STOCKS, PG_STOCK, PG_NOW, PG_CAL, PG_CLOCK, PG_WX };
Page page = PG_OVERVIEW;
bool shotActive = false;
bool launcher = false;  // the page grid (tap the page dots, or long-press a main page)  // a screenshot is being pulled: no data arrives meanwhile, so do not show "No signal"
bool live() { return macLive() || shotActive; }

// Main (swipe) pages, in the order set in the Mac app. Codes: 0 Mac stats, 1 Claude Code, 2 Weather, 3 Stocks,
// 4 Now Playing, 5 Calendar, 6 Clock.
Page lastMain = PG_OVERVIEW;  // where detail pages go back to
Page mainPage(uint8_t code) {
  return code == 1 ? PG_CLAUDE : code == 2 ? PG_WEATHER : code == 3 ? PG_STOCKS : code == 4 ? PG_NOW : code == 5 ? PG_CAL : code == 6 ? PG_CLOCK : PG_OVERVIEW;
}
bool isMain(Page p) {
  return p == PG_OVERVIEW || p == PG_CLAUDE || p == PG_WEATHER || p == PG_STOCKS || p == PG_NOW || p == PG_CAL || p == PG_CLOCK;
}
int mainCount() { return MAC.cfg.nPages ? MAC.cfg.nPages : 1; }
Page mainAt(int i) { return MAC.cfg.nPages ? mainPage(MAC.cfg.pages[i]) : PG_OVERVIEW; }
int mainIndex(Page p) {
  for (int i = 0; i < mainCount(); i++)
    if (mainAt(i) == p) return i;
  return -1;
}

// Overview card positions (also the tap targets)
#define CPU_Y 54
#define CPU_H 80
#define GPU_Y 138
#define GPU_H 80
#define MEM_Y 222
#define MEM_H 112
#define NET_Y 338
#define NET_H 64

// ---- Text ----
enum Align { LEFT, CENTER, RIGHT };

#define THAI_FONT u8g2_font_etl16thai_t

// Thai vowel and tone marks above/below a letter (U+0E31, U+0E34-0E3A, U+0E47-0E4E), 3 bytes in UTF-8.
// The font gives them a full 8 px advance but draws them inside the previous letter's cell, so
// they must be drawn at that letter's position and must not add width.
bool thaiMark(const char *p) {
  if ((uint8_t)p[0] != 0xE0 || (uint8_t)p[1] != 0xB8 && (uint8_t)p[1] != 0xB9) return false;
  int cp = 0x0E00 + (((uint8_t)p[1] & 0x03) << 6) + ((uint8_t)p[2] & 0x3F);
  return cp == 0x0E31 || (cp >= 0x0E34 && cp <= 0x0E3A) || (cp >= 0x0E47 && cp <= 0x0E4E);
}

// s without the Thai marks (into out), for measuring
const char *withoutMarks(const char *s, char *out, size_t n) {
  size_t o = 0;
  for (const char *p = s; *p && o + 1 < n;) {
    if (thaiMark(p)) {
      p += 3;
      continue;
    }
    out[o++] = *p++;
  }
  out[o] = 0;
  return out;
}

int16_t textWidth(const uint8_t *font, const char *s) {
  char plain[96];
  if (font == THAI_FONT) s = withoutMarks(s, plain, sizeof(plain));
  gfx->setFont(font);
  int16_t x1, y1;
  uint16_t w, h;
  gfx->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  return w;
}

// Left edge of the ink relative to the cursor (some glyphs start a few pixels right of it)
int16_t textLeft(const uint8_t *font, const char *s) {
  char plain[96];
  if (font == THAI_FONT) s = withoutMarks(s, plain, sizeof(plain));
  gfx->setFont(font);
  int16_t x1, y1;
  uint16_t w, h;
  gfx->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  return x1;
}

// y is the text baseline
void text(const uint8_t *font, uint16_t color, int x, int y, const char *s, Align a = LEFT) {
  if (a != LEFT) {
    int w = textWidth(font, s);
    x -= ((a == CENTER) ? w / 2 : w) + textLeft(font, s);
  }
  gfx->setFont(font);
  gfx->setTextColor(color);
  gfx->setCursor(x, y);
  if (font != THAI_FONT) {
    gfx->print(s);
    return;
  }
  // One character at a time; a mark goes back to the start of the letter before it
  int16_t baseX = x;
  for (const char *p = s; *p;) {
    int len = ((uint8_t)*p < 0x80) ? 1 : ((uint8_t)*p >= 0xF0) ? 4 : ((uint8_t)*p >= 0xE0) ? 3 : 2;
    char one[5] = {0};
    for (int i = 0; i < len && p[i]; i++) one[i] = p[i];
    if (thaiMark(p)) {
      int16_t after = gfx->getCursorX();
      gfx->setCursor(baseX, y);
      gfx->print(one);
      gfx->setCursor(after, y);
    } else {
      baseX = gfx->getCursorX();
      gfx->print(one);
    }
    p += len;
  }
}

static const char *WD3[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *WDAY[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *MONTH[] = {"January", "February", "March", "April", "May", "June",
                              "July", "August", "September", "October", "November", "December"};
static const char *MON3[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// ---- Drawing helpers ----
// Line graph of the newest `span` samples of a ring buffer (newest on the right), scaled to 0..maxV.
void graph(int x, int y, int w, int h, const float *hist, int span, float maxV, uint16_t c, uint16_t fill) {
  int n = min((int)MAC.count, span);
  if (n < 2 || maxV <= 0) return;
  for (int pass = fill ? 0 : 1; pass < 2; pass++) {  // area fill first, line on top
    int px = 0, py = 0;
    for (int i = 0; i < n; i++) {
      float v = hist[(MAC.head + MAC_HIST - n + i) % MAC_HIST];
      int gx = x + w - 1 - (n - 1 - i) * (w - 1) / (span - 1);
      int gy = y + h - 1 - (int)(constrain(v / maxV, 0.0f, 1.0f) * (h - 1));
      if (i && pass == 0) {
        gfx->fillTriangle(px, py, gx, gy, px, y + h - 1, fill);
        gfx->fillTriangle(gx, gy, gx, y + h - 1, px, y + h - 1, fill);
      } else if (i) {
        gfx->drawLine(px, py, gx, gy, c);
        gfx->drawLine(px, py - 1, gx, gy - 1, c);
      }
      px = gx;
      py = gy;
    }
  }
}

// Largest of the newest `span` samples
float histPeak(const float *hist, int span) {
  int n = min((int)MAC.count, span);
  float m = 0;
  for (int i = 0; i < n; i++) m = max(m, hist[(MAC.head + MAC_HIST - 1 - i) % MAC_HIST]);
  return m;
}

void gridLines(int x, int y, int w, int h) {
  for (int i = 1; i < 4; i++)
    for (int gx = x; gx < x + w; gx += 6) gfx->drawPixel(gx, y + h * i / 4, GRID);
}

void fmtRate(char *buf, size_t n, float bps) {
  if (bps >= 1e6f) snprintf(buf, n, "%.1f MB/s", bps / 1e6f);
  else if (bps >= 1e3f) snprintf(buf, n, "%.0f KB/s", bps / 1e3f);
  else snprintf(buf, n, "%.0f B/s", bps);
}

void fmtGB(char *buf, size_t n, float gb) {
  if (gb >= 1000) snprintf(buf, n, "%.2f TB", gb / 1000);
  else if (gb >= 10) snprintf(buf, n, "%.0f GB", gb);
  else if (gb >= 1) snprintf(buf, n, "%.1f GB", gb);
  else snprintf(buf, n, "%.0f MB", gb * 1024);
}

void arrow(int x, int y, bool up, uint16_t c) {
  if (up) gfx->fillTriangle(x, y - 10, x - 5, y - 2, x + 5, y - 2, c);
  else gfx->fillTriangle(x, y, x - 5, y - 8, x + 5, y - 8, c);
}

// Small ">" telling the user a card opens a detail page
void chevron(int x, int y, uint16_t c) {
  for (int d = 0; d < 2; d++) {
    gfx->drawLine(x + d, y - 5, x + 4 + d, y, c);
    gfx->drawLine(x + 4 + d, y, x + d, y + 5, c);
  }
}

// Overview card: title left, value right, chevron; returns the graph's top y.
int card(int y, int h, const char *title, const char *value, uint16_t vc) {
  gfx->fillRoundRect(12, y, 296, h, 12, CARD);
  text(u8g2_font_helvB10_tf, MUTED, 24, y + 20, title);
  if (value) text(u8g2_font_helvB14_tf, vc, 284, y + 22, value, RIGHT);
  chevron(292, y + 15, MUTED);
  return y + 30;
}

void tile(int x, const char *label, const char *value, uint16_t vc, const char *sub) {
  gfx->fillRoundRect(x, 406, 96, 68, 12, CARD);
  text(u8g2_font_helvR08_tf, MUTED, x + 48, 421, label, CENTER);
  text(u8g2_font_helvB18_tf, vc, x + 48, 449, value, CENTER);
  text(u8g2_font_helvR08_tf, MUTED, x + 48, 466, sub, CENTER);
}

// Detail page header: "< Title" + big value on the right
void detailHeader(const char *title, const char *value, uint16_t vc) {
  for (int d = 0; d < 3; d++) {
    gfx->drawLine(22 + d, 16, 14 + d, 25, TXT);
    gfx->drawLine(14 + d, 25, 22 + d, 34, TXT);
  }
  text(u8g2_font_helvB18_tf, TXT, 34, 34, title);
  if (value) text(u8g2_font_helvB18_tf, vc, 306, 34, value, RIGHT);
  if (!live()) text(u8g2_font_helvR08_tf, C_BAD, 34, 50, "No signal from the Mac");
}

// Card holding a large 2.5-minute graph; returns the graph rect via gy/gh.
void historyCard(int y, int h, const char *label, const char *scale, int &gy, int &gh) {
  gfx->fillRoundRect(12, y, 296, h, 12, CARD);
  text(u8g2_font_helvR08_tf, MUTED, 24, y + 17, label);
  if (scale) text(u8g2_font_helvR08_tf, MUTED, 296, y + 17, scale, RIGHT);
  gy = y + 24;
  gh = h - 34;
  gridLines(22, gy, 276, gh);
  // time axis ticks every 30 s
  for (int s = 30; s < MAC_HIST; s += 30) {
    int x = 22 + 275 - s * 275 / (MAC_HIST - 1);
    gfx->drawFastVLine(x, gy + gh, 3, GRID);
  }
}

// Label above, value below; used in rows of small stats
void stat(int cx, int y, const char *label, const char *value, uint16_t vc) {
  text(u8g2_font_helvR08_tf, MUTED, cx, y + 16, label, CENTER);
  text(u8g2_font_helvB12_tf, vc, cx, y + 38, value, CENTER);
}

// "Top processes" list: name left, value right, with a faint bar showing the share
void topList(int y, int h, const char *title, const TopProc *rows, int n, const char *fmt, float full, uint16_t c,
             uint16_t barC) {
  gfx->fillRoundRect(12, y, 296, h, 12, CARD);
  text(u8g2_font_helvR08_tf, MUTED, 24, y + 17, title);
  char buf[24];
  for (int i = 0; i < n; i++) {
    int ry = y + 26 + i * 19;
    int bw = (int)(constrain(rows[i].value / full, 0.0f, 1.0f) * 272);
    if (bw > 0) gfx->fillRoundRect(24, ry, bw, 16, 4, barC);
    text(u8g2_font_helvR10_tf, TXT, 30, ry + 12, rows[i].name);
    snprintf(buf, sizeof(buf), fmt, rows[i].value);
    text(u8g2_font_helvB10_tf, c, 292, ry + 12, buf, RIGHT);
  }
  if (!n) text(u8g2_font_helvR10_tf, MUTED, 24, y + 40, "(waiting for data)");
}

// ---- Screens ----
void drawWaiting() {
  text(u8g2_font_helvB18_tf, TXT, W / 2, 150, "Mac Monitor", CENTER);
  text(u8g2_font_helvR10_tf, MUTED, W / 2, 176, "v" FW_VERSION, CENTER);
  const char *lines[] = {"1. Plug this screen into your Mac", "    (or turn on Bluetooth in the app)", "2. On the Mac, open:",
                         "Mac Buddy", "3. Stats appear here in a second"};
  for (int i = 0; i < 5; i++)
    text(i == 3 ? u8g2_font_helvB12_tf : u8g2_font_helvR12_tf, i == 3 ? ACCENT : MUTED, 36, 230 + i * 30, lines[i]);
}

// Header of the two swipe pages: host + status on the left, time + date on the right, page dots in the middle
void drawHeader(bool clock = true) {
  bool isLive = live();
  char buf[32];
  text(u8g2_font_helvB12_tf, TXT, 14, 26, MAC.host);
  chevron(20 + textWidth(u8g2_font_helvB12_tf, MAC.host), 20, MUTED);  // tap for About This Mac
  gfx->fillCircle(18, 42, 4, isLive ? CPUC : C_BAD);
  text(u8g2_font_helvR08_tf, MUTED, 28, 46, isLive ? (macLink == 2 ? "Bluetooth live" : "USB live") : "No signal - is Mac Buddy running?");
  if (MAC.timeSet && clock) {
    time_t t = time(nullptr) + MAC.tzOffset;
    struct tm tm;
    gmtime_r(&t, &tm);
    snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
    text(u8g2_font_helvB14_tf, TXT, 306, 26, buf, RIGHT);
    if (isLive) {
      snprintf(buf, sizeof(buf), "%s %d %s", WD3[tm.tm_wday], tm.tm_mday, MON3[tm.tm_mon]);
      text(u8g2_font_helvR08_tf, MUTED, 306, 46, buf, RIGHT);
    }
  }
  int n = mainCount(), cur = mainIndex(page);
  if (n > 1)
    for (int i = 0; i < n; i++) gfx->fillCircle(W / 2 - (n - 1) * 6 + i * 12, 42, 3, i == cur ? TXT : GRID);
}

void drawOverview() {
  char buf[72], sub[32];
  drawHeader();

  // CPU
  snprintf(buf, sizeof(buf), "%.0f%%", MAC.cpu);
  int gy = card(CPU_Y, CPU_H, "CPU", buf, CPUC);
  gridLines(22, gy, 276, 42);
  graph(22, gy, 276, 42, MAC.hCpu, OVERVIEW, 100, CPUC, rgb(24, 70, 50));

  // GPU
  if (MAC.gpu >= 0) snprintf(buf, sizeof(buf), "%.0f%%", MAC.gpu);
  else strcpy(buf, "--");
  gy = card(GPU_Y, GPU_H, "GPU", buf, GPUC);
  snprintf(sub, sizeof(sub), "%.1f GB in use", MAC.gpuMem);
  if (MAC.gpu >= 0) text(u8g2_font_helvR10_tf, MUTED, 104, GPU_Y + 20, sub);
  gridLines(22, gy, 276, 42);
  graph(22, gy, 276, 42, MAC.hGpu, OVERVIEW, 100, GPUC, rgb(90, 50, 24));

  // Memory: pressure (big number + graph, coloured like Activity Monitor), usage, swap, breakdown
  int lvl = constrain(MAC.memLevel, 0, 2);
  bool hasMp = MAC.memPressure >= 0;
  snprintf(buf, sizeof(buf), "%d%%", hasMp ? MAC.memPressure : (int)MAC.ram);
  card(MEM_Y, MEM_H, "Memory", buf, hasMp ? LEVEL_COLOR[lvl] : RAMC);
  if (hasMp) {
    gfx->fillRoundRect(86, MEM_Y + 7, 64, 17, 8, LEVEL_COLOR[lvl]);
    text(u8g2_font_helvB08_tf, BG, 118, MEM_Y + 20, LEVEL_NAME[lvl], CENTER);
    text(u8g2_font_helvR08_tf, MUTED, 228, MEM_Y + 20, "Pressure", RIGHT);
  }
  float used = MAC.memApp >= 0 ? MAC.memApp + MAC.memWired + MAC.memComp : MAC.ramUsed;
  snprintf(sub, sizeof(sub), "Used %.1f / %.0f GB", used, MAC.ramTotal);
  text(u8g2_font_helvR10_tf, TXT, 24, MEM_Y + 38, sub);
  snprintf(sub, sizeof(sub), "Swap %.1f GB", MAC.swap);
  text(u8g2_font_helvR10_tf, MAC.swap >= 4 ? C_UP : MUTED, 296, MEM_Y + 38, sub, RIGHT);
  if (MAC.memApp >= 0) {
    snprintf(buf, sizeof(buf), "App %.1f  Wired %.1f  Compressed %.1f  Cache %.1f", MAC.memApp, MAC.memWired,
             MAC.memComp, MAC.memCached);
    text(u8g2_font_helvR08_tf, MUTED, 24, MEM_Y + 53, buf);
  }
  gridLines(22, MEM_Y + 60, 276, 44);
  graph(22, MEM_Y + 60, 276, 44, MAC.hMp, OVERVIEW, 100, hasMp ? LEVEL_COLOR[lvl] : RAMC,
        hasMp ? LEVEL_FILL[lvl] : rgb(60, 45, 100));

  // Network: download (blue) + upload (yellow), auto-scaled
  gy = card(NET_Y, NET_H, "Network", nullptr, TXT);
  arrow(118, NET_Y + 20, false, ACCENT);
  fmtRate(buf, sizeof(buf), MAC.rx);
  text(u8g2_font_helvB10_tf, ACCENT, 127, NET_Y + 20, buf);
  arrow(206, NET_Y + 20, true, C_UP);
  fmtRate(buf, sizeof(buf), MAC.tx);
  text(u8g2_font_helvB10_tf, C_UP, 215, NET_Y + 20, buf);
  float peak = max(50e3f, max(histPeak(MAC.hRx, OVERVIEW), histPeak(MAC.hTx, OVERVIEW))) * 1.1f;
  gridLines(22, gy, 276, 28);
  graph(22, gy, 276, 28, MAC.hRx, OVERVIEW, peak, ACCENT, 0);
  graph(22, gy, 276, 28, MAC.hTx, OVERVIEW, peak, C_UP, 0);

  // Temperature / battery / disk
  if (MAC.temp > 0) {
    snprintf(buf, sizeof(buf), "%.0f\xC2\xB0" "C", MAC.temp);
    uint16_t tc = MAC.temp < 60 ? CPUC : MAC.temp < 80 ? C_UP : C_BAD;
    tile(12, "CPU Temp", buf, tc, MAC.temp < 60 ? "Cool" : MAC.temp < 80 ? "Warm" : "Hot");
  } else {
    tile(12, "CPU Temp", "--", MUTED, "n/a");
  }
  if (MAC.bat >= 0) {
    snprintf(buf, sizeof(buf), "%d%%", MAC.bat);
    uint16_t bc = MAC.charging ? CPUC : MAC.bat > 20 ? TXT : C_BAD;
    tile(112, "Battery", buf, bc, MAC.charging ? "Charging" : MAC.onAC ? "On power" : "On battery");
  } else {
    tile(112, "Power", "AC", TXT, "No battery");
  }
  float pct = MAC.diskTotal > 0 ? MAC.diskUsed * 100 / MAC.diskTotal : 0;
  snprintf(buf, sizeof(buf), "%.0f%%", pct);
  snprintf(sub, sizeof(sub), "%.0f GB free", MAC.diskTotal - MAC.diskUsed);
  tile(212, "Disk used", buf, pct < 90 ? TXT : C_BAD, sub);
}

// ---- Detail: CPU ----
void drawCpuDetail() {
  char buf[48];
  snprintf(buf, sizeof(buf), "%.0f%%", MAC.cpu);
  detailHeader("CPU", buf, CPUC);

  int gy, gh;
  historyCard(56, 120, "Total load - last 2.5 min", "100%", gy, gh);
  graph(22, gy, 276, gh, MAC.hCpu, MAC_HIST, 100, CPUC, rgb(24, 70, 50));

  // User / System / Load / Temp
  gfx->fillRoundRect(12, 182, 296, 50, 12, CARD);
  snprintf(buf, sizeof(buf), "%.0f%%", MAC.cpuUser);
  stat(49, 182, "User", buf, CPUC);
  snprintf(buf, sizeof(buf), "%.0f%%", MAC.cpuSys);
  stat(123, 182, "System", buf, C_BAD);
  snprintf(buf, sizeof(buf), "%.1f", MAC.load[0]);
  stat(197, 182, "Load 1 min", buf, TXT);
  if (MAC.temp > 0) snprintf(buf, sizeof(buf), "%.0f\xC2\xB0" "C", MAC.temp);
  else strcpy(buf, "--");
  stat(271, 182, "Temp", buf, MAC.temp < 60 ? CPUC : MAC.temp < 80 ? C_UP : C_BAD);

  // Per-core bars: performance cores green, efficiency cores blue
  gfx->fillRoundRect(12, 238, 296, 110, 12, CARD);
  int n = MAC.nCores, p = min((int)MAC.pCores, n);
  snprintf(buf, sizeof(buf), "Cores: %d Performance, %d Efficiency", p, n - p);
  text(u8g2_font_helvR08_tf, MUTED, 24, 255, p ? buf : "Cores");
  if (n) {
    int gap = 4, bw = (272 - gap * (n - 1)) / n, bx = 24 + (272 - (bw * n + gap * (n - 1))) / 2;
    for (int i = 0; i < n; i++) {
      int x = bx + i * (bw + gap), top = 264, bh = 62;
      int fh = MAC.cores[i] * bh / 100;
      bool perf = i < p;
      gfx->fillRoundRect(x, top, bw, bh, 3, GRID);
      if (fh > 0) gfx->fillRoundRect(x, top + bh - fh, bw, fh, 3, perf ? CPUC : ACCENT);
      snprintf(buf, sizeof(buf), "%c%d", perf ? 'P' : 'E', perf ? i + 1 : i - p + 1);
      text(u8g2_font_helvR08_tf, MUTED, x + bw / 2, 340, buf, CENTER);
    }
  }

  // Top processes by CPU (100% = one full core)
  topList(354, 120, "Top apps by CPU (100% = one core)", MAC.topCpu, MAC.nTopCpu, "%.0f%%",
          max(100.0f, MAC.nCores * 100.0f), CPUC, rgb(24, 60, 44));
}

// ---- Detail: GPU ----
void drawGpuDetail() {
  char buf[32];
  if (MAC.gpu >= 0) snprintf(buf, sizeof(buf), "%.0f%%", MAC.gpu);
  else strcpy(buf, "--");
  detailHeader("GPU", buf, GPUC);

  int gy, gh;
  historyCard(56, 170, "GPU busy - last 2.5 min", "100%", gy, gh);
  graph(22, gy, 276, gh, MAC.hGpu, MAC_HIST, 100, GPUC, rgb(90, 50, 24));

  gfx->fillRoundRect(12, 232, 296, 50, 12, CARD);
  if (MAC.gpuRender >= 0) snprintf(buf, sizeof(buf), "%.0f%%", MAC.gpuRender);
  else strcpy(buf, "--");
  stat(49, 232, "Renderer", buf, GPUC);
  if (MAC.gpuTiler >= 0) snprintf(buf, sizeof(buf), "%.0f%%", MAC.gpuTiler);
  else strcpy(buf, "--");
  stat(123, 232, "Tiler", buf, GPUC);
  fmtGB(buf, sizeof(buf), MAC.gpuMem);
  stat(197, 232, "Mem in use", buf, TXT);
  fmtGB(buf, sizeof(buf), MAC.gpuAlloc);
  stat(271, 232, "Allocated", buf, MUTED);

  float top = max(1.0f, histPeak(MAC.hGpuMem, MAC_HIST) * 1.2f);
  char scale[16];
  snprintf(scale, sizeof(scale), "%.1f GB", top);
  historyCard(288, 186, "GPU memory in use - last 2.5 min", scale, gy, gh);
  graph(22, gy, 276, gh, MAC.hGpuMem, MAC_HIST, top, rgb(255, 190, 120), rgb(70, 45, 25));
}

// ---- Detail: Memory ----
void drawMemDetail() {
  char buf[48];
  int lvl = constrain(MAC.memLevel, 0, 2);
  bool hasMp = MAC.memPressure >= 0;
  snprintf(buf, sizeof(buf), "%d%%", hasMp ? MAC.memPressure : (int)MAC.ram);
  detailHeader("Memory", buf, hasMp ? LEVEL_COLOR[lvl] : RAMC);
  if (hasMp) {
    gfx->fillRoundRect(140, 16, 70, 20, 10, LEVEL_COLOR[lvl]);
    text(u8g2_font_helvB08_tf, BG, 175, 30, LEVEL_NAME[lvl], CENTER);
  }

  int gy, gh;
  historyCard(56, 110, "Memory pressure - last 2.5 min", "100%", gy, gh);
  graph(22, gy, 276, gh, MAC.hMp, MAC_HIST, 100, hasMp ? LEVEL_COLOR[lvl] : RAMC,
        hasMp ? LEVEL_FILL[lvl] : rgb(60, 45, 100));

  // Breakdown: stacked bar + legend
  gfx->fillRoundRect(12, 172, 296, 112, 12, CARD);
  float total = max(MAC.ramTotal, 1.0f);
  bool split = MAC.memApp >= 0;
  float used = split ? MAC.memApp + MAC.memWired + MAC.memComp : MAC.ramUsed;
  snprintf(buf, sizeof(buf), "Used %.1f of %.0f GB", used, MAC.ramTotal);
  text(u8g2_font_helvB10_tf, TXT, 24, 190, buf);
  const char *names[] = {"App", "Wired", "Compressed", "Cache", "Free"};
  const uint16_t cols[] = {RAMC, GPUC, C_UP, ACCENT, GRID};
  float vals[5] = {split ? MAC.memApp : MAC.ramUsed, MAC.memWired, MAC.memComp, MAC.memCached, 0};
  if (!split) vals[1] = vals[2] = vals[3] = 0;
  vals[4] = max(0.0f, total - vals[0] - vals[1] - vals[2] - vals[3]);
  gfx->fillRoundRect(24, 198, 272, 22, 6, GRID);
  int x = 24;
  for (int i = 0; i < 4; i++) {
    int w = (int)(vals[i] / total * 272 + 0.5f);
    w = min(w, 296 - x);
    if (w > 0) gfx->fillRect(x, 198, w, 22, cols[i]);
    x += w;
  }
  for (int i = 0; i < 5; i++) {
    int lx = i < 3 ? 24 : 168, ly = 236 + (i < 3 ? i : i - 3) * 16;
    gfx->fillRoundRect(lx, ly - 9, 10, 10, 2, cols[i]);
    char v[16];
    fmtGB(v, sizeof(v), vals[i]);
    snprintf(buf, sizeof(buf), "%s  %s", names[i], v);
    text(u8g2_font_helvR10_tf, i == 4 ? MUTED : TXT, lx + 16, ly, buf);
  }
  text(u8g2_font_helvR08_tf, MUTED, 168, 270, "Cache is freed on demand");

  // Swap
  gfx->fillRoundRect(12, 290, 296, 50, 12, CARD);
  text(u8g2_font_helvB10_tf, MUTED, 24, 308, "Swap");
  snprintf(buf, sizeof(buf), "%.1f of %.1f GB", MAC.swap, MAC.swapTotal);
  text(u8g2_font_helvB10_tf, MAC.swap >= 4 ? C_UP : TXT, 296, 308, buf, RIGHT);
  gfx->fillRoundRect(24, 318, 272, 10, 5, GRID);
  if (MAC.swapTotal > 0) {
    int w = (int)(constrain(MAC.swap / MAC.swapTotal, 0.0f, 1.0f) * 272);
    if (w > 0) gfx->fillRoundRect(24, 318, w, 10, 5, MAC.swap >= 4 ? C_UP : RAMC);
  }

  topList(346, 128, "Top apps by memory", MAC.topMem, MAC.nTopMem, "%.2f GB", total, RAMC, rgb(55, 42, 90));
}

// ---- Detail: Network ----
void drawNetDetail() {
  char buf[48], peakBuf[24];
  detailHeader("Network", nullptr, TXT);

  int gy, gh;
  float pRx = histPeak(MAC.hRx, MAC_HIST), pTx = histPeak(MAC.hTx, MAC_HIST);

  fmtRate(peakBuf, sizeof(peakBuf), max(pRx, 50e3f) * 1.1f);
  historyCard(56, 130, "", peakBuf, gy, gh);
  arrow(30, 73, false, ACCENT);
  fmtRate(buf, sizeof(buf), MAC.rx);
  text(u8g2_font_helvB10_tf, ACCENT, 40, 73, "Download");
  text(u8g2_font_helvB12_tf, ACCENT, 200, 74, buf, RIGHT);
  graph(22, gy, 276, gh, MAC.hRx, MAC_HIST, max(pRx, 50e3f) * 1.1f, ACCENT, rgb(25, 50, 85));

  fmtRate(peakBuf, sizeof(peakBuf), max(pTx, 50e3f) * 1.1f);
  historyCard(192, 130, "", peakBuf, gy, gh);
  arrow(30, 209, true, C_UP);
  fmtRate(buf, sizeof(buf), MAC.tx);
  text(u8g2_font_helvB10_tf, C_UP, 40, 209, "Upload");
  text(u8g2_font_helvB12_tf, C_UP, 200, 210, buf, RIGHT);
  graph(22, gy, 276, gh, MAC.hTx, MAC_HIST, max(pTx, 50e3f) * 1.1f, C_UP, rgb(80, 64, 20));

  // Connection info
  gfx->fillRoundRect(12, 328, 296, 146, 12, CARD);
  char a[24], b[24];
  const char *labels[] = {"Connection", "Interface", "IP address", "Received since boot", "Sent since boot",
                          "Peak (2.5 min)"};
  for (int i = 0; i < 6; i++) {
    int y = 350 + i * 22;
    text(u8g2_font_helvR10_tf, MUTED, 24, y, labels[i]);
    const char *v = buf;
    switch (i) {
      case 0: v = MAC.ifType[0] ? MAC.ifType : "--"; break;
      case 1: v = MAC.ifName[0] ? MAC.ifName : "--"; break;
      case 2: v = MAC.ip[0] ? MAC.ip : "--"; break;
      case 3: fmtGB(buf, sizeof(buf), MAC.rxTotal); break;
      case 4: fmtGB(buf, sizeof(buf), MAC.txTotal); break;
      case 5:
        fmtRate(a, sizeof(a), pRx);
        fmtRate(b, sizeof(b), pTx);
        snprintf(buf, sizeof(buf), "%s / %s", a, b);
        break;
    }
    text(u8g2_font_helvB10_tf, TXT, 296, y, v, RIGHT);
  }
}

// ---- Page: Claude Code usage (swipe from the main screen) ----
void fmtTok(char *buf, size_t n, float v) {
  if (v >= 1e9f) snprintf(buf, n, "%.1fB", v / 1e9f);
  else if (v >= 1e6f) snprintf(buf, n, "%.1fM", v / 1e6f);
  else if (v >= 1e4f) snprintf(buf, n, "%.0fK", v / 1e3f);
  else if (v >= 1e3f) snprintf(buf, n, "%.1fK", v / 1e3f);
  else snprintf(buf, n, "%.0f", v);
}

void fmtClock(char *buf, size_t n, long unixTime) {
  time_t t = unixTime + MAC.tzOffset;
  struct tm tm;
  gmtime_r(&t, &tm);
  snprintf(buf, n, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

void drawClaudePage() {
  drawHeader();
  const ClaudeStats &c = MAC.claude;
  char buf[48], a[16];
  if (!c.any) {
    text(u8g2_font_helvB14_tf, CLAUDEC, W / 2, 200, "Claude Code usage", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 230, "Waiting for data from the Mac...", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 252, "(updates every 10 seconds)", CENTER);
    return;
  }

  // Today
  gfx->fillRoundRect(12, 54, 296, 112, 12, CARD);
  text(u8g2_font_helvB10_tf, MUTED, 24, 74, "Claude Code - today");
  snprintf(buf, sizeof(buf), "%d requests", c.tdReq);
  text(u8g2_font_helvR10_tf, MUTED, 296, 74, buf, RIGHT);
  fmtTok(buf, sizeof(buf), c.tdOut);
  text(u8g2_font_helvB24_tf, CLAUDEC, 24, 110, buf);
  text(u8g2_font_helvR10_tf, MUTED, 32 + textWidth(u8g2_font_helvB24_tf, buf), 110, "output tokens");
  fmtTok(buf, sizeof(buf), c.tdIn + c.tdCacheWrite);
  stat(61, 118, "Input + cache write", buf, TXT);
  fmtTok(buf, sizeof(buf), c.tdCacheRead);
  stat(160, 118, "Cache read", buf, MUTED);
  fmtTok(buf, sizeof(buf), c.tdIn + c.tdOut + c.tdCacheRead + c.tdCacheWrite);
  stat(259, 118, "Total", buf, TXT);

  // Current 5-hour window
  gfx->fillRoundRect(12, 172, 296, 100, 12, CARD);
  text(u8g2_font_helvB10_tf, MUTED, 24, 192, "5-hour window");
  long now = time(nullptr);
  if (c.bkActive && MAC.timeSet) {
    fmtClock(a, sizeof(a), c.bkEnd);
    snprintf(buf, sizeof(buf), "resets %s", a);
    text(u8g2_font_helvB10_tf, TXT, 296, 192, buf, RIGHT);
    float frac = constrain((float)(now - c.bkStart) / max(1L, c.bkEnd - c.bkStart), 0.0f, 1.0f);
    gfx->fillRoundRect(24, 200, 272, 10, 5, GRID);
    gfx->fillRoundRect(24, 200, max(10, (int)(272 * frac)), 10, 5, CLAUDEC);
    long left = max(0L, c.bkEnd - now) / 60;
    fmtClock(a, sizeof(a), c.bkStart);
    snprintf(buf, sizeof(buf), "Started %s  -  %ldh %02ldm left", a, left / 60, left % 60);
    text(u8g2_font_helvR08_tf, MUTED, 24, 224, buf);
    fmtTok(buf, sizeof(buf), c.bkOut);
    stat(61, 228, "Output tokens", buf, CLAUDEC);
    snprintf(buf, sizeof(buf), "%d", c.bkReq);
    stat(160, 228, "Requests", buf, TXT);
    fmtTok(a, sizeof(a), c.burn);
    snprintf(buf, sizeof(buf), "%s/min", a);
    stat(259, 228, "Output rate", buf, TXT);
  } else {
    text(u8g2_font_helvR10_tf, MUTED, 24, 224, "No active window.");
    text(u8g2_font_helvR10_tf, MUTED, 24, 244, "The next request starts a new one.");
  }

  // Output tokens per minute, last hour (bars)
  uint32_t peak = 1000;
  for (int i = 0; i < 60; i++) peak = max(peak, c.perMin[i]);
  fmtTok(a, sizeof(a), peak);
  gfx->fillRoundRect(12, 278, 296, 100, 12, CARD);
  text(u8g2_font_helvR08_tf, MUTED, 24, 295, "Output tokens per minute - last hour");
  text(u8g2_font_helvR08_tf, MUTED, 296, 295, a, RIGHT);
  int gy = 302, gh = 66;
  gridLines(22, gy, 276, gh);
  for (int i = 0; i < 60; i++) {
    int bh = (int)((float)c.perMin[i] / peak * gh);
    int x = 22 + i * 276 / 60;
    if (bh > 0) gfx->fillRect(x, gy + gh - bh, 3, bh, i == 59 ? TXT : CLAUDEC);
  }
  for (int m = 15; m < 60; m += 15) gfx->drawFastVLine(22 + (60 - m) * 276 / 60, gy + gh, 3, GRID);

  // Models + projects today
  gfx->fillRoundRect(12, 384, 296, 90, 12, CARD);
  text(u8g2_font_helvR08_tf, MUTED, 24, 400, "Models (output)");
  text(u8g2_font_helvR08_tf, MUTED, 168, 400, "Projects (tokens)");
  for (int i = 0; i < c.nModels; i++) {
    text(u8g2_font_helvR08_tf, TXT, 24, 418 + i * 16, c.models[i].name);
    fmtTok(buf, sizeof(buf), c.models[i].out);
    text(u8g2_font_helvB08_tf, CLAUDEC, 152, 418 + i * 16, buf, RIGHT);
  }
  for (int i = 0; i < c.nProjects; i++) {
    char name[16];
    strlcpy(name, c.projects[i].name, sizeof(name));
    text(u8g2_font_helvR08_tf, TXT, 168, 418 + i * 16, name);
    fmtTok(buf, sizeof(buf), c.projects[i].tokens);
    text(u8g2_font_helvB08_tf, TXT, 296, 418 + i * 16, buf, RIGHT);
  }
}

// Location arrow (like the Mac's), tip at top right, fits in a size x size box at (x, y)
void hereIcon(int x, int y, int size, uint16_t c) {
  gfx->fillTriangle(x, y + size * 4 / 10, x + size, y, x + size * 6 / 10, y + size, c);
}

// ---- Page: Weather (forecasts from Open-Meteo, fetched by the Mac app) ----
const char *wxText(int c) {
  switch (c) {
    case 0: return "Clear";
    case 1: return "Mostly clear";
    case 2: return "Partly cloudy";
    case 3: return "Overcast";
    case 45: case 48: return "Fog";
    case 51: case 53: case 55: return "Drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: return "Light snow";
    case 73: return "Snow";
    case 75: return "Heavy snow";
    case 77: return "Snow grains";
    case 80: return "Light showers";
    case 81: return "Showers";
    case 82: return "Heavy showers";
    case 85: case 86: return "Snow showers";
    case 95: return "Thunderstorm";
    case 96: case 99: return "Thunderstorm, hail";
  }
  return "--";
}

// Icons are built from circles and lines; s = half the icon's width.
void cloudShape(int cx, int cy, int s, uint16_t c) {
  gfx->fillCircle(cx - s * 45 / 100, cy + s * 10 / 100, s * 38 / 100, c);
  gfx->fillCircle(cx + s * 5 / 100, cy - s * 15 / 100, s * 50 / 100, c);
  gfx->fillCircle(cx + s * 50 / 100, cy + s * 12 / 100, s * 35 / 100, c);
  gfx->fillRoundRect(cx - s * 80 / 100, cy + s * 10 / 100, s * 165 / 100, s * 38 / 100, s * 19 / 100, c);
}

void sunShape(int cx, int cy, int s) {
  int r = s * 42 / 100;
  gfx->fillCircle(cx, cy, r, SUNC);
  for (int i = 0; i < 8; i++) {
    float a = i * PI / 4, ca = cosf(a), sa = sinf(a);
    int r1 = r + max(2, s * 14 / 100), r2 = r + max(4, s * 34 / 100);
    for (int d = 0; d < (s > 16 ? 3 : 2); d++)
      gfx->drawLine(cx + ca * r1 + (d == 1), cy + sa * r1 + (d == 2), cx + ca * r2 + (d == 1), cy + sa * r2 + (d == 2),
                    SUNC);
  }
}

void moonShape(int cx, int cy, int s, uint16_t bg) {
  gfx->fillCircle(cx, cy, s * 48 / 100, MOONC);
  gfx->fillCircle(cx + s * 28 / 100, cy - s * 18 / 100, s * 38 / 100, bg);
}

void wxIcon(int cx, int cy, int s, int code, bool day, uint16_t bg) {
  bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82);
  bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
  bool storm = code >= 95;
  if (code == 0) {
    if (day) sunShape(cx, cy, s);
    else moonShape(cx, cy, s, bg);
  } else if (code == 1 || code == 2) {
    int k = code == 1 ? 55 : 75;
    if (day) sunShape(cx - s * 25 / 100, cy - s * 25 / 100, s * 75 / 100);
    else moonShape(cx - s * 25 / 100, cy - s * 25 / 100, s * 80 / 100, bg);
    cloudShape(cx + s * 22 / 100, cy + s * 25 / 100, s * k / 100, CLOUDC);
  } else if (code == 3) {
    cloudShape(cx + s * 22 / 100, cy - s * 18 / 100, s * 65 / 100, CLOUDK);
    cloudShape(cx - s * 8 / 100, cy + s * 12 / 100, s * 80 / 100, CLOUDC);
  } else if (code == 45 || code == 48) {
    int t = max(2, s * 12 / 100);
    for (int i = 0; i < 4; i++) {
      int y = cy - s * 45 / 100 + i * s * 30 / 100, inset = (i % 2) * s * 20 / 100;
      gfx->fillRoundRect(cx - s * 80 / 100 + inset, y, s * 160 / 100 - inset, t, t / 2, CLOUDC);
    }
  } else if (rain || snow || storm) {
    cloudShape(cx, cy - s * 25 / 100, s * 85 / 100, (storm || code == 65 || code == 82) ? CLOUDK : CLOUDC);
    if (storm) {
      gfx->fillTriangle(cx + s * 12 / 100, cy + s * 18 / 100, cx - s * 22 / 100, cy + s * 58 / 100,
                        cx + s * 6 / 100, cy + s * 52 / 100, SUNC);
      gfx->fillTriangle(cx - s * 6 / 100, cy + s * 46 / 100, cx + s * 22 / 100, cy + s * 46 / 100,
                        cx - s * 12 / 100, cy + s * 95 / 100, SUNC);
    } else {
      for (int i = -1; i <= 1; i++) {
        int x = cx + i * s * 38 / 100;
        if (snow) {
          gfx->fillCircle(x, cy + s * 50 / 100 + (i & 1) * s * 15 / 100, max(1, s * 9 / 100), TXT);
        } else {
          for (int d = 0; d < (s > 16 ? 3 : 2); d++)
            gfx->drawLine(x + s * 10 / 100 + d, cy + s * 35 / 100, x - s * 10 / 100 + d, cy + s * 72 / 100, ACCENT);
        }
      }
    }
  } else {
    cloudShape(cx, cy, s * 80 / 100, CLOUDC);
  }
}

// US AQI bands (airnow.gov): colour, text colour, name
struct AqiBand { int max; uint16_t bg, fg; const char *name; };
const AqiBand AQI_BANDS[] = {
    {50, rgb(0, 200, 90), BG, "Good"},
    {100, rgb(250, 215, 40), BG, "Moderate"},
    {150, rgb(255, 130, 30), BG, "Sensitive"},
    {200, rgb(230, 40, 40), TXT, "Unhealthy"},
    {300, rgb(150, 60, 160), TXT, "V. unhealthy"},
    {9999, rgb(126, 0, 35), TXT, "Hazardous"},
};
const AqiBand &aqiBand(int aqi) {
  for (const AqiBand &b : AQI_BANDS)
    if (aqi <= b.max) return b;
  return AQI_BANDS[5];
}

void fmtDeg(char *buf, size_t n, float t) { snprintf(buf, n, "%d\xC2\xB0", (int)lroundf(t)); }

uint8_t wxSel = 0;  // the city on the detail page (tap its card in the list)
// Weather: the main page is a scrolling list of city cards; tap one for its detail page (PG_WX)
#define WX_TOP 54     // list area below the header
#define WX_CARD 84
#define WX_STEP 92    // card + gap
int wxScroll = 0;     // pixels scrolled down

void fitText(char *s, const uint8_t *font, int maxW);

int wxMaxScroll() { return max(0, MAC.wx.n * WX_STEP - 8 - (H - 6 - WX_TOP)); }

void drawWeatherDetail() {
  drawHeader();
  const WxStats &w = MAC.wx;
  if (!w.any) {
    text(u8g2_font_helvB14_tf, SUNC, W / 2, 200, "Weather", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 230, "Waiting for the forecast...", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 252, "(the Mac needs an internet connection)", CENTER);
    return;
  }
  if (wxSel >= w.n) wxSel = 0;
  const WxCity &c = w.city[wxSel];
  char buf[48], a[16];

  // Now
  gfx->fillRoundRect(12, 54, 296, 182, 12, CARD);
  if (c.here) {
    hereIcon(24, 64, 12, ACCENT);
    text(u8g2_font_helvB12_tf, TXT, 42, 76, c.name);
  } else {
    text(u8g2_font_helvB12_tf, TXT, 24, 76, c.name);
  }
  if (w.updated && MAC.timeSet) {
    fmtClock(a, sizeof(a), w.updated);
    snprintf(buf, sizeof(buf), "Updated %s", a);
    text(u8g2_font_helvR08_tf, MUTED, 296, 75, buf, RIGHT);
  }
  wxIcon(68, 124, 40, c.code, c.day, CARD);
  snprintf(buf, sizeof(buf), "%d", (int)lroundf(c.temp));
  text(u8g2_font_logisoso42_tn, TXT, 126, 146, buf);
  int tx = 126 + textWidth(u8g2_font_logisoso42_tn, buf) + 5;
  gfx->drawCircle(tx + 5, 110, 5, TXT);
  gfx->drawCircle(tx + 5, 110, 4, TXT);
  text(u8g2_font_helvB14_tf, TXT, tx + 13, 124, w.fahrenheit ? "F" : "C");
  if (c.aqi >= 0) {  // air quality badge
    const AqiBand &b = aqiBand(c.aqi);
    const int bx = 228, bw = 68, mid = bx + bw / 2;  // captions centred under the badge
    gfx->fillRoundRect(bx, 88, bw, 44, 10, b.bg);
    text(u8g2_font_helvB08_tf, b.fg, mid, 101, "AQI", CENTER);
    snprintf(buf, sizeof(buf), "%d", c.aqi);
    text(u8g2_font_helvB14_tf, b.fg, mid, 124, buf, CENTER);
    text(u8g2_font_helvB08_tf, b.bg, mid, 146, b.name, CENTER);
    snprintf(buf, sizeof(buf), "PM2.5 %.0f", c.pm25);
    text(u8g2_font_helvR08_tf, MUTED, mid, 158, buf, CENTER);
  }
  text(u8g2_font_helvB10_tf, TXT, 126, 170, wxText(c.code));
  char f[12], hi[12], lo[12];
  fmtDeg(f, sizeof(f), c.feels);
  fmtDeg(hi, sizeof(hi), c.hi);
  fmtDeg(lo, sizeof(lo), c.lo);
  snprintf(buf, sizeof(buf), "Feels %s   H %s  L %s", f, hi, lo);
  text(u8g2_font_helvR10_tf, MUTED, 126, 188, buf);
  snprintf(buf, sizeof(buf), "%d%%", c.humidity);
  stat(49, 194, "Humidity", buf, TXT);
  snprintf(buf, sizeof(buf), "%.0f %s", c.wind, w.windUnit);
  stat(123, 194, "Wind", buf, TXT);
  snprintf(buf, sizeof(buf), "%d%%", c.rain);
  stat(197, 194, "Rain today", buf, c.rain >= 50 ? ACCENT : TXT);
  stat(271, 194, c.day ? "Sunset" : "Sunrise", c.day ? c.sunset : c.sunrise, TXT);

  // Next 24 hours: temperature line over chance-of-rain bars
  gfx->fillRoundRect(12, 242, 296, 92, 12, CARD);
  text(u8g2_font_helvR08_tf, MUTED, 24, 258, "Next 24 hours");
  gfx->fillRect(214, 250, 8, 8, ACCENT);
  text(u8g2_font_helvR08_tf, MUTED, 296, 258, "Chance of rain", RIGHT);
  int n = c.nHours, gx = 22, gw = 276, gy = 268, gh = 42;
  if (n >= 2) {
    int bw = gw / n;
    float tMin = c.hourTemp[0], tMax = tMin;
    int iMin = 0, iMax = 0;
    for (int i = 1; i < n; i++) {
      if (c.hourTemp[i] < tMin) tMin = c.hourTemp[i], iMin = i;
      if (c.hourTemp[i] > tMax) tMax = c.hourTemp[i], iMax = i;
    }
    float span = max(tMax - tMin, 4.0f);
    for (int i = 0; i < n; i++) {
      int bh = c.hourRain[i] * gh / 100;
      if (bh > 0) gfx->fillRect(gx + i * bw + 1, gy + gh - bh, bw - 2, bh, c.hourRain[i] >= 50 ? ACCENT : RAINBAR);
    }
    int px = 0, py = 0;
    for (int i = 0; i < n; i++) {
      int x = gx + i * bw + bw / 2;
      int y = gy + 6 + (int)((tMax - c.hourTemp[i]) / span * (gh - 12));
      if (i) {
        gfx->drawLine(px, py, x, y, SUNC);
        gfx->drawLine(px, py + 1, x, y + 1, SUNC);
      }
      if (i == iMax || i == iMin) {
        fmtDeg(a, sizeof(a), c.hourTemp[i]);
        int lx = constrain(x, gx + 10, gx + gw - 10);
        text(u8g2_font_helvB08_tf, TXT, lx, i == iMax ? y - 4 : y + 13, a, CENTER);
      }
      px = x;
      py = y;
    }
    for (int i = 0; i < n; i += 6) {
      int x = gx + i * bw + bw / 2;
      gfx->drawFastVLine(x, gy + gh + 1, 3, GRID);
      if (i == 0) text(u8g2_font_helvR08_tf, MUTED, gx, 328, "Now");
      else {
        snprintf(a, sizeof(a), "%02d:00", (c.firstHour + i) % 24);
        text(u8g2_font_helvR08_tf, MUTED, x, 328, a, CENTER);
      }
    }
  }

  // Next days
  gfx->fillRoundRect(12, 340, 296, 92, 12, CARD);
  for (int i = 0; i < c.nDays; i++) {
    int cx = 12 + 296 * i / WX_DAYS + 296 / WX_DAYS / 2;
    text(u8g2_font_helvB08_tf, i ? MUTED : TXT, cx, 356, i ? WD3[(c.weekday + i) % 7] : "Today", CENTER);
    wxIcon(cx, 376, 13, c.days[i].code, true, CARD);
    fmtDeg(a, sizeof(a), c.days[i].hi);
    text(u8g2_font_helvB10_tf, TXT, cx, 406, a, CENTER);
    fmtDeg(a, sizeof(a), c.days[i].lo);
    if (c.days[i].rain >= 20) {
      text(u8g2_font_helvR08_tf, MUTED, cx - 2, 422, a, RIGHT);
      snprintf(buf, sizeof(buf), "%d%%", c.days[i].rain);
      text(u8g2_font_helvR08_tf, ACCENT, cx + 2, 422, buf);
    } else {
      text(u8g2_font_helvR08_tf, MUTED, cx, 422, a, CENTER);
    }
  }

  text(u8g2_font_helvR08_tf, MUTED, W / 2, 458, "Tap anywhere to go back to the list", CENTER);
}

void drawWeatherList() {
  const WxStats &w = MAC.wx;
  if (!w.any) {
    drawHeader();
    text(u8g2_font_helvB14_tf, SUNC, W / 2, 200, "Weather", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 230, "Waiting for the forecast...", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 252, "(the Mac needs an internet connection)", CENTER);
    return;
  }
  wxScroll = constrain(wxScroll, 0, wxMaxScroll());
  char buf[48], a[16], b[16];
  for (int i = 0; i < w.n; i++) {
    int y = WX_TOP + i * WX_STEP - wxScroll;
    if (y + WX_CARD < WX_TOP - 10 || y > H) continue;
    const WxCity &c = w.city[i];
    gfx->fillRoundRect(12, y, 296, WX_CARD, 12, CARD);
    int nx = 24;
    if (c.here) {
      hereIcon(24, y + 13, 11, ACCENT);
      nx = 41;
    }
    char name[24];
    strlcpy(name, c.name, sizeof(name));
    fitText(name, u8g2_font_helvB12_tf, 170 - nx);
    text(u8g2_font_helvB12_tf, TXT, nx, y + 25, name);
    text(u8g2_font_helvR10_tf, MUTED, 24, y + 47, wxText(c.code));
    fmtDeg(a, sizeof(a), c.hi);
    fmtDeg(b, sizeof(b), c.lo);
    snprintf(buf, sizeof(buf), "H %s  L %s", a, b);
    text(u8g2_font_helvR08_tf, MUTED, 24, y + 70, buf);
    wxIcon(196, y + 40, 22, c.code, c.day, CARD);
    fmtDeg(a, sizeof(a), c.temp);
    text(u8g2_font_helvB24_tf, TXT, 298, y + 42, a, RIGHT);
    if (c.aqi >= 0) {
      const AqiBand &q = aqiBand(c.aqi);
      snprintf(buf, sizeof(buf), "AQI %d", c.aqi);
      int bw = textWidth(u8g2_font_helvB08_tf, buf) + 14;
      gfx->fillRoundRect(296 - bw, y + 56, bw, 18, 8, q.bg);
      text(u8g2_font_helvB08_tf, q.fg, 296 - bw / 2, y + 69, buf, CENTER);
    }
  }
  int end = WX_TOP + w.n * WX_STEP - wxScroll;
  if (end < H - 30 && MAC.timeSet && w.updated) {
    fmtClock(a, sizeof(a), w.updated);
    snprintf(buf, sizeof(buf), "Updated %s - tap a city for details", a);
    text(u8g2_font_helvR08_tf, MUTED, W / 2, end + 14, buf, CENTER);
  }
  // Scroll bar when the list is longer than the screen
  int maxS = wxMaxScroll();
  if (maxS > 0) {
    int track = H - 6 - WX_TOP, bar = max(30, track * track / (track + maxS));
    gfx->fillRoundRect(313, WX_TOP + (track - bar) * wxScroll / maxS, 4, bar, 2, GRID);
  }
  // The header covers cards scrolled up under it
  gfx->fillRect(0, 0, W, WX_TOP - 4, BG);
  drawHeader();
}

// ---- Page: Stocks (Yahoo Finance prices, fetched by the Mac app) ----
void infoRow(int y, const char *label, const char *value);

// 1234.5 -> "1,234.50"; big prices drop the decimals, small ones keep the quoted precision
void fmtPrice(char *buf, size_t n, float v, int dp) {
  float a = fabsf(v);
  if (a >= 10000) dp = 0;
  else if (a >= 1) dp = min(max(dp, 2), 2);
  else dp = max(dp, 4);
  char raw[24];
  snprintf(raw, sizeof(raw), "%.*f", dp, a);
  char *dot = strchr(raw, '.');
  int intLen = dot ? dot - raw : strlen(raw);
  size_t o = 0;
  if (v < 0 && o < n - 1) buf[o++] = '-';
  for (int i = 0; i < intLen && o < n - 1; i++) {
    if (i && (intLen - i) % 3 == 0 && o < n - 1) buf[o++] = ',';
    buf[o++] = raw[i];
  }
  for (const char *p = dot; p && *p && o < n - 1; p++) buf[o++] = *p;
  buf[o] = 0;
}

float stChange(const Stock &s) { return s.prev > 0 ? (s.price - s.prev) / s.prev * 100 : 0; }

// Intraday line; the dotted line is the previous close. Points spread over `frac` of the width.
void stockGraph(const Stock &s, int x, int y, int w, int h, bool fill) {
  if (s.ng < 2) return;
  float lo = s.prev, hi = s.prev;
  for (int i = 0; i < s.ng; i++) lo = min(lo, s.g[i]), hi = max(hi, s.g[i]);
  // Price lines (detail chart only): widen the range to show the ones near today's prices;
  // farther ones get a marker on the top or bottom edge instead of squashing the chart
  float span = max(hi - lo, s.prev * 0.002f);
  if (fill)
    for (int i = 0; i < s.nl; i++)
      if (s.ln[i] >= lo - span && s.ln[i] <= hi + span) lo = min(lo, s.ln[i]), hi = max(hi, s.ln[i]);
  float pad = max((hi - lo) * 0.08f, s.prev * 0.001f);
  lo -= pad;
  hi += pad;
  auto py = [&](float v) { return y + (int)((hi - v) / (hi - lo) * (h - 1)); };
  int base = py(s.prev);
  for (int gx = x; gx < x + w; gx += 5) gfx->drawPixel(gx, base, MUTED);
  bool up = s.price >= s.prev;
  uint16_t c = up ? UPC : DOWNC, fc = up ? rgb(22, 60, 40) : rgb(70, 26, 30);
  int used = max(2, (int)(w * s.frac));
  int px = 0, pyv = 0;
  for (int pass = fill ? 0 : 1; pass < 2; pass++) {
    for (int i = 0; i < s.ng; i++) {
      int gx = x + i * (used - 1) / (s.ng - 1), gy = py(s.g[i]);
      if (i && pass == 0) {  // shade between the line and the previous close
        gfx->fillTriangle(px, pyv, gx, gy, px, base, fc);
        gfx->fillTriangle(gx, gy, gx, base, px, base, fc);
      } else if (i) {
        gfx->drawLine(px, pyv, gx, gy, c);
        gfx->drawLine(px, pyv + 1, gx, gy + 1, c);
      }
      px = gx;
      pyv = gy;
    }
  }
  if (fill) {
    const uint16_t LINEC = rgb(250, 190, 60);
    char buf[24], t[28];
    for (int i = 0; i < s.nl; i++) {
      float v = s.ln[i];
      fmtPrice(buf, sizeof(buf), v, s.dp);
      if (v > lo && v < hi) {  // dashed line, value above its right end
        int ly = py(v);
        for (int gx = x; gx < x + w; gx += 8) gfx->drawFastHLine(gx, ly, 5, LINEC);
        int ty = ly > y + 14 ? ly - 3 : ly + 12;
        int tw = textWidth(u8g2_font_helvR08_tf, buf);
        gfx->fillRect(x + w - tw - 4, ty - 9, tw + 4, 11, CARD);
        text(u8g2_font_helvR08_tf, LINEC, x + w - 2, ty, buf, RIGHT);
      } else {  // off the chart: arrow + value on the edge it's beyond
        bool above = v >= hi;
        int ey = above ? y + 2 : y + h - 3;
        int ax = x + w - 4;
        if (above) gfx->fillTriangle(ax, ey - 2, ax - 4, ey + 4, ax + 4, ey + 4, LINEC);
        else gfx->fillTriangle(ax, ey + 2, ax - 4, ey - 4, ax + 4, ey - 4, LINEC);
        snprintf(t, sizeof(t), "%s", buf);
        text(u8g2_font_helvR08_tf, LINEC, ax - 8, above ? ey + 7 : ey + 1, t, RIGHT);
      }
    }
    gfx->fillCircle(px, pyv, 3, c);
  }
}

void changeChip(int xRight, int y, int w, float pct) {
  bool up = pct >= 0;
  char buf[16];
  snprintf(buf, sizeof(buf), "%+.2f%%", pct);
  gfx->fillRoundRect(xRight - w, y, w, 20, 6, up ? rgb(30, 120, 70) : rgb(170, 45, 45));
  text(u8g2_font_helvB08_tf, TXT, xRight - w / 2, y + 14, buf, CENTER);
}

#define ST_Y   54
#define ST_ROW 70
uint8_t stockSel = 0;

void drawStocksPage() {
  drawHeader();
  const StockStats &k = MAC.st;
  if (!k.any) {
    text(u8g2_font_helvB14_tf, UPC, W / 2, 200, "Stocks", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 230, "Waiting for prices...", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 252, "(the Mac needs an internet connection)", CENTER);
    return;
  }
  char buf[32], name[28];
  for (int i = 0; i < k.n; i++) {
    const Stock &s = k.s[i];
    int y = ST_Y + i * ST_ROW;
    gfx->fillRoundRect(12, y, 296, ST_ROW - 4, 12, CARD);
    text(u8g2_font_helvB12_tf, TXT, 24, y + 24, s.sym);
    strlcpy(name, s.name, sizeof(name));
    while (strlen(name) > 3 && textWidth(u8g2_font_helvR08_tf, name) > 100) name[strlen(name) - 1] = 0;
    text(u8g2_font_helvR08_tf, MUTED, 24, y + 40, name);
    gfx->fillCircle(27, y + 53, 3, s.open ? UPC : GRID);
    text(u8g2_font_helvR08_tf, MUTED, 35, y + 57, s.open ? "Open" : "Closed");
    stockGraph(s, 130, y + 10, 84, 46, false);
    fmtPrice(buf, sizeof(buf), s.price, s.dp);
    text(u8g2_font_helvB12_tf, TXT, 296, y + 26, buf, RIGHT);
    changeChip(296, y + 36, 70, stChange(s));
  }
  int y = ST_Y + k.n * ST_ROW + 14;
  if (y < 470) text(u8g2_font_helvR08_tf, MUTED, W / 2, y, "Tap a symbol for its chart", CENTER);
}

void drawStockDetail() {
  const StockStats &k = MAC.st;
  if (stockSel >= k.n) {
    detailHeader("Stocks", nullptr, TXT);
    return;
  }
  const Stock &s = k.s[stockSel];
  char buf[48], a[24], b[24];
  bool up = s.price >= s.prev;
  fmtPrice(buf, sizeof(buf), s.price, s.dp);
  detailHeader(s.sym, buf, TXT);
  snprintf(buf, sizeof(buf), "%s  -  %s", s.name, s.exch);
  if (live()) text(u8g2_font_helvR08_tf, MUTED, 34, 52, buf);

  // Change + chart of today's session
  gfx->fillRoundRect(12, 60, 296, 214, 12, CARD);
  fmtPrice(a, sizeof(a), fabsf(s.price - s.prev), s.dp);
  snprintf(buf, sizeof(buf), "%s%s  (%+.2f%%)", up ? "+" : "-", a, stChange(s));
  text(u8g2_font_helvB14_tf, up ? UPC : DOWNC, 24, 86, buf);
  gfx->fillCircle(214, 80, 4, s.open ? UPC : GRID);
  if (s.open) strcpy(buf, "Market open");
  else if (MAC.timeSet && s.t) {
    fmtClock(a, sizeof(a), s.t);
    snprintf(buf, sizeof(buf), "Closed %s", a);
  } else strcpy(buf, "Closed");
  text(u8g2_font_helvR08_tf, MUTED, 296, 84, buf, RIGHT);
  gridLines(22, 100, 276, 146);
  stockGraph(s, 22, 100, 276, 146, true);
  if (MAC.timeSet && s.end > s.start) {
    fmtClock(a, sizeof(a), s.start);
    text(u8g2_font_helvR08_tf, MUTED, 22, 264, a);
    fmtClock(a, sizeof(a), s.end);
    text(u8g2_font_helvR08_tf, MUTED, 298, 264, a, RIGHT);
    text(u8g2_font_helvR08_tf, MUTED, W / 2, 264, "Your time", CENTER);
  }

  // Numbers
  gfx->fillRoundRect(12, 280, 296, 194, 12, CARD);
  int y = 304;
  fmtPrice(buf, sizeof(buf), s.prev, s.dp);
  infoRow(y, "Previous close", buf);
  y += 24;
  fmtPrice(a, sizeof(a), s.lo, s.dp);
  fmtPrice(b, sizeof(b), s.hi, s.dp);
  snprintf(buf, sizeof(buf), "%s - %s", a, b);
  infoRow(y, "Day range", s.hi > 0 ? buf : "--");
  y += 24;
  fmtPrice(a, sizeof(a), s.l52, s.dp);
  fmtPrice(b, sizeof(b), s.h52, s.dp);
  snprintf(buf, sizeof(buf), "%s - %s", a, b);
  infoRow(y, "52-week range", s.h52 > 0 ? buf : "--");
  y += 24;
  fmtTok(buf, sizeof(buf), s.vol);
  infoRow(y, "Volume", s.vol > 0 ? buf : "--");
  y += 24;
  infoRow(y, "Currency", s.cur[0] ? s.cur : "--");
  y += 24;
  if (MAC.timeSet && s.t) {
    time_t t = s.t + MAC.tzOffset;
    struct tm tm;
    gmtime_r(&t, &tm);
    snprintf(buf, sizeof(buf), "%s %d %s, %02d:%02d", WD3[tm.tm_wday], tm.tm_mday, MON3[tm.tm_mon], tm.tm_hour,
             tm.tm_min);
  } else strcpy(buf, "--");
  infoRow(y, "Last trade", buf);
  y += 24;
  if (MAC.timeSet && k.updated) fmtClock(buf, sizeof(buf), k.updated);
  else strcpy(buf, "--");
  infoRow(y, "Updated", buf);
  text(u8g2_font_helvR08_tf, MUTED, W / 2, 466, "Yahoo Finance - prices may be delayed", CENTER);
}

// ---- Page: Now Playing (Apple Music / Spotify) ----
#define ART_X 60
#define ART_Y 58
#define NP_BTN_Y 418  // centre line of the prev / play / next buttons

// Text that isn't plain ASCII (Thai titles etc.) uses THAI_FONT: the Helvetica fonts are Latin only
bool ascii(const char *s) {
  for (; *s; s++)
    if (*s & 0x80) return false;
  return true;
}
const uint8_t *fontFor(const char *s, const uint8_t *latin) { return ascii(s) ? latin : THAI_FONT; }

// Shortens s with "..." until it fits in maxW pixels
void fitText(char *s, const uint8_t *font, int maxW) {
  if (textWidth(font, s) <= maxW) return;
  size_t n = strlen(s);
  while (n > 1) {
    do n--;
    while (n > 0 && (s[n] & 0xC0) == 0x80);  // don't cut a UTF-8 character in half
    s[n] = 0;
    char t[72];
    snprintf(t, sizeof(t), "%s...", s);
    if (textWidth(font, t) <= maxW) {
      strcpy(s, t);
      return;
    }
  }
}

void fmtMinSec(char *buf, size_t n, float sec) {
  int s = max(0, (int)sec);
  snprintf(buf, n, "%d:%02d", s / 60, s % 60);
}

float npPosition() {
  const NowPlaying &n = MAC.np;
  float p = n.position + (n.playing ? (millis() - n.at) / 1000.0f : 0);
  return n.duration > 0 ? min(p, n.duration) : p;
}

void drawNowPlaying() {
  drawHeader();
  const NowPlaying &n = MAC.np;
  if (!n.any) {
    gfx->fillRoundRect(ART_X, ART_Y, ART_MAX, ART_MAX, 16, CARD);
    // music note
    gfx->fillCircle(ART_X + 82, ART_Y + 132, 18, GRID);
    gfx->fillRect(ART_X + 96, ART_Y + 56, 6, 78, GRID);
    gfx->fillTriangle(ART_X + 96, ART_Y + 56, ART_X + 134, ART_Y + 72, ART_X + 96, ART_Y + 84, GRID);
    text(u8g2_font_helvB14_tf, TXT, W / 2, 300, "Nothing playing", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 326, "Play something in Apple Music or Spotify", CENTER);
    return;
  }
  char buf[72];

  // Artwork (or a placeholder while it loads)
  if (artPixels && artLoadedId && artLoadedId == n.artId && artW && artH) {
    gfx->draw16bitRGBBitmap(ART_X + (ART_MAX - artW) / 2, ART_Y + (ART_MAX - artH) / 2, artPixels, artW, artH);
  } else {
    gfx->fillRoundRect(ART_X, ART_Y, ART_MAX, ART_MAX, 16, CARD);
    gfx->fillCircle(ART_X + 82, ART_Y + 132, 18, GRID);
    gfx->fillRect(ART_X + 96, ART_Y + 56, 6, 78, GRID);
  }

  // Song
  const uint8_t *f = fontFor(n.title, u8g2_font_helvB14_tf);
  strlcpy(buf, n.title, sizeof(buf));
  fitText(buf, f, 292);
  text(f, TXT, W / 2, 286, buf, CENTER);
  f = fontFor(n.artist, u8g2_font_helvR12_tf);
  strlcpy(buf, n.artist, sizeof(buf));
  fitText(buf, f, 292);
  text(f, ACCENT, W / 2, 308, buf, CENTER);
  f = fontFor(n.album, u8g2_font_helvR10_tf);
  strlcpy(buf, n.album, sizeof(buf));
  fitText(buf, f, 292);
  text(f, MUTED, W / 2, 328, buf, CENTER);

  // Progress
  float pos = npPosition();
  gfx->fillRoundRect(24, 344, 272, 6, 3, GRID);
  if (n.duration > 0) {
    int w = (int)(272 * constrain(pos / n.duration, 0.0f, 1.0f));
    if (w > 0) gfx->fillRoundRect(24, 344, w, 6, 3, TXT);
    gfx->fillCircle(24 + w, 347, 6, TXT);
    fmtMinSec(buf, sizeof(buf), pos);
    text(u8g2_font_helvR08_tf, MUTED, 24, 368, buf);
    snprintf(buf, sizeof(buf), "-");
    fmtMinSec(buf + 1, sizeof(buf) - 1, n.duration - pos);
    text(u8g2_font_helvR08_tf, MUTED, 296, 368, buf, RIGHT);
  }

  // Buttons: previous, play / pause, next
  int cy = NP_BTN_Y;
  for (int d = 0; d < 2; d++) {  // |<<   >>|
    int s = d ? 1 : -1, x = W / 2 + s * 92;
    gfx->fillTriangle(x - s * 16, cy - 11, x - s * 16, cy + 11, x - s * 2, cy, TXT);  // points outwards
    gfx->fillTriangle(x - s * 2, cy - 11, x - s * 2, cy + 11, x + s * 12, cy, TXT);
    gfx->fillRect(s > 0 ? x + 12 : x - 16, cy - 11, 4, 23, TXT);
  }
  gfx->fillCircle(W / 2, cy, 32, TXT);
  if (n.playing) {
    gfx->fillRect(W / 2 - 11, cy - 13, 8, 26, BG);
    gfx->fillRect(W / 2 + 3, cy - 13, 8, 26, BG);
  } else {
    gfx->fillTriangle(W / 2 - 9, cy - 15, W / 2 - 9, cy + 15, W / 2 + 15, cy, BG);
  }
  text(u8g2_font_helvR08_tf, MUTED, W / 2, 470, n.app, CENTER);
}

// ---- Page: Calendar (the Mac's Calendar app: today and tomorrow) ----
// Local midnight (Mac's time zone) of the day containing t
long dayStart(long t) {
  long local = t + MAC.tzOffset;
  return local - ((local % 86400) + 86400) % 86400 - MAC.tzOffset;
}

void fmtDuration(char *buf, size_t n, long sec) {
  long m = (sec + 59) / 60;
  if (m < 60) snprintf(buf, n, "%ld min", m);
  else if (m % 60 == 0) snprintf(buf, n, "%ld h", m / 60);
  else snprintf(buf, n, "%ldh %02ldm", m / 60, m % 60);
}

void drawCalendarPage() {
  drawHeader();
  const CalStats &c = MAC.cal;
  if (!c.any || !MAC.timeSet) {
    text(u8g2_font_helvB14_tf, ACCENT, W / 2, 200, "Calendar", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 230, "Waiting for the Mac...", CENTER);
    return;
  }
  if (!c.access) {
    text(u8g2_font_helvB14_tf, ACCENT, W / 2, 190, "Calendar", CENTER);
    const char *lines[] = {"Mac Buddy needs access to Calendar.", "On the Mac, open System Settings >",
                           "Privacy & Security > Calendars", "and turn on Mac Buddy."};
    for (int i = 0; i < 4; i++) text(u8g2_font_helvR10_tf, MUTED, W / 2, 222 + i * 20, lines[i], CENTER);
    return;
  }
  long now = time(nullptr), today = dayStart(now);
  char buf[72], a[16], b[16];

  // Next timed event (or the current one): big card with a countdown
  int next = -1;
  for (int i = 0; i < c.n && next < 0; i++)
    if (!c.ev[i].allDay && c.ev[i].end > now) next = i;
  gfx->fillRoundRect(12, 54, 296, 116, 12, CARD);
  if (next >= 0) {
    const CalEvent &e = c.ev[next];
    bool on = e.start <= now;
    gfx->fillRoundRect(12, 54, 6, 116, 3, e.color);
    text(u8g2_font_helvB08_tf, on ? CPUC : MUTED, 28, 72, on ? "NOW" : dayStart(e.start) == today ? "NEXT" : "TOMORROW");
    const uint8_t *f = fontFor(e.title, u8g2_font_helvB14_tf);
    strlcpy(buf, e.title, sizeof(buf));
    fitText(buf, f, 268);
    text(f, TXT, 28, 96, buf);
    fmtClock(a, sizeof(a), e.start);
    fmtClock(b, sizeof(b), e.end);
    snprintf(buf, sizeof(buf), "%s - %s", a, b);
    text(u8g2_font_helvR10_tf, MUTED, 28, 116, buf);
    if (e.where[0]) {
      const uint8_t *wf = fontFor(e.where, u8g2_font_helvR10_tf);
      int wx = 28 + textWidth(u8g2_font_helvR10_tf, "00:00 - 00:00   ");
      strlcpy(buf, e.where, sizeof(buf));
      fitText(buf, wf, 296 - wx);
      text(wf, MUTED, wx, 116, buf);
    }
    if (on) {
      fmtDuration(a, sizeof(a), e.end - now);
      snprintf(buf, sizeof(buf), "%s left", a);
      float frac = constrain((float)(now - e.start) / max(1L, e.end - e.start), 0.0f, 1.0f);
      gfx->fillRoundRect(28, 130, 268, 8, 4, GRID);
      gfx->fillRoundRect(28, 130, max(8, (int)(268 * frac)), 8, 4, e.color);
      text(u8g2_font_helvB12_tf, CPUC, 28, 160, buf);
    } else {
      fmtDuration(a, sizeof(a), e.start - now);
      snprintf(buf, sizeof(buf), "in %s", a);
      text(u8g2_font_helvB18_tf, e.start - now <= 600 ? C_UP : ACCENT, 28, 156, buf);
    }
  } else {
    text(u8g2_font_helvB14_tf, TXT, 28, 104, "No more meetings");
    text(u8g2_font_helvR10_tf, MUTED, 28, 128, "Nothing else today or tomorrow.");
  }

  // Agenda: today, then tomorrow
  int y = 192;
  long shownDay = -1;
  for (int i = 0; i < c.n && y < 470; i++) {
    const CalEvent &e = c.ev[i];
    if (i == next) continue;
    long d = max(dayStart(e.start), today);
    if (d != shownDay) {
      if (y > 440) break;
      shownDay = d;
      text(u8g2_font_helvB08_tf, MUTED, 16, y, d == today ? "TODAY" : "TOMORROW");
      gfx->drawFastHLine(16 + textWidth(u8g2_font_helvB08_tf, d == today ? "TODAY" : "TOMORROW") + 8, y - 4,
                         296 - textWidth(u8g2_font_helvB08_tf, d == today ? "TODAY" : "TOMORROW") - 8, GRID);
      y += 22;
    }
    if (e.allDay) strcpy(a, "All day");
    else fmtClock(a, sizeof(a), e.start);
    text(u8g2_font_helvB10_tf, e.start <= now && !e.allDay ? CPUC : TXT, 16, y, a);
    gfx->fillCircle(76, y - 5, 4, e.color);
    const uint8_t *f = fontFor(e.title, u8g2_font_helvR10_tf);
    strlcpy(buf, e.title, sizeof(buf));
    fitText(buf, f, 216);
    text(f, TXT, 88, y + (f == THAI_FONT ? 2 : 0), buf);
    y += 26;
  }
  if (c.n == 0 || (c.n == 1 && next == 0))
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 230, "Your calendar is clear.", CENTER);
}

// ---- Page: Clock (big time, world clocks, a summary of the other pages) ----
int nextEventIndex(long now) {
  for (int i = 0; i < MAC.cal.n; i++)
    if (!MAC.cal.ev[i].allDay && MAC.cal.ev[i].end > now) return i;
  return -1;
}

void noteIcon(int x, int y, uint16_t c) {  // small music note, (x, y) = note head centre
  gfx->fillCircle(x, y, 5, c);
  gfx->fillRect(x + 3, y - 18, 3, 18, c);
  gfx->fillTriangle(x + 3, y - 18, x + 13, y - 13, x + 3, y - 9, c);
}

void drawClockPage() {
  drawHeader(false);
  if (!MAC.timeSet) {
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 230, "Waiting for the time from the Mac...", CENTER);
    return;
  }
  long now = time(nullptr);
  time_t lt = now + MAC.tzOffset;
  struct tm tm;
  gmtime_r(&lt, &tm);
  char buf[72], a[24];

  // Time: each digit in a fixed-width cell (logisoso's digits differ in width), centred as a whole
  {
    const uint8_t *f = u8g2_font_logisoso78_tn;
    int dw = 0;
    for (char d = '0'; d <= '9'; d++) {
      char one[2] = {d, 0};
      dw = max(dw, (int)textWidth(f, one));
    }
    int gap = 6, cw = textWidth(f, ":"), total = 4 * dw + 2 * gap + 2 * gap + cw;
    int x = (W - total) / 2;
    char digits[5] = {(char)('0' + tm.tm_hour / 10), (char)('0' + tm.tm_hour % 10), ':',
                      (char)('0' + tm.tm_min / 10), (char)('0' + tm.tm_min % 10)};
    for (int i = 0; i < 5; i++) {
      char one[2] = {digits[i], 0};
      if (i == 2) {
        x += gap;
        text(f, TXT, x + cw / 2, 148, one, CENTER);
        x += cw + gap;
      } else {
        text(f, TXT, x + dw / 2, 148, one, CENTER);
        x += dw + (i == 0 || i == 3 ? gap : 0);
      }
    }
  }
  gfx->fillRoundRect(60, 164, 200, 4, 2, GRID);
  gfx->fillRoundRect(60, 164, max(4, 200 * (tm.tm_sec + 1) / 60), 4, 2, ACCENT);
  snprintf(buf, sizeof(buf), "%s, %d %s", WDAY[tm.tm_wday], tm.tm_mday, MONTH[tm.tm_mon]);
  text(u8g2_font_helvB12_tf, MUTED, W / 2, 194, buf, CENTER);

  // World clocks: the Weather cities
  const WxStats &w = MAC.wx;
  int y = 212;
  if (w.any) {
    int k = w.n, cw = (296 - 6 * (k - 1)) / k;
    for (int i = 0; i < k; i++) {
      const WxCity &c = w.city[i];
      int x = 12 + i * (cw + 6);
      gfx->fillRoundRect(x, y, cw, 62, 10, CARD);
      char name[24];
      strlcpy(name, c.name, sizeof(name));
      fitText(name, u8g2_font_helvR08_tf, cw - 12);
      text(u8g2_font_helvR08_tf, MUTED, x + cw / 2, y + 16, name, CENTER);
      time_t ct = now + c.tz;
      struct tm ctm;
      gmtime_r(&ct, &ctm);
      snprintf(a, sizeof(a), "%02d:%02d", ctm.tm_hour, ctm.tm_min);
      text(u8g2_font_helvB14_tf, TXT, x + cw / 2, y + 38, a, CENTER);
      long d = c.tz - MAC.tzOffset;
      if (d == 0) strcpy(a, "Same time");
      else if (d % 3600 == 0) snprintf(a, sizeof(a), "%+ldh", d / 3600);
      else snprintf(a, sizeof(a), "%+ldh%02ld", d / 3600, labs(d) % 3600 / 60);
      if (ctm.tm_mday != tm.tm_mday) {  // "+9h Tue"
        strlcat(a, " ", sizeof(a));
        strlcat(a, WD3[ctm.tm_wday], sizeof(a));
      }
      text(u8g2_font_helvR08_tf, MUTED, x + cw / 2, y + 54, a, CENTER);
    }
    y += 70;
  }

  // Summary: weather, next meeting, now playing
  int rows = 0, top = y;
  bool hasWx = w.any, hasNp = MAC.np.any;
  int ne = MAC.cal.access ? nextEventIndex(now) : -1;
  rows = hasWx + (ne >= 0) + hasNp;
  if (!rows) {
    text(u8g2_font_helvR10_tf, MUTED, W / 2, y + 40, "Turn on Weather, Calendar or Now Playing", CENTER);
    text(u8g2_font_helvR10_tf, MUTED, W / 2, y + 60, "in Mac Buddy Settings to see them here.", CENTER);
    return;
  }
  int rh = min(62, (474 - top) / rows);
  gfx->fillRoundRect(12, top, 296, rh * rows, 12, CARD);
  if (hasWx) {
    const WxCity &c = w.city[0];
    wxIcon(42, y + rh / 2, 16, c.code, c.day, CARD);
    text(u8g2_font_helvR08_tf, MUTED, 70, y + rh / 2 - 8, c.name);
    fmtDeg(a, sizeof(a), c.temp);
    snprintf(buf, sizeof(buf), "%s  %s", a, wxText(c.code));
    text(u8g2_font_helvB12_tf, TXT, 70, y + rh / 2 + 12, buf);
    if (c.aqi >= 0) {
      const AqiBand &b = aqiBand(c.aqi);
      gfx->fillRoundRect(248, y + rh / 2 - 13, 48, 26, 8, b.bg);
      snprintf(a, sizeof(a), "%d", c.aqi);
      text(u8g2_font_helvB10_tf, b.fg, 272, y + rh / 2 + 5, a, CENTER);
    }
    y += rh;
  }
  if (ne >= 0) {
    if (y > top) gfx->drawFastHLine(24, y, 272, GRID);
    const CalEvent &e = MAC.cal.ev[ne];
    gfx->fillRoundRect(36, y + rh / 2 - 14, 8, 28, 4, e.color);
    if (e.start <= now) {
      fmtDuration(a, sizeof(a), e.end - now);
      snprintf(buf, sizeof(buf), "Now - %s left", a);
    } else {
      fmtClock(a, sizeof(a), e.start);
      char in[16];
      fmtDuration(in, sizeof(in), e.start - now);
      snprintf(buf, sizeof(buf), "%s%s - in %s", dayStart(e.start) == dayStart(now) ? "" : "Tomorrow ", a, in);
    }
    text(u8g2_font_helvR08_tf, e.start <= now ? CPUC : MUTED, 70, y + rh / 2 - 8, buf);
    const uint8_t *f = fontFor(e.title, u8g2_font_helvB12_tf);
    strlcpy(buf, e.title, sizeof(buf));
    fitText(buf, f, 226);
    text(f, TXT, 70, y + rh / 2 + 12, buf);
    y += rh;
  }
  if (hasNp) {
    if (y > top) gfx->drawFastHLine(24, y, 272, GRID);
    const NowPlaying &n = MAC.np;
    noteIcon(38, y + rh / 2 + 8, n.playing ? ACCENT : MUTED);
    const uint8_t *f = fontFor(n.artist, u8g2_font_helvR08_tf);
    strlcpy(buf, n.artist, sizeof(buf));
    fitText(buf, f, 226);
    text(f, MUTED, 70, y + rh / 2 - 8, buf);
    f = fontFor(n.title, u8g2_font_helvB12_tf);
    strlcpy(buf, n.title, sizeof(buf));
    fitText(buf, f, 226);
    text(f, TXT, 70, y + rh / 2 + 12, buf);
  }
}

// ---- Page grid: jump straight to any main page ----
#define TILE_W 140
#define TILE_H 92
#define TILE_Y 60
const char *pageName(Page p) {
  switch (p) {
    case PG_OVERVIEW: return "Mac stats";
    case PG_CLAUDE: return "Claude Code";
    case PG_WEATHER: return "Weather";
    case PG_STOCKS: return "Stocks";
    case PG_NOW: return "Now Playing";
    case PG_CAL: return "Calendar";
    case PG_CLOCK: return "Clock";
    default: return "";
  }
}

void pageIcon(Page p, int cx, int cy, uint16_t bg) {
  switch (p) {
    case PG_OVERVIEW:
      for (int i = 0; i < 4; i++) {
        int h = (int[]){14, 26, 18, 32}[i];
        gfx->fillRoundRect(cx - 18 + i * 10, cy + 14 - h, 7, h, 2, (uint16_t[]){CPUC, GPUC, RAMC, ACCENT}[i]);
      }
      break;
    case PG_CLAUDE:
      for (int i = 0; i < 6; i++) {
        float an = i * PI / 6;
        int dx = cosf(an) * 15, dy = sinf(an) * 15;
        for (int d = -1; d <= 1; d++) gfx->drawLine(cx - dx + d, cy - dy, cx + dx + d, cy + dy, CLAUDEC);
      }
      break;
    case PG_WEATHER: wxIcon(cx, cy, 20, 2, true, bg); break;
    case PG_STOCKS: {
      int xs[] = {-18, -8, 0, 8, 18}, ys[] = {10, 0, 6, -6, -12};
      for (int i = 0; i < 4; i++)
        for (int d = 0; d < 3; d++)
          gfx->drawLine(cx + xs[i], cy + ys[i] + d, cx + xs[i + 1], cy + ys[i + 1] + d, UPC);
      break;
    }
    case PG_NOW: noteIcon(cx - 4, cy + 8, ACCENT); break;
    case PG_CAL:
      gfx->fillRoundRect(cx - 16, cy - 13, 32, 28, 5, TXT);
      gfx->fillRoundRect(cx - 16, cy - 13, 32, 9, 4, DOWNC);
      gfx->fillRect(cx - 16, cy - 7, 32, 3, DOWNC);
      for (int i = 0; i < 3; i++) gfx->fillRect(cx - 11 + i * 9, cy + 1, 5, 4, BG);
      for (int i = 0; i < 2; i++) gfx->fillRect(cx - 11 + i * 9, cy + 8, 5, 4, BG);
      break;
    case PG_CLOCK:
      gfx->fillCircle(cx, cy, 16, TXT);
      gfx->fillCircle(cx, cy, 13, bg);
      for (int d = -1; d <= 1; d++) {
        gfx->drawLine(cx + d, cy, cx + d, cy - 10, TXT);
        gfx->drawLine(cx, cy + d, cx + 8, cy + d, TXT);
      }
      break;
    default: break;
  }
}

void drawLauncher() {
  text(u8g2_font_helvB14_tf, TXT, 14, 34, "Pages");
  for (int d = 0; d < 3; d++) {  // close (x)
    gfx->drawLine(286 + d, 18, 302 + d, 34, MUTED);
    gfx->drawLine(302 + d, 18, 286 + d, 34, MUTED);
  }
  for (int i = 0; i < mainCount(); i++) {
    Page p = mainAt(i);
    int x = 12 + (i % 2) * (TILE_W + 16), y = TILE_Y + (i / 2) * (TILE_H + 8);
    bool cur = p == lastMain;
    gfx->fillRoundRect(x, y, TILE_W, TILE_H, 14, cur ? GRID : CARD);
    pageIcon(p, x + TILE_W / 2, y + 36, cur ? GRID : CARD);
    text(u8g2_font_helvB10_tf, TXT, x + TILE_W / 2, y + 78, pageName(p), CENTER);
  }
}

// ---- Page: About This Mac (tap the Mac name at the top) ----
void laptopIcon(int x, int y, uint16_t c) {
  gfx->fillRoundRect(x + 8, y, 56, 38, 4, c);
  gfx->fillRect(x + 12, y + 4, 48, 30, BG);
  gfx->fillRoundRect(x, y + 40, 72, 6, 3, c);
}

void infoRow(int y, const char *label, const char *value) {
  text(u8g2_font_helvR10_tf, MUTED, 24, y, label);
  text(u8g2_font_helvB10_tf, TXT, 296, y, value, RIGHT);
}

void drawInfoPage() {
  detailHeader("About", nullptr, TXT);
  const MacInfo &m = MAC.info;
  if (!m.any) {
    text(u8g2_font_helvR10_tf, MUTED, W / 2, 230, "Waiting for details from the Mac...", CENTER);
    return;
  }
  char buf[48], name[48];

  // Model: "MacBook Air (15-inch, M4, 2025)" -> big name + details below
  gfx->fillRoundRect(12, 56, 296, 120, 12, CARD);
  strlcpy(name, m.model, sizeof(name));
  char *paren = strstr(name, " (");
  const char *detail = "";
  if (paren) {
    *paren = 0;
    detail = paren + 2;
    char *close = strrchr((char *)detail, ')');
    if (close) *close = 0;
  }
  text(u8g2_font_helvB18_tf, TXT, 24, 90, name);
  text(u8g2_font_helvR12_tf, MUTED, 24, 114, detail);
  text(u8g2_font_helvR10_tf, TXT, 24, 142, m.os);
  text(u8g2_font_helvR08_tf, MUTED, 24, 162, MAC.host);
  laptopIcon(222, 118, GRID);

  // Specs
  gfx->fillRoundRect(12, 182, 296, 232, 12, CARD);
  int y = 206;
  infoRow(y, "Chip", m.chip);
  y += 24;
  if (m.cpuP) snprintf(buf, sizeof(buf), "%d cores (%dP + %dE)", m.cpuN, m.cpuP, m.cpuE);
  else snprintf(buf, sizeof(buf), "%d cores", m.cpuN);
  infoRow(y, "CPU", buf);
  y += 24;
  snprintf(buf, sizeof(buf), "%d cores%s%s", m.gpuN, m.metal[0] ? ", " : "", m.metal);
  infoRow(y, "GPU", m.gpuN ? buf : "--");
  y += 24;
  infoRow(y, "Memory", m.mem);
  y += 24;
  fmtGB(buf, sizeof(buf), MAC.diskTotal);
  infoRow(y, "Storage", MAC.diskTotal > 0 ? buf : "--");
  y += 24;
  infoRow(y, "Display", m.display[0] ? m.display : "--");
  y += 24;
  infoRow(y, "Model ID", m.modelId);
  y += 24;
  long up = MAC.timeSet && m.boot ? (long)time(nullptr) - m.boot : 0;
  if (up > 0) snprintf(buf, sizeof(buf), "%ldd %ldh %ldm", up / 86400, up / 3600 % 24, up / 60 % 60);
  else strcpy(buf, "--");
  infoRow(y, "Uptime", buf);
  y += 24;
  if (m.batteryCycles >= 0) snprintf(buf, sizeof(buf), "%s, %d cycles", m.battery, m.batteryCycles);
  else strcpy(buf, "No battery");
  infoRow(y, "Battery", buf);

  text(u8g2_font_helvR08_tf, MUTED, W / 2, 466, "Mac Buddy  -  firmware v" FW_VERSION, CENTER);
}

// ---- Stock price-line alert: the whole screen flashes until Dismiss is tapped ----
static uint32_t alertDismissed = 0;  // hidden at once on tap, before the Mac hears about it
#define ALERT_BTN_Y 384
#define ALERT_BTN_H 64

bool alertShowing() { return MAC.alert.any && MAC.alert.id != alertDismissed; }

void dismissAlert() {
  alertDismissed = MAC.alert.id;
  macPrintf("ALERTOK %lu\n", (unsigned long)MAC.alert.id);
}

void drawAlert() {
  const StockAlert &a = MAC.alert;
  bool on = (millis() / 500) % 2 == 0;  // flash twice a second
  uint16_t dirC = a.up ? UPC : DOWNC;
  uint16_t bg = on ? dirC : BG, fg = on ? BG : TXT, accent = on ? BG : dirC;
  gfx->fillScreen(bg);
  char buf[48];
  // Arrow
  int cx = W / 2, ty = 40, by = 120;
  if (a.up) gfx->fillTriangle(cx, ty, cx - 46, by, cx + 46, by, accent);
  else gfx->fillTriangle(cx, by, cx - 46, ty, cx + 46, ty, accent);
  text(u8g2_font_helvB18_tf, fg, W / 2, 168, a.up ? "CROSSED ABOVE" : "CROSSED BELOW", CENTER);
  text(u8g2_font_helvB24_tf, fg, W / 2, 214, a.sym, CENTER);
  text(fontFor(a.name, u8g2_font_helvR12_tf), fg, W / 2, 240, a.name, CENTER);
  snprintf(buf, sizeof(buf), "%.*f", a.dp, a.line);
  text(u8g2_font_helvR12_tf, fg, 40, 288, "Line");
  text(u8g2_font_helvB18_tf, fg, 280, 290, buf, RIGHT);
  snprintf(buf, sizeof(buf), "%.*f %s", a.dp, a.price, a.cur);
  text(u8g2_font_helvR12_tf, fg, 40, 324, "Now");
  text(u8g2_font_helvB18_tf, fg, 280, 326, buf, RIGHT);
  if (a.t > 0) {
    time_t t = a.t + MAC.tzOffset;
    struct tm tm;
    gmtime_r(&t, &tm);
    if (a.count > 1) snprintf(buf, sizeof(buf), "at %02d:%02d  -  %d more after this", tm.tm_hour, tm.tm_min, a.count - 1);
    else snprintf(buf, sizeof(buf), "at %02d:%02d", tm.tm_hour, tm.tm_min);
    text(u8g2_font_helvR10_tf, fg, W / 2, 358, buf, CENTER);
  }
  gfx->fillRoundRect(30, ALERT_BTN_Y, W - 60, ALERT_BTN_H, 16, on ? BG : TXT);
  text(u8g2_font_helvB18_tf, on ? dirC : BG, W / 2, ALERT_BTN_Y + 41, "Dismiss", CENTER);
}

// Bluetooth pairing: the Mac asks for this code the first time it connects
void drawPairing() {
  char buf[16];
  gfx->fillRoundRect(20, 150, 280, 180, 16, CARD);
  gfx->drawRoundRect(20, 150, 280, 180, 16, ACCENT);
  text(u8g2_font_helvB14_tf, TXT, W / 2, 186, "Bluetooth pairing", CENTER);
  text(u8g2_font_helvR10_tf, MUTED, W / 2, 210, "Type this code on your Mac:", CENTER);
  uint32_t k = blePasskey;
  snprintf(buf, sizeof(buf), "%03lu %03lu", (unsigned long)(k / 1000), (unsigned long)(k % 1000));
  text(u8g2_font_logisoso32_tn, ACCENT, W / 2, 272, buf, CENTER);
  text(u8g2_font_helvR08_tf, MUTED, W / 2, 308, "Only if you're connecting Mac Buddy right now", CENTER);
}

void render() {
  gfx->fillScreen(BG);
  if (!MAC.any) drawWaiting();
  else if (alertShowing()) drawAlert();
  else if (launcher) drawLauncher();
  else switch (page) {
      case PG_OVERVIEW: drawOverview(); break;
      case PG_CPU: drawCpuDetail(); break;
      case PG_GPU: drawGpuDetail(); break;
      case PG_MEM: drawMemDetail(); break;
      case PG_NET: drawNetDetail(); break;
      case PG_CLAUDE: drawClaudePage(); break;
      case PG_INFO: drawInfoPage(); break;
      case PG_WEATHER: drawWeatherList(); break;
      case PG_WX: drawWeatherDetail(); break;
      case PG_STOCKS: drawStocksPage(); break;
      case PG_STOCK: drawStockDetail(); break;
      case PG_NOW: drawNowPlaying(); break;
      case PG_CAL: drawCalendarPage(); break;
      case PG_CLOCK: drawClockPage(); break;
    }
  if (blePasskey) drawPairing();
  gfx->flush();
}

// ---- Backlight: bright while data flows, dim when the Mac goes quiet ----
uint32_t wokenAt = 0;
int duty = -1;
bool dimmed = false;

void applyBacklight() {
  uint32_t now = millis();
  uint32_t idle = MAC.cfg.idleDimMs;
  bool sending = MAC.any ? now - MAC.lastMs < DIM_AFTER : now < DIM_AFTER;
  bool touched = idle && now - wokenAt < idle;  // wokenAt = last touch
  bool active = (sending && (!idle || touched)) || (wokenAt && now - wokenAt < WAKE_FOR);
  dimmed = !active;
  int target = (active ? max((int)MAC.cfg.bright, DIM) : DIM) * 255 / 100;
  if (duty == target) return;
  if (duty < 0) duty = target;
  else {  // smooth fade
    int step = (target - duty) / 6;
    if (step == 0) step = target > duty ? 1 : -1;
    duty += step;
  }
  ledcWrite(0, duty);
}

// ---- Touch ----
bool readTouch(int &x, int &y) {
  static const uint8_t cmd[11] = {0xB5, 0xAB, 0xA5, 0x5A, 0, 0, 0, 0x08, 0, 0, 0};
  Wire.beginTransmission(TP_ADDR);
  Wire.write(cmd, sizeof(cmd));
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(TP_ADDR, 8) != 8) return false;
  uint8_t b[8];
  for (int i = 0; i < 8; i++) b[i] = Wire.read();
  if (b[1] == 0 || b[1] > 2) return false;
  x = ((b[2] & 0x0F) << 8) | b[3];
  y = ((b[4] & 0x0F) << 8) | b[5];
  return x < W && y < H;
}

void handleTap(int x, int y) {
  if (!MAC.any) return;
  if (launcher) {  // tap a tile to go there; anywhere else closes the grid
    launcher = false;
    for (int i = 0; i < mainCount(); i++) {
      int tx = 12 + (i % 2) * (TILE_W + 16), ty = TILE_Y + (i / 2) * (TILE_H + 8);
      if (x >= tx && x < tx + TILE_W && y >= ty && y < ty + TILE_H) page = mainAt(i);
    }
  } else if (isMain(page) && mainCount() > 1 && y >= 32 && y < 58 && x >= 100 && x < 220) {  // page dots
    launcher = true;
  } else if (isMain(page) && y < 36 && x < 220) {  // Mac name: About This Mac
    page = PG_INFO;
  } else if (page == PG_WEATHER) {
    if (y < WX_TOP || !MAC.wx.any) return;
    int off = y - WX_TOP + wxScroll, i = off / WX_STEP;
    if (i >= MAC.wx.n || off % WX_STEP >= WX_CARD) return;
    wxSel = i;
    page = PG_WX;
  } else if (page == PG_NOW) {
    if (y < NP_BTN_Y - 44 || y > NP_BTN_Y + 44 || !MAC.np.any) return;
    if (x < W / 2 - 50) macPrintf("NP prev\n");
    else if (x > W / 2 + 50) macPrintf("NP next\n");
    else {
      macPrintf("NP playpause\n");
      MAC.np.position = npPosition();  // show the change right away; the Mac confirms within a second
      MAC.np.at = millis();
      MAC.np.playing = !MAC.np.playing;
      MAC.np.holdUntil = millis() + 2000;  // ignore the Mac's older state meanwhile (no flicker)
    }
  } else if (page == PG_STOCKS) {
    int i = (y - ST_Y) / ST_ROW;
    if (y < ST_Y || i >= MAC.st.n) return;
    stockSel = i;
    page = PG_STOCK;
  } else if (!isMain(page)) {  // anywhere on a detail page goes back
    page = lastMain;
  } else if (page != PG_OVERVIEW) {  // other main pages (Claude, Calendar...) have no tap targets
    return;
  } else if (y >= CPU_Y && y < CPU_Y + CPU_H) {
    page = PG_CPU;
  } else if (y >= GPU_Y && y < GPU_Y + GPU_H) {
    page = PG_GPU;
  } else if (y >= MEM_Y && y < MEM_Y + MEM_H) {
    page = PG_MEM;
  } else if (y >= NET_Y && y < NET_Y + NET_H) {
    page = PG_NET;
  } else if (y >= 406 && x < 108) {  // CPU temp tile
    page = PG_CPU;
  } else {
    return;
  }
  render();
}

void pollTouch() {
  static bool down = false, wakeOnly = false, longFired = false, scrolling = false;
  static int scrollStart = 0;
  static uint32_t lastScrollDraw = 0;
  static int sx, sy, lx, ly;
  static uint32_t downAt = 0;
  int x, y;
  if (alertShowing()) {  // the alert takes every touch: only its button does anything
    static bool aDown = false;
    static int ay = 0;
    down = false;
    if (readTouch(x, y)) {
      aDown = true;
      ay = y;
      wokenAt = millis();
    } else if (aDown) {
      aDown = false;
      if (ay >= ALERT_BTN_Y - 16 && ay <= ALERT_BTN_Y + ALERT_BTN_H + 16) {
        dismissAlert();
        render();
      }
    }
    return;
  }
  if (readTouch(x, y)) {
    if (!down) {
      down = true;
      wakeOnly = dimmed;  // first touch on a dimmed screen only wakes it
      longFired = false;
      scrolling = false;
      scrollStart = wxScroll;
      downAt = millis();
      sx = lx = x;
      sy = ly = y;
    }
    lx = x;
    ly = y;
    wokenAt = millis();
    // Drag up/down on the Weather list scrolls it
    if (!wakeOnly && !launcher && page == PG_WEATHER && MAC.wx.any && sy >= WX_TOP && wxMaxScroll() > 0 &&
        (scrolling || (abs(ly - sy) > 12 && abs(ly - sy) > abs(lx - sx)))) {
      scrolling = true;
      int want = constrain(scrollStart - (ly - sy), 0, wxMaxScroll());
      if (want != wxScroll && millis() - lastScrollDraw > 30) {
        wxScroll = want;
        lastScrollDraw = millis();
        render();
      }
      return;
    }
    // Long press on a main page: open the page grid
    if (!longFired && !wakeOnly && !launcher && MAC.any && isMain(page) && millis() - downAt > 600 &&
        abs(lx - sx) < 20 && abs(ly - sy) < 20) {
      longFired = true;
      launcher = true;
      render();
    }
  } else if (down) {
    down = false;
    int dx = lx - sx, dy = ly - sy;
    if (wakeOnly || longFired) return;
    if (scrolling) {
      int want = constrain(scrollStart - dy, 0, wxMaxScroll());
      if (want != wxScroll) {
        wxScroll = want;
        render();
      }
      return;
    }
    if (MAC.any && dy > 60 && abs(dy) > abs(dx) && sy < 60 && isMain(page) && !launcher) {
      launcher = true;  // swipe down from the top edge: page grid
      render();
    } else if (launcher && dy < -60 && abs(dy) > abs(dx)) {
      launcher = false;  // swipe up closes it
      render();
    } else if (abs(dx) > 60 && abs(dx) > abs(dy) && isMain(page) && MAC.any && !launcher) {
      int n = mainCount(), i = max(0, mainIndex(page));
      Page next = mainAt((i + (dx < 0 ? 1 : n - 1)) % n);  // swipe left = next page
      if (next != page) {
        page = next;
        render();
      }
    } else if (abs(dx) < 40 && abs(dy) < 40) {
      handleTap(sx, sy);
    }
  }
}

// ---- Screenshots (driven by mac/screenshot.sh through the sender) ----
// "SHOT p" renders page p and holds it on screen; the Mac then pulls it in small blocks with
// "ROWS y n" (reply: "ROWS y n <byte sum>\n" + raw RGB565 little-endian) so the USB buffer never
// overflows, and ends with "DONE". Normal redraws pause meanwhile (max 10 s).
Page shotSaved;
uint32_t shotAt = 0;

void shotService() {
  if (shotRequest >= 0) {
    if (!shotActive) shotSaved = page;
    shotActive = true;
    page = (Page)constrain((int)shotRequest, 0, (int)PG_WX);
    shotRequest = -1;
    render();
    Serial.printf("SHOT %d %d\n", W, H);
    shotAt = millis();
  }
  if (rowsY >= 0) {
    int y = constrain((int)rowsY, 0, H - 1), n = constrain((int)rowsN, 1, H - y);
    rowsY = -1;
    const uint8_t *p = (const uint8_t *)(gfx->getFramebuffer() + y * W);
    size_t bytes = (size_t)n * W * 2;
    uint32_t sum = 0;
    for (size_t i = 0; i < bytes; i++) sum += p[i];
    Serial.printf("ROWS %d %d %u\n", y, n, sum);
    // Copy through internal RAM in small pieces and flush after each so the USB-serial FIFO keeps moving.
    static uint8_t chunk[64];
    size_t left = bytes;
    while (left) {
      size_t k = min(left, sizeof(chunk));
      memcpy(chunk, p, k);
      size_t done = 0;
      uint32_t t0 = millis();
      while (done < k && millis() - t0 < 1000) {
        size_t w = Serial.write(chunk + done, k - done);
        done += w;
        if (!w) delay(1);
      }
      p += k;
      left -= k;
    }
    shotAt = millis();
  }
  if (shotActive && (shotDone || millis() - shotAt > 10000)) {
    shotActive = false;
    page = shotSaved;
    render();
  }
  shotDone = false;
}

void setup() {
  Serial.setRxBufferSize(16384);
  Serial.begin(115200);
  // Never wait on USB: on Bluetooth the Mac may keep the port closed, and a full USB buffer would
  // stall the loop 100 ms per print (Bluetooth data then piles up and gets dropped)
  Serial.setTxTimeoutMs(0);
  WiFi.mode(WIFI_OFF);  // not needed: everything comes over USB or Bluetooth
  ledcSetup(0, 5000, 8);
  ledcAttachPin(LCD_BL, 0);
  applyBacklight();
  if (!gfx->begin()) Serial.println("gfx->begin() failed");
  gfx->setUTF8Print(true);
  Wire.begin(TP_SDA, TP_SCL, 400000);
  render();
  bleBegin();
  Serial.printf("Mac Monitor v%s ready\n", FW_VERSION);
}

void loop() {
  bool fresh = macPoll();
  macArtCheck();
  shotService();
  if (shotActive) return;  // hold the captured page still until the Mac has it

  if (MAC.cfg.changed) {  // pages changed in the Mac app's Settings
    MAC.cfg.changed = false;
    static bool first = true;  // first settings after start-up: open the first page
    if (isMain(page) && (first || mainIndex(page) < 0)) page = mainAt(0);
    first = false;
    if (mainIndex(lastMain) < 0) lastMain = mainAt(0);
  }
  if (goRequest >= 0) {  // "Show on Board" in the Mac app's menu
    Page p = mainPage(goRequest);
    goRequest = -1;
    if (mainIndex(p) >= 0) {
      page = p;
      launcher = false;
      wokenAt = millis();  // wakes the screen too
      render();
    }
  }
  // Back to the Clock page after a while without a touch (Settings > General)
  uint32_t home = MAC.cfg.homeMs;
  if (home && page != PG_CLOCK && mainIndex(PG_CLOCK) >= 0 && millis() - wokenAt > home && millis() > home) {
    page = PG_CLOCK;
    launcher = false;
    render();
  }
  if (isMain(page)) lastMain = page;
  static uint32_t shownKey = 0;  // a Bluetooth pairing code appeared or went away: show it now
  if (blePasskey != shownKey) {
    shownKey = blePasskey;
    wokenAt = millis();
    render();
  }

  static uint32_t lastTouchPoll = 0;
  if (millis() - lastTouchPoll >= 20) {
    lastTouchPoll = millis();
    pollTouch();
  }
  applyBacklight();

  static uint32_t lastSec = 0, lastFlash = 0;
  uint32_t s = millis() / 1000, flash = millis() / 500;
  if (alertShowing()) wokenAt = millis();  // keep the screen bright while it flashes
  if (fresh || s != lastSec || (alertShowing() && flash != lastFlash)) render();
  lastFlash = flash;  // redraw on new data, and each second for the clock / status
  lastSec = s;
  delay(5);
}

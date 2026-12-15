// Mac stats received over USB serial from mac/mac_monitor.py (one JSON line per second).
#pragma once
#include <Arduino.h>

#define FW_VERSION "2.20.0"  // the Mac app reads this with "HELLO" (see macPoll)

#define MAC_HIST  150  // seconds of history kept (detail pages show all of it)
#define OVERVIEW  60   // seconds shown on the overview graphs
#define MAX_CORES 16
#define TOP_N     5

struct TopProc {
  char name[28];
  float value;  // CPU % or memory GB
};

// Claude Code token usage (from Claude Code's local logs on the Mac; refreshed every 10 s)
struct ClaudeStats {
  bool any;
  float tdIn, tdOut, tdCacheRead, tdCacheWrite;  // today
  int tdReq;
  long bkStart, bkEnd;  // current 5-hour window (unix time)
  float bkIn, bkOut, bkCacheRead, bkCacheWrite;
  int bkReq, burn;  // requests, output tokens/min in the window
  bool bkActive;
  uint32_t perMin[60];  // output tokens per minute, last hour (oldest first)
  struct { char name[16]; float out; int req; } models[3];
  uint8_t nModels;
  struct { char name[20]; float tokens; } projects[4];
  uint8_t nProjects;
};

// "About This Mac" (static details, refreshed every 10 s)
struct MacInfo {
  bool any;
  char model[48], modelId[16], chip[20], mem[12], os[32], metal[12], display[28], battery[32];
  uint8_t cpuN, cpuP, cpuE, gpuN;
  int batteryCycles;
  long boot;  // unix time the Mac booted
};

// Weather from Open-Meteo, fetched by the Mac app (refreshed every 10 s, data every 15 min)
#define WX_CITIES 8
#define WX_HOURS  24
#define WX_DAYS   5
struct WxCity {
  char name[24], sunrise[6], sunset[6];
  float temp, feels, wind;
  int16_t code, hi, lo;  // code = WMO weather code
  uint8_t humidity, rain;  // %, today's max chance of rain
  bool day;
  int16_t aqi;  // US AQI (-1 = unknown)
  long tz;      // the city's UTC offset in seconds (Clock page)
  bool here;    // the Mac's current location
  float pm25;   // µg/m³
  uint8_t firstHour, weekday;  // hour of hourly[0]; weekday of days[0] (0 = Sunday)
  float hourTemp[WX_HOURS];
  uint8_t hourRain[WX_HOURS], nHours;
  struct { int16_t code, hi, lo; uint8_t rain; } days[WX_DAYS];
  uint8_t nDays;
};
struct WxStats {
  bool any;
  bool fahrenheit;
  char windUnit[6];
  long updated;  // unix time of the forecast fetch
  WxCity city[WX_CITIES];
  uint8_t n;
};

// Stock prices from Yahoo Finance, fetched by the Mac app (refreshed every 10 s, data every minute)
#define ST_MAX    6
#define ST_POINTS 49
struct Stock {
  char sym[16], name[28], exch[20], cur[6];
  float price, prev, hi, lo, h52, l52, vol;
  long t, start, end;  // last trade, session start/end (unix)
  bool open;
  uint8_t dp;          // decimals the price is quoted with
  float frac;          // share of the session the graph covers
  float g[ST_POINTS];  // intraday prices, oldest first
  uint8_t ng;
  float ln[4];         // price lines set in the Mac app (alerts)
  uint8_t nl;
};
struct StockStats {
  bool any;
  long updated;
  Stock s[ST_MAX];
  uint8_t n;
};

// A price line was crossed (the Mac decides, and sends it every second until it's dismissed)
struct StockAlert {
  bool any;
  uint32_t id;
  char sym[16], name[28], cur[6];
  float line, price;
  bool up;      // crossed above (else below)
  uint8_t dp;   // decimals
  long t;       // when (unix)
  uint8_t count;  // alerts waiting, this one included
};

// Now Playing (Apple Music / Spotify), every second. Artwork arrives separately as raw RGB565.
struct NowPlaying {
  bool any;  // something is playing or paused
  bool playing;
  char app[12], title[64], artist[48], album[48];
  float duration, position;  // seconds
  uint32_t at;               // millis() when position was received
  uint32_t artId;            // artwork the Mac says belongs to this track
  uint32_t holdUntil;        // after a tap on play / pause, keep that state until the Mac catches up
};
#define ART_MAX 200
#define ART_CHUNK 4096  // the Mac sends artwork in chunks this size and waits for "ARTACK <bytes>"
extern uint16_t *artPixels;  // ART_MAX x ART_MAX, in PSRAM: the artwork on screen (the next one loads into a second buffer)
extern volatile uint32_t artLoadedId;
extern volatile uint16_t artW, artH;

// Calendar: the rest of today and tomorrow (from the Mac's Calendar app), every 10 s
#define CAL_MAX 10
struct CalEvent {
  long start, end;  // unix time
  bool allDay;
  uint16_t color;   // the calendar's colour, RGB565
  char title[48], where[32];
};
struct CalStats {
  bool any;     // a payload arrived
  bool access;  // the Mac app may read Calendar
  CalEvent ev[CAL_MAX];
  uint8_t n;
};

// Settings from the Mac app (sent with every sample; defaults if the sender doesn't send them)
#define MAX_MAIN 8
struct BoardCfg {
  uint8_t pages[MAX_MAIN];  // main (swipe) pages in order: 0 Mac stats, 1 Claude Code, 2 Weather, 3 Stocks, 4 Now Playing, 5 Calendar, 6 Clock
  uint8_t nPages;
  uint8_t bright;           // backlight %
  uint32_t idleDimMs;       // dim after this long without a touch (0 = only when the Mac stops sending)
  uint32_t homeMs;          // go back to the Clock page after this long without a touch (0 = never)
  bool changed;             // pages changed since main.cpp last looked
};

struct MacStats {
  BoardCfg cfg;
  char host[32];
  // CPU
  float cpu, cpuUser, cpuSys, load[3];
  uint8_t cores[MAX_CORES], nCores, pCores;  // per-core %, first pCores are performance cores
  TopProc topCpu[TOP_N];
  uint8_t nTopCpu;
  float temp;  // CPU die temp in C (<= 0 if unknown)
  // GPU
  float gpu, gpuRender, gpuTiler, gpuMem, gpuAlloc;  // % (gpu < 0 = unknown), GB
  // Memory
  float ram, ramUsed, ramTotal;  // psutil view: %, GB, GB
  int memPressure, memLevel;     // pressure % (< 0 = unknown); level 0 normal, 1 warning, 2 critical
  float memApp, memWired, memComp, memCached, swap, swapTotal;  // GB, like Activity Monitor
  TopProc topMem[TOP_N];
  uint8_t nTopMem;
  // Network
  float rx, tx;            // bytes/s
  float rxTotal, txTotal;  // GB since the Mac booted
  char ifName[12], ifType[20], ip[16];
  // Power / disk
  int bat;  // % (-1 = no battery)
  bool charging, onAC;
  float diskUsed, diskTotal;  // GB
  // About This Mac
  MacInfo info;
  // Claude Code
  ClaudeStats claude;
  // Weather
  WxStats wx;
  // Stocks
  StockStats st;
  StockAlert alert;
  // Now Playing
  NowPlaying np;
  // Calendar
  CalStats cal;
  // Clock
  long tzOffset;  // Mac's UTC offset in seconds
  bool timeSet;   // clock has been set from the Mac
  // Bookkeeping + history ring buffers (head = next write slot)
  uint32_t lastMs;
  bool any;
  float hCpu[MAC_HIST], hGpu[MAC_HIST], hGpuMem[MAC_HIST], hMp[MAC_HIST], hRx[MAC_HIST], hTx[MAC_HIST];
  uint8_t head, count;
};

extern MacStats MAC;

// Reads pending serial bytes; returns true when a new sample was parsed.
bool macPoll();
void macPrintf(const char *fmt, ...);  // a reply line to the Mac, on the link it last spoke on
extern volatile int macLink;  // 1 USB, 2 Bluetooth
// Asks the Mac for missing Now Playing artwork (call from loop()).
void macArtCheck();
// True if a sample arrived in the last few seconds.
bool macLive();
// Screenshot requests from the Mac (main.cpp handles and clears them):
//   "SHOT <page>"  render that page and hold it   -> shotRequest
//   "ROWS <y> <n>" send n rows starting at y       -> rowsY / rowsN
//   "DONE"         back to normal                  -> shotDone
extern volatile int shotRequest, rowsY, rowsN;
// "go": the Mac's menu asked to show this main page (code); -1 = none
extern volatile int goRequest;
extern volatile bool shotDone;

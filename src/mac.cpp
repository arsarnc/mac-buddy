#include "mac.h"
#include <ArduinoJson.h>
#include <sys/time.h>
#include <stdarg.h>
#include "ble.h"

MacStats MAC = {{{0, 1}, 2, 80, 0, 0, false}};
volatile int shotRequest = -1, rowsY = -1, rowsN = 0;
volatile bool shotDone = false;
volatile int goRequest = -1;

#define MAX_PAGE_CODE 6

static char line[12288];  // the weather line with 8 cities is about 5 KB

uint16_t *artPixels = nullptr;
static uint16_t *artBack = nullptr;  // receives the next artwork; swapped in when complete, so the old one stays up
static uint32_t artNeedAt = 0;
volatile uint32_t artLoadedId = 0;
volatile uint16_t artW = 0, artH = 0;
// "ART <id> <w> <h> <bytes>" is followed by raw pixels; these track that transfer
static uint32_t artId = 0, artWant = 0, artGot = 0, artNextAck = 0;
static uint16_t artNW = 0, artNH = 0;
static size_t len = 0;

static uint8_t readTop(JsonArrayConst arr, TopProc *out) {
  uint8_t n = 0;
  for (JsonArrayConst row : arr) {
    if (n >= TOP_N) break;
    strlcpy(out[n].name, row[0] | "?", sizeof(out[n].name));
    out[n].value = row[1] | 0.0f;
    n++;
  }
  return n;
}

static void handleLine() {
  JsonDocument doc;
  if (deserializeJson(doc, line, len) || !doc["mac"].is<int>()) return;

  strlcpy(MAC.host, doc["host"] | "Mac", sizeof(MAC.host));

  JsonObjectConst cfg = doc["cfg"];
  if (!cfg.isNull()) {
    BoardCfg &b = MAC.cfg;
    uint8_t pages[MAX_MAIN], n = 0;
    for (JsonVariantConst v : cfg["pg"].as<JsonArrayConst>())
      if (n < MAX_MAIN && v.as<int>() >= 0 && v.as<int>() <= MAX_PAGE_CODE) pages[n++] = v.as<int>();
    if (n != b.nPages || memcmp(pages, b.pages, n)) {
      memcpy(b.pages, pages, n);
      b.nPages = n;
      b.changed = true;
    }
    b.bright = constrain(cfg["br"] | 80, 5, 100);
    b.idleDimMs = (uint32_t)(cfg["idle"] | 0) * 1000UL;
    b.homeMs = (uint32_t)(cfg["home"] | 0) * 1000UL;
  }

  MAC.cpu = doc["cpu"] | 0.0f;
  MAC.cpuUser = doc["cu"] | 0.0f;
  MAC.cpuSys = doc["cs"] | 0.0f;
  for (int i = 0; i < 3; i++) MAC.load[i] = doc["la"][i] | 0.0f;
  MAC.nCores = 0;
  for (JsonVariantConst c : doc["cores"].as<JsonArrayConst>())
    if (MAC.nCores < MAX_CORES) MAC.cores[MAC.nCores++] = c.as<int>();
  MAC.pCores = doc["pc"] | 0;
  MAC.nTopCpu = readTop(doc["tc"].as<JsonArrayConst>(), MAC.topCpu);
  MAC.temp = doc["tmp"] | -1.0f;

  MAC.gpu = doc["gpu"] | -1.0f;
  MAC.gpuRender = doc["gR"] | -1.0f;
  MAC.gpuTiler = doc["gT"] | -1.0f;
  MAC.gpuMem = doc["gpuM"] | 0.0f;
  MAC.gpuAlloc = doc["gA"] | 0.0f;

  MAC.ram = doc["ram"] | 0.0f;
  MAC.ramUsed = doc["ramU"] | 0.0f;
  MAC.ramTotal = doc["ramT"] | 0.0f;
  MAC.memPressure = doc["mp"] | -1;
  MAC.memLevel = doc["mpl"] | 0;
  MAC.memApp = doc["mApp"] | -1.0f;
  MAC.memWired = doc["mWir"] | 0.0f;
  MAC.memComp = doc["mCmp"] | 0.0f;
  MAC.memCached = doc["mCac"] | 0.0f;
  MAC.swap = doc["swp"] | 0.0f;
  MAC.swapTotal = doc["swT"] | 0.0f;
  MAC.nTopMem = readTop(doc["tm"].as<JsonArrayConst>(), MAC.topMem);

  MAC.rx = doc["rx"] | 0.0f;
  MAC.tx = doc["tx"] | 0.0f;
  MAC.rxTotal = doc["rxT"] | 0.0f;
  MAC.txTotal = doc["txT"] | 0.0f;
  if (doc["if"].is<const char *>()) {  // refreshed every 10 s
    strlcpy(MAC.ifName, doc["if"] | "", sizeof(MAC.ifName));
    strlcpy(MAC.ifType, doc["it"] | "", sizeof(MAC.ifType));
    strlcpy(MAC.ip, doc["ip"] | "", sizeof(MAC.ip));
  }

  JsonObjectConst inf = doc["info"];
  if (!inf.isNull()) {
    MacInfo &m = MAC.info;
    strlcpy(m.model, inf["mdl"] | "Mac", sizeof(m.model));
    strlcpy(m.modelId, inf["id"] | "", sizeof(m.modelId));
    strlcpy(m.chip, inf["chip"] | "", sizeof(m.chip));
    strlcpy(m.mem, inf["mem"] | "", sizeof(m.mem));
    strlcpy(m.os, inf["os"] | "", sizeof(m.os));
    strlcpy(m.metal, inf["metal"] | "", sizeof(m.metal));
    strlcpy(m.display, inf["disp"] | "", sizeof(m.display));
    strlcpy(m.battery, inf["bHl"] | "", sizeof(m.battery));
    m.cpuN = inf["cpuN"] | 0;
    m.cpuP = inf["cpuP"] | 0;
    m.cpuE = inf["cpuE"] | 0;
    m.gpuN = inf["gpuN"] | 0;
    m.batteryCycles = inf["bCyc"] | -1;
    const char *maxCap = inf["bMax"] | "";
    if (*maxCap && m.battery[0]) {  // "Good, 96%"
      strlcat(m.battery, ", ", sizeof(m.battery));
      strlcat(m.battery, maxCap, sizeof(m.battery));
    }
    m.boot = inf["boot"] | 0L;
    m.any = true;
  }

  JsonObjectConst cl = doc["cl"];
  if (!cl.isNull()) {
    ClaudeStats &c = MAC.claude;
    JsonArrayConst td = cl["td"], bk = cl["bk"];
    c.tdIn = td[0] | 0.0f;
    c.tdOut = td[1] | 0.0f;
    c.tdCacheRead = td[2] | 0.0f;
    c.tdCacheWrite = td[3] | 0.0f;
    c.tdReq = td[4] | 0;
    c.bkStart = bk[0] | 0L;
    c.bkEnd = bk[1] | 0L;
    c.bkIn = bk[2] | 0.0f;
    c.bkOut = bk[3] | 0.0f;
    c.bkCacheRead = bk[4] | 0.0f;
    c.bkCacheWrite = bk[5] | 0.0f;
    c.bkReq = bk[6] | 0;
    c.bkActive = bk[7] | 0;
    c.burn = cl["br"] | 0;
    int i = 0;
    for (JsonVariantConst v : cl["pm"].as<JsonArrayConst>())
      if (i < 60) c.perMin[i++] = v.as<uint32_t>();
    c.nModels = 0;
    for (JsonArrayConst m : cl["md"].as<JsonArrayConst>()) {
      if (c.nModels >= 3) break;
      strlcpy(c.models[c.nModels].name, m[0] | "?", sizeof(c.models[0].name));
      c.models[c.nModels].out = m[1] | 0.0f;
      c.models[c.nModels].req = m[2] | 0;
      c.nModels++;
    }
    c.nProjects = 0;
    for (JsonArrayConst p : cl["pj"].as<JsonArrayConst>()) {
      if (c.nProjects >= 4) break;
      strlcpy(c.projects[c.nProjects].name, p[0] | "?", sizeof(c.projects[0].name));
      c.projects[c.nProjects].tokens = p[1] | 0.0f;
      c.nProjects++;
    }
    c.any = true;
  }

  JsonObjectConst wx = doc["wx"];
  if (!wx.isNull()) {
    WxStats &w = MAC.wx;
    w.fahrenheit = !strcmp(wx["u"] | "C", "F");
    strlcpy(w.windUnit, wx["wu"] | "km/h", sizeof(w.windUnit));
    w.updated = wx["up"] | 0L;
    w.n = 0;
    for (JsonObjectConst c : wx["c"].as<JsonArrayConst>()) {
      if (w.n >= WX_CITIES) break;
      WxCity &x = w.city[w.n++];
      strlcpy(x.name, c["n"] | "?", sizeof(x.name));
      strlcpy(x.sunrise, c["sr"] | "", sizeof(x.sunrise));
      strlcpy(x.sunset, c["ss"] | "", sizeof(x.sunset));
      x.temp = c["t"] | 0.0f;
      x.feels = c["f"] | 0.0f;
      x.wind = c["w"] | 0.0f;
      x.code = c["c"] | 0;
      x.day = c["d"] | 1;
      x.humidity = c["hm"] | 0;
      x.aqi = c["aq"] | -1;
      x.tz = c["tz"] | 0L;
      x.here = (c["cur"] | 0) != 0;  // the Mac sends 0 / 1
      x.pm25 = c["pm"] | 0.0f;
      x.firstHour = c["h0"] | 0;
      x.weekday = c["wd"] | 0;
      x.nHours = 0;
      for (JsonVariantConst v : c["ht"].as<JsonArrayConst>())
        if (x.nHours < WX_HOURS) x.hourTemp[x.nHours++] = v.as<float>();
      int i = 0;
      for (JsonVariantConst v : c["hp"].as<JsonArrayConst>())
        if (i < WX_HOURS) x.hourRain[i++] = v.as<int>();
      for (; i < WX_HOURS; i++) x.hourRain[i] = 0;
      x.nDays = 0;
      for (JsonArrayConst d : c["dy"].as<JsonArrayConst>()) {
        if (x.nDays >= WX_DAYS) break;
        auto &dd = x.days[x.nDays++];
        dd.code = d[0] | 0;
        dd.hi = d[1] | 0;
        dd.lo = d[2] | 0;
        dd.rain = d[3] | 0;
      }
      x.hi = x.nDays ? x.days[0].hi : (int)x.temp;
      x.lo = x.nDays ? x.days[0].lo : (int)x.temp;
      x.rain = x.nDays ? x.days[0].rain : 0;
    }
    w.any = w.n > 0;
  }

  JsonObjectConst al = doc["al"];
  if (al.isNull()) MAC.alert.any = false;  // none waiting (or dismissed on the Mac)
  else {
    StockAlert &a = MAC.alert;
    a.id = al["id"] | 0UL;
    strlcpy(a.sym, al["s"] | "?", sizeof(a.sym));
    strlcpy(a.name, al["n"] | "", sizeof(a.name));
    strlcpy(a.cur, al["cur"] | "", sizeof(a.cur));
    a.line = al["l"] | 0.0f;
    a.price = al["p"] | 0.0f;
    a.up = (al["up"] | 0) != 0;
    a.dp = constrain(al["dp"] | 2, 0, 6);
    a.t = al["t"] | 0L;
    a.count = al["c"] | 1;
    a.any = true;
  }

  JsonObjectConst st = doc["st"];
  if (!st.isNull()) {
    StockStats &k = MAC.st;
    k.updated = st["up"] | 0L;
    k.n = 0;
    for (JsonObjectConst q : st["s"].as<JsonArrayConst>()) {
      if (k.n >= ST_MAX) break;
      Stock &s = k.s[k.n++];
      strlcpy(s.sym, q["s"] | "?", sizeof(s.sym));
      strlcpy(s.name, q["n"] | "", sizeof(s.name));
      strlcpy(s.exch, q["x"] | "", sizeof(s.exch));
      strlcpy(s.cur, q["cur"] | "", sizeof(s.cur));
      s.price = q["p"] | 0.0f;
      s.prev = q["pc"] | s.price;
      s.hi = q["hi"] | 0.0f;
      s.lo = q["lo"] | 0.0f;
      s.h52 = q["h52"] | 0.0f;
      s.l52 = q["l52"] | 0.0f;
      s.vol = q["v"] | 0.0f;
      s.t = q["t"] | 0L;
      s.start = q["ts"] | 0L;
      s.end = q["te"] | 0L;
      s.open = q["o"] | 0;
      s.dp = constrain(q["dp"] | 2, 0, 6);
      s.frac = constrain(q["fr"] | 1.0f, 0.02f, 1.0f);
      s.ng = 0;
      for (JsonVariantConst v : q["g"].as<JsonArrayConst>())
        if (s.ng < ST_POINTS) s.g[s.ng++] = v.as<float>();
      s.nl = 0;
      for (JsonVariantConst v : q["ln"].as<JsonArrayConst>())
        if (s.nl < 4) s.ln[s.nl++] = v.as<float>();
    }
    k.any = k.n > 0;
  }

  if (doc["go"].is<int>()) goRequest = doc["go"].as<int>();

  JsonObjectConst cal = doc["cal"];
  if (!cal.isNull()) {
    CalStats &c = MAC.cal;
    c.access = cal["ok"] | 0;
    c.n = 0;
    for (JsonArrayConst e : cal["ev"].as<JsonArrayConst>()) {
      if (c.n >= CAL_MAX) break;
      CalEvent &x = c.ev[c.n++];
      x.start = e[0] | 0L;
      x.end = e[1] | 0L;
      x.allDay = e[2] | 0;
      x.color = e[3] | 0x5D5F;
      strlcpy(x.title, e[4] | "", sizeof(x.title));
      strlcpy(x.where, e[5] | "", sizeof(x.where));
    }
    c.any = true;
  }

  JsonObjectConst np = doc["np"];
  if (!np.isNull()) {
    NowPlaying &n = MAC.np;
    strlcpy(n.app, np["a"] | "", sizeof(n.app));
    n.any = n.app[0] != 0;
    if ((int32_t)(millis() - n.holdUntil) >= 0) n.playing = np["pl"] | 0;  // else: the Mac hasn't caught up yet
    strlcpy(n.title, np["t"] | "", sizeof(n.title));
    strlcpy(n.artist, np["ar"] | "", sizeof(n.artist));
    strlcpy(n.album, np["al"] | "", sizeof(n.album));
    n.duration = np["d"] | 0.0f;
    n.position = np["p"] | 0.0f;
    n.at = millis();
    n.artId = np["ai"] | 0UL;
  }

  MAC.bat = doc["bat"] | -1;
  MAC.charging = doc["chg"] | 0;
  MAC.onAC = doc["ac"] | 0;
  MAC.diskUsed = doc["dU"] | 0.0f;
  MAC.diskTotal = doc["dT"] | 0.0f;

  MAC.hCpu[MAC.head] = MAC.cpu;
  MAC.hGpu[MAC.head] = max(MAC.gpu, 0.0f);
  MAC.hGpuMem[MAC.head] = MAC.gpuMem;
  MAC.hMp[MAC.head] = MAC.memPressure >= 0 ? MAC.memPressure : MAC.ram;
  MAC.hRx[MAC.head] = MAC.rx;
  MAC.hTx[MAC.head] = MAC.tx;
  MAC.head = (MAC.head + 1) % MAC_HIST;
  if (MAC.count < MAC_HIST) MAC.count++;
  MAC.lastMs = millis();
  MAC.any = true;

  // The board has no network: the clock follows the Mac's time and timezone.
  long t = doc["t"] | 0L;
  if (t > 1700000000) {
    struct timeval tv = {t, 0};
    settimeofday(&tv, nullptr);
    MAC.tzOffset = doc["tz"] | 0L;
    MAC.timeSet = true;
  }
}

// The Mac talks over USB (link 1) or Bluetooth (link 2). A line or an artwork transfer comes
// from one link; the other link waits until it's done. Replies go to the link that spoke last.
volatile int macLink = 1;
static int owner = 0;  // link the line / artwork in progress is coming from (0: none)
static uint32_t lastByte = 0;

void macPrintf(const char *fmt, ...) {
  char buf[96];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (macLink == 2) bleWrite(buf);
  else Serial.print(buf);
}

static size_t linkAvail(int l) { return l == 1 ? Serial.available() : bleAvailable(); }
static size_t linkRead(int l, uint8_t *d, size_t n) { return l == 1 ? Serial.read(d, n) : bleRead(d, n); }

// One byte from the Mac. Returns true when a stats line or an artwork finished.
static bool feed(uint8_t c) {
  if (artWant) {  // raw artwork bytes
    ((uint8_t *)artBack)[artGot++] = c;
    if (artGot >= artNextAck && artGot < artWant) {  // chunk complete: ask for the next one
      macPrintf("ARTACK %lu\n", (unsigned long)artGot);
      artNextAck = min(artGot + ART_CHUNK, artWant);
    }
    if (artGot < artWant) return false;
    macPrintf("ARTACK %lu\n", (unsigned long)artGot);
    uint16_t *t = artPixels;
    artPixels = artBack;
    artBack = t;
    artW = artNW;
    artH = artNH;
    artLoadedId = artId;
    artWant = 0;
    owner = 0;
    return true;
  }
  if (c != '\n') {
    if (c != '\r' && len < sizeof(line) - 1) line[len++] = c;
    return false;
  }
  bool got = false;
  line[len] = 0;
  macLink = owner;
  if (len && line[0] == '{') {
    handleLine();
    got = true;
  } else if (len > 5 && !strncmp(line, "SHOT ", 5)) {
    shotRequest = atoi(line + 5);
  } else if (len > 5 && !strncmp(line, "ROWS ", 5)) {
    int y = 0, n = 0;
    if (sscanf(line + 5, "%d %d", &y, &n) == 2) {
      rowsN = n;
      rowsY = y;
    }
  } else if (len > 4 && !strncmp(line, "ART ", 4)) {
    unsigned long id = 0, w = 0, h = 0, n = 0;
    if (sscanf(line + 4, "%lu %lu %lu %lu", &id, &w, &h, &n) == 4 && w <= ART_MAX && h <= ART_MAX &&
        n == w * h * 2) {
      if (!artPixels) artPixels = (uint16_t *)ps_malloc(ART_MAX * ART_MAX * 2);
      if (!artBack) artBack = (uint16_t *)ps_malloc(ART_MAX * ART_MAX * 2);
      if (artPixels && artBack) {
        artId = id;
        artNW = w;
        artNH = h;
        artWant = n;
        artGot = 0;
        artNextAck = min((uint32_t)ART_CHUNK, artWant);
      }
    }
  } else if (!strcmp(line, "HELLO")) {  // the Mac app checks this board runs Mac Buddy
    macPrintf("MACBUDDY %s\n", FW_VERSION);
  } else if (!strcmp(line, "DONE")) {
    shotDone = true;
  }
  len = 0;
  if (!artWant) owner = 0;
  return got;
}

bool macPoll() {
  bool got = false;
  // The Mac gave up mid-transfer, or the link dropped mid-line: start over
  if (owner && millis() - lastByte > (artWant ? 1000 : 2000)) {
    artWant = 0;
    len = 0;
    owner = 0;
  }
  uint8_t buf[512];
  for (int l = 1; l <= 2; l++) {
    if (owner && owner != l) continue;
    size_t k;
    while ((k = linkAvail(l)) > 0) {
      k = linkRead(l, buf, min(k, sizeof(buf)));
      if (!k) break;
      if (!owner) owner = l;
      lastByte = millis();
      for (size_t i = 0; i < k; i++) {
        if (owner != l) owner = l;  // the previous line ended inside this chunk
        got |= feed(buf[i]);
      }
    }
  }
  return got;
}

// Called each loop: if the Mac's current track has artwork the board doesn't have (e.g. after a
// restart), ask for it. The Mac otherwise only sends artwork when the track changes.
void macArtCheck() {
  const NowPlaying &n = MAC.np;
  if (!n.any || !n.artId || n.artId == artLoadedId || artWant || millis() - artNeedAt < 3000) return;
  artNeedAt = millis();
  macPrintf("ARTNEED %lu\n", (unsigned long)n.artId);
}

bool macLive() { return MAC.any && millis() - MAC.lastMs < 5000; }

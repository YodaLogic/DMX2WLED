// Queues DMX-derived changes and delivers them to WLED over its JSON API.
//
//  * onDmxFrame() only records the newest DMX values (cheap, called ~44x/s).
//  * Worker tasks (core 0) look for fixtures whose values differ from what was
//    last *sent*, wait for the settle window, merge everything that changed into
//    ONE request ("seg" with col/pal/sx/ix + bri), and POST it to /json/state.
//  * A preset change is sent alone first; the other channels follow after
//    presetReapplyMs so DMX stays in control of colour/brightness.
//  * Offline fixtures back off (250 ms .. 5 s) so one dead WLED never stalls the others.
#include "wled_sender.h"
#include <WiFi.h>
#include <HTTPClient.h>

namespace Sender {

static const uint8_t NUM_WORKERS = 2;
static const uint32_t MAX_BACKOFF_MS = 5000;

struct FxRt {
  uint8_t cur[CH_PER_FIXTURE];   // latest DMX values
  int16_t sent[CH_PER_FIXTURE];  // last values delivered (-1 = unknown). sent[CH_PRESET] = preset number.
  bool haveCur;
  bool busy;
  uint8_t state;  // 0 unknown, 1 online, 2 offline
  uint8_t fails;
  uint8_t cmd;  // pending manual command: 0 none, 1 = on, 2 = off
  uint32_t lastChange, lastSend, nextTry, holdUntil;
  uint32_t ok, err;
};

struct Commit {
  uint8_t kind;                  // 1 = cmd on, 2 = cmd off, 3 = state update
  uint8_t preset;                // preset number if this was a preset message
  uint16_t mask;                 // channel bits included in a state update
  uint8_t vals[CH_PER_FIXTURE];  // snapshot the message was built from
};

static Settings S;
static FxRt R[MAX_FIXTURES];
static SemaphoreHandle_t mtx = nullptr;
static volatile uint32_t gen = 0;
static volatile bool outEn = true;
static volatile bool allOffFlag = false;

static inline bool due(uint32_t now, uint32_t t) {
  return (int32_t)(now - t) >= 0;
}
static inline uint8_t presetFor(uint8_t v) {
  uint8_t b = map(v, 0, 255, 0, 10); // map to 0-100%
  return b < 10 ? b : 0; 
}  // 0 = hold
static inline void lock() {
  xSemaphoreTake(mtx, portMAX_DELAY);
}
static inline void unlock() {
  xSemaphoreGive(mtx);
}

static void resync(FxRt& r, uint32_t now) {
  for (uint8_t c = 0; c < CH_PER_FIXTURE; c++) r.sent[c] = -1;
  r.lastChange = now;
  r.holdUntil = 0;
}

static void resetRuntime(uint8_t i, uint32_t now) {
  FxRt& r = R[i];
  memset(&r, 0, sizeof(r));
  resync(r, now);
}

void begin();  // forward

void applySettings(const Settings& n) {
  lock();
  S = n;
  gen++;
  uint32_t now = millis();
  for (uint8_t i = 0; i < MAX_FIXTURES; i++) resetRuntime(i, now);
  unlock();
}

void onDmxFrame(const uint8_t* f) {
  uint32_t now = millis();
  lock();
  for (uint8_t i = 0; i < S.count; i++) {
    if (!S.fx[i].enabled) continue;
    FxRt& r = R[i];
    const uint8_t* src = f + S.fx[i].addr;  // channel 1 of this fixture
    for (uint8_t c = 0; c < CH_PER_FIXTURE; c++) {
      if (!r.haveCur || r.cur[c] != src[c]) {
        r.cur[c] = src[c];
        r.lastChange = now;
      }
    }
    r.haveCur = true;
  }
  unlock();
}

void setOutputEnabled(bool en) {
  lock();
  if (en && !outEn) {  // coming back: bring WLEDs in line with DMX
    uint32_t now = millis();
    for (uint8_t i = 0; i < MAX_FIXTURES; i++) resync(R[i], now);
  }
  outEn = en;
  unlock();
}
bool outputEnabled() {
  return outEn;
}
bool allOff() {
  return allOffFlag;
}

void allPower(bool on) {
  lock();
  allOffFlag = !on;
  for (uint8_t i = 0; i < S.count; i++) {
    if (S.fx[i].enabled) R[i].cmd = on ? 1 : 2;
    R[i].nextTry = 0;
  }
  unlock();
}

uint8_t count() {
  return S.count;
}

void getStatus(uint8_t i, FxStatus& o) {
  memset(&o, 0, sizeof(o));
  lock();
  if (i < S.count) {
    o.enabled = S.fx[i].enabled;
    o.state = R[i].state;
    o.okCount = R[i].ok;
    o.errCount = R[i].err;
    memcpy(o.vals, R[i].cur, CH_PER_FIXTURE);
  }
  unlock();
}

void getSummary(uint8_t& online, uint8_t& offline, uint8_t& unknown) {
  online = offline = unknown = 0;
  lock();
  for (uint8_t i = 0; i < S.count; i++) {
    if (!S.fx[i].enabled) continue;
    if (R[i].state == 1) online++;
    else if (R[i].state == 2) offline++;
    else unknown++;
  }
  unlock();
}

// Decide whether fixture i needs a message now. Called with the mutex held.
static bool claim(uint8_t i, uint32_t now, char* out, size_t cap, Commit& c) {
  FxRt& r = R[i];
  if (!S.fx[i].enabled || r.busy || !due(now, r.nextTry)) return false;
  memset(&c, 0, sizeof(c));

  // Manual on/off (IO18 / web) has priority and ignores the output-enable and settle logic.
  if (r.cmd) {
    c.kind = r.cmd;
    snprintf(out, cap, "{\"v\":false,\"on\":%s}", r.cmd == 1 ? "true" : "false");
    return true;
  }

  if (!outEn || allOffFlag || !r.haveCur) return false;
  if (!due(now, r.lastSend + S.minIntervalMs)) return false;
  if (!due(now, r.lastChange + S.settleMs)) return false;

  c.kind = 3;
  memcpy(c.vals, r.cur, CH_PER_FIXTURE);

  // 1) preset change goes out on its own
  uint8_t p = presetFor(r.cur[CH_PRESET]);
  if (p && (int16_t)p != r.sent[CH_PRESET]) {
    c.preset = p;
    snprintf(out, cap, "{\"v\":false,\"ps\":%u}", p);
    return true;
  }
  if (!due(now, r.holdUntil)) return false;  // let the preset load before re-applying DMX values

  // 2) everything else, merged into one message
  uint16_t mask = 0;
  for (uint8_t ch = 0; ch < CH_PER_FIXTURE; ch++) {
    if (ch == CH_PRESET) continue;
    if (r.sent[ch] != (int16_t)r.cur[ch]) mask |= (1u << ch);
  }
  if (!mask) return false;
  c.mask = mask;

  const uint8_t* v = c.vals;
  int n = snprintf(out, cap, "{\"v\":false,\"transition\":%u", (unsigned)(S.transitionMs / 100));
  if (mask & (1u << CH_BRI)) n += snprintf(out + n, cap - n, ",\"bri\":%u", v[CH_BRI]);
  bool col = mask & 0x1F8;  // channels 4..9 (bits 3..8)
  bool pal = mask & (1u << CH_PAL);
  bool sx = mask & (1u << CH_SPEED);
  bool ix = mask & (1u << CH_INTENSITY);
  if (col || pal || sx || ix) {
    // The same settings are applied to every segment (ids 0 .. segs-1).
    n += snprintf(out + n, cap - n, ",\"seg\":[");
    for (uint8_t sg = 0; sg < S.fx[i].segs; sg++) {
      n += snprintf(out + n, cap - n, "%s{\"id\":%u", sg ? "," : "", sg);
      if (col) n += snprintf(out + n, cap - n, ",\"col\":[[%u,%u,%u],[%u,%u,%u]]",
                             v[CH_FG_R], v[CH_FG_G], v[CH_FG_B], v[CH_BG_R], v[CH_BG_G], v[CH_BG_B]);
      if (pal) n += snprintf(out + n, cap - n, ",\"pal\":%u", v[CH_PAL] > S.maxPalette ? S.maxPalette : v[CH_PAL]);
      if (sx) n += snprintf(out + n, cap - n, ",\"sx\":%u", v[CH_SPEED]);
      if (ix) n += snprintf(out + n, cap - n, ",\"ix\":%u", v[CH_INTENSITY]);
      n += snprintf(out + n, cap - n, "}");
    }
    n += snprintf(out + n, cap - n, "]");
  }
  snprintf(out + n, cap - n, "}");
  return true;
}

// Record the result of a delivery. Called with the mutex held.
static void finish(uint8_t i, bool ok, const Commit& c, uint32_t now, uint32_t claimGen) {
  if (claimGen != gen) return;  // settings changed while the request was in flight
  FxRt& r = R[i];
  r.busy = false;
  r.lastSend = now;

  if (!ok) {
    r.err++;
    if (r.fails < 250) r.fails++;
    r.state = 2;
    uint32_t back = 250UL << (r.fails > 5 ? 5 : r.fails);
    r.nextTry = now + (back > MAX_BACKOFF_MS ? MAX_BACKOFF_MS : back);
    return;  // nothing committed -> the same data is retried
  }

  bool wasOffline = (r.state == 2);
  r.ok++;
  r.fails = 0;
  r.state = 1;
  r.nextTry = 0;

  if (c.kind == 1 || c.kind == 2) {
    if (r.cmd == c.kind) r.cmd = 0;
    if (c.kind == 1) resync(r, now);  // switched on: re-apply the current DMX look
    return;
  }
  if (wasOffline) {  // WLED may have rebooted: send everything again
    resync(r, now);
    return;
  }
  if (c.preset) {
    r.sent[CH_PRESET] = c.preset;
    r.holdUntil = now + S.presetReapplyMs;
    r.lastChange = now;
    for (uint8_t ch = 0; ch < CH_PER_FIXTURE; ch++) {
      if (ch == CH_PRESET) continue;
      r.sent[ch] = S.fx[i].reapply ? -1 : c.vals[ch];
    }
  } else {
    for (uint8_t ch = 0; ch < CH_PER_FIXTURE; ch++)
      if (c.mask & (1u << ch)) r.sent[ch] = c.vals[ch];
  }
}

static bool httpPost(const char* host, const char* body, uint16_t timeoutMs) {
  if (WiFi.status() != WL_CONNECTED) return false;
  Serial.print(host);
  Serial.println(body);

  char url[96];
  snprintf(url, sizeof(url), "http://%s/json/state", host);
  WiFiClient client;
  HTTPClient http;
  http.setReuse(false);
  http.setConnectTimeout(timeoutMs);
  http.setTimeout(timeoutMs);
  if (!http.begin(client, url)) return false;
  http.addHeader("Content-Type", "application/json");
  int code = http.POST((uint8_t*)body, strlen(body));
  http.end();
  return code >= 200 && code < 300;
}

static void workerTask(void*) {
  char body[512];
  Commit c;
  for (;;) {
    bool did = false;
    for (uint8_t i = 0; i < MAX_FIXTURES; i++) {
      char host[40];
      uint16_t tmo = 400;
      uint32_t g = 0;
      bool go = false;
      lock();
      if (i < S.count && claim(i, millis(), body, sizeof(body), c)) {
        R[i].busy = true;
        strlcpy(host, S.fx[i].host, sizeof(host));
        tmo = S.httpTimeoutMs;
        g = gen;
        go = true;
      }
      unlock();
      if (!go) continue;

      bool ok = httpPost(host, body, tmo);

      lock();
      finish(i, ok, c, millis(), g);
      unlock();
      did = true;
    }
    vTaskDelay(pdMS_TO_TICKS(did ? 1 : 5));
  }
}

void begin() {
  mtx = xSemaphoreCreateMutex();
  for (uint8_t w = 0; w < NUM_WORKERS; w++) {
    char name[12];
    snprintf(name, sizeof(name), "wled%u", w);
    xTaskCreatePinnedToCore(workerTask, name, 8192, nullptr, 1, nullptr, 0);
  }
}

}  // namespace Sender

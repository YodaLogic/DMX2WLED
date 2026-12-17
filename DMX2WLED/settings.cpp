#include "settings.h"
#include <LittleFS.h>
#include <ArduinoJson.h>

static const char* CFG_PATH = "/config.json";

void settingsDefaults(Settings& s) {
  memset(&s, 0, sizeof(s));
  strlcpy(s.hostname, "dmx2wled", sizeof(s.hostname));
  s.settleMs = 50;
  s.minIntervalMs = 80;
  s.transitionMs = 0;
  s.presetReapplyMs = 200;
  s.httpTimeoutMs = 400;
  s.maxPalette = 70;
  s.count = 0;
}

static void copyStr(char* dst, size_t n, JsonVariantConst v) {
  const char* s = v.as<const char*>();
  strlcpy(dst, s ? s : "", n);
}

// Strip things people paste: "http://", trailing "/", spaces.
static void cleanHost(char* h) {
  String s(h);
  s.trim();
  if (s.startsWith("http://")) s.remove(0, 7);
  if (s.startsWith("https://")) s.remove(0, 8);
  int slash = s.indexOf('/');
  if (slash >= 0) s.remove(slash);
  strlcpy(h, s.c_str(), 40);
}

static bool hostValid(const char* h) {
  if (!h[0]) return false;
  for (const char* p = h; *p; p++) {
    if (!(isalnum((unsigned char)*p) || *p == '.' || *p == '-' || *p == '_')) return false;
  }
  return true;
}

String settingsToJson(const Settings& s) {
  JsonDocument d;
  d["ssid"] = s.ssid;
  d["passSet"] = s.pass[0] != 0;  // never send the password back
  d["hostname"] = s.hostname;
  d["settleMs"] = s.settleMs;
  d["minIntervalMs"] = s.minIntervalMs;
  d["transitionMs"] = s.transitionMs;
  d["presetReapplyMs"] = s.presetReapplyMs;
  d["httpTimeoutMs"] = s.httpTimeoutMs;
  d["maxPalette"] = s.maxPalette;
  d["maxFixtures"] = MAX_FIXTURES;
  JsonArray a = d["fixtures"].to<JsonArray>();
  for (uint8_t i = 0; i < s.count; i++) {
    JsonObject o = a.add<JsonObject>();
    o["name"] = s.fx[i].name;
    o["host"] = s.fx[i].host;
    o["addr"] = s.fx[i].addr;
    o["en"] = s.fx[i].enabled;
    o["segs"] = s.fx[i].segs;
    o["re"] = s.fx[i].reapply;
  }
  String out;
  serializeJson(d, out);
  return out;
}

bool settingsFromJson(Settings& s, const char* json, String& err) {
  JsonDocument d;
  DeserializationError e = deserializeJson(d, json);
  if (e) {
    err = String("Bad JSON: ") + e.c_str();
    return false;
  }

  Settings t = s;
  if (!d["ssid"].isNull()) copyStr(t.ssid, sizeof(t.ssid), d["ssid"]);
  const char* p = d["pass"] | "";
  if (p[0]) strlcpy(t.pass, p, sizeof(t.pass));
  if (!d["hostname"].isNull()) copyStr(t.hostname, sizeof(t.hostname), d["hostname"]);
  if (!t.hostname[0]) strlcpy(t.hostname, "dmx2wled", sizeof(t.hostname));
  for (char* c = t.hostname; *c; c++)
    if (!(isalnum((unsigned char)*c) || *c == '-')) *c = '-';

  t.settleMs = constrain((int)(d["settleMs"] | (int)t.settleMs), 0, 2000);
  t.minIntervalMs = constrain((int)(d["minIntervalMs"] | (int)t.minIntervalMs), 20, 5000);
  t.transitionMs = constrain((int)(d["transitionMs"] | (int)t.transitionMs), 0, 10000);
  t.presetReapplyMs = constrain((int)(d["presetReapplyMs"] | (int)t.presetReapplyMs), 0, 5000);
  t.httpTimeoutMs = constrain((int)(d["httpTimeoutMs"] | (int)t.httpTimeoutMs), 100, 5000);
  t.maxPalette = constrain((int)(d["maxPalette"] | (int)t.maxPalette), 0, 255);

  JsonArrayConst a = d["fixtures"].as<JsonArrayConst>();
  if (!a.isNull()) {
    if (a.size() > MAX_FIXTURES) {
      err = "Too many fixtures (max " + String(MAX_FIXTURES) + ")";
      return false;
    }
    t.count = 0;
    for (JsonVariantConst v : a) {
      JsonObjectConst o = v.as<JsonObjectConst>();
      FixtureCfg& f = t.fx[t.count];
      memset(&f, 0, sizeof(f));
      copyStr(f.name, sizeof(f.name), o["name"]);
      copyStr(f.host, sizeof(f.host), o["host"]);
      cleanHost(f.host);
      f.addr = o["addr"] | 1;
      f.enabled = o["en"] | true;
      f.segs = constrain((int)(o["segs"] | 1), 1, 4);
      f.reapply = o["re"] | true;
      if (!f.name[0]) snprintf(f.name, sizeof(f.name), "WLED %u", t.count + 1);
      if (!hostValid(f.host)) {
        err = "Fixture " + String(t.count + 1) + ": invalid IP/host";
        return false;
      }
      if (f.addr < 1 || f.addr > MAX_START_ADDR) {
        err = "Fixture " + String(t.count + 1) + ": start address must be 1.." + String(MAX_START_ADDR);
        return false;
      }
      t.count++;
    }
  }
  s = t;
  return true;
}

bool settingsSave(const Settings& s) {
  // Store everything including the Wi-Fi password.
  JsonDocument d;
  String pub = settingsToJson(s);
  deserializeJson(d, pub);
  d.remove("passSet");
  d.remove("maxFixtures");
  d["pass"] = s.pass;
  File f = LittleFS.open(CFG_PATH, "w");
  if (!f) return false;
  serializeJson(d, f);
  f.close();
  return true;
}

bool settingsLoad(Settings& s) {
  settingsDefaults(s);
  File f = LittleFS.open(CFG_PATH, "r");
  if (!f) return false;
  String body = f.readString();
  f.close();
  String err;
  Settings t = s;
  if (!settingsFromJson(t, body.c_str(), err)) {
    Serial.printf("Config load failed: %s (using defaults)\n", err.c_str());
    return false;
  }
  s = t;
  return true;
}

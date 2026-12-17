#pragma once
#include <Arduino.h>
#include "config.h"

struct FixtureCfg {
  char name[24];
  char host[40];  // IP address (recommended) or hostname
  uint16_t addr;  // DMX start address 1..502
  bool enabled;
  uint8_t segs;  // number of WLED segments to control (1..4), same settings applied to all
  bool reapply;  // re-send DMX values after a preset change (per device)
};

struct Settings {
  char ssid[33];
  char pass[65];
  char hostname[24];         // also the mDNS name  <hostname>.local
  uint16_t settleMs;         // wait this long after the last DMX change before sending (merges changes)
  uint16_t minIntervalMs;    // minimum time between messages to the same WLED
  uint16_t transitionMs;     // WLED fade time sent with each update (0 = instant)
  uint16_t presetReapplyMs;  // delay before DMX values are re-applied after a preset change
  uint16_t httpTimeoutMs;    // connect/response timeout per request
  uint8_t maxPalette;        // highest palette index sent (DMX value is clamped to this)
  uint8_t count;
  FixtureCfg fx[MAX_FIXTURES];
};

void settingsDefaults(Settings& s);
bool settingsLoad(Settings& s);
bool settingsSave(const Settings& s);
String settingsToJson(const Settings& s);
// Parses + validates. On success updates `s` (empty "pass" keeps the old password).
bool settingsFromJson(Settings& s, const char* json, String& err);

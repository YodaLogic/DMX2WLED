// DMX512 -> multiple WLED bridge for ESP32 (classic).
// Receives DMX through an RS-485 transceiver using the Dmx_ESP32 library,
// and forwards the channels of each configured fixture to a WLED over HTTP/JSON.
#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <Dmx_ESP32.h>

#include "config.h"
#include "app.h"
#include "settings.h"
#include "wled_sender.h"
#include "display.h"
#include "webui.h"

AppState app;
Settings gS;
static Preferences prefs;

// Same construction as your working example (UART1, RX pin 5, RMT on the same pin, break length 200).
static dmxRx dmxReceive = dmxRx(&Serial1, PIN_RS485_RX, PIN_RS485_RX, -1, -1, LOW, 200);
static volatile uint16_t gMaxChan = CH_PER_FIXTURE;

// ------------------------------------------------------------------ helpers
bool appDmxActive() {
  uint32_t t = app.lastFrameMs;
  return t != 0 && (millis() - t) < 1500;
}

static void recomputeMaxChan() {
  uint16_t m = CH_PER_FIXTURE;
  for (uint8_t i = 0; i < gS.count; i++)
    if (gS.fx[i].enabled && gS.fx[i].addr + CH_PER_FIXTURE - 1 > m) m = gS.fx[i].addr + CH_PER_FIXTURE - 1;
  gMaxChan = m;
}

void appSetOutput(bool on) {
  Sender::setOutputEnabled(on);
  prefs.putBool("outEn", on);
  Display::flash(on ? "Output ENABLED" : "Output DISABLED");
  Serial.printf("Output %s\n", on ? "enabled" : "disabled");
}

void appAllPower(bool on) {
  Sender::allPower(on);
  Display::flash(on ? "ALL WLED ON" : "ALL WLED OFF");
  Serial.printf("All WLED %s\n", on ? "on" : "off");
}

void appConfigChanged(bool wifiChanged) {
  Sender::applySettings(gS);
  recomputeMaxChan();
  if (wifiChanged) app.rebootAt = millis() + 1500;
}

// ------------------------------------------------------------------ DMX task
static void dmxTask(void*) {
  static uint8_t buf[DMX_CHANNELS + 1];  // buf[1..512]
  for (;;) {
    uint16_t n = gMaxChan;
    bool ok = (n <= 400) ? dmxReceive.readBytesWhenAvailable(buf, n, 1, true)
                         : dmxReceive.readBytesWhenFoundBreak(buf, n, 1, 50);
    if (ok) {
      app.lastFrameMs = millis();
      app.frames++;
      Sender::onDmxFrame(buf);  // change detection happens per fixture
    } else {
      vTaskDelay(1);
    }
  }
}

// ------------------------------------------------------------------ Wi-Fi
static void startWifi() {
  WiFi.persistent(false);
  WiFi.setSleep(false);  // lower latency for the HTTP requests
  WiFi.setAutoReconnect(true);

  if (gS.ssid[0]) {
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(gS.hostname);
    WiFi.begin(gS.ssid, gS.pass);
    Display::splash("DMX -> WLED", "Connecting Wi-Fi...", gS.ssid);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < WIFI_CONNECT_TIMEOUT_MS) delay(100);
  }
  if (WiFi.status() == WL_CONNECTED) {
    app.apMode = false;
    strlcpy(app.ip, WiFi.localIP().toString().c_str(), sizeof(app.ip));
    MDNS.begin(gS.hostname);
    MDNS.addService("http", "tcp", 80);
    Serial.printf("Wi-Fi connected: %s  (http://%s.local)\n", app.ip, gS.hostname);
  } else {
    uint8_t mac[6];
    WiFi.macAddress(mac);
    char ssid[24];
    snprintf(ssid, sizeof(ssid), AP_SSID_PREFIX "%02X%02X", mac[4], mac[5]);
    WiFi.mode(WIFI_AP);
    WiFi.softAP(ssid, AP_PASSWORD);
    app.apMode = true;
    strlcpy(app.ip, WiFi.softAPIP().toString().c_str(), sizeof(app.ip));
    Serial.printf("Fallback AP '%s' (password '%s'), config at http://%s\n", ssid, AP_PASSWORD, app.ip);
    Display::splash("Setup mode (AP)", ssid, "Pass: " AP_PASSWORD, app.ip);
    delay(2500);
  }
}

// ------------------------------------------------------------------ buttons
struct Button {
  uint8_t pin;
  bool stable;  // HIGH = released (pull-up)
  bool lastRaw;
  uint32_t changedAt;
  explicit Button(uint8_t p)
    : pin(p), stable(true), lastRaw(true), changedAt(0) {}
  bool pressed() {  // returns true once per press (debounced 30 ms)
    bool raw = digitalRead(pin);
    uint32_t now = millis();
    if (raw != lastRaw) {
      lastRaw = raw;
      changedAt = now;
    }
    if (raw != stable && now - changedAt >= 30) {
      stable = raw;
      if (!stable) return true;
    }
    return false;
  }
};
static Button btnOut(PIN_BTN_OUTPUT);
static Button btnAll(PIN_BTN_ALL);

// ------------------------------------------------------------------ setup / loop
void setup() {
  Serial.begin(115200);
  Serial.println("\nDMX -> WLED bridge starting");

  pinMode(PIN_BTN_OUTPUT, INPUT_PULLUP);
  pinMode(PIN_BTN_ALL, INPUT_PULLUP);

  Display::begin();
  Display::splash("DMX -> WLED", "Starting...");

  if (!LittleFS.begin(true)) Serial.println("LittleFS mount failed");
  if (!settingsLoad(gS)) Serial.println("No saved config, using defaults");
  prefs.begin("dmx2wled", false);

  Sender::begin();
  Sender::applySettings(gS);
  Sender::setOutputEnabled(prefs.getBool("outEn", true));
  recomputeMaxChan();

  startWifi();
  Web::begin();

  // --- DMX receiver (same sequence as your example) ---
  pinMode(PIN_RS485_EN, OUTPUT);
  digitalWrite(PIN_RS485_EN, RS485_EN_LEVEL);
  if (!dmxReceive.configure()) Serial.println("DMX configure failed");
  delay(10);
  if (dmxReceive.start()) Serial.println("DMX reception started");
  else Serial.println("DMX start failed");
  xTaskCreatePinnedToCore(dmxTask, "dmx", 6144, nullptr, 1, nullptr, 1);
}

void loop() {
  static uint32_t lastUi = 0, lastFpsMs = 0, lastFrames = 0, apSince = 0;

  Web::handle();

  if (btnOut.pressed()) appSetOutput(!Sender::outputEnabled());
  if (btnAll.pressed()) appAllPower(Sender::allOff());  // off -> send ON, otherwise send OFF

  uint32_t now = millis();
  if (now - lastFpsMs >= 1000) {
    uint32_t f = app.frames;
    app.fps = (uint8_t)min<uint32_t>(f - lastFrames, 255);
    lastFrames = f;
    lastFpsMs = now;
  }

  if (now - lastUi >= 250) {
    lastUi = now;
    DisplayView v;
    v.ip = app.ip;
    v.wifiUp = app.apMode || WiFi.status() == WL_CONNECTED;
    v.apMode = app.apMode;
    v.dmx = appDmxActive();
    v.fps = app.fps;
    v.outEn = Sender::outputEnabled();
    v.allOff = Sender::allOff();
    Sender::getSummary(v.online, v.offline, v.unknown);
    Display::update(v);
  }

  // Fallback AP with saved credentials: reboot now and then to retry the real network.
  if (app.apMode && gS.ssid[0]) {
    if (WiFi.softAPgetStationNum() > 0) apSince = now;
    if (now - apSince > AP_RETRY_REBOOT_MS) ESP.restart();
  }

  if (app.rebootAt && (int32_t)(now - app.rebootAt) >= 0) ESP.restart();
  delay(2);
}

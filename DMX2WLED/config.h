#pragma once
#include <Arduino.h>

// ---------------- Pins (taken from your working DMX example) ----------------
#define PIN_RS485_RX 5  // RS-485 receiver output -> ESP32 UART1 RX (+ RMT break detect)
#define PIN_RS485_TX 4  // UART1 TX (unused for receive, kept as in your example)
#define PIN_RS485_EN 2  // Level driven at boot (RS485_EN_LEVEL below)
#define RS485_EN_LEVEL LOW

#define PIN_BTN_OUTPUT 17  // toggles output to WLEDs enabled/disabled (active LOW, pull-up)
#define PIN_BTN_ALL 18     // toggles "all WLEDs on" / "all WLEDs off"  (active LOW, pull-up)

#define PIN_SDA 21  // I2C for the 4x20 LCD
#define PIN_SCL 22
#define LCD_BACKLIGHT 1  // your example had noBacklight() commented out; set 0 to turn off

// ---------------- Limits ----------------
#define CH_PER_FIXTURE 11
#define MAX_FIXTURES 24                            // 24 x 11 = 264 DMX channels
#define MAX_START_ADDR (512 - CH_PER_FIXTURE + 1)  // 502

// ---------------- Wi-Fi ----------------
#define AP_SSID_PREFIX "DMX2WLED-"  // + last 4 hex of MAC
#define AP_PASSWORD "dmx2wled"      // fallback access point password (min 8 chars)
#define WIFI_CONNECT_TIMEOUT_MS 15000
#define AP_RETRY_REBOOT_MS (5UL * 60UL * 1000UL)  // in fallback AP with saved creds and no client: reboot to retry

// ---------------- Per-fixture channel offsets ----------------
enum {
  CH_BRI = 0,   // 1  brightness
  CH_PRESET,    // 2  preset (16 values per preset, 10 presets)
  CH_PAL,       // 3  palette
  CH_FG_R,      // 4
  CH_FG_G,      // 5
  CH_FG_B,      // 6
  CH_BG_R,      // 7
  CH_BG_G,      // 8
  CH_BG_B,      // 9
  CH_SPEED,     // 10 effect speed (sx)
  CH_INTENSITY  // 11 effect intensity (ix)
};

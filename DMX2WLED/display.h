#pragma once
#include <Arduino.h>

struct DisplayView {
  const char* ip;
  bool wifiUp;
  bool apMode;
  bool dmx;
  uint8_t fps;
  bool outEn;
  bool allOff;
  uint8_t online, offline, unknown;
};

namespace Display {
void begin();  // auto-detects the LCD at 0x3F / 0x27; harmless if absent
void splash(const char* l0, const char* l1 = "", const char* l2 = "", const char* l3 = "");
void update(const DisplayView& v);
void flash(const char* msg, uint16_t ms = 2000);  // short message on the bottom line
bool present();
}

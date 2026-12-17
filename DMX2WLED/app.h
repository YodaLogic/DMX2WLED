#pragma once
#include <Arduino.h>
#include "settings.h"

struct AppState {
  volatile uint32_t lastFrameMs = 0;
  volatile uint32_t frames = 0;
  uint8_t fps = 0;
  bool apMode = false;
  char ip[16] = "0.0.0.0";
  volatile uint32_t rebootAt = 0;
};

extern AppState app;
extern Settings gS;

bool appDmxActive();
void appSetOutput(bool on);  // IO17 / web
void appAllPower(bool on);   // IO18 / web
void appConfigChanged(bool wifiChanged);

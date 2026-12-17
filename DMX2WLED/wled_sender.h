#pragma once
#include "settings.h"

namespace Sender {

struct FxStatus {
  bool enabled;
  uint8_t state;  // 0 = unknown (not contacted yet), 1 = online, 2 = offline
  uint32_t okCount, errCount;
  uint8_t vals[CH_PER_FIXTURE];  // latest DMX values for this fixture
};

void begin();                           // create mutex + worker tasks
void applySettings(const Settings& s);  // (re)load fixtures, resets runtime state
void onDmxFrame(const uint8_t* frame);  // frame[1..512] = DMX slots
void setOutputEnabled(bool en);         // IO17: enable/disable output (resyncs when enabled)
bool outputEnabled();
void allPower(bool on);  // IO18: send on/off to every enabled WLED
bool allOff();           // true while the "all off" override is active
uint8_t count();
void getStatus(uint8_t i, FxStatus& out);
void getSummary(uint8_t& online, uint8_t& offline, uint8_t& unknown);

}  // namespace Sender

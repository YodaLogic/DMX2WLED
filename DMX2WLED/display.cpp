#include "display.h"
#include "config.h"
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

namespace Display {

static LiquidCrystal_I2C* lcd = nullptr;
static char shown[4][21];
static char flashMsg[21];
static uint32_t flashUntil = 0;

static bool probe(uint8_t a) {
  Wire.beginTransmission(a);
  return Wire.endTransmission() == 0;
}

bool present() {
  return lcd != nullptr;
}

void begin() {
  Wire.begin(PIN_SDA, PIN_SCL);
  uint8_t addr = 0;
  if (probe(0x3F)) addr = 0x3F;  // your example uses 0x3F
  else if (probe(0x27)) addr = 0x27;
  if (!addr) {
    Serial.println("LCD: not found (continuing without)");
    return;
  }
  lcd = new LiquidCrystal_I2C(addr, 20, 4);
  lcd->init();
  if (LCD_BACKLIGHT) lcd->backlight();
  else lcd->noBacklight();
  lcd->clear();
  memset(shown, 0, sizeof(shown));
  Serial.printf("LCD: found at 0x%02X\n", addr);
}

static void line(uint8_t row, const char* txt) {
  if (!lcd) return;
  char b[21];
  snprintf(b, sizeof(b), "%-20.20s", txt);
  if (strcmp(b, shown[row]) == 0) return;
  lcd->setCursor(0, row);
  lcd->print(b);
  strcpy(shown[row], b);
}

void splash(const char* l0, const char* l1, const char* l2, const char* l3) {
  line(0, l0);
  line(1, l1);
  line(2, l2);
  line(3, l3);
}

void flash(const char* msg, uint16_t ms) {
  strlcpy(flashMsg, msg, sizeof(flashMsg));
  flashUntil = millis() + ms;
}

void update(const DisplayView& v) {
  if (!lcd) return;
  char b[32];

  if (v.apMode) snprintf(b, sizeof(b), "AP %s", v.ip);
  else if (v.wifiUp) snprintf(b, sizeof(b), "IP %s", v.ip);
  else snprintf(b, sizeof(b), "WiFi connecting...");
  line(0, b);

  if (v.dmx) snprintf(b, sizeof(b), "DMX: OK  %2u fps", v.fps);
  else snprintf(b, sizeof(b), "DMX: NO SIGNAL");
  line(1, b);

  snprintf(b, sizeof(b), "Out:%s All:%s", v.outEn ? "ON " : "OFF", v.allOff ? "OFF" : "DMX");
  line(2, b);

  if ((int32_t)(millis() - flashUntil) < 0) line(3, flashMsg);
  else {
    snprintf(b, sizeof(b), "OK:%u OFF:%u ?:%u", v.online, v.offline, v.unknown);
    line(3, b);
  }
}

}  // namespace Display

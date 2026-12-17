# DMX to WLED Bridge
ESP32 firmware (PlatformIO, Arduino framework) · Status: first implementation, not yet verified on hardware

## 1. Purpose and scope

The device receives a DMX512 signal over a cable (RS-485) and forwards it to several WLED lighting controllers over Wi-Fi. Each WLED is treated as a fixture that occupies 11 consecutive DMX channels starting at a configurable address. Up to 24 fixtures are supported. Settings are changed with a web page served by the device. An optional 4x20 I2C LCD shows status, and two buttons provide local control.

Out of scope: DMX transmission, RDM, Art-Net/sACN input, WLED setup, authentication on the config page.

## 2. Requirements

| # | Requirement | Realised by |
| --- | --- | --- |
| R1 | Receive DMX through a cable | RS-485 transceiver on UART1, `Dmx_ESP32` library |
| R2 | Control multiple WLEDs, each with its own start address and IP | Fixture table in settings |
| R3 | At least 10 WLEDs | Limit is 24 (`MAX_FIXTURES`) |
| R4 | Channel map: brightness, preset, palette, foreground RGB, background RGB, speed, intensity | Section 5 |
| R5 | Ten presets selected by DMX value bands of 16 | Section 5 |
| R6 | Commands may be delayed/queued because several channels change together | Section 6 |
| R7 | Web page configuration | Section 9 |
| R8 | Optional 4x20 I2C LCD | Section 11 |
| R9 | IO17 enables/disables output to the WLEDs | Section 8 |
| R10 | IO18 sends on/off to all WLEDs | Section 8 |
| R11 | 1 to 4 segments per WLED, same settings on all | Section 7 |
| R12 | Per-device option to not re-apply settings after a preset | Section 7 |

## 3. Hardware

| Function | GPIO | Notes |
| --- | --- | --- |
| RS-485 receiver output (RX) | 5 | UART1 RX and RMT break detection on the same pin |
| RS-485 TX | 4 | Not used for receiving |
| RS-485 enable | 2 | Driven to `RS485_EN_LEVEL` (default LOW) at boot |
| Button: output enable/disable | 17 | To GND, internal pull-up, debounced 30 ms |
| Button: all on/off | 18 | To GND, internal pull-up, debounced 30 ms |
| I2C SDA / SCL | 21 / 22 | LCD at 0x3F or 0x27, auto-detected |

Target: classic ESP32 (esp32dev). GPIO17 conflicts with PSRAM on WROVER modules, so a module without PSRAM is assumed. All pins and levels are in `src/config.h`. Upload and monitor port is COM9 (`platformio.ini`).

## 4. Software architecture

### 4.1 Modules

| File | Responsibility |
| --- | --- |
| `main.cpp` | Setup, DMX task, Wi-Fi start-up and fallback AP, buttons, main loop |
| `wled_sender.*` | Per-fixture state, change detection, queue, HTTP delivery |
| `settings.*` | Settings structure, JSON load/save/validate (LittleFS) |
| `webui.*` | Embedded web page and REST-style API |
| `display.*` | LCD detection and rendering |
| `app.h` | Shared application state and cross-module callbacks |
| `config.h` | Pins, limits, Wi-Fi constants, channel offsets |

### 4.2 Tasks and threading

| Task | Core | Role |
| --- | --- | --- |
| `dmx` (stack 6 KB, priority 1) | 1 | Blocks on the DMX library, passes each frame to the sender |
| Arduino `loop` | 1 | Web server, buttons, LCD refresh, FPS counter, reboot handling |
| `wled0`, `wled1` (stack 8 KB, priority 1) | 0 | Build and send HTTP requests to the WLEDs |

All fixture state is protected by one mutex. The HTTP request itself is made outside the mutex. A generation counter is incremented whenever settings are applied, so a request that finishes after a settings change is discarded instead of corrupting the new state.

The `dmx` task and the `loop` task share core 1 at equal priority. The DMX library waits by yielding, which works with equal priority but would starve `loop` if the DMX task had a higher priority.

## 5. DMX channel map

Channels are relative to the fixture start address (1 to 502, so that 11 channels always fit).

| Ch | Function | WLED JSON |
| --- | --- | --- |
| 1 | Brightness | `bri` (0 to 255) |
| 2 | Preset | `ps` (1 to 10) |
| 3 | Palette | `seg[n].pal` |
| 4, 5, 6 | Foreground R, G, B | `seg[n].col[0]` |
| 7, 8, 9 | Background R, G, B | `seg[n].col[1]` |
| 10 | Effect speed | `seg[n].sx` |
| 11 | Effect intensity | `seg[n].ix` |

Preset bands: 0 to 15 selects preset 1, 16 to 31 preset 2, and so on up to 144 to 159 for preset 10. Values 160 to 255 mean "no change". The palette value is sent as the WLED palette index, capped at a configurable maximum (default 70). Channels 7 to 9 are interpreted as background red, green, blue.

Fixtures may overlap in address range (for mirrored lights). The web page warns about overlaps but allows them.

## 6. Data flow and queueing

1. The DMX task reads the first N channels, where N is the highest channel any enabled fixture needs. If N is 400 or less it uses `readBytesWhenAvailable` for low latency, otherwise `readBytesWhenFoundBreak`.
2. `onDmxFrame()` copies each fixture's 11 values into its runtime state and records the time of the last change.
3. A worker task scans the fixtures. A fixture is sent to when all of these hold: output is enabled, "all off" is not active, it has received DMX data, at least the **settle window** has passed since its last DMX change, at least the **minimum interval** has passed since its last message, and it is not in back-off.
4. The message is built from the difference between the latest DMX values and the values last **delivered**. Only changed values are included, and all changes are merged into one request.
5. On success the delivered values are recorded. On failure nothing is recorded, so the same data is retried.

This gives natural queueing: several DMX channels changing together become one HTTP request, and fast faders are rate-limited to the minimum interval per fixture. Two workers send to different fixtures in parallel.

### 6.1 Timing defaults (all configurable)

| Setting | Default |
| --- | --- |
| Settle window | 50 ms |
| Minimum interval per WLED | 80 ms |
| Fade time sent to WLED | 0 ms (instant) |
| Re-apply delay after preset | 200 ms |
| HTTP timeout | 400 ms |
| Highest palette index | 70 |

### 6.2 Offline devices

A failed request marks the fixture offline and delays its next attempt, starting at about 0.5 s and doubling up to 5 s. Other fixtures are not affected. When a fixture succeeds again after being offline, its complete state is re-sent, because a rebooted WLED will have lost it.

### 6.3 DMX loss

If no frame arrives for 1.5 s, the LCD and web page show "no signal". The last values are held and nothing new is sent.

## 7. WLED protocol

Transport is HTTP `POST http://<host>/json/state` with `Content-Type: application/json`. A new connection is used per request (`Connection: close`), because the ESP32 has a small socket pool and ten permanent connections would exhaust it. Each message contains `"v":false` so WLED returns a short reply. Only HTTP status 2xx counts as success.

### 7.1 State update

Example for a fixture with 3 segments where brightness, colors, palette, speed and intensity changed:

```json
{"v":false,"transition":0,"bri":200,
 "seg":[{"id":0,"col":[[255,0,10],[0,0,0]],"pal":5,"sx":128,"ix":64},
        {"id":1,"col":[[255,0,10],[0,0,0]],"pal":5,"sx":128,"ix":64},
        {"id":2,"col":[[255,0,10],[0,0,0]],"pal":5,"sx":128,"ix":64}]}
```

Foreground and background colors are always sent together, so no assumption is made about how WLED treats empty color entries. `bri` is the master brightness. The segments must already exist in WLED; the firmware only addresses ids 0 to n-1.

### 7.2 Segments (1 to 4 per device)

Each fixture has a segment count. Channels 3 to 11 are applied identically to every segment of that fixture. Brightness is not a per-segment value.

### 7.3 Presets

A preset change is sent on its own: `{"v":false,"ps":2}`. Loading a preset replaces colors, speed and so on inside WLED, so the other channels are handled according to the fixture's **Re-apply after preset** option:

- **On (default):** after the re-apply delay, the current DMX values for channels 1 and 3 to 11 are re-sent, so DMX keeps control.
- **Off:** the values are assumed to be whatever the preset set. Nothing is re-sent until the next DMX change.

### 7.4 Manual on/off

`{"v":false,"on":true}` or `"on":false`. These commands have priority over everything else, ignore the settle window, and are retried until they succeed. After an "on" succeeds, the full DMX state is re-synchronised.

## 8. Buttons and output control

| Control | Behaviour |
| --- | --- |
| IO17 | Toggles output enabled/disabled. The setting is stored in flash. When output is disabled no DMX-derived messages are sent. When it is enabled again, every WLED is re-synchronised to the current DMX state (this re-sends presets, which restarts a preset's effect). |
| IO18 | Toggles "all off" / "all on". Off sends `on:false` to every enabled WLED and suppresses DMX output. On sends `on:true`, then re-synchronises. This works even when output is disabled with IO17. The state is not stored across reboots. |

The web page has equivalent buttons. The LCD shows a short message when either control is used.

## 9. Configuration and web interface

### 9.1 Settings

Per device: name, IP address or hostname, DMX start address (1 to 502), enabled, segment count (1 to 4), re-apply after preset. Global: Wi-Fi SSID and password, device name (also the mDNS name), the timing values in section 6.1.

Settings are validated on save (address range, host characters, fixture count, value ranges). A pasted `http://` prefix or trailing slash in a host is removed. They are stored as JSON in LittleFS (`/config.json`). The Wi-Fi password is never sent back to the browser; leaving the field empty keeps the saved password. The output-enabled flag is stored separately in NVS.

### 9.2 HTTP interface

| Method and path | Purpose |
| --- | --- |
| `GET /` | The configuration page (embedded in the firmware) |
| `GET /api/config` | Current settings as JSON |
| `POST /api/config` | Validate, save and apply settings. A change to Wi-Fi settings or device name restarts the device. |
| `GET /api/status` | Wi-Fi, DMX state and frame rate, output and all-off state, per-fixture state, counters and latest values |
| `POST /api/cmd?c=out_toggle\|all_on\|all_off` | Same actions as the buttons |

The page shows a status dot per fixture (grey: not contacted yet, green: online, red: offline) and is refreshed every 1.5 s. Applying new settings takes effect without a reboot except for the Wi-Fi case.

### 9.3 Wi-Fi behaviour

The device connects as a station with sleep disabled for lower latency and announces itself with mDNS (`<device name>.local`). If no credentials are saved or the connection fails within 15 s, it starts an access point named `DMX2WLED-XXXX` (last four hex digits of the MAC) with password `dmx2wled` and the page is at `192.168.4.1`. If credentials are saved and no client is connected to the access point, the device restarts after 5 minutes to retry the real network.

The configuration page has no login, by decision. It is reachable by anyone on the same network.

## 10. Persistence

| Data | Storage |
| --- | --- |
| Settings including fixtures and Wi-Fi | LittleFS file `/config.json` |
| Output enabled flag | NVS (Preferences, namespace `dmx2wled`) |
| Runtime state (last values, online state, counters) | RAM only |

## 11. LCD (optional)

The display is detected on I2C at start-up. If it is absent, all display calls do nothing. The layout is refreshed every 250 ms and only changed lines are written:

```
IP 192.168.1.20
DMX: OK  44 fps
Out:ON  All:DMX
OK:10 OFF:0 ?:0
```

The last line shows online, offline and not-yet-contacted fixtures. Button actions replace it for 2 s. In access-point mode line 1 shows the AP address. Because a fixture only becomes "online" after the first successful request, the `?` count is non-zero until DMX data has caused a first message.

## 12. Capacity and performance

- 24 fixtures x 11 channels = 264 DMX channels at most.
- Each fixture is limited to one request per minimum interval (80 ms by default), about 12 per second. With all 24 fixtures changing continuously this is about 290 requests per second in theory; in practice it is limited by Wi-Fi and WLED response time, and two workers send at a time. Fixtures that are not changing cost nothing.
- A request body is at most about 400 bytes with 4 segments (buffer 512 bytes).
- Expect latency from DMX change to WLED update of roughly settle window plus one HTTP round trip (typically 60 to 150 ms).
- Smooth fades from a lighting desk may appear stepped at 12 updates per second per fixture. Reducing the minimum interval raises the load on the Wi-Fi and the WLEDs.

## 13. Build and dependencies

- PlatformIO, framework Arduino, board `esp32dev`. Default platform is the official `espressif32` (Arduino core 2.0.x). A second environment, `esp32dev_core3`, uses the pioarduino platform (core 3.3 or later). The DMX library supports both.
- Libraries: `Dmx_ESP32` (GitHub, devarishi7), ArduinoJson 7, LiquidCrystal\_I2C (marcoschwartz). Built-in: WiFi, WebServer, HTTPClient, ESPmDNS, LittleFS, Preferences, Wire.
- The web page is part of the firmware, so no filesystem image needs to be uploaded.

## 14. Verification status

| Area | Status |
| --- | --- |
| Queue, merge, preset hold, re-apply, all-off, output disable, back-off and recovery, multi-segment payloads | Tested on a PC with stubbed Arduino and FreeRTOS headers |
| Compilation for ESP32 | Not yet done (build environment had no access to the PlatformIO registry) |
| DMX reception, buttons, LCD, web page, real WLED devices | Not yet tested on hardware |

Suggested acceptance tests on hardware: DMX present and lost; two channels changed at once (one request); each preset band including the 160 and above case; palette above the configured maximum; one WLED unplugged while the others keep updating; Wi-Fi credentials changed; fallback AP; both buttons with and without DMX; two overlapping fixtures; 4 segments on one device.

## 15. Risks and open points

| Risk | Mitigation or note |
| --- | --- |
| RS-485 enable pin level is board dependent (the original example drove it HIGH, the default is now LOW) | Single constant in `config.h`; check first if no DMX is received |
| Core 2.x and 3.x differ in the DMX library path | Both environments provided |
| ESP32 socket limit with many simultaneous connections | One short-lived connection per request, two workers |
| Segments not existing in WLED | User must configure them in WLED; documented |
| Preset re-sync after IO17/IO18 restarts a preset effect | Accepted behaviour, documented |
| No authentication on the configuration page | Accepted; fallback AP is protected by a WPA2 password |
| Hostnames and `.local` names add DNS delay | Use IP addresses |
| WLED palette count differs between versions | Maximum palette index is configurable |

## 16. Possible future work

- Optional password for the configuration page.
- Periodic health check of idle WLEDs so the online state is known before DMX arrives.
- Per-fixture palette maximum and per-segment overrides.
- Smoothing or interpolation of fast DMX changes.
- Art-Net or sACN input as an alternative to the cable.
- Over-the-air firmware update.

## 17. HTML Page
![DMX2WLED Webpage](doc/DMX2WLED_Webpage.png)


# ESP32-S3-Touch-LCD-7 Development Project

ESP-IDF + LVGL v9 wall display for the [Waveshare ESP32-S3-Touch-LCD-7](https://docs.waveshare.net/ESP32-S3-Touch-LCD-7/): **Hong Kong Light Rail (LRT) next-train timetable**, **Home Assistant weather & smart-home controls over MQTT**, **animated Fubuki/Gura status poses (GIF)**, on-device **Settings / WiFi**, and **idle power saving** (backlight off + RGB panel stop) with **Wi-Fi CSI wave-to-wake**.

Day-to-day work tracks branch **`Development`** (feature branches cut from `Development`; not `main` unless cutting a release).

## Hardware

- Board: Waveshare ESP32-S3-Touch-LCD-7 (ESP32-S3N16R8)
- 7" 800×480 RGB IPS capacitive touch LCD (GT911)
- 16 MB Flash + 8 MB Octal PSRAM
- Interfaces: USB, I2C, RS485, CAN, SD card, battery, etc.

## Features (current)

### Home screen (800×480)

- **Top bar (40 px):** left-aligned DRAM/PSRAM sysmon (`CPU: --%` intentionally disabled to avoid RGB bounce underrun), centered SNTP clock (`Asia/Shanghai`, UTC+8), WiFi status icon (tap to open WiFi Settings), and Settings gear.
- **Split layout:** left **LRT timetable (40%)** / right **60%** divided vertically into **weather + HA control keys (45%)** on top and **animated character poses (55%)** below.
- **LRT timetable (left 40%):** polls MTR Next Train API (`rt.data.gov.hk`) over HTTPS on a Settings interval (default **1 min**) inside a daily period window. Shows one platform at a time (tap platform header to cycle). Tap a **route / car number** to highlight that row across refreshes until cleared or the station changes.
- **Station picker:** open from Settings (or the schedule station control). Stations grouped by district (**屯門** / **元朗** / **天水圍**), collapsible sections, up to **3 pinned** stations at the top. Default stop: **藍地** (`350`).
- **Weather (right top):** compact single-row view (`place | current temp + icon + condition | 2h hourly forecast | humidity + wind + status + updated time`). Pushed from Home Assistant over MQTT (retained JSON). Tap the place name to request an HA refresh. Cadence is owned by HA (typically ~15 min), not by a local poll timer.
- **HA control keys (right middle):** single row of 4 toggle buttons — **Shapes**, **IML**, **兩燈** (group), and **抽濕** (also displays live bathroom RH% when ON). Publishes MQTT `TOGGLE` commands and tracks retained `ON`/`OFF` states; flashes amber if no HA confirmation arrives within 2 s.
- **Animated character poses (right bottom):** side-by-side **200×200 RGB565 GIFs** embedded in Flash (8 GIFs, ~1.40 MB total):
  - **Fubuki** reacts to HA weather state (`sunny`, `clear-night`, rain/storm, cloudy/fog, unknown)
  - **Gura** reacts to HA device state (`dehum` when dehumidifier is ON, `relax` when lights are ON, `rest` when all OFF)
  - Optional **Char debug** mode in Settings allows tapping either character to cycle poses manually.

### Settings (gear)

- **MQTT broker (HA weather & controls):** Broker IP / host, port (default **1883**). Save reconnects MQTT if host/port changed.
- **Timetable (LRT):** Interval (min), Period start/end (local Asia/Shanghai hours), station picker entry.
- **Display — Idle dim:** minutes with no touch before idle (default **10**, range **0–180**; **0** = never). Persisted in NVS.
- **Display — Wave wake (CSI):** idle proximity/hand-wave wake sensitivity (`Off`, `1 / 10` nearest/strictest … `10 / 10` farthest/most sensitive; default **`5 / 10`**). Persisted in NVS (migrates legacy `0–3` presets automatically).
- **CSI visual tune (`Open >`):** live waveform visualizer (`lv_chart` showing real-time CSI score vs wake threshold line, status badge, `Hits`, `Recal`, `Reset Peak`, and `Defaults`) with NVS-persisted tuning for **Preset (1–10)**, **Min Ratio** (`1.5x–20.0x`), **Min Delta** (`0.010–0.300`), **Req Hits** (`1–6 / 6`), **Wave Bias** (`0%–100%`), **Arm Delay** (`5–120 s`), and **Ping Rate** (`5 / 10 / 20 Hz`).
- **Character debug:** toggle tap-to-cycle pose preview on Fubuki / Gura. Persisted in NVS.
- Separate **WiFi Settings** page for SSID/password (NVS). Optional compile-time fallback: `wifi_config.h` (gitignored).

### Idle dim / wake

After **Idle dim** minutes with no touch:

1. **Pause** character GIF animations and **LRT API** fetches (**WiFi + MQTT stay connected**)
2. Turn CH422G **backlight off**
3. **Stop RGB panel** (`esp_lv_adapter_sleep_prepare` + `esp_lcd_panel_del`) so PCLK / DMA / bounce stop — while keeping the **DOUBLE_FULL PSRAM framebuffers persistent (`user_fbs`)** across `panel_del` so repeated wakes do not fail PSRAM allocation beside the GIF canvases

**Wake** on touch or CSI wave: stop CSI + probe socket first, recreate RGB panel reusing the persistent framebuffers, recover LVGL adapter, backlight on, resume GIF animations and LRT + **immediate** fetch. A **touch wake gesture is ignored as UI input** (no accidental taps on controls underneath).

- **Wi-Fi CSI wave-to-wake (idle only):** when `Wave wake (CSI)` is `1–10`, the display stays dormant after entering idle, enables STA-mode LLTF CSI (no promiscuous mode; PSRAM ring buffer and DSP arrays on the existing `idle_rgb` task) plus a lightweight gateway ICMP echo probe (`5 / 10 / 20 Hz`) for the last ~5 s to calibrate ambient baseline, and arms at **Arm Delay** (default **30 s**). Disabled whenever the screen is awake.

Rough power (USB 5 V, not measured): wake ~400–500 mA; idle (backlight + RGB off, WiFi/MQTT on) ~80–150 mA (mid ~100 mA).

## Architecture (high level)

```text
starter/main
├── main.c              boot: NVS, global PSRAM cJSON hooks, WiFi early init, RGB+touch, idle bind, UI
├── app/https_guard.*   HTTPS mutex + internal DRAM heap gate
├── app/ui/             home split, LRT schedule/picker, weather + GIF chars, HA controls, settings, CSI tune, idle, topbar, WiFi UI
├── app/lrt/            MTR Next Train HTTPS client + station table (districts)
├── app/mqtt/           HA MQTT client (weather, device states/commands, bathroom humidity)
├── app/weather/        weather model / HA JSON parser for UI
├── app/settings/       NVS settings (MQTT, LRT schedule/pins, idle, char_debug, CSI wake params)
├── app/wifi/           STA manager + idle-only Wi-Fi CSI wave-to-wake
└── assets/             8 embedded 200×200 char GIFs, weather/UI/LRT icons, GenWan TC font
```

Home Assistant (Synology NAS Docker) publishes retained weather JSON, device states, and bathroom humidity, and listens for refresh/toggle commands. LRT uses HTTPS to the public HK Next Train API on a timer window.

## Known limitations & hardware tuning

- **No true deep-sleep touch wake** on this path: GT911 INT wiring / adapter constraints led to keeping WiFi/MQTT up and stopping only backlight + RGB PCLK/DMA.
- **Flash / PSRAM clocks:** keep matched **80 MHz** Flash+PSRAM. **120 MHz + HPM** previously caused an all-white RGB panel — do not re-enable without device verification. See `starter/NOTES_display_flash.md`.
- **RGB timing & DRAM:** PCLK is tuned to **12 MHz** with a **6-line** bounce buffer (`starter/components/waveshare_rgb_lcd_port.h`) and tear mode **DOUBLE_FULL** (persistent framebuffers in PSRAM). `SPIRAM_MALLOC_ALWAYSINTERNAL=0`, PSRAM mbedTLS/MQTT/cJSON buffers, and PSRAM LVGL task stack preserve internal DRAM for WiFi/RGB DMA. After changing flash/PSRAM clocks or tear mode: `idf.py fullclean` then rebuild.
- **App flash headroom:** `factory` partition in `starter/partitions.csv` is **8 MB** (`0x800000`, expanded from 4 MB on the 16 MB chip), leaving generous headroom after embedding the 8 GIFs (~1.40 MB).
- **Wi-Fi CSI wave-to-wake:** single-antenna CSI (`CONFIG_ESP_WIFI_CSI_ENABLED=y`) detects RF multipath perturbation along the AP–device path rather than true optical distance, so wall placement and router angle affect sensitivity. Use **Settings → CSI visual tune** to observe the live baseline and hand-wave peak on site.
- Idle power is **not** ultra-low (WiFi/MQTT remain connected by design).

## Prerequisites

- ESP-IDF v5.3+ (built/tested on ESP-IDF 5.x / 6.x with Component Manager)
- VS Code with ESP-IDF extension (recommended), or ESP-IDF export script in a terminal
- USB Type-C **data** cable

## Quick start

1. Optional WiFi fallback (prefer on-screen WiFi Settings → NVS):

```bash
cd starter/main
copy wifi_config.h.example wifi_config.h
# edit WIFI_SSID / WIFI_PASSWORD — never commit wifi_config.h
```

2. Build and flash (ESP-IDF environment / VS Code ESP-IDF terminal):

```bash
cd starter
idf.py set-target esp32s3
idf.py build
idf.py -p COMx flash monitor
```

First build downloads LVGL / `esp_lvgl_adapter` / GT911 / `mqtt` / `cjson` into `managed_components/` (gitignored). CMake automatically re-applies `tools/patch_esp_lvgl_adapter.py` after component refresh (RGB bridge INTERNAL DRAM alloc + partial buffer `use_psram` fix).

3. After boot: connect WiFi, open **Settings**, set MQTT broker host, Save. Confirm HA automations are publishing (see below).

### Flash notes

- First flash may need **BOOT** held while connecting USB, then release and flash.
- Keep **matched Flash + PSRAM 80 MHz** (see `starter/sdkconfig.defaults`). Avoid **120 MHz + HPM** on this board path — can white-screen.
- After changing flash/PSRAM clocks or tear mode: `idf.py fullclean` then rebuild.
- Longer display / DRAM notes and current resource budget (`idf.py size`): `starter/NOTES_display_flash.md`.

## Home Assistant MQTT topics

| Topic | Direction | Notes |
|-------|-----------|-------|
| `ha/weather/home` | HA → ESP | Retained JSON, QoS 1 |
| `ha/weather/home/refresh` | ESP → HA | Payload `"1"` asks HA to republish weather |
| `home/esp/esp32-s3-lcd7-01/cmd/light/shapes_dd26` | ESP → HA | Payload `"TOGGLE"`, QoS 1 |
| `home/esp/esp32-s3-lcd7-01/cmd/light/nanoleaf_iml_19a` | ESP → HA | Payload `"TOGGLE"`, QoS 1 |
| `home/esp/esp32-s3-lcd7-01/cmd/light/group` | ESP → HA | Payload `"TOGGLE"`, QoS 1 (both lights) |
| `home/esp/esp32-s3-lcd7-01/cmd/dehumidifier` | ESP → HA | Payload `"TOGGLE"`, QoS 1 |
| `home/ha/light/shapes_dd26/state` | HA → ESP | Retained `"ON"` / `"OFF"`, QoS 1 |
| `home/ha/light/nanoleaf_iml_19a/state` | HA → ESP | Retained `"ON"` / `"OFF"`, QoS 1 |
| `home/ha/dehumidifier/state` | HA → ESP | Retained `"ON"` / `"OFF"`, QoS 1 |
| `home/ha/humidity` | HA → ESP | Retained bathroom RH% (numeric), QoS 1 |

HA weather & controls automation docs and packages:

- `docs/ha/README-esp-weather-mqtt.md`
- `docs/ha/esp_weather_mqtt.yaml`
- `docs/ha/esp_controls_mqtt.yaml`

## What's in `starter/`

| Path | Role |
|------|------|
| `main/main.c` | Boot: NVS, global PSRAM cJSON hooks, WiFi early init, RGB+touch, idle bind, UI |
| `main/app/https_guard.*` | HTTPS concurrency lock + internal DRAM heap gate |
| `main/app/ui/` | Home split, LRT schedule/picker, weather + GIF chars, HA controls, settings, CSI tune, idle, topbar/clock, WiFi UI |
| `main/app/lrt/` | Next Train HTTPS client + station table (districts) |
| `main/app/mqtt/` | HA MQTT client (weather, device states/commands, humidity) |
| `main/app/weather/` | Weather model / HA JSON parser for UI |
| `main/app/settings/` | NVS settings (MQTT, LRT schedule/pins, idle, char_debug, CSI wake params) |
| `main/app/wifi/` | STA manager + idle-only Wi-Fi CSI wave-to-wake (`csi_wake.*`) |
| `main/assets/chars/` | 8 embedded 200×200 Fubuki/Gura GIFs + descriptor table |
| `components/waveshare_rgb_lcd_port.*` | RGB LCD (persistent PSRAM FBs) + CH422G backlight + GT911 |
| `tools/patch_esp_lvgl_adapter.py` | Re-applied adapter INTERNAL/PSRAM fixes |
| `tools/gen_*.py` | Asset conversion / GIF generation scripts |
| `main/idf_component.yml` | `lvgl ^9`, `esp_lvgl_adapter`, `esp_lcd_touch_gt911`, `cjson`, `mqtt` |

## Resources

- Waveshare Docs: https://docs.waveshare.net/ESP32-S3-Touch-LCD-7/
- Waveshare Examples: https://github.com/waveshareteam/ESP32-S3-Touch-LCD-7
- ESP-IDF (ESP32-S3): https://docs.espressif.com/projects/esp32s3/

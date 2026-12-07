# Display / Flash / PSRAM notes (ESP32-S3-Touch-LCD-7)

## White screen after Flash+PSRAM 120 MHz + HPM (2026-10-21)

**Symptom:** After flashing a build with matched Flash+PSRAM **120 MHz** and
`SPI_FLASH_HPM_ENA` / `BOOTLOADER_FLASH_DC_AWARE`, the panel was **all white**.
CH422G backlight stayed on; RGB framebuffer / PSRAM XIP was unusable.

**Also seen:** Live `sdkconfig` could disagree with defaults
(`FLASHFREQ_120M=y` but `FLASHFREQ="80m"` string mismatch).

**Working recovery (commit `c82f1fc`, later reverted for a 120M fullclean retest):**

- Matched **Flash + PSRAM 80 MHz** (same as Waveshare `09_lvgl_v9_demo`)
- Do **not** enable `CONFIG_SPI_FLASH_HPM_ENA` / `CONFIG_BOOTLOADER_FLASH_DC_AWARE` for this board path
- **PCLK 16 MHz**, bounce buffer **~10 lines**
- Keep HTTPS hardening (mbedtls buffers in PSRAM, soft heap gate, AES soft fallback, no 1 Hz `uxTaskGetSystemState` CPU% sampling)

**sdkconfig.defaults keys for the 80M recovery:**

```
CONFIG_ESPTOOLPY_FLASHFREQ_80M=y
# CONFIG_ESPTOOLPY_FLASHFREQ_120M is not set
# CONFIG_BOOTLOADER_FLASH_DC_AWARE is not set
# CONFIG_SPI_FLASH_HPM_ENA is not set
CONFIG_SPIRAM_SPEED_80M=y
# CONFIG_SPIRAM_SPEED_120M is not set
```

**PCLK** in `starter/components/waveshare_rgb_lcd_port.h`:

```
#define EXAMPLE_LCD_PIXEL_CLOCK_HZ      (16 * 1000 * 1000)
#define EXAMPLE_RGB_BOUNCE_LINES        (10)
```

**120 MHz path that was under retest** (Waveshare instructions / RGB bandwidth):
`FLASHFREQ_120M` + `SPIRAM_SPEED_120M` + HPM + DC_AWARE. That path previously
built only after silencing HPM `#warning`s (`25e32a6`) but produced the white
screen in device testing. Prefer **fullclean** whenever changing these clocks.

**Related:** Espressif RGB drift FAQ; Waveshare ESP32-S3-Touch-LCD-7 menuconfig
list. Drift ≠ white screen: 1s rhythm drift was improved by stopping per-second
CPU% sampling; white screen was specifically 120M+HPM.

## 2026-10-21 UI freeze after 80M restore (edbe1cc)
Symptom: panel shows first frame, then clock/weather/LRT never update.
Cause: PCLK 16 MHz + Flash/PSRAM 80 MHz made RGB bounce ISR dominate CPU;
LVGL task starved (FB kept scanning = frozen picture). Also clock timer
was 15s and WiFi PS_MIN_MODEM slowed NTP/first HTTPS.
Fix: PCLK 12 MHz, clock/poll timers 1s (still no uxTaskGetSystemState), WIFI_PS_NONE.
Keep matched 80 MHz flash+PSRAM (no 120M+HPM).

## 2026-10-21 UI freeze root cause (43bce13 serial)

**Serial:**
```
E esp_lvgl:disp: alloc partial draw buffer 80000 bytes failed
W tear mode 4 setup failed, falling back
E lcd.rgb: esp_lcd_rgb_panel_register_event_callbacks: user context not in internal RAM
W bridge_v9: register panel callbacks failed (258)
```
Then UI ready + WiFi OK but clock/weather/LRT frozen.

**Cause:**
1. `DEFAULT_RGB` = `TRIPLE_PARTIAL` (mode 4) allocates an 80KB partial draw buffer with
   `use_psram=false` (hardcoded in adapter `display_manager.c`). After WiFi early init +
   RGB bounce, INTERNAL contiguous heap cannot satisfy it.
2. Bridge object is `calloc`'d → lands in PSRAM (`ALWAYSINTERNAL=512`). RGB panel ISR
   callbacks require `user_ctx` in **INTERNAL** RAM → register fails (258) → no vsync /
   flush-done → LVGL never advances → frozen frame.

**Fix:**
- Tear mode → `DOUBLE_FULL` (panel FBs in PSRAM; no 80KB INTERNAL partial buf)
- Patch adapter: bridge `heap_caps_calloc(..., MALLOC_CAP_INTERNAL)`; partial buf honors `use_psram`
- `tools/patch_esp_lvgl_adapter.py` re-applied from `main/CMakeLists.txt`

## Current resource budget (2026-12-07, `fix/inspect-hardening-cleanup`)

Board is ESP32-S3N16R8: **16 MB flash**, **8 MB oct PSRAM**. Keep Flash+PSRAM **80 MHz** (`CONFIG_SPI_FLASH_HPM_DIS=y`). Re-measure with `idf.py size` in `starter/` after sourcing the EIM profile.

### App flash (8 MB factory)

| | |
|---|---|
| Factory partition | `0x800000` (8.00 MB) at `0x10000` (`partitions.csv`) |
| App binary | `0x37c260` (~3.48 MB) |
| Free in factory | `0x483da0` (~4.52 MB, **56%**) |
| Eight char GIFs | ~1.94 MB (`main/assets/chars/*_244x240.gif`) |
| Bootloader | `0x5820`; slot **31%** free |

With `factory` enlarged to 8 MB, there is ~4.52 MB of free app flash headroom. Still avoid embedding uncompressed 640×360 source GIFs into the app.

`idf.py size` image: Flash Data **2,401,632** (mostly `.rodata` / GIFs), Flash Code **1,030,340**. Total image **3,654,118** bytes.

### Chip flash (headroom)

16 MB chip. Factory (`0x800000`) ends at `0x810000`. About **7.94 MB** after that remains unused by the partition table (`nvs` + `phy_init` + `factory` only).

### Internal RAM (DIRAM)

| | Used | Remain | Total |
|---|---:|---:|---:|
| DIRAM | 242,766 (71.03%) | **98,994** | 341,760 |
| `.text` | 198,215 | | |
| `.data` | 22,867 | | |
| `.bss` | 20,656 | | |
| `.vectors` | 1,028 | | |
| RTC SLOW / FAST | 36 B / 24 B | 8,156 / 8,168 B | 8,192 each |

Most `malloc` goes to PSRAM (`SPIRAM_MALLOC_ALWAYSINTERNAL=0`). The ~99 KB DIRAM remainder is for DMA / Wi‑Fi / stacks that must stay internal. `RESERVE_INTERNAL` is 20,480.

### PSRAM (8 MB, runtime)

Plenty. Typical live users:

- Two GIF RGB565 canvases: `2 × 244 × 240 × 2` ≈ **234 KB**
- RGB 800×480 framebuffer ≈ **768 KB** (DOUBLE_FULL, in PSRAM)
- LVGL widgets / MQTT buffers

Animation limit is CPU + 80 MHz Flash/PSRAM + PCLK, not PSRAM size.

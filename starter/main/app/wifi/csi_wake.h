#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "app_settings.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CSI_WAKE_OFF     0
#define CSI_WAKE_MIN     1
#define CSI_WAKE_DEFAULT 5
#define CSI_WAKE_MAX     10

typedef struct {
    bool hw_on;
    bool wifi_ok;
    bool calibrated;
    bool triggered;
    bool is_hit;
    float score;
    float peak_score;
    float base_mean;
    float base_std;
    float eff_thr;
    float ratio;
    float fps;
    int8_t rssi;
    uint8_t hits;
    uint8_t req_hits;
    uint16_t cal_frames;
} csi_wake_snapshot_t;

/** Populate min_ratio_x10, min_delta_x1000, req_hits from preset level (1..10). */
void csi_wake_apply_preset(uint8_t level, app_csi_cfg_t *cfg);

/**
 * Notify CSI wake module that display idle (RGB stopped) has begun.
 * Stays dormant, calibrates before arming at arm_delay_sec.
 * Must be called from the idle_worker task context.
 */
void csi_wake_enter_idle(void);

/**
 * Poll CSI wake state machine (~50 ms cadence in idle_worker).
 * Sends gateway ICMP echo probes while calibrating/armed and processes
 * queued LLTF CSI frames. Returns true when close-range movement / hand-wave
 * triggers display wake.
 */
bool csi_wake_poll(void);

/**
 * Stop Wi-Fi CSI callback and close the ICMP probe socket immediately.
 * Safe to call repeatedly; must be called before recreating the RGB panel.
 */
void csi_wake_stop(void);

/** Human-readable label for a CSI wake level (0 = Off, 1..10 = Near..Far). */
const char *csi_wake_level_label(uint8_t level);

/** Live visual tuning monitor mode (runs on LVGL timer while Tune page is open). */
void csi_wake_monitor_start(const app_csi_cfg_t *cfg);
void csi_wake_monitor_update_cfg(const app_csi_cfg_t *cfg);
void csi_wake_monitor_recal(void);
void csi_wake_monitor_reset_peak(void);
void csi_wake_monitor_poll(csi_wake_snapshot_t *out);
void csi_wake_monitor_stop(void);

#ifdef __cplusplus
}
#endif

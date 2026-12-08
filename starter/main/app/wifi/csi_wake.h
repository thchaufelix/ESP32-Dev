#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CSI_WAKE_OFF   0
#define CSI_WAKE_LOW   1
#define CSI_WAKE_MED   2
#define CSI_WAKE_HIGH  3

/**
 * Notify CSI wake module that display idle (RGB stopped) has begun.
 * Stays dormant for the first 25 s, calibrates during 25..30 s, and arms at 30 s.
 * Must be called from the idle_worker task context.
 */
void csi_wake_enter_idle(void);

/**
 * Poll CSI wake state machine (~50 ms cadence in idle_worker).
 * Sends 20 Hz gateway ICMP echo probes while calibrating/armed and processes
 * queued LLTF CSI frames. Returns true when close-range movement / hand-wave
 * triggers display wake.
 */
bool csi_wake_poll(void);

/**
 * Stop Wi-Fi CSI callback and close the ICMP probe socket immediately.
 * Safe to call repeatedly; must be called before recreating the RGB panel.
 */
void csi_wake_stop(void);

/** Human-readable label for a CSI wake level (0..3). */
const char *csi_wake_level_label(uint8_t level);

#ifdef __cplusplus
}
#endif

#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Four HA keys (Shapes / IML / 兩燈 / 抽濕) with live MQTT state. LVGL task. */
void ui_ha_controls_create(lv_obj_t *parent);

#ifdef __cplusplus
}
#endif

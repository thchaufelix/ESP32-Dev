#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Four HA keys (Shapes / IML / 兩燈 / 抽濕) with live MQTT state. LVGL task. */
void ui_ha_controls_create(lv_obj_t *parent);

/** True when the dehumidifier retained state is ON. */
bool ui_ha_dehum_is_on(void);

/** True when Shapes or IML retained state is ON. */
bool ui_ha_any_light_is_on(void);

#ifdef __cplusplus
}
#endif

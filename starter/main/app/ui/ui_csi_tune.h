#pragma once

#include <stdbool.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ui_csi_tune_back_cb_t)(void *user);
/** Called on LVGL task after Save successfully persists CSI settings. */
typedef void (*ui_csi_tune_saved_cb_t)(void *user);

void ui_csi_tune_prepare(lv_obj_t *parent,
                         ui_csi_tune_back_cb_t on_back,
                         ui_csi_tune_saved_cb_t on_saved,
                         void *user);

void ui_csi_tune_show(void);
void ui_csi_tune_hide(void);
bool ui_csi_tune_is_visible(void);

#ifdef __cplusplus
}
#endif

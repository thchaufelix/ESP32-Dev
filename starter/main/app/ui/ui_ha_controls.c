#include "ui_ha_controls.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "fonts.h"
#include "ha_mqtt.h"
#include "ui_weather.h"

static const char *TAG = "ui_ha_ctrl";

#define CTRL_WAIT_MS 2000
#define CTRL_FLASH_MS 180
#define CTRL_BG_NORMAL 0x1a1a28
#define CTRL_BG_FLASH 0xfbbf24

typedef enum {
    CTRL_SHAPES = 0,
    CTRL_IML,
    CTRL_GROUP,
    CTRL_DEHUM,
    CTRL_COUNT
} ctrl_id_t;

typedef enum {
    DEV_UNKNOWN = 0,
    DEV_OFF,
    DEV_ON,
} dev_state_t;

typedef struct {
    lv_obj_t *btn;
    lv_obj_t *state_lbl;
    lv_timer_t *wait;
    lv_timer_t *flash;
    ctrl_id_t id;
    dev_state_t snap_a;
    dev_state_t snap_b;
    bool expect_on;
    bool pending;
} ctrl_btn_t;

static ctrl_btn_t s_btns[CTRL_COUNT];
static dev_state_t s_shapes = DEV_UNKNOWN;
static dev_state_t s_iml = DEV_UNKNOWN;
static dev_state_t s_dehum = DEV_UNKNOWN;
static bool s_bath_hum_valid;
static float s_bath_hum;
static char s_dehum_text[20];
static bool s_state_hooked;
static bool s_hum_hooked;

static const char *onoff_text(dev_state_t st)
{
    switch (st) {
    case DEV_ON:
        return "ON";
    case DEV_OFF:
        return "OFF";
    default:
        return "未知";
    }
}

static uint32_t onoff_color(dev_state_t st)
{
    switch (st) {
    case DEV_ON:
        return 0x4ade80;
    case DEV_OFF:
        return 0x9aa4b8;
    default:
        return 0x6b7280;
    }
}

static void group_display(dev_state_t *out_st, const char **out_text, uint32_t *out_color)
{
    if (s_shapes == DEV_UNKNOWN || s_iml == DEV_UNKNOWN) {
        *out_st = DEV_UNKNOWN;
        *out_text = "未知";
        *out_color = 0x6b7280;
        return;
    }
    if (s_shapes == DEV_ON && s_iml == DEV_ON) {
        *out_st = DEV_ON;
        *out_text = "ON";
        *out_color = 0x4ade80;
        return;
    }
    if (s_shapes == DEV_OFF && s_iml == DEV_OFF) {
        *out_st = DEV_OFF;
        *out_text = "OFF";
        *out_color = 0x9aa4b8;
        return;
    }
    *out_st = DEV_UNKNOWN;
    *out_text = "混合";
    *out_color = 0xfbbf24;
}

static void label_set_text_if_changed(lv_obj_t *lbl, const char *text)
{
    if (lbl == NULL || text == NULL) {
        return;
    }
    const char *cur = lv_label_get_text(lbl);
    if (cur != NULL && strcmp(cur, text) == 0) {
        return;
    }
    lv_label_set_text(lbl, text);
}

static void refresh_btn_state(ctrl_id_t id)
{
    if (id < 0 || id >= CTRL_COUNT) {
        return;
    }
    ctrl_btn_t *b = &s_btns[id];
    if (b->state_lbl == NULL) {
        return;
    }
    const char *text = "未知";
    uint32_t color = 0x6b7280;
    if (id == CTRL_SHAPES) {
        text = onoff_text(s_shapes);
        color = onoff_color(s_shapes);
    } else if (id == CTRL_IML) {
        text = onoff_text(s_iml);
        color = onoff_color(s_iml);
    } else if (id == CTRL_DEHUM) {
        color = onoff_color(s_dehum);
        if (s_dehum == DEV_ON) {
            if (s_bath_hum_valid) {
                float r = roundf(s_bath_hum);
                if (fabsf(s_bath_hum - r) < 0.05f) {
                    snprintf(s_dehum_text, sizeof(s_dehum_text), "ON %.0f%%", (double)r);
                } else {
                    snprintf(s_dehum_text, sizeof(s_dehum_text), "ON %.1f%%", (double)s_bath_hum);
                }
            } else {
                snprintf(s_dehum_text, sizeof(s_dehum_text), "ON --%%");
            }
            text = s_dehum_text;
        } else {
            text = onoff_text(s_dehum);
        }
    } else {
        dev_state_t dummy;
        group_display(&dummy, &text, &color);
    }
    label_set_text_if_changed(b->state_lbl, text);
    lv_obj_set_style_text_color(b->state_lbl, lv_color_hex(color), 0);
}

static void cancel_wait(ctrl_btn_t *b)
{
    if (b == NULL) {
        return;
    }
    b->pending = false;
    if (b->wait) {
        lv_timer_delete(b->wait);
        b->wait = NULL;
    }
}

static void flash_restore_cb(lv_timer_t *timer)
{
    ctrl_btn_t *b = (ctrl_btn_t *)lv_timer_get_user_data(timer);
    if (b && b->btn) {
        lv_obj_set_style_bg_color(b->btn, lv_color_hex(CTRL_BG_NORMAL), 0);
    }
    if (b) {
        b->flash = NULL;
    }
}

static void flash_btn(ctrl_btn_t *b)
{
    if (b == NULL || b->btn == NULL) {
        return;
    }
    if (b->flash) {
        lv_timer_delete(b->flash);
        b->flash = NULL;
    }
    lv_obj_set_style_bg_color(b->btn, lv_color_hex(CTRL_BG_FLASH), 0);
    b->flash = lv_timer_create(flash_restore_cb, CTRL_FLASH_MS, b);
    lv_timer_set_repeat_count(b->flash, 1);
}

static bool group_matches_expected(bool expect_on)
{
    if (expect_on) {
        return s_shapes == DEV_ON && s_iml == DEV_ON;
    }
    return s_shapes == DEV_OFF && s_iml == DEV_OFF;
}

static void wait_timeout_cb(lv_timer_t *timer)
{
    ctrl_btn_t *b = (ctrl_btn_t *)lv_timer_get_user_data(timer);
    if (b == NULL) {
        return;
    }
    b->wait = NULL;
    if (!b->pending) {
        return;
    }
    b->pending = false;
    ESP_LOGW(TAG, "no HA confirm in %d ms (id=%d)", CTRL_WAIT_MS, (int)b->id);
    flash_btn(b);
}

static void arm_wait(ctrl_btn_t *b)
{
    cancel_wait(b);
    b->pending = true;
    b->wait = lv_timer_create(wait_timeout_cb, CTRL_WAIT_MS, b);
    lv_timer_set_repeat_count(b->wait, 1);
}

static void on_state_unlocked(ha_mqtt_dev_t dev, bool on)
{
    dev_state_t st = on ? DEV_ON : DEV_OFF;
    if (dev == HA_MQTT_DEV_SHAPES) {
        s_shapes = st;
        refresh_btn_state(CTRL_SHAPES);
        refresh_btn_state(CTRL_GROUP);
    } else if (dev == HA_MQTT_DEV_IML) {
        s_iml = st;
        refresh_btn_state(CTRL_IML);
        refresh_btn_state(CTRL_GROUP);
    } else if (dev == HA_MQTT_DEV_DEHUM) {
        s_dehum = st;
        refresh_btn_state(CTRL_DEHUM);
    }
    ui_weather_chars_on_device();

    for (int i = 0; i < CTRL_COUNT; i++) {
        ctrl_btn_t *b = &s_btns[i];
        if (!b->pending) {
            continue;
        }
        bool done = false;
        if (b->id == CTRL_SHAPES && s_shapes != b->snap_a) {
            done = true;
        } else if (b->id == CTRL_IML && s_iml != b->snap_a) {
            done = true;
        } else if (b->id == CTRL_DEHUM && s_dehum != b->snap_a) {
            done = true;
        } else if (b->id == CTRL_GROUP && group_matches_expected(b->expect_on)) {
            done = true;
        }
        if (done) {
            cancel_wait(b);
        }
    }
}

static void on_mqtt_state(ha_mqtt_dev_t dev, bool on, void *user)
{
    (void)user;
    if (esp_lv_adapter_lock(500) == ESP_OK) {
        on_state_unlocked(dev, on);
        esp_lv_adapter_unlock();
    }
}

static void on_mqtt_humidity(float rh, void *user)
{
    (void)user;
    if (esp_lv_adapter_lock(500) == ESP_OK) {
        s_bath_hum = rh;
        s_bath_hum_valid = true;
        refresh_btn_state(CTRL_DEHUM);
        esp_lv_adapter_unlock();
    }
}

static const char *cmd_topic_for(ctrl_id_t id)
{
    switch (id) {
    case CTRL_SHAPES:
        return HA_MQTT_TOPIC_CMD_LIGHT_SHAPES;
    case CTRL_IML:
        return HA_MQTT_TOPIC_CMD_LIGHT_IML;
    case CTRL_GROUP:
        return HA_MQTT_TOPIC_CMD_LIGHT_GROUP;
    case CTRL_DEHUM:
        return HA_MQTT_TOPIC_CMD_DEHUM;
    default:
        return NULL;
    }
}

static void btn_clicked_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    ctrl_btn_t *b = (ctrl_btn_t *)lv_event_get_user_data(e);
    if (b == NULL) {
        return;
    }
    const char *topic = cmd_topic_for(b->id);
    if (topic == NULL) {
        return;
    }

    if (b->id == CTRL_SHAPES) {
        b->snap_a = s_shapes;
    } else if (b->id == CTRL_IML) {
        b->snap_a = s_iml;
    } else if (b->id == CTRL_DEHUM) {
        b->snap_a = s_dehum;
    } else {
        b->snap_a = s_shapes;
        b->snap_b = s_iml;
        /* Not both OFF -> expect both OFF; otherwise expect both ON. */
        b->expect_on = (s_shapes == DEV_OFF && s_iml == DEV_OFF);
    }

    esp_err_t err = ha_mqtt_publish_toggle(topic);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "TOGGLE publish failed (%s) topic=%s", esp_err_to_name(err), topic);
    }
    arm_wait(b);
}

static void style_ctrl_btn(lv_obj_t *btn)
{
    lv_obj_set_height(btn, 64);
    lv_obj_set_flex_grow(btn, 1);
    lv_obj_set_style_min_width(btn, 0, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(CTRL_BG_NORMAL), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x252536), LV_STATE_PRESSED);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0x2a2a3a), 0);
    lv_obj_set_style_pad_all(btn, 6, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(btn, 2, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
}

static void make_ctrl_btn(lv_obj_t *row, ctrl_id_t id, const char *name, bool name_tc)
{
    ctrl_btn_t *b = &s_btns[id];
    memset(b, 0, sizeof(*b));
    b->id = id;

    b->btn = lv_button_create(row);
    style_ctrl_btn(b->btn);
    lv_obj_add_event_cb(b->btn, btn_clicked_cb, LV_EVENT_CLICKED, b);

    lv_obj_t *name_lbl = lv_label_create(b->btn);
    lv_label_set_text(name_lbl, name);
    lv_obj_set_style_text_font(name_lbl, name_tc ? font_tc_16() : &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(name_lbl, lv_color_hex(0xf0f4ff), 0);
    lv_label_set_long_mode(name_lbl, LV_LABEL_LONG_CLIP);

    b->state_lbl = lv_label_create(b->btn);
    lv_obj_set_width(b->state_lbl, LV_PCT(100));
    lv_obj_set_style_min_width(b->state_lbl, 0, 0);
    lv_obj_set_style_text_align(b->state_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(b->state_lbl, font_tc_16(), 0);
    lv_label_set_long_mode(b->state_lbl, LV_LABEL_LONG_CLIP);
    refresh_btn_state(id);
}

void ui_ha_controls_create(lv_obj_t *parent)
{
    memset(s_btns, 0, sizeof(s_btns));
    s_shapes = DEV_UNKNOWN;
    s_iml = DEV_UNKNOWN;
    s_dehum = DEV_UNKNOWN;
    s_bath_hum_valid = false;
    s_bath_hum = 0.0f;
    s_dehum_text[0] = '\0';

    lv_obj_set_style_bg_opa(parent, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(parent, 0, 0);
    lv_obj_set_style_pad_hor(parent, 10, 0);
    lv_obj_set_style_pad_ver(parent, 4, 0);
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(parent, 6, 0);
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    make_ctrl_btn(parent, CTRL_SHAPES, "Shapes", false);
    make_ctrl_btn(parent, CTRL_IML, "IML", false);
    make_ctrl_btn(parent, CTRL_GROUP, "兩燈", true);
    make_ctrl_btn(parent, CTRL_DEHUM, "抽濕", true);

    if (!s_state_hooked) {
        ha_mqtt_set_state_cb(on_mqtt_state, NULL);
        s_state_hooked = true;
    }
    if (!s_hum_hooked) {
        ha_mqtt_set_humidity_cb(on_mqtt_humidity, NULL);
        s_hum_hooked = true;
    }

    ESP_LOGI(TAG, "HA control keys ready (one row: shapes/IML/group/dehum)");
}

bool ui_ha_dehum_is_on(void)
{
    return s_dehum == DEV_ON;
}

bool ui_ha_any_light_is_on(void)
{
    return s_shapes == DEV_ON || s_iml == DEV_ON;
}

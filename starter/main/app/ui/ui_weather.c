#include "ui_weather.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "ui_icons.h"
#include "ha_mqtt.h"
#include "weather.h"
#include "wifi_manager.h"
#include "wx_icons.h"
#include "fonts.h"
#include "char_states.h"
#include "app_settings.h"
#include "ui_ha_controls.h"

static const char *TAG = "ui_weather";

#define HOURLY_SLOTS 2  /* UI shows two next hours only */

static lv_obj_t *s_root;
static lv_obj_t *s_place;
static lv_obj_t *s_temp;
static lv_obj_t *s_icon;
static lv_obj_t *s_condition;
static lv_obj_t *s_humidity;
static lv_obj_t *s_wind;
static lv_obj_t *s_hw_row;
static lv_obj_t *s_hourly_box;
static lv_obj_t *s_updated;
static lv_obj_t *s_status;
static lv_obj_t *s_hourly_time[HOURLY_SLOTS];
static lv_obj_t *s_hourly_icon[HOURLY_SLOTS];
static lv_obj_t *s_hourly_temp[HOURLY_SLOTS];
static volatile bool s_fetching;
static bool s_have_data;
static bool s_mqtt_hooked;
static uint32_t s_last_fp;
static bool s_have_last_fp;
static const lv_image_dsc_t *s_last_main_img;
static uint32_t s_last_main_recolor;
static const lv_image_dsc_t *s_last_hourly_img[HOURLY_SLOTS];
static uint32_t s_last_hourly_recolor[HOURLY_SLOTS];
static lv_obj_t *s_fubuki_img;
static lv_obj_t *s_gura_img;
static lv_obj_t *s_char_row;
static lv_obj_t *s_char_spacer;
static char s_wx_state[WEATHER_HA_STATE_MAX];
static const lv_image_dsc_t *s_fubuki_src;
static const lv_image_dsc_t *s_gura_src;
static bool s_chars_anim = true;

static const lv_image_dsc_t *const s_fubuki_frames[] = {
    &fubuki_wx_day,
    &fubuki_wx_night,
    &fubuki_wx_rain,
    &fubuki_wx_cloud,
    &fubuki_wx_unk,
};
#define FUBUKI_FRAME_COUNT ((int)(sizeof(s_fubuki_frames) / sizeof(s_fubuki_frames[0])))

static const lv_image_dsc_t *const s_gura_frames[] = {
    &gura_dehum,
    &gura_relax,
    &gura_rest,
};
#define GURA_FRAME_COUNT ((int)(sizeof(s_gura_frames) / sizeof(s_gura_frames[0])))

static bool char_debug_on(void);
static void chars_apply_rules(void);
static void chars_set_clickable(bool on);
static void chars_fit_to_spacer(lv_obj_t *spacer);
static void char_kick_gif(lv_obj_t *img);

static void fp_add_bytes(uint32_t *h, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < n; i++) {
        *h ^= p[i];
        *h *= 16777619u;
    }
}

static void fp_add_str(uint32_t *h, const char *s)
{
    if (s) {
        fp_add_bytes(h, s, strlen(s));
    }
}

static void fp_add_u32(uint32_t *h, uint32_t v)
{
    fp_add_bytes(h, &v, sizeof(v));
}

/** Content fingerprint — skips update_hhmm so HA timestamp-only republishes
 *  do not force a full LVGL restyle (local "Updated at" still refreshes). */
static uint32_t weather_fingerprint(const weather_data_t *w)
{
    uint32_t h = 2166136261u;
    if (w == NULL) {
        return 0;
    }
    fp_add_str(&h, w->place);
    fp_add_str(&h, w->condition);
    fp_add_str(&h, w->condition_en);
    fp_add_u32(&h, w->temp_valid ? 1u : 0u);
    if (w->temp_valid) {
        int t10 = (int)(w->temp_c * 10.0f);
        fp_add_u32(&h, (uint32_t)t10);
    }
    fp_add_u32(&h, (uint32_t)w->humidity);
    fp_add_u32(&h, (uint32_t)(int)(w->pressure_hpa * 10.0f));
    fp_add_u32(&h, (uint32_t)(int)(w->wind_kmh * 10.0f));
    fp_add_u32(&h, (uint32_t)w->wind_bearing);
    fp_add_u32(&h, (uint32_t)w->hourly_count);
    for (int i = 0; i < w->hourly_count && i < WEATHER_HOURLY_MAX; i++) {
        const weather_hourly_t *hh = &w->hourly[i];
        fp_add_str(&h, hh->time_hhmm);
        fp_add_str(&h, hh->condition_en);
        fp_add_str(&h, hh->condition_zh);
        fp_add_u32(&h, hh->temp_valid ? 1u : 0u);
        if (hh->temp_valid) {
            fp_add_u32(&h, (uint32_t)(int)(hh->temp_c * 10.0f));
        }
        fp_add_u32(&h, (uint32_t)hh->precip_prob);
    }
    return h;
}

static void set_icon_if_changed(lv_obj_t *img, const lv_image_dsc_t *src, uint32_t recolor,
                                const lv_image_dsc_t **last_src, uint32_t *last_recolor)
{
    if (img == NULL || src == NULL) {
        return;
    }
    if (last_src && last_recolor && *last_src == src && *last_recolor == recolor) {
        return;
    }
    lv_image_set_src(img, src);
    lv_obj_set_style_image_recolor(img, lv_color_hex(recolor), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    if (last_src) {
        *last_src = src;
    }
    if (last_recolor) {
        *last_recolor = recolor;
    }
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

static void set_updated_at_now(const weather_data_t *w)
{
    if (s_updated == NULL) {
        return;
    }
    char buf[40];
    time_t now = 0;
    struct tm ti = {0};
    time(&now);
    localtime_r(&now, &ti);
    if (ti.tm_year >= (2020 - 1900)) {
        snprintf(buf, sizeof(buf), "Updated at %02d:%02d", ti.tm_hour, ti.tm_min);
    } else if (w != NULL && w->update_hhmm[0]) {
        snprintf(buf, sizeof(buf), "Updated at %s", w->update_hhmm);
    } else {
        snprintf(buf, sizeof(buf), "Updated at --:--");
    }
    label_set_text_if_changed(s_updated, buf);
}

static void set_status_lbl(const char *text)
{
    if (s_status && text) {
        label_set_text_if_changed(s_status, text);
    }
}

static lv_obj_t *make_icon_text_row(lv_obj_t *parent, const lv_image_dsc_t *img,
                                    uint32_t recolor, lv_obj_t **out_label,
                                    const char *initial)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_SIZE_CONTENT);
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 6, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ic = lv_image_create(row);
    lv_image_set_src(ic, img);
    lv_obj_set_size(ic, 24, 24);
    lv_obj_set_style_image_recolor(ic, lv_color_hex(recolor), 0);
    lv_obj_set_style_image_recolor_opa(ic, LV_OPA_COVER, 0);

    lv_obj_t *lbl = lv_label_create(row);
    lv_label_set_text(lbl, initial);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(recolor), 0);
    *out_label = lbl;
    return row;
}


static bool hour_is_night(int hour)
{
    /* HK civil night heuristic when sunrise/sunset unused on HA path. */
    return hour < 6 || hour >= 18;
}

static bool local_is_night_now(void)
{
    time_t now = 0;
    struct tm ti = {0};
    time(&now);
    localtime_r(&now, &ti);
    if (ti.tm_year < (2020 - 1900)) {
        return false;
    }
    return hour_is_night(ti.tm_hour);
}

static bool hhmm_is_night(const char *hhmm)
{
    if (hhmm == NULL || hhmm[0] == '\0') {
        return local_is_night_now();
    }
    int h = 0, m = 0;
    if (sscanf(hhmm, "%d:%d", &h, &m) < 1) {
        return local_is_night_now();
    }
    (void)m;
    return hour_is_night(h);
}


static void apply_hourly(const weather_data_t *w)
{
    for (int i = 0; i < HOURLY_SLOTS; i++) {
        if (s_hourly_time[i] == NULL) {
            continue;
        }
        if (w == NULL || i >= w->hourly_count) {
            label_set_text_if_changed(s_hourly_time[i], "--:--");
            label_set_text_if_changed(s_hourly_temp[i], "--");
            if (s_hourly_icon[i]) {
                set_icon_if_changed(s_hourly_icon[i], &wx_icon_generic, 0x6b7280,
                                    &s_last_hourly_img[i], &s_last_hourly_recolor[i]);
            }
            continue;
        }
        const weather_hourly_t *h = &w->hourly[i];
        label_set_text_if_changed(s_hourly_time[i],
                                  h->time_hhmm[0] ? h->time_hhmm : "--:--");
        if (h->temp_valid) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%.0f°", (double)h->temp_c);
            label_set_text_if_changed(s_hourly_temp[i], buf);
        } else {
            label_set_text_if_changed(s_hourly_temp[i], "--");
        }
        if (s_hourly_icon[i]) {
            wx_icon_style_t st = wx_icon_style_for_ha(h->condition_en, hhmm_is_night(h->time_hhmm));
            set_icon_if_changed(s_hourly_icon[i], st.img, st.recolor,
                                &s_last_hourly_img[i], &s_last_hourly_recolor[i]);
        }
    }
}

static void apply_weather(const weather_data_t *w)
{
    if (w == NULL) {
        return;
    }
    s_have_data = true;
    s_fetching = false;

    uint32_t fp = weather_fingerprint(w);
    if (s_have_last_fp && fp == s_last_fp) {
        /* Same retained payload — skip restyle, but still refresh "Updated at"
         * and clear Refreshing/Loading now that a frame has arrived. */
        set_updated_at_now(w);
        set_status_lbl("HA weather (MQTT)");
        return;
    }
    s_last_fp = fp;
    s_have_last_fp = true;

    if (s_place) {
        const char *place = w->place[0] ? w->place : "Home";
        label_set_text_if_changed(s_place, place);
    }

    if (s_temp) {
        if (w->temp_valid) {
            char buf[24];
            /* Compact one-line: 21.2°C */
            snprintf(buf, sizeof(buf), "%.1f°C", (double)w->temp_c);
            label_set_text_if_changed(s_temp, buf);
        } else {
            label_set_text_if_changed(s_temp, "--");
        }
    }

    if (s_icon) {
        wx_icon_style_t st = wx_icon_style_for_ha(w->condition_en, local_is_night_now());
        set_icon_if_changed(s_icon, st.img, st.recolor, &s_last_main_img, &s_last_main_recolor);
    }

    if (s_condition) {
        const char *cond = w->condition[0] ? w->condition : "天氣";
        label_set_text_if_changed(s_condition, cond);
    }

    if (s_humidity) {
        if (w->humidity >= 0) {
            char buf[24];
            snprintf(buf, sizeof(buf), "%d%%", w->humidity);
            label_set_text_if_changed(s_humidity, buf);
        } else {
            label_set_text_if_changed(s_humidity, "--");
        }
    }

    if (s_wind) {
        if (w->wind_kmh >= 0.0f) {
            char buf[32];
            snprintf(buf, sizeof(buf), "%.1f km/h", (double)w->wind_kmh);
            label_set_text_if_changed(s_wind, buf);
        } else {
            label_set_text_if_changed(s_wind, "-- km/h");
        }
    }

    apply_hourly(w);
    set_updated_at_now(w);
    set_status_lbl("HA weather (MQTT)");

    snprintf(s_wx_state, sizeof(s_wx_state), "%s", w->condition_en);
    chars_apply_rules();
}

static void on_mqtt_weather(const weather_data_t *data, void *user)
{
    (void)user;
    if (data == NULL) {
        return;
    }
    /* ha_mqtt invokes cb synchronously before releasing its scratch wx — no copy. */
    if (esp_lv_adapter_lock(500) == ESP_OK) {
        apply_weather(data);
        esp_lv_adapter_unlock();
    }
}

static void start_mqtt_and_refresh(const char *pending_status)
{
    if (!wifi_manager_is_connected()) {
        set_status_lbl("WiFi not connected");
        return;
    }
    if (!s_mqtt_hooked) {
        ha_mqtt_set_weather_cb(on_mqtt_weather, NULL);
        s_mqtt_hooked = true;
    }
    esp_err_t err = ha_mqtt_start();
    if (err == ESP_ERR_INVALID_ARG) {
        set_status_lbl("Set MQTT broker IP in Settings");
        return;
    }
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        set_status_lbl("MQTT start failed");
        ESP_LOGW(TAG, "ha_mqtt_start: %s", esp_err_to_name(err));
        return;
    }
    if (pending_status) {
        set_status_lbl(pending_status);
    }
    s_fetching = true;
    err = ha_mqtt_request_refresh();
    if (err != ESP_OK) {
        /* Retained message may still arrive on subscribe; not fatal. */
        ESP_LOGI(TAG, "refresh publish pending (%s); waiting retained",
                 esp_err_to_name(err));
        if (!s_have_data) {
            set_status_lbl("Waiting MQTT weather...");
        }
        s_fetching = false;
    }
}

static void place_tap_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    start_mqtt_and_refresh("Refreshing weather...");
}

void ui_weather_apply_settings(void)
{
    /* Weather poll interval/period removed — HA MQTT retain/automation owns cadence.
     * Settings save only retargets broker IP/port. */
    chars_set_clickable(char_debug_on());
    if (!char_debug_on()) {
        chars_apply_rules();
    }
    if (wifi_manager_is_connected()) {
        esp_err_t e = ha_mqtt_apply_settings();
        ESP_LOGI(TAG, "mqtt apply_settings: %s", esp_err_to_name(e));
        start_mqtt_and_refresh(NULL);
    }
}

void ui_weather_request_refresh(void)
{
    start_mqtt_and_refresh(s_have_data ? NULL : "Loading weather...");
}

void ui_weather_set_status_unlocked(const char *text)
{
    set_status_lbl(text);
}

void ui_weather_set_status(const char *text)
{
    if (text == NULL) {
        return;
    }
    if (esp_lv_adapter_lock(100) == ESP_OK) {
        set_status_lbl(text);
        esp_lv_adapter_unlock();
    }
}



static bool char_debug_on(void)
{
    return app_settings_get()->char_debug;
}

static const lv_image_dsc_t *fubuki_for_weather(const char *state)
{
    if (state == NULL || state[0] == '\0') {
        return &fubuki_wx_unk;
    }
    if (strcmp(state, "sunny") == 0) {
        return &fubuki_wx_day;
    }
    if (strcmp(state, "clear-night") == 0) {
        return &fubuki_wx_night;
    }
    if (strcmp(state, "rainy") == 0 || strcmp(state, "pouring") == 0 ||
        strcmp(state, "lightning") == 0 || strcmp(state, "lightning-rainy") == 0 ||
        strcmp(state, "hail") == 0 || strcmp(state, "snowy-rainy") == 0) {
        return &fubuki_wx_rain;
    }
    if (strcmp(state, "cloudy") == 0 || strcmp(state, "partlycloudy") == 0 ||
        strcmp(state, "fog") == 0) {
        return &fubuki_wx_cloud;
    }
    return &fubuki_wx_unk;
}

static const lv_image_dsc_t *gura_for_device(void)
{
    if (ui_ha_dehum_is_on()) {
        return &gura_dehum;
    }
    if (ui_ha_any_light_is_on()) {
        return &gura_relax;
    }
    return &gura_rest;
}

static void char_kick_gif(lv_obj_t *img)
{
    if (img == NULL || !lv_gif_is_loaded(img)) {
        return;
    }
    if (!s_chars_anim) {
        lv_gif_pause(img);
        return;
    }
    if (lv_obj_is_visible(img)) {
        lv_gif_resume(img);
    }
}

static void char_set_src(lv_obj_t *img, const lv_image_dsc_t *src, const lv_image_dsc_t **slot)
{
    if (img == NULL || src == NULL) {
        return;
    }
    if (slot != NULL && *slot == src && lv_gif_is_loaded(img)) {
        /* Same descriptor can still be a cleared canvas: lv_gif auto-pause
         * on invisible skips gif_next_frame_task_cb and never resumes. */
        char_kick_gif(img);
        return;
    }

    bool vis = lv_obj_is_visible(img);
    ESP_LOGI(TAG, "gif set_src img=%p src=%p visible=%d anim=%d",
             (void *)img, (const void *)src, (int)vis, (int)s_chars_anim);

    /* Decode frame 1 even before layout. Auto-pause-invisible would pause
     * with a cleared buffer and leave a blank widget until the pose changes. */
    lv_gif_set_auto_pause_invisible(img, false);
    lv_gif_set_src(img, src);
    lv_gif_set_loop_count(img, 0);
    lv_gif_set_auto_pause_invisible(img, true);
    if (!s_chars_anim) {
        lv_gif_pause(img);
    }
    if (slot != NULL) {
        *slot = src;
    }
    if (s_char_spacer != NULL) {
        chars_fit_to_spacer(s_char_spacer);
    } else {
        char_kick_gif(img);
    }
}

static void chars_apply_rules(void)
{
    if (char_debug_on()) {
        return;
    }
    char_set_src(s_fubuki_img, fubuki_for_weather(s_wx_state), &s_fubuki_src);
    char_set_src(s_gura_img, gura_for_device(), &s_gura_src);
}

static void chars_set_clickable(bool on)
{
    lv_obj_t *imgs[2] = { s_fubuki_img, s_gura_img };
    for (int i = 0; i < 2; i++) {
        if (imgs[i] == NULL) {
            continue;
        }
        if (on) {
            lv_obj_add_flag(imgs[i], LV_OBJ_FLAG_CLICKABLE);
        } else {
            lv_obj_clear_flag(imgs[i], LV_OBJ_FLAG_CLICKABLE);
        }
    }
}

/** Scale one portrait into avail box (256 = 100% of native). */
static void char_apply_scale(lv_obj_t *img, int32_t src_w, int32_t src_h, uint32_t scale)
{
    if (img == NULL) {
        return;
    }
    if (scale < 64) {
        scale = 64;
    }
    if (scale > 256) {
        scale = 256;
    }
    int32_t w = (int32_t)((src_w * scale) / 256);
    int32_t h = (int32_t)((src_h * scale) / 256);
    if (w < 1) {
        w = 1;
    }
    if (h < 1) {
        h = 1;
    }
    lv_image_set_pivot(img, src_w / 2, src_h / 2);
    lv_image_set_scale(img, scale);
    lv_obj_set_size(img, w, h);
}

/** Fill spacer with Fubuki + Gura side-by-side, shared max scale. */
static void chars_fit_to_spacer(lv_obj_t *spacer)
{
    if (spacer == NULL || s_fubuki_img == NULL || s_gura_img == NULL) {
        return;
    }
    lv_obj_update_layout(spacer);
    int32_t avail_h = lv_obj_get_content_height(spacer);
    int32_t avail_w = lv_obj_get_content_width(spacer);
    const int32_t fb_w = CHAR_FRAME_W, fb_h = CHAR_FRAME_H;
    const int32_t ch_w = CHAR_FRAME_W, ch_h = CHAR_FRAME_H;
    const int32_t margin = 4;
    const int32_t gap = 8;
    if (avail_h > margin) {
        avail_h -= margin;
    }
    if (avail_w > margin) {
        avail_w -= margin;
    }
    if (avail_h < 24) {
        avail_h = 24;
    }
    if (avail_w < 32) {
        avail_w = 32;
    }

    uint32_t scale_h = (uint32_t)((avail_h * 256) / fb_h); /* same native H */
    int32_t pair_native_w = fb_w + ch_w + gap;
    uint32_t scale_w = (uint32_t)((avail_w * 256) / pair_native_w);
    uint32_t scale = scale_h < scale_w ? scale_h : scale_w;
    if (scale > 256) {
        scale = 256;
    }
    char_apply_scale(s_fubuki_img, fb_w, fb_h, scale);
    char_apply_scale(s_gura_img, ch_w, ch_h, scale);
    char_kick_gif(s_fubuki_img);
    char_kick_gif(s_gura_img);
}

static void chars_spacer_size_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_SIZE_CHANGED) {
        return;
    }
    chars_fit_to_spacer(lv_event_get_target(e));
}

static int src_index(const lv_image_dsc_t *src, const lv_image_dsc_t *const *arr, int n)
{
    for (int i = 0; i < n; i++) {
        if (arr[i] == src) {
            return i;
        }
    }
    return 0;
}

static void char_tap_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED || !char_debug_on()) {
        return;
    }
    lv_obj_t *tgt = lv_event_get_target(e);
    if (tgt == s_fubuki_img) {
        int i = (src_index(s_fubuki_src, s_fubuki_frames, FUBUKI_FRAME_COUNT) + 1) % FUBUKI_FRAME_COUNT;
        char_set_src(s_fubuki_img, s_fubuki_frames[i], &s_fubuki_src);
    } else if (tgt == s_gura_img) {
        int i = (src_index(s_gura_src, s_gura_frames, GURA_FRAME_COUNT) + 1) % GURA_FRAME_COUNT;
        char_set_src(s_gura_img, s_gura_frames[i], &s_gura_src);
    }
}

void ui_weather_chars_on_device(void)
{
    chars_apply_rules();
}

void ui_weather_chars_set_anim(bool run)
{
    s_chars_anim = run;
    lv_obj_t *imgs[2] = { s_fubuki_img, s_gura_img };
    for (int i = 0; i < 2; i++) {
        if (imgs[i] == NULL) {
            continue;
        }
        if (run) {
            lv_gif_resume(imgs[i]);
        } else {
            lv_gif_pause(imgs[i]);
        }
    }
}

static lv_obj_t *make_wx_seg(lv_obj_t *parent, bool grow)
{
    lv_obj_t *seg = lv_obj_create(parent);
    lv_obj_set_height(seg, LV_SIZE_CONTENT);
    lv_obj_set_width(seg, LV_SIZE_CONTENT);
    if (grow) {
        lv_obj_set_flex_grow(seg, 1);
        lv_obj_set_style_min_width(seg, 0, 0);
    }
    lv_obj_set_style_bg_opa(seg, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(seg, 0, 0);
    lv_obj_set_style_pad_all(seg, 0, 0);
    lv_obj_set_flex_flow(seg, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(seg, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(seg, 2, 0);
    lv_obj_clear_flag(seg, LV_OBJ_FLAG_SCROLLABLE);
    return seg;
}

void ui_weather_create(lv_obj_t *parent)
{
    s_root = parent;
    s_fetching = false;
    s_have_data = false;
    s_mqtt_hooked = false;
    s_have_last_fp = false;
    s_last_fp = 0;
    s_last_main_img = NULL;
    s_last_main_recolor = 0;
    memset(s_last_hourly_img, 0, sizeof(s_last_hourly_img));
    memset(s_last_hourly_recolor, 0, sizeof(s_last_hourly_recolor));
    memset(s_hourly_time, 0, sizeof(s_hourly_time));
    memset(s_hourly_icon, 0, sizeof(s_hourly_icon));
    memset(s_hourly_temp, 0, sizeof(s_hourly_temp));
    s_hw_row = NULL;
    s_hourly_box = NULL;

    /* Single horizontal row: 家 | current | 2h forecast | other. */
    lv_obj_set_style_bg_color(parent, lv_color_hex(0x0e0e18), 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(parent, 0, 0);
    lv_obj_set_style_pad_hor(parent, 10, 0);
    lv_obj_set_style_pad_ver(parent, 6, 0);
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(parent, 6, 0);
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *seg_place = make_wx_seg(parent, false);
    s_place = lv_label_create(seg_place);
    lv_label_set_text(s_place, "家");
    lv_obj_set_style_text_font(s_place, font_tc_16(), 0);
    lv_obj_set_style_text_color(s_place, lv_color_hex(0x93c5fd), 0);
    lv_obj_set_style_pad_hor(s_place, 6, 0);
    lv_obj_set_style_pad_ver(s_place, 8, 0);
    lv_obj_add_flag(s_place, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_place, place_tap_cb, LV_EVENT_CLICKED, NULL);

    /* Current + 2h forecast sit together; leftover width goes to "other". */
    lv_obj_t *now_pred = lv_obj_create(parent);
    lv_obj_set_width(now_pred, LV_SIZE_CONTENT);
    lv_obj_set_height(now_pred, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(now_pred, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(now_pred, 0, 0);
    lv_obj_set_style_pad_all(now_pred, 0, 0);
    lv_obj_set_flex_flow(now_pred, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(now_pred, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(now_pred, 12, 0);
    lv_obj_clear_flag(now_pred, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *seg_now = make_wx_seg(now_pred, false);
    s_temp = lv_label_create(seg_now);
    label_set_text_if_changed(s_temp, "--°C");
    lv_obj_set_style_text_font(s_temp, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_temp, lv_color_hex(0xf0f4ff), 0);

    lv_obj_t *cond_row = lv_obj_create(seg_now);
    lv_obj_set_width(cond_row, LV_SIZE_CONTENT);
    lv_obj_set_height(cond_row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(cond_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(cond_row, 0, 0);
    lv_obj_set_style_pad_all(cond_row, 0, 0);
    lv_obj_set_flex_flow(cond_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cond_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cond_row, 4, 0);
    lv_obj_clear_flag(cond_row, LV_OBJ_FLAG_SCROLLABLE);

    s_icon = lv_image_create(cond_row);
    lv_image_set_src(s_icon, &wx_icon_generic);
    lv_obj_set_style_image_recolor(s_icon, lv_color_hex(0xe5e7eb), 0);
    lv_obj_set_style_image_recolor_opa(s_icon, LV_OPA_COVER, 0);
    lv_obj_set_size(s_icon, 32, 32);

    s_condition = lv_label_create(cond_row);
    lv_label_set_text(s_condition, "撳地點更新");
    lv_obj_set_style_text_font(s_condition, font_tc_16(), 0);
    lv_obj_set_style_text_color(s_condition, lv_color_hex(0xe5e7eb), 0);
    lv_label_set_long_mode(s_condition, LV_LABEL_LONG_CLIP);

    s_hourly_box = lv_obj_create(now_pred);
    lv_obj_t *hourly = s_hourly_box;
    lv_obj_set_width(hourly, LV_SIZE_CONTENT);
    lv_obj_set_height(hourly, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(hourly, lv_color_hex(0x0e0e18), 0);
    lv_obj_set_style_bg_opa(hourly, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(hourly, 8, 0);
    lv_obj_set_style_border_width(hourly, 0, 0);
    lv_obj_set_style_pad_hor(hourly, 2, 0);
    lv_obj_set_style_pad_ver(hourly, 2, 0);
    lv_obj_set_flex_flow(hourly, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hourly, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hourly, 4, 0);
    lv_obj_clear_flag(hourly, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < HOURLY_SLOTS; i++) {
        lv_obj_t *col = lv_obj_create(hourly);
        lv_obj_set_width(col, LV_SIZE_CONTENT);
        lv_obj_set_height(col, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(col, 0, 0);
        lv_obj_set_style_pad_all(col, 0, 0);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 2, 0);
        lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);

        s_hourly_time[i] = lv_label_create(col);
        lv_label_set_text(s_hourly_time[i], "--:--");
        lv_obj_set_style_text_font(s_hourly_time[i], &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_hourly_time[i], lv_color_hex(0x9ca3af), 0);

        s_hourly_icon[i] = lv_image_create(col);
        lv_image_set_src(s_hourly_icon[i], &wx_icon_generic);
        lv_obj_set_size(s_hourly_icon[i], 32, 32);
        lv_obj_set_style_image_recolor(s_hourly_icon[i], lv_color_hex(0x6b7280), 0);
        lv_obj_set_style_image_recolor_opa(s_hourly_icon[i], LV_OPA_COVER, 0);

        s_hourly_temp[i] = lv_label_create(col);
        lv_label_set_text(s_hourly_temp[i], "--");
        lv_obj_set_style_text_font(s_hourly_temp[i], &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_hourly_temp[i], lv_color_hex(0xe5e7eb), 0);
    }

    lv_obj_t *seg_other = make_wx_seg(parent, true);
    lv_obj_set_flex_align(seg_other, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    /* Floor so "Updated at 00:00" is not squeezed mid-glyph. */
    lv_obj_set_style_min_width(seg_other, 140, 0);

    s_hw_row = lv_obj_create(seg_other);
    lv_obj_t *hw_row = s_hw_row;
    lv_obj_set_width(hw_row, LV_SIZE_CONTENT);
    lv_obj_set_height(hw_row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(hw_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hw_row, 0, 0);
    lv_obj_set_style_pad_all(hw_row, 0, 0);
    lv_obj_set_flex_flow(hw_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hw_row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hw_row, 8, 0);
    lv_obj_clear_flag(hw_row, LV_OBJ_FLAG_SCROLLABLE);

    make_icon_text_row(hw_row, &icon_rain_drop, 0x38bdf8, &s_humidity, "--");
    make_icon_text_row(hw_row, &wx_icon_windy, 0x67e8f9, &s_wind, "-- km/h");

    s_status = lv_label_create(seg_other);
    lv_label_set_text(s_status, "Starting...");
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_obj_set_style_min_width(s_status, 0, 0);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(0x6b7280), 0);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_WRAP);

    s_updated = lv_label_create(seg_other);
    lv_label_set_text(s_updated, "Updated at --:--");
    lv_obj_set_width(s_updated, LV_PCT(100));
    lv_obj_set_style_min_width(s_updated, 0, 0);
    lv_obj_set_style_text_font(s_updated, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_updated, lv_color_hex(0x9aa4b8), 0);
    lv_obj_set_style_text_align(s_updated, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s_updated, LV_LABEL_LONG_WRAP);

    ESP_LOGI(TAG, "HA MQTT weather panel ready (hourly=%d, single row)", HOURLY_SLOTS);
}

void ui_weather_create_chars(lv_obj_t *parent)
{
    s_fubuki_img = NULL;
    s_gura_img = NULL;
    s_char_row = NULL;
    s_char_spacer = parent;
    s_fubuki_src = NULL;
    s_gura_src = NULL;
    s_chars_anim = true;
    s_wx_state[0] = '\0';
    if (parent == NULL) {
        return;
    }

    lv_obj_set_style_bg_color(parent, lv_color_hex(0x0e0e18), 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(parent, 0, 0);
    lv_obj_set_style_pad_all(parent, 8, 0);
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_OVERFLOW_VISIBLE);

    s_char_row = lv_obj_create(parent);
    lv_obj_set_width(s_char_row, LV_SIZE_CONTENT);
    lv_obj_set_height(s_char_row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_char_row, lv_color_hex(0x0e0e18), 0);
    lv_obj_set_style_bg_opa(s_char_row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_char_row, 0, 0);
    lv_obj_set_style_pad_all(s_char_row, 0, 0);
    lv_obj_set_flex_flow(s_char_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_char_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_char_row, 8, 0);
    lv_obj_clear_flag(s_char_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_char_row, LV_OBJ_FLAG_CLICKABLE);

    s_fubuki_img = lv_gif_create(s_char_row);
    lv_gif_set_color_format(s_fubuki_img, LV_COLOR_FORMAT_RGB565);
    lv_gif_set_auto_pause_invisible(s_fubuki_img, true);
    lv_obj_set_size(s_fubuki_img, CHAR_FRAME_W, CHAR_FRAME_H);
    lv_obj_add_event_cb(s_fubuki_img, char_tap_cb, LV_EVENT_CLICKED, NULL);

    s_gura_img = lv_gif_create(s_char_row);
    lv_gif_set_color_format(s_gura_img, LV_COLOR_FORMAT_RGB565);
    lv_gif_set_auto_pause_invisible(s_gura_img, true);
    lv_obj_set_size(s_gura_img, CHAR_FRAME_W, CHAR_FRAME_H);
    lv_obj_add_event_cb(s_gura_img, char_tap_cb, LV_EVENT_CLICKED, NULL);

    char_set_src(s_fubuki_img, &fubuki_wx_unk, &s_fubuki_src);
    char_set_src(s_gura_img, &gura_rest, &s_gura_src);
    chars_apply_rules();
    chars_set_clickable(char_debug_on());

    lv_obj_add_event_cb(parent, chars_spacer_size_cb, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_update_layout(parent);
    chars_fit_to_spacer(parent);

    ESP_LOGI(TAG, "weather chars: fubuki/gura GIF %dx%d vis=%d/%d",
             CHAR_FRAME_W, CHAR_FRAME_H,
             (int)lv_obj_is_visible(s_fubuki_img),
             (int)lv_obj_is_visible(s_gura_img));
}


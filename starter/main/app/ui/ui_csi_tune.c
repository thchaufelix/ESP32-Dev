#include "ui_csi_tune.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "app_settings.h"
#include "csi_wake.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ui_weather.h"

static const char *TAG = "ui_csi_tune";

#define CHART_POINTS       60
#define CHART_Y_BASE_MAX   260
#define CHART_Y_HIGH_MAX   360
#define POLL_PERIOD_MS     50
#define TRIG_HOLD_MS       1500LL

typedef enum {
    TUNE_PRESET = 0,
    TUNE_RATIO,
    TUNE_DELTA,
    TUNE_HITS,
    TUNE_BIAS,
    TUNE_ARM,
    TUNE_PING,
    TUNE_ROW_COUNT,
} tune_row_id_t;

typedef struct {
    tune_row_id_t id;
    lv_obj_t *val_lbl;
} tune_row_ctx_t;

static lv_obj_t *s_parent;
static lv_obj_t *s_page;
static lv_obj_t *s_badge;
static lv_obj_t *s_badge_lbl;
static lv_obj_t *s_chart;
static lv_chart_series_t *s_ser_score;
static lv_chart_series_t *s_ser_thr;
static lv_obj_t *s_metrics_lbl;
static lv_obj_t *s_hits_lbl;
static lv_obj_t *s_save_status;
static lv_timer_t *s_poll_timer;

static ui_csi_tune_back_cb_t s_back_cb;
static ui_csi_tune_saved_cb_t s_saved_cb;
static void *s_user;
static bool s_visible;
static bool s_built;

static app_csi_cfg_t s_draft;
static tune_row_ctx_t s_rows[TUNE_ROW_COUNT];
static int32_t s_y_max = CHART_Y_BASE_MAX;
static int32_t s_last_thr_mv = -1;
static int64_t s_trig_until_ms;
static uint8_t s_poll_ticks;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000LL;
}

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static void format_row_value(tune_row_id_t id, char *buf, size_t n)
{
    switch (id) {
    case TUNE_PRESET:
        snprintf(buf, n, "%s", csi_wake_level_label(s_draft.level));
        break;
    case TUNE_RATIO:
        snprintf(buf, n, "%u.%ux",
                 (unsigned)(s_draft.min_ratio_x10 / 10U),
                 (unsigned)(s_draft.min_ratio_x10 % 10U));
        break;
    case TUNE_DELTA:
        snprintf(buf, n, "0.%03u", (unsigned)s_draft.min_delta_x1000);
        break;
    case TUNE_HITS:
        snprintf(buf, n, "%u / 6", (unsigned)s_draft.req_hits);
        break;
    case TUNE_BIAS:
        snprintf(buf, n, "%u%%", (unsigned)s_draft.wave_bias_pct);
        break;
    case TUNE_ARM:
        snprintf(buf, n, "%u s", (unsigned)s_draft.arm_delay_sec);
        break;
    case TUNE_PING:
        if (s_draft.ping_period_ms <= 60U) {
            snprintf(buf, n, "20 Hz");
        } else if (s_draft.ping_period_ms <= 120U) {
            snprintf(buf, n, "10 Hz");
        } else {
            snprintf(buf, n, "5 Hz");
        }
        break;
    default:
        buf[0] = '\0';
        break;
    }
}

static void refresh_row(tune_row_id_t id)
{
    if (id >= TUNE_ROW_COUNT || s_rows[id].val_lbl == NULL) {
        return;
    }
    char buf[24];
    format_row_value(id, buf, sizeof(buf));
    lv_label_set_text(s_rows[id].val_lbl, buf);
}

static void refresh_all_rows(void)
{
    for (int i = 0; i < TUNE_ROW_COUNT; i++) {
        refresh_row((tune_row_id_t)i);
    }
}

static void update_chart_thr_line(float eff_thr_float)
{
    if (s_chart == NULL || s_ser_thr == NULL) {
        return;
    }
    int32_t thr_mv = (int32_t)(eff_thr_float * 1000.0f + 0.5f);
    int32_t target_max = (thr_mv > 220) ? CHART_Y_HIGH_MAX : CHART_Y_BASE_MAX;
    if (target_max != s_y_max) {
        s_y_max = target_max;
        lv_chart_set_axis_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, 0, s_y_max);
    }
    thr_mv = clamp_i32(thr_mv, 0, s_y_max);
    if (thr_mv != s_last_thr_mv) {
        s_last_thr_mv = thr_mv;
        lv_chart_set_all_values(s_chart, s_ser_thr, thr_mv);
    }
}

static void apply_row_delta(tune_row_id_t id, int dir)
{
    switch (id) {
    case TUNE_PRESET: {
        int32_t next = clamp_i32((int32_t)s_draft.level + dir, CSI_WAKE_OFF, CSI_WAKE_MAX);
        s_draft.level = (uint8_t)next;
        if (s_draft.level > 0) {
            csi_wake_apply_preset(s_draft.level, &s_draft);
            refresh_row(TUNE_RATIO);
            refresh_row(TUNE_DELTA);
            refresh_row(TUNE_HITS);
        }
        refresh_row(TUNE_PRESET);
        break;
    }
    case TUNE_RATIO:
        s_draft.min_ratio_x10 = (uint16_t)clamp_i32(
            (int32_t)s_draft.min_ratio_x10 + dir * 5, 15, 200);
        refresh_row(TUNE_RATIO);
        break;
    case TUNE_DELTA:
        s_draft.min_delta_x1000 = (uint16_t)clamp_i32(
            (int32_t)s_draft.min_delta_x1000 + dir * 5, 10, 300);
        refresh_row(TUNE_DELTA);
        break;
    case TUNE_HITS:
        s_draft.req_hits = (uint8_t)clamp_i32(
            (int32_t)s_draft.req_hits + dir, 1, 6);
        refresh_row(TUNE_HITS);
        break;
    case TUNE_BIAS:
        s_draft.wave_bias_pct = (uint8_t)clamp_i32(
            (int32_t)s_draft.wave_bias_pct + dir * 10, 0, 100);
        refresh_row(TUNE_BIAS);
        break;
    case TUNE_ARM:
        s_draft.arm_delay_sec = (uint16_t)clamp_i32(
            (int32_t)s_draft.arm_delay_sec + dir * 5, 5, 120);
        refresh_row(TUNE_ARM);
        break;
    case TUNE_PING:
        if (dir > 0) {
            /* Faster rate: 200 -> 100 -> 50 ms */
            if (s_draft.ping_period_ms > 120U) {
                s_draft.ping_period_ms = 100U;
            } else {
                s_draft.ping_period_ms = 50U;
            }
        } else {
            /* Slower rate: 50 -> 100 -> 200 ms */
            if (s_draft.ping_period_ms < 80U) {
                s_draft.ping_period_ms = 100U;
            } else {
                s_draft.ping_period_ms = 200U;
            }
        }
        refresh_row(TUNE_PING);
        break;
    default:
        return;
    }

    csi_wake_monitor_update_cfg(&s_draft);
    csi_wake_snapshot_t snap;
    csi_wake_monitor_poll(&snap);
    update_chart_thr_line(snap.eff_thr);
}

static void row_minus_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    tune_row_ctx_t *ctx = (tune_row_ctx_t *)lv_event_get_user_data(e);
    if (ctx != NULL) {
        apply_row_delta(ctx->id, -1);
    }
}

static void row_plus_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    tune_row_ctx_t *ctx = (tune_row_ctx_t *)lv_event_get_user_data(e);
    if (ctx != NULL) {
        apply_row_delta(ctx->id, 1);
    }
}

static void back_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    if (s_back_cb) {
        s_back_cb(s_user);
    }
}

static void recal_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    s_trig_until_ms = 0;
    s_last_thr_mv = -1;
    csi_wake_monitor_recal();
}

static void reset_peak_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    csi_wake_monitor_reset_peak();
}

static void defaults_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    app_settings_t def;
    app_settings_get_defaults(&def);
    s_draft = def.csi;
    refresh_all_rows();
    csi_wake_monitor_update_cfg(&s_draft);
    s_last_thr_mv = -1;
    csi_wake_snapshot_t snap;
    csi_wake_monitor_poll(&snap);
    update_chart_thr_line(snap.eff_thr);
    if (s_save_status) {
        lv_label_set_text(s_save_status, "Defaults loaded (tap Save)");
    }
}

static void save_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    app_settings_t out = *app_settings_get();
    out.csi = s_draft;

    esp_err_t err = app_settings_save(&out);
    if (err != ESP_OK) {
        if (s_save_status) {
            char buf[48];
            snprintf(buf, sizeof(buf), "Save failed: %s", esp_err_to_name(err));
            lv_label_set_text(s_save_status, buf);
        }
        return;
    }

    if (s_saved_cb) {
        s_saved_cb(s_user);
    }
}

static void update_visuals(const csi_wake_snapshot_t *snap, int64_t now)
{
    if (!s_visible || s_page == NULL) {
        return;
    }

    if (s_badge && s_badge_lbl) {
        if (!snap->wifi_ok) {
            lv_obj_set_style_bg_color(s_badge, lv_color_hex(0x7f1d1d), 0);
            lv_label_set_text(s_badge_lbl, "NO WIFI");
        } else if (!snap->calibrated) {
            lv_obj_set_style_bg_color(s_badge, lv_color_hex(0x78350f), 0);
            char b[32];
            snprintf(b, sizeof(b), "CALIBRATING (%u)", (unsigned)snap->cal_frames);
            lv_label_set_text(s_badge_lbl, b);
        } else if (now < s_trig_until_ms) {
            lv_obj_set_style_bg_color(s_badge, lv_color_hex(0x14532d), 0);
            lv_label_set_text(s_badge_lbl, "TRIGGERED!");
        } else if (s_draft.level == CSI_WAKE_OFF) {
            lv_obj_set_style_bg_color(s_badge, lv_color_hex(0x334155), 0);
            lv_label_set_text(s_badge_lbl, "PREVIEW (IDLE OFF)");
        } else {
            lv_obj_set_style_bg_color(s_badge, lv_color_hex(0x1e3a5f), 0);
            lv_label_set_text(s_badge_lbl, "ARMED - QUIET");
        }
    }

    update_chart_thr_line(snap->eff_thr);
    if (s_chart && s_ser_score) {
        int32_t score_mv = (int32_t)(snap->score * 1000.0f + 0.5f);
        score_mv = clamp_i32(score_mv, 0, s_y_max);
        lv_chart_set_next_value(s_chart, s_ser_score, score_mv);
    }

    if (s_metrics_lbl) {
        char m[128];
        snprintf(m, sizeof(m),
                 "Score: %.3f   Peak: %.3f   Thr: %.3f\n"
                 "Ratio: %.1fx   Base: %.3f   %.0f fps   %d dBm",
                 snap->score, snap->peak_score, snap->eff_thr,
                 snap->ratio, snap->base_mean, snap->fps, (int)snap->rssi);
        lv_label_set_text(s_metrics_lbl, m);
    }

    if (s_hits_lbl) {
        char h[40];
        snprintf(h, sizeof(h), "Hits: %u / %u%s",
                 (unsigned)snap->hits, (unsigned)snap->req_hits,
                 snap->is_hit ? " *" : "");
        lv_label_set_text(s_hits_lbl, h);
        lv_obj_set_style_text_color(
            s_hits_lbl,
            (snap->hits >= snap->req_hits || now < s_trig_until_ms)
                ? lv_color_hex(0x4ade80)
                : (snap->is_hit ? lv_color_hex(0xfbbf24) : lv_color_hex(0xd1d5db)),
            0);
    }
}

static void poll_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_visible) {
        return;
    }

    csi_wake_snapshot_t snap;
    csi_wake_monitor_poll(&snap);
    int64_t now = now_ms();
    if (snap.triggered) {
        s_trig_until_ms = now + TRIG_HOLD_MS;
    }

    s_poll_ticks++;
    if ((s_poll_ticks % 2U) == 0U || snap.triggered) {
        update_visuals(&snap, now);
    }
}

static void add_tune_row(lv_obj_t *parent, tune_row_id_t id, const char *label)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 42);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_pad_hor(row, 4, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *lbl = lv_label_create(row);
    lv_label_set_text(lbl, label);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xd1d5db), 0);

    lv_obj_t *ctrl = lv_obj_create(row);
    lv_obj_set_size(ctrl, 168, 38);
    lv_obj_set_style_bg_opa(ctrl, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ctrl, 0, 0);
    lv_obj_set_style_pad_all(ctrl, 0, 0);
    lv_obj_set_flex_flow(ctrl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctrl, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ctrl, 6, 0);
    lv_obj_clear_flag(ctrl, LV_OBJ_FLAG_SCROLLABLE);

    tune_row_ctx_t *ctx = &s_rows[id];
    ctx->id = id;

    lv_obj_t *minus = lv_button_create(ctrl);
    lv_obj_set_size(minus, 40, 34);
    lv_obj_t *m_lbl = lv_label_create(minus);
    lv_label_set_text(m_lbl, "-");
    lv_obj_center(m_lbl);
    lv_obj_add_event_cb(minus, row_minus_cb, LV_EVENT_CLICKED, ctx);

    ctx->val_lbl = lv_label_create(ctrl);
    lv_obj_set_width(ctx->val_lbl, 74);
    lv_obj_set_style_text_align(ctx->val_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(ctx->val_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(ctx->val_lbl, lv_color_hex(0xf0f4ff), 0);

    lv_obj_t *plus = lv_button_create(ctrl);
    lv_obj_set_size(plus, 40, 34);
    lv_obj_t *p_lbl = lv_label_create(plus);
    lv_label_set_text(p_lbl, "+");
    lv_obj_center(p_lbl);
    lv_obj_add_event_cb(plus, row_plus_cb, LV_EVENT_CLICKED, ctx);
}

static void build_page(void)
{
    if (s_built || s_parent == NULL) {
        return;
    }
    s_built = true;

    s_page = lv_obj_create(s_parent);
    lv_obj_set_size(s_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_page, lv_color_hex(0x0a0a12), 0);
    lv_obj_set_style_bg_opa(s_page, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_page, 0, 0);
    lv_obj_set_style_pad_all(s_page, 0, 0);
    lv_obj_set_style_radius(s_page, 0, 0);
    lv_obj_clear_flag(s_page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);

    /* Header (52 px) */
    lv_obj_t *hdr = lv_obj_create(s_page);
    lv_obj_set_size(hdr, LV_PCT(100), 52);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(hdr, lv_color_hex(0x12121c), 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_radius(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 6, 0);
    lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *back = lv_button_create(hdr);
    lv_obj_set_size(back, 88, 40);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 4, 0);
    lv_obj_t *back_lbl = lv_label_create(back);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT " Back");
    lv_obj_center(back_lbl);
    lv_obj_add_event_cb(back, back_btn_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *title = lv_label_create(hdr);
    lv_label_set_text(title, "CSI Wave Tune");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xf0f4ff), 0);
    lv_obj_align(title, LV_ALIGN_CENTER, -20, 0);

    lv_obj_t *recal = lv_button_create(hdr);
    lv_obj_set_size(recal, 84, 40);
    lv_obj_align(recal, LV_ALIGN_RIGHT_MID, -98, 0);
    lv_obj_set_style_bg_color(recal, lv_color_hex(0x334155), 0);
    lv_obj_t *recal_lbl = lv_label_create(recal);
    lv_label_set_text(recal_lbl, "Recal");
    lv_obj_center(recal_lbl);
    lv_obj_add_event_cb(recal, recal_btn_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *save = lv_button_create(hdr);
    lv_obj_set_size(save, 88, 40);
    lv_obj_align(save, LV_ALIGN_RIGHT_MID, -4, 0);
    lv_obj_t *save_lbl = lv_label_create(save);
    lv_label_set_text(save_lbl, "Save");
    lv_obj_center(save_lbl);
    lv_obj_add_event_cb(save, save_btn_cb, LV_EVENT_CLICKED, NULL);

    /* Body split: Left 46% live waveform | Right 54% tunable parameters */
    lv_obj_t *body = lv_obj_create(s_page);
    lv_obj_set_size(body, LV_PCT(100), LV_VER_RES - 52);
    lv_obj_align(body, LV_ALIGN_TOP_MID, 0, 52);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(body, 0, 0);
    lv_obj_set_style_pad_all(body, 8, 0);
    lv_obj_set_style_pad_column(body, 10, 0);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);

    /* Left column */
    lv_obj_t *left = lv_obj_create(body);
    lv_obj_set_width(left, LV_PCT(46));
    lv_obj_set_height(left, LV_PCT(100));
    lv_obj_set_style_bg_color(left, lv_color_hex(0x111827), 0);
    lv_obj_set_style_bg_opa(left, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(left, 1, 0);
    lv_obj_set_style_border_color(left, lv_color_hex(0x273244), 0);
    lv_obj_set_style_radius(left, 8, 0);
    lv_obj_set_style_pad_all(left, 10, 0);
    lv_obj_set_style_pad_row(left, 8, 0);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_clear_flag(left, LV_OBJ_FLAG_SCROLLABLE);

    s_badge = lv_obj_create(left);
    lv_obj_set_width(s_badge, LV_PCT(100));
    lv_obj_set_height(s_badge, 32);
    lv_obj_set_style_bg_color(s_badge, lv_color_hex(0x78350f), 0);
    lv_obj_set_style_bg_opa(s_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_badge, 0, 0);
    lv_obj_set_style_radius(s_badge, 6, 0);
    lv_obj_set_style_pad_all(s_badge, 0, 0);
    lv_obj_clear_flag(s_badge, LV_OBJ_FLAG_SCROLLABLE);

    s_badge_lbl = lv_label_create(s_badge);
    lv_label_set_text(s_badge_lbl, "CALIBRATING...");
    lv_obj_set_style_text_font(s_badge_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_badge_lbl, lv_color_hex(0xf8fafc), 0);
    lv_obj_center(s_badge_lbl);

    s_chart = lv_chart_create(left);
    lv_obj_set_width(s_chart, LV_PCT(100));
    lv_obj_set_height(s_chart, 200);
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_chart, CHART_POINTS);
    lv_chart_set_update_mode(s_chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_div_line_count(s_chart, 4, 5);
    lv_chart_set_axis_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, 0, CHART_Y_BASE_MAX);
    lv_obj_set_style_bg_color(s_chart, lv_color_hex(0x090d16), 0);
    lv_obj_set_style_border_color(s_chart, lv_color_hex(0x273244), 0);
    lv_obj_set_style_line_color(s_chart, lv_color_hex(0x1e293b), LV_PART_MAIN);
    lv_obj_set_style_size(s_chart, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(s_chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_pad_all(s_chart, 4, 0);

    s_ser_thr = lv_chart_add_series(s_chart, lv_color_hex(0xf87171), LV_CHART_AXIS_PRIMARY_Y);
    s_ser_score = lv_chart_add_series(s_chart, lv_color_hex(0x38bdf8), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(s_chart, s_ser_thr, 60);
    lv_chart_set_all_values(s_chart, s_ser_score, 0);

    lv_obj_t *legend = lv_label_create(left);
    lv_label_set_text(legend, "Cyan: Live Score   Red: Wake Threshold");
    lv_obj_set_style_text_font(legend, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(legend, lv_color_hex(0x94a3b8), 0);

    s_metrics_lbl = lv_label_create(left);
    lv_label_set_text(s_metrics_lbl, "Score: --   Peak: --   Thr: --\nRatio: --   Base: --");
    lv_obj_set_width(s_metrics_lbl, LV_PCT(100));
    lv_obj_set_style_text_font(s_metrics_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_metrics_lbl, lv_color_hex(0xe2e8f0), 0);

    lv_obj_t *bot = lv_obj_create(left);
    lv_obj_set_width(bot, LV_PCT(100));
    lv_obj_set_height(bot, 40);
    lv_obj_set_style_bg_opa(bot, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bot, 0, 0);
    lv_obj_set_style_pad_all(bot, 0, 0);
    lv_obj_set_flex_flow(bot, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bot, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(bot, LV_OBJ_FLAG_SCROLLABLE);

    s_hits_lbl = lv_label_create(bot);
    lv_label_set_text(s_hits_lbl, "Hits: 0 / 3");
    lv_obj_set_style_text_font(s_hits_lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_hits_lbl, lv_color_hex(0xd1d5db), 0);

    lv_obj_t *rst_btn = lv_button_create(bot);
    lv_obj_set_size(rst_btn, 116, 36);
    lv_obj_set_style_bg_color(rst_btn, lv_color_hex(0x334155), 0);
    lv_obj_t *rst_lbl = lv_label_create(rst_btn);
    lv_label_set_text(rst_lbl, "Reset Peak");
    lv_obj_center(rst_lbl);
    lv_obj_add_event_cb(rst_btn, reset_peak_btn_cb, LV_EVENT_CLICKED, NULL);

    /* Right column: controls */
    lv_obj_t *right = lv_obj_create(body);
    lv_obj_set_width(right, LV_PCT(52));
    lv_obj_set_height(right, LV_PCT(100));
    lv_obj_set_style_bg_color(right, lv_color_hex(0x111827), 0);
    lv_obj_set_style_bg_opa(right, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(right, 1, 0);
    lv_obj_set_style_border_color(right, lv_color_hex(0x273244), 0);
    lv_obj_set_style_radius(right, 8, 0);
    lv_obj_set_style_pad_all(right, 10, 0);
    lv_obj_set_style_pad_row(right, 4, 0);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(right, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_elastic(right, false);
    lv_obj_set_scroll_momentum(right, false);

    add_tune_row(right, TUNE_PRESET, "Preset (1-10)");
    add_tune_row(right, TUNE_RATIO, "Min Ratio");
    add_tune_row(right, TUNE_DELTA, "Min Delta");
    add_tune_row(right, TUNE_HITS, "Req Hits");
    add_tune_row(right, TUNE_BIAS, "Wave Bias");
    add_tune_row(right, TUNE_ARM, "Arm Delay");
    add_tune_row(right, TUNE_PING, "Ping Rate");

    lv_obj_t *act = lv_obj_create(right);
    lv_obj_set_width(act, LV_PCT(100));
    lv_obj_set_height(act, 42);
    lv_obj_set_style_bg_opa(act, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(act, 0, 0);
    lv_obj_set_style_pad_all(act, 0, 0);
    lv_obj_set_style_pad_top(act, 4, 0);
    lv_obj_set_flex_flow(act, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(act, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(act, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *def_btn = lv_button_create(act);
    lv_obj_set_size(def_btn, 108, 36);
    lv_obj_set_style_bg_color(def_btn, lv_color_hex(0x334155), 0);
    lv_obj_t *def_lbl = lv_label_create(def_btn);
    lv_label_set_text(def_lbl, "Defaults");
    lv_obj_center(def_lbl);
    lv_obj_add_event_cb(def_btn, defaults_btn_cb, LV_EVENT_CLICKED, NULL);

    s_save_status = lv_label_create(act);
    lv_label_set_text(s_save_status, "Wave hand at 20-30cm to test");
    lv_obj_set_style_text_font(s_save_status, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_save_status, lv_color_hex(0x94a3b8), 0);
}

void ui_csi_tune_prepare(lv_obj_t *parent,
                         ui_csi_tune_back_cb_t on_back,
                         ui_csi_tune_saved_cb_t on_saved,
                         void *user)
{
    s_parent = parent;
    s_back_cb = on_back;
    s_saved_cb = on_saved;
    s_user = user;
    s_visible = false;
    s_built = false;
    s_page = NULL;
    s_poll_timer = NULL;
}

void ui_csi_tune_show(void)
{
    build_page();
    if (s_page == NULL) {
        return;
    }

    s_draft = app_settings_get()->csi;
    refresh_all_rows();
    s_y_max = CHART_Y_BASE_MAX;
    s_last_thr_mv = -1;
    s_trig_until_ms = 0;
    s_poll_ticks = 0;
    if (s_save_status) {
        lv_label_set_text(s_save_status, "Wave hand at 20-30cm to test");
    }

    ui_weather_chars_set_anim(false);
    csi_wake_monitor_start(&s_draft);

    csi_wake_snapshot_t snap;
    csi_wake_monitor_poll(&snap);
    update_chart_thr_line(snap.eff_thr);
    if (s_chart && s_ser_score) {
        lv_chart_set_all_values(s_chart, s_ser_score, 0);
    }

    if (s_poll_timer != NULL) {
        lv_timer_delete(s_poll_timer);
        s_poll_timer = NULL;
    }
    s_poll_timer = lv_timer_create(poll_timer_cb, POLL_PERIOD_MS, NULL);

    s_visible = true;
    lv_obj_clear_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_page);
    ESP_LOGI(TAG, "CSI tune page opened");
}

void ui_csi_tune_hide(void)
{
    bool was_active = s_visible || (s_page != NULL) || (s_poll_timer != NULL);
    s_visible = false;

    if (s_poll_timer != NULL) {
        lv_timer_delete(s_poll_timer);
        s_poll_timer = NULL;
    }

    if (was_active) {
        csi_wake_monitor_stop();
        ui_weather_chars_set_anim(true);
    }

    if (s_page == NULL) {
        return;
    }

    lv_obj_t *page = s_page;
    s_page = NULL;
    s_badge = NULL;
    s_badge_lbl = NULL;
    s_chart = NULL;
    s_ser_score = NULL;
    s_ser_thr = NULL;
    s_metrics_lbl = NULL;
    s_hits_lbl = NULL;
    s_save_status = NULL;
    s_built = false;
    memset(s_rows, 0, sizeof(s_rows));
    lv_obj_add_flag(page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_delete_async(page);
    ESP_LOGI(TAG, "CSI tune page closed");
}

bool ui_csi_tune_is_visible(void)
{
    return s_visible;
}

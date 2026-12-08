#include "csi_wake.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>

#include "app_settings.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/icmp.h"
#include "lwip/inet_chksum.h"
#include "lwip/sockets.h"
#include "wifi_manager.h"

static const char *TAG = "csi_wake";

#define CSI_DORMANT_MS      25000LL
#define CSI_ARM_IDLE_MS     30000LL
#define CSI_CAL_MIN_MS      5000LL
#define CSI_PING_PERIOD_MS  50LL
#define CSI_LOG_PERIOD_MS   3000LL
#define CSI_HW_RETRY_MS     1000LL

#define CSI_RAW_BYTES       128
#define CSI_SUBCARRIERS     64
#define CSI_RING_LEN        16

#define CSI_CAL_BASE_FRAMES  15
#define CSI_CAL_SCORE_FRAMES 15

#define CSI_HIT_WINDOW       6

typedef enum {
    CSI_STATE_OFF = 0,
    CSI_STATE_DORMANT,
    CSI_STATE_CALIBRATING,
    CSI_STATE_ARMED,
} csi_state_t;

typedef struct {
    int8_t raw[CSI_RAW_BYTES];
    int8_t rssi;
    bool first_word_invalid;
} csi_frame_t;

typedef struct {
    csi_frame_t ring[CSI_RING_LEN];
    volatile uint8_t head;
    volatile uint8_t tail;
    float baseline[CSI_SUBCARRIERS];
    float prev[CSI_SUBCARRIERS];
    float amp[CSI_SUBCARRIERS];
    bool valid_mask[CSI_SUBCARRIERS];
} csi_ctx_t;

static portMUX_TYPE s_csi_mux = portMUX_INITIALIZER_UNLOCKED;
static csi_ctx_t *s_ctx;
static volatile bool s_rx_enabled;
static uint8_t s_ap_bssid[6];

static csi_state_t s_state = CSI_STATE_OFF;
static uint8_t s_level = CSI_WAKE_MED;
static bool s_hw_on;
static int s_ping_sock = -1;
static uint32_t s_gw_addr;
static uint16_t s_ping_seq;

static int64_t s_idle_enter_ms;
static int64_t s_cal_start_ms;
static int64_t s_last_ping_ms;
static int64_t s_last_hw_retry_ms;
static int64_t s_last_log_ms;

static uint16_t s_cal_base_cnt;
static uint32_t s_cal_score_cnt;
static double s_welford_mean;
static double s_welford_m2;
static float s_noise_mean;
static float s_noise_std;
static bool s_has_prev;

static uint8_t s_hit_mask;
static uint32_t s_frames_in_window;
static float s_peak_in_window;
static float s_last_score;
static float s_last_ratio;
static int8_t s_last_rssi;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000LL;
}

static bool ensure_ctx_alloc(void)
{
    if (s_ctx != NULL) {
        return true;
    }
    csi_ctx_t *p = heap_caps_calloc(1, sizeof(csi_ctx_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) {
        p = calloc(1, sizeof(csi_ctx_t));
    }
    if (p == NULL) {
        ESP_LOGE(TAG, "failed to alloc csi_ctx_t (%u bytes)", (unsigned)sizeof(csi_ctx_t));
        return false;
    }
    s_ctx = p;
    return true;
}

static void reset_dsp_state(void)
{
    if (s_ctx != NULL) {
        taskENTER_CRITICAL(&s_csi_mux);
        s_ctx->head = 0;
        s_ctx->tail = 0;
        taskEXIT_CRITICAL(&s_csi_mux);
        memset(s_ctx->baseline, 0, sizeof(s_ctx->baseline));
        memset(s_ctx->prev, 0, sizeof(s_ctx->prev));
        memset(s_ctx->amp, 0, sizeof(s_ctx->amp));
        memset(s_ctx->valid_mask, 0, sizeof(s_ctx->valid_mask));
    }
    s_cal_base_cnt = 0;
    s_cal_score_cnt = 0;
    s_welford_mean = 0.0;
    s_welford_m2 = 0.0;
    s_noise_mean = 0.0f;
    s_noise_std = 0.012f;
    s_has_prev = false;
    s_hit_mask = 0;
    s_frames_in_window = 0;
    s_peak_in_window = 0.0f;
    s_last_score = 0.0f;
    s_last_ratio = 0.0f;
    s_last_rssi = -127;
}

static void IRAM_ATTR csi_rx_cb(void *ctx, wifi_csi_info_t *data)
{
    (void)ctx;
    if (data == NULL || data->buf == NULL || data->len < CSI_RAW_BYTES) {
        return;
    }

    taskENTER_CRITICAL(&s_csi_mux);
    if (s_rx_enabled && s_ctx != NULL && memcmp(data->mac, s_ap_bssid, 6) == 0) {
        uint8_t next = (uint8_t)((s_ctx->head + 1U) % CSI_RING_LEN);
        if (next == s_ctx->tail) {
            s_ctx->tail = (uint8_t)((s_ctx->tail + 1U) % CSI_RING_LEN);
        }
        csi_frame_t *slot = &s_ctx->ring[s_ctx->head];
        memcpy(slot->raw, data->buf, CSI_RAW_BYTES);
        slot->rssi = (int8_t)data->rx_ctrl.rssi;
        slot->first_word_invalid = data->first_word_invalid;
        s_ctx->head = next;
    }
    taskEXIT_CRITICAL(&s_csi_mux);
}

static void close_ping_socket(void)
{
    if (s_ping_sock >= 0) {
        close(s_ping_sock);
        s_ping_sock = -1;
    }
    s_gw_addr = 0;
}

static void stop_csi_hw(void)
{
    taskENTER_CRITICAL(&s_csi_mux);
    s_rx_enabled = false;
    taskEXIT_CRITICAL(&s_csi_mux);

    if (s_hw_on) {
        esp_err_t err = esp_wifi_set_csi(false);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "esp_wifi_set_csi(false): %s", esp_err_to_name(err));
        }
        (void)esp_wifi_set_csi_rx_cb(NULL, NULL);
        s_hw_on = false;
    }
    close_ping_socket();
}

static bool open_ping_socket(void)
{
    close_ping_socket();

    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta == NULL) {
        return false;
    }
    esp_netif_ip_info_t ip_info = {0};
    if (esp_netif_get_ip_info(sta, &ip_info) != ESP_OK || ip_info.gw.addr == 0) {
        return false;
    }
    s_gw_addr = ip_info.gw.addr;

    int sock = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (sock < 0) {
        ESP_LOGW(TAG, "raw ICMP socket failed: errno=%d", errno);
        s_gw_addr = 0;
        return false;
    }

    int flags = fcntl(sock, F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(sock, F_SETFL, flags | O_NONBLOCK);
    }

    s_ping_sock = sock;
    s_ping_seq = 0;
    return true;
}

static bool start_csi_hw(void)
{
    if (s_hw_on) {
        return true;
    }
    if (!wifi_manager_is_connected()) {
        return false;
    }
    if (!ensure_ctx_alloc()) {
        return false;
    }

    wifi_ap_record_t ap = {0};
    esp_err_t err = esp_wifi_sta_get_ap_info(&ap);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "get_ap_info failed: %s", esp_err_to_name(err));
        return false;
    }

    if (!open_ping_socket()) {
        ESP_LOGW(TAG, "no gateway ping socket; CSI relying on ambient AP traffic");
    }

    reset_dsp_state();

    taskENTER_CRITICAL(&s_csi_mux);
    memcpy(s_ap_bssid, ap.bssid, 6);
    taskEXIT_CRITICAL(&s_csi_mux);

    wifi_csi_config_t cfg = {
        .lltf_en = true,
        .htltf_en = false,
        .stbc_htltf2_en = false,
        .ltf_merge_en = false,
        .channel_filter_en = true,
        .manu_scale = false,
        .shift = 0,
        .dump_ack_en = false,
    };

    err = esp_wifi_set_csi_config(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_set_csi_config failed: %s", esp_err_to_name(err));
        close_ping_socket();
        return false;
    }

    err = esp_wifi_set_csi_rx_cb(csi_rx_cb, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_set_csi_rx_cb failed: %s", esp_err_to_name(err));
        close_ping_socket();
        return false;
    }

    taskENTER_CRITICAL(&s_csi_mux);
    s_rx_enabled = true;
    taskEXIT_CRITICAL(&s_csi_mux);

    err = esp_wifi_set_csi(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_set_csi(true) failed: %s", esp_err_to_name(err));
        taskENTER_CRITICAL(&s_csi_mux);
        s_rx_enabled = false;
        taskEXIT_CRITICAL(&s_csi_mux);
        (void)esp_wifi_set_csi_rx_cb(NULL, NULL);
        close_ping_socket();
        return false;
    }

    s_hw_on = true;
    s_cal_start_ms = now_ms();
    s_last_ping_ms = 0;
    s_last_log_ms = s_cal_start_ms;
    ESP_LOGI(TAG, "CSI HW started (level=%s, bssid=%02x:%02x:%02x:%02x:%02x:%02x, ping=%s)",
             csi_wake_level_label(s_level),
             ap.bssid[0], ap.bssid[1], ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5],
             s_ping_sock >= 0 ? "20Hz" : "off");
    return true;
}

static void probe_gateway(int64_t now)
{
    if (s_ping_sock < 0 || s_gw_addr == 0) {
        return;
    }
    if ((now - s_last_ping_ms) < CSI_PING_PERIOD_MS) {
        return;
    }
    s_last_ping_ms = now;

    /* Drain queued ICMP replies so lwIP pbufs do not accumulate. */
    uint8_t rx_buf[96];
    for (int i = 0; i < 8; i++) {
        ssize_t n = recvfrom(s_ping_sock, rx_buf, sizeof(rx_buf), MSG_DONTWAIT, NULL, NULL);
        if (n <= 0) {
            break;
        }
    }

    uint8_t pkt[sizeof(struct icmp_echo_hdr) + 8];
    memset(pkt, 0, sizeof(pkt));
    struct icmp_echo_hdr *hdr = (struct icmp_echo_hdr *)pkt;
    ICMPH_TYPE_SET(hdr, ICMP_ECHO);
    ICMPH_CODE_SET(hdr, 0);
    hdr->id = lwip_htons(0x4353);
    hdr->seqno = lwip_htons(++s_ping_seq);
    hdr->chksum = 0;
    hdr->chksum = inet_chksum(pkt, sizeof(pkt));

    struct sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = s_gw_addr;

    (void)sendto(s_ping_sock, pkt, sizeof(pkt), MSG_DONTWAIT,
                 (const struct sockaddr *)&dst, sizeof(dst));
}

static bool pop_frame(csi_frame_t *out)
{
    if (s_ctx == NULL) {
        return false;
    }
    bool got = false;
    taskENTER_CRITICAL(&s_csi_mux);
    if (s_ctx->tail != s_ctx->head) {
        *out = s_ctx->ring[s_ctx->tail];
        s_ctx->tail = (uint8_t)((s_ctx->tail + 1U) % CSI_RING_LEN);
        got = true;
    }
    taskEXIT_CRITICAL(&s_csi_mux);
    return got;
}

static bool is_lltf_active_subcarrier(int k)
{
    return (k >= 2 && k <= 26) || (k >= 38 && k <= 62);
}

static bool extract_normalized_amp(const csi_frame_t *frame, float *amp_out, bool *mask_out)
{
    float sum = 0.0f;
    int valid_cnt = 0;

    for (int k = 0; k < CSI_SUBCARRIERS; k++) {
        amp_out[k] = 0.0f;
        mask_out[k] = false;
        if (!is_lltf_active_subcarrier(k)) {
            continue;
        }
        if (frame->first_word_invalid && k < 2) {
            continue;
        }
        int im = frame->raw[2 * k];
        int re = frame->raw[2 * k + 1];
        if (re == 0 && im == 0) {
            continue;
        }
        float mag = sqrtf((float)(re * re + im * im));
        amp_out[k] = mag;
        mask_out[k] = true;
        sum += mag;
        valid_cnt++;
    }

    if (valid_cnt < 20) {
        return false;
    }
    float mean_mag = sum / (float)valid_cnt;
    if (mean_mag < 1.0f) {
        return false;
    }

    for (int k = 0; k < CSI_SUBCARRIERS; k++) {
        if (mask_out[k]) {
            amp_out[k] /= mean_mag;
        }
    }
    return true;
}

static float rms_diff(const float *a, const float *b, const bool *mask)
{
    double sq = 0.0;
    int cnt = 0;
    for (int k = 0; k < CSI_SUBCARRIERS; k++) {
        if (!mask[k]) {
            continue;
        }
        float d = a[k] - b[k];
        sq += (double)(d * d);
        cnt++;
    }
    if (cnt == 0) {
        return 0.0f;
    }
    return sqrtf((float)(sq / (double)cnt));
}

static bool check_hit_threshold(float score, float ratio, uint8_t *req_hits_out)
{
    uint8_t req_hits = 3;
    float min_ratio = 5.5f;
    float min_delta = 0.060f;

    switch (s_level) {
    case CSI_WAKE_LOW:
        min_ratio = 8.0f;
        min_delta = 0.095f;
        req_hits = 4;
        break;
    case CSI_WAKE_HIGH:
        min_ratio = 3.8f;
        min_delta = 0.038f;
        req_hits = 3;
        break;
    case CSI_WAKE_MED:
    default:
        min_ratio = 5.5f;
        min_delta = 0.060f;
        req_hits = 3;
        break;
    }

    *req_hits_out = req_hits;
    return (ratio >= min_ratio) && (score >= s_noise_mean + min_delta);
}

static uint8_t count_bits_u8(uint8_t v)
{
    uint8_t c = 0;
    while (v != 0) {
        c += (uint8_t)(v & 1U);
        v >>= 1U;
    }
    return c;
}

static bool process_frame(const csi_frame_t *frame, int64_t now)
{
    if (s_ctx == NULL) {
        return false;
    }
    if (!extract_normalized_amp(frame, s_ctx->amp, s_ctx->valid_mask)) {
        return false;
    }

    s_last_rssi = frame->rssi;
    s_frames_in_window++;

    if (s_state == CSI_STATE_CALIBRATING && s_cal_base_cnt < CSI_CAL_BASE_FRAMES) {
        s_cal_base_cnt++;
        float inv_n = 1.0f / (float)s_cal_base_cnt;
        for (int k = 0; k < CSI_SUBCARRIERS; k++) {
            if (!s_ctx->valid_mask[k]) {
                continue;
            }
            if (s_cal_base_cnt == 1) {
                s_ctx->baseline[k] = s_ctx->amp[k];
            } else {
                s_ctx->baseline[k] += (s_ctx->amp[k] - s_ctx->baseline[k]) * inv_n;
            }
            s_ctx->prev[k] = s_ctx->amp[k];
        }
        s_has_prev = true;
        return false;
    }

    float d_base = rms_diff(s_ctx->amp, s_ctx->baseline, s_ctx->valid_mask);
    float d_prev = s_has_prev ? rms_diff(s_ctx->amp, s_ctx->prev, s_ctx->valid_mask) : d_base;
    float score = 0.6f * d_base + 0.4f * d_prev;

    for (int k = 0; k < CSI_SUBCARRIERS; k++) {
        if (s_ctx->valid_mask[k]) {
            s_ctx->prev[k] = s_ctx->amp[k];
        }
    }
    s_has_prev = true;
    s_last_score = score;
    if (score > s_peak_in_window) {
        s_peak_in_window = score;
    }

    if (s_state == CSI_STATE_CALIBRATING) {
        s_cal_score_cnt++;
        double delta = (double)score - s_welford_mean;
        s_welford_mean += delta / (double)s_cal_score_cnt;
        double delta2 = (double)score - s_welford_mean;
        s_welford_m2 += delta * delta2;

        s_noise_mean = (float)s_welford_mean;
        if (s_cal_score_cnt >= 2) {
            double var = s_welford_m2 / (double)(s_cal_score_cnt - 1);
            s_noise_std = sqrtf((float)(var > 0.0 ? var : 0.0));
        }

        if ((now - s_idle_enter_ms) >= CSI_ARM_IDLE_MS &&
            (now - s_cal_start_ms) >= CSI_CAL_MIN_MS &&
            s_cal_score_cnt >= CSI_CAL_SCORE_FRAMES) {
            s_state = CSI_STATE_ARMED;
            s_hit_mask = 0;
            s_last_log_ms = now;
            s_frames_in_window = 0;
            s_peak_in_window = 0.0f;
            ESP_LOGI(TAG, "CSI armed (base=%.4f std=%.4f cal_frames=%u level=%s)",
                     s_noise_mean, s_noise_std,
                     (unsigned)(s_cal_base_cnt + s_cal_score_cnt),
                     csi_wake_level_label(s_level));
        }
        return false;
    }

    float eff_std = fmaxf(s_noise_std, 0.012f);
    float ratio = (score - s_noise_mean) / eff_std;
    s_last_ratio = ratio;

    uint8_t req_hits = 3;
    bool is_hit = check_hit_threshold(score, ratio, &req_hits);

    uint8_t window_mask = (uint8_t)((1U << CSI_HIT_WINDOW) - 1U);
    s_hit_mask = (uint8_t)(((s_hit_mask << 1U) | (is_hit ? 1U : 0U)) & window_mask);
    uint8_t hits = count_bits_u8(s_hit_mask);

    if (hits >= req_hits) {
        ESP_LOGI(TAG, "CSI wake triggered! hits=%u/%d score=%.4f ratio=%.2f base=%.4f std=%.4f rssi=%d",
                 (unsigned)hits, CSI_HIT_WINDOW, score, ratio,
                 s_noise_mean, s_noise_std, (int)s_last_rssi);
        return true;
    }

    if (!is_hit && score < (s_noise_mean + 1.5f * eff_std)) {
        for (int k = 0; k < CSI_SUBCARRIERS; k++) {
            if (s_ctx->valid_mask[k]) {
                s_ctx->baseline[k] += 0.02f * (s_ctx->amp[k] - s_ctx->baseline[k]);
            }
        }
        s_noise_mean += 0.01f * (score - s_noise_mean);
    }

    return false;
}

void csi_wake_enter_idle(void)
{
    stop_csi_hw();
    s_level = app_settings_get()->csi_wake_level;
    s_idle_enter_ms = now_ms();
    s_last_hw_retry_ms = 0;

    if (s_level == CSI_WAKE_OFF) {
        s_state = CSI_STATE_OFF;
        ESP_LOGI(TAG, "CSI wake off in settings");
    } else {
        s_state = CSI_STATE_DORMANT;
        ESP_LOGI(TAG, "CSI idle dormant (%ds -> cal %ds -> arm at %ds, level=%s)",
                 (int)(CSI_DORMANT_MS / 1000),
                 (int)((CSI_ARM_IDLE_MS - CSI_DORMANT_MS) / 1000),
                 (int)(CSI_ARM_IDLE_MS / 1000),
                 csi_wake_level_label(s_level));
    }
}

bool csi_wake_poll(void)
{
    if (s_state == CSI_STATE_OFF) {
        return false;
    }

    int64_t now = now_ms();
    int64_t elapsed = now - s_idle_enter_ms;

    if (s_state == CSI_STATE_DORMANT) {
        if (elapsed < CSI_DORMANT_MS) {
            return false;
        }
        s_state = CSI_STATE_CALIBRATING;
        s_last_hw_retry_ms = now;
        if (!start_csi_hw()) {
            return false;
        }
    }

    if (!wifi_manager_is_connected()) {
        if (s_hw_on) {
            ESP_LOGW(TAG, "WiFi disconnected during CSI; pausing until reconnect");
            stop_csi_hw();
            s_state = CSI_STATE_CALIBRATING;
        }
        return false;
    }

    if (!s_hw_on) {
        if ((now - s_last_hw_retry_ms) >= CSI_HW_RETRY_MS) {
            s_last_hw_retry_ms = now;
            if (start_csi_hw()) {
                s_state = CSI_STATE_CALIBRATING;
            }
        }
        return false;
    }

    probe_gateway(now);

    csi_frame_t frame;
    while (pop_frame(&frame)) {
        if (process_frame(&frame, now)) {
            return true;
        }
    }

    if (s_state == CSI_STATE_ARMED && (now - s_last_log_ms) >= CSI_LOG_PERIOD_MS) {
        float win_sec = (float)(now - s_last_log_ms) / 1000.0f;
        float fps = (win_sec > 0.05f) ? ((float)s_frames_in_window / win_sec) : 0.0f;
        ESP_LOGI(TAG, "CSI stats: fps=%.1f score=%.4f peak=%.4f base=%.4f std=%.4f ratio=%.2f rssi=%d",
                 fps, s_last_score, s_peak_in_window, s_noise_mean, s_noise_std,
                 s_last_ratio, (int)s_last_rssi);
        s_last_log_ms = now;
        s_frames_in_window = 0;
        s_peak_in_window = 0.0f;
    }

    return false;
}

void csi_wake_stop(void)
{
    bool was_active = (s_state != CSI_STATE_OFF || s_hw_on || s_ping_sock >= 0);
    stop_csi_hw();
    s_state = CSI_STATE_OFF;
    if (was_active) {
        ESP_LOGI(TAG, "CSI wake stopped");
    }
}

const char *csi_wake_level_label(uint8_t level)
{
    switch (level) {
    case CSI_WAKE_OFF:
        return "Off";
    case CSI_WAKE_LOW:
        return "Low";
    case CSI_WAKE_HIGH:
        return "High";
    case CSI_WAKE_MED:
    default:
        return "Med";
    }
}

#include "ha_mqtt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <stdbool.h>
#include <stdint.h>

#include "app_settings.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "wifi_manager.h"

static const char *TAG = "ha_mqtt";

#define MQTT_RX_BUF  4096
#define MQTT_OUT_BUF 512
#define MQTT_PAYLOAD_MAX 4096

static esp_mqtt_client_handle_t s_client;
static volatile bool s_started;
static volatile bool s_connected;
static volatile bool s_stopping;
static volatile bool s_reapply_busy;
static volatile bool s_reapply_again;
static portMUX_TYPE s_reapply_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_host[APP_MQTT_HOST_MAX];
static uint16_t s_port;
static ha_mqtt_weather_cb_t s_cb;
static void *s_cb_user;
static ha_mqtt_state_cb_t s_state_cb;
static void *s_state_user;
static ha_mqtt_humidity_cb_t s_hum_cb;
static void *s_hum_user;

/* Reused across messages (MQTT task is single-threaded for DATA events). */
static char *s_payload_buf;
static size_t s_payload_cap;
static weather_data_t *s_wx;
static uint32_t s_last_raw_fp;
static bool s_have_raw_fp;

static uint32_t fnv1a_buf(const void *data, size_t n)
{
    uint32_t h = 2166136261u;
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static void *psram_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) {
        p = malloc(n);
    }
    return p;
}

static bool ensure_scratch(size_t payload_need)
{
    if (s_wx == NULL) {
        s_wx = psram_alloc(sizeof(*s_wx));
        if (s_wx == NULL) {
            return false;
        }
    }
    if (s_payload_buf == NULL || s_payload_cap < payload_need) {
        char *nbuf = psram_alloc(payload_need);
        if (nbuf == NULL) {
            return false;
        }
        free(s_payload_buf);
        s_payload_buf = nbuf;
        s_payload_cap = payload_need;
    }
    return true;
}

static void handle_weather_payload(const char *data, int len)
{
    if (data == NULL || len <= 0 || len > MQTT_PAYLOAD_MAX) {
        return;
    }
    if (!ensure_scratch((size_t)len + 1)) {
        ESP_LOGE(TAG, "payload scratch alloc %d failed", len);
        return;
    }
    memcpy(s_payload_buf, data, (size_t)len);
    s_payload_buf[len] = '\0';

    uint32_t raw_fp = fnv1a_buf(s_payload_buf, (size_t)len);
    if (s_have_raw_fp && raw_fp == s_last_raw_fp) {
        /* Identical retained bytes — skip cJSON; still nudge UI for local clock. */
        ESP_LOGD(TAG, "identical weather payload (%d B); skip parse", len);
        if (s_cb) {
            s_cb(s_wx, s_cb_user);
        }
        return;
    }

    size_t dram_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    esp_err_t err = weather_parse_ha_mqtt_json(s_payload_buf, s_wx);
    size_t dram_after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int dram_delta = (int)dram_after - (int)dram_before;
    if (dram_delta < -64) {
        ESP_LOGW(TAG, "parse dram_free %u -> %u (delta %d) len=%d",
                 (unsigned)dram_before, (unsigned)dram_after, dram_delta, len);
    } else {
        ESP_LOGD(TAG, "parse dram_free %u -> %u (delta %d)",
                 (unsigned)dram_before, (unsigned)dram_after, dram_delta);
    }

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "parse failed: %s", esp_err_to_name(err));
        return;
    }
    s_last_raw_fp = raw_fp;
    s_have_raw_fp = true;
    if (s_cb) {
        s_cb(s_wx, s_cb_user);
    }
}

static bool topic_eq(const esp_mqtt_event_handle_t ev, const char *topic)
{
    if (ev == NULL || ev->topic == NULL || topic == NULL || ev->topic_len <= 0) {
        return false;
    }
    size_t n = strlen(topic);
    return (size_t)ev->topic_len == n && strncmp(ev->topic, topic, n) == 0;
}

static void subscribe_topics(void)
{
    if (s_client == NULL) {
        return;
    }
    esp_mqtt_client_subscribe(s_client, HA_MQTT_TOPIC_WEATHER, 1);
    esp_mqtt_client_subscribe(s_client, HA_MQTT_TOPIC_STATE_LIGHT_SHAPES, 1);
    esp_mqtt_client_subscribe(s_client, HA_MQTT_TOPIC_STATE_LIGHT_IML, 1);
    esp_mqtt_client_subscribe(s_client, HA_MQTT_TOPIC_STATE_DEHUM, 1);
    esp_mqtt_client_subscribe(s_client, HA_MQTT_TOPIC_HUMIDITY, 1);
    ESP_LOGI(TAG, "subscribed weather + 3 HA state topics + humidity");
}

static bool parse_onoff(const char *data, int len, bool *on)
{
    if (data == NULL || on == NULL || len <= 0) {
        return false;
    }
    while (len > 0 && (data[0] == ' ' || data[0] == '\t' || data[0] == '\n' || data[0] == '\r')) {
        data++;
        len--;
    }
    while (len > 0) {
        char c = data[len - 1];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        len--;
    }
    if (len == 2 && (data[0] == 'O' || data[0] == 'o') && (data[1] == 'N' || data[1] == 'n')) {
        *on = true;
        return true;
    }
    if (len == 3 && (data[0] == 'O' || data[0] == 'o') &&
        (data[1] == 'F' || data[1] == 'f') && (data[2] == 'F' || data[2] == 'f')) {
        *on = false;
        return true;
    }
    return false;
}

static void handle_onoff_payload(ha_mqtt_dev_t dev, const char *data, int len)
{
    bool on = false;
    if (!parse_onoff(data, len, &on)) {
        ESP_LOGW(TAG, "ignore non ON/OFF state (dev=%d len=%d)", (int)dev, len);
        return;
    }
    if (s_state_cb) {
        s_state_cb(dev, on, s_state_user);
    }
}

static bool parse_humidity(const char *data, int len, float *out)
{
    char buf[32];
    if (data == NULL || out == NULL || len <= 0 || len >= (int)sizeof(buf)) {
        return false;
    }
    memcpy(buf, data, (size_t)len);
    buf[len] = '\0';
    char *p = buf;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
        p++;
    }
    if (*p == '\0') {
        return false;
    }
    char *end = NULL;
    float v = strtof(p, &end);
    if (end == p) {
        return false;
    }
    while (*end == ' ' || *end == '\t' || *end == '%') {
        end++;
    }
    if (*end != '\0' && *end != '\n' && *end != '\r') {
        return false;
    }
    if (v != v) { /* NaN */
        return false;
    }
    *out = v;
    return true;
}

static void handle_humidity_payload(const char *data, int len)
{
    float rh = 0.0f;
    if (!parse_humidity(data, len, &rh)) {
        ESP_LOGW(TAG, "ignore non-numeric humidity (len=%d)", len);
        return;
    }
    if (s_hum_cb) {
        s_hum_cb(rh, s_hum_user);
    }
}

static void mqtt_event(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)handler_args;
    (void)base;
    esp_mqtt_event_handle_t ev = event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        s_connected = true;
        ESP_LOGI(TAG, "connected");
        subscribe_topics();
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        ESP_LOGW(TAG, "disconnected");
        break;
    case MQTT_EVENT_DATA:
        if (s_stopping) {
            break;
        }
        /* Ignore incomplete fragments (total > this chunk). MQTT_RX_BUF is 4K in PSRAM;
         * fragmented parse would only churn heap. */
        if (ev->topic == NULL || ev->topic_len <= 0 || ev->data_len <= 0 ||
            ev->current_data_offset != 0) {
            break;
        }
        if (ev->data_len != ev->total_data_len) {
            if (topic_eq(ev, HA_MQTT_TOPIC_WEATHER)) {
                ESP_LOGW(TAG, "weather payload fragmented (%d/%d) — enlarge MQTT_RX_BUF",
                         ev->data_len, ev->total_data_len);
            }
            break;
        }
        if (topic_eq(ev, HA_MQTT_TOPIC_WEATHER)) {
            handle_weather_payload(ev->data, ev->data_len);
        } else if (topic_eq(ev, HA_MQTT_TOPIC_STATE_LIGHT_SHAPES)) {
            handle_onoff_payload(HA_MQTT_DEV_SHAPES, ev->data, ev->data_len);
        } else if (topic_eq(ev, HA_MQTT_TOPIC_STATE_LIGHT_IML)) {
            handle_onoff_payload(HA_MQTT_DEV_IML, ev->data, ev->data_len);
        } else if (topic_eq(ev, HA_MQTT_TOPIC_STATE_DEHUM)) {
            handle_onoff_payload(HA_MQTT_DEV_DEHUM, ev->data, ev->data_len);
        } else if (topic_eq(ev, HA_MQTT_TOPIC_HUMIDITY)) {
            handle_humidity_payload(ev->data, ev->data_len);
        }
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGW(TAG, "mqtt error");
        break;
    default:
        break;
    }
}

static esp_err_t start_with(const char *host, uint16_t port)
{
    if (host == NULL || host[0] == '\0') {
        ESP_LOGW(TAG, "broker host empty - set in Settings");
        return ESP_ERR_INVALID_ARG;
    }
    if (!wifi_manager_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }

    char uri[96];
    snprintf(uri, sizeof(uri), "mqtt://%s:%u", host, (unsigned)port);

    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = uri,
        .buffer.size = MQTT_RX_BUF,
        .buffer.out_size = MQTT_OUT_BUF,
        .network.disable_auto_reconnect = false,
        .session.keepalive = 60,
        .credentials.client_id = HA_MQTT_DEVICE_ID,
    };

    s_client = esp_mqtt_client_init(&cfg);
    if (s_client == NULL) {
        return ESP_ERR_NO_MEM;
    }
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event, NULL);
    esp_err_t err = esp_mqtt_client_start(s_client);
    if (err != ESP_OK) {
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
        return err;
    }
    snprintf(s_host, sizeof(s_host), "%s", host);
    s_port = port;
    s_started = true;
    s_connected = false;
    ESP_LOGI(TAG, "started -> %s", uri);
    return ESP_OK;
}

esp_err_t ha_mqtt_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    app_settings_t cfg;
    app_settings_copy(&cfg);
    return start_with(cfg.mqtt_host, cfg.mqtt_port ? cfg.mqtt_port : 1883);
}

static void mqtt_reapply_task(void *arg)
{
    (void)arg;
    for (;;) {
        app_settings_t cfg;
        app_settings_copy(&cfg);
        const char *host = cfg.mqtt_host;
        uint16_t port = cfg.mqtt_port ? cfg.mqtt_port : 1883;

        ESP_LOGI(TAG, "broker reapply -> %s:%u (was %s:%u)",
                 host[0] ? host : "-", (unsigned)port,
                 s_host[0] ? s_host : "-", (unsigned)s_port);
        ha_mqtt_stop();
        if (wifi_manager_is_connected() && host[0] != '\0') {
            esp_err_t err = start_with(host, port);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "reapply start_with failed: %s", esp_err_to_name(err));
            }
        }

        bool again = false;
        taskENTER_CRITICAL(&s_reapply_mux);
        if (s_reapply_again) {
            s_reapply_again = false;
            again = true;
        } else {
            s_reapply_busy = false;
        }
        taskEXIT_CRITICAL(&s_reapply_mux);
        if (!again) {
            break;
        }
    }
    vTaskDelete(NULL);
}

esp_err_t ha_mqtt_apply_settings(void)
{
    app_settings_t cfg;
    app_settings_copy(&cfg);
    const char *host = cfg.mqtt_host;
    uint16_t port = cfg.mqtt_port ? cfg.mqtt_port : 1883;

    if (!s_reapply_busy && s_started && strcmp(s_host, host) == 0 && s_port == port) {
        ESP_LOGI(TAG, "broker unchanged (%s:%u)", s_host, (unsigned)s_port);
        return ESP_OK;
    }

    if (!s_started && !s_reapply_busy) {
        if (!wifi_manager_is_connected()) {
            return ESP_ERR_INVALID_STATE;
        }
        return start_with(host, port);
    }

    bool need_spawn = false;
    taskENTER_CRITICAL(&s_reapply_mux);
    if (s_reapply_busy) {
        s_reapply_again = true;
    } else {
        s_reapply_busy = true;
        s_reapply_again = false;
        need_spawn = true;
    }
    taskEXIT_CRITICAL(&s_reapply_mux);

    if (!need_spawn) {
        return ESP_OK;
    }

    BaseType_t ok = xTaskCreate(mqtt_reapply_task, "mqtt_reapply", 4096, NULL, 5, NULL);
    if (ok != pdPASS) {
        taskENTER_CRITICAL(&s_reapply_mux);
        s_reapply_busy = false;
        s_reapply_again = false;
        taskEXIT_CRITICAL(&s_reapply_mux);
        ESP_LOGE(TAG, "mqtt_reapply task create failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void ha_mqtt_stop(void)
{
    s_stopping = true;
    if (s_client) {
        esp_mqtt_client_stop(s_client);
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
    }
    s_started = false;
    s_connected = false;
    s_stopping = false;
}

bool ha_mqtt_is_connected(void)
{
    return s_connected;
}

void ha_mqtt_set_weather_cb(ha_mqtt_weather_cb_t cb, void *user)
{
    s_cb = cb;
    s_cb_user = user;
}

void ha_mqtt_set_state_cb(ha_mqtt_state_cb_t cb, void *user)
{
    s_state_cb = cb;
    s_state_user = user;
}

void ha_mqtt_set_humidity_cb(ha_mqtt_humidity_cb_t cb, void *user)
{
    s_hum_cb = cb;
    s_hum_user = user;
}

esp_err_t ha_mqtt_request_refresh(void)
{
    if (!s_started) {
        esp_err_t e = ha_mqtt_start();
        if (e != ESP_OK) {
            return e;
        }
    }
    if (!s_connected || s_client == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    int msg_id = esp_mqtt_client_publish(s_client, HA_MQTT_TOPIC_REFRESH, "1", 1, 1, 0);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t ha_mqtt_publish_toggle(const char *topic)
{
    if (topic == NULL || topic[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_started) {
        esp_err_t e = ha_mqtt_start();
        if (e != ESP_OK) {
            return e;
        }
    }
    if (!s_connected || s_client == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    int msg_id = esp_mqtt_client_publish(s_client, topic, "TOGGLE", 0, 1, 0);
    ESP_LOGI(TAG, "TOGGLE %s id=%d", topic, msg_id);
    return (msg_id >= 0) ? ESP_OK : ESP_FAIL;
}
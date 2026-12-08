#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "weather.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Retained JSON from Home Assistant (see docs/ha/esp_weather_mqtt.yaml). */
#define HA_MQTT_TOPIC_WEATHER "ha/weather/home"
/** ESP publishes "1" here; HA automation republishes weather. */
#define HA_MQTT_TOPIC_REFRESH "ha/weather/home/refresh"

#define HA_MQTT_DEVICE_ID "esp32-s3-lcd7-01"

#define HA_MQTT_TOPIC_CMD_LIGHT_SHAPES "home/esp/" HA_MQTT_DEVICE_ID "/cmd/light/shapes_dd26"
#define HA_MQTT_TOPIC_CMD_LIGHT_IML    "home/esp/" HA_MQTT_DEVICE_ID "/cmd/light/nanoleaf_iml_19a"
#define HA_MQTT_TOPIC_CMD_LIGHT_GROUP  "home/esp/" HA_MQTT_DEVICE_ID "/cmd/light/group"
#define HA_MQTT_TOPIC_CMD_DEHUM        "home/esp/" HA_MQTT_DEVICE_ID "/cmd/dehumidifier"

#define HA_MQTT_TOPIC_STATE_LIGHT_SHAPES "home/ha/light/shapes_dd26/state"
#define HA_MQTT_TOPIC_STATE_LIGHT_IML    "home/ha/light/nanoleaf_iml_19a/state"
#define HA_MQTT_TOPIC_STATE_DEHUM        "home/ha/dehumidifier/state"
/** Bathroom dehumidifier RH % (retained). Not the weather JSON humidity. */
#define HA_MQTT_TOPIC_HUMIDITY           "home/ha/humidity"

typedef void (*ha_mqtt_weather_cb_t)(const weather_data_t *data, void *user);

typedef enum {
    HA_MQTT_DEV_SHAPES = 0,
    HA_MQTT_DEV_IML,
    HA_MQTT_DEV_DEHUM,
} ha_mqtt_dev_t;

/** HA retained ON/OFF on a state topic. Invoked on the MQTT task. */
typedef void (*ha_mqtt_state_cb_t)(ha_mqtt_dev_t dev, bool on, void *user);
/** Bathroom RH from home/ha/humidity. Invoked on the MQTT task. */
typedef void (*ha_mqtt_humidity_cb_t)(float rh_pct, void *user);

/**
 * Start MQTT using broker host/port from app_settings (NVS).
 * Idempotent. Call after WiFi is up.
 */
esp_err_t ha_mqtt_start(void);

/**
 * Re-read app_settings; if host/port changed (or not connected), stop+start.
 * Call after Settings Save.
 */
esp_err_t ha_mqtt_apply_settings(void);

void ha_mqtt_stop(void);
bool ha_mqtt_is_connected(void);
void ha_mqtt_set_weather_cb(ha_mqtt_weather_cb_t cb, void *user);
void ha_mqtt_set_state_cb(ha_mqtt_state_cb_t cb, void *user);
void ha_mqtt_set_humidity_cb(ha_mqtt_humidity_cb_t cb, void *user);
esp_err_t ha_mqtt_request_refresh(void);
/** Publish UTF-8 "TOGGLE" (QoS 1, not retained) on an HA command topic. */
esp_err_t ha_mqtt_publish_toggle(const char *topic);

#ifdef __cplusplus
}
#endif

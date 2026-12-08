# ESP32 Weather & Smart-Home Controls via Home Assistant MQTT

## Topics

| Topic | Direction | Notes |
|-------|-----------|-------|
| `ha/weather/home` | HA → ESP | Retained JSON, QoS 1 |
| `ha/weather/home/refresh` | ESP → HA | Payload `"1"` asks HA to republish weather |
| `home/esp/esp32-s3-lcd7-01/cmd/light/shapes_dd26` | ESP → HA | Payload `"TOGGLE"`, QoS 1 |
| `home/esp/esp32-s3-lcd7-01/cmd/light/nanoleaf_iml_19a` | ESP → HA | Payload `"TOGGLE"`, QoS 1 |
| `home/esp/esp32-s3-lcd7-01/cmd/light/group` | ESP → HA | Payload `"TOGGLE"`, QoS 1 (both lights) |
| `home/esp/esp32-s3-lcd7-01/cmd/dehumidifier` | ESP → HA | Payload `"TOGGLE"`, QoS 1 |
| `home/ha/light/shapes_dd26/state` | HA → ESP | Retained `"ON"` / `"OFF"`, QoS 1 |
| `home/ha/light/nanoleaf_iml_19a/state` | HA → ESP | Retained `"ON"` / `"OFF"`, QoS 1 |
| `home/ha/dehumidifier/state` | HA → ESP | Retained `"ON"` / `"OFF"`, QoS 1 |
| `home/ha/humidity` | HA → ESP | Retained bathroom RH% (numeric), QoS 1 |

## ESP Settings

1. Flash firmware from `starter/`
2. Open **Settings** (gear)
3. Set **Broker IP / host** to Synology NAS LAN IP (or Tailscale IP)
4. Port default **1883**
5. Save → MQTT reconnects if host/port changed
6. Tap place name on weather panel to request weather refresh

## HA setup

1. MQTT integration → broker `127.0.0.1:1883` (host network Mosquitto)
2. Install packages:
   - `esp_weather_mqtt.yaml` (weather entity `weather.forecast_jia`, hourly = next 4 local hours via `as_local`)
   - `esp_controls_mqtt.yaml` (4 control switches, retained states, bathroom humidity)
3. After reload/restart, check Mosquitto / MQTT Explorer for retained `ha/weather/home` and `home/ha/*` topics

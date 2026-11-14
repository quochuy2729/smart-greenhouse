// Node trung tâm (hub) – YoloUNO ESP32-S3
//  - Nhận số đo từ node cảm biến qua ESP-NOW (T06)
//  - Gửi telemetry, nhận RPC và shared attribute từ CoreIOT qua MQTT (T11–T13)
//  - Suy luận TinyML tại chỗ (T04), web server cục bộ (T07), OTA (T14)
//  - Điều khiển quạt: lệnh từ RuleChain/dashboard/web; tự điều khiển khi mất kết nối
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <Preferences.h>
#include "config.h"
#include "secrets.h"
#include "app.h"
#include "modules.h"
#include "model_data.h"

AppState app;
static Preferences prefs;

void fan_set(bool on, const char *source) {
  if (app.fan_on == on) return;
  app.fan_on = on;
  app.fan_source = source;
  digitalWrite(FAN_PIN, (on == (bool)FAN_ACTIVE_HIGH) ? HIGH : LOW);
  Serial.printf("[FAN] %s (by %s)\n", on ? "ON" : "OFF", source);
  coreiot_publish_state();
}

void interval_set(uint32_t ms) {
  ms = constrain(ms, (uint32_t)1000, (uint32_t)60000);
  app.interval_ms = ms;
  prefs.putUInt("interval", ms);
  espnow_send_config(ms);
}

static void wifi_connect() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);   // giữ radio luôn bật để ESP-NOW nhận gói ổn định
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[WIFI] connecting to %s", WIFI_SSID);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(300);
    Serial.print('.');
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[WIFI] IP=%s ch=%d MAC=%s\n", WiFi.localIP().toString().c_str(), (int)WiFi.channel(),
                  WiFi.macAddress().c_str());
  } else {
    Serial.println("[WIFI] chưa kết nối được, sẽ tự thử lại");
  }
  WiFi.setAutoReconnect(true);
}

// Điều khiển dự phòng: chỉ chạy khi mất kết nối CoreIOT. Khi online, RuleChain
// trên CoreIOT quyết định (T12) và gửi RPC setFan xuống.
static void local_fallback_control() {
  if (app.mqtt_connected || !app.fan_auto || !app.sensor_online || !app.sensor_ok) return;
  if (app.temperature > app.temp_high || app.ai_class == MODEL_CLASS_HOT) {
    fan_set(true, "local-fallback");
  } else if (app.temperature < app.temp_high - FAN_HYSTERESIS) {
    fan_set(false, "local-fallback");
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("\n[BOOT] %s v%s, model %s\n", FW_TITLE, FW_VERSION, tinyml_model_version());

  pinMode(FAN_PIN, OUTPUT);
  digitalWrite(FAN_PIN, FAN_ACTIVE_HIGH ? LOW : HIGH);
  pinMode(LED_PIN, OUTPUT);
  Wire.begin(I2C_SDA, I2C_SCL);

  prefs.begin("ghhub", false);
  app.fan_auto = prefs.getBool("auto", true);
  app.temp_high = prefs.getFloat("temp_high", DEFAULT_TEMP_HIGH);
  app.interval_ms = prefs.getUInt("interval", DEFAULT_INTERVAL_MS);

  display_begin();
  wifi_connect();
  espnow_begin();       // sau Wi-Fi: ESP-NOW dùng chung kênh với router
  web_begin();
  coreiot_begin();
  ota_report_boot();
}

void loop() {
  if (espnow_poll()) {
    tinyml_add_sample(app.temperature, app.humidity, app.light);
    tinyml_run();
    local_fallback_control();
    coreiot_publish_telemetry();
    display_update();
  }

  if (app.sensor_online && millis() - app.last_rx_ms > SENSOR_TIMEOUT_MS) {
    app.sensor_online = false;
    Serial.println("[LINK] node cảm biến offline");
    coreiot_publish_telemetry();
    display_update();
  }

  coreiot_loop();
  web_loop();
  ota_loop();
  delay(2);
}

// Lưu cấu hình khi đổi từ CoreIOT/web (gọi từ coreiot.cpp, web.cpp)
void settings_save() {
  prefs.putBool("auto", app.fan_auto);
  prefs.putFloat("temp_high", app.temp_high);
}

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

// Whitelist nguồn lệnh quạt. Trả về con trỏ tới chuỗi literal (vùng nhớ tĩnh),
// không bao giờ trả lại con trỏ của nơi gọi: source từ RPC trỏ vào JsonDocument
// sẽ bị giải phóng khi callback MQTT kết thúc.
const char *fan_source_normalize(const char *source) {
  static const char *const ALLOWED[] = {"boot", "web", "coreiot", "rulechain", "assistant", "local-fallback"};
  if (source) {
    for (const char *s : ALLOWED)
      if (!strcmp(source, s)) return s;
  }
  return "coreiot";
}

void fan_set(bool on, const char *source) {
  const char *src = fan_source_normalize(source);
  if (app.fan_on == on) return;
  app.fan_on = on;
  app.fan_source = src;
  digitalWrite(FAN_PIN, (on == (bool)FAN_ACTIVE_HIGH) ? HIGH : LOW);
  digitalWrite(FAN_PIN2, (on == (bool)FAN_ACTIVE_HIGH) ? HIGH : LOW);
  Serial.printf("[FAN] %s (by %s)\n", on ? "ON" : "OFF", src);
  display_update();          // LCD đổi ngay, không chờ gói cảm biến kế tiếp
  coreiot_publish_state();
}

void interval_set(uint32_t ms) {
  ms = constrain(ms, (uint32_t)1000, (uint32_t)60000);
  app.interval_ms = ms;
  prefs.putUInt("interval", ms);
  espnow_send_config(ms);
}

// timeout = max(SENSOR_TIMEOUT_MS, 3 * interval_ms + 2000). Lấy chu kỳ lớn hơn giữa
// chu kỳ hub muốn và chu kỳ sensor báo đang dùng, để khi vừa giảm chu kỳ mà
// sensor chưa nhận CONFIG thì không báo offline giả.
uint32_t sensor_timeout_ms() {
  uint32_t iv = max(app.interval_ms, app.sensor_interval_ms);
  return max((uint32_t)SENSOR_TIMEOUT_MS, 3 * iv + 2000);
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
// Cùng quy tắc với RuleChain (bản demo): T >= temp_high bật, T < temp_high - FAN_HYSTERESIS tắt.
// Làm tròn 0.1 độ để khớp số hiện trên LCD/dashboard.
static void local_fallback_control() {
  if (app.mqtt_connected || !app.fan_auto || !app.sensor_online || !app.sensor_ok) return;
  float t = roundf(app.temperature * 10) / 10;
  if (t >= app.temp_high) {
    fan_set(true, "local-fallback");
  } else if (t < app.temp_high - FAN_HYSTERESIS) {
    fan_set(false, "local-fallback");
  }
}

void setup() {
  Serial.begin(115200);
  // USB CDC: cắm máy tính mà không mở Serial Monitor thì mỗi lần in chờ tới 2 s (20 x 100 ms),
  // làm nghẽn loop(). Đặt 0 để bỏ log thừa thay vì chờ.
  Serial.setTxTimeoutMs(0);
  delay(300);
  Serial.printf("\n[BOOT] %s v%s, model %s\n", FW_TITLE, FW_VERSION, tinyml_model_version());

  pinMode(FAN_PIN, OUTPUT);
  digitalWrite(FAN_PIN, FAN_ACTIVE_HIGH ? LOW : HIGH);
  pinMode(FAN_PIN2, OUTPUT);
  digitalWrite(FAN_PIN2, FAN_ACTIVE_HIGH ? LOW : HIGH);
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
  static uint32_t last_offline_hb_ms = 0;   // lần gửi heartbeat offline gần nhất

  // espnow_poll() mỗi lần chỉ trả về MỘT gói DATA, nên mọi gói đều qua TinyML
  if (espnow_poll()) {
    tinyml_add_sample(app.temperature, app.humidity, app.last_rx_ms);
    tinyml_run();
    local_fallback_control();
    coreiot_publish_telemetry();
    display_update();
  }

  uint32_t now = millis();
  uint32_t timeout = sensor_timeout_ms();
  if (app.sensor_online && now - app.last_seen_ms > timeout) {
    app.sensor_online = false;
    // Khi offline, kết quả AI không còn ý nghĩa -> unknown / -1
    app.ai_class = -1;
    app.ai_label = "unknown";
    app.ai_conf = 0;
    Serial.printf("[LINK] node cảm biến offline (không có gói trong %lu s)\n", (unsigned long)(timeout / 1000));
    last_offline_hb_ms = now;
    coreiot_publish_telemetry();
    display_update();
  } else if (!app.sensor_online && now > timeout && now - last_offline_hb_ms >= OFFLINE_HEARTBEAT_MS) {
    // Heartbeat mỗi 30 s với sensor_online=false, không có temperature/humidity.
    // Điều kiện now > timeout: sau khi boot phải chờ hết một khoảng timeout mới coi là offline.
    last_offline_hb_ms = now;
    coreiot_publish_telemetry();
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

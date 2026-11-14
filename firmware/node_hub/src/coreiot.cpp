// Kết nối CoreIOT qua MQTT (ThingsBoard Device API).
//  publish   v1/devices/me/telemetry            số đo, AI, trạng thái quạt (T11)
//  publish   v1/devices/me/attributes           client attribute: ip, fw, model
//  subscribe v1/devices/me/attributes           shared attribute: fan_auto, temp_high, interval_ms, fw_*
//  subscribe v1/devices/me/rpc/request/+        lệnh RPC từ dashboard / RuleChain (T12)
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "config.h"
#include "secrets.h"
#include "app.h"
#include "modules.h"

static WiFiClient net;
static PubSubClient mqtt(net);
static uint32_t last_telemetry_ms = 0;
static bool telemetry_pending = false;

static const char *TOPIC_TELEMETRY = "v1/devices/me/telemetry";
static const char *TOPIC_ATTR = "v1/devices/me/attributes";
static const char *TOPIC_ATTR_REQ = "v1/devices/me/attributes/request/1";
static const char *TOPIC_ATTR_RESP = "v1/devices/me/attributes/response/+";
static const char *TOPIC_RPC_REQ = "v1/devices/me/rpc/request/+";

static void publish_json(const char *topic, JsonDocument &doc) {
  if (!mqtt.connected()) return;
  char buf[512];
  size_t n = serializeJson(doc, buf, sizeof(buf));
  mqtt.publish(topic, (const uint8_t *)buf, n, false);
}

// ---------------- Shared attributes ----------------
static void apply_shared(JsonObjectConst s) {
  bool changed = false;
  if (s["fan_auto"].is<bool>()) {
    app.fan_auto = s["fan_auto"];
    changed = true;
  }
  if (s["temp_high"].is<float>()) {
    app.temp_high = s["temp_high"];
    changed = true;
  }
  if (s["interval_ms"].is<uint32_t>()) interval_set(s["interval_ms"]);
  if (changed) {
    settings_save();
    Serial.printf("[ATTR] fan_auto=%d temp_high=%.1f\n", app.fan_auto, app.temp_high);
  }
  if (s["fw_title"].is<const char *>() && s["fw_version"].is<const char *>()) {
    ota_on_attributes(s["fw_title"], s["fw_version"], s["fw_checksum"] | "",
                      s["fw_checksum_algorithm"] | "SHA256", s["fw_size"] | 0);
  }
}

// ---------------- RPC ----------------
static void handle_rpc(const char *req_id, JsonDocument &req) {
  const char *method = req["method"] | "";
  JsonVariant params = req["params"];
  JsonDocument resp;

  if (!strcmp(method, "setFan")) {
    // Dashboard switch gửi params là bool; RuleChain có thể gửi {"on":true}
    bool on = params.is<bool>() ? params.as<bool>() : (params["on"] | false);
    const char *src = params["source"] | "coreiot";
    fan_set(on, src);
    resp["fan"] = app.fan_on;
  } else if (!strcmp(method, "getFan")) {
    resp.set(app.fan_on);   // switch widget đọc giá trị trả về trực tiếp
  } else if (!strcmp(method, "setAuto")) {
    app.fan_auto = params.is<bool>() ? params.as<bool>() : (params["on"] | true);
    settings_save();
    coreiot_publish_state();
    resp["fan_auto"] = app.fan_auto;
  } else if (!strcmp(method, "getAuto")) {
    resp.set(app.fan_auto);
  } else if (!strcmp(method, "setInterval")) {
    interval_set(params.is<uint32_t>() ? params.as<uint32_t>() : (params["ms"] | DEFAULT_INTERVAL_MS));
    resp["interval_ms"] = app.interval_ms;
  } else if (!strcmp(method, "reboot")) {
    resp["ok"] = true;
  } else {
    resp["error"] = "unknown method";
  }

  char topic[64];
  snprintf(topic, sizeof(topic), "v1/devices/me/rpc/response/%s", req_id);
  publish_json(topic, resp);
  Serial.printf("[RPC] %s id=%s\n", method, req_id);

  if (!strcmp(method, "reboot")) {
    delay(300);
    ESP.restart();
  }
}

static void on_message(char *topic, byte *payload, unsigned int len) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) return;

  if (!strncmp(topic, "v1/devices/me/rpc/request/", 26)) {
    handle_rpc(topic + 26, doc);
  } else if (!strncmp(topic, "v1/devices/me/attributes/response/", 34)) {
    if (doc["shared"].is<JsonObject>()) apply_shared(doc["shared"].as<JsonObjectConst>());
  } else if (!strcmp(topic, TOPIC_ATTR)) {
    // Cập nhật shared attribute đẩy xuống trực tiếp (không có lớp "shared")
    apply_shared(doc.as<JsonObjectConst>());
  }
}

static void on_connected() {
  mqtt.subscribe(TOPIC_ATTR);
  mqtt.subscribe(TOPIC_ATTR_RESP);
  mqtt.subscribe(TOPIC_RPC_REQ);

  JsonDocument attr;
  attr["ip"] = WiFi.localIP().toString();
  attr["mac"] = WiFi.macAddress();
  attr["wifi_channel"] = WiFi.channel();
  attr["fw_title_running"] = FW_TITLE;
  attr["fw_version_running"] = FW_VERSION;
  attr["model_version"] = tinyml_model_version();
  publish_json(TOPIC_ATTR, attr);

  // Lấy shared attribute hiện có (cấu hình + firmware được gán) ngay khi kết nối
  mqtt.publish(TOPIC_ATTR_REQ,
               "{\"sharedKeys\":\"fan_auto,temp_high,interval_ms,fw_title,fw_version,"
               "fw_checksum,fw_checksum_algorithm,fw_size\"}");
  coreiot_publish_state();
}

void coreiot_begin() {
  mqtt.setServer(COREIOT_HOST, COREIOT_MQTT_PORT);
  mqtt.setCallback(on_message);
  mqtt.setBufferSize(1024);
  mqtt.setKeepAlive(30);
}

void coreiot_loop() {
  static uint32_t last_try = 0;
  if (!mqtt.connected()) {
    if (app.mqtt_connected) {
      app.mqtt_connected = false;
      Serial.println("[MQTT] mất kết nối");
    }
    if (WiFi.status() == WL_CONNECTED && millis() - last_try > 5000) {
      last_try = millis();
      String client_id = "gh-hub-" + WiFi.macAddress();
      if (mqtt.connect(client_id.c_str(), COREIOT_TOKEN, nullptr)) {
        app.mqtt_connected = true;
        Serial.println("[MQTT] connected to CoreIOT");
        on_connected();
      } else {
        Serial.printf("[MQTT] connect failed rc=%d\n", mqtt.state());
      }
    }
    return;
  }
  mqtt.loop();
  if (telemetry_pending && millis() - last_telemetry_ms >= TELEMETRY_MIN_MS) coreiot_publish_telemetry();
}

void coreiot_publish_telemetry() {
  if (millis() - last_telemetry_ms < TELEMETRY_MIN_MS) {
    telemetry_pending = true;   // gửi bù ở coreiot_loop()
    return;
  }
  telemetry_pending = false;
  last_telemetry_ms = millis();

  JsonDocument doc;
  if (app.sensor_ok && !isnan(app.temperature)) {
    doc["temperature"] = serialized(String(app.temperature, 1));
    doc["humidity"] = serialized(String(app.humidity, 1));
  }
  doc["light"] = app.light;
  doc["sensor_ok"] = app.sensor_ok;
  doc["sensor_online"] = app.sensor_online;
  doc["ai_state"] = app.ai_label;
  doc["ai_class"] = app.ai_class;
  doc["ai_conf"] = serialized(String(app.ai_conf, 2));
  doc["ai_infer_us"] = app.ai_infer_us;
  doc["fan"] = app.fan_on;
  uint32_t total = app.rx_count + app.lost_count;
  doc["espnow_rx"] = app.rx_count;
  doc["espnow_lost"] = app.lost_count;
  doc["espnow_loss_pct"] = serialized(String(total ? 100.0f * app.lost_count / total : 0.0f, 2));
  doc["espnow_rssi"] = app.rssi_espnow;
  doc["espnow_retries"] = app.last_retries;
  doc["wifi_rssi"] = WiFi.RSSI();
  doc["heap"] = ESP.getFreeHeap();
  publish_json(TOPIC_TELEMETRY, doc);
}

void coreiot_publish_state() {
  JsonDocument doc;
  doc["fan"] = app.fan_on;
  doc["fan_source"] = app.fan_source;
  doc["fan_auto"] = app.fan_auto;
  doc["temp_high"] = app.temp_high;
  doc["interval_ms"] = app.interval_ms;
  publish_json(TOPIC_TELEMETRY, doc);
}

// ThingsBoard dùng 2 telemetry này để biết thiết bị đang chạy bản nào
void coreiot_publish_current_fw() {
  JsonDocument doc;
  doc["current_fw_title"] = FW_TITLE;
  doc["current_fw_version"] = FW_VERSION;
  publish_json(TOPIC_TELEMETRY, doc);
}

void coreiot_publish_fw_state(const char *state, const char *error) {
  app.fw_state = state;
  JsonDocument doc;
  doc["fw_state"] = state;
  if (error) doc["fw_error"] = error;
  publish_json(TOPIC_TELEMETRY, doc);
  mqtt.loop();   // đẩy gói đi ngay, OTA sắp chặn loop()
  Serial.printf("[OTA] state=%s %s\n", state, error ? error : "");
}

// Kết nối CoreIOT qua MQTT (ThingsBoard Device API).
//  publish   v1/devices/me/telemetry            số đo, AI, trạng thái quạt (T11)
//  publish   v1/devices/me/attributes           client attribute: ip, fw, model
//  subscribe v1/devices/me/attributes           shared attribute: temp_high, interval_ms, fw_*
//  subscribe v1/devices/me/rpc/request/+        lệnh RPC từ dashboard / RuleChain (T12)
//
// Nguồn sự thật của từng tham số (hợp đồng C1):
//  - fan_auto   : THIẾT BỊ (NVS). Đổi bằng RPC setAuto hoặc web /api/auto, không đọc shared attribute.
//  - temp_high  : shared attribute trên server (dashboard/bot ghi). Hub nhận, lưu cache NVS để
//                 điều khiển dự phòng khi mất mạng.
//  - interval_ms: shared attribute trên server. RPC setInterval chỉ để debug, lần kết nối sau
//                 sẽ bị shared attribute ghi đè.
//
// Ba loại gói telemetry (C2: chỉ gói số đo có sensor_online và ai_state):
//  - gói số đo  (coreiot_publish_telemetry) : số đo, AI, fan, fan_auto, temp_high, seq, ...
//  - gói state  (coreiot_publish_state)     : fan, fan_source, fan_auto, temp_high, interval_ms
//  - gói OTA    (fw_state / current_fw_*)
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

// Serialize rồi gửi. Kiểm kích thước trước (B-18): JSON bị cắt cụt thì ThingsBoard bỏ cả gói
// mà không báo gì, nên thà không gửi và log rõ.
static bool publish_json(const char *topic, JsonDocument &doc) {
  if (!mqtt.connected()) return false;
  static char buf[MQTT_JSON_BUF];   // static: không chiếm stack của loop(); chỉ dùng trong một luồng
  size_t need = measureJson(doc);
  if (need >= sizeof(buf)) {
    Serial.printf("[MQTT] payload quá lớn (%u B, tối đa %u B), không gửi %s\n", (unsigned)need,
                  (unsigned)(sizeof(buf) - 1), topic);
    return false;
  }
  size_t n = serializeJson(doc, buf, sizeof(buf));
  bool ok = mqtt.publish(topic, (const uint8_t *)buf, n, false);
  if (!ok) Serial.printf("[MQTT] publish thất bại (%u B) %s\n", (unsigned)n, topic);
  return ok;
}

// ---------------- Shared attributes ----------------
static void apply_shared(JsonObjectConst s) {
  // C1: fan_auto KHÔNG nhận từ shared attribute nữa (thiết bị là nguồn sự thật).
  if (s["temp_high"].is<float>()) {
    app.temp_high = s["temp_high"];
    settings_save();
    Serial.printf("[ATTR] temp_high=%.1f\n", app.temp_high);
  }
  if (s["interval_ms"].is<uint32_t>()) interval_set(s["interval_ms"]);
  if (s["fw_title"].is<const char *>() && s["fw_version"].is<const char *>()) {
    ota_on_attributes(s["fw_title"], s["fw_version"], s["fw_checksum"] | "",
                      s["fw_checksum_algorithm"] | "SHA256", s["fw_size"] | 0);
  }
}

// ---------------- RPC ----------------
static void handle_rpc(const char *req_id, JsonDocument &req) {
  // B-01: tham số đầu trỏ vào bộ đệm nhận của PubSubClient. Mọi mqtt.publish()
  // (vd. coreiot_publish_state() trong fan_set) đều ghi đè chính bộ đệm đó, nên
  // phải chép id ra ngay đầu hàm và từ đây chỉ dùng bản chép.
  char id[16];
  strlcpy(id, req_id, sizeof id);

  const char *method = req["method"] | "";
  JsonVariant params = req["params"];
  JsonDocument resp;

  if (!strcmp(method, "setFan")) {
    // Dashboard switch gửi params là bool; RuleChain/bot gửi {"on":bool,"source":"rulechain"|"assistant"}
    bool on = params.is<bool>() ? params.as<bool>() : (params["on"] | false);
    // src trỏ vào JsonDocument của callback: chỉ dùng để so sánh và truyền vào fan_set(),
    // fan_set() tự quy về chuỗi literal trong whitelist (V-01), không lưu con trỏ này.
    const char *src = params["source"] | "coreiot";
    if (!strcmp(src, "rulechain") && !app.fan_auto) {
      // C1: người dùng đã tắt chế độ auto -> RuleChain không được tự đổi quạt
      resp["fan"] = app.fan_on;
      resp["fan_auto"] = false;
      resp["ignored"] = "auto_off";
      Serial.println("[RPC] setFan từ rulechain bị bỏ qua vì fan_auto=false");
    } else {
      fan_set(on, src);
      resp["fan"] = app.fan_on;
      resp["fan_auto"] = app.fan_auto;
    }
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
    // Chỉ để debug (V-02): shared attribute interval_ms ghi đè khi kết nối lại
    interval_set(params.is<uint32_t>() ? params.as<uint32_t>() : (params["ms"] | DEFAULT_INTERVAL_MS));
    resp["interval_ms"] = app.interval_ms;
  } else if (!strcmp(method, "reboot")) {
    resp["ok"] = true;
  } else {
    resp["error"] = "unknown method";
  }

  char topic[64];
  snprintf(topic, sizeof(topic), "v1/devices/me/rpc/response/%s", id);
  publish_json(topic, resp);
  Serial.printf("[RPC] %s id=%s\n", method, id);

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

  // Lấy shared attribute hiện có (cấu hình + firmware được gán) ngay khi kết nối.
  // C1: không xin fan_auto (thiết bị là nguồn sự thật).
  mqtt.publish(TOPIC_ATTR_REQ,
               "{\"sharedKeys\":\"temp_high,interval_ms,fw_title,fw_version,"
               "fw_checksum,fw_checksum_algorithm,fw_size\"}");
  coreiot_publish_state();
}

void coreiot_begin() {
  mqtt.setServer(COREIOT_HOST, COREIOT_MQTT_PORT);
  mqtt.setCallback(on_message);
  mqtt.setBufferSize(1024);
  mqtt.setKeepAlive(30);
  // V-04 / B-10: mặc định connect TCP chờ 3 s và chờ CONNACK tới 15 s, trong lúc đó loop()
  // đứng yên (không nhận ESP-NOW, không phục vụ web). Rút ngắn còn 1.5 s + 3 s.
  net.setConnectionTimeout(MQTT_CONN_TIMEOUT_MS);
  mqtt.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);
}

void coreiot_loop() {
  // Kết nối lại có backoff: 5 -> 10 -> 20 -> 40 -> 60 s (tối đa), về 5 s khi kết nối được.
  // Mỗi lần thử có thể chặn loop() tới ~4.5 s, nên khi mất WAN lâu thì thử thưa dần.
  static uint32_t next_try_ms = 0;
  static uint32_t backoff_ms = MQTT_BACKOFF_MIN_MS;

  if (!mqtt.connected()) {
    if (app.mqtt_connected) {
      app.mqtt_connected = false;
      Serial.println("[MQTT] mất kết nối");
      next_try_ms = millis();          // thử lại ngay một lần
      backoff_ms = MQTT_BACKOFF_MIN_MS;
    }
    if (WiFi.status() == WL_CONNECTED && (int32_t)(millis() - next_try_ms) >= 0) {
      uint32_t t0 = millis();
      // K-03: tra DNS không bị setConnectionTimeout giới hạn (lwIP thử lại vài lần, có thể chặn
      // nhiều giây khi mất WAN). Nhớ IP sau lần tra thành công, các lần thử sau nối thẳng IP;
      // chỉ tra lại sau MQTT_DNS_RETRY_FAILS lần nối IP thất bại liên tiếp (phòng server đổi IP).
      static IPAddress broker_ip;
      static bool broker_ip_ok = false;
      static uint8_t ip_fails = 0;
      bool ok = false;
      if (!broker_ip_ok) {
        IPAddress ip;
        if (WiFi.hostByName(COREIOT_HOST, ip) == 1 && ip != IPAddress((uint32_t)0)) {
          broker_ip = ip;
          broker_ip_ok = true;
          ip_fails = 0;
          mqtt.setServer(broker_ip, COREIOT_MQTT_PORT);
          Serial.printf("[MQTT] %s = %s\n", COREIOT_HOST, broker_ip.toString().c_str());
        } else {
          Serial.printf("[MQTT] không tra được DNS %s\n", COREIOT_HOST);
        }
      }
      if (broker_ip_ok) {
        String client_id = "gh-hub-" + WiFi.macAddress();
        ok = mqtt.connect(client_id.c_str(), COREIOT_TOKEN, nullptr);
        if (!ok && ++ip_fails >= MQTT_DNS_RETRY_FAILS) broker_ip_ok = false;
      }
      if (ok) {
        app.mqtt_connected = true;
        backoff_ms = MQTT_BACKOFF_MIN_MS;
        ip_fails = 0;
        Serial.println("[MQTT] connected to CoreIOT");
        on_connected();
      } else {
        next_try_ms = millis() + backoff_ms;
        Serial.printf("[MQTT] connect failed rc=%d sau %lu ms, thử lại sau %lu s\n", mqtt.state(),
                      (unsigned long)(millis() - t0), (unsigned long)(backoff_ms / 1000));
        backoff_ms = min(backoff_ms * 2, (uint32_t)MQTT_BACKOFF_MAX_MS);
      }
    }
    return;
  }
  mqtt.loop();
  if (telemetry_pending && millis() - last_telemetry_ms >= TELEMETRY_MIN_MS) coreiot_publish_telemetry();
}

// Gói số đo. Gửi sau mỗi gói DATA (giới hạn 1 gói / TELEMETRY_MIN_MS) và heartbeat 30 s khi
// sensor offline (C2).
void coreiot_publish_telemetry() {
  if (millis() - last_telemetry_ms < TELEMETRY_MIN_MS) {
    telemetry_pending = true;   // gửi bù ở coreiot_loop()
    return;
  }
  telemetry_pending = false;
  last_telemetry_ms = millis();

  JsonDocument doc;
  doc["sensor_online"] = app.sensor_online;
  if (app.sensor_online) {
    if (app.sensor_ok && !isnan(app.temperature)) {
      doc["temperature"] = serialized(String(app.temperature, 1));
      doc["humidity"] = serialized(String(app.humidity, 1));
    }
    doc["light"] = app.light;
    doc["sensor_ok"] = app.sensor_ok;
    // C5: để đo độ trễ / mất gói đầu-cuối
    doc["seq"] = app.last_seq;
    doc["sensor_uptime_s"] = app.sensor_uptime_s;
    doc["ai_state"] = app.ai_label;
    doc["ai_class"] = app.ai_class;
    doc["ai_conf"] = serialized(String(app.ai_conf, 2));
    doc["ai_infer_us"] = app.ai_infer_us;
  } else {
    // C2 (B-13): sensor offline -> không gửi lại số đo cũ; AI chưa biết
    doc["ai_state"] = "unknown";
    doc["ai_class"] = -1;
    doc["ai_conf"] = serialized("0.00");
  }
  doc["fan"] = app.fan_on;
  // C1: RuleChain chỉ thấy key của message hiện tại, nên gói số đo phải mang fan_auto và temp_high
  doc["fan_auto"] = app.fan_auto;
  doc["temp_high"] = app.temp_high;
  uint32_t total = app.rx_count + app.lost_count;
  doc["espnow_rx"] = app.rx_count;
  doc["espnow_lost"] = app.lost_count;
  doc["espnow_loss_pct"] = serialized(String(total ? 100.0f * app.lost_count / total : 0.0f, 2));
  doc["espnow_rssi"] = app.rssi_espnow;
  doc["espnow_retries"] = app.last_retries;
  doc["wifi_rssi"] = WiFi.RSSI();
  doc["heap"] = ESP.getFreeHeap();

  // Log kích thước mỗi khi đạt mức lớn nhất mới (kiểm còn dư so với MQTT_JSON_BUF, B-18)
  static size_t max_size = 0;
  size_t size = measureJson(doc);
  if (size > max_size) {
    max_size = size;
    Serial.printf("[MQTT] gói số đo %u B (lớn nhất từ lúc boot, giới hạn %u B)\n", (unsigned)size,
                  (unsigned)(MQTT_JSON_BUF - 1));
  }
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

// state phải là một trong DOWNLOADING, DOWNLOADED, VERIFIED, UPDATING, UPDATED, FAILED (C4)
void coreiot_publish_fw_state(const char *state, const char *error) {
  app.fw_state = state;
  JsonDocument doc;
  doc["fw_state"] = state;
  if (error) doc["fw_error"] = error;
  publish_json(TOPIC_TELEMETRY, doc);
  mqtt.loop();   // đẩy gói đi ngay, OTA sắp chặn loop()
  Serial.printf("[OTA] state=%s %s\n", state, error ? error : "");
}

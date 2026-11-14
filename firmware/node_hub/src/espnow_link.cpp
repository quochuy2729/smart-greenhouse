// ESP-NOW phía hub (T06).
// Callback nhận chạy trong task Wi-Fi nên chỉ copy gói vào hàng đợi FreeRTOS;
// loop() lấy ra xử lý, nhờ vậy AppState chỉ bị sửa ở một luồng.
//
// Chỉ nhận DATA từ đúng một node cảm biến (FW-10): MAC đã gửi HELLO, hoặc MAC đầu tiên gửi
// DATA kể từ lúc hub boot (sensor dùng lại kênh đã lưu nên có thể không HELLO), và
// hdr.node_id == SENSOR_NODE_ID. Gói từ MAC khác bị bỏ và đếm vào app.foreign_count.
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "config.h"
#include "gh_proto.h"
#include "app.h"
#include "modules.h"

struct RxItem {
  uint8_t mac[6];
  int8_t rssi;
  uint8_t len;
  uint32_t rx_ms;     // millis() lúc callback nhận gói (C3: thời điểm hub nhận)
  uint8_t data[64];
};

static QueueHandle_t rx_queue;
static uint8_t sensor_mac[6];
static bool sensor_known = false;

static volatile uint32_t bad_version_count = 0;   // gói "GH" nhưng khác GH_VERSION (ghi trong callback)
static uint32_t last_config_ms = 0;
static bool config_ever_sent = false;

static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len <= 0 || len > 64) return;
  if (!gh_header_valid(data, len)) {
    if (len >= (int)sizeof(GhHeader) && ((const GhHeader *)data)->magic == GH_MAGIC)
      bad_version_count = bad_version_count + 1;   // chỉ task Wi-Fi ghi biến này
    return;
  }
  RxItem item;
  memcpy(item.mac, info->src_addr, 6);
  item.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  item.len = len;
  item.rx_ms = millis();
  memcpy(item.data, data, len);
  xQueueSend(rx_queue, &item, 0);   // đầy thì bỏ gói, không chặn task Wi-Fi
}

static void ensure_peer(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;            // 0 = kênh hiện tại của interface (kênh router)
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;        // mã hóa PMK/LMK: tùy chọn, làm sau (HELLO broadcast không mã hóa được)
  esp_now_add_peer(&peer);
}

static void set_sensor(const uint8_t *mac, const char *how) {
  bool changed = !sensor_known || memcmp(sensor_mac, mac, 6) != 0;
  memcpy(sensor_mac, mac, 6);
  sensor_known = true;
  ensure_peer(mac);
  if (changed)
    Serial.printf("[ESPNOW] node cảm biến = %02X:%02X:%02X:%02X:%02X:%02X (%s)\n", mac[0], mac[1], mac[2],
                  mac[3], mac[4], mac[5], how);
}

// Bỏ gói lạ, log tối đa 1 lần / 10 s để không làm ngập Serial
static void drop_foreign(const RxItem &it, uint8_t node_id) {
  static uint32_t last_log_ms = 0;
  static bool logged = false;
  app.foreign_count++;
  if (!logged || it.rx_ms - last_log_ms >= 10000) {
    logged = true;
    last_log_ms = it.rx_ms;
    Serial.printf("[ESPNOW] bỏ gói từ MAC lạ %02X:%02X:%02X:%02X:%02X:%02X node_id=%u (tổng %lu gói)\n",
                  it.mac[0], it.mac[1], it.mac[2], it.mac[3], it.mac[4], it.mac[5], node_id,
                  (unsigned long)app.foreign_count);
  }
}

void espnow_begin() {
  rx_queue = xQueueCreate(16, sizeof(RxItem));
  if (esp_now_init() != ESP_OK) {
    Serial.println("[ESPNOW] init failed");
    return;
  }
  esp_now_register_recv_cb(on_recv);
  Serial.printf("[ESPNOW] ready on channel %d\n", (int)WiFi.channel());
}

void espnow_send_config(uint32_t interval_ms) {
  if (!sensor_known) {
    // B-12: chưa biết sensor thì chưa gửi được; gói DATA đầu tiên báo chu kỳ lệch sẽ kích hoạt gửi lại
    Serial.printf("[ESPNOW] chưa biết node cảm biến, CONFIG interval=%lu sẽ gửi khi có gói DATA\n",
                  (unsigned long)interval_ms);
    return;
  }
  GhConfig cfg;
  gh_fill_header(cfg.hdr, GH_MSG_CONFIG, 0);
  cfg.interval_ms = interval_ms;
  esp_err_t err = esp_now_send(sensor_mac, (const uint8_t *)&cfg, sizeof(cfg));
  last_config_ms = millis();
  config_ever_sent = true;
  Serial.printf("[ESPNOW] send CONFIG interval=%lu -> %s\n", (unsigned long)interval_ms,
                err == ESP_OK ? "queued" : esp_err_to_name(err));
}

static void handle_hello(const RxItem &it) {
  const GhHeader *h = (const GhHeader *)it.data;
  if (h->node_id != SENSOR_NODE_ID) {
    drop_foreign(it, h->node_id);
    return;
  }
  ensure_peer(it.mac);
  GhHelloAck ack;
  gh_fill_header(ack.hdr, GH_MSG_HELLO_ACK, 0);
  ack.channel = WiFi.channel();
  ack.interval_ms = app.interval_ms;
  esp_now_send(it.mac, (const uint8_t *)&ack, sizeof(ack));
  set_sensor(it.mac, "HELLO");
  Serial.printf("[ESPNOW] HELLO from %02X:%02X:%02X:%02X:%02X:%02X -> ACK ch=%u\n", it.mac[0],
                it.mac[1], it.mac[2], it.mac[3], it.mac[4], it.mac[5], ack.channel);
}

static void handle_data(const RxItem &it) {
  if (it.len < sizeof(GhData)) return;
  GhData d;
  memcpy(&d, it.data, sizeof(d));

  // FW-10: đã biết sensor thì KHÔNG đổi sensor_mac theo gói DATA nữa
  if (d.hdr.node_id != SENSOR_NODE_ID || (sensor_known && memcmp(sensor_mac, it.mac, 6) != 0)) {
    drop_foreign(it, d.hdr.node_id);
    return;
  }
  if (!sensor_known) set_sensor(it.mac, "gói DATA đầu tiên từ lúc boot");

  // Tính mất gói theo số thứ tự. seq nhỏ hơn trước = node khởi động lại -> bỏ qua khoảng hở.
  if (app.rx_count > 0 && d.seq > app.last_seq + 1) app.lost_count += d.seq - app.last_seq - 1;
  if (d.seq == app.last_seq && app.rx_count > 0) return;   // gói trùng (gửi lại sau khi ACK bị mất)
  app.last_seq = d.seq;
  app.rx_count++;

  app.sensor_ok = d.sensor_ok;
  if (d.sensor_ok) {
    app.temperature = d.temperature;
    app.humidity = d.humidity;
  }
  app.light = d.light;
  app.last_retries = d.retries;
  app.rssi_espnow = it.rssi;
  app.last_rx_ms = it.rx_ms;
  app.sensor_uptime_s = d.uptime_s;     // C5
  app.sensor_interval_ms = d.interval_ms;
  app.sensor_online = true;

  // FW-11 (B-12): CONFIG không có ACK; sensor báo chu kỳ lệch thì gửi lại, tối đa 1 lần / 10 s
  if (d.interval_ms != app.interval_ms && (!config_ever_sent || it.rx_ms - last_config_ms >= CONFIG_RESEND_MS)) {
    Serial.printf("[ESPNOW] sensor dùng interval=%lu, hub muốn %lu -> gửi lại CONFIG\n",
                  (unsigned long)d.interval_ms, (unsigned long)app.interval_ms);
    espnow_send_config(app.interval_ms);
  }

  Serial.printf("[ESPNOW] seq=%lu T=%.1f H=%.1f L=%u rssi=%d lost=%lu/%lu\n", (unsigned long)d.seq,
                d.temperature, d.humidity, d.light, it.rssi, (unsigned long)app.lost_count,
                (unsigned long)(app.rx_count + app.lost_count));
  // Dòng CSV cho tools/collect.py (T05). Chỉ in khi DHT20 đọc được: mẫu lỗi (T=H=0) không được
  // lọt vào dữ liệu train, và TinyML cũng bỏ qua mẫu lỗi, nên hai bên thấy cùng một chuỗi (C3).
  if (d.sensor_ok) Serial.printf("CSV,%.2f,%.2f,%u\n", d.temperature, d.humidity, d.light);
}

bool espnow_poll() {
  static uint32_t bad_version_logged = 0;
  uint32_t bad = bad_version_count;
  if (bad != bad_version_logged && (bad - bad_version_logged >= 10 || bad_version_logged == 0)) {
    bad_version_logged = bad;
    Serial.printf("[ESPNOW] %lu gói sai phiên bản giao thức (hub v%d): nạp lại firmware cả hai node\n",
                  (unsigned long)bad, GH_VERSION);
  }

  RxItem it;
  while (xQueueReceive(rx_queue, &it, 0) == pdTRUE) {
    const GhHeader *h = (const GhHeader *)it.data;
    if (h->type == GH_MSG_HELLO) {
      handle_hello(it);
    } else if (h->type == GH_MSG_DATA) {
      uint32_t before = app.rx_count;
      handle_data(it);
      // C3: trả về ngay sau mỗi gói DATA mới để loop() chạy TinyML cho TỪNG gói
      if (app.rx_count != before) return true;
    }
  }
  return false;
}

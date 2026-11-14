// ESP-NOW phía hub (T06).
// Callback nhận chạy trong task Wi-Fi nên chỉ copy gói vào hàng đợi FreeRTOS;
// loop() lấy ra xử lý, nhờ vậy AppState chỉ bị sửa ở một luồng.
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "gh_proto.h"
#include "app.h"
#include "modules.h"

struct RxItem {
  uint8_t mac[6];
  int8_t rssi;
  uint8_t len;
  uint8_t data[64];
};

static QueueHandle_t rx_queue;
static uint8_t sensor_mac[6];
static bool sensor_known = false;

static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len <= 0 || len > 64 || !gh_header_valid(data, len)) return;
  RxItem item;
  memcpy(item.mac, info->src_addr, 6);
  item.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  item.len = len;
  memcpy(item.data, data, len);
  xQueueSend(rx_queue, &item, 0);   // đầy thì bỏ gói, không chặn task Wi-Fi
}

static void ensure_peer(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;            // 0 = kênh hiện tại của interface (kênh router)
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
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
  if (!sensor_known) return;
  GhConfig cfg;
  gh_fill_header(cfg.hdr, GH_MSG_CONFIG, 0);
  cfg.interval_ms = interval_ms;
  esp_err_t err = esp_now_send(sensor_mac, (const uint8_t *)&cfg, sizeof(cfg));
  Serial.printf("[ESPNOW] send CONFIG interval=%lu -> %s\n", (unsigned long)interval_ms,
                err == ESP_OK ? "queued" : esp_err_to_name(err));
}

static void handle_hello(const RxItem &it) {
  ensure_peer(it.mac);
  GhHelloAck ack;
  gh_fill_header(ack.hdr, GH_MSG_HELLO_ACK, 0);
  ack.channel = WiFi.channel();
  ack.interval_ms = app.interval_ms;
  esp_now_send(it.mac, (const uint8_t *)&ack, sizeof(ack));
  memcpy(sensor_mac, it.mac, 6);
  sensor_known = true;
  Serial.printf("[ESPNOW] HELLO from %02X:%02X:%02X:%02X:%02X:%02X -> ACK ch=%u\n", it.mac[0],
                it.mac[1], it.mac[2], it.mac[3], it.mac[4], it.mac[5], ack.channel);
}

static void handle_data(const RxItem &it) {
  if (it.len < sizeof(GhData)) return;
  GhData d;
  memcpy(&d, it.data, sizeof(d));

  if (!sensor_known || memcmp(sensor_mac, it.mac, 6) != 0) {
    memcpy(sensor_mac, it.mac, 6);
    sensor_known = true;
    ensure_peer(it.mac);
  }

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
  app.last_rx_ms = millis();
  app.sensor_online = true;

  Serial.printf("[ESPNOW] seq=%lu T=%.1f H=%.1f L=%u rssi=%d lost=%lu/%lu\n", (unsigned long)d.seq,
                d.temperature, d.humidity, d.light, it.rssi, (unsigned long)app.lost_count,
                (unsigned long)(app.rx_count + app.lost_count));
  // Dòng CSV cho tools/collect.py (T05)
  Serial.printf("CSV,%.2f,%.2f,%u\n", d.temperature, d.humidity, d.light);
}

bool espnow_poll() {
  bool got_data = false;
  RxItem it;
  while (xQueueReceive(rx_queue, &it, 0) == pdTRUE) {
    const GhHeader *h = (const GhHeader *)it.data;
    if (h->type == GH_MSG_HELLO) handle_hello(it);
    else if (h->type == GH_MSG_DATA) {
      uint32_t before = app.rx_count;
      handle_data(it);
      if (app.rx_count != before) got_data = true;
    }
  }
  return got_data;
}

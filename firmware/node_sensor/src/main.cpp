// Node cảm biến (T06 – ESP-NOW): đọc DHT20 (I2C) và PIR,
// gửi về hub qua ESP-NOW. Không dùng Wi-Fi router.
//
// Cơ chế:
//  1. Dò kênh: gửi HELLO broadcast lần lượt trên kênh 1..13, hub trả HELLO_ACK
//     (hub phải ở đúng kênh Wi-Fi của router nên sensor phải đi tìm).
//  2. Gửi DATA unicast tới hub. ESP-NOW unicast có ACK ở tầng MAC; nếu thất bại
//     thì gửi lại tối đa SEND_RETRIES lần.
//  3. Nhiều chu kỳ liên tiếp thất bại -> hub có thể đã đổi kênh -> dò lại.
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include "DHT20.h"
#include "gh_proto.h"
#include "config.h"

static DHT20 dht20;
static Preferences prefs;

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static uint8_t hub_mac[6];
static uint8_t hub_channel = 0;        // 0 = chưa tìm thấy hub
static uint32_t interval_ms = DEFAULT_INTERVAL_MS;

static volatile bool hello_acked = false;
static volatile bool send_done = false;
static volatile bool send_ok = false;
static volatile uint32_t pending_interval = 0;   // cấu hình mới từ hub
static uint8_t ack_mac[6];
static uint8_t ack_channel;

static uint32_t seq = 0;
static uint8_t last_retries = 0;
static uint8_t fail_cycles = 0;
static bool motion_latched = false;     // giữ lại chuyển động xảy ra giữa hai lần gửi

// ---------------- Callback ESP-NOW (chạy trong task Wi-Fi, chỉ đặt cờ) ----------------
static void on_sent(const esp_now_send_info_t *, esp_now_send_status_t status) {
  send_ok = (status == ESP_NOW_SEND_SUCCESS);
  send_done = true;
}

static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (!gh_header_valid(data, len)) return;
  const GhHeader *h = (const GhHeader *)data;
  if (h->type == GH_MSG_HELLO_ACK && len >= (int)sizeof(GhHelloAck)) {
    const GhHelloAck *a = (const GhHelloAck *)data;
    memcpy(ack_mac, info->src_addr, 6);
    ack_channel = a->channel;
    if (a->interval_ms) pending_interval = a->interval_ms;
    hello_acked = true;
  } else if (h->type == GH_MSG_CONFIG && len >= (int)sizeof(GhConfig)) {
    pending_interval = ((const GhConfig *)data)->interval_ms;
  }
}

// ---------------- Tiện ích ----------------
static bool add_peer(const uint8_t *mac, uint8_t channel) {
  if (esp_now_is_peer_exist(mac)) esp_now_del_peer(mac);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = channel;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  return esp_now_add_peer(&peer) == ESP_OK;
}

static bool send_wait(const uint8_t *mac, const void *buf, size_t len) {
  send_done = false;
  if (esp_now_send(mac, (const uint8_t *)buf, len) != ESP_OK) return false;
  uint32_t t0 = millis();
  while (!send_done && millis() - t0 < SEND_TIMEOUT_MS) delay(1);
  return send_done && send_ok;
}

static void set_channel(uint8_t ch) {
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
}

static void apply_interval(uint32_t v) {
  v = constrain(v, (uint32_t)MIN_INTERVAL_MS, (uint32_t)MAX_INTERVAL_MS);
  if (v == interval_ms) return;
  interval_ms = v;
  prefs.putUInt("interval", interval_ms);
  Serial.printf("[CFG] interval = %lu ms\n", (unsigned long)interval_ms);
}

// Dò hub trên kênh 1..13. Trả về true khi tìm thấy.
static bool scan_for_hub() {
  GhHello hello;
  gh_fill_header(hello.hdr, GH_MSG_HELLO, NODE_ID);
  for (uint8_t ch = 1; ch <= 13; ch++) {
    set_channel(ch);
    add_peer(BROADCAST, ch);
    hello_acked = false;
    esp_now_send(BROADCAST, (const uint8_t *)&hello, sizeof(hello));
    uint32_t t0 = millis();
    while (!hello_acked && millis() - t0 < HELLO_WAIT_MS) delay(2);
    if (hello_acked) {
      memcpy(hub_mac, ack_mac, 6);
      hub_channel = ack_channel ? ack_channel : ch;
      set_channel(hub_channel);
      add_peer(hub_mac, hub_channel);
      prefs.putUChar("ch", hub_channel);
      prefs.putBytes("mac", hub_mac, 6);
      Serial.printf("[SCAN] hub %02X:%02X:%02X:%02X:%02X:%02X ch=%u\n", hub_mac[0], hub_mac[1],
                    hub_mac[2], hub_mac[3], hub_mac[4], hub_mac[5], hub_channel);
      return true;
    }
  }
  hub_channel = 0;
  return false;
}

static void poll_pir() {
  if (millis() < PIR_WARMUP_MS) return;
  if (digitalRead(PIR_PIN) || digitalRead(PIR_PIN2)) motion_latched = true;
}

static bool read_dht20(float &t, float &h) {
  if (dht20.requestData() != 0) return false;
  delay(80);
  uint32_t t0 = millis();
  while (dht20.isMeasuring()) {
    if (millis() - t0 > 100) return false;
    delay(5);
  }
  if (dht20.readData() < 0 || dht20.convert() != DHT20_OK) return false;
  t = dht20.getTemperature();
  h = dht20.getHumidity();
  return !isnan(t) && !isnan(h);
}

// ---------------- Arduino ----------------
void setup() {
  Serial.begin(115200);
  // USB CDC: cắm máy tính mà không mở Serial Monitor thì mỗi lần in chờ tới 2 s (20 x 100 ms),
  // làm nghẽn loop(). Đặt 0 để bỏ log thừa thay vì chờ.
  Serial.setTxTimeoutMs(0);
  pinMode(LED_PIN, OUTPUT);
  pinMode(PIR_PIN, INPUT_PULLDOWN);
  pinMode(PIR_PIN2, INPUT_PULLDOWN);
  Wire.begin(I2C_SDA, I2C_SCL);
  dht20.begin();

  prefs.begin("ghsensor", false);
  interval_ms = prefs.getUInt("interval", DEFAULT_INTERVAL_MS);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  if (esp_now_init() != ESP_OK) {
    Serial.println("[ERR] esp_now_init failed, restarting");
    delay(1000);
    ESP.restart();
  }
  esp_now_register_send_cb(on_sent);
  esp_now_register_recv_cb(on_recv);

  // Thử lại hub đã lưu trước khi dò toàn bộ kênh
  hub_channel = prefs.getUChar("ch", 0);
  if (hub_channel && prefs.getBytes("mac", hub_mac, 6) == 6) {
    set_channel(hub_channel);
    add_peer(hub_mac, hub_channel);
    Serial.printf("[BOOT] dùng hub đã lưu, ch=%u\n", hub_channel);
  }
  Serial.printf("[BOOT] node_sensor id=%d MAC=%s\n", NODE_ID, WiFi.macAddress().c_str());
}

void loop() {
  static uint32_t last = 0;

  if (pending_interval) {
    apply_interval(pending_interval);
    pending_interval = 0;
  }

  if (!hub_channel) {
    if (!scan_for_hub()) {
      Serial.println("[SCAN] không thấy hub, thử lại sau 2 s");
      delay(2000);
      return;
    }
  }

  poll_pir();
  if (millis() - last < interval_ms) {
    delay(10);
    return;
  }
  last = millis();

  GhData pkt;
  gh_fill_header(pkt.hdr, GH_MSG_DATA, NODE_ID);
  pkt.seq = ++seq;
  float t = 0, h = 0;
  pkt.sensor_ok = read_dht20(t, h) ? 1 : 0;
  pkt.temperature = t;
  pkt.humidity = h;
  pkt.motion = motion_latched ? 1 : 0;
  pkt.retries = last_retries;
  pkt.uptime_s = millis() / 1000;
  pkt.interval_ms = interval_ms;      // hub so với chu kỳ nó muốn, lệch thì gửi lại CONFIG

  uint8_t attempt = 0;
  bool ok = false;
  while (!ok && attempt <= SEND_RETRIES) {
    if (attempt) delay(20 * attempt);   // backoff tăng dần
    ok = send_wait(hub_mac, &pkt, sizeof(pkt));
    if (!ok) attempt++;
  }
  last_retries = attempt;

  Serial.printf("[DATA] seq=%lu T=%.1f H=%.1f PIR=%u ok=%d retries=%u -> %s\n", (unsigned long)pkt.seq,
                t, h, pkt.motion, pkt.sensor_ok, attempt, ok ? "ACK" : "FAIL");

  if (ok) {
    fail_cycles = 0;
    motion_latched = false;           // gửi hỏng thì giữ lại cho gói sau
    digitalWrite(LED_PIN, HIGH);
    delay(30);
    digitalWrite(LED_PIN, LOW);
  } else if (++fail_cycles >= FAILS_BEFORE_RESCAN) {
    Serial.println("[LINK] mất hub, dò lại kênh");
    fail_cycles = 0;
    hub_channel = 0;
  }
}

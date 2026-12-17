// Trạng thái dùng chung giữa các module của hub.
// Mọi module chạy trong loop() (một luồng), chỉ callback ESP-NOW chạy ở task Wi-Fi
// và nó đẩy gói vào hàng đợi, nên không cần mutex cho AppState.
#ifndef APP_H
#define APP_H

#include <Arduino.h>

struct AppState {
  // Số đo mới nhất từ node cảm biến
  float temperature = NAN;
  float humidity = NAN;
  bool motion = false;              // PIR ở node cảm biến thấy chuyển động trong chu kỳ vừa rồi
  bool sensor_ok = false;
  bool sensor_online = false;
  uint32_t last_rx_ms = 0;          // millis() lúc hub NHẬN gói DATA mới nhất (ghi trong callback ESP-NOW)
  uint32_t last_seen_ms = 0;        // millis() lúc loop() XỬ LÝ gói mới nhất; dùng cho timeout online/offline
                                    // (gói nằm trong hàng đợi lâu thì last_rx_ms cũ, gây báo offline giả)
  uint32_t sensor_uptime_s = 0;     // uptime của node cảm biến trong gói DATA mới nhất
  uint32_t sensor_interval_ms = 0;  // chu kỳ đo node cảm biến đang dùng, lấy từ gói DATA

  // Thống kê ESP-NOW
  uint32_t rx_count = 0;
  uint32_t lost_count = 0;
  uint32_t last_seq = 0;            // seq của gói DATA mới nhất, gửi lên CoreIOT là "seq"
  uint8_t last_retries = 0;
  int8_t rssi_espnow = 0;
  uint32_t foreign_count = 0;       // số gói bị bỏ vì đến từ MAC/node lạ

  // AI
  int ai_class = -1;
  float ai_conf = 0;
  const char *ai_label = "unknown";
  uint32_t ai_infer_us = 0;

  // Điều khiển
  bool fan_on = false;
  bool fan_auto = true;             // nguồn sự thật là thiết bị (NVS)
  float temp_high = 32.0f;          // nguồn sự thật là shared attribute, đây là bản cache
  uint32_t interval_ms = 5000;
  // Luôn là một chuỗi literal trong whitelist (boot, web, coreiot, rulechain,
  // assistant, local-fallback). Chỉ được gán qua fan_set() -> fan_source_normalize().
  const char *fan_source = "boot";

  // Kết nối
  bool mqtt_connected = false;
  String fw_state = "";             // fw_state OTA gửi gần nhất, rỗng = chưa gửi lần nào
};

extern AppState app;

// Đổi trạng thái quạt (một điểm duy nhất để mọi nguồn lệnh đi qua)
void fan_set(bool on, const char *source);
// Quy source về chuỗi literal trong whitelist; giá trị lạ -> "coreiot"
const char *fan_source_normalize(const char *source);
// Đổi chu kỳ đo -> gửi cấu hình xuống node cảm biến
void interval_set(uint32_t ms);
// Thời gian không có gói DATA thì coi node cảm biến offline
uint32_t sensor_timeout_ms();
// Lưu fan_auto, temp_high vào NVS
void settings_save();

#endif

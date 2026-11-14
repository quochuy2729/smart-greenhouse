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
  uint16_t light = 0;
  bool sensor_ok = false;
  bool sensor_online = false;
  uint32_t last_rx_ms = 0;

  // Thống kê ESP-NOW
  uint32_t rx_count = 0;
  uint32_t lost_count = 0;
  uint32_t last_seq = 0;
  uint8_t last_retries = 0;
  int8_t rssi_espnow = 0;

  // AI
  int ai_class = -1;
  float ai_conf = 0;
  const char *ai_label = "unknown";
  uint32_t ai_infer_us = 0;

  // Điều khiển
  bool fan_on = false;
  bool fan_auto = true;
  float temp_high = 32.0f;
  uint32_t interval_ms = 5000;
  const char *fan_source = "boot";   // ai/rule/web/coreiot... để ghi log

  // Kết nối
  bool mqtt_connected = false;
  String fw_state = "IDLE";
};

extern AppState app;

// Đổi trạng thái quạt (một điểm duy nhất để mọi nguồn lệnh đi qua)
void fan_set(bool on, const char *source);
// Đổi chu kỳ đo -> gửi cấu hình xuống node cảm biến
void interval_set(uint32_t ms);
// Lưu fan_auto, temp_high vào NVS
void settings_save();

#endif

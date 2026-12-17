#ifndef CONFIG_H
#define CONFIG_H

// ---- Phiên bản firmware: đổi mỗi lần build bản OTA mới ----
#define FW_TITLE   "gh_hub"
#define FW_VERSION "1.0.1"

// ---- Chân trên YoloUNO ----
#define I2C_SDA   11
#define I2C_SCL   12
#define LED_PIN   48
#define NEO_PIN   45
#define LCD_ADDR  33
// Quạt ở cổng D4-D3. Cổng này có 2 chân tín hiệu (GPIO 6 và 7), điều khiển cả hai.
#define FAN_PIN   6
#define FAN_PIN2  7
#define FAN_ACTIVE_HIGH 1

// ---- CoreIOT ----
#define COREIOT_HOST "app.coreiot.io"
#define COREIOT_MQTT_PORT 1883
#define COREIOT_HTTP_PORT 80
#define TELEMETRY_MIN_MS 2000      // không gửi nhanh hơn 1 gói / 2 s

// MQTT: timeout ngắn để loop() không bị chặn lâu khi mất WAN
#define MQTT_CONN_TIMEOUT_MS  1500   // connect TCP (mặc định của core là 3000 ms)
#define MQTT_SOCKET_TIMEOUT_S 3      // chờ CONNACK (mặc định PubSubClient là 15 s)
#define MQTT_BACKOFF_MIN_MS   5000   // kết nối lại: 5 -> 10 -> 20 -> 40 -> 60 s
#define MQTT_BACKOFF_MAX_MS   60000
#define MQTT_DNS_RETRY_FAILS  4      // nối IP đã nhớ thất bại 4 lần liên tiếp -> tra DNS lại
#define MQTT_JSON_BUF         768    // payload JSON tối đa (setBufferSize(1024) trừ header + topic)

// ---- Mặc định điều khiển ----
// temp_high, interval_ms: shared attribute ghi đè. fan_auto: chỉ đổi bằng RPC setAuto / web.
#define DEFAULT_TEMP_HIGH   33.5f // bật quạt khi vượt ngưỡng (chế độ auto)
#define FAN_HYSTERESIS      0.0f // vùng trễ khi tắt quạt; 0 = tắt ngay khi T < temp_high
#define AI_CONF_MIN         0.8f   // ngưỡng tin cậy AI của luật quạt đầy đủ (luật một ngưỡng hiện tại không dùng)
#define DEFAULT_INTERVAL_MS 5000   // chu kỳ đo của node cảm biến
// Offline khi quá max(SENSOR_TIMEOUT_MS, 3 * interval_ms + 2000) không có gói
#define SENSOR_TIMEOUT_MS   30000
#define OFFLINE_HEARTBEAT_MS 30000 // sensor offline -> vẫn gửi gói số đo mỗi 30 s

// ---- ESP-NOW ----
#define SENSOR_NODE_ID      1      // chỉ nhận DATA/HELLO có node_id này
#define CONFIG_RESEND_MS    10000  // sensor báo chu kỳ lệch -> gửi lại CONFIG, tối đa 1 lần / 10 s

// ---- OTA rollback ----
#define OTA_STABLE_MS           30000   // MQTT ổn định 30 s -> xác nhận ảnh mới là hợp lệ
#define OTA_ROLLBACK_TIMEOUT_MS 120000  // 120 s từ lúc boot chưa lên được MQTT -> rollback
#define OTA_MAX_RETRIES         3       // lỗi mạng tạm thời: thử lại tối đa 3 lần rồi mới chặn bản đó
#define OTA_RETRY_DELAY_MS      30000   // cách nhau 30 s

#endif

#ifndef CONFIG_H
#define CONFIG_H

// ---- Phiên bản firmware: đổi mỗi lần build bản OTA mới ----
#define FW_TITLE   "gh_hub"
#define FW_VERSION "1.0.0"

// ---- Chân trên YoloUNO ----
#define I2C_SDA   11
#define I2C_SCL   12
#define LED_PIN   48
#define NEO_PIN   45
#define LCD_ADDR  33
// TODO: chân điều khiển relay/quạt, kiểm tra theo module của bạn.
#define FAN_PIN   6
#define FAN_ACTIVE_HIGH 1

// ---- CoreIOT ----
#define COREIOT_HOST "app.coreiot.io"
#define COREIOT_MQTT_PORT 1883
#define COREIOT_HTTP_PORT 80
#define TELEMETRY_MIN_MS 2000      // không gửi nhanh hơn 1 gói / 2 s

// ---- Mặc định điều khiển (có thể đổi bằng shared attribute) ----
#define DEFAULT_TEMP_HIGH   32.0f  // bật quạt khi vượt ngưỡng (chế độ auto)
#define FAN_HYSTERESIS      1.0f   // tắt quạt khi xuống dưới temp_high - 1
#define DEFAULT_INTERVAL_MS 5000   // chu kỳ đo của node cảm biến
#define SENSOR_TIMEOUT_MS   30000  // quá thời gian này không có gói -> báo offline

#endif

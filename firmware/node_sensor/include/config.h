#ifndef CONFIG_H
#define CONFIG_H

// ---- Chân trên YoloUNO (giống LAB2/LAB3) ----
#define I2C_SDA     11
#define I2C_SCL     12
#define LED_PIN     48      // nháy mỗi lần gửi gói thành công

// PIR ở cổng trắng D4-D3. Tín hiệu có thể ra GPIO 6 hoặc 7 tùy module, nên đọc cả hai;
// chân không nối được kéo xuống 0 (INPUT_PULLDOWN) nên không gây nhiễu.
#define PIR_PIN     6
#define PIR_PIN2    7
#define PIR_WARMUP_MS 30000  // PIR báo sai trong lúc khởi động, bỏ qua 30 s đầu

// ---- Node ----
#define NODE_ID              1
#define DEFAULT_INTERVAL_MS  5000
#define MIN_INTERVAL_MS      1000
#define MAX_INTERVAL_MS      60000

// ---- ESP-NOW ----
#define SEND_RETRIES         3     // gửi lại tối đa 3 lần nếu không nhận được ACK MAC
#define SEND_TIMEOUT_MS      100
#define FAILS_BEFORE_RESCAN  3     // 3 chu kỳ liên tiếp thất bại -> dò lại kênh
#define HELLO_WAIT_MS        300   // chờ HELLO_ACK trên mỗi kênh; dò đủ 13 kênh <= 13 x 0.3 = 3.9 s.
                                   // Hub có thể bận tới ~4.5 s khi kết nối MQTT nên dò lại sau 2 s.

#endif

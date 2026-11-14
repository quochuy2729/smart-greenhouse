#ifndef MODULES_H
#define MODULES_H

#include <Arduino.h>

// espnow_link.cpp – nhận dữ liệu từ node cảm biến (T06)
void espnow_begin();
bool espnow_poll();                 // true nếu có gói DATA mới
void espnow_send_config(uint32_t interval_ms);

// coreiot.cpp – MQTT tới CoreIOT (T11, T12, T13)
void coreiot_begin();
void coreiot_loop();
void coreiot_publish_telemetry();
void coreiot_publish_state();       // gửi ngay trạng thái quạt / chế độ khi đổi
void coreiot_publish_fw_state(const char *state, const char *error = nullptr);
void coreiot_publish_current_fw();

// ota.cpp – cập nhật firmware qua CoreIOT (T14)
void ota_on_attributes(const char *title, const char *version, const char *checksum,
                       const char *algo, uint32_t size);
void ota_loop();
void ota_report_boot();

// tinyml.cpp – suy luận trên thiết bị (T04)
void tinyml_add_sample(float t, float h, uint16_t light);
void tinyml_run();
const char *tinyml_model_version();

// web.cpp – web server cục bộ (T07)
void web_begin();
void web_loop();

// display.cpp – LCD + NeoPixel
void display_begin();
void display_update();

#endif

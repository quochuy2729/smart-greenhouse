// OTA firmware qua CoreIOT (T14).
// Quy trình (theo ThingsBoard OTA):
//  1. Upload .bin lên CoreIOT (OTA updates), gán cho device/profile.
//  2. CoreIOT đẩy shared attribute fw_title, fw_version, fw_checksum, fw_size xuống.
//  3. Hub so với FW_VERSION đang chạy; khác thì tải qua HTTP:
//       GET /api/v1/{token}/firmware?title=..&version=..
//  4. Ghi vào phân vùng OTA còn lại, tính SHA-256 trong lúc tải, so với fw_checksum.
//  5. Đúng -> khởi động lại vào bản mới, báo fw_state UPDATED; sai -> FAILED, giữ bản cũ.
// Trạng thái gửi lên dưới dạng telemetry fw_state để widget OTA của CoreIOT hiển thị.
#include <WiFi.h>
#include <HTTPClient.h>
#include <Update.h>
#include <Preferences.h>
#include <mbedtls/sha256.h>
#include "config.h"
#include "secrets.h"
#include "app.h"
#include "modules.h"

static String target_title, target_version, target_checksum, target_algo;
static uint32_t target_size = 0;
static bool ota_requested = false;
static bool boot_reported = false;
static bool boot_was_update = false;

void ota_on_attributes(const char *title, const char *version, const char *checksum, const char *algo,
                       uint32_t size) {
  if (strcmp(title, FW_TITLE) != 0) {
    Serial.printf("[OTA] bỏ qua fw_title=%s (máy này là %s)\n", title, FW_TITLE);
    return;
  }
  if (!strcmp(version, FW_VERSION)) return;   // đang chạy đúng bản này rồi
  target_title = title;
  target_version = version;
  target_checksum = checksum;
  target_algo = algo;
  target_size = size;
  ota_requested = true;
  Serial.printf("[OTA] có bản mới %s %s (%lu B)\n", title, version, (unsigned long)size);
}

static String to_hex(const uint8_t *d, size_t n) {
  static const char *hex = "0123456789abcdef";
  String s;
  s.reserve(n * 2);
  for (size_t i = 0; i < n; i++) {
    s += hex[d[i] >> 4];
    s += hex[d[i] & 0xF];
  }
  return s;
}

static void ota_fail(const char *msg) {
  Update.abort();
  coreiot_publish_fw_state("FAILED", msg);
}

static void ota_perform() {
  coreiot_publish_fw_state("DOWNLOADING");
  uint32_t t0 = millis();

  String url = String("http://") + COREIOT_HOST + ":" + COREIOT_HTTP_PORT + "/api/v1/" + COREIOT_TOKEN +
               "/firmware?title=" + target_title + "&version=" + target_version;
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(url)) return ota_fail("http begin");
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    char msg[32];
    snprintf(msg, sizeof(msg), "http %d", code);
    return ota_fail(msg);
  }

  int len = http.getSize();
  if (len <= 0) len = target_size;
  if (len <= 0 || !Update.begin(len)) {
    http.end();
    return ota_fail("no space / bad size");
  }

  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);

  WiFiClient *stream = http.getStreamPtr();
  uint8_t buf[1024];
  int written = 0;
  uint32_t last_data = millis();
  while (written < len) {
    size_t avail = stream->available();
    if (avail) {
      int n = stream->readBytes(buf, min(avail, sizeof(buf)));
      mbedtls_sha256_update(&sha, buf, n);
      if (Update.write(buf, n) != (size_t)n) {
        mbedtls_sha256_free(&sha);
        http.end();
        return ota_fail("flash write");
      }
      written += n;
      last_data = millis();
    } else if (!stream->connected() || millis() - last_data > 15000) {
      break;
    } else {
      delay(1);
    }
  }
  http.end();

  uint8_t digest[32];
  mbedtls_sha256_finish(&sha, digest);
  mbedtls_sha256_free(&sha);

  if (written != len) return ota_fail("incomplete download");
  coreiot_publish_fw_state("DOWNLOADED");

  if (target_algo.equalsIgnoreCase("SHA256") && target_checksum.length()) {
    String got = to_hex(digest, sizeof(digest));
    if (!got.equalsIgnoreCase(target_checksum)) {
      Serial.printf("[OTA] checksum sai: %s != %s\n", got.c_str(), target_checksum.c_str());
      return ota_fail("checksum mismatch");
    }
  }
  coreiot_publish_fw_state("VERIFIED");

  coreiot_publish_fw_state("UPDATING");
  if (!Update.end(true)) return ota_fail(Update.errorString());

  Preferences p;
  p.begin("ghota", false);
  p.putString("pending", target_version);
  p.end();
  Serial.printf("[OTA] ghi xong %d B trong %lu ms, khởi động lại\n", written, (unsigned long)(millis() - t0));
  delay(500);
  ESP.restart();
}

void ota_report_boot() {
  Preferences p;
  p.begin("ghota", false);
  String pending = p.getString("pending", "");
  if (pending.length()) {
    boot_was_update = (pending == FW_VERSION);
    p.remove("pending");
  }
  p.end();
}

void ota_loop() {
  if (!app.mqtt_connected) return;

  if (!boot_reported) {
    boot_reported = true;
    // Báo phiên bản đang chạy để CoreIOT biết thiết bị đã lên bản mới
    coreiot_publish_fw_state(boot_was_update ? "UPDATED" : "IDLE");
    coreiot_publish_current_fw();
  }

  if (ota_requested) {
    ota_requested = false;
    ota_perform();
  }
}

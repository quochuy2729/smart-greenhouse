// OTA firmware qua CoreIOT (T14).
// Quy trình (theo ThingsBoard OTA):
//  1. Upload gh_hub-<FW_VERSION>.bin lên CoreIOT (OTA updates, checksum SHA-256), gán cho device/profile.
//  2. CoreIOT đẩy shared attribute fw_title, fw_version, fw_checksum, fw_checksum_algorithm, fw_size.
//  3. Hub so với FW_VERSION đang chạy; khác (và không bị chặn) thì tải qua HTTP:
//       GET /api/v1/{token}/firmware?title=..&version=..
//  4. Ghi vào phân vùng OTA còn lại, tính SHA-256 trong lúc tải, so với fw_checksum.
//  5. Đúng -> khởi động lại vào bản mới; sai -> FAILED, giữ bản cũ.
//  6. Bản mới chạy ở trạng thái PENDING_VERIFY: chỉ được xác nhận khi MQTT ổn định 30 s.
//     120 s không lên được MQTT -> rollback về bản cũ (bootloader cũng tự rollback nếu
//     bản mới bị reset trước khi xác nhận, vd. crash).
//
// Trạng thái gửi lên dưới dạng telemetry fw_state (C4):
//   DOWNLOADING, DOWNLOADED, VERIFIED, UPDATING, UPDATED, FAILED (kèm fw_error).
// Boot bình thường KHÔNG gửi fw_state, chỉ gửi current_fw_title / current_fw_version.
//
// NVS namespace "ghota":
//   failed_ver   : bản đã lỗi chắc chắn (hoặc lỗi mạng quá OTA_MAX_RETRIES lần), không tự thử lại.
//                  Gán một bản KHÁC thì xóa chặn (C4).
//   pending      : bản vừa ghi xong, chờ boot vào để kiểm tra.
//   pending_part : nhãn phân vùng đã ghi bản đó (ota_0/ota_1), để phân biệt "lên bản mới
//                  nhưng sai FW_VERSION" với "bị rollback về phân vùng cũ".
#include <WiFi.h>
#include <HTTPClient.h>
#include <Update.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>
#include "config.h"
#include "secrets.h"
#include "app.h"
#include "modules.h"

// Hook weak của Arduino core (esp32-hal-misc.c, initArduino()). Mặc định trả false nên core
// tự gọi esp_ota_mark_app_valid_cancel_rollback() ngay khi boot -> rollback vô tác dụng (B-16).
// Trả true: core bỏ qua bước đó, hub tự xác nhận trong ota_rollback_check().
extern "C" bool verifyRollbackLater() { return true; }

static const char *NVS_NS = "ghota";

static String target_title, target_version, target_checksum, target_algo;
static uint32_t target_size = 0;
static bool ota_requested = false;

static String failed_ver;              // bản bị chặn (bản sao trong RAM của NVS ghota/failed_ver)
static String block_reported;          // bản đã báo FAILED trong lần boot này, để không báo lặp
static bool block_report_pending = false;

enum BootResult { BOOT_NORMAL, BOOT_UPDATED, BOOT_VERSION_MISMATCH, BOOT_ROLLED_BACK };
static BootResult boot_result = BOOT_NORMAL;
static bool boot_reported = false;

// Rollback: ảnh đang chạy là bản OTA mới, chưa được xác nhận
static bool pending_verify = false;
static bool mqtt_ever_connected = false;
static bool mqtt_stable_timing = false;
static uint32_t mqtt_up_since_ms = 0;

static void nvs_put(const char *key, const String &value) {
  Preferences p;
  p.begin(NVS_NS, false);
  if (value.length()) p.putString(key, value);
  else p.remove(key);
  p.end();
}

static void block_version(const String &version) {
  failed_ver = version;
  block_reported = version;   // lỗi vừa báo rồi, không báo thêm "blocked version" cho bản này
  nvs_put("failed_ver", failed_ver);
  Serial.printf("[OTA] chặn bản %s (failed_ver), gán bản khác để thử lại\n", version.c_str());
}

// Gọi trong callback MQTT (apply_shared): chỉ ghi nhận, không publish ở đây.
void ota_on_attributes(const char *title, const char *version, const char *checksum, const char *algo,
                       uint32_t size) {
  if (strcmp(title, FW_TITLE) != 0) {
    Serial.printf("[OTA] bỏ qua fw_title=%s (máy này là %s)\n", title, FW_TITLE);
    return;
  }
  // C4: gán một bản khác bản bị chặn -> xóa chặn
  if (failed_ver.length() && failed_ver != version) {
    Serial.printf("[OTA] fw_version=%s khác bản bị chặn %s -> bỏ chặn\n", version, failed_ver.c_str());
    failed_ver = "";
    block_reported = "";
    nvs_put("failed_ver", "");
  }
  if (!strcmp(version, FW_VERSION)) {   // đang chạy đúng bản này rồi
    ota_requested = false;
    return;
  }
  if (failed_ver == version) {
    // Log và báo một lần cho mỗi bản trong một lần boot (mỗi lần kết nối lại attribute lại về)
    if (block_reported != version) {
      block_reported = version;
      block_report_pending = true;
      Serial.printf("[OTA] bỏ qua %s: bản này đã lỗi trước đó (failed_ver)\n", version);
    }
    ota_requested = false;
    return;
  }
  target_title = title;
  target_version = version;
  target_checksum = checksum;
  target_algo = algo;
  target_size = size;
  ota_requested = true;
  Serial.printf("[OTA] có bản mới %s %s (%lu B, %s)\n", title, version, (unsigned long)size, algo);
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

// Lỗi mạng tạm thời (mất kết nối giữa chừng, HTTP mã âm / 5xx) được thử lại OTA_MAX_RETRIES lần,
// cách nhau OTA_RETRY_DELAY_MS. Hết lượt, hoặc lỗi chắc chắn (checksum, 4xx, flash, thuật toán)
// thì mới chặn target_version để không tải lặp vô hạn (C4). Nhờ vậy Wi-Fi chập chờn lúc demo
// không bắt phải gán bản khác mới thử lại được.
static uint8_t retry_count = 0;
static String retry_version;
static uint32_t retry_at_ms = 0;
static bool retry_scheduled = false;

// msg phải là một chuỗi fw_error cố định của C4.
static void ota_fail(const char *msg, bool transient = false) {
  Update.abort();
  if (retry_version != target_version) {
    retry_version = target_version;
    retry_count = 0;
  }
  if (transient && retry_count < OTA_MAX_RETRIES) {
    retry_count++;
    retry_at_ms = millis() + OTA_RETRY_DELAY_MS;
    retry_scheduled = true;
    Serial.printf("[OTA] lỗi tạm thời (%s), thử lại lần %u/%u sau %lu s\n", msg, retry_count,
                  (unsigned)OTA_MAX_RETRIES, (unsigned long)(OTA_RETRY_DELAY_MS / 1000));
  } else {
    retry_scheduled = false;
    block_version(target_version);
  }
  coreiot_publish_fw_state("FAILED", msg);
}

static void ota_perform() {
  // (C4) Chỉ SHA-256 mới được xác minh. Kiểm TRƯỚC khi tải để không bao giờ tới VERIFIED
  // khi chưa thực sự so checksum.
  if (!target_algo.equalsIgnoreCase("SHA256")) {
    Serial.printf("[OTA] thuật toán checksum %s không hỗ trợ, cần SHA256\n", target_algo.c_str());
    return ota_fail("unsupported checksum algorithm");
  }
  if (target_checksum.length() != 64) {
    Serial.printf("[OTA] fw_checksum không phải SHA-256 hex (%u ký tự)\n", (unsigned)target_checksum.length());
    return ota_fail("checksum mismatch");
  }

  coreiot_publish_fw_state("DOWNLOADING");
  uint32_t t0 = millis();

  String url = String("http://") + COREIOT_HOST + ":" + COREIOT_HTTP_PORT + "/api/v1/" + COREIOT_TOKEN +
               "/firmware?title=" + target_title + "&version=" + target_version;
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(url)) {
    Serial.println("[OTA] http.begin lỗi (URL không hợp lệ)");
    return ota_fail("http 0");   // không có mã HTTP: dùng 0
  }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    char msg[24];
    snprintf(msg, sizeof(msg), "http %d", code);   // mã âm = lỗi kết nối của HTTPClient
    return ota_fail(msg, code < 0 || code >= 500);  // 4xx (sai token/version) là lỗi chắc chắn
  }

  int len = http.getSize();
  if (len <= 0) len = target_size;
  if (len <= 0 || !Update.begin(len)) {
    Serial.printf("[OTA] không bắt đầu ghi được: len=%d, %s\n", len, Update.errorString());
    http.end();
    return ota_fail("incomplete download");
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
        Serial.printf("[OTA] ghi flash lỗi tại %d B: %s\n", written, Update.errorString());
        mbedtls_sha256_free(&sha);
        http.end();
        return ota_fail("incomplete download");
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

  if (written != len) {
    Serial.printf("[OTA] tải thiếu: %d / %d B\n", written, len);
    return ota_fail("incomplete download", true);   // đứt kết nối giữa chừng: thử lại
  }
  coreiot_publish_fw_state("DOWNLOADED");

  String got = to_hex(digest, sizeof(digest));
  if (!got.equalsIgnoreCase(target_checksum)) {
    Serial.printf("[OTA] checksum sai: %s != %s\n", got.c_str(), target_checksum.c_str());
    return ota_fail("checksum mismatch");
  }
  coreiot_publish_fw_state("VERIFIED");

  coreiot_publish_fw_state("UPDATING");
  if (!Update.end(true)) {
    // Update.end() kiểm header ảnh và esp_ota_set_boot_partition() kiểm lại toàn ảnh:
    // ảnh không hợp lệ dù SHA-256 đúng (vd. upload nhầm file) -> coi như sai checksum
    Serial.printf("[OTA] Update.end lỗi: %s\n", Update.errorString());
    return ota_fail("checksum mismatch");
  }

  const esp_partition_t *next = esp_ota_get_boot_partition();
  Preferences p;
  p.begin(NVS_NS, false);
  p.putString("pending", target_version);
  p.putString("pending_part", next ? next->label : "");
  p.end();
  Serial.printf("[OTA] ghi xong %d B vào %s trong %lu ms, khởi động lại\n", written, next ? next->label : "?",
                (unsigned long)(millis() - t0));
  delay(500);
  ESP.restart();
}

// Gọi trong setup(): đọc NVS, xác định lần boot này có phải ngay sau OTA không.
void ota_report_boot() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  pending_verify = running && esp_ota_get_state_partition(running, &st) == ESP_OK &&
                   st == ESP_OTA_IMG_PENDING_VERIFY;

  Preferences p;
  p.begin(NVS_NS, false);
  failed_ver = p.getString("failed_ver", "");
  String pending = p.getString("pending", "");
  String pending_part = p.getString("pending_part", "");
  if (pending.length()) {
    bool on_new_part = !pending_part.length() || (running && pending_part == running->label);
    if (!on_new_part) boot_result = BOOT_ROLLED_BACK;          // đang chạy phân vùng cũ
    else if (pending == FW_VERSION) boot_result = BOOT_UPDATED;
    else boot_result = BOOT_VERSION_MISMATCH;                 // quên tăng FW_VERSION khi build bản OTA
    // Đang chờ xác nhận thì GIỮ pending: nếu bị rollback, bản cũ đọc lại được và báo "rolled back".
    // Xóa khi ảnh được xác nhận (ota_rollback_check) hoặc ngay bây giờ nếu không có rollback.
    if (!pending_verify) {
      p.remove("pending");
      p.remove("pending_part");
    }
  }
  p.end();

  if (boot_result == BOOT_ROLLED_BACK || boot_result == BOOT_VERSION_MISMATCH) block_version(pending);

  Serial.printf("[OTA] boot %s v%s trên %s%s\n", FW_TITLE, FW_VERSION, running ? running->label : "?",
                pending_verify ? " (ảnh mới, chờ xác nhận)" : "");
  if (failed_ver.length()) Serial.printf("[OTA] đang chặn bản %s\n", failed_ver.c_str());
}

// Ảnh mới (PENDING_VERIFY): MQTT ổn định OTA_STABLE_MS -> xác nhận; chưa từng lên MQTT sau
// OTA_ROLLBACK_TIMEOUT_MS kể từ boot -> rollback. Ảnh nạp qua Serial không ở trạng thái này.
static void ota_rollback_check() {
  if (!pending_verify) return;
  uint32_t now = millis();

  if (app.mqtt_connected) {
    mqtt_ever_connected = true;
    if (!mqtt_stable_timing) {
      mqtt_stable_timing = true;
      mqtt_up_since_ms = now;
    }
    if (now - mqtt_up_since_ms < OTA_STABLE_MS) return;

    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    pending_verify = false;
    Preferences p;
    p.begin(NVS_NS, false);
    p.remove("pending");
    p.remove("pending_part");
    p.end();
    Serial.printf("[OTA] MQTT ổn định %lu s -> xác nhận ảnh mới (%s)\n", (unsigned long)(OTA_STABLE_MS / 1000),
                  esp_err_to_name(err));
    if (boot_result == BOOT_UPDATED) coreiot_publish_fw_state("UPDATED");
    return;
  }

  mqtt_stable_timing = false;   // mất kết nối -> đếm lại 30 s từ lần kết nối sau
  if (mqtt_ever_connected || now < OTA_ROLLBACK_TIMEOUT_MS) return;

  if (!esp_ota_check_rollback_is_possible()) {
    // Không còn ảnh hợp lệ nào để quay về: giữ ảnh này
    Serial.println("[OTA] không lên được MQTT nhưng không có ảnh cũ để rollback, giữ bản này");
    esp_ota_mark_app_valid_cancel_rollback();
    pending_verify = false;
    return;
  }
  Serial.printf("[OTA] %lu s không lên được MQTT -> rollback về bản cũ\n",
                (unsigned long)(OTA_ROLLBACK_TIMEOUT_MS / 1000));
  delay(100);
  esp_ota_mark_app_invalid_rollback_and_reboot();   // không trả về nếu thành công
  pending_verify = false;
}

void ota_loop() {
  ota_rollback_check();
  if (!app.mqtt_connected) return;

  if (!boot_reported) {
    boot_reported = true;
    switch (boot_result) {
      case BOOT_UPDATED:
        // Có rollback: chỉ báo UPDATED sau khi ảnh được xác nhận (ota_rollback_check)
        if (!pending_verify) coreiot_publish_fw_state("UPDATED");
        break;
      case BOOT_VERSION_MISMATCH:
        coreiot_publish_fw_state("FAILED", "version mismatch after update");
        break;
      case BOOT_ROLLED_BACK:
        coreiot_publish_fw_state("FAILED", "rolled back");
        break;
      default:
        break;   // C4: boot bình thường không gửi fw_state (không còn IDLE)
    }
    // Báo phiên bản đang chạy để CoreIOT biết thiết bị đang ở bản nào
    coreiot_publish_current_fw();
  }

  if (block_report_pending) {
    block_report_pending = false;
    coreiot_publish_fw_state("FAILED", "blocked version");
  }

  // Ảnh chưa xác nhận thì esp_ota_begin() từ chối (ESP_ERR_OTA_ROLLBACK_INVALID_STATE):
  // giữ yêu cầu lại, tải sau khi ảnh hiện tại được xác nhận.
  // Đến hạn thử lại sau lỗi tạm thời (chỉ khi bản đó chưa bị chặn và vẫn là bản được gán)
  if (retry_scheduled && (int32_t)(millis() - retry_at_ms) >= 0) {
    retry_scheduled = false;
    if (failed_ver != target_version && target_version == retry_version) ota_requested = true;
  }

  if (ota_requested && !pending_verify) {
    ota_requested = false;
    ota_perform();
  }
}

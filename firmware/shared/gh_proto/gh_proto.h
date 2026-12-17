// Gói tin ESP-NOW dùng chung cho node cảm biến và node trung tâm (hub).
// Cả hai firmware include file này, nên đổi cấu trúc ở đây là đổi cho cả hai.
#ifndef GH_PROTO_H
#define GH_PROTO_H

#include <stdint.h>

#define GH_MAGIC   0x4748   // "GH"
// v2: GhData thêm interval_ms. Đổi version thì PHẢI nạp lại cả hub lẫn sensor,
// vì gh_header_valid() bỏ mọi gói khác version.
// v3: thay trường light bằng motion (PIR).
#define GH_VERSION 3

enum GhMsgType : uint8_t {
  GH_MSG_HELLO     = 1,  // sensor -> broadcast: tìm hub trên từng kênh Wi-Fi
  GH_MSG_HELLO_ACK = 2,  // hub -> sensor: "tôi ở kênh này"
  GH_MSG_DATA      = 3,  // sensor -> hub: số đo
  GH_MSG_CONFIG    = 4,  // hub -> sensor: cấu hình (chu kỳ đo)
};

#pragma pack(push, 1)
struct GhHeader {
  uint16_t magic;
  uint8_t  version;
  uint8_t  type;
  uint8_t  node_id;
};

struct GhHello {
  GhHeader hdr;
};

struct GhHelloAck {
  GhHeader hdr;
  uint8_t  channel;
  uint32_t interval_ms;   // chu kỳ đo hiện tại hub muốn sensor dùng
};

struct GhData {
  GhHeader hdr;
  uint32_t seq;           // tăng dần, hub dùng để tính tỉ lệ mất gói
  float    temperature;   // °C
  float    humidity;      // %RH
  uint8_t  motion;        // 1 = PIR thấy chuyển động từ lần gửi thành công trước tới nay
  uint8_t  sensor_ok;     // 1 = DHT20 đọc thành công
  uint8_t  retries;       // số lần gửi lại của gói trước
  uint32_t uptime_s;
  uint32_t interval_ms;   // chu kỳ đo sensor đang dùng; hub thấy lệch thì gửi lại CONFIG (v2)
};

struct GhConfig {
  GhHeader hdr;
  uint32_t interval_ms;
};
#pragma pack(pop)

#ifdef __cplusplus
// Hub chép gói vào RxItem.data[64]; ESP-NOW cho tối đa 250 byte
static_assert(sizeof(GhData) <= 64, "GhData phải <= 64 byte");
#endif

static inline void gh_fill_header(GhHeader &h, GhMsgType type, uint8_t node_id) {
  h.magic = GH_MAGIC;
  h.version = GH_VERSION;
  h.type = type;
  h.node_id = node_id;
}

static inline bool gh_header_valid(const uint8_t *data, int len) {
  if (len < (int)sizeof(GhHeader)) return false;
  const GhHeader *h = (const GhHeader *)data;
  return h->magic == GH_MAGIC && h->version == GH_VERSION;
}

#endif

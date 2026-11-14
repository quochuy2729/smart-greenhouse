// TinyML trên thiết bị (T04): mạng MLP nhỏ phân loại tình trạng vi khí hậu.
// Trọng số được sinh bởi tools/train.py (T05) vào include/model_data.h.
// Đặc trưng phiên bản 2 (hợp đồng C3, đúng thứ tự trong model):
//   temperature, humidity, light  số đo của mẫu hiện tại
//   d_temp, d_hum                 xu hướng theo THỜI GIAN, đơn vị "mỗi phút":
//                                   d_x = (x - x_ref) * 60 / dt_s
//     x_ref : mẫu cách MODEL_WINDOW mẫu về trước, hoặc mẫu đầu chuỗi nếu chưa đủ
//     dt_s  : số giây giữa hai mẫu, theo millis() lúc hub nhận gói
//     d_x = 0 nếu đang ở mẫu đầu chuỗi hoặc dt_s < 1
//   Chuỗi lịch sử reset khi hai mẫu liên tiếp cách nhau hơn MODEL_GAP_RESET_S giây.
// Nhờ chia theo thời gian, đặc trưng không phụ thuộc chu kỳ đo (5 s hay 60 s) (A-11/B-11).
// Phía Python: tools/common.py session_features() phải tính giống hệt.
#include <Arduino.h>
#include "app.h"
#include "modules.h"
#include "model_data.h"

#if !defined(MODEL_FEATURE_SET) || MODEL_FEATURE_SET != 2
#error "model_data.h không dùng đặc trưng phiên bản 2 (C3): chạy lại tools/train.py"
#endif
#ifndef MODEL_GAP_RESET_S
#error "model_data.h thiếu MODEL_GAP_RESET_S (C3): chạy lại tools/train.py"
#endif
#if MODEL_N_CLASSES != 4
#error "Firmware cần đúng 4 lớp normal/hot/dry/humid (B-04): kiểm tra dữ liệu train"
#endif

// Ring buffer MODEL_WINDOW mẫu hợp lệ gần nhất (không gồm mẫu hiện tại)
static float hist_t[MODEL_WINDOW], hist_h[MODEL_WINDOW];
static uint32_t hist_ms[MODEL_WINDOW];
static int hist_count = 0, hist_pos = 0;
static uint32_t prev_ms = 0;          // thời điểm mẫu hợp lệ ngay trước (để phát hiện khoảng hở)
static float feat[MODEL_N_FEATURES];
static bool have_features = false;

const char *tinyml_model_version() { return MODEL_VERSION; }

void tinyml_add_sample(float t, float h, uint16_t light, uint32_t now_ms) {
  // Mẫu lỗi (DHT20 không đọc được) không vào chuỗi; hub cũng không in dòng CSV cho mẫu này
  if (!app.sensor_ok || isnan(t) || isnan(h)) {
    have_features = false;
    return;
  }

  // Khoảng hở quá lớn (sensor mất kết nối, hub mới boot lại...) -> bắt đầu chuỗi mới
  if (hist_count && now_ms - prev_ms > (uint32_t)MODEL_GAP_RESET_S * 1000UL) {
    Serial.printf("[AI] khoảng hở %lu s > %d s -> reset lịch sử đặc trưng\n",
                  (unsigned long)((now_ms - prev_ms) / 1000), (int)MODEL_GAP_RESET_S);
    hist_count = 0;
    hist_pos = 0;
  }

  float d_t = 0, d_h = 0;
  if (hist_count) {
    // Chưa đủ cửa sổ: x_ref là mẫu đầu chuỗi (ô 0); đủ rồi: ô hist_pos là mẫu cách WINDOW mẫu
    int ref = hist_count < MODEL_WINDOW ? 0 : hist_pos;
    float dt_s = (now_ms - hist_ms[ref]) / 1000.0f;
    if (dt_s >= 1.0f) {
      d_t = (t - hist_t[ref]) * 60.0f / dt_s;
      d_h = (h - hist_h[ref]) * 60.0f / dt_s;
    }
  }

  feat[0] = t;
  feat[1] = h;
  feat[2] = light;
  feat[3] = d_t;
  feat[4] = d_h;
  have_features = true;

  hist_t[hist_pos] = t;
  hist_h[hist_pos] = h;
  hist_ms[hist_pos] = now_ms;
  hist_pos = (hist_pos + 1) % MODEL_WINDOW;
  if (hist_count < MODEL_WINDOW) hist_count++;
  prev_ms = now_ms;
}

// Lan truyền thuận: chuẩn hóa -> các lớp Dense (ReLU) -> lớp cuối softmax
static void mlp_forward(const float *x, float *probs) {
  static float a[MODEL_MAX_WIDTH], b[MODEL_MAX_WIDTH];
  for (int i = 0; i < MODEL_N_FEATURES; i++) a[i] = (x[i] - MODEL_MEAN[i]) / MODEL_SCALE[i];

  float *in = a, *out = b;
  for (int l = 0; l < MODEL_N_LAYERS; l++) {
    const int n_in = MODEL_LAYER_IN[l], n_out = MODEL_LAYER_OUT[l];
    const float *W = MODEL_W[l], *B = MODEL_B[l];
    for (int o = 0; o < n_out; o++) {
      float s = B[o];
      for (int i = 0; i < n_in; i++) s += W[o * n_in + i] * in[i];
      out[o] = (l < MODEL_N_LAYERS - 1 && s < 0) ? 0 : s;   // ReLU cho lớp ẩn
    }
    float *tmp = in;
    in = out;
    out = tmp;
  }
  // softmax ổn định số học
  float mx = in[0], sum = 0;
  for (int c = 1; c < MODEL_N_CLASSES; c++) mx = max(mx, in[c]);
  for (int c = 0; c < MODEL_N_CLASSES; c++) sum += (probs[c] = expf(in[c] - mx));
  for (int c = 0; c < MODEL_N_CLASSES; c++) probs[c] /= sum;
}

void tinyml_run() {
  if (!have_features) {
    app.ai_class = -1;
    app.ai_label = "unknown";
    app.ai_conf = 0;
    return;
  }
  float probs[MODEL_N_CLASSES];
  uint32_t t0 = micros();
  mlp_forward(feat, probs);
  app.ai_infer_us = micros() - t0;

  int best = 0;
  for (int c = 1; c < MODEL_N_CLASSES; c++)
    if (probs[c] > probs[best]) best = c;
  app.ai_class = best;
  app.ai_label = MODEL_CLASSES[best];
  app.ai_conf = probs[best];
  Serial.printf("[AI] %s (%.0f%%) dT=%.2f dH=%.2f /phút in %lu us\n", app.ai_label, 100 * app.ai_conf, feat[3],
                feat[4], (unsigned long)app.ai_infer_us);
}

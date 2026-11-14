// TinyML trên thiết bị (T04): mạng MLP nhỏ phân loại tình trạng vi khí hậu.
// Trọng số được sinh bởi tools/train.py (T05) vào include/model_data.h.
// Đặc trưng (đúng thứ tự trong model): temperature, humidity, light,
//   d_temp, d_hum = chênh lệch so với MODEL_WINDOW mẫu trước (xu hướng tăng/giảm).
#include <Arduino.h>
#include "app.h"
#include "modules.h"
#include "model_data.h"

static float hist_t[MODEL_WINDOW], hist_h[MODEL_WINDOW];
static int hist_count = 0, hist_pos = 0;
static float feat[MODEL_N_FEATURES];
static bool have_features = false;

const char *tinyml_model_version() { return MODEL_VERSION; }

void tinyml_add_sample(float t, float h, uint16_t light) {
  if (!app.sensor_ok || isnan(t) || isnan(h)) {
    have_features = false;
    return;
  }
  // Mẫu cũ nhất trong cửa sổ (khi chưa đủ thì lấy mẫu đầu tiên -> delta = 0)
  int oldest = hist_count < MODEL_WINDOW ? 0 : hist_pos;
  float t_old = hist_count ? hist_t[oldest] : t;
  float h_old = hist_count ? hist_h[oldest] : h;

  feat[0] = t;
  feat[1] = h;
  feat[2] = light;
  feat[3] = t - t_old;
  feat[4] = h - h_old;
  have_features = true;

  hist_t[hist_pos] = t;
  hist_h[hist_pos] = h;
  hist_pos = (hist_pos + 1) % MODEL_WINDOW;
  if (hist_count < MODEL_WINDOW) hist_count++;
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
  Serial.printf("[AI] %s (%.0f%%) in %lu us\n", app.ai_label, 100 * app.ai_conf, (unsigned long)app.ai_infer_us);
}

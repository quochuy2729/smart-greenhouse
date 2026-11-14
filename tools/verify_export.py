"""Kiểm tra model_data.h khớp với model Python (bằng chứng "export đúng" cho T05).

  python verify_export.py                                   # header của firmware, dữ liệu data/raw/*.csv
  python verify_export.py --header /tmp/model_data.h --data "/tmp/raw/*.csv"

Các bước:
  1. Đọc header (parse mảng C và #define), kiểm tra hợp đồng: MODEL_FEATURE_SET 2, MODEL_WINDOW,
     MODEL_GAP_RESET_S, thứ tự lớp, số đặc trưng/lớp.
  2. Mô phỏng ĐÚNG logic firmware tinyml.cpp bằng float32:
       - đặc trưng phiên bản 2 (ring buffer lưu cả thời điểm nhận millis(), delta theo phút,
         reset chuỗi khi khoảng hở > MODEL_GAP_RESET_S),
       - chuẩn hóa (x - MODEL_MEAN) / MODEL_SCALE, Dense W[o*n_in+i], ReLU lớp ẩn, softmax.
  3. Train lại đúng như train.py (toàn bộ dữ liệu, cùng siêu tham số và seed; số nơ-ron ẩn lấy từ header),
     so predict_proba của sklearn với firmware mô phỏng.
  4. In số mẫu argmax khác nhau, sai lệch xác suất lớn nhất, sai lệch đặc trưng lớn nhất.

Exit 0 khi khớp hoàn toàn; exit 1 nếu header sai hợp đồng, đặc trưng lệch quá FEAT_TOL hoặc có mẫu argmax khác.
Lưu ý: phải chạy với ĐÚNG tập dữ liệu đã dùng khi train header (train lại phải ra cùng trọng số).
"""
import argparse
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import (CLASSES, FEATURE_SET, FEATURES, GAP_RESET_S, ROOT, SEED, WINDOW, is_synthetic,  # noqa: E402
                    list_files, load_dataset, load_session, make_model)

HEADER = os.path.join(ROOT, "..", "firmware", "node_hub", "include", "model_data.h")
FEAT_TOL = 1e-3   # float32 trên ESP32 so với float64 của Python; lệch thật (sai công thức) lớn hơn nhiều


def parse_header(path):
    txt = open(path, encoding="utf-8").read()
    arrs = {}
    for m in re.finditer(r"static const (float|int) (\w+)\[\] = \{([^}]*)\};", txt):
        typ, name, body = m.groups()
        vals = [v.strip().rstrip("f") for v in body.split(",") if v.strip()]
        arrs[name] = np.array(vals, dtype=np.float32 if typ == "float" else np.int64)
    defs = {k: v.strip('"') for k, v in re.findall(r"#define (\w+) (\S+)", txt)}
    m = re.search(r"MODEL_CLASSES\[\] = \{([^}]*)\}", txt)
    classes = re.findall(r'"([^"]*)"', m.group(1)) if m else []
    return arrs, defs, classes


def check_contract(defs, classes):
    errors = []
    want = {"MODEL_FEATURE_SET": FEATURE_SET, "MODEL_WINDOW": WINDOW, "MODEL_GAP_RESET_S": GAP_RESET_S,
            "MODEL_N_FEATURES": len(FEATURES), "MODEL_N_CLASSES": len(CLASSES)}
    for k, v in want.items():
        if k not in defs:
            errors.append(f"thiếu #define {k} (header cũ? chạy lại train.py)")
        elif int(defs[k]) != v:
            errors.append(f"{k} = {defs[k]}, tools đang dùng {v}")
    if classes != CLASSES:
        errors.append(f"MODEL_CLASSES = {classes}, tools đang dùng {CLASSES}")
    return errors


def fw_forward(arrs, n_layers, x):
    """Mô phỏng mlp_forward() trong tinyml.cpp (float32)."""
    a = (np.asarray(x, dtype=np.float32) - arrs["MODEL_MEAN"]) / arrs["MODEL_SCALE"]
    for layer in range(n_layers):
        n_in, n_out = int(arrs["MODEL_LAYER_IN"][layer]), int(arrs["MODEL_LAYER_OUT"][layer])
        W = arrs[f"MODEL_W{layer}"].reshape(n_out, n_in)   # W[o*n_in+i]
        s = (W @ a + arrs[f"MODEL_B{layer}"]).astype(np.float32)
        a = np.where(s < 0, np.float32(0), s).astype(np.float32) if layer < n_layers - 1 else s
    e = np.exp(a - a.max())
    return e / e.sum()


class FwFeatures:
    """Mô phỏng tinyml_add_sample(t, h, light, now_ms) phiên bản 2 (C3), tính bằng float32."""

    def __init__(self, window=WINDOW, gap_s=GAP_RESET_S):
        self.W = window
        self.gap_ms = gap_s * 1000
        self.ht = np.zeros(window, np.float32)
        self.hh = np.zeros(window, np.float32)
        self.hms = np.zeros(window, np.uint32)
        self.count = 0
        self.pos = 0
        self.last_ms = 0

    def add(self, t, h, light, now_ms):
        f32 = np.float32
        t, h, now_ms = f32(t), f32(h), int(now_ms) & 0xFFFFFFFF
        if self.count and ((now_ms - self.last_ms) & 0xFFFFFFFF) > self.gap_ms:
            self.count = 0      # khoảng hở lớn: reset chuỗi
            self.pos = 0
        d_t = d_h = f32(0)
        if self.count:
            oldest = 0 if self.count < self.W else self.pos
            dt_s = f32((now_ms - int(self.hms[oldest])) & 0xFFFFFFFF) / f32(1000)   # (now-ref)/1000.0f
            if dt_s >= f32(1):
                d_t = f32((t - self.ht[oldest]) * f32(60) / dt_s)
                d_h = f32((h - self.hh[oldest]) * f32(60) / dt_s)
        self.ht[self.pos], self.hh[self.pos], self.hms[self.pos] = t, h, now_ms
        self.pos = (self.pos + 1) % self.W
        self.count = min(self.count + 1, self.W)
        self.last_ms = now_ms
        return [t, h, f32(light), d_t, d_h]


def fw_session_features(rows):
    fw = FwFeatures()
    t0 = rows[0][0] if rows else 0
    return [fw.add(t, h, l, round((ts - t0) * 1000)) for (ts, t, h, l, _) in rows]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--header", default=HEADER, help="model_data.h cần kiểm (mặc định của firmware)")
    ap.add_argument("--data", default=None, help="glob CSV đã dùng khi train (mặc định tools/data/raw/*.csv)")
    args = ap.parse_args()

    fails = []
    arrs, defs, classes = parse_header(args.header)
    print(f"header: {os.path.normpath(args.header)}  version {defs.get('MODEL_VERSION')}  "
          f"feature set {defs.get('MODEL_FEATURE_SET', '?')}")
    errs = check_contract(defs, classes)
    for e in errs:
        print(f"[hợp đồng] LỖI: {e}")
    if errs:
        print("KẾT QUẢ: FAIL (header không theo hợp đồng C3)")
        sys.exit(1)
    n_layers = int(defs["MODEL_N_LAYERS"])
    hidden = tuple(int(v) for v in arrs["MODEL_LAYER_OUT"][:-1])

    files = list_files(args.data)
    if not files:
        raise SystemExit("Không có dữ liệu để kiểm.")
    synth = any(is_synthetic(f) for f in files)
    if synth != str(defs.get("MODEL_VERSION", "")).endswith("-SYNTHETIC"):
        print("[dữ liệu] CẢNH BÁO: header và tập dữ liệu không cùng loại (synthetic/thật). "
              "Train lại phải dùng đúng dữ liệu đã sinh header.")

    # --- 1. Đặc trưng: firmware (float32, millis) so với common.session_features ---
    X, y, groups, files = load_dataset(files=files)
    X_fw = []
    for path in files:
        X_fw += fw_session_features(load_session(path))
    X_fw = np.array(X_fw, dtype=np.float32)
    feat_diff = np.abs(X_fw.astype(np.float64) - X.astype(np.float64)).max(axis=0)
    print(f"[đặc trưng] {len(X)} mẫu, {len(files)} phiên; max |firmware - python| theo cột "
          + ", ".join(f"{n}={d:.2g}" for n, d in zip(FEATURES, feat_diff)))
    print(f"[đặc trưng] max lệch {feat_diff.max():.2g}: "
          f"{'≤' if feat_diff.max() <= 1e-4 else '>'} 1e-4 (tiêu chí FW-5); ngưỡng fail của script {FEAT_TOL:g} "
          "(float32 với dt nhỏ có thể lệch cỡ 1e-4 mà không sai công thức)")
    if feat_diff.max() > FEAT_TOL:
        fails.append(f"đặc trưng lệch {feat_diff.max():.3g} > {FEAT_TOL}")

    # --- 2. Train lại như train.py rồi so với firmware mô phỏng ---
    from sklearn.preprocessing import StandardScaler

    scaler = StandardScaler().fit(X)
    model = make_model(hidden, SEED)
    model.fit(scaler.transform(X), y)
    w_diff = max(float(np.abs(arrs[f"MODEL_W{i}"] - model.coefs_[i].T.ravel()).max()) for i in range(n_layers))
    m_diff = float(np.abs(arrs["MODEL_MEAN"] - scaler.mean_).max())
    print(f"[export] max |header W - coefs_.T| = {w_diff:.2g}, max |MODEL_MEAN - scaler.mean_| = {m_diff:.2g}"
          f"  (nhỏ cỡ 1e-6 => header sinh từ đúng dữ liệu này)")

    p_sk = model.predict_proba(scaler.transform(X))
    p_fw = np.array([fw_forward(arrs, n_layers, x) for x in X])
    p_e2e = np.array([fw_forward(arrs, n_layers, x) for x in X_fw])
    mis = int((p_sk.argmax(1) != p_fw.argmax(1)).sum())
    mis_e2e = int((p_sk.argmax(1) != p_e2e.argmax(1)).sum())
    print(f"[model] max |proba sklearn - firmware| = {np.abs(p_sk - p_fw).max():.3g}; "
          f"argmax khác: {mis} / {len(X)}")
    print(f"[đầu-cuối] đặc trưng firmware + model firmware so với sklearn: argmax khác {mis_e2e} / {len(X)}, "
          f"max |proba| lệch {np.abs(p_sk - p_e2e).max():.3g}")
    if mis:
        fails.append(f"{mis} mẫu argmax khác (model)")
    if mis_e2e:
        fails.append(f"{mis_e2e} mẫu argmax khác (đầu-cuối)")

    # --- 3. Đối chứng: nếu export quên transpose ---
    bad = dict(arrs)
    for i in range(n_layers):
        bad[f"MODEL_W{i}"] = model.coefs_[i].astype(np.float32).ravel()
    n_chk = min(300, len(X))
    p_bad = np.array([fw_forward(bad, n_layers, x) for x in X[:n_chk]])
    print(f"[đối chứng] nếu export quên .T thì argmax chỉ khớp {np.mean(p_bad.argmax(1) == p_sk[:n_chk].argmax(1)):.1%}")

    # --- 4. Thông tin: cùng xu hướng vật lý, đổi chu kỳ đo thì kết luận không đổi (nhờ C3) ---
    for T, H, rt, rh in [(29, 55, 0.004, -0.01), (28, 70, -0.002, 0.01)]:
        out = []
        for per in (5, 30, 60):
            fw = FwFeatures()
            for i in range(WINDOW + 1):
                f = fw.add(T + rt * per * (i - WINDOW), H + rh * per * (i - WINDOW), 1800, i * per * 1000)
            p = fw_forward(arrs, n_layers, f)
            out.append(f"{per}s: d_temp={float(f[3]):+.2f}/ph -> {CLASSES[int(p.argmax())]} ({p.max():.2f})")
        print(f"[chu kỳ] T={T} H={H} xu hướng {rt * 60:+.2f} °C/ph, {rh * 60:+.2f} %/ph | " + " | ".join(out))

    if fails:
        print("KẾT QUẢ: FAIL – " + "; ".join(fails))
        sys.exit(1)
    print("KẾT QUẢ: PASS – firmware mô phỏng khớp model Python 100 %")


if __name__ == "__main__":
    main()

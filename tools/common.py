"""Định nghĩa dùng chung cho các công cụ TinyML (T05).

Thứ tự lớp, thứ tự đặc trưng và cách tính đặc trưng PHẢI khớp với firmware
(firmware/node_hub/src/tinyml.cpp). Đặc trưng phiên bản 2 (hợp đồng C3):

  temperature, humidity, light   số đo của mẫu hiện tại
  d_temp, d_hum                  xu hướng theo THỜI GIAN, đơn vị "mỗi phút":
                                   d_x = (x - x_ref) * 60 / dt_s
      x_ref  mẫu cách WINDOW mẫu về trước trong cùng chuỗi, hoặc mẫu đầu chuỗi nếu chưa đủ WINDOW mẫu
      dt_s   số giây giữa mẫu hiện tại và x_ref (firmware: millis() lúc hub nhận gói; tools: cột time)
      d_x = 0 nếu đang ở mẫu đầu chuỗi hoặc dt_s < 1
  Chuỗi lịch sử bị reset khi hai mẫu liên tiếp cách nhau hơn GAP_RESET_S giây
  (ở tools: trong cùng một file phiên).

Nhờ chia cho dt_s, cùng một xu hướng vật lý cho cùng đặc trưng dù chu kỳ đo là 5 s hay 60 s.
"""
import csv
import glob
import os

import numpy as np

CLASSES = ["normal", "hot", "dry", "humid"]
FEATURES = ["temperature", "humidity", "light", "d_temp", "d_hum"]
WINDOW = 6           # số mẫu để tính xu hướng, khớp MODEL_WINDOW trong firmware
GAP_RESET_S = 120    # khoảng hở (giây) làm reset chuỗi lịch sử, khớp MODEL_GAP_RESET_S
FEATURE_SET = 2      # phiên bản cách tính đặc trưng, khớp MODEL_FEATURE_SET

# Siêu tham số MLP dùng chung cho train.py và verify_export.py
HIDDEN_DEFAULT = (12, 8)
MAX_ITER = 2000
SEED = 0

ROOT = os.path.dirname(os.path.abspath(__file__))
RAW_DIR = os.path.join(ROOT, "data", "raw")


def make_model(hidden=HIDDEN_DEFAULT, seed=SEED):
    """MLP giống hệt nhau ở mọi nơi train (để verify_export.py train lại ra đúng trọng số)."""
    from sklearn.neural_network import MLPClassifier

    return MLPClassifier(hidden_layer_sizes=tuple(hidden), activation="relu", max_iter=MAX_ITER,
                         random_state=seed)


def is_synthetic(path):
    """File do synth_data.py sinh ra (không được dùng cho báo cáo)."""
    return os.path.basename(path).startswith("synth_")


def load_session(path):
    """Đọc 1 file phiên thu thập: time,temperature,humidity,light,label.

    Bỏ qua các dòng comment bắt đầu bằng '#' (collect.py ghi port, thời điểm, ghi chú ở đầu file).
    Trả về list (time_s, temperature, humidity, light, label).
    """
    rows = []
    with open(path, newline="", encoding="utf-8") as f:
        lines = (ln for ln in f if ln.strip() and not ln.lstrip().startswith("#"))
        for r in csv.DictReader(lines):
            rows.append((float(r["time"]), float(r["temperature"]), float(r["humidity"]), float(r["light"]),
                         r["label"].strip()))
    return rows


def session_label(rows, path=""):
    """Nhãn của một phiên (mỗi file chỉ được có một nhãn)."""
    labels = {r[4] for r in rows}
    if len(labels) != 1:
        raise SystemExit(f"{path}: một phiên phải có đúng 1 nhãn, đang có {sorted(labels)}")
    label = labels.pop()
    if label not in CLASSES:
        raise SystemExit(f"{path}: nhãn '{label}' không thuộc {CLASSES}")
    return label


def session_features(rows):
    """Đặc trưng phiên bản 2 (C3), giống hệt firmware: delta theo phút, reset chuỗi khi có khoảng hở."""
    X, y = [], []
    chain_start = 0
    for i, (ts, t, h, l, label) in enumerate(rows):
        if i > 0:
            gap = ts - rows[i - 1][0]
            if gap > GAP_RESET_S or gap < 0:   # khoảng hở lớn (hoặc đồng hồ lùi): bắt đầu chuỗi mới
                chain_start = i
        ref = max(chain_start, i - WINDOW)
        d_t = d_h = 0.0
        if ref < i:
            dt_s = ts - rows[ref][0]
            if dt_s >= 1:
                d_t = (t - rows[ref][1]) * 60.0 / dt_s
                d_h = (h - rows[ref][2]) * 60.0 / dt_s
        X.append([t, h, l, d_t, d_h])
        y.append(CLASSES.index(label))
    return X, y


def list_files(pattern=None):
    return sorted(glob.glob(pattern or os.path.join(RAW_DIR, "*.csv")))


def load_dataset(pattern=None, files=None):
    """Trả về X, y, groups (mỗi file là một nhóm = một phiên), files.

    groups[i] là chỉ số file của mẫu i, dùng để tách train/test theo phiên.
    """
    files = list(files) if files is not None else list_files(pattern)
    X, y, groups = [], [], []
    for gi, path in enumerate(files):
        rows = load_session(path)
        if not rows:
            continue
        session_label(rows, path)
        xs, ys = session_features(rows)
        X += xs
        y += ys
        groups += [gi] * len(xs)
    return (np.array(X, dtype=np.float32).reshape(-1, len(FEATURES)), np.array(y, dtype=int),
            np.array(groups, dtype=int), files)

"""Sinh dữ liệu GIẢ LẬP để chạy thử toàn bộ pipeline trước khi có phần cứng.

Model nộp được train bằng dữ liệu này (GV đồng ý); accuracy chỉ phản ánh dữ liệu mô phỏng.
train.py từ chối chạy khi thấy synth_*.csv, trừ khi có --allow-synth (khi đó version bị gắn
hậu tố -SYNTHETIC và report/ảnh có dòng cảnh báo). Trước khi train bản cuối, chuyển các file
synth_*.csv ra khỏi data/raw/.

Cột time tăng 5 s mỗi mẫu (chu kỳ đo mặc định); đặc trưng xu hướng được tính theo phút
từ cột này (common.session_features), nên không phụ thuộc chu kỳ.
"""
import csv
import os

import numpy as np

from common import RAW_DIR

rng = np.random.default_rng(42)

# (nhiệt độ, độ ẩm) trung tâm và độ trôi mỗi mẫu cho từng lớp
PROFILES = {
    "normal": dict(t=(27, 1.5), h=(60, 5), drift=(0.0, 0.0)),
    "hot": dict(t=(35, 2.0), h=(50, 6), drift=(0.15, -0.2)),
    "dry": dict(t=(29, 2.0), h=(35, 5), drift=(0.03, -0.3)),
    "humid": dict(t=(27, 2.0), h=(85, 5), drift=(-0.02, 0.35)),
}


def session(label, n=150):
    p = PROFILES[label]
    t = rng.normal(*p["t"])
    h = rng.normal(*p["h"])
    rows = []
    for i in range(n):
        # trôi trong 30 mẫu đầu (đang chuyển trạng thái) rồi dao động quanh giá trị ổn định
        k = 1.0 if i < 30 else 0.1
        t += p["drift"][0] * k + rng.normal(0, 0.08)
        h += p["drift"][1] * k + rng.normal(0, 0.3)
        rows.append([i * 5, round(t, 2), round(float(np.clip(h, 0, 100)), 2), label])
    return rows


def main():
    os.makedirs(RAW_DIR, exist_ok=True)
    for label in PROFILES:
        for s in range(6):
            path = os.path.join(RAW_DIR, f"synth_{label}_{s}.csv")
            with open(path, "w", newline="", encoding="utf-8") as f:
                w = csv.writer(f)
                w.writerow(["time", "temperature", "humidity", "label"])
                w.writerows(session(label))
    print(f"Đã sinh dữ liệu giả lập vào {RAW_DIR}")


if __name__ == "__main__":
    main()

"""Định nghĩa dùng chung cho các công cụ TinyML (T05).

Thứ tự lớp và đặc trưng PHẢI khớp với firmware (firmware/node_hub/src/tinyml.cpp).
"""
import csv
import glob
import os

import numpy as np

CLASSES = ["normal", "hot", "dry", "humid"]
FEATURES = ["temperature", "humidity", "light", "d_temp", "d_hum"]
WINDOW = 6  # số mẫu để tính xu hướng, khớp MODEL_WINDOW trong firmware

ROOT = os.path.dirname(os.path.abspath(__file__))
RAW_DIR = os.path.join(ROOT, "data", "raw")


def load_session(path):
    """Đọc 1 file phiên thu thập: time,temperature,humidity,light,label."""
    rows = []
    with open(path, newline="", encoding="utf-8") as f:
        for r in csv.DictReader(f):
            rows.append((float(r["temperature"]), float(r["humidity"]), float(r["light"]), r["label"]))
    return rows


def session_features(rows):
    """Tính đặc trưng giống hệt firmware: delta so với mẫu cách WINDOW bước (hoặc mẫu đầu)."""
    X, y = [], []
    for i, (t, h, l, label) in enumerate(rows):
        ref = max(0, i - WINDOW)
        t_old, h_old = rows[ref][0], rows[ref][1]
        if i == 0:
            t_old, h_old = t, h
        X.append([t, h, l, t - t_old, h - h_old])
        y.append(CLASSES.index(label))
    return X, y


def load_dataset(pattern=None):
    """Trả về X, y, groups (mỗi file là một nhóm, dùng để tách train/test theo phiên)."""
    files = sorted(glob.glob(pattern or os.path.join(RAW_DIR, "*.csv")))
    X, y, groups = [], [], []
    for gi, path in enumerate(files):
        xs, ys = session_features(load_session(path))
        X += xs
        y += ys
        groups += [gi] * len(xs)
    return np.array(X, dtype=np.float32), np.array(y), np.array(groups), files

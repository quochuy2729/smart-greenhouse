"""Kiểm tra nhanh đặc trưng phiên bản 2 (hợp đồng C3) trong common.py.

  python test_features.py          # in kết quả, exit 1 nếu có kiểm tra sai
  python -m pytest test_features.py

1. Cùng một xu hướng vật lý, lấy mẫu 5 s/mẫu và 60 s/mẫu cho d_temp, d_hum gần bằng nhau (lệch < 20 %).
2. Mẫu đầu chuỗi và dt < 1 s cho delta = 0.
3. Khoảng hở > GAP_RESET_S làm reset chuỗi (mẫu sau khoảng hở có delta = 0).
4. load_session bỏ qua dòng comment '#'.
"""
import os
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import GAP_RESET_S, WINDOW, load_session, session_features  # noqa: E402

RATE_T = 0.004   # °C mỗi giây  (= 0.24 °C/phút)
RATE_H = -0.01   # %RH mỗi giây (= -0.6 %/phút)


def physical_session(period_s, duration_s=1800, noise=True, seed=1):
    """Một phiên với xu hướng tuyến tính + nhiễu cảm biến (DHT20 làm tròn 0.01), lấy mẫu mỗi period_s."""
    rng = np.random.default_rng(seed)
    rows = []
    for ts in np.arange(0, duration_s + 1e-9, period_s):
        t = 28 + RATE_T * ts + (rng.normal(0, 0.03) if noise else 0)
        h = 60 + RATE_H * ts + (rng.normal(0, 0.1) if noise else 0)
        rows.append((float(ts), round(t, 2), round(h, 2), 1800.0, "normal"))
    return rows


def steady_mean(rows):
    X, _ = session_features(rows)
    X = np.array(X)[WINDOW:]          # bỏ đoạn đầu chuỗi chưa đủ cửa sổ
    return X[:, 3].mean(), X[:, 4].mean()


def test_interval_invariance():
    ok = True
    for noise in (False, True):
        dt5, dh5 = steady_mean(physical_session(5, noise=noise))
        dt60, dh60 = steady_mean(physical_session(60, noise=noise))
        rel_t = abs(dt60 - dt5) / abs(dt5)
        rel_h = abs(dh60 - dh5) / abs(dh5)
        print(f"[{'nhiễu' if noise else 'sạch '}] d_temp 5s={dt5:.4f} 60s={dt60:.4f} (lệch {rel_t:.1%}); "
              f"d_hum 5s={dh5:.4f} 60s={dh60:.4f} (lệch {rel_h:.1%}); kỳ vọng {RATE_T * 60:.2f}, {RATE_H * 60:.2f} /phút")
        ok &= rel_t < 0.20 and rel_h < 0.20
    assert ok, "d_temp/d_hum phụ thuộc chu kỳ đo"
    # Đối chứng: cách tính cũ (chênh lệch qua WINDOW mẫu, không chia thời gian) lệch gấp 12 lần
    old5 = RATE_T * 5 * WINDOW
    old60 = RATE_T * 60 * WINDOW
    print(f"[đối chứng v1] d_temp kiểu cũ 5s={old5:.3f} 60s={old60:.3f} (gấp {old60 / old5:.0f} lần)")


def test_chain_start_and_small_dt():
    rows = [(0.0, 25.0, 50.0, 0.0, "normal"), (0.5, 26.0, 51.0, 0.0, "normal"), (5.0, 27.0, 52.0, 0.0, "normal")]
    X, _ = session_features(rows)
    assert X[0][3:] == [0.0, 0.0], X[0]                       # mẫu đầu chuỗi
    assert X[1][3:] == [0.0, 0.0], X[1]                       # dt = 0.5 s < 1
    assert abs(X[2][3] - (27 - 25) * 60 / 5) < 1e-9, X[2]     # x_ref = mẫu đầu chuỗi
    print("[đầu chuỗi / dt<1] OK")


def test_gap_reset():
    rows = [(i * 5.0, 25.0 + i, 50.0, 0.0, "hot") for i in range(10)]
    gap_start = rows[-1][0] + GAP_RESET_S + 1
    rows += [(gap_start + i * 5.0, 40.0 + i, 50.0, 0.0, "hot") for i in range(10)]
    X, _ = session_features(rows)
    assert X[10][3] == 0.0, X[10]                             # mẫu đầu sau khoảng hở
    assert abs(X[11][3] - 1 * 60 / 5) < 1e-9, X[11]           # chỉ so với mẫu sau khoảng hở
    assert abs(X[17][3] - WINDOW * 60 / (WINDOW * 5)) < 1e-9  # đủ cửa sổ trong chuỗi mới
    # Khoảng hở đúng bằng GAP_RESET_S thì chưa reset
    rows2 = [(0.0, 25.0, 50.0, 0.0, "hot"), (float(GAP_RESET_S), 26.0, 50.0, 0.0, "hot")]
    X2, _ = session_features(rows2)
    assert abs(X2[1][3] - 60 / GAP_RESET_S) < 1e-9, X2[1]
    print(f"[khoảng hở > {GAP_RESET_S} s] OK")


def test_load_session_comments():
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "hot_test.csv")
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write("# port=COM5 start=2026-11-15T10:00:00 skip_first=60s\n# note: máy sấy cách 20 cm\n")
            f.write("time,temperature,humidity,light,label\n1000.0,30.1,50.2,1800,hot\n1005.0,30.2,50.1,1801,hot\n")
        rows = load_session(p)
    assert rows == [(1000.0, 30.1, 50.2, 1800.0, "hot"), (1005.0, 30.2, 50.1, 1801.0, "hot")], rows
    print("[load_session bỏ comment] OK")


if __name__ == "__main__":
    fails = 0
    for fn in (test_interval_invariance, test_chain_start_and_small_dt, test_gap_reset, test_load_session_comments):
        try:
            fn()
        except AssertionError as e:
            fails += 1
            print(f"FAIL {fn.__name__}: {e}")
    print("ALL OK" if not fails else f"{fails} FAIL")
    sys.exit(1 if fails else 0)

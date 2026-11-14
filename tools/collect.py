"""Thu thập dữ liệu có nhãn từ hub qua cổng Serial (T05).

Hub in mỗi gói nhận được dạng:  CSV,<temperature>,<humidity>,<light>
Mỗi lần chạy = một "phiên" với một nhãn, lưu thành data/raw/<label>_<thời gian>.csv

Ví dụ (tạo điều kiện thật quanh node cảm biến trong lúc chạy):
  python collect.py --port COM5 --label normal --minutes 10   # phòng bình thường
  python collect.py --port COM5 --label hot    --minutes 10   # máy sấy tóc thổi gần cảm biến
  python collect.py --port COM5 --label humid  --minutes 10   # đặt cạnh cốc nước nóng / khăn ướt
  python collect.py --port COM5 --label dry    --minutes 10   # gói hút ẩm / quạt sưởi khô
"""
import argparse
import csv
import os
import time

import serial

from common import CLASSES, RAW_DIR


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True, help="cổng COM của hub, ví dụ COM5")
    ap.add_argument("--label", required=True, choices=CLASSES)
    ap.add_argument("--minutes", type=float, default=10)
    ap.add_argument("--baud", type=int, default=115200)
    args = ap.parse_args()

    os.makedirs(RAW_DIR, exist_ok=True)
    out = os.path.join(RAW_DIR, f"{args.label}_{time.strftime('%Y%m%d_%H%M%S')}.csv")
    end = time.time() + args.minutes * 60
    n = 0
    with serial.Serial(args.port, args.baud, timeout=1) as ser, open(out, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["time", "temperature", "humidity", "light", "label"])
        print(f"Ghi vào {out} trong {args.minutes} phút. Ctrl+C để dừng sớm.")
        try:
            while time.time() < end:
                line = ser.readline().decode(errors="ignore").strip()
                if not line.startswith("CSV,"):
                    continue
                parts = line.split(",")
                if len(parts) != 4:
                    continue
                t, h, l = parts[1:]
                if float(t) == 0 and float(h) == 0:   # DHT20 lỗi
                    continue
                w.writerow([f"{time.time():.1f}", t, h, l, args.label])
                n += 1
                print(f"\r{n} mẫu  T={t} H={h} L={l}   ", end="", flush=True)
        except KeyboardInterrupt:
            pass
    print(f"\nĐã lưu {n} mẫu.")


if __name__ == "__main__":
    main()

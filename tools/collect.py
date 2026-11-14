"""Thu thập dữ liệu có nhãn từ hub qua cổng Serial (T05).

Hub in mỗi gói nhận được dạng:  CSV,<temperature>,<humidity>,<light>
Mỗi lần chạy = một "phiên" với một nhãn, lưu thành data/raw/<label>_<thời gian>.csv

Ví dụ (tạo điều kiện thật quanh node cảm biến trong lúc chạy; mỗi nhãn thu ≥ 4 phiên, mỗi phiên ở
một thời điểm/vị trí khác nhau để cross-validation theo phiên có ý nghĩa):
  python collect.py --port COM5 --label normal --minutes 10 --note "bàn học, cửa sổ mở"
  python collect.py --port COM5 --label hot    --minutes 10 --note "máy sấy tóc cách 30 cm"
  python collect.py --port COM5 --label humid  --minutes 10 --note "cạnh cốc nước nóng"
  python collect.py --port COM5 --label dry    --minutes 10 --note "gói hút ẩm trong hộp kín"

--skip-first (mặc định 60 s): bỏ các mẫu đầu phiên khi cảm biến chưa kịp chuyển sang trạng thái của
nhãn, tránh gán nhãn sai cho đoạn chuyển tiếp. Đầu file có vài dòng comment '#' (port, thời điểm bắt
đầu, ghi chú); common.load_session bỏ qua chúng.
"""
import argparse
import csv
import math
import os
import time

import serial

from common import CLASSES, FEATURE_SET, RAW_DIR


def parse_line(line):
    """'CSV,t,h,l' -> (t, h, l) hoặc None nếu không phải dòng dữ liệu. Ném ValueError nếu số hỏng."""
    if not line.startswith("CSV,"):
        return None
    parts = line.split(",")
    if len(parts) != 4:
        raise ValueError(f"sai số cột: {line!r}")
    t, h, l = (float(p) for p in parts[1:])
    if not all(math.isfinite(v) for v in (t, h, l)):
        raise ValueError(f"giá trị không hữu hạn: {line!r}")
    return t, h, l


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="cổng COM của hub, ví dụ COM5")
    ap.add_argument("--label", required=True, choices=CLASSES)
    ap.add_argument("--minutes", type=float, default=10, help="thời gian thu, tính cả đoạn --skip-first")
    ap.add_argument("--skip-first", type=float, default=60, metavar="N",
                    help="bỏ các mẫu trong N giây đầu phiên (đoạn chuyển trạng thái), mặc định 60")
    ap.add_argument("--note", default="", help="ghi chú điều kiện thu (vị trí, nguồn kích thích, chu kỳ đo...)")
    ap.add_argument("--baud", type=int, default=115200)
    args = ap.parse_args()

    os.makedirs(RAW_DIR, exist_ok=True)
    start = time.time()
    out = os.path.join(RAW_DIR, f"{args.label}_{time.strftime('%Y%m%d_%H%M%S', time.localtime(start))}.csv")
    end = start + args.minutes * 60
    skip_until = start + args.skip_first
    n = skipped = bad = 0
    with serial.Serial(args.port, args.baud, timeout=1) as ser, open(out, "w", newline="", encoding="utf-8") as f:
        f.write(f"# port={args.port} baud={args.baud} label={args.label} "
                f"start={time.strftime('%Y-%m-%dT%H:%M:%S', time.localtime(start))} "
                f"skip_first={args.skip_first:g}s feature_set={FEATURE_SET}\n")
        if args.note:
            f.write(f"# note: {args.note.replace(chr(10), ' ')}\n")
        w = csv.writer(f)
        w.writerow(["time", "temperature", "humidity", "light", "label"])
        print(f"Ghi vào {out} trong {args.minutes} phút (bỏ {args.skip_first:g} s đầu). Ctrl+C để dừng sớm.")
        try:
            while time.time() < end:
                line = ser.readline().decode(errors="ignore").strip()
                try:
                    v = parse_line(line)
                except ValueError:
                    bad += 1          # dòng bị log khác chen vào / USB CDC ghép dòng
                    continue
                if v is None:
                    continue
                t, h, l = v
                if t == 0 and h == 0:   # DHT20 lỗi
                    bad += 1
                    continue
                now = time.time()
                if now < skip_until:
                    skipped += 1
                    print(f"\rbỏ qua đoạn đầu: còn {skip_until - now:4.0f} s  T={t} H={h}   ", end="", flush=True)
                    continue
                w.writerow([f"{now:.1f}", t, h, int(l) if l.is_integer() else l, args.label])
                f.flush()
                n += 1
                print(f"\r{n} mẫu  T={t} H={h} L={l}  (hỏng {bad})          ", end="", flush=True)
        except KeyboardInterrupt:
            pass
    print(f"\nĐã lưu {n} mẫu, bỏ {skipped} mẫu đầu, {bad} dòng hỏng.")
    if n == 0:
        print("Không có mẫu nào: kiểm tra cổng COM và log 'CSV,...' của hub. File rỗng có thể xóa.")


if __name__ == "__main__":
    main()

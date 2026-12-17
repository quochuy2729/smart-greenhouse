"""Cắt một log ghi liên tục thành các phiên có nhãn (T05), cùng định dạng file với collect.py.

Log có mỗi dòng dạng 'HH:MM:SS CSV,<temperature>,<humidity>' (các dòng khác được bỏ qua).
Nhãn lấy từ điều kiện do người thu tạo ra và giờ họ báo, KHÔNG suy ra từ giá trị đo.

Ví dụ:
  python split_log.py ../../evidence/T05_continuous_log.txt --date 2026-12-17 \
      --label hot --start 15:55:00 --end 15:58:30 --note "ngoài nắng"
"""
import argparse
import csv
import os
import re
from datetime import datetime

from collect import parse_line
from common import CLASSES, FEATURE_SET, RAW_DIR

LINE = re.compile(r"^(\d\d:\d\d:\d\d) (CSV,.*)$")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--date", required=True, help="ngày ghi log, YYYY-MM-DD")
    ap.add_argument("--label", required=True, choices=CLASSES)
    ap.add_argument("--start", required=True, help="giờ bắt đầu điều kiện, HH:MM:SS")
    ap.add_argument("--end", required=True, help="giờ kết thúc điều kiện, HH:MM:SS")
    ap.add_argument("--skip-first", type=float, default=60, help="bỏ N giây đầu (đoạn chuyển), mặc định 60")
    ap.add_argument("--note", default="")
    ap.add_argument("--out-dir", default=RAW_DIR)
    args = ap.parse_args()

    def ts(hms):
        return datetime.strptime(f"{args.date} {hms}", "%Y-%m-%d %H:%M:%S").timestamp()

    start, end = ts(args.start), ts(args.end)
    if end <= start:
        raise SystemExit("--end phải sau --start")
    rows = []
    with open(args.log, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = LINE.match(line.strip())
            if not m or not start + args.skip_first <= ts(m[1]) <= end:
                continue
            try:
                t, h = parse_line(m[2])
            except ValueError:
                continue
            if t or h:                      # 0/0 = DHT20 lỗi
                rows.append([f"{ts(m[1]):.1f}", t, h, args.label])
    if not rows:
        raise SystemExit("Không có mẫu nào trong khoảng này.")

    os.makedirs(args.out_dir, exist_ok=True)
    out = os.path.join(args.out_dir, f"{args.label}_{args.date.replace('-', '')}_{args.start.replace(':', '')}.csv")
    with open(out, "x", newline="", encoding="utf-8") as f:
        f.write(f"# cut from {os.path.basename(args.log)} label={args.label} start={args.date}T{args.start} "
                f"end={args.end} skip_first={args.skip_first:g}s feature_set={FEATURE_SET}\n")
        if args.note:
            f.write(f"# note: {args.note}\n")
        w = csv.writer(f)
        w.writerow(["time", "temperature", "humidity", "label"])
        w.writerows(rows)
    t, h = [r[1] for r in rows], [r[2] for r in rows]
    print(f"{out}: {len(rows)} mẫu, T {min(t)}-{max(t)}, H {min(h)}-{max(h)}")


if __name__ == "__main__":
    main()

"""Đóng gói một bản firmware hub để phát hành qua OTA CoreIOT (T14).

  python release_fw.py                 # build firmware/node_hub rồi chép ra tools/out/gh_hub-<ver>.bin
  python release_fw.py --no-build      # chỉ đóng gói bản đã build sẵn
  python release_fw.py --force         # ghi đè file đã có (không khuyên: version đã phát hành nên giữ nguyên)

Các bước:
  1. Đọc FW_TITLE, FW_VERSION trong firmware/node_hub/include/config.h (chỉ đọc).
  2. Chạy `pio run -d firmware/node_hub` (tìm pio trong PATH hoặc ~/.platformio/penv).
  3. Chép .pio/build/<env>/firmware.bin thành tools/out/<FW_TITLE>-<FW_VERSION>.bin (ví dụ gh_hub-1.0.1.bin).
  4. In kích thước và SHA-256 (hex viết thường) để dán vào trang OTA CoreIOT, chọn thuật toán SHA-256.

Cảnh báo (và không ghi đè nếu không có --force) khi file của version này đã tồn tại: thường là quên tăng
FW_VERSION. Hai bản khác nhau cùng version làm hub không nhận ra bản mới (hoặc báo
"version mismatch after update").
Kiểm lại SHA-256 trên Windows:  certutil -hashfile tools\\out\\gh_hub-<ver>.bin SHA256
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.normpath(os.path.join(ROOT, "..", "firmware", "node_hub"))
OUT_DIR = os.path.join(ROOT, "out")


def read_define(path, name):
    txt = open(path, encoding="utf-8").read()
    m = re.search(rf'^\s*#define\s+{name}\s+"([^"]+)"', txt, re.M)
    if not m:
        raise SystemExit(f"Không tìm thấy #define {name} \"...\" trong {path}")
    return m.group(1)


def pio_env(project):
    """Env build: default_envs nếu có, không thì [env:...] đầu tiên trong platformio.ini."""
    txt = open(os.path.join(project, "platformio.ini"), encoding="utf-8").read()
    m = re.search(r"^\s*default_envs\s*=\s*([\w-]+)", txt, re.M) or re.search(r"^\[env:([\w-]+)\]", txt, re.M)
    if not m:
        raise SystemExit("Không đọc được env trong platformio.ini")
    return m.group(1)


def find_pio(explicit=None):
    if explicit:
        return explicit
    for name in ("pio", "platformio"):
        p = shutil.which(name)
        if p:
            return p
    home = os.path.expanduser("~")
    for p in (os.path.join(home, ".platformio", "penv", "Scripts", "pio.exe"),
              os.path.join(home, ".platformio", "penv", "bin", "pio")):
        if os.path.exists(p):
            return p
    raise SystemExit("Không tìm thấy PlatformIO (pio). Cài PlatformIO hoặc truyền --pio <đường dẫn>.")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--project", default=PROJECT, help="thư mục PlatformIO của hub")
    ap.add_argument("--out-dir", default=OUT_DIR, help="thư mục ghi file phát hành (mặc định tools/out)")
    ap.add_argument("--no-build", action="store_true", help="không chạy pio run, dùng firmware.bin đã có")
    ap.add_argument("--force", action="store_true", help="ghi đè nếu file version này đã tồn tại")
    ap.add_argument("--pio", default=None, help="đường dẫn lệnh pio")
    args = ap.parse_args()

    config_h = os.path.join(args.project, "include", "config.h")
    title = read_define(config_h, "FW_TITLE")
    version = read_define(config_h, "FW_VERSION")
    env = pio_env(args.project)
    out = os.path.join(args.out_dir, f"{title}-{version}.bin")
    print(f"FW_TITLE={title}  FW_VERSION={version}  env={env}", flush=True)

    exists = os.path.exists(out)
    if exists:
        print(f"CẢNH BÁO: {os.path.normpath(out)} đã tồn tại – có thể bạn quên tăng FW_VERSION trong config.h.")
        if not args.force:
            print("Không ghi đè (thêm --force nếu thật sự muốn). Dừng.")
            sys.exit(2)

    if not args.no_build:
        cmd = [find_pio(args.pio), "run", "-d", args.project]
        print("$ " + " ".join(cmd), flush=True)
        r = subprocess.run(cmd)
        if r.returncode != 0:
            raise SystemExit(f"pio run lỗi (exit {r.returncode})")

    built = os.path.join(args.project, ".pio", "build", env, "firmware.bin")
    if not os.path.exists(built):
        raise SystemExit(f"Không có {built}. Bỏ --no-build để build trước.")
    if os.path.getmtime(built) < os.path.getmtime(config_h):
        print("CẢNH BÁO: firmware.bin cũ hơn config.h – có thể chưa build lại sau khi đổi FW_VERSION.")
    os.makedirs(args.out_dir, exist_ok=True)
    shutil.copyfile(built, out)
    digest = sha256_file(out)
    print(f"Đã ghi {os.path.normpath(out)}  ({os.path.getsize(out)} B)")
    print(f"sha256={digest}")
    print(f"CoreIOT → OTA updates → +: title {title}, version {version}, checksum SHA-256 (tự tính hoặc dán giá trị trên).")


if __name__ == "__main__":
    main()

# Smart Greenhouse – Giám sát và điều khiển vi khí hậu nhà kính mini

Đồ án môn Internet of Things (HK261, HCMUT). Nền tảng: **CoreIOT** + **YoloUNO (ESP32-S3)**.

```
 ┌───────────────┐   ESP-NOW    ┌──────────────────────────┐   MQTT    ┌──────────────┐   REST   ┌──────────────┐
 │ Node cảm biến │ ───────────► │ Hub = IoT Gateway        │ ────────► │   CoreIOT    │ ◄──────► │ Telegram bot │
 │ DHT20 (I2C)   │ ◄─────────── │ TinyML · Web server · OTA│ ◄──────── │ Dashboard    │          │ + Claude LLM │
 │ cảm biến sáng │   cấu hình   │ LCD · NeoPixel · Quạt    │ RPC/attr  │ RuleChain    │          │ + đẩy alarm  │
 └───────────────┘              └──────────────────────────┘           │ Alarm · OTA  │          └──────────────┘
                                     ▲ HTTP (LAN)                       └──────────────┘
                                     └── trình duyệt / điện thoại
```

Mô hình kết nối: **IoT Gateway** – hub ESP32-S3 gom dữ liệu từ node ESP-NOW và chuyển tiếp lên CoreIOT; logic thông minh bằng RuleChain.

Node cảm biến không dùng Wi-Fi router, không tự kết nối CoreIOT: nó chỉ gửi gói ESP-NOW cho hub. Hub
là device duy nhất trên CoreIOT (`gh-hub-01`), vừa chạy TinyML tại biên vừa chuyển tiếp số đo, nhận lệnh
RPC/shared attribute và cập nhật firmware OTA.

## Thư mục

```
firmware/
  node_sensor/     firmware node cảm biến (ESP-NOW)
  node_hub/        firmware hub: coreiot.cpp, espnow_link.cpp, tinyml.cpp, web.cpp, ota.cpp, display.cpp
  shared/          gh_proto (gói tin ESP-NOW dùng chung), thư viện DHT20, LCD
tools/             thu thập dữ liệu, train, kiểm tra export model TinyML, đóng gói firmware OTA
coreiot/           hướng dẫn cấu hình device, dashboard, RuleChain, OTA
bot/               trợ lý ảo Telegram (LLM), bản thử, chưa kiểm thử
docs/              kế hoạch, ảnh, sơ đồ
```

## Yêu cầu

- 2 board YoloUNO (ESP32-S3), cảm biến DHT20, cảm biến chuyển động PIR, relay/quạt 5 V, LCD 16x2 I2C (tùy chọn)
- VS Code + PlatformIO, platform **`platformio/espressif32@8.0.0`** (Arduino core **3.3.12**). Code dùng
  `esp_now_recv_info_t`/`esp_now_send_info_t` nên cần Arduino core ≥ 3.3; bản platform khác có thể không build.
- Python 3.10+ (đã chạy thử với 3.13; version thư viện ghim trong `tools/requirements.txt`, `bot/requirements.txt`)
- Tài khoản CoreIOT (app.coreiot.io); cho bot: Telegram bot token, Anthropic API key

### Nối dây (YoloUNO)

Giá trị lấy từ `firmware/node_hub/include/config.h` và `firmware/node_sensor/include/config.h`.
**Cần xác nhận trên mạch thật** (đặc biệt `FAN_PIN` theo module bạn dùng) trước khi nạp.

| Tín hiệu | Board | Chân / địa chỉ | Ghi chú |
|---|---|---|---|
| PIR | node cảm biến | GPIO 6 / 7 (`PIR_PIN`, cổng trắng D4-D3) | đọc cả hai chân |
| I2C SDA | cả hai | GPIO 11 | DHT20 (node cảm biến), LCD (hub) |
| I2C SCL | cả hai | GPIO 12 | |
| LED | cả hai | GPIO 48 | nháy khi gửi/nhận gói |
| NeoPixel | hub | GPIO 45 | màu theo trạng thái AI |
| LCD 16x2 I2C | hub | địa chỉ 0x21 (`LCD_ADDR 33`) | tùy chọn |
| Quạt / relay | hub | GPIO 6 (`FAN_PIN`, `FAN_ACTIVE_HIGH 1`) | cần xác nhận trên mạch |

## Cài đặt và chạy

### 1. Cấu hình CoreIOT
Làm theo [`coreiot/README.md`](coreiot/README.md) mục 1 để tạo device profile (giữ Root rule chain),
device và lấy access token.

### 2. Firmware hub
```bash
cp firmware/node_hub/include/secrets.example.h firmware/node_hub/include/secrets.h
# sửa WIFI_SSID, WIFI_PASS, COREIOT_TOKEN trong secrets.h
# đổi WEB_USER, WEB_PASS (đăng nhập nút bấm của web cục bộ; KHÔNG giữ mật khẩu mặc định "doi-mat-khau-nay")
# kiểm tra FAN_PIN trong firmware/node_hub/include/config.h
pio run -d firmware/node_hub -t upload
pio device monitor -d firmware/node_hub
```
Log mong đợi: `[WIFI] IP=... ch=N`, `[ESPNOW] ready on channel N`, `[MQTT] connected to CoreIOT`, `[WEB] http://.../`.

### 3. Firmware node cảm biến
```bash
pio run -d firmware/node_sensor -t upload
```
Bật hub trước. Node cảm biến tự dò kênh: log `[SCAN] hub XX:XX:... ch=N`, sau đó `[DATA] seq=... -> ACK`.

### 4. Model TinyML
```bash
cd tools
python -m venv .venv && .venv/Scripts/activate      # Linux/macOS: source .venv/bin/activate
pip install -r requirements.txt
python test_features.py                              # kiểm tra cách tính đặc trưng (không cần phần cứng)
python collect.py --port COM5 --label normal --minutes 10 --note "vị trí, nguồn kích thích"
#   lặp cho normal/hot/dry/humid: mỗi nhãn ≥ 4 phiên (tối thiểu 2), mỗi phiên ở thời điểm/vị trí khác nhau
python train.py --version real-v1                    # ghi firmware/node_hub/include/model_data.h + tools/out/
python verify_export.py                              # firmware mô phỏng phải khớp model 100 %
```
- `collect.py` bỏ 60 s đầu mỗi phiên (`--skip-first`), bỏ qua dòng Serial hỏng và ghi port, thời điểm,
  ghi chú vào dòng comment đầu file CSV.
- `train.py` đánh giá **cross-validation theo phiên**: mỗi fold giữ ra một phiên của mỗi lớp, nên mọi
  lớp đều có trong tập test. `tools/out/report.txt` ghi số phiên/mẫu mỗi lớp, accuracy trung bình ± độ
  lệch chuẩn, confusion matrix 4 × 4 và bảng so sánh với **baseline luật ngưỡng**. Model export được train
  trên toàn bộ dữ liệu. Ít hơn 2 phiên ở một nhãn thì `train.py` dừng và không ghi header.
- Đặc trưng xu hướng `d_temp`, `d_hum` tính **theo phút** (chia cho khoảng thời gian thật), nên đổi chu kỳ
  đo 1–60 s không làm lệch model; chuỗi lịch sử reset khi mất dữ liệu quá 120 s.

Rồi build và nạp lại hub (hoặc phát hành qua OTA).

**Model đang nhúng được train bằng dữ liệu giả lập** (`synthetic-v3-SYNTHETIC`, 24 phiên, 3600 mẫu do
`synth_data.py` sinh); accuracy trong `tools/out/report.txt` không phải độ chính xác ngoài thực tế. Tạo lại model này:
```bash
python synth_data.py                                 # ghi tools/data/raw/synth_*.csv
python train.py --allow-synth --data "data/raw/synth_*.csv" --version synthetic-v3
python verify_export.py --data "data/raw/synth_*.csv"
```
Không có `--allow-synth` thì `train.py` từ chối chạy khi thấy file `synth_*.csv`, nên trước khi train bản thật
phải chuyển chúng ra khỏi `tools/data/raw/`.

### 5. Dashboard, RuleChain, cảnh báo, OTA
Theo [`coreiot/README.md`](coreiot/README.md) mục 2–4. Phát hành firmware OTA bằng
`tools/.venv/Scripts/python tools/release_fw.py` (tạo `tools/out/gh_hub-<FW_VERSION>.bin` và in SHA-256).

### 6. Trợ lý ảo Telegram (bản thử, chưa kiểm thử)
> Code trong `bot/` chưa chạy với hệ thống thật, không nằm trong phần nhận điểm (N01: không).

```bash
cd bot
pip install -r requirements.txt
cp .env.example .env      # điền khóa
python bot.py
```
Lần đầu để trống `TELEGRAM_ALLOWED_CHAT_IDS`, gửi `/start` cho bot để xem chat id, điền vào `.env` rồi
chạy lại. Khi danh sách trống, bot chỉ trả chat id, từ chối mọi câu hỏi và lệnh. Khi có quyền, bot trả lời
câu hỏi bằng Claude (tool đọc số đo, lịch sử, cảnh báo; bật/tắt quạt; đổi ngưỡng) và tự đẩy cảnh báo mới
từ CoreIOT mỗi 15 s.

### Web cục bộ
Mở `http://gh-hub.local/` hoặc `http://<IP hub>/` trong cùng mạng Wi-Fi: xem số đo, bật/tắt quạt, bật/tắt
Auto. Xem số đo (`GET /`, `/api/state`) không cần đăng nhập; các nút bấm (`POST /api/fan`, `/api/auto`) yêu
cầu HTTP Basic auth với `WEB_USER`/`WEB_PASS` trong `secrets.h` (sai hoặc thiếu thì trả 401, trình duyệt
hiện hộp đăng nhập). Ngưỡng `temp_high` chỉ hiển thị; ngưỡng và chu kỳ đo không sửa được trên web (nguồn
sự thật là shared attribute trên CoreIOT). Web vẫn chạy khi mất Internet nếu router còn hoạt động.

## Nguồn sự thật của tham số

| Tham số | Lưu ở | Đổi bằng |
|---|---|---|
| `fan_auto` | hub (NVS) | RPC `setAuto` (dashboard), web `/api/auto` |
| `temp_high` | shared attribute CoreIOT | dashboard, bot; web chỉ hiển thị |
| `interval_ms` | shared attribute CoreIOT | dashboard |

Chi tiết telemetry, RPC và RuleChain: [`coreiot/README.md`](coreiot/README.md) mục 1.1–1.3.

## Bảo mật và hạn chế đã biết
- Không commit `secrets.h` và `.env` (đã có trong `.gitignore`). Bot chỉ phục vụ các chat id trong
  `TELEGRAM_ALLOWED_CHAT_IDS`.
- MQTT 1883 và tải firmware HTTP 80 chưa có TLS; SHA-256 của OTA chống hỏng dữ liệu, không chống giả mạo
  ([`coreiot/README.md`](coreiot/README.md) mục 4.5).
- ESP-NOW chưa mã hóa (PMK/LMK). Web cục bộ chạy HTTP thường: Basic auth chỉ mã hóa base64, ai bắt gói
  trong LAN vẫn đọc được mật khẩu; phải đổi mật khẩu mặc định.
- Mất router (không chỉ mất Internet) thì hub quét lại kênh Wi-Fi, ESP-NOW có thể gián đoạn: thử điều
  khiển dự phòng bằng cách rút WAN, không rút điện router.

## Phần dùng lại

| Thành phần | Tác giả / nguồn | Version | License | Ghi chú |
|---|---|---|---|---|
| Thư viện `DHT20` (`firmware/shared/DHT20`) | Rob Tillaart, https://github.com/RobTillaart/DHT20 | 0.2.2 | MIT | nhận qua tài liệu lab của môn học, không sửa |
| Thư viện `LiquidCrystal_I2C` (`firmware/shared/LCD`) | tài liệu lab của môn học; **chưa xác định tác giả gốc** (header guard `FDB_LIQUID_CRYSTAL_I2C_H` gợi ý bản của Frank de Brabander, chưa xác nhận) | không ghi | chưa rõ | không sửa |
| File board `yolo_uno.json` | tài liệu lab của môn học, dựa trên variant `m5stack_atoms3` của Arduino-ESP32 | – | – | |
| PubSubClient | Nick O'Leary (`knolleary/PubSubClient`) | 2.8 | MIT | qua PlatformIO `lib_deps` |
| ArduinoJson | Benoît Blanchon (`bblanchon/ArduinoJson`) | 7.4.3 | MIT | qua PlatformIO `lib_deps` |
| Adafruit NeoPixel | Adafruit (`adafruit/Adafruit NeoPixel`) | 1.15.5 | LGPL-3.0 | qua PlatformIO `lib_deps` |
| Arduino-ESP32 core / platform | Espressif, `platformio/espressif32` | 8.0.0 (core 3.3.12) | Apache-2.0 / LGPL | |
| Giao thức MQTT, RPC, OTA | tài liệu ThingsBoard Device API (CoreIOT dựa trên ThingsBoard) | – | – | tự cài đặt theo tài liệu |
| Công thức điểm sương, VPD | FAO-56 (Allen và cộng sự, 1998), Magnus–Tetens | – | – | xem `coreiot/README.md` §3.4 |

Phần còn lại do tác giả tự viết; mức độ dùng công cụ AI được khai báo trong phụ lục báo cáo.

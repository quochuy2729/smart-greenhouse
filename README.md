# Smart Greenhouse – Giám sát và điều khiển vi khí hậu nhà kính mini

Đồ án môn Internet of Things (HK261, HCMUT). Nền tảng: **CoreIOT** + **YoloUNO (ESP32-S3)**.

```
 ┌───────────────┐   ESP-NOW    ┌──────────────────────────┐   MQTT    ┌──────────────┐   REST   ┌──────────────┐
 │ Node cảm biến │ ───────────► │ Hub (YoloUNO)            │ ────────► │   CoreIOT    │ ◄──────► │ Telegram bot │
 │ DHT20 (I2C)   │ ◄─────────── │ TinyML · Web server · OTA│ ◄──────── │ Dashboard    │          │ + Claude LLM │
 │ cảm biến sáng │   cấu hình   │ LCD · NeoPixel · Quạt    │ RPC/attr  │ RuleChain    │          └──────────────┘
 └───────────────┘              └──────────────────────────┘           │ Alarm · OTA  │
                                     ▲ HTTP (LAN)                       └──────────────┘
                                     └── trình duyệt / điện thoại
```

Mô hình kết nối: **trực tiếp** – hub là một device trên CoreIOT, logic thông minh chạy bằng RuleChain;
node cảm biến không cần Wi-Fi, gửi qua ESP-NOW.

## Thư mục

```
firmware/
  node_sensor/     firmware node cảm biến (ESP-NOW)
  node_hub/        firmware hub: coreiot.cpp, espnow_link.cpp, tinyml.cpp, web.cpp, ota.cpp, display.cpp
  shared/          gh_proto (gói tin ESP-NOW dùng chung), thư viện DHT20, LCD
tools/             thu thập dữ liệu, train và export model TinyML
coreiot/           hướng dẫn cấu hình device, dashboard, RuleChain, OTA (+ file JSON export)
bot/               trợ lý ảo Telegram (LLM)
docs/              kế hoạch, ảnh, sơ đồ
```

## Yêu cầu

- 2 board YoloUNO (ESP32-S3), cảm biến DHT20, module cảm biến ánh sáng, relay/quạt 5 V, LCD 16x2 I2C (tùy chọn)
- VS Code + PlatformIO (platform `espressif32`, Arduino core 3.x)
- Python 3.10+
- Tài khoản CoreIOT (app.coreiot.io); cho bot: Telegram bot token, Anthropic API key

## Cài đặt và chạy

### 1. Cấu hình CoreIOT
Làm theo [`coreiot/README.md`](coreiot/README.md) mục 1 để tạo device và lấy access token.

### 2. Firmware hub
```bash
cp firmware/node_hub/include/secrets.example.h firmware/node_hub/include/secrets.h
# sửa WIFI_SSID, WIFI_PASS, COREIOT_TOKEN trong secrets.h
# kiểm tra FAN_PIN trong firmware/node_hub/include/config.h
pio run -d firmware/node_hub -t upload
pio device monitor -d firmware/node_hub
```
Log mong đợi: `[WIFI] IP=... ch=N`, `[ESPNOW] ready on channel N`, `[MQTT] connected to CoreIOT`, `[WEB] http://.../`.

### 3. Firmware node cảm biến
```bash
# kiểm tra LIGHT_PIN trong firmware/node_sensor/include/config.h
pio run -d firmware/node_sensor -t upload
```
Bật hub trước. Node cảm biến tự dò kênh: log `[SCAN] hub XX:XX:... ch=N`, sau đó `[DATA] seq=... -> ACK`.

### 4. Model TinyML
```bash
cd tools
python -m venv .venv && .venv/Scripts/activate      # Linux/macOS: source .venv/bin/activate
pip install -r requirements.txt
python collect.py --port COM5 --label normal --minutes 10   # lặp cho normal/hot/dry/humid, mỗi nhãn ≥ 3 phiên
python train.py --version real-v1                           # ghi firmware/node_hub/include/model_data.h
```
Rồi build và nạp lại hub (hoặc phát hành qua OTA). Chạy thử khi chưa có phần cứng: `python synth_data.py` (dữ liệu giả lập, không dùng cho báo cáo).

### 5. Dashboard, RuleChain, cảnh báo, OTA
Theo [`coreiot/README.md`](coreiot/README.md) mục 2–4.

### 6. Trợ lý ảo Telegram
```bash
cd bot
pip install -r requirements.txt
cp .env.example .env      # điền khóa
python bot.py
```

### Web cục bộ
Mở `http://gh-hub.local/` hoặc `http://<IP hub>/` trong cùng mạng Wi-Fi.

## Bảo mật
Không commit `secrets.h` và `.env` (đã có trong `.gitignore`). Bot chỉ phục vụ các chat id trong `TELEGRAM_ALLOWED_CHAT_IDS`.

## Phần dùng lại
- Thư viện `DHT20`, `LiquidCrystal_I2C` và file board `yolo_uno.json`: tài liệu lab của môn học.
- Giao thức MQTT/OTA theo tài liệu ThingsBoard Device API.
- Phần còn lại do tác giả tự viết; mức độ dùng công cụ AI được khai báo trong phụ lục báo cáo.

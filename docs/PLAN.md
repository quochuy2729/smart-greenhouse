# Kế hoạch đồ án – Smart Greenhouse (làm 1 người)

Mô hình kết nối: **IoT Gateway** – hub ESP32-S3 gom dữ liệu từ node ESP-NOW và chuyển tiếp lên CoreIOT;
logic thông minh bằng RuleChain (mục 2.1 của báo cáo phải ghi đúng mô hình này).

## 1. Tính năng (dùng cho mục 1.4 của báo cáo)

| Mã | Mô tả cụ thể, kiểm chứng được | Thiết bị | Mức |
|---|---|---|---|
| F01 | Node cảm biến đo nhiệt độ, độ ẩm (DHT20, I2C) và chuyển động (PIR) mỗi 5 s (đổi được 1–60 s bằng shared attribute `interval_ms`) | Node cảm biến | Bắt buộc |
| F02 | Gửi số đo về hub qua ESP-NOW, tự dò kênh Wi-Fi của hub, gửi lại tối đa 3 lần, tự dò lại khi mất hub | Sensor → Hub | Bắt buộc |
| F03 | Hub (gateway) đẩy telemetry lên CoreIOT qua MQTT, kèm `seq`, `sensor_uptime_s` để đo mất gói và độ trễ; độ trễ cảm biến → CoreIOT < 3 s | Hub, CoreIOT | Bắt buộc |
| F04 | Model TinyML trên hub phân loại 4 trạng thái (normal/hot/dry/humid) từ 4 đặc trưng (xu hướng tính theo phút, không phụ thuộc chu kỳ đo), accuracy cross-validation theo phiên > 90 % (bản nộp: trên dữ liệu giả lập) và cao hơn baseline luật ngưỡng, suy luận < 1 ms | Hub | Bắt buộc |
| F05 | Bộ công cụ thu thập dữ liệu có nhãn qua Serial, train MLP, đánh giá theo phiên, xuất header C, kiểm tra export (`verify_export.py`) | PC (tools/) | Bắt buộc |
| F06 | Dashboard CoreIOT: gauge, biểu đồ (cả điểm sương, VPD), kết quả AI, switch quạt và Auto, chỉnh ngưỡng | CoreIOT | Bắt buộc |
| F07 | RuleChain: tính điểm sương/VPD; tự bật quạt khi 3 mẫu liên tiếp có nhiệt độ > `temp_high`, hoặc AI = hot với `ai_conf ≥ 0.8`, hoặc VPD < 0.45 kPa; tắt khi nhiệt độ < `temp_high` − 1 và VPD ≥ 0.55 kPa; chỉ khi `fan_auto` của thiết bị đang bật. **Bản nộp/demo dùng luật một ngưỡng**: T ≥ `temp_high` bật, T < `temp_high` tắt (coreiot/README §3.5) | CoreIOT → Hub | Bắt buộc |
| F08 | Cảnh báo High Temperature, Mold Risk, Sensor Offline, Hub Offline + thông báo (trung tâm thông báo CoreIOT) | CoreIOT | Bắt buộc |
| F09 | Web server trên hub: xem số đo, bật/tắt quạt, bật/tắt Auto trong LAN, chạy khi mất Internet (router còn) | Hub | Bắt buộc |
| F10 | OTA firmware hub từ CoreIOT, kiểm tra SHA-256, báo `fw_state`/`fw_error`, không lặp OTA khi lỗi (`failed_ver`), rollback khi bản mới không kết nối được | Hub, CoreIOT | Bắt buộc |
| F11 | Điều khiển dự phòng tại hub khi mất kết nối CoreIOT (demo: rút WAN, không rút điện router) | Hub | Mở rộng |
| F12 | Trợ lý ảo Telegram dùng LLM: hỏi số liệu, lịch sử, cảnh báo, ra lệnh bật quạt/đổi ngưỡng; chỉ chat được cấp quyền | PC/Cloud + CoreIOT | Mở rộng |

## 2. Ánh xạ tính năng → mã chấm điểm (mục 2.4)

| Mã | Điểm | Tính năng | Code / cấu hình |
|---|---|---|---|
| T04 | 1.0 | F04 | `firmware/node_hub/src/tinyml.cpp`, `include/model_data.h` |
| T05 | 1.0 | F05 | `tools/collect.py`, `tools/train.py`, `tools/verify_export.py`, `tools/test_features.py` |
| T06 | 1.5 | F02 | `firmware/node_sensor/src/main.cpp`, `firmware/node_hub/src/espnow_link.cpp` |
| T07 | 1.0 | F09 | `firmware/node_hub/src/web.cpp` |
| T11 | 1.0 | F03, F06 | `coreiot/README.md` §1–2, `firmware/node_hub/src/coreiot.cpp` |
| T12 | 1.0 | F07 | `coreiot/README.md` §3.1–3.5, §3.9 |
| T13 | 0.5 | F08 | `coreiot/README.md` §3.6–3.8 |
| T14 | 2.0 | F10 | `firmware/node_hub/src/ota.cpp`, `coreiot/README.md` §4, `tools/release_fw.py` |
| **Tổng** | **9.0** | | trần 8 → dư 1.0 điểm phòng mục bị chấm thiếu |
| N01 | 1.0 | F12 | `bot/` (bỏ, không nhận điểm: chưa kiểm thử) |

Dự kiến: 8 (công nghệ) + 2 (báo cáo) + 1 (nâng cao) = 10, chặn trên 10.
Mục tiêu tối thiểu 9+: công nghệ ≥ 7, báo cáo ≥ 1.5, N01 = 1. Khoản dư 1.0 điểm công nghệ
cho phép một mục bất kỳ ≤ 1đ bị chấm 0 mà vẫn giữ 8/8.

## 3. Thứ tự làm và việc bạn phải tự làm trên phần cứng

| # | Việc | Bằng chứng cần thu |
|---|---|---|
| 1 | Xác nhận chân `FAN_PIN` trên mạch; nạp `node_sensor` và `node_hub`, xem log Serial 2 bên | ảnh mạch thật, log `[SCAN]`, `[ESPNOW]` |
| 2 | Tạo device profile (giữ Root rule chain) + device + dashboard CoreIOT (coreiot/README §1–2) | ảnh dashboard có số liệu thật |
| 3 | RuleChain + alarm + notification (§3), export JSON | ảnh rule chain, ảnh cảnh báo, ảnh email/thông báo/Telegram |
| 4 | Thu dữ liệu thật 4 nhãn × **≥ 4 phiên** × 10 phút (mỗi phiên khác thời điểm/vị trí, ghi `--note`), chuyển `synth_*` ra khỏi `tools/data/raw/`, `train.py`, `verify_export.py` | `tools/out/confusion_matrix.png`, `report.txt` (mean ± std, baseline), output `verify_export` |
| 5 | Nạp model thật, xem `ai_state` trên dashboard và LCD | ảnh/video |
| 6 | OTA lên 1.0.1 mang model mới (`release_fw.py`, §4), thêm một lần OTA lỗi có chủ đích (sai checksum) | log trước/sau, ảnh trang OTA, `fw_state`, `fw_error` |
| 7 | Web local (`http://gh-hub.local/`) | ảnh chụp điện thoại |
| 8 | Bot Telegram | ảnh hội thoại hỏi số liệu + ra lệnh bật quạt, log `tool set_fan(...)`, tin đẩy cảnh báo |
| 9 | Đo đạc chương 4 (mục 4 dưới) | bảng số liệu |
| 10 | Quay video 5–10 phút theo đúng thứ tự mã T/N, ghi timestamp vào bảng tự đánh giá | link video |

## 4. Đo đạc cho chương 4

| Chỉ số | Cách đo | Mục tiêu |
|---|---|---|
| Tỉ lệ mất gói ESP-NOW | `espnow_loss_pct` sau 2 phút (~120 gói, 1 gói/s), ở 3 khoảng cách (1 m, 5 m, 10 m/xuyên tường); đối chiếu bằng khoảng trống của `seq` trong lịch sử telemetry | < 2 % ở 5 m |
| Độ trễ cảm biến → CoreIOT | node cảm biến nối PC, `pio device monitor --filter time` ghi thời điểm log `[DATA] seq=N`; lấy timestamp server của telemetry có cùng `seq=N` (REST/Export CSV); độ trễ = ts server − thời điểm log (đồng hồ PC đồng bộ NTP), 20 lần. `sensor_uptime_s` dùng để kiểm tra không lẫn gói | < 3 s |
| Độ trễ lệnh dashboard → quạt | bấm switch, đo đến log `[FAN]`, 20 lần | < 2 s |
| Độ chính xác TinyML | cross-validation theo phiên (`report.txt`: mean ± std, confusion matrix out-of-fold) so với baseline luật ngưỡng | > 90 %, cao hơn baseline |
| Thời gian suy luận | `ai_infer_us` | < 1 ms |
| Thời gian OTA | log `[OTA] ghi xong ... ms` + thời gian khởi động lại, 5 lần | ghi nhận |
| Thời gian phản hồi cảnh báo | từ lúc vượt ngưỡng (log Serial) đến lúc nhận thông báo (email/Telegram), 10 lần; bản đầy đủ có debounce 3 mẫu, bản demo không có | < 30 s (≈ 3 chu kỳ đo + 15 s chu kỳ bot) |
| Điều khiển dự phòng (F11) | rút WAN của router (router vẫn chạy), đo thời gian tới khi hub tự điều khiển quạt (log `local-fallback`) và web vẫn phản hồi | ghi nhận |

Lưu ý demo F09/F11: chỉ cắt Internet (rút dây WAN), **không rút điện router**. Mất router làm hub quét lại
kênh Wi-Fi, node cảm biến (đứng ở kênh cũ) có thể mất liên lạc qua ESP-NOW.

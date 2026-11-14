# Kế hoạch đồ án – Smart Greenhouse (làm 1 người)

## 1. Tính năng (dùng cho mục 1.4 của báo cáo)

| Mã | Mô tả cụ thể, kiểm chứng được | Thiết bị | Mức |
|---|---|---|---|
| F01 | Node cảm biến đo nhiệt độ, độ ẩm (DHT20, I2C) và ánh sáng mỗi 5 s (đổi được 1–60 s) | Node cảm biến | Bắt buộc |
| F02 | Gửi số đo về hub qua ESP-NOW, tự dò kênh Wi-Fi của hub, gửi lại tối đa 3 lần, tự dò lại khi mất hub | Sensor → Hub | Bắt buộc |
| F03 | Hub đẩy telemetry lên CoreIOT qua MQTT, độ trễ cảm biến → dashboard < 3 s | Hub, CoreIOT | Bắt buộc |
| F04 | Model TinyML trên hub phân loại 4 trạng thái (normal/hot/dry/humid) từ 5 đặc trưng, accuracy > 90 % trên dữ liệu thật, suy luận < 1 ms | Hub | Bắt buộc |
| F05 | Bộ công cụ thu thập dữ liệu có nhãn qua Serial, train MLP, xuất header C | PC (tools/) | Bắt buộc |
| F06 | Dashboard CoreIOT: gauge, biểu đồ, kết quả AI, switch quạt, chỉnh ngưỡng | CoreIOT | Bắt buộc |
| F07 | RuleChain tự bật quạt khi nhiệt độ > `temp_high` hoặc AI = hot (chế độ auto), tắt khi < `temp_high` − 1 | CoreIOT → Hub | Bắt buộc |
| F08 | Cảnh báo High Temperature, Mold Risk, Sensor Offline + thông báo (web/email) | CoreIOT | Bắt buộc |
| F09 | Web server trên hub: xem số đo, bật/tắt quạt, bật/tắt auto trong LAN, chạy cả khi mất Internet | Hub | Bắt buộc |
| F10 | OTA firmware hub từ CoreIOT, kiểm tra SHA-256, báo `fw_state` | Hub, CoreIOT | Bắt buộc |
| F11 | Điều khiển dự phòng tại hub khi mất kết nối CoreIOT | Hub | Mở rộng |
| F12 | Trợ lý ảo Telegram dùng LLM: hỏi số liệu, lịch sử, cảnh báo, ra lệnh bật quạt/đổi ngưỡng | PC/Cloud + CoreIOT | Mở rộng |

## 2. Ánh xạ tính năng → mã chấm điểm (mục 2.4)

| Mã | Điểm | Tính năng | Code / cấu hình |
|---|---|---|---|
| T04 | 1.0 | F04 | `firmware/node_hub/src/tinyml.cpp`, `include/model_data.h` |
| T05 | 1.0 | F05 | `tools/collect.py`, `tools/train.py` |
| T06 | 1.5 | F02 | `firmware/node_sensor/src/main.cpp`, `firmware/node_hub/src/espnow_link.cpp` |
| T07 | 1.0 | F09 | `firmware/node_hub/src/web.cpp` |
| T11 | 1.0 | F03, F06 | `coreiot/README.md` §1–2, `firmware/node_hub/src/coreiot.cpp` |
| T12 | 1.0 | F07 | `coreiot/README.md` §3 |
| T13 | 0.5 | F08 | `coreiot/README.md` §3.5–3.6 |
| T14 | 2.0 | F10 | `firmware/node_hub/src/ota.cpp`, `coreiot/README.md` §4 |
| **Tổng** | **9.0** | | trần 8 → dư 1.0 điểm phòng mục bị chấm thiếu |
| N01 | 1.0 | F12 | `bot/` |

Dự kiến: 8 (công nghệ) + 2 (báo cáo) + 1 (nâng cao) = 10, chặn trên 10.
Mục tiêu tối thiểu 9+: công nghệ ≥ 7, báo cáo ≥ 1.5, N01 = 1. Khoản dư 1.0 điểm công nghệ
cho phép một mục bất kỳ ≤ 1đ bị chấm 0 mà vẫn giữ 8/8.

## 3. Thứ tự làm và việc bạn phải tự làm trên phần cứng

| # | Việc | Bằng chứng cần thu |
|---|---|---|
| 1 | Nạp `node_sensor` và `node_hub`, xem log Serial 2 bên | ảnh mạch thật, log `[SCAN]`, `[ESPNOW]` |
| 2 | Tạo device + dashboard CoreIOT (coreiot/README §1–2) | ảnh dashboard có số liệu thật |
| 3 | RuleChain + alarm + notification (§3) | ảnh rule chain, ảnh cảnh báo, ảnh email/thông báo |
| 4 | Thu dữ liệu thật 4 nhãn × ≥ 3 phiên × 10 phút, xóa `synth_*`, train lại | `tools/out/confusion_matrix.png`, `report.txt` |
| 5 | Nạp model thật, xem `ai_state` trên dashboard và LCD | ảnh/video |
| 6 | OTA lên 1.0.1 mang model mới (§4) | log trước/sau, ảnh trang OTA, `fw_state` |
| 7 | Web local (`http://gh-hub.local/`) | ảnh chụp điện thoại |
| 8 | Bot Telegram | ảnh hội thoại hỏi số liệu + ra lệnh bật quạt |
| 9 | Đo đạc chương 4 (mục 4 dưới) | bảng số liệu |
| 10 | Quay video 5–10 phút theo đúng thứ tự mã T/N, ghi timestamp vào bảng tự đánh giá | link video |

## 4. Đo đạc cho chương 4

| Chỉ số | Cách đo | Mục tiêu |
|---|---|---|
| Tỉ lệ mất gói ESP-NOW | `espnow_loss_pct` sau ≥ 1000 gói, ở 3 khoảng cách (1 m, 5 m, 10 m/xuyên tường) | < 2 % ở 5 m |
| Độ trễ cảm biến → dashboard | so `uptime`/thời gian log Serial với timestamp telemetry, 20 lần | < 3 s |
| Độ trễ lệnh dashboard → quạt | bấm switch, đo đến log `[FAN]`, 20 lần | < 2 s |
| Độ chính xác TinyML | test set theo phiên (`report.txt`) | > 90 % |
| Thời gian suy luận | `ai_infer_us` | < 1 ms |
| Thời gian OTA | log `[OTA] ghi xong ... ms` + thời gian khởi động lại, 5 lần | ghi nhận |
| Thời gian phản hồi cảnh báo | từ lúc vượt ngưỡng đến lúc nhận thông báo, 10 lần | < 10 s |

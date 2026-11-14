# Cấu hình CoreIOT (T11, T12, T13, T14)

Làm lần lượt trên https://app.coreiot.io. Chụp màn hình từng bước để đưa vào báo cáo (mục 3.6).

## 1. Device profile và device (T11)

1. **Profiles → Device profiles → +**: tên `Greenhouse Hub`, transport **MQTT**, rule chain mặc định `Greenhouse Logic` (tạo ở bước 3, quay lại gán sau).
2. **Entities → Devices → +**: tên `gh-hub-01`, profile `Greenhouse Hub`.
3. Mở device → **Copy access token** → dán vào `firmware/node_hub/include/secrets.h` (`COREIOT_TOKEN`).
4. Tab **Attributes → Shared attributes**, thêm:

| Key | Kiểu | Giá trị | Ý nghĩa |
|---|---|---|---|
| `fan_auto` | Boolean | true | RuleChain được tự bật/tắt quạt |
| `temp_high` | Double | 32 | ngưỡng nhiệt độ bật quạt + cảnh báo |
| `interval_ms` | Integer | 5000 | chu kỳ đo của node cảm biến |

Khi sửa các giá trị này trên dashboard, hub nhận ngay (log `[ATTR] ...`).

### Telemetry hub gửi lên

`temperature, humidity, light, sensor_ok, sensor_online, ai_state, ai_class, ai_conf, ai_infer_us, fan, fan_source, fan_auto, temp_high, interval_ms, espnow_rx, espnow_lost, espnow_loss_pct, espnow_rssi, espnow_retries, wifi_rssi, heap, fw_state, current_fw_title, current_fw_version`

### RPC hub hiểu

| Method | params | Dùng cho |
|---|---|---|
| `setFan` | `true/false` hoặc `{"on":true,"source":"rulechain"}` | switch trên dashboard, RuleChain |
| `getFan` | – | switch đọc trạng thái |
| `setAuto` / `getAuto` | `true/false` | switch chế độ auto |
| `setInterval` | số ms | đổi chu kỳ đo (truyền tiếp xuống node cảm biến qua ESP-NOW) |
| `reboot` | – | khởi động lại hub |

## 2. Dashboard (T11)

**Dashboards → + → "Smart Greenhouse"**. Gợi ý widget (alias: Single entity `gh-hub-01`):

| Widget | Key | Ghi chú |
|---|---|---|
| Analogue/Digital gauge | `temperature`, `humidity` | |
| Time series chart | `temperature`, `humidity`, `light` | 1 giờ gần nhất |
| Card / Label | `ai_state`, `ai_conf` | kết quả TinyML |
| Control → Switch | RPC `setFan` / `getFan` | bật tắt quạt từ xa |
| Control → Switch | RPC `setAuto` / `getAuto` | |
| Input → Update shared attribute | `temp_high`, `interval_ms` | đổi ngưỡng từ xa |
| Time series chart | `espnow_loss_pct`, `espnow_rssi` | chất lượng liên kết ESP-NOW |
| Alarms table | | cảnh báo từ RuleChain |
| Firmware (OTA) widget hoặc Card | `fw_state`, `current_fw_version` | |

Sau khi xong: **Export dashboard** (JSON) → lưu vào `coreiot/dashboard.json` để nộp kèm.

## 3. Rule chain `Greenhouse Logic` (T12, T13)

**Rule chains → + → Greenhouse Logic**. Trong *Root Rule Chain*, sau node `Message Type Switch` nhánh **Post telemetry**, nối thêm node **Rule chain** trỏ tới `Greenhouse Logic` (giữ nguyên nhánh Save Timeseries).

Chọn ngôn ngữ script **JavaScript** cho các node dưới đây.

```
Input
 └─► [Originator attributes] lấy shared: fan_auto, temp_high
      ├─► [Script filter: hasTemp] ──True──► [Switch: temp vs ngưỡng]
      │                                      ├─ "high"   ─► [Create alarm: High Temperature] ─► (Notification)
      │                                      │            └► [Script: need fan on?] ─► [RPC call request]
      │                                      └─ "normal" ─► [Clear alarm: High Temperature]
      │                                                   └► [Script: need fan off?] ─► [RPC call request]
      ├─► [Script filter: humid AI] ──True──► [Create alarm: Mold Risk]   / False ─► [Clear alarm: Mold Risk]
      └─► [Script filter: sensor offline] ──True──► [Create alarm: Sensor Offline] / False ─► [Clear alarm]
```

### 3.1 Originator attributes
- Shared attributes: `fan_auto, temp_high` → vào metadata thành `shared_fan_auto`, `shared_temp_high`.

### 3.2 Script filter `hasTemp`
```js
return msg.temperature !== undefined && msg.temperature !== null;
```

### 3.3 Switch `temp vs ngưỡng`
```js
var th = parseFloat(metadata.shared_temp_high || '32');
if (msg.temperature > th || msg.ai_state === 'hot') return ['high'];
if (msg.temperature < th - 1) return ['normal'];
return [];   // vùng trễ: không làm gì, tránh bật/tắt liên tục
```

### 3.4 Transformation `need fan on?` (nối tiếp là Script filter rồi RPC)
Dùng node **Script filter** trước:
```js
return metadata.shared_fan_auto !== 'false' && msg.fan === false;
```
rồi node **Script transformation**:
```js
return {
  msg: { method: 'setFan', params: { on: true, source: 'rulechain' } },
  metadata: metadata,
  msgType: 'RPC_CALL_REQUEST'
};
```
rồi node **RPC call request** (timeout 10 s).

`need fan off?` giống hệt nhưng điều kiện `msg.fan === true` và `on: false`.

### 3.5 Alarm (T13)
- **Create alarm** `High Temperature`, severity **MAJOR**, details:
  ```js
  return { temperature: msg.temperature, threshold: metadata.shared_temp_high, ai: msg.ai_state };
  ```
- **Clear alarm** cùng type ở nhánh `normal`.
- `Mold Risk` (filter `return msg.ai_state === 'humid';`) severity WARNING.
- `Sensor Offline` (filter `return msg.sensor_online === false;`) severity CRITICAL.

### 3.6 Gửi thông báo
**Notification center → Rules → +**: trigger **Alarm**, alarm types `High Temperature, Mold Risk, Sensor Offline`, gửi tới **Web + Email** (hoặc Telegram/Slack nếu tài khoản CoreIOT có). Thông báo nhận được là bằng chứng cho T13; chụp lại cả email/thông báo trên web.

Export rule chain (JSON) → `coreiot/rulechain_greenhouse.json`.

## 4. OTA (T14)

1. Sửa `FW_VERSION` trong `firmware/node_hub/include/config.h` (ví dụ `1.0.1`), build:
   `pio run -d firmware/node_hub` → file `firmware/node_hub/.pio/build/yolo_uno/firmware.bin`.
2. **Advanced features → OTA updates → +**: title `gh_hub` (phải trùng `FW_TITLE`), version `1.0.1`, type Firmware, profile `Greenhouse Hub`, upload `firmware.bin`, checksum **SHA-256** (để CoreIOT tự tính).
3. Mở device (hoặc device profile) → chọn firmware `gh_hub 1.0.1` → Save.
4. Hub nhận shared attribute `fw_*`, log và telemetry `fw_state` lần lượt:
   `DOWNLOADING → DOWNLOADED → VERIFIED → UPDATING → (khởi động lại) → UPDATED`, `current_fw_version = 1.0.1`.
5. Bằng chứng: ảnh trang OTA, log Serial trước/sau, biểu đồ `fw_state`, web local hiện `fw 1.0.1`.

Gợi ý demo hay: bản 1.0.1 mang **model TinyML mới** (train lại bằng dữ liệu mới) → OTA vừa cập nhật firmware vừa cập nhật model; attribute `model_version` đổi theo.

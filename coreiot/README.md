# Cấu hình CoreIOT (T11, T12, T13, T14)

Làm lần lượt trên https://app.coreiot.io. Chụp màn hình từng bước để đưa vào báo cáo (mục 3.6).

Tài liệu này là **hợp đồng** giữa firmware hub, RuleChain, dashboard và bot: mọi tên key telemetry,
RPC và giá trị trạng thái dưới đây phải khớp từng chữ với `firmware/node_hub/src/coreiot.cpp`,
`firmware/node_hub/src/ota.cpp` và `bot/`.

## 1. Device profile và device (T11)

1. **Profiles → Device profiles → +**: tên `Greenhouse Hub`, transport **MQTT**.
   **Để trống ô "Default rule chain"** (profile dùng *Root Rule Chain*). Không gán `Greenhouse Logic`
   ở đây: nếu gán, mọi message của device đi thẳng vào chain đó và bỏ qua Root, nên không qua node
   **Save Timeseries**, dashboard sẽ trống và `fw_state` không được lưu. `Greenhouse Logic` được gọi từ
   Root ở mục 3.
2. **Entities → Devices → +**: tên `gh-hub-01`, profile `Greenhouse Hub`.
3. Mở device → **Copy access token** → dán vào `firmware/node_hub/include/secrets.h` (`COREIOT_TOKEN`).
4. Tab **Attributes → Shared attributes**, thêm:

| Key | Kiểu | Giá trị | Ý nghĩa |
|---|---|---|---|
| `temp_high` | Double | 32 | ngưỡng nhiệt độ bật quạt và cảnh báo High Temperature |
| `interval_ms` | Integer | 5000 | chu kỳ đo của node cảm biến (1000–60000) |

5. Tab **Attributes → Server attributes**, thêm:

| Key | Kiểu | Giá trị | Ý nghĩa |
|---|---|---|---|
| `inactivityTimeout` | Integer | 120000 | ms; quá thời gian này không có message nào từ hub thì CoreIOT sinh *Inactivity Event* (alarm `Hub Offline`, mục 3.7) |
| `high_count` | Integer | 0 | do RuleChain tự ghi (mục 3.5): số mẫu liên tiếp ở nhánh cần bật quạt. Không cần tạo tay |

Khi sửa shared attribute trên dashboard, hub nhận ngay (log `[ATTR] ...`). Shared attribute `fw_*`
do trang OTA tự gán (mục 4), không tạo tay.

> **Template (T11).** Device profile `Greenhouse Hub` là *template cấu hình* cho mọi hub: transport,
> rule chain (Root), firmware OTA gán theo profile. Thêm hub mới chỉ cần tạo device với profile này.
> Trên dashboard, alias tổng quan dùng **Entity type = Device, Device type = `Greenhouse Hub`** để hub
> mới tự hiện ra mà không sửa dashboard (xem mục 2).

### 1.1 Nguồn sự thật của từng tham số

Mỗi tham số chỉ có **một** nơi lưu gốc. Nơi khác chỉ đọc hoặc gửi yêu cầu đổi tới nơi gốc.

| Tham số | Nguồn sự thật | Ai được đổi, bằng cách nào | Ai đọc |
|---|---|---|---|
| `fan_auto` | **thiết bị** (NVS của hub) | RPC `setAuto` (switch Auto trên dashboard), web `/api/auto` | RuleChain đọc `msg.fan_auto` trong gói số đo; dashboard đọc qua RPC `getAuto`; bot đọc telemetry |
| `temp_high` | **server** (shared attribute) | dashboard (widget Update shared attribute), bot (`set_temp_threshold`) | hub (nhận khi đổi và khi kết nối lại), RuleChain (`metadata.shared_temp_high`), web chỉ hiển thị |
| `interval_ms` | **server** (shared attribute) | dashboard (widget Update shared attribute) | hub, truyền tiếp xuống node cảm biến qua ESP-NOW |
| `fan` (quạt bật/tắt) | thiết bị | RPC `setFan` (dashboard, RuleChain, bot), web `/api/fan`, điều khiển dự phòng khi mất MQTT | mọi nơi qua telemetry `fan`, `fan_source` |

`fan_auto` **không** còn là shared attribute: hub không đọc nó từ server nữa, nên tắt Auto trên web hay
dashboard không bị server ghi đè khi kết nối lại. Chu kỳ đo chỉ đổi qua shared attribute `interval_ms`
(không dùng RPC), vì giá trị đổi bằng đường khác sẽ bị shared attribute ghi đè khi hub kết nối lại.

### 1.2 Telemetry hub gửi lên

Hub gửi ba loại gói lên `v1/devices/me/telemetry`. Chỉ **gói số đo** có `sensor_online` và `ai_state`;
các gói còn lại không bao giờ có hai key này (RuleChain dựa vào đó để không xóa nhầm alarm, mục 3.6).

| Gói | Khi nào gửi | Key |
|---|---|---|
| **Số đo** (sensor online) | mỗi gói DATA từ node cảm biến (tối đa 1 gói / 2 s) | `temperature`, `humidity`, `motion`, `sensor_ok`, `sensor_online`, `ai_state`, `ai_class`, `ai_conf`, `ai_infer_us`, `fan`, `fan_auto`, `temp_high`, `seq`, `sensor_uptime_s`, `espnow_rx`, `espnow_lost`, `espnow_loss_pct`, `espnow_rssi`, `espnow_retries`, `wifi_rssi`, `heap` |
| **Số đo – heartbeat** (sensor offline) | **mỗi 30 s** khi không có gói DATA | `sensor_online` (=`false`), `ai_state` (=`"unknown"`), `ai_class` (=`-1`), `ai_conf` (=`0`), `fan`, `fan_auto`, `temp_high`, `espnow_rx`, `espnow_lost`, `espnow_loss_pct`, `espnow_rssi`, `espnow_retries`, `wifi_rssi`, `heap`. **Không có** `temperature`, `humidity`, `motion`, `sensor_ok`, `ai_infer_us` (số đo cũ không được gửi lại); `seq`, `sensor_uptime_s` nếu có thì là giá trị của gói DATA cuối cùng |
| **Trạng thái** | khi quạt, Auto hoặc cấu hình đổi, và mỗi lần MQTT kết nối | `fan`, `fan_source`, `fan_auto`, `temp_high`, `interval_ms` |
| **Firmware** | `current_fw_*` khi khởi động/kết nối; `fw_state`, `fw_error` trong lúc OTA | `current_fw_title`, `current_fw_version`, `fw_state`, `fw_error` |

Quy ước giá trị:

| Key | Giá trị |
|---|---|
| `sensor_online` | `true` khi có gói DATA trong khoảng timeout `max(SENSOR_TIMEOUT_MS, 3 × interval_ms + 2000)` ms (30 s với chu kỳ 5 s, 182 s với chu kỳ 60 s) |
| khi `sensor_online=false` | gói số đo (heartbeat) **không có** `temperature`, `humidity`; `ai_state="unknown"`, `ai_class=-1` (danh sách key đầy đủ ở bảng trên) |
| `ai_state` | `normal`, `hot`, `dry`, `humid` (kết quả TinyML), hoặc `unknown` khi không có dữ liệu |
| `ai_conf` | xác suất softmax của lớp thắng, 0–1 |
| `fan_source` | một trong `boot`, `web`, `coreiot`, `rulechain`, `assistant`, `local-fallback` (giá trị lạ quy về `coreiot`) |
| `seq` | số thứ tự gói của node cảm biến (uint32, dùng đo mất gói và độ trễ) |
| `sensor_uptime_s` | thời gian chạy của node cảm biến lúc gửi gói, giây (uint32) |
| `fw_state` | một trong `DOWNLOADING`, `DOWNLOADED`, `VERIFIED`, `UPDATING`, `UPDATED`, `FAILED` |
| `fw_error` | chỉ đi kèm `FAILED`, một trong các chuỗi ở mục 4.3 |

Telemetry **do RuleChain sinh** (không phải hub gửi): `dew_point` (°C) và `vpd_kpa` (kPa), mục 3.4.

Client attribute hub gửi khi kết nối: `ip`, `mac`, `wifi_channel`, `fw_title_running`,
`fw_version_running`, `model_version`.

### 1.3 RPC hub hiểu

| Method | params | Phản hồi | Dùng cho |
|---|---|---|---|
| `setFan` | `true/false` hoặc `{"on": bool, "source": "rulechain"\|"assistant"}` | `{"fan": bool, "fan_auto": bool}` | switch quạt trên dashboard, RuleChain, bot |
| `setFan` khi `source=="rulechain"` và `fan_auto==false` | như trên | `{"fan": bool, "fan_auto": false, "ignored": "auto_off"}` (quạt **không** đổi) | chặn RuleChain khi người dùng đã tắt Auto |
| `getFan` | – | `true/false` | switch quạt đọc trạng thái |
| `setAuto` | `true/false` | `{"fan_auto": bool}` | switch chế độ Auto (lưu vào NVS của hub) |
| `getAuto` | – | `true/false` | switch Auto đọc trạng thái |
| `reboot` | – | `{"ok": true}` | khởi động lại hub |

`source` chỉ nhận `rulechain` hoặc `assistant`; thiếu `source` (switch dashboard gửi bool) thì
`fan_source="coreiot"`.

## 2. Dashboard (T11)

**Dashboards → + → "Smart Greenhouse"**. Tạo hai alias:

| Alias | Loại | Dùng cho |
|---|---|---|
| `hub` | Single entity `gh-hub-01` (hoặc *Entity from dashboard state* nếu có nhiều hub) | widget điều khiển (RPC cần đúng một device) |
| `all_hubs` | Device type `Greenhouse Hub` | bảng tổng quan, alarm của mọi hub (hub mới tự hiện) |

Gợi ý widget:

| Widget | Alias | Key / RPC | Ghi chú |
|---|---|---|---|
| Analogue/Digital gauge | `hub` | `temperature`, `humidity` | |
| Time series chart | `hub` | `temperature`, `humidity`, `dew_point` | 1 giờ gần nhất; điểm sương do RuleChain tính |
| Time series chart | `hub` | `vpd_kpa` | vạch tham chiếu 0.45 và 1.25 kPa |
| Card / Label | `hub` | `ai_state`, `ai_conf` | kết quả TinyML |
| Card | `hub` | `fan`, `fan_source`, `fan_auto` | ai vừa bật/tắt quạt |
| Control → Switch | `hub` | RPC `setFan` / `getFan` | bật tắt quạt từ xa |
| Control → Switch | `hub` | RPC `setAuto` / `getAuto` | chế độ Auto (nguồn sự thật ở thiết bị) |
| Input → Update shared attribute | `hub` | `temp_high`, `interval_ms` | đổi ngưỡng và chu kỳ đo từ xa |
| Time series chart | `hub` | `espnow_loss_pct`, `espnow_rssi` | chất lượng liên kết ESP-NOW |
| Entities table | `all_hubs` | `temperature`, `sensor_online`, `current_fw_version` | tổng quan |
| Alarms table | `all_hubs` | | cảnh báo từ RuleChain |
| Firmware (OTA) widget hoặc Card | `hub` | `fw_state`, `fw_error`, `current_fw_version` | |

Bằng chứng "remotely": quay thao tác bấm switch từ điện thoại dùng 4G (khác mạng LAN của hub).

Sau khi xong: **Export dashboard** (JSON) → lưu vào `coreiot/dashboard.json` để nộp kèm.

## 3. Rule chain `Greenhouse Logic` (T12, T13)

### 3.0 Nối từ Root Rule Chain

Profile dùng Root (mục 1, bước 1). Trong **Root Rule Chain**:

```
Input ─► [Message Type Switch]
           ├─ Post telemetry ─► [Save Timeseries]                         (giữ nguyên, có sẵn)
           ├─ Post telemetry ─► [Rule chain: Greenhouse Logic]             (thêm mới)
           ├─ Inactivity Event ─► [Create alarm: Hub Offline]              (thêm mới, mục 3.7)
           └─ Activity Event   ─► [Clear alarm: Hub Offline]               (thêm mới, mục 3.7)
```

Tức là: Root → Message Type Switch → nhánh **Post telemetry** đi **song song** tới node
**Save Timeseries** (lưu dữ liệu) **và** node **Rule chain** trỏ tới `Greenhouse Logic` (xử lý thông
minh). Không xóa node Save Timeseries và các nhánh khác của Root.

### 3.1 Sơ đồ `Greenhouse Logic`

**Rule chains → + → Greenhouse Logic**. Chọn ngôn ngữ script **JavaScript** cho mọi node script
(trong TB 3.5+ mặc định là TBEL, phải đổi sang JavaScript). Dòng comment đầu mỗi script là tên node.

```
Input
 ├─► [F1 filter: hasSensorFlag] ─True─► [F2 filter: sensorOffline] ─True──► [Create alarm: Sensor Offline]
 │                                                                  └False─► [Clear alarm: Sensor Offline]
 ├─► [F3 filter: hasAI] ─True─► [F4 filter: moldRisk] ─True──► [Create alarm: Mold Risk]
 │                                                     └False─► [Clear alarm: Mold Risk]
 └─► [F5 filter: hasTemp] ─True─► [Originator attributes: shared temp_high, server high_count]
                                    └─Success─► [T1 transformation: derive] (thêm dew_point, vpd_kpa)
                                                  ├─Success─► [T2 transformation: pickDerived] ─► [Save Timeseries]
                                                  └─Success─► [S1 switch: zone]
                                                                ├─ high, vent ─► [F6 filter: needFanOn] ─True─► [T3 rpcOn] ─► [RPC call request]
                                                                │             ─► [T4 transformation: incHigh] ─► [Save attributes (server)]
                                                                ├─ high       ─► [F7 filter: alarmHigh] ─True─► [Create alarm: High Temperature]
                                                                ├─ normal     ─► [F8 filter: needFanOff] ─True─► [T5 rpcOff] ─► [RPC call request]
                                                                │             ─► [Clear alarm: High Temperature]
                                                                │             ─► [F9 filter: countNonZero] ─True─► [T6 resetHigh] ─► [Save attributes (server)]
                                                                └─ hold       ─► [F9 filter: countNonZero] (cùng node trên)
```

Một link có thể mang nhiều nhãn (ví dụ link S1 → F6 mang cả `high` và `vent`). Các node script nhận
`msg`, `metadata`, `msgType`; mọi giá trị trong `metadata` là **chuỗi**, nên script luôn `parseFloat`/
`parseInt` khi đọc và `String(...)` khi ghi.

### 3.2 Hai filter chặn xóa nhầm alarm (Sensor Offline, Mold Risk)

Gói trạng thái và gói firmware không có `sensor_online`/`ai_state`. Nếu filter alarm chạy cả với
chúng thì `msg.sensor_online === false` ra False và đi vào **Clear alarm**, xóa nhầm alarm đang đúng.
Vì vậy mỗi alarm có một filter "guard" đứng trước.

```js
// F1 hasSensorFlag – chỉ gói số đo mới có sensor_online
return msg.sensor_online !== undefined;
```
```js
// F2 sensorOffline – True: Create alarm Sensor Offline, False: Clear alarm Sensor Offline
return msg.sensor_online === false;
```
```js
// F3 hasAI – chỉ gói số đo có ai_state; 'unknown' (sensor offline) thì giữ nguyên alarm
return msg.ai_state !== undefined && msg.ai_state !== 'unknown';
```
```js
// F4 moldRisk – True: Create alarm Mold Risk, False: Clear alarm Mold Risk
return msg.ai_state === 'humid';
```

Khi sensor offline, hub vẫn gửi gói số đo mỗi 30 s với `sensor_online=false` (heartbeat), nên alarm
Sensor Offline không bị gói khác xóa và tự xóa ngay khi có gói `sensor_online=true`.

### 3.3 Filter `hasTemp` và Originator attributes

```js
// F5 hasTemp – gói offline không có temperature/humidity nên không vào nhánh điều khiển
return msg.temperature !== undefined && msg.temperature !== null &&
       msg.humidity !== undefined && msg.humidity !== null;
```

Node **Originator attributes** (Enrichment): *Shared attributes* `temp_high`, *Server attributes*
`high_count`. Kết quả vào metadata thành `shared_temp_high` và `ss_high_count` (chưa có thì không có
key, script tự dùng giá trị mặc định).

### 3.4 Dẫn xuất vật lý: điểm sương và VPD (T12)

Node **Script transformation** `derive` tính điểm sương và độ thiếu hụt áp suất hơi (VPD) từ
`temperature` (°C) và `humidity` (%RH), gắn vào msg. Đồng thời chuẩn hóa ngưỡng và bộ đếm vào metadata
để các node sau dùng chung.

Công thức (Magnus–Tetens với hằng số của FAO-56, Allen và cộng sự, 1998, chương 3):

| Đại lượng | Công thức | Nguồn |
|---|---|---|
| Áp suất hơi bão hòa | e_s(T) = 0.6108 · exp(17.27·T / (T + 237.3)) kPa | FAO-56, phương trình 11 |
| Áp suất hơi thực | e_a = e_s(T) · RH / 100 | FAO-56, phương trình 19 (dạng một lần đo) |
| VPD | VPD = e_s − e_a (kPa) | FAO-56, mục "Vapour pressure deficit (e_s − e_a)" |
| Điểm sương | T_d = 237.3 · ln(e_a/0.6108) / (17.27 − ln(e_a/0.6108)) °C | đảo phương trình 14 (e_a = e°(T_dew)) |

Kiểm tra nhanh: T = 25 °C, RH = 60 % → e_s = 3.168 kPa, VPD = 1.267 kPa, T_d = 16.7 °C.

```js
// T1 derive – dew_point, vpd_kpa theo FAO-56 (Magnus–Tetens); metadata.th, metadata.prev_high_count
var T = parseFloat(msg.temperature);
var RH = Math.min(100, Math.max(1, parseFloat(msg.humidity)));   // tránh ln(0)
var th = parseFloat(metadata.shared_temp_high);
if (isNaN(th)) th = parseFloat(msg.temp_high);                     // hub cũng gửi temp_high trong gói số đo
if (isNaN(th)) th = 32;
var prev = parseInt(metadata.ss_high_count, 10);
metadata.th = String(th);
metadata.prev_high_count = String(isNaN(prev) ? 0 : prev);

var es = 0.6108 * Math.exp(17.27 * T / (T + 237.3));   // kPa, FAO-56 pt. 11
var ea = es * RH / 100;                                 // kPa, FAO-56 pt. 19
var a = Math.log(ea / 0.6108);
msg.dew_point = Math.round(237.3 * a / (17.27 - a) * 10) / 10;   // °C, đảo FAO-56 pt. 14
msg.vpd_kpa = Math.round((es - ea) * 1000) / 1000;               // kPa
return {msg: msg, metadata: metadata, msgType: msgType};
```

Lưu hai đại lượng mới thành timeseries (chỉ hai key này, không lưu lại toàn bộ gói):

```js
// T2 pickDerived – nối tiếp là node Save Timeseries
return {msg: {dew_point: msg.dew_point, vpd_kpa: msg.vpd_kpa}, metadata: metadata, msgType: msgType};
```

**Quy tắc thông gió theo VPD.** VPD thấp nghĩa là không khí gần bão hòa: lá không thoát hơi nước, dễ
đọng sương và nấm mốc. Khuyến nghị cho nhà kính thường nằm trong khoảng **0.45–1.25 kPa** (Prenger và
Ling, *Greenhouse Condensation Control: Understanding and Using Vapor Pressure Deficit*, Ohio State
University Extension, Fact Sheet AEX-800). Vì vậy khi `vpd_kpa < 0.45` RuleChain coi là "cần thông gió"
(nhánh `vent`, bật quạt nếu Auto bật) và chỉ cho tắt quạt khi `vpd_kpa ≥ 0.55` (vùng trễ 0.1 kPa).
Đây là ngưỡng tham khảo, chỉnh theo cây trồng.

### 3.5 Switch điều khiển quạt, có chống dao động (T12)

> **Cấu hình đang chạy cho demo (2026-12-17)** – khác bản đầy đủ mô tả bên dưới:
> - `S1 zone`: làm tròn 0.1 °C, `T >= temp_high` → `high` (bật), `T < temp_high` → `normal` (tắt). Không dùng `vent`/`hold`, không dùng AI.
> - `F6 needFanOn`: `return msg.fan_auto === true && msg.fan === false;` (1 mẫu, không debounce).
> - `F7 alarmHigh`: `return true;` (alarm ngay mẫu đầu tiên).
> - Hub (`local_fallback_control`) dùng cùng quy tắc, `FAN_HYSTERESIS = 0`.
>
> Muốn về bản đầy đủ: dán lại script S1, F6, F7 ở dưới vào rule chain `Greenhouse Logic`.

```js
// S1 zone – trả về đúng một nhánh: high | vent | normal | hold
var T = parseFloat(msg.temperature);
var th = parseFloat(metadata.th);
var VPD_LOW = 0.45, VPD_OK = 0.55;   // kPa, vùng trễ 0.1
var aiHot = msg.ai_state === 'hot' && parseFloat(msg.ai_conf) >= 0.8;
if (T > th || aiHot) return ['high'];        // nóng (đo được, hoặc AI chắc chắn ≥ 0.8)
if (msg.vpd_kpa < VPD_LOW) return ['vent'];  // quá ẩm: cần thông gió
if (T < th - 1 && msg.vpd_kpa >= VPD_OK) return ['normal'];   // tắt: chỉ theo số đo, không theo AI
return ['hold'];                             // vùng trễ: không bật/tắt, chỉ reset bộ đếm
```

Ý nghĩa các nhánh:

| Nhánh | Điều kiện | Hành động |
|---|---|---|
| `high` | `temperature > temp_high`, **hoặc** `ai_state=='hot'` với `ai_conf ≥ 0.8` | tăng `high_count`; đủ 3 mẫu liên tiếp thì bật quạt và tạo alarm High Temperature (alarm chỉ khi nhiệt độ thật sự vượt ngưỡng) |
| `vent` | `vpd_kpa < 0.45` | tăng `high_count`; đủ 3 mẫu liên tiếp thì bật quạt (không tạo alarm nhiệt độ) |
| `normal` | `temperature < temp_high − 1` và `vpd_kpa ≥ 0.55` | tắt quạt, xóa alarm High Temperature, reset `high_count` |
| `hold` | còn lại (vùng trễ nhiệt độ 1 °C, vùng trễ VPD 0.1 kPa) | giữ nguyên quạt, reset `high_count` |

AI chỉ được **bật** quạt (khi đủ chắc chắn), không bao giờ quyết định **tắt**: tắt chỉ dựa vào số đo
vật lý. Nhờ vậy AI dao động quanh biên hot/normal không làm quạt bật tắt liên tục.

Khác biệt với **điều khiển dự phòng tại hub** (`local_fallback_control`, chỉ chạy khi mất MQTT,
`fan_source="local-fallback"`): hub dùng cùng quy tắc nhiệt độ (`> temp_high` bật, `< temp_high − 1` tắt)
và cùng điều kiện AI (`ai_state=='hot'` với `ai_conf ≥ 0.8` chỉ được bật), nhưng **không** có quy tắc VPD và
không có debounce 3 mẫu. VPD và debounce là phần "thông minh" chỉ có trên RuleChain.

**Chống dao động (debounce).** Bộ đếm `high_count` (server attribute) đếm số mẫu **liên tiếp** rơi vào
nhánh `high`/`vent`. Chỉ khi đếm tới 3 (tức 15 s với chu kỳ 5 s) mới bật quạt. Một mẫu ở `normal` hoặc
`hold` đặt lại bộ đếm về 0.

```js
// F6 needFanOn – đủ 3 mẫu liên tiếp, Auto đang bật, quạt đang tắt
var n = parseInt(metadata.prev_high_count, 10) + 1;   // tính cả mẫu hiện tại
return n >= 3 && msg.fan_auto === true && msg.fan === false;
```
```js
// T3 rpcOn – nối tiếp là node RPC call request (timeout 10 s)
return {
  msg: {method: 'setFan', params: {on: true, source: 'rulechain'}},
  metadata: metadata,
  msgType: 'RPC_CALL_REQUEST'
};
```
```js
// T4 incHigh – nối tiếp là node Save attributes, scope Server attributes
var n = parseInt(metadata.prev_high_count, 10) + 1;
return {msg: {high_count: Math.min(n, 1000)}, metadata: metadata, msgType: 'POST_ATTRIBUTES_REQUEST'};
```
```js
// F7 alarmHigh – True: Create alarm High Temperature (sau debounce, chỉ khi nhiệt độ vượt ngưỡng)
var n = parseInt(metadata.prev_high_count, 10) + 1;
return n >= 3 && parseFloat(msg.temperature) > parseFloat(metadata.th);
```
```js
// F8 needFanOff – Auto đang bật, quạt đang bật
return msg.fan_auto === true && msg.fan === true;
```
```js
// T5 rpcOff – nối tiếp là node RPC call request (timeout 10 s)
return {
  msg: {method: 'setFan', params: {on: false, source: 'rulechain'}},
  metadata: metadata,
  msgType: 'RPC_CALL_REQUEST'
};
```
```js
// F9 countNonZero – chỉ ghi attribute khi bộ đếm đang khác 0 (đỡ ghi mỗi 5 s)
return parseInt(metadata.prev_high_count, 10) !== 0;
```
```js
// T6 resetHigh – nối tiếp là node Save attributes, scope Server attributes
return {msg: {high_count: 0}, metadata: metadata, msgType: 'POST_ATTRIBUTES_REQUEST'};
```

Hai lớp bảo vệ cho chế độ Auto:
1. RuleChain chỉ gửi lệnh khi `msg.fan_auto === true` (F6, F8). `fan_auto` lấy từ chính gói số đo,
   tức trạng thái thật của thiết bị, không phải shared attribute.
2. Nếu lệnh vẫn tới lúc người dùng vừa tắt Auto, hub không đổi quạt và trả
   `{"fan": ..., "fan_auto": false, "ignored": "auto_off"}` (nhánh Success của node RPC call request
   nhận phản hồi này; có thể nối node *Log* để xem).

### 3.6 Alarm (T13)

| Alarm | Severity | Tạo khi | Xóa khi |
|---|---|---|---|
| `High Temperature` | MAJOR | F7 True (3 mẫu liên tiếp ở `high` và `temperature > temp_high`) | nhánh `normal` |
| `Mold Risk` | WARNING | F4 True (`ai_state=='humid'`) | F4 False (AI ra lớp khác, trừ `unknown`) |
| `Sensor Offline` | CRITICAL | F2 True (gói số đo có `sensor_online=false`) | F2 False (gói số đo có `sensor_online=true`) |
| `Hub Offline` | CRITICAL | *Inactivity Event* (mục 3.7) | *Activity Event* |

Details của **Create alarm** (script trả về object):

```js
// Details High Temperature
return {temperature: msg.temperature, threshold: parseFloat(metadata.th), ai: msg.ai_state,
        ai_conf: msg.ai_conf, dew_point: msg.dew_point, vpd_kpa: msg.vpd_kpa};
```
```js
// Details Mold Risk
return {ai: msg.ai_state, ai_conf: msg.ai_conf, humidity: msg.humidity};
```
```js
// Details Sensor Offline
// (heartbeat offline không mang số đo; chỉ dùng key luôn có trong gói này)
return {sensor_online: msg.sensor_online, espnow_rx: msg.espnow_rx, espnow_loss_pct: msg.espnow_loss_pct,
        espnow_rssi: msg.espnow_rssi};
```

### 3.7 Mất kết nối: hub và node cảm biến

| Mất gì | Ai phát hiện | Cơ chế |
|---|---|---|
| Node cảm biến (hub vẫn chạy) | hub | không có gói DATA trong `max(SENSOR_TIMEOUT_MS, 3 × interval_ms + 2000)` ms → gói số đo `sensor_online=false`, gửi lại **mỗi 30 s** (heartbeat) → alarm `Sensor Offline` |
| Hub (mất điện, mất Wi-Fi) | CoreIOT | hub không gửi gì nên RuleChain không thể tự biết. Dùng **inactivity timeout** của device: server attribute `inactivityTimeout = 120000` (mục 1). Quá 120 s không có message, CoreIOT đẩy *Inactivity Event* vào Root, nhánh đó tạo alarm `Hub Offline`; có message trở lại thì *Activity Event* xóa alarm |

Hub gửi ít nhất một gói mỗi `max(interval_ms, 30 s)` ≤ 60 s: khi sensor online là gói số đo theo chu kỳ đo
(tối đa 60 s), khi sensor offline là heartbeat 30 s. Vì vậy `inactivityTimeout = 120000` không báo giả với
mọi chu kỳ đo hợp lệ (1–60 s).

### 3.8 Gửi thông báo (T13)

Phương án chính – **Notification center → Rules → +**: trigger **Alarm**, alarm types
`High Temperature, Mold Risk, Sensor Offline, Hub Offline`, gửi tới **Web + Email** (cần tenant CoreIOT
có SMTP; kiểm tra bằng nút *Test* trước khi demo). Chụp lại thông báo trên web và email làm bằng chứng.

Phương án Telegram (dùng khi Notification center/Email không có trên tài khoản CoreIOT):

1. **Bot đẩy alarm (chắc chắn nhất, không cần cấu hình CoreIOT).** `bot/bot.py` chạy một luồng nền,
   mỗi 15 s gọi REST API lấy alarm đang hoạt động của `gh-hub-01` và gửi alarm **mới** (theo id) tới các
   chat trong `TELEGRAM_ALLOWED_CHAT_IDS`, và báo "Đã hết cảnh báo ..." khi alarm được clear. Lần đọc đầu
   sau khi bot khởi động chỉ gửi một tin tóm tắt các alarm đang có (tránh gửi lại mỗi lần chạy lại bot).
   Chỉ cần chạy bot ([`README.md`](../README.md) mục 6); không có chat id nào được phép thì luồng này không chạy.
   Độ trễ thêm tối đa 15 s (chu kỳ đọc).
2. **Node REST API call trong RuleChain.** Từ nhánh **Created** của các node Create alarm, nối:
   ```js
   // T7 telegramMsg – nối tiếp là node REST API call
   return {
     msg: {chat_id: '<CHAT_ID>', text: '[' + msg.severity + '] ' + msg.type + ' – ' + metadata.deviceName},
     metadata: metadata,
     msgType: msgType
   };
   ```
   Node **REST API call**: method `POST`, URL `https://api.telegram.org/bot<TELEGRAM_BOT_TOKEN>/sendMessage`,
   header `Content-Type: application/json`. **Token chỉ nhập trong cấu hình node trên CoreIOT, không
   commit**: trước khi lưu `rulechain_greenhouse.json` vào repo, sửa URL trong file export thành
   `bot<TOKEN>` và `chat_id` thành `<CHAT_ID>`.

Đo độ trễ thông báo (PLAN §4): từ lúc vượt ngưỡng (log Serial) tới lúc nhận thông báo, 10 lần. Lưu ý
debounce làm alarm High Temperature tới sau khoảng 3 chu kỳ đo.

### 3.9 T12 khác T13 ở đâu?

| | T12 – RuleChain thông minh | T13 – Cảnh báo |
|---|---|---|
| Mục đích | **điều khiển** và **dẫn xuất**: hệ thống tự hành động | **thông báo** cho người: hệ thống báo, người quyết định |
| Đầu ra | RPC `setFan` xuống thiết bị, telemetry mới `dew_point`, `vpd_kpa`, server attribute `high_count` | alarm (`High Temperature`, `Mold Risk`, `Sensor Offline`, `Hub Offline`) và thông báo web/email/Telegram |
| Logic | kết hợp số đo, model TinyML (`ai_state` + `ai_conf ≥ 0.8`) và VPD; vùng trễ nhiệt độ và VPD; debounce 3 mẫu; tôn trọng `fan_auto` của thiết bị (vòng điều khiển kín, thiết bị trả `ignored` khi Auto tắt) | ngưỡng, có guard chống xóa nhầm, có cơ chế inactivity cho hub |
| Node chính | T1–T6, S1, F5–F6, F8–F9 | F1–F4, F7, Create/Clear alarm, Notification center |

Export rule chain (JSON) → `coreiot/rulechain_greenhouse.json` (xóa token Telegram nếu có, mục 3.8).

## 4. OTA (T14)

### 4.1 Phát hành một bản firmware

1. Sửa `FW_VERSION` trong `firmware/node_hub/include/config.h` (ví dụ `1.0.1`). **Mỗi bản OTA phải có
   version mới**: hub so version nhận được với `FW_VERSION` đang chạy.
2. Build và lấy file phát hành bằng script (đọc `FW_VERSION`, chạy `pio run`, chép file, in SHA-256):
   ```bash
   tools/.venv/Scripts/python tools/release_fw.py
   # -> tools/out/gh_hub-1.0.1.bin   sha256=<64 ký tự hex viết thường>
   ```
   Script cảnh báo nếu `tools/out/gh_hub-<ver>.bin` đã tồn tại (quên tăng version). Kiểm lại SHA-256
   trên Windows: `certutil -hashfile tools\out\gh_hub-1.0.1.bin SHA256`.
3. **Advanced features → OTA updates → +**: title `gh_hub` (phải trùng `FW_TITLE`), version `1.0.1`
   (phải trùng `FW_VERSION` trong file bin), type Firmware, profile `Greenhouse Hub`, upload
   `gh_hub-1.0.1.bin`, checksum algorithm **luôn chọn SHA-256** (để CoreIOT tự tính, hoặc dán SHA-256 mà
   script in ra). Thuật toán khác (MD5, CRC32, …) bị hub từ chối với `FAILED`
   `unsupported checksum algorithm`.
4. Mở device (hoặc device profile) → chọn firmware `gh_hub 1.0.1` → Save.
5. Hub nhận shared attribute `fw_*`, log và telemetry `fw_state` lần lượt:
   `DOWNLOADING → DOWNLOADED → VERIFIED → UPDATING → (khởi động lại) → UPDATED`,
   `current_fw_version = 1.0.1`. `UPDATED` chỉ được gửi sau khi bản mới giữ được MQTT ổn định 30 s
   (bản mới được xác nhận, mục 4.3), nên xuất hiện khoảng 30–40 s sau khi khởi động lại.
6. Bằng chứng: ảnh trang OTA, log Serial trước/sau, biểu đồ `fw_state`, web local hiện `fw 1.0.1`.

Gợi ý demo: bản 1.0.1 mang **model TinyML mới** (train lại bằng dữ liệu mới) → OTA vừa cập nhật
firmware vừa cập nhật model; client attribute `model_version` đổi theo.

### 4.2 Trạng thái `fw_state`

| `fw_state` | Ý nghĩa |
|---|---|
| `DOWNLOADING` | bắt đầu tải `GET /api/v1/<token>/firmware?title=..&version=..` |
| `DOWNLOADED` | tải đủ số byte |
| `VERIFIED` | SHA-256 tính trong lúc tải khớp `fw_checksum` |
| `UPDATING` | đã ghi xong phân vùng OTA còn lại, sắp khởi động lại |
| `UPDATED` | khởi động vào bản mới, `FW_VERSION` đúng bằng version được gán và MQTT ổn định 30 s (bản mới đã được xác nhận) |
| `FAILED` | lỗi, kèm `fw_error` (mục 4.3); hub vẫn chạy bản cũ |

Khởi động bình thường (không phải sau OTA) hub chỉ gửi `current_fw_title`, `current_fw_version`, không
gửi `fw_state`.

### 4.3 Lỗi và chống lặp OTA

`fw_error` chỉ nhận các chuỗi cố định:

| `fw_error` | Khi nào |
|---|---|
| `version mismatch after update` | sau khi khởi động lại, `FW_VERSION` của bản mới khác version được gán (quên sửa `config.h` trước khi build) |
| `unsupported checksum algorithm` | `fw_checksum_algorithm` khác SHA-256 (báo ngay, không tải) |
| `checksum mismatch` | SHA-256 tính được khác `fw_checksum` (sau `DOWNLOADED`), hoặc `fw_checksum` không đủ 64 ký tự hex |
| `incomplete download` | tải thiếu byte so với kích thước, không đủ chỗ ghi, hoặc đứt kết nối quá 15 s |
| `http <code>` | máy chủ trả mã HTTP khác 200, ví dụ `http 404`; `http 0` hoặc mã âm là lỗi kết nối phía hub |
| `blocked version` | CoreIOT gán lại đúng version đã lỗi (`failed_ver`): hub báo một lần mỗi lần khởi động, không tải lại |
| `rolled back` | bản mới không kết nối được MQTT trong 120 s, hub quay về bản cũ; bản cũ báo lỗi này sau khi kết nối |

**Thử lại khi lỗi mạng tạm thời.** Lỗi do mạng (`http` mã âm hoặc 5xx, `incomplete download` vì đứt kết
nối giữa chừng) được hub tự thử lại tối đa **3 lần, cách nhau 30 s** (`OTA_MAX_RETRIES`,
`OTA_RETRY_DELAY_MS` trong `config.h`). Mỗi lần thất bại vẫn báo `FAILED` kèm `fw_error` để thấy trên
dashboard. Wi-Fi chập chờn lúc demo vì vậy không làm mất bản OTA.

**Chống lặp (`failed_ver`).** Lỗi chắc chắn (sai checksum, sai thuật toán, `http 4xx`, không đủ chỗ ghi
flash, sai version sau cập nhật, rollback) hoặc lỗi mạng đã hết 3 lượt thử thì hub lưu version đó vào NVS
(namespace `ghota`, key `failed_ver`) và **không tự tải lại** nữa, kể cả sau khi kết nối lại hay khởi
động lại. Gán một version **khác** trên CoreIOT thì chặn được xóa. Nhờ vậy lỗi "quên tăng `FW_VERSION`"
chỉ gây một lần `FAILED version mismatch after update` thay vì tải và khởi động lại mãi.

**Rollback.** Bản mới khởi động ở trạng thái *chờ xác nhận* (`ESP_OTA_IMG_PENDING_VERIFY`). Hub chỉ
đánh dấu bản mới hợp lệ sau khi MQTT kết nối và ổn định 30 s. Nếu sau 120 s vẫn không kết nối được MQTT
(ví dụ bản mới hỏng Wi-Fi), hub đánh dấu bản mới hỏng và khởi động lại, bootloader tự quay về bản cũ;
bản cũ báo `FAILED` `rolled back`. Firmware nạp qua cáp USB không ở trạng thái chờ xác nhận nên không
bị ảnh hưởng.

Giới hạn đã biết của rollback:
- Hub chỉ tự quay về khi bản mới **chưa từng** kết nối được MQTT trong 120 s đầu. Nếu bản mới kết nối được
  một lần rồi mất MQTT trước khi đủ 30 s ổn định, nó ở trạng thái chờ xác nhận cho tới khi MQTT ổn định
  trở lại; trong thời gian đó OTA mới bị hoãn. Khởi động lại (reset cứng) lúc này thì bootloader tự quay
  về bản cũ vì bản mới chưa được xác nhận.
- Rollback chỉ kiểm "kết nối được MQTT", không kiểm các chức năng khác (ESP-NOW, TinyML, quạt).

### 4.4 Kịch bản OTA lỗi có chủ đích (quay video)

| Kịch bản | Cách làm | Kết quả mong đợi |
|---|---|---|
| Sai checksum | CoreIOT tự từ chối gói có checksum sai (`Wrong otaPackage file!`), nên phải làm sai ở phía hub: tắt hub, gán gói `gh_hub 1.0.2` đúng, sửa ký tự cuối của shared attribute `fw_checksum`, rồi bật hub | `DOWNLOADING → DOWNLOADED → FAILED` `checksum mismatch`; `current_fw_version` vẫn là bản cũ, máy chạy bình thường; kết nối lại không tải lại (`failed_ver=1.0.2`) |
| Sai version | build với `FW_VERSION "1.0.1"` nhưng tạo gói OTA nhãn `1.0.3` | sau khởi động lại: `FAILED` `version mismatch after update`, không lặp |
| Sai thuật toán | tạo gói OTA chọn MD5 | `FAILED` `unsupported checksum algorithm` ngay, không tải, không bao giờ tới `VERIFIED`, máy vẫn chạy bản cũ |
| Gán lại bản đã lỗi | sau kịch bản sai checksum, khởi động lại hub (vẫn gán `1.0.2`) | `FAILED` `blocked version`, không tải lại |
| Gỡ chặn | gán một version khác (bản đúng) | OTA chạy bình thường tới `UPDATED` |
| Mất mạng khi tải | gán bản mới, rút dây WAN của router ngay khi thấy `DOWNLOADING`, cắm lại sau ~20 s | `FAILED` `incomplete download` (hoặc `http -1`), log `[OTA] lỗi tạm thời ... thử lại lần 1/3`, 30 s sau tự tải lại tới `UPDATED` |

Quay kèm log Serial (`[OTA] ...`) và biểu đồ/bảng `fw_state`, `fw_error`, `current_fw_version` trên
dashboard; đó là bằng chứng "OTA an toàn khi lỗi" cho T14.

### 4.5 Giới hạn bảo mật (ghi vào mục Hạn chế của báo cáo)

- **SHA-256 chống hỏng dữ liệu, không chống giả mạo.** Ai có quyền tạo gói OTA (hoặc chen giữa đường
  truyền) thì gửi được file kèm checksum đúng của chính file đó. Chống giả mạo cần chữ ký số (ví dụ
  Secure Boot / ký ảnh firmware), chưa làm.
- **Chưa có TLS.** MQTT dùng cổng 1883 và tải firmware qua HTTP cổng 80, access token nằm trong URL
  tải firmware. Chưa kiểm chứng CoreIOT có mở MQTTS 8883/HTTPS cho device hay không.
- Trong lúc tải firmware, `loop()` của hub bị chặn: quạt giữ nguyên trạng thái, web và ESP-NOW tạm đứng.

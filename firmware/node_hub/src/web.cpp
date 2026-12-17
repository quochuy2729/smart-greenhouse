// Web server cục bộ trên hub (T07): xem số đo và điều khiển quạt trong mạng LAN,
// vẫn dùng được khi mất Internet. Truy cập http://<ip-hub>/ hoặc http://gh-hub.local/
// GET / và /api/state để mở (chỉ đọc). Mọi POST (lệnh điều khiển) cần HTTP Basic auth
// với WEB_USER/WEB_PASS trong secrets.h; sai/thiếu -> 401. Trình duyệt tự hỏi mật khẩu một lần.
// Không có form sửa temp_high/interval_ms: hai tham số đó lấy từ shared attribute.
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include "config.h"
#include "secrets.h"
#include "app.h"
#include "modules.h"

#if !defined(WEB_USER) || !defined(WEB_PASS)
#error "Thêm WEB_USER và WEB_PASS vào include/secrets.h (xem secrets.example.h)"
#endif

static WebServer server(80);

static const char PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="vi"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Smart Greenhouse</title>
<style>
body{font-family:system-ui,sans-serif;margin:0;background:#f3f6f4;color:#1d2a22}
header{background:#2e7d4f;color:#fff;padding:14px 16px;font-size:20px;font-weight:600}
main{padding:16px;max-width:720px;margin:auto}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:12px}
.card{background:#fff;border-radius:10px;padding:14px;box-shadow:0 1px 3px #0002}
.k{font-size:13px;color:#5b6b61}.v{font-size:26px;font-weight:600;margin-top:4px}
button{font-size:16px;padding:10px 16px;border:0;border-radius:8px;margin:6px 6px 0 0;cursor:pointer}
.on{background:#2e7d4f;color:#fff}.off{background:#ccd6cf}
small{color:#5b6b61}
</style></head><body>
<header>Smart Greenhouse – Hub</header>
<main>
<div class="grid">
 <div class="card"><div class="k">Nhiệt độ</div><div class="v" id="t">–</div></div>
 <div class="card"><div class="k">Độ ẩm</div><div class="v" id="h">–</div></div>
 <div class="card"><div class="k">Có người (PIR)</div><div class="v" id="pir">–</div></div>
 <div class="card"><div class="k">AI (TinyML)</div><div class="v" id="ai">–</div></div>
 <div class="card"><div class="k">Quạt</div><div class="v" id="fan">–</div></div>
 <div class="card"><div class="k">ESP-NOW mất gói</div><div class="v" id="loss">–</div></div>
</div>
<div class="card" style="margin-top:12px">
 <div class="k">Điều khiển</div>
 <button id="bOn" class="on" onclick="cmd('/api/fan?on=1')">Bật quạt</button>
 <button class="off" onclick="cmd('/api/fan?on=0')">Tắt quạt</button>
 <button id="bAuto" class="off" onclick="cmd('/api/auto?on='+(S.fan_auto?0:1))">Auto</button>
 <p><small id="info"></small></p>
</div>
</main>
<script>
let S={};
function cmd(u){fetch(u,{method:'POST'}).then(r=>{if(r.status==401)alert('Sai tài khoản hoặc mật khẩu');load()})}
function load(){fetch('/api/state').then(r=>r.json()).then(s=>{S=s;
 t.textContent=s.sensor_ok?s.temperature.toFixed(1)+' °C':'lỗi';
 h.textContent=s.sensor_ok?s.humidity.toFixed(0)+' %':'lỗi';
 pir.textContent=s.sensor_online?(s.motion?'CÓ':'không'):'–';
 ai.textContent=s.ai_state+' '+Math.round(s.ai_conf*100)+'%';
 fan.textContent=(s.fan?'BẬT':'TẮT')+' ('+s.fan_source+')';
 loss.textContent=s.espnow_loss_pct.toFixed(1)+' %';
 bAuto.className=s.fan_auto?'on':'off';bAuto.textContent='Auto: '+(s.fan_auto?'BẬT':'TẮT');
 info.textContent='Sensor '+(s.sensor_online?'online':'OFFLINE')+' · CoreIOT '+(s.mqtt?'đã kết nối':'mất kết nối')+
  ' · fw '+s.fw+' · model '+s.model+' · ngưỡng '+s.temp_high+' °C';
}).catch(()=>info.textContent='Mất kết nối tới hub')}
load();setInterval(load,2000);
</script></body></html>)HTML";

static void send_state() {
  JsonDocument d;
  d["temperature"] = isnan(app.temperature) ? 0 : app.temperature;
  d["humidity"] = isnan(app.humidity) ? 0 : app.humidity;
  d["motion"] = app.motion;
  d["sensor_ok"] = app.sensor_ok;
  d["sensor_online"] = app.sensor_online;
  d["ai_state"] = app.ai_label;
  d["ai_conf"] = app.ai_conf;
  d["fan"] = app.fan_on;
  d["fan_source"] = app.fan_source;
  d["fan_auto"] = app.fan_auto;
  d["temp_high"] = app.temp_high;
  uint32_t total = app.rx_count + app.lost_count;
  d["espnow_loss_pct"] = total ? 100.0f * app.lost_count / total : 0.0f;
  d["mqtt"] = app.mqtt_connected;
  d["fw"] = FW_VERSION;
  d["model"] = tinyml_model_version();
  String out;
  serializeJson(d, out);
  server.send(200, "application/json", out);
}

// true nếu request kèm đúng Basic auth; nếu không thì đã trả 401 + WWW-Authenticate
static bool require_auth() {
  if (server.authenticate(WEB_USER, WEB_PASS)) return true;
  Serial.printf("[WEB] từ chối %s từ %s: sai/thiếu Basic auth\n", server.uri().c_str(),
                server.client().remoteIP().toString().c_str());
  server.requestAuthentication(BASIC_AUTH, "gh-hub", "401 Unauthorized");
  return false;
}

void web_begin() {
  server.on("/", HTTP_GET, [] { server.send_P(200, "text/html; charset=utf-8", PAGE); });
  server.on("/api/state", HTTP_GET, send_state);
  server.on("/api/fan", HTTP_POST, [] {
    if (!require_auth()) return;
    fan_set(server.arg("on") == "1", "web");
    send_state();
  });
  server.on("/api/auto", HTTP_POST, [] {
    if (!require_auth()) return;
    app.fan_auto = server.arg("on") == "1";
    settings_save();
    coreiot_publish_state();
    send_state();
  });
  server.onNotFound([] { server.send(404, "text/plain", "not found"); });
  server.begin();
  if (MDNS.begin("gh-hub")) MDNS.addService("http", "tcp", 80);
  Serial.printf("[WEB] http://%s/  (http://gh-hub.local/)\n", WiFi.localIP().toString().c_str());
}

void web_loop() { server.handleClient(); }

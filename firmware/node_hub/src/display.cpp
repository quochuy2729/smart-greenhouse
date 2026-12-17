// Hiển thị tại chỗ: LCD 16x2 (I2C) + NeoPixel màu theo kết quả AI.
#include <Adafruit_NeoPixel.h>
#include "LiquidCrystal_I2C.h"
#include "config.h"
#include "app.h"
#include "modules.h"

static LiquidCrystal_I2C lcd(LCD_ADDR, 16, 2);
static Adafruit_NeoPixel pixel(1, NEO_PIN, NEO_GRB + NEO_KHZ800);

static void row(uint8_t r, const char *text) {
  char line[17];
  snprintf(line, sizeof(line), "%-16s", text);
  lcd.setCursor(0, r);
  lcd.print(line);
}

void display_begin() {
  lcd.begin();
  lcd.backlight();
  row(0, "Smart Greenhouse");
  row(1, "v" FW_VERSION " booting");
  pixel.begin();
  pixel.setBrightness(40);
  pixel.clear();
  pixel.show();
}

void display_update() {
  char text[24];
  if (!app.sensor_online) {
    row(0, "Sensor offline");
  } else if (!app.sensor_ok) {
    row(0, "DHT20 error");
  } else {
    snprintf(text, sizeof(text), "%.1fC %.0f%% F:%s%s", app.temperature, app.humidity, app.fan_on ? "ON" : "--",
             app.motion ? " P" : "");   // P = PIR thấy có người
    row(0, text);
  }
  snprintf(text, sizeof(text), "%-6.6s %3.0f%% %s", app.ai_label, 100 * app.ai_conf,
           app.mqtt_connected ? "CLD" : "OFF");
  row(1, text);

  // normal = xanh lá, hot = đỏ, dry = vàng, humid = xanh dương, chưa rõ = tắt
  static const uint32_t colors[] = {0x00FF00, 0xFF0000, 0xFFA000, 0x0040FF};
  uint32_t c = (app.ai_class >= 0 && app.ai_class < 4) ? colors[app.ai_class] : 0;
  pixel.setPixelColor(0, c);
  pixel.show();
}

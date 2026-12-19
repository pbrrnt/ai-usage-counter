#include <Arduino.h>
#include <ArduinoJson.h>
#include <bb_captouch.h>
#include <Preferences.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <Wire.h>
#include <lvgl.h>
#include "board_config.h"

TFT_eSPI tft;
static lv_color_t drawBuffer[DISPLAY_WIDTH * 20];
static char serialLine[MAX_SERIAL_LINE + 1];
static size_t serialLength = 0;
static bool discardingLongLine = false;
static uint32_t lastLvTick = 0;

struct Meter {
  lv_obj_t *bar;
  lv_obj_t *text;
  lv_obj_t *countdown;
  int32_t resetSecs;  // As of the last snapshot; negative when unknown.
};

struct ProviderWidgets {
  lv_obj_t *card;
  lv_obj_t *name;
  lv_obj_t *status;
  Meter meterA;
  Meter meterB;
};

static ProviderWidgets rows[4];
static lv_obj_t *titleLabel;
static lv_obj_t *updatedLabel;
static lv_obj_t *hostStatusDot;
static lv_obj_t *themeButton;
static lv_obj_t *themeButtonLabel;
static Preferences preferences;
static BBCapTouch capacitiveTouch;
static SPIClass alternateTouchSpi(VSPI);
static bool nightMode = false;
static bool useCapacitiveTouch = false;
static bool useResistiveTouch = false;
static bool needsCalibration = false;
static bool hostConnected = false;
static uint32_t lastHostPayloadMs = 0;

static constexpr uint8_t BACKLIGHT_PWM_CHANNEL = 0;
static constexpr uint32_t BACKLIGHT_PWM_HZ = 5000;
static constexpr uint8_t BACKLIGHT_PWM_BITS = 8;
static constexpr uint8_t DAY_BRIGHTNESS = 255;
static constexpr uint8_t NIGHT_BRIGHTNESS = 54;
static constexpr uint32_t HOST_STALE_TIMEOUT_MS = 180000;
static constexpr char TOUCH_CAL_KEY[] = "touch-cal2";
static constexpr int8_t LOCAL_UTC_OFFSET_HOURS = 7; // Asia/Bangkok

static const char *providerIds[] = {"claude", "codex", "gemini", "antigravity"};
static const char *providerNames[] = {"Claude", "Codex", "Gemini", "Antigravity"};

static void flushDisplay(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels) {
  const uint32_t width = area->x2 - area->x1 + 1;
  const uint32_t height = area->y2 - area->y1 + 1;
  tft.startWrite();
  tft.setAddrWindow(area->x1, area->y1, width, height);
  tft.pushColors(reinterpret_cast<uint16_t *>(&pixels->full), width * height, true);
  tft.endWrite();
  lv_disp_flush_ready(driver);
}

static lv_obj_t *makeLabel(lv_obj_t *parent, const char *text, lv_coord_t x, lv_coord_t y,
                           const lv_font_t *font, lv_color_t color) {
  lv_obj_t *label = lv_label_create(parent);
  lv_label_set_text(label, text);
  lv_obj_set_pos(label, x, y);
  lv_obj_set_style_text_font(label, font, 0);
  lv_obj_set_style_text_color(label, color, 0);
  return label;
}

static void createMeter(Meter &meter, lv_obj_t *card, const char *text, lv_coord_t y) {
  const lv_coord_t width = DISPLAY_WIDTH - 26;
  meter.text = makeLabel(card, text, 7, y, &lv_font_montserrat_12, lv_color_hex(0xFFFFFF));
  meter.countdown = makeLabel(card, "", 0, 0, &lv_font_montserrat_12, lv_color_hex(0xD0D5DD));
  lv_obj_align(meter.countdown, LV_ALIGN_TOP_RIGHT, -7, y);
  meter.bar = lv_bar_create(card);
  lv_obj_set_pos(meter.bar, 7, y + 17);
  lv_obj_set_size(meter.bar, width, 6);
  lv_bar_set_range(meter.bar, 0, 100);
  lv_bar_set_value(meter.bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_radius(meter.bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
  lv_obj_set_style_radius(meter.bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
  meter.resetSecs = -1;
}

static void createRow(uint8_t index) {
  const lv_coord_t y = 34 + index * 71;
  const lv_coord_t cardWidth = DISPLAY_WIDTH - 12;
  lv_obj_t *card = lv_obj_create(lv_scr_act());
  lv_obj_set_pos(card, 6, y);
  lv_obj_set_size(card, cardWidth, 70);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(card, 0, 0);
  lv_obj_set_style_radius(card, 7, 0);
  lv_obj_set_style_border_width(card, 1, 0);
  lv_obj_set_style_border_color(card, lv_color_hex(0x475467), 0);
  lv_obj_set_style_bg_color(card, lv_color_hex(0x111827), 0);

  rows[index].card = card;
  rows[index].name = makeLabel(card, providerNames[index], 7, 2, &lv_font_montserrat_14, lv_color_hex(0xFFFFFF));
  rows[index].status = makeLabel(card, "Waiting", 155, 5, &lv_font_montserrat_10, lv_color_hex(0xD0D5DD));
  // Colors are set by applyTheme().
  createMeter(rows[index].meterA, card, "Session --", 20);
  createMeter(rows[index].meterB, card, "Weekly --", 44);
}

static void applyTheme() {
  const lv_color_t screen = lv_color_hex(nightMode ? 0x000000 : 0x0B1018);
  const lv_color_t card = lv_color_hex(nightMode ? 0x050608 : 0x111827);
  const lv_color_t border = lv_color_hex(nightMode ? 0x181C23 : 0x475467);
  const lv_color_t primary = lv_color_hex(nightMode ? 0xBEC5CE : 0xFFFFFF);
  const lv_color_t secondary = lv_color_hex(nightMode ? 0x818A98 : 0xD0D5DD);
  const lv_color_t barBg = lv_color_hex(nightMode ? 0x11151B : 0x344054);
  const lv_color_t sessionBar = lv_color_hex(nightMode ? 0x1C4165 : 0x53A6FF);
  const lv_color_t weeklyBar = lv_color_hex(nightMode ? 0x194431 : 0x32D583);

  lv_obj_set_style_bg_color(lv_scr_act(), screen, 0);
  lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);
  lv_obj_set_style_text_color(titleLabel, primary, 0);
  lv_obj_set_style_text_color(updatedLabel, secondary, 0);

  for (uint8_t i = 0; i < 4; ++i) {
    lv_obj_set_style_bg_color(rows[i].card, card, 0);
    lv_obj_set_style_border_color(rows[i].card, border, 0);
    lv_obj_set_style_text_color(rows[i].name, primary, 0);
    lv_obj_set_style_text_color(rows[i].status, secondary, 0);
    for (Meter *meter : {&rows[i].meterA, &rows[i].meterB}) {
      lv_obj_set_style_text_color(meter->text, primary, 0);
      lv_obj_set_style_text_color(meter->countdown, secondary, 0);
      lv_obj_set_style_bg_color(meter->bar, barBg, LV_PART_MAIN);
    }
    lv_obj_set_style_bg_color(rows[i].meterA.bar, sessionBar, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(rows[i].meterB.bar, weeklyBar, LV_PART_INDICATOR);
  }

  lv_obj_set_style_bg_color(themeButton, nightMode ? lv_color_hex(0x141922) : lv_color_hex(0x263241), 0);
  lv_obj_set_style_border_color(themeButton, border, 0);
  lv_obj_set_style_text_color(themeButtonLabel, primary, 0);
  lv_label_set_text(themeButtonLabel, needsCalibration ? "SET TOUCH" : nightMode ? "DAY" : "NIGHT");
  ledcWrite(BACKLIGHT_PWM_CHANNEL, nightMode ? NIGHT_BRIGHTNESS : DAY_BRIGHTNESS);
}

static void setHostConnected(bool connected) {
  if (hostConnected == connected) return;
  hostConnected = connected;
  lv_obj_set_style_bg_color(hostStatusDot,
                            lv_color_hex(connected ? 0x30D158 : 0xE5484D), 0);
}

static bool formatLocalTime(const char *isoUtc, char *out, size_t outSize) {
  if (isoUtc == nullptr || strlen(isoUtc) < 19 || outSize < 6) return false;
  if (isoUtc[4] != '-' || isoUtc[7] != '-' || isoUtc[10] != 'T' ||
      isoUtc[13] != ':' || isoUtc[16] != ':') return false;
  for (const uint8_t i : {11, 12, 14, 15}) {
    if (isoUtc[i] < '0' || isoUtc[i] > '9') return false;
  }
  int hour = (isoUtc[11] - '0') * 10 + (isoUtc[12] - '0');
  const int minute = (isoUtc[14] - '0') * 10 + (isoUtc[15] - '0');
  if (hour > 23 || minute > 59) return false;
  hour = (hour + LOCAL_UTC_OFFSET_HOURS) % 24;
  snprintf(out, outSize, "%02d:%02d", hour, minute);
  return true;
}

// Calibration marks: top-left, bottom-left, top-right, bottom-right.
static constexpr int MARK_LEFT = 14;
static constexpr int MARK_RIGHT = DISPLAY_WIDTH - 15;
static constexpr int MARK_TOP = 55;
static constexpr int MARK_BOTTOM = DISPLAY_HEIGHT - 16;

static void drawCalibrationMark(uint8_t index) {
  const int cx = index < 2 ? MARK_LEFT : MARK_RIGHT;
  const int cy = index % 2 == 0 ? MARK_TOP : MARK_BOTTOM;
  tft.fillRect(0, 35, DISPLAY_WIDTH, DISPLAY_HEIGHT - 35, TFT_BLACK);
  tft.drawFastHLine(cx - 10, cy, 21, TFT_RED);
  tft.drawFastVLine(cx, cy - 10, 21, TFT_RED);
  tft.drawCircle(cx, cy, 5, TFT_RED);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextSize(1);
  tft.setCursor(8, 8);
  tft.printf("Touch red mark %u of 4", index + 1);
  tft.setCursor(8, 20);
  tft.print("Tap red mark, then release");
}

static void buildTouchCalibration(const uint16_t raw[4][2], uint16_t cal[5]) {
  int x0, x1, y0, y1;
  const bool rotate = abs(static_cast<int>(raw[0][0]) - raw[1][0]) >
                      abs(static_cast<int>(raw[0][1]) - raw[1][1]);
  if (rotate) {
    x0 = (raw[0][1] + raw[1][1]) / 2;
    x1 = (raw[2][1] + raw[3][1]) / 2;
    y0 = (raw[0][0] + raw[2][0]) / 2;
    y1 = (raw[1][0] + raw[3][0]) / 2;
  } else {
    x0 = (raw[0][0] + raw[1][0]) / 2;
    x1 = (raw[2][0] + raw[3][0]) / 2;
    y0 = (raw[0][1] + raw[2][1]) / 2;
    y1 = (raw[1][1] + raw[3][1]) / 2;
  }
  // TFT_eSPI wants the raw values at the screen edges, but the marks are inset.
  // Without this, touches above the top marks (the button) fall off the screen.
  const int rawPerX = (x1 - x0) * 16 / (MARK_RIGHT - MARK_LEFT);
  const int rawPerY = (y1 - y0) * 16 / (MARK_BOTTOM - MARK_TOP);
  x0 -= rawPerX * MARK_LEFT / 16;
  x1 += rawPerX * (DISPLAY_WIDTH - MARK_RIGHT) / 16;
  y0 -= rawPerY * MARK_TOP / 16;
  y1 += rawPerY * (DISPLAY_HEIGHT - MARK_BOTTOM) / 16;
  bool invertX = x0 > x1;
  bool invertY = y0 > y1;
  if (invertX) { const int tmp = x0; x0 = x1; x1 = tmp; }
  if (invertY) { const int tmp = y0; y0 = y1; y1 = tmp; }
  cal[0] = static_cast<uint16_t>(max(1, x0));
  cal[1] = static_cast<uint16_t>(max(1, x1 - x0));
  cal[2] = static_cast<uint16_t>(max(1, y0));
  cal[3] = static_cast<uint16_t>(max(1, y1 - y0));
  cal[4] = (rotate ? 1 : 0) | (invertX ? 2 : 0) | (invertY ? 4 : 0);
}

static bool calibrateResistiveTouch(uint16_t calibration[5]) {
  uint16_t raw[4][2]{};
  constexpr uint16_t MIN_PRESSURE = 60;
  constexpr uint32_t POINT_TIMEOUT_MS = 30000;
  while (tft.getTouchRawZ() >= MIN_PRESSURE) delay(20);  // Let go of the touch that started this.
  for (uint8_t point = 0; point < 4; ++point) {
    drawCalibrationMark(point);
    const uint32_t start = millis();
    uint32_t lastLog = 0;
    bool captured = false;
    while (millis() - start < POINT_TIMEOUT_MS) {
      const uint16_t pressure = tft.getTouchRawZ();
      if (pressure >= MIN_PRESSURE) {
        uint32_t sumX = 0, sumY = 0;
        for (uint8_t sample = 0; sample < 8; ++sample) {
          uint16_t x = 0, y = 0;
          tft.getTouchRaw(&x, &y);
          sumX += x;
          sumY += y;
          delay(5);
        }
        raw[point][0] = sumX / 8;
        raw[point][1] = sumY / 8;
        Serial.printf("XPT calibration point %u: raw=%u,%u pressure=%u\n",
                      point + 1, raw[point][0], raw[point][1], pressure);
        tft.setCursor(8, 20);
        tft.print("Release to continue     ");
        captured = true;
        const uint32_t releaseStart = millis();
        while (tft.getTouchRawZ() >= MIN_PRESSURE && millis() - releaseStart < 3000) delay(20);
        delay(180);
        break;
      }
      if (millis() - lastLog >= 1000) {
        uint16_t rawX = 0, rawY = 0;
        tft.getTouchRaw(&rawX, &rawY);
        Serial.printf("XPT waiting point %u: raw=%u,%u pressure=%u\n",
                      point + 1, rawX, rawY, pressure);
        lastLog = millis();
      }
      delay(15);
    }
    if (!captured) {
      Serial.printf("XPT calibration timed out at point %u\n", point + 1);
      return false;
    }
  }
  buildTouchCalibration(raw, calibration);
  return true;
}

// Runs from loop() on the first touch, so an uncalibrated board still shows usage.
static void calibrateOnTouch() {
  constexpr uint16_t START_PRESSURE = 300;
  if (!needsCalibration || tft.getTouchRawZ() < START_PRESSURE) return;
  uint16_t calibration[5]{};
  tft.fillScreen(TFT_BLACK);
  if (calibrateResistiveTouch(calibration)) {
    preferences.putBytes(TOUCH_CAL_KEY, calibration, sizeof(calibration));
    tft.setTouch(calibration);
    useResistiveTouch = true;
    needsCalibration = false;
    Serial.println("Touch: XPT2046 calibration saved");
  }
  applyTheme();
  lv_obj_invalidate(lv_scr_act());
}

static uint16_t readXptTemperature(SPIClass &spi) {
  spi.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(TFT_CS, HIGH);
  digitalWrite(TOUCH_CS, LOW);
  spi.transfer(0x87); // XPT2046 TEMP0 command, which does not require a screen press.
  const uint16_t value = spi.transfer16(0x0000) >> 3;
  digitalWrite(TOUCH_CS, HIGH);
  spi.endTransaction();
  return value;
}

static bool probeXpt2046(SPIClass &spi, const char *busName) {
  uint16_t readings[5]{};
  for (uint8_t i = 0; i < 5; ++i) {
    readings[i] = readXptTemperature(spi);
    delay(5);
  }
  for (uint8_t i = 0; i < 5; ++i) {
    for (uint8_t j = i + 1; j < 5; ++j) {
      if (readings[j] < readings[i]) {
        const uint16_t tmp = readings[i];
        readings[i] = readings[j];
        readings[j] = tmp;
      }
    }
  }
  Serial.printf("XPT2046 TEMP0 %s bus: %u %u %u %u %u\n", busName,
                readings[0], readings[1], readings[2], readings[3], readings[4]);
  return readings[2] > 100 && readings[2] < 4000;
}

static void toggleTheme(lv_event_t *event) {
  if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
  nightMode = !nightMode;
  preferences.putBool("night", nightMode);
  applyTheme();
  Serial.printf("Theme: %s\n", nightMode ? "night" : "day");
}

static void readTouch(lv_indev_drv_t *driver, lv_indev_data_t *data) {
  (void)driver;
  uint16_t x = 0;
  uint16_t y = 0;
  bool pressed = false;

  if (useCapacitiveTouch) {
    TOUCHINFO info{};
    if (capacitiveTouch.getSamples(&info) > 0 && info.count > 0) {
      x = info.x[0];
      y = info.y[0];
      pressed = x < DISPLAY_WIDTH && y < DISPLAY_HEIGHT;
    }
  } else if (useResistiveTouch) {
    pressed = tft.getTouch(&x, &y, 250);
  }

  static bool wasPressed = false;
  if (pressed && !wasPressed) Serial.printf("Touch at %u,%u\n", x, y);
  wasPressed = pressed;
  data->state = pressed ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
  if (pressed) {
    data->point.x = x;
    data->point.y = y;
  }
  data->continue_reading = false;
}

// JSON numbers arrive as integers or decimals; is<float>() accepts both.
static void setMeter(Meter &meter, const char *label, JsonVariantConst pct, JsonVariantConst resetSecs) {
  if (!pct.is<float>()) {
    lv_label_set_text_fmt(meter.text, "%s --", label);
    lv_bar_set_value(meter.bar, 0, LV_ANIM_OFF);
    meter.resetSecs = -1;
    return;
  }
  // LVGL's formatter has float support disabled, so print a rounded integer.
  const int percent = static_cast<int>(constrain(pct.as<float>(), 0.0f, 100.0f) + 0.5f);
  lv_label_set_text_fmt(meter.text, "%.18s %d%%", label, percent);
  lv_bar_set_value(meter.bar, percent, LV_ANIM_OFF);
  meter.resetSecs = resetSecs.is<int32_t>() ? resetSecs.as<int32_t>() : -1;
}

static void updateCountdown(Meter &meter, uint32_t elapsedSecs) {
  char text[16] = "";
  if (meter.resetSecs >= 0) {
    const int32_t left = max<int32_t>(0, meter.resetSecs - static_cast<int32_t>(elapsedSecs));
    const int days = left / 86400;
    const int hours = left % 86400 / 3600;
    const int minutes = left % 3600 / 60;
    if (days > 0) snprintf(text, sizeof(text), "%dd %dh", days, hours);
    else if (hours > 0) snprintf(text, sizeof(text), "%dh %02dm", hours, minutes);
    else if (minutes > 0) snprintf(text, sizeof(text), "%dm", minutes);
    else if (left > 0) snprintf(text, sizeof(text), "<1m");
    else snprintf(text, sizeof(text), "reset");
  }
  // Setting a label always redraws it, so skip the unchanged ones.
  if (strcmp(lv_label_get_text(meter.countdown), text) != 0) lv_label_set_text(meter.countdown, text);
}

// The board has no clock: count down from when the last snapshot arrived.
static void updateCountdowns() {
  const uint32_t elapsedSecs = (millis() - lastHostPayloadMs) / 1000;
  for (ProviderWidgets &row : rows) {
    updateCountdown(row.meterA, elapsedSecs);
    updateCountdown(row.meterB, elapsedSecs);
  }
}

static void renderProvider(ProviderWidgets &row, JsonObjectConst provider) {
  if (provider.isNull()) return;
  const char *auth = provider["auth_state"] | "signed_out";
  lv_label_set_text(row.status, strcmp(auth, "signed_in") == 0 ? "Connected" : "Sign in");

  JsonArrayConst lanes = provider["lanes"].as<JsonArrayConst>();
  if (provider["session_pct"].isNull() && provider["weekly_pct"].isNull() && lanes.size() > 0) {
    setMeter(row.meterA, lanes[0]["label"] | "Quota", lanes[0]["pct"], lanes[0]["reset_s"]);
    setMeter(row.meterB, lanes[1]["label"] | "Quota", lanes[1]["pct"], lanes[1]["reset_s"]);
    return;
  }
  setMeter(row.meterA, "Session", provider["session_pct"], provider["session_reset_s"]);
  setMeter(row.meterB, "Week", provider["weekly_pct"], provider["weekly_reset_s"]);
}

static void renderPayload(const JsonDocument &doc) {
  if (strcmp(doc["type"] | "", "ai_usage") != 0 || (doc["version"] | 0) != 1) {
    lv_label_set_text(updatedLabel, "ERR");
    return;
  }
  lastHostPayloadMs = millis();
  setHostConnected(true);
  JsonArrayConst providers = doc["providers"].as<JsonArrayConst>();
  for (uint8_t i = 0; i < 4; ++i) {
    JsonObjectConst found;
    for (JsonObjectConst item : providers) {
      if (strcmp(item["id"] | "", providerIds[i]) == 0) {
        found = item;
        break;
      }
    }
    renderProvider(rows[i], found);
  }
  updateCountdowns();
  char localTime[6] = "--:--";
  if (formatLocalTime(doc["updated_at"] | "", localTime, sizeof(localTime)))
    lv_label_set_text(updatedLabel, localTime);
  else
    lv_label_set_text(updatedLabel, "--:--");
}

static void processSerial() {
  while (Serial.available() > 0) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\n') {
      if (discardingLongLine) {
        lv_label_set_text(updatedLabel, "ERR");
      } else if (serialLength > 0) {
        serialLine[serialLength] = '\0';
        // Static: too large for the 8 KB loop task stack.
        static StaticJsonDocument<4096> doc;
        DeserializationError error = deserializeJson(doc, serialLine);
        if (error) {
          Serial.printf("RX rejected: JSON %s\n", error.c_str());
          lv_label_set_text(updatedLabel, "ERR");
        } else if (strcmp(doc["type"] | "", "hello") == 0) {
          // The host sends this to find out which COM port is the display.
          Serial.println("AI_USAGE_DISPLAY 1");
        } else {
          Serial.printf("RX accepted: %u bytes\n", static_cast<unsigned>(serialLength));
          renderPayload(doc);
        }
      }
      serialLength = 0;
      discardingLongLine = false;
    } else if (c != '\r') {
      if (!discardingLongLine && serialLength < MAX_SERIAL_LINE) {
        serialLine[serialLength++] = c;
      } else if (!discardingLongLine) {
        serialLength = 0;
        discardingLongLine = true;
      }
    }
  }
}

void setup() {
  // The default 256 bytes overflow when a snapshot arrives during a redraw.
  Serial.setRxBufferSize(4096);
  Serial.begin(SERIAL_BAUD);
  delay(500);
  Serial.println("AI usage display ready; waiting for JSON line");
  preferences.begin("usage-display", false);
  nightMode = preferences.getBool("night", false);
  ledcSetup(BACKLIGHT_PWM_CHANNEL, BACKLIGHT_PWM_HZ, BACKLIGHT_PWM_BITS);
  ledcAttachPin(DISPLAY_BL_PIN, BACKLIGHT_PWM_CHANNEL);
  ledcWrite(BACKLIGHT_PWM_CHANNEL, nightMode ? NIGHT_BRIGHTNESS : DAY_BRIGHTNESS);
  tft.begin();
  tft.setRotation(DISPLAY_ROTATION);
  tft.fillScreen(TFT_BLACK);

  lv_init();
  static lv_disp_draw_buf_t drawBuf;
  lv_disp_draw_buf_init(&drawBuf, drawBuffer, nullptr, DISPLAY_WIDTH * 20);
  static lv_disp_drv_t displayDriver;
  lv_disp_drv_init(&displayDriver);
  displayDriver.hor_res = DISPLAY_WIDTH;
  displayDriver.ver_res = DISPLAY_HEIGHT;
  displayDriver.flush_cb = flushDisplay;
  displayDriver.draw_buf = &drawBuf;
  lv_disp_drv_register(&displayDriver);

  // CYD 2.4C routes the capacitive controller's interrupt to GPIO 21.
  // Some controller types poll over I2C, while CHSC6540 requires this IRQ.
  if (capacitiveTouch.init(33, 32, 25, 21, 400000) == CT_SUCCESS) {
    useCapacitiveTouch = capacitiveTouch.setOrientation(DISPLAY_ROTATION, DISPLAY_WIDTH, DISPLAY_HEIGHT) == CT_SUCCESS;
    if (useCapacitiveTouch) {
      Serial.printf("Touch: capacitive controller %d on GPIO 21 IRQ\n", capacitiveTouch.sensorType());
    }
  }
  if (!useCapacitiveTouch) {
    Wire.end();
    // The capacitive probe used GPIO 33 as I2C SDA; give it back to the
    // resistive controller as chip select, or that one never answers.
    pinMode(TOUCH_CS, OUTPUT);
    digitalWrite(TOUCH_CS, HIGH);
    const bool xptOnDisplaySpi = probeXpt2046(tft.getSPIinstance(), "display-SPI");
    bool xptOnAlternateSpi = false;
    if (!xptOnDisplaySpi) {
      // A few boards sold under this family name use the older CYD touch SPI
      // wiring, even though the 2.4-inch reference variant shares display SPI.
      alternateTouchSpi.begin(25, 39, 32, TOUCH_CS);
      xptOnAlternateSpi = probeXpt2046(alternateTouchSpi, "alternate-GPIO25/39/32");
      if (!xptOnAlternateSpi) alternateTouchSpi.end();
    }
    if (xptOnAlternateSpi) {
      Serial.println("Touch: XPT2046 answered on alternate SPI pins; custom driver required");
    } else if (!xptOnDisplaySpi) {
      Serial.println("Touch: XPT2046 did not answer on either known SPI pin map; skipping calibration");
    } else {
      uint16_t calibration[5]{};
      const size_t storedLength = preferences.getBytesLength(TOUCH_CAL_KEY);
      if (storedLength == sizeof(calibration) &&
          preferences.getBytes(TOUCH_CAL_KEY, calibration, sizeof(calibration)) == sizeof(calibration)) {
        tft.setTouch(calibration);
        useResistiveTouch = true;
        Serial.println("Touch: loaded saved XPT2046 calibration");
      } else {
        needsCalibration = true;
        Serial.println("Touch: not calibrated; touch the screen to start");
      }
    }
  }

  static lv_indev_drv_t touchDriver;
  lv_indev_drv_init(&touchDriver);
  touchDriver.type = LV_INDEV_TYPE_POINTER;
  touchDriver.read_cb = readTouch;
  lv_indev_drv_register(&touchDriver);

  lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(0x0B1018), 0);
  lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);
  titleLabel = makeLabel(lv_scr_act(), "AI USAGE", 7, 8, &lv_font_montserrat_14, lv_color_hex(0xF9FAFB));
  updatedLabel = makeLabel(lv_scr_act(), "--:--", 91, 11, &lv_font_montserrat_10, lv_color_hex(0x98A2B3));

  hostStatusDot = lv_obj_create(lv_scr_act());
  lv_obj_set_pos(hostStatusDot, 151, 13);
  lv_obj_set_size(hostStatusDot, 9, 9);
  lv_obj_clear_flag(hostStatusDot, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(hostStatusDot, 0, 0);
  lv_obj_set_style_radius(hostStatusDot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(hostStatusDot, 0, 0);
  lv_obj_set_style_bg_color(hostStatusDot, lv_color_hex(0xE5484D), 0);
  lv_obj_set_style_bg_opa(hostStatusDot, LV_OPA_COVER, 0);

  themeButton = lv_btn_create(lv_scr_act());
  lv_obj_set_pos(themeButton, DISPLAY_WIDTH - 70, 3);
  lv_obj_set_size(themeButton, 64, 28);
  lv_obj_clear_flag(themeButton, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(themeButton, 0, 0);
  lv_obj_set_style_radius(themeButton, 6, 0);
  lv_obj_set_style_border_width(themeButton, 1, 0);
  themeButtonLabel = makeLabel(themeButton, "NIGHT", 0, 0, &lv_font_montserrat_10, lv_color_hex(0xFFFFFF));
  lv_obj_center(themeButtonLabel);
  lv_obj_set_ext_click_area(themeButton, 12);
  lv_obj_add_event_cb(themeButton, toggleTheme, LV_EVENT_CLICKED, nullptr);

  for (uint8_t i = 0; i < 4; ++i) createRow(i);
  applyTheme();
  lastLvTick = millis();
}

void loop() {
  processSerial();
  calibrateOnTouch();
  const uint32_t now = millis();
  if (lastHostPayloadMs != 0 && now - lastHostPayloadMs > HOST_STALE_TIMEOUT_MS)
    setHostConnected(false);
  static uint32_t lastCountdownMs = 0;
  if (now - lastCountdownMs >= 1000) {
    lastCountdownMs = now;
    updateCountdowns();
  }
  lv_tick_inc(now - lastLvTick);
  lastLvTick = now;
  lv_timer_handler();
  delay(5);
}

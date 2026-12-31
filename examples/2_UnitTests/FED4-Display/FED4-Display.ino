/*
 * FED4 Display Test
 *
 * Uses the FED4 library display path for the Kyocera 320x176 MIP panel.
 * - SPI display interface
 * - Display reset/backlight controlled via MCP23017 expander
 * - Power rails initialized by FED4::begin()
 *
 * Buttons (HIGH = pressed):
 * - Button 1 (bottom): toggle frontlight
 * - Button 2 (middle): toggle front RGB rainbow
 * - Button 3 (top): play "Welcome to FED4"
 *
 * LIS2DH12 native double-tap (INT_OR, then read CLICK_SRC):
 * - Only when frontlight is off: wake LEDs for 5 s
 * - Button 1 still toggles always-on / off
 * - Do not poll CLICK_SRC while idle: a read clears the click latch
 * - Serial heartbeat shows XYZ, peak delta, last CLICK_SRC, INT_OR
 * - Jostling does not generate click events; only tap-shaped shocks do
 *
 * Side STATUS_LED mirrors the live PIR_MOTION level.
 */

#include <FED4.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>

// LIS2DH12 click registers (Adafruit_LIS3DH map; chip is LIS2DH12TR @ 0x19)
static const uint8_t ACCEL_ADDR = I2C_ADDR_ACCEL;
static const uint8_t REG_WHOAMI = 0x0F;
static const uint8_t REG_CTRL1 = 0x20;
static const uint8_t REG_CTRL2 = 0x21;
static const uint8_t REG_CTRL3 = 0x22;
static const uint8_t REG_CTRL4 = 0x23;
static const uint8_t REG_CTRL5 = 0x24;
static const uint8_t REG_CTRL6 = 0x25;
static const uint8_t REG_REFERENCE = 0x26;
static const uint8_t REG_INT1CFG = 0x30;
static const uint8_t REG_INT1SRC = 0x31;
static const uint8_t REG_CLICKCFG = 0x38;
static const uint8_t REG_CLICKSRC = 0x39;
static const uint8_t REG_CLICKTHS = 0x3A;
static const uint8_t REG_TIMELIMIT = 0x3B;
static const uint8_t REG_TIMELATENCY = 0x3C;
static const uint8_t REG_TIMEWINDOW = 0x3D;

// 400 Hz → 1 tick = 2.5 ms. ST DT0101 double-tap timings.
static const uint8_t CLICK_THRESH = 0x08;     // ~125 mg @ ±2 g
static const uint8_t CLICK_TIMELIMIT = 0x18;  // 60 ms max pulse
static const uint8_t CLICK_LATENCY = 0x0C;    // 30 ms quiet after first tap
static const uint8_t CLICK_WINDOW = 0xE0;     // 560 ms for second tap
static const uint32_t LIGHT_WAKE_MS = 5000;
static const uint32_t DEBUG_PERIOD_MS = 250;

FED4 fed4;
bool backlightOn = true;
bool rgbOn = false;
uint8_t rainbowHue = 0;
unsigned long lastRainbowMs = 0;
unsigned long lightOffAtMs = 0;
unsigned long lastDebugMs = 0;
bool wasB1 = false;
bool wasB2 = false;
bool wasB3 = false;
uint8_t lastClickSrc = 0;
float lastX = 0;
float lastY = 0;
float lastZ = 0;
float peakDeltaG = 0;
bool haveLastAccel = false;
bool sawIntOrLow = false;
uint32_t clickCount = 0;
uint32_t i2cFailCount = 0;

// Mock session values for layout / font check
static const int MOCK_PELLETS = 42;
static const int MOCK_LEFT = 18;
static const int MOCK_CENTER = 7;
static const int MOCK_RIGHT = 11;
static const int MOCK_MOUSE = 1;

static bool accelWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(ACCEL_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static uint8_t accelRead(uint8_t reg) {
  Wire.beginTransmission(ACCEL_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {
    return 0xFF;
  }
  if (Wire.requestFrom(ACCEL_ADDR, (uint8_t)1) != 1) {
    return 0xFF;
  }
  return Wire.read();
}

void dumpAccelRegs(const char *tag) {
  Serial.printf("Accel dump [%s]\n", tag);
  Serial.printf("  WHOAMI=0x%02X CTRL1=0x%02X CTRL2=0x%02X CTRL3=0x%02X\n",
                accelRead(REG_WHOAMI), accelRead(REG_CTRL1),
                accelRead(REG_CTRL2), accelRead(REG_CTRL3));
  Serial.printf("  CTRL4=0x%02X CTRL5=0x%02X CTRL6=0x%02X REF=0x%02X\n",
                accelRead(REG_CTRL4), accelRead(REG_CTRL5),
                accelRead(REG_CTRL6), accelRead(REG_REFERENCE));
  Serial.printf("  INT1CFG=0x%02X INT1SRC=0x%02X CLICKCFG=0x%02X CLICKSRC=0x%02X\n",
                accelRead(REG_INT1CFG), accelRead(REG_INT1SRC),
                accelRead(REG_CLICKCFG), accelRead(REG_CLICKSRC));
  Serial.printf("  CLICKTHS=0x%02X LIM=0x%02X LAT=0x%02X WIN=0x%02X INT_OR=%s\n",
                accelRead(REG_CLICKTHS), accelRead(REG_TIMELIMIT),
                accelRead(REG_TIMELATENCY), accelRead(REG_TIMEWINDOW),
                digitalRead(INT_OR) == LOW ? "LOW" : "HIGH");
}

bool setupDoubleTap() {
  dumpAccelRegs("before-click");

  fed4.setAccelRange(LIS3DH_RANGE_2_G);
  fed4.setAccelPerformanceMode(LIS3DH_MODE_HIGH_RESOLUTION);
  fed4.setAccelDataRate(LIS3DH_DATARATE_400_HZ);
  delay(20); // ST settling after ODR change (~7/ODR, plus margin)

  // HPM=00 normal mode, HPCLICK on. Filter DC is reset by reading REFERENCE.
  uint8_t ctrl2 = accelRead(REG_CTRL2);
  if (ctrl2 == 0xFF) {
    Serial.println("CTRL2 read failed");
    return false;
  }
  ctrl2 = (uint8_t)((ctrl2 & 0x3F) | 0x04);
  if (!accelWrite(REG_CTRL2, ctrl2)) {
    Serial.println("CTRL2 write failed");
    return false;
  }
  accelRead(REG_REFERENCE);

  if (!accelWrite(REG_INT1CFG, 0x00)) {
    return false;
  }

  // Active-LOW INT1 so INT_OR can assert if we later watch the pin.
  uint8_t ctrl6 = accelRead(REG_CTRL6);
  if (ctrl6 == 0xFF) {
    return false;
  }
  ctrl6 |= 0x02;
  if (!accelWrite(REG_CTRL6, ctrl6)) {
    return false;
  }

  // Double-tap on X/Y/Z. Z is the screen-normal axis.
  if (!accelWrite(REG_CLICKCFG, 0x2A) ||
      !accelWrite(REG_CLICKTHS, 0x80 | CLICK_THRESH) ||
      !accelWrite(REG_TIMELIMIT, CLICK_TIMELIMIT) ||
      !accelWrite(REG_TIMELATENCY, CLICK_LATENCY) ||
      !accelWrite(REG_TIMEWINDOW, CLICK_WINDOW) ||
      !accelWrite(REG_CTRL3, 0x80)) {
    Serial.println("Click register write failed");
    return false;
  }
  accelRead(REG_CLICKSRC); // clear stale latch
  delay(5);

  dumpAccelRegs("after-click");

  const uint8_t ctrl1 = accelRead(REG_CTRL1);
  const uint8_t cfg = accelRead(REG_CLICKCFG);
  const uint8_t ths = accelRead(REG_CLICKTHS);
  const uint8_t ctrl3 = accelRead(REG_CTRL3);
  const bool ok = ((ctrl1 & 0xF0) == 0x70) && (cfg == 0x2A) &&
                  (ths == (uint8_t)(0x80 | CLICK_THRESH)) && (ctrl3 == 0x80);
  if (!ok) {
    Serial.println("Click readback mismatch");
  }
  return ok;
}

bool pollClick(uint8_t *srcOut) {
  // Reading CLICK_SRC clears IA and can abort an in-progress double-tap.
  // Only read after INT_OR asserts.
  if (digitalRead(INT_OR) != LOW) {
    return false;
  }
  uint8_t src = accelRead(REG_CLICKSRC);
  if (src == 0xFF) {
    i2cFailCount++;
    return false;
  }
  if (srcOut) {
    *srcOut = src;
  }
  return (src & 0x40) != 0; // IA
}

void sampleAccelDebug() {
  float x, y, z;
  fed4.readAccel(x, y, z);
  const float g = 9.80665f;
  x /= g;
  y /= g;
  z /= g;
  if (haveLastAccel) {
    float dx = fabsf(x - lastX);
    float dy = fabsf(y - lastY);
    float dz = fabsf(z - lastZ);
    float d = dx;
    if (dy > d) d = dy;
    if (dz > d) d = dz;
    if (d > peakDeltaG) {
      peakDeltaG = d;
    }
  }
  lastX = x;
  lastY = y;
  lastZ = z;
  haveLastAccel = true;
  if (digitalRead(INT_OR) == LOW) {
    sawIntOrLow = true;
  }
}

void printAccelDebug() {
  Serial.printf("dbg xyz=%.3f,%.3f,%.3f g peakΔ=%.3f g click=0x%02X INT_OR=%s sawLOW=%d clicks=%lu i2cFail=%lu\n",
                lastX, lastY, lastZ, peakDeltaG, lastClickSrc,
                digitalRead(INT_OR) == LOW ? "LOW" : "HIGH",
                sawIntOrLow ? 1 : 0,
                (unsigned long)clickCount, (unsigned long)i2cFailCount);
  peakDeltaG = 0;
  sawIntOrLow = false;
}

void setFrontlight(bool on) {
  backlightOn = on;
  fed4.displayLight(on);
}

void wakeFrontlight() {
  setFrontlight(true);
  lightOffAtMs = millis() + LIGHT_WAKE_MS;
}

void printCentered(const char *text, int16_t baselineY) {
  int16_t x1, y1;
  uint16_t w, h;
  fed4.getTextBounds(text, 0, baselineY, &x1, &y1, &w, &h);
  int16_t x = ((int16_t)fed4.width() - (int16_t)w) / 2;
  if (x < 4) {
    x = 4;
  }
  fed4.setCursor(x, baselineY);
  fed4.print(text);
}

void printRow(const char *label, const char *value, int16_t baselineY) {
  fed4.setCursor(10, baselineY);
  fed4.print(label);

  int16_t x1, y1;
  uint16_t w, h;
  fed4.getTextBounds(value, 0, baselineY, &x1, &y1, &w, &h);
  fed4.setCursor((int16_t)fed4.width() - 10 - (int16_t)w, baselineY);
  fed4.print(value);
}

void drawTestScreen() {
  const int16_t W = fed4.width();
  const int16_t H = fed4.height();
  fed4.fillRect(0, 0, W, H, DISPLAY_BLACK);
  fed4.setTextWrap(false);
  fed4.setTextColor(DISPLAY_WHITE);
  fed4.setTextSize(1);

  fed4.setFont(&FreeSansBold9pt7b);
  printCentered("FED4 DISPLAY", 24);
  fed4.drawLine(8, 32, W - 8, 32, DISPLAY_WHITE);

  fed4.setFont(&FreeSansBold12pt7b);
  printCentered("PELLETS", 58);

  char buf[12];
  snprintf(buf, sizeof(buf), "%d", MOCK_PELLETS);
  fed4.setFont(&FreeSansBold24pt7b);
  printCentered(buf, 114);

  fed4.drawLine(8, 126, W - 8, 126, DISPLAY_WHITE);

  fed4.setFont(&FreeSansBold12pt7b);
  snprintf(buf, sizeof(buf), "%d", MOCK_LEFT);
  printRow("Left", buf, 154);
  snprintf(buf, sizeof(buf), "%d", MOCK_CENTER);
  printRow("Center", buf, 183);
  snprintf(buf, sizeof(buf), "%d", MOCK_RIGHT);
  printRow("Right", buf, 212);

  fed4.drawLine(8, 224, W - 8, 224, DISPLAY_WHITE);

  printRow("Batt", "3.7V", 252);
  printRow("Env", "23C 45%", 281);

  fed4.setFont(nullptr);
  fed4.setCursor(8, 300);
  fed4.print("ID ");
  if (MOCK_MOUSE < 10) {
    fed4.print("000");
  }
  fed4.print(MOCK_MOUSE);
  fed4.print("  BL ");
  fed4.print(backlightOn ? "ON" : "OFF");
  fed4.print("  TAP");

  fed4.refresh();
}

void setup() {
  Serial.begin(115200);
  delay(2000);

  if (!fed4.begin("DisplayTest")) {
    Serial.println("FED4 begin() failed");
    while (1) delay(10);
  }

  if (!setupDoubleTap()) {
    Serial.println("Double-tap setup failed");
  } else {
    Serial.println("LIS2DH12 double-tap armed (400 Hz, HPCLICK, poll CLICK_SRC)");
  }

  setFrontlight(true);
  drawTestScreen();

  Serial.println("FED4 Display test ready.");
  Serial.println("Button 1: toggle backlight");
  Serial.println("Button 2: toggle front RGB rainbow");
  Serial.println("Button 3: Welcome to FED4");
  Serial.println("Double-tap: frontlight 5 s (only while off)");
  Serial.println("Side LED mirrors PIR");
  Serial.println("Tap debug: idle loop watches INT_OR only; CLICK_SRC is read after the pin asserts");
  Serial.println("Expect after-click: WHOAMI=0x33 CTRL1=0x77 CTRL2 HPCLICK CTRL3=0x80 CFG=0x2A");
}

void loop() {
  fed4.updateStatusLedFromMotion();
  sampleAccelDebug();

  uint8_t clickSrc = 0;
  if (digitalRead(INT_OR) == LOW) {
    if (pollClick(&clickSrc)) {
      lastClickSrc = clickSrc;
      clickCount++;
      const bool ia = (clickSrc & 0x40) != 0;
      const bool dclick = (clickSrc & 0x20) != 0;
      const bool sclick = (clickSrc & 0x10) != 0;
      Serial.printf("CLICK_SRC=0x%02X IA=%d D=%d S=%d INT_OR=%s\n",
                    clickSrc, ia ? 1 : 0, dclick ? 1 : 0, sclick ? 1 : 0,
                    digitalRead(INT_OR) == LOW ? "LOW" : "HIGH");
      if (dclick && !backlightOn) {
        wakeFrontlight();
        drawTestScreen();
      }
    } else {
      Serial.printf("INT_OR LOW but no click IA, CLICK_SRC=0x%02X\n", clickSrc);
      delay(20);
    }
  }

  if ((millis() - lastDebugMs) >= DEBUG_PERIOD_MS) {
    lastDebugMs = millis();
    printAccelDebug();
  }

  if (lightOffAtMs != 0 && (int32_t)(millis() - lightOffAtMs) >= 0) {
    lightOffAtMs = 0;
    setFrontlight(false);
    Serial.println("Frontlight timeout");
    drawTestScreen();
  }

  bool b1 = digitalRead(BUTTON_1);
  bool b2 = digitalRead(BUTTON_2);
  bool b3 = digitalRead(BUTTON_3);

  if (b1 && !wasB1) {
    lightOffAtMs = 0;
    setFrontlight(!backlightOn);
    Serial.print("Backlight: ");
    Serial.println(backlightOn ? "ON" : "OFF");
    drawTestScreen();
    while (digitalRead(BUTTON_1)) delay(10);
  }

  if (b2 && !wasB2) {
    rgbOn = !rgbOn;
    Serial.print("RGB: ");
    Serial.println(rgbOn ? "ON" : "OFF");
    if (!rgbOn) {
      fed4.lightsOff();
    }
    drawTestScreen();
    while (digitalRead(BUTTON_2)) delay(10);
  }

  if (rgbOn && (millis() - lastRainbowMs >= 10)) {
    lastRainbowMs = millis();
    for (uint8_t i = 0; i < NUM_STRIP_LEDS; i++) {
      CRGB rgb = CHSV(rainbowHue + i * (255 / NUM_STRIP_LEDS), 255, 255);
      uint32_t color = ((uint32_t)rgb.r << 16) | ((uint32_t)rgb.g << 8) | rgb.b;
      fed4.setStripPixel(i, color);
    }
    rainbowHue++;
  }

  if (b3 && !wasB3) {
    Serial.println("Button 3 - Welcome to FED4");
    fed4.playStartup();
    while (digitalRead(BUTTON_3)) delay(10);
  }

  wasB1 = b1;
  wasB2 = b2;
  wasB3 = b3;
  delay(10);
}

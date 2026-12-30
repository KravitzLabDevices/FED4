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
 * Side STATUS_LED mirrors the live PIR_MOTION level.
 */

#include <FED4.h>

FED4 fed4;
bool backlightOn = true;
bool rgbOn = false;
uint8_t rainbowHue = 0;
unsigned long lastRainbowMs = 0;
bool wasB1 = false;
bool wasB2 = false;
bool wasB3 = false;

void drawTestScreen() {
  fed4.clearDisplay(); // white background

  fed4.setTextSize(1);
  fed4.setTextColor(DISPLAY_BLACK);
  fed4.setCursor(8, 30);
  fed4.print("FED4 DISPLAY TEST");

  fed4.setCursor(8, 55);
  fed4.print("Panel: TN0216 MIP");

  fed4.setCursor(8, 80);
  fed4.print("Backlight: ");
  fed4.print(backlightOn ? "ON" : "OFF");

  fed4.setCursor(8, 110);
  fed4.print("B1: backlight");
  fed4.setCursor(8, 130);
  fed4.print("B2: RGB ");
  fed4.print(rgbOn ? "ON" : "OFF");
  fed4.setCursor(8, 150);
  fed4.print("B3: welcome clip");
  fed4.setCursor(8, 170);
  fed4.print("Side LED: PIR");

  // High-contrast box to validate rendering.
  fed4.fillRect(8, 195, 120, 20, DISPLAY_BLACK);
  fed4.setCursor(12, 210);
  fed4.setTextColor(DISPLAY_WHITE);
  fed4.print("BLACK BAR TEST");

  fed4.refresh();
}

void setup() {
  Serial.begin(115200);
  delay(2000);

  if (!fed4.begin("DisplayTest")) {
    Serial.println("FED4 begin() failed");
    while (1) delay(10);
  }

  backlightOn = true;
  fed4.displayLight(true);
  drawTestScreen();

  Serial.println("FED4 Display test ready.");
  Serial.println("Button 1: toggle backlight");
  Serial.println("Button 2: toggle front RGB rainbow");
  Serial.println("Button 3: Welcome to FED4");
  Serial.println("Side LED mirrors PIR");
}

void loop() {
  fed4.updateStatusLedFromMotion();

  bool b1 = digitalRead(BUTTON_1);
  bool b2 = digitalRead(BUTTON_2);
  bool b3 = digitalRead(BUTTON_3);

  if (b1 && !wasB1) {
    backlightOn = !backlightOn;
    fed4.displayLight(backlightOn);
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

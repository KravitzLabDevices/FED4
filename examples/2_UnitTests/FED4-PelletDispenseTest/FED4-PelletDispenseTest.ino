/*
  All pellet-current tests in one sketch.

  Bottom button (GPIO 15): start the test on screen.
  Middle button (GPIO 16): previous test.
  Top button (GPIO 39): next test.

  T0 through T7 and Tid are the original programs. Hold the top button to
  switch those between an 8-hole and a 16-hole hopper.
  M8C2, M8C1, M16C2, and M16C1 are the matrix runs. Each one sets its own
  hopper and coil count. A 16-hole run uses half the 8-hole step distance.

  A press does not reset the device. The library's middle-button handler
  calls esp_restart() after a 1 s hold, and the top-button handler opens a
  menu that restarts on exit. This sketch turns those handlers off
  (wakeButtonActions) and reads the pins itself.

  A choice counts only after every button has been released, then one button
  is held steadily while the other two stay up. A pin that is already high
  (GPIO 39 can stick from JTAG) does not move the menu and does not start a run.

  During a run, any button that was not already held stops the test and
  returns to this menu. That press does not reset the device.
  Unplug USB and start the JouleScope during the 8 s countdown.
  Branch test/pellet-dispense-efficiency (FED4_PELLET_TEST 1).
*/
#include <FED4.h>
#ifndef FED4_PELLET_TEST
#error FED4_PELLET_TEST must be 1. Use branch test/pellet-dispense-efficiency.
#endif

FED4 fed4;

struct PelletMenuItem
{
  const char *preset;
  const char *line1;
  const char *line2;
  FedPelletRunKind kind;
  uint16_t count;
  void (*apply)(FedDispenseConfig &cfg);
};

static void cfgJamOff(FedDispenseConfig &cfg)
{
  cfg.minorJam = false;
  cfg.vibrateJam = false;
}

static void cfgWave(FedDispenseConfig &cfg)
{
  cfg.driveMode = FedDriveMode::Wave1Coil;
}

static void cfgFull(FedDispenseConfig &cfg)
{
  cfg.driveMode = FedDriveMode::Full2Coil;
}

static void cfgHalf(FedDispenseConfig &cfg)
{
  cfg.driveMode = FedDriveMode::Half;
  cfg.stepUs = 2450;
}

static void cfgNoPause(FedDispenseConfig &cfg)
{
  cfg.pauseEveryTurns = 0;
  cfg.pauseMs = 0;
}

static void cfgStep3000(FedDispenseConfig &cfg)
{
  cfgNoPause(cfg);
  cfg.stepUs = 3000;
}

static void cfgStep2000(FedDispenseConfig &cfg)
{
  cfgNoPause(cfg);
  cfg.stepUs = 2000;
}

static void cfgCcw(FedDispenseConfig &cfg)
{
  cfg.direction = FedDispenseDir::CCW;
}

static void cfgAlternate(FedDispenseConfig &cfg)
{
  cfg.direction = FedDispenseDir::AlternatePerPellet;
}

static void cfgRock(FedDispenseConfig &cfg)
{
  cfg.direction = FedDispenseDir::Rock;
  cfg.rockForward = 40;
  cfg.rockBack = 10;
}

static void cfgReverse(FedDispenseConfig &cfg)
{
  cfg.minorJam = false;
  cfg.vibrateJam = false;
  cfg.reverseOnStall = true;
  cfg.stallSteps = 400;
  cfg.reverseSteps = 80;
}

static void cfgNoJam(FedDispenseConfig &cfg)
{
  cfg.minorJam = false;
  cfg.vibrateJam = false;
  cfg.reverseOnStall = false;
}

static void cfgCell(FedDispenseConfig &cfg, FedDriveMode mode, uint8_t holes)
{
  cfg.driveMode = mode;
  cfg.hopperHoles = holes;
}

static void cfgM8C2(FedDispenseConfig &cfg) { cfgCell(cfg, FedDriveMode::Full2Coil, 8); }
static void cfgM8C1(FedDispenseConfig &cfg) { cfgCell(cfg, FedDriveMode::Wave1Coil, 8); }
static void cfgM16C2(FedDispenseConfig &cfg) { cfgCell(cfg, FedDriveMode::Full2Coil, 16); }
static void cfgM16C1(FedDispenseConfig &cfg) { cfgCell(cfg, FedDriveMode::Wave1Coil, 16); }

static const PelletMenuItem kTests[] = {
    {"T0", "Current algorithm", "20 pellets", FedPelletRunKind::Dispense, 20, nullptr},
    {"T1a", "Jam routines on", "20 pellets", FedPelletRunKind::Dispense, 20, nullptr},
    {"T1b", "Jam routines off", "20 pellets", FedPelletRunKind::Dispense, 20, cfgJamOff},
    {"T2a", "No pellets", "10 rev each way", FedPelletRunKind::StepLoss, 0, nullptr},
    {"T2b", "One coil", "20 pellets", FedPelletRunKind::Dispense, 20, cfgWave},
    {"T2c", "Two coils", "20 pellets", FedPelletRunKind::Dispense, 20, cfgFull},
    {"T2d", "Half step 2450 us", "20 pellets", FedPelletRunKind::Dispense, 20, cfgHalf},
    {"T3a", "No 1 s pause", "4900 us step", FedPelletRunKind::Dispense, 20, cfgNoPause},
    {"T3b", "No pause", "3000 us step", FedPelletRunKind::Dispense, 20, cfgStep3000},
    {"T3c", "No pause", "2000 us step", FedPelletRunKind::Dispense, 20, cfgStep2000},
    {"T4a", "Clockwise", "20 pellets", FedPelletRunKind::Dispense, 20, nullptr},
    {"T4b", "Counterclockwise", "20 pellets", FedPelletRunKind::Dispense, 20, cfgCcw},
    {"T4c", "Flip each pellet", "20 pellets", FedPelletRunKind::Dispense, 20, cfgAlternate},
    {"T4d", "Rock 40 fwd 10 back", "20 pellets", FedPelletRunKind::Dispense, 20, cfgRock},
    {"T5a", "Minor and vibrate", "20 pellets", FedPelletRunKind::Dispense, 20, nullptr},
    {"T5b", "Reverse after stall", "20 pellets", FedPelletRunKind::Dispense, 20, cfgReverse},
    {"T5c", "No extra motion", "20 pellets", FedPelletRunKind::Dispense, 20, cfgNoJam},
    {"T6", "Hopper comparison", "20 pellets", FedPelletRunKind::Dispense, 20, nullptr},
    {"T7", "Stopper in, feed()", "20 pellets", FedPelletRunKind::Realism, 20, nullptr},
    {"Tid", "Motor off", "60 seconds", FedPelletRunKind::Idle, 60, nullptr},
    {"M8C2", "8 holes, 2 coils", "20 pellets, baseline", FedPelletRunKind::Dispense, 20, cfgM8C2},
    {"M8C1", "8 holes, 1 coil", "20 pellets", FedPelletRunKind::Dispense, 20, cfgM8C1},
    {"M16C2", "16 holes, 2 coils", "20 pellets, half steps", FedPelletRunKind::Dispense, 20, cfgM16C2},
    {"M16C1", "16 holes, 1 coil", "20 pellets, half steps", FedPelletRunKind::Dispense, 20, cfgM16C1},
};

static const int kTestCount = sizeof(kTests) / sizeof(kTests[0]);
static int gIndex = 0;
static uint8_t gHopper = 8;

// Plain numbers, not an enum class. The Arduino IDE inserts a prototype for
// waitPress() above this file, and that prototype cannot see a type defined here.
static const uint8_t kMenuStart = 1;
static const uint8_t kMenuPrev = 2;
static const uint8_t kMenuNext = 3;
static const uint8_t kMenuHopper = 4;

static void paintLines(const char *l0, const char *l1 = nullptr, const char *l2 = nullptr,
                       const char *l3 = nullptr, const char *l4 = nullptr, const char *l5 = nullptr,
                       const char *l6 = nullptr, const char *l7 = nullptr)
{
  const char *lines[] = {l0, l1, l2, l3, l4, l5, l6, l7};
  fed4.fillRect(0, 0, fed4.width(), fed4.height(), DISPLAY_WHITE);
  fed4.setFont(nullptr);
  fed4.setTextSize(1);
  fed4.setTextColor(DISPLAY_BLACK);
  for (int i = 0; i < 8; i++)
  {
    if (lines[i] == nullptr)
    {
      continue;
    }
    fed4.setCursor(4, 16 + i * 18);
    fed4.print(lines[i]);
  }
  fed4.refresh();
}

static void showMenu()
{
  const PelletMenuItem &item = kTests[gIndex];
  char place[28];
  char hopper[28];
  snprintf(place, sizeof(place), "%d / %d  %s", gIndex + 1, kTestCount, item.preset);
  const bool locksHopper = item.preset[0] == 'M';
  if (locksHopper)
  {
    snprintf(hopper, sizeof(hopper), "Hopper locked by test");
  }
  else if (gHopper > 8)
  {
    snprintf(hopper, sizeof(hopper), "Hopper %u, half steps", (unsigned)gHopper);
  }
  else
  {
    snprintf(hopper, sizeof(hopper), "Hopper %u", (unsigned)gHopper);
  }
  paintLines("Pellet tests", place, item.line1, item.line2, hopper,
             "Bottom start", "Middle previous", "Top next, hold hopper");
}

static int buttonsDown()
{
  const bool b1 = digitalRead(BUTTON_1) == HIGH;
  const bool b2 = digitalRead(BUTTON_2) == HIGH;
  const bool b3 = digitalRead(BUTTON_3) == HIGH;
  const int n = (int)b1 + (int)b2 + (int)b3;
  if (n != 1)
  {
    return 0;
  }
  if (b1)
  {
    return 1;
  }
  if (b2)
  {
    return 2;
  }
  return 3;
}

static const char *heldName()
{
  if (digitalRead(BUTTON_1) == HIGH)
  {
    return "Release bottom button";
  }
  if (digitalRead(BUTTON_2) == HIGH)
  {
    return "Release middle button";
  }
  if (digitalRead(BUTTON_3) == HIGH)
  {
    return "Release top button";
  }
  return "Release buttons";
}

/** Block until every button has been low for 50 ms. A stuck pin stays here. */
static void waitReleased()
{
  uint32_t clearSince = 0;
  uint32_t heldSince = 0;
  bool told = false;
  while (true)
  {
    if (buttonsDown() == 0 && digitalRead(BUTTON_1) == LOW &&
        digitalRead(BUTTON_2) == LOW && digitalRead(BUTTON_3) == LOW)
    {
      heldSince = 0;
      if (clearSince == 0)
      {
        clearSince = millis();
      }
      if ((millis() - clearSince) >= 50)
      {
        return;
      }
    }
    else
    {
      clearSince = 0;
      if (heldSince == 0)
      {
        heldSince = millis();
      }
      if (!told && (millis() - heldSince) >= 300)
      {
        told = true;
        paintLines("Pellet tests", heldName(), "Waiting for release",
                   "This does not reset", nullptr, nullptr, nullptr, nullptr);
      }
    }
    delay(10);
  }
}

/**
 * One clean press: all released, then a single button high for 40 ms.
 * Returns 1, 2, or 3. Does not treat a pin that was already high as a press.
 */
static uint8_t waitPress()
{
  waitReleased();
  showMenu();
  int candidate = 0;
  uint32_t since = 0;
  while (true)
  {
    const int down = buttonsDown();
    if (down == 0)
    {
      candidate = 0;
      since = 0;
    }
    else if (down != candidate)
    {
      candidate = down;
      since = millis();
    }
    else if ((millis() - since) >= 40)
    {
      const uint32_t downAt = since;
      while (buttonsDown() == candidate)
      {
        // Hold the top button to switch 8 / 16. A short press still means next.
        if (candidate == 3 && (millis() - downAt) >= 700)
        {
          gHopper = (gHopper >= 16) ? 8 : 16;
          Serial.printf("MENU_HOPPER %u\n", (unsigned)gHopper);
          showMenu();
          waitReleased();
          return kMenuHopper;
        }
        delay(10);
      }
      if (candidate == 1)
      {
        return kMenuStart;
      }
      if (candidate == 2)
      {
        return kMenuPrev;
      }
      return kMenuNext;
    }
    delay(10);
  }
}

static void runSelected()
{
  const PelletMenuItem &item = kTests[gIndex];
  FedPelletRunRequest run;
  run.preset = item.preset;
  run.kind = item.kind;
  run.count = item.count;
  run.config.hopperHoles = gHopper;
  if (item.apply != nullptr)
  {
    item.apply(run.config);
  }
  char presetBuf[16];
  if (strcmp(item.preset, "T6") == 0)
  {
    snprintf(presetBuf, sizeof(presetBuf), "T6-%u", (unsigned)gHopper);
    run.preset = presetBuf;
  }
  Serial.printf("MENU_START %s hopper=%u\n", run.preset, (unsigned)run.config.hopperHoles);
  fed4.runPelletTest(run);
  if (fed4.pelletRunStopped)
  {
    Serial.printf("MENU_STOP %s\n", run.preset);
    return;
  }
  Serial.printf("MENU_DONE %s\n", run.preset);
  paintLines("DONE", run.preset, "Stop JouleScope", "Press any button",
             "to pick the next test", nullptr, nullptr, nullptr);
  waitReleased();
  waitPress();
  waitReleased();
}

void setup()
{
  // GPIO 39 is JTAG MTCK until the pin mux moves it to GPIO. Do that before
  // begin(), so a top-button press during init cannot clock the debug module.
  pinMode(BUTTON_1, INPUT_PULLDOWN);
  pinMode(BUTTON_2, INPUT_PULLDOWN);
  pinMode(BUTTON_3, INPUT_PULLDOWN);

  fed4.wakeButtonActions = false;
  fed4.vitalIntervalSeconds = 300;
  fed4.logGasPressure = true;
  fed4.begin("PelletTest");
  Serial.println("Pellet menu: bottom=start middle=previous top=next (no reset)");
}

void loop()
{
  const uint8_t choice = waitPress();
  if (choice == kMenuNext)
  {
    gIndex = (gIndex + 1) % kTestCount;
    Serial.printf("MENU_NEXT %s\n", kTests[gIndex].preset);
    waitReleased();
  }
  else if (choice == kMenuPrev)
  {
    gIndex = (gIndex + kTestCount - 1) % kTestCount;
    Serial.printf("MENU_PREV %s\n", kTests[gIndex].preset);
    waitReleased();
  }
  else if (choice == kMenuStart)
  {
    waitReleased();
    runSelected();
  }
}

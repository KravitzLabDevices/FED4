#include "FED4.h"

#include "driver/gpio.h"

// High-level sleep function that handles device sleep and wake cycle
void FED4::sleep(int seconds)
{
  sleepSeconds = seconds;
  noPix();
  startSleep();
  wakeUp();
}

// For backward compatibility, keep the parameterless version
void FED4::sleep()
{
  sleep(sleepSeconds);
}

// PSV2 ON + one long light sleep + LEDC VCOM KEEP_ALIVE (no rail-off SPI teardown).
// Poke logData gated by FED4_DIAG_SKIP_SD_LOG (0 = enabled).
void FED4::startSleep()
{
  lastWakeSource = FedWakeSource::None;

  // Wait for all touch pads to be released before sleeping. Bounded at
  // FED4_TOUCH_RELEASE_WAIT_MS: past that we proceed to sleep anyway (the
  // timer wake stays armed) rather than spinning forever — an unbounded wait
  // here previously meant a device that never releases pads never sleeps,
  // never wakes, and logs nothing, which is one of the field failure's dead
  // ends (see docs/wiki/Poke-Functionality.md).
  Serial.println("startSleep: waiting for pads released...");
  Serial.flush();
  bool releaseEscaped = false;
  {
    const uint32_t waitStartMs = millis();
    uint32_t lastDiagMs = waitStartMs;
    bool didRescueChar = false;
    while (!fed4TouchPadsReleased(TOUCH_THRESHOLD))
    {
      const uint32_t nowMs = millis();
      const uint32_t elapsedMs = nowMs - waitStartMs;

      if (elapsedMs >= FED4_TOUCH_RELEASE_WAIT_MS)
      {
        Serial.printf(
            "startSleep: release wait exceeded %lu ms — proceeding to sleep anyway\n",
            (unsigned long)FED4_TOUCH_RELEASE_WAIT_MS);
        Serial.flush();
        releaseEscaped = true;
        break;
      }

      if (!didRescueChar && elapsedMs >= 2000)
      {
        didRescueChar = true;
        // A just-captured poke (wakePad) or a live HW-active pad is a finger,
        // not a stuck baseline. Rechar while loaded poisons Idle (1.7.1 log
        // FED4_0000_20260915_01_T.CSV: IdleR 9943→17809 after a 500 ms hold)
        // and the characterize window itself is ~1.7 s of ignored touches.
        if (wakePad != 0 || !fed4TouchAllPadsHwInactive())
        {
          Serial.println(
              "startSleep: pads stuck but poke/HW active — NOT re-characterizing");
          Serial.flush();
        }
        else
        {
          Serial.println(
              "startSleep: pads stuck (HW agrees inactive) — re-characterizing baselines...");
          Serial.flush();
          (void)fed4TouchCharacterizePads();
          fed4TouchNoteRechar();
          touchRecharPending = true;
        }
        continue;
      }
      if ((nowMs - lastDiagMs) >= 1000)
      {
        lastDiagMs = nowMs;
        const uint32_t rawL = fed4TouchRead(TOUCH_PAD_LEFT);
        const uint32_t rawC = fed4TouchRead(TOUCH_PAD_CENTER);
        const uint32_t rawR = fed4TouchRead(TOUCH_PAD_RIGHT);
        Serial.printf(
            "startSleep: pads NOT released after %lu ms | "
            "L raw=%lu idle=%lu rise=%.3f thr=%.3f | "
            "C raw=%lu idle=%lu rise=%.3f thr=%.3f | "
            "R raw=%lu idle=%lu rise=%.3f thr=%.3f\n",
            (unsigned long)(nowMs - waitStartMs),
            (unsigned long)rawL, (unsigned long)fed4TouchIdleL,
            (double)fed4TouchRiseFraction(rawL, fed4TouchIdleL),
            (double)fed4TouchRiseThreshL,
            (unsigned long)rawC, (unsigned long)fed4TouchIdleC,
            (double)fed4TouchRiseFraction(rawC, fed4TouchIdleC),
            (double)fed4TouchRiseThreshC,
            (unsigned long)rawR, (unsigned long)fed4TouchIdleR,
            (double)fed4TouchRiseFraction(rawR, fed4TouchIdleR),
            (double)fed4TouchRiseThreshR);
        Serial.flush();
      }
      delay(1);
    }

    touchLastReleaseWaitMs = (float)(millis() - waitStartMs);
    if (releaseEscaped)
    {
      Serial.printf("startSleep: pads NOT released after %lu ms — escaping bounded wait\n",
                    (unsigned long)touchLastReleaseWaitMs);
      touchStuckPending = true;
    }
    else
    {
      Serial.printf("startSleep: pads released after %lu ms\n",
                    (unsigned long)touchLastReleaseWaitMs);
      if (touchLastReleaseWaitMs >= (float)FED4_TOUCH_RELEASE_LOG_MS)
        touchReleaseWaitPending = true;
    }
    Serial.flush();
  }

  // Clear poke latches and push to MIP — panel retains pixels until refresh
  resetTouchFlags();
  wakePad = 0;
  if (displayBuffer != nullptr)
  {
    displayIndicators();
    refresh(); // GPIO VCOM invert for this frame
  }

  noPix();
  enableAmp(false); // EXP_AMP_SD LOW; PSV2 stays on

  if (sleepyLEDs)
  {
    lightsOff();
    PSV3_OFF();
  }

  // 3.3V2 stays powered — photogates / SD keep VCC (no SPI.end / pin-hold)
  PSV2_ON();

  if (sleepSeconds <= 0)
  {
    lastWakeSource = FedWakeSource::Timer;
    return;
  }

  if (interruptPending())
  {
    printInterruptStatus("pre-sleep");
  }

  // INT_OR must not wake us (held-low spam). Buttons may wake via GPIO.
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
  gpio_wakeup_disable((gpio_num_t)INT_OR);
  gpio_wakeup_disable((gpio_num_t)PHOTOGATE_1);
  gpio_wakeup_enable((gpio_num_t)BUTTON_1, GPIO_INTR_HIGH_LEVEL);
  gpio_wakeup_enable((gpio_num_t)BUTTON_2, GPIO_INTR_HIGH_LEVEL);
  gpio_wakeup_enable((gpio_num_t)BUTTON_3, GPIO_INTR_HIGH_LEVEL);
  esp_sleep_enable_gpio_wakeup();

  fed4TouchClearWakePadLatch();
  fed4TouchEnableTouchpadWakeup();

  // Continuous VCOM via LEDC through light sleep.
  // PIR counter is read about every 4 s so a long sleep is not one activity
  // credit. Those wakes stay inside this function: read three bytes, sleep
  // again. Touch, a button, or the end of the budget (sleep or Vital) returns.
  // Without the counter, one sleep covers the whole budget.
  int timerSeconds = sleepSeconds;
  const uint32_t untilVital = secondsUntilVital();
  if (untilVital < (uint32_t)timerSeconds)
  {
    timerSeconds = (int)untilVital;
    if (timerSeconds < 1)
    {
      timerSeconds = 1;
    }
  }

  startVcomLedc();
  const uint32_t deadline = millis() + (uint32_t)timerSeconds * 1000UL;
  esp_sleep_wakeup_cause_t cause = ESP_SLEEP_WAKEUP_TIMER;
  bool buttonHigh = false;

  Serial.printf("startSleep: light sleep %d s, PIR sample %lu ms\n",
                timerSeconds, (unsigned long)(pirCounterAvailable ? PIR_SAMPLE_MS : 0));
  Serial.flush();

  while (true)
  {
    const uint32_t nowMs = millis();
    const uint32_t remainMs = (nowMs >= deadline) ? 0 : (deadline - nowMs);
    if (remainMs < 50)
    {
      cause = ESP_SLEEP_WAKEUP_TIMER;
      break;
    }

    uint32_t chunkMs = remainMs;
    if (pirCounterAvailable && chunkMs > PIR_SAMPLE_MS)
    {
      chunkMs = PIR_SAMPLE_MS;
    }

    esp_sleep_enable_timer_wakeup((uint64_t)chunkMs * 1000ULL);
    esp_light_sleep_start();

    cause = esp_sleep_get_wakeup_cause();
    buttonHigh = digitalRead(BUTTON_1) == HIGH ||
                 digitalRead(BUTTON_2) == HIGH ||
                 digitalRead(BUTTON_3) == HIGH;
    const bool touch = cause == ESP_SLEEP_WAKEUP_TOUCHPAD ||
                       fed4TouchAnyPadActive(TOUCH_THRESHOLD);
    if (touch || buttonHigh || cause != ESP_SLEEP_WAKEUP_TIMER)
    {
      break;
    }

    if (pirCounterAvailable)
    {
      i2cReinitBus();
      updateMotionCount();
    }
  }

  fed4PokeTimingReset();
  fed4PokeTimingMark(FED4_POKE_T_WAKE);

  Serial.printf("startSleep: woke cause=%d buttonHigh=%d\n", (int)cause,
                (int)buttonHigh);
  Serial.flush();

  if (cause == ESP_SLEEP_WAKEUP_TOUCHPAD || fed4TouchAnyPadActive(TOUCH_THRESHOLD))
  {
    lastWakeSource = FedWakeSource::Touch;
  }
  else if (buttonHigh)
  {
    lastWakeSource = FedWakeSource::Button;
  }
  else
  {
    lastWakeSource = FedWakeSource::Timer;
  }

  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);

  // Restore INT_OR + button GPIO wake for awake code paths
  gpio_wakeup_enable((gpio_num_t)INT_OR, GPIO_INTR_LOW_LEVEL);
  gpio_wakeup_enable((gpio_num_t)BUTTON_1, GPIO_INTR_HIGH_LEVEL);
  gpio_wakeup_enable((gpio_num_t)BUTTON_2, GPIO_INTR_HIGH_LEVEL);
  gpio_wakeup_enable((gpio_num_t)BUTTON_3, GPIO_INTR_HIGH_LEVEL);
  esp_sleep_enable_gpio_wakeup();
}

FedEvent FED4::waitUntil(uint32_t updateIntervalSeconds)
{
  FedEvent event;

  const int savedSeconds = sleepSeconds;
  sleepSeconds = (updateIntervalSeconds > 0) ? (int)updateIntervalSeconds : 1;

  noPix();
  startSleep();
  wakeUp();

  checkLateRetrieval();

  sleepSeconds = savedSeconds;

  event.source = lastWakeSource;

  if (leftTouch)
  {
    event.source = FedWakeSource::Touch;
    event.pad = FedPad::Left;
  }
  else if (centerTouch)
  {
    event.source = FedWakeSource::Touch;
    event.pad = FedPad::Center;
  }
  else if (rightTouch)
  {
    event.source = FedWakeSource::Touch;
    event.pad = FedPad::Right;
  }
  else if (wakePad >= 1 && wakePad <= 3)
  {
    event.source = FedWakeSource::Touch;
    event.pad = static_cast<FedPad>(wakePad);
  }
  else if (lastWakeSource == FedWakeSource::Button)
  {
    if (digitalRead(BUTTON_1) == HIGH)
    {
      event.button = 1;
    }
    else if (digitalRead(BUTTON_2) == HIGH)
    {
      event.button = 2;
    }
    else if (digitalRead(BUTTON_3) == HIGH)
    {
      event.button = 3;
    }
  }

  fed4PokeTimingMark(FED4_POKE_T_CLASSIFIED);

  // LED only when a poke pad was resolved (not timer / not touch-wake without ID)
  if (event.source == FedWakeSource::Touch && event.pad != FedPad::None)
  {
    redPix(1);
  }

#if !FED4_DIAG_SKIP_SD_LOG
  if (event.source == FedWakeSource::Touch)
  {
    if (event.pad == FedPad::Left)
    {
      logData("Left");
    }
    else if (event.pad == FedPad::Center)
    {
      logData("Center");
    }
    else if (event.pad == FedPad::Right)
    {
      logData("Right");
    }
  }
#else
  if (event.source == FedWakeSource::Touch)
  {
    Serial.println("DIAG: skip poke logData (FED4_DIAG_SKIP_SD_LOG)");
  }
#endif
  fed4PokeTimingMark(FED4_POKE_T_LOG_DONE);

#if FED4_ENABLE_TOUCH_LOG
  // Touch diagnostic rows — after the POKE_TIMING log mark so the wiki latency
  // table still measures logData() alone.
  if (touchRecharPending)
  {
    logTouch("Rechar");
    touchRecharPending = false;
  }
  if (touchStuckPending)
  {
    // startSleep()'s release wait hit FED4_TOUCH_RELEASE_WAIT_MS and slept
    // anyway with a pad still reading active.
    logTouch("Stuck");
    touchStuckPending = false;
  }
  if (touchReleaseWaitPending)
  {
    // Release wait exceeded FED4_TOUCH_RELEASE_LOG_MS but did not hit the hard
    // cap — a slower-than-normal release that did not need a rescue or escape.
    logTouch("ReleaseWait");
    touchReleaseWaitPending = false;
  }
  if (event.source == FedWakeSource::Touch)
  {
    // Unresolved touch wakes are a primary failure signature and are otherwise
    // invisible — the behavioral CSV writes no row for them.
    logTouch(event.pad != FedPad::None ? "Poke" : "TouchMiss");
  }
  else if (event.source == FedWakeSource::Timer)
  {
    // Only path that samples idle when nothing is happening — makes drift visible.
    logTouch("Heartbeat");
  }
#endif

  // Poke: skip sensors + full redraw (counters/indicators only). Timer/button: full.
  const bool pokeFast = (event.source == FedWakeSource::Touch &&
                         event.pad != FedPad::None);
  update(pokeFast ? FedUpdateMode::Poke : FedUpdateMode::Full);
  fed4PokeTimingMark(FED4_POKE_T_UPDATE_DONE);

  if (event.source == FedWakeSource::Touch)
  {
    const char *padName = "none";
    if (event.pad == FedPad::Left)
      padName = "Left";
    else if (event.pad == FedPad::Center)
      padName = "Center";
    else if (event.pad == FedPad::Right)
      padName = "Right";
    fed4PokeTimingPrint(padName);
  }

  return event;
}

void FED4::wakeUp()
{
  wakeCount++;
  fed4PokeTimingMark(FED4_POKE_T_WAKEUP);

  esp_sleep_wakeup_cause_t wakeCause = esp_sleep_get_wakeup_cause();

  if (wakeCause != ESP_SLEEP_WAKEUP_TOUCHPAD &&
      lastWakeSource != FedWakeSource::Touch)
  {
    wakePad = 0;
  }

  // Hand VCOM back to GPIO before any refresh()
  releaseVcomLedcToGpio();

  // Rails: PSV2 was left on; re-assert enables. No SPI.end / remount for rail cycle.
  PSV2_ON();
  PSV3_ON();
  delay(1);

  pinMode(PHOTOGATE_1, INPUT_PULLUP);
  pinMode(PHOTOGATE_2, INPUT_PULLUP);
  pinMode(PHOTOGATE_3, INPUT_PULLUP);
  pinMode(PHOTOGATE_4, INPUT_PULLUP);

  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);
  pinMode(DISPLAY_CS, OUTPUT);
  digitalWrite(DISPLAY_CS, LOW);
  reclaimSpiForDisplay();

  i2cReinitBus();
  delay(1);

  mcp.pinMode(EXP_HAPTIC, OUTPUT);
  mcp.digitalWrite(EXP_HAPTIC, LOW);

  enableAmp(true);

  if (wakeCause == ESP_SLEEP_WAKEUP_GPIO && interruptPending())
  {
    lastInterruptMask = scanAndClearInterrupts();
    Serial.printf("INT_OR wake: sources = 0x%02X\n", lastInterruptMask);
  }
  else
  {
    lastInterruptMask = INT_SRC_NONE;
  }

  if (wakeCause == ESP_SLEEP_WAKEUP_TOUCHPAD ||
      lastWakeSource == FedWakeSource::Touch ||
      fed4TouchAnyPadActive(TOUCH_THRESHOLD))
  {
    fed4PokeTimingMark(FED4_POKE_T_PRE_CAPTURE);
    capturePoke();
    fed4PokeTimingMark(FED4_POKE_T_CAPTURE_DONE);
  }

  // wakeButtonActions is false while a sketch owns the three buttons.
  // Leaving this on makes a 1 s hold of the middle button call esp_restart().
  if (wakeButtonActions &&
      (lastWakeSource == FedWakeSource::Button ||
       (wakeCause == ESP_SLEEP_WAKEUP_GPIO && !interruptPending())))
  {
    checkButton1();
    checkButton2();
    checkButton3();
  }

  noPix();
}

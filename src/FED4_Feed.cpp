#include "FED4.h"
#if FED4_PELLET_TEST
#include "esp_task_wdt.h"
#endif

/**
 * Dispense + settle + awake well monitor (≤20 s for precise retrievalTime).
 * If the pellet is still in the well after that window, pendingRetrieval is set;
 * waitUntil() calls checkLateRetrieval() on the next wake (PSV2 off in light sleep;
 * LatePelletTaken is coarse — up to the UI interval). DispenseError only from jammed().
 */
void FED4::feed()
{
    checkLateRetrieval(); // prior pending take may have happened during sleep
    initFeeding();
    dispense();
    handlePelletSettling();
    handlePelletInWell();
    finishFeeding();
}

void FED4::initFeeding()
{
    pelletPresent = checkForPellet();
    // pelletDropped = didPelletDrop();
    pelletReady = false;
    dispenseError = false;
    lightsOff();
    Serial.println("Feeding!");
}

void FED4::dispense()
{
    while (!pelletPresent && !dispenseError)
    {
        redPix();
        // pelletDropped = didPelletDrop();
        pelletPresent = checkForPellet();

#if FED4_PELLET_TEST
        // A new press ends the pellet run. This is not the wake-button reset.
        if (pelletStopRequested())
        {
            releaseMotor();
            break;
        }
#endif

        // Button 1: fake pelletPresent to exit dispense (lab/debug).
        // Pellet-current runs set ignoreButtons so a stuck GPIO cannot invent a pellet.
#if FED4_PELLET_TEST
        if (!dispenseCfg.ignoreButtons && digitalRead(BUTTON_1) == 1)
#else
        if (digitalRead(BUTTON_1) == 1)
#endif
        {
            hapticDoubleBuzz();
            marioPipe();
            pelletPresent = true;
        }

        // if (pelletDropped)
        // {
        //     blockPelletCount++;
        // }


#if FED4_PELLET_TEST
        // 16-hole pockets are half an 8-hole pocket. step(10) twenty-five times
        // is one 8-hole pellet and two 16-hole pellets.
        stepper.step(hopperScaledSteps(10));
#else
        stepper.step(10);
#endif 
        delay(2);
        motorTurns++;
        if (motorTurns % 25 == 0)
        {
            Serial.print("Dispensing... ");
            Serial.println(motorTurns / 25);
            releaseMotor();
#if FED4_PELLET_TEST
            for (int waitSlice = 0; waitSlice < 10; waitSlice++)
            {
                if (pelletStopRequested())
                {
                    break;
                }
                delay(100);
            }
            if (pelletStopRequested())
            {
                break;
            }
#else
            delay(1000);
#endif
        }

        handleJams(); // minor/vibrate clears — DispenseError only in jammed()
    }

    if (!dispenseError && pelletPresent)
    {
        pelletReady = true;
    }
}

void FED4::handleJams()
{
    if (motorTurns % 100 == 0)
    {
        minorJamClear();
    }

    if (motorTurns % 200 == 0)
    {
        vibrateJamClear();
    }

    // Hard give-up only — not while jam-clear motor moves are still the strategy
    if (motorTurns > 2000)
    {
        jammed();
    }
}

void FED4::handlePelletSettling()
{
    releaseMotor();

    if (!pelletReady)
    {
        return;
    }

    pelletDropTime = millis();
    pelletCount++;
    logData("PelletDrop");

    unsigned long startWait = millis();
    bool pelletDetected = false;

    while (millis() - startWait < 500)
    {
#if FED4_PELLET_TEST
        if (pelletStopRequested())
        {
            break;
        }
#endif
        if (checkForPellet())
        {
            pelletDetected = true;
            pelletWellTime = millis();
            break;
        }
        delay(10);
    }

    if (!pelletDetected)
    {
        dispenseError = true;
    }
}

void FED4::monitorPelletInWell(uint32_t retrievalTimeoutSec)
{
    pelletPresent = checkForPellet();
    updateDisplay();
    wakePad = 0;

    while (pelletPresent)
    {
#if FED4_PELLET_TEST
        if (pelletStopRequested())
        {
            break;
        }
#endif
        redPix();
        pelletPresent = checkForPellet();

        retrievalTime = (static_cast<float>(millis() - pelletWellTime)) / 1000.0f;
        if (retrievalTime > (float)retrievalTimeoutSec)
        {
            break;
        }

        if (fed4TouchAnyPadActive(TOUCH_THRESHOLD) && capturePoke())
        {
            switch (wakePad)
            {
            case 1:
                logData("LeftWithPellet");
                click();
                updateDisplay();
                outputPulse(1, 100);
                break;
            case 2:
                logData("CenterWithPellet");
                click();
                updateDisplay();
                redPix();
                outputPulse(2, 100);
                break;
            case 3:
                logData("RightWithPellet");
                click();
                updateDisplay();
                redPix();
                outputPulse(2, 100);
                break;
            default:
                break;
            }
            resetTouchFlags();
        }

        delay(10);
    }
}

void FED4::handlePelletInWell()
{
    if (!pelletReady || dispenseError)
    {
        return;
    }
    monitorPelletInWell(20);
}

void FED4::finishFeeding()
{
    redPix();

    if (pelletReady)
    {
        if (dispenseError)
        {
            retrievalTime = 0.0f;
            pendingRetrieval = false;
            pelletPresent = false;
            logData("PelletNotDetected");
            Serial.println("Pellet not detected in well");
        }
        else if (checkForPellet())
        {
            // Awake 20 s window ended; pellet still present — precise time stopped.
            // Next waitUntil wake (timer/touch/button) → checkLateRetrieval().
            pendingRetrieval = true;
            pelletPresent = true;
            Serial.println("Pellet still in well — pending late retrieval");
        }
        else
        {
            pendingRetrieval = false;
            pelletPresent = false;
            logData("PelletTaken");
            blockPokeCount = 0;
            Serial.println("Pellet Removed");
        }
    }

    pelletReady = false;
    if (!pendingRetrieval)
    {
        retrievalTime = 0.0f;
    }

    dispenseError = false;

    leftTouch = false;
    centerTouch = false;
    rightTouch = false;
}

/**
 * If feed() left a pellet in the well after the awake retrieval window, and the
 * well is now empty, log LatePelletTaken (approx retrievalTime — may span sleep).
 */
bool FED4::checkLateRetrieval()
{
    if (!pendingRetrieval)
    {
        return false;
    }

    if (checkForPellet())
    {
        return false; // still waiting
    }

    retrievalTime = (static_cast<float>(millis() - pelletWellTime)) / 1000.0f;
    pelletPresent = false; // clear before logData/displayIndicators refresh
    logData("LatePelletTaken");
    blockPokeCount = 0;
    pendingRetrieval = false;
    retrievalTime = 0.0f;
    Serial.println("Late pellet retrieval logged");
    return true;
}

bool FED4::checkForPellet()
{
    return !digitalRead(PHOTOGATE_1);
}

// bool FED4::didPelletDrop()
// {
//     if (dropSensorAvailable)
//     {
//         return !digitalRead(PHOTOGATE_4);
//     }
//     return false;
// }

bool FED4::initializeDropSensor()
{
    bool sensorStatus = digitalRead(PHOTOGATE_4);
    dropSensorAvailable = sensorStatus;
    return sensorStatus;
}

#if FED4_PELLET_TEST
// Drop-through counter. PHOTOGATE_1 is active LOW (beam blocked = pellet in the gate).
// FALLING counts one pellet. Debounce ignores contact bounce and the rising edge
// is not counted, so a pellet that falls through registers once.
static volatile uint32_t s_pelletIsrCount = 0;
static volatile uint32_t s_pelletIsrLastUs = 0;
static volatile uint32_t s_pelletDebounceUs = 4000;

static void IRAM_ATTR fed4PelletGateIsr()
{
    const uint32_t now = micros();
    if ((uint32_t)(now - s_pelletIsrLastUs) < s_pelletDebounceUs)
    {
        return;
    }
    s_pelletIsrLastUs = now;
    s_pelletIsrCount++;
}

void FED4::attachPelletTestIsr()
{
    s_pelletDebounceUs = (uint32_t)dispenseCfg.isrDebounceMs * 1000UL;
    pinMode(PHOTOGATE_1, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PHOTOGATE_1), fed4PelletGateIsr, FALLING);
}

void FED4::resetPelletIsr()
{
    noInterrupts();
    s_pelletIsrCount = 0;
    s_pelletIsrLastUs = micros();
    interrupts();
}

uint32_t FED4::pelletIsrTotal() const
{
    uint32_t count;
    noInterrupts();
    count = s_pelletIsrCount;
    interrupts();
    return count;
}

// Set by dispenseTestPellet from dispenseCfg.ignoreButtons.
static bool s_pelletIgnoreButtons = true;

static bool fed4ButtonAbort()
{
    return !s_pelletIgnoreButtons && digitalRead(BUTTON_1) == HIGH;
}

// Returns true if BUTTON_1 is held and this run is allowed to watch buttons.
static bool fed4DelayOrAbort(uint32_t ms)
{
    if (ms < 20)
    {
        delay(ms);
        return fed4ButtonAbort();
    }
    const uint32_t start = millis();
    while ((uint32_t)(millis() - start) < ms)
    {
        if (fed4ButtonAbort())
        {
            return true;
        }
        esp_task_wdt_reset();
        delay(10);
    }
    return false;
}

int8_t FED4::testTravelSign() const
{
    switch (dispenseCfg.direction)
    {
    case FedDispenseDir::CCW:
        return -1;
    case FedDispenseDir::AlternatePerPellet:
        return (pelletTestIndex % 2 == 0) ? 1 : -1;
    default:
        return 1;
    }
}

int32_t FED4::hopperScaledSteps(int32_t steps) const
{
    if (steps == 0)
    {
        return 0;
    }
    const int32_t sign = (steps < 0) ? -1 : 1;
    int32_t mag = (steps < 0) ? -steps : steps;
    const int holes = (dispenseCfg.hopperHoles < 8) ? 8 : (int)dispenseCfg.hopperHoles;
    mag = mag * 8 / holes;
    if (mag < 1)
    {
        mag = 1;
    }
    return sign * mag;
}

void FED4::scaleHopperMotion()
{
    auto scale = [this](uint16_t value) -> uint16_t {
        if (value == 0)
        {
            return 0;
        }
        const int32_t scaled = hopperScaledSteps((int32_t)value);
        return (scaled < 1) ? 1 : (uint16_t)scaled;
    };
    dispenseCfg.stepsPerChunk = scale(dispenseCfg.stepsPerChunk);
    dispenseCfg.rockForward = scale(dispenseCfg.rockForward);
    dispenseCfg.rockBack = scale(dispenseCfg.rockBack);
    dispenseCfg.stallSteps = scale(dispenseCfg.stallSteps);
    dispenseCfg.reverseSteps = scale(dispenseCfg.reverseSteps);
}

bool FED4::dispenseTestPellet(FedPelletResult &out)
{
    out = FedPelletResult();
    const uint32_t startCount = pelletIsrTotal();
    const uint32_t t0 = millis();
    uint32_t motorOnUs = 0;
    uint32_t steps = 0;
    uint32_t stepsSincePellet = 0;
    motorTurns = 0;
    s_pelletIgnoreButtons = dispenseCfg.ignoreButtons;

    int8_t moveSign = testTravelSign();
    bool delivered = false;
    bool aborted = false;

    while (!delivered && out.hardFails == 0 && !aborted)
    {
        esp_task_wdt_reset();
        if (pelletStopRequested() || fed4ButtonAbort())
        {
            aborted = true;
            break;
        }

        int32_t chunk = dispenseCfg.stepsPerChunk > 0 ? dispenseCfg.stepsPerChunk : 1;
        if (dispenseCfg.direction == FedDispenseDir::Rock)
        {
            const uint32_t fwd = dispenseCfg.rockForward == 0 ? 1 : dispenseCfg.rockForward;
            const uint32_t back = dispenseCfg.rockBack;
            const uint32_t cycle = fwd + back;
            const uint32_t phase = rockCursor % cycle;
            uint32_t remain;
            if (phase < fwd)
            {
                moveSign = 1;
                remain = fwd - phase;
            }
            else
            {
                moveSign = -1;
                remain = cycle - phase;
            }
            if (remain < (uint32_t)chunk)
            {
                chunk = (int32_t)remain;
            }
        }
        else
        {
            moveSign = testTravelSign();
        }
        if (chunk < 1)
        {
            chunk = 1;
        }

        const uint32_t moveStart = micros();
        const int32_t takenSigned = stepMotor(moveSign * chunk, true);
        motorOnUs += (uint32_t)(micros() - moveStart);
        const uint32_t taken = (takenSigned < 0) ? (uint32_t)(-takenSigned) : (uint32_t)takenSigned;
        steps += taken;
        stepsSincePellet += taken;
        if (dispenseCfg.direction == FedDispenseDir::Rock)
        {
            rockCursor += taken;
        }
        motorTurns++;

        if (pelletStopRequested())
        {
            aborted = true;
            break;
        }

        if (pelletIsrTotal() > startCount)
        {
            delivered = true;
            break;
        }

        if (dispenseCfg.chunkGapMs > 0)
        {
            if (fed4DelayOrAbort(dispenseCfg.chunkGapMs))
            {
                aborted = true;
                break;
            }
            if (pelletIsrTotal() > startCount)
            {
                delivered = true;
                break;
            }
        }

        if (dispenseCfg.pauseEveryTurns > 0 && dispenseCfg.pauseMs > 0 &&
            (motorTurns % dispenseCfg.pauseEveryTurns) == 0)
        {
            releaseMotor();
            const uint32_t pauseStart = millis();
            while ((uint32_t)(millis() - pauseStart) < dispenseCfg.pauseMs)
            {
                if (pelletStopRequested() || fed4ButtonAbort())
                {
                    aborted = true;
                    break;
                }
                esp_task_wdt_reset();
                delay(10);
            }
            if (aborted)
            {
                break;
            }
            if (pelletIsrTotal() > startCount)
            {
                delivered = true;
                break;
            }
        }

        if (dispenseCfg.reverseOnStall && dispenseCfg.stallSteps > 0 &&
            stepsSincePellet >= dispenseCfg.stallSteps)
        {
            const uint32_t revStart = micros();
            const int32_t revSigned = stepMotor(-moveSign * (int32_t)dispenseCfg.reverseSteps, true);
            motorOnUs += (uint32_t)(micros() - revStart);
            const uint32_t revTaken = (revSigned < 0) ? (uint32_t)(-revSigned) : (uint32_t)revSigned;
            steps += revTaken;
            out.reversals++;
            stepsSincePellet = 0;
            if (pelletIsrTotal() > startCount)
            {
                delivered = true;
                break;
            }
        }

        if (dispenseCfg.minorJam && (motorTurns % 100) == 0)
        {
            const uint32_t jamStart = micros();
            const int32_t jamSigned = stepMotor(moveSign * hopperScaledSteps(200), true);
            motorOnUs += (uint32_t)(micros() - jamStart);
            const uint32_t jamTaken = (jamSigned < 0) ? (uint32_t)(-jamSigned) : (uint32_t)jamSigned;
            steps += jamTaken;
            out.minorJams++;
            if (pelletIsrTotal() > startCount)
            {
                delivered = true;
                break;
            }
            if (fed4DelayOrAbort(1000)) // coils stay on, same as minorJamClear()
            {
                aborted = true;
                break;
            }
            if (pelletIsrTotal() > startCount)
            {
                delivered = true;
                break;
            }
        }

        if (dispenseCfg.vibrateJam && (motorTurns % 200) == 0)
        {
            out.vibrates++;
            for (int i = 0; i < 35 && !delivered; i++)
            {
                const uint32_t v0 = micros();
                const int32_t a = stepMotor(moveSign * hopperScaledSteps(10), true);
                motorOnUs += (uint32_t)(micros() - v0);
                steps += (a < 0) ? (uint32_t)(-a) : (uint32_t)a;
                if (pelletIsrTotal() > startCount)
                {
                    delivered = true;
                    break;
                }
                delay(10);
                const uint32_t v1 = micros();
                const int32_t b = stepMotor(-moveSign * hopperScaledSteps(20), true);
                motorOnUs += (uint32_t)(micros() - v1);
                steps += (b < 0) ? (uint32_t)(-b) : (uint32_t)b;
                if (pelletIsrTotal() > startCount)
                {
                    delivered = true;
                    break;
                }
                delay(10);
            }
            if (delivered)
            {
                break;
            }
        }

        if (motorTurns > dispenseCfg.hardFailTurns)
        {
            out.hardFails = 1;
        }
    }

    releaseMotor();

    const uint32_t drops = pelletIsrTotal() - startCount;
    out.pelletIdx = pelletTestIndex;
    out.isrTotal = pelletIsrTotal();
    out.dropsThisCycle = (drops > 65535UL) ? 65535 : (uint16_t)drops;
    out.stepsToPellet = steps;
    out.motorOnMs = motorOnUs / 1000UL;
    out.cycleMs = millis() - t0;
    out.aborted = aborted ? 1 : 0;
    if (drops > 0)
    {
        pelletCount += (int)drops;
    }
    pelletTestIndex++;

    Serial.printf("PelletTest #%u drops=%u steps=%lu motorMs=%lu cycleMs=%lu jam=%u vib=%u rev=%u %s\n",
                  (unsigned)out.pelletIdx,
                  (unsigned)out.dropsThisCycle,
                  (unsigned long)out.stepsToPellet,
                  (unsigned long)out.motorOnMs,
                  (unsigned long)out.cycleMs,
                  (unsigned)out.minorJams,
                  (unsigned)out.vibrates,
                  (unsigned)out.reversals,
                  aborted ? "ABORT" : (out.hardFails ? "FAIL" : "ok"));

    return drops > 0 && out.hardFails == 0 && !aborted;
}
#endif

#include "FED4.h"

#if FED4_PELLET_TEST

static const int32_t kFullStepsPerRev = 2048;
static const int32_t kStepLossRevs = 10;

static void fed4Paint(FED4 &fed, const char *l0, const char *l1 = nullptr, const char *l2 = nullptr,
                      const char *l3 = nullptr, const char *l4 = nullptr, const char *l5 = nullptr)
{
    const char *lines[] = {l0, l1, l2, l3, l4, l5};
    fed.fillRect(0, 0, fed.width(), fed.height(), DISPLAY_WHITE);
    fed.setFont(nullptr);
    fed.setTextSize(1);
    fed.setTextColor(DISPLAY_BLACK);
    for (int i = 0; i < 6; i++)
    {
        if (lines[i] == nullptr)
        {
            continue;
        }
        fed.setCursor(2, 16 + i * 16);
        fed.print(lines[i]);
    }
    fed.refresh();
}

static uint8_t s_stopIgnoreMask = 0;
static uint8_t s_stopCandidate = 0;
static uint32_t s_stopCandidateSince = 0;
static bool s_stopWatch = false;
static bool s_stopLatched = false;

static uint8_t fed4ButtonsDown()
{
    uint8_t down = 0;
    if (digitalRead(BUTTON_1) == HIGH)
    {
        down |= 1;
    }
    if (digitalRead(BUTTON_2) == HIGH)
    {
        down |= 2;
    }
    if (digitalRead(BUTTON_3) == HIGH)
    {
        down |= 4;
    }
    return down;
}

void FED4::armPelletStopWatch()
{
    s_stopWatch = true;
    s_stopLatched = false;
    s_stopCandidate = 0;
    s_stopCandidateSince = 0;
    // A pin that is already high (GPIO 39 can stick) must not cancel the run.
    s_stopIgnoreMask = fed4ButtonsDown();
    pelletRunStopped = false;
}

bool FED4::pelletStopRequested()
{
    if (!s_stopWatch)
    {
        return false;
    }
    if (s_stopLatched)
    {
        return true;
    }
    const uint8_t down = fed4ButtonsDown() & (uint8_t)~s_stopIgnoreMask;
    if (down == 0 || (down & (uint8_t)(down - 1)) != 0)
    {
        s_stopCandidate = 0;
        return false;
    }
    if (down != s_stopCandidate)
    {
        s_stopCandidate = down;
        s_stopCandidateSince = millis();
        return false;
    }
    if ((uint32_t)(millis() - s_stopCandidateSince) >= 40)
    {
        s_stopLatched = true;
        Serial.println("PELLET_STOP button");
        return true;
    }
    return false;
}

static bool fed4Wait(FED4 &fed, uint32_t ms)
{
    const uint32_t start = millis();
    while ((uint32_t)(millis() - start) < ms)
    {
        if (fed.pelletStopRequested())
        {
            return true;
        }
        delay(20);
    }
    return false;
}

static void fed4LogSummary(FED4 &fed, const char *preset, const FedPelletResult &sum);

static bool fed4Halt(FED4 &fed, const char *preset, FedPelletResult &sum)
{
    if (!fed.pelletStopRequested())
    {
        return false;
    }
    fed.releaseMotor();
    sum.aborted = 1;
    fed.pelletRunStopped = true;
    fed4LogSummary(fed, preset, sum);
    char title[28];
    snprintf(title, sizeof(title), "STOPPED %s", preset);
    fed4Paint(fed, title, "Back to menu", "Release the button", nullptr, nullptr, nullptr);
    Serial.printf("RUN_STOP %s\n", preset);
    return true;
}

static void fed4ShowCount(FED4 &fed, const char *preset, uint16_t index, uint16_t total, const char *note)
{
    char title[28];
    char count[28];
    snprintf(title, sizeof(title), "RUNNING %s", preset);
    snprintf(count, sizeof(count), "%u / %u", (unsigned)index, (unsigned)total);
    fed4Paint(fed, title, count, note, "Any button stops", nullptr, nullptr);
}

static bool fed4Countdown(FED4 &fed, const FedPelletRunRequest &request)
{
    char name[28];
    snprintf(name, sizeof(name), "Test %s", request.preset);
    const uint16_t seconds = request.countdownSec == 0 ? 1 : request.countdownSec;
    for (uint16_t left = seconds; left > 0; left--)
    {
        char line[28];
        snprintf(line, sizeof(line), "Starts in %u s", (unsigned)left);
        fed4Paint(fed, name, "Unplug USB", "Arm JouleScope", line, "Any button stops", nullptr);
        if (fed4Wait(fed, 1000))
        {
            return true;
        }
    }
    return false;
}

static void fed4LogSummary(FED4 &fed, const char *preset, const FedPelletResult &sum)
{
    fed.logPelletRow("RunSummary", preset, 1, sum);
    const float meanSteps = (sum.pelletIdx > 0) ? ((float)sum.stepsToPellet / (float)sum.pelletIdx) : 0.0f;
    Serial.printf("RUN_END %s cycles=%u isr=%lu drops=%u meanSteps=%.1f hard=%u\n",
                  preset, (unsigned)sum.pelletIdx, (unsigned long)sum.isrTotal,
                  (unsigned)sum.dropsThisCycle, meanSteps, (unsigned)sum.hardFails);
}

static void fed4Finish(FED4 &fed, const char *preset, const FedPelletResult &sum, const char *hint)
{
    fed4LogSummary(fed, preset, sum);
    char title[28];
    char detail[28];
    snprintf(title, sizeof(title), "DONE %s", preset);
    snprintf(detail, sizeof(detail), "ISR %lu  drops %u", (unsigned long)sum.isrTotal,
             (unsigned)sum.dropsThisCycle);
    fed4Paint(fed, title, detail, "Stop JouleScope", hint, nullptr, nullptr);
}

static void fed4RunDispense(FED4 &fed, const FedPelletRunRequest &request)
{
    fed.dispenseCfg = request.config;
    fed.dispenseCfg.ignoreButtons = true;
    // 16-hole uses half the 8-hole step distances (one pocket, one pellet).
    fed.scaleHopperMotion();
    fed.prepareDispenseTest();
    fed.resetPelletIsr();
    fed.lightsOff();
    fed.noPix();

    while (fed.checkForPellet())
    {
        fed4Paint(fed, request.preset, "Beam is blocked", "Clear the well gate", "then this continues", "Any button stops", nullptr);
        if (fed4Wait(fed, 200))
        {
            FedPelletResult empty;
            fed4Halt(fed, request.preset, empty);
            return;
        }
    }

    fed4Paint(fed, request.preset, "Sensor refresh", "Heater is on", "not in the marker", nullptr, nullptr);
    fed.refreshSensors();
    fed.logPelletRow("RunStart", request.preset, 1, FedPelletResult());
    Serial.printf("RUN_START %s holes=%u\n", request.preset, (unsigned)request.config.hopperHoles);
    if (fed4Countdown(fed, request))
    {
        FedPelletResult empty;
        fed4Halt(fed, request.preset, empty);
        return;
    }
    fed4ShowCount(fed, request.preset, 0, request.count, "Capture now");

    FedPelletResult sum;
    uint16_t multi = 0;
    for (uint16_t i = 0; i < request.count; i++)
    {
        if (i > 0 && (i % 10) == 0)
        {
            Serial.println("SENSOR_REFRESH");
            fed4ShowCount(fed, request.preset, i, request.count, "Sensor refresh");
            fed.refreshSensors();
        }

        if (fed4Halt(fed, request.preset, sum))
        {
            return;
        }

        FedPelletResult row;
        fed.dispenseTestPellet(row);
        row.pelletIdx = i + 1;
        fed.logPelletRow("Pellet", request.preset, 1, row);
        if (row.aborted)
        {
            sum.aborted = 1;
        }

        sum.pelletIdx++;
        sum.isrTotal = row.isrTotal;
        sum.dropsThisCycle += row.dropsThisCycle;
        sum.stepsToPellet += row.stepsToPellet;
        sum.motorOnMs += row.motorOnMs;
        sum.cycleMs += row.cycleMs;
        sum.reversals += row.reversals;
        sum.minorJams += row.minorJams;
        sum.vibrates += row.vibrates;
        sum.hardFails += row.hardFails;
        if (row.dropsThisCycle > 1)
        {
            multi++;
        }

        const uint32_t gapStart = millis();
        fed4ShowCount(fed, request.preset, i + 1, request.count, "Gap, coils off");
        const uint32_t used = millis() - gapStart;
        if (used < request.gapMs && fed4Wait(fed, request.gapMs - used))
        {
            fed4Halt(fed, request.preset, sum);
            return;
        }
        if (row.aborted || fed.pelletStopRequested())
        {
            fed4Halt(fed, request.preset, sum);
            return;
        }
        if (row.hardFails)
        {
            break;
        }
    }
    Serial.printf("RUN_MULTI %s cycles_with_extra_drops=%u\n", request.preset, (unsigned)multi);
    fed4Finish(fed, request.preset, sum, "Count the bucket");
}

static void fed4LogMove(FED4 &fed, const char *preset, int32_t steps, uint32_t ms)
{
    FedPelletResult row;
    row.stepsToPellet = (steps < 0) ? (uint32_t)(-steps) : (uint32_t)steps;
    row.motorOnMs = ms;
    row.cycleMs = ms;
    row.pelletIdx = (steps < 0) ? 2 : 1;
    fed.logPelletRow("StepCheck", preset, 1, row);
}

static void fed4RunStepLoss(FED4 &fed, const FedPelletRunRequest &request)
{
    const FedDriveMode modes[] = {FedDriveMode::Full2Coil, FedDriveMode::Wave1Coil};
    const char *names[] = {"Full 2 coil", "Wave 1 coil"};
    const uint32_t dwells[] = {4900, 3000, 2000};

    fed.dispenseCfg = request.config;
    fed.dispenseCfg.ignoreButtons = true;
    fed.prepareDispenseTest();
    fed.lightsOff();
    fed.noPix();
    fed.logPelletRow("RunStart", request.preset, 1, FedPelletResult());
    Serial.printf("RUN_START %s\n", request.preset);
    if (fed4Countdown(fed, request))
    {
        FedPelletResult empty;
        fed4Halt(fed, request.preset, empty);
        return;
    }

    for (int mode = 0; mode < 2; mode++)
    {
        for (int speed = 0; speed < 3; speed++)
        {
            char dwell[28];
            snprintf(dwell, sizeof(dwell), "%lu us/step", (unsigned long)dwells[speed]);
            fed.dispenseCfg.driveMode = modes[mode];
            fed.dispenseCfg.stepUs = dwells[speed];
            fed.dispenseCfg.direction = FedDispenseDir::CW;
            fed.prepareDispenseTest();

            fed4Paint(fed, "T2a forward", names[mode], dwell, "10 revolutions", "Any button stops", nullptr);
            const uint32_t forwardStart = millis();
            fed.stepMotor(kStepLossRevs * kFullStepsPerRev, false);
            fed.releaseMotor();
            fed4LogMove(fed, request.preset, kStepLossRevs * kFullStepsPerRev, millis() - forwardStart);
            FedPelletResult stepSum;
            if (fed4Halt(fed, request.preset, stepSum))
            {
                return;
            }

            char pause[28];
            snprintf(pause, sizeof(pause), "Look %u s", (unsigned)request.stepLossPauseSec);
            fed4Paint(fed, "T2a check mark", names[mode], dwell, pause, "Any button stops", nullptr);
            if (fed4Wait(fed, (uint32_t)request.stepLossPauseSec * 1000UL))
            {
                fed4Halt(fed, request.preset, stepSum);
                return;
            }

            fed.dispenseCfg.direction = FedDispenseDir::CCW;
            fed4Paint(fed, "T2a reverse", names[mode], dwell, "10 revolutions", "Any button stops", nullptr);
            const uint32_t backStart = millis();
            fed.stepMotor(-(kStepLossRevs * kFullStepsPerRev), false);
            fed.releaseMotor();
            fed4LogMove(fed, request.preset, -(kStepLossRevs * kFullStepsPerRev), millis() - backStart);
            if (fed4Halt(fed, request.preset, stepSum))
            {
                return;
            }

            fed4Paint(fed, "T2a mark back?", names[mode], dwell, pause, "Any button stops", nullptr);
            if (fed4Wait(fed, (uint32_t)request.stepLossPauseSec * 1000UL))
            {
                fed4Halt(fed, request.preset, stepSum);
                return;
            }
        }
    }

    FedPelletResult sum;
    sum.pelletIdx = 12;
    fed4Finish(fed, request.preset, sum, "Did the mark return?");
}

static void fed4RunRealism(FED4 &fed, const FedPelletRunRequest &request)
{
    fed.dispenseCfg = request.config;
    fed.dispenseCfg.ignoreButtons = true;
    fed.prepareDispenseTest();
    fed.resetPelletIsr();
    fed.lightsOff();
    fed.noPix();
    fed.releaseMotor();

    while (fed.checkForPellet())
    {
        fed4Paint(fed, "T7 stopper in", "Well is full", "Remove the pellet", "Any button stops", nullptr, nullptr);
        if (fed4Wait(fed, 200))
        {
            FedPelletResult empty;
            fed4Halt(fed, request.preset, empty);
            return;
        }
    }
    fed.refreshSensors();
    fed.logPelletRow("RunStart", request.preset, 1, FedPelletResult());
    Serial.printf("RUN_START %s\n", request.preset);
    if (fed4Countdown(fed, request))
    {
        FedPelletResult empty;
        fed4Halt(fed, request.preset, empty);
        return;
    }

    FedPelletResult sum;
    for (uint16_t i = 0; i < request.count; i++)
    {
        if (i > 0 && (i % 10) == 0)
        {
            Serial.println("SENSOR_REFRESH");
            fed.refreshSensors();
        }
        while (fed.checkForPellet())
        {
            fed4ShowCount(fed, request.preset, i, request.count, "Remove pellet");
            if (fed4Wait(fed, 50))
            {
                fed4Halt(fed, request.preset, sum);
                return;
            }
        }
        if (fed4Halt(fed, request.preset, sum))
        {
            return;
        }

        const uint32_t before = fed.pelletIsrTotal();
        const uint32_t t0 = millis();
        fed.feed();
        FedPelletResult row;
        row.pelletIdx = i + 1;
        row.cycleMs = millis() - t0;
        row.motorOnMs = row.cycleMs;
        row.stepsToPellet = (uint32_t)fed.motorTurns * 10UL;
        row.isrTotal = fed.pelletIsrTotal();
        row.dropsThisCycle = (uint16_t)(fed.pelletIsrTotal() - before);
        fed.logPelletRow("Pellet", request.preset, 1, row);
        if (fed.pelletStopRequested())
        {
            fed4Halt(fed, request.preset, sum);
            return;
        }

        sum.pelletIdx++;
        sum.isrTotal = row.isrTotal;
        sum.dropsThisCycle += row.dropsThisCycle;
        sum.stepsToPellet += row.stepsToPellet;
        sum.cycleMs += row.cycleMs;
        fed4ShowCount(fed, request.preset, i + 1, request.count, "Pellet logged");
    }
    fed4Finish(fed, request.preset, sum, "Count vs ISR");
}

static void fed4RunIdle(FED4 &fed, const FedPelletRunRequest &request)
{
    fed.dispenseCfg = request.config;
    fed.dispenseCfg.ignoreButtons = true;
    fed.prepareDispenseTest();
    fed.releaseMotor();
    fed.lightsOff();
    fed.noPix();
    fed.refreshSensors();
    fed.logPelletRow("RunStart", request.preset, 1, FedPelletResult());
    Serial.printf("RUN_START %s seconds=%u\n", request.preset, (unsigned)request.count);
    if (fed4Countdown(fed, request))
    {
        FedPelletResult empty;
        fed4Halt(fed, request.preset, empty);
        return;
    }
    fed4ShowCount(fed, request.preset, 0, request.count, "Motor off");

    const uint32_t t0 = millis();
    const uint32_t limit = (uint32_t)request.count * 1000UL;
    uint32_t nextSensor = 10000;
    while ((millis() - t0) < limit)
    {
        if ((millis() - t0) >= nextSensor)
        {
            Serial.println("SENSOR_REFRESH");
            fed.refreshSensors();
            nextSensor += 10000;
        }
        if (fed4Wait(fed, 100))
        {
            FedPelletResult stopped;
            stopped.cycleMs = millis() - t0;
            stopped.pelletIdx = 1;
            fed4Halt(fed, request.preset, stopped);
            return;
        }
    }

    FedPelletResult row;
    row.cycleMs = millis() - t0;
    row.motorOnMs = 0;
    row.pelletIdx = 1;
    fed.logPelletRow("Idle", request.preset, 1, row);
    fed4Finish(fed, request.preset, row, "Note idle current");
}

void FED4::runPelletTest(const FedPelletRunRequest &request)
{
    dispenseCfg = request.config;
    dispenseCfg.ignoreButtons = true;
    armPelletStopWatch();
    switch (request.kind)
    {
    case FedPelletRunKind::StepLoss:
        fed4RunStepLoss(*this, request);
        break;
    case FedPelletRunKind::Realism:
        fed4RunRealism(*this, request);
        break;
    case FedPelletRunKind::Idle:
        fed4RunIdle(*this, request);
        break;
    default:
        fed4RunDispense(*this, request);
        break;
    }
    s_stopWatch = false;
}

#endif

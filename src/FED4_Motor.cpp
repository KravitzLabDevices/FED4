#include "FED4.h"
#if FED4_PELLET_TEST
#include "esp_task_wdt.h"
#endif
// NOTE: YOU NEED A BATTERY PLUGGED IN FOR THE MOTOR TO RUN.

bool FED4::initializeMotor()
{
    pinMode(MOTOR_PIN_1, OUTPUT);
    pinMode(MOTOR_PIN_2, OUTPUT);
    pinMode(MOTOR_PIN_3, OUTPUT);
    pinMode(MOTOR_PIN_4, OUTPUT);
    stepper.setSpeed(MOTOR_SPEED);
    return true;
}

void FED4::releaseMotor()
{
    digitalWrite(MOTOR_PIN_1, LOW);
    digitalWrite(MOTOR_PIN_2, LOW);
    digitalWrite(MOTOR_PIN_3, LOW);
    digitalWrite(MOTOR_PIN_4, LOW);
#if FED4_PELLET_TEST
    if (markerArmed && dispenseCfg.markerPin >= 0)
    {
        digitalWrite(dispenseCfg.markerPin, LOW);
    }
#endif
}

#if FED4_PELLET_TEST
// Physical coil order IN1..IN4 = MOTOR_PIN_1..4.
// Full-step rows match Arduino Stepper given the library's pin remap
// (Stepper pin1, pin2, pin3, pin4) = (MOTOR_PIN_1, MOTOR_PIN_3, MOTOR_PIN_2, MOTOR_PIN_4):
//   step 0: IN1+IN2, step 1: IN2+IN3, step 2: IN3+IN4, step 3: IN4+IN1.
// First positive step writes index 1, same as Stepper::step(+).
static const uint8_t kFullSeq[4][4] = {
    {1, 1, 0, 0},
    {0, 1, 1, 0},
    {0, 0, 1, 1},
    {1, 0, 0, 1},
};
static const uint8_t kWaveSeq[4][4] = {
    {1, 0, 0, 0},
    {0, 1, 0, 0},
    {0, 0, 1, 0},
    {0, 0, 0, 1},
};
static const uint8_t kHalfSeq[8][4] = {
    {1, 0, 0, 0},
    {1, 1, 0, 0},
    {0, 1, 0, 0},
    {0, 1, 1, 0},
    {0, 0, 1, 0},
    {0, 0, 1, 1},
    {0, 0, 0, 1},
    {1, 0, 0, 1},
};

void FED4::applyMotorCoils()
{
    const uint8_t *row = kFullSeq[motorPhase & 3];
    if (dispenseCfg.driveMode == FedDriveMode::Wave1Coil)
    {
        row = kWaveSeq[motorPhase & 3];
    }
    else if (dispenseCfg.driveMode == FedDriveMode::Half)
    {
        row = kHalfSeq[motorPhase & 7];
    }
    digitalWrite(MOTOR_PIN_1, row[0] ? HIGH : LOW);
    digitalWrite(MOTOR_PIN_2, row[1] ? HIGH : LOW);
    digitalWrite(MOTOR_PIN_3, row[2] ? HIGH : LOW);
    digitalWrite(MOTOR_PIN_4, row[3] ? HIGH : LOW);
}

static void fed4DwellStepUs(uint32_t us)
{
    if (us < 200)
    {
        us = 200;
    }
    const uint32_t start = micros();
    while ((uint32_t)(micros() - start) < us)
    {
    }
}

void FED4::prepareDispenseTest()
{
    motorPhase = 0;
    pelletTestIndex = 0;
    rockCursor = 0;
    markerArmed = false;
    if (dispenseCfg.markerPin >= 0)
    {
        pinMode(dispenseCfg.markerPin, OUTPUT);
        digitalWrite(dispenseCfg.markerPin, LOW);
        markerArmed = true;
    }
    attachPelletTestIsr();
}

int32_t FED4::stepMotor(int32_t steps, bool stopOnPellet)
{
    if (steps == 0)
    {
        return 0;
    }

    const int8_t sign = (steps > 0) ? 1 : -1;
    int32_t remaining = (steps > 0) ? steps : -steps;
    const int mod = (dispenseCfg.driveMode == FedDriveMode::Half) ? 8 : 4;
    const uint32_t startCount = stopOnPellet ? pelletIsrTotal() : 0;
    int32_t taken = 0;

    if (markerArmed && dispenseCfg.markerPin >= 0)
    {
        digitalWrite(dispenseCfg.markerPin, HIGH);
    }

    while (remaining > 0)
    {
        if (stopOnPellet && pelletIsrTotal() != startCount)
        {
            break;
        }
        if (pelletStopRequested())
        {
            break;
        }
        if (sign > 0)
        {
            motorPhase = (int16_t)((motorPhase + 1) % mod);
        }
        else
        {
            motorPhase = (int16_t)((motorPhase - 1 + mod) % mod);
        }
        applyMotorCoils();
        fed4DwellStepUs(dispenseCfg.stepUs);
        taken++;
        remaining--;
        if ((taken & 15) == 0)
        {
            esp_task_wdt_reset();
            delay(0);
        }
    }

    return (int32_t)sign * taken;
}
#endif

void FED4::minorJamClear()
{
    Serial.println("MinorJam");
#if FED4_PELLET_TEST
    const int steps = hopperScaledSteps(200);
    for (int taken = 0; taken < steps; taken += 10)
    {
        if (pelletStopRequested())
        {
            releaseMotor();
            return;
        }
        int chunk = steps - taken;
        if (chunk > 10)
        {
            chunk = 10;
        }
        stepper.step(chunk);
    }
    for (int waitSlice = 0; waitSlice < 10; waitSlice++)
    {
        if (pelletStopRequested())
        {
            releaseMotor();
            return;
        }
        delay(100);
    }
#else
    stepper.step(200);
    delay(1000);
#endif
}

void FED4::vibrateJamClear()
{ // make this function also monitor the pellet well
    Serial.println("VibrateJam");
    for (int i = 0; i < 35; i++)
    {
#if FED4_PELLET_TEST
        if (pelletStopRequested())
        {
            releaseMotor();
            return;
        }
        stepper.step(hopperScaledSteps(10));
        delay(10);
        if (pelletStopRequested())
        {
            releaseMotor();
            return;
        }
        stepper.step(-hopperScaledSteps(20));
#else
        stepper.step(10);
        delay(10);
        stepper.step(-20);
#endif
        delay(10);
    }
}

void FED4::jammed()
{
  fillRect(0, 0, 176, 17, DISPLAY_BLACK);

  setFont(&Org_01);
  setTextSize(2);
  setTextColor(DISPLAY_WHITE);

  setCursor(0, 9);
  print("DISPENSE ERR");
  refresh();
  releaseMotor();
  logData("DispenseError"); // reclaimSpiForDisplay inside; UI already refreshed above
  lightsOff();
  noPix();

  // Soft-fail: let feed() finish and the program loop continue
  dispenseError = true;
  pelletReady = false;
  motorTurns = 0;
  Serial.println("Jam: soft-fail — returning to program loop");
}
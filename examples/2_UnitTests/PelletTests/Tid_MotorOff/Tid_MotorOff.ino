/*
  Tid MotorOff
  Motor off, awake 60 s. Type this current as the Tid row in charges.csv.
  Flash this sketch. It starts itself after 8 seconds. No buttons.
  Unplug USB and start the JouleScope while the screen is counting down.
  Stop the capture when the screen says DONE.
  Branch test/pellet-dispense-efficiency (FED4_PELLET_TEST 1).
*/
#include <FED4.h>
#ifndef FED4_PELLET_TEST
#error FED4_PELLET_TEST must be 1. Use branch test/pellet-dispense-efficiency.
#endif

FED4 fed4;

void setup()
{
  fed4.vitalIntervalSeconds = 300;
  fed4.logGasPressure = true;
  fed4.begin("Tid");
  FedPelletRunRequest run;
  run.preset = "Tid";
  run.kind = FedPelletRunKind::Idle;
  run.count = 60;
  fed4.runPelletTest(run);
}

void loop() {}

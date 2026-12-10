/*
  T2a NoLoadStepLoss
  No pellets. 10 rev forward and back at 4900, 3000, and 2000 us, full-step then one coil. Mark the hopper. Pauses 5 s so you can look.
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
  fed4.begin("T2a");
  FedPelletRunRequest run;
  run.preset = "T2a";
  run.kind = FedPelletRunKind::StepLoss;
  run.count = 0;
  fed4.runPelletTest(run);
}

void loop() {}

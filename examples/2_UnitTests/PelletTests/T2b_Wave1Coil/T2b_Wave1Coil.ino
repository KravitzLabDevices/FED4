/*
  T2b Wave1Coil
  One coil, otherwise the current algorithm. 100 pellets.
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
  fed4.begin("T2b");
  FedPelletRunRequest run;
  run.preset = "T2b";
  run.kind = FedPelletRunKind::Dispense;
  run.count = 100;
  run.config.driveMode = FedDriveMode::Wave1Coil;  
  run.config.hopperHoles = 16;
  fed4.runPelletTest(run);
}

void loop() {}

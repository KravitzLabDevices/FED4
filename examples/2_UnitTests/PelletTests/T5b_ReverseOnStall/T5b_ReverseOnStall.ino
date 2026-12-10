/*
  T5b ReverseOnStall
  After 400 steps with no pellet, reverse 80 steps. 100 pellets.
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
  fed4.begin("T5b");
  FedPelletRunRequest run;
  run.preset = "T5b";
  run.kind = FedPelletRunKind::Dispense;
  run.count = 100;
  run.config.minorJam = false;
  run.config.vibrateJam = false;
  run.config.reverseOnStall = true;
  run.config.stallSteps = 400;
  run.config.reverseSteps = 80;
  fed4.runPelletTest(run);
}

void loop() {}

/*
  T7 RetrievalWindow
  Stopper installed. Library feed(), 20 pellets. Leave each pellet for the 20 s window, then remove it when the screen says so.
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
  fed4.begin("T7");
  FedPelletRunRequest run;
  run.preset = "T7";
  run.kind = FedPelletRunKind::Realism;
  run.count = 20;
  fed4.runPelletTest(run);
}

void loop() {}

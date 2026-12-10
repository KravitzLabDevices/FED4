# Pellet dispense efficiency and current per pellet

Proposal and bench record for the FED4 hopper tests. Charge numbers are filled in from the JouleScope after each run. Firmware that produces the per-pellet log lives only on branch `test/pellet-dispense-efficiency`.

## Objective

Measure charge per delivered pellet and keep only the changes that reduce it. The comparison is **millicoulombs per pellet that lands in the bucket**, not motor speed by itself.

Two quantities:

- `Q_pellet_total = Q_run / N` — what the pack sees, including the awake processor, the photogate, and the pauses.
- `Q_pellet_motor = (Q_run - Q_idle_scaled) / N` — coil energy above the same firmware sitting awake with the motor off.

`N` is the bucket count when it disagrees with the interrupt count. Battery life uses `Q_pellet_total`.

## Setup

| Item | Setting |
| --- | --- |
| Sketch | `examples/2_UnitTests/FED4-PelletDispenseTest/FED4-PelletDispenseTest.ino`. One flash, then pick the test on the device. |
| Supply | Fixed **3.8 V** through the JouleScope for every comparison. One confirmation run later on a real LiPo. |
| USB | Unplugged. USB back-powers VBATT and corrupts the current. |
| Marker | `AUDIO_TRRS_1` (GPIO 4) is HIGH while a test-path coil is energized. Optional wire to a JouleScope input. |
| Gate | Stopper removed. Pellets fall through **PHOTOGATE_1** (GPIO 14, the well gate) into a bucket. |
| Counter | Falling-edge interrupt, default debounce 4 ms. One edge per pellet. |
| Log | `<behavioral>_P.CSV` on the SD card. Vitals (temperature, humidity, pressure, gas resistance, lux, white, battery) are the cached `refreshSensors()` values. |
| Fill | Same pellet lot and same fill mass every run. Level the hopper. Photo the top at 0, 50, and 100 pellets. |
| Buttons | Bottom starts the test on screen. Middle goes to the previous test. Top goes to the next test. Each matrix test sets its own hopper, so the four pellet runs do not depend on a hopper toggle. During a run, any button that was not already held stops the test and returns to the menu. A press does not reset the device. |

`refreshSensors()` runs before the capture and then every 10 pellets, with the coils off. The BME680 gas heater is on during that call. The screen says `Sensor refresh` and the serial line is `SENSOR_REFRESH`. Those windows are a few hundred milliseconds of heater current inside `Q_run`. They are the same in every dispense preset, so they cancel in a comparison. Do not start the capture during the boot sound.

The screen counts down, then says `RUNNING` when the capture should start, and `DONE` when it should stop.

Flash `FED4-PelletDispenseTest` once. The screen shows one test at a time. Bottom starts it, middle selects the previous test, top selects the next. After `DONE`, press any button to come back and pick another. The same conditions also live under `PelletTests/` if you want to flash a single one.

A press does not reset the device. On a normal wake the library holds the middle button for 1 s and calls `esp_restart()`, and a long hold of the top button opens a menu that restarts on the way out. This sketch sets `wakeButtonActions` false before `begin()`, so those handlers never run. It also moves GPIO 39 off the JTAG `MTCK` function before `begin()`, and it accepts a button only after all three have been released and then one is held while the other two stay up. A pin that is already high does not change the test and does not start a run. During the run itself the dispense path ignores the buttons, so a high pin cannot abort the trial or fake a pellet.

`T0` through `T7` and `Tid` are still on the menu. Hold the top button to switch the hopper for those. The four matrix runs are added after `Tid`. Each of those locks its own hopper and coil count. A 16-hole test uses half the step distance of the matching 8-hole test. Direction, pause, and jam settings stay at today's algorithm so the only changes in the matrix are holes and coils.

| On screen | What it runs |
| --- | --- |
| `Tid` | Motor off, 60 s. This is the awake overhead for the pie. |
| `M8C2` | 8 holes, 2 coils, 20 pellets. Baseline for the improvement percentages. |
| `M8C1` | 8 holes, 1 coil, 20 pellets. |
| `M16C2` | 16 holes, 2 coils, 20 pellets. |
| `M16C1` | 16 holes, 1 coil, 20 pellets. |

For the matrix, run `Tid` once, then `M8C2`, `M8C1`, `M16C2`, and `M16C1`. Same pellet lot, same fill mass, 3.8 V, USB unplugged. Start the JouleScope when the screen says `RUNNING` and stop it at `DONE`. Count the bucket. `T0` through `T7` remain available on the same menu.

`Tid` is the motor-off awake run (60 s, same rails, sensors refreshed every 10 s). Type its mean current in the same charge file as `Preset` `Tid`. The summary script subtracts that current for the length of each pellet run.

### What to write down for every run

Type the meter readings only. Do not convert mA to charge, and do not divide by pellet count. One row per reading. A second row with the same `Preset` and `RunId` is another slice of the same run. `Bucket` only needs to be filled on one of those rows. `Duration_s` is seconds. `Time_min` is accepted instead when the header says so.

```text
Preset,RunId,Current_mA,Duration_s,Bucket
Tid,1,51.2,60,
M8C2,1,80.4,40.0,20
M8C1,1,62.0,42.0,20
M16C2,1,70.1,28.0,20
M16C1,1,55.4,30.0,20
```

| Field | Where it goes |
| --- | --- |
| Preset, run id | `Preset`, `RunId` in `charges.csv` (same names as on the screen and in `_P.CSV`) |
| Mean current for that slice | `Current_mA` |
| How long that reading lasted | `Duration_s` |
| Bucket count | `Bucket` |
| Hopper, steps, jams, gas, lux, temperature | Left in `_P.CSV`. The script joins them. |

```text
python tools/pellet_test_summary.py path/to/*_P.CSV --charge charges.csv
```

The script writes charge (mC = mA × seconds), mC and mAh per pellet, motor-only mC using the Tid current, pellets per minute, and battery life in days. Life columns are `Life100_3300` through `Life600_10050` (pellets per day, then pack mAh). Light-sleep current in that estimate is 4.9 mA. Pass `--sleep-ma` to use a different number. Copy those columns into the tables below.

### Counter rule

T0 passes if `|bucket - ISR| / bucket <= 1%`. If it fails, change `isrDebounceMs` in `FedDispenseConfig` and repeat T0 before any other preset. A stuck beam at the start is ignored until the next falling edge; the sketch warns if the gate is already blocked.

## What the current algorithm costs

`dispense()` in `src/FED4_Feed.cpp`, before this test:

- Each turn is 10 steps, then 2 ms, still holding the coils.
- Every 25 turns the coils are released for **1 s**. The processor stays awake (~50 mA on the existing active-mode measurement) and no pellet is delivered.
- Every 100 turns, `minorJamClear()` adds 200 steps and another 1 s with the coils held.
- Every 200 turns, `vibrateJamClear()` wobbles (35 cycles of +10 / −20 steps).
- After 2000 turns, `jammed()` gives up.

The Arduino `Stepper` library always energizes **two coils**. It cannot run one coil. `MOTOR_STEPS` 512 and `MOTOR_SPEED` 24 are about **4.9 ms per step** (~6 shaft rpm on a 2048-step 28BYJ-48). Logs store step time in microseconds so that rpm figure is not reused.

After a real `feed()`, the library also waits up to 500 ms for the pellet to settle and then stays awake for up to **20 s** watching the well. At ~50 mA that window is up to about 1 C, which can be larger than the motor. T7 measures it. T0–T6 do not include it: the stopper is out, and the test path returns as soon as the gate counts a pellet.

## Library changes on this branch only

`FED4_PELLET_TEST` is `1` in `src/FED4.h` on `test/pellet-dispense-efficiency`. Production default is `0`. **Do not merge this branch** while that default is `1`.

While the flag is on, `begin()` arms the photogate interrupt and creates `_P.CSV`. `feed()` itself is unchanged. Each test sketch calls `runPelletTest()`, which calls `dispenseTestPellet()` / `stepMotor()`.

| File | What changed |
| --- | --- |
| `src/FED4.h` | Flag, `FedDispenseConfig`, `runPelletTest()`. |
| `src/FED4_Motor.cpp` | `stepMotor()` full / wave / half-step sequencer and the GPIO 4 marker. `releaseMotor()` drops the marker. |
| `src/FED4_Feed.cpp` | Photogate interrupt and `dispenseTestPellet()`. Buttons are ignored during a pellet run. |
| `src/FED4_PelletTest.cpp` | Auto-start runner: countdown, dispense, step-loss, retrieval window, idle. |
| `src/FED4_Buttons.cpp` | Release GPIO 39 from JTAG. Do not arm a level interrupt with no handler. |
| `src/FED4_SD.cpp` | `_P.CSV` writer. The main behavioral CSV is unchanged. |
| `src/FED4_Begin.cpp` | Attach the interrupt and create the pellet log. |
| `examples/2_UnitTests/PelletTests/` | One sketch per test. |
| `examples/2_UnitTests/FED4-PelletDispenseTest/` | All tests, selected with the three buttons. Wake-button reset is off. |
| `tools/pellet_test_summary.py` | New summary script. |

Revert is: leave the branch unmerged. There is nothing to put back in the library after the measurements.

Coil order matches today's `stepper.step(+)` direction (the clockwise change in commit `8b3d8b6`). Wave drive uses one coil in that same phase order. Half-step has twice as many states per revolution, so the sketch halves `stepUs` when it wants the same shaft speed. `stepUs` is the dwell after each sequencer state, not an rpm setting.

Jam clears in the test path step in the current travel direction. On a CW baseline that is the same as `minorJamClear()` / `vibrateJamClear()`. On a CCW run they are not forced back to CW.

## How the presets are chosen

Each sketch is one condition on top of today's dispense (two coils, 4900 µs/step, 1 s pause, clockwise, jam routines on), plus the one change named in the file. To stack a winner from an earlier test, edit the `run.config` lines in that sketch and flash it again.

Spend about an hour turning the hopper by hand, with video, before T0. Use that to drop a bad rock pattern or a bad reverse distance instead of adding presets.

## Test cases

Pass / fail and the charge columns stay blank until the bench run. Do not copy another device's current into this table.

### T0 — Counter validation

| | |
| --- | --- |
| Purpose | Trust the interrupt before any current number depends on it. |
| Settings | Current algorithm, 50 pellets, jam routines on, stopper removed. |
| Procedure | Run `T0`. Count the bucket. Compare with `IsrLast` from the summary. Watch for counts during a vibrate or a rock even when no pellet fell (T4d / T5a will show this again). |
| Pass | Within 1% of the bucket count. |
| Result | Bucket: ______. ISR: ______. Debounce used: ______. Pass: ______. |

Conclusion: ______.

### Tid — Awake baseline, motor off

| | |
| --- | --- |
| Purpose | Subtract the processor and rails from `Q_run`. |
| Settings | 60 s, coils released, sensor refresh every 10 s. |
| Procedure | Run `Tid` once at 3.8 V. Reuse `Q_idle` for every later run on that supply. Repeat on the LiPo confirmation day. |
| Pass | Marker stays low. `MotorOnMs` is 0. |
| Result | `Q_Tid`: ______ mC. Mean current: ______ mA. |

Conclusion: ______.

### T1 — Current algorithm, drop-through

| | |
| --- | --- |
| Purpose | Reference charge per pellet, and what the jam routines cost when they rarely fire. |
| Settings | `T1a` jam on. `T1b` jam off. Both are two-coil, 4900 µs/step, 1 s pause every 25 turns, CW, 100 pellets. |
| Procedure | Same fill both times. Record charge and the step distribution. |
| Pass | Both finish 100 pellets or the hard-fail count is written down. Bucket and ISR agree. |

| Preset | Bucket | ISR | Mean steps | P95 steps | Hard fails | Q_run mC | Q_pellet mC | Q_motor mC | Pellets/min |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| T1a | | | | | | | | | |
| T1b | | | | | | | | | |

Conclusion: ______. Jam routines kept for later tests: yes / no.

### T2 — One coil vs two coils

| | |
| --- | --- |
| Purpose | See whether one coil cuts charge without losing steps under the hopper. |
| Settings | `T2a` is unloaded: 10 rev forward and 10 rev back, full-step and wave, at 4900, 3000, and 2000 µs/step. Mark the hopper. `T2b` wave, `T2c` full, `T2d` half-step (2450 µs so shaft speed matches 4900 µs full-step). Loaded runs are 100 pellets with the T1 pause and jam settings. |
| Procedure | `T2a` first. If the mark does not return, do not use that speed loaded. Then `T2b` and `T2c`. `T2d` only if both of those look worth a third point. Touch the motor case after each loaded run. |
| Pass | Unloaded mark returns to the start. Loaded runs record steps per pellet, hard fails, pellets per minute, and case temperature. |

| Move | Mark returned |
| --- | --- |
| Full 4900 µs | |
| Full 3000 µs | |
| Full 2000 µs | |
| Wave 4900 µs | |
| Wave 3000 µs | |
| Wave 2000 µs | |

| Preset | Bucket | ISR | Mean steps | P95 steps | Hard fails | Q_pellet mC | Pellets/min | Case temp |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| T2b wave | | | | | | | | |
| T2c full | | | | | | | | |
| T2d half | | | | | | | | |

One coil is about half the coil current and about 30% less torque. The failure mode is missed steps, which show up as the mark walking away in `T2a` or as a jump in steps per pellet when loaded.

Conclusion: ______. Carry drive mode: ______.

### T3 — Pauses and step time

| | |
| --- | --- |
| Purpose | Remove the 1 s awake pause, then shorten the step only until steps are missed. |
| Settings | Carry drive mode from T2. `T3a` no pause, carry step time (4900 µs unless carry says otherwise). `T3b` no pause, 3000 µs (1500 µs if carry is half-step). `T3c` no pause, 2000 µs (1000 µs if half-step). Stop the sweep at the first missed-step setting. |
| Procedure | Same fill. 100 pellets each. |
| Pass | Mean steps per pellet stays near the T1 / T2 winner. Hard fails stay at zero. |

| Preset | Bucket | ISR | Mean steps | P95 steps | Hard fails | Q_pellet mC | Pellets/min |
| --- | --- | --- | --- | --- | --- | --- | --- |
| T3a | | | | | | | |
| T3b | | | | | | | |
| T3c | | | | | | | |

Less time awake should cut `Q_pellet_total` even when coil charge stays similar, because the pause is processor current with the coils off.

Conclusion: ______. Carry step time: ______ µs. Carry pause: ______.

### T4 — Direction

Question this test answers: rotating one way piles pellets against one wall. Is that cheaper than disturbing the pile?

| | |
| --- | --- |
| Purpose | Compare CW, CCW, alternate-each-pellet, and a short rock (40 steps forward, 10 back). |
| Settings | Carry drive, step time, and pause from T3. Jam flags stay on the carry value. `T4a` CW, `T4b` CCW, `T4c` alternate, `T4d` rock. |
| Procedure | Photo the pile at 0 / 50 / 100. 100 pellets. |
| Metrics | Mean and P95 steps per pellet, multi-drop percent (cycles with more than one falling edge), charge per pellet, and the photos. |

| Preset | Bucket | ISR | Mean steps | P95 steps | Multi-drop % | Q_pellet mC | Pile notes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| T4a CW | | | | | | | |
| T4b CCW | | | | | | | |
| T4c alternate | | | | | | | |
| T4d rock 40/10 | | | | | | | |

Conclusion: ______. Carry direction: ______.

### T5 — Resettle and jam handling

Question this test answers: is there a benefit to reversing, or do the current jam moves only add charge?

| | |
| --- | --- |
| Purpose | Compare the library minor + vibrate clears, a reverse after a stall, and no extra motion. |
| Settings | Carry drive, step, pause, and direction. `T5a` minor every 100 turns and vibrate every 200, same shape as the library (vibrate is +10 / −20, repeated 35 times, along the travel direction). `T5b` no minor/vibrate; after 400 steps with no pellet, reverse 80 steps. `T5c` no extra motion, hard stop still at 2000 turns. |
| Procedure | 100 pellets. The interesting number is the tail (P95 steps and hard fails), not the mean of the easy pellets. |
| Pass | Record hard fails even if the run stops early (the sketch stops on the first hard fail so a jam does not dominate `Q_run`). |

| Preset | Bucket | ISR | Mean steps | P95 steps | Hard fails | Reversals or vibrates | Q_pellet mC |
| --- | --- | --- | --- | --- | --- | --- | --- |
| T5a library | | | | | | | |
| T5b reverse-on-stall | | | | | | | |
| T5c none | | | | | | | |

Recommendation for the jam / missed-pellet routine: ______.

The library's vibrate runs **without** watching the well (`vibrateJamClear()` has a comment that it should). In drop-through mode the test path does stop vibrating once the gate counts a pellet, so a pellet that falls mid-wobble is not followed by the rest of the 35 cycles. That difference is test-only. The recommendation above should say whether production `minorJamClear` / `vibrateJamClear` should stay, be replaced by a short reverse, or be removed.

### T6 — 8-hole vs 16-hole hopper

| | |
| --- | --- |
| Purpose | Charge per pellet, and whether extra holes cause double drops. |
| Settings | Hold the top button on the menu to switch 8 / 16, then run `T6` once on each. The dedicated sketches are `T6_Hopper8` (preset `T6-8`) and `T6_Hopper16` (preset `T6-16`). Same fill mass. |
| Procedure | 100 pellets per hopper. A 16-hole disk uses half the 8-hole step distance: chunk 10 becomes 5, the 200-step jam clear becomes 100, and rock, stall, reverse, and vibrate distances scale the same way. `feed()` does this too, so `T7` on a 16-hole hopper also takes half steps. One 8-hole pocket is about 25 chunks of 10 steps. That same move passes two 16-hole pockets and drops two pellets. |
| Metrics | Charge per pellet, steps per pellet, multi-drop percent. |

| Hopper | Bucket | ISR | Mean steps | P95 steps | Multi-drop % | Q_pellet mC | Pellets/min |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 8 | | | | | | | |
| 16 | | | | | | | |

Conclusion: ______.

### T7 — Retrieval window, stopper installed

| | |
| --- | --- |
| Purpose | How much of a real feed is the motor, and how much is the awake 20 s well watch. |
| Settings | Stopper back in. `T7` calls library `feed()`, not `dispenseTestPellet()`. 20 pellets. Leave each pellet in the well so the 20 s window elapses, then remove it when the screen says so. The next `feed()` will not start while the beam is blocked. |
| Procedure | JouleScope window is the whole `feed()` call. GPIO 4 does **not** mark this path, because `feed()` still uses the Arduino stepper. `StepsToPellet` in the CSV is `motorTurns * 10` and **does not include** jam-clear steps. If the pellet is removed before 20 s, `motorTurns` is cleared by the `PelletTaken` log and the step column is 0; cycle time is still valid. The next trial's `feed()` also writes the previous `LatePelletTaken` row, so that SD write sits inside the next cycle time. |
| Pass | Twenty cycle times, with a note of how many hit the full 20 s. |

| | Mean cycle s | Motor-only estimate | Window estimate |
| --- | --- | --- | --- |
| T7 | | From T1/T6 `Q_motor` | `Q_cycle - Q_motor` |

Conclusion: ______. If the window dominates, pellet-delivery efficiency is the wrong place to spend the next week, and sleep-with-pellet-present (already the FreeFeeding path) matters more than the hopper algorithm.

## Battery-life model

Light-sleep current used here is **4.9 mA**, from the v1.7.1 Mod 1 measurement in `examples/2_UnitTests/FED1-7-0_TESTLOG.md`. That is the idle device between feeds, not the dispense current. The summary script applies it. The formula it uses is:

```text
Q_mC         = Current_mA * Duration_s
Q_pellet_mAh = (Q_mC / N) / 3600
mAh_per_day  = 4.9 * 24 + pellets_per_day * Q_pellet_mAh
life_days    = capacity_mAh / mAh_per_day
```

`N` is `Bucket` when that cell is filled, otherwise the number of pellet rows. Copy `Life100_3300` and the other life columns from the script into the table.

| Pellets/day | Q source | 3300 mAh | 6600 mAh | 10050 mAh |
| --- | --- | --- | --- | --- |
| 100 | T1a baseline | | | |
| 300 | T1a baseline | | | |
| 600 | T1a baseline | | | |
| 100 | T6 best | | | |
| 300 | T6 best | | | |
| 600 | T6 best | | | |

This is constant-current life. It does not include self-discharge or Peukert, same as the existing test log.

LiPo confirmation (one preset, the T6 winner): supply ______, `Q_pellet` ______ mC, compared with the 3.8 V result ______ mC.

## Recommendation

Pending the tables above. The recommendation should name:

1. Drive mode and step time to keep.
2. Whether the 1 s pause stays.
3. Direction (and whether rock is worth it).
4. Jam routine: library, reverse-on-stall, or none. Include the missed-pellet case, not only the mean.
5. 8-hole or 16-hole, and the multi-drop rate that came with it.
6. Whether T7 says the retrieval window dominates the motor.

## Open problem for Lex

The runs above are one-factor-at-a-time. They will miss interactions (a one-coil motor that only misses steps when the pause is gone, a 16-hole disk that only double-drops in one direction, a reverse that helps only after the pile has climbed one wall).

A later sweep, not this proposal, can treat it as a search:

- Factors: drive mode (2–3), step time (3), direction pattern (4), jam policy (3), hopper (2). That is on the order of 200 conditions if fully crossed, before repeats.
- Fix the pellet lot, fill mass, and starting pose. Photo or weigh the hopper so a failed condition can be restarted from the same state.
- Primary score: `Q_pellet_total`. Constraints: hard fails = 0, multi-drop under an agreed percent, mark-return on a short unloaded check at that step time.
- Response per condition: mean and P95 steps, multi-drop fraction, case temperature.
- Do not sweep the 20 s retrieval window in the same experiment. T7 decides whether that window makes the sweep worth doing.

Until those constraints are measured, the flashed sketch for the best single change is the working algorithm, not an optimum.

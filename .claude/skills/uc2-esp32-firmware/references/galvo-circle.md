# Galvo scanner: circle (ring) mode

A continuous circle or ellipse for ring TIRF / spinning-spot illumination. Added on main in Dec 2026, right after
commit 2d9501ae (not yet tested on hardware).

## Why not the point list

`executeArbitraryPointScan` returns to the scanner task after every pass, and the task then calls `vTaskDelay(1)`.
A circle drawn as a point list would therefore hold the beam about one RTOS tick (~1 ms) at one angle every turn.
At 200 Hz that is 20 % of each turn. `SCAN_MODE_CIRCLE` runs its turns back to back inside `executeCircleScan`.

## Where the code is

| file | what |
|---|---|
| `main/src/scanner/HighSpeedScannerCore.h/.cpp` | `SCAN_MODE_CIRCLE`, `CircleConfig` (native DAC codes), `setCircleConfig`, `executeCircleScan`, Q15 cos/sin tables (2 x 1024 int16, allocated on the first circle, never freed or moved while running), `SCANNER_HOST_SLOT_US` |
| `main/src/scanner/GalvoController.h/.cpp` | JSON `"circle"`, `GALVO_CMD_CIRCLE = 6`, `GalvoCircleSub` (OD sub-indices), `parseCircleJson`, `setCircle` (host units -> DAC codes), `circleToJson`, `circleToCan` / `circleFromCan` (the one wire encoder for master and slave) |
| `main/src/canopen/DeviceRouter.cpp` | master: `"circle"` -> 13 SDO writes to 0x2611 + command word 6 |
| `main/src/canopen/CANopenModule.cpp` | slave: `case GALVO_CMD_CIRCLE` in `syncRpdoToModules_slave` |
| `lib/uc2_od/OD.h/.c` | 0x2611 `galvo_circle`, array of 13 int32 (`sub0_13`, `ODObjs_t` member, sorted `ODList` row) |
| `tools/canopen/uc2_canopen_registry.yaml` | 0x2611 entry + corrected 0x2602 code list; generated EDS / indices / Python / docs |

## JSON (standalone board or CAN master)

```json
{"task":"/galvo_act", "circle": {"cx":2048, "cy":2048, "r":300, "points":100, "period_us":5000}}
{"task":"/galvo_act", "circle": {"r":300, "freq_hz":200, "trigger_every":10, "line_trigger":true}}
{"task":"/galvo_act", "circle": {"rx":300, "ry":310, "r2":340, "trigger_every":10, "turns":200}}
{"task":"/galvo_act", "stop": true}
```

| key | default | meaning |
|---|---|---|
| `cx`, `cy` | centre of the range | centre, `bits`-bit units (12 unless the command has `"bits"`) |
| `r` or `rx`, `ry` | required | half axes (an ellipse compensates unequal X/Y driver gains) |
| `points` | 100 | samples per turn, 8..1024 |
| `period_us` or `freq_hz` | 5000 us | one turn; the 200 us host slot is taken out of it |
| `turns` | 0 | turns to run, 0 = until stopped |
| `trigger_every` | 0 | frame-pin pulse every n turns (camera trigger), 0 = none |
| `r2` or `rx2`, `ry2` | 0 | radius on every other frame (needs `trigger_every`) |
| `phase_deg` | 0 | start angle |
| `line_trigger` | false | line-pin pulse at every turn start |
| `laser_gate` | false | laser pin HIGH while circling, LOW on stop / end |
| `trig_width_us` | 10 | marker pulse width, capped at half a sample |

Reply: `success` + the circle in host units + `sample_period_us`, `turn_hz` (standalone/slave); `return` + `circle`
(CAN master). `/galvo_get` reports `scan_mode: "CIRCLE"`, `turns_done` and `circle`.

Do not send `laser_trigger` together with `circle`: the trigger-override branch returns before the circle is parsed.

## CANopen wire format (0x2611, then 0x2602 = 6)

Sub 1 cx, 2 cy, 3 rx, 4 ry, 5 points, 6 period_us, 7 turns, 8 trigger_every, 9 phase in millidegrees, 10 rx2, 11 ry2,
12 flags (bit0 line trigger, bit1 laser gate), 13 trig_width_us. Centre and radii travel in **16-bit units**
(`GalvoCircleSub::CAN_BITS`; a 12-bit host value v is sent as v << 4), so the DAC8563 board keeps its resolution.
The constants are named `SUB_*` because Arduino defines `RX`, `TX`, `RX2`, `TX2` as pin macros.

The slave re-checks the circle against its DAC range. A rejected circle is logged and **not started**: `start()` would
re-arm the previous pattern. The master cannot see that reject (same limitation as the raster path).

## Timing rules inside `executeCircleScan`

- Sample period = (period_us - 200) / points; it must be at least 10 us and at most 1 s.
- One host slot (`SCANNER_HOST_SLOT_US` = 200 us, timer-based block) per turn lets serial/CAN replies and IDLE0 run on
  core 0. Its position moves to a different angle every turn (golden-ratio steps), so the held beam does not make one
  bright azimuth. `next_t` restarts after the slot, so there is no burst of catch-up samples.
- Waits longer than 2 ms sleep on the slot timer instead of spinning; the task watchdog is reset every 64 samples and at
  every slot.
- Marker pulses happen at the turn start, before the first sample. The radius switches to rx2/ry2 at every frame start
  after the first.
- A circle sent while one runs replaces it within one sample (the host UI re-sends the ring while a slider moves).
  The loop watches `circle_gen_`, bumped by every accepted `setCircleConfig`, as well as `config_changed_`: `start()`
  clears `config_changed_` right after the new circle, so that flag alone could be missed while the loop sleeps in a
  host slot or a long sample.

## Host side

- UC2-REST: `Galvo.set_circle(r=..., freq_hz=..., trigger_every=..., r2=...)`, `stop_circle()`, `aio.galvo_circle()`;
  it checks range and timing before sending (`tests/test_galvo_circle.py`).
- ImSwitch: `GalvoScannerController/startGalvoCircle`, `stopGalvoCircle`, `getGalvoCircleState`. The manager applies the
  axis scale (centre about 2048, radii x `scale_x`/`scale_y`) like for every other galvo output and sends the circle
  with `bits=16`, so fractions of a 12-bit count reach a 16-bit DAC board (`_test/unit/test_galvo_circle.py`).
  The TIRF endpoints (`startTirfRing` by NA, radius or penetration depth, `setTirfSpot`, `stopTirf`, BFP calibration,
  radius sweep; `model/tirf.py`) and the galvo app's TIRF tab sit on top of it (`_test/unit/test_galvo_tirf.py`).

## Checking it on a bench

Galvo powered, laser off. Start a circle and look at the line pin on a scope: one pulse per turn at the set frequency.
`/galvo_get` shows `turns_done` counting, and `timing_overruns` stays near 0. A ring TIRF calibration then sweeps the
radius in a dye solution and looks for the intensity drop at the critical angle.

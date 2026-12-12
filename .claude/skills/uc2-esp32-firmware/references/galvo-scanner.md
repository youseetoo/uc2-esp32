# Galvo scanner

Checked against commit 2d9501ae. The scanner files may be under active change:
read the current `GalvoCommandWord` enum, `ScanConfig` and `HighSpeedScannerCore::scannerTask()`
before relying on the details below.

## Files (main/src/scanner/)
| File | Role |
|---|---|
| GalvoController.h/.cpp | static controller: JSON `act`/`get`, NVS namespace `galvo`, master/slave split, `GalvoCommandWord`, `galvoPackTrigger()`, `GalvoPointsHeader` |
| HighSpeedScannerCore.h/.cpp | scan task: line profile (pre-blanking, imaging ramp with overscan, cosine flyback, settle), pixel/line/frame triggers, RMT hardware pixel clock, laser gate, X LUT, arbitrary points |
| GalvoDAC.h | build-time DAC choice and host-unit conversion (`GalvoCodes::fromBits/toBits`) |
| DAC_MCP4822.* / DAC_DAC8563.* | SPI DAC drivers (MCP4822 12 bit, 20 MHz SPI; DAC8563 16 bit) |
| ScannerController.* | older `SCANNER_CONTROLLER` path; no env enables it |
| SCANNER_MIGRATION.md | 2025 migration notes; outdated (see repo-docs.md) |

Compiled with `GALVO_CONTROLLER=1` (main/CMakeLists.txt): `UC2_canopen_slave_galvo*` and also the
masters `UC2_canopen_master*` and `UC2_canopen_standalone_v4*`, which only forward commands
(`GalvoController::setup()` returns early when `CAN_CONTROLLER_CANOPEN && NODE_ROLE == 1`).

## Boards and envs
- galvo-interface board, MCP4822: `UC2_canopen_slave_galvo`, `_release`, `_debug`.
- galvo-high-resolution board, DAC8563: `UC2_canopen_slave_galvo_hr` = `_release` +
  `-DGALVO_DAC_DAC8563=1`, same PinConfig (copy_PinConfig.py strips `_hr`).
- Pins (main/config/UC2_canopen_slave_galvo/PinConfig.h): SPI SCK GPIO7, SDI GPIO9, CS GPIO8,
  LDAC GPIO6; laser gate GPIO43; triggers pixel GPIO2 (D1), line GPIO3 (D2), frame GPIO4 (D3);
  CAN TX GPIO5 (D4), RX GPIO44 (D7); node `CAN_ID_GALVO_0` = 40; `ROUTE_GALVO = 0` (LOCAL).
- On the master (`UC2_canopen_master/PinConfig.h`) `ROUTE_GALVO = 1`, so `/galvo_*` goes to node 40.

## Units
- The core works in native DAC codes (0..`GalvoCodes::MAX`). Hosts send 12-bit values
  (`GalvoCodes::API_BITS = 12`) unless the JSON has `"bits": 16` (or another 1..16); replies use the
  same units. On the 16-bit board a 12-bit value v becomes v << 4.
- The CAN path carries 12-bit host units: `DeviceRouter::handleGalvoAct` rejects points above 4095,
  and the slave converts with the default 12 bits. Exception: the circle (0x2611) carries 16-bit units
  (references/galvo-circle.md).

## JSON (`/galvo_act`, local on a slave or standalone; comment block in `GalvoController::act`)
- `"config": {...}` raster: `nx`, `ny`, `x_min`, `x_max`, `y_min`, `y_max`, `pre_samples`,
  `fly_samples`, `sample_period_us`, `trig_delay_us`, `trig_width_us`, `line_settle_samples`,
  `enable_trigger`, `apply_x_lut`, `frame_count` (0 = until stopped), `bidirectional`,
  `overscan_samples`, `laser_blanking`, `hw_pixel_clock`.
- `"points": [{"x":..,"y":..,"dwell_us":..}, ...]` (1..256) with optional
  `"laser_trigger": "AUTO"|"HIGH"|"LOW"|"CONTINUOUS"`; `laser_trigger` alone overrides the trigger pin.
- `"galvo": {"x":..,"y":..}` parks (stops any scan, drives the DAC directly); `"stop": true`;
  `"x_lut"`; `"save"` (config to NVS); `"auto_start": true|false`; `"bits"`.
- Defaults (`ScanConfig()` in HighSpeedScannerCore.h, "the FLIM raster validated on the bench"):
  256 x 256, 500..3500 (12-bit), pre 64, fly 256, 25 us per sample, settle 128, overscan 32,
  trigger on, run until stopped.
- Replies: local `act` returns `{"success":bool,"message"|"error":...}` without qid (only
  `GalvoController::get` echoes qid); the master's REMOTE path returns `{"return":0|1,"qid":q}`
  (+ `point_count`). `/galvo_get` local reports status and config including `dac`/`dac_bits`.

## Master -> slave mapping (`DeviceRouter::handleGalvoAct`, REMOTE route)
Checked in this order; the first match returns.
| JSON | SDO writes on the galvo node |
|---|---|
| `"stop": true` | 0x2602 = 4 (STOP) |
| `"points": [...]` (+ `laser_trigger`) | DOMAIN 0x2610: `GalvoPointsHeader{u8 trigger_mode, u16 count}` + count x `{u16 x, u16 y, u32 dwell_us}` (packed); the slave's `onGalvoPointsWrite()` loads them, switches to arbitrary mode and starts |
| `"config": {...}` | `x_min` 0x260B, `y_min` 0x260C, `nx` 0x2605, `ny` 0x2606, `sample_period_us` 0x2604, `pre_samples` 0x2609, `fly_samples` 0x260A, `enable_trigger` + `hw_pixel_clock` 0x260F (bits 0-6 trigger, bit 7 clock, `galvoPackTrigger()`), `bidirectional` 0x2607, `line_settle_samples` 0x2608, `x_max` 0x2600 sub 1 + 0x260D = 0, `y_max` 0x2600 sub 2 + 0x260E = 0; then 0x2602 = 3 (RASTER) |
| `"galvo": {"x","y"}` | 0x2600 sub 1/2, then 0x2602 = 1 (GOTO) |
| `"circle": {...}` (checked before `points`) | 0x2611 sub 1..13 (centre/radii in 16-bit units), then 0x2602 = 6 (CIRCLE); see galvo-circle.md |

- 0x2607/0x2608 (`d_steps_*`) and 0x2609/0x260A (`t_pre_us`/`t_post_us`) carry other meanings than
  their names: bidirectional flag, settle samples, pre and flyback sample counts. A step of 0 in
  0x260D/0x260E means "the far edge is in 0x2600"; a non-zero step is the legacy encoding.
- Not forwarded over CAN: `trig_delay_us`, `trig_width_us`, `frame_count` (the slave sets 0 = run
  until stopped), `apply_x_lut`/`x_lut`, `overscan_samples`, `laser_blanking`, `laser_trigger`
  without points, `save`, `auto_start`, `bits`. The slave takes `ScanConfig` defaults for them.
- No completion tracking: the master answers once the SDOs are written and never sends
  `{"state":"done"}` for galvo commands (TODO in `handleGalvoAct`, TODOS.md WP3).
- `/galvo_get` on the master reads 0x2603 (bits 0/1 = running) and 0x2601 by SDO; the slave never
  writes 0x2601, so x/y read back as 0.

## Slave side of the command word (`CANopenModule::syncRpdoToModules_slave`)
- Runs in `CO_tmr_task` every 1 ms; acts only on a non-zero 0x2602 and writes 0 back afterwards.
- GOTO: `GalvoController::gotoXY(0x2600[0], 0x2600[1])`.
- LINE (2): same as RASTER with `ny = 1` and unidirectional.
- RASTER (3): builds a `ScanConfig` from 0x2604-0x260F and 0x2600; if `GalvoController::setConfig()`
  rejects it (line longer than `SCANNER_MAX_LINE_SAMPLES` = 4096, bad range) it does not start,
  because `start()` would re-arm the previous scan; otherwise `setScanMode(SCAN_MODE_RASTER)` (a
  previous points scan would leave arbitrary mode on) and `start()`.
- STOP (4) and ESTOP (5): `GalvoController::stop()`.
- `onGalvoPointsWrite()` runs in the SDO server path on the 6 KB `CO_MAIN` stack; that is why
  `setArbitraryPoints()` converts the points in place (comment in GalvoController.h).

## Real-time rules (HighSpeedScannerCore.cpp)
- Task `galvo_scanner`, 8192 B stack, created by `GalvoController::setup()` with
  `createTask(0, configMAX_PRIORITIES - 2)`: core 0, priority 23 per the source comment. The main
  loop runs on core 1; `serialout` (priority 1) is pinned to the core that ran setup, which is
  core 0 (`CONFIG_ESP_MAIN_TASK_AFFINITY_CPU0=y` in the galvo sdkconfig), so it shares core 0 with
  the scanner. The CANopen tasks are created with `tskNO_AFFINITY` and can run on
  core 1.
- Per sample: `next_t += sample_period_us`, then busy-wait on `esp_timer_get_time()` until
  `next_t`; lateness of more than one period counts as an overrun (`timing_overruns` in status).
- Pixel trigger: register writes `GPIO.out_w1ts` / `GPIO.out_w1tc` with `esp_rom_delay_us()` for the
  width (capped at half the dwell). With `hw_pixel_clock` the RMT emits exactly `nx` pulses; that
  needs `sample_period_us >= 2` and `nx <= 1023` (`GALVO_RMT_MAX_LOOP_COUNT`), else the software
  pulses take over.
- Between lines: watchdog reset, then a one-shot esp_timer of `kHostSlotUs` (200 us) and
  `ulTaskNotifyTake()`. This gives core 0 to the serial reply task, IDLE0 and setup; without it they
  ran once per frame and replies were dropped. It is timer based, not `vTaskDelay`, so lines do not
  start in phase with the 1 ms tick; each line period grows by about the slot length.
- Between frames: `taskYIELD()` + `vTaskDelay(1)`.
- Watchdog: `esp_task_wdt_add(NULL)` at task start; `esp_task_wdt_reset()` at the top of the loop,
  every 64 samples inside a line (after the DAC write: before the pixel pulse it made every 64th
  pulse late) and after each line. sdkconfig.UC2_canopen_slave_galvo*: `CONFIG_ESP_TASK_WDT_TIMEOUT_S=5`,
  IDLE0 and IDLE1 checked; main.cpp `looper()` re-initialises the TWDT with 10 s and panic. The
  source comment "IDLE0 watchdog is disabled in sdkconfig for galvo builds" is only true for the
  old `sdkconfig.seeed_xiao_esp32s3_can_slave_galvo`.
- Config: `setConfig()` takes `config_mutex_` and sets `config_changed_`; the task copies the config
  once per frame and restarts the frame on a change. Do not take the mutex, log, allocate, delay or
  call SDO helpers inside the sample loop.
- Memory: the line profile (`SCANNER_MAX_LINE_SAMPLES` x u16) and the X LUT are heap-allocated in
  `init()` / on first upload, so masters that never call `init()` pay nothing.

## Safety
- `GalvoController::setup()` on a slave loads the saved config and starts scanning at boot while
  NVS `galvo`/`auto_start` is true (default true). Disable it with
  `{"task":"/galvo_act","auto_start":false}` on the slave's own USB serial (not forwarded by the
  master).
- `laser_blanking` (laser gate high only during the imaging window) is a local option and is not
  forwarded over CAN.

## Further reading
- DOCS/GALVO_FLIM_TIMING_REVIEW.md: trigger widths, minimum dwell, bidirectional alignment, flyback;
  has an implementation-status section.
- cheatsheet.txt: example `/galvo_act` lines with the full config.

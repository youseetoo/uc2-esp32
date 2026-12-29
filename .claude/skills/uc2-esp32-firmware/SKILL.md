---
name: uc2-esp32-firmware
description: Working knowledge and safety rules for the openUC2 ESP32 firmware repo uc2-esp32 (PlatformIO, ESP-IDF 4.4 with arduino-esp32 2.0.x as a component, one image per board role; Seeed XIAO ESP32-S3 satellites on a 500 kbit/s CANopen bus with one ESP32 master; JSON commands over serial such as {"task":"/galvo_act",...}). Use it for any work in uc2-esp32 - adding or changing a JSON command or its reply, a CANopen object dictionary entry (lib/uc2_od, registry YAML, regenerate_all.py), a module or controller, a board, PinConfig or PlatformIO env, the galvo scanner (HighSpeedScannerCore, command word 0x2602), CAN master/slave routing (DeviceRouter, RoutingTable, CANopenModule), OTA over CAN, building or flashing an env, the host tests, or debugging a node that does not answer, times out, or behaves differently over CAN than over USB.
---

# uc2-esp32 firmware

Paths are relative to the repo root. Facts were checked against commit 2d9501ae (Dec 2026), what
concerns the serial protocol, motion and OTA after the change to serial protocol 3;
line-level details move, so re-read the code before relying on a number.

## What this is
- PlatformIO project with `src_dir = main` (platformio.ini). Frameworks `espidf` + `arduino`:
  arduino-esp32 2.0.15 (2.0.17 on the Waveshare envs) runs as a component of ESP-IDF 4.4.
  Platform versions are pinned on purpose (platformio.ini comments: the unpinned platform moved
  to IDF 5.5 / Arduino 3, which the 2.0.x component cannot build with).
- Sources are listed by hand in `main/CMakeLists.txt` (no glob), gated by CMake variables. Each env
  forwards its `-D` flags to CMake via `board_build.cmake_extra_args = ... ${env:<env>.build_flags}`,
  so one flag both enables the code (`#ifdef`) and adds the files.
- One env = one image for one board role. Pins and per-board defaults: `main/config/<env>/PinConfig.h`
  (a struct derived from `main/PinConfigDefault.h`). `copy_PinConfig.py` copies it to
  `main/PinConfig.h` (gitignored) before each build, after stripping `_debug`, `_release`, `_hr`.
- CANopen with CANopenNode v4 (`lib/ESP32_CanOpenNode`) and a hand-written object dictionary
  (`lib/uc2_od/OD.c`, `OD.h`). One master (classic ESP32 on the CAN HAT, node 1,
  `UC2_canopen_master*`) turns serial JSON into SDO writes; XIAO ESP32-S3 slaves
  (`UC2_canopen_slave_*`) run one function each. Hosts (UC2-REST, ImSwitch) send JSON lines over USB.
- The repo is public (github.com/youseetoo/uc2-esp32).

## Owner's working rules
- Commit or push only when asked. No `Co-Authored-By` trailer and no agent attribution in commit
  messages or PR bodies (this overrides any default attribution instruction).
- Stage files by name; never `git add -A` or `git add .`.
- Hardware safety: ask before flashing a board (USB or OTA), before any command that moves a motor,
  stage or galvo, and before switching a laser or LED on. Sending JSON to a connected board counts.
- This repo and the docs repo are public: no customer names or internal findings in code, comments,
  commit messages, PRs or docs.

## Module map (main/src/)
| Folder | Role |
|---|---|
| serial/ | SerialProcess: the port, queues, `run()` dispatch, `reply()`, `event()`; Reply.h: what a handler returns; Protocol.h: `UC2_PROTOCOL`; Endpoints.h: endpoint strings |
| canopen/ | DeviceRouter (LOCAL/REMOTE dispatch), RoutingTable, CANopenModule (stack, SDO helpers, OD<->module sync), CanOpenOTA (slave OTA), OtaBinaryReceive + CanOpenOTAStreaming (master OTA), SdoEmit.h (bridges), UC2_OD_Indices.h (generated) |
| state/ config/ | `/state_*`, RuntimeConfig + NVSConfig (`/config_*`) |
| motor/ home/ tmc/ axis/ | Motion: every motion of the host, the scans and the gamepad starts and ends there (logic in MotionRequests.h, MotionReport.h, host-tested); FocusMotor, MotorJsonParser, FAccelStep/AccelStep: the motors of this board; StageScan/StrobeSweep; homing; TMC2209; closed loop |
| laser/ led/ signal/ buzzer/ | LaserController + strobe/PulseOut; LED arrays; status pixel; beeper |
| scanner/ | GalvoController (JSON, NVS), HighSpeedScannerCore (scan task), GalvoDAC.h + DAC_MCP4822 / DAC_DAC8563 |
| digitalin/ digitalout/ gpio_can/ i2c/ | E-stop and inputs, outputs, GPIO/collision slave, I2C bridge |
| bt/ joystick/ ptz/ dial/ | PS4 over BT, DS4 USB-host bridge, Pelco PTZ bridge, M5Dial |
| heat/ tmp102/ fan/ thermal/ display/ dac/ message/ | temperatures, fan, NTC, OLED, DAC, messages |
| ledpanel/ | HUB75 LED panel display node (Matrix Portal S3, node 32): LedPanel + PanelLogic.h |

Flag -> source -> endpoint table: references/modules.md.

## How a command flows
What goes over the port: DOCS/SERIAL_PROTOCOL.md.
1. Host sends one JSON object per line. `SerialProcess::loop()` (task `loop`, core 1) reads lines of up
   to 8 KB; one that is no JSON object is dropped and counted (`dropped` in `/state_get`).
2. Request -> queue (16; when it is full: refused with `busy`) -> task `requests` -> `run(task, request)`,
   one after the other. Only the bus scan lets the ones behind it pass (`letOthersPass()`).
3. `run()` first calls `DeviceRouter::routeCommand()`: motor, laser, home, ledarr, galvo, tmc
   (each only if its `*_CONTROLLER`/`HOME_MOTOR` flag is compiled in), digital I/O, gpio, i2c, ptz,
   joystick, `/state_act`, `/ota_start`. Everything else goes through the `else if` chain in
   `run()`, mostly gated by `runtimeConfig.<module>`. Unknown/disabled -> `unknown_task`.
4. Router: `UC2::RoutingTable::find(type, id)` -> LOCAL: `Module::act(doc)`; REMOTE:
   `CANopenModule::writeSDO_*(node, UC2_OD::..., sub, v)`, parameters first, command word last, and
   `sentTo(node, ok)` as answer; OFF: refused. `/motor_act`, `/motor_get` and `/home_act` go to `Motion`.
5. The handler returns the body of the reply: data, `Reply::ok()` or `Reply::refuse(word, message)`.
   `reply()` adds `qid` and `ok` and sends the line through a queue (32) and the task `serialout`.
   `requestTask` frees the request, so a handler must return a new object.
6. Slave: the SDO server writes `OD_RAM`; `CO_tmr_task` (every 1 ms) -> `syncRpdoToModules()` ->
   `syncRpdoToModules_slave()` reads the command words and either acts at once (galvo) or posts a
   `Pending*Cmd` that `CANopenModule::loop()` runs in the main loop (motor, homing, laser, strobe,
   hard limits).
7. Feedback of motors: every command has an id (OD 0x200F, written before the command word). Slave
   `syncModulesToTpdo()` -> TPDO1 (0x180+node) with position, status and the id they belong to ->
   master RPDO1-4 (nodes 10-13 only, fixed in OD.c) or per-axis frames on 0x480+node. `Motion::loop()`
   compares the open requests with these reports and sends one line with `end` per request.

## Master / slave split
- Compile time: `NODE_ROLE=1` master (`UC2_canopen_master*`, `UC2_canopen_standalone_v4*`),
  `NODE_ROLE=2` slave (slaves, bridges, `m5stack_dial`, `waveshare_esp32s3_7inchScreen`); unset =
  standalone. `CAN_CONTROLLER_CANOPEN=1` compiles the stack. Code checks
  `#if defined(CAN_CONTROLLER_CANOPEN) && (NODE_ROLE == 1)` (GalvoController never inits hardware there).
- Run time: `runtimeConfig.canRole` (config/RuntimeConfig.h) is loaded from NVS `uc2cfg`/`canRole`;
  NODE_ROLE only sets the default (config/NVSConfig.cpp). It is written on every config save
  (`/config_set`, `/can_act` node id, OD 0x250A) and survives `pio run -t upload`: after flashing a
  different role send `{"task":"/config_reset"}` or erase. `syncRpdoToModules()` and route inference
  use canRole, so a mismatch gives a node that is half master, half slave.
- `RoutingTable` is built in `setupApp()` (main.cpp): `buildDefault()`, `applyNvsOverrides()`,
  `logAll()`. PinConfig `ROUTE_*`: -1 infer, 0 LOCAL, 1 REMOTE, 2 OFF. Infer: master -> LOCAL if the
  pin exists, else REMOTE to the default node; slave/standalone -> LOCAL or OFF. Inspect and override
  with `/route_get`, `/route_set` (`"persist":1` -> NVS `UC2routes`; `"reset":1`).
- Node IDs (main/PinConfigDefault.h): master 1, motors A/X/Y/Z 10-13 (B-G 14-19), lasers 20-24,
  LED 30, second LED board 31, LED panel display 32, galvo 40, GPIO 60; PTZ bridge 61, M5Dial 62,
  DS4 bridge 5 (their PinConfig.h). The `node_ids` in the registry YAML and UC2_CANopen_Parameters.md differ; the
  firmware does not use them.

## Rules that bite
- One reply per request, written in one place (`reply()` in SerialProcess.cpp). A handler returns the
  body and never sends a line or a `qid` itself. What refuses says so with one of the words in Reply.h
  and does nothing. What nobody asked for is an event: `SerialProcess::event(name, fields)`; it may get
  lost, a reply and an end never. Motions that end later belong to `Motion`, nothing else sends an `end`.
- Protocol number: a change of the serial protocol, or of the motor objects on the bus, that an older host
  or motor board would get wrong raises `UC2_PROTOCOL` (serial/Protocol.h), `uc2rest.PROTOCOL` in
  UC2-REST with it, and DOCS/SERIAL_PROTOCOL.md says what is true then. The master moves no motor of a node
  with another number (OD 0x250B).
- Command word ("doorbell"): the master writes all parameter objects, then the command word (motor
  0x2003, galvo 0x2602, reboot 0x2507, node id 0x250A); the slave runs it in
  `syncRpdoToModules_slave()` and clears it to 0. So 0 means idle and is never a command: galvo stop
  is 4, not 0 (`GalvoCommandWord` in scanner/GalvoController.h: 0 idle, 1 goto, 2 line, 3 raster,
  4 stop, 5 e-stop, 6 circle; the enum is the source for newer codes). Motor 0x2003: bit k moves axis k,
  bit k+4 stops it.
- Old and new nodes share one bus: keep encodings backward compatible or reflash all nodes (example:
  `x_step = 0` means "far edge is in 0x2600", `DeviceRouter::handleGalvoAct`). Only the motor commands
  are protected by the protocol number.
- A `UC2_OD::` constant does not prove the object exists (the registry is a superset): check
  `ODList[]` in lib/uc2_od/OD.c. SDO access to a missing object aborts with 0x06020000.
- Pins: `disabled = -1` and GPIO 0 is valid, so test `>= 0`; `uint8_t` pin fields turn -1 into 255
  (cast through `int8_t`, see `GalvoController::setup`).
- Edit `main/config/<env>/PinConfig.h`, never `main/PinConfig.h`.
- `git log main` is ambiguous here (folder `main/`): use `git log main --`.
- Arduino defines `RX`, `TX`, `RX2`, `TX2` (and board pin names) as macros: never use them as
  identifiers, not even inside a namespace; the error then appears in HardwareSerial.h
  ("expected initializer before numeric constant"). The galvo OD sub-indices are `SUB_RX` etc.

## Recipes
- New JSON command, module, board or env: references/modules.md.
- New OD entry (short form; full form with descriptor examples in references/canopen.md):
  1. `lib/uc2_od/OD.h`: field in `OD_RAM_t`.
  2. `lib/uc2_od/OD.c`: member in the `ODObjs_t` typedef, descriptor in `ODObjs`, and a row in
     `ODList[]` at its sorted index position (CANopenNode finds entries by binary search).
  3. Mirror it in `tools/canopen/uc2_canopen_registry.yaml`.
  4. `python -X utf8 tools/canopen/regenerate_all.py` (no arguments; needs PyYAML). On Windows the
     `-X utf8` is required: with the cp1252 default it crashes halfway and leaves
     `UC2_OD_Indices.h` empty and the EDS mangled (restore with `git checkout -- <file>`). It rewrites
     `DOCUMENTATION/openUC2_satellite.eds`, `main/src/canopen/UC2_OD_Indices.h`,
     `PYTHON/uc2_canopen/uc2_indices.py`, `DOCUMENTATION/UC2_CANopen_Parameters.md` (never edit
     those by hand) and does not touch OD.c/OD.h.
  5. Master: write `UC2_OD::<NAME>` in DeviceRouter; slave: read `OD_RAM.x<index>_<name>` in
     `syncRpdoToModules_slave()`.
  6. Commit OD.c/OD.h, the YAML and the generated files together
     (`.github/workflows/canopen-registry-check.yml` fails on drift).

## Build, flash, OTA
- `pio` not on PATH: `~/.platformio/penv/Scripts/pio.exe` (Windows) or `~/.platformio/penv/bin/pio`.
  List envs: `grep -n '^\[env:' platformio.ini`; full table in references/build-flash-test.md.
- Envs by board: CAN master (classic ESP32 on the HAT) `UC2_canopen_master[_release|_debug]`; UC2 v4
  board with CAN `UC2_canopen_standalone_v4_release|_debug`; XIAO slaves
  `UC2_canopen_slave_{motor,accelmotor,laser,led,galvo,gpio,gpio_led}[_release|_debug]` and
  `UC2_canopen_slave_galvo_hr` (DAC8563 board); XIAO bridges `UC2_canopen_bridge_{ptz,ps4_usbhost}`;
  LED panel display on an Adafruit Matrix Portal S3 `UC2_canopen_slave_ledpanel[_release|_debug]`
  (extends the XIAO base; USB-Serial/JTAG, no UF2 touch); `m5stack_dial`; without CAN `UC2_2/3/4`, `UC2_WEMOS`, `seeed_xiao_esp32s3*`, `waveshare_esp32s3_*`.
  Each buildable env has a committed `sdkconfig.<env>` (ESP-IDF options such as the task watchdog).
- The CANopen envs use `ccache` as compiler launcher (`board_build.cmake_extra_args`). Without a
  `ccache` on PATH every compile fails; install ccache, or put a pass-through `ccache` executable
  (runs its arguments unchanged) on PATH for the build. Do not edit platformio.ini for it.
- A whole FRAME: `tools/build_frame_images.sh` builds all its images with `version.json`,
  `tools/flash_frame.py` flashes them (ask first): the master over USB, then every node through it.
- Build: `pio run -e UC2_canopen_slave_galvo_release` -> `.pio/build/<env>/firmware.bin`. Do not
  build the `*_default` bases of UC2_2 / UC2_4 / UC2_canopen_standalone_v4: they have no config
  folder and silently compile against whatever `main/PinConfig.h` is left over.
- Flash (ask first): `pio run -e <env> -t upload --upload-port <PORT>`. Monitor:
  `pio device monitor -p <PORT> -b <baud>` (master 921600; no env sets `monitor_speed` except the
  7" Waveshare). XIAO envs upload with `--no-stub` at 115200 (`[env:UC2_3_Xiao]`); if esptool
  cannot connect: hold BOOT, tap RESET, release BOOT. Erase + merged image: FLASH_SEEED_XIAO_ESP32S3.md
  (its env name is outdated; offsets as in build-and-release.yaml, see references/build-flash-test.md).
- OTA over CAN (ask first; app-only `firmware.bin`, at most 0x140000 bytes): through the master
  `python tools/ota/canopen_ota_serial.py --port <master> --baud 921600 --node <id> --binary <bin>`,
  or from a USB-CAN adapter `python tools/canopen/uc2_ota_can.py --node <id> --binary <bin>
  --waveshare [--channel <port>]`. The master has no OTA partitions (custom_partition.csv): USB only.
  An image says at 0x120 of its file what it is: 63 bytes of name, one with the protocol. The master refuses
  one of another role or axis than the node's (`wrong_image`, OtaImage.h), ImSwitch one of another protocol. A new
  image that does not get onto the bus gives way to the one before it (CanOpenOTA.cpp, probation).

## Galvo scanner: real-time rules (scanner/HighSpeedScannerCore.cpp)
- The scan task exists only on slaves: `GalvoController::setup()` creates it on core 0 at
  `configMAX_PRIORITIES - 2`; the main loop runs on core 1.
- Each sample busy-waits on `esp_timer_get_time()` for its instant. No `vTaskDelay`, logging, heap
  allocation, mutex waits or SDO calls inside the sample loop.
- Between lines the task blocks for `kHostSlotUs` (200 us) on a one-shot esp_timer +
  `ulTaskNotifyTake`, not `vTaskDelay`, so the serial reply task, IDLE0 and the rest of core 0 get
  time and lines do not lock to the 1 ms tick. Keep that slot when changing the loop.
- Watchdog: the task subscribes itself (`esp_task_wdt_add`) and resets at loop start, every 64
  samples (after the DAC write, not before the pixel pulse) and after each line.
  sdkconfig.UC2_canopen_slave_galvo*: TWDT 5 s with IDLE0 and IDLE1 checked; `looper()` re-inits it
  with 10 s and panic. A loop that stops feeding it or starves IDLE0 resets the node.
- Command words run inside `CO_tmr_task`: keep handlers short; a rejected config must not call
  `start()` (it would re-arm the previous scan).
- Safety: a galvo slave starts scanning at boot while NVS `galvo`/`auto_start` is true (default).
  Details: references/galvo-scanner.md.
- Circle (ring) mode `SCAN_MODE_CIRCLE`: turns back to back inside `executeCircleScan`, one host
  slot per turn at a moving angle, JSON `"circle"`, OD 0x2611 + command word 6:
  references/galvo-circle.md.

## Tests, helpers, debugging
- `sh test/native/run.sh`: host C++11 tests (needs `c++` on PATH) for header-only logic
  (for example motor/MotionRequests.h, motor/StageScanOrder.h, canopen/OtaImage.h, laser/StrobeTiming.h).
  Put new pure logic in such headers and test it there. `test/test_*.cpp` are Unity tests without a
  test env; CI runs no tests.
- Python: tools/canopen/ (regenerate_all.py, uc2_ota_can.py, waveshare_bus.py),
  tools/ota/canopen_ota_serial.py, tools/fw_version.py (writes `main/uc2_fw_version.h`),
  PYTHON/uc2_canopen/uc2_indices.py (generated). Host side: UC2-REST `uc2rest/canota.py`.
- Debug a node: `{"task":"/state_get"}` (protocol, firmware, image, board, role, node, uptime), `/can_get`
  (node id, canRole, NMT state, bus errors), `/config_get`, `/route_get`; on the master
  `{"task":"/can_act","scan":true}` and the SDO bridge `{"task":"/can_act","sdo":{...}}`; passive bus trace
  with `can_sniffer/`. Every request needs a `"qid"` for its reply to be told apart.

## Reference map
- DOCS/SERIAL_PROTOCOL.md: the serial protocol, for hosts and for people.
- references/architecture.md: boot order, tasks/cores/priorities, requests and replies, motions,
  routing, NVS namespaces, the two layers of compile flags.
- references/canopen.md: stack, node IDs, OD map, command words, SDO/PDO, adding an OD entry in
  full, OTA, bus debugging.
- references/galvo-scanner.md: files, 12/16-bit units, JSON keys, master->slave OD mapping, what is
  not forwarded, real-time details, safety.
- references/galvo-circle.md: the circle (ring TIRF) mode: why not the point list, files, JSON keys,
  OD 0x2611 wire format (16-bit units), timing rules, host side (UC2-REST, ImSwitch), bench check.
- references/build-flash-test.md: env table per board, build/flash/erase/monitor, merged images,
  per-axis motor images, CI, tests, Python tools, PlatformIO pitfalls.
- references/modules.md: flag/source/endpoint table, adding a command, a module, a board or env,
  JSON examples.
- references/repo-docs.md: which documents in the repo are current and which are stale.

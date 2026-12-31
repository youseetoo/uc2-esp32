# Architecture

Checked against commit 2d9501ae; tasks, requests, replies and motions after the change to serial
protocol 3. Paths are relative to the repo root.

## Boot order (main/main.cpp)
1. `app_main()` sets the serial RX buffer to 8192 and TX to 2048 bytes before
   `Serial.begin(pinConfig.BAUDRATE)` (the RX buffer must hold one 4 KB OTA chunk plus headroom).
2. `nvs_flash_init()`; on `ESP_ERR_NVS_NO_FREE_PAGES` / `ESP_ERR_NVS_NEW_VERSION_FOUND` the NVS
   partition is erased and initialised again.
3. `Config::setup()`, then `NVSConfig::loadConfig()` fills `runtimeConfig` from NVS namespace
   `uc2cfg` (compile-time defaults for missing keys).
4. `setupApp()`, in this order: `SerialProcess::setup()`, `State::setup()` (CAN bus power on), the
   setups that patch `OD_PERSIST_COMM` before the stack starts (`GpioCanSlave::setup`,
   `PtzKeyboard::setup`, `SyncLatch::setupSlave` on motor slaves), `FocusMotor::setup()` (the CAN
   task asks for the position from its first ms on, so the stored one is loaded before it starts),
   `canopenModule.setup()`, the other module setups (each under its `#ifdef`, most also under
   `runtimeConfig.<module>`; `GalvoController::setup()` only if `runtimeConfig.galvo`), then
   `RoutingTable::buildDefault()`, `applyNvsOverrides()`, `logAll()`, the joystick/PTZ routers,
   `BuzzerController::setup()`, and the event `start`.
5. `app_main()` starts task `loop` (`looper()`) pinned to core 1. `looper()` calls
   `esp_task_wdt_init(WDTIMEOUT /*10 s*/, true)` and subscribes itself; each pass: watchdog reset,
   `SerialProcess::loop()`, `DigitalInController::checkEmergencyStop()`, the enabled module `loop()`s,
   `Motion::loop()`, `canopenModule.loop()`, `vTaskDelay(1 ms)`.

## Tasks
| Task | Created in | Core | Priority | Job |
|---|---|---|---|---|
| `loop` | main.cpp `app_main` | 1 | `pinConfig.DEFAULT_TASK_PRIORITY` (0) | reads the serial port, module loops, ends of motions (`Motion::loop`), pending CAN commands (`CANopenModule::loop`) |
| `requests` | `SerialProcess::setup` | any | 0 | runs one request after the other and sends its reply; on a master the SDO writes block here, and with them the requests behind, also a Stop |
| `serialout` | `SerialProcess::setup` | the core that ran setup: 0 (`CONFIG_ESP_MAIN_TASK_AFFINITY_CPU0=y` in all `sdkconfig.UC2_canopen_*`) | 1 | writes the lines; pinned because HWCDC writes from the other core lost data (comment in `SerialProcess::setup`) |
| `TWAI_ctrl` | `CANopenModule::setup` | any | 5 | TWAI driver, 32-frame RX/TX queues, bus-off recovery, node liveness, TPDO2 sniffers on the master |
| `CO_MAIN` | `CANopenModule::setup` | any | 3 | CANopenNode init and communication resets (6000 B stack) |
| `CO_TMR` | `CO_main_task` | any | 4 | every 1 ms: SYNC, RPDO, `syncRpdoToModules()`, `syncModulesToTpdo()`, TPDO |
| `CO_INT` | `CO_main_task` | any | 2 | feeds received frames into CANopenNode |
| `galvo_scanner` | `GalvoController::setup` (slaves) | 0 | `configMAX_PRIORITIES - 2` | busy-wait scan loop, see galvo-scanner.md |

Priorities of the CAN tasks: `#define`s near the top of main/src/canopen/CANopenModule.cpp.
`CONFIG_FREERTOS_HZ=1000` in the sdkconfig files, so `vTaskDelay(1)` is 1 ms.

## Requests and replies (main/src/serial/SerialProcess.cpp)
DOCS/SERIAL_PROTOCOL.md describes what goes over the port. In the code:
- `loop()` reads lines (8 KB). No JSON object: dropped and counted. The rest goes into a queue of 16; a
  request that does not fit is refused with `busy` right there.
- `requestTask()` takes one request after the other: `run()`, `reply()`, `Motion::replied(qid)` (the end
  of a motion never overtakes its reply), then it deletes the request.
- A handler that needs a second or more calls `letOthersPass()` between its steps, as the bus scan does: it
  runs what waits, in order, up to a `/can_act` or `/ota_start`. The stack then holds two requests.
- `run()` asks `DeviceRouter::routeCommand(task, doc)` first (main/src/canopen/DeviceRouter.cpp, compiled in
  every build; `nullptr` = not mine), then the `else if` chain, mostly gated by `runtimeConfig.<module>`,
  then refuses with `unknown_task`.
- A handler returns the body of the reply: `cJSON*` (data, `Reply::ok()`, `Reply::refuse(word, message)`), or
  `int` in some older modules (below 0 = `bad_request`). `reply()` adds `qid` and `ok`, takes the body over
  and deletes it. Returning the request itself frees it twice.
- `send()` waits while the queue for `serialout` (32 lines) is full; `event()` never waits: an event that
  finds it full is lost, and the next one carries `lost`.
- While a CAN OTA transfer is active, `loop()` hands every byte to `OtaBinaryReceive::processBytes()`.
- Besides these lines the port carries only ESP log lines at `CORE_DEBUG_LEVEL` (release envs use 0: none).

## Motions (main/src/motor/Motion.cpp)
- `/motor_act`, `/motor_get`, `/home_act`, both scans and the gamepad (`Motion::drive`) all go through it, for
  motors of this board and of the bus alike.
- `MotionRequests` (host-tested) keeps up to 8 open requests with their axes. Each command to an axis gets an
  id (16-254); the axis reports position, status and the id they belong to (`AxisReport` in MotionReport.h:
  the status byte of the CAN frame). A report with that id that says "over" ends the axis; a newer command
  ends it as `replaced`; 3 s without a report as `error`.
- One `end` line per request, when all its axes are over. Ends of commands that nobody waits for (gamepad)
  become the event `position` when the axis stands.
- One scan at a time (`scanStart`/`scanMove`/`scanEnd`); while it runs, every other motion is refused with
  `busy` and a Stop of one of its axes stops the scan.

## Routing (main/src/canopen/RoutingTable.*, DeviceRouter.*)
- Row `RouteEntry{type, logicalId, where, nodeId, subAxis}`; types MOTOR, LASER, LED, GALVO, HOME,
  TMC (DAC, AIN, DIN are declared but not built); at most 64 rows.
- `buildDefault()`: MOTOR/HOME/TMC ids 0-3 (A, X, Y, Z), LASER 0-3 plus channel 4
  (`ROUTE_LASER_4`, `CAN_NODE_LASER_4`), one LED, one GALVO. HOME and TMC follow `ROUTE_MOTOR`
  unless their own `ROUTE_*` is set. Remote node ids: `CAN_ID_MOT_A..Z`, `CAN_NODE_LASER[ch]` with
  `CAN_SUBAXIS_LASER[ch]`, `CAN_ID_LED_0`, `CAN_ID_GALVO_0`.
- "Has a local pin": motor `MOTOR_<x>_STEP >= 0`, laser `LASER_<n> >= 0`, LED `LED_PIN >= 0 &&
  LED_COUNT > 0`, galvo `galvo_cs` neither 0xFF nor 0.
- `/route_set`: `{"task":"/route_set","type":"GALVO","id":0,"where":"REMOTE","nodeId":40,"persist":1}`
  (types MOTOR, LASER, LED, GALVO, HOME, TMC; where LOCAL, REMOTE, OFF).
  `id` 0-63; REMOTE needs `nodeId` 1-127 and `subAxis` 0-3 (default = id); a MOTOR route also sets
  HOME and TMC; `{"task":"/route_set","reset":1}` forgets persisted routes (NVS `UC2routes`).
- Digital I/O, `/gpio_*` and `/i2c_*` are always routed; on a master a `"node"` key sends them to
  that node over SDO (`DeviceRouter.h` comments).
- Bridges (`m5stack_dial`, `UC2_canopen_bridge_ps4_usbhost`, `UC2_canopen_bridge_ptz`) are
  NODE_ROLE=2 nodes that send the same expedited SDOs as the master (main/src/canopen/SdoEmit.h).
  Every node has one SDO server and SDO clients are not arbitrated (review section 1, item 11).

## Runtime config and NVS namespaces
| Namespace | Content | Written by |
|---|---|---|
| `uc2cfg` | module switches, `canRole`, `canNodeId`, `canMotAxis` (config/NVSConfig.cpp) | `/config_set` (reboot to apply), `/can_act` node id, OD 0x250A, LSS reassignment; `/config_reset` clears it and reboots |
| `UC2routes` | persisted routes (canopen/RoutingTable.cpp) | `/route_set` with `"persist":1` |
| `galvo` | scan config, `auto_start`, `x_lut` flag (scanner/GalvoController.cpp) | `/galvo_act` with `save` or `auto_start` |
| `UC2` | motor data such as positions (motor/FocusMotor.cpp, MotorJsonParser.cpp) | motor code |
| `tmc` | TMC settings (motor/FAccelStep.cpp, AccelStep.cpp) | motor code |
| `boot_prefs` | boot flag (main.cpp) | every boot |

`pio run -t upload` keeps NVS. `pio run -t erase` clears it, and so does a merged image written
from 0x0 (web flasher, review section 9, P6).

## Compile-time flags: two layers
- `-D` flags in the env's `build_flags` reach the C preprocessor and, through
  `board_build.cmake_extra_args`, the source selection in main/CMakeLists.txt.
- `#define`s inside `main/config/<env>/PinConfig.h` only reach files that include PinConfig.h.
  Example: `AXIS_CONTROLLER` is defined in the motor-slave PinConfigs while the axis/ sources
  compile under `LINEAR_ENCODER_CONTROLLER`. A flag that exists only in PinConfig.h adds no files.
- The header comment of main/PinConfigDefault.h still describes pre-CANopen flags
  (`CAN_SEND_COMMANDS`, `CAN_RECEIVE_*`, `CAN_HYBRID`); the CANopen code uses `NODE_ROLE`,
  `CAN_CONTROLLER_CANOPEN` and `ROUTE_*` instead.

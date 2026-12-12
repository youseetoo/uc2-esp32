# Architecture

Checked against commit 2d9501ae. Paths are relative to the repo root.

## Boot order (main/main.cpp)
1. `app_main()` sets the serial RX buffer to 8192 and TX to 2048 bytes before
   `Serial.begin(pinConfig.BAUDRATE)` (the RX buffer must hold one 4 KB OTA chunk plus headroom).
2. `nvs_flash_init()`; on `ESP_ERR_NVS_NO_FREE_PAGES` / `ESP_ERR_NVS_NEW_VERSION_FOUND` the NVS
   partition is erased and initialised again.
3. `Config::setup()`, then `NVSConfig::loadConfig()` fills `runtimeConfig` from NVS namespace
   `uc2cfg` (compile-time defaults for missing keys).
4. `setupApp()`, in this order: `SerialProcess::setup()`, `State::setup()` (CAN bus power on), the
   setups that patch `OD_PERSIST_COMM` before the stack starts (`GpioCanSlave::setup`,
   `PtzKeyboard::setup`, `SyncLatch::setupSlave` on motor slaves), `canopenModule.setup()`, the
   module setups (each under its `#ifdef`, most also under `runtimeConfig.<module>`;
   `GalvoController::setup()` only if `runtimeConfig.galvo`), then `RoutingTable::buildDefault()`,
   `applyNvsOverrides()`, `logAll()`, the joystick/PTZ routers, `BuzzerController::setup()`, and the
   line `{'setup':'done'}`.
5. `app_main()` starts task `loop` (`looper()`) pinned to core 1. `looper()` calls
   `esp_task_wdt_init(WDTIMEOUT /*10 s*/, true)` and subscribes itself; each pass: watchdog reset,
   `SerialProcess::loop()`, `DigitalInController::checkEmergencyStop()`, the enabled module `loop()`s,
   `canopenModule.loop()`, `vTaskDelay(1 ms)`.

## Tasks
| Task | Created in | Core | Priority | Job |
|---|---|---|---|---|
| `loop` | main.cpp `app_main` | 1 | `pinConfig.DEFAULT_TASK_PRIORITY` (0) | serial input framing, module loops, pending CAN commands (`CANopenModule::loop`) |
| `serialtask` | `SerialProcess::setup` | any | 0 | runs `jsonProcessor` per queued document; on a master the SDO writes block here |
| `serialout` | `SerialProcess::setup` | the core that ran setup: 0 (`CONFIG_ESP_MAIN_TASK_AFFINITY_CPU0=y` in all `sdkconfig.UC2_canopen_*`) | 1 | writes framed replies; pinned because HWCDC writes from the other core lost data (comment in `SerialProcess::setup`) |
| `TWAI_ctrl` | `CANopenModule::setup` | any | 5 | TWAI driver, 32-frame RX/TX queues, bus-off recovery, node liveness, TPDO2 sniffers on the master |
| `CO_MAIN` | `CANopenModule::setup` | any | 3 | CANopenNode init and communication resets (6000 B stack) |
| `CO_TMR` | `CO_main_task` | any | 4 | every 1 ms: SYNC, RPDO, `syncRpdoToModules()`, `syncModulesToTpdo()`, TPDO |
| `CO_INT` | `CO_main_task` | any | 2 | feeds received frames into CANopenNode |
| `galvo_scanner` | `GalvoController::setup` (slaves) | 0 | `configMAX_PRIORITIES - 2` | busy-wait scan loop, see galvo-scanner.md |

Priorities of the CAN tasks: `#define`s near the top of main/src/canopen/CANopenModule.cpp.
`CONFIG_FREERTOS_HZ=1000` in the sdkconfig files, so `vTaskDelay(1)` is 1 ms.

## Serial protocol (main/src/serial/SerialProcess.cpp)
Input
- One JSON object per line. Bytes before `{` are ignored; braces inside strings do not count; the
  object ends at the matching `}`.
- A newline before the object closes discards it and answers
  `{"error":"Malformed JSON - unterminated object"}`, so pretty-printed JSON never works.
- 8 KB frame buffer (`"Input buffer overflow"`), 2 s timeout for an unfinished frame
  (`"Malformed JSON - frame timeout"`), `"Failed to parse JSON"` for invalid JSON.
- Parsed documents go into a 16-entry queue (dropped when full). `"task":"/x"` runs one command;
  `"tasks":[{...},{...}]` runs each item, repeated `"nTimes"` times.
- While a CAN OTA transfer is active, `SerialProcess::loop()` hands every byte to
  `OtaBinaryReceive::processBytes()`.

Output
- Replies are framed `++\n<json>\n--\n` and go through a 10-entry output queue (dropped after
  100 ms when full).
- Not framed or not valid JSON: `{"task":"/b"}` answers `++{'b':N}--`; boot prints
  `{'setup':'done'}`; `DEBUG:` lines; ESP log lines at `CORE_DEBUG_LEVEL` (release envs use 0).
- Asynchronous lines: `{"qid":N,"state":"done"|"timeout"|"error"}` (QidRegistry),
  `{"steppers":[{...,"isDone":1}]}` when a remote motor stops, `{"gpio":...}` and `{"ptz":...}`
  forwarded from TPDO2 of the GPIO and PTZ nodes.

## Dispatch (SerialProcess::jsonProcessor)
1. `DeviceRouter::routeCommand(task, doc)` (main/src/canopen/DeviceRouter.cpp, compiled in every
   build) returns a reply or `nullptr`.
2. Otherwise the `else if` chain in `jsonProcessor`: can, signal/indicator, buzzer, message, state,
   modules, route, heat, temp, fan, display, qid, config and others under their flags. Most cases
   are gated by `runtimeConfig.<module>`.
3. Otherwise `serialize(-1)` -> `{"qid":-1,"success":-1}` (the request qid is lost).

## Replies
- `act`/`get` return `int` or `cJSON*`. `serialize(int q)` sends `{"qid":q,"success":s}` with s = 1,
  0 or -1 for q > 0, q == 0, q < 0, so a command sent without qid reports `"success":0`.
  `serialize(cJSON*)` sends the object and deletes it. `serialTask` deletes the request; returning
  the request as the reply frees it twice (the `/tmc_get` crash in DOCS/INTERFACE_REVIEW_2026-10.md
  section 1).
- qid echo: copy the request qid into every reply at top level
  (`cJsonTool::getJsonInt(doc, "qid")`). Endpoints that still miss it are listed in the review
  (section 2); the local `GalvoController::act` replies (slave/standalone) carry no qid either, only
  `GalvoController::get` echoes it.
- Completion: `QidRegistry::registerQid(qid, nActions[, timeoutMs])` when the action starts,
  `reportActionDone(qid)` per finished action, `reportActionError(qid)` on failure. 8 slots
  (`QID_REGISTRY_SIZE`), 30 s default timeout (`QID_DEFAULT_TIMEOUT_MS`), main/src/qid/QidRegistry.h.
  `/qid_state`, `/qid_pause`, `/qid_resume` query and control it.
- The review counts several acknowledgement vocabularies (`success` int or bool, `return`, `ok`,
  `status`, `ota_status`); follow the pattern of the endpoint you extend and always add `qid`.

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

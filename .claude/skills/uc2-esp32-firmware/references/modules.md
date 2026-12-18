# Modules, commands, boards

Checked against commit 2d9501ae. Source selection: main/CMakeLists.txt. Endpoint strings:
main/src/serial/Endpoints.h. Dispatch: `DeviceRouter::routeCommand()` (router) or the `else if`
chain in `SerialProcess::jsonProcessor()` (serial).

## Flag -> sources -> endpoints
| CMake flag | Sources (main/src/...) | Endpoints | Dispatch |
|---|---|---|---|
| always | serial/SerialProcess, qid/QidRegistry, state/State, config/ConfigController + NVSConfig, encoder/InterruptController, buzzer/BuzzerController, canopen/DeviceRouter + RoutingTable | `/state_get`, `/state_act`, `/b`, `/modules_get`, `/qid_state`, `/qid_pause`, `/qid_resume`, `/config_get`, `/config_set`, `/config_reset`, `/route_get`, `/route_set`, `/buzzer_act` | serial (`/state_act`: router) |
| `CAN_CONTROLLER_CANOPEN` | canopen/CANopenModule, CanOpenOTA, CanOpenOTAStreaming, OtaBinaryReceive, SyncHook | `/can_act`, `/can_get`, `/ota_start` | serial; `/ota_start` router |
| `MOTOR_CONTROLLER` | motor/FocusMotor, MotorJsonParser, MotorGamePad, SyncLatch; `USE_FASTACCEL` FAccelStep; `USE_ACCELSTEP` AccelStep; `STAGE_SCAN` StageScan, FocusScan, StrobeSweep; `HOME_MOTOR` home/HomeMotor | `/motor_act`, `/motor_get`, `/home_act`, `/home_get` | router |
| `TMC_CONTROLLER` | tmc/TMCController | `/tmc_act`, `/tmc_get` | router |
| `LINEAR_ENCODER_CONTROLLER` | axis/EncoderBackend, AxisCalibration, AxisWatchdog, AxisNotify, EncoderMonitor, AxisController (code under `AXIS_CONTROLLER`, defined in the motor-slave PinConfigs) | axis keys inside `/motor_act` steppers (calibration, mode, reset, `encmonitor`, `enctable`); OD 0x2040-0x204B remotely | router |
| `LASER_CONTROLLER` | laser/LaserController, LaserStrobe, StrobeRoute; PulseOut also with `STAGE_SCAN` | `/laser_act`, `/laser_get` | router |
| `LED_CONTROLLER` | led/LedController, Ws2812Rmt, signal/SignalController | `/ledarr_act`, `/ledarr_get`; `/signal_act`, `/indicator_act`, `/signal_get` | router; serial |
| `GALVO_CONTROLLER` | scanner/GalvoController, HighSpeedScannerCore, DAC_MCP4822, DAC_DAC8563 | `/galvo_act`, `/galvo_get` | router |
| `DIGITAL_IN_CONTROLLER` | digitalin/DigitalInController | `/digitalin_act`, `/digitalin_get` | act serial, get router |
| `DIGITAL_OUT_CONTROLLER` | digitalout/DigitalOutController | `/digitalout_act`, `/digitalout_get` | router |
| `GPIO_CAN_SLAVE_CONTROLLER` | gpio_can/GpioCanSlave, i2c/I2cBridge | `/gpio_act`, `/gpio_get`, `/i2c_act`, `/i2c_get` | router |
| `PTZ_KEYBOARD_CONTROLLER` | ptz/PelcoParser, PtzKeyboard, PtzRouter | `/ptz_act`, `/ptz_get` | router |
| `JOYSTICK_USBHOST_PROVIDER` | joystick/JoystickUsbHost, JoystickRouter | `/joystick_act`, `/joystick_get` | router |
| `DIAL_CONTROLLER` | dial/DialController | - | - |
| `BLUETOOTH` (+ `BTHID`) | bt/BtController (+ HidController, esp_hid_gap.c) | `/bt_scan`, `/bt_connect`, `/bt_disconnect` | serial |
| `DAC_CONTROLLER` | dac/DacController | `/dac_act` | serial |
| `MESSAGE_CONTROLLER` | message/MessageController | `/message_act`, `/message_get` | serial |
| `HEAT_CONTROLLER` | heat/DS18b20Controller, HeatController | `/heat_act`, `/heat_get`, `/ds18b20_act`, `/ds18b20_get` | serial |
| `TMP102_CONTROLLER`, `FAN_CONTROLLER` | tmp102/Tmp102Controller, fan/FanController | `/temp_get`, `/temp_act`, `/fan_act`, `/fan_get` | serial |
| `THERMAL_CONTROLLER` | thermal/ThermalController | `/temp_get`, `/temp_act` (LED slave) | serial |
| `DISPLAY_CONTROLLER` | display/DisplayController | `/display_act`, `/display_get` | serial |
| `LEDPANEL_CONTROLLER` | ledpanel/LedPanel (logic in PanelLogic.h, host-tested) | `/display_act`, `/display_get` with the panel keys (DOCS/LED_PANEL_DISPLAY.md); not together with `DISPLAY_CONTROLLER` (`#error`) | serial; a master forwards both with `"node"` (router, OD 0x2A00/0x2A01) |
| `USE_TCA9535`, `I2C_MASTER`, `I2C_SLAVE_DIAL` | i2c/tca_controller, i2c_master, i2c_slave_dial | - | - |
| `ANALOG_IN_CONTROLLER`, `ANALOG_JOYSTICK`, `PID_CONTROLLER`, `SCANNER_CONTROLLER` | analogin/, pid/, scanner/ScannerController | | no env sets these |

Not compiled at all (not listed in CMakeLists.txt): analogout/, image/, serial/SerialProtocol.cpp
(MessagePack framing), i2c/tca9535.cpp. Declared but never dispatched (review section 2):
`/motor_setcalibration`, `/config_act`, `/dac_get`, `/encoder_*`, `/linearencoder_*`,
`/readanalogin_*`, `/bt_remove`, `/bt_paireddevices`, `/resetnv`.

## Module pattern
- A folder `main/src/<name>/` with a static class or namespace: `setup()`, `loop()`,
  `act(cJSON*)`, `get(cJSON*)`. `act`/`get` return a new `cJSON*` (serialized and deleted by the
  caller) or an `int` qid (becomes `{"qid":q,"success":s}`).
- Called from main.cpp: setup in `setupApp()`, loop in `looper()` followed by `vTaskDelay(1)`, both
  under `#ifdef <FLAG>` and usually `if (runtimeConfig.<module>)`.
- JSON helpers: `cJsonTool::getJsonInt(doc, "key", default)` (main/cJsonTool.h) reads numbers only
  (`true` reads as the default). `cJSON_GetObjectItem()` is case-insensitive,
  `cJSON_GetObjectItemCaseSensitive()` is not; the code uses both.

## Add a local JSON command
1. Endpoint string in Endpoints.h, inside the module's `#ifdef` when it only exists with the module:
   `__attribute__ ((unused)) static const char* foo_act_endpoint = "/foo_act";`
2. Handler: parse the request, build a new reply object, copy `"qid"` into it (error replies too).
   For work that finishes later: `QidRegistry::registerQid(qid, n)` now, `reportActionDone(qid)` later.
3. Dispatch: in `SerialProcess::jsonProcessor()`, under `#ifdef FOO_CONTROLLER`, add
   `else if (runtimeConfig.foo && strcmp(task, foo_act_endpoint) == 0) serialize(FooController::act(jsonDocument));`
   before the final `else`.
4. Try it over the board's USB serial (ask first if it drives hardware).

## Add a routed command (the device can sit on a slave)
1. Endpoint string as above; in `DeviceRouter::routeCommand()` add
   `if (strcmp(task, foo_act_endpoint) == 0) return handleFooAct(doc);` under the module flag and
   declare the handler in DeviceRouter.h.
2. `handleFooAct()`: read `qid`; `route = UC2::RoutingTable::find(UC2::RouteEntry::<TYPE>, id)`;
   no route or OFF -> error reply with qid; LOCAL -> `FooController::act(doc)`; REMOTE (inside
   `#ifdef CAN_CONTROLLER_CANOPEN`) -> SDO writes to `route->nodeId`, sub-index from
   `route->subAxis`, parameters first and the command word last; reply with qid.
3. A new device type also needs: a `RouteEntry::Type`, a `ROUTE_*` field (default -1) in
   main/PinConfigDefault.h, rows in `RoutingTable::buildDefault()`, a default node in
   `resolveDefaultNodeId()` (plus a `CAN_ID_*` constant), and the type name in the `/route_set`
   parser in SerialProcess.cpp.
4. OD entries and the slave side (`syncRpdoToModules_slave()`): canopen.md.
5. The master build must define the module flag too, or the router case is not compiled
   (`UC2_canopen_master` sets `-DGALVO_CONTROLLER=1` without galvo hardware). Keep the module away
   from hardware on the master: `#if defined(CAN_CONTROLLER_CANOPEN) && (NODE_ROLE == 1)` early
   return, as in `GalvoController::setup()`.

## Add a module
1. `main/src/foo/FooController.h/.cpp`.
2. main/CMakeLists.txt: `OPTION(FOO_CONTROLLER "FOO_CONTROLLER" OFF)` and
   `if(FOO_CONTROLLER EQUAL 1) list(APPEND srcs ${mainsrc}src/foo/FooController.cpp) endif()`.
3. platformio.ini: `-DFOO_CONTROLLER=1` in the env's `build_flags` (the env's
   `board_build.cmake_extra_args` must expand `${env:<env>.build_flags}`).
4. main.cpp: include, setup, loop. Setups that patch `OD_PERSIST_COMM` run before
   `canopenModule.setup()`. `loop()` shares the `loop` task (10 s watchdog, serial parsing) with
   everything else: no long blocking calls.
5. Optional: runtime switch (RuntimeConfig.h field; `DEFAULT_FOO`, load, save, `toJson`, `fromJson`
   in NVSConfig.cpp), `/modules_get` entry in `State::getModules()`, pins in the `PinConfig` struct
   of main/PinConfigDefault.h (default `disabled`) overridden per board.
6. Own FreeRTOS task: choose the core on purpose (core 1 runs `loop`; on galvo slaves core 0 carries
   the scanner at high priority) and subscribe it to the TWDT only if it feeds it.

## Add a board or env
1. Copy the closest `main/config/<similar>/PinConfig.h` to `main/config/<NewEnv>/PinConfig.h`;
   rename the struct and `pindefName`, keep `#include "PinConfigDefault.h"` and the final
   `const <NewEnv> pinConfig;`. Override pins, `BAUDRATE`, `CAN_TX`, `CAN_RX`, `CAN_ID_CURRENT`,
   `ROUTE_*`.
2. platformio.ini `[env:<NewEnv>]`: extend `UC2_canopen_xiao_base` (XIAO CAN node) or `esp32dev`
   (classic ESP32); add `-DNODE_ROLE=<1|2>` and the controller flags; set
   `board_build.cmake_extra_args` to `-DCONFIG=<NewEnv>`, the two ccache launcher lines and
   `${env:<NewEnv>.build_flags}` (copy `[env:UC2_canopen_slave_laser]`). Add `_release`
   (`-DCORE_DEBUG_LEVEL=0`) and `_debug` variants that extend it.
3. The env name minus `_debug`/`_release`/`_hr` must equal the config folder name.
4. Build each new env once and commit its `sdkconfig.<env>` files with the change.
5. CI: add release envs to the matrix in build-and-release.yaml; build-frame.yaml picks
   `UC2_canopen_*_release` by regex.
6. Node id: pick a free id that fits the table in canopen.md; a new device class gets a `CAN_ID_*`
   constant in PinConfigDefault.h.

## JSON examples (from code comments; ask before sending anything that moves or lights)
```
{"task":"/state_get"}
{"task":"/modules_get"}
{"task":"/motor_act","motor":{"steppers":[{"stepperid":1,"position":1000,"speed":5000,"isabs":0}]},"qid":5}
{"task":"/motor_act","motor":{"steppers":[{"stepperid":1,"isstop":1}]},"qid":6}
{"task":"/home_act","home":{"steppers":[{"stepperid":1,"timeout":20000,"speed":20000,"direction":-1,"endstoppolarity":0}]},"qid":7}
{"task":"/laser_act","LASERid":1,"LASERval":1000,"qid":8}
{"task":"/ledarr_act","qid":17,"led":{"action":"status","status":"idle"}}      (LEDs of this board only)
{"task":"/ledarr_act","qid":18,"led":{"action":"fill","r":80,"g":80,"b":80}}   (the lamp)
{"task":"/ledarr_act","qid":19,"node":31,"led":{"action":"off"}}               (the LED board at node 31)
{"task":"/galvo_act","stop":true,"qid":9}
{"task":"/can_get"}
{"task":"/can_act","scan":true}
{"task":"/route_get"}
{"task":"/config_get"}
{"task":"/state_act","state":"restart","nodeId":11}
```
`stepperid`: 0 = A, 1 = X, 2 = Y, 3 = Z. Check key names in the parsing code and main/JsonKeys.h,
not in example comments: the `/home_act` examples in HomeMotor.cpp use `home_timeout`,
`home_speed`, ..., but the router reads `key_home_timeout` = `"timeout"`, `key_home_speed` =
`"speed"`; `/motor_act` reads `"acceleration"` in DeviceRouter.cpp while `key_acceleration` is
`"accel"` (review section 2). `/config_set` changes apply after a reboot; `/config_reset` clears
`uc2cfg` and reboots.

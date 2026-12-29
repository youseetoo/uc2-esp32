# CANopen

Checked against commit 2d9501ae; motor objects, PDOs and OTA after the change to serial protocol 3.
Main files: main/src/canopen/CANopenModule.cpp (stack, SDO,
sync), main/src/canopen/DeviceRouter.cpp (master side of each command), lib/uc2_od/OD.c + OD.h
(object dictionary), tools/canopen/ (registry and generator).

## Stack
- `lib/ESP32_CanOpenNode`: CANopenNode v4 for the ESP32 TWAI. Its `library.json` excludes its own
  trainer `src/OD.c` (`"-<OD.c>"`); stack options in `src/CO_driver_target.h` (SDO client with
  segmented + block transfer, 1024 B buffers). Changed here, keep it when the library is replaced:
  `301/CO_SDOclient.c` counts the bytes of a repeated part once, so an update survives a lost frame.
- `lib/uc2_od`: the OD of every CANopen build (master and slaves link the same table). Both libs
  are pulled with `symlink://lib/uc2_od` and `symlink://lib/ESP32_CanOpenNode` in `lib_deps`
  (`lib_ldf_mode = deep+`).
- Bus: TWAI at 500 kbit/s (`TWAI_TIMING_CONFIG_500KBITS`, accept-all filter). The CAN pins come
  from the board PinConfig (`CAN_TX`, `CAN_RX`); master GPIO17/18, motor slave GPIO3/2, galvo slave
  GPIO5/44, LED slave GPIO5/6, laser slave GPIO4/9.
- NMT: `NMT_CONTROL = CO_NMT_STARTUP_TO_OPERATIONAL`; every node starts itself, there is no NMT
  master, and nodes are not demoted on CAN errors (comment above the define explains why).
- Heartbeat producer 1000 ms (`x1017` in OD.c); SDO server and client timeouts 5000 ms (needed for
  OTA block transfers).
- Liveness: `TWAI_ctrl` stamps `s_nodeLastSeenMs[node]` on any frame from a node.
  `isNodeReachable()` = heard within 5 s, and the bus is not silent (errors in the last second and no
  frame through since). `writeSDO()` and `readSDO()` only skip nodes never heard from
  (`canReachForSDO()`), and all of them while the bus is silent; they mark a node absent again when a
  transfer got no answer at all. A node that booted before the master is reachable after its
  next heartbeat.
- Identity in OD.c: vendor 0x1234, product 1 (the registry and EDS say 0x55C2 / 0x00010001).

## Node IDs (what the firmware uses)
| Node | Device | Source |
|---|---|---|
| 1 | master (`CAN_ID_CENTRAL_NODE`); also `UC2_canopen_standalone_v4` | PinConfigDefault.h, UC2_canopen_master/PinConfig.h |
| 5 | DS4 USB-host bridge | UC2_canopen_bridge_ps4_usbhost/PinConfig.h |
| 10, 11, 12, 13 | motor A, X, Y, Z (`CAN_ID_MOT_A..Z`); B-G = 14-19 | PinConfigDefault.h |
| 20-24 | laser channels (`CAN_ID_LASER_0..4`); the master routes lasers 0-3 to node 0x14 (20) with sub-axes 0-3 | PinConfigDefault.h, UC2_canopen_master/PinConfig.h |
| 30 | LED / illumination board (`CAN_ID_LED_0`), also laser channel 4 (`CAN_NODE_LASER_4`) | PinConfigDefault.h |
| 31 | second LED board (`CAN_ID_LED_1`): the GPIO board with a NeoPixel strip on GPIO 1 (`UC2_canopen_slave_gpio_led`). The master has no route to it; LED commands name it, see below | PinConfigDefault.h |
| 40 | galvo (`CAN_ID_GALVO_0`) | PinConfigDefault.h |
| 60 | GPIO / E-stop / collision (`CAN_ID_GPIO_0`) | PinConfigDefault.h |
| 61 | PTZ keyboard bridge | UC2_canopen_bridge_ptz/PinConfig.h |
| 62 | M5Stack Dial | m5stack_dial/PinConfig.h |

- Effective id at boot: NVS `uc2cfg`/`canNodeId`, else `NVSConfig::defaultNodeId()`: the axis a motor
  image was built for, or the board's `CAN_ID_CURRENT`. LSS can reassign it on a conflict and saves the result.
- `UC2_canopen_slave_motor` is node 11 unless built with `UC2_CAN_AXIS=<A|X|Y|Z>` in the
  environment (tools/fw_version.py). `waveshare_esp32s3_7inchScreen` is
  also 11.
- Change an id: on the node itself `{"task":"/can_act","nodeId":12}` (saves to NVS, communication
  reset, no reboot); from the master `{"task":"/can_act","setRemoteNodeId":12,"target":11}`
  (optional `"expectMac"`) or `{"task":"/can_act","setRemoteNodeId":12,"byMac":"AA:BB:CC:DD:EE:FF"}`,
  which write OD 0x250A on the target.
- The `node_ids` table in tools/canopen/uc2_canopen_registry.yaml (and the generated
  UC2_CANopen_Parameters.md / `UC2_NODE` constants) uses another scheme (motor A 14, LED 20,
  galvo 30) and is not used by the firmware.

### Several LED boards on one bus
- `/ledarr_act` goes to the lamp (`ROUTE_LED`, node 30) unless it names another board:
  `{"task":"/ledarr_act","qid":5,"node":31,"led":{"action":"fill","r":80,"g":80,"b":80}}`. Works with
  any node that runs an LED image. Only the master forwards; a slave runs the command itself.
- `"ok":1`: the node took every SDO write. Refused with `unreachable` when it did not answer, with
  `bad_request` for an action that does not exist over CAN (`"status"`).
- `LED_MAX_BRIGHTNESS` (PinConfig, default 255) scales every command down to what the supply of the
  strip carries: 255 in a command is the brightest the board allows.

## OD map (manufacturer area, `UC2_OD::` names in main/src/canopen/UC2_OD_Indices.h)
| Range | Content |
|---|---|
| 0x2000-0x200F | motor: target 0x2000, actual 0x2001, speed 0x2002, command word 0x2003, status 0x2004, enable 0x2005, accel 0x2006, absolute 0x2007 (written as 1, the only form left), forever 0x200B, sync latch 0x200C-0x200E, id of the command that follows 0x200F (sub-index = axis + 1) |
| 0x2010-0x2017 | homing (command 0x2010); 0x2017: id of the command that actual 0x2001 and status 0x2004 belong to |
| 0x2020-0x2026 | TMC settings; 0x2030-0x2032 hard limits (command, enabled, polarity); 0x2040-0x204B axis closed loop |
| 0x2100-0x210A | laser PWM 0x2100, strobe 0x2107-0x210A |
| 0x2200-0x2221 | LED: mode (0 off, 1 fill, 2-5 left/right/top/bottom half, 8 pixels set through 0x2210-0x2212), brightness, colour, pixel data 0x2210 (DOMAIN), single pixel 0x2211, shape 0x2212, pattern 0x2220/0x2221 |
| 0x2300-0x2354 | digital in 0x2300, digital out command 0x2301, analog 0x2310, collision 0x2330-0x2334, I2C bridge 0x2350-0x2354 |
| 0x2500-0x250B | system: fw version 0x2500, image name 0x2501, uptime 0x2503, heap 0x2504, reboot 0x2507, build time 0x2508, MAC 0x2509, commanded node id 0x250A, protocol number 0x250B |
| 0x2600-0x2610 | galvo, see galvo-scanner.md |
| 0x2F00-0x2F05 | OTA: data 0x2F00 (DOMAIN), size 0x2F01, CRC32 0x2F02, status 0x2F03, bytes 0x2F04, error 0x2F05 |

The registry and `UC2_OD_Indices.h` also name objects that OD.c does not have (for example 0x2104,
0x2302, 0x2400, 0x2502, 0x2506, 0x2700). Before using a constant, check that its row exists in
`ODList[]`; an SDO to a missing object aborts with 0x06020000. DOCS/INTERFACE_REVIEW_2026-10.md
section 3 lists further differences between registry/EDS and OD.c (types, bit meanings).

## Command words ("doorbells")
- Pattern: the master writes the parameter objects by SDO, then the command word; the slave's
  `syncRpdoToModules_slave()` (CO_tmr_task, 1 ms) acts on a non-zero word and writes 0 back.
  0 is the idle state and must never be a command (the old galvo "stop = 0" stopped every scan one
  cycle after it started; comment in scanner/GalvoController.h).
- Motor 0x2003 (u8): bit k = move axis k with 0x2000/0x2002/0x2006/0x2007/0x200B of sub k+1, bit
  k+4 = stop axis k. The slave keeps the newest command per axis in `s_motorCmds[]`, homing (0x2010) too;
  `CANopenModule::loop()` starts it in the main loop. The id in 0x200F goes out before the command
  word (master: `Motion.cpp`); 0 = a command of a bridge board, whose end nobody waits for.
- Galvo 0x2602 (u8): `GalvoCommandWord` (scanner/GalvoController.h).
- Reboot 0x2507: 1 -> the slave restarts after 200 ms (`{"task":"/can_act","restart":<node>}` or
  `{"task":"/state_act","state":"restart","nodeId":<node>}`; `"restart":0` reboots the master).
- Commanded node id 0x250A: the slave saves the id and resets communication about 250 ms later, so
  the SDO answer still goes out on the old id.
- Things that touch peripherals from CO_tmr_task are posted as `Pending*Cmd` (single writer,
  `pending = true` written last) and executed by `CANopenModule::loop()`; follow that pattern for
  work that is slow or not task-safe. The galvo commands are executed directly in CO_tmr_task.

## SDO and PDO
- Master helpers (CANopenModule.h): `writeSDO_u8/u16/u32/i32(node, index, sub, value, timeoutMs = 250)`,
  `writeSDO()`, `readSDO()` (100 ms), `writeSDODomain()` (segmented/block), streaming
  `sdoDownloadBegin/Chunk/End/Abort` (OTA). All share one SDO client guarded by `s_sdoMutex`
  (200 ms wait). They block the caller; on the master that is the task `requests`, so a slow or missing
  node delays the following serial commands.
- A write that is not confirmed is an error for the host (`unreachable`), although the slave may have
  taken it all the same.
- Generic SDO bridge for hosts: `{"task":"/can_act","sdo":{"node":40,"index":9731,"sub":0,"op":"r","type":"u8"}}`
  (index and value are decimal on the wire, 9731 = 0x2603; `op` "w" with `"value"`; types u8, u16,
  u32, i32).
- PDOs (OD.c): RPDO1-4 on COB 0x18A-0x18D (TPDO1 of nodes 10-13), mapped to sub 1-4 of
  0x2001/0x2004/0x2017; the master reads them in `syncRpdoToModules_master()`. `CO_main_task` switches
  them off on slaves, which publish their own values in the same slots. TPDO1 = 0x180+node
  (motor position, status, command id; on every change, 10 ms inhibit, and at least once a second, which is
  how the master notices a dead motor board). The bits of the status: `AxisReport` in motor/MotionReport.h.
  TPDO2 (GPIO
  and PTZ nodes, enabled at boot by `GpioCanSlave::setup` / `PtzKeyboard::setup`), TPDO3 (strobed
  sweep latch on motor slaves, `SyncLatch::setupSlave`). Multi-axis satellites
  (`CAN_MULTI_AXIS_SLAVE`) send one raw status frame per axis on 0x480+node. To enable a PDO on one
  node type, patch `OD_PERSIST_COMM` before `canopenModule.setup()` like those three setups do.
- Motor slaves emit axis-fault EMCY (`CANopenModule::emitAxisEmcy`); the master turns it into the
  event `axis`.

## Adding an OD entry, in full
1. `lib/uc2_od/OD.h`: add the RAM field to `OD_RAM_t` (index order; arrays as `int32_t xIIII_name[N]`,
   like `int32_t x2600_galvo_target_position[2]`).
   An `OD_<NAME>` macro at the end of the file is optional.
2. `lib/uc2_od/OD.c`:
   - optional initial value in `OD_RAM = {...}` (default 0);
   - a member in the `ODObjs_t` typedef: `OD_obj_var_t o_XXXX_name;` or `OD_obj_array_t`;
   - its descriptor in `ODObjs`. VAR, as for 0x2602:
     `.o_2602_galvo_command_word = { .dataOrig = &OD_RAM.x2602_galvo_command_word, .attribute = ODA_SDO_RW | ODA_RPDO, .dataLength = 1 },`
     multi-byte numbers add `ODA_MB` (0x2604). Arrays use the helpers `_ARR2_I32`, `_ARR4_I32`,
     `_ARR4_U32`, `_ARR4_U16`, `_ARR4_U8`, or spell out `.dataOrig0 = &sub0_N, .dataOrig = &OD_RAM.f[0],
     .attribute0 = ODA_SDO_R, .attribute = ... | ODA_MB, .dataElementLength = 4,
     .dataElementSizeof = sizeof(int32_t)` with a `static uint8_t sub0_N = N;` at the top. DOMAIN
     entries have `.dataOrig = NULL, .dataLength = 0` and get a write callback at run time with
     `OD_find()` + `OD_extension_init()` in `CO_main_task` (see `onGalvoPointsWrite`, CanOpenOTA.cpp);
   - a row in `ODList[]` at its sorted position: `{0x2602, 0x01, ODT_VAR, &ODObjs.o_2602_..., NULL},`
     (sub-entry count 1 for VAR, N+1 for an array of N, e.g. `{0x2600, 0x03, ODT_ARR, ...}`).
     `OD_find()` is a binary search: an unsorted row is not found. The `OD_ENTRY_Hxxxx` macros in
     OD.h index `ODList[]` by position for 0x1000-0x1A03; a row inserted before 0x1A03 shifts them.
3. Mirror the entry in `tools/canopen/uc2_canopen_registry.yaml` (index, name, type, access,
   sub_indices, default, description, `pdo:` or `sdo_only: true`).
4. `python -X utf8 tools/canopen/regenerate_all.py` (`-X utf8` on Windows: under cp1252 the script
   crashes on a print after writing a mangled EDS and an empty `UC2_OD_Indices.h`; restore them with
   `git checkout -- <file>` and rerun). Run it without arguments: the output paths are derived
   from the script location, and with an argument the script fails (`script_dir` is only set in the
   no-argument branch of `main()`). Needs PyYAML. Writes the EDS, `UC2_OD_Indices.h`,
   `PYTHON/uc2_canopen/uc2_indices.py` and `UC2_CANopen_Parameters.md`. `make canopen-regen`
   (Makefile) runs the same script. tools/canopen/canopen_targets.py registers a PlatformIO target
   `canopen-regen` in envs that inherit `extra_scripts` from `[env:esp32_framework]`; the XIAO envs
   do not, because `[env:UC2_3_Xiao]` overrides `extra_scripts`.
5. Use it: master side in DeviceRouter (`CANopenModule::writeSDO_*(node, UC2_OD::NAME, sub, v)`,
   command word last); slave side in `CANopenModule::syncRpdoToModules_slave()` (read
   `OD_RAM.x<index>_<name>`, clear command words), and `syncModulesToTpdo()` for values the slave
   reports.
6. Commit OD.c, OD.h, the YAML and the four generated files together:
   `.github/workflows/canopen-registry-check.yml` regenerates and fails on `git diff`.
7. Every node needs the new OD: an old slave answers 0x06020000 for the new object. Keep old
   encodings working or plan to reflash all nodes.

## OTA over CAN
- Slave receiver: CanOpenOTA.cpp, OD extension on 0x2F00 -> `esp_ota_write()` per segment; size
  0x2F01 starts the update, CRC32 0x2F02 is checked at the end, then the boot partition is switched
  and the node reboots. Status 0x2F03: 0 idle, 1 receiving, 2 verifying, 3 complete, 0xFF error
  (tools/canopen/uc2_ota_can.py). During OTA the slave skips motor sync and TPDO updates.
- Probation (CanOpenOTA.cpp): the new image stays when it has been on the bus for 10 s. A board that is not on
  the bus 30 s after a start, or has started more than 3 times without that, goes back to the image before.
- Master sender: `{"task":"/ota_start","ota":{"nodeId":11,"size":N,"crc32":"0x..."}}`, then raw
  bytes on serial in 4 KB chunks, streamed by OtaBinaryReceive.cpp into an SDO download of 0x2F00
  (no full-image buffer). The master looks at the first block before it sends anything: an image of another
  role or axis than the node reports (0x2501) ends the update with `wrong_image` (OtaImage.h); one that
  carries no name (built before that check) goes through. A master and nodes of different protocol
  numbers can still do this. Client: tools/ota/canopen_ota_serial.py (`--baud` defaults to 115200;
  the master runs 921600) or UC2-REST `uc2rest/canota.py` (`start_can_streaming_ota`).
- Direct from a PC: tools/canopen/uc2_ota_can.py with python-canopen; `--waveshare` uses
  tools/canopen/waveshare_bus.py (Waveshare USB-CAN-A, 2 Mbaud serial), otherwise python-can
  (`--interface`, default `slcan`, `--channel`, `--bitrate` 500000).
- Build flags: `CANOPEN_OTA_NO_RECEIVER` (set in `UC2_canopen_master*` and
  `UC2_canopen_standalone_v4*`) drops the slave receiver; `CANOPEN_OTA_NO_SENDER` (set only in
  `UC2_canopen_standalone_v4*`) drops `/ota_start`. Use the master (`UC2_canopen_master*`) as sender.
- Image: the app-only `.pio/build/<env>/firmware.bin`, not a merged image; it must fit an OTA slot
  of `custom_partition_esp32s3.csv` (0x140000 bytes). The classic ESP32 table `custom_partition.csv`
  has only a factory app, so the master is flashed over USB.

## Debugging the bus
- On any node: `{"task":"/can_get"}` -> `nodeId`, `canRole`, NMT state, TWAI counters
  (`busOffCount` is the bus error count, review section 3).
- On the master: `{"task":"/can_act","scan":true}` lists seen nodes with `fwVersion`, `fwImage`,
  `build`, `mac` (read from 0x2500/0x2501/0x2508/0x2509); add `"probeRange":true` (`"from"`, `"to"`)
  to probe ids that have not been seen.
- `can_sniffer/`: separate PlatformIO project (`cd can_sniffer && pio run -t upload`), listen-only
  TWAI sniffer at 500 kbit/s on GPIO17/18 by default that decodes SDO, NMT, EMCY and PDO frames.
- Boot log: `NVSConfig` prints `canRole`/`canNodeId`, `RoutingTable::logAll()` prints every route.
- Several SDO clients (master, bridges, a Pi running python-canopen) share each node's single SDO
  server without arbitration (review section 1, item 11).

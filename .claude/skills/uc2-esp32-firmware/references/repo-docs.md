# Documents in the repo: what to trust

Checked against commit 2d9501ae. The code is the reference; these notes say where a document
still matches it.

## Mostly current
| Document | Use | Known gaps |
|---|---|---|
| DOCS/SERIAL_PROTOCOL.md | the serial protocol (number 3): lines, replies, ends, events, motion, scans. Part of the interface: it changes with the code | parameters of scans, encoder and lights are described in the headers it names |
| DOCS/INTERFACE_REVIEW_2026-10.md | review of the serial and CANopen interface (Oct 2026): crashes, registry vs OD.c, node-id schemes, release pipeline | written before serial protocol 3: what it says of replies, qids and acknowledgements is settled. Re-check every item in the code |
| DOCUMENTATION/ROUTING_SYSTEM.md | `ROUTE_*` values, `resolveRoute()` logic | |
| DOCUMENTATION/UC2_CANopen_Parameters.md, openUC2_satellite.eds | generated from the registry YAML | profile, not the compiled OD: lists objects that OD.c lacks; node-id table and identity differ from the firmware; header says `python tools/regenerate_all.py` (real path tools/canopen/) |
| tools/README.md | generator workflow, CANopenEditor role | claims OD.h/OD.c are generated and must not be edited; regenerate_all.py says the opposite (hand-maintained) |
| DOCS/GALVO_FLIM_TIMING_REVIEW.md | galvo trigger and timing findings, implementation status | |
| DOCS/CANopen_Network_Architecture.md | topology (master vs Pi on the same bus), StageScan vs sequential timing | says 1 Mbit/s and NMT master; the code runs 500 kbit/s and has no NMT master |
| DOCS/PTZ_KEYBOARD_BRIDGE.md, DOCS/PS4_USB_CANOPEN_BRIDGE_PLAN.md | bridge nodes | |
| uc2_axis_closedloop_design_v2.md | design of main/src/axis/ | |
| TODOS.md | open work packages | from before serial protocol 3 |
| FLASH_SEEED_XIAO_ESP32S3.md | build, merge, erase, flash steps for a XIAO | env `seeed_xiao_esp32s3_can_slave_motor` no longer exists (use `UC2_canopen_slave_motor_release`); writes `boot_app0` at 0xe000 while custom_partition_esp32s3.csv has otadata at 0xd000; uses dio/40m while CI keeps the compiled header |

## Stale or historical (do not follow without checking)
| Document | Why |
|---|---|
| UC2-ESP-Firmware-v2-Upgrade-Plan.md | April 2026 plan: "CANopen-lite", COBS + MessagePack framing, ACK/DONE replies; the code uses CANopenNode and one JSON object per line (DOCS/SERIAL_PROTOCOL.md) |
| REVIEW_OTA_CANOPEN.md | audit before the OTA rewrite; the files it reviews (main/src/can/) are gone |
| main/src/scanner/SCANNER_MIGRATION.md | 2025: says the scanner runs on core 1 at maximum priority outside the watchdog and talks the old `can_controller` protocol; now core 0, `configMAX_PRIORITIES - 2`, TWDT-subscribed, CANopen SDO |
| DOCS/OTA_VIA_CAN_README.md, update_all_slaves.sh | WiFi ArduinoOTA started by `/can_act` with `"ota"` (no handler in CANopenModule::act), env names that no longer exist, script path `PYTHON/ota_update_via_can.py` (the file is tools/PYTHON/ota_update_via_can.py) |
| DOCS/RestApi.md, DOCS/SerialAPI.md, DOCS/README.md, main/json_api*.txt, main/docs.txt | old endpoints (`/motor_set`, `/ledarr_set`, `/modules_set`), old keys and baud rates (review section 8) |
| cheatsheet.txt | personal command scratchpad; mixes current and removed commands |
| uc2_canopen_flow.html | old node scheme and baud rate (review section 8) |
| DOCS/claude_code_tasks_*.md, DOCS/chat_can_ota.md, DOCS/ota_bug_analysis.md | past task plans and logs |
| DOCUMENTATION/ESP32_MESSAGEPACK_INTEGRATION.md | the MessagePack code was removed |
| DOCUMENTATION/openUC2_satellite_new.eds, DOCUMENTATION/create_eds.py, tools/PYTHON/ | older EDS and pre-CANopen tools |
| comments | header comment of main/PinConfigDefault.h (pre-CANopen CAN flags); "node-id 25" for the LED slave and "30+" for the galvo slave in platformio.ini (firmware: 30 and 40); `[env:UC2_canopen_bridge_ps4_usbhost]` says CAN GPIO3/2 (PinConfig: GPIO13/14); RPDO comment in OD.c says slaves keep RPDOs disabled (COB-IDs are valid on every node); comments at `canReachForSDO()` / `writeSDO()` say slaves send no periodic heartbeat (OD.c sets 1000 ms and `CANopenModule::setup()` relies on it) |

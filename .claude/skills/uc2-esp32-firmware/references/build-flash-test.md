# Build, flash, test

Checked against commit 2d9501ae; the tools for a whole FRAME and the tests later. Ask the user before any upload, erase, OTA or command sent to a
connected board.

## Toolchain
- PlatformIO Core 6.2.0, the version the workflows install; it also runs on a Raspberry Pi 5 (64 bit).
  Libraries are pinned in platformio.ini. If `pio` is not on PATH use the PlatformIO venv:
  `~/.platformio/penv/Scripts/pio.exe` (Windows) or `~/.platformio/penv/bin/pio` (macOS/Linux).
- `[env:esp32_framework]`: platform-espressif32 git tag v6.3.2 + arduino-esp32 2.0.15, frameworks
  `espidf, arduino`, `monitor_filters = esp32_exception_decoder`, pre-scripts `copy_PinConfig.py` and
  `tools/fw_version.py`, plus `tools/canopen/canopen_targets.py`.
- `[env:UC2_3_Xiao]` (base of all XIAO envs): `espressif32@6.9.0`, board `seeed_xiao_esp32s3`, QIO,
  `custom_partition_esp32s3.csv`, native USB (`ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`),
  `upload_flags = --no-stub`, `upload_speed = 115200` (comment: the esptool stub hangs on the
  USB-Serial/JTAG after a DTR/RTS reset; the baud is ignored on USB).
- Keep the platform pins: the comments in platformio.ini say the unpinned platform moved to
  ESP-IDF 5.5 / Arduino 3, which the arduino-esp32 2.0.x component cannot build with.
- Most envs pass `-DCMAKE_C_COMPILER_LAUNCHER=ccache` / `-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` in
  `board_build.cmake_extra_args`; `[platformio] build_cache_dir = ~/.pio/build_cache`. Without
  ccache on PATH those builds fail at the first compile (`pio run` has no option override): install
  ccache or put a pass-through `ccache` executable on PATH for the build (one that runs its
  arguments unchanged, e.g. a few lines of C# compiled with the .NET Framework `csc.exe`).

## Envs per board (grep -n '^\[env:' platformio.ini)
| Board / role | Envs | NODE_ROLE | Notes |
|---|---|---|---|
| CAN HAT master, classic ESP32 | `UC2_canopen_master`, `_release`, `_debug` | 1 | node 1, serial 921600, CAN GPIO17/18, all motors/lasers/galvo routed REMOTE, OLED, PS4 BT, no OTA receiver |
| UC2 v4 board with CAN, classic ESP32 | `UC2_canopen_standalone_v4_release`, `_debug` | 1 | local motors + CAN; `_default` is only the base (no config folder, no cmake args) |
| XIAO motor slave (FastAccelStepper) | `UC2_canopen_slave_motor`, `_release`, `_debug` | 2 | TMC, encoder, closed loop; node 11 unless `UC2_CAN_AXIS` is set |
| XIAO motor slave (AccelStepper) | `UC2_canopen_slave_accelmotor`, `_release`, `_debug` | 2 | |
| XIAO laser slave | `UC2_canopen_slave_laser`, `_release`, `_debug` | 2 | node 20 |
| XIAO LED / illumination slave | `UC2_canopen_slave_led`, `_release`, `_debug` | 2 | LED + laser + NTC thermal; node 30 |
| XIAO galvo slave, MCP4822 | `UC2_canopen_slave_galvo`, `_release`, `_debug` | 2 | node 40 |
| XIAO galvo slave, DAC8563 board | `UC2_canopen_slave_galvo_hr` | 2 | galvo `_release` + `-DGALVO_DAC_DAC8563=1` |
| XIAO GPIO / E-stop / collision | `UC2_canopen_slave_gpio`, `_release`, `_debug` | 2 | node 60 |
| XIAO GPIO board with a NeoPixel strip | `UC2_canopen_slave_gpio_led`, `_release`, `_debug` | 2 | node 31; as the GPIO image, but GPIO 1 drives the strip (41 x WS2812B) instead of output 1. A board that ran another image keeps its stored node id and module switches: `{"task":"/config_reset"}` over USB after flashing |
| Adafruit Matrix Portal S3 + HUB75 LED panel (64 x 32) | `UC2_canopen_slave_ledpanel`, `_release`, `_debug` | 2 | node 32, the LED panel display (DOCS/LED_PANEL_DISPLAY.md); CAN transceiver on A3 (TX, GPIO10) / A4 (RX, GPIO11); flashes over the S3's USB-Serial/JTAG like a XIAO (the UF2 bootloader is not used). After a board ran another image: `{"task":"/config_reset"}` |
| XIAO PTZ keyboard bridge | `UC2_canopen_bridge_ptz`, `_release`, `_debug` | 2 | node 61, RS-485 Pelco-D/P |
| XIAO DS4 USB-host bridge | `UC2_canopen_bridge_ps4_usbhost`, `_release`, `_debug` | 2 | node 5 |
| M5Stack Dial (StampS3) | `m5stack_dial` | 2 | node 62, SDO originator |
| Waveshare ESP32-S3 7" screen | `waveshare_esp32s3_7inchScreen` | 2 | node 11 |
| UC2 standalone boards, no CAN | `UC2_2`, `UC2_3`, `UC2_4`, `UC2_WEMOS` (+ `_debug`), `UC2_3_default` | - | classic ESP32 |
| XIAO standalone, no CAN | `seeed_xiao_esp32s3`, `seeed_xiao_esp32s3_ledservo`, `seeed_xiao_esp32s3_ledring`, `seeed_xiao_esp32s3_geodome` | - | |
| Waveshare ESP32-S3 LED matrix | `waveshare_esp32s3_ledarray` (+ `_debug`) | - | |
| Bases, do not build | `esp32_framework`, `esp32dev`, `UC2_3_Xiao`, `UC2_canopen_xiao_base`, `UC2_2_default`, `UC2_4_default`, `UC2_canopen_standalone_v4_default` | | |

- `_release` adds `-DCORE_DEBUG_LEVEL=0`, `_debug` level 5 (some also `build_type = debug`). CI
  publishes the `_release` CAN envs (.github/workflows/build-and-release.yaml).
- `UC2_2_default`, `UC2_4_default` and `UC2_canopen_standalone_v4_default` have no
  `main/config/<name>/` folder: copy_PinConfig.py prints "Error, not copied" and the build uses the
  stale `main/PinConfig.h` from the previous build. `UC2_canopen_standalone_v4_default` also has no
  `board_build.cmake_extra_args` of its own, so CMake does not see its controller flags.
- Several `main/config/` folders and many `sdkconfig.*` files belong to no env (review section 2).

## A whole FRAME
- `tools/build_frame_images.sh`: every image of the FRAME (or the envs you name) into `build/fw-images/`: app
  images, merged images and `version.json` with size and sha256. CI and the Pi both use it.
- `python tools/flash_frame.py build/fw-images [--port <PORT>] [--nodes ...] [--no-master]` (ask first): the
  master over USB, then each node through it with the image of its role, then a bus scan that shows the new
  version. It works across a change of the protocol number.

## Build
- `pio run -e <env>`; outputs in `.pio/build/<env>/`: `firmware.bin` (app), `bootloader.bin`,
  `partitions.bin`.
- Generated before each build (both gitignored): `main/PinConfig.h` (copy_PinConfig.py) and
  `main/uc2_fw_version.h` (tools/fw_version.py: `UC2_FW_VERSION` from `git describe`, plus `-dirty`;
  `UC2_FW_IMAGE` from the env and `UC2_CAN_AXIS`; reported by `/state_get` and OD 0x2500/0x2501).
- Each env has its own committed `sdkconfig.<env>` in the repo root; a new env needs one too
  (commit #138 added `sdkconfig.UC2_canopen_slave_galvo_hr`).
- Per-axis motor images: `UC2_CAN_AXIS=Y pio run -e UC2_canopen_slave_motor_release` (A, X, Y or Z).
  tools/fw_version.py writes the axis' node id into `main/uc2_fw_version.h` as `UC2_FW_NODE_ID`, the
  default of `NVSConfig::defaultNodeId()`; only the files that include that header recompile.

## platformio.ini pitfalls
- The env name minus `_debug` / `_release` / `_hr` must match a folder in `main/config/`.
- `board_build.cmake_extra_args` must expand the env's own `build_flags`
  (`${env:<env>.build_flags}`); otherwise CMake does not add the module sources.
- `extends` replaces `build_unflags` instead of merging it: re-state
  `${env:UC2_3_Xiao.build_unflags}` (comment in `[env:UC2_canopen_slave_motor_release]`).
- `seeed_xiao_esp32s3_ledservo`, `seeed_xiao_esp32s3_ledring` and `waveshare_esp32s3_ledarray`
  hard-code macOS `upload_port` values; pass `--upload-port` on other machines.
- Only `waveshare_esp32s3_7inchScreen` sets `monitor_speed`; pass `-b` to the monitor.

## Flash (ask first)
- Upload: `pio run -e <env> -t upload --upload-port <PORT>` (COMx on Windows). Writes bootloader,
  partition table and app; NVS (node id, role, routes, positions) survives.
- XIAO: if esptool cannot connect, hold BOOT, tap RESET, release BOOT
  (FLASH_SEEED_XIAO_ESP32S3.md, troubleshooting table).
- Erase: `pio run -e <env> -t erase --upload-port <PORT>` (clears NVS too).
- Monitor: `pio device monitor -p <PORT> -b <baud>`; master 921600 (`BAUDRATE` in
  main/config/UC2_canopen_master/PinConfig.h); XIAO native USB ignores the baud.
- Merged single image (what the web flasher writes): bootloader at 0x0 (ESP32-S3) or 0x1000
  (ESP32), partitions 0x8000, `boot_app0.bin` at the otadata offset read from `partitions.bin`
  (0xd000 in custom_partition_esp32s3.csv; the classic table has none), app 0x10000, flash
  mode/freq/size `keep` (build-and-release.yaml). FLASH_SEEED_XIAO_ESP32S3.md shows the same steps
  with an old env name, `boot_app0` at 0xe000 and dio/40m. A merged image written from 0x0 also
  clears NVS.
- Partition tables: `custom_partition.csv` (classic ESP32: nvs, phy, 2 MB factory app, 1 MB SPIFFS,
  no OTA), `custom_partition_esp32s3.csv` (XIAO: nvs 0x9000, otadata 0xd000, app0/app1 0x140000
  each, eeprom, SPIFFS), `custom_partition_esp32s3_waveshare.csv`.

## OTA over CAN (ask first; details in canopen.md)
- Through the master: `python tools/ota/canopen_ota_serial.py --port <master port> --baud 921600 --node <id> --binary .pio/build/<env>/firmware.bin`.
- From a USB-CAN adapter: `python tools/canopen/uc2_ota_can.py --node <id> --binary <firmware.bin> --waveshare [--channel <port>]`
  or `--interface socketcan --channel can0`.
- Stale: `update_all_slaves.sh` and DOCS/OTA_VIA_CAN_README.md describe the old WiFi ArduinoOTA flow
  (`/can_act` with `"ota"`, which the CANopen code no longer handles) and env names that no longer
  exist.

## Tests
- `sh test/native/run.sh`: compiles and runs host tests with `c++ -std=c++11 -Wall -Wextra` (needs a
  host compiler on PATH; outputs go to `$TMPDIR/uc2_native_tests`). Covered headers (main/src/):
  canopen/ SyncFilter.h, OtaImage.h; motor/ MotionRequests.h, MotionReport.h, StageScanOrder.h,
  StrobeSweepLogic.h, HardLimitDirection.h, JoystickAxis.h; laser/StrobeTiming.h; ledpanel/PanelLogic.h.
  test_sdo_block.cpp runs both ends of a firmware download of lib/ESP32_CanOpenNode and loses frames.
  Harness: test/native/test_harness.h (`CHECK`, `FINISH`).
  New test: add `test_<name>.cpp` and its name to the loop in run.sh.
- `python tools/test_flash_frame.py`: what `flash_frame.py` says when a board does not answer.
- test/test_stage_scan.cpp and test/test_encoder_pcnt.cpp are Unity tests under `UNIT_TEST`;
  platformio.ini has no test env, so nothing runs them.
- CI (.github/workflows): build-and-release.yaml (fixed matrix of envs on push/PR to `main`; GitHub
  release on `v*` tags, mirrored to the binaries repo), build-frame.yaml (regex jobs: `UC2_3*`,
  `UC2_4*`, `seeed_xiao_esp32s3*`, and the `UC2_canopen_*_release` envs with the motor slave once
  per axis, all through tools/build_frame_images.sh; firmware-image-server container with `version.json`),
  build-odmr-external.yaml, canopen-registry-check.yml (generator drift). No workflow runs tests.
  `UC2_canopen_slave_galvo_hr` does not end in `_release` and is in neither build matrix.
- Build time: the comment in build-frame.yaml reports a clean env build of about 115 s locally,
  about 25 s with a warm `build_cache_dir`.

## Python and other tools
| Path | Use |
|---|---|
| tools/canopen/regenerate_all.py | registry -> EDS, UC2_OD_Indices.h, uc2_indices.py, parameter doc |
| tools/canopen/uc2_ota_can.py, waveshare_bus.py | OTA from a PC over USB-CAN (python-canopen, python-can) |
| tools/canopen/canopen_targets.py | PlatformIO target `canopen-regen` |
| tools/build_frame_images.sh, tools/flash_frame.py | build and flash all boards of a FRAME |
| tools/ota/canopen_ota_serial.py | OTA through the master's serial port (`/ota_start`), one node; used by flash_frame.py |
| tools/ota/test_binary_sync.py | old binary-sync serial test |
| tools/fw_version.py, tools/write_fw_manifest.py | version header for builds; `version.json` for the firmware server |
| PYTHON/uc2_canopen/uc2_indices.py | generated OD constants for host scripts |
| PYTHON/uc2_canopen/plotencoder.py, plotlogs.py | plot encoder calibration / log data |
| tools/PYTHON/, DOCUMENTATION/create_eds.py | older pre-CANopen CAN tools and EDS script |
| can_sniffer/ | separate PlatformIO project: listen-only CAN sniffer |
| fas_standalone_test/ | separate FastAccelStepper test project |
| Makefile | `canopen-regen`, `canopen-check` |

Host libraries outside this repo: UC2-REST (`uc2rest`, serial JSON client, `canota.py`) and
ImSwitch talk to the master over serial; their default baud is 115200 while the master runs 921600
(review section 4 and 6).

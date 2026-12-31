# UC2 CANopen Parameter Reference

**AUTO-GENERATED** from `uc2_canopen_registry.yaml`. Do not edit manually.

Regenerate with `python tools/regenerate_all.py`.

## Overview

- Vendor: openUC2 GmbH
- Product: UC2 ESP32-S3 Satellite Node
- Vendor ID: `0x000055C2`
- Default baud rate: 500 kbit/s

## Node-ID assignments

| Role | Node-ID |
|------|---------|
| master | 1 |
| motor_a | 14 |
| motor_x | 11 |
| motor_y | 12 |
| motor_z | 13 |
| led | 20 |
| laser | 21 |
| joystick | 22 |
| galvo | 30 |
| galvo_2 | 31 |
| encoder | 40 |
| pid | 50 |

## OD index map

### Motor — base `0x2000`

Stepper motor control with TMC2209 driver, up to 4 axes per node

*Maps to JSON endpoint(s):* `/motor_act, /motor_get, /motor_set`

*C++ class:* `FocusMotor`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2000` | 1..4 | `motor_target_position` | I32 | rw | rpdo1 | Target position in steps. Triggers a move when command word is set. |
| `0x2001` | 1..4 | `motor_actual_position` | I32 | ro | tpdo1 | Current encoder/step counter position. Updated by syncModulesToTpdo every cycle. |
| `0x2002` | 1..4 | `motor_speed` | U32 | rw | rpdo1 | Maximum speed for the next move. Persists across moves. |
| `0x2003` | 0 | `motor_command_word` | U8 | rw | rpdo1 | Per-axis trigger bitmask. Slave reads, executes, clears. |
| `0x2004` | 1..4 | `motor_status_word` | U8 | ro | tpdo1 | Per-axis state, written by AxisReport::status() in motor/MotionReport.h. Belo... |
| `0x2005` | 1..4 | `motor_enable` | U8 | rw | rpdo2 | 1=driver enabled, 0=disabled (released). Maps to /motor_set isen. |
| `0x2006` | 1..4 | `motor_acceleration` | U32 | rw | SDO only | Acceleration profile. SDO-only — set once, used for all moves. |
| `0x2007` | 1..4 | `motor_is_absolute` | U8 | rw | rpdo2 | 0=relative move, 1=absolute move. Per-axis. |
| `0x2008` | 1..4 | `motor_min_position` | I32 | rw | SDO only | Soft limit minimum. Slave clips target to this range. |
| `0x2009` | 1..4 | `motor_max_position` | I32 | rw | SDO only | Soft limit maximum. |
| `0x200A` | 1..4 | `motor_jerk` | U32 | rw | SDO only | S-curve jerk (0=trapezoidal). Optional; 0 disables S-curve. |
| `0x200B` | 1..4 | `motor_is_forever` | U8 | rw | — | 1=continuous motion (no target position, runs until stopped). 0=finite move. |
| `0x200C` | 1..4 | `motor_sync_position` | I32 | ro | — | Strobed sweep: step count latched when the last SYNC was received. Sent in TP... |
| `0x200D` | 1..4 | `motor_sync_count` | U16 | ro | — | Strobed sweep: SYNCs latched since the latch was enabled (1 = first frame). S... |
| `0x200E` | 1..4 | `motor_sync_latch_enable` | U8 | rw | — | Strobed sweep: 1 = latch the position on every SYNC and send TPDO3; writing 1... |
| `0x200F` | 1..4 | `motor_command_id` | U8 | rw | SDO only | Id of the motor or homing command that follows (16..254). Written before the ... |

### Homing — base `0x2010`

Sensorless or endstop-based homing

*Maps to JSON endpoint(s):* `/home_act`

*C++ class:* `HomeMotor`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2010` | 1..4 | `homing_command` | U8 | rw | rpdo2 | 0=idle, 1=start homing on this axis, 2=hard homing (home, ram mechanical stop... |
| `0x2011` | 1..4 | `homing_speed` | U32 | rw | SDO only |  |
| `0x2012` | 1..4 | `homing_direction` | I8 | rw | SDO only | -1 or +1 |
| `0x2013` | 1..4 | `homing_timeout` | U32 | rw | SDO only |  |
| `0x2014` | 1..4 | `homing_endstop_release` | I32 | rw | SDO only | Distance to back off after touching endstop |
| `0x2015` | 1..4 | `homing_endstop_polarity` | U8 | rw | SDO only | 0=normally low, 1=normally high |
| `0x2017` | 1..4 | `motor_reported_id` | U8 | ro | tpdo1 | Id of the command the status word 0x2004 belongs to: 0 = not from the bus (ga... |

### Tmc — base `0x2020`

TMC2209 silent stepper driver configuration

*Maps to JSON endpoint(s):* `/tmc_act`

*C++ class:* `TMCController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2020` | 1..4 | `tmc_microsteps` | U16 | rw | SDO only | 1, 2, 4, 8, 16, 32, 64, 128, 256 |
| `0x2021` | 1..4 | `tmc_rms_current` | U16 | rw | SDO only |  |
| `0x2022` | 1..4 | `tmc_stallguard_threshold` | U8 | rw | SDO only | StallGuard4 sensitivity (0-255) |
| `0x2023` | 1..4 | `tmc_coolstep_semin` | U8 | rw | SDO only |  |
| `0x2024` | 1..4 | `tmc_coolstep_semax` | U8 | rw | SDO only |  |
| `0x2025` | 1..4 | `tmc_blank_time` | U8 | rw | SDO only |  |
| `0x2026` | 1..4 | `tmc_toff` | U8 | rw | SDO only |  |
| `0x2027` | 1..4 | `tmc_stall_count` | U32 | ro | SDO only | Cumulative stall events since boot |

### Hard_Limit — base `0x2030`

Per-axis hard-limit (endstop) configuration

*C++ class:* `FocusMotor`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2030` | 1..4 | `hardlimit_command` | U8 | rw | SDO only | Write 1 to clear a latched hard-limit trip on this axis |
| `0x2031` | 1..4 | `hardlimit_enabled` | U8 | rw | SDO only | 1 = hard-limit endstop enabled for this axis |
| `0x2032` | 1..4 | `hardlimit_polarity` | U8 | rw | SDO only | Endstop polarity (0=normally low, 1=normally high) |

### Axis — base `0x2040`

Per-axis closed-loop feedback & control (encoder). Values in STEPS.

*C++ class:* `AxisController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2040` | 1..4 | `axis_measured_steps` | I32 | ro | SDO only | Encoder-derived position in steps. Identity for encoderless axes. |
| `0x2041` | 1..4 | `axis_position_error_steps` | I32 | ro | SDO only | measuredSteps - commandedSteps (relative to origin). |
| `0x2042` | 1..4 | `axis_mode` | U8 | rw | SDO only | 0=OPEN_LOOP 1=MONITOR 2=CORRECT 3=SERVO |
| `0x2043` | 1..4 | `axis_health` | U8 | ro | SDO only | 0=OK 1=DEGRADED 2=FAULT |
| `0x2044` | 1..4 | `axis_fault` | U8 | ro | SDO only | AxisFault: 0=NONE 1=STALL 2=LOST_STEPS 3=DIVERGENCE 4=TIMEOUT 5=CAL_INVALID 6... |
| `0x2045` | 1..4 | `axis_reset` | U8 | rw | SDO only | Write 1+policy to clear fault & re-establish origin. 1=TRUST_ENCODER 2=TRUST_... |
| `0x2046` | 1..4 | `axis_calibrated` | U8 | ro | SDO only | 1 = valid sign+scale calibration for the current microstepping |
| `0x2047` | 1..4 | `axis_referenced` | U8 | ro | SDO only | 1 = homed (absolute moves allowed) |
| `0x2048` | 1..4 | `axis_calibrate` | U8 | rw | SDO only | Write 1 to trigger the sign/scale/backlash calibration routine |
| `0x2049` | 1..4 | `axis_counts_per_step_q16` | I32 | rw | SDO only | Calibrated |counts per step|, Q16.16 fixed point (diagnostics/override) |
| `0x204A` | 1..4 | `axis_backlash_steps` | I32 | rw | SDO only | Calibrated reversal backlash, expressed in steps |
| `0x204B` | 1..4 | `axis_raw_counts` | I32 | ro | SDO only | Raw encoder count (DIAGNOSTIC — not steps) |

### Laser — base `0x2100`

Laser intensity control via PWM, up to 4 channels per node

*Maps to JSON endpoint(s):* `/laser_act, /laser_set`

*C++ class:* `LaserController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2100` | 1..4 | `laser_pwm_value` | U16 | rw | rpdo3 | PWM duty 0..maxValue (where maxValue = 2^resolution - 1) |
| `0x2101` | 1..4 | `laser_max_value` | U16 | ro | SDO only | Read-only — full scale value (depends on PWM resolution) |
| `0x2102` | 1..4 | `laser_pwm_frequency` | U32 | rw | SDO only |  |
| `0x2103` | 1..4 | `laser_pwm_resolution` | U8 | rw | SDO only | Bits of PWM resolution. Frequency * 2^resolution must be <= APB clock. |
| `0x2104` | 1..4 | `laser_despeckle_period` | U32 | rw | SDO only | Despeckle modulation period; 0 = off |
| `0x2105` | 1..4 | `laser_despeckle_amplitude` | U16 | rw | SDO only |  |
| `0x2106` | 0 | `laser_safety_state` | U8 | ro | tpdo3 | Safety status — TPDO broadcast on change |
| `0x2107` | 1..4 | `laser_strobe_enable` | U8 | rw | — | Strobed sweep: 1 = fire one flash per received SYNC; PWM is detached from the... |
| `0x2108` | 1..4 | `laser_strobe_delay_us` | U32 | rw | — | Strobed sweep: delay D from SYNC reception to LED on, microseconds (clamped t... |
| `0x2109` | 1..4 | `laser_strobe_width_us` | U32 | rw | — | Strobed sweep: flash width w, microseconds (clamped to STROBE_MAX_WIDTH_US). |
| `0x210A` | 1..4 | `laser_strobe_count` | U32 | ro | — | Strobed sweep: flashes fired since the strobe was enabled. |

### Led — base `0x2200`

Addressable LED array (NeoPixel) with pattern support

*Maps to JSON endpoint(s):* `/led_act`

*C++ class:* `LedController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2200` | 0 | `led_array_mode` | U8 | rw | rpdo3 | 0 = off 1 = on (uniform colour from 0x2202) 2 = left half 3 = right half 4 = ... |
| `0x2201` | 0 | `led_brightness` | U8 | rw | rpdo3 | Global brightness 0..255 |
| `0x2202` | 0 | `led_uniform_colour` | U32 | rw | rpdo3 | 0x00RRGGBB packed colour for uniform fill modes |
| `0x2203` | 0 | `led_pixel_count` | U16 | ro | SDO only | Number of physical LEDs on this node |
| `0x2204` | 0 | `led_layout_width` | U8 | ro | SDO only |  |
| `0x2205` | 0 | `led_layout_height` | U8 | ro | SDO only |  |
| `0x2210` | 0 | `led_pixel_data` | DOMAIN | rw | SDO only | Bulk pixel data via SDO segmented/block transfer. Format: tightly-packed N x ... |
| `0x2211` | 0 | `led_single_pixel` | DOMAIN | rw | SDO only | Fixed 5-byte payload: u16 index + u8 r + u8 g + u8 b. Implemented in OD.c as ... |
| `0x2212` | 0 | `led_shape` | DOMAIN | rw | SDO only | Fixed 5-byte payload: u8 shape (0=rings, 1=circle), u8 radius, u8 r, u8 g, u8... |
| `0x2220` | 0 | `led_pattern_id` | U8 | rw | rpdo3 | Built-in pattern: 0=none, 1=rainbow, 2=breathe, 3=chase, 4=fire, 5=sparkle, 6... |
| `0x2221` | 0 | `led_pattern_speed` | U16 | rw | SDO only | Animation speed (frames per second) |

### Digital_Io — base `0x2300`

Endstops, triggers, generic GPIOs

*Maps to JSON endpoint(s):* `/digitalin_get, /digitalout_act`

*C++ class:* `DigitalInController, DigitalOutController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2300` | 1..8 | `digital_input_state` | U8 | ro | tpdo2 | Per-channel digital input state (0/1) |
| `0x2301` | 1..8 | `digital_output_command` | U8 | rw | rpdo4 |  |
| `0x2302` | 0 | `digital_input_change_mask` | U8 | ro | tpdo2 | Bit set if corresponding input changed since last TPDO. Slave clears after TP... |

### Analog_Io — base `0x2310`

ADC inputs, DAC outputs

*Maps to JSON endpoint(s):* `/analogin_get, /dac_act`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2310` | 1..8 | `analog_input_value` | U16 | ro | tpdo2 |  |
| `0x2311` | 1..8 | `analog_input_filtered` | U16 | ro | SDO only | EWMA-filtered ADC reading |
| `0x2320` | 1..4 | `dac_output_value` | U16 | rw | SDO only |  |

### Collision — base `0x2330`

Baseline-deviation collision detector on the GPIO slave. The sensor has an idle value; a collision manifests as N consecutive samples deviating more than `collision_threshold` counts (up OR down) from `collision_reference`. Single-sample spikes are rejected by the consecutive-sample vote. Config is SDO-written by the master; the trip EVENT rides TPDO2 (flags byte 0x2300:04 bit 0). Sensor values are never broadcast — the rolling mean is polled via SDO on demand.


*Maps to JSON endpoint(s):* `/gpio_act, /gpio_get`

*C++ class:* `GpioCanSlave`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2330` | 0 | `collision_reference` | U16 | rw | SDO only | Idle baseline. 0 = auto-seed from rolling mean at boot. Persisted in NVS (gpi... |
| `0x2331` | 0 | `collision_threshold` | U16 | rw | SDO only | Allowed deviation band around the reference. Persisted in NVS (gpioCollThr). |
| `0x2332` | 0 | `collision_sensitivity` | U8 | rw | SDO only | Consecutive out-of-band samples required to trip (and in-band to clear). Pers... |
| `0x2333` | 0 | `collision_command` | U8 | rw | SDO only | 1 = calibrate: reference := current rolling mean, persisted. Slave clears aft... |
| `0x2334` | 0 | `collision_mean` | U16 | ro | SDO only | Rolling mean (MANUAL) or adaptive baseline (AUTO); poll via SDO, never broadc... |
| `0x2335` | 0 | `collision_mode` | U8 | rw | SDO only | Detection mode: 0=AUTO (adaptive baseline + robust sigma z-score, parameter-f... |
| `0x2336` | 0 | `collision_sigma` | U16 | ro | SDO only | AUTO robust noise scale (EWMA of |deviation|). Trip band = max(K*sigma, floor... |

### Encoder — base `0x2340`

Quadrature or magnetic (AS5600) encoder feedback

*C++ class:* `EncoderController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2340` | 1..4 | `encoder_position` | I32 | ro | tpdo3 |  |
| `0x2341` | 1..4 | `encoder_velocity` | I32 | ro | tpdo3 |  |
| `0x2342` | 1..4 | `encoder_zero_offset` | I32 | rw | SDO only |  |

### I2C_Bridge — base `0x2350`

Generic raw-I2C passthrough on the GPIO slave (I2cBridge). The master
writes a self-contained transaction into 0x2350, pulses 0x2351, polls
0x2352, then reads 0x2353/0x2354. Register maps live on the Python side
(UC2-REST); no per-device driver runs on the ESP32. All SDO-only.


*C++ class:* `I2cBridge`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2350` | 0 | `i2c_command` | DOMAIN | rw | SDO only | Command buffer, fixed uint8_t[40] in OD.c. Layout: [0]=addr7, [1]=flags (bit0... |
| `0x2351` | 0 | `i2c_trigger` | U8 | rw | SDO only | Master writes !=0 to execute; slave clears it when done. |
| `0x2352` | 0 | `i2c_status` | U8 | ro | SDO only | 0 idle, 1 busy, 2 done-ok, 0x81..0x85 write err, 0x90 short read, 0xA0 bad pa... |
| `0x2353` | 0 | `i2c_response` | DOMAIN | ro | SDO only | Bytes read back, fixed uint8_t[40] in OD.c. |
| `0x2354` | 0 | `i2c_resp_len` | U8 | ro | SDO only | Number of valid bytes in i2c_response (0x2353). |

### Joystick — base `0x2400`

Analog joystick or PSX gamepad bridge

*C++ class:* `JoystickController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2400` | 1..4 | `joystick_axis` | I16 | ro | tpdo4 | X, Y, Z, R axes (-32768..32767) |
| `0x2401` | 0 | `joystick_buttons` | U16 | ro | tpdo4 | Button bitmask |
| `0x2402` | 0 | `joystick_speed_multiplier` | U8 | rw | SDO only |  |
| `0x2403` | 0 | `joystick_deadzone` | U16 | rw | SDO only |  |

### System — base `0x2500`

Firmware version, board info, runtime stats

*Maps to JSON endpoint(s):* `/state_get, /modules_get`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2500` | 0 | `firmware_version_string` | STRING | ro | SDO only | Release identity UC2_FW_VERSION (git describe + commit time, see tools/fw_ver... |
| `0x2501` | 0 | `board_name` | STRING | ro | SDO only | Firmware image this node was built as (UC2_FW_IMAGE, e.g. esp32_UC2_canopen_s... |
| `0x2502` | 0 | `enabled_modules_bitmask` | U32 | rw | SDO only | Bit 0  = motor Bit 1  = laser Bit 2  = led Bit 3  = digitalIn Bit 4  = digita... |
| `0x2503` | 0 | `uptime_seconds` | U32 | ro | SDO only |  |
| `0x2504` | 0 | `free_heap_bytes` | U32 | ro | SDO only |  |
| `0x2505` | 0 | `can_error_counter` | U32 | ro | SDO only |  |
| `0x2506` | 0 | `cpu_temperature` | I16 | ro | SDO only |  |
| `0x2507` | 0 | `reboot_command` | U8 | wo | SDO only | Write 1 to soft-reboot the node |
| `0x2508` | 0 | `build_timestamp` | STRING | ro | SDO only | Firmware build date+time (__DATE__ __TIME__). Reported by bus scan. |
| `0x2509` | 0 | `mac_address` | STRING | ro | SDO only | Factory MAC as AA:BB:CC:DD:EE:FF. Lower 32 bits also feed x1018:4 serialNumbe... |
| `0x250A` | 0 | `commanded_node_id` | U8 | wo | SDO only | Master writes 1..127 to reassign this node's CAN id (provisioning, typically ... |
| `0x250B` | 0 | `protocol` | U8 | ro | SDO only | Version of the serial and CAN protocol of this node (UC2_PROTOCOL in main/src... |

### Galvo — base `0x2600`

Galvo mirrors with raster/line scanning

*Maps to JSON endpoint(s):* `/galvo_act, stage_scan`

*C++ class:* `GalvoController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2600` | 1..2 | `galvo_target_position` | I32 | rw | rpdo4 | Target X (sub1) and Y (sub2) galvo position in DAC counts |
| `0x2601` | 1..2 | `galvo_actual_position` | I32 | ro | tpdo4 |  |
| `0x2602` | 0 | `galvo_command_word` | U8 | rw | rpdo4 | Doorbell: the master writes a code, the slave executes it and clears the word... |
| `0x2603` | 0 | `galvo_status_word` | U8 | ro | tpdo4 |  |
| `0x2604` | 0 | `galvo_scan_speed` | U32 | rw | SDO only |  |
| `0x2605` | 0 | `galvo_n_steps_line` | U16 | rw | SDO only |  |
| `0x2606` | 0 | `galvo_n_steps_pixel` | U16 | rw | SDO only |  |
| `0x2607` | 0 | `galvo_d_steps_line` | U16 | rw | SDO only | REUSED as raster 'bidirectional' flag (0/1) — see DeviceRouter::handleGalvoAct |
| `0x2608` | 0 | `galvo_d_steps_pixel` | U16 | rw | SDO only | REUSED as raster 'line_settle_samples' — see DeviceRouter::handleGalvoAct |
| `0x2609` | 0 | `galvo_t_pre_us` | U32 | rw | SDO only | Pre-trigger settle time |
| `0x260A` | 0 | `galvo_t_post_us` | U32 | rw | SDO only | Post-trigger hold time |
| `0x260B` | 0 | `galvo_x_start` | I32 | rw | SDO only |  |
| `0x260C` | 0 | `galvo_y_start` | I32 | rw | SDO only |  |
| `0x260D` | 0 | `galvo_x_step` | I32 | rw | SDO only |  |
| `0x260E` | 0 | `galvo_y_step` | I32 | rw | SDO only |  |
| `0x260F` | 0 | `galvo_camera_trigger_mode` | U8 | rw | SDO only | bits 0-6: enable_trigger (0=off, 1=on), bit 7: hw_pixel_clock |
| `0x2610` | 0 | `galvo_points_data` | DOMAIN | wo | SDO only | Arbitrary scan point list via SDO domain (segmented) transfer. Wire format: G... |
| `0x2611` | 1..13 | `galvo_circle` | I32 | rw | SDO only | Circle (ring TIRF) scan parameters, started by command word 6 (0x2602). Centr... |

### Pid — base `0x2700`

Generic PID controller (e.g. for focus stabilization)

*C++ class:* `PIDController`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2700` | 0 | `pid_setpoint` | I32 | rw | rpdo4 |  |
| `0x2701` | 0 | `pid_actual_value` | I32 | ro | tpdo4 |  |
| `0x2702` | 0 | `pid_kp` | U32 | rw | SDO only | Proportional gain (x1000 fixed point) |
| `0x2703` | 0 | `pid_ki` | U32 | rw | SDO only |  |
| `0x2704` | 0 | `pid_kd` | U32 | rw | SDO only |  |
| `0x2705` | 0 | `pid_enable` | U8 | rw | SDO only |  |

### Display — base `0x2A00`

HUB75 LED panel display node (UC2_canopen_slave_ledpanel, node 32). The
master forwards {"task":"/display_act","node":32,"display":{...}} by
writing the display object as JSON text to 0x2A00; the node applies it in
its main loop. /display_get with a node reads the state word 0x2A01.
Protocol: DOCS/LED_PANEL_DISPLAY.md.


*Maps to JSON endpoint(s):* `/display_act, /display_get`

*C++ class:* `LedPanel`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2A00` | 0 | `display_json` | DOMAIN | wo | SDO only | The display object as JSON text, at most 1000 bytes. Aborts with 0x06070012 w... |
| `0x2A01` | 0 | `display_state` | U32 | ro | SDO only | State word: bits 0-7 mode (0 off, 1 advert, 2 status, 3 workflow, 4 test), 8-... |

### Ota — base `0x2F00`

Firmware update via SDO block transfer

*C++ class:* `CanOpenOTA`

| Index | Sub | Name | Type | Access | PDO | Description |
|-------|-----|------|------|--------|-----|-------------|
| `0x2F00` | 0 | `ota_firmware_data` | DOMAIN | wo | SDO only | Write firmware binary via SDO block transfer. Each chunk streams to esp_ota_w... |
| `0x2F01` | 0 | `ota_firmware_size` | U32 | rw | SDO only | Total firmware size in bytes. Set BEFORE starting transfer. |
| `0x2F02` | 0 | `ota_firmware_crc32` | U32 | rw | SDO only | Expected CRC32. Verified after transfer completes. |
| `0x2F03` | 0 | `ota_status` | U8 | ro | tpdo3 | 0 = idle 1 = receiving 2 = verifying 3 = success (rebooting in 1s) 4 = error |
| `0x2F04` | 0 | `ota_bytes_received` | U32 | ro | SDO only | Progress indicator — bytes written to flash so far |
| `0x2F05` | 0 | `ota_error_code` | U8 | ro | SDO only | 0 = no error 1 = no OTA partition 2 = esp_ota_begin failed 3 = esp_ota_write ... |

## PDO mapping summary

### RPDO1

- COB-ID: `0x200 + node_id`
- Direction: m2s
- Description: Hot-path motor command — single frame triggers a move

| # | Index:Sub | Bits | Maps to |
|---|-----------|------|---------|
| 1 | `0x2000:01` | 32 | `motor_target_position` |
| 2 | `0x2002:01` | 32 | `motor_speed` |

### RPDO2

- COB-ID: `0x300 + node_id`
- Direction: m2s
- Description: Motor control flags + enable

| # | Index:Sub | Bits | Maps to |
|---|-----------|------|---------|
| 1 | `0x2003:00` | 8 | `motor_command_word` |
| 2 | `0x2007:01` | 8 | `motor_is_absolute` |
| 3 | `0x2005:01` | 8 | `motor_enable` |
| 4 | `0x2010:01` | 8 | `homing_command` |

### RPDO3

- COB-ID: `0x400 + node_id`
- Direction: m2s
- Description: Laser + LED control (illumination node)

| # | Index:Sub | Bits | Maps to |
|---|-----------|------|---------|
| 1 | `0x2100:01` | 16 | `laser_pwm_value` |
| 2 | `0x2200:00` | 8 | `led_array_mode` |
| 3 | `0x2201:00` | 8 | `led_brightness` |
| 4 | `0x2202:00` | 32 | `led_uniform_colour` |

### RPDO4

- COB-ID: `0x500 + node_id`
- Direction: m2s
- Description: Galvo target position (XY in one frame)

| # | Index:Sub | Bits | Maps to |
|---|-----------|------|---------|
| 1 | `0x2600:01` | 32 | `galvo_target_position` |
| 2 | `0x2600:02` | 32 | `galvo_target_position` |

### TPDO1

- COB-ID: `0x180 + node_id`
- Direction: s2m
- Description: Motor actual position + status + id of the command it belongs to — slave PUSHES on change
- Event timer: 100 ms
- Inhibit time: 5 ms

| # | Index:Sub | Bits | Maps to |
|---|-----------|------|---------|
| 1 | `0x2001:01` | 32 | `motor_actual_position` |
| 2 | `0x2004:01` | 8 | `motor_status_word` |
| 3 | `0x2017:01` | 8 | `motor_reported_id` |

### TPDO2

- COB-ID: `0x280 + node_id`
- Direction: s2m
- Description: Digital + analog input state
- Event timer: 200 ms
- Inhibit time: 10 ms

| # | Index:Sub | Bits | Maps to |
|---|-----------|------|---------|
| 1 | `0x2300:01` | 8 | `digital_input_state` |
| 2 | `0x2300:02` | 8 | `digital_input_state` |
| 3 | `0x2310:01` | 16 | `analog_input_value` |
| 4 | `0x2310:02` | 16 | `analog_input_value` |

### TPDO3

- COB-ID: `0x380 + node_id`
- Direction: s2m
- Description: Strobed-sweep position latch — motor slaves only, COB-ID enabled at boot, sent after each SYNC while 0x200E = 1

| # | Index:Sub | Bits | Maps to |
|---|-----------|------|---------|
| 1 | `0x200C:01` | 32 | `motor_sync_position` |
| 2 | `0x200D:01` | 16 | `motor_sync_count` |

### TPDO4

- COB-ID: `0x480 + node_id`
- Direction: s2m
- Description: Joystick / galvo status / PID feedback
- Event timer: 50 ms

| # | Index:Sub | Bits | Maps to |
|---|-----------|------|---------|
| 1 | `0x2400:01` | 16 | `joystick_axis` |
| 2 | `0x2400:02` | 16 | `joystick_axis` |
| 3 | `0x2601:01` | 32 | `galvo_actual_position` |

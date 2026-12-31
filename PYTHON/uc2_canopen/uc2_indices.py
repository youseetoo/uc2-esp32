"""
AUTO-GENERATED from uc2_canopen_registry.yaml — DO NOT EDIT
Regenerate with: python tools/regenerate_all.py

Use these constants when writing CANopen scripts via python-canopen
or the Waveshare USB-CAN adapter.

Example:
    import canopen
    from uc2_indices import OD, NODE
    network = canopen.Network()
    network.connect(channel='can0', bustype='socketcan')
    node = network.add_node(NODE.MOTOR_X, 'openUC2_satellite.eds')
    node.sdo[OD.MOTOR_TARGET_POSITION][1].raw = 1000
"""

class OD:
    """CANopen Object Dictionary indices for openUC2 satellite nodes."""
    # MOTOR — Stepper motor control with TMC2209 driver, up to 4 axes per node
    MOTOR_TARGET_POSITION = 0x2000
    MOTOR_ACTUAL_POSITION = 0x2001
    MOTOR_SPEED = 0x2002
    MOTOR_COMMAND_WORD = 0x2003
    MOTOR_STATUS_WORD = 0x2004
    MOTOR_ENABLE = 0x2005
    MOTOR_ACCELERATION = 0x2006
    MOTOR_IS_ABSOLUTE = 0x2007
    MOTOR_MIN_POSITION = 0x2008
    MOTOR_MAX_POSITION = 0x2009
    MOTOR_JERK = 0x200A
    MOTOR_IS_FOREVER = 0x200B
    MOTOR_SYNC_POSITION = 0x200C
    MOTOR_SYNC_COUNT = 0x200D
    MOTOR_SYNC_LATCH_ENABLE = 0x200E
    MOTOR_COMMAND_ID = 0x200F

    # HOMING — Sensorless or endstop-based homing
    HOMING_COMMAND = 0x2010
    HOMING_SPEED = 0x2011
    HOMING_DIRECTION = 0x2012
    HOMING_TIMEOUT = 0x2013
    HOMING_ENDSTOP_RELEASE = 0x2014
    HOMING_ENDSTOP_POLARITY = 0x2015
    MOTOR_REPORTED_ID = 0x2017

    # TMC — TMC2209 silent stepper driver configuration
    TMC_MICROSTEPS = 0x2020
    TMC_RMS_CURRENT = 0x2021
    TMC_STALLGUARD_THRESHOLD = 0x2022
    TMC_COOLSTEP_SEMIN = 0x2023
    TMC_COOLSTEP_SEMAX = 0x2024
    TMC_BLANK_TIME = 0x2025
    TMC_TOFF = 0x2026
    TMC_STALL_COUNT = 0x2027

    # HARD_LIMIT — Per-axis hard-limit (endstop) configuration
    HARDLIMIT_COMMAND = 0x2030
    HARDLIMIT_ENABLED = 0x2031
    HARDLIMIT_POLARITY = 0x2032

    # AXIS — Per-axis closed-loop feedback & control (encoder). Values in STEPS.
    AXIS_MEASURED_STEPS = 0x2040
    AXIS_POSITION_ERROR_STEPS = 0x2041
    AXIS_MODE = 0x2042
    AXIS_HEALTH = 0x2043
    AXIS_FAULT = 0x2044
    AXIS_RESET = 0x2045
    AXIS_CALIBRATED = 0x2046
    AXIS_REFERENCED = 0x2047
    AXIS_CALIBRATE = 0x2048
    AXIS_COUNTS_PER_STEP_Q16 = 0x2049
    AXIS_BACKLASH_STEPS = 0x204A
    AXIS_RAW_COUNTS = 0x204B

    # LASER — Laser intensity control via PWM, up to 4 channels per node
    LASER_PWM_VALUE = 0x2100
    LASER_MAX_VALUE = 0x2101
    LASER_PWM_FREQUENCY = 0x2102
    LASER_PWM_RESOLUTION = 0x2103
    LASER_DESPECKLE_PERIOD = 0x2104
    LASER_DESPECKLE_AMPLITUDE = 0x2105
    LASER_SAFETY_STATE = 0x2106
    LASER_STROBE_ENABLE = 0x2107
    LASER_STROBE_DELAY_US = 0x2108
    LASER_STROBE_WIDTH_US = 0x2109
    LASER_STROBE_COUNT = 0x210A

    # LED — Addressable LED array (NeoPixel) with pattern support
    LED_ARRAY_MODE = 0x2200
    LED_BRIGHTNESS = 0x2201
    LED_UNIFORM_COLOUR = 0x2202
    LED_PIXEL_COUNT = 0x2203
    LED_LAYOUT_WIDTH = 0x2204
    LED_LAYOUT_HEIGHT = 0x2205
    LED_PIXEL_DATA = 0x2210
    LED_SINGLE_PIXEL = 0x2211
    LED_SHAPE = 0x2212
    LED_PATTERN_ID = 0x2220
    LED_PATTERN_SPEED = 0x2221

    # DIGITAL_IO — Endstops, triggers, generic GPIOs
    DIGITAL_INPUT_STATE = 0x2300
    DIGITAL_OUTPUT_COMMAND = 0x2301
    DIGITAL_INPUT_CHANGE_MASK = 0x2302

    # ANALOG_IO — ADC inputs, DAC outputs
    ANALOG_INPUT_VALUE = 0x2310
    ANALOG_INPUT_FILTERED = 0x2311
    DAC_OUTPUT_VALUE = 0x2320

    # COLLISION — Baseline-deviation collision detector on the GPIO slave. The sensor has an idle value; a collision manifests as N consecutive samples deviating more than `collision_threshold` counts (up OR down) from `collision_reference`. Single-sample spikes are rejected by the consecutive-sample vote. Config is SDO-written by the master; the trip EVENT rides TPDO2 (flags byte 0x2300:04 bit 0). Sensor values are never broadcast — the rolling mean is polled via SDO on demand.
    COLLISION_REFERENCE = 0x2330
    COLLISION_THRESHOLD = 0x2331
    COLLISION_SENSITIVITY = 0x2332
    COLLISION_COMMAND = 0x2333
    COLLISION_MEAN = 0x2334
    COLLISION_MODE = 0x2335
    COLLISION_SIGMA = 0x2336

    # ENCODER — Quadrature or magnetic (AS5600) encoder feedback
    ENCODER_POSITION = 0x2340
    ENCODER_VELOCITY = 0x2341
    ENCODER_ZERO_OFFSET = 0x2342

    # I2C_BRIDGE — Generic raw-I2C passthrough on the GPIO slave (I2cBridge). The master writes a self-contained transaction into 0x2350, pulses 0x2351, polls 0x2352, then reads 0x2353/0x2354. Register maps live on the Python side (UC2-REST); no per-device driver runs on the ESP32. All SDO-only.
    I2C_COMMAND = 0x2350
    I2C_TRIGGER = 0x2351
    I2C_STATUS = 0x2352
    I2C_RESPONSE = 0x2353
    I2C_RESP_LEN = 0x2354

    # JOYSTICK — Analog joystick or PSX gamepad bridge
    JOYSTICK_AXIS = 0x2400
    JOYSTICK_BUTTONS = 0x2401
    JOYSTICK_SPEED_MULTIPLIER = 0x2402
    JOYSTICK_DEADZONE = 0x2403

    # SYSTEM — Firmware version, board info, runtime stats
    FIRMWARE_VERSION_STRING = 0x2500
    BOARD_NAME = 0x2501
    ENABLED_MODULES_BITMASK = 0x2502
    UPTIME_SECONDS = 0x2503
    FREE_HEAP_BYTES = 0x2504
    CAN_ERROR_COUNTER = 0x2505
    CPU_TEMPERATURE = 0x2506
    REBOOT_COMMAND = 0x2507
    BUILD_TIMESTAMP = 0x2508
    MAC_ADDRESS = 0x2509
    COMMANDED_NODE_ID = 0x250A
    PROTOCOL = 0x250B

    # GALVO — Galvo mirrors with raster/line scanning
    GALVO_TARGET_POSITION = 0x2600
    GALVO_ACTUAL_POSITION = 0x2601
    GALVO_COMMAND_WORD = 0x2602
    GALVO_STATUS_WORD = 0x2603
    GALVO_SCAN_SPEED = 0x2604
    GALVO_N_STEPS_LINE = 0x2605
    GALVO_N_STEPS_PIXEL = 0x2606
    GALVO_D_STEPS_LINE = 0x2607
    GALVO_D_STEPS_PIXEL = 0x2608
    GALVO_T_PRE_US = 0x2609
    GALVO_T_POST_US = 0x260A
    GALVO_X_START = 0x260B
    GALVO_Y_START = 0x260C
    GALVO_X_STEP = 0x260D
    GALVO_Y_STEP = 0x260E
    GALVO_CAMERA_TRIGGER_MODE = 0x260F
    GALVO_POINTS_DATA = 0x2610
    GALVO_CIRCLE = 0x2611

    # PID — Generic PID controller (e.g. for focus stabilization)
    PID_SETPOINT = 0x2700
    PID_ACTUAL_VALUE = 0x2701
    PID_KP = 0x2702
    PID_KI = 0x2703
    PID_KD = 0x2704
    PID_ENABLE = 0x2705

    # DISPLAY — HUB75 LED panel display node (UC2_canopen_slave_ledpanel, node 32). The master forwards {"task":"/display_act","node":32,"display":{...}} by writing the display object as JSON text to 0x2A00; the node applies it in its main loop. /display_get with a node reads the state word 0x2A01. Protocol: DOCS/LED_PANEL_DISPLAY.md.
    DISPLAY_JSON = 0x2A00
    DISPLAY_STATE = 0x2A01

    # OTA — Firmware update via SDO block transfer
    OTA_FIRMWARE_DATA = 0x2F00
    OTA_FIRMWARE_SIZE = 0x2F01
    OTA_FIRMWARE_CRC32 = 0x2F02
    OTA_STATUS = 0x2F03
    OTA_BYTES_RECEIVED = 0x2F04
    OTA_ERROR_CODE = 0x2F05

class NODE:
    """Node-ID assignments for the openUC2 CAN bus."""
    MASTER = 1
    MOTOR_A = 14
    MOTOR_X = 11
    MOTOR_Y = 12
    MOTOR_Z = 13
    LED = 20
    LASER = 21
    JOYSTICK = 22
    GALVO = 30
    GALVO_2 = 31
    ENCODER = 40
    PID = 50

# Reverse lookup: index → human name
OD_NAMES = {
    0x2000: 'motor_target_position',
    0x2001: 'motor_actual_position',
    0x2002: 'motor_speed',
    0x2003: 'motor_command_word',
    0x2004: 'motor_status_word',
    0x2005: 'motor_enable',
    0x2006: 'motor_acceleration',
    0x2007: 'motor_is_absolute',
    0x2008: 'motor_min_position',
    0x2009: 'motor_max_position',
    0x200A: 'motor_jerk',
    0x200B: 'motor_is_forever',
    0x200C: 'motor_sync_position',
    0x200D: 'motor_sync_count',
    0x200E: 'motor_sync_latch_enable',
    0x200F: 'motor_command_id',
    0x2010: 'homing_command',
    0x2011: 'homing_speed',
    0x2012: 'homing_direction',
    0x2013: 'homing_timeout',
    0x2014: 'homing_endstop_release',
    0x2015: 'homing_endstop_polarity',
    0x2017: 'motor_reported_id',
    0x2020: 'tmc_microsteps',
    0x2021: 'tmc_rms_current',
    0x2022: 'tmc_stallguard_threshold',
    0x2023: 'tmc_coolstep_semin',
    0x2024: 'tmc_coolstep_semax',
    0x2025: 'tmc_blank_time',
    0x2026: 'tmc_toff',
    0x2027: 'tmc_stall_count',
    0x2030: 'hardlimit_command',
    0x2031: 'hardlimit_enabled',
    0x2032: 'hardlimit_polarity',
    0x2040: 'axis_measured_steps',
    0x2041: 'axis_position_error_steps',
    0x2042: 'axis_mode',
    0x2043: 'axis_health',
    0x2044: 'axis_fault',
    0x2045: 'axis_reset',
    0x2046: 'axis_calibrated',
    0x2047: 'axis_referenced',
    0x2048: 'axis_calibrate',
    0x2049: 'axis_counts_per_step_q16',
    0x204A: 'axis_backlash_steps',
    0x204B: 'axis_raw_counts',
    0x2100: 'laser_pwm_value',
    0x2101: 'laser_max_value',
    0x2102: 'laser_pwm_frequency',
    0x2103: 'laser_pwm_resolution',
    0x2104: 'laser_despeckle_period',
    0x2105: 'laser_despeckle_amplitude',
    0x2106: 'laser_safety_state',
    0x2107: 'laser_strobe_enable',
    0x2108: 'laser_strobe_delay_us',
    0x2109: 'laser_strobe_width_us',
    0x210A: 'laser_strobe_count',
    0x2200: 'led_array_mode',
    0x2201: 'led_brightness',
    0x2202: 'led_uniform_colour',
    0x2203: 'led_pixel_count',
    0x2204: 'led_layout_width',
    0x2205: 'led_layout_height',
    0x2210: 'led_pixel_data',
    0x2211: 'led_single_pixel',
    0x2212: 'led_shape',
    0x2220: 'led_pattern_id',
    0x2221: 'led_pattern_speed',
    0x2300: 'digital_input_state',
    0x2301: 'digital_output_command',
    0x2302: 'digital_input_change_mask',
    0x2310: 'analog_input_value',
    0x2311: 'analog_input_filtered',
    0x2320: 'dac_output_value',
    0x2330: 'collision_reference',
    0x2331: 'collision_threshold',
    0x2332: 'collision_sensitivity',
    0x2333: 'collision_command',
    0x2334: 'collision_mean',
    0x2335: 'collision_mode',
    0x2336: 'collision_sigma',
    0x2340: 'encoder_position',
    0x2341: 'encoder_velocity',
    0x2342: 'encoder_zero_offset',
    0x2350: 'i2c_command',
    0x2351: 'i2c_trigger',
    0x2352: 'i2c_status',
    0x2353: 'i2c_response',
    0x2354: 'i2c_resp_len',
    0x2400: 'joystick_axis',
    0x2401: 'joystick_buttons',
    0x2402: 'joystick_speed_multiplier',
    0x2403: 'joystick_deadzone',
    0x2500: 'firmware_version_string',
    0x2501: 'board_name',
    0x2502: 'enabled_modules_bitmask',
    0x2503: 'uptime_seconds',
    0x2504: 'free_heap_bytes',
    0x2505: 'can_error_counter',
    0x2506: 'cpu_temperature',
    0x2507: 'reboot_command',
    0x2508: 'build_timestamp',
    0x2509: 'mac_address',
    0x250A: 'commanded_node_id',
    0x250B: 'protocol',
    0x2600: 'galvo_target_position',
    0x2601: 'galvo_actual_position',
    0x2602: 'galvo_command_word',
    0x2603: 'galvo_status_word',
    0x2604: 'galvo_scan_speed',
    0x2605: 'galvo_n_steps_line',
    0x2606: 'galvo_n_steps_pixel',
    0x2607: 'galvo_d_steps_line',
    0x2608: 'galvo_d_steps_pixel',
    0x2609: 'galvo_t_pre_us',
    0x260A: 'galvo_t_post_us',
    0x260B: 'galvo_x_start',
    0x260C: 'galvo_y_start',
    0x260D: 'galvo_x_step',
    0x260E: 'galvo_y_step',
    0x260F: 'galvo_camera_trigger_mode',
    0x2610: 'galvo_points_data',
    0x2611: 'galvo_circle',
    0x2700: 'pid_setpoint',
    0x2701: 'pid_actual_value',
    0x2702: 'pid_kp',
    0x2703: 'pid_ki',
    0x2704: 'pid_kd',
    0x2705: 'pid_enable',
    0x2A00: 'display_json',
    0x2A01: 'display_state',
    0x2F00: 'ota_firmware_data',
    0x2F01: 'ota_firmware_size',
    0x2F02: 'ota_firmware_crc32',
    0x2F03: 'ota_status',
    0x2F04: 'ota_bytes_received',
    0x2F05: 'ota_error_code',
}
